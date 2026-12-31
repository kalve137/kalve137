// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/feature/feature_panel.h"

#include "app/feature/distance_handle.h"
#include "app/feature/feature_panel_detail.h"
#include "app/feature/value_edit.h"
#include "app/session/design_session.h"
#include "app/theme/theme.h"
#include "app/view/view_projection.h"
#include "core/naming.h"
#include "core/parameter_table.h"
#include "core/references.h"
#include "core/serialization.h"

#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "geometry/topology.h"
#include "log/log.h"
#include "sketch/profiles.h"

#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>

#include <chrono>
#include <cmath>
#include <variant>

namespace kalve137::app {

QString feature_panel_detail::titleOf(const core::FeatureData& data)
{
    return std::visit(core::Overloaded{
                          [](const core::SketchFeature&) { return FeaturePanel::tr("Sketch"); },
                          [](const core::ExtrudeFeature&) { return FeaturePanel::tr("Extrude"); },
                          [](const core::RevolveFeature&) { return FeaturePanel::tr("Revolve"); },
                          [](const core::FilletFeature&) { return FeaturePanel::tr("Fillet"); },
                          [](const core::ChamferFeature&) { return FeaturePanel::tr("Chamfer"); },
                          [](const core::ShellFeature&) { return FeaturePanel::tr("Shell"); },
                          [](const core::PatternFeature&) { return FeaturePanel::tr("Pattern"); },
                          [](const core::ImportFeature&) { return FeaturePanel::tr("Import"); },
                          [](const core::PlaneFeature& f) {
                              switch (f.kind) {
                              case core::PlaneKind::Offset:
                                  return FeaturePanel::tr("Offset Plane");
                              case core::PlaneKind::Angle:
                                  return FeaturePanel::tr("Plane at Angle");
                              case core::PlaneKind::Midplane:
                                  return FeaturePanel::tr("Midplane");
                              }
                              return FeaturePanel::tr("Plane");
                          },
                          [](const core::OffsetFaceFeature&) { return FeaturePanel::tr("Press Pull"); },
                          [](const core::HoleFeature&) { return FeaturePanel::tr("Hole"); },
                          [](const core::MoveFeature&) { return FeaturePanel::tr("Move"); },
                          [](const core::AxisFeature&) { return FeaturePanel::tr("Axis"); },
                          [](const core::PointFeature&) { return FeaturePanel::tr("Point"); },
                          [](const core::AppearanceFeature&) { return FeaturePanel::tr("Appearance"); },
                      },
                      data);
}

using feature_panel_detail::kMaxLength;
using feature_panel_detail::kMinLength;
using feature_panel_detail::titleOf;

QString FeaturePanel::title() const
{
    if (!m_data) {
        return {};
    }
    return m_editing != 0 ? tr("Edit %1").arg(titleOf(*m_data)) : titleOf(*m_data);
}

namespace {

constexpr int kDragPreviewMs = 16;
constexpr double kArcHandlePixels = 90.0;

PickMode pickModeOf(const core::FeatureData& data)
{
    return std::visit(core::Overloaded{
                          [](const core::SketchFeature&) { return PickMode::None; },
                          [](const core::ExtrudeFeature&) { return PickMode::Profiles; },
                          [](const core::RevolveFeature&) { return PickMode::ProfilesAndLines; },
                          [](const core::FilletFeature&) { return PickMode::Edges; },
                          [](const core::ChamferFeature&) { return PickMode::Edges; },
                          [](const core::ShellFeature&) { return PickMode::Faces; },
                          [](const core::PatternFeature&) { return PickMode::Faces; },
                          [](const core::ImportFeature&) { return PickMode::None; },
                          [](const core::PlaneFeature& f) {
                              return f.kind == core::PlaneKind::Angle ? PickMode::Lines : PickMode::Planes;
                          },
                          [](const core::OffsetFaceFeature&) { return PickMode::Faces; },
                          [](const core::HoleFeature&) { return PickMode::HolePlacement; },
                          [](const core::MoveFeature&) { return PickMode::Faces; },
                          [](const core::AxisFeature&) { return PickMode::AxisSources; },
                          [](const core::PointFeature&) { return PickMode::PointSources; },
                          [](const core::AppearanceFeature&) { return PickMode::Faces; },
                      },
                      data);
}

bool takesPreselection(const core::FeatureData& data)
{
    return std::visit(core::Overloaded{
                          [](const core::SketchFeature&) { return false; },
                          [](const core::ExtrudeFeature&) { return false; },
                          [](const core::RevolveFeature&) { return false; },
                          [](const core::FilletFeature&) { return true; },
                          [](const core::ChamferFeature&) { return true; },
                          [](const core::ShellFeature&) { return true; },
                          [](const core::PatternFeature&) { return true; },
                          [](const core::ImportFeature&) { return false; },
                          [](const core::PlaneFeature&) { return true; },
                          [](const core::OffsetFaceFeature&) { return true; },
                          [](const core::HoleFeature&) { return false; },
                          [](const core::MoveFeature&) { return true; },
                          [](const core::AxisFeature&) { return true; },
                          [](const core::PointFeature&) { return true; },
                          [](const core::AppearanceFeature&) { return true; },
                      },
                      data);
}

bool needsBodyName(core::Operation op)
{
    switch (op) {
    case core::Operation::NewBody:
    case core::Operation::Join:
        return true;
    case core::Operation::Cut:
    case core::Operation::Intersect:
        return false;
    }
    return false;
}

void replaceValue(ValueEdit* box, double value)
{
    if (box != nullptr) {
        box->replaceValue(value);
    }
}

double elapsedMs(std::chrono::steady_clock::time_point since)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
}

} // namespace

FeaturePanel::FeaturePanel(DesignSession& session, Scene& scene, PickSource& picks, const ViewProjection& projection,
                           QWidget* parent)
    : QWidget(parent), m_session(session), m_scene(scene), m_source(picks), m_projection(projection)
{
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(theme::kPanelMargins);
    m_layout->addStretch();
    connect(&picks, &PickSource::selectionChanged, this, &FeaturePanel::onSelectionChanged);

    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(kDragPreviewMs);
    connect(m_previewTimer, &QTimer::timeout, this, &FeaturePanel::updatePreview);
    connect(theme::notifier(), &theme::Notifier::changed, this, &FeaturePanel::updatePreview);

    m_handle = new DistanceHandle(projection, this);
    connect(m_handle, &DistanceHandle::dragged, this, &FeaturePanel::onHandleValue);
    connect(m_handle, &DistanceHandle::edited, this, &FeaturePanel::onHandleValue);
    connect(m_handle, &DistanceHandle::accepted, this, &FeaturePanel::accept);
    m_secondHandle = new DistanceHandle(projection, this);
    m_secondHandle->setActive(false);
    connect(m_secondHandle, &DistanceHandle::dragged, this, &FeaturePanel::onSecondHandleValue);
    connect(m_secondHandle, &DistanceHandle::edited, this, &FeaturePanel::onSecondHandleValue);
    connect(m_secondHandle, &DistanceHandle::accepted, this, &FeaturePanel::accept);
    m_thirdHandle = new DistanceHandle(projection, this);
    m_thirdHandle->setActive(false);
    connect(m_thirdHandle, &DistanceHandle::dragged, this, &FeaturePanel::onThirdHandleValue);
    connect(m_thirdHandle, &DistanceHandle::edited, this, &FeaturePanel::onThirdHandleValue);
    connect(m_thirdHandle, &DistanceHandle::accepted, this, &FeaturePanel::accept);
    const std::array<DistanceHandle*, 3> handles{m_handle, m_secondHandle, m_thirdHandle};
    for (DistanceHandle* handle : handles) {
        connect(handle, &DistanceHandle::itemChanged, this, &FeaturePanel::publishHandles);
        connect(handle, &DistanceHandle::activated, this, [handles, handle] {
            for (DistanceHandle* other : handles) {
                if (other != handle) {
                    other->setActive(false);
                }
            }
        });
    }
}

void FeaturePanel::setHandleIncrements(double length, double angle)
{
    for (DistanceHandle* handle : {m_handle, m_secondHandle, m_thirdHandle}) {
        handle->setIncrement(length);
    }
    m_handle->setArcIncrement(angle);
}

QString FeaturePanel::unsavedTool()
{
    previewFocusedValue(*window());
    if (m_previewTimer->isActive()) {
        updatePreview();
    }
    return isActive() && m_ok->isEnabled() && !changesNothing() ? titleOf(*m_data) : QString();
}

void FeaturePanel::schedulePreview()
{
    if (!m_previewTimer->isActive()) {
        m_previewTimer->start();
    }
}

void FeaturePanel::refreshPreview()
{
    if (isActive()) {
        schedulePreview();
    }
}

void FeaturePanel::setExtrudeDistance(double distance)
{
    auto* extrude = m_data ? std::get_if<core::ExtrudeFeature>(&*m_data) : nullptr;
    if (extrude == nullptr || m_distance == nullptr) {
        return;
    }
    const bool symmetric = extrude->extent == core::ExtrudeExtent::Symmetric;
    if (symmetric) {
        distance = std::copysign(distance, extrude->distance);
    }
    replaceValue(m_distance, std::abs(distance));
    if (!symmetric && m_flip->isChecked() != (distance < 0.0)) {
        m_flip->setChecked(distance < 0.0);
    }
    extrude->distance = distance;
    schedulePreview();
}

void FeaturePanel::onHandleValue(double value)
{
    if (!isActive()) {
        return;
    }
    const auto setSize = [&](double& size) {
        size = value;
        replaceValue(m_size, value);
        schedulePreview();
    };
    std::visit(core::Overloaded{
                   [](core::SketchFeature&) {},
                   [&](core::ExtrudeFeature&) { setExtrudeDistance(value); },
                   [](core::RevolveFeature&) {},
                   [&](core::FilletFeature& f) { setSize(activeSet(f).radius); },
                   [&](core::ChamferFeature& f) { setSize(f.distance); },
                   [&](core::ShellFeature& f) { setSize(f.thickness); },
                   [](core::PatternFeature&) {},
                   [](core::ImportFeature&) {},
                   [&](core::PlaneFeature& f) {
                       (f.kind == core::PlaneKind::Angle ? f.angleDegrees : f.offset) = value;
                       replaceValue(m_size, value);
                       schedulePreview();
                   },
                   [&](core::OffsetFaceFeature& f) {
                       f.distance = value;
                       replaceValue(m_size, value);
                       schedulePreview();
                   },
                   [&](core::HoleFeature& f) { setSize(f.depth); },
                   [&](core::MoveFeature& f) {
                       f.translation.SetX(value);
                       replaceValue(m_offsets[0], value);
                       schedulePreview();
                   },
                   [](core::AxisFeature&) {},
                   [](core::PointFeature&) {},
                   [](core::AppearanceFeature&) {},
               },
               *m_data);
}

void FeaturePanel::onThirdHandleValue(double value)
{
    if (auto* move = m_data ? std::get_if<core::MoveFeature>(&*m_data) : nullptr) {
        move->translation.SetZ(value);
        replaceValue(m_offsets[2], value);
        schedulePreview();
    }
}

void FeaturePanel::onSecondHandleValue(double value)
{
    if (auto* move = m_data ? std::get_if<core::MoveFeature>(&*m_data) : nullptr) {
        move->translation.SetY(value);
        replaceValue(m_offsets[1], value);
        schedulePreview();
        return;
    }
    auto* extrude = m_data ? std::get_if<core::ExtrudeFeature>(&*m_data) : nullptr;
    if (extrude == nullptr) {
        return;
    }
    switch (extrude->extent) {
    case core::ExtrudeExtent::OneSide:
        return;
    case core::ExtrudeExtent::Symmetric:
        setExtrudeDistance(value);
        return;
    case core::ExtrudeExtent::TwoSides:
        extrude->secondDistance = value;
        replaceValue(m_secondDistance, value);
        schedulePreview();
        return;
    }
}

void FeaturePanel::updateHandles(const Resolved& resolved)
{
    const bool firstShow = !m_handle->isShown();
    bool shown = false;
    bool twoArrows = false;
    bool threeArrows = false;
    std::visit(
        core::Overloaded{
            [](const core::SketchFeature&) {},
            [&](const core::ExtrudeFeature& f) {
                if (f.end != core::ExtrudeEnd::Distance) {
                    return;
                }
                gp_XYZ weighted(0.0, 0.0, 0.0);
                double total = 0.0;
                gp_Dir normal;
                for (const auto& [sketchId, index] : resolved.profiles) {
                    const core::SketchState& state = m_baseModel.sketches.at(sketchId);
                    const TopoDS_Face& face = state.profiles.at(index);
                    const double a = geometry::area(face);
                    weighted += geometry::areaCentroid(face).XYZ() * a;
                    total += a;
                    normal = state.plane.Direction();
                }
                if (total <= 0.0) {
                    return;
                }
                const gp_Pnt center(weighted / total);
                const ValueRange eitherWay{.minimum = -kMaxLength, .maximum = kMaxLength, .smallest = kMinLength};
                m_handle->setRange(eitherWay);
                m_secondHandle->setRange(eitherWay);
                switch (f.extent) {
                case core::ExtrudeExtent::OneSide:
                    m_handle->show(center, normal, f.distance, 1.0);
                    break;
                case core::ExtrudeExtent::Symmetric:
                    m_handle->show(center, normal, f.distance, 0.5);
                    m_secondHandle->show(center, normal.Reversed(), f.distance, 0.5);
                    twoArrows = true;
                    break;
                case core::ExtrudeExtent::TwoSides:
                    m_handle->show(center, normal, f.distance, 1.0);
                    m_secondHandle->setRange(m_secondDistance->range());
                    m_secondHandle->show(center, f.distance < 0.0 ? normal : normal.Reversed(), f.secondDistance, 1.0);
                    twoArrows = true;
                    break;
                }
                shown = true;
            },
            [](const core::RevolveFeature&) {},
            [&](const core::FilletFeature& f) {
                if (resolved.edges.empty() || activeSet(f).edges.empty()) {
                    return;
                }
                const TopoDS_Edge& edge = resolved.edges.back();
                if (const auto inward = geometry::edgeBisector(resolved.lastEdgeBody, edge)) {
                    m_handle->setRange(m_size->range());
                    m_handle->show(geometry::edgeMidpoint(edge), *inward, activeSet(f).radius, 1.0);
                    shown = true;
                }
            },
            [&](const core::ChamferFeature& f) {
                if (resolved.edges.empty()) {
                    return;
                }
                const TopoDS_Edge& edge = resolved.edges.back();
                if (const auto inward = geometry::edgeBisector(resolved.lastEdgeBody, edge)) {
                    m_handle->setRange(m_size->range());
                    m_handle->show(geometry::edgeMidpoint(edge), *inward, f.distance, 1.0);
                    shown = true;
                }
            },
            [&](const core::ShellFeature& f) {
                if (resolved.faces.empty()) {
                    return;
                }
                if (const auto rim = geometry::rimInward(resolved.faces.back())) {
                    m_handle->setRange(m_size->range());
                    m_handle->show(rim->Location(), f.inside ? rim->Direction() : rim->Direction().Reversed(),
                                   f.thickness, 1.0);
                    shown = true;
                }
            },
            [](const core::PatternFeature&) {},
            [](const core::ImportFeature&) {},
            [&](const core::PlaneFeature& f) {
                if (f.baseName.empty()) {
                    return;
                }
                switch (f.kind) {
                case core::PlaneKind::Offset:
                    m_handle->setRange(m_size->range());
                    m_handle->show(f.center, f.base.Direction(), f.offset, 1.0);
                    shown = true;
                    break;
                case core::PlaneKind::Angle: {
                    const gp_Vec across = gp_Vec(f.base.Direction()).Crossed(gp_Vec(f.hinge.Direction()));
                    if (across.Magnitude() < kMinLength) {
                        return;
                    }
                    m_handle->setRange(m_size->range());
                    const double radius = kArcHandlePixels * m_projection.worldPerPixel();
                    m_handle->showArc(f.hinge, f.center.Translated(across.Normalized() * radius), f.angleDegrees);
                    shown = true;
                    break;
                }
                case core::PlaneKind::Midplane:
                    break;
                }
            },
            [&](const core::OffsetFaceFeature& f) {
                if (resolved.faces.empty()) {
                    return;
                }
                const TopoDS_Face& face = resolved.faces.back();
                const gp_Pnt point = geometry::facePoint(face);
                if (const auto outward = geometry::faceNormal(face, point)) {
                    m_handle->setRange(m_size->range());
                    m_handle->show(point, *outward, f.distance, 1.0);
                    shown = true;
                }
            },
            [&](const core::HoleFeature& f) {
                if (resolved.holeAxes.empty() || f.throughAll) {
                    return;
                }
                const gp_Ax1& axis = resolved.holeAxes.front();
                m_handle->setRange(m_size->range());
                m_handle->show(axis.Location(), axis.Direction(), f.depth, 1.0);
                shown = true;
            },
            [&](const core::MoveFeature& f) {
                if (f.bodies.empty()) {
                    return;
                }
                m_handle->setRange(m_offsets[0]->range());
                m_secondHandle->setRange(m_offsets[1]->range());
                m_thirdHandle->setRange(m_offsets[2]->range());
                const gp_Vec& t = f.translation;
                m_handle->show(f.pivot.Translated(gp_Vec(0.0, t.Y(), t.Z())), gp::DX(), t.X(), 1.0);
                m_secondHandle->show(f.pivot.Translated(gp_Vec(t.X(), 0.0, t.Z())), gp::DY(), t.Y(), 1.0);
                m_thirdHandle->show(f.pivot.Translated(gp_Vec(t.X(), t.Y(), 0.0)), gp::DZ(), t.Z(), 1.0);
                shown = true;
                twoArrows = true;
                threeArrows = true;
            },
            [](const core::AxisFeature&) {},
            [](const core::PointFeature&) {},
            [](const core::AppearanceFeature&) {},
        },
        *m_data);
    if (!shown) {
        m_handle->hide();
    }
    if (!threeArrows) {
        m_thirdHandle->hide();
    }
    if (!twoArrows) {
        m_secondHandle->hide();
        m_handle->setActive(true);
    }
    if (shown && firstShow) {
        m_handle->setActive(true);
        m_secondHandle->setActive(false);
        m_thirdHandle->setActive(false);
        m_handle->focusBox();
    }
}

void FeaturePanel::startExtrude()
{
    core::ExtrudeFeature extrude;
    m_base = m_session.document();
    m_baseModel = m_session.model();
    preselectProfile(extrude.profiles);
    start(std::move(extrude), 0);
}

void FeaturePanel::startRevolve()
{
    core::RevolveFeature revolve;
    m_base = m_session.document();
    m_baseModel = m_session.model();
    preselectProfile(revolve.profiles);
    revolve.axis = defaultAxis(revolve.profiles);
    start(std::move(revolve), 0);
}

void FeaturePanel::startFillet()
{
    startFresh(core::FilletFeature{});
}

void FeaturePanel::startChamfer()
{
    startFresh(core::ChamferFeature{});
}

void FeaturePanel::startShell()
{
    startFresh(core::ShellFeature{});
}

void FeaturePanel::startPattern()
{
    startFresh(core::PatternFeature{});
}

void FeaturePanel::startPressPull()
{
    m_pressPull = true;
    startFresh(core::OffsetFaceFeature{});
}

void FeaturePanel::startHole()
{
    startFresh(core::HoleFeature{});
}

void FeaturePanel::startMove()
{
    startFresh(core::MoveFeature{});
}

void FeaturePanel::startAppearance()
{
    startAppearanceOn({});
}

void FeaturePanel::startAppearanceOn(std::vector<core::BodyKey> bodies)
{
    core::AppearanceFeature appearance;
    appearance.bodies = std::move(bodies);
    startFresh(std::move(appearance));
}

void FeaturePanel::startOffsetPlane()
{
    startFresh(core::PlaneFeature{});
}

void FeaturePanel::startPlaneAtAngle()
{
    core::PlaneFeature plane;
    plane.kind = core::PlaneKind::Angle;
    startFresh(std::move(plane));
}

void FeaturePanel::startMidplane()
{
    core::PlaneFeature plane;
    plane.kind = core::PlaneKind::Midplane;
    startFresh(std::move(plane));
}

void FeaturePanel::startAxis()
{
    startFresh(core::AxisFeature{});
}

void FeaturePanel::startPoint()
{
    startFresh(core::PointFeature{});
}

void FeaturePanel::startFresh(core::FeatureData featureData)
{
    m_base = m_session.document();
    m_baseModel = m_session.model();
    m_expressions.clear();
    start(std::move(featureData), 0);
    const std::vector<Pick> preselection = m_scene.takePreselection();
    if (preselection.empty() || !takesPreselection(*m_data)) {
        return;
    }
    K137_DEBUG(Input, "{} takes {} preselected picks", titleOf(*m_data).toStdString(), preselection.size());
    for (const Pick& pick : preselection) {
        togglePick(pick);
    }
    updatePreview();
}

void FeaturePanel::edit(core::FeatureId id)
{
    const core::Feature* feature = m_session.document().find(id);
    if (feature == nullptr || std::holds_alternative<core::SketchFeature>(feature->data)) {
        return;
    }
    if (std::holds_alternative<core::ImportFeature>(feature->data)) {
        emit message(tr("An imported body has no settings to edit"));
        return;
    }
    m_base = settledDocument();
    m_base.setMarker(static_cast<std::size_t>(m_base.indexOf(id)));
    m_baseModel = core::recompute(m_base);
    m_expressions = feature->expressions;
    start(m_base.find(id)->data, id);
}

void FeaturePanel::bindField(ValueEdit* box, const std::string& key)
{
    box->acceptNames([this] { return core::parameterValues(m_session.document()); });
    if (const auto found = m_expressions.find(key); found != m_expressions.end()) {
        box->setExpression(QString::fromStdString(found->second));
    }
    connect(box, &ValueEdit::expressionChanged, this, [this, key](const QString& canonical) {
        if (canonical.isEmpty()) {
            m_expressions.erase(key);
        } else {
            m_expressions[key] = canonical.toStdString();
        }
    });
}

void FeaturePanel::start(core::FeatureData featureData, core::FeatureId editing)
{
    m_data = std::move(featureData);
    m_editing = editing;
    K137_INFO(App, "{} started{}", titleOf(*m_data).toStdString(), editing != 0 ? " as an edit" : "");
    m_firstAxisPoint.reset();
    const auto* appearance = std::get_if<core::AppearanceFeature>(&*m_data);
    m_appearanceFaces = appearance != nullptr && !appearance->faces.empty();
    m_operationChosen = editing != 0;
    buildForm();
    m_scene.setPickMode(m_pressPull ? PickMode::PressPull : pickModeOf(*m_data));
    updatePreview();
    emit activeChanged(true);
}

void FeaturePanel::accept()
{
    if (!commitFocusedValue(*window())) {
        return;
    }
    if (isActive() && !core::savesTheSame(*m_data, m_previewed)) {
        updatePreview();
    }
    if (!isActive() || !m_ok->isEnabled()) {
        return;
    }
    core::acceptPlaces(*m_data, m_baseModel.bodies);
    core::FeatureData accepted = *m_data;
    std::map<std::string, std::string> expressions = m_expressions;
    const core::FeatureId editing = m_editing;
    const QString title = titleOf(accepted);
    K137_INFO(App, "{} accepted{}", title.toStdString(), editing != 0 ? " as an edit" : "");

    const auto nameBody = [](core::FeatureData& d, core::Document& document) {
        std::visit(core::Overloaded{
                       [](core::SketchFeature&) {},
                       [&](core::ExtrudeFeature& f) {
                           if (f.bodyName.empty() && needsBodyName(f.operation)) {
                               f.bodyName = document.takeBodyName();
                           }
                       },
                       [&](core::RevolveFeature& f) {
                           if (f.bodyName.empty() && needsBodyName(f.operation)) {
                               f.bodyName = document.takeBodyName();
                           }
                       },
                       [](core::FilletFeature&) {},
                       [](core::ChamferFeature&) {},
                       [](core::ShellFeature&) {},
                       [](core::PatternFeature&) {},
                       [](core::ImportFeature&) {},
                       [](core::PlaneFeature&) {},
                       [](core::OffsetFaceFeature&) {},
                       [](core::HoleFeature&) {},
                       [&](core::MoveFeature& f) {
                           for (core::MovedBody& moved : f.bodies) {
                               if (!f.copy) {
                                   moved.copyName.clear();
                               } else if (moved.copyName.empty()) {
                                   moved.copyName = document.takeBodyName();
                               }
                           }
                       },
                       [](core::AxisFeature&) {},
                       [](core::PointFeature&) {},
                       [](core::AppearanceFeature&) {},
                   },
                   d);
    };

    bool done = false;
    if (editing != 0) {
        const core::Feature* edited = m_session.document().find(editing);
        if (edited == nullptr) {
            finish();
            emit message(tr("The feature being edited no longer exists"));
            return;
        }
        if (changesNothing()) {
            K137_INFO(App, "{} is unchanged, no edit made", edited->name);
            finish();
            return;
        }
        const QString name = QString::fromStdString(edited->name);
        done = m_session.edit(tr("Edit %1").arg(name), [&](core::Document& document) {
            nameBody(accepted, document);
            core::Feature* target = document.find(editing);
            target->data = std::move(accepted);
            target->expressions = std::move(expressions);
        });
    } else {
        done = m_session.edit(title, [&](core::Document& document) {
            nameBody(accepted, document);
            const core::FeatureId added = document.add(std::move(accepted));
            document.find(added)->expressions = std::move(expressions);
        });
    }
    if (!done) {
        K137_INFO(App, "{} refused, the panel stays open", title.toStdString());
        return;
    }
    if (isActive()) {
        finish();
    }
}

void FeaturePanel::cancel()
{
    if (isActive()) {
        K137_INFO(App, "{} canceled", titleOf(*m_data).toStdString());
        finish();
    }
}

void FeaturePanel::finish()
{
    m_data.reset();
    m_expressions.clear();
    m_editing = 0;
    m_pressPull = false;
    m_firstAxisPoint.reset();
    if (m_form != nullptr) {
        m_form->hide();
        m_form->deleteLater();
    }
    m_form = nullptr;
    m_itemsArea = nullptr;
    m_items = nullptr;
    m_itemsLayout = nullptr;
    m_axis = nullptr;
    m_operation = nullptr;
    m_distance = nullptr;
    m_secondDistance = nullptr;
    m_flip = nullptr;
    m_size = nullptr;
    m_offsets = {};
    m_filletSet = 0;
    m_pickingTarget = false;
    m_target = nullptr;
    m_previewTimer->stop();
    m_handle->hide();
    m_secondHandle->hide();
    m_thirdHandle->hide();
    showPicks({}, {});
    endPreview();
    m_scene.setPreviewBodies({});
    m_scene.setPickMode(PickMode::None);
    emit selectionSummary({});
    emit activeChanged(false);
}

core::Document FeaturePanel::settledDocument() const
{
    core::Document document = m_session.document();
    core::settle(document, m_session.model());
    return document;
}

bool FeaturePanel::changesNothing() const
{
    const core::Document saved = settledDocument();
    const core::Feature* edited = saved.find(m_editing);
    return edited != nullptr && m_expressions == edited->expressions && core::savesTheSame(*m_data, edited->data);
}

core::Document FeaturePanel::candidate() const
{
    core::Document document = m_base;
    if (m_editing != 0) {
        document.find(m_editing)->data = *m_data;
        document.setMarker(static_cast<std::size_t>(document.indexOf(m_editing)) + 1);
    } else {
        document.add(*m_data);
    }
    return document;
}

core::Operation* FeaturePanel::openOperation()
{
    if (m_operationChosen) {
        return nullptr;
    }
    if (auto* extrude = std::get_if<core::ExtrudeFeature>(&*m_data)) {
        return &extrude->operation;
    }
    auto* revolve = std::get_if<core::RevolveFeature>(&*m_data);
    return revolve != nullptr ? &revolve->operation : nullptr;
}

void FeaturePanel::updatePreview()
{
    if (!isActive()) {
        return;
    }
    m_previewTimer->stop();
    const auto start = std::chrono::steady_clock::now();
    core::Operation* open = openOperation();
    if (open != nullptr) {
        *open = core::Operation::Join;
    }
    const core::Document document = candidate();
    const std::size_t index = m_editing != 0 ? static_cast<std::size_t>(document.indexOf(m_editing)) : m_base.marker();
    const core::Feature& feature = document.features()[index];
    const core::Model model = core::extend(m_baseModel, feature);
    const double recomputeMs = elapsedMs(start);
    const bool ownBody = model.body({.feature = feature.id}) != nullptr;
    if (open != nullptr) {
        *open = ownBody || m_baseModel.bodies.empty() ? core::Operation::NewBody : core::Operation::Join;
        const QSignalBlocker blocker(m_operation);
        m_operation->setCurrentIndex(static_cast<int>(*open));
    }

    Resolved resolved = resolve();
    emit selectionSummary(summaryOf(resolved));
    updateHandles(resolved);
    refreshItems(resolved.items);
    showPreview(document, model);
    showPicks(resolved, highlightedBodies(model, feature.id));
    showMovedFaces(resolved, model);
    m_scene.setPreviewBodies(previewBodies(model));
    m_scene.show(document, model, m_session);

    const core::FeatureStatus& status = model.status.at(feature.id);
    QString error;
    if (resolved.complete && (open == nullptr || !ownBody)) {
        switch (status.health) {
        case core::FeatureHealth::Failed:
        case core::FeatureHealth::Warning:
            error = QString::fromStdString(status.message);
            break;
        case core::FeatureHealth::Ok:
        case core::FeatureHealth::Suppressed:
        case core::FeatureHealth::RolledBack:
            break;
        }
    }
    const QString hidden = hiddenChanges(model);
    m_hidden->setText(hidden);
    m_hidden->setVisible(!hidden.isEmpty());
    m_error->setText(error);
    m_selection->setText(selectionText());
    m_ok->setEnabled(resolved.complete && status.health != core::FeatureHealth::Failed);
    m_previewed = *m_data;
    const double previewMs = elapsedMs(start);
    K137_TRACE(App, "Previewed {} in {:.1f} ms, {:.1f} ms of it recompute", feature.name, previewMs, recomputeMs);
    emit previewed(previewMs, recomputeMs);
}

void FeaturePanel::setPickingTarget(bool picking)
{
    m_pickingTarget = picking;
    m_scene.setPickMode(picking ? PickMode::Planes : pickModeOf(*m_data));
}

core::FilletSet& FeaturePanel::activeSet(core::FilletFeature& fillet)
{
    if (fillet.sets.empty()) {
        fillet.sets.emplace_back();
    }
    m_filletSet = std::min(m_filletSet, fillet.sets.size() - 1);
    return fillet.sets[m_filletSet];
}

const core::FilletSet& FeaturePanel::activeSet(const core::FilletFeature& fillet) const
{
    static const core::FilletSet kEmpty;
    if (fillet.sets.empty()) {
        return kEmpty;
    }
    return fillet.sets[std::min(m_filletSet, fillet.sets.size() - 1)];
}

std::set<core::BodyKey> FeaturePanel::previewBodies(const core::Model& model) const
{
    std::set<core::BodyKey> keys;
    if (!std::holds_alternative<core::ExtrudeFeature>(*m_data) &&
        !std::holds_alternative<core::RevolveFeature>(*m_data)) {
        return keys;
    }
    for (const core::Body& body : model.bodies) {
        const core::Body* before = m_baseModel.body(body.key());
        if (before == nullptr || !before->shape.IsSame(body.shape)) {
            keys.insert(body.key());
        }
    }
    return keys;
}

QString FeaturePanel::hiddenChanges(const core::Model& model) const
{
    if (!std::holds_alternative<core::ExtrudeFeature>(*m_data) &&
        !std::holds_alternative<core::RevolveFeature>(*m_data) && !std::holds_alternative<core::HoleFeature>(*m_data)) {
        return {};
    }
    QStringList names;
    for (const core::Body& body : m_baseModel.bodies) {
        const core::Body* after = model.body(body.key());
        if (!m_session.isBodyVisible(body.key()) && (after == nullptr || !after->shape.IsSame(body.shape))) {
            names.push_back(body.name.empty() ? tr("Body") : QString::fromStdString(body.name));
        }
    }
    if (names.isEmpty()) {
        return {};
    }
    if (names.size() == 1) {
        return tr("Also changes %1, which is hidden").arg(names[0]);
    }
    if (names.size() == 2) {
        return tr("Also changes %1 and %2, which are hidden").arg(names[0], names[1]);
    }
    return tr("Also changes %1 hidden bodies").arg(names.size());
}

std::vector<const core::Body*> FeaturePanel::highlightedBodies(const core::Model& model,
                                                               core::FeatureId featureId) const
{
    std::vector<const core::Body*> bodies;
    if (const auto* pattern = std::get_if<core::PatternFeature>(&*m_data)) {
        if (const core::Body* body = m_baseModel.body(pattern->body)) {
            bodies.push_back(body);
        }
    } else if (const auto* move = std::get_if<core::MoveFeature>(&*m_data)) {
        if (move->copy) {
            for (const core::Body& body : model.bodies) {
                if (body.id == featureId) {
                    bodies.push_back(&body);
                }
            }
        } else {
            for (const core::MovedBody& moved : move->bodies) {
                if (const core::Body* body = model.body(moved.key)) {
                    bodies.push_back(body);
                }
            }
        }
    }
    return bodies;
}

} // namespace kalve137::app
