// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/agent/methods.h"

#include <string>
#include <string_view>

namespace kalve137::app::agent {

class Talk {
public:
    explicit Talk(const OpenDesign& design) : m_design(&design) {}

    std::string answer(std::string_view line);
    bool greeted() const { return m_greeted; }

private:
    Json result(const std::string& method, const Json& params);
    Json hello(const Json& params);

    const OpenDesign* m_design;
    bool m_greeted = false;
};

} // namespace kalve137::app::agent
