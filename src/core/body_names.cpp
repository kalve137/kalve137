// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/body_names.h"

#include "core/naming.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"

#include <TopLoc_Location.hxx>
#include <gp_Quaternion.hxx>

#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace kalve137::core {

namespace {

constexpr double kSmallestCut = 1e-9;

geometry::FaceNames namesOn(const TopoDS_Shape& shape, const std::vector<geometry::NamedShape>& inputs,
                            const BRepTools_History& history, FeatureId id)
{
    const std::string prefix = namePrefix(id);
    geometry::FaceNames names = geometry::FaceNames::followed(inputs, history, prefix);
    names.prune(shape);
    names.nameRest(shape, prefix);
    return names;
}

std::unordered_map<std::string_view, int> facesPerName(const geometry::FaceNames& names)
{
    std::unordered_map<std::string_view, int> faces;
    names.forEach([&](const std::string& name) { ++faces[name]; });
    return faces;
}

void takeNames(Body& body, geometry::FaceNames names)
{
    if (body.turns > 0) {
        const std::unordered_map<std::string_view, int> before = facesPerName(body.faceNames);
        for (const auto& [name, faces] : facesPerName(names)) {
            const auto known = before.find(name);
            const int had = known == before.end() ? 0 : known->second;
            if (faces <= had) {
                continue;
            }
            NameTurns& turns = body.nameTurns[std::string(name)];
            turns.changed = body.turns;
            turns.made = had == 0 ? body.turns : turns.made;
            turns.split = had < 2 ? body.turns : turns.split;
        }
    }
    body.faceNames = std::move(names);
}

} // namespace

void followColors(Body& body, const TopoDS_Shape& shape, const BRepTools_History& history)
{
    if (!body.faceColors.empty()) {
        body.faceColors.remap(body.shape, history);
        body.faceColors.prune(shape);
    }
}

void giveOwnFaces(Body& body)
{
    BRepTools_History history;
    const TopoDS_Shape shape = geometry::withOwnFaces(body.shape, history);
    followColors(body, shape, history);
    body.faceNames = geometry::FaceNames::followed({{body.shape, &body.faceNames}}, history);
    body.shape = shape;
}

void reshape(Body& body, const TopoDS_Shape& shape, const BRepTools_History& history, FeatureId id,
             const TopoDS_Shape& tool, const geometry::FaceNames& toolNames)
{
    std::vector<geometry::NamedShape> inputs{{body.shape, &body.faceNames}};
    if (!tool.IsNull()) {
        inputs.push_back({tool, &toolNames});
    }
    followColors(body, shape, history);
    takeNames(body, namesOn(shape, inputs, history, id));
    body.shape = shape;
}

void absorb(Body& body, Body& other, FeatureId id)
{
    if (geometry::sharesFaces(body.shape, other.shape)) {
        giveOwnFaces(other);
    }
    BRepTools_History history;
    const TopoDS_Shape fused = onBody(other, [&] { return geometry::fuse(body.shape, other.shape, &history); });
    reshape(body, fused, history, id, other.shape, other.faceNames);
    followColors(other, fused, history);
    body.faceColors.merge(other.faceColors);
    body.joined.merge(other.joined);
    body.joined.insert(other.key());
    body.joinedBeforeCut.merge(other.joinedBeforeCut);
}

bool combineWith(Body& body, Body& tool, Operation operation, FeatureId id)
{
    if (operation == Operation::Join) {
        const std::size_t apart = geometry::solidCount(body.shape) + geometry::solidCount(tool.shape);
        absorb(body, tool, id);
        return geometry::solidCount(body.shape) < apart;
    }
    const double before = geometry::volume(body.shape);
    BRepTools_History history;
    const TopoDS_Shape result = onBody(body, [&] {
        return operation == Operation::Cut ? geometry::cut(body.shape, tool.shape, &history)
                                           : geometry::common(body.shape, tool.shape, &history);
    });
    reshape(body, result, history, id, tool.shape, tool.faceNames);
    return operation == Operation::Intersect || before - geometry::volume(result) > before * kSmallestCut;
}

void turnBody(Body& body, const gp_Trsf& placement)
{
    body.shape = body.shape.Moved(TopLoc_Location(placement));
    body.turn = placement.GetRotation() * body.turn;
    ++body.turns;
}

void markNames(Body& body, const std::string& mark)
{
    body.faceNames = body.faceNames.marked(mark);
    for (const auto& [name, turns] : std::exchange(body.nameTurns, {})) {
        body.nameTurns.emplace(name + mark, turns);
    }
}

Body copyOf(const Body& body, BodyKey key)
{
    Body copy = body;
    copy.id = key.feature;
    copy.part = key.part;
    markNames(copy, copyMark(key));
    copy.joined.clear();
    return copy;
}

void patternBody(Body& body, const std::vector<gp_Trsf>& placements, FeatureId id)
{
    BRepTools_History history;
    geometry::PatternSteps steps;
    const TopoDS_Shape shape = geometry::pattern(body.shape, placements, &history, &steps);
    std::vector<geometry::FaceNames> copyNames;
    for (const geometry::PlacedCopy& copy : steps.copies) {
        const std::string mark = copyMark({id, static_cast<int>(copyNames.size()) + 1});
        copyNames.push_back(
            geometry::FaceNames::followed({{body.shape, &body.faceNames}}, copy.fromOriginal).marked(mark));
    }
    std::vector<geometry::NamedShape> inputs{{body.shape, &body.faceNames}};
    for (std::size_t i = 0; i < copyNames.size(); ++i) {
        inputs.push_back({steps.copies[i].shape, &copyNames[i]});
    }
    geometry::FaceNames names = namesOn(shape, inputs, steps.joined, id);
    followColors(body, shape, history);
    takeNames(body, std::move(names));
    body.shape = shape;
}

std::pair<TopoDS_Shape, geometry::FaceNames> joinNamed(FeatureId id, const std::vector<TopoDS_Shape>& shapes,
                                                       const std::vector<geometry::FaceNames>& names)
{
    BRepTools_History history;
    const TopoDS_Shape joined = geometry::fuseAll(shapes, &history);
    std::vector<geometry::NamedShape> inputs;
    inputs.reserve(shapes.size());
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        inputs.push_back({shapes[i], &names[i]});
    }
    return {joined, namesOn(joined, inputs, history, id)};
}

} // namespace kalve137::core
