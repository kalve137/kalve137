// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/measure.h"

#include "geometry/closest_points.h"
#include "geometry/modeling.h"
#include "geometry/shape_lock.h"
#include "geometry/shapes.h"
#include "geometry/topology.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepTopAdaptor_FClass2d.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <BndLib_Add2dCurve.hxx>
#include <Bnd_Box.hxx>
#include <Bnd_Box2d.hxx>
#include <ElCLib.hxx>
#include <ElSLib.hxx>
#include <Geom2d_Curve.hxx>
#include <NCollection_Map.hxx>
#include <OSD_Parallel.hxx>
#include <Precision.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax3.hxx>
#include <gp_Circ.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Sphere.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <numeric>
#include <ranges>
#include <utility>

namespace kalve137::geometry {

namespace {

constexpr double kSameSpot = 1e-9;
constexpr double kZeroLength = 0.0005;
constexpr double kZeroAngle = 0.005 * std::numbers::pi / 180.0;
constexpr double kTurnTolerance = 1e-3;
constexpr double kMeeting = 0.01;
constexpr double kPastShare = 0.25;
constexpr double kOnBorder = 1e-4;
constexpr int kSpots = 16;

enum class Form { Point, Line, Round, Plane, Free };

struct Range {
    double low = 0.0;
    double high = 0.0;

    double middle() const { return (low + high) / 2.0; }
    double width() const { return high - low; }
};

struct Item {
    TopoDS_Shape shape;
    TopoDS_Shape whole;
    MeasuredThing thing = MeasuredThing::Face;
    Form form = Form::Free;
    gp_Ax1 axis;
    Range along;
    gp_Ax3 frame;
    Range turn;
    std::vector<Range> otherTurns;
    std::optional<double> radius;
    std::optional<bool> hollow;
    Range height;

    gp_Pnt at(double distance) const { return axis.Location().Translated(gp_Vec(axis.Direction()) * distance); }
    gp_Pnt middle() const { return at(along.middle()); }
    gp_Dir outward(double angle) const
    {
        return gp_Dir(gp_Vec(frame.XDirection()) * std::cos(angle) + gp_Vec(frame.YDirection()) * std::sin(angle));
    }
};

gp_Pnt moved(const gp_Pnt& point, const gp_Dir& direction, double distance)
{
    return point.Translated(gp_Vec(direction) * distance);
}

double turnOf(const Item& round)
{
    return std::accumulate(round.otherTurns.begin(), round.otherTurns.end(), round.turn.width(),
                           [](double sum, const Range& other) { return sum + other.width(); });
}

void countAsRound(Item& item)
{
    if (turnOf(item) < std::numbers::pi - kTurnTolerance) {
        return;
    }
    item.form = Form::Round;
    item.height = item.along;
    if (item.shape.ShapeType() == TopAbs_EDGE) {
        item.thing = MeasuredThing::Circle;
    } else {
        item.thing = item.hollow.value_or(false) ? MeasuredThing::Hole : MeasuredThing::Cylinder;
    }
}

Item edgeItem(const TopoDS_Edge& edge)
{
    Item item;
    item.shape = edge;
    item.whole = edge;
    item.thing = MeasuredThing::Edge;
    if (const std::optional<gp_Ax1> line = lineAlong(edge)) {
        item.form = Form::Line;
        item.axis = *line;
        item.along = {0.0, length(edge)};
        return item;
    }
    const BRepAdaptor_Curve curve(edge);
    if (curve.GetType() != GeomAbs_Circle) {
        return item;
    }
    const gp_Circ circle = curve.Circle();
    item.axis = circle.Axis();
    item.frame = gp_Ax3(circle.Position());
    item.turn = {curve.FirstParameter(), curve.LastParameter()};
    item.radius = circle.Radius();
    countAsRound(item);
    return item;
}

struct Extent {
    Range u;
    Range v;
};

Extent extentOf(const TopoDS_Face& face, const BRepAdaptor_Surface& surface)
{
    Bnd_Box2d box;
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        double first = 0.0;
        double last = 0.0;
        const Handle(Geom2d_Curve) curve = BRep_Tool::CurveOnSurface(TopoDS::Edge(it.Current()), face, first, last);
        if (!curve.IsNull()) {
            BndLib_Add2dCurve::AddOptimal(curve, first, last, 0.0, box);
        }
    }
    if (box.IsVoid()) {
        return {{surface.FirstUParameter(), surface.LastUParameter()},
                {surface.FirstVParameter(), surface.LastVParameter()}};
    }
    box.SetGap(0.0);
    Extent extent;
    box.Get(extent.u.low, extent.v.low, extent.u.high, extent.v.high);
    return extent;
}

Item faceItem(const TopoDS_Face& face)
{
    Item item;
    item.shape = face;
    item.whole = face;
    if (const std::optional<gp_Ax3> plane = planarFrame(face)) {
        item.form = Form::Plane;
        item.axis = plane->Axis();
        return item;
    }
    const BRepAdaptor_Surface surface(face);
    if (surface.GetType() == GeomAbs_Sphere) {
        const gp_Sphere sphere = surface.Sphere();
        item.frame = sphere.Position();
        item.axis = item.frame.Axis();
        item.turn = {surface.FirstUParameter(), surface.LastUParameter()};
        item.radius = sphere.Radius();
    } else if (surface.GetType() == GeomAbs_Cylinder) {
        const gp_Cylinder cylinder = surface.Cylinder();
        item.frame = cylinder.Position();
        item.axis = item.frame.Axis();
        const Extent extent = extentOf(face, surface);
        item.along = extent.v;
        item.turn = extent.u;
        item.radius = cylinder.Radius();
        item.hollow = isHollow(face);
        countAsRound(item);
    }
    return item;
}

double alongAxis(const gp_Ax1& axis, const gp_Pnt& point)
{
    return gp_Vec(axis.Location(), point).Dot(gp_Vec(axis.Direction()));
}

Range rangeOn(const gp_Ax1& axis, const Item& round, const Range& range)
{
    const auto [low, high] = std::minmax({alongAxis(axis, round.at(range.low)), alongAxis(axis, round.at(range.high))});
    return {low, high};
}

bool holds(const TopoDS_Shape& shape, const TopoDS_Shape& part)
{
    for (TopExp_Explorer it(shape, part.ShapeType()); it.More(); it.Next()) {
        if (it.Current().IsSame(part)) {
            return true;
        }
    }
    return false;
}

bool sharesBorder(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    const TopAbs_ShapeEnum border = a.ShapeType() == TopAbs_FACE ? TopAbs_EDGE : TopAbs_VERTEX;
    for (TopExp_Explorer it(a, border); it.More(); it.Next()) {
        if (holds(b, it.Current())) {
            return true;
        }
    }
    return false;
}

bool isSameRound(const Item& item, const TopoDS_Shape& other)
{
    gp_Ax1 axis;
    double radius = 0.0;
    if (other.ShapeType() == TopAbs_EDGE) {
        const BRepAdaptor_Curve curve(TopoDS::Edge(other));
        if (curve.GetType() != GeomAbs_Circle || curve.Circle().Location().Distance(item.middle()) >= kZeroLength) {
            return false;
        }
        axis = curve.Circle().Axis();
        radius = curve.Circle().Radius();
    } else {
        const BRepAdaptor_Surface surface(TopoDS::Face(other), false);
        if (surface.GetType() != GeomAbs_Cylinder) {
            return false;
        }
        axis = surface.Cylinder().Axis();
        radius = surface.Cylinder().Radius();
    }
    return std::abs(radius - *item.radius) < kZeroLength &&
           axis.Direction().IsParallel(item.axis.Direction(), kZeroAngle) &&
           gp_Lin(item.axis).Distance(axis.Location()) < kZeroLength;
}

double angleAt(const Item& round, const gp_Dir& out)
{
    const gp_Vec direction(out);
    return std::atan2(direction.Dot(gp_Vec(round.frame.YDirection())), direction.Dot(gp_Vec(round.frame.XDirection())));
}

void joinOtherParts(Item& item, const TopoDS_Shape& body)
{
    const bool complete = item.turn.width() >= 2.0 * std::numbers::pi - kTurnTolerance;
    if (body.IsNull() || complete) {
        return;
    }
    std::vector<TopoDS_Shape> others;
    for (TopExp_Explorer it(body, item.shape.ShapeType()); it.More(); it.Next()) {
        const TopoDS_Shape& other = it.Current();
        const auto same = [&](const TopoDS_Shape& known) { return known.IsSame(other); };
        if (!same(item.shape) && isSameRound(item, other) && std::ranges::none_of(others, same)) {
            others.push_back(other);
        }
    }
    std::vector<TopoDS_Shape> parts{item.shape};
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const TopoDS_Shape part = parts[i];
        const auto [first, last] = std::ranges::stable_partition(
            others, [&](const TopoDS_Shape& other) { return !sharesBorder(part, other); });
        parts.insert(parts.end(), first, last);
        others.erase(first, last);
    }
    if (parts.size() == 1) {
        return;
    }
    TopoDS_Compound whole;
    BRep_Builder().MakeCompound(whole);
    BRep_Builder().Add(whole, item.shape);
    for (const TopoDS_Shape& shape : parts | std::views::drop(1)) {
        BRep_Builder().Add(whole, shape);
        const Item part =
            shape.ShapeType() == TopAbs_EDGE ? edgeItem(TopoDS::Edge(shape)) : faceItem(TopoDS::Face(shape));
        const double middle = angleAt(item, part.outward(part.turn.middle()));
        item.otherTurns.push_back({middle - part.turn.width() / 2.0, middle + part.turn.width() / 2.0});
        const Range along = rangeOn(item.axis, part, part.along);
        item.along = {std::min(item.along.low, along.low), std::max(item.along.high, along.high)};
    }
    item.whole = whole;
    countAsRound(item);
}

void findWall(Item& rim, const TopoDS_Shape& body)
{
    for (TopExp_Explorer it(body, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face& face = TopoDS::Face(it.Current());
        const BRepAdaptor_Surface surface(face, false);
        if (surface.GetType() != GeomAbs_Cylinder ||
            std::abs(surface.Cylinder().Radius() - *rim.radius) >= kZeroLength || !holds(face, rim.shape)) {
            continue;
        }
        const Item wall = faceItem(face);
        rim.hollow = wall.hollow;
        rim.height = rangeOn(rim.axis, wall, wall.along);
        return;
    }
}

std::optional<Item> itemOf(const MeasuredPick& pick)
{
    const TopoDS_Shape& shape = pick.shape;
    if (shape.IsNull()) {
        return std::nullopt;
    }
    switch (shape.ShapeType()) {
    case TopAbs_VERTEX: {
        Item item;
        item.shape = shape;
        item.whole = shape;
        item.thing = MeasuredThing::Vertex;
        item.form = Form::Point;
        item.axis.SetLocation(BRep_Tool::Pnt(TopoDS::Vertex(shape)));
        return item;
    }
    case TopAbs_EDGE: {
        Item item = edgeItem(TopoDS::Edge(shape));
        if (item.radius) {
            joinOtherParts(item, pick.body);
        }
        if (item.form == Form::Round && !pick.body.IsNull()) {
            findWall(item, pick.body);
        }
        return item;
    }
    case TopAbs_FACE: {
        Item item = faceItem(TopoDS::Face(shape));
        if (item.hollow) {
            joinOtherParts(item, pick.body);
        }
        return item;
    }
    case TopAbs_COMPOUND:
    case TopAbs_COMPSOLID:
    case TopAbs_SOLID:
    case TopAbs_SHELL:
    case TopAbs_WIRE:
    case TopAbs_SHAPE:
        return std::nullopt;
    }
    return std::nullopt;
}

bool isFinite(const gp_Pnt& point)
{
    return std::isfinite(point.X()) && std::isfinite(point.Y()) && std::isfinite(point.Z());
}

void add(Measured& m, MeasuredRow row, double value, const std::optional<StraightSpan>& span = std::nullopt)
{
    if (!m.main) {
        m.main = row;
    }
    if (!std::isfinite(value) || (span && (!isFinite(span->from) || !isFinite(span->to)))) {
        m.failed.push_back(row);
        return;
    }
    m.rows.push_back({.row = row, .value = value, .span = span});
}

void addSpan(Measured& m, MeasuredRow row, const StraightSpan& span)
{
    add(m, row, span.from.Distance(span.to), span);
}

void addClosest(Measured& m, const std::optional<StraightSpan>& closest)
{
    if (!closest) {
        if (!m.main) {
            m.main = MeasuredRow::Closest;
        }
        m.failed.push_back(MeasuredRow::Closest);
        return;
    }
    const double value = closest->from.Distance(closest->to);
    const bool repeated = std::ranges::any_of(m.rows, [&](const MeasuredValue& other) {
        return (other.row == m.main || other.row == MeasuredRow::Gap) && unitOf(other.row) == MeasuredUnit::Length &&
               std::abs(other.value - value) < kZeroLength;
    });
    addSpan(m, MeasuredRow::Closest, *closest);
    if (!m.rows.empty() && m.rows.back().row == MeasuredRow::Closest) {
        m.rows.back().repeated = repeated;
    }
}

void addDeltas(Measured& m, const StraightSpan& span)
{
    const gp_Vec delta(span.from, span.to);
    const gp_Pnt afterX(span.to.X(), span.from.Y(), span.from.Z());
    const gp_Pnt afterY(span.to.X(), span.to.Y(), span.from.Z());
    add(m, MeasuredRow::DeltaX, delta.X(), StraightSpan{span.from, afterX});
    add(m, MeasuredRow::DeltaY, delta.Y(), StraightSpan{afterX, afterY});
    add(m, MeasuredRow::DeltaZ, delta.Z(), StraightSpan{afterY, span.to});
}

void addSize(Measured& m, MeasuredRow diameter, MeasuredRow radius, const Item& item)
{
    if (!item.radius) {
        return;
    }
    const gp_Pnt center = item.middle();
    const gp_Dir out = item.outward(item.turn.middle());
    const gp_Pnt rim = moved(center, out, *item.radius);
    if (item.form == Form::Round) {
        addSpan(m, diameter, {moved(center, out, -*item.radius), rim});
    } else {
        addSpan(m, radius, {center, rim});
    }
}

void addSizes(Measured& m, const Item& a, const Item& b)
{
    addSize(m, MeasuredRow::FirstDiameter, MeasuredRow::FirstRadius, a);
    addSize(m, MeasuredRow::SecondDiameter, MeasuredRow::SecondRadius, b);
}

void addAngles(Measured& m, double angle)
{
    const double degrees = angle * 180.0 / std::numbers::pi;
    add(m, MeasuredRow::Angle, degrees);
    add(m, MeasuredRow::OtherAngle, 180.0 - degrees);
}

gp_Pnt footOnLine(const gp_Pnt& point, const gp_Ax1& line)
{
    return moved(line.Location(), line.Direction(), gp_Vec(line.Location(), point).Dot(gp_Vec(line.Direction())));
}

gp_Pnt footOnPlane(const gp_Pnt& point, const gp_Ax1& normal)
{
    return moved(point, normal.Direction(), gp_Vec(point, normal.Location()).Dot(gp_Vec(normal.Direction())));
}

std::pair<double, double> nearestAlong(const gp_Ax1& a, const gp_Ax1& b)
{
    const gp_Vec da(a.Direction());
    const gp_Vec db(b.Direction());
    const gp_Vec between(a.Location(), b.Location());
    const double cosine = da.Dot(db);
    const double onB = (cosine * between.Dot(da) - between.Dot(db)) / da.CrossSquareMagnitude(db);
    return {between.Dot(da) + cosine * onB, onB};
}

double meetingTolerance(const Item& a, const Item& b)
{
    return std::max(kMeeting,
                    BRep_Tool::MaxTolerance(a.shape, TopAbs_VERTEX) + BRep_Tool::MaxTolerance(b.shape, TopAbs_VERTEX));
}

std::optional<gp_Dir> sideOf(const Range& range, const gp_Dir& direction, double slack)
{
    const double past = std::min(-range.low, range.high);
    if (past > std::min(slack, kPastShare * (range.high - range.low))) {
        return std::nullopt;
    }
    return range.middle() >= 0.0 ? direction : direction.Reversed();
}

std::optional<gp_Dir> sideOf(const Item& line, double spot, double slack)
{
    return sideOf(Range{line.along.low - spot, line.along.high - spot}, line.axis.Direction(), slack);
}

std::optional<gp_Dir> sideOf(const TopoDS_Shape& face, const gp_Pnt& spot, const gp_Dir& direction, double slack)
{
    gp_Trsf toSpot;
    toSpot.SetTransformation(gp_Ax3(spot, direction));
    Bnd_Box box;
    BRepBndLib::AddOptimal(face.Moved(TopLoc_Location(toSpot)), box, false, false);
    if (box.IsVoid()) {
        return std::nullopt;
    }
    return sideOf(Range{box.CornerMin().Z(), box.CornerMax().Z()}, direction, slack);
}

std::optional<gp_Dir> sideAt(const TopoDS_Shape& face, const gp_Pnt& spot, const gp_Dir& direction, double slack)
{
    const auto stateAt = [&](double distance) {
        return BRepClass_FaceClassifier(TopoDS::Face(face), moved(spot, direction, distance), kOnBorder).State();
    };
    const bool forward = stateAt(2.0 * slack) == TopAbs_IN;
    const bool backward = stateAt(-2.0 * slack) == TopAbs_IN;
    if (forward == backward) {
        return sideOf(face, spot, direction, slack);
    }
    return forward ? direction : direction.Reversed();
}

double smallerAngle(const gp_Dir& a, const gp_Dir& b)
{
    const double angle = a.Angle(b);
    return std::min(angle, std::numbers::pi - angle);
}

double opening(const std::optional<gp_Dir>& sideA, const std::optional<gp_Dir>& sideB, const gp_Dir& a, const gp_Dir& b)
{
    return sideA && sideB ? sideA->Angle(*sideB) : smallerAngle(a, b);
}

double angleOfLines(const Item& a, const Item& b)
{
    const gp_Dir& da = a.axis.Direction();
    const gp_Dir& db = b.axis.Direction();
    const auto [onA, onB] = nearestAlong(a.axis, b.axis);
    const double tolerance = meetingTolerance(a, b);
    if (a.at(onA).Distance(b.at(onB)) > tolerance) {
        return smallerAngle(da, db);
    }
    const double slack = tolerance / gp_Vec(da).CrossMagnitude(gp_Vec(db));
    return opening(sideOf(a, onA, slack), sideOf(b, onB, slack), da, db);
}

double angleToPlane(const Item& line, const Item& plane)
{
    const gp_Dir& direction = line.axis.Direction();
    const gp_Vec normal(plane.axis.Direction());
    const double rise = gp_Vec(direction).Dot(normal);
    const gp_Vec flat = gp_Vec(direction) - normal * rise;
    if (flat.Magnitude() < kZeroAngle) {
        return std::numbers::pi / 2.0;
    }
    const gp_Dir across(flat);
    if (line.form == Form::Round) {
        return smallerAngle(direction, across);
    }
    const double spot = gp_Vec(line.axis.Location(), plane.axis.Location()).Dot(normal) / rise;
    const double slack = meetingTolerance(line, plane) / std::abs(rise);
    return opening(sideOf(line, spot, slack), sideAt(plane.shape, line.at(spot), across, slack), direction, across);
}

struct Border {
    gp_Pnt from;
    gp_Pnt to;
    bool forward = false;
};

std::vector<Border> bordersAlong(const TopoDS_Shape& face, const gp_Ax1& fold, const gp_Dir& across, double slack)
{
    const BRepAdaptor_Surface surface(TopoDS::Face(face));
    gp_Pnt point;
    gp_Vec du;
    gp_Vec dv;
    surface.D1((surface.FirstUParameter() + surface.LastUParameter()) / 2.0,
               (surface.FirstVParameter() + surface.LastVParameter()) / 2.0, point, du, dv);
    const gp_Vec natural = du.Crossed(dv);
    const gp_Lin line(fold);
    std::vector<Border> borders;
    for (TopExp_Explorer it(face.Oriented(TopAbs_FORWARD), TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
        const bool reversed = edge.Orientation() == TopAbs_REVERSED;
        if ((!reversed && edge.Orientation() != TopAbs_FORWARD) || !BRep_Tool::IsGeometric(edge)) {
            continue;
        }
        const BRepAdaptor_Curve curve(edge);
        const double first = curve.FirstParameter();
        const double last = curve.LastParameter();
        const gp_Pnt start = curve.Value(first);
        const gp_Pnt end = curve.Value(last);
        const bool along = start.Distance(end) > kZeroLength && line.Distance(start) <= slack &&
                           line.Distance(end) <= slack && line.Distance(curve.Value((first + last) / 2.0)) <= slack;
        if (along) {
            const gp_Vec inward = natural.Crossed(reversed ? gp_Vec(end, start) : gp_Vec(start, end));
            borders.push_back({start, end, inward.Dot(gp_Vec(across)) > 0.0});
        }
    }
    return borders;
}

bool meet(const Border& a, const Border& b, double tolerance)
{
    const gp_Lin line(a.from, gp_Dir(gp_Vec(a.from, a.to)));
    const auto along = [&](const gp_Pnt& point) { return ElCLib::Parameter(line, point); };
    const auto [low, high] = std::minmax({along(b.from), along(b.to)});
    const double from = std::max(0.0, low);
    const double to = std::min(a.from.Distance(a.to), high);
    if (to - from <= kZeroLength) {
        return false;
    }
    return gp_Lin(b.from, gp_Dir(gp_Vec(b.from, b.to))).Distance(ElCLib::Value((from + to) / 2.0, line)) <= tolerance;
}

double angleOfPlanes(const Item& a, const Item& b)
{
    const gp_Dir& na = a.axis.Direction();
    const gp_Dir& nb = b.axis.Direction();
    const gp_Dir fold = na.Crossed(nb);
    const gp_Dir acrossA = fold.Crossed(na);
    const gp_Dir acrossB = fold.Crossed(nb);
    const double toFold =
        gp_Vec(a.axis.Location(), b.axis.Location()).Dot(gp_Vec(nb)) / gp_Vec(acrossA).Dot(gp_Vec(nb));
    const gp_Pnt spot = moved(a.axis.Location(), acrossA, toFold);
    const double tolerance = meetingTolerance(a, b);
    const double slack = tolerance / gp_Vec(na).CrossMagnitude(gp_Vec(nb));
    const gp_Ax1 foldLine(spot, fold);

    bool sameWay = false;
    bool otherWay = false;
    const std::vector<Border> bordersB = bordersAlong(b.shape, foldLine, acrossB, slack);
    for (const Border& borderA : bordersAlong(a.shape, foldLine, acrossA, slack)) {
        for (const Border& borderB : bordersB) {
            if (meet(borderA, borderB, tolerance)) {
                (borderA.forward == borderB.forward ? sameWay : otherWay) = true;
            }
        }
    }
    if (sameWay && otherWay) {
        return smallerAngle(acrossA, acrossB);
    }
    if (sameWay || otherWay) {
        return acrossA.Angle(sameWay ? acrossB : acrossB.Reversed());
    }
    return opening(sideOf(a.shape, spot, acrossA, slack), sideOf(b.shape, spot, acrossB, slack), acrossA, acrossB);
}

bool reaches(const Item& round, const gp_Dir& direction)
{
    const double angle = angleAt(round, direction);
    const auto covers = [&](const Range& turn) {
        constexpr double kTurn = 2.0 * std::numbers::pi;
        const double past = std::fmod(std::fmod(angle - turn.low, kTurn) + kTurn, kTurn);
        return past <= turn.width() + kTurnTolerance || past >= kTurn - kTurnTolerance;
    };
    return covers(round.turn) || std::ranges::any_of(round.otherTurns, covers);
}

gp_Dir towards(const Item& round, const StraightSpan& fromCenter)
{
    return fromCenter.from.Distance(fromCenter.to) > kSameSpot ? gp_Dir(gp_Vec(fromCenter.from, fromCenter.to))
                                                               : round.outward(round.turn.middle());
}

void addGapBeside(Measured& m, const Item& round, const StraightSpan& fromCenter, bool roundFirst)
{
    const gp_Dir out = towards(round, fromCenter);
    if (!reaches(round, out)) {
        return;
    }
    const gp_Pnt rim = moved(fromCenter.from, out, *round.radius);
    add(m, MeasuredRow::Gap, fromCenter.from.Distance(fromCenter.to) - *round.radius,
        roundFirst ? StraightSpan{rim, fromCenter.to} : StraightSpan{fromCenter.to, rim});
}

gp_Dir outwardOfBoth(const Item& a, const Item& b)
{
    const gp_Dir out = a.outward(a.turn.middle());
    const gp_Dir other = b.outward(b.turn.middle());
    return !reaches(b, out) && reaches(a, other) ? other : out;
}

struct Fit {
    MeasuredRow row;
    double value = 0.0;
    StraightSpan span;
};

std::optional<Fit> holeAndPin(const Item& a, const Item& b, const StraightSpan& centers, bool sameBody)
{
    const bool holeFirst = *a.hollow;
    const bool material = sameBody && (holeFirst ? *b.radius > *a.radius : *a.radius > *b.radius);
    const MeasuredRow row = material ? MeasuredRow::Wall : MeasuredRow::SmallestClearance;
    if (holeFirst == material) {
        std::optional<Fit> fit = holeAndPin(b, a, {centers.to, centers.from}, sameBody);
        if (fit) {
            std::swap(fit->span.from, fit->span.to);
        }
        return fit;
    }
    gp_Dir out = towards(a, centers);
    if (!reaches(a, out) || !reaches(b, out)) {
        if (centers.from.Distance(centers.to) >= kZeroLength) {
            return std::nullopt;
        }
        out = outwardOfBoth(a, b);
    }
    const StraightSpan span{moved(centers.from, out, *a.radius), moved(centers.to, out, *b.radius)};
    return Fit{row, gp_Vec(span.to, span.from).Dot(gp_Vec(out)), span};
}

bool sideBySide(const Item& a, const Item& b)
{
    const Range other = rangeOn(a.axis, b, b.height);
    return std::max(a.height.low, other.low) <= std::min(a.height.high, other.high) + kZeroLength;
}

std::optional<Fit> fitOf(const Item& a, const Item& b, const StraightSpan& centers, bool sameBody)
{
    const double offset = centers.from.Distance(centers.to);
    const double ra = *a.radius;
    const double rb = *b.radius;
    const double step = std::abs(ra - rb);
    if (offset < ra + rb) {
        if (a.hollow && b.hollow && *a.hollow != *b.hollow && (!sameBody || sideBySide(a, b))) {
            return holeAndPin(a, b, centers, sameBody);
        }
        if (offset <= kMeeting && step >= kZeroLength) {
            const gp_Dir out = outwardOfBoth(a, b);
            return Fit{MeasuredRow::Step, step, {moved(centers.from, out, ra), moved(centers.from, out, rb)}};
        }
        if (offset <= std::max(step, kMeeting)) {
            return std::nullopt;
        }
    }
    const gp_Dir toB = towards(a, centers);
    if (!reaches(a, toB) || !reaches(b, toB.Reversed())) {
        return std::nullopt;
    }
    return Fit{MeasuredRow::Gap, offset - ra - rb, {moved(centers.from, toB, ra), moved(centers.to, toB, -rb)}};
}

void measureRounds(Measured& m, const Item& a, const Item& b, const std::optional<StraightSpan>& closest, bool sameBody)
{
    if (!a.axis.Direction().IsParallel(b.axis.Direction(), kZeroAngle)) {
        addAngles(m, smallerAngle(a.axis.Direction(), b.axis.Direction()));
        addClosest(m, closest);
        return;
    }
    const gp_Pnt center = a.middle();
    const StraightSpan centers{center, footOnLine(center, b.axis)};
    const bool onAxis = centers.from.Distance(centers.to) < kZeroLength;
    const std::optional<Fit> fit = fitOf(a, b, centers, sameBody);
    const bool pinInHole = fit && fit->row == MeasuredRow::SmallestClearance;
    const bool fitFirst = fit && (onAxis || pinInHole);
    if (fitFirst) {
        add(m, fit->row, fit->value, fit->span);
    }
    if (pinInHole) {
        add(m, MeasuredRow::DiameterDifference, 2.0 * (*a.hollow ? *a.radius - *b.radius : *b.radius - *a.radius));
    }
    const bool closestFirst = onAxis && !fit;
    if (closestFirst) {
        addClosest(m, closest);
    }
    addSpan(m, MeasuredRow::CenterToCenter, centers);
    if (fit && !fitFirst) {
        add(m, fit->row, fit->value, fit->span);
    }
    if (!closestFirst) {
        addClosest(m, closest);
    }
    if (m.main == MeasuredRow::CenterToCenter) {
        addDeltas(m, centers);
    }
    addSizes(m, a, b);
}

void measureFromPoint(Measured& m, const Item& a, const Item& b, const std::optional<StraightSpan>& closest)
{
    const gp_Pnt point = a.axis.Location();
    if (b.form == Form::Round) {
        const gp_Pnt foot = footOnLine(point, b.axis);
        m.toAxis = b.thing == MeasuredThing::Circle && foot.Distance(b.middle()) >= kZeroLength;
        addSpan(m, MeasuredRow::ToCenter, {point, foot});
        addClosest(m, closest);
        return;
    }
    const gp_Pnt other = b.form == Form::Point  ? b.axis.Location()
                         : b.form == Form::Line ? footOnLine(point, b.axis)
                                                : footOnPlane(point, b.axis);
    const StraightSpan span{point, other};
    addSpan(m, MeasuredRow::Distance, span);
    addClosest(m, closest);
    addDeltas(m, span);
}

void measureFromLine(Measured& m, const Item& a, const Item& b, const std::optional<StraightSpan>& closest)
{
    const gp_Dir& direction = a.axis.Direction();
    const gp_Dir& other = b.axis.Direction();
    const gp_Pnt start = closest ? closest->from : a.middle();
    if (b.form == Form::Plane) {
        m.parallel = direction.IsNormal(other, kZeroAngle);
        if (m.parallel) {
            addSpan(m, MeasuredRow::Distance, {start, footOnPlane(start, b.axis)});
        } else {
            addAngles(m, angleToPlane(a, b));
        }
        addClosest(m, closest);
        return;
    }
    const bool parallel = direction.IsParallel(other, kZeroAngle);
    if (b.form == Form::Round) {
        if (!parallel && !direction.IsNormal(other, kZeroAngle)) {
            addAngles(m, smallerAngle(direction, other));
            addClosest(m, closest);
            return;
        }
        StraightSpan span{footOnLine(b.middle(), a.axis), b.middle()};
        if (!parallel) {
            const auto [onLine, onAxis] = nearestAlong(a.axis, b.axis);
            span = {a.at(onLine), b.at(onAxis)};
        }
        addSpan(m, MeasuredRow::ToCenter, span);
        addGapBeside(m, b, {span.to, span.from}, false);
        addClosest(m, closest);
        return;
    }
    m.parallel = parallel;
    if (!parallel) {
        addAngles(m, angleOfLines(a, b));
        addClosest(m, closest);
        return;
    }
    const StraightSpan span{start, footOnLine(start, b.axis)};
    addSpan(m, MeasuredRow::Distance, span);
    addClosest(m, closest);
    addDeltas(m, span);
}

void measureToPlane(Measured& m, const Item& round, const Item& plane, const std::optional<StraightSpan>& closest)
{
    const gp_Dir& axis = round.axis.Direction();
    const gp_Dir& normal = plane.axis.Direction();
    const gp_Pnt center = round.middle();
    const StraightSpan toPlane{center, footOnPlane(center, plane.axis)};
    if (axis.IsNormal(normal, kZeroAngle)) {
        addSpan(m, MeasuredRow::ToCenter, toPlane);
        addGapBeside(m, round, toPlane, true);
        addClosest(m, closest);
        return;
    }
    if (!axis.IsParallel(normal, kZeroAngle)) {
        addAngles(m, angleToPlane(round, plane));
        addClosest(m, closest);
        return;
    }
    if (round.thing == MeasuredThing::Circle) {
        addSpan(m, MeasuredRow::Height, toPlane);
    }
    addClosest(m, closest);
    addSize(m, MeasuredRow::FirstDiameter, MeasuredRow::FirstRadius, round);
}

void measurePlanes(Measured& m, const Item& a, const Item& b, const std::optional<StraightSpan>& closest)
{
    m.parallel = a.axis.Direction().IsParallel(b.axis.Direction(), kZeroAngle);
    if (m.parallel) {
        const gp_Pnt start = closest ? closest->from : facePoint(TopoDS::Face(a.shape));
        addSpan(m, MeasuredRow::Distance, {start, footOnPlane(start, b.axis)});
    } else {
        addAngles(m, angleOfPlanes(a, b));
    }
    addClosest(m, closest);
}

std::optional<gp_Pnt> sharedCorner(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> corners;
    for (TopExp_Explorer it(a, TopAbs_VERTEX); it.More(); it.Next()) {
        corners.Add(it.Current());
    }
    for (TopExp_Explorer it(b, TopAbs_VERTEX); it.More(); it.Next()) {
        if (corners.Contains(it.Current())) {
            return BRep_Tool::Pnt(TopoDS::Vertex(it.Current()));
        }
    }
    return std::nullopt;
}

class FlatFace {
public:
    explicit FlatFace(const TopoDS_Shape& face)
        : m_surface(TopoDS::Face(face)), m_border(TopoDS::Face(face), Precision::Confusion())
    {}

    bool holds(const gp_Pnt& point) const
    {
        double u = 0.0;
        double v = 0.0;
        ElSLib::Parameters(m_surface.Plane(), point, u, v);
        return m_border.Perform(gp_Pnt2d(u, v)) != TopAbs_OUT;
    }

    gp_Pnt at(double alongU, double alongV) const
    {
        return m_surface.Value(std::lerp(m_surface.FirstUParameter(), m_surface.LastUParameter(), alongU),
                               std::lerp(m_surface.FirstVParameter(), m_surface.LastVParameter(), alongV));
    }

private:
    BRepAdaptor_Surface m_surface;
    BRepTopAdaptor_FClass2d m_border;
};

bool boxesMeetAcross(const Item& a, const Item& b)
{
    Bnd_Box boxA;
    Bnd_Box boxB;
    BRepBndLib::Add(a.shape, boxA, false);
    BRepBndLib::Add(b.shape, boxB, false);
    const gp_Pnt spot = b.axis.Location();
    gp_Trsf across;
    across.SetTranslation(gp_Vec(spot, footOnPlane(spot, a.axis)));
    return !boxA.IsOut(boxB.Transformed(across));
}

std::optional<StraightSpan> squareAcross(const Item& a, const Item& b)
{
    if (!boxesMeetAcross(a, b)) {
        return std::nullopt;
    }
    const FlatFace onA(a.shape);
    const FlatFace onB(b.shape);
    for (TopExp_Explorer it(a.shape, TopAbs_VERTEX); it.More(); it.Next()) {
        const gp_Pnt corner = BRep_Tool::Pnt(TopoDS::Vertex(it.Current()));
        const gp_Pnt foot = footOnPlane(corner, b.axis);
        if (onB.holds(foot)) {
            return StraightSpan{corner, foot};
        }
    }
    for (TopExp_Explorer it(b.shape, TopAbs_VERTEX); it.More(); it.Next()) {
        const gp_Pnt corner = BRep_Tool::Pnt(TopoDS::Vertex(it.Current()));
        const gp_Pnt foot = footOnPlane(corner, a.axis);
        if (onA.holds(foot)) {
            return StraightSpan{foot, corner};
        }
    }
    for (int i = 0; i <= kSpots; ++i) {
        for (int j = 0; j <= kSpots; ++j) {
            const gp_Pnt spot = onA.at(i / double{kSpots}, j / double{kSpots});
            const gp_Pnt foot = footOnPlane(spot, b.axis);
            if (onA.holds(spot) && onB.holds(foot)) {
                return StraightSpan{spot, foot};
            }
        }
    }
    return std::nullopt;
}

std::optional<StraightSpan> closestOf(const Item& a, const Item& b, const std::function<bool()>& stopped)
{
    if (const std::optional<gp_Pnt> corner = sharedCorner(a.whole, b.whole)) {
        return StraightSpan{*corner, *corner};
    }
    if (a.form == Form::Plane && b.form == Form::Plane &&
        a.axis.Direction().IsParallel(b.axis.Direction(), kSameSpot)) {
        if (const std::optional<StraightSpan> across = squareAcross(a, b)) {
            return across;
        }
    }
    try {
        const auto ends = closestPoints(a.whole, b.whole, stopped);
        return ends ? std::optional(StraightSpan{ends->first, ends->second}) : std::nullopt;
    } catch (const Standard_Failure&) {
        return std::nullopt;
    }
}

void measureInOrder(Measured& m, const Item& a, const Item& b, bool sameBody, const std::function<bool()>& stopped)
{
    const std::optional<StraightSpan> closest = closestOf(a, b, stopped);
    if (b.form == Form::Free) {
        addClosest(m, closest);
        addSizes(m, a, b);
        return;
    }
    switch (a.form) {
    case Form::Point:
        measureFromPoint(m, a, b, closest);
        break;
    case Form::Line:
        measureFromLine(m, a, b, closest);
        break;
    case Form::Round:
        if (b.form == Form::Round) {
            measureRounds(m, a, b, closest, sameBody);
        } else {
            measureToPlane(m, a, b, closest);
        }
        break;
    case Form::Plane:
        measurePlanes(m, a, b, closest);
        break;
    case Form::Free:
        break;
    }
}

MeasuredRow ofOther(MeasuredRow row)
{
    switch (row) {
    case MeasuredRow::FirstDiameter:
        return MeasuredRow::SecondDiameter;
    case MeasuredRow::SecondDiameter:
        return MeasuredRow::FirstDiameter;
    case MeasuredRow::FirstRadius:
        return MeasuredRow::SecondRadius;
    case MeasuredRow::SecondRadius:
        return MeasuredRow::FirstRadius;
    default:
        return row;
    }
}

void swapPicks(Measured& m)
{
    for (MeasuredValue& value : m.rows) {
        value.row = ofOther(value.row);
        if (isDelta(value.row)) {
            value.value = 0.0 - value.value;
        }
        if (value.span) {
            std::swap(value.span->from, value.span->to);
        }
    }
    for (MeasuredRow& row : m.failed) {
        row = ofOther(row);
    }
}

void failAll(Measured& m)
{
    m.main.reset();
    m.rows.clear();
    m.failed.clear();
    m.allFailed = true;
}

void addPoint(Measured& m, const gp_Pnt& point, const std::array<MeasuredRow, 3>& rows)
{
    add(m, rows[0], point.X());
    add(m, rows[1], point.Y());
    add(m, rows[2], point.Z());
}

void addExtent(Measured& m, const Item& item)
{
    if (item.shape.ShapeType() == TopAbs_FACE) {
        add(m, MeasuredRow::Area, area(item.shape));
    } else if (item.shape.ShapeType() == TopAbs_EDGE) {
        const std::optional<StraightSpan> ends =
            item.form == Form::Line ? std::optional(StraightSpan{item.at(item.along.low), item.at(item.along.high)})
                                    : std::nullopt;
        add(m, MeasuredRow::Length, length(item.shape), ends);
    }
}

void addRadius(Measured& m, const Item& item)
{
    const gp_Pnt center = item.middle();
    addSpan(m, MeasuredRow::Radius, {center, moved(center, item.outward(item.turn.middle()), *item.radius)});
}

void addDiameter(Measured& m, const Item& item)
{
    const gp_Pnt center = item.middle();
    const gp_Dir out = item.outward(item.turn.middle());
    addSpan(m, MeasuredRow::Diameter, {moved(center, out, -*item.radius), moved(center, out, *item.radius)});
}

void measureOne(Measured& m, const Item& item)
{
    if (item.form == Form::Point) {
        addPoint(m, item.axis.Location(), {MeasuredRow::X, MeasuredRow::Y, MeasuredRow::Z});
        return;
    }
    if (item.form == Form::Round) {
        addDiameter(m, item);
        addRadius(m, item);
        if (item.thing != MeasuredThing::Circle) {
            addSpan(m, MeasuredRow::Depth, {item.at(item.along.low), item.at(item.along.high)});
        }
        addExtent(m, item);
        addPoint(m, item.middle(), {MeasuredRow::CenterX, MeasuredRow::CenterY, MeasuredRow::CenterZ});
        return;
    }
    if (item.radius) {
        addRadius(m, item);
    }
    addExtent(m, item);
    if (item.radius) {
        addDiameter(m, item);
    }
}

Measured measurePair(const MeasuredPick& a, const MeasuredPick& b, const std::function<bool()>& stopped)
{
    Measured m;
    try {
        const std::optional<Item> first = itemOf(a);
        const std::optional<Item> second = itemOf(b);
        if (!first || !second) {
            failAll(m);
            return m;
        }
        m.things = {first->thing, second->thing};
        const bool sameBody = !a.body.IsNull() && a.body.IsSame(b.body);
        if (first->form <= second->form) {
            measureInOrder(m, *first, *second, sameBody, stopped);
        } else {
            measureInOrder(m, *second, *first, sameBody, stopped);
            swapPicks(m);
        }
    } catch (const Standard_Failure&) {
        failAll(m);
    }
    return m;
}

std::vector<MeasuredPick> ownCopies(std::vector<MeasuredPick> picks)
{
    TopoDS_Compound together;
    BRep_Builder builder;
    builder.MakeCompound(together);
    for (const MeasuredPick& pick : picks) {
        for (const TopoDS_Shape& shape : {pick.body, pick.shape}) {
            if (!shape.IsNull()) {
                builder.Add(together, shape);
            }
        }
    }
    const ShapeWriteLock lock;
    BRepBuilderAPI_Copy copier(together, true, false);
    for (MeasuredPick& pick : picks) {
        for (TopoDS_Shape* shape : {&pick.body, &pick.shape}) {
            if (!shape->IsNull()) {
                *shape = copier.ModifiedShape(*shape);
            }
        }
    }
    return picks;
}

std::optional<Bnd_Box> tightBoxUnless(const std::function<bool()>& stopped, const TopoDS_Shape& shape)
{
    std::vector<TopoDS_Shape> faces;
    for (TopExp_Explorer face(shape, TopAbs_FACE); face.More(); face.Next()) {
        faces.push_back(face.Current());
    }
    std::vector<Bnd_Box> boxes(faces.size());
    std::atomic<bool> left = false;
    OSD_Parallel::For(0, static_cast<int>(faces.size()), [&](int i) {
        if (left || (stopped && stopped())) {
            left = true;
            return;
        }
        const auto index = static_cast<std::size_t>(i);
        BRepBndLib::AddOptimal(faces[index], boxes[index], false, false);
    });
    if (left) {
        return std::nullopt;
    }
    Bnd_Box whole;
    for (const Bnd_Box& box : boxes) {
        whole.Add(box);
    }
    return whole;
}

} // namespace

const MeasuredValue* Measured::find(MeasuredRow row) const
{
    const auto found = std::ranges::find(rows, row, &MeasuredValue::row);
    return found == rows.end() ? nullptr : &*found;
}

RowState Measured::stateOf(MeasuredRow row) const
{
    if (find(row) != nullptr) {
        return RowState::Measured;
    }
    return allFailed || std::ranges::find(failed, row) != failed.end() ? RowState::Failed : RowState::Absent;
}

std::string_view toString(MeasuredRow row)
{
    switch (row) {
    case MeasuredRow::Distance:
        return "distance";
    case MeasuredRow::CenterToCenter:
        return "centers";
    case MeasuredRow::ToCenter:
        return "to_center";
    case MeasuredRow::SmallestClearance:
        return "smallest_clearance";
    case MeasuredRow::DiameterDifference:
        return "diameter_difference";
    case MeasuredRow::Wall:
        return "wall";
    case MeasuredRow::Step:
        return "step";
    case MeasuredRow::Height:
        return "height";
    case MeasuredRow::Closest:
        return "closest";
    case MeasuredRow::Gap:
        return "gap";
    case MeasuredRow::Angle:
        return "angle";
    case MeasuredRow::OtherAngle:
        return "other_angle";
    case MeasuredRow::DeltaX:
        return "delta_x";
    case MeasuredRow::DeltaY:
        return "delta_y";
    case MeasuredRow::DeltaZ:
        return "delta_z";
    case MeasuredRow::FirstDiameter:
        return "first_diameter";
    case MeasuredRow::SecondDiameter:
        return "second_diameter";
    case MeasuredRow::FirstRadius:
        return "first_radius";
    case MeasuredRow::SecondRadius:
        return "second_radius";
    case MeasuredRow::Diameter:
        return "diameter";
    case MeasuredRow::Radius:
        return "radius";
    case MeasuredRow::Length:
        return "length";
    case MeasuredRow::Depth:
        return "depth";
    case MeasuredRow::Area:
        return "area";
    case MeasuredRow::CenterX:
        return "center_x";
    case MeasuredRow::CenterY:
        return "center_y";
    case MeasuredRow::CenterZ:
        return "center_z";
    case MeasuredRow::X:
        return "x";
    case MeasuredRow::Y:
        return "y";
    case MeasuredRow::Z:
        return "z";
    }
    return {};
}

MeasuredUnit unitOf(MeasuredRow row)
{
    switch (row) {
    case MeasuredRow::Angle:
    case MeasuredRow::OtherAngle:
        return MeasuredUnit::Angle;
    case MeasuredRow::Area:
        return MeasuredUnit::Area;
    case MeasuredRow::CenterX:
    case MeasuredRow::CenterY:
    case MeasuredRow::CenterZ:
    case MeasuredRow::X:
    case MeasuredRow::Y:
    case MeasuredRow::Z:
        return MeasuredUnit::Coordinate;
    default:
        return MeasuredUnit::Length;
    }
}

bool isDelta(MeasuredRow row)
{
    return row == MeasuredRow::DeltaX || row == MeasuredRow::DeltaY || row == MeasuredRow::DeltaZ;
}

Measured measure(const MeasuredPick& pick)
{
    Measured m;
    try {
        if (const std::optional<Item> item = itemOf(pick)) {
            m.things = {item->thing};
            measureOne(m, *item);
        } else {
            failAll(m);
        }
    } catch (const Standard_Failure&) {
        failAll(m);
    }
    return m;
}

Measured measure(const MeasuredPick& a, const MeasuredPick& b)
{
    return measurePair(a, b, {});
}

std::optional<Measured> measureUnless(const std::function<bool()>& stopped, const MeasuredPick& a,
                                      const MeasuredPick& b)
{
    Measured m = measurePair(a, b, stopped);
    return stopped && stopped() ? std::nullopt : std::optional(std::move(m));
}

std::optional<Measured> measureUnless(const std::function<bool()>& stopped, const OwnPicks& own)
{
    const std::vector<MeasuredPick>& picks = own.picks();
    if (picks.size() == 2) {
        return measureUnless(stopped, picks.front(), picks.back());
    }
    Measured m = measure(picks.front());
    return stopped && stopped() ? std::nullopt : std::optional(std::move(m));
}

OwnPicks::OwnPicks(const MeasuredPick& pick) : m_picks(ownCopies({pick})) {}

OwnPicks::OwnPicks(const MeasuredPick& a, const MeasuredPick& b) : m_picks(ownCopies({a, b})) {}

std::optional<BodyProperties> propertiesUnless(const std::function<bool()>& stopped, const TopoDS_Shape& shape)
{
    BodyProperties result;
    if (holdsSolid(shape)) {
        const std::optional<Integrated> inside = volumeAndCenterUnless(stopped, shape);
        if (!inside) {
            return std::nullopt;
        }
        result.volume = inside->amount;
        result.centerOfMass = inside->center;
    }
    const std::optional<Integrated> surface = areaAndCenterUnless(stopped, shape);
    if (!surface) {
        return std::nullopt;
    }
    result.area = surface->amount;
    const std::optional<Bnd_Box> box = tightBoxUnless(stopped, shape);
    if (!box) {
        return std::nullopt;
    }
    if (!box->IsVoid()) {
        result.boxMin = box->CornerMin();
        result.boxMax = box->CornerMax();
    }
    return result;
}

BodyProperties properties(const TopoDS_Shape& shape)
{
    return *propertiesUnless({}, shape);
}

} // namespace kalve137::geometry
