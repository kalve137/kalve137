// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/rhi/rhi_backend.h"
#include "render/rhi/rhi_backend_detail.h"
#include "render/style.h"
#include "render/view_cube.h"

#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QMatrix4x4>
#include <QPainter>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <rhi/qrhi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

namespace kalve137::render {

using namespace rhi_backend_detail;

namespace {

constexpr double kTexelsPerPixel = 4.0;
constexpr double kLabelMargin = 8.0;

QFont labelFont(const QString& family, std::size_t text, double scale)
{
    QFont font(family);
    font.setWeight(QFont::Medium);
    font.setHintingPreference(QFont::PreferNoHinting);
    font.setPixelSize(
        static_cast<int>(std::lround((text < kCubeFaceTexts ? kCubeLabelPixels : kCubeAxisLabelPixels) * scale)));
    return font;
}

} // namespace

bool RhiBackend::createViewCubeShared()
{
    m_viewCube.uniforms.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(Uniforms)));
    m_viewCube.sampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                               QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    if (!m_viewCube.uniforms->create() || !m_viewCube.sampler->create()) {
        return false;
    }
    m_viewCube.fillBindings = bindingsWith(m_layoutTexture.get(), m_viewCube.uniforms.get());
    m_viewCube.labelLayout = bindingsWith(m_layoutTexture.get(), m_viewCube.uniforms.get());
    return m_viewCube.fillBindings != nullptr && m_viewCube.labelLayout != nullptr;
}

bool RhiBackend::createViewCubePipelines(QRhiRenderPassDescriptor* pass, int samples)
{
    m_viewCubeFills = pipelineFor({"grid_fill.vert", "grid.frag", Input::OverlayFill, Depth::Off, 0, 0.0F, Blend::Over},
                                  pass, samples, m_viewCube.fillBindings.get());
    m_viewCubeLabels =
        pipelineFor({"cube_label.vert", "cube_label.frag", Input::CubeLabels, Depth::Off, 0, 0.0F, Blend::Alpha}, pass,
                    samples, m_viewCube.labelLayout.get());
    return m_viewCubeFills != nullptr && m_viewCubeLabels != nullptr;
}

bool RhiBackend::uploadViewCubeTexts(double ratio, QRhiResourceUpdateBatch* updates)
{
    const double scale = ratio * kTexelsPerPixel;
    std::array<QPainterPath, kCubeTexts.size()> paths;
    double width = 0.0;
    double height = 0.0;
    for (std::size_t i = 0; i < kCubeTexts.size(); ++i) {
        const QFont font = labelFont(m_textFamily, i, scale);
        const QString text = QString::fromLatin1(kCubeTexts.at(i));
        paths.at(i).addText(QPointF(), font, text);
        const QRectF ink =
            paths.at(i).boundingRect().adjusted(-kLabelMargin, -kLabelMargin, kLabelMargin, kLabelMargin);
        const QPointF anchor =
            i < kCubeFaceTexts ? QPointF(ink.center().x(), -QFontMetricsF(font).capHeight() / 2.0) : QPointF();
        m_viewCube.texts.at(i) = {.ink = ink.translated(-anchor), .top = height};
        paths.at(i).translate(-ink.left(), height - ink.top());
        width = std::max(width, ink.width());
        height += std::ceil(ink.height());
    }
    QImage image(QSizeF(width, height).toSize() + QSize(1, 1), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        for (const QPainterPath& path : paths) {
            painter.fillPath(path, Qt::white);
        }
    }
    const QImage texels = image.convertToFormat(QImage::Format_RGBA8888);
    m_viewCube.labelBindings.reset();
    m_viewCube.image.reset(m_rhi->newTexture(QRhiTexture::RGBA8, texels.size()));
    if (!m_viewCube.image->create()) {
        m_viewCube.image.reset();
        return false;
    }
    m_viewCube.labelBindings.reset(m_rhi->newShaderResourceBindings());
    m_viewCube.labelBindings->setBindings(
        {QRhiShaderResourceBinding::uniformBuffer(
             0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
             m_viewCube.uniforms.get()),
         QRhiShaderResourceBinding::sampledTexture(
             1, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
             m_viewCube.image.get(), m_viewCube.sampler.get())});
    if (!m_viewCube.labelBindings->create()) {
        return false;
    }
    updates->uploadTexture(m_viewCube.image.get(),
                           QRhiTextureUploadEntry(0, 0, QRhiTextureSubresourceUploadDescription(texels)));
    m_viewCube.ratio = ratio;
    m_viewCube.revision = 0;
    return true;
}

bool RhiBackend::refreshViewCube(const ViewCubeDraw& cube, const Frame& frame, QRhiResourceUpdateBatch* updates)
{
    if (cube.empty()) {
        m_viewCube.layers = {};
        m_viewCube.revision = 0;
        return true;
    }
    if (m_viewCube.ratio != frame.pixelRatio && !uploadViewCubeTexts(frame.pixelRatio, updates)) {
        return false;
    }
    QMatrix4x4 pixels;
    pixels.ortho(0.0F, static_cast<float>(frame.width / frame.pixelRatio),
                 static_cast<float>(frame.height / frame.pixelRatio), 0.0F, -1.0F, 1.0F);
    const QMatrix4x4 clip = m_rhi->clipSpaceCorrMatrix() * pixels;
    Uniforms uniforms;
    std::memcpy(uniforms.viewProjection.data(), clip.constData(), sizeof(uniforms.viewProjection));
    uniforms.wideViewProjection = uniforms.viewProjection;
    updates->updateDynamicBuffer(m_viewCube.uniforms.get(), 0, sizeof(Uniforms), &uniforms);
    if (cube.revision == m_viewCube.revision) {
        return true;
    }
    m_viewCube.revision = 0;
    const double scale = frame.pixelRatio * kTexelsPerPixel;
    const QSizeF size(m_viewCube.image->pixelSize());
    std::vector<CubeLabelVertex> labels;
    labels.reserve(cube.labels.size() * kCubeLabelCorners.size());
    for (const CubeLabel& label : cube.labels) {
        const CubeText& text = m_viewCube.texts.at(label.text);
        for (const std::array<double, 2>& corner : kCubeLabelCorners) {
            const double x = corner[0] * text.ink.width();
            const double y = corner[1] * text.ink.height();
            const double right = (text.ink.left() + x) / scale;
            const double down = (text.ink.top() + y) / scale;
            labels.push_back(
                {.position = {static_cast<float>(label.at.x + (label.right.x * right) + (label.down.x * down)),
                              static_cast<float>(label.at.y + (label.right.y * right) + (label.down.y * down))},
                 .texel = {static_cast<float>(x / size.width()), static_cast<float>((text.top + y) / size.height())},
                 .color = label.color});
        }
    }
    if (!uploadInto(cube.triangles.data(), cube.triangles.size_bytes(), cube.triangles.size(), m_viewCube.triangles,
                    updates) ||
        !uploadInto(labels.data(), labels.size() * sizeof(CubeLabelVertex), labels.size(), m_viewCube.labels,
                    updates)) {
        return false;
    }
    m_viewCube.layers = cube.layers;
    m_viewCube.revision = cube.revision;
    return true;
}

void RhiBackend::drawViewCube(QRhiCommandBuffer* buffer, const QRhiViewport& viewport) const
{
    const auto part = [&](QRhiGraphicsPipeline* pipeline, QRhiShaderResourceBindings* bindings,
                          const Geometry& geometry, std::uint32_t from, std::uint32_t to) {
        if (from == to) {
            return;
        }
        buffer->setGraphicsPipeline(pipeline);
        buffer->setViewport(viewport);
        buffer->setShaderResources(bindings);
        const QRhiCommandBuffer::VertexInput input(geometry.buffer.get(), 0);
        buffer->setVertexInput(0, 1, &input);
        buffer->draw(to - from, 1, from);
    };
    CubeLayer from;
    for (const CubeLayer& layer : m_viewCube.layers) {
        const auto corners = static_cast<std::uint32_t>(kCubeLabelCorners.size());
        if (layer.triangleEnd > 0) {
            part(m_viewCubeFills.get(), m_viewCube.fillBindings.get(), m_viewCube.triangles, from.triangleEnd,
                 layer.triangleEnd);
        }
        if (layer.labelEnd > 0) {
            part(m_viewCubeLabels.get(), m_viewCube.labelBindings.get(), m_viewCube.labels, from.labelEnd * corners,
                 layer.labelEnd * corners);
        }
        from = layer;
    }
}

} // namespace kalve137::render
