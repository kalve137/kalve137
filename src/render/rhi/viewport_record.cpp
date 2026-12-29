// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/rhi/viewport.h"

#include "render/draw_list.h"
#include "render/rhi/rhi_backend.h"

#include <QColor>
#include <rhi/qrhi.h>

namespace kalve137::render {

void Viewport::record(QRhiCommandBuffer* buffer, QRhiRenderTarget* target)
{
    const snapshot::Color& background = m_style.background;
    const QColor clear = QColor::fromRgbF(background.red, background.green, background.blue, background.alpha);
    QRhiResourceUpdateBatch* updates = nullptr;
    if (m_bodies == nullptr) {
        createBackend();
    }
    if (!m_blocked) {
        updates = rhi()->nextResourceUpdateBatch();
        const camera::Viewport port = viewport();
        m_grid.update(m_camera, port, m_scene.origin);
        refreshDatums();
        refreshViewCube();
        DrawList list = m_chunks.draw(frame());
        list.grid = m_grid.draw(m_camera, port);
        list.datums = datumDraw();
        list.markers = markerDraw();
        list.sketches = sketchDraw();
        list.activeSketch = activeSketchDraw();
        list.annotations = annotationDraw();
        list.handles = handleDraw();
        list.viewCube = viewCubeDraw();
        if (m_bodies->prepare(list, updates)) {
            recover();
        } else {
            fail(Failure::Memory);
        }
    }
    buffer->beginPass(target, clear, {1.0F, 0}, updates);
    if (!m_blocked) {
        m_bodies->draw(buffer, target->pixelSize());
    }
    buffer->endPass();
    if (!m_blocked) {
        m_bodies->drawPost(buffer);
    }
}

QRhiTexture* Viewport::resolvedTexture() const
{
    if (colorTexture() != nullptr) {
        return colorTexture();
    }
    const QRhiRenderTarget* target = renderTarget();
    if (target == nullptr || target->resourceType() != QRhiResource::TextureRenderTarget) {
        return nullptr;
    }
    const QRhiTextureRenderTargetDescription description =
        static_cast<const QRhiTextureRenderTarget*>(target)->description();
    return description.colorAttachmentCount() > 0 ? description.cbeginColorAttachments()->resolveTexture() : nullptr;
}

} // namespace kalve137::render
