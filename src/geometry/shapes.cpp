// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/shapes.h"

#include "geometry/body_mesh.h"
#include "geometry/guard.h"
#include "geometry/meshing.h"
#include "geometry/modeling.h"
#include "geometry/shape_history.h"
#include "geometry/shape_lock.h"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBndLib.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Domain.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepGProp_Sinert.hxx>
#include <BRepGProp_Vinert.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Geom2d_Curve.hxx>
#include <Geom_BSplineSurface.hxx>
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
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>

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

TopoDS_Face withLongSideAsV(const TopoDS_Face& face)
{
    TopLoc_Location place;
    const Handle(Geom_BSplineSurface) spline = Handle(Geom_BSplineSurface)::DownCast(BRep_Tool::Surface(face, place));
    if (spline.IsNull() || spline->NbUKnots() <= spline->NbVKnots() || face.NbChildren() == 0) {
        return face;
    }
    const Handle(Geom_BSplineSurface) turned = Handle(Geom_BSplineSurface)::DownCast(spline->Copy());
    turned->ExchangeUV();
    gp_Trsf2d swapUV;
    swapUV.SetMirror(gp_Ax2d(gp_Pnt2d(0.0, 0.0), gp_Dir2d(1.0, 1.0)));
    BRep_Builder builder;
    TopoDS_Face result;
    builder.MakeFace(result, turned, place, Precision::Confusion());
    TopoDS_Wire border;
    builder.MakeWire(border);
    for (TopExp_Explorer it(face.Oriented(TopAbs_FORWARD), TopAbs_EDGE); it.More(); it.Next()) {
        double first = 0.0;
        double last = 0.0;
        const Handle(Geom2d_Curve) curve = BRep_Tool::CurveOnSurface(TopoDS::Edge(it.Current()), face, first, last);
        if (curve.IsNull()) {
            return face;
        }
        TopoDS_Edge edge;
        builder.MakeEdge(edge);
        builder.UpdateEdge(edge, Handle(Geom2d_Curve)::DownCast(curve->Transformed(swapUV)), turned, place,
                           Precision::Confusion());
        builder.Range(edge, first, last);
        builder.Add(border, edge.Oriented(TopAbs::Reverse(it.Current().Orientation())));
    }
    builder.Add(result, border);
    result.Orientation(TopAbs::Reverse(face.Orientation()));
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
        const TopoDS_Face face = withLongSideAsV(original);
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
Integrated integrate(const TopoDS_Shape& shape, const std::vector<TopoDS_Face>& faces, double precision)
{
    const Bnd_Box box = boxAround(shape);
    const gp_Pnt middle = box.IsVoid() ? gp_Pnt() : gp_Pnt((box.CornerMin().XYZ() + box.CornerMax().XYZ()) / 2.0);
    const std::vector<Border> pieces = borderPieces(faces);
    std::vector<Integral> parts(pieces.size());
    OSD_Parallel::For(0, static_cast<int>(pieces.size()), [&](int i) {
        const Border& piece = pieces[static_cast<std::size_t>(i)];
        Integral& part = parts[static_cast<std::size_t>(i)];
        BRepGProp_Face surface(piece.face);
        BRepGProp_Domain border(piece.edges);
        part.SetLocation(middle);
        part.Perform(surface, border, precision);
    });
    GProp_GProps total(middle);
    for (const Integral& part : parts) {
        total.Add(part);
    }
    return {.amount = total.Mass(), .center = total.CentreOfMass()};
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

Integrated volumeWithin(const TopoDS_Shape& shape, double precision)
{
    std::vector<TopoDS_Face> faces = facesWithSurface(shape);
    std::erase_if(faces, [](const TopoDS_Face& face) {
        return face.Orientation() != TopAbs_FORWARD && face.Orientation() != TopAbs_REVERSED;
    });
    return integrate<BRepGProp_Vinert>(shape, faces, precision);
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
    return farAway.State() == TopAbs_IN || (volumeWithin(solid, kSignPrecision).amount < 0.0 && volume(solid) < 0.0);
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

double commonVolume(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    const ShapeChangeLock lock;
    return commonVolumeUnlocked(a, b);
}

double commonVolumeUnlocked(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    constexpr const char* kFailed = "Could not check for overlap";
    return attempted(kFailed, [&] {
        if (!holdsSolid(a) || !holdsSolid(b)) {
            fail(kNotClosed);
        }
        if (boxAround(a).IsOut(boxAround(b))) {
            return 0.0;
        }
        if (!everySolidIsClosed(a) || !everySolidIsClosed(b)) {
            fail(kNotClosed);
        }
        BRepAlgoAPI_Common op;
        op.SetArguments(only(a));
        op.SetTools(only(b));
        op.SetNonDestructive(true);
        op.Build();
        requireWhole(op, kFailed);
        const double shared = solidVolume(op.Shape());
        if (!std::isfinite(shared)) {
            fail(kFailed);
        }
        return shared;
    });
}

Integrated volumeAndCenter(const TopoDS_Shape& shape)
{
    return volumeWithin(shape, kIntegralPrecision);
}

Integrated areaAndCenter(const TopoDS_Shape& shape)
{
    return integrate<BRepGProp_Sinert>(shape, facesWithSurface(shape), kIntegralPrecision);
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
