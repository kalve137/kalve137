// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui_test.h"
#include "viewport_ui_support.h"

#include "app/shell/main_window.h"
#include "app/shell/startup_options.h"
#include "app/view/camera_commands.h"
#include "camera/navigator.h"
#include "camera/views.h"
#include "viewer/occt_view_widget.h"

#include <QApplication>
#include <QEventPoint>
#include <QMouseEvent>
#include <QWheelEvent>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kalve137::uitest {
namespace {

using CameraTest = UiTest;

constexpr double kPositionTolerance = 1e-6;
constexpr double kDirectionTolerance = 1e-9;
constexpr int kWheelStep = 120;
constexpr double kPi = std::numbers::pi;
constexpr double kRollDegrees = 30.0;
constexpr double kLevelDegrees = 0.1;
constexpr double kHandoverLooser = 1000.0;

class OldViewScene : public camera::NavigationScene {
public:
    explicit OldViewScene(viewer::OcctViewWidget& view) : m_view(&view) {}

    std::optional<camera::Vec3> pick(const camera::Camera&, const camera::Viewport&, const camera::Pixel& pixel,
                                     bool onRay) const override
    {
        const std::optional<gp_Pnt> point = m_view->pickPoint(pixel, onRay);
        return point ? std::optional<camera::Vec3>(camera::Vec3{point->X(), point->Y(), point->Z()}) : std::nullopt;
    }

    camera::Vec3 gravityPoint(const camera::Camera&, const camera::Viewport&) const override
    {
        const gp_Pnt point = m_view->gravityPoint();
        return {point.X(), point.Y(), point.Z()};
    }

private:
    viewer::OcctViewWidget* m_view;
};

struct Step {
    enum class Kind { Press, Move, Release, Wheel };
    Kind kind = Kind::Move;
    QPointF offset;
    Qt::MouseButton button = Qt::NoButton;
    Qt::MouseButtons buttons;
    Qt::KeyboardModifiers modifiers;
    int notches = 0;
};

unsigned toButtons(Qt::MouseButtons buttons)
{
    unsigned result = camera::NoButton;
    result |= buttons.testFlag(Qt::LeftButton) ? camera::LeftButton : 0U;
    result |= buttons.testFlag(Qt::RightButton) ? camera::RightButton : 0U;
    result |= buttons.testFlag(Qt::MiddleButton) ? camera::MiddleButton : 0U;
    return result;
}

unsigned toModifiers(Qt::KeyboardModifiers modifiers)
{
    unsigned result = camera::NoModifier;
    result |= modifiers.testFlag(Qt::ShiftModifier) ? camera::Shift : 0U;
    result |= modifiers.testFlag(Qt::ControlModifier) ? camera::Ctrl : 0U;
    result |= modifiers.testFlag(Qt::AltModifier) ? camera::Alt : 0U;
    return result;
}

std::vector<Step> drag(Qt::MouseButton button, Qt::KeyboardModifiers modifiers, QPointF from = {})
{
    std::vector<Step> steps;
    steps.push_back({Step::Kind::Press, from, button, button, modifiers});
    for (const QPointF to : {QPointF(30, 5), QPointF(70, -20), QPointF(110, -45), QPointF(90, -80)}) {
        steps.push_back({Step::Kind::Move, from + to, Qt::NoButton, button, modifiers});
    }
    steps.push_back({Step::Kind::Release, from + QPointF(90, -80), button, Qt::NoButton, modifiers});
    return steps;
}

std::vector<Step> wheel()
{
    return {{Step::Kind::Wheel, QPointF(120, -60), Qt::NoButton, {}, {}, 1},
            {Step::Kind::Wheel, QPointF(120, -60), Qt::NoButton, {}, {}, 2},
            {Step::Kind::Wheel, QPointF(-150, 40), Qt::NoButton, {}, {}, -1}};
}

void send(viewer::OcctViewWidget& view, const Step& step, QPointF pos)
{
    if (step.kind == Step::Kind::Wheel) {
        QWheelEvent event(pos, view.mapToGlobal(pos), QPoint(), QPoint(0, kWheelStep * step.notches), Qt::NoButton,
                          step.modifiers, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&view, &event);
        return;
    }
    const QEvent::Type type = step.kind == Step::Kind::Press     ? QEvent::MouseButtonPress
                              : step.kind == Step::Kind::Release ? QEvent::MouseButtonRelease
                                                                 : QEvent::MouseMove;
    QMouseEvent event(type, pos, view.mapToGlobal(pos), step.button, step.buttons, step.modifiers);
    QApplication::sendEvent(&view, &event);
}

void feed(camera::Navigator& navigator, const Step& step, const camera::Pixel& pixel)
{
    switch (step.kind) {
    case Step::Kind::Press:
    case Step::Kind::Release:
        navigator.buttons(pixel, toButtons(step.buttons), toModifiers(step.modifiers));
        return;
    case Step::Kind::Move:
        navigator.move(pixel, toButtons(step.buttons), toModifiers(step.modifiers));
        return;
    case Step::Kind::Wheel:
        navigator.wheel(pixel, step.notches);
        return;
    }
}

void expectClose(const camera::Camera& ours, const camera::Camera& theirs, const std::string& where,
                 double looser = 1.0)
{
    const double size = std::max({1.0, camera::length(theirs.eye()), theirs.distance()});
    const auto within = [&](const camera::Vec3& a, const camera::Vec3& b, double tolerance, const char* what) {
        EXPECT_LT(camera::distance(a, b), tolerance * looser) << where << " " << what;
    };
    within(ours.eye(), theirs.eye(), kPositionTolerance * size, "eye");
    within(ours.center(), theirs.center(), kPositionTolerance * size, "center");
    within(ours.direction(), theirs.direction(), kDirectionTolerance * 1000.0, "direction");
    within(ours.up(), theirs.up(), kDirectionTolerance * 1000.0, "up");
    EXPECT_NEAR(ours.scale(), theirs.scale(), kPositionTolerance * std::max(1.0, theirs.scale())) << where << " scale";
    EXPECT_EQ(ours.isOrthographic(), theirs.isOrthographic()) << where;
}

camera::Camera rolled(camera::Camera camera, double degrees)
{
    camera.transform(camera::Motion::rotationAbout(camera.center(), camera.direction(), degrees * kPi / 180.0));
    return camera;
}

double rollDegrees(const camera::Camera& camera)
{
    const camera::Vec3 z{0.0, 0.0, 1.0};
    const camera::Vec3 level = camera::normalized(z - camera.direction() * camera::dot(z, camera.direction()));
    return camera::angle(camera.up(), level) * 180.0 / kPi;
}

void expectSameMoves(UiDriver& ui, const camera::Navigation& navigation, bool perspective,
                     const std::vector<Step>& steps, const std::string& name, double roll = 0.0,
                     const std::function<void(const camera::Camera&, const std::string&)>& check = {})
{
    viewer::OcctViewWidget& view = ui.view();
    view.setNavigation(navigation);
    view.setPerspective(perspective);
    view.homeView();
    view.fitAll();
    ui.settle();

    const std::optional<camera::Viewport> viewport = view.viewport();
    ASSERT_TRUE(viewport) << name;
    if (roll != 0.0) {
        view.setSyncedCamera(rolled(view.currentCamera(), roll), *viewport);
        ui.frame();
    }
    camera::Camera ours = view.currentCamera();
    camera::Navigator navigator;
    navigator.setNavigation(navigation);
    const OldViewScene scene(view);
    const QPointF middle = ui.centerOf(&view);

    const camera::Camera start = ours;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const Step& step = steps[i];
        const QPointF pos = middle + step.offset;
        feed(navigator, step, camera::toPixel({pos.x(), pos.y()}, *viewport));
        navigator.flush(ours, *viewport, scene);
        send(view, step, pos);
        ui.frame();
        expectClose(ours, view.currentCamera(), name + " step " + std::to_string(i));
        if (check && step.kind == Step::Kind::Move) {
            check(ours, name + " step " + std::to_string(i));
            check(view.currentCamera(), name + " old view step " + std::to_string(i));
        }
    }
    const camera::Camera end = view.currentCamera();
    const double moved = camera::distance(end.eye(), start.eye()) / start.scale() +
                         camera::distance(end.direction(), start.direction()) +
                         std::abs(end.scale() / start.scale() - 1.0);
    EXPECT_GT(moved, 0.01) << name << " never moved the old view";
}

struct Contact {
    int id = 0;
    QEventPoint::State state = QEventPoint::Updated;
    QPointF offset;
};

using TouchFrame = std::vector<Contact>;

std::vector<TouchFrame> oneFingerDrag()
{
    std::vector<TouchFrame> frames{{{0, QEventPoint::Pressed, {}}}};
    for (const QPointF to : {QPointF(2, 1), QPointF(30, 5), QPointF(70, -20), QPointF(110, -45)}) {
        frames.push_back({{0, QEventPoint::Updated, to}});
    }
    frames.push_back({{0, QEventPoint::Released, QPointF(110, -45)}});
    return frames;
}

std::vector<TouchFrame> twoFingers(QPointF left, QPointF right, const std::vector<std::pair<QPointF, QPointF>>& moves)
{
    std::vector<TouchFrame> frames{{{0, QEventPoint::Pressed, left}},
                                   {{0, QEventPoint::Stationary, left}, {1, QEventPoint::Pressed, right}}};
    for (const auto& [first, second] : moves) {
        frames.push_back({{0, QEventPoint::Updated, first}, {1, QEventPoint::Updated, second}});
    }
    const auto& [first, second] = moves.back();
    frames.push_back({{0, QEventPoint::Stationary, first}, {1, QEventPoint::Released, second}});
    frames.push_back({{0, QEventPoint::Released, first}});
    return frames;
}

std::vector<TouchFrame> twoFingerPan()
{
    return twoFingers(QPointF(-60, 0), QPointF(60, 0),
                      {{QPointF(-40, 10), QPointF(80, 10)},
                       {QPointF(-20, 25), QPointF(100, 25)},
                       {QPointF(10, 30), QPointF(130, 30)}});
}

std::vector<TouchFrame> pinch()
{
    return twoFingers(
        QPointF(-40, 0), QPointF(40, 0),
        {{QPointF(-60, 0), QPointF(60, 0)}, {QPointF(-100, 0), QPointF(100, 0)}, {QPointF(-50, 0), QPointF(50, 0)}});
}

std::vector<TouchFrame> rotateThenPanThenRotate()
{
    return {{{0, QEventPoint::Pressed, {}}},
            {{0, QEventPoint::Updated, QPointF(40, 10)}},
            {{0, QEventPoint::Stationary, QPointF(40, 10)}, {1, QEventPoint::Pressed, QPointF(140, 10)}},
            {{0, QEventPoint::Updated, QPointF(60, 30)}, {1, QEventPoint::Updated, QPointF(160, 30)}},
            {{0, QEventPoint::Updated, QPointF(80, 40)}, {1, QEventPoint::Updated, QPointF(180, 40)}},
            {{0, QEventPoint::Stationary, QPointF(80, 40)}, {1, QEventPoint::Released, QPointF(180, 40)}},
            {{0, QEventPoint::Updated, QPointF(30, 70)}},
            {{0, QEventPoint::Updated, QPointF(-20, 90)}},
            {{0, QEventPoint::Released, QPointF(-20, 90)}}};
}

void sendTouch(TouchSequence& sequence, const TouchFrame& frame, QPointF middle)
{
    for (const Contact& contact : frame) {
        const QPointF at = middle + contact.offset;
        switch (contact.state) {
        case QEventPoint::Pressed:
            sequence.press(contact.id, at);
            break;
        case QEventPoint::Updated:
            sequence.move(contact.id, at);
            break;
        case QEventPoint::Released:
            sequence.release(contact.id, at);
            break;
        case QEventPoint::Stationary:
        case QEventPoint::Unknown:
            break;
        }
    }
    sequence.commit();
}

void feedTouch(camera::Navigator& navigator, const TouchFrame& frame, QPointF middle, const camera::Viewport& viewport)
{
    for (const Contact& contact : frame) {
        const QPointF at = middle + contact.offset;
        const camera::ScreenPoint point{at.x() * viewport.pixelRatio, at.y() * viewport.pixelRatio};
        const auto id = static_cast<std::uint64_t>(contact.id);
        switch (contact.state) {
        case QEventPoint::Pressed:
            navigator.touchDown(id, point);
            break;
        case QEventPoint::Updated:
            navigator.touchMove(id, point);
            break;
        case QEventPoint::Released:
            navigator.touchUp(id);
            break;
        case QEventPoint::Stationary:
        case QEventPoint::Unknown:
            break;
        }
    }
}

void expectSameTouches(UiDriver& ui, const camera::Navigation& navigation, bool perspective,
                       const std::vector<TouchFrame>& frames, const std::string& name, double looser = 1.0)
{
    viewer::OcctViewWidget& view = ui.view();
    view.setNavigation(navigation);
    view.setPerspective(perspective);
    view.homeView();
    view.fitAll();
    ui.settle();

    const std::optional<camera::Viewport> viewport = view.viewport();
    ASSERT_TRUE(viewport) << name;
    camera::Camera ours = view.currentCamera();
    camera::Navigator navigator;
    navigator.setNavigation(navigation);
    const OldViewScene scene(view);
    const QPointF middle = ui.centerOf(&view);

    const camera::Camera start = ours;
    TouchSequence sequence = ui.touch();
    for (std::size_t i = 0; i < frames.size(); ++i) {
        feedTouch(navigator, frames[i], middle, *viewport);
        navigator.flush(ours, *viewport, scene);
        sendTouch(sequence, frames[i], middle);
        ui.frame();
        expectClose(ours, view.currentCamera(), name + " frame " + std::to_string(i), looser);
    }
    const camera::Camera end = view.currentCamera();
    const double moved = camera::distance(end.eye(), start.eye()) / start.scale() +
                         camera::distance(end.direction(), start.direction()) +
                         std::abs(end.scale() / start.scale() - 1.0);
    EXPECT_GT(moved, 0.01) << name << " never moved the old view";
}

camera::Navigation preset(camera::NavigationPreset value)
{
    camera::Navigation navigation;
    navigation.preset = value;
    return navigation;
}

camera::Navigation freeOrbit()
{
    camera::Navigation navigation = preset(camera::NavigationPreset::MiddleOrbitsCtrlPans);
    navigation.constrainedOrbit = false;
    navigation.orbitAroundCursor = false;
    return navigation;
}

void openSampleInOldView(std::unique_ptr<UiDriver>& ui)
{
    ui.reset();
    ui = std::make_unique<UiDriver>(app::StartupOptions{.view = app::ViewKind::Old, .graphicsApi = std::nullopt});
    ui->trigger("Open Sample");
    ui->settle();
}

TEST_F(CameraTest, NavigatorMovesLikeTheOldViewForEachGesture)
{
    openSampleInOldView(ui);
    for (const bool perspective : {false, true}) {
        const std::string projection = perspective ? " perspective" : " orthographic";
        const camera::Navigation plain = freeOrbit();
        expectSameMoves(*ui, plain, perspective, drag(Qt::MiddleButton, Qt::NoModifier), "orbit" + projection);
        expectSameMoves(*ui, plain, perspective, drag(Qt::MiddleButton, Qt::ControlModifier), "pan" + projection);
        expectSameMoves(*ui, plain, perspective, drag(Qt::MiddleButton, Qt::ShiftModifier), "drag zoom" + projection);
        expectSameMoves(*ui, plain, perspective, wheel(), "wheel zoom to cursor" + projection);

        camera::Navigation reverse = freeOrbit();
        reverse.reverseZoom = true;
        expectSameMoves(*ui, reverse, perspective, wheel(), "reverse zoom" + projection);

        camera::Navigation centered = freeOrbit();
        centered.zoomToCursor = false;
        expectSameMoves(*ui, centered, perspective, wheel(), "wheel zoom at the middle" + projection);

        camera::Navigation constrained = freeOrbit();
        constrained.constrainedOrbit = true;
        expectSameMoves(*ui, constrained, perspective, drag(Qt::MiddleButton, Qt::NoModifier),
                        "constrained orbit" + projection);

        camera::Navigation aroundCursor = freeOrbit();
        aroundCursor.orbitAroundCursor = true;
        expectSameMoves(*ui, aroundCursor, perspective, drag(Qt::MiddleButton, Qt::NoModifier),
                        "orbit around the cursor" + projection);

        expectSameMoves(*ui, preset(camera::NavigationPreset::MiddleOrbitsCtrlPans), perspective,
                        drag(Qt::MiddleButton, Qt::NoModifier), "default orbit" + projection);
    }
}

TEST_F(CameraTest, ConstrainedOrbitLevelsARolledViewLikeTheOldView)
{
    openSampleInOldView(ui);
    const auto level = [](const camera::Camera& camera, const std::string& where) {
        EXPECT_LT(rollDegrees(camera), kLevelDegrees) << where;
    };
    for (const bool perspective : {false, true}) {
        const std::string projection = perspective ? " perspective" : " orthographic";
        camera::Navigation constrained = freeOrbit();
        constrained.constrainedOrbit = true;
        expectSameMoves(*ui, constrained, perspective, drag(Qt::MiddleButton, Qt::NoModifier),
                        "rolled constrained orbit" + projection, kRollDegrees, level);
        expectSameMoves(*ui, preset(camera::NavigationPreset::MiddleOrbitsCtrlPans), perspective,
                        drag(Qt::MiddleButton, Qt::NoModifier), "rolled default orbit" + projection, kRollDegrees,
                        level);
    }
}

TEST_F(CameraTest, TurningConstrainedOrbitOnLevelsTheView)
{
    ui->trigger("Open Sample");
    ui->settle();
    app::CameraCommands& commands = *ui->window().cameraCommands();
    const camera::Navigation saved = commands.navigation();
    const auto current = [&] { return ui->viewport() != nullptr ? commands.camera() : ui->view().currentCamera(); };
    commands.setNavigation(freeOrbit());
    ui->moveCamera([](camera::Camera& camera) { camera = rolled(camera, kRollDegrees); });
    ui->settle();
    ASSERT_GT(rollDegrees(current()), kRollDegrees - 1.0);
    const camera::Vec3 center = current().center();

    camera::Navigation constrained = freeOrbit();
    constrained.constrainedOrbit = true;
    commands.setNavigation(constrained);
    waitForCamera(commands);
    ui->settle();
    EXPECT_LT(rollDegrees(current()), kLevelDegrees);
    EXPECT_LT(camera::distance(current().center(), center), kPositionTolerance * camera::length(center) + 1e-9)
        << "leveling turns about the view center";
    commands.setNavigation(saved);
}

TEST_F(CameraTest, NavigatorFollowsEachPresetLikeTheOldView)
{
    openSampleInOldView(ui);
    struct Binding {
        camera::NavigationPreset preset;
        Qt::MouseButton button;
        Qt::KeyboardModifiers orbit;
        Qt::KeyboardModifiers pan;
        Qt::KeyboardModifiers zoom;
    };
    const std::vector<Binding> bindings{
        {camera::NavigationPreset::MiddleOrbitsCtrlPans, Qt::MiddleButton, Qt::NoModifier, Qt::ControlModifier,
         Qt::ShiftModifier},
        {camera::NavigationPreset::MiddlePansShiftOrbits, Qt::MiddleButton, Qt::ShiftModifier, Qt::NoModifier,
         Qt::ControlModifier},
        {camera::NavigationPreset::MiddleOrbitsShiftPans, Qt::MiddleButton, Qt::NoModifier, Qt::ShiftModifier,
         Qt::ControlModifier},
        {camera::NavigationPreset::RightOrbitsCtrlPans, Qt::RightButton, Qt::NoModifier, Qt::ControlModifier,
         Qt::ShiftModifier},
    };
    for (const Binding& binding : bindings) {
        const camera::Navigation navigation = preset(binding.preset);
        const std::string name = "preset " + std::to_string(static_cast<int>(binding.preset));
        std::vector<Step> steps = drag(binding.button, binding.orbit);
        for (const Step& step : drag(binding.button, binding.pan, QPointF(-60, 30))) {
            steps.push_back(step);
        }
        for (const Step& step : drag(binding.button, binding.zoom, QPointF(40, 40))) {
            steps.push_back(step);
        }
        expectSameMoves(*ui, navigation, true, steps, name);
    }
}

TEST_F(CameraTest, AModifierChangeMidDragSwitchesGestureLikeTheOldView)
{
    openSampleInOldView(ui);
    std::vector<Step> steps = drag(Qt::MiddleButton, Qt::NoModifier);
    steps.insert(steps.end() - 1,
                 {{Step::Kind::Move, QPointF(60, -90), Qt::NoButton, Qt::MiddleButton, Qt::ControlModifier},
                  {Step::Kind::Move, QPointF(20, -60), Qt::NoButton, Qt::MiddleButton, Qt::ControlModifier}});
    for (const bool perspective : {false, true}) {
        expectSameMoves(*ui, preset(camera::NavigationPreset::MiddleOrbitsCtrlPans), perspective, steps,
                        perspective ? "perspective" : "orthographic");
    }
}

TEST_F(CameraTest, NavigatorTouchesLikeTheOldView)
{
    openSampleInOldView(ui);
    for (const bool perspective : {false, true}) {
        const std::string projection = perspective ? " perspective" : " orthographic";
        const camera::Navigation plain = freeOrbit();
        expectSameTouches(*ui, plain, perspective, oneFingerDrag(), "one finger" + projection);
        expectSameTouches(*ui, plain, perspective, twoFingerPan(), "two fingers" + projection);
        expectSameTouches(*ui, plain, perspective, pinch(), "pinch" + projection);
        expectSameTouches(*ui, plain, perspective, rotateThenPanThenRotate(), "handover" + projection, kHandoverLooser);

        camera::Navigation constrained = freeOrbit();
        constrained.constrainedOrbit = true;
        expectSameTouches(*ui, constrained, perspective, oneFingerDrag(), "constrained" + projection);

        camera::Navigation aroundCursor = freeOrbit();
        aroundCursor.orbitAroundCursor = true;
        expectSameTouches(*ui, aroundCursor, perspective, oneFingerDrag(), "around the finger" + projection);

        expectSameTouches(*ui, camera::Navigation{}, perspective, oneFingerDrag(), "default" + projection);
    }
}

TEST_F(CameraTest, ViewTargetsLandWhereTheOldViewLands)
{
    openSampleInOldView(ui);
    viewer::OcctViewWidget& view = ui->view();
    view.setNavigation(camera::Navigation{});
    for (const bool perspective : {false, true}) {
        view.setPerspective(perspective);
        view.homeView();
        ui->settle();
        for (const camera::StandardView standard :
             {camera::StandardView::Front, camera::StandardView::Back, camera::StandardView::Left,
              camera::StandardView::Right, camera::StandardView::Top, camera::StandardView::Bottom}) {
            camera::Camera ours = view.currentCamera();
            camera::standardView(ours, standard);
            view.standardView(standard);
            expectClose(ours, view.currentCamera(), "standard view " + std::to_string(static_cast<int>(standard)));
            ASSERT_TRUE(camera::fit(ours, view.sceneBounds()));
            view.fitAll();
            expectClose(ours, view.currentCamera(), "fit " + std::to_string(static_cast<int>(standard)));
        }
        camera::Camera ours = view.currentCamera();
        camera::homeView(ours);
        view.homeView();
        expectClose(ours, view.currentCamera(), "home");
    }
}

} // namespace
} // namespace kalve137::uitest
