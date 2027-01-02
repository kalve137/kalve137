// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/methods.h"

#include "app/session/design_session.h"
#include "core/parameter_table.h"
#include "geometry/measure.h"
#include "geometry/modeling.h"

#include <cmath>
#include <format>
#include <functional>

namespace kalve137::app::agent {

namespace {

std::string_view nameOf(core::FeatureHealth health)
{
    switch (health) {
    case core::FeatureHealth::Ok:
        return "ok";
    case core::FeatureHealth::Warning:
        return "warning";
    case core::FeatureHealth::Failed:
        return "failed";
    case core::FeatureHealth::Suppressed:
        return "suppressed";
    case core::FeatureHealth::RolledBack:
        return "rolled_back";
    }
    return {};
}

Json parametersOf(const core::Document& document)
{
    const std::vector<core::ParameterState> states = core::parameterStates(document);
    Json listed = Json::array();
    for (std::size_t i = 0; i < states.size(); ++i) {
        const core::Parameter& parameter = document.parameters()[i];
        const std::optional<core::ParameterValue>& value = states[i].value;
        const std::string unit = value ? core::unitFor(value->dim) : std::string();
        listed.push_back({{"ref", parameterRef(parameter.name)},
                          {"name", parameter.name},
                          {"expression", parameter.expression},
                          {"value", value ? number(value->value) : Json(nullptr)},
                          {"unit", unit.empty() ? Json(nullptr) : Json(unit)},
                          {"used_by", core::usersOf(document, parameter.name)}});
        if (!value) {
            listed.back()["message"] = states[i].problem;
        }
    }
    return listed;
}

Json colorOf(const core::Body& body)
{
    if (!body.color) {
        return nullptr;
    }
    const auto part = [](double value) { return std::lround(value * 255.0); };
    return std::format("#{:02x}{:02x}{:02x}", part(body.color->red), part(body.color->green), part(body.color->blue));
}

Json bodyIn(const DesignSession& session, const core::Body& body, const std::optional<geometry::BodyProperties>& facts)
{
    const auto known = [&facts](auto&& read) { return facts ? Json(read(*facts)) : Json(nullptr); };
    using Facts = geometry::BodyProperties;
    return {{"ref", refOf(body.key())},
            {"name", body.name},
            {"visible", session.isBodyVisible(body.key())},
            {"solid", geometry::holdsSolid(body.shape)},
            {"min", known([](const Facts& f) { return triple(f.boxMin); })},
            {"max", known([](const Facts& f) { return triple(f.boxMax); })},
            {"size", known([](const Facts& f) { return triple(f.boxMax.XYZ() - f.boxMin.XYZ()); })},
            {"volume", known([](const Facts& f) { return f.volume ? number(*f.volume) : Json(nullptr); })},
            {"area", known([](const Facts& f) { return number(f.area); })},
            {"color", colorOf(body)}};
}

} // namespace

Json summaryOf(const OpenDesign& design, const core::Feature& feature)
{
    Json summary{{"ref", featureRef(feature.id)}, {"name", feature.name}, {"type", core::typeName(feature.data)}};
    const auto& all = design.session->model().status;
    const auto found = all.find(feature.id);
    const core::FeatureStatus status = found != all.end() ? found->second : core::FeatureStatus{};
    summary["state"] = nameOf(status.health);
    if (!status.message.empty()) {
        summary["message"] = status.message;
    }
    return summary;
}

Json readDesign(const OpenDesign& design, const Json&)
{
    const DesignSession& session = *design.session;
    Json answer{{"design", session.displayName().toStdString()},
                {"saved", !session.path().empty() && !session.isDirty()},
                {"writable", design.busyReason().isEmpty()}};
    answer["parameters"] = parametersOf(session.document());
    Json& features = answer["features"] = Json::array();
    for (const core::Feature& feature : session.document().features()) {
        features.push_back(summaryOf(design, feature));
    }
    Json& bodies = answer["bodies"] = Json::array();
    const std::function<bool()> sliceIsOver = stopAfter(design.readTime);
    const std::function<bool()> firstTakesTooLong = stopAfter(design.mostTime);
    bool movedOn = false;
    int waiting = 0;
    for (const core::Body& body : session.model().bodies) {
        Memo::OfBody& memo = design.memo->of(body);
        if (!memo.properties && !memo.tooLongToMeasure) {
            memo.properties = geometry::propertiesUnless(movedOn ? sliceIsOver : firstTakesTooLong, body.shape);
            memo.tooLongToMeasure = !memo.properties && !movedOn;
            movedOn = true;
            waiting += memo.properties || memo.tooLongToMeasure ? 0 : 1;
        }
        bodies.push_back(bodyIn(session, body, memo.properties));
    }
    answer["waiting"] = waiting;
    return answer;
}

} // namespace kalve137::app::agent
