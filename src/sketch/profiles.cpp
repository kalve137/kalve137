// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sketch/profiles.h"

#include "snapshot/chord.h"

#include <BOPAlgo_Tools.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Poly_PolygonOnTriangulation.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>
#include <gp_Pln.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <utility>

namespace kalve137::sketch {

namespace {

constexpr double kMinLength = 1e-7;
constexpr double kOnCurve = 1e-6;

bool isDisk(const TopoDS_Face& face)
{
    TopExp_Explorer edges(face, TopAbs_EDGE);
    if (!edges.More()) {
        return false;
    }
    const TopoDS_Edge edge = TopoDS::Edge(edges.Current());
    edges.Next();
    return !edges.More() && BRep_Tool::IsClosed(edge) && BRepAdaptor_Curve(edge).GetType() == GeomAbs_Circle;
}

double distanceTo(const Sketch& sketch, const Curve& curve, Vec2 p)
{
    const auto pos = [&](std::size_t i) { return sketch.point(curve.points[i])->pos; };
    switch (curve.kind) {
    case CurveKind::Line: {
        const Vec2 along = pos(1) - pos(0);
        const double squared = dot(along, along);
        const double t = squared > 0.0 ? std::clamp(dot(p - pos(0), along) / squared, 0.0, 1.0) : 0.0;
        return distance(p, pos(0) + along * t);
    }
    case CurveKind::Circle:
        return std::abs(distance(p, pos(0)) - curve.radius);
    case CurveKind::Arc: {
        const auto turn = [&](Vec2 to) {
            const Vec2 from = pos(1) - pos(0);
            const double angle = std::atan2(cross(from, to), dot(from, to));
            return angle < 0.0 ? angle + 2.0 * std::numbers::pi : angle;
        };
        if (turn(p - pos(0)) <= turn(pos(2) - pos(0))) {
            return std::abs(distance(p, pos(0)) - curve.radius);
        }
        return std::min(distance(p, pos(1)), distance(p, pos(2)));
    }
    }
    return std::numeric_limits<double>::max();
}

Vec2 positiveSide(const Sketch& sketch, const Curve& curve, Vec2 at)
{
    const Vec2 first = sketch.point(curve.points[0])->pos;
    return curve.kind == CurveKind::Line ? leftOf(sketch.point(curve.points[1])->pos - first) : first - at;
}

using Triangle = std::array<std::uint32_t, 3>;
using RimPoints = std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::uint32_t>>;

RimPoints rimPoints(const TopoDS_Face& face, const Handle(Poly_Triangulation)& triangulation,
                    const TopLoc_Location& location, std::uint32_t base, std::vector<snapshot::Point>& vertices)
{
    RimPoints rims;
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge edge = TopoDS::Edge(it.Current());
        const BRepAdaptor_Curve curve(edge);
        const Handle(Poly_PolygonOnTriangulation) nodes =
            BRep_Tool::PolygonOnTriangulation(edge, triangulation, location);
        if (curve.GetType() != GeomAbs_Circle || nodes.IsNull() || !nodes->HasParameters()) {
            continue;
        }
        for (int i = 1; i < nodes->NbNodes(); ++i) {
            const double from = nodes->Parameter(i);
            const double sweep = nodes->Parameter(i + 1) - from;
            const int pieces = snapshot::arcPieces(std::abs(sweep));
            std::vector<std::uint32_t> points;
            for (int piece = 1; piece < pieces; ++piece) {
                const gp_Pnt at = curve.Value(from + (sweep * piece / pieces));
                points.push_back(static_cast<std::uint32_t>(vertices.size()));
                vertices.push_back({at.X(), at.Y(), at.Z()});
            }
            const std::uint32_t first = base + static_cast<std::uint32_t>(nodes->Node(i) - 1);
            const std::uint32_t last = base + static_cast<std::uint32_t>(nodes->Node(i + 1) - 1);
            if (points.empty()) {
                continue;
            }
            rims[{last, first}] = {points.rbegin(), points.rend()};
            rims[{first, last}] = std::move(points);
        }
    }
    return rims;
}

bool splitAtRim(const Triangle& triangle, const std::vector<snapshot::Point>& vertices, RimPoints& rims,
                std::vector<Triangle>& parts)
{
    const auto across = [&](std::uint32_t from, std::uint32_t to) {
        const snapshot::Point& a = vertices[from];
        const snapshot::Point& b = vertices[to];
        return gp_Vec(b[0] - a[0], b[1] - a[1], b[2] - a[2]);
    };
    for (std::size_t side = 0; side < triangle.size(); ++side) {
        const std::uint32_t from = triangle.at(side);
        const std::uint32_t to = triangle.at((side + 1) % triangle.size());
        const std::uint32_t apex = triangle.at((side + 2) % triangle.size());
        const auto rim = rims.find({from, to});
        if (rim == rims.end()) {
            continue;
        }
        const std::vector<std::uint32_t> points = std::move(rim->second);
        rims.erase(rim);
        rims.erase({to, from});
        const gp_Vec chord = across(from, to);
        const bool outside =
            chord.Crossed(across(from, points[points.size() / 2])).Dot(chord.Crossed(across(from, apex))) < 0.0;
        if (outside) {
            parts.push_back(triangle);
        }
        const std::uint32_t center = outside ? to : apex;
        std::uint32_t last = from;
        for (const std::uint32_t point : points) {
            parts.push_back({center, last, point});
            last = point;
        }
        if (!outside) {
            parts.push_back({center, last, to});
        }
        return true;
    }
    return false;
}

} // namespace

gp_Pnt toWorld(const gp_Ax3& plane, Vec2 p)
{
    const gp_XYZ o = plane.Location().XYZ();
    return gp_Pnt(o + plane.XDirection().XYZ() * p.x + plane.YDirection().XYZ() * p.y);
}

Vec2 toSketch(const gp_Ax3& plane, const gp_Pnt& p)
{
    const gp_XYZ v = p.XYZ() - plane.Location().XYZ();
    return {v.Dot(plane.XDirection().XYZ()), v.Dot(plane.YDirection().XYZ())};
}

std::optional<TopoDS_Edge> makeEdge(const Sketch& sketch, Id id, const gp_Ax3& plane)
{
    const Curve* curve = sketch.curve(id);
    if (curve == nullptr) {
        return std::nullopt;
    }
    const auto pos = [&](std::size_t i) { return sketch.point(curve->points[i])->pos; };

    switch (curve->kind) {
    case CurveKind::Line: {
        if (distance(pos(0), pos(1)) < kMinLength) {
            return std::nullopt;
        }
        BRepBuilderAPI_MakeEdge edge(toWorld(plane, pos(0)), toWorld(plane, pos(1)));
        return edge.IsDone() ? std::optional(edge.Edge()) : std::nullopt;
    }
    case CurveKind::Circle: {
        if (curve->radius < kMinLength) {
            return std::nullopt;
        }
        const gp_Circ circ(gp_Ax2(toWorld(plane, pos(0)), plane.Direction(), plane.XDirection()), curve->radius);
        BRepBuilderAPI_MakeEdge edge(circ);
        return edge.IsDone() ? std::optional(edge.Edge()) : std::nullopt;
    }
    case CurveKind::Arc: {
        if (curve->radius < kMinLength) {
            return std::nullopt;
        }
        const Vec2 c = pos(0);
        const Vec2 s = pos(1);
        const Vec2 e = pos(2);
        const double start = std::atan2(s.y - c.y, s.x - c.x);
        double end = std::atan2(e.y - c.y, e.x - c.x);
        if (end <= start) {
            end += 2.0 * std::numbers::pi;
        }
        const gp_Circ circ(gp_Ax2(toWorld(plane, c), plane.Direction(), plane.XDirection()), curve->radius);
        BRepBuilderAPI_MakeEdge edge(circ, start, end);
        return edge.IsDone() ? std::optional(edge.Edge()) : std::nullopt;
    }
    }
    return std::nullopt;
}

std::vector<TopoDS_Face> findProfiles(const Sketch& sketch, const gp_Ax3& plane)
{
    BRep_Builder builder;
    TopoDS_Compound edges;
    builder.MakeCompound(edges);
    int count = 0;
    for (const auto& [id, curve] : sketch.curves()) {
        if (curve.construction) {
            continue;
        }
        if (auto edge = makeEdge(sketch, id, plane)) {
            builder.Add(edges, *edge);
            ++count;
        }
    }
    if (count == 0) {
        return {};
    }

    TopoDS_Shape wires;
    if (BOPAlgo_Tools::EdgesToWires(edges, wires) != 0) {
        return {};
    }
    TopoDS_Shape faces;
    if (!BOPAlgo_Tools::WiresToFaces(wires, faces)) {
        return {};
    }

    std::vector<TopoDS_Face> result;
    for (TopExp_Explorer it(faces, TopAbs_FACE); it.More(); it.Next()) {
        result.push_back(TopoDS::Face(it.Current()));
    }
    return result;
}

std::optional<Vec2> interiorPoint(const TopoDS_Face& face, const gp_Ax3& plane)
{
    BRepMesh_IncrementalMesh mesh(face, 0.1, true);
    TopLoc_Location location;
    const Handle(Poly_Triangulation) triangulation = BRep_Tool::Triangulation(face, location);
    if (triangulation.IsNull() || triangulation->NbTriangles() == 0) {
        return std::nullopt;
    }

    double bestArea = -1.0;
    gp_Pnt best;
    for (int i = 1; i <= triangulation->NbTriangles(); ++i) {
        int n1 = 0;
        int n2 = 0;
        int n3 = 0;
        triangulation->Triangle(i).Get(n1, n2, n3);
        const gp_Pnt a = triangulation->Node(n1).Transformed(location.Transformation());
        const gp_Pnt b = triangulation->Node(n2).Transformed(location.Transformation());
        const gp_Pnt c = triangulation->Node(n3).Transformed(location.Transformation());
        const double area = gp_Vec(a, b).Crossed(gp_Vec(a, c)).Magnitude();
        if (area > bestArea) {
            bestArea = area;
            best = gp_Pnt((a.XYZ() + b.XYZ() + c.XYZ()) / 3.0);
        }
    }
    return toSketch(plane, best);
}

std::vector<Id> outerCurves(const TopoDS_Face& face, const Sketch& sketch, const gp_Ax3& plane)
{
    const gp_Pln surface = BRepAdaptor_Surface(face).Plane();
    const gp_Vec normal = gp_Vec(surface.XAxis().Direction()).Crossed(gp_Vec(surface.YAxis().Direction()));
    const TopoDS_Face upright = TopoDS::Face(face.Oriented(TopAbs_FORWARD));
    std::vector<Id> sides;
    for (TopExp_Explorer it(BRepTools::OuterWire(upright), TopAbs_EDGE); it.More(); it.Next()) {
        const BRepAdaptor_Curve edge(TopoDS::Edge(it.Current()));
        gp_Pnt middle;
        gp_Vec along;
        edge.D1((edge.FirstParameter() + edge.LastParameter()) / 2.0, middle, along);
        if (it.Current().Orientation() == TopAbs_REVERSED) {
            along.Reverse();
        }
        const Vec2 at = toSketch(plane, middle);
        const Vec2 inward = toSketch(plane, middle.Translated(normal.Crossed(along))) - at;
        for (const auto& [id, curve] : sketch.curves()) {
            if (!curve.construction && distanceTo(sketch, curve, at) <= kOnCurve) {
                sides.push_back(dot(inward, positiveSide(sketch, curve, at)) > 0.0 ? id : -id);
            }
        }
    }
    std::ranges::sort(sides);
    const auto repeated = std::ranges::unique(sides);
    sides.erase(repeated.begin(), repeated.end());
    return sides;
}

std::optional<std::size_t> profileAt(const std::vector<TopoDS_Face>& profiles, const gp_Ax3& plane, Vec2 p)
{
    const gp_Pnt world = toWorld(plane, p);
    for (std::size_t i = 0; i < profiles.size(); ++i) {
        BRepClass_FaceClassifier classifier(profiles[i], world, 1e-6);
        if (classifier.State() == TopAbs_IN) {
            return i;
        }
    }
    return std::nullopt;
}

Placement placementOf(const gp_Ax3& plane)
{
    const auto point = [](const gp_XYZ& xyz) { return snapshot::Point{xyz.X(), xyz.Y(), xyz.Z()}; };
    return {.origin = point(plane.Location().XYZ()),
            .x = point(plane.XDirection().XYZ()),
            .y = point(plane.YDirection().XYZ())};
}

snapshot::SketchProfiles profileTriangles(const std::vector<TopoDS_Face>& profiles, double deflection)
{
    snapshot::SketchProfiles result;
    result.count = static_cast<std::uint32_t>(profiles.size());
    if (!(deflection > 0.0)) {
        return result;
    }
    for (std::size_t index = 0; index < profiles.size(); ++index) {
        const TopoDS_Face& face = profiles[index];
        if (isDisk(face)) {
            result.disks.push_back(static_cast<std::uint32_t>(index));
        }
        if (!BRepTools::Triangulation(face, deflection)) {
            const BRepMesh_IncrementalMesh mesher(face, deflection, false, snapshot::kDeviationAngle, false);
        }
        TopLoc_Location location;
        const Handle(Poly_Triangulation) triangulation = BRep_Tool::Triangulation(face, location);
        if (triangulation.IsNull()) {
            continue;
        }
        const gp_Trsf placement = location.Transformation();
        const auto base = static_cast<std::uint32_t>(result.vertices.size());
        for (int i = 1; i <= triangulation->NbNodes(); ++i) {
            const gp_XYZ node = triangulation->Node(i).Transformed(placement).XYZ();
            result.vertices.push_back({node.X(), node.Y(), node.Z()});
        }
        RimPoints rims = rimPoints(face, triangulation, location, base, result.vertices);
        std::vector<Triangle> parts;
        const bool flipped = (face.Orientation() == TopAbs_REVERSED) != placement.IsNegative();
        for (int i = 1; i <= triangulation->NbTriangles(); ++i) {
            int a = 0;
            int b = 0;
            int c = 0;
            triangulation->Triangle(i).Get(a, b, c);
            if (flipped) {
                std::swap(b, c);
            }
            parts.push_back({base + static_cast<std::uint32_t>(a - 1), base + static_cast<std::uint32_t>(b - 1),
                             base + static_cast<std::uint32_t>(c - 1)});
            while (!parts.empty()) {
                const Triangle part = parts.back();
                parts.pop_back();
                if (!splitAtRim(part, result.vertices, rims, parts)) {
                    result.triangles.push_back(part);
                }
            }
        }
        result.profiles.resize(result.triangles.size(), static_cast<std::uint32_t>(index));
    }
    return result;
}

snapshot::Sketch snapshotOf(const Sketch& sketch, const gp_Ax3& plane, const std::vector<TopoDS_Face>& profiles,
                            int feature)
{
    snapshot::Sketch result = snapshotOf(sketch, placementOf(plane), feature);
    result.profiles = profileTriangles(profiles, curveDeflection(sketch));
    return result;
}

} // namespace kalve137::sketch
