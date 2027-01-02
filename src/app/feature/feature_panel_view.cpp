// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/feature/distance_handle.h"
#include "app/feature/feature_panel.h"
#include "app/session/design_session.h"
#include "app/theme/theme.h"
#include "app/view/body_opacity.h"
#include "app/view/panel_picks.h"
#include "app/view/sketch_snapshots.h"
#include "app/view/view_projection.h"
#include "app/view/viewport_picker.h"
#include "geometry/body_mesh.h"
#include "geometry/modeling.h"
#include "geometry/topology.h"
#include "render/chunk_set.h"
#include "render/handles.h"
#include "render/outlines.h"
#include "render/rhi/viewport.h"
#include "snapshot/body.h"
#include "viewer/style.h"

#include <QColor>

#include <NCollection_IndexedMap.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <variant>
#include <vector>

namespace kalve137::app {

namespace {

constexpr double kMovedFaceTolerance = 1e-4;

snapshot::Color colorOf(const QColor& color)
{
    return {static_cast<float>(color.redF()), static_cast<float>(color.greenF()), static_cast<float>(color.blueF())};
}

std::shared_ptr<const snapshot::Body> toolGhost(const core::FeatureTool& tool)
{
    snapshot::Body ghost;
    ghost.feature = tool.feature;
    ghost.mesh = std::make_shared<const snapshot::Mesh>(geometry::meshBody(tool.shape));
    ghost.appearance.color = colorOf(theme::palette().viewport.previewCut);
    ghost.ghost = true;
    return std::make_shared<const snapshot::Body>(std::move(ghost));
}

std::vector<render::OutlineItem> capEdges(const core::FeatureTool& tool)
{
    const snapshot::Color color = colorOf(theme::palette().viewport.bodyEdge);
    std::vector<render::OutlineItem> edges;
    for (const TopoDS_Shape& cap : tool.caps) {
        for (snapshot::Polyline& line : geometry::edgeLines(cap)) {
            edges.push_back({.points = std::move(line), .color = color, .width = viewer::style::kStrokeRegular});
        }
    }
    return edges;
}

void addMovedFace(const core::Body& body, const TopoDS_Face& face, std::set<render::PickedItem>& into)
{
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapes(body.shape, TopAbs_FACE, faces);
    TopExp::MapShapes(body.shape, TopAbs_EDGE, edges);
    const int index = faces.FindIndex(face);
    if (index <= 0) {
        return;
    }
    into.insert({.feature = body.id,
                 .part = body.part,
                 .kind = render::PickKind::Face,
                 .index = static_cast<std::uint32_t>(index - 1)});
    for (TopExp_Explorer edge(face, TopAbs_EDGE); edge.More(); edge.Next()) {
        if (const int found = edges.FindIndex(edge.Current()); found > 0) {
            into.insert({.feature = body.id,
                         .part = body.part,
                         .kind = render::PickKind::Edge,
                         .index = static_cast<std::uint32_t>(found - 1)});
        }
    }
}

} // namespace

void FeaturePanel::publishHandles()
{
    render::Viewport* viewport = m_projection.viewport();
    if (viewport == nullptr) {
        return;
    }
    std::vector<render::HandleItem> items;
    for (const DistanceHandle* handle : {m_handle, m_secondHandle, m_thirdHandle}) {
        if (std::optional<render::HandleItem> item = handle->item()) {
            items.push_back(std::move(*item));
        }
    }
    viewport->setHandles(std::move(items));
}

void FeaturePanel::showPreview(const core::Document& document, const core::Model& model)
{
    render::Viewport* viewport = m_projection.viewport();
    auto* picker = qobject_cast<ViewportPicker*>(&m_source);
    if (viewport == nullptr || picker == nullptr) {
        return;
    }
    const auto visible = [this](core::BodyKey key) { return m_session.isBodyVisible(key); };
    for (core::SnapshotCache* cache : {&m_previewSnapshots, &m_baseSnapshots}) {
        if (cache->size() == 0) {
            cache->seedFrom(m_session.snapshots());
        }
    }
    snapshot::Scene scene = m_previewSnapshots.scene(model, visible);
    const std::set<core::BodyKey> ghosts = previewBodies(model);
    const auto* extrude = std::get_if<core::ExtrudeFeature>(&*m_data);
    const auto* revolve = std::get_if<core::RevolveFeature>(&*m_data);
    const bool newBody = (extrude != nullptr && extrude->operation == core::Operation::NewBody) ||
                         (revolve != nullptr && revolve->operation == core::Operation::NewBody);
    for (std::vector<std::shared_ptr<const snapshot::Body>>* bodies : {&scene.bodies, &scene.hidden}) {
        for (std::shared_ptr<const snapshot::Body>& body : *bodies) {
            if (ghosts.contains(core::BodyKey{.feature = body->feature, .part = body->part})) {
                snapshot::Body ghost = *body;
                ghost.ghost = true;
                ghost.underProfiles = newBody;
                body = std::make_shared<const snapshot::Body>(std::move(ghost));
            }
        }
    }
    const auto* combine = std::get_if<core::CombineFeature>(&*m_data);
    const bool tooled =
        (extrude != nullptr || combine != nullptr) && model.tool.feature != 0 && !model.tool.shape.IsNull();
    const bool cuts = (extrude != nullptr && extrude->operation == core::Operation::Cut) ||
                      (combine != nullptr && combine->operation == core::Operation::Cut);
    if (tooled && cuts) {
        scene.bodies.push_back(toolGhost(model.tool));
    }
    picker->showModel(m_baseModel);
    viewport->setPickScene(m_baseSnapshots.scene(m_baseModel, visible));
    viewport->setScene(withBodyOpacity(std::move(scene), m_scene.pickMode()));
    viewport->setPreviewEdges(tooled ? capEdges(model.tool) : std::vector<render::OutlineItem>{});
    viewport->setSketches(sketchSnapshots(document, model, m_session));
}

void FeaturePanel::showMovedFaces(const Resolved& resolved, const core::Model& model)
{
    auto* picker = qobject_cast<ViewportPicker*>(&m_source);
    if (picker == nullptr) {
        return;
    }
    std::set<render::PickedItem> moved;
    if (const auto* pull = std::get_if<core::OffsetFaceFeature>(&*m_data)) {
        for (const TopoDS_Face& face : resolved.faces) {
            const gp_Pnt point = geometry::facePoint(face);
            const std::optional<gp_Dir> outward = geometry::faceNormal(face, point);
            if (!outward) {
                continue;
            }
            const gp_Pnt tip = point.Translated(gp_Vec(*outward) * pull->distance);
            for (const core::Body& body : model.bodies) {
                if (const std::optional<TopoDS_Face> found = geometry::findFace(body.shape, tip, kMovedFaceTolerance)) {
                    addMovedFace(body, *found, moved);
                    break;
                }
            }
        }
    }
    picker->setDrawnPicks(std::move(moved));
}

void FeaturePanel::endPreview()
{
    if (auto* picker = qobject_cast<ViewportPicker*>(&m_source)) {
        picker->setDrawnPicks({});
    }
    m_previewSnapshots.clear();
    m_baseSnapshots.clear();
    if (render::Viewport* viewport = m_projection.viewport()) {
        viewport->setPickScene(std::nullopt);
        viewport->setPreviewEdges({});
    }
}

void FeaturePanel::showPicks(const Resolved& resolved, const std::vector<const core::Body*>& bodies)
{
    std::vector<TopoDS_Shape> shapes;
    std::vector<core::BodyKey> keys;
    for (const core::Body* body : bodies) {
        shapes.push_back(body->shape);
        keys.push_back(body->key());
    }
    if (auto* picker = qobject_cast<ViewportPicker*>(&m_source)) {
        picker->setPanelPicks({.edges = resolved.edges,
                               .faces = resolved.faces,
                               .bodies = std::move(keys),
                               .openFaces = std::holds_alternative<core::ShellFeature>(*m_data)});
    }
    m_scene.setHighlightedProfiles(resolved.profiles);
    m_scene.setHighlightedEdges(resolved.edges);
    m_scene.setHighlightedFaces(resolved.faces);
    m_scene.setHighlightedBodies(std::move(shapes));
}

} // namespace kalve137::app
