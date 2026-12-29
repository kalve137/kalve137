// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/view/camera_commands.h"

#include "app/view/viewport_navigation.h"
#include "camera/views.h"
#include "render/rhi/viewport.h"
#include "viewer/occt_view_widget.h"

#include <QEasingCurve>
#include <QVariantAnimation>

#include <gp_Ax3.hxx>

#include <cmath>
#include <utility>

namespace kalve137::app {

namespace {

constexpr double kMillisecondsPerSecond = 1000.0;

camera::Vec3 toVec(const gp_Dir& direction)
{
    return {direction.X(), direction.Y(), direction.Z()};
}

} // namespace

CameraCommands::CameraCommands(viewer::OcctViewWidget* view, render::Viewport* viewport,
                               std::function<bool()> sceneIsEmpty, QObject* parent)
    : QObject(parent), m_view(view), m_viewport(viewport), m_sceneIsEmpty(std::move(sceneIsEmpty))
{
    if (m_viewport == nullptr) {
        return;
    }
    camera::homeView(m_camera);
    m_animation = new QVariantAnimation(this);
    m_animation->setStartValue(0.0);
    m_animation->setEndValue(1.0);
    m_animation->setEasingCurve(QEasingCurve::Linear);
    connect(m_animation, &QVariantAnimation::valueChanged, this,
            [this](const QVariant& value) { show(m_transition.at(value.toDouble() * m_transition.seconds())); });
    m_navigation = new ViewportNavigation(*m_viewport, *this);
    connect(m_navigation, &ViewportNavigation::menuRequested, this, &CameraCommands::menuRequested);
    connect(m_animation, &QVariantAnimation::stateChanged, m_viewport, [this](QAbstractAnimation::State state) {
        m_viewport->setViewCubeHoverPaused(state == QAbstractAnimation::Running);
    });
    connect(m_viewport, &render::Viewport::viewCubePressed, this, &CameraCommands::centerOnSurface);
    connect(m_viewport, &render::Viewport::viewCubeClicked, this, &CameraCommands::faceCube);
    connect(m_navigation, &ViewportNavigation::tapped, this, &CameraCommands::tapped);
    connect(m_viewport, &render::Viewport::resized, this, &CameraCommands::syncViewport);
}

void CameraCommands::home(Move move, const Bnd_Box& bounds)
{
    if (m_viewport == nullptr) {
        const auto homeAndFit = [this, bounds] {
            m_view->homeView();
            if (bounds.IsVoid()) {
                fitOldView();
            } else {
                m_view->fitBox(bounds);
            }
        };
        if (move == Move::Animate) {
            m_view->animateCamera(homeAndFit);
        } else {
            homeAndFit();
        }
        return;
    }
    change(move, [this](camera::Camera& camera) {
        camera::homeView(camera);
        fitTo(camera);
    });
}

void CameraCommands::standardView(camera::StandardView view)
{
    if (m_viewport == nullptr) {
        m_view->animateCamera([this, view] {
            m_view->standardView(view);
            fitOldView();
        });
        return;
    }
    change(Move::Animate, [this, view](camera::Camera& camera) {
        camera::standardView(camera, view);
        fitTo(camera);
    });
}

void CameraCommands::fit(Move move)
{
    if (m_viewport == nullptr) {
        if (move == Move::Animate) {
            m_view->animateCamera([this] { fitOldView(); });
        } else {
            fitOldView();
        }
        return;
    }
    change(move, [this](camera::Camera& camera) { fitTo(camera); });
}

void CameraCommands::lookAt(const gp_Ax3& plane)
{
    if (m_viewport == nullptr) {
        m_view->animateCamera([this, &plane] {
            m_view->lookAt(plane);
            fitOldView();
        });
        return;
    }
    change(Move::Animate, [this, &plane](camera::Camera& camera) {
        camera::lookAt(camera, toVec(plane.Direction()), toVec(plane.YDirection()));
        fitTo(camera);
    });
}

void CameraCommands::saveView()
{
    if (m_viewport == nullptr) {
        m_view->saveView();
        return;
    }
    if (isReady()) {
        m_savedView = target();
    }
}

bool CameraCommands::hasSavedView() const
{
    return m_viewport == nullptr ? m_view->hasSavedView() : m_savedView.has_value();
}

void CameraCommands::restoreSavedView()
{
    if (m_viewport == nullptr) {
        m_view->restoreSavedView();
        return;
    }
    const std::optional<camera::Camera> saved = std::exchange(m_savedView, std::nullopt);
    if (!saved || !isReady() || !saved->isUsable()) {
        return;
    }
    flyTo(*saved);
}

void CameraCommands::dropSavedView()
{
    if (m_viewport == nullptr) {
        m_view->dropSavedView();
        return;
    }
    m_savedView.reset();
}

void CameraCommands::setPerspective(bool perspective)
{
    const bool changed = isPerspective() != perspective;
    if (m_viewport == nullptr) {
        m_view->setPerspective(perspective);
        if (changed && m_view->isReady()) {
            fitOldView();
        }
        return;
    }
    change(Move::Jump, [perspective](camera::Camera& camera) {
        camera.setProjectionType(perspective ? camera::Projection::Perspective : camera::Projection::Orthographic);
    });
    if (changed && isReady()) {
        fit(Move::Jump);
    }
}

bool CameraCommands::isPerspective() const
{
    return m_viewport == nullptr ? m_view->isPerspective() : !m_camera.isOrthographic();
}

void CameraCommands::setNavigation(const camera::Navigation& navigation)
{
    const bool levels = navigation.constrainedOrbit && !m_navigationSettings.constrainedOrbit;
    m_navigationSettings = navigation;
    m_animateTransitions = navigation.animateTransitions;
    if (m_viewport == nullptr) {
        m_view->setNavigation(navigation);
    } else {
        m_navigation->setNavigation(navigation);
    }
    if (levels) {
        level();
    }
}

void CameraCommands::level()
{
    if (m_viewport == nullptr) {
        if (m_view->isReady()) {
            m_view->animateCamera([this] { m_view->levelView(); });
        }
        return;
    }
    if (!isReady()) {
        return;
    }
    camera::Camera leveled = target();
    if (!camera::level(leveled, leveled.center())) {
        return;
    }
    flyTo(leveled);
}

QRectF CameraCommands::viewCubeRect() const
{
    return m_viewport == nullptr ? m_view->viewCubeRect() : m_viewport->viewCubeRect();
}

bool CameraCommands::facesStandardView() const
{
    return m_viewport == nullptr ? m_view->facesStandardView() : isReady() && camera::facesStandardView(target());
}

void CameraCommands::turnView(camera::ViewTurn way)
{
    if (m_viewport == nullptr) {
        m_view->turnView(way);
        return;
    }
    if (!facesStandardView()) {
        return;
    }
    camera::Camera end = target();
    camera::turn(end, way);
    flyTo(end);
}

void CameraCommands::centerOnSurface()
{
    const std::optional<camera::Viewport> size = viewport();
    if (!isReady() || !size || isAnimating() ||
        camera::showsAll(m_camera, m_viewport->fitBounds(kEmptySceneHalfSize))) {
        return;
    }
    const SnapshotNavigationScene scene(*m_viewport);
    const std::optional<camera::Vec3> surface = scene.pick(m_camera, *size, {size->width / 2, size->height / 2}, false);
    camera::centerAtDepthOf(m_camera, surface ? *surface : scene.gravityPoint(m_camera, *size));
}

void CameraCommands::faceCube(const camera::Vec3& back)
{
    if (!isReady()) {
        return;
    }
    centerOnSurface();
    const std::optional<camera::Box> bounds = m_viewport->fitBounds(kEmptySceneHalfSize);
    camera::Camera end = target();
    const bool overview = camera::showsAll(end, bounds);
    camera::faceDirection(end, back);
    if (overview || !camera::showsAny(end, bounds)) {
        fitTo(end);
    }
    flyTo(end);
}

const camera::Camera& CameraCommands::target() const
{
    return isAnimating() ? m_transition.end() : m_camera;
}

void CameraCommands::flyTo(const camera::Camera& end)
{
    change(Move::Animate, [end](camera::Camera& camera) {
        const double aspect = camera.aspect();
        camera = end;
        camera.setAspect(aspect);
    });
}

bool CameraCommands::isAnimating() const
{
    if (m_viewport == nullptr) {
        return m_view->isAnimating();
    }
    return m_animation->state() == QAbstractAnimation::Running;
}

std::optional<camera::Viewport> CameraCommands::viewport() const
{
    if (m_viewport == nullptr) {
        return m_view->viewport();
    }
    const camera::Viewport viewport = m_viewport->viewport();
    return viewport.isValid() ? std::optional(viewport) : std::nullopt;
}

void CameraCommands::syncViewport()
{
    if (m_viewport != nullptr) {
        show(m_camera);
    }
}

void CameraCommands::navigate(const std::function<bool(camera::Camera&, const camera::Viewport&)>& step)
{
    const std::optional<camera::Viewport> size = viewport();
    if (m_viewport == nullptr || !size) {
        return;
    }
    camera::Camera next = m_camera;
    if (!step(next, *size)) {
        return;
    }
    m_animation->stop();
    show(next);
}

void CameraCommands::change(Move move, const std::function<void(camera::Camera&)>& edit)
{
    const camera::Camera start = m_camera;
    m_animation->stop();
    camera::Camera end = start;
    if (const std::optional<camera::Viewport> size = viewport()) {
        end.setAspect(size->aspect());
    }
    edit(end);
    if (!end.isUsable()) {
        return;
    }
    if (move == Move::Jump || !isReady() || !m_animateTransitions) {
        show(end);
        return;
    }
    m_transition = camera::Transition(start, end);
    m_animation->setDuration(static_cast<int>(std::lround(m_transition.seconds() * kMillisecondsPerSecond)));
    m_animation->start();
}

void CameraCommands::fitTo(camera::Camera& camera)
{
    const std::optional<camera::Box> bounds = m_viewport->fitBounds(kEmptySceneHalfSize);
    if (!bounds) {
        camera::fitAround(camera, kEmptySceneHalfSize);
    } else {
        camera::fit(camera, bounds);
    }
}

void CameraCommands::fitOldView()
{
    if (m_sceneIsEmpty()) {
        m_view->fitAround(kEmptySceneHalfSize);
    } else {
        m_view->fitAll();
    }
}

void CameraCommands::show(camera::Camera camera)
{
    const camera::Viewport size = m_viewport->viewport();
    if (size.isValid()) {
        camera.setAspect(size.aspect());
    }
    camera.fitDepth(sceneBounds());
    m_camera = camera;
    m_viewport->setCamera(m_camera);
}

const std::optional<camera::Box>& CameraCommands::sceneBounds() const
{
    return m_viewport->sceneBounds();
}

bool CameraCommands::isReady() const
{
    return m_viewport == nullptr ? m_view->isReady() : m_viewport->isReady();
}

} // namespace kalve137::app
