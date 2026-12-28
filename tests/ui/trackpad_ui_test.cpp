// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "viewport_ui_support.h"

#include "app/shell/main_window.h"
#include "app/view/camera_commands.h"
#include "camera/camera.h"
#include "camera/navigation.h"
#include "camera/navigator.h"
#include "viewer/occt_view_widget.h"

#include <QInputDevice>
#include <QPoint>
#include <QPointF>

#include <gtest/gtest.h>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

namespace kalve137::uitest {
namespace {

using TrackpadTest = UiTest;

constexpr double kTolerance = 1e-6;
constexpr int kNotch = 120;

class NoDepth : public camera::NavigationScene {
public:
    std::optional<camera::Vec3> pick(const camera::Camera&, const camera::Viewport&, const camera::Pixel&,
                                     bool) const override
    {
        return std::nullopt;
    }
    camera::Vec3 gravityPoint(const camera::Camera& camera, const camera::Viewport&) const override
    {
        return camera.center();
    }
};

camera::Camera cameraOf(UiDriver& ui)
{
    ui.frame();
    return ui.viewport() != nullptr ? ui.window().cameraCommands()->camera() : ui.view().currentCamera();
}

camera::Viewport viewportOf(UiDriver& ui)
{
    const std::optional<camera::Viewport> viewport =
        ui.viewport() != nullptr ? ui.window().cameraCommands()->viewport() : ui.view().viewport();
    EXPECT_TRUE(viewport);
    return viewport.value_or(camera::Viewport{});
}

void home(UiDriver& ui, const camera::Navigation& navigation)
{
    ui.window().cameraCommands()->setNavigation(navigation);
    ui.trigger("Home");
    ui.settle();
    if (ui.viewport() != nullptr) {
        waitForCamera(*ui.window().cameraCommands());
    }
}

void open(UiDriver& ui)
{
    ui.trigger("Open Sample");
    ui.settle();
    ui.trigger("Orthographic");
    ui.settle();
    if (ui.viewport() != nullptr) {
        waitForCamera(*ui.window().cameraCommands());
    }
}

void expectSame(const camera::Camera& ours, const camera::Camera& theirs, const std::string& where)
{
    const double size = std::max({1.0, camera::length(theirs.eye()), theirs.distance()});
    EXPECT_LT(camera::distance(ours.eye(), theirs.eye()), kTolerance * size) << where << " eye";
    EXPECT_LT(camera::distance(ours.center(), theirs.center()), kTolerance * size) << where << " center";
    EXPECT_NEAR(ours.scale(), theirs.scale(), kTolerance * theirs.scale()) << where << " scale";
}

camera::Camera expectedAfter(const camera::Camera& start, const camera::Navigation& navigation,
                             const camera::Viewport& viewport, QPointF at, const std::vector<double>& notches)
{
    camera::Camera camera = start;
    camera::Navigator navigator;
    navigator.setNavigation(navigation);
    for (const double step : notches) {
        navigator.wheel(camera::toPixel({at.x(), at.y()}, viewport), step);
        navigator.flush(camera, viewport, NoDepth());
    }
    return camera;
}

TEST_F(TrackpadTest, ScrollZoomsByItsAngleDeltaAlone)
{
    open(*ui);
    camera::Navigation centered;
    centered.zoomToCursor = false;
    home(*ui, centered);
    const QPointF middle = ui->centerOf(ui->canvas());
    const camera::Camera start = cameraOf(*ui);

    ui->scroll(middle, {}, {}, Qt::ScrollBegin);
    ui->scroll(middle, QPoint(0, kNotch / 2), QPoint(0, 30), Qt::ScrollUpdate);
    ui->scroll(middle, QPoint(0, kNotch / 2), QPoint(0, 30), Qt::ScrollUpdate);
    ui->scroll(middle, {}, {}, Qt::ScrollEnd);
    const camera::Camera scrolled = cameraOf(*ui);
    expectSame(scrolled, expectedAfter(start, centered, viewportOf(*ui), middle, {0.5, 0.5}), "two half notches");
    EXPECT_LT(scrolled.scale(), start.scale()) << "scrolling up zooms in";

    ui->scroll(middle, {}, QPoint(0, 40), Qt::ScrollUpdate);
    expectSame(cameraOf(*ui), scrolled, "pixels without an angle");

    ui->scroll(middle, QPoint(0, kNotch / 2), QPoint(0, -30), Qt::ScrollUpdate, true);
    expectSame(cameraOf(*ui), expectedAfter(scrolled, centered, viewportOf(*ui), middle, {0.5}), "inverted");

    const camera::Camera before = cameraOf(*ui);
    ui->scroll(middle, QPoint(0, kNotch), {}, Qt::NoScrollPhase, false, Qt::ControlModifier);
    expectSame(cameraOf(*ui), expectedAfter(before, centered, viewportOf(*ui), middle, {1.0}), "Ctrl and wheel");
}

TEST_F(TrackpadTest, ReverseZoomAndZoomToCursorFollowTheSettings)
{
    open(*ui);
    const camera::Navigation saved = ui->window().cameraCommands()->navigation();
    const QPointF at = ui->centerOf(ui->canvas()) + QPointF(200, -120);
    for (const bool reverse : {false, true}) {
        for (const bool toCursor : {false, true}) {
            camera::Navigation navigation;
            navigation.reverseZoom = reverse;
            navigation.zoomToCursor = toCursor;
            home(*ui, navigation);
            const camera::Camera start = cameraOf(*ui);
            const std::string name =
                std::string(reverse ? "reverse" : "plain") + (toCursor ? " to the cursor" : " at the middle");

            ui->scroll(at, QPoint(0, kNotch), QPoint(0, 60), Qt::ScrollUpdate);
            const camera::Camera after = cameraOf(*ui);
            expectSame(after, expectedAfter(start, navigation, viewportOf(*ui), at, {1.0}), name);
            EXPECT_EQ(after.scale() > start.scale(), reverse) << name;
            EXPECT_EQ(camera::distance(after.center(), start.center()) > kTolerance * start.scale(), toCursor) << name;
        }
    }
    ui->window().cameraCommands()->setNavigation(saved);
}

TEST_F(TrackpadTest, NativeGesturesLeaveTheCamera)
{
    open(*ui);
    home(*ui, camera::Navigation{});
    const QPointF middle = ui->centerOf(ui->canvas());
    const camera::Camera start = cameraOf(*ui);
    ui->nativeGesture(Qt::BeginNativeGesture, middle, 0.0);
    ui->nativeGesture(Qt::ZoomNativeGesture, middle, 0.25);
    ui->nativeGesture(Qt::RotateNativeGesture, middle, 15.0);
    ui->nativeGesture(Qt::PanNativeGesture, middle, 0.0, QPointF(40, 25));
    ui->nativeGesture(Qt::SmartZoomNativeGesture, middle, 1.0);
    ui->nativeGesture(Qt::EndNativeGesture, middle, 0.0);
    const camera::Camera after = cameraOf(*ui);
    expectSame(after, start, "native gestures");
    EXPECT_LT(camera::distance(after.direction(), start.direction()), kTolerance);
}

TEST_F(TrackpadTest, FingersOnATrackpadLeaveTheViewportCamera)
{
    if (ui->viewport() == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    open(*ui);
    home(*ui, camera::Navigation{});
    const QPointF middle = ui->centerOf(ui->canvas());
    const camera::Camera start = cameraOf(*ui);
    TouchSequence fingers = ui->touch(QInputDevice::DeviceType::TouchPad);
    EXPECT_FALSE(fingers.press(0, middle).press(1, middle + QPointF(80, 0)).commit());
    fingers.move(0, middle + QPointF(-60, 40)).move(1, middle + QPointF(140, 40)).commit();
    expectSame(cameraOf(*ui), start, "two fingers");
    fingers.release(0, middle + QPointF(-60, 40)).release(1, middle + QPointF(140, 40)).commit();
    TouchSequence finger = ui->touch(QInputDevice::DeviceType::TouchPad);
    finger.press(0, middle).commit();
    finger.move(0, middle + QPointF(60, 20)).commit();
    const camera::Camera after = cameraOf(*ui);
    expectSame(after, start, "one finger");
    EXPECT_LT(camera::distance(after.direction(), start.direction()), kTolerance);
    finger.release(0, middle + QPointF(60, 20)).commit();
}

} // namespace
} // namespace kalve137::uitest
