// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/rhi/viewport.h"

#include <utility>

namespace kalve137::render {

void Viewport::setViewCube(const std::optional<ViewCubeStyle>& style)
{
    if (style == m_cubeStyle) {
        return;
    }
    m_cubeStyle = style;
    refreshViewCube();
    update();
}

void Viewport::setNavBarArea(const QRectF& area)
{
    const std::optional<ScreenBox> bar =
        area.isEmpty() ? std::nullopt
                       : std::optional(ScreenBox{
                             .left = area.left(), .top = area.top(), .right = area.right(), .bottom = area.bottom()});
    if (bar == m_navBar) {
        return;
    }
    m_navBar = bar;
    refreshViewCube();
    update();
}

QRectF Viewport::viewCubeRect() const
{
    if (!m_cubeStyle) {
        return {};
    }
    const camera::ScreenPoint center = cubeCenter(height(), m_navBar);
    return {center.x - kCubeHalfSize, center.y - kCubeHalfSize, 2.0 * kCubeHalfSize, 2.0 * kCubeHalfSize};
}

ViewCubeDraw Viewport::viewCubeDraw() const
{
    return {.revision = m_cubeRevision,
            .triangles = m_cubeGeometry.triangles,
            .labels = m_cubeGeometry.labels,
            .layers = m_cubeGeometry.layers};
}

bool Viewport::hoverViewCube(std::optional<QPointF> pointer)
{
    m_cubePointer = pointer;
    const std::optional<std::size_t> before = m_cubeHovered;
    refreshViewCube();
    if (m_cubeHovered != before) {
        update();
    }
    return m_cubeHovered.has_value();
}

void Viewport::refreshViewCube()
{
    ViewCubeGeometry geometry;
    m_cubeHovered.reset();
    if (m_cubeStyle) {
        const CubeView view = cubeView(m_camera, cubeCenter(height(), m_navBar));
        if (m_cubePointer) {
            m_cubeHovered = cubeFacetAt(view, {m_cubePointer->x(), m_cubePointer->y()});
        }
        geometry = placeViewCube(view, *m_cubeStyle, m_cubeHovered);
    }
    if (geometry != m_cubeGeometry) {
        m_cubeGeometry = std::move(geometry);
        ++m_cubeRevision;
    }
}

} // namespace kalve137::render
