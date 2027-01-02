// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/serialization.h"

#include "core/parameter_table.h"
#include "core/projection.h"
#include "core/stored_picks.h"
#include "geometry/exchange.h"
#include "log/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>

namespace kalve137::core {

namespace {

using core::toJson;
using nlohmann::json;

constexpr const char* kShapeBlocks = "shape_blocks";

json toJson(const gp_Dir& d)
{
    return json::array({d.X(), d.Y(), d.Z()});
}

gp_Dir dirFrom(const json& j)
{
    return gp_Dir(j.at(0).get<double>(), j.at(1).get<double>(), j.at(2).get<double>());
}

json planeToJson(const gp_Ax3& plane)
{
    return {{"origin", toJson(plane.Location())},
            {"normal", toJson(plane.Direction())},
            {"x_dir", toJson(plane.XDirection())}};
}

gp_Ax3 planeFrom(const json& j)
{
    return gp_Ax3(pointFrom(j.at("origin")), dirFrom(j.at("normal")), dirFrom(j.at("x_dir")));
}

sketch::Id highestId(const sketch::Sketch& s)
{
    sketch::Id highest = 0;
    const auto include = [&highest](const auto& items) {
        if (!items.empty()) {
            highest = std::max(highest, items.rbegin()->first);
        }
    };
    include(s.points());
    include(s.curves());
    include(s.constraints());
    return highest;
}

json sketchToJson(const sketch::Sketch& s)
{
    json points = json::array();
    for (const auto& [id, p] : s.points()) {
        json point = {{"id", id}, {"x", p.pos.x}, {"y", p.pos.y}, {"fixed", p.fixed}};
        if (p.projected) {
            point["projected"] = true;
        }
        points.push_back(std::move(point));
    }
    json curves = json::array();
    for (const auto& [id, c] : s.curves()) {
        json curve = {{"id", id},           {"kind", sketch::toString(c.kind)}, {"points", c.points},
                      {"radius", c.radius}, {"construction", c.construction},   {"fixed", c.fixed}};
        if (c.projected) {
            curve["projected"] = true;
        }
        curves.push_back(std::move(curve));
    }
    json constraints = json::array();
    for (const auto& [id, c] : s.constraints()) {
        json constraint = {{"id", id}, {"kind", sketch::toString(c.kind)}, {"refs", c.refs}, {"value", c.value}};
        if (c.labelOffset) {
            constraint["label"] = {c.labelOffset->x, c.labelOffset->y};
        }
        if (!c.sides.empty()) {
            constraint["sides"] = c.sides;
        }
        if (c.kind == sketch::ConstraintKind::Offset) {
            json joints = json::array();
            for (const sketch::OffsetJoint& joint : c.joints) {
                joints.push_back({{"point", joint.point}, {"tangent", joint.tangent}});
            }
            constraint["joints"] = std::move(joints);
        }
        if (!c.expression.empty()) {
            constraint["expression"] = c.expression;
        }
        constraints.push_back(std::move(constraint));
    }
    json result = {{"points", points}, {"curves", curves}, {"constraints", constraints}};
    if (s.nextId() > highestId(s) + 1) {
        result["next_id"] = s.nextId();
    }
    return result;
}

sketch::Sketch sketchFrom(const json& j)
{
    sketch::Sketch s;
    for (const json& p : j.at("points")) {
        s.insertPoint(p.at("id").get<int>(), {{p.at("x").get<double>(), p.at("y").get<double>()},
                                              p.at("fixed").get<bool>(),
                                              p.value("projected", false)});
    }
    for (const json& c : j.at("curves")) {
        const auto kind = sketch::curveKindFromString(c.at("kind").get<std::string>());
        if (!kind) {
            throw std::runtime_error("Unknown sketch curve kind " + c.at("kind").get<std::string>());
        }
        sketch::Curve curve;
        curve.kind = *kind;
        curve.points = c.at("points").get<std::vector<int>>();
        curve.radius = c.at("radius").get<double>();
        curve.construction = c.at("construction").get<bool>();
        curve.fixed = c.at("fixed").get<bool>();
        curve.projected = c.value("projected", false);
        s.insertCurve(c.at("id").get<int>(), std::move(curve));
    }
    for (const json& c : j.at("constraints")) {
        const auto kind = sketch::constraintKindFromString(c.at("kind").get<std::string>());
        if (!kind) {
            throw std::runtime_error("Unknown sketch constraint kind " + c.at("kind").get<std::string>());
        }
        sketch::Constraint constraint{*kind, c.at("refs").get<std::vector<int>>(), c.at("value").get<double>()};
        if (const auto label = c.find("label"); label != c.end()) {
            const auto xy = label->get<std::array<double, 2>>();
            constraint.labelOffset = sketch::Vec2{xy[0], xy[1]};
        }
        constraint.sides = c.value("sides", std::vector<int>());
        if (*kind == sketch::ConstraintKind::Offset || c.contains("joints")) {
            for (const json& joint : c.at("joints")) {
                constraint.joints.push_back({joint.at("point").get<int>(), joint.at("tangent").get<bool>()});
            }
        }
        constraint.expression = c.value("expression", std::string());
        s.insertConstraint(c.at("id").get<int>(), std::move(constraint));
    }
    s.raiseNextId(j.value("next_id", 0));
    if (const std::optional<std::string> problem = sketch::validate(s)) {
        throw std::runtime_error("A sketch in the design is damaged: " + *problem);
    }
    return s;
}

template <typename Parse>
auto enumFrom(const json& j, Parse parse, const char* what)
{
    const std::string name = j.get<std::string>();
    const auto value = parse(name);
    if (!value) {
        throw std::runtime_error(std::string("Unknown ") + what + " " + name);
    }
    return *value;
}

Operation operationFrom(const json& j)
{
    return enumFrom(j, operationFromString, "operation");
}

json projectionsToJson(const std::vector<Projection>& projections)
{
    json result = json::array();
    for (const Projection& link : projections) {
        json entry = {{"kind", toString(link.kind)}, {"ref", refToJson(link.ref)}};
        if (link.curve != 0) {
            entry["curve"] = link.curve;
        }
        if (link.point != 0) {
            entry["point"] = link.point;
        }
        result.push_back(std::move(entry));
    }
    return result;
}

std::vector<Projection> projectionsFrom(const json& j)
{
    std::vector<Projection> result;
    for (const json& entry : j) {
        result.push_back({enumFrom(entry.at("kind"), projectionKindFromString, "projection kind"),
                          entry.value("curve", 0), entry.value("point", 0), refFrom(entry.at("ref"))});
    }
    return result;
}

json axisToJson(const AxisRef& axis)
{
    json result = {{"kind", toString(axis.kind)}, {"sketch", axis.sketch}, {"line", axis.line}};
    if (axis.construction != 0) {
        result["construction"] = axis.construction;
    }
    return result;
}

AxisRef axisFrom(const json& j)
{
    return {enumFrom(j.at("kind"), axisKindFromString, "axis"), j.at("sketch").get<int>(), j.at("line").get<int>(),
            j.value("construction", 0)};
}

json lineToJson(const gp_Ax1& line)
{
    return {{"origin", toJson(line.Location())}, {"direction", toJson(line.Direction())}};
}

gp_Ax1 lineFrom(const json& j)
{
    return gp_Ax1(pointFrom(j.at("origin")), dirFrom(j.at("direction")));
}

json planeFeatureToJson(const PlaneFeature& f)
{
    json result = {{"kind", toString(f.kind)},
                   {"base", planeToJson(f.base)},
                   {"base_name", f.baseName},
                   {"center", toJson(f.center)}};
    switch (f.kind) {
    case PlaneKind::Offset:
        result["offset"] = f.offset;
        break;
    case PlaneKind::Angle:
        result["hinge"] = lineToJson(f.hinge);
        result["angle"] = f.angleDegrees;
        break;
    case PlaneKind::Midplane:
        result["second"] = planeToJson(f.second);
        result["second_name"] = f.secondName;
        result["second_center"] = toJson(f.secondCenter);
        break;
    }
    return result;
}

PlaneFeature planeFeatureFrom(const json& j)
{
    PlaneFeature f;
    f.kind = enumFrom(j.at("kind"), planeKindFromString, "plane kind");
    f.base = planeFrom(j.at("base"));
    f.baseName = j.at("base_name").get<std::string>();
    f.center = pointFrom(j.at("center"));
    switch (f.kind) {
    case PlaneKind::Offset:
        f.offset = j.at("offset").get<double>();
        break;
    case PlaneKind::Angle:
        f.hinge = lineFrom(j.at("hinge"));
        f.angleDegrees = j.at("angle").get<double>();
        break;
    case PlaneKind::Midplane:
        f.second = planeFrom(j.at("second"));
        f.secondName = j.at("second_name").get<std::string>();
        f.secondCenter = pointFrom(j.at("second_center"));
        break;
    }
    return f;
}

json bodyToJson(const BodyKey& key)
{
    return json::array({key.feature, key.part});
}

BodyKey bodyFrom(const json& j)
{
    return {j.at(0).get<int>(), j.at(1).get<int>()};
}

json bodiesToJson(const std::vector<BodyKey>& keys)
{
    json bodies = json::array();
    std::ranges::transform(keys, std::back_inserter(bodies), bodyToJson);
    return bodies;
}

std::vector<BodyKey> bodiesFrom(const json& j)
{
    std::vector<BodyKey> keys;
    std::ranges::transform(j, std::back_inserter(keys), bodyFrom);
    return keys;
}

json holeToJson(const HoleFeature& f)
{
    json result = {{"kind", toString(f.kind)},    {"face_points", refsToJson(f.facePoints.items())},
                   {"sketch", f.sketch},          {"sketch_points", f.sketchPoints.items()},
                   {"diameter", f.diameter},      {"depth", f.depth},
                   {"through_all", f.throughAll}, {"head_diameter", f.headDiameter},
                   {"head_depth", f.headDepth},   {"countersink_angle", f.countersinkAngle},
                   {"tip_angle", f.tipAngle},     {"flip", f.flip}};
    putNumbers(result, "face_points", f.facePoints);
    putNumbers(result, "sketch_points", f.sketchPoints);
    return result;
}

HoleFeature holeFrom(const json& j)
{
    HoleFeature f;
    f.kind = enumFrom(j.at("kind"), holeKindFromString, "hole kind");
    f.facePoints = pickListFrom(j, "face_points", refsFrom(j.at("face_points")));
    f.sketch = j.at("sketch").get<int>();
    f.sketchPoints = pickListFrom(j, "sketch_points", j.at("sketch_points").get<std::vector<sketch::Id>>());
    f.diameter = j.at("diameter").get<double>();
    f.depth = j.at("depth").get<double>();
    f.throughAll = j.at("through_all").get<bool>();
    f.headDiameter = j.at("head_diameter").get<double>();
    f.headDepth = j.at("head_depth").get<double>();
    f.countersinkAngle = j.at("countersink_angle").get<double>();
    f.tipAngle = j.at("tip_angle").get<double>();
    f.flip = j.at("flip").get<bool>();
    return f;
}

json moveToJson(const MoveFeature& f)
{
    json bodies = json::array();
    std::vector<std::string> copyNames;
    for (const MovedBody& moved : f.bodies) {
        bodies.push_back(bodyToJson(moved.key));
        copyNames.push_back(moved.copyName);
    }
    while (!copyNames.empty() && copyNames.back().empty()) {
        copyNames.pop_back();
    }
    json result = {{"bodies", std::move(bodies)},
                   {"translation", toJson(f.translation)},
                   {"rotate_axis", toString(f.rotateAxis)},
                   {"angle", f.angleDegrees},
                   {"pivot", toJson(f.pivot)},
                   {"copy", f.copy},
                   {"copy_names", std::move(copyNames)}};
    putNumbers(result, "bodies", f.bodies);
    return result;
}

MoveFeature moveFrom(const json& j)
{
    MoveFeature f;
    const std::vector<BodyKey> keys = bodiesFrom(j.at("bodies"));
    std::vector<MovedBody> bodies(keys.begin(), keys.end());
    const auto copyNames = j.at("copy_names").get<std::vector<std::string>>();
    for (std::size_t i = 0; i < std::min(bodies.size(), copyNames.size()); ++i) {
        bodies[i].copyName = copyNames[i];
    }
    f.bodies = pickListFrom(j, "bodies", std::move(bodies));
    f.translation = vecFrom(j.at("translation"));
    f.rotateAxis = enumFrom(j.at("rotate_axis"), axisKindFromString, "axis");
    f.angleDegrees = j.at("angle").get<double>();
    f.pivot = pointFrom(j.at("pivot"));
    f.copy = j.at("copy").get<bool>();
    return f;
}

json appearanceToJson(const AppearanceFeature& f)
{
    json result = {{"bodies", bodiesToJson(f.bodies)}, {"faces", refsToJson(f.faces)}};
    if (f.color) {
        result["color"] = json::array({f.color->red, f.color->green, f.color->blue});
    }
    if (f.clear) {
        result["clear"] = true;
    }
    return result;
}

AppearanceFeature appearanceFrom(const json& j)
{
    AppearanceFeature f;
    f.bodies = bodiesFrom(j.at("bodies"));
    f.faces = refsFrom(j.at("faces"));
    if (j.contains("color")) {
        const json& c = j.at("color");
        f.color = geometry::Color{c.at(0).get<double>(), c.at(1).get<double>(), c.at(2).get<double>()};
    }
    f.clear = j.value("clear", false);
    return f;
}

json combineToJson(const CombineFeature& f)
{
    json result = {{"target", bodyToJson(f.target)},
                   {"tools", bodiesToJson(f.tools.items())},
                   {"operation", toString(f.operation)},
                   {"keep_tools", f.keepTools}};
    putNumbers(result, "tools", f.tools);
    return result;
}

CombineFeature combineFrom(const json& j)
{
    CombineFeature f;
    f.target = bodyFrom(j.at("target"));
    f.tools = pickListFrom(j, "tools", bodiesFrom(j.at("tools")));
    f.operation = operationFrom(j.at("operation"));
    if (f.operation == Operation::NewBody) {
        throw std::runtime_error("The design file is damaged: a combine can't make a new body");
    }
    f.keepTools = j.at("keep_tools").get<bool>();
    return f;
}

json dataToJson(const FeatureData& data, ShapeStore& shapes)
{
    return std::visit(
        Overloaded{
            [](const SketchFeature& f) -> json {
                json result = {
                    {"plane", planeToJson(f.plane)}, {"plane_name", f.planeName}, {"sketch", sketchToJson(f.sketch)}};
                if (f.planeFeature != 0) {
                    result["plane_feature"] = f.planeFeature;
                }
                if (f.face) {
                    result["face"] = refToJson(*f.face);
                }
                if (!f.projections.empty()) {
                    result["projections"] = projectionsToJson(f.projections);
                }
                return result;
            },
            [](const PlaneFeature& f) -> json { return planeFeatureToJson(f); },
            [](const OffsetFaceFeature& f) -> json {
                return {{"faces", refsToJson(f.faces)}, {"distance", f.distance}};
            },
            [](const HoleFeature& f) -> json { return holeToJson(f); },
            [](const MoveFeature& f) -> json { return moveToJson(f); },
            [](const AxisFeature& f) -> json {
                return {{"source", toString(f.kind)}, {"axis", lineToJson(f.axis)}, {"base_name", f.baseName}};
            },
            [](const PointFeature& f) -> json { return {{"point", toJson(f.point)}, {"base_name", f.baseName}}; },
            [](const AppearanceFeature& f) -> json { return appearanceToJson(f); },
            [](const CombineFeature& f) -> json { return combineToJson(f); },
            [](const ExtrudeFeature& f) -> json {
                json result = {{"profiles", profilesToJson(f.profiles)}, {"distance", f.distance},
                               {"extent", toString(f.extent)},           {"second_distance", f.secondDistance},
                               {"operation", toString(f.operation)},     {"body_name", f.bodyName}};
                if (f.end != ExtrudeEnd::Distance) {
                    result["end"] = toString(f.end);
                }
                if (f.toFace) {
                    result["to_face"] = refToJson(*f.toFace);
                }
                if (f.toPlane != 0) {
                    result["to_plane"] = f.toPlane;
                }
                if (f.taperDegrees != 0.0) {
                    result["taper"] = f.taperDegrees;
                }
                return result;
            },
            [](const RevolveFeature& f) -> json {
                return {{"profiles", profilesToJson(f.profiles)},
                        {"axis", axisToJson(f.axis)},
                        {"angle", f.angleDegrees},
                        {"operation", toString(f.operation)},
                        {"body_name", f.bodyName}};
            },
            [](const FilletFeature& f) -> json {
                json sets = json::array();
                for (const FilletSet& set : f.sets) {
                    sets.push_back({{"edges", refsToJson(set.edges)}, {"radius", set.radius}});
                }
                return {{"sets", std::move(sets)}};
            },
            [](const ChamferFeature& f) -> json { return {{"edges", refsToJson(f.edges)}, {"distance", f.distance}}; },
            [](const ShellFeature& f) -> json {
                return {{"faces", refsToJson(f.faces)}, {"thickness", f.thickness}, {"inside", f.inside}};
            },
            [](const PatternFeature& f) -> json {
                return {{"body", f.body.feature},
                        {"body_part", f.body.part},
                        {"kind", f.kind == PatternKind::Circular ? "circular" : "linear"},
                        {"axis", axisToJson(f.axis)},
                        {"count", f.count},
                        {"spacing", f.spacing},
                        {"angle", f.angleDegrees}};
            },
            [&](const ImportFeature& f) -> json {
                json parts = json::array();
                for (const geometry::StepPart& part : f.parts) {
                    json entry = {{"name", part.name}};
                    if (!part.shape.IsNull()) {
                        entry["shape"] = shapes.put(part.shape);
                    }
                    if (part.color) {
                        entry["color"] = json::array({part.color->red, part.color->green, part.color->blue});
                    }
                    if (const auto faces = part.faceColors.toIndices(part.shape); !faces.empty()) {
                        json colors = json::array();
                        for (const auto& [index, color] : faces) {
                            colors.push_back(json::array({index, color.red, color.green, color.blue}));
                        }
                        entry["face_colors"] = std::move(colors);
                    }
                    if (!part.path.empty()) {
                        entry["path"] = part.path;
                    }
                    parts.push_back(std::move(entry));
                }
                return {{"source", f.source}, {"parts", std::move(parts)}};
            },
        },
        data);
}

using ShapeSource = std::function<TopoDS_Shape(const std::string&)>;

FeatureData dataFrom(const std::string& type, const json& j, const ShapeSource& shapeOf)
{
    if (type == "sketch") {
        SketchFeature f;
        f.plane = planeFrom(j.at("plane"));
        f.planeName = j.at("plane_name").get<std::string>();
        f.planeFeature = j.value("plane_feature", 0);
        if (j.contains("face")) {
            f.face = refFrom(j.at("face"));
        }
        f.sketch = sketchFrom(j.at("sketch"));
        if (const auto projections = j.find("projections"); projections != j.end()) {
            f.projections = projectionsFrom(*projections);
        }
        if (const std::optional<std::string> problem = validateProjections(f)) {
            throw std::runtime_error("A sketch in the design is damaged: " + *problem);
        }
        return f;
    }
    if (type == "plane") {
        return planeFeatureFrom(j);
    }
    if (type == "offset_face") {
        return OffsetFaceFeature{refsFrom(j.at("faces")), j.at("distance").get<double>()};
    }
    if (type == "hole") {
        return holeFrom(j);
    }
    if (type == "move") {
        return moveFrom(j);
    }
    if (type == "axis") {
        return AxisFeature{enumFrom(j.at("source"), axisSourceFromString, "axis source"), lineFrom(j.at("axis")),
                           j.at("base_name").get<std::string>()};
    }
    if (type == "point") {
        return PointFeature{pointFrom(j.at("point")), j.at("base_name").get<std::string>()};
    }
    if (type == "appearance") {
        return appearanceFrom(j);
    }
    if (type == "combine") {
        return combineFrom(j);
    }
    if (type == "extrude") {
        ExtrudeFeature f;
        f.profiles = profilesFrom(j.at("profiles"));
        f.distance = j.at("distance").get<double>();
        f.extent = enumFrom(j.at("extent"), extrudeExtentFromString, "extent");
        f.secondDistance = j.at("second_distance").get<double>();
        f.operation = operationFrom(j.at("operation"));
        f.bodyName = j.at("body_name").get<std::string>();
        if (j.contains("end")) {
            f.end = enumFrom(j.at("end"), extrudeEndFromString, "extrude end");
        }
        if (j.contains("to_face")) {
            f.toFace = refFrom(j.at("to_face"));
        }
        f.toPlane = j.value("to_plane", 0);
        f.taperDegrees = j.value("taper", 0.0);
        return f;
    }
    if (type == "revolve") {
        RevolveFeature f;
        f.profiles = profilesFrom(j.at("profiles"));
        f.axis = axisFrom(j.at("axis"));
        f.angleDegrees = j.at("angle").get<double>();
        f.operation = operationFrom(j.at("operation"));
        f.bodyName = j.at("body_name").get<std::string>();
        return f;
    }
    if (type == "fillet") {
        FilletFeature f;
        f.sets.clear();
        for (const json& set : j.at("sets")) {
            f.sets.push_back({refsFrom(set.at("edges")), set.at("radius").get<double>()});
        }
        if (f.sets.empty()) {
            throw std::runtime_error("The design file is damaged: a fillet has no sets");
        }
        return f;
    }
    if (type == "chamfer") {
        return ChamferFeature{refsFrom(j.at("edges")), j.at("distance").get<double>()};
    }
    if (type == "shell") {
        return ShellFeature{refsFrom(j.at("faces")), j.at("thickness").get<double>(), j.at("inside").get<bool>()};
    }
    if (type == "pattern") {
        PatternFeature f;
        f.body = {j.at("body").get<int>(), j.at("body_part").get<int>()};
        f.kind = j.at("kind").get<std::string>() == "circular" ? PatternKind::Circular : PatternKind::Linear;
        f.axis = axisFrom(j.at("axis"));
        f.count = j.at("count").get<int>();
        f.spacing = j.at("spacing").get<double>();
        f.angleDegrees = j.at("angle").get<double>();
        return f;
    }
    if (type == "import") {
        ImportFeature f;
        f.source = j.at("source").get<std::string>();
        for (const json& part : j.at("parts")) {
            geometry::StepPart p{.name = part.at("name").get<std::string>()};
            if (part.contains("shape")) {
                p.shape = shapeOf(part.at("shape").get<std::string>());
            }
            if (part.contains("color")) {
                const json& c = part.at("color");
                p.color = geometry::Color{c.at(0).get<double>(), c.at(1).get<double>(), c.at(2).get<double>()};
            }
            if (part.contains("face_colors")) {
                std::vector<std::pair<int, geometry::Color>> faces;
                for (const json& c : part.at("face_colors")) {
                    faces.emplace_back(c.at(0).get<int>(), geometry::Color{c.at(1).get<double>(), c.at(2).get<double>(),
                                                                           c.at(3).get<double>()});
                }
                p.faceColors = geometry::FaceColors::fromIndices(p.shape, faces);
            }
            p.path = part.value("path", std::vector<std::string>());
            f.parts.push_back(std::move(p));
        }
        return f;
    }
    throw std::runtime_error("Unknown feature type " + type);
}

json visibilityToJson(const Document& document)
{
    const Visibility& visibility = document.visibility();
    json result = json::object();
    if (visibility.origin) {
        result["origin"] = true;
    }
    json features = json::array();
    for (const auto& [id, visible] : visibility.features) {
        if (document.find(id) != nullptr && visible != document.isVisibleByDefault(id)) {
            features.push_back({{"id", id}, {"visible", visible}});
        }
    }
    if (!features.empty()) {
        result["features"] = std::move(features);
    }
    json bodies = json::array();
    for (const BodyKey& key : visibility.hiddenBodies) {
        if (document.find(key.feature) != nullptr) {
            bodies.push_back(bodyToJson(key));
        }
    }
    if (!bodies.empty()) {
        result["hidden_bodies"] = std::move(bodies);
    }
    return result;
}

Visibility visibilityFrom(const json& j, const Document& document)
{
    Visibility visibility;
    visibility.origin = j.value("origin", false);
    for (const json& item : j.value("features", json::array())) {
        const FeatureId id = item.at("id").get<int>();
        const bool visible = item.at("visible").get<bool>();
        if (document.find(id) != nullptr) {
            visibility.features[id] = visible;
        }
    }
    for (const json& item : j.value("hidden_bodies", json::array())) {
        const BodyKey key = bodyFrom(item);
        if (document.find(key.feature) != nullptr) {
            visibility.hiddenBodies.insert(key);
        }
    }
    return visibility;
}

json parseDesign(const std::string& text)
{
    json root = json::parse(text);
    if (root.value("format", std::string()) != "kalve137-design") {
        throw std::runtime_error("Not a Kalve 137 design file");
    }
    const int version = root.value("version", 0);
    if (version > kDesignFormatVersion) {
        throw std::runtime_error("The design was saved by a newer Kalve 137 (format version " +
                                 std::to_string(version) + ")");
    }
    if (version < kDesignFormatVersion) {
        throw std::runtime_error("The design was saved by an older Kalve 137 (format version " +
                                 std::to_string(version) + ") and this version can't open it");
    }
    return root;
}

[[noreturn]] void refuseJson(const json::exception& error)
{
    K137_INFO(Io, "The design file is damaged: {}", error.what());
    throw std::runtime_error("The design file is damaged");
}

Document documentFrom(const json& root, const ShapeSource& shapeOf)
{
    std::vector<Feature> features;
    std::set<FeatureId> ids;
    for (const json& f : root.at("features")) {
        Feature feature;
        feature.id = f.at("id").get<int>();
        if (feature.id <= 0 || !ids.insert(feature.id).second) {
            throw std::runtime_error("The design file is damaged: feature id " + std::to_string(feature.id) +
                                     " is not unique");
        }
        feature.name = f.at("name").get<std::string>();
        feature.suppressed = f.at("suppressed").get<bool>();
        feature.data = dataFrom(f.at("type").get<std::string>(), f.at("data"), shapeOf);
        feature.expressions = f.at("data").value("expressions", std::map<std::string, std::string>());
        features.push_back(std::move(feature));
    }
    Document document;
    document.restore(std::move(features), root.at("marker").get<std::size_t>(),
                     root.at("counters").get<std::map<std::string, int>>(), root.at("next_id").get<int>());
    if (const auto list = root.find("parameters"); list != root.end()) {
        std::vector<Parameter> parameters;
        for (const json& p : list->get<std::vector<json>>()) {
            parameters.push_back({p.at("name").get<std::string>(), p.at("expression").get<std::string>()});
        }
        document.setParameters(std::move(parameters));
    }
    if (const auto visibility = root.find("visibility"); visibility != root.end()) {
        document.visibility() = visibilityFrom(*visibility, document);
    }
    if (const std::optional<ExpressionError> error = applyStoredParameters(document)) {
        throw std::runtime_error("The design file is damaged: " + error->message);
    }
    return document;
}

bool isFinite(const json& value)
{
    if (value.is_structured()) {
        return std::ranges::all_of(value, isFinite);
    }
    return !value.is_number_float() || std::isfinite(value.get<double>());
}

void checkReadable(const json& root)
{
    try {
        if (!isFinite(root)) {
            throw std::runtime_error("It holds a number that is not finite");
        }
        documentFrom(root, [](const std::string&) { return TopoDS_Shape(); });
    } catch (const std::exception& error) {
        throw std::runtime_error("The design was not saved, it could not be opened again. " +
                                 std::string(error.what()));
    }
}

json designToJson(const Document& document, ShapeStore& shapes)
{
    json features = json::array();
    for (const Feature& feature : document.features()) {
        json data = dataToJson(feature.data, shapes);
        if (!feature.expressions.empty()) {
            data["expressions"] = feature.expressions;
        }
        features.push_back({{"id", feature.id},
                            {"type", typeName(feature.data)},
                            {"name", feature.name},
                            {"suppressed", feature.suppressed},
                            {"data", std::move(data)}});
    }
    json root = {{"format", "kalve137-design"}, {"version", kDesignFormatVersion}, {"units", "mm"},
                 {"marker", document.marker()}, {"next_id", document.nextId()},    {"counters", document.counters()},
                 {"features", features}};
    if (!document.parameters().empty()) {
        json parameters = json::array();
        for (const Parameter& parameter : document.parameters()) {
            parameters.push_back({{"name", parameter.name}, {"expression", parameter.expression}});
        }
        root["parameters"] = std::move(parameters);
    }
    if (json visibility = visibilityToJson(document); !visibility.empty()) {
        root["visibility"] = std::move(visibility);
    }
    return root;
}

using ShapeKeys = std::vector<std::vector<std::string>>;

ShapeKeys shapesOfImports(const json& root)
{
    ShapeKeys imports;
    for (const json& feature : root.at("features")) {
        if (feature.at("type") != "import") {
            continue;
        }
        std::vector<std::string>& keys = imports.emplace_back();
        for (const json& part : feature.at("data").at("parts")) {
            if (part.contains("shape")) {
                keys.push_back(part.at("shape").get<std::string>());
            }
        }
    }
    return imports;
}

std::vector<ShapeBlock> blocksOf(const json& root, std::vector<std::string> packed)
{
    std::vector<ShapeBlock> blocks;
    for (std::vector<std::string>& keys : root.value(kShapeBlocks, ShapeKeys())) {
        const std::size_t index = blocks.size();
        blocks.push_back({std::move(keys), index < packed.size() ? std::move(packed[index]) : std::string()});
    }
    return blocks;
}

std::set<std::string> shapesMissing(const json& root, const ShapeBytes& bytes)
{
    std::set<std::string> missing;
    for (const std::vector<std::string>& keys : shapesOfImports(root)) {
        std::ranges::copy_if(keys, std::inserter(missing, missing.end()),
                             [&bytes](const std::string& key) { return !bytes.contains(key); });
    }
    return missing;
}

Document documentIn(DesignFile file, ShapeStore& shapes, const FindShapes& findMissing)
{
    const json root = parseDesign(file.text);
    std::vector<ShapeBlock> blocks = blocksOf(root, std::move(file.blocks));
    const bool opensWithoutShapes = !blocks.empty() || !shapes.folder().empty();
    ShapeBytes bytes = unpackIntact(blocks);
    if (findMissing) {
        if (std::set<std::string> missing = shapesMissing(root, bytes); !missing.empty()) {
            std::vector<ShapeBlock> found = findMissing(std::move(missing));
            bytes.merge(unpackIntact(found));
            std::ranges::move(found, std::back_inserter(blocks));
        }
    }
    Document document = documentFrom(root, [&](const std::string& key) {
        try {
            const auto found = bytes.find(key);
            return found == bytes.end() ? shapes.get(key) : shapes.restore(key, found->second);
        } catch (const std::runtime_error& error) {
            if (!opensWithoutShapes) {
                throw;
            }
            K137_INFO(Io, "A shape can't be read here: {}", error.what());
            shapes.countLost();
            return TopoDS_Shape();
        }
    });
    shapes.hold(std::move(blocks));
    return document;
}

std::string textOf(const json& root)
{
    return root.dump(2) + "\n";
}

} // namespace

bool savesTheSame(const FeatureData& a, const FeatureData& b)
{
    ShapeStore shapes;
    const auto stored = [&shapes](FeatureData data) {
        forEachPickList(data, [](auto& list) { list.forgetUnusedNumbers(); });
        return dataToJson(data, shapes);
    };
    return a.index() == b.index() && stored(a) == stored(b);
}

std::string toJson(const Document& document, ShapeStore& shapes)
{
    return textOf(designToJson(document, shapes));
}

Document fromJson(const std::string& text, ShapeStore& shapes)
{
    try {
        return documentIn({text, {}}, shapes, {});
    } catch (const json::exception& error) {
        refuseJson(error);
    }
}

std::optional<FileStamp> saveDesign(const Document& document, const std::filesystem::path& path, ShapeStore& shapes,
                                    const std::function<bool()>& mayReplace)
{
    const std::size_t writesBefore = shapes.writes();
    json root = designToJson(document, shapes);
    checkReadable(root);
    std::string text;
    std::string contents;
    if (shapes.folder().empty()) {
        const std::vector<ShapeBlock>& blocks = shapes.pack(shapesOfImports(root));
        for (const ShapeBlock& block : blocks) {
            root[kShapeBlocks].push_back(block.keys);
        }
        text = textOf(root);
        contents = toFileBytes(text, blocks);
    } else {
        shapes.writeFiles();
        text = textOf(root);
        contents = text;
    }
    const std::optional<FileStamp> written =
        writeFileAtomically(path, contents, [&](const std::filesystem::path& unfinished) {
            const std::string onDisk = readFile(unfinished);
            if (onDisk != contents || textInFile(onDisk) != text) {
                throw std::runtime_error("Could not write " + log::utf8(path) + ", the disk gives back something else");
            }
            return !mayReplace || mayReplace();
        });
    if (!written) {
        return std::nullopt;
    }
    K137_INFO(Io, "Saved {} features ({} bytes, {} new shapes) to {}", document.features().size(), contents.size(),
              shapes.writes() - writesBefore, log::utf8(path));
    return written;
}

Document loadDesign(const std::filesystem::path& path, ShapeStore& shapes, const FindShapes& findMissing)
{
    const std::string contents = readFile(path);
    try {
        Document document = documentIn(fromFileBytes(contents), shapes, findMissing);
        K137_INFO(Io, "Loaded {} features ({} bytes) from {}", document.features().size(), contents.size(),
                  log::utf8(path));
        return document;
    } catch (const json::exception& error) {
        refuseJson(error);
    }
}

DesignInfo peekDesign(const std::filesystem::path& path)
{
    return describeDesign(textInFile(readFile(path)));
}

DesignInfo describeDesign(const std::string& text)
{
    try {
        const json root = parseDesign(text);
        DesignInfo info{.features = root.at("features").size(), .shapes = {}};
        for (const std::vector<std::string>& keys : shapesOfImports(root)) {
            info.shapes.insert(keys.begin(), keys.end());
        }
        return info;
    } catch (const json::exception& error) {
        refuseJson(error);
    }
}

std::string toShapePack(const std::vector<ShapeBlock>& blocks)
{
    json index = {{kShapeBlocks, json::array()}};
    for (const ShapeBlock& block : blocks) {
        index[kShapeBlocks].push_back(block.keys);
    }
    return toZipBytes(textOf(index), blocks);
}

std::vector<ShapeBlock> shapesInFile(const std::string& contents)
{
    try {
        DesignFile file = fromFileBytes(contents);
        std::vector<ShapeBlock> blocks = blocksOf(json::parse(file.text), std::move(file.blocks));
        std::erase_if(blocks, [](const ShapeBlock& block) { return block.packed.empty(); });
        return blocks;
    } catch (const json::exception& error) {
        refuseJson(error);
    }
}

} // namespace kalve137::core
