// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/methods.h"

#include "geometry/measure.h"

#include <optional>

namespace kalve137::app::agent {

namespace {

std::string_view unitText(geometry::MeasuredRow row)
{
    switch (geometry::unitOf(row)) {
    case geometry::MeasuredUnit::Angle:
        return "deg";
    case geometry::MeasuredUnit::Area:
        return "mm2";
    case geometry::MeasuredUnit::Length:
    case geometry::MeasuredUnit::Coordinate:
        return "mm";
    }
    return {};
}

Json rowOf(std::string_view name, double value, std::string_view unit)
{
    return {{"name", name}, {"value", number(value)}, {"unit", unit}};
}

Json rowOf(const geometry::MeasuredValue& value)
{
    Json row = rowOf(toString(value.row), value.value, unitText(value.row));
    if (value.span) {
        row["from"] = triple(value.span->from);
        row["to"] = triple(value.span->to);
    }
    return row;
}

Json answerOf(const geometry::Measured& measured)
{
    if (measured.allFailed || measured.rows.empty()) {
        throw Refusal("failed", "Kalve couldn't measure this");
    }
    Json rows = Json::array();
    for (const geometry::MeasuredValue& value : measured.rows) {
        rows.push_back(rowOf(value));
    }
    Json failed = Json::array();
    for (const geometry::MeasuredRow row : measured.failed) {
        failed.push_back(toString(row));
    }
    return {{"main", toString(measured.main.value_or(measured.rows.front().row))},
            {"rows", std::move(rows)},
            {"failed", std::move(failed)}};
}

geometry::MeasuredPick pickOf(const Target& target)
{
    return {target.shape, target.body->shape};
}

Json measureBody(const OpenDesign& design, const core::Body& body)
{
    std::optional<geometry::BodyProperties>& known = design.memo->of(body).properties;
    if (!known) {
        known = geometry::propertiesUnless(stopAfter(design.mostTime), body.shape);
    }
    if (!known) {
        throw tookTooLong(design, "Measuring " + body.name, "Measure single faces and edges of it");
    }
    const geometry::BodyProperties& facts = *known;
    const gp_XYZ size = facts.boxMax.XYZ() - facts.boxMin.XYZ();
    Json rows = Json::array();
    if (facts.volume) {
        rows.push_back(rowOf("volume", *facts.volume, "mm3"));
    }
    rows.push_back(rowOf("area", facts.area, "mm2"));
    rows.push_back(rowOf("size_x", size.X(), "mm"));
    rows.push_back(rowOf("size_y", size.Y(), "mm"));
    rows.push_back(rowOf("size_z", size.Z(), "mm"));
    if (facts.centerOfMass) {
        rows.push_back(rowOf("center_x", facts.centerOfMass->X(), "mm"));
        rows.push_back(rowOf("center_y", facts.centerOfMass->Y(), "mm"));
        rows.push_back(rowOf("center_z", facts.centerOfMass->Z(), "mm"));
    }
    return {{"main", facts.volume ? "volume" : "area"}, {"rows", std::move(rows)}, {"failed", Json::array()}};
}

} // namespace

Json measure(const OpenDesign& design, const Json& params)
{
    if (!params.contains("b")) {
        const Target a = targetIn(design, params, "a", {RefKind::Face, RefKind::Edge, RefKind::Body});
        return a.kind == RefKind::Body ? measureBody(design, *a.body) : answerOf(geometry::measure(pickOf(a)));
    }
    const Target a = targetIn(design, params, "a", {RefKind::Face, RefKind::Edge});
    const Target b = targetIn(design, params, "b", {RefKind::Face, RefKind::Edge});
    const std::optional<geometry::Measured> measured =
        geometry::measureUnless(stopAfter(design.mostTime), pickOf(a), pickOf(b));
    if (!measured) {
        throw tookTooLong(design, "Measuring this", "Measure smaller faces or edges near the place you mean");
    }
    return answerOf(*measured);
}

} // namespace kalve137::app::agent
