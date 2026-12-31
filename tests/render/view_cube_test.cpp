// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/view_cube.h"

#include "camera/camera.h"
#include "camera/views.h"
#include "render/draw_list.h"
#include "render/style.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

using namespace kalve137;
using camera::Camera;
using camera::ScreenPoint;
using camera::Vec3;
using render::CubeFacet;
using render::CubeFacetKind;
using render::CubeView;
using render::ViewCubeGeometry;
using render::ViewCubeStyle;

namespace {

constexpr ScreenPoint kCenter{100.0, 500.0};
constexpr double kTolerance = 1e-9;
constexpr int kOldViewGammaGap = 5;

snapshot::Color hex(unsigned value)
{
    const auto channel = [&](unsigned shift) { return static_cast<float>((value >> shift) & 0xFFU) / 255.0F; };
    return {channel(16), channel(8), channel(0)};
}

ViewCubeStyle darkStyle()
{
    return {.side = hex(0x465872),
            .edge = hex(0x3C4C63),
            .corner = hex(0x334155),
            .line = {0.6F, 0.7F, 0.8F, 0.55F},
            .glow = 0.5,
            .diffuse = 0.9,
            .label = hex(0xEDEFF2),
            .hover = hex(0xFFB300),
            .hoverLabel = hex(0x101010),
            .axes = {hex(0xD94F4F), hex(0x5FB85F), hex(0x4F86D9)}};
}

CubeView facing(const Vec3& back)
{
    Camera camera;
    camera::lookAt(camera, normalized(back), {0.0, 0.0, 1.0});
    camera::faceDirection(camera, back);
    return render::cubeView(camera, kCenter);
}

CubeView home()
{
    return facing({1.0, -1.0, 1.0});
}

std::size_t facetToward(const Vec3& direction)
{
    const std::vector<CubeFacet>& facets = render::cubeFacets();
    const auto best = std::ranges::max_element(
        facets, {}, [&](const CubeFacet& facet) { return dot(facet.normal, normalized(direction)); });
    return static_cast<std::size_t>(best - facets.begin());
}

ScreenPoint middleOf(const CubeView& view, std::size_t facet)
{
    const std::vector<Vec3>& corners = render::cubeFacets().at(facet).corners;
    Vec3 sum;
    for (const Vec3& corner : corners) {
        sum = sum + corner;
    }
    return view.at(sum / static_cast<double>(corners.size()));
}

std::optional<std::size_t> layerOf(const ViewCubeGeometry& cube, std::string_view text)
{
    for (std::size_t i = 0; i < cube.labels.size(); ++i) {
        if (render::kCubeTexts.at(cube.labels.at(i).text) == text) {
            const auto layer = std::ranges::find_if(
                cube.layers, [&](const render::CubeLayer& candidate) { return i < candidate.labelEnd; });
            return static_cast<std::size_t>(layer - cube.layers.begin());
        }
    }
    return std::nullopt;
}

std::size_t trianglesOf(const ViewCubeGeometry& cube, const snapshot::Color& color)
{
    const auto count = std::ranges::count(cube.triangles, render::vertexColor(color), &render::OverlayVertex::color);
    return static_cast<std::size_t>(count) / 3;
}

double distanceToBorder(const CubeView& view, const ScreenPoint& point)
{
    double nearest = 1e9;
    for (const CubeFacet& facet : render::cubeFacets()) {
        if (dot(facet.normal, view.back) <= 1e-6) {
            continue;
        }
        for (std::size_t i = 0; i < facet.corners.size(); ++i) {
            const ScreenPoint a = view.at(facet.corners.at(i));
            const ScreenPoint b = view.at(facet.corners.at((i + 1) % facet.corners.size()));
            const Vec3 along{b.x - a.x, b.y - a.y, 0.0};
            const Vec3 toPoint{point.x - a.x, point.y - a.y, 0.0};
            const double share = std::clamp(dot(toPoint, along) / dot(along, along), 0.0, 1.0);
            nearest = std::min(nearest, length(toPoint - along * share));
        }
    }
    return nearest;
}

int trianglesOver(const std::vector<render::OverlayVertex>& triangles, const ScreenPoint& point)
{
    int count = 0;
    for (std::size_t i = 0; i < triangles.size(); i += 3) {
        std::array<double, 3> turns{};
        for (std::size_t corner = 0; corner < turns.size(); ++corner) {
            const render::Position& a = triangles.at(i + corner).position;
            const render::Position& b = triangles.at(i + ((corner + 1) % turns.size())).position;
            turns.at(corner) = ((b[0] - a[0]) * (point.y - a[1])) - ((b[1] - a[1]) * (point.x - a[0]));
        }
        count += std::ranges::min(turns) > 0.0 || std::ranges::max(turns) < 0.0 ? 1 : 0;
    }
    return count;
}

} // namespace

TEST(ViewCube, HasAClosedHullOf26OutwardFacets)
{
    const std::vector<CubeFacet>& facets = render::cubeFacets();
    ASSERT_EQ(facets.size(), 26U);
    const auto kinds = [&](CubeFacetKind kind) { return std::ranges::count(facets, kind, &CubeFacet::kind); };
    EXPECT_EQ(kinds(CubeFacetKind::Side), 6);
    EXPECT_EQ(kinds(CubeFacetKind::Edge), 12);
    EXPECT_EQ(kinds(CubeFacetKind::Corner), 8);
    Vec3 closure;
    double volume = 0.0;
    std::vector<Vec3> corners;
    for (const CubeFacet& facet : facets) {
        ASSERT_EQ(facet.corners.size(), facet.kind == CubeFacetKind::Corner ? 3U : 4U);
        for (std::size_t i = 2; i < facet.corners.size(); ++i) {
            const Vec3 area =
                cross(facet.corners.at(i - 1) - facet.corners.at(0), facet.corners.at(i) - facet.corners.at(0)) * 0.5;
            EXPECT_NEAR(dot(normalized(area), facet.normal), 1.0, kTolerance);
            closure = closure + area;
            volume += dot(facet.corners.at(0), area) / 3.0;
        }
        for (const Vec3& corner : facet.corners) {
            if (std::ranges::find(corners, corner) == corners.end()) {
                corners.push_back(corner);
            }
        }
    }
    EXPECT_EQ(corners.size(), 24U);
    EXPECT_LT(length(closure), 1e-6);
    EXPECT_GT(volume, 0.0);
    for (const Vec3& corner : corners) {
        EXPECT_NEAR(std::max({std::abs(corner.x), std::abs(corner.y), std::abs(corner.z)}), 49.35, kTolerance);
    }
}

TEST(ViewCube, HitsTheFacetUnderThePointer)
{
    const CubeView view = home();
    for (std::size_t i = 0; i < render::cubeFacets().size(); ++i) {
        if (dot(render::cubeFacets().at(i).normal, view.back) > 0.2) {
            EXPECT_EQ(render::cubeFacetAt(view, middleOf(view, i)), i);
        }
    }
    EXPECT_EQ(render::cubeFacetAt(view, kCenter), facetToward({1.0, -1.0, 1.0}));
    EXPECT_FALSE(render::cubeFacetAt(view, {kCenter.x + 60.0, kCenter.y}));
    EXPECT_FALSE(render::cubeFacetAt(view, {0.0, 0.0}));
}

TEST(ViewCube, AFacetNearlyEdgeOnTakesNoHit)
{
    const auto tilted = [](double degrees) {
        const double radians = degrees * 3.14159265358979 / 180.0;
        return facing({std::sin(radians), -std::cos(radians), 0.0});
    };
    const std::size_t right = facetToward({1.0, 0.0, 0.0});
    const CubeView below = tilted(9.0);
    const CubeView above = tilted(11.0);
    EXPECT_FALSE(render::cubeFacetAt(below, middleOf(below, right)));
    EXPECT_EQ(render::cubeFacetAt(above, middleOf(above, right)), right);
}

TEST(ViewCube, ShadesFacetsLikeTheOldView)
{
    const ViewCubeGeometry cube = render::placeViewCube(home(), darkStyle(), std::nullopt);
    for (const unsigned measured : {0x50637FU, 0x374458U, 0x485971U, 0x3A485BU, 0x3C4A5EU, 0x415168U, 0x28313EU}) {
        const render::VertexColor wanted = render::vertexColor(hex(measured));
        const bool found = std::ranges::any_of(cube.triangles, [&](const render::OverlayVertex& vertex) {
            return std::abs(vertex.color[0] - wanted[0]) <= kOldViewGammaGap &&
                   std::abs(vertex.color[1] - wanted[1]) <= kOldViewGammaGap &&
                   std::abs(vertex.color[2] - wanted[2]) <= kOldViewGammaGap;
        });
        EXPECT_TRUE(found) << std::hex << measured;
    }
}

TEST(ViewCube, OnlyTheHoveredFacetTurnsGold)
{
    const ViewCubeStyle style = darkStyle();
    const CubeView view = home();
    EXPECT_EQ(trianglesOf(render::placeViewCube(view, style, std::nullopt), style.hover), 0U);
    const ViewCubeGeometry corner = render::placeViewCube(view, style, facetToward({1.0, -1.0, 1.0}));
    EXPECT_EQ(trianglesOf(corner, style.hover), 1U);
    const ViewCubeGeometry front = render::placeViewCube(view, style, facetToward({0.0, -1.0, 0.0}));
    EXPECT_EQ(trianglesOf(front, style.hover), 2U);
    for (const render::CubeLabel& label : front.labels) {
        const bool isFront = std::string_view(render::kCubeTexts.at(label.text)) == "FRONT";
        EXPECT_EQ(label.color == render::vertexColor(style.hoverLabel), isFront);
    }
}

TEST(ViewCube, DrawsEachBorderOnceAsAnEvenLineOverTheFacets)
{
    constexpr int kSamples = 226;
    const ViewCubeStyle style = darkStyle();
    const render::VertexColor color = render::vertexColor(style.line);
    for (const Vec3& back :
         {Vec3{1.0, -1.0, 1.0}, Vec3{-1.0, 1.2, -0.7}, Vec3{0.01, -1.0, 0.004}, Vec3{0.0, -1.0, 0.0}}) {
        const CubeView view = facing(back);
        const ViewCubeGeometry cube = render::placeViewCube(view, style, std::nullopt);
        const auto first = std::ranges::find(cube.triangles, color, &render::OverlayVertex::color);
        const std::vector<render::OverlayVertex> lines(first, cube.triangles.begin() + cube.layers.at(1).triangleEnd);
        ASSERT_FALSE(lines.empty());
        EXPECT_TRUE(std::ranges::all_of(lines, [&](const auto& vertex) { return vertex.color == color; }));
        for (int column = 0; column < kSamples; ++column) {
            for (int row = 0; row < kSamples; ++row) {
                const ScreenPoint point{kCenter.x - 80.013 + (column * 0.71), kCenter.y - 80.027 + (row * 0.71)};
                const double away = distanceToBorder(view, point);
                const int layers = trianglesOver(lines, point);
                if (away < 0.499) {
                    ASSERT_EQ(layers, 1) << back.x << " " << back.y << " " << back.z << " at " << point.x << " "
                                         << point.y;
                } else if (away > 0.75) {
                    ASSERT_EQ(layers, 0) << back.x << " " << back.y << " " << back.z << " at " << point.x << " "
                                         << point.y;
                }
            }
        }
    }
}

TEST(ViewCube, DrawsEachAxisBehindOrInFrontOfTheCube)
{
    const ViewCubeGeometry atHome = render::placeViewCube(home(), darkStyle(), std::nullopt);
    EXPECT_EQ(layerOf(atHome, "X"), 2U);
    EXPECT_EQ(layerOf(atHome, "Y"), 0U);
    EXPECT_EQ(layerOf(atHome, "Z"), 2U);
    EXPECT_EQ(layerOf(atHome, "FRONT"), 1U);
    EXPECT_EQ(layerOf(atHome, "BACK"), std::nullopt);
    const ViewCubeGeometry across = render::placeViewCube(facing({1.0, 1.0, 1.0}), darkStyle(), std::nullopt);
    EXPECT_EQ(across.layers.at(1).triangleEnd, across.triangles.size());
    const ViewCubeGeometry under = render::placeViewCube(facing({-1.0, -1.0, -1.0}), darkStyle(), std::nullopt);
    EXPECT_EQ(under.layers.at(0).triangleEnd, 0U);
}

TEST(ViewCube, StaysWithinItsReachFromEverySide)
{
    constexpr double kLetter = render::kCubeAxisLabelPixels * 0.72;
    for (int turn = 0; turn < 24; ++turn) {
        for (int lift = -6; lift <= 6; ++lift) {
            const double around = turn * 0.2618;
            const double up = lift * 0.26;
            const CubeView view =
                facing({std::cos(up) * std::cos(around), std::cos(up) * std::sin(around), std::sin(up)});
            const ViewCubeGeometry cube = render::placeViewCube(view, darkStyle(), std::nullopt);
            for (const render::OverlayVertex& vertex : cube.triangles) {
                EXPECT_LT(std::hypot(vertex.position[0] - kCenter.x, vertex.position[1] - kCenter.y),
                          render::kCubeReach);
            }
            for (const render::CubeLabel& label : cube.labels) {
                if (label.text >= render::kCubeFaceTexts) {
                    EXPECT_LT(std::hypot(label.at.x + kLetter - kCenter.x, label.at.y - kLetter - kCenter.y),
                              render::kCubeReach);
                }
            }
        }
    }
}

TEST(ViewCube, RisesOnceWhenTheBarComesNear)
{
    constexpr double kHeight = 600.0;
    constexpr double kBarWidth = 318.0;
    EXPECT_EQ(render::cubeCenter(kHeight, std::nullopt).y, kHeight - 100.0);
    int switches = 0;
    double last = kHeight - 150.0;
    for (int width = 320; width <= 2000; ++width) {
        const double left = std::floor((width - kBarWidth) / 2.0);
        const ScreenPoint center = render::cubeCenter(
            kHeight, render::ScreenBox{
                         .left = left, .top = kHeight - 46.0, .right = left + kBarWidth, .bottom = kHeight - 10.0});
        EXPECT_EQ(center.x, 100.0);
        switches += center.y != last ? 1 : 0;
        last = center.y;
    }
    EXPECT_EQ(switches, 1);
    EXPECT_EQ(last, kHeight - 100.0);
}
