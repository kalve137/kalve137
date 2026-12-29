// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/shell/view_cube_style.h"

#include "app/sketch/sketch_view_items.h"
#include "app/theme/theme.h"
#include "render/style.h"
#include "viewer/style.h"

namespace kalve137::app {

render::ViewCubeStyle viewCubeStyle()
{
    const theme::Palette& colors = theme::palette();
    const viewer::style::Shading& shading =
        theme::isDark() ? viewer::style::kCubeShadingDark : viewer::style::kCubeShadingLight;
    return {
        .side = colorOf(colors.viewport.cubeSide),
        .edge = colorOf(colors.viewport.cubeEdge),
        .corner = colorOf(colors.viewport.cubeCorner),
        .line = colorOf(colors.viewport.cubeLine, 1.0 - render::kCubeLineAlpha),
        .glow = shading.glow,
        .diffuse = shading.diffuse,
        .label = colorOf(colors.viewport.cubeLabel),
        .hover = colorOf(colors.chrome.accentFill),
        .hoverLabel = colorOf(colors.chrome.onAccentFill),
        .axes = {colorOf(colors.viewport.axisX), colorOf(colors.viewport.axisY), colorOf(colors.viewport.axisZ)},
    };
}

} // namespace kalve137::app
