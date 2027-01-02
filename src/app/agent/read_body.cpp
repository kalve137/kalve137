// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/methods.h"

#include "app/agent/hints.h"
#include "app/session/design_session.h"
#include "core/naming.h"
#include "geometry/shapes.h"
#include "geometry/topology.h"

#include <TopoDS.hxx>

#include <algorithm>
#include <functional>

namespace kalve137::app::agent {

namespace {

constexpr std::size_t kMostListed = 500;

struct Wanted {
    bool faces = true;
    bool edges = true;
    const core::Feature* feature = nullptr;
    std::size_t offset = 0;
};

Wanted wantedIn(const OpenDesign& design, const Json& params)
{
    Wanted wanted;
    if (const auto kinds = params.find("kinds"); kinds != params.end()) {
        const auto known = [](const Json& kind) { return kind == "faces" || kind == "edges"; };
        if (!kinds->is_array() || kinds->empty() || !std::ranges::all_of(*kinds, known)) {
            throw badField("kinds", "\"kinds\" takes a list of \"faces\" and \"edges\"");
        }
        wanted.faces = std::ranges::find(*kinds, "faces") != kinds->end();
        wanted.edges = std::ranges::find(*kinds, "edges") != kinds->end();
    }
    if (params.contains("from_feature")) {
        wanted.feature = targetIn(design, params, "from_feature", {RefKind::Feature}).feature;
    }
    if (const auto offset = params.find("offset"); offset != params.end()) {
        if (!offset->is_number_unsigned()) {
            throw badField("offset", "\"offset\" takes a whole number from 0");
        }
        wanted.offset = offset->get<std::size_t>();
    }
    return wanted;
}

Json sketchAxes(const gp_Ax3& plane)
{
    return {{"origin", triple(plane.Location())},
            {"x_axis", triple(plane.XDirection())},
            {"y_axis", triple(plane.YDirection())},
            {"normal", triple(plane.Direction())}};
}

Json faceIn(const BodyRefs::Entry& entry, const Hints& hints)
{
    const TopoDS_Face& face = TopoDS::Face(entry.shape);
    const FaceFacts facts = factsOf(face);
    Json listed{{"ref", entry.ref},
                {"hint", hints.ofFace(entry, facts)},
                {"kind", facts.kind},
                {"area", number(geometry::area(face))},
                {"center", triple(facts.center)}};
    if (facts.plane) {
        listed["normal"] = triple(facts.plane->Direction());
        listed["sketch"] = sketchAxes(*facts.plane);
    }
    if (facts.radius) {
        listed["radius"] = number(*facts.radius);
    }
    if (facts.tubeRadius) {
        listed["tube_radius"] = number(*facts.tubeRadius);
    }
    if (facts.axis) {
        listed["axis"] = triple(*facts.axis);
    }
    if (facts.kind == "cylinder" || facts.kind == "cone") {
        listed["hollow"] = facts.hollow;
    }
    return listed;
}

Json edgeIn(const BodyRefs::Entry& entry, const BodyRefs& refs, const Hints& hints)
{
    const TopoDS_Edge& edge = TopoDS::Edge(entry.shape);
    const EdgeFacts facts = factsOf(edge);
    const std::vector<const BodyRefs::Entry*> faces = refs.facesBeside(entry);
    const std::optional<bool> convex = faces.size() == 2 ? geometry::isConvex(edge, TopoDS::Face(faces.front()->shape),
                                                                              TopoDS::Face(faces.back()->shape))
                                                         : std::nullopt;
    Json listed{{"ref", entry.ref},           {"hint", hints.ofEdge(entry, facts)},
                {"kind", facts.kind},         {"length", number(facts.length)},
                {"from", triple(facts.from)}, {"to", triple(facts.to)}};
    if (facts.radius) {
        listed["radius"] = number(*facts.radius);
        listed["center"] = triple(*facts.center);
        listed["axis"] = triple(*facts.axis);
    }
    listed["convex"] = convex ? Json(*convex) : Json(nullptr);
    return listed;
}

template <typename Describe>
Json page(const std::vector<BodyRefs::Entry>& entries, const Wanted& wanted, std::size_t& more, Describe&& describe)
{
    Json listed = Json::array();
    std::size_t position = 0;
    for (const BodyRefs::Entry& entry : entries) {
        if (wanted.feature != nullptr && std::ranges::none_of(entry.names, [&](const std::string& name) {
                return core::comesFrom(name, *wanted.feature);
            })) {
            continue;
        }
        if (position++ < wanted.offset) {
            continue;
        }
        if (listed.size() < kMostListed) {
            listed.push_back(describe(entry));
        } else {
            ++more;
        }
    }
    return listed;
}

} // namespace

Json readBody(const OpenDesign& design, const Json& params)
{
    const core::Body& body = *targetIn(design, params, "body", {RefKind::Body}).body;
    const Wanted wanted = wantedIn(design, params);
    const BodyRefs refs(body);
    const Hints hints(design.session->document(), refs);
    const std::function<bool()> stopped = stopAfter(design.mostTime);
    const auto goOn = [&] {
        if (stopped()) {
            throw tookTooLong(design, "Listing " + body.name, "Ask for less with \"kinds\" or \"from_feature\"");
        }
    };
    std::size_t moreFaces = 0;
    std::size_t moreEdges = 0;
    Json answer{{"ref", refOf(body.key())}, {"name", body.name}};
    answer["faces"] = Json::array();
    answer["edges"] = Json::array();
    if (wanted.faces) {
        answer["faces"] = page(refs.faces(), wanted, moreFaces, [&](const BodyRefs::Entry& entry) {
            goOn();
            return faceIn(entry, hints);
        });
    }
    if (wanted.edges) {
        answer["edges"] = page(refs.edges(), wanted, moreEdges, [&](const BodyRefs::Entry& entry) {
            goOn();
            return edgeIn(entry, refs, hints);
        });
    }
    answer["more"] = {{"faces", moreFaces}, {"edges", moreEdges}};
    return answer;
}

} // namespace kalve137::app::agent
