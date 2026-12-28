// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/rhi/viewport.h"

#include <gtest/gtest.h>

namespace kalve137::render {
namespace {

DeviceProbe openGl(int major, int minor, bool es)
{
    return {.created = true, .texelFetch = true, .openGl = true, .openGlEs = es, .major = major, .minor = minor};
}

TEST(StartProblem, ADeviceThatDoesNotStartIsNoDevice)
{
    EXPECT_EQ(startProblem({}), StartProblem::NoDevice);
}

TEST(StartProblem, TheShadersNeedTexelFetch)
{
    EXPECT_EQ(startProblem({.created = true, .texelFetch = true}), StartProblem::None);
    EXPECT_EQ(startProblem({.created = true, .texelFetch = false}), StartProblem::TooOld);
}

TEST(StartProblem, OpenGlNeedsThreePointTwoOrEsThree)
{
    EXPECT_EQ(startProblem(openGl(4, 6, false)), StartProblem::None);
    EXPECT_EQ(startProblem(openGl(3, 2, false)), StartProblem::None);
    EXPECT_EQ(startProblem(openGl(3, 1, false)), StartProblem::TooOld);
    EXPECT_EQ(startProblem(openGl(2, 1, false)), StartProblem::TooOld);
    EXPECT_EQ(startProblem(openGl(3, 0, true)), StartProblem::None);
    EXPECT_EQ(startProblem(openGl(2, 0, true)), StartProblem::TooOld);
}

TEST(SoftwareDevice, IsWhatTheDeviceReports)
{
    EXPECT_TRUE(isSoftwareDevice(true, QStringLiteral("Microsoft Basic Render Driver")));
    EXPECT_TRUE(isSoftwareDevice(false, QStringLiteral("Mesa llvmpipe (LLVM 20.1.2, 256 bits) 4.5 (Core Profile)")));
    EXPECT_TRUE(isSoftwareDevice(false, QStringLiteral("Mesa softpipe 3.3 (Core Profile)")));
    EXPECT_FALSE(isSoftwareDevice(false, QStringLiteral("NVIDIA GeForce RTX 4080 Laptop GPU")));
    EXPECT_FALSE(isSoftwareDevice(false, QStringLiteral("Intel Mesa Intel(R) Graphics (ADL-N) 4.6 (Core Profile)")));
    EXPECT_FALSE(isSoftwareDevice(false, QString()));
}

} // namespace
} // namespace kalve137::render
