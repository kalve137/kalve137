// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/pick_list.h"
#include "geometry/exchange.h"
#include "sketch/sketch.h"

#include <TopoDS_Shape.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace kalve137::core {

using FeatureId = int;

struct BodyKey {
    FeatureId feature = 0;
    int part = 0;

    auto operator<=>(const BodyKey&) const = default;
};

enum class OriginPlane { XY, XZ, YZ };
gp_Ax3 originPlane(OriginPlane plane);
std::string_view toString(OriginPlane plane);

using FaceKey = std::vector<std::string>;

struct Twin {
    int of = 0;
    gp_Vec fromMiddle;
    gp_Vec fromMiddleInBody;
    double apart = 0.0;
    bool merged = false;
    bool lost = false;
    std::set<std::string> beside;
};

struct TopoRef {
    TopoRef() = default;
    TopoRef(const gp_Pnt& at) : point(at) {} // NOLINT(google-explicit-constructor) point-only refs match by geometry

    bool isPointOnly() const { return faces.empty(); }

    gp_Pnt point;
    std::vector<FaceKey> faces;
    std::string kind;
    std::optional<Twin> twin;
};

enum class ProjectionKind { Edge, Vertex };
std::string_view toString(ProjectionKind kind);
std::optional<ProjectionKind> projectionKindFromString(std::string_view name);

struct Projection {
    ProjectionKind kind = ProjectionKind::Edge;
    sketch::Id curve = 0;
    sketch::Id point = 0;
    TopoRef ref;
};

struct SketchFeature {
    gp_Ax3 plane = originPlane(OriginPlane::XY);
    std::string planeName = "XY";
    FeatureId planeFeature = 0;
    std::optional<TopoRef> face;
    sketch::Sketch sketch;
    std::vector<Projection> projections;
};

enum class PlaneKind { Offset, Angle, Midplane };
std::string_view toString(PlaneKind kind);
std::optional<PlaneKind> planeKindFromString(std::string_view name);

struct PlaneFeature {
    PlaneKind kind = PlaneKind::Offset;
    gp_Ax3 base = originPlane(OriginPlane::XY);
    std::string baseName;
    gp_Pnt center;
    double offset = 10.0;
    gp_Ax1 hinge;
    double angleDegrees = 45.0;
    gp_Ax3 second = originPlane(OriginPlane::XY);
    std::string secondName;
    gp_Pnt secondCenter;
};

struct ConstructionPlane {
    gp_Ax3 frame;
    gp_Pnt center;
};
ConstructionPlane constructionPlane(const PlaneFeature& plane);

enum class AxisSource { Edge, Cylinder, TwoPoints, FaceNormal };
std::string_view toString(AxisSource source);
std::optional<AxisSource> axisSourceFromString(std::string_view name);

std::optional<gp_Ax1> axisThrough(const gp_Pnt& a, const gp_Pnt& b);

struct AxisFeature {
    AxisSource kind = AxisSource::Edge;
    gp_Ax1 axis;
    std::string baseName;
};

struct PointFeature {
    gp_Pnt point;
    std::string baseName;
};

enum class Operation { NewBody, Join, Cut, Intersect };
std::string_view toString(Operation op);
std::optional<Operation> operationFromString(std::string_view name);

struct ProfilePick {
    ProfilePick() = default;
    ProfilePick(sketch::Vec2 at) : point(at) {}
    ProfilePick(sketch::Vec2 at, std::vector<sketch::Id> outer) : point(at), curves(std::move(outer)) {}

    sketch::Vec2 point;
    std::vector<sketch::Id> curves;
};

struct ProfileRef {
    FeatureId sketch = 0;
    PickList<ProfilePick> seeds;
};

enum class ExtrudeExtent { OneSide, Symmetric, TwoSides };
std::string_view toString(ExtrudeExtent extent);
std::optional<ExtrudeExtent> extrudeExtentFromString(std::string_view name);

enum class ExtrudeEnd { Distance, ToObject, All };
std::string_view toString(ExtrudeEnd end);
std::optional<ExtrudeEnd> extrudeEndFromString(std::string_view name);

struct ExtrudeFeature {
    ProfileRef profiles;
    double distance = 10.0;
    ExtrudeExtent extent = ExtrudeExtent::OneSide;
    double secondDistance = 10.0;
    Operation operation = Operation::NewBody;
    std::string bodyName;
    ExtrudeEnd end = ExtrudeEnd::Distance;
    std::optional<TopoRef> toFace;
    FeatureId toPlane = 0;
    double taperDegrees = 0.0;
};

enum class AxisKind { SketchLine, X, Y, Z, Construction };
std::string_view toString(AxisKind kind);
std::optional<AxisKind> axisKindFromString(std::string_view name);

struct AxisRef {
    AxisKind kind = AxisKind::Z;
    FeatureId sketch = 0;
    sketch::Id line = 0;
    FeatureId construction = 0;
};

struct RevolveFeature {
    ProfileRef profiles;
    AxisRef axis;
    double angleDegrees = 360.0;
    Operation operation = Operation::NewBody;
    std::string bodyName;
};

struct FilletSet {
    std::vector<TopoRef> edges;
    double radius = 1.0;
};

struct FilletFeature {
    std::vector<FilletSet> sets{FilletSet{}};
};

struct ChamferFeature {
    std::vector<TopoRef> edges;
    double distance = 1.0;
};

struct ShellFeature {
    std::vector<TopoRef> faces;
    double thickness = 2.0;
    bool inside = true;
};

enum class PatternKind { Linear, Circular };

inline constexpr int kMinPatternCount = 2;
inline constexpr int kMaxPatternCount = 100;

struct PatternFeature {
    BodyKey body;
    PatternKind kind = PatternKind::Linear;
    AxisRef axis{AxisKind::X, 0, 0};
    int count = 3;
    double spacing = 20.0;
    double angleDegrees = 360.0;
};

struct ImportFeature {
    std::string source;
    std::vector<geometry::StepPart> parts;

    bool lacksShapes() const
    {
        return std::ranges::any_of(parts, [](const geometry::StepPart& part) { return part.shape.IsNull(); });
    }
};

struct OffsetFaceFeature {
    std::vector<TopoRef> faces;
    double distance = 5.0;
};

enum class HoleKind { Simple, Counterbore, Countersink };
std::string_view toString(HoleKind kind);
std::optional<HoleKind> holeKindFromString(std::string_view name);

struct HoleFeature {
    HoleKind kind = HoleKind::Simple;
    PickList<TopoRef> facePoints;
    FeatureId sketch = 0;
    PickList<sketch::Id> sketchPoints;
    double diameter = 5.0;
    double depth = 10.0;
    bool throughAll = false;
    double headDiameter = 9.0;
    double headDepth = 3.0;
    double countersinkAngle = 90.0;
    double tipAngle = 118.0;
    bool flip = false;
};

struct MovedBody {
    MovedBody(const BodyKey& moved) : key(moved) {} // NOLINT(google-explicit-constructor) a body alone has no name yet
    MovedBody(FeatureId feature, int part) : key{feature, part} {}

    BodyKey key;
    std::string copyName;
};

struct MoveFeature {
    PickList<MovedBody> bodies;
    gp_Vec translation{0.0, 0.0, 0.0};
    AxisKind rotateAxis = AxisKind::Z;
    double angleDegrees = 0.0;
    gp_Pnt pivot;
    bool copy = false;
};

struct AppearanceFeature {
    std::vector<BodyKey> bodies;
    std::vector<TopoRef> faces;
    std::optional<geometry::Color> color;
    bool clear = false;
};

struct CombineFeature {
    BodyKey target;
    PickList<BodyKey> tools;
    Operation operation = Operation::Join;
    bool keepTools = false;
};

using FeatureData =
    std::variant<SketchFeature, ExtrudeFeature, RevolveFeature, FilletFeature, ChamferFeature, ShellFeature,
                 PatternFeature, ImportFeature, PlaneFeature, OffsetFaceFeature, HoleFeature, MoveFeature, AxisFeature,
                 PointFeature, AppearanceFeature, CombineFeature>;

enum class Take { One, EveryPiece, Drilled };

std::string_view typeName(const FeatureData& data);
const std::vector<std::string_view>& typeNames();
Take takeOf(const FeatureData& data);
FeatureId profileSketchOf(const FeatureData& data);

struct Feature {
    FeatureId id = 0;
    std::string name;
    bool suppressed = false;
    FeatureData data;
    std::map<std::string, std::string> expressions;
};

template <typename... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};

template <typename Source, typename Target>
using LikeConst = std::conditional_t<std::is_const_v<Source>, const Target, Target>;

template <typename Visit>
void forEachPickList(FeatureData& data, Visit&& visit)
{
    std::visit(Overloaded{
                   [](SketchFeature&) {},
                   [&](ExtrudeFeature& f) { visit(f.profiles.seeds); },
                   [&](RevolveFeature& f) { visit(f.profiles.seeds); },
                   [](FilletFeature&) {},
                   [](ChamferFeature&) {},
                   [](ShellFeature&) {},
                   [](PatternFeature&) {},
                   [](ImportFeature&) {},
                   [](PlaneFeature&) {},
                   [](OffsetFaceFeature&) {},
                   [&](HoleFeature& f) {
                       visit(f.facePoints);
                       visit(f.sketchPoints);
                   },
                   [&](MoveFeature& f) { visit(f.bodies); },
                   [](AxisFeature&) {},
                   [](PointFeature&) {},
                   [](AppearanceFeature&) {},
                   [&](CombineFeature& f) { visit(f.tools); },
               },
               data);
}

enum class RefTo { Face, Edge, Vertex };

template <typename Data, typename Visit>
void forEachRef(Data& data, Visit&& visit)
{
    const auto visitAll = [&](auto& refs, RefTo to) {
        for (auto& ref : refs) {
            visit(ref, to);
        }
    };
    const auto visitFace = [&](auto& ref) {
        if (ref) {
            visit(*ref, RefTo::Face);
        }
    };
    std::visit(Overloaded{
                   [&](LikeConst<Data, SketchFeature>& f) {
                       visitFace(f.face);
                       for (auto& link : f.projections) {
                           visit(link.ref, link.kind == ProjectionKind::Vertex ? RefTo::Vertex : RefTo::Edge);
                       }
                   },
                   [&](LikeConst<Data, ExtrudeFeature>& f) { visitFace(f.toFace); },
                   [](LikeConst<Data, RevolveFeature>&) {},
                   [&](LikeConst<Data, FilletFeature>& f) {
                       for (auto& set : f.sets) {
                           visitAll(set.edges, RefTo::Edge);
                       }
                   },
                   [&](LikeConst<Data, ChamferFeature>& f) { visitAll(f.edges, RefTo::Edge); },
                   [&](LikeConst<Data, ShellFeature>& f) { visitAll(f.faces, RefTo::Face); },
                   [](LikeConst<Data, PatternFeature>&) {},
                   [](LikeConst<Data, ImportFeature>&) {},
                   [](LikeConst<Data, PlaneFeature>&) {},
                   [&](LikeConst<Data, OffsetFaceFeature>& f) { visitAll(f.faces, RefTo::Face); },
                   [&](LikeConst<Data, HoleFeature>& f) { visitAll(f.facePoints, RefTo::Face); },
                   [](LikeConst<Data, MoveFeature>&) {},
                   [](LikeConst<Data, AxisFeature>&) {},
                   [](LikeConst<Data, PointFeature>&) {},
                   [&](LikeConst<Data, AppearanceFeature>& f) { visitAll(f.faces, RefTo::Face); },
                   [](LikeConst<Data, CombineFeature>&) {},
               },
               data);
}

} // namespace kalve137::core
