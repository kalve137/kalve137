// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/session/preferences.h"

#include <QString>
#include <QtSystemDetection>

#include <gtest/gtest.h>

#include <string>

namespace kalve137::app {
namespace {

using viewer::NavigationPreset;

#ifdef Q_OS_MACOS
const std::string kCtrl = "\u2318";
const std::string kShift = "\u21E7";
#else
const std::string kCtrl = "Ctrl";
const std::string kShift = "Shift";
#endif

struct Texts {
    NavigationPreset preset;
    std::string name;
    std::string hint;
};

TEST(Preferences, MouseSchemesNameThePlatformsModifiers)
{
    const Texts expected[] = {
        {NavigationPreset::MiddleOrbitsCtrlPans, "Middle Orbits, " + kCtrl + " Pans",
         "Orbit: middle drag   Pan: " + kCtrl + " + middle drag   Zoom: wheel or " + kShift +
             " + middle drag   Fit: F6"},
        {NavigationPreset::MiddlePansShiftOrbits, "Middle Pans, " + kShift + " Orbits",
         "Orbit: " + kShift + " + middle drag   Pan: middle drag   Zoom: wheel or " + kCtrl +
             " + middle drag   Fit: F6"},
        {NavigationPreset::MiddleOrbitsShiftPans, "Middle Orbits, " + kShift + " Pans",
         "Orbit: middle drag   Pan: " + kShift + " + middle drag   Zoom: wheel or " + kCtrl +
             " + middle drag   Fit: F6"},
        {NavigationPreset::RightOrbitsCtrlPans, "Right Orbits, " + kCtrl + " Pans",
         "Orbit: right drag   Pan: " + kCtrl + " + right drag   Zoom: wheel or " + kShift +
             " + right drag   Menu: middle click   Fit: F6"},
    };
    for (const Texts& texts : expected) {
        EXPECT_EQ(displayName(texts.preset).toStdString(), texts.name);
        EXPECT_EQ(navigationHint(texts.preset).toStdString(), texts.hint);
    }
}

} // namespace
} // namespace kalve137::app
