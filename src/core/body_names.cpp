// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/body_names.h"

#include "core/naming.h"
#include "geometry/modeling.h"

#include <string>

namespace kalve137::core {

namespace {

using Rest = geometry::FaceNames::Rest;

geometry::FaceNames namesOn(const TopoDS_Shape& shape, const std::vector<geometry::NamedShape>& inputs,
                            const BRepTools_History& history, FeatureId id, Rest rest)
{
    const std::string prefix = namePrefix(id);
    geometry::FaceNames names = geometry::FaceNames::followed(inputs, history, prefix);
    names.prune(shape);
    names.nameRest(shape, prefix, rest);
    return names;
}

void followOldNames(Body& body, const TopoDS_Shape& shape, const std::vector<geometry::NamedShape>& inputs,
                    const BRepTools_History& history, FeatureId id)
{
    if (!body.oldNames.empty()) {
        body.oldNames = namesOn(shape, inputs, history, id, Rest::Counted);
    }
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
    body.oldNames = geometry::FaceNames::followed({{body.shape, &body.oldNames}}, history);
    body.shape = shape;
}

void reshape(Body& body, const TopoDS_Shape& shape, const BRepTools_History& history, FeatureId id,
             const TopoDS_Shape& tool, const ToolNames& toolNames)
{
    std::vector<geometry::NamedShape> inputs{{body.shape, &body.faceNames}};
    std::vector<geometry::NamedShape> oldInputs{{body.shape, &body.oldNames}};
    if (!tool.IsNull()) {
        inputs.push_back({tool, &toolNames.now});
        oldInputs.push_back({tool, &toolNames.old});
    }
    followColors(body, shape, history);
    followOldNames(body, shape, oldInputs, history, id);
    body.faceNames = namesOn(shape, inputs, history, id, Rest::Alike);
    body.shape = shape;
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
    geometry::FaceNames names = namesOn(shape, inputs, steps.joined, id, Rest::Alike);
    followColors(body, shape, history);
    followOldNames(body, shape, {{body.shape, &body.oldNames}}, history, id);
    body.faceNames = std::move(names);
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
    return {joined, namesOn(joined, inputs, history, id, Rest::Alike)};
}

} // namespace kalve137::core
