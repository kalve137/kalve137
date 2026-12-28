// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scenario.h"
#include "viewport_ui_support.h"

#include "app/feature/value_edit.h"
#include "app/session/design_session.h"
#include "app/shell/main_window.h"
#include "app/theme/theme.h"
#include "app/view/camera_commands.h"
#include "app/view/viewport_navigation.h"
#include "app/view/viewport_picker.h"
#include "camera/camera.h"
#include "camera/navigation.h"
#include "camera/views.h"
#include "pick/scene_rays.h"
#include "render/draw_list.h"
#include "render/handles.h"
#include "render/rhi/viewport.h"
#include "render/style.h"
#include "render/view_cube.h"
#include "viewer/occt_view_widget.h"

#include <QApplication>
#include <QColor>
#include <QImage>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QWheelEvent>

#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>

namespace kalve137::uitest {
namespace {

constexpr int kWheelStep = 120;
constexpr double kZoomedIn = 0.25;
constexpr double kUnderCube = 15.0;

QPointF onCube(UiDriver& ui, const camera::Vec3& normal)
{
    const QPointF center = ui.viewCubeRect().center();
    const render::CubeView view = render::cubeView(ui.viewport()->camera(), {center.x(), center.y()});
    for (const render::CubeFacet& facet : render::cubeFacets()) {
        if (camera::distance(facet.normal, camera::normalized(normal)) < 1e-6) {
            camera::Vec3 middle;
            for (const camera::Vec3& corner : facet.corners) {
                middle = middle + corner;
            }
            const camera::ScreenPoint at = view.at(middle / static_cast<double>(facet.corners.size()));
            return {at.x, at.y};
        }
    }
    ADD_FAILURE() << "no facet";
    return {};
}

void openSample(UiDriver& ui)
{
    ui.window().openDesignAt(std::filesystem::path(KALVE137_SOURCE_DIR) / "assets" / "samples" / "dodecahedron.k137");
    ASSERT_TRUE(ui.window().waitUntilOpened());
    ui.settle();
    ui.trigger("Home");
    waitForCamera(*ui.window().cameraCommands());
}

TEST_F(ViewportTest, ClearsToTheViewportColor)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    const GridHidden gridOff(*canvas);
    const QImage image = canvas->grabFramebuffer();
    ASSERT_FALSE(image.isNull());
    const QColor expected = app::theme::palette().viewport.canvas;
    for (const QPoint at : {QPoint(1, 1), image.rect().center(), QPoint(image.width() - 2, image.height() - 2)}) {
        const QColor seen = image.pixelColor(at);
        EXPECT_TRUE(sameColor(seen, expected))
            << "Pixel " << at.x() << "," << at.y() << " is " << seen.name().toStdString() << " instead of "
            << expected.name().toStdString();
    }
    ui->save("canvas");
}

TEST_F(ViewportTest, ViewCommandsMoveTheCamera)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    app::CameraCommands& commands = *ui->window().cameraCommands();
    ui->window().openDesignAt(std::filesystem::path(KALVE137_SOURCE_DIR) / "assets" / "samples" / "dodecahedron.k137");
    ASSERT_TRUE(ui->window().waitUntilOpened());
    ui->settle();
    waitForCamera(commands);
    const double fitted = commands.camera().scale();
    ui->trigger("Front");
    waitForCamera(commands);
    expectDirection(commands.camera(), {0.0, 1.0, 0.0}, "front");

    ui->trigger("Home");
    waitForCamera(commands);
    expectDirection(commands.camera(), {-1.0, 1.0, -1.0}, "home");
    EXPECT_NEAR(commands.camera().scale(), fitted, 1e-6 * fitted);

    auto* session = ui->window().findChild<app::DesignSession*>();
    ASSERT_NE(session, nullptr);
    const app::SnapshotNavigationScene scene(*canvas);
    const camera::Viewport viewport = *commands.viewport();
    const camera::Pixel middlePixel{viewport.width / 2, viewport.height / 2};
    const std::optional<camera::Vec3> hit = scene.pick(commands.camera(), viewport, middlePixel, true);
    ASSERT_TRUE(hit) << "depth under the middle finds the part";
    EXPECT_LT(camera::dot(*hit - commands.camera().center(), commands.camera().direction()), 0.0);
    EXPECT_FALSE(scene.pick(commands.camera(), viewport, {2, 2}, true)) << "corner finds nothing";
    EXPECT_EQ(session->rays().builds(), 0U) << "navigation builds no ray scene";
    const camera::Ray ray = commands.camera().ray(middlePixel, viewport);
    const camera::Vec3 direction = camera::normalized(ray.direction);
    const std::optional<pick::Hit> traced =
        session->rays()
            .rays(canvas->scene())
            .first({ray.origin.x, ray.origin.y, ray.origin.z}, {direction.x, direction.y, direction.z});
    ASSERT_TRUE(traced);
    EXPECT_LT(camera::distance(*hit, ray.origin + direction * traced->distance),
              commands.camera().worldPerPixel(viewport))
        << "depth at the pixel center matches the ray through its corner within a pixel";
    const std::size_t builds = session->rays().builds();
    ui->window().oldView()->setSyncedCamera(commands.camera(), viewport);
    const gp_Pnt hiddenGravity = ui->window().oldView()->gravityPoint();
    const camera::Vec3 gravity = scene.gravityPoint(commands.camera(), viewport);
    EXPECT_LT(camera::distance(gravity, {hiddenGravity.X(), hiddenGravity.Y(), hiddenGravity.Z()}), 1e-6)
        << "snapshot gravity point matches the hidden view's";

    const QPointF middle(canvas->width() / 2.0, canvas->height() / 2.0);
    QWheelEvent wheel(middle, canvas->mapToGlobal(middle), QPoint(), QPoint(0, 2 * kWheelStep), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(canvas, &wheel);
    EXPECT_LT(commands.camera().scale(), fitted * 0.99);

    sendMouse(*canvas, QEvent::MouseButtonPress, middle, Qt::MiddleButton, Qt::MiddleButton);
    sendMouse(*canvas, QEvent::MouseMove, middle + QPointF(40, -25), Qt::NoButton, Qt::MiddleButton);
    sendMouse(*canvas, QEvent::MouseButtonRelease, middle + QPointF(40, -25), Qt::MiddleButton, Qt::NoButton);
    EXPECT_GT(camera::distance(commands.camera().direction(), camera::normalized({-1.0, 1.0, -1.0})), 0.01);
    EXPECT_EQ(session->rays().builds(), builds) << "wheel and the orbit build no ray scene";

    ui->trigger("Fit All");
    waitForCamera(commands);
    ui->trigger("Home");
    waitForCamera(commands);
    EXPECT_NEAR(commands.camera().scale(), fitted, 1e-6 * fitted);

    ui->trigger("Perspective");
    waitForCamera(commands);
    EXPECT_FALSE(commands.camera().isOrthographic());
    ui->trigger("Orthographic");
    waitForCamera(commands);
    EXPECT_TRUE(commands.camera().isOrthographic());

    expectSameMatrix(canvas->camera().view(), commands.camera().view(), "viewport");
    expectSameMatrix(canvas->camera().projection(), commands.camera().projection(), "viewport projection");
}

TEST_F(ViewportTest, CubeClicksFaceTheFacetAndRefitWhenAllIsInView)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    app::CameraCommands& commands = *ui->window().cameraCommands();
    openSample(*ui);
    const QSignalSpy presses(canvas, &render::Viewport::mousePressed);
    const QSignalSpy releases(canvas, &render::Viewport::mouseReleased);
    for (const camera::Vec3& back : {camera::Vec3{0.0, 0.0, 1.0}, camera::Vec3{0.0, -1.0, 0.0},
                                     camera::Vec3{0.0, -1.0, 1.0}, camera::Vec3{1.0, -1.0, 1.0}}) {
        ui->trigger("Home");
        waitForCamera(commands);
        commands.navigate(
            [](camera::Camera& camera, const camera::Viewport&) { return camera.setScale(camera.scale() * 2.0); });
        ui->click(onCube(*ui, back));
        waitForCamera(commands);
        expectDirection(commands.camera(), back * -1.0, "cube");
        const double clicked = commands.camera().scale();
        ui->trigger("Fit All");
        waitForCamera(commands);
        EXPECT_NEAR(clicked, commands.camera().scale(), 1e-6 * clicked);
    }
    ui->trigger("Home");
    waitForCamera(commands);
    ui->doubleClick(onCube(*ui, {0.0, 0.0, 1.0}));
    waitForCamera(commands);
    EXPECT_EQ(presses.count(), 0);
    EXPECT_EQ(releases.count(), 0);
    EXPECT_TRUE(ui->selectionText().isEmpty()) << ui->selectionText().toStdString();
    EXPECT_EQ(ui->session().rays().builds(), 0U) << "cube clicks build no ray scene";
}

TEST_F(ViewportTest, CubeClickZoomedInKeepsTheZoomAndTheSpotInTheMiddle)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    app::CameraCommands& commands = *ui->window().cameraCommands();
    openSample(*ui);
    for (const char* projection : {"Orthographic", "Perspective"}) {
        ui->trigger(projection);
        ui->trigger("Home");
        waitForCamera(commands);
        commands.navigate([](camera::Camera& camera, const camera::Viewport&) {
            return camera.setScale(camera.scale() * kZoomedIn);
        });
        const camera::Viewport viewport = *commands.viewport();
        const camera::Pixel middle{viewport.width / 2, viewport.height / 2};
        const std::optional<camera::Vec3> spot =
            app::SnapshotNavigationScene(*canvas).pick(commands.camera(), viewport, middle, false);
        ASSERT_TRUE(spot) << projection;
        const camera::ScreenPoint before = commands.camera().project(*spot, viewport);
        const double wpp = commands.camera().worldPerPixel(viewport);
        const QPointF top = onCube(*ui, {0.0, 0.0, 1.0});
        ui->move(top);
        ui->press(top);
        const std::uint64_t passes = canvas->idPasses();
        ui->release(top);
        EXPECT_EQ(canvas->idPasses(), passes) << projection << " finds its turning point before the release";
        waitForCamera(commands);
        expectDirection(commands.camera(), {0.0, 0.0, -1.0}, projection);
        const camera::ScreenPoint after = commands.camera().project(*spot, viewport);
        EXPECT_LT(std::hypot(after.x - before.x, after.y - before.y), 2.0) << projection;
        const double depth = camera::dot(*spot - commands.camera().eye(), commands.camera().direction());
        EXPECT_NEAR(depth, commands.camera().distance(), wpp * 2.0) << projection;
        EXPECT_FALSE(camera::showsAll(commands.camera(), canvas->fitBounds(1.0))) << projection;
    }
    ui->trigger("Orthographic");
    waitForCamera(commands);
    EXPECT_EQ(ui->session().rays().builds(), 0U) << "turning point builds no ray scene";
}

TEST_F(ViewportTest, CubeClickDuringAFlyTurnsOnAndHoverWaitsForTheEnd)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    app::CameraCommands& commands = *ui->window().cameraCommands();
    openSample(*ui);
    const double fitted = commands.camera().scale();
    const auto isGold = [&](QPointF at) {
        const QImage image = canvas->grabFramebuffer();
        const double ratio = image.width() / static_cast<double>(canvas->width());
        const QColor gold = app::theme::palette().chrome.accentFill;
        int count = 0;
        for (int dy = -12; dy <= 12; ++dy) {
            for (int dx = -12; dx <= 12; ++dx) {
                count += sameColor(image.pixelColor((at * ratio).toPoint() + QPoint(dx, dy)), gold) ? 1 : 0;
            }
        }
        return count > 50;
    };
    const QPointF top = onCube(*ui, {0.0, 0.0, 1.0});
    ui->move(top);
    EXPECT_TRUE(isGold(top));
    ui->press(top);
    ui->release(top);
    ASSERT_TRUE(commands.isAnimating());
    EXPECT_FALSE(isGold(top));
    ui->move(top);
    EXPECT_FALSE(isGold(top)) << "moving during the fly lights nothing";
    ui->click(onCube(*ui, {1.0, 0.0, 0.0}));
    waitForCamera(commands);
    expectDirection(commands.camera(), {-1.0, 0.0, 0.0}, "second click");
    EXPECT_NEAR(commands.camera().scale(), fitted, 0.5 * fitted);
    const QPointF right = ui->viewCubeRect().center() + QPointF(0.0, 20.0);
    ui->move(right);
    EXPECT_TRUE(isGold(right)) << "hover is back after the fly";
}

TEST_F(ViewportTest, CubeWinsOverADistanceArrowUnderIt)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    app::CameraCommands& commands = *ui->window().cameraCommands();
    sketchRectangle(*ui, core::OriginPlane::XY, gp_Pnt(-20, -10, 0), gp_Pnt(20, 10, 0));
    ui->trigger("Extrude");
    ui->trigger("Home");
    waitForCamera(commands);
    ASSERT_EQ(canvas->handles().size(), 1U);
    const QPointF top = onCube(*ui, {0.0, 0.0, 1.0});
    commands.navigate([&](camera::Camera& camera, const camera::Viewport&) {
        const camera::Vec3 anchor = canvas->handles().front().anchor;
        const double depth = camera.project(anchor).z;
        const camera::Vec3 under = camera.unproject(
            {(2.0 * top.x() / canvas->width()) - 1.0, 1.0 - (2.0 * (top.y() + kUnderCube) / canvas->height()), depth});
        const camera::Vec3 shift = anchor - under;
        return camera.setEyeAndCenter(camera.eye() + shift, camera.center() + shift);
    });
    ui->settle();
    {
        const ViewCubeHidden cubeOff(*canvas);
        ui->press(top);
        EXPECT_TRUE(canvas->handles().front().dragged) << "arrow lies under the cube";
        ui->release(top);
    }
    const auto* box = dynamic_cast<const app::ValueEdit*>(ui->field("Distance"));
    ASSERT_NE(box, nullptr);
    const double distance = box->value();
    ui->move(top);
    EXPECT_FALSE(canvas->handles().front().hovered);
    ui->press(top);
    EXPECT_FALSE(canvas->handles().front().dragged);
    ui->release(top);
    waitForCamera(commands);
    expectDirection(commands.camera(), {0.0, 0.0, -1.0}, "cube over the arrow");
    EXPECT_EQ(box->value(), distance);
}

TEST_F(ViewportTest, CubeClickWorksInAnEmptyDesign)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    app::CameraCommands& commands = *ui->window().cameraCommands();
    ui->trigger("Home");
    waitForCamera(commands);
    ui->click(onCube(*ui, {0.0, 0.0, 1.0}));
    waitForCamera(commands);
    expectDirection(commands.camera(), {0.0, 0.0, -1.0}, "empty");
    EXPECT_TRUE(commands.camera().isUsable());
}

TEST_F(ViewportTest, OrbitsAroundTheDepthUnderTheCursor)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    app::CameraCommands& commands = *ui->window().cameraCommands();
    ui->window().openDesignAt(std::filesystem::path(KALVE137_SOURCE_DIR) / "assets" / "samples" / "dodecahedron.k137");
    ASSERT_TRUE(ui->window().waitUntilOpened());
    ui->settle();
    waitForCamera(commands);
    const camera::Navigation saved = commands.navigation();
    camera::Navigation aroundCursor = saved;
    aroundCursor.orbitAroundCursor = true;
    commands.setNavigation(aroundCursor);
    const Qt::MouseButton button =
        camera::gestureFor(saved.preset, camera::MiddleButton, camera::NoModifier) == camera::Gesture::Orbit
            ? Qt::MiddleButton
            : Qt::RightButton;
    const Qt::KeyboardModifiers modifiers;
    ASSERT_TRUE(camera::gestureFor(saved.preset,
                                   button == Qt::MiddleButton ? camera::MiddleButton : camera::RightButton,
                                   camera::NoModifier) == camera::Gesture::Orbit);
    const app::SnapshotNavigationScene scene(*canvas);

    const auto orbitFrom = [&](QPointF from) {
        const camera::Viewport viewport = *commands.viewport();
        const camera::Pixel pixel = camera::toPixel({from.x(), from.y()}, viewport);
        const std::optional<camera::Vec3> surface = scene.pick(commands.camera(), viewport, pixel, true);
        const camera::Vec3 pivot = surface ? *surface : scene.gravityPoint(commands.camera(), viewport);
        const camera::ScreenPoint before = commands.camera().project(pivot, viewport);
        const std::uint64_t passes = canvas->idPasses();
        QMouseEvent press(QEvent::MouseButtonPress, from, canvas->mapToGlobal(from), button, button, modifiers);
        QApplication::sendEvent(canvas, &press);
        EXPECT_LE(canvas->idPasses(), passes + 1) << "press draws at most one id pass";
        for (int step = 1; step <= 3; ++step) {
            const QPointF to = from + QPointF(15.0 * step, -10.0 * step);
            QMouseEvent move(QEvent::MouseMove, to, canvas->mapToGlobal(to), Qt::NoButton, button, modifiers);
            QApplication::sendEvent(canvas, &move);
        }
        EXPECT_LE(canvas->idPasses(), passes + 1) << "drag reads no more ids";
        QMouseEvent release(QEvent::MouseButtonRelease, from, canvas->mapToGlobal(from), button, Qt::NoButton,
                            modifiers);
        QApplication::sendEvent(canvas, &release);
        const camera::ScreenPoint after = commands.camera().project(pivot, viewport);
        EXPECT_LT(std::hypot(after.x - before.x, after.y - before.y), 1.0) << "pivot stays put on screen";
        return surface.has_value();
    };
    const QPointF middle(canvas->width() / 2.0, canvas->height() / 2.0);
    EXPECT_TRUE(orbitFrom(middle + QPointF(12.0, 8.0))) << "part lies under the cursor";
    EXPECT_FALSE(orbitFrom(QPointF(4.0, 4.0))) << "empty space orbits around the gravity point";
    commands.setNavigation(saved);
}

TEST_F(ViewportTest, ShowsTheGoldPivotDotOnlyDuringTheOrbitDrag)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    app::CameraCommands& commands = *ui->window().cameraCommands();
    ui->window().openDesignAt(std::filesystem::path(KALVE137_SOURCE_DIR) / "assets" / "samples" / "dodecahedron.k137");
    ASSERT_TRUE(ui->window().waitUntilOpened());
    ui->settle();
    waitForCamera(commands);
    const GridHidden gridOff(*canvas);
    const camera::Navigation saved = commands.navigation();
    camera::Navigation aroundCursor = saved;
    aroundCursor.preset = camera::NavigationPreset::MiddleOrbitsCtrlPans;
    aroundCursor.orbitAroundCursor = true;
    commands.setNavigation(aroundCursor);

    constexpr int kReach = 8;
    const render::Encoded encoded = render::encodedOf(render::kSelectedGold);
    const QColor gold = QColor::fromRgbF(encoded[0], encoded[1], encoded[2]);
    const auto goldNear = [&](QPointF at) {
        const QImage image = grabbed(*canvas);
        const double ratio = canvas->viewport().pixelRatio;
        const int x = static_cast<int>(std::lround(at.x() * ratio));
        const int y = static_cast<int>(std::lround(at.y() * ratio));
        int count = 0;
        for (int row = std::max(0, y - kReach); row <= std::min(image.height() - 1, y + kReach); ++row) {
            for (int column = std::max(0, x - kReach); column <= std::min(image.width() - 1, x + kReach); ++column) {
                count += sameColor(image.pixelColor(column, row), gold) ? 1 : 0;
            }
        }
        return count;
    };

    const QPointF from = QPointF(canvas->width() / 2.0, canvas->height() / 2.0) + QPointF(12.0, 8.0);
    ASSERT_EQ(goldNear(from), 0) << "no gold under the press before the drag";
    sendMouse(*canvas, QEvent::MouseButtonPress, from, Qt::MiddleButton, Qt::MiddleButton);
    sendMouse(*canvas, QEvent::MouseMove, from + QPointF(30.0, -12.0), Qt::NoButton, Qt::MiddleButton);
    EXPECT_GT(goldNear(from), 4) << "the pivot dot shows on the pivot mid drag";
    ui->save("orbit-pivot-dot");
    sendMouse(*canvas, QEvent::MouseButtonRelease, from + QPointF(30.0, -12.0), Qt::MiddleButton, Qt::NoButton);
    EXPECT_EQ(goldNear(from), 0) << "the pivot dot is gone after the drag";
    commands.setNavigation(saved);
}

} // namespace
} // namespace kalve137::uitest
