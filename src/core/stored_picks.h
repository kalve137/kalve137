// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/feature.h"
#include "core/pick_list.h"

#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>
#include <nlohmann/json.hpp>

#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace kalve137::core {

nlohmann::json toJson(const gp_Pnt& p);
gp_Pnt pointFrom(const nlohmann::json& j);
nlohmann::json toJson(const gp_Vec& v);
gp_Vec vecFrom(const nlohmann::json& j);

nlohmann::json refToJson(const TopoRef& ref);
nlohmann::json refsToJson(const std::vector<TopoRef>& refs);
std::vector<TopoRef> refsFrom(const nlohmann::json& j);
TopoRef projectionRefFrom(const nlohmann::json& j);

nlohmann::json profilesToJson(const ProfileRef& ref);
ProfileRef profilesFrom(const nlohmann::json& j);

template <typename Pick>
void putNumbers(nlohmann::json& j, const std::string& key, const PickList<Pick>& list)
{
    if (!list.numbered()) {
        return;
    }
    const bool readsTheSameWithout = list.size() == 1 && list.next() == 1;
    if (!list.empty() && !readsTheSameWithout) {
        j[key + "_numbers"] = list.numbers();
    }
    if (list.next() > list.afterHighest()) {
        j[key + "_next"] = list.next();
    }
}

template <typename Pick>
PickList<Pick> pickListFrom(const nlohmann::json& j, const std::string& key, std::vector<Pick> picks)
{
    constexpr int kHighestNumber = 1'000'000'000;
    auto list = PickList<Pick>::withoutNumbers(std::move(picks));
    if (const auto stored = j.find(key + "_numbers"); stored != j.end()) {
        auto numbers = stored->get<std::vector<int>>();
        const std::set<int> given(numbers.begin(), numbers.end());
        if (numbers.size() != list.size() || given.size() != numbers.size() ||
            (!given.empty() && (*given.begin() < 0 || *given.rbegin() > kHighestNumber))) {
            throw std::runtime_error("The design file is damaged: picks and their numbers don't match");
        }
        list.setNumbers(std::move(numbers));
    }
    const int next = j.value(key + "_next", 0);
    if (next < 0 || next > kHighestNumber) {
        throw std::runtime_error("The design file is damaged: a pick number is out of range");
    }
    list.raiseNext(next);
    return list;
}

} // namespace kalve137::core
