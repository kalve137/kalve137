// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/grid.h"
#include "render/rhi/glyph_atlas.h"
#include "render/rhi/rhi_backend.h"
#include "render/style.h"

#include <QImage>
#include <rhi/qrhi.h>

#include <memory>
#include <vector>

namespace kalve137::render {

void RhiBackend::setTextFamily(const QString& family)
{
    m_textFamily = family;
    for (const AnnotationGpu* text : {&m_annotations, &m_gridLabels}) {
        if (text->glyphs != nullptr) {
            text->glyphs->setFamily(family);
        }
    }
    m_viewCube.ratio = 0.0;
}

bool RhiBackend::uploadAtlas(AnnotationGpu& text, QRhiResourceUpdateBatch* updates) const
{
    const QImage image = text.glyphs->image().convertToFormat(QImage::Format_RGBA8888);
    if (text.atlas == nullptr || text.atlas->pixelSize() != image.size()) {
        text.bindings.reset();
        text.atlas.reset(m_rhi->newTexture(QRhiTexture::RGBA8, image.size()));
        if (!text.atlas->create()) {
            text.atlas.reset();
            return false;
        }
        text.bindings = bindingsWith(text.atlas.get(), text.onGrid ? m_gridUniforms.get() : m_uniforms.get());
        if (text.bindings == nullptr) {
            return false;
        }
    }
    updates->uploadTexture(text.atlas.get(),
                           QRhiTextureUploadEntry(0, 0, QRhiTextureSubresourceUploadDescription(image)));
    text.atlasRevision = text.glyphs->revision();
    return true;
}

bool RhiBackend::refreshAnnotations(const AnnotationDraw& annotations, double ratio, AnnotationGpu& text,
                                    QRhiResourceUpdateBatch* updates)
{
    if (annotations.empty()) {
        text.quads.count = 0;
        text.revision = annotations.revision;
        return true;
    }
    if (text.glyphs == nullptr) {
        text.glyphs = std::make_unique<GlyphAtlas>(m_textFamily, text.onGrid ? kGridLabelPixels : kLabelTextPixels);
    }
    if (annotations.revision == text.revision && text.quads.count > 0 && text.glyphs->isReady(ratio)) {
        return true;
    }
    text.glyphs->prepare(ratio, annotations.labels);
    if (text.glyphs->revision() != text.atlasRevision && !uploadAtlas(text, updates)) {
        text.quads.count = 0;
        return false;
    }
    const std::vector<AnnotationQuad> quads = layoutAnnotations(annotations, text.glyphs->layout());
    if (!uploadInto(quads.data(), quads.size() * sizeof(AnnotationQuad), quads.size(), text.quads, updates)) {
        return false;
    }
    text.revision = annotations.revision;
    return true;
}

} // namespace kalve137::render
