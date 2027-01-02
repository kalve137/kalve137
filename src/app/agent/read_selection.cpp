// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/methods.h"

#include "app/agent/hints.h"
#include "app/session/design_session.h"

#include <TopoDS.hxx>

#include <map>

namespace kalve137::app::agent {

namespace {

class Selected {
public:
    explicit Selected(const OpenDesign& design)
        : m_document(design.session->document()), m_model(design.session->model())
    {}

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
        const BodyRefs* refs = body != nullptr ? &m_refs.try_emplace(pick.body(), *body).first->second : nullptr;
        const BodyRefs::Entry* found = refs != nullptr && !pick.shape.IsNull() ? refs->entryOf(pick.shape) : nullptr;
        if (found == nullptr) {
            return entry(nullptr, "part of an unfinished preview");
        }
        const Hints hints(m_document, *refs);
        return entry(found->ref, pick.kind == Pick::Kind::Face
                                     ? hints.ofFace(*found, factsOf(TopoDS::Face(found->shape)))
                                     : hints.ofEdge(*found, factsOf(TopoDS::Edge(found->shape))));
    }

    const core::Document& m_document;
    const core::Model& m_model;
    std::map<core::BodyKey, BodyRefs> m_refs;
};

} // namespace

Json readSelection(const OpenDesign& design, const Json&)
{
    Selected selected(design);
    Json listed = Json::array();
    for (const Pick& pick : design.selected()) {
        listed.push_back(selected.entryOf(pick));
    }
    return {{"revision", design.revision}, {"selected", std::move(listed)}};
}

} // namespace kalve137::app::agent
