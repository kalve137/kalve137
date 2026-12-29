// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/shell/startup_options.h"

#include <gtest/gtest.h>

namespace kalve137::app {
namespace {

const QString kProgram = QStringLiteral("kalve137");

TEST(StartupOptions, DefaultsToTheNewView)
{
    const ParsedStartup parsed = parseStartup({kProgram, QStringLiteral("design.k137")}, {});
    EXPECT_TRUE(parsed.error.isEmpty());
    EXPECT_EQ(parsed.options.view, ViewKind::New);
    EXPECT_FALSE(parsed.options.graphicsApi);
    EXPECT_EQ(parsed.arguments, QStringList({kProgram, QStringLiteral("design.k137")}));
}

TEST(StartupOptions, StripsTheFlagsFromTheArguments)
{
    const ParsedStartup parsed =
        parseStartup({kProgram, QStringLiteral("--view"), QStringLiteral("new"), QStringLiteral("--graphics-api"),
                      QStringLiteral("Vulkan"), QStringLiteral("design.k137")},
                     {});
    EXPECT_TRUE(parsed.error.isEmpty()) << parsed.error.toStdString();
    EXPECT_EQ(parsed.options.view, ViewKind::New);
    EXPECT_EQ(parsed.options.graphicsApi, render::GraphicsApi::Vulkan);
    EXPECT_EQ(parsed.arguments, QStringList({kProgram, QStringLiteral("design.k137")}));
}

TEST(StartupOptions, TheVariableSelectsTheViewAndTheFlagWins)
{
    EXPECT_EQ(parseStartup({kProgram}, QStringLiteral("new")).options.view, ViewKind::New);
    EXPECT_EQ(
        parseStartup({kProgram, QStringLiteral("--view"), QStringLiteral("old")}, QStringLiteral("new")).options.view,
        ViewKind::Old);
}

TEST(StartupOptions, RejectsUnknownValues)
{
    EXPECT_FALSE(parseStartup({kProgram, QStringLiteral("--view"), QStringLiteral("fast")}, {}).error.isEmpty());
    EXPECT_FALSE(parseStartup({kProgram}, QStringLiteral("fast")).error.isEmpty());
    EXPECT_FALSE(parseStartup({kProgram, QStringLiteral("--view")}, {}).error.isEmpty());
    EXPECT_FALSE(parseStartup({kProgram, QStringLiteral("--view"), QStringLiteral("new"),
                               QStringLiteral("--graphics-api"), QStringLiteral("glide")},
                              {})
                     .error.isEmpty());
}

TEST(StartupOptions, TheApiOverrideNeedsTheViewport)
{
    const QStringList arguments{kProgram, QStringLiteral("--graphics-api"), QStringLiteral("d3d12")};
    const ParsedStartup parsed = parseStartup(arguments, {});
    EXPECT_TRUE(parsed.error.isEmpty()) << parsed.error.toStdString();
    EXPECT_EQ(parsed.options.graphicsApi, render::GraphicsApi::Direct3D12);
    EXPECT_FALSE(parseStartup(arguments, QStringLiteral("old")).error.isEmpty());
}

TEST(StartupOptions, TheApiVariableGoesThroughTheFlagParser)
{
    const ParsedStartup parsed = parseStartupVariables(QStringLiteral("new"), QStringLiteral("OpenGL"));
    EXPECT_TRUE(parsed.error.isEmpty()) << parsed.error.toStdString();
    EXPECT_EQ(parsed.options.view, ViewKind::New);
    EXPECT_EQ(parsed.options.graphicsApi, render::GraphicsApi::OpenGL);
    EXPECT_FALSE(parseStartupVariables(QStringLiteral("new"), {}).options.graphicsApi);
    EXPECT_FALSE(parseStartupVariables(QStringLiteral("new"), QStringLiteral("glide")).error.isEmpty());
    EXPECT_TRUE(parseStartupVariables({}, QStringLiteral("opengl")).error.isEmpty());
    EXPECT_FALSE(parseStartupVariables(QStringLiteral("old"), QStringLiteral("opengl")).error.isEmpty());
}

TEST(StartupOptions, CaptureIsOffUntilTheFlagOrTheVariableTurnsItOn)
{
    EXPECT_FALSE(parseStartup({kProgram, QStringLiteral("design.k137")}, {}).options.capture);
    const ParsedStartup parsed =
        parseStartup({kProgram, QStringLiteral("--capture"), QStringLiteral("design.k137")}, {});
    EXPECT_TRUE(parsed.error.isEmpty()) << parsed.error.toStdString();
    EXPECT_TRUE(parsed.options.capture);
    EXPECT_EQ(parsed.arguments, QStringList({kProgram, QStringLiteral("design.k137")}));
    EXPECT_TRUE(captureFromVariable(QStringLiteral("1")));
    EXPECT_FALSE(captureFromVariable({}));
    EXPECT_FALSE(captureFromVariable(QStringLiteral("0")));
}

} // namespace
} // namespace kalve137::app
