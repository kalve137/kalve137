// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/rhi/viewport.h"

#include "log/log.h"
#include "render/draw_list.h"
#include "render/rhi/rhi_backend.h"

#include <QColor>
#include <QElapsedTimer>
#include <QLabel>
#include <QMetaObject>
#include <QMouseEvent>
#include <QOffscreenSurface>
#include <QResizeEvent>
#include <QWheelEvent>
#include <QtGui/qtguiglobal.h>
#include <rhi/qrhi.h>
#if QT_CONFIG(opengl)
#include <QOpenGLContext>
#include <QSurfaceFormat>
#endif
#if QT_CONFIG(vulkan) && __has_include(<vulkan/vulkan.h>)
#define KALVE137_RHI_VULKAN
#include <QVulkanInstance>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace kalve137::render {

constexpr double kWheelNotch = 120.0;

void Viewport::mousePressEvent(QMouseEvent* event)
{
    event->accept();
    const bool left = event->button() == Qt::LeftButton;
    if (left && pressViewCube(event->position(), false)) {
        return;
    }
    if (left && m_leftCaptured) {
        emit capturedPress(event->position(), event->modifiers());
        return;
    }
    emit mousePressed(event->position(), event->button(), buttonsPastViewCube(event->buttons()), event->modifiers());
}

void Viewport::mouseReleaseEvent(QMouseEvent* event)
{
    event->accept();
    const bool left = event->button() == Qt::LeftButton;
    if (left && releaseViewCube(event->position())) {
        return;
    }
    if (left && m_leftCaptured) {
        emit capturedRelease(event->position());
        return;
    }
    emit mouseReleased(event->position(), event->button(), buttonsPastViewCube(event->buttons()), event->modifiers());
}

void Viewport::mouseDoubleClickEvent(QMouseEvent* event)
{
    const bool left = event->button() == Qt::LeftButton;
    if (left && pressViewCube(event->position(), true)) {
        event->accept();
        return;
    }
    if (left && m_leftCaptured) {
        event->accept();
        emit capturedDoubleClick(event->position());
        return;
    }
    QRhiWidget::mouseDoubleClickEvent(event);
}

void Viewport::mouseMoveEvent(QMouseEvent* event)
{
    event->accept();
    if (m_cubePress && !event->buttons().testFlag(Qt::LeftButton)) {
        m_cubePress->held = false;
    }
    const Qt::MouseButtons buttons = buttonsPastViewCube(event->buttons());
    const bool overCube = hoverViewCube(buttons == Qt::NoButton ? std::optional(event->position()) : std::nullopt);
    if (std::exchange(m_overCube, overCube) != overCube && overCube) {
        emit mouseLeft();
    }
    if (overCube || (buttons == Qt::NoButton && event->buttons() != Qt::NoButton)) {
        return;
    }
    emit mouseMoved(event->position(), buttons, event->modifiers());
}

void Viewport::wheelEvent(QWheelEvent* event)
{
    event->accept();
    emit wheelTurned(event->position(), event->angleDelta().y() / kWheelNotch);
}

void Viewport::leaveEvent(QEvent* event)
{
    QRhiWidget::leaveEvent(event);
    m_overCube = hoverViewCube(std::nullopt);
    emit mouseLeft();
}

} // namespace kalve137::render
