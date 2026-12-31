// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "camera/camera.h"
#include "render/draw_list.h"
#include "render/style.h"
#include "snapshot/color.h"

#include <array>
#include <cstddef>
#include <optional>
#include <vector>

namespace kalve137::render {

inline constexpr std::array kCubeTexts{"FRONT", "BACK", "LEFT", "RIGHT", "TOP", "BOTTOM", "X", "Y", "Z"};
inline constexpr std::size_t kCubeFaceTexts = 6;

struct ViewCubeStyle {
    snapshot::Color side;
    snapshot::Color edge;
    snapshot::Color corner;
    snapshot::Color line;
    double glow = 0.0;
    double diffuse = 0.0;
    snapshot::Color label;
    snapshot::Color hover;
    snapshot::Color hoverLabel;
    std::array<snapshot::Color, 3> axes;

    bool operator==(const ViewCubeStyle&) const = default;
};

enum class CubeFacetKind { Side, Edge, Corner };

struct CubeFacet {
    CubeFacetKind kind = CubeFacetKind::Side;
    camera::Vec3 normal;
    std::vector<camera::Vec3> corners;
};

struct ScreenBox {
    double left = 0.0;
    double top = 0.0;
    double right = 0.0;
    double bottom = 0.0;

    bool operator==(const ScreenBox&) const = default;
};

struct CubeView {
    camera::Vec3 right;
    camera::Vec3 up;
    camera::Vec3 back;
    camera::ScreenPoint center;

    camera::ScreenPoint at(const camera::Vec3& point) const;
    camera::ScreenPoint along(const camera::Vec3& direction) const;
};

struct ViewCubeGeometry {
    std::vector<OverlayVertex> triangles;
    std::vector<CubeLabel> labels;
    std::array<CubeLayer, kCubeLayers> layers{};

    bool operator==(const ViewCubeGeometry&) const = default;
};

const std::vector<CubeFacet>& cubeFacets();
camera::ScreenPoint cubeCenter(double viewHeight, const std::optional<ScreenBox>& bar);
CubeView cubeView(const camera::Camera& camera, const camera::ScreenPoint& center);
std::optional<std::size_t> cubeFacetAt(const CubeView& view, const camera::ScreenPoint& point);
ViewCubeGeometry placeViewCube(const CubeView& view, const ViewCubeStyle& style, std::optional<std::size_t> hovered);

} // namespace kalve137::render
