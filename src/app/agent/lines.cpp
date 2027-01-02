// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/lines.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace kalve137::app::agent {

namespace {

constexpr double kDecimals = 1e6;

std::string dumped(const Json& json)
{
    return json.dump(-1, ' ', false, Json::error_handler_t::replace) + '\n';
}

} // namespace

Refusal::Refusal(std::string code, const std::string& message, std::string hint, Json data)
    : std::runtime_error(message), m_code(std::move(code)), m_hint(std::move(hint)), m_data(std::move(data))
{}

Json Refusal::json(std::uint64_t revision) const
{
    Json error{{"code", m_code}, {"message", what()}};
    if (!m_hint.empty()) {
        error["hint"] = m_hint;
    }
    error["revision"] = revision;
    if (!m_data.is_null()) {
        error["data"] = m_data;
    }
    return error;
}

Refusal badField(const std::string& field, const std::string& message, std::string hint)
{
    return {"bad_params", message, std::move(hint), Json{{"field", field}}};
}

Json parseLine(std::string_view line)
{
    std::vector<int> keysOfOpenObjects;
    const auto refuseLarge = [&keysOfOpenObjects](int depth, Json::parse_event_t event, Json&) {
        const bool object = event == Json::parse_event_t::object_start;
        if ((object || event == Json::parse_event_t::array_start) && depth >= kMaxDepth) {
            throw Refusal("bad_json", "The line is nested deeper than " + std::to_string(kMaxDepth) + " levels");
        }
        if (object) {
            keysOfOpenObjects.push_back(0);
        } else if (event == Json::parse_event_t::object_end) {
            keysOfOpenObjects.pop_back();
        } else if (event == Json::parse_event_t::key && ++keysOfOpenObjects.back() > kMaxKeys) {
            throw Refusal("bad_json", "An object in the line has more than " + std::to_string(kMaxKeys) + " keys");
        }
        return true;
    };
    Json parsed;
    try {
        parsed = Json::parse(line, refuseLarge);
    } catch (const Json::exception&) {
        throw Refusal("bad_json", "The line isn't valid JSON");
    }
    if (!parsed.is_object()) {
        throw Refusal("bad_json", "The line isn't a JSON object");
    }
    return parsed;
}

void refuseUnknownFields(const Json& object, const std::vector<std::string_view>& known)
{
    for (const auto& entry : object.items()) {
        if (std::ranges::find(known, std::string_view(entry.key())) == known.end()) {
            throw badField(entry.key(), "There is no field \"" + entry.key() + "\" here");
        }
    }
}

const std::string& textField(const Json& object, const char* field)
{
    const auto found = object.find(field);
    if (found == object.end()) {
        throw badField(field, "The field \"" + std::string(field) + "\" is missing");
    }
    if (!found->is_string()) {
        throw badField(field, "The field \"" + std::string(field) + "\" takes a string");
    }
    return found->get_ref<const std::string&>();
}

std::string resultLine(std::uint64_t id, Json result)
{
    Json line{{"id", id}};
    line["result"] = std::move(result);
    std::string text = dumped(line);
    if (text.size() > kMaxAnswer) {
        throw Refusal("failed", "The answer is too long to send");
    }
    return text;
}

std::string errorLine(RequestId id, const Refusal& refusal, std::uint64_t revision)
{
    Json line{{"id", id ? Json(*id) : Json(nullptr)}};
    line["error"] = refusal.json(revision);
    return dumped(line);
}

Json number(double value)
{
    if (!std::isfinite(value)) {
        return nullptr;
    }
    const double rounded = std::round(value * kDecimals) / kDecimals;
    return rounded == 0.0 ? 0.0 : rounded;
}

Json triple(const gp_XYZ& value)
{
    return Json::array({number(value.X()), number(value.Y()), number(value.Z())});
}

} // namespace kalve137::app::agent
