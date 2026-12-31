// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/closest_points.h"

#include "geometry/stop_progress.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepTopAdaptor_FClass2d.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <Precision.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <vector>

namespace kalve137::geometry {

namespace {

constexpr int kStepsPerBend = 4;
constexpr int kFewestSteps = 16;
constexpr int kMostSteps = 64;
constexpr std::size_t kMostStarts = 256;
constexpr int kMostDescentSteps = 60;
constexpr double kFirstDamping = 1e-3;
constexpr double kLeastDamping = 1e-6;
constexpr double kLastDamping = 1e12;
constexpr double kSettled = 1e-14;

using Ends = std::pair<gp_Pnt, gp_Pnt>;
using Parameters = std::array<double, 2>;

struct Bends {
    gp_Pnt point;
    std::array<gp_Vec, 2> first;
    gp_Vec uu;
    gp_Vec vv;
    gp_Vec uv;
};

class Piece {
public:
    explicit Piece(const TopoDS_Face& face)
        : m_surface(std::make_unique<BRepAdaptor_Surface>(face)),
          m_border(std::make_unique<BRepTopAdaptor_FClass2d>(face, BRep_Tool::Tolerance(face))),
          m_low{m_surface->FirstUParameter(), m_surface->FirstVParameter()},
          m_high{m_surface->LastUParameter(), m_surface->LastVParameter()}, m_steps{kFewestSteps, kFewestSteps}
    {
        const GeomAbs_SurfaceType type = m_surface->GetType();
        if (type == GeomAbs_BezierSurface) {
            m_steps = {stepsFor(m_surface->UDegree(), 1), stepsFor(m_surface->VDegree(), 1)};
        } else if (type == GeomAbs_BSplineSurface) {
            m_steps = {stepsFor(m_surface->UDegree(), m_surface->NbUKnots() - 1),
                       stepsFor(m_surface->VDegree(), m_surface->NbVKnots() - 1)};
        } else if (isFreeForm()) {
            m_steps = {kMostSteps, kMostSteps};
        }
    }

    explicit Piece(const TopoDS_Edge& edge)
        : m_curve(std::make_unique<BRepAdaptor_Curve>(edge)), m_low{m_curve->FirstParameter(), 0.0},
          m_high{m_curve->LastParameter(), 0.0}, m_steps{kFewestSteps, 0}
    {
        const GeomAbs_CurveType type = m_curve->GetType();
        if (type == GeomAbs_BezierCurve) {
            m_steps[0] = stepsFor(m_curve->Degree(), 1);
        } else if (type == GeomAbs_BSplineCurve) {
            m_steps[0] = stepsFor(m_curve->Degree(), m_curve->NbKnots() - 1);
        } else if (type >= GeomAbs_OffsetCurve) {
            m_steps[0] = kMostSteps;
        }
    }

    explicit Piece(const TopoDS_Vertex& vertex) : m_point(BRep_Tool::Pnt(vertex)) {}

    bool isFace() const { return m_surface != nullptr; }
    bool isFinite() const
    {
        return std::ranges::none_of(std::array{m_low[0], m_low[1], m_high[0], m_high[1]},
                                    [](double limit) { return Precision::IsInfinite(limit); });
    }
    bool isFreeForm() const
    {
        return isFace() ? m_surface->GetType() >= GeomAbs_BezierSurface
                        : m_curve != nullptr && m_curve->GetType() >= GeomAbs_BezierCurve;
    }
    const std::array<int, 2>& steps() const { return m_steps; }
    double low(std::size_t i) const { return m_low[i]; }
    double high(std::size_t i) const { return m_high[i]; }

    Parameters parametersAt(int i, int j) const
    {
        const auto along = [&](std::size_t axis, int step) {
            return m_steps[axis] == 0 ? m_low[axis] : m_low[axis] + (m_high[axis] - m_low[axis]) * step / m_steps[axis];
        };
        return {along(0, i), along(1, j)};
    }

    bool holds(const Parameters& at) const
    {
        return !isFace() || m_border->Perform(gp_Pnt2d(at[0], at[1])) != TopAbs_OUT;
    }

    gp_Pnt pointAt(const Parameters& at) const
    {
        if (isFace()) {
            return m_surface->Value(at[0], at[1]);
        }
        return m_curve != nullptr ? m_curve->Value(at[0]) : m_point;
    }

    Bends bendsAt(const Parameters& at) const
    {
        Bends bends{.point = m_point};
        if (isFace()) {
            m_surface->D2(at[0], at[1], bends.point, bends.first[0], bends.first[1], bends.uu, bends.vv, bends.uv);
        } else if (m_curve != nullptr) {
            m_curve->D2(at[0], bends.point, bends.first[0], bends.uu);
        }
        return bends;
    }

private:
    static int stepsFor(int degree, int spans)
    {
        return std::clamp(kStepsPerBend * degree * spans, kFewestSteps, kMostSteps);
    }

    std::unique_ptr<BRepAdaptor_Surface> m_surface;
    std::unique_ptr<BRepTopAdaptor_FClass2d> m_border;
    std::unique_ptr<BRepAdaptor_Curve> m_curve;
    gp_Pnt m_point;
    Parameters m_low{};
    Parameters m_high{};
    std::array<int, 2> m_steps{};
};

struct Sample {
    int i = 0;
    int j = 0;
    gp_Pnt point;
};

struct Grid {
    std::vector<Sample> samples;
    Bnd_Box box;
    double spacing = 0.0;
};

struct Start {
    Parameters a;
    Parameters b;
    double distance = 0.0;
    bool onSlope = false;
};

std::vector<Piece> piecesOf(const TopoDS_Shape& shape)
{
    std::vector<Piece> pieces;
    if (shape.ShapeType() == TopAbs_VERTEX) {
        pieces.emplace_back(TopoDS::Vertex(shape));
    }
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        pieces.emplace_back(TopoDS::Face(it.Current()));
    }
    for (TopExp_Explorer it(shape, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
        if (!BRep_Tool::Degenerated(edge) && BRep_Tool::IsGeometric(edge)) {
            pieces.emplace_back(edge);
        }
    }
    std::erase_if(pieces, [](const Piece& piece) { return !piece.isFinite(); });
    return pieces;
}

Grid gridOf(const Piece& piece)
{
    Grid grid;
    const auto [rows, columns] = piece.steps();
    std::vector<gp_Pnt> before;
    for (int i = 0; i <= rows; ++i) {
        std::vector<gp_Pnt> row;
        for (int j = 0; j <= columns; ++j) {
            const gp_Pnt point = piece.pointAt(piece.parametersAt(i, j));
            grid.samples.push_back({i, j, point});
            grid.box.Add(point);
            if (j > 0) {
                grid.spacing = std::max(grid.spacing, point.Distance(row.back()));
            }
            if (i > 0) {
                grid.spacing = std::max(grid.spacing, point.Distance(before[static_cast<std::size_t>(j)]));
            }
            row.push_back(point);
        }
        before = std::move(row);
    }
    return grid;
}

std::vector<Sample> samplesNear(const Piece& piece, const Grid& grid, const Grid& other, double reach)
{
    std::vector<Sample> near;
    Bnd_Box around = other.box;
    around.Enlarge(reach + grid.spacing + other.spacing);
    for (const Sample& sample : grid.samples) {
        if (!around.IsOut(sample.point) && piece.holds(piece.parametersAt(sample.i, sample.j))) {
            near.push_back(sample);
        }
    }
    return near;
}

struct Nearest {
    std::size_t partner = 0;
    double squared = std::numeric_limits<double>::infinity();
};

std::vector<bool> lowestOf(const Piece& piece, const std::vector<Sample>& samples, const std::vector<Nearest>& nearest)
{
    const int rows = piece.steps()[0] + 1;
    const int columns = piece.steps()[1] + 1;
    std::vector<double> cells(static_cast<std::size_t>(rows) * static_cast<std::size_t>(columns),
                              std::numeric_limits<double>::infinity());
    const auto cell = [&](int i, int j) -> double& {
        return cells[static_cast<std::size_t>(i) * static_cast<std::size_t>(columns) + static_cast<std::size_t>(j)];
    };
    for (std::size_t k = 0; k < samples.size(); ++k) {
        cell(samples[k].i, samples[k].j) = nearest[k].squared;
    }
    std::vector<bool> lowest(samples.size(), true);
    for (std::size_t k = 0; k < samples.size(); ++k) {
        for (int i = std::max(0, samples[k].i - 1); i <= std::min(rows - 1, samples[k].i + 1); ++i) {
            for (int j = std::max(0, samples[k].j - 1); j <= std::min(columns - 1, samples[k].j + 1); ++j) {
                lowest[k] = lowest[k] && cell(i, j) >= nearest[k].squared;
            }
        }
    }
    return lowest;
}

std::vector<Start> startsBetween(const Piece& a, const Grid& gridA, const Piece& b, const Grid& gridB, double best)
{
    const std::vector<Sample> samplesA = samplesNear(a, gridA, gridB, best);
    const std::vector<Sample> samplesB = samplesNear(b, gridB, gridA, best);
    if (samplesA.empty() || samplesB.empty()) {
        return {};
    }
    std::vector<Nearest> nearestA(samplesA.size());
    std::vector<Nearest> nearestB(samplesB.size());
    for (std::size_t i = 0; i < samplesA.size(); ++i) {
        for (std::size_t j = 0; j < samplesB.size(); ++j) {
            const double squared = samplesA[i].point.SquareDistance(samplesB[j].point);
            if (squared < nearestA[i].squared) {
                nearestA[i] = {j, squared};
            }
            if (squared < nearestB[j].squared) {
                nearestB[j] = {i, squared};
            }
        }
    }

    std::vector<Start> starts;
    const double reach = best + gridA.spacing + gridB.spacing;
    const auto add = [&](std::size_t i, std::size_t j, double squared, bool lowest) {
        if (squared < reach * reach) {
            starts.push_back({a.parametersAt(samplesA[i].i, samplesA[i].j),
                              b.parametersAt(samplesB[j].i, samplesB[j].j), std::sqrt(squared), !lowest});
        }
    };
    const std::vector<bool> lowestA = lowestOf(a, samplesA, nearestA);
    const std::vector<bool> lowestB = lowestOf(b, samplesB, nearestB);
    for (std::size_t i = 0; i < samplesA.size(); ++i) {
        add(i, nearestA[i].partner, nearestA[i].squared, lowestA[i]);
    }
    for (std::size_t j = 0; j < samplesB.size(); ++j) {
        add(nearestB[j].partner, j, nearestB[j].squared, lowestB[j]);
    }
    std::ranges::sort(starts, {}, [](const Start& start) { return std::pair(start.onSlope, start.distance); });
    if (starts.size() > kMostStarts) {
        starts.resize(kMostStarts);
    }
    return starts;
}

using Four = std::array<double, 4>;
using Square = std::array<Four, 4>;

std::optional<Four> solvedDownhill(Square bend, Four pull)
{
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t j = 0; j <= i; ++j) {
            for (std::size_t k = 0; k < j; ++k) {
                bend[i][j] -= bend[i][k] * bend[j][k];
            }
            if (j < i) {
                bend[i][j] /= bend[j][j];
            }
            pull[i] -= j < i ? bend[i][j] * pull[j] : 0.0;
        }
        if (!(bend[i][i] > 0.0)) {
            return std::nullopt;
        }
        bend[i][i] = std::sqrt(bend[i][i]);
        pull[i] /= bend[i][i];
    }
    for (std::size_t i = 4; i-- > 0;) {
        for (std::size_t k = i + 1; k < 4; ++k) {
            pull[i] -= bend[k][i] * pull[k];
        }
        pull[i] /= bend[i][i];
    }
    return pull;
}

void descend(const Piece& a, const Piece& b, Start& start)
{
    const Four low{a.low(0), a.low(1), b.low(0), b.low(1)};
    const Four high{a.high(0), a.high(1), b.high(0), b.high(1)};
    Four at{start.a[0], start.a[1], start.b[0], start.b[1]};
    double damping = kFirstDamping;
    Bends onA = a.bendsAt(start.a);
    Bends onB = b.bendsAt(start.b);
    double squared = onA.point.SquareDistance(onB.point);
    for (int step = 0; step < kMostDescentSteps && damping < kLastDamping; ++step) {
        const gp_Vec apart(onB.point, onA.point);
        const std::array<gp_Vec, 4> slopes{onA.first[0], onA.first[1], onB.first[0].Reversed(),
                                           onB.first[1].Reversed()};
        Square bend{};
        Four pull{};
        for (std::size_t i = 0; i < 4; ++i) {
            for (std::size_t j = 0; j < 4; ++j) {
                bend[i][j] = slopes[i].Dot(slopes[j]);
            }
            pull[i] = -apart.Dot(slopes[i]);
        }
        const Four scale{bend[0][0], bend[1][1], bend[2][2], bend[3][3]};
        bend[0][0] += apart.Dot(onA.uu);
        bend[1][1] += apart.Dot(onA.vv);
        bend[0][1] += apart.Dot(onA.uv);
        bend[1][0] = bend[0][1];
        bend[2][2] -= apart.Dot(onB.uu);
        bend[3][3] -= apart.Dot(onB.vv);
        bend[2][3] -= apart.Dot(onB.uv);
        bend[3][2] = bend[2][3];
        for (std::size_t i = 0; i < 4; ++i) {
            bend[i][i] += damping * scale[i];
            const bool held =
                scale[i] <= 0.0 || (pull[i] <= 0.0 && at[i] <= low[i]) || (pull[i] >= 0.0 && at[i] >= high[i]);
            if (held) {
                for (std::size_t j = 0; j < 4; ++j) {
                    bend[i][j] = 0.0;
                    bend[j][i] = 0.0;
                }
                bend[i][i] = 1.0;
                pull[i] = 0.0;
            }
        }
        const std::optional<Four> move = solvedDownhill(bend, pull);
        if (!move) {
            damping *= 10.0;
            continue;
        }
        Four next{};
        for (std::size_t i = 0; i < 4; ++i) {
            next[i] = std::clamp(at[i] + (*move)[i], low[i], high[i]);
        }
        const Bends nextA = a.bendsAt({next[0], next[1]});
        const Bends nextB = b.bendsAt({next[2], next[3]});
        const double nextSquared = nextA.point.SquareDistance(nextB.point);
        if (!(nextSquared < squared)) {
            damping *= 10.0;
            continue;
        }
        const bool settled = squared - nextSquared <= kSettled * squared;
        at = next;
        onA = nextA;
        onB = nextB;
        squared = nextSquared;
        damping = std::max(damping / 10.0, kLeastDamping);
        if (settled) {
            break;
        }
    }
    start.a = {at[0], at[1]};
    start.b = {at[2], at[3]};
    start.distance = std::sqrt(squared);
}

bool isFreeForm(const TopoDS_Shape& shape)
{
    if (shape.ShapeType() == TopAbs_EDGE) {
        const TopoDS_Edge& edge = TopoDS::Edge(shape);
        return BRep_Tool::IsGeometric(edge) && !BRep_Tool::Degenerated(edge) &&
               BRepAdaptor_Curve(edge).GetType() >= GeomAbs_BezierCurve;
    }
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        if (BRepAdaptor_Surface(TopoDS::Face(it.Current()), false).GetType() >= GeomAbs_BezierSurface) {
            return true;
        }
    }
    return false;
}

void searchFromSamples(const TopoDS_Shape& a, const TopoDS_Shape& b, const std::function<bool()>& stopped, double reach,
                       Ends& best)
{
    const std::vector<Piece> piecesA = piecesOf(a);
    const std::vector<Piece> piecesB = piecesOf(b);
    const auto needsSearch = [](const Piece& piece, const TopoDS_Shape& whole) {
        return piece.isFreeForm() && (piece.isFace() || whole.ShapeType() == TopAbs_EDGE);
    };
    std::vector<Grid> gridsB;
    gridsB.reserve(piecesB.size());
    for (const Piece& piece : piecesB) {
        gridsB.push_back(gridOf(piece));
    }
    double distance = std::min(reach, best.first.Distance(best.second));
    for (const Piece& pieceA : piecesA) {
        const Grid gridA = gridOf(pieceA);
        for (std::size_t k = 0; k < piecesB.size(); ++k) {
            const Piece& pieceB = piecesB[k];
            if (stopped && stopped()) {
                return;
            }
            if (!needsSearch(pieceA, a) && !needsSearch(pieceB, b)) {
                continue;
            }
            for (Start& start : startsBetween(pieceA, gridA, pieceB, gridsB[k], distance)) {
                descend(pieceA, pieceB, start);
                if (start.distance < distance && pieceA.holds(start.a) && pieceB.holds(start.b)) {
                    distance = start.distance;
                    best = {pieceA.pointAt(start.a), pieceB.pointAt(start.b)};
                }
            }
        }
    }
}

} // namespace

std::optional<std::pair<gp_Pnt, gp_Pnt>> closestPoints(const TopoDS_Shape& a, const TopoDS_Shape& b,
                                                       const std::function<bool()>& stopped, double reach)
{
    const Handle(StopProgress) progress = new StopProgress(stopped);
    const BRepExtrema_DistShapeShape extrema(a, b, Extrema_ExtFlag_MIN, Extrema_ExtAlgo_Grad, progress->Start());
    if (!extrema.IsDone() || extrema.NbSolution() == 0) {
        return std::nullopt;
    }
    Ends best{extrema.PointOnShape1(1), extrema.PointOnShape2(1)};
    const bool apart = best.first.Distance(best.second) > Precision::Confusion();
    if (apart && (isFreeForm(a) || isFreeForm(b))) {
        searchFromSamples(a, b, stopped, reach, best);
    }
    return best;
}

} // namespace kalve137::geometry
