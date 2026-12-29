// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Message_ProgressIndicator.hxx>

#include <functional>

namespace kalve137::geometry {

class StopProgress : public Message_ProgressIndicator {
public:
    explicit StopProgress(const std::function<bool()>& stopped) : m_stopped(stopped) {}

    bool UserBreak() override { return m_stopped && m_stopped(); }

    void Show(const Message_ProgressScope&, const bool) override {}

private:
    const std::function<bool()>& m_stopped;
};

} // namespace kalve137::geometry
