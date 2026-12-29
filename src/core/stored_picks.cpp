// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/stored_picks.h"

#include <algorithm>
#include <string_view>

namespace kalve137::core {

using nlohmann::json;

namespace {

[[noreturn]] void refuse(std::string_view problem)
{
    throw std::runtime_error("The design file is damaged: " + std::string(problem));
}

TopoRef refFrom(const json& j)
{
    TopoRef ref(pointFrom(j.at("point")));
    const auto faces = j.find("faces");
    if (faces == j.end()) {
        ref.names = j.value("names", std::vector<std::string>());
        return ref;
    }
    ref.faces = faces->get<std::vector<FaceKey>>();
    const auto isNameless = [](const FaceKey& key) {
        return key.empty() || std::ranges::any_of(key, [](const std::string& name) { return name.empty(); });
    };
    if (ref.faces.empty() || std::ranges::any_of(ref.faces, isNameless)) {
        refuse("a picked face has no name");
    }
    ref.kind = j.at("kind").get<std::string>();
    if (const auto twin = j.find("twin"); twin != j.end()) {
        const gp_Vec fromMiddle = vecFrom(twin->at("from_middle"));
        const auto inBody = twin->find("from_middle_in_body");
        ref.twin = Twin{.of = twin->at("of").get<int>(),
                        .fromMiddle = fromMiddle,
                        .fromMiddleInBody = inBody == twin->end() ? fromMiddle : vecFrom(*inBody),
                        .apart = twin->at("apart").get<double>(),
                        .merged = twin->value("merged", false),
                        .lost = twin->value("lost", false),
                        .beside = twin->value("beside", std::set<std::string>())};
        if (ref.twin->of < 2 || ref.twin->apart < 0.0) {
            refuse("a pick is one of several, but the others don't add up");
        }
    }
    return ref;
}

} // namespace

json toJson(const gp_Pnt& p)
{
    return json::array({p.X(), p.Y(), p.Z()});
}

gp_Pnt pointFrom(const json& j)
{
    return gp_Pnt(j.at(0).get<double>(), j.at(1).get<double>(), j.at(2).get<double>());
}

json toJson(const gp_Vec& v)
{
    return json::array({v.X(), v.Y(), v.Z()});
}

gp_Vec vecFrom(const json& j)
{
    return gp_Vec(j.at(0).get<double>(), j.at(1).get<double>(), j.at(2).get<double>());
}

json refToJson(const TopoRef& ref)
{
    if (ref.isOlder()) {
        return {{"point", toJson(ref.point)}, {"names", ref.names}};
    }
    json result = {{"point", toJson(ref.point)}, {"faces", ref.faces}, {"kind", ref.kind}};
    if (ref.twin) {
        json twin = {{"of", ref.twin->of}, {"from_middle", toJson(ref.twin->fromMiddle)}, {"apart", ref.twin->apart}};
        if (toJson(ref.twin->fromMiddleInBody) != twin["from_middle"]) {
            twin["from_middle_in_body"] = toJson(ref.twin->fromMiddleInBody);
        }
        if (ref.twin->merged) {
            twin["merged"] = true;
        }
        if (ref.twin->lost) {
            twin["lost"] = true;
        }
        if (!ref.twin->beside.empty()) {
            twin["beside"] = ref.twin->beside;
        }
        result["twin"] = std::move(twin);
    }
    return result;
}

json refsToJson(const std::vector<TopoRef>& refs)
{
    json result = json::array();
    for (const TopoRef& ref : refs) {
        result.push_back(refToJson(ref));
    }
    return result;
}

std::vector<TopoRef> refsFrom(const json& j)
{
    std::vector<TopoRef> result;
    for (const json& ref : j) {
        result.push_back(ref.is_array() ? TopoRef(pointFrom(ref)) : refFrom(ref));
    }
    return result;
}

TopoRef projectionRefFrom(const json& j)
{
    if (!j.is_object()) {
        refuse("a projection ref is not an object");
    }
    if (!j.contains("faces") && !j.contains("names")) {
        refuse("a projection names no faces");
    }
    return refFrom(j);
}

json profilesToJson(const ProfileRef& ref)
{
    json seeds = json::array();
    json curves = json::array();
    bool keyed = false;
    for (const ProfilePick& pick : ref.seeds) {
        seeds.push_back(json::array({pick.point.x, pick.point.y}));
        curves.push_back(pick.curves);
        keyed = keyed || !pick.curves.empty();
    }
    json result = {{"sketch", ref.sketch}, {"seeds", std::move(seeds)}};
    if (keyed) {
        result["curves"] = std::move(curves);
    }
    putNumbers(result, "seeds", ref.seeds);
    return result;
}

ProfileRef profilesFrom(const json& j)
{
    std::vector<ProfilePick> seeds;
    for (const json& seed : j.at("seeds")) {
        seeds.emplace_back(sketch::Vec2{seed.at(0).get<double>(), seed.at(1).get<double>()});
    }
    if (const auto curves = j.find("curves"); curves != j.end()) {
        if (curves->size() != seeds.size()) {
            throw std::runtime_error("The design file is damaged: profile picks and their curves don't match");
        }
        for (std::size_t i = 0; i < seeds.size(); ++i) {
            std::vector<sketch::Id>& ids = seeds[i].curves;
            ids = curves->at(i).get<std::vector<int>>();
            if (std::ranges::find(ids, 0) != ids.end()) {
                throw std::runtime_error("The design file is damaged: a profile pick names curve 0");
            }
            std::ranges::sort(ids);
        }
    }
    return {j.at("sketch").get<int>(), pickListFrom(j, "seeds", std::move(seeds))};
}

} // namespace kalve137::core
