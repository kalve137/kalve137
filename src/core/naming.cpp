// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/naming.h"

#include "core/references.h"
#include "geometry/modeling.h"
#include "geometry/topology.h"
#include "sketch/profiles.h"

#include <BRepAdaptor_Surface.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <map>
#include <ranges>
#include <variant>

namespace kalve137::core {

namespace {

constexpr double kParallel = 1e-6;
constexpr double kOnPlane = 1e-6;

class CurveFinder {
public:
    explicit CurveFinder(const SketchState& state)
    {
        for (const auto& [id, curve] : state.solved.curves()) {
            if (curve.construction) {
                continue;
            }
            if (const std::optional<TopoDS_Edge> edge = sketch::makeEdge(state.solved, id, state.plane)) {
                m_edges.emplace(id, *edge);
            }
        }
    }

    std::optional<std::pair<sketch::Id, double>> nearest(const gp_Pnt& point) const
    {
        std::optional<std::pair<sketch::Id, double>> best;
        for (const auto& [id, edge] : m_edges) {
            const double distance = geometry::distanceTo(point, edge);
            if (!best || distance < best->second) {
                best = {id, distance};
            }
        }
        return best;
    }

private:
    std::map<sketch::Id, TopoDS_Edge> m_edges;
};

std::optional<std::size_t> followCurves(const SketchState& state, const std::vector<std::vector<sketch::Id>>& loops,
                                        const ProfilePick& pick)
{
    std::vector<sketch::Id> kept;
    std::ranges::copy_if(pick.curves, std::back_inserter(kept), [&](sketch::Id side) {
        const sketch::Curve* curve = state.solved.curve(std::abs(side));
        return curve != nullptr && !curve->construction;
    });
    if (kept.empty()) {
        return std::nullopt;
    }
    std::vector<std::size_t> same;
    std::vector<std::size_t> holding;
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (loops[i] == kept) {
            same.push_back(i);
        } else if (std::ranges::includes(loops[i], kept)) {
            holding.push_back(i);
        }
    }
    const std::vector<std::size_t>& found = same.empty() ? holding : same;
    if (found.size() == 1) {
        return found.front();
    }
    const std::optional<std::size_t> at = sketch::profileAt(state.profiles, state.plane, pick.point);
    return at && std::ranges::find(same, *at) != same.end() ? at : std::nullopt;
}

ProfileRef* profilesOf(FeatureData& data)
{
    if (auto* extrude = std::get_if<ExtrudeFeature>(&data)) {
        return &extrude->profiles;
    }
    auto* revolve = std::get_if<RevolveFeature>(&data);
    return revolve != nullptr ? &revolve->profiles : nullptr;
}

void keepSketchPlanes(Document& document, const Model& model)
{
    for (const auto& [id, state] : model.sketches) {
        Feature* feature = document.find(id);
        auto* sketch = feature != nullptr ? std::get_if<SketchFeature>(&feature->data) : nullptr;
        if (sketch != nullptr && sketch->face) {
            sketch->plane = state.plane;
        }
    }
}

std::optional<gp_Pln> planeOf(const TopoDS_Face& face)
{
    const BRepAdaptor_Surface surface(face);
    if (surface.GetType() != GeomAbs_Plane) {
        return std::nullopt;
    }
    return surface.Plane();
}

} // namespace

std::string namePrefix(FeatureId id)
{
    return "F" + std::to_string(id);
}

std::string pickPrefix(FeatureId id, char list, int number)
{
    return namePrefix(id) + "/" + list + std::to_string(number);
}

std::string copyMark(BodyKey copy)
{
    return "@" + namePrefix(copy.feature) + "." + std::to_string(copy.part);
}

FeatureId featureOfName(const std::string& name)
{
    if (name.size() < 2 || name.front() != 'F') {
        return 0;
    }
    FeatureId id = 0;
    const char* first = name.data() + 1;
    const auto [end, error] = std::from_chars(first, name.data() + name.size(), id);
    return error == std::errc() && end != first ? id : 0;
}

FeatureId featureOfFace(const Body& body, const TopoDS_Face& face)
{
    return featureOfName(body.faceNames.primary(face));
}

FeatureId featureOfEdge(const Body& body, const TopoDS_Edge& edge)
{
    FeatureId latest = 0;
    for (const std::string& name : body.faceNames.edgeNames(body.shape, edge)) {
        latest = std::max(latest, featureOfName(name));
    }
    return latest;
}

bool namesFeature(const Body& body, FeatureId id)
{
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const std::vector<std::string>* names = body.faceNames.find(it.Current());
        if (names != nullptr &&
            std::ranges::any_of(*names, [id](const std::string& name) { return featureOfName(name) == id; })) {
            return true;
        }
    }
    return false;
}

std::vector<BodyKey> bodiesOf(const Model& model, const Feature& feature)
{
    std::vector<BodyKey> listed;
    if (const auto* move = std::get_if<MoveFeature>(&feature.data); move != nullptr && !move->copy) {
        std::ranges::transform(move->bodies, std::back_inserter(listed), &MovedBody::key);
    } else if (const auto* appearance = std::get_if<AppearanceFeature>(&feature.data)) {
        listed = appearance->bodies;
    }
    std::vector<BodyKey> keys;
    for (const Body& body : model.bodies) {
        if (body.id == feature.id || std::ranges::find(listed, body.key()) != listed.end() ||
            namesFeature(body, feature.id)) {
            keys.push_back(body.key());
        }
    }
    return keys;
}

std::optional<ProfilePick> profilePick(const SketchState& state, std::size_t profile)
{
    const TopoDS_Face& face = state.profiles.at(profile);
    const std::optional<sketch::Vec2> inside = sketch::interiorPoint(face, state.plane);
    if (!inside) {
        return std::nullopt;
    }
    return ProfilePick(*inside, sketch::outerCurves(face, state.solved, state.plane));
}

std::vector<std::optional<std::size_t>> resolveProfiles(const SketchState& state, const std::vector<ProfilePick>& picks)
{
    std::vector<std::vector<sketch::Id>> loops;
    if (std::ranges::any_of(picks, [](const ProfilePick& pick) { return !pick.curves.empty(); })) {
        loops.reserve(state.profiles.size());
        for (const TopoDS_Face& face : state.profiles) {
            loops.push_back(sketch::outerCurves(face, state.solved, state.plane));
        }
    }
    std::vector<std::optional<std::size_t>> found;
    found.reserve(picks.size());
    for (const ProfilePick& pick : picks) {
        found.push_back(pick.curves.empty() ? sketch::profileAt(state.profiles, state.plane, pick.point)
                                            : followCurves(state, loops, pick));
    }
    return found;
}

void keyProfiles(Document& document, const Model& model)
{
    for (const Feature& feature : document.features()) {
        ProfileRef* ref = profilesOf(document.find(feature.id)->data);
        const auto state = ref != nullptr ? model.sketches.find(ref->sketch) : model.sketches.end();
        if (state == model.sketches.end()) {
            continue;
        }
        const SketchState& shown = state->second;
        for (ProfilePick& pick : ref->seeds) {
            if (!pick.curves.empty()) {
                continue;
            }
            if (const std::optional<std::size_t> index = sketch::profileAt(shown.profiles, shown.plane, pick.point)) {
                pick.curves = sketch::outerCurves(shown.profiles[*index], shown.solved, shown.plane);
            }
        }
    }
}

void settle(Document& document, const Model& model)
{
    keyProfiles(document, model);
    keepSketchPlanes(document, model);
    for (const auto& [id, numbers] : model.placeNumbers) {
        if (Feature* feature = document.find(id)) {
            forEachPickList(feature->data, [&](auto& list) {
                if (!list.numbered() && list.size() == numbers.size()) {
                    list.setNumbers(numbers);
                }
            });
        }
    }
    for (const auto& [id, refs] : model.refsNow) {
        Feature* feature = document.find(id);
        if (feature == nullptr) {
            continue;
        }
        std::vector<TopoRef*> stored;
        forEachRef(feature->data, [&](TopoRef& ref, RefTo) { stored.push_back(&ref); });
        for (std::size_t i = 0; i < stored.size() && stored.size() == refs.size(); ++i) {
            if (refs[i]) {
                *stored[i] = *refs[i];
            }
        }
    }
}

FaceRoles extrusionRoles(const SketchState& state, const gp_Vec& from, const gp_Vec& to)
{
    const gp_Dir normal = state.plane.Direction();
    const double start = from.Dot(gp_Vec(normal));
    const double end = to.Dot(gp_Vec(normal));
    return [normal, start, end, origin = state.plane.Location(), curves = CurveFinder(state)](const TopoDS_Face& face) {
        const gp_Pnt point = geometry::facePoint(face);
        const double height = gp_Vec(origin, point).Dot(gp_Vec(normal));
        const gp_Pnt onPlane = point.Translated(gp_Vec(normal) * -height);
        const std::optional<gp_Pln> plane = planeOf(face);
        if (plane && std::abs(std::abs(plane->Axis().Direction().Dot(normal)) - 1.0) < kParallel) {
            return FaceRole{std::abs(height - start) <= std::abs(height - end) ? "/start" : "/end", onPlane};
        }
        const auto curve = curves.nearest(onPlane);
        return curve ? FaceRole{"/side/c" + std::to_string(curve->first), std::nullopt} : FaceRole{};
    };
}

FaceRoles revolutionRoles(const SketchState& state, const gp_Ax1& axis)
{
    const gp_Vec along(axis.Direction());
    const gp_Vec normal(state.plane.Direction());
    gp_Vec across = along.Crossed(normal);
    if (across.Magnitude() < kParallel) {
        return [](const TopoDS_Face&) { return FaceRole{}; };
    }
    across.Normalize();
    return [along, across, axis, sketch = gp_Pln(state.plane), curves = CurveFinder(state)](const TopoDS_Face& face) {
        const gp_Pnt point = geometry::facePoint(face);
        const gp_Vec offset(axis.Location(), point);
        const double height = offset.Dot(along);
        const double radius = (offset - along * height).Magnitude();
        const gp_Pnt base = axis.Location().Translated(along * height);
        std::optional<std::pair<sketch::Id, double>> best;
        gp_Pnt source;
        for (const double side : {1.0, -1.0}) {
            const gp_Pnt candidate = base.Translated(across * (side * radius));
            const auto curve = curves.nearest(candidate);
            if (curve && (!best || curve->second < best->second)) {
                best = curve;
                source = candidate;
            }
        }
        const std::optional<gp_Pln> plane = planeOf(face);
        const bool holdsAxis = plane && std::abs(plane->Axis().Direction().Dot(axis.Direction())) < kParallel &&
                               plane->Distance(axis.Location()) < kOnPlane;
        if (holdsAxis) {
            return FaceRole{sketch.Distance(point) < kOnPlane ? "/start" : "/end", source};
        }
        return best ? FaceRole{"/rev/c" + std::to_string(best->first), std::nullopt} : FaceRole{};
    };
}

geometry::FaceNames nameSolid(const TopoDS_Shape& solid, const std::vector<std::string>& picks, const FaceRoles& roles)
{
    geometry::FaceNames names;
    for (TopExp_Explorer it(solid, TopAbs_FACE); it.More(); it.Next()) {
        const FaceRole role = roles(TopoDS::Face(it.Current()));
        for (const std::string& pick : picks) {
            names.add(it.Current(), pick + (role.part.empty() ? "/new" : role.part));
        }
    }
    return names;
}

geometry::FaceNames olderSweepNames(const TopoDS_Shape& tool, const std::string& prefix, const SketchState& state,
                                    const PickedProfiles& picked, const FaceRoles& roles)
{
    geometry::FaceNames names;
    for (TopExp_Explorer it(tool, TopAbs_FACE); it.More(); it.Next()) {
        const FaceRole role = roles(TopoDS::Face(it.Current()));
        if (role.part.empty()) {
            continue;
        }
        const std::optional<std::size_t> profile =
            role.capAt ? sketch::profileAt(picked.faces, state.plane, sketch::toSketch(state.plane, *role.capAt))
                       : std::nullopt;
        if (!profile) {
            names.add(it.Current(), prefix + role.part);
            continue;
        }
        for (const int number : picked.numbers.at(*profile)) {
            names.add(it.Current(), prefix + role.part + "/p" + std::to_string(number));
        }
    }
    names.nameRest(tool, prefix, geometry::FaceNames::Rest::Counted);
    return names;
}

geometry::FaceNames nameByIndex(const TopoDS_Shape& shape, const std::string& prefix)
{
    geometry::FaceNames names;
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    TopExp::MapShapes(shape, TopAbs_FACE, faces);
    for (int i = 1; i <= faces.Extent(); ++i) {
        names.add(faces(i), prefix + "/f" + std::to_string(i - 1));
    }
    return names;
}

} // namespace kalve137::core
