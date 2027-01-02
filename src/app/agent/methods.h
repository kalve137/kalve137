// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/agent/lines.h"
#include "app/agent/memo.h"
#include "app/agent/refs.h"
#include "app/view/pick.h"

#include <QString>

#include <chrono>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string_view>
#include <vector>

namespace kalve137::app {
class DesignSession;
}

namespace kalve137::app::agent {

struct OpenDesign {
    const DesignSession* session = nullptr;
    std::function<QString()> busyReason;
    std::function<HeldPicks()> selected;
    std::uint64_t revision = 0;
    std::chrono::milliseconds readTime{1000};
    std::chrono::milliseconds pairTime{250};
    std::chrono::milliseconds mostTime{10000};
    std::shared_ptr<Memo> memo = std::make_shared<Memo>();
};

struct Method {
    std::string_view name;
    std::vector<std::string_view> fields;
    Json (*read)(const OpenDesign& design, const Json& params);
};

inline constexpr const char* kExpectedRevision = "expected_revision";

const Method* methodNamed(std::string_view name);

Target targetIn(const OpenDesign& design, const Json& params, const char* field, std::initializer_list<RefKind> kinds);
std::function<bool()> stopAfter(std::chrono::milliseconds time);
Refusal tookTooLong(const OpenDesign& design, const std::string& work, std::string hint);
Json summaryOf(const OpenDesign& design, const core::Feature& feature);

Json readDesign(const OpenDesign& design, const Json& params);
Json readFeature(const OpenDesign& design, const Json& params);
Json readBody(const OpenDesign& design, const Json& params);
Json readSelection(const OpenDesign& design, const Json& params);
Json measure(const OpenDesign& design, const Json& params);
Json checkDesign(const OpenDesign& design, const Json& params);

} // namespace kalve137::app::agent
