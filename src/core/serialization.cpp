// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/serialization.h"

#include "core/parameter_table.h"
#include "core/projection.h"
#include "geometry/exchange.h"
#include "log/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>

namespace kalve137::core {

namespace {

using nlohmann::json;

std::string utf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

json toJson(const gp_Pnt& p)
{
    return json::array({p.X(), p.Y(), p.Z()});
}

json toJson(const gp_Dir& d)
{
    return json::array({d.X(), d.Y(), d.Z()});
}

gp_Pnt pointFrom(const json& j)
{
    return gp_Pnt(j.at(0).get<double>(), j.at(1).get<double>(), j.at(2).get<double>());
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
        if (c.kind == sketch::ConstraintKind::Offset) {
            constraint["sides"] = c.sides;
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
        s.insertPoint(
            p.at("id").get<int>(),
            {{p.at("x").get<double>(), p.at("y").get<double>()}, p.value("fixed", false), p.value("projected", false)});
    }
    for (const json& c : j.at("curves")) {
        const auto kind = sketch::curveKindFromString(c.at("kind").get<std::string>());
        if (!kind) {
            throw std::runtime_error("Unknown sketch curve kind " + c.at("kind").get<std::string>());
        }
        sketch::Curve curve;
        curve.kind = *kind;
        curve.points = c.at("points").get<std::vector<int>>();
        curve.radius = c.value("radius", 0.0);
        curve.construction = c.value("construction", false);
        curve.fixed = c.value("fixed", false);
        curve.projected = c.value("projected", false);
        s.insertCurve(c.at("id").get<int>(), std::move(curve));
    }
    for (const json& c : j.at("constraints")) {
        const auto kind = sketch::constraintKindFromString(c.at("kind").get<std::string>());
        if (!kind) {
            throw std::runtime_error("Unknown sketch constraint kind " + c.at("kind").get<std::string>());
        }
        sketch::Constraint constraint{*kind, c.at("refs").get<std::vector<int>>(), c.value("value", 0.0)};
        if (const auto label = c.find("label"); label != c.end()) {
            const auto xy = label->get<std::array<double, 2>>();
            constraint.labelOffset = sketch::Vec2{xy[0], xy[1]};
        }
        constraint.sides = c.value("sides", std::vector<int>());
        if (const auto joints = c.find("joints"); joints != c.end()) {
            for (const json& joint : *joints) {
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

template <typename Pick>
void putNumbers(json& j, const std::string& key, const PickList<Pick>& list)
{
    if (!list.numbered()) {
        return;
    }
    const bool readsTheSameWithout = list.size() == 1 && list.next() == 1;
    if (!list.empty() && !readsTheSameWithout) {
        j[key + "_numbers"] = list.numbers();
    }
    if (list.next() > list.afterHighest()) {
        j[key + "_next"] = list.next();
    }
}

template <typename Pick>
PickList<Pick> pickListFrom(const json& j, const std::string& key, std::vector<Pick> picks)
{
    constexpr int kHighestNumber = 1'000'000'000;
    auto list = PickList<Pick>::withoutNumbers(std::move(picks));
    if (const auto stored = j.find(key + "_numbers"); stored != j.end()) {
        auto numbers = stored->get<std::vector<int>>();
        const std::set<int> given(numbers.begin(), numbers.end());
        if (numbers.size() != list.size() || given.size() != numbers.size() ||
            (!given.empty() && (*given.begin() < 0 || *given.rbegin() > kHighestNumber))) {
            throw std::runtime_error("The design file is damaged: picks and their numbers don't match");
        }
        list.setNumbers(std::move(numbers));
    }
    const int next = j.value(key + "_next", 0);
    if (next < 0 || next > kHighestNumber) {
        throw std::runtime_error("The design file is damaged: a pick number is out of range");
    }
    list.raiseNext(next);
    return list;
}

json profilesToJson(const ProfileRef& ref)
{
    json seeds = json::array();
    json curves = json::array();
    bool keyed = false;
    for (const ProfilePick& pick : ref.seeds) {
        seeds.push_back(json::array({pick.point.x, pick.point.y}));
        curves.push_back(pick.curves);
        keyed = keyed || !pick.curves.empty();
    }
    json result = {{"sketch", ref.sketch}, {"seeds", std::move(seeds)}};
    if (keyed) {
        result["curves"] = std::move(curves);
    }
    putNumbers(result, "seeds", ref.seeds);
    return result;
}

ProfileRef profilesFrom(const json& j)
{
    std::vector<ProfilePick> seeds;
    for (const json& seed : j.at("seeds")) {
        seeds.emplace_back(sketch::Vec2{seed.at(0).get<double>(), seed.at(1).get<double>()});
    }
    if (const auto curves = j.find("curves"); curves != j.end()) {
        if (curves->size() != seeds.size()) {
            throw std::runtime_error("The design file is damaged: profile picks and their curves don't match");
        }
        for (std::size_t i = 0; i < seeds.size(); ++i) {
            std::vector<sketch::Id>& ids = seeds[i].curves;
            ids = curves->at(i).get<std::vector<int>>();
            if (std::ranges::find(ids, 0) != ids.end()) {
                throw std::runtime_error("The design file is damaged: a profile pick names curve 0");
            }
            std::ranges::sort(ids);
        }
    }
    return {j.at("sketch").get<int>(), pickListFrom(j, "seeds", std::move(seeds))};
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

json refsToJson(const std::vector<TopoRef>& refs)
{
    json result = json::array();
    for (const TopoRef& ref : refs) {
        result.push_back({{"point", toJson(ref.point)}, {"names", ref.names}});
    }
    return result;
}

std::vector<TopoRef> refsFrom(const json& j)
{
    std::vector<TopoRef> result;
    for (const json& ref : j) {
        if (ref.is_array()) {
            result.push_back({pointFrom(ref), {}});
            continue;
        }
        result.push_back({pointFrom(ref.at("point")), ref.value("names", std::vector<std::string>())});
    }
    return result;
}

json projectionsToJson(const std::vector<Projection>& projections)
{
    json result = json::array();
    for (const Projection& link : projections) {
        json entry = {{"kind", toString(link.kind)}, {"ref", refsToJson({link.ref}).front()}};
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

TopoRef projectionRefFrom(const json& j)
{
    if (!j.is_object()) {
        throw std::runtime_error("The design file is damaged: a projection ref is not an object");
    }
    return {pointFrom(j.at("point")), j.at("names").get<std::vector<std::string>>()};
}

std::vector<Projection> projectionsFrom(const json& j)
{
    std::vector<Projection> result;
    for (const json& entry : j) {
        result.push_back({enumFrom(entry.at("kind"), projectionKindFromString, "projection kind"),
                          entry.value("curve", 0), entry.value("point", 0), projectionRefFrom(entry.at("ref"))});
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
    return {enumFrom(j.at("kind"), axisKindFromString, "axis"), j.value("sketch", 0), j.value("line", 0),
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

json vecToJson(const gp_Vec& v)
{
    return json::array({v.X(), v.Y(), v.Z()});
}

gp_Vec vecFrom(const json& j)
{
    return gp_Vec(j.at(0).get<double>(), j.at(1).get<double>(), j.at(2).get<double>());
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
    f.kind = j.contains("kind") ? enumFrom(j.at("kind"), planeKindFromString, "plane kind") : PlaneKind::Offset;
    f.base = planeFrom(j.at("base"));
    f.baseName = j.at("base_name").get<std::string>();
    f.center = pointFrom(j.at("center"));
    f.offset = j.value("offset", f.offset);
    if (j.contains("hinge")) {
        f.hinge = lineFrom(j.at("hinge"));
    }
    f.angleDegrees = j.value("angle", f.angleDegrees);
    if (j.contains("second")) {
        f.second = planeFrom(j.at("second"));
        f.secondName = j.value("second_name", std::string());
        f.secondCenter = pointFrom(j.at("second_center"));
    }
    return f;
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
    f.sketch = j.value("sketch", 0);
    f.sketchPoints = pickListFrom(j, "sketch_points", j.value("sketch_points", std::vector<sketch::Id>()));
    f.diameter = j.at("diameter").get<double>();
    f.depth = j.at("depth").get<double>();
    f.throughAll = j.value("through_all", false);
    f.headDiameter = j.value("head_diameter", f.headDiameter);
    f.headDepth = j.value("head_depth", f.headDepth);
    f.countersinkAngle = j.value("countersink_angle", f.countersinkAngle);
    f.tipAngle = j.value("tip_angle", f.tipAngle);
    f.flip = j.value("flip", false);
    return f;
}

json moveToJson(const MoveFeature& f)
{
    json bodies = json::array();
    std::vector<std::string> copyNames;
    for (const MovedBody& moved : f.bodies) {
        bodies.push_back(json::array({moved.key.feature, moved.key.part}));
        copyNames.push_back(moved.copyName);
    }
    while (!copyNames.empty() && copyNames.back().empty()) {
        copyNames.pop_back();
    }
    json result = {{"bodies", std::move(bodies)},
                   {"translation", vecToJson(f.translation)},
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
    std::vector<MovedBody> bodies;
    for (const json& key : j.at("bodies")) {
        bodies.emplace_back(key.at(0).get<int>(), key.at(1).get<int>());
    }
    const auto copyNames = j.value("copy_names", std::vector<std::string>());
    for (std::size_t i = 0; i < std::min(bodies.size(), copyNames.size()); ++i) {
        bodies[i].copyName = copyNames[i];
    }
    f.bodies = pickListFrom(j, "bodies", std::move(bodies));
    f.translation = vecFrom(j.at("translation"));
    f.rotateAxis = enumFrom(j.at("rotate_axis"), axisKindFromString, "axis");
    f.angleDegrees = j.value("angle", 0.0);
    f.pivot = pointFrom(j.at("pivot"));
    f.copy = j.value("copy", false);
    return f;
}

json appearanceToJson(const AppearanceFeature& f)
{
    json bodies = json::array();
    for (const BodyKey& key : f.bodies) {
        bodies.push_back(json::array({key.feature, key.part}));
    }
    json result = {{"bodies", std::move(bodies)}, {"faces", refsToJson(f.faces)}};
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
    for (const json& key : j.at("bodies")) {
        f.bodies.push_back({key.at(0).get<int>(), key.at(1).get<int>()});
    }
    f.faces = refsFrom(j.at("faces"));
    if (j.contains("color")) {
        const json& c = j.at("color");
        f.color = geometry::Color{c.at(0).get<double>(), c.at(1).get<double>(), c.at(2).get<double>()};
    }
    f.clear = j.value("clear", false);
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
                    result["face"] = refsToJson({*f.face}).front();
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
            [](const ExtrudeFeature& f) -> json {
                json result = {{"profiles", profilesToJson(f.profiles)}, {"distance", f.distance},
                               {"extent", toString(f.extent)},           {"second_distance", f.secondDistance},
                               {"operation", toString(f.operation)},     {"body_name", f.bodyName}};
                if (f.end != ExtrudeEnd::Distance) {
                    result["end"] = toString(f.end);
                }
                if (f.toFace) {
                    result["to_face"] = refsToJson({*f.toFace}).front();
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
                    json entry = {{"name", part.name}, {"shape", shapes.put(part.shape)}};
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

TopoDS_Shape partShapeFrom(const json& j, ShapeStore& shapes)
{
    if (j.contains("shape")) {
        return shapes.get(j.at("shape").get<std::string>());
    }
    return geometry::fromBrep(j.at("brep").get<std::string>());
}

FeatureData dataFrom(const std::string& type, const json& j, ShapeStore& shapes)
{
    if (type == "sketch") {
        SketchFeature f;
        f.plane = planeFrom(j.at("plane"));
        f.planeName = j.value("plane_name", std::string("XY"));
        f.planeFeature = j.value("plane_feature", 0);
        if (j.contains("face")) {
            f.face = refsFrom(json::array({j.at("face")})).front();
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
    if (type == "extrude") {
        ExtrudeFeature f;
        f.profiles = profilesFrom(j.at("profiles"));
        f.distance = j.at("distance").get<double>();
        if (j.contains("extent")) {
            const auto extent = extrudeExtentFromString(j.at("extent").get<std::string>());
            if (!extent) {
                throw std::runtime_error("Unknown extent " + j.at("extent").get<std::string>());
            }
            f.extent = *extent;
        } else if (j.value("symmetric", false)) {
            f.extent = ExtrudeExtent::Symmetric;
        }
        f.secondDistance = j.value("second_distance", f.secondDistance);
        f.operation = operationFrom(j.at("operation"));
        f.bodyName = j.value("body_name", std::string());
        if (j.contains("end")) {
            f.end = enumFrom(j.at("end"), extrudeEndFromString, "extrude end");
        }
        if (j.contains("to_face")) {
            f.toFace = refsFrom(json::array({j.at("to_face")})).front();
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
        f.bodyName = j.value("body_name", std::string());
        return f;
    }
    if (type == "fillet") {
        if (!j.contains("sets")) {
            return FilletFeature{{FilletSet{refsFrom(j.at("edges")), j.at("radius").get<double>()}}};
        }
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
        return ShellFeature{refsFrom(j.at("faces")), j.at("thickness").get<double>(), j.value("inside", true)};
    }
    if (type == "pattern") {
        PatternFeature f;
        f.body = {j.at("body").get<int>(), j.value("body_part", 0)};
        f.kind = j.value("kind", std::string("linear")) == "circular" ? PatternKind::Circular : PatternKind::Linear;
        f.axis = axisFrom(j.at("axis"));
        f.count = j.at("count").get<int>();
        if (f.count > kMaxPatternCount) {
            throw std::runtime_error("A pattern in the design has " + std::to_string(f.count) + " copies, more than " +
                                     std::to_string(kMaxPatternCount));
        }
        f.spacing = j.value("spacing", 20.0);
        f.angleDegrees = j.value("angle", 360.0);
        return f;
    }
    if (type == "import") {
        ImportFeature f;
        f.source = j.value("source", std::string());
        if (!j.contains("parts")) {
            f.parts.push_back(
                {j.value("body_name", std::string()), geometry::fromBrep(j.at("brep").get<std::string>()), {}});
            return f;
        }
        for (const json& part : j.at("parts")) {
            geometry::StepPart p{part.value("name", std::string()), partShapeFrom(part, shapes), {}};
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
            bodies.push_back(json::array({key.feature, key.part}));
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
        const BodyKey key{item.at(0).get<int>(), item.at(1).get<int>()};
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
    return root;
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
    return root.dump(2) + "\n";
}

Document fromJson(const std::string& text, ShapeStore& shapes)
{
    try {
        const json root = parseDesign(text);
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
            feature.suppressed = f.value("suppressed", false);
            feature.data = dataFrom(f.at("type").get<std::string>(), f.at("data"), shapes);
            feature.expressions = f.at("data").value("expressions", std::map<std::string, std::string>());
            features.push_back(std::move(feature));
        }
        const std::size_t marker = root.value("marker", features.size());
        Document document;
        document.restore(std::move(features), marker, root.value("counters", std::map<std::string, int>()),
                         root.value("next_id", 1));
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
    } catch (const json::exception& error) {
        throw std::runtime_error(std::string("The design file is damaged: ") + error.what());
    }
}

void writeFileAtomically(const std::filesystem::path& path, const std::string& contents)
{
    std::filesystem::path temp = path;
    temp += ".saving";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            throw std::runtime_error("Could not write " + utf8(path));
        }
        out << contents;
        out.flush();
        if (!out) {
            throw std::runtime_error("Could not write " + utf8(path));
        }
    }
    std::error_code error;
    std::filesystem::rename(temp, path, error);
    if (error) {
        std::filesystem::remove(temp, error);
        throw std::runtime_error("Could not replace " + utf8(path));
    }
}

std::string readFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("Could not open " + utf8(path));
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

void saveDesign(const Document& document, const std::filesystem::path& path, ShapeStore& shapes)
{
    const std::size_t writesBefore = shapes.writes();
    const std::string text = toJson(document, shapes);
    writeFileAtomically(path, text);
    K137_INFO(Io, "Saved {} features ({} bytes, {} new shapes) to {}", document.features().size(), text.size(),
              shapes.writes() - writesBefore, utf8(path));
}

Document loadDesign(const std::filesystem::path& path, ShapeStore& shapes)
{
    const std::string text = readFile(path);
    Document document = fromJson(text, shapes);
    K137_INFO(Io, "Loaded {} features ({} bytes) from {}", document.features().size(), text.size(), utf8(path));
    return document;
}

DesignInfo peekDesign(const std::filesystem::path& path)
{
    try {
        const json root = parseDesign(readFile(path));
        DesignInfo info;
        for (const json& f : root.at("features")) {
            ++info.features;
            if (f.at("type") != "import") {
                continue;
            }
            for (const json& part : f.at("data").value("parts", json::array())) {
                if (part.contains("shape")) {
                    info.shapes.insert(part.at("shape").get<std::string>());
                }
            }
        }
        return info;
    } catch (const json::exception& error) {
        throw std::runtime_error(std::string("The design file is damaged: ") + error.what());
    }
}

} // namespace kalve137::core
