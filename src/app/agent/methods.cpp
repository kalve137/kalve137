// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/methods.h"

#include "app/session/design_session.h"

#include <algorithm>
#include <array>
#include <utility>

namespace kalve137::app::agent {

namespace {

std::string_view nounFor(RefKind kind)
{
    switch (kind) {
    case RefKind::Feature:
        return "a feature";
    case RefKind::Body:
        return "a body";
    case RefKind::Face:
        return "a face";
    case RefKind::Edge:
        return "an edge";
    case RefKind::Profile:
        return "a profile";
    case RefKind::Plane:
        return "an origin plane";
    case RefKind::Axis:
        return "an origin axis";
    case RefKind::Parameter:
        return "a parameter";
    }
    return {};
}

} // namespace

const Method* methodNamed(std::string_view name)
{
    static const std::array<Method, 6> kMethods{{
        {"get_design", {kExpectedRevision}, readDesign},
        {"get_feature", {"feature", kExpectedRevision}, readFeature},
        {"get_body", {"body", "kinds", "from_feature", "offset", kExpectedRevision}, readBody},
        {"get_selection", {kExpectedRevision}, readSelection},
        {"measure", {"a", "b", kExpectedRevision}, measure},
        {"check_design", {kExpectedRevision}, checkDesign},
    }};
    const auto found = std::ranges::find(kMethods, name, &Method::name);
    return found == kMethods.end() ? nullptr : &*found;
}

Target targetIn(const OpenDesign& design, const Json& params, const char* field, std::initializer_list<RefKind> kinds)
{
    const std::string& ref = textField(params, field);
    if (holdsForOneRevision(ref) && !params.contains(kExpectedRevision)) {
        throw badField(kExpectedRevision,
                       "\"" + ref + "\" holds for one revision only, so \"expected_revision\" is needed",
                       "Pass the revision of the answer that gave this ref. If you don't have it, call get_body again "
                       "for an edge or a face and get_feature for a profile");
    }
    Target target = find(design.session->document(), design.session->model(), ref);
    if (std::ranges::find(kinds, target.kind) == kinds.end()) {
        std::string wanted;
        for (const RefKind kind : kinds) {
            wanted += wanted.empty() ? "" : (kind == *(kinds.end() - 1) ? " or " : ", ");
            wanted += nounFor(kind);
        }
        throw badField(field, "\"" + std::string(field) + "\" takes " + wanted + ", and \"" + ref + "\" is " +
                                  std::string(nounFor(target.kind)));
    }
    return target;
}

std::function<bool()> stopAfter(std::chrono::milliseconds time)
{
    const auto end = std::chrono::steady_clock::now() + time;
    return [end] { return std::chrono::steady_clock::now() >= end; };
}

Refusal tookTooLong(const OpenDesign& design, const std::string& work, std::string hint)
{
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(design.mostTime);
    return {kFailed, work + " took longer than " + std::to_string(seconds.count()) + " seconds", std::move(hint)};
}

} // namespace kalve137::app::agent
