// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/shell/main_window.h"

#include "app/feature/feature_panel.h"
#include "app/feature/measure_panel.h"
#include "app/panels/parameters_dialog.h"
#include "app/panels/timeline_widget.h"
#include "app/session/design_session.h"
#include "app/view/camera_commands.h"
#include "app/view/scene.h"
#include "app/view/viewport_picker.h"
#include "core/references.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"

#include "viewer/occt_view_widget.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <TopoDS.hxx>

#include <QApplication>
#include <QStatusBar>
#include <QStringList>

#include <algorithm>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace kalve137::app {

namespace {

constexpr double kPreviewGridScale = 2.0;

render::GridExtent previewGridExtent(const core::Model& model)
{
    Bnd_Box box;
    for (const core::Body& body : model.bodies) {
        BRepBndLib::Add(body.shape, box);
    }
    if (box.IsVoid()) {
        return {.center = {}, .radius = CameraCommands::kEmptySceneHalfSize * kPreviewGridScale};
    }
    const gp_Pnt low = box.CornerMin();
    const gp_Pnt high = box.CornerMax();
    const gp_XYZ middle = (low.XYZ() + high.XYZ()) / 2.0;
    return {.center = {middle.X(), middle.Y(), middle.Z()}, .radius = 0.5 * low.Distance(high) * kPreviewGridScale};
}

} // namespace

QString MainWindow::busyReason() const
{
    if (QApplication::activePopupWidget() != nullptr) {
        return tr("The user has a menu open");
    }
    if (QApplication::activeModalWidget() != nullptr) {
        return tr("The user has a dialog open, reads give the design without what it changes");
    }
    if (isOpening() || m_requestedDesign || m_opensWhenShown) {
        return tr("A design is opening, reads give the one before it");
    }
    if (m_offeringRecoveries) {
        return tr("Kalve is still starting");
    }
    if (m_readingStep) {
        return tr("A STEP file is being imported, reads give the design without it");
    }
    if (m_featurePanel->isActive()) {
        return tr("The user is in a tool, reads give the design without it");
    }
    if (m_measurePanel->isActive()) {
        return tr("The user is measuring");
    }
    if (m_sketchEditor->isActive()) {
        return tr("The user is in a sketch, reads give what is drawn so far");
    }
    if (m_pickingPlane) {
        return tr("The user is picking a plane for a new sketch");
    }
    if (m_timeline->isDraggingMarker()) {
        return tr("The user is moving the timeline marker, reads give the design before that");
    }
    if (m_viewportPicker != nullptr && m_viewportPicker->isBoxing()) {
        return tr("The user is selecting with a box");
    }
    if (m_parameters != nullptr && m_parameters->isTyping()) {
        return tr("The user is typing in Parameters, reads give the values before that");
    }
    if (QGuiApplication::mouseButtons() != Qt::NoButton) {
        return tr("The user is holding a mouse button");
    }
    return {};
}

HeldPicks MainWindow::heldPicks() const
{
    if (m_measurePanel->isActive()) {
        return m_measurePanel->held();
    }
    if (m_featurePanel->isActive()) {
        return m_featurePanel->held();
    }
    return {{}, m_picks->selected(), {}};
}

QString MainWindow::idleSelectionSummary() const
{
    std::vector<TopoDS_Shape> faceShapes;
    std::vector<TopoDS_Shape> edgeShapes;
    for (const Pick& pick : m_picks->selected()) {
        if (pick.shape.IsNull()) {
            continue;
        }
        if (pick.kind == Pick::Kind::Face) {
            faceShapes.push_back(pick.shape);
        } else if (pick.kind == Pick::Kind::Edge) {
            edgeShapes.push_back(pick.shape);
        }
    }
    const auto faces = static_cast<int>(faceShapes.size());
    const auto edges = static_cast<int>(edgeShapes.size());
    const double area = geometry::totalArea(faceShapes);
    const double length = geometry::totalLength(edgeShapes);
    QStringList parts;
    if (faces > 0) {
        parts
            << tr("%1 | Area : %2 mm²").arg(faces == 1 ? tr("1 Face") : tr("%1 Faces").arg(faces)).arg(area, 0, 'f', 2);
    }
    if (edges > 0) {
        parts << tr("%1 | Length : %2 mm")
                     .arg(edges == 1 ? tr("1 Edge") : tr("%1 Edges").arg(edges))
                     .arg(length, 0, 'f', 2);
    }
    return parts.join(QStringLiteral("   "));
}

void MainWindow::startCreateSketch()
{
    m_measurePanel->stop();
    m_featurePanel->cancel();
    if (!m_sketchEditor->isActive()) {
        for (const Pick& pick : m_picks->selected()) {
            if (std::optional<core::SketchFeature> sketch =
                    pick.kind == Pick::Kind::Face ? sketchOn(pick) : std::nullopt) {
                m_picks->clearSelection();
                createSketch(std::move(*sketch));
                return;
            }
        }
    }
    setPickingPlane(true);
    render::GridSettings grid = m_grid;
    grid.extent = previewGridExtent(m_session->model());
    grid.labels = m_preferences.sketchGridLabels;
    showGrid(grid);
    updateStatus();
}

void MainWindow::stopPickingPlane()
{
    if (!m_pickingPlane) {
        return;
    }
    setPickingPlane(false);
    render::GridSettings grid = m_grid;
    grid.extent = std::nullopt;
    grid.plane = viewer::gridPlaneOf(core::originPlane(core::OriginPlane::XY));
    grid.labels = false;
    showGrid(grid);
    updateStatus();
}

void MainWindow::setPickingPlane(bool picking)
{
    m_pickingPlane = picking;
    if (m_viewportPicker != nullptr) {
        m_viewportPicker->setPickingSketchPlane(picking);
    }
    updatePickMode();
}

void MainWindow::updatePickMode()
{
    if (m_measurePanel->isActive() || m_featurePanel->isActive()) {
        return;
    }
    if (m_pickingPlane) {
        m_scene->setPickMode(PickMode::Planes);
    } else if (m_sketchEditor->isActive() && m_sketchEditor->picksModel()) {
        m_scene->setPickMode(PickMode::Project);
    } else {
        m_scene->setPickMode(PickMode::None);
    }
}

void MainWindow::leaveModes()
{
    m_cameraCommands->dropSavedView();
    m_featurePanel->cancel();
    stopPickingPlane();
    finishSketch();
}

std::optional<core::SketchFeature> MainWindow::sketchOn(const Pick& pick) const
{
    const std::optional<gp_Ax3> plane = sketchPlaneOf(pick);
    if (!plane) {
        return std::nullopt;
    }
    core::SketchFeature sketch;
    sketch.plane = *plane;
    sketch.planeName = "Face";
    if (pick.kind == Pick::Kind::OriginPlane) {
        sketch.planeName = core::toString(pick.plane);
    } else if (pick.kind == Pick::Kind::ConstructionPlane) {
        const core::Feature* source = m_session->document().find(pick.feature);
        sketch.planeName = source != nullptr ? source->name : "Plane";
        sketch.planeFeature = pick.feature;
    } else if (const core::Body* body = m_session->model().body(pick.body()); body != nullptr) {
        const TopoDS_Face& picked = TopoDS::Face(pick.shape);
        sketch.face = core::faceRef(*body, picked, pick.point.value_or(geometry::facePoint(picked)));
    }
    return sketch;
}

QString MainWindow::pickPlaneHint() const
{
    const std::optional<Pick> hovered = m_picks->hovered();
    if (!hovered || !sketchPlaneOf(*hovered)) {
        return tr("Click a plane or a flat face to sketch on, Esc to cancel");
    }
    QString target;
    if (hovered->kind == Pick::Kind::OriginPlane) {
        target = tr("%1 plane").arg(QString::fromStdString(std::string(core::toString(hovered->plane))));
    } else if (hovered->kind == Pick::Kind::ConstructionPlane) {
        const core::Feature* source = m_session->document().find(hovered->feature);
        target = source != nullptr ? QString::fromStdString(source->name) : tr("plane");
    } else {
        const core::Body* body = m_session->model().body(hovered->body());
        const bool named = body != nullptr && !body->name.empty();
        target = tr("face of %1").arg(named ? QString::fromStdString(body->name) : tr("Body"));
    }
    return tr("Click to sketch on %1, Esc to cancel").arg(target);
}

void MainWindow::createSketch(core::SketchFeature sketch)
{
    core::FeatureId id = 0;
    m_session->edit(tr("Create Sketch"), [&](core::Document& document) { id = document.add(std::move(sketch)); });
    beginSketch(id);
}

void MainWindow::beginSketch(core::FeatureId id)
{
    const core::Feature* feature = m_session->document().find(id);
    if (feature == nullptr || !std::holds_alternative<core::SketchFeature>(feature->data)) {
        return;
    }
    const bool alreadySketching = m_sketchEditor->isActive();
    m_featurePanel->cancel();
    stopPickingPlane();
    const gp_Ax3 plane = m_session->sketchPlane(id);
    m_sketchEditor->begin(id);
    updatePickMode();
    refreshScene();
    render::GridSettings grid = m_grid;
    grid.plane = viewer::gridPlaneOf(plane);
    grid.labels = m_preferences.sketchGridLabels;
    showGrid(grid);
    if (m_preferences.lookAtSketch) {
        if (!alreadySketching || !m_cameraCommands->hasSavedView()) {
            m_cameraCommands->saveView();
        }
        m_cameraCommands->lookAt(plane);
    }
    updateActions();
    updateStatus();
}

bool MainWindow::sceneIsEmpty() const
{
    const bool hasSketchGeometry = std::ranges::any_of(m_session->document().features(), [](const core::Feature& f) {
        const auto* sketchData = std::get_if<core::SketchFeature>(&f.data);
        return sketchData != nullptr && !sketchData->sketch.curves().empty();
    });
    return m_session->model().bodies.empty() && !hasSketchGeometry;
}

void MainWindow::finishSketch()
{
    if (m_sketchEditor->isActive()) {
        m_measurePanel->stop();
        m_cameraCommands->restoreSavedView();
        m_sketchEditor->acceptPlaces();
    }
    m_sketchEditor->end();
    updatePickMode();
    render::GridSettings grid = m_grid;
    grid.plane = viewer::gridPlaneOf(core::originPlane(core::OriginPlane::XY));
    grid.labels = false;
    showGrid(grid);
    refreshScene();
    updateActions();
    updateStatus();
}

void MainWindow::editFeature(core::FeatureId id)
{
    const core::Feature* feature = m_session->document().find(id);
    if (feature == nullptr) {
        return;
    }
    m_measurePanel->stop();
    if (std::holds_alternative<core::SketchFeature>(feature->data)) {
        beginSketch(id);
        return;
    }
    if (m_sketchEditor->isActive()) {
        finishSketch();
    }
    stopPickingPlane();
    m_featurePanel->cancel();
    m_featurePanel->edit(id);
}

void MainWindow::escape()
{
    if (cancelOpening()) {
        return;
    }
    if (m_measurePanel->isActive()) {
        m_measurePanel->stop();
        return;
    }
    if (m_featurePanel->isActive()) {
        m_featurePanel->cancel();
        return;
    }
    if (m_pickingPlane) {
        stopPickingPlane();
        return;
    }
    if (m_sketchEditor->isActive()) {
        m_sketchEditor->cancel();
        return;
    }
    m_picks->clearSelection();
    updateStatus();
}

void MainWindow::onViewHover()
{
    if (!m_pickingPlane) {
        return;
    }
    const std::optional<Pick> hovered = m_picks->hovered();
    if (const std::optional<gp_Ax3> plane = hovered ? sketchPlaneOf(*hovered) : std::nullopt) {
        render::GridSettings grid = m_grid;
        grid.plane = viewer::gridPlaneOf(*plane);
        showGrid(grid);
    }
    updateStatus();
}

void MainWindow::onViewSelection()
{
    if (m_scene->pickMode() == PickMode::Project) {
        for (const Pick& pick : m_picks->takePicks()) {
            m_sketchEditor->projectPick(pick);
        }
        return;
    }
    if (!m_pickingPlane) {
        if (!m_featurePanel->isActive() && !m_sketchEditor->isActive()) {
            updateStatus();
        }
        return;
    }
    for (const Pick& pick : m_picks->takePicks()) {
        std::optional<core::SketchFeature> sketch = sketchOn(pick);
        if (!sketch) {
            statusBar()->showMessage(tr("Sketches need a flat face"), kMessageTimeoutMs);
            continue;
        }
        stopPickingPlane();
        createSketch(std::move(*sketch));
        return;
    }
}

} // namespace kalve137::app
