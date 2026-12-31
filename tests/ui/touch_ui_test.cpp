// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "viewport_ui_support.h"

#include "app/shell/main_window.h"
#include "app/view/camera_commands.h"
#include "camera/camera.h"
#include "render/rhi/viewport.h"
#include "viewer/occt_view_widget.h"

#include <QAbstractButton>
#include <QApplication>
#include <QMouseEvent>
#include <QSignalSpy>

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

namespace kalve137::uitest {
namespace {

using TouchTest = UiTest;

constexpr double kSame = 1e-9;

camera::Camera cameraOf(UiDriver& ui)
{
    ui.frame();
    return ui.viewport() != nullptr ? ui.window().cameraCommands()->camera() : ui.view().currentCamera();
}

void openAtHome(UiDriver& ui)
{
    ui.trigger("Open Sample");
    ui.settle();
    ui.trigger("Home");
    ui.settle();
    if (ui.viewport() != nullptr) {
        waitForCamera(*ui.window().cameraCommands());
    }
}

void drag(UiDriver& ui, QPointF from, const std::vector<QPointF>& path)
{
    TouchSequence sequence = ui.touch();
    sequence.press(0, from).commit();
    ui.frame();
    for (const QPointF to : path) {
        sequence.move(0, to).commit();
        ui.frame();
    }
    sequence.release(0, path.back()).commit();
    ui.settle();
}

void twoFingers(UiDriver& ui, std::pair<QPointF, QPointF> from, const std::vector<std::pair<QPointF, QPointF>>& path)
{
    TouchSequence sequence = ui.touch();
    sequence.press(0, from.first).commit();
    ui.frame();
    sequence.press(1, from.second).commit();
    ui.frame();
    for (const auto& [first, second] : path) {
        sequence.move(0, first).move(1, second).commit();
        ui.frame();
    }
    const auto& [first, second] = path.back();
    sequence.release(0, first).release(1, second).commit();
    ui.settle();
}

void systemClick(UiDriver& ui, QPointF at)
{
    QWidget* canvas = ui.canvas();
    for (const QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        const Qt::MouseButtons buttons = type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton;
        QMouseEvent event(type, at, at, canvas->mapToGlobal(at), Qt::LeftButton, buttons, Qt::NoModifier,
                          Qt::MouseEventSynthesizedBySystem);
        QApplication::sendEvent(canvas, &event);
    }
    ui.settle();
}

TEST_F(TouchTest, OneFingerRotatesTwoFingersPanAndPinchZooms)
{
    openAtHome(*ui);
    const QPointF middle = ui->centerOf(ui->canvas());

    const camera::Camera start = cameraOf(*ui);
    drag(*ui, middle, {middle + QPointF(30, 5), middle + QPointF(70, -20), middle + QPointF(110, -45)});
    const camera::Camera turned = cameraOf(*ui);
    EXPECT_GT(camera::distance(turned.direction(), start.direction()), 0.05) << "one finger rotates";
    EXPECT_NEAR(turned.scale(), start.scale(), kSame * start.scale()) << "one finger keeps the zoom";

    twoFingers(*ui, {middle + QPointF(-60, 0), middle + QPointF(60, 0)},
               {{middle + QPointF(-40, 10), middle + QPointF(80, 10)},
                {middle + QPointF(-20, 25), middle + QPointF(100, 25)},
                {middle + QPointF(10, 30), middle + QPointF(130, 30)}});
    const camera::Camera panned = cameraOf(*ui);
    EXPECT_LT(camera::distance(panned.direction(), turned.direction()), kSame) << "two fingers never rotate";
    EXPECT_NEAR(panned.scale(), turned.scale(), kSame * turned.scale()) << "same spread keeps the zoom";
    EXPECT_GT(camera::distance(panned.center(), turned.center()), 0.01 * turned.scale()) << "two fingers pan";

    twoFingers(*ui, {middle + QPointF(-40, 0), middle + QPointF(40, 0)},
               {{middle + QPointF(-60, 0), middle + QPointF(60, 0)},
                {middle + QPointF(-100, 0), middle + QPointF(100, 0)},
                {middle + QPointF(-140, 0), middle + QPointF(140, 0)}});
    const camera::Camera spread = cameraOf(*ui);
    EXPECT_LT(spread.scale(), panned.scale() * 0.95) << "spreading zooms in";
    EXPECT_LT(camera::distance(spread.direction(), panned.direction()), kSame);

    twoFingers(
        *ui, {middle + QPointF(-140, 0), middle + QPointF(140, 0)},
        {{middle + QPointF(-100, 0), middle + QPointF(100, 0)}, {middle + QPointF(-40, 0), middle + QPointF(40, 0)}});
    EXPECT_GT(cameraOf(*ui).scale(), spread.scale() * 1.05) << "pinching zooms out";
}

TEST_F(TouchTest, TapPicksAFaceWithoutAMouseClickOnTop)
{
    openAtHome(*ui);
    const QPointF middle = ui->centerOf(ui->canvas());
    const camera::Camera start = cameraOf(*ui);
    ASSERT_TRUE(ui->selectionText().isEmpty()) << ui->selectionText().toStdString();

    ui->tap(middle);
    const QString picked = ui->selectionText();
    EXPECT_TRUE(picked.startsWith(QStringLiteral("1 Face | Area : 555.03 mm"))) << picked.toStdString();
    const camera::Camera after = cameraOf(*ui);
    EXPECT_LT(camera::distance(after.direction(), start.direction()), kSame) << "a tap leaves the camera";
    EXPECT_NEAR(after.scale(), start.scale(), kSame * start.scale());

    const QPointF corner(8.0, 8.0);
    systemClick(*ui, corner);
    EXPECT_EQ(ui->selectionText(), picked) << "a click the system makes from the touch selects nothing";

    ui->tap(corner);
    EXPECT_TRUE(ui->selectionText().isEmpty()) << "a tap on empty space clears the selection";
}

TEST_F(TouchTest, CubeTapFacesTheFacetAndLeavesTheSelection)
{
    if (ui->viewport() == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    openAtHome(*ui);
    app::CameraCommands& commands = *ui->window().cameraCommands();
    ui->tap(ui->centerOf(ui->canvas()));
    const QString picked = ui->selectionText();
    ASSERT_FALSE(picked.isEmpty());

    ui->tap(onCube(*ui, {0.0, 0.0, 1.0}));
    waitForCamera(commands);
    expectDirection(commands.camera(), {0.0, 0.0, -1.0}, "cube tap");
    EXPECT_EQ(ui->selectionText(), picked);

    ui->trigger("Home");
    waitForCamera(commands);
    TouchSequence taps = ui->touch();
    const QPointF front = onCube(*ui, {0.0, -1.0, 0.0});
    taps.press(0, front).commit();
    taps.release(0, front).commit();
    ASSERT_TRUE(commands.isAnimating());
    const QPointF top = onCube(*ui, {0.0, 0.0, 1.0});
    taps.press(0, top).commit();
    EXPECT_TRUE(commands.isAnimating()) << "a finger that lands leaves the fly running";
    taps.release(0, top).commit();
    waitForCamera(commands);
    expectDirection(commands.camera(), {0.0, 0.0, -1.0}, "second tap during the fly");
    EXPECT_EQ(ui->selectionText(), picked);
}

TEST_F(TouchTest, PivotMarkerGoesWithTheFinger)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    openAtHome(*ui);
    const QPointF middle = ui->centerOf(canvas);
    for (const bool canceled : {false, true}) {
        TouchSequence finger = ui->touch();
        finger.press(0, middle).commit();
        EXPECT_FALSE(canvas->orbitPivot()) << "a finger that lands shows no pivot";
        finger.move(0, middle + QPointF(40, 10)).commit();
        EXPECT_TRUE(canvas->orbitPivot());
        if (canceled) {
            finger.cancel();
        } else {
            finger.release(0, middle + QPointF(40, 10)).commit();
        }
        EXPECT_FALSE(canvas->orbitPivot()) << (canceled ? "cancel" : "lift");
    }
}

TEST_F(TouchTest, DisabledViewportDropsTouches)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    openAtHome(*ui);
    const QPointF middle = ui->centerOf(canvas);
    const camera::Camera start = cameraOf(*ui);
    const auto expectStill = [&](const char* when) {
        EXPECT_LT(camera::distance(cameraOf(*ui).direction(), start.direction()), kSame) << when;
        EXPECT_TRUE(ui->selectionText().isEmpty()) << when;
    };

    TouchSequence held = ui->touch();
    held.press(0, middle).commit();
    ui->window().centralWidget()->setEnabled(false);
    held.move(0, middle + QPointF(60, 20)).commit();
    expectStill("drag while disabled");
    ui->tap(middle);
    expectStill("tap while disabled");
    ui->window().centralWidget()->setEnabled(true);
    held.move(0, middle + QPointF(120, 40)).commit();
    expectStill("finger held through the disabled time");
    held.release(0, middle + QPointF(120, 40)).commit();
    expectStill("lift");
}

TEST_F(TouchTest, TouchesOnTheNavBarStayWithTheNavBar)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    openAtHome(*ui);
    auto* bar = canvas->findChild<QWidget*>("navBar");
    ASSERT_NE(bar, nullptr);
    auto* button = bar->findChild<QAbstractButton*>();
    ASSERT_NE(button, nullptr);
    const QSignalSpy touches(canvas, &render::Viewport::touched);
    for (QWidget* widget : {static_cast<QWidget*>(button), bar}) {
        TouchSequence finger = ui->touch(*widget);
        EXPECT_FALSE(finger.press(0, QPointF(widget->rect().center())).commit())
            << widget->metaObject()->className() << " leaves the touch to Qt, which makes the click";
    }
    EXPECT_EQ(touches.count(), 0);
}

} // namespace
} // namespace kalve137::uitest
