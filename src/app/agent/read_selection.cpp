// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/methods.h"

#include "app/agent/hints.h"
#include "app/session/design_session.h"

#include <TopoDS.hxx>

#include <cstddef>
#include <map>
#include <ranges>
#include <vector>

namespace kalve137::app::agent {

namespace {

constexpr std::size_t kMostListed = 100;

class Selected {
public:
    Selected(const OpenDesign& design, std::string tool)
        : m_document(design.session->document()), m_model(design.session->model()), m_tool(std::move(tool))
    {}

    Json entryOf(core::BodyKey key) const
    {
        const core::Body* body = m_model.body(key);
        return entry(body != nullptr ? Json(refOf(key)) : Json(nullptr), bodyName(key));
    }

    Json entryOf(const Pick& pick)
    {
        switch (pick.kind) {
        case Pick::Kind::Face:
        case Pick::Kind::Edge:
            return shapeEntry(pick);
        case Pick::Kind::Vertex:
            return entry(nullptr, "corner of " + bodyName(pick.body()) + at(pick));
        case Pick::Kind::Profile:
            return entry(profileRef(pick.feature, pick.index), "closed region of " + featureName(pick.feature));
        case Pick::Kind::SketchLine:
            return entry(nullptr, "line of " + featureName(pick.feature) + at(pick));
        case Pick::Kind::SketchPoint:
            return entry(nullptr, "point of " + featureName(pick.feature) + at(pick));
        case Pick::Kind::OriginPlane:
            return entry(refOf(pick.plane), "origin plane " + std::string(core::toString(pick.plane)));
        case Pick::Kind::OriginAxis:
            return entry(refOf(pick.axis), "origin axis " + std::string(core::toString(pick.axis)));
        case Pick::Kind::ConstructionPlane:
        case Pick::Kind::ConstructionAxis:
        case Pick::Kind::ConstructionPoint:
            return entry(featureRef(pick.feature), featureName(pick.feature));
        }
        return entry(nullptr, "");
    }

private:
    struct Described {
        Described(const core::Document& document, const core::Body& body) : refs(body), hints(document, refs) {}

        BodyRefs refs;
        Hints hints;
    };

    static Json entry(Json ref, const std::string& hint) { return {{"ref", std::move(ref)}, {"hint", hint}}; }

    static std::string at(const Pick& pick)
    {
        return pick.point ? " near " + triple(*pick.point).dump() : std::string();
    }

    std::string featureName(core::FeatureId id) const
    {
        const core::Feature* feature = m_document.find(id);
        return feature != nullptr ? feature->name : "a feature that is gone";
    }

    std::string bodyName(core::BodyKey key) const
    {
        const core::Body* body = m_model.body(key);
        return body != nullptr ? body->name : "a body that is gone";
    }

    Json shapeEntry(const Pick& pick)
    {
        const core::Body* body = m_model.body(pick.body());
        const Described* known =
            body != nullptr ? &m_bodies.try_emplace(pick.body(), m_document, *body).first->second : nullptr;
        const BodyRefs::Entry* found =
            known != nullptr && !pick.shape.IsNull() ? known->refs.entryOf(pick.shape) : nullptr;
        if (found == nullptr) {
            return entry(nullptr, m_tool.empty() ? "part of an unfinished preview"
                                                 : std::string(pick.kind == Pick::Kind::Face ? "face" : "edge") +
                                                       " of " + bodyName(pick.body()) + " as it was before " + m_tool);
        }
        return entry(found->ref, pick.kind == Pick::Kind::Face
                                     ? known->hints.ofFace(*found, factsOf(TopoDS::Face(found->shape)))
                                     : known->hints.ofEdge(*found, factsOf(TopoDS::Edge(found->shape))));
    }

    const core::Document& m_document;
    const core::Model& m_model;
    std::string m_tool;
    std::map<core::BodyKey, Described> m_bodies;
};

} // namespace

Json readSelection(const OpenDesign& design, const Json&)
{
    const HeldPicks held = design.selected();
    const std::string tool = held.tool.toStdString();
    Selected selected(design, tool);
    Json listed = Json::array();
    for (const core::BodyKey& body : held.bodies | std::views::take(kMostListed)) {
        listed.push_back(selected.entryOf(body));
    }
    for (const Pick& pick : held.picks | std::views::take(kMostListed - listed.size())) {
        listed.push_back(selected.entryOf(pick));
    }
    const std::size_t more = held.bodies.size() + held.picks.size() - listed.size();
    Json answer = Json::object();
    if (!tool.empty()) {
        answer["note"] = "These are the picks of " + tool + ", which the user has open";
    }
    answer["selected"] = std::move(listed);
    answer["more"] = more;
    return answer;
}

} // namespace kalve137::app::agent
