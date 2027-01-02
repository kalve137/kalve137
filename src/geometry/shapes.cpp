// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/shapes.h"

#include "geometry/body_mesh.h"
#include "geometry/guard.h"
#include "geometry/meshing.h"
#include "geometry/modeling.h"
#include "geometry/shape_history.h"
#include "geometry/shape_lock.h"
#include "geometry/stop_progress.h"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Domain.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepGProp_Sinert.hxx>
#include <BRepGProp_Vinert.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Geom2dAPI_InterCurveCurve.hxx>
#include <Geom2d_Curve.hxx>
#include <Geom2d_Line.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <GeomAbs_Shape.hxx>
#include <GeomAdaptor_Surface.hxx>
#include <GeomConvert.hxx>
#include <Geom_BSplineSurface.hxx>
#include <Geom_OffsetSurface.hxx>
#include <Geom_RectangularTrimmedSurface.hxx>
#include <Geom_Surface.hxx>
#include <Geom_SurfaceOfLinearExtrusion.hxx>
#include <Geom_SweptSurface.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_IndexedMap.hxx>
#include <OSD_Parallel.hxx>
#include <Precision.hxx>
#include <TopAbs.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax2.hxx>
#include <gp_Ax2d.hxx>
#include <gp_Dir.hxx>
#include <gp_Dir2d.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Trsf2d.hxx>
#include <gp_XYZ.hxx>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <numeric>
#include <span>
#include <utility>

namespace kalve137::geometry {

namespace {

constexpr double kLostShare = 1e-3;
constexpr double kIntegralPrecision = 1e-8;
constexpr double kSignPrecision = 1e-3;
constexpr std::size_t kEdgesPerPiece = 4;
constexpr std::size_t kMostPieces = 32;
constexpr const char* kNotClosed = "Not a closed solid";

double solidVolume(const TopoDS_Shape& shape)
{
    double total = 0.0;
    for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
        total += std::abs(volume(it.Current()));
    }
    return total;
}

struct Range {
    double first = 0.0;
    double last = 0.0;
};

struct Patch {
    Range u;
    Range v;
};

GeomAdaptor_Surface within(const Handle(Geom_Surface)& surface, const Patch& patch)
{
    return {surface, patch.u.first, patch.u.last, patch.v.first, patch.v.last};
}

Handle(Geom_Surface) withoutTrim(const Handle(Geom_Surface)& surface)
{
    const auto trimmed = Handle(Geom_RectangularTrimmedSurface)::DownCast(surface);
    return trimmed.IsNull() ? surface : withoutTrim(trimmed->BasisSurface());
}

Handle(Geom_Surface) withKnotsShown(const Handle(Geom_Surface)& surface, const Patch& patch)
{
    if (const auto moved = Handle(Geom_OffsetSurface)::DownCast(surface); !moved.IsNull()) {
        return new Geom_OffsetSurface(withKnotsShown(withoutTrim(moved->BasisSurface()), patch), moved->Offset(), true);
    }
    if (surface->IsKind(STANDARD_TYPE(Geom_SurfaceOfLinearExtrusion)) &&
        within(surface, patch).NbUIntervals(GeomAbs_CN) > 1) {
        return GeomConvert::SurfaceToBSplineSurface(
            new Geom_RectangularTrimmedSurface(surface, patch.u.first, patch.u.last, patch.v.first, patch.v.last));
    }
    return surface;
}

Handle(Geom_Surface) withSidesSwapped(const Handle(Geom_Surface)& surface)
{
    if (const auto moved = Handle(Geom_OffsetSurface)::DownCast(surface); !moved.IsNull()) {
        const Handle(Geom_Surface) basis = withSidesSwapped(moved->BasisSurface());
        return basis.IsNull() ? basis : new Geom_OffsetSurface(basis, -moved->Offset(), true);
    }
    const auto swapped = Handle(Geom_BSplineSurface)::DownCast(surface->Copy());
    if (!swapped.IsNull()) {
        swapped->ExchangeUV();
    }
    return Handle(Geom_Surface)(swapped);
}

std::vector<double> innerKnotsOfV(const Handle(Geom_Surface)& surface, const Patch& patch)
{
    const GeomAdaptor_Surface spans = within(surface, patch);
    NCollection_Array1<double> bounds(1, spans.NbVIntervals(GeomAbs_CN) + 1);
    spans.VIntervals(bounds, GeomAbs_CN);
    return {std::next(bounds.begin()), std::prev(bounds.end())};
}

std::vector<Range> cutAtLevels(const Handle(Geom2d_Curve)& curve, const Range& range, const std::vector<double>& levels)
{
    std::vector<double> cuts{range.last};
    const Handle(Geom2d_Curve) part = new Geom2d_TrimmedCurve(curve, range.first, range.last);
    for (const double level : levels) {
        const Geom2dAPI_InterCurveCurve meeting(part, new Geom2d_Line(gp_Pnt2d(0.0, level), gp_Dir2d(1.0, 0.0)),
                                                Precision::PConfusion());
        for (int i = 1; i <= meeting.NbPoints(); ++i) {
            cuts.push_back(meeting.Intersector().Point(i).ParamOnFirst());
        }
    }
    std::ranges::sort(cuts);
    std::vector<Range> parts;
    double from = range.first;
    for (const double cut : cuts) {
        if (cut - from > Precision::PConfusion() && (cut == range.last || range.last - cut > Precision::PConfusion())) {
            parts.push_back({from, cut});
            from = cut;
        }
    }
    return parts;
}

struct Turned {
    Handle(Geom_Surface) surface;
    std::vector<double> hiddenKnots;
    bool swaps = false;
};

std::optional<Turned> knotsAlongV(const TopoDS_Face& face, const Handle(Geom_Surface)& stored)
{
    if (const auto spline = Handle(Geom_BSplineSurface)::DownCast(stored); !spline.IsNull()) {
        return spline->NbUKnots() > spline->NbVKnots() ? std::optional(Turned{withSidesSwapped(spline), {}, true})
                                                       : std::nullopt;
    }
    const Handle(Geom_Surface) surface = withoutTrim(stored);
    if (!surface->IsKind(STANDARD_TYPE(Geom_SweptSurface)) && !surface->IsKind(STANDARD_TYPE(Geom_OffsetSurface))) {
        return std::nullopt;
    }
    Patch patch;
    BRepTools::UVBounds(face, patch.u.first, patch.u.last, patch.v.first, patch.v.last);
    const GeomAdaptor_Surface spans = within(surface, patch);
    Turned turned;
    turned.swaps = spans.NbUIntervals(GeomAbs_CN) > spans.NbVIntervals(GeomAbs_CN);
    if (!turned.swaps && spans.NbVIntervals(GeomAbs_CN) == 1) {
        return std::nullopt;
    }
    turned.surface = withKnotsShown(surface, patch);
    if (turned.swaps) {
        turned.surface = withSidesSwapped(turned.surface);
        std::swap(patch.u, patch.v);
    }
    if (turned.surface.IsNull()) {
        return std::nullopt;
    }
    if (!turned.surface->IsKind(STANDARD_TYPE(Geom_BSplineSurface))) {
        turned.hiddenKnots = innerKnotsOfV(turned.surface, patch);
    }
    return turned;
}

TopoDS_Face withKnotsAlongV(const TopoDS_Face& face)
{
    TopLoc_Location place;
    const std::optional<Turned> turned = knotsAlongV(face, BRep_Tool::Surface(face, place));
    if (!turned || face.NbChildren() == 0) {
        return face;
    }
    const Handle(Geom_Surface)& surface = turned->surface;
    const bool swaps = turned->swaps;
    gp_Trsf2d move;
    if (swaps) {
        move.SetMirror(gp_Ax2d(gp_Pnt2d(0.0, 0.0), gp_Dir2d(1.0, 1.0)));
    }
    const auto oriented = [swaps](const TopoDS_Shape& shape) {
        return swaps ? TopAbs::Reverse(shape.Orientation()) : shape.Orientation();
    };
    BRep_Builder builder;
    TopoDS_Face result;
    builder.MakeFace(result, surface, place, Precision::Confusion());
    TopoDS_Wire border;
    builder.MakeWire(border);
    const TopoDS_Face forward = TopoDS::Face(face.Oriented(TopAbs_FORWARD));
    for (TopExp_Explorer it(forward, TopAbs_EDGE); it.More(); it.Next()) {
        Range range;
        const Handle(Geom2d_Curve) side =
            BRep_Tool::CurveOnSurface(TopoDS::Edge(it.Current()), forward, range.first, range.last);
        if (side.IsNull()) {
            return face;
        }
        const Handle(Geom2d_Curve) curve = Handle(Geom2d_Curve)::DownCast(side->Transformed(move));
        for (const Range& part : cutAtLevels(curve, range, turned->hiddenKnots)) {
            TopoDS_Edge edge;
            builder.MakeEdge(edge);
            builder.UpdateEdge(edge, curve, surface, place, Precision::Confusion());
            builder.Range(edge, part.first, part.last);
            builder.Add(border, edge.Oriented(oriented(it.Current())));
        }
    }
    builder.Add(result, border);
    result.Orientation(oriented(face));
    return result;
}

struct Border {
    TopoDS_Face face;
    TopoDS_Face edges;
};

TopoDS_Face faceOfEdges(std::span<const TopoDS_Shape> edges)
{
    BRep_Builder builder;
    TopoDS_Wire wire;
    builder.MakeWire(wire);
    for (const TopoDS_Shape& edge : edges) {
        builder.Add(wire, edge);
    }
    TopoDS_Face face;
    builder.MakeFace(face);
    builder.Add(face, wire);
    return face;
}

std::vector<Border> borderPieces(const std::vector<TopoDS_Face>& faces)
{
    std::vector<Border> pieces;
    for (const TopoDS_Face& original : faces) {
        const TopoDS_Face face = withKnotsAlongV(original);
        std::vector<TopoDS_Shape> edges;
        for (TopExp_Explorer it(face.Oriented(TopAbs_FORWARD), TopAbs_EDGE); it.More(); it.Next()) {
            edges.push_back(it.Current());
        }
        if (edges.size() <= kEdgesPerPiece) {
            pieces.push_back({face, face});
            continue;
        }
        const std::size_t step = std::max(kEdgesPerPiece, (edges.size() + kMostPieces - 1) / kMostPieces);
        for (std::size_t first = 0; first < edges.size(); first += step) {
            const std::size_t count = std::min(step, edges.size() - first);
            pieces.push_back({face, faceOfEdges(std::span(edges).subspan(first, count))});
        }
    }
    return pieces;
}

template <typename Integral>
std::optional<Integrated> integrateUnless(const std::function<bool()>& stopped, const TopoDS_Shape& shape,
                                          const std::vector<TopoDS_Face>& faces, double precision)
{
    const Bnd_Box box = boxAround(shape);
    const gp_Pnt middle = box.IsVoid() ? gp_Pnt() : gp_Pnt((box.CornerMin().XYZ() + box.CornerMax().XYZ()) / 2.0);
    const std::vector<Border> pieces = borderPieces(faces);
    std::vector<Integral> parts(pieces.size());
    std::atomic<bool> left = false;
    OSD_Parallel::For(0, static_cast<int>(pieces.size()), [&](int i) {
        if (left || (stopped && stopped())) {
            left = true;
            return;
        }
        const Border& piece = pieces[static_cast<std::size_t>(i)];
        Integral& part = parts[static_cast<std::size_t>(i)];
        BRepGProp_Face surface(piece.face);
        BRepGProp_Domain border(piece.edges);
        part.SetLocation(middle);
        part.Perform(surface, border, precision);
    });
    if (left) {
        return std::nullopt;
    }
    GProp_GProps total(middle);
    for (const Integral& part : parts) {
        total.Add(part);
    }
    return Integrated{.amount = total.Mass(), .center = total.CentreOfMass()};
}

std::vector<TopoDS_Face> facesWithSurface(const TopoDS_Shape& shape)
{
    std::vector<TopoDS_Face> faces;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        if (const TopoDS_Face& face = TopoDS::Face(it.Current()); !BRep_Tool::Surface(face).IsNull()) {
            faces.push_back(face);
        }
    }
    return faces;
}

std::optional<Integrated> volumeUnless(const std::function<bool()>& stopped, const TopoDS_Shape& shape,
                                       double precision)
{
    std::vector<TopoDS_Face> faces = facesWithSurface(shape);
    std::erase_if(faces, [](const TopoDS_Face& face) {
        return face.Orientation() != TopAbs_FORWARD && face.Orientation() != TopAbs_REVERSED;
    });
    return integrateUnless<BRepGProp_Vinert>(stopped, shape, faces, precision);
}

gp_XYZ fromOutside(const snapshot::Mesh& mesh, std::uint32_t vertex)
{
    const snapshot::Point& at = mesh.vertices[vertex];
    const gp_XYZ low(mesh.low[0], mesh.low[1], mesh.low[2]);
    const gp_XYZ size = gp_XYZ(mesh.high[0], mesh.high[1], mesh.high[2]) - low;
    return gp_XYZ(at[0], at[1], at[2]) - (low - size);
}

bool isInsideOut(const TopoDS_Shape& solid)
{
    BRepClass3d_SolidClassifier farAway(solid);
    farAway.PerformInfinitePoint(Precision::Confusion());
    if (farAway.State() == TopAbs_IN) {
        return true;
    }
    const std::optional<Integrated> rough = volumeUnless({}, solid, kSignPrecision);
    return rough && rough->amount < 0.0 && volume(solid) < 0.0;
}

Overlap overlapUnlocked(const TopoDS_Shape& a, const TopoDS_Shape& b, const std::function<bool()>& stopped)
{
    constexpr const char* kFailed = "Could not check for overlap";
    return attempted(kFailed, [&]() -> Overlap {
        if (!holdsSolid(a) || !holdsSolid(b)) {
            fail(kNotClosed);
        }
        if (boxAround(a).IsOut(boxAround(b))) {
            return {};
        }
        if (!everySolidIsClosed(a) || !everySolidIsClosed(b)) {
            fail(kNotClosed);
        }
        const Handle(StopProgress) progress = new StopProgress(stopped);
        BRepAlgoAPI_Common op;
        op.SetArguments(only(a));
        op.SetTools(only(b));
        op.SetNonDestructive(true);
        op.Build(progress->Start());
        requireWhole(op, kFailed);
        Overlap overlap{solidVolume(op.Shape()), geometryBox(op.Shape())};
        if (!std::isfinite(overlap.volume)) {
            fail(kFailed);
        }
        return overlap;
    });
}

template <typename Measure>
double sumOver(const std::vector<TopoDS_Shape>& shapes, Measure measure)
{
    std::vector<double> values(shapes.size(), 0.0);
    OSD_Parallel::For(0, static_cast<int>(shapes.size()), [&](int i) {
        values[static_cast<std::size_t>(i)] = measure(shapes[static_cast<std::size_t>(i)]);
    });
    return std::accumulate(values.begin(), values.end(), 0.0);
}

} // namespace

TopoDS_Shape makeBox(double dx, double dy, double dz)
{
    return BRepPrimAPI_MakeBox(dx, dy, dz).Shape();
}

TopoDS_Shape makeCylinder(const gp_Pnt& baseCenter, double radius, double height)
{
    const gp_Ax2 axis(baseCenter, gp_Dir(0.0, 0.0, 1.0));
    return BRepPrimAPI_MakeCylinder(axis, radius, height).Shape();
}

TopoDS_Shape cut(const TopoDS_Shape& base, const TopoDS_Shape& tool, BRepTools_History* history)
{
    return guarded("Cut failed", [&] {
        BRepAlgoAPI_Cut op(base, tool);
        requireWhole(op, "Cut failed");
        if (holdsSolid(base) && !holdsSolid(op.Shape())) {
            const double whole = solidVolume(base);
            if (whole - commonVolume(base, tool) > kLostShare * whole) {
                fail("Cut failed");
            }
        }
        record(history, op.History());
        return op.Shape();
    });
}

bool everySolidIsClosed(const TopoDS_Shape& shape)
{
    for (TopExp_Explorer solid(shape, TopAbs_SOLID); solid.More(); solid.Next()) {
        TopExp_Explorer shell(solid.Current(), TopAbs_SHELL);
        if (!shell.More()) {
            return false;
        }
        for (; shell.More(); shell.Next()) {
            if (!BRep_Tool::IsClosed(shell.Current())) {
                return false;
            }
        }
    }
    return true;
}

bool hasOneVolume(const TopoDS_Shape& solid)
{
    ensureMesh(solid);
    const snapshot::Mesh mesh = meshBody(solid);
    gp_XYZ along;
    for (const auto& [a, b, c] : mesh.triangles) {
        const gp_XYZ first = fromOutside(mesh, a);
        const gp_XYZ second = fromOutside(mesh, b);
        const gp_XYZ third = fromOutside(mesh, c);
        along += (second - first).Crossed(third - first).Multiplied(first + second + third) / 6.0;
    }
    const auto [least, most] = std::minmax({along.X(), along.Y(), along.Z()});
    return most - least <= kLostShare * std::abs(most);
}

std::optional<TopoDS_Shape> turnedOutward(const TopoDS_Shape& solid)
{
    if (!everySolidIsClosed(solid) || !isInsideOut(solid)) {
        return solid;
    }
    BRep_Builder builder;
    TopoDS_Shape turned = solid.EmptyCopied();
    turned.Orientation(TopAbs_FORWARD);
    turned.Location(TopLoc_Location());
    for (TopoDS_Iterator it(solid); it.More(); it.Next()) {
        builder.Add(turned, it.Value().Reversed());
    }
    return isInsideOut(turned) ? std::nullopt : std::optional(turned);
}

Bnd_Box boxAround(const TopoDS_Shape& shape, double reach)
{
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    box.Enlarge(reach);
    return box;
}

Overlap overlapOf(const TopoDS_Shape& a, const TopoDS_Shape& b, const std::function<bool()>& stopped)
{
    const ShapeChangeLock lock;
    return overlapUnlocked(a, b, stopped);
}

double commonVolume(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    return overlapOf(a, b).volume;
}

double commonVolumeUnlocked(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    return overlapUnlocked(a, b, {}).volume;
}

bool isValidSolid(const TopoDS_Shape& shape)
{
    return locked("Could not check the body", [&] {
        return holdsSolid(shape) && everySolidIsClosed(shape) && BRepCheck_Analyzer(shape, true, true).IsValid();
    });
}

Integrated volumeAndCenter(const TopoDS_Shape& shape)
{
    return *volumeAndCenterUnless({}, shape);
}

Integrated areaAndCenter(const TopoDS_Shape& shape)
{
    return *areaAndCenterUnless({}, shape);
}

std::optional<Integrated> volumeAndCenterUnless(const std::function<bool()>& stopped, const TopoDS_Shape& shape)
{
    return volumeUnless(stopped, shape, kIntegralPrecision);
}

std::optional<Integrated> areaAndCenterUnless(const std::function<bool()>& stopped, const TopoDS_Shape& shape)
{
    return integrateUnless<BRepGProp_Sinert>(stopped, shape, facesWithSurface(shape), kIntegralPrecision);
}

double volume(const TopoDS_Shape& shape)
{
    return volumeAndCenter(shape).amount;
}

double area(const TopoDS_Shape& shape)
{
    return areaAndCenter(shape).amount;
}

gp_Pnt areaCentroid(const TopoDS_Shape& shape)
{
    return areaAndCenter(shape).center;
}

double length(const TopoDS_Shape& shape)
{
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapes(shape, TopAbs_EDGE, edges);
    double total = 0.0;
    for (int i = 1; i <= edges.Extent(); ++i) {
        GProp_GProps props;
        BRepGProp::LinearProperties(edges(i), props);
        total += props.Mass();
    }
    return total;
}

double totalArea(const std::vector<TopoDS_Shape>& shapes)
{
    return sumOver(shapes, [](const TopoDS_Shape& shape) { return area(shape); });
}

double totalLength(const std::vector<TopoDS_Shape>& shapes)
{
    return sumOver(shapes, [](const TopoDS_Shape& shape) { return length(shape); });
}

} // namespace kalve137::geometry
