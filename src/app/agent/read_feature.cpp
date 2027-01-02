// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/methods.h"

#include "app/session/design_session.h"
#include "core/naming.h"
#include "core/parameter_table.h"
#include "geometry/shapes.h"

#include <ElSLib.hxx>
#include <TopExp_Explorer.hxx>
#include <gp_Pln.hxx>

#include <set>
#include <variant>

namespace kalve137::app::agent {

namespace {

Json unitOf(core::Quantity quantity)
{
    switch (quantity) {
    case core::Quantity::Length:
        return "mm";
    case core::Quantity::Angle:
        return "deg";
    case core::Quantity::Count:
        return nullptr;
    }
    return nullptr;
}

Json listedValues(const core::Feature& feature)
{
    Json values = Json::array();
    for (const core::FeatureValue& value : core::valuesOf(feature)) {
        values.push_back({{"key", value.key},
                          {"value", number(value.value)},
                          {"unit", unitOf(value.quantity)},
                          {"expression", value.expression.empty() ? Json(nullptr) : Json(value.expression)}});
    }
    return values;
}

Json axisOf(const core::AxisRef& axis)
{
    switch (axis.kind) {
    case core::AxisKind::X:
    case core::AxisKind::Y:
    case core::AxisKind::Z:
        return refOf(axis.kind);
    case core::AxisKind::SketchLine:
        return featureRef(axis.sketch);
    case core::AxisKind::Construction:
        return featureRef(axis.construction);
    }
    return nullptr;
}

Json bodyRefs(const std::vector<core::BodyKey>& keys)
{
    Json refs = Json::array();
    for (const core::BodyKey& key : keys) {
        refs.push_back(refOf(key));
    }
    return refs;
}

Json optionsOf(const core::FeatureData& data)
{
    Json options = Json::object();
    std::visit(core::Overloaded{
                   [&](const core::ExtrudeFeature& f) {
                       options = {{"operation", core::toString(f.operation)},
                                  {"extent", core::toString(f.extent)},
                                  {"end", core::toString(f.end)}};
                   },
                   [&](const core::RevolveFeature& f) {
                       options = {{"operation", core::toString(f.operation)}, {"axis", axisOf(f.axis)}};
                   },
                   [&](const core::ShellFeature& f) { options = {{"inside", f.inside}}; },
                   [&](const core::PatternFeature& f) {
                       options = {{"kind", f.kind == core::PatternKind::Linear ? "linear" : "circular"},
                                  {"axis", axisOf(f.axis)},
                                  {"body", refOf(f.body)}};
                   },
                   [&](const core::HoleFeature& f) {
                       options = {{"kind", core::toString(f.kind)}, {"through", f.throughAll}, {"flip", f.flip}};
                   },
                   [&](const core::PlaneFeature& f) { options = {{"kind", core::toString(f.kind)}}; },
                   [&](const core::AxisFeature& f) { options = {{"kind", core::toString(f.kind)}}; },
                   [&](const core::PointFeature& f) { options = {{"at", triple(f.point)}}; },
                   [&](const core::ImportFeature& f) { options = {{"file", f.source}}; },
                   [&](const core::MoveFeature& f) {
                       options = {{"copy", f.copy},
                                  {"translation", triple(f.translation.XYZ())},
                                  {"axis", refOf(f.rotateAxis)},
                                  {"angle", number(f.angleDegrees)},
                                  {"pivot", triple(f.pivot)}};
                   },
                   [&](const core::CombineFeature& f) {
                       options = {{"operation", core::toString(f.operation)},
                                  {"target", refOf(f.target)},
                                  {"tools", bodyRefs(f.tools.items())},
                                  {"keep_tools", f.keepTools}};
                   },
                   [](const auto&) {},
               },
               data);
    return options;
}

std::set<core::FeatureId> usedBy(const core::FeatureData& data)
{
    std::set<core::FeatureId> used{core::profileSketchOf(data)};
    core::forEachRef(data, [&used](const core::TopoRef& ref, core::RefTo) {
        for (const core::FaceKey& face : ref.faces) {
            for (const std::string& name : face) {
                used.insert(core::featureOfName(name));
            }
        }
    });
    const auto addAxis = [&used](const core::AxisRef& axis) {
        if (axis.kind == core::AxisKind::SketchLine) {
            used.insert(axis.sketch);
        } else if (axis.kind == core::AxisKind::Construction) {
            used.insert(axis.construction);
        }
    };
    std::visit(core::Overloaded{
                   [&](const core::SketchFeature& f) { used.insert(f.planeFeature); },
                   [&](const core::ExtrudeFeature& f) { used.insert(f.toPlane); },
                   [&](const core::RevolveFeature& f) { addAxis(f.axis); },
                   [&](const core::PatternFeature& f) {
                       used.insert(f.body.feature);
                       addAxis(f.axis);
                   },
                   [&](const core::MoveFeature& f) {
                       for (const core::MovedBody& body : f.bodies) {
                           used.insert(body.key.feature);
                       }
                   },
                   [&](const core::AppearanceFeature& f) {
                       for (const core::BodyKey& body : f.bodies) {
                           used.insert(body.feature);
                       }
                   },
                   [&](const core::CombineFeature& f) {
                       used.insert(f.target.feature);
                       for (const core::BodyKey& tool : f.tools) {
                           used.insert(tool.feature);
                       }
                   },
                   [](const auto&) {},
               },
               data);
    return used;
}

Json planeOf(const core::SketchFeature& sketch)
{
    if (sketch.planeFeature != 0) {
        return featureRef(sketch.planeFeature);
    }
    if (!sketch.face) {
        for (const core::OriginPlane plane : {core::OriginPlane::XY, core::OriginPlane::XZ, core::OriginPlane::YZ}) {
            if (sketch.planeName == core::toString(plane)) {
                return refOf(plane);
            }
        }
    }
    return nullptr;
}

Json profilesOf(core::FeatureId id, const core::SketchState& state)
{
    Json profiles = Json::array();
    for (std::size_t i = 0; i < state.profiles.size(); ++i) {
        const TopoDS_Face& face = state.profiles[i];
        double x = 0.0;
        double y = 0.0;
        ElSLib::Parameters(gp_Pln(state.plane), geometry::areaCentroid(face), x, y);
        int loops = 0;
        for (TopExp_Explorer wire(face, TopAbs_WIRE); wire.More(); wire.Next()) {
            ++loops;
        }
        profiles.push_back({{"ref", profileRef(id, static_cast<int>(i))},
                            {"area", number(geometry::area(face))},
                            {"center", Json::array({number(x), number(y)})},
                            {"holes", loops - 1}});
    }
    return profiles;
}

void addSketch(Json& answer, const OpenDesign& design, core::FeatureId id, const core::SketchFeature& sketch)
{
    const gp_Ax3 plane = design.session->sketchPlane(id);
    answer["plane"] = planeOf(sketch);
    answer["origin"] = triple(plane.Location());
    answer["x_axis"] = triple(plane.XDirection());
    answer["y_axis"] = triple(plane.YDirection());
    answer["normal"] = triple(plane.Direction());
    const auto& sketches = design.session->model().sketches;
    if (const auto state = sketches.find(id); state != sketches.end()) {
        const sketch::SolveResult& solve = state->second.solve;
        answer["solve"] = !solve.solved ? "failed" : solve.isFullyConstrained() ? "fixed" : "free";
        answer["profiles"] = profilesOf(id, state->second);
    }
}

} // namespace

Json readFeature(const OpenDesign& design, const Json& params)
{
    const core::Document& document = design.session->document();
    const core::Feature& feature = *targetIn(design, params, "feature", {RefKind::Feature}).feature;
    Json answer = summaryOf(design, feature);
    answer["suppressed"] = feature.suppressed;
    answer["values"] = listedValues(feature);
    answer["options"] = optionsOf(feature.data);
    Json& uses = answer["uses"] = Json::array();
    for (const core::FeatureId id : usedBy(feature.data)) {
        if (id != feature.id && document.find(id) != nullptr) {
            uses.push_back(featureRef(id));
        }
    }
    answer["bodies"] = bodyRefs(core::bodiesOf(design.session->model(), feature));
    if (const auto* sketch = std::get_if<core::SketchFeature>(&feature.data)) {
        addSketch(answer, design, feature.id, *sketch);
    }
    return answer;
}

} // namespace kalve137::app::agent
