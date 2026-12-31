// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "camera/navigator.h"
#include "camera/views.h"

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <utility>

using namespace kalve137::camera;

namespace {

class EmptyScene : public NavigationScene {
public:
    std::optional<Vec3> pick(const Camera&, const Viewport&, const Pixel&, bool) const override { return std::nullopt; }
    Vec3 gravityPoint(const Camera&, const Viewport&) const override { return {}; }
};

class WallScene : public NavigationScene {
public:
    std::optional<Vec3> pick(const Camera& camera, const Viewport& viewport, const Pixel& pixel, bool) const override
    {
        const Ray ray = camera.ray(pixel, viewport);
        if (std::abs(ray.direction.z) < 1e-9) {
            return std::nullopt;
        }
        const double t = -ray.origin.z / ray.direction.z;
        return t > 0.0 ? std::optional<Vec3>(ray.origin + ray.direction * t) : std::nullopt;
    }
    Vec3 gravityPoint(const Camera&, const Viewport&) const override { return {}; }
};

constexpr Viewport kViewport{800, 600, 1.0};
constexpr double kPi = std::numbers::pi;

double rollDegrees(const Camera& camera)
{
    const Vec3 z{0.0, 0.0, 1.0};
    const Vec3 level = normalized(z - camera.direction() * dot(z, camera.direction()));
    return angle(camera.up(), level) * 180.0 / kPi;
}

Camera started(Projection projection)
{
    Camera camera;
    camera.setProjectionType(projection);
    camera.setAspect(kViewport.aspect());
    homeView(camera);
    fitAround(camera, 100.0);
    return camera;
}

} // namespace

TEST(Navigator, PresetsMapExactButtonsAndModifiers)
{
    EXPECT_EQ(gestureFor(NavigationPreset::MiddleOrbitsCtrlPans, MiddleButton, NoModifier), Gesture::Orbit);
    EXPECT_EQ(gestureFor(NavigationPreset::MiddleOrbitsCtrlPans, MiddleButton, Ctrl), Gesture::Pan);
    EXPECT_EQ(gestureFor(NavigationPreset::MiddleOrbitsCtrlPans, MiddleButton, Shift), Gesture::Zoom);
    EXPECT_EQ(gestureFor(NavigationPreset::MiddlePansShiftOrbits, MiddleButton, NoModifier), Gesture::Pan);
    EXPECT_EQ(gestureFor(NavigationPreset::MiddlePansShiftOrbits, MiddleButton, Shift), Gesture::Orbit);
    EXPECT_EQ(gestureFor(NavigationPreset::MiddlePansShiftOrbits, MiddleButton, Ctrl), Gesture::Zoom);
    EXPECT_EQ(gestureFor(NavigationPreset::MiddleOrbitsShiftPans, MiddleButton, Shift), Gesture::Pan);
    EXPECT_EQ(gestureFor(NavigationPreset::MiddleOrbitsShiftPans, MiddleButton, Ctrl), Gesture::Zoom);
    EXPECT_EQ(gestureFor(NavigationPreset::RightOrbitsCtrlPans, RightButton, NoModifier), Gesture::Orbit);
    EXPECT_EQ(gestureFor(NavigationPreset::RightOrbitsCtrlPans, RightButton, Ctrl), Gesture::Pan);
    EXPECT_EQ(gestureFor(NavigationPreset::RightOrbitsCtrlPans, MiddleButton, NoModifier), std::nullopt);
    EXPECT_EQ(gestureFor(NavigationPreset::MiddleOrbitsCtrlPans, MiddleButton, Ctrl | Shift), std::nullopt);
    EXPECT_EQ(gestureFor(NavigationPreset::MiddleOrbitsCtrlPans, MiddleButton | LeftButton, NoModifier), std::nullopt);
    EXPECT_EQ(gestureFor(NavigationPreset::MiddleOrbitsCtrlPans, LeftButton, NoModifier), std::nullopt);
}

TEST(Navigator, NothingPendingLeavesTheCamera)
{
    Navigator navigator;
    Camera camera = started(Projection::Orthographic);
    const Camera before = camera;
    EXPECT_FALSE(navigator.flush(camera, kViewport, EmptyScene()));
    EXPECT_EQ(camera.eye(), before.eye());
}

TEST(Navigator, IgnoresWheelStepsThatAreNotFinite)
{
    Navigator navigator;
    navigator.wheel({400, 300}, std::numeric_limits<double>::quiet_NaN());
    navigator.wheel({400, 300}, std::numeric_limits<double>::infinity());
    EXPECT_FALSE(navigator.hasPending());
}

TEST(Navigator, KeepsTheCameraWhenTheViewportIsEmpty)
{
    Navigator navigator;
    Camera camera = started(Projection::Orthographic);
    const Camera before = camera;
    navigator.wheel({400, 300}, 1.0);
    EXPECT_FALSE(navigator.flush(camera, Viewport{0, 600, 1.0}, EmptyScene()));
    EXPECT_EQ(camera.scale(), before.scale());
    EXPECT_FALSE(navigator.hasPending());
}

TEST(Navigator, WheelZoomsInAndReverseZoomsOut)
{
    for (const bool reverse : {false, true}) {
        Navigator navigator;
        Navigation navigation;
        navigation.reverseZoom = reverse;
        navigator.setNavigation(navigation);
        Camera camera = started(Projection::Orthographic);
        const double before = camera.scale();
        navigator.wheel({400, 300}, 1.0);
        ASSERT_TRUE(navigator.flush(camera, kViewport, EmptyScene()));
        EXPECT_EQ(camera.scale() < before, !reverse);
    }
}

TEST(Navigator, ZoomToCursorKeepsThePointUnderTheCursor)
{
    for (const Projection projection : {Projection::Orthographic, Projection::Perspective}) {
        Navigator navigator;
        Camera camera = started(projection);
        const WallScene scene;
        const Pixel cursor{600, 150};
        const std::optional<Vec3> before = scene.pick(camera, kViewport, cursor, true);
        ASSERT_TRUE(before);
        navigator.wheel(cursor, 2.0);
        ASSERT_TRUE(navigator.flush(camera, kViewport, scene));
        const ScreenPoint after = camera.project(*before, kViewport);
        EXPECT_NEAR(after.x, cursor.x, 1.5);
        EXPECT_NEAR(after.y, cursor.y, 1.5);
    }
}

TEST(Navigator, OrbitTurnsAroundTheGravityPointAndPanShifts)
{
    Navigator navigator;
    Navigation navigation;
    navigation.preset = NavigationPreset::MiddleOrbitsCtrlPans;
    navigator.setNavigation(navigation);
    Camera camera = started(Projection::Orthographic);
    const double reach = distance(camera.center(), Vec3{});
    navigator.buttons({400, 300}, MiddleButton, NoModifier);
    navigator.move({500, 300}, MiddleButton, NoModifier);
    ASSERT_TRUE(navigator.flush(camera, kViewport, EmptyScene()));
    EXPECT_NEAR(distance(camera.center(), Vec3{}), reach, 1e-6);
    navigator.buttons({500, 300}, NoButton, NoModifier);

    const Vec3 center = camera.center();
    navigator.buttons({400, 300}, MiddleButton, Ctrl);
    navigator.move({450, 300}, MiddleButton, Ctrl);
    ASSERT_TRUE(navigator.flush(camera, kViewport, EmptyScene()));
    EXPECT_GT(distance(camera.center(), center), 1.0);
    EXPECT_TRUE(navigator.isGestureActive());
    navigator.reset();
    EXPECT_FALSE(navigator.isGestureActive());
}

TEST(Navigator, DefaultsToMiddlePanAndConstrainedShiftOrbitAroundTheCursor)
{
    const Navigation defaults;
    EXPECT_EQ(gestureFor(defaults.preset, MiddleButton, NoModifier), Gesture::Pan);
    EXPECT_EQ(gestureFor(defaults.preset, MiddleButton, Shift), Gesture::Orbit);
    EXPECT_TRUE(defaults.constrainedOrbit);
    EXPECT_TRUE(defaults.orbitAroundCursor);
}

TEST(Navigator, ConstrainedOrbitLevelsARolledView)
{
    constexpr double kRollDegrees = 30.0;
    constexpr double kLevelDegrees = 0.1;
    for (const Projection projection : {Projection::Orthographic, Projection::Perspective}) {
        Navigator navigator;
        Navigation navigation;
        navigation.preset = NavigationPreset::MiddleOrbitsCtrlPans;
        navigation.constrainedOrbit = true;
        navigation.orbitAroundCursor = true;
        navigator.setNavigation(navigation);
        Camera camera = started(projection);
        camera.transform(Motion::rotationAbout(camera.center(), camera.direction(), kRollDegrees * kPi / 180.0));
        ASSERT_GT(rollDegrees(camera), kRollDegrees - 1.0);
        const WallScene scene;
        const Pixel press{500, 250};
        const std::optional<Vec3> pivot = scene.pick(camera, kViewport, press, true);
        ASSERT_TRUE(pivot);
        navigator.buttons(press, MiddleButton, NoModifier);
        navigator.move({520, 240}, MiddleButton, NoModifier);
        ASSERT_TRUE(navigator.flush(camera, kViewport, scene));
        EXPECT_LT(rollDegrees(camera), kLevelDegrees);
        const ScreenPoint after = camera.project(*pivot, kViewport);
        EXPECT_NEAR(after.x, press.x, 1.0) << "pivot stays put on screen";
        EXPECT_NEAR(after.y, press.y, 1.0) << "pivot stays put on screen";
    }
}

TEST(Navigator, OneFingerOrbitsAroundTheGravityPoint)
{
    Navigator navigator;
    Navigation navigation;
    navigation.orbitAroundCursor = false;
    navigator.setNavigation(navigation);
    Camera camera = started(Projection::Orthographic);
    const Vec3 direction = camera.direction();
    const double reach = distance(camera.center(), Vec3{});
    navigator.touchDown(1, {400.0, 300.0});
    navigator.flush(camera, kViewport, EmptyScene());
    navigator.touchMove(1, {403.0, 301.0});
    navigator.flush(camera, kViewport, EmptyScene());
    EXPECT_LT(distance(camera.direction(), direction), 1e-12) << "small moves stay under the threshold";
    navigator.touchMove(1, {480.0, 300.0});
    ASSERT_TRUE(navigator.flush(camera, kViewport, EmptyScene()));
    EXPECT_GT(distance(camera.direction(), direction), 0.1);
    EXPECT_NEAR(distance(camera.center(), Vec3{}), reach, 1e-6);
    EXPECT_FALSE(navigator.touchUp(1)) << "a drag is no tap";
}

TEST(Navigator, TwoFingersPanAndPinchZooms)
{
    Navigator navigator;
    Camera camera = started(Projection::Orthographic);
    const Vec3 direction = camera.direction();
    navigator.touchDown(1, {300.0, 300.0});
    navigator.touchDown(2, {500.0, 300.0});
    navigator.flush(camera, kViewport, EmptyScene());

    const Vec3 center = camera.center();
    const double scale = camera.scale();
    navigator.touchMove(1, {340.0, 300.0});
    navigator.touchMove(2, {540.0, 300.0});
    ASSERT_TRUE(navigator.flush(camera, kViewport, EmptyScene()));
    EXPECT_GT(distance(camera.center(), center), 1.0);
    EXPECT_DOUBLE_EQ(camera.scale(), scale) << "same spread is a pure pan";
    EXPECT_LT(distance(camera.direction(), direction), 1e-12);

    navigator.touchMove(1, {240.0, 300.0});
    navigator.touchMove(2, {640.0, 300.0});
    ASSERT_TRUE(navigator.flush(camera, kViewport, EmptyScene()));
    EXPECT_LT(camera.scale(), scale * 0.9) << "spreading zooms in";
    const double spread = camera.scale();
    navigator.touchMove(1, {400.0, 300.0});
    navigator.touchMove(2, {480.0, 300.0});
    ASSERT_TRUE(navigator.flush(camera, kViewport, EmptyScene()));
    EXPECT_GT(camera.scale(), spread * 1.1) << "pinching zooms out";
    EXPECT_LT(distance(camera.direction(), direction), 1e-12) << "two fingers never orbit";
    EXPECT_FALSE(navigator.touchUp(2));
    EXPECT_FALSE(navigator.touchUp(1));
    EXPECT_EQ(navigator.touches(), 0U);
}

TEST(Navigator, TapReportsWhereTheFingerLifted)
{
    Navigator navigator;
    Camera camera = started(Projection::Orthographic);
    const Camera before = camera;
    navigator.touchDown(7, {210.4, 120.6});
    navigator.touchMove(7, {212.0, 121.0});
    navigator.flush(camera, kViewport, EmptyScene());
    const std::optional<Pixel> tap = navigator.touchUp(7);
    ASSERT_TRUE(tap);
    EXPECT_EQ(*tap, (Pixel{210, 120}));
    EXPECT_LT(distance(camera.direction(), before.direction()), 1e-12);
    EXPECT_EQ(camera.scale(), before.scale());

    navigator.touchDown(1, {100.0, 100.0});
    navigator.touchDown(2, {200.0, 100.0});
    navigator.touchUp(2);
    EXPECT_FALSE(navigator.touchUp(1)) << "a second finger ends the tap";
}

TEST(Navigator, TouchInputRejectsBadPointsAndCancels)
{
    Navigator navigator;
    navigator.touchDown(1, {std::numeric_limits<double>::quiet_NaN(), 10.0});
    navigator.touchDown(2, {-5.0, 10.0});
    EXPECT_EQ(navigator.touches(), 0U);
    navigator.touchDown(3, {10.0, 10.0});
    navigator.touchMove(3, {std::numeric_limits<double>::infinity(), 10.0});
    navigator.touchDown(3, {50.0, 50.0});
    EXPECT_EQ(navigator.touches(), 1U);
    navigator.touchCancel();
    EXPECT_EQ(navigator.touches(), 0U);
    EXPECT_FALSE(navigator.hasPending());
    EXPECT_FALSE(navigator.touchUp(3));
}

TEST(Navigator, TapLeavesNothingToApply)
{
    Navigator navigator;
    Camera camera = started(Projection::Orthographic);
    const WallScene scene;
    navigator.touchDown(1, {400.0, 300.0});
    EXPECT_FALSE(navigator.flush(camera, kViewport, scene)) << "a finger that lands starts no orbit";
    navigator.touchMove(1, {401.0, 301.0});
    EXPECT_FALSE(navigator.flush(camera, kViewport, scene));
    EXPECT_FALSE(navigator.orbitPivot());
    EXPECT_TRUE(navigator.touchUp(1));
    EXPECT_FALSE(navigator.flush(camera, kViewport, scene));
}

TEST(Navigator, TouchPivotLastsAsLongAsTheOneFingerOrbit)
{
    const std::pair<const char*, std::function<void(Navigator&)>> ends[] = {
        {"lift", [](Navigator& navigator) { navigator.touchUp(1); }},
        {"second finger", [](Navigator& navigator) { navigator.touchDown(2, {200.0, 200.0}); }},
        {"cancel", [](Navigator& navigator) { navigator.touchCancel(); }},
    };
    for (const auto& [name, end] : ends) {
        Navigator navigator;
        Camera camera = started(Projection::Orthographic);
        const WallScene scene;
        navigator.touchDown(1, {400.0, 300.0});
        navigator.touchMove(1, {440.0, 300.0});
        ASSERT_TRUE(navigator.flush(camera, kViewport, scene)) << name;
        EXPECT_TRUE(navigator.orbitPivot()) << name;
        end(navigator);
        navigator.flush(camera, kViewport, scene);
        EXPECT_FALSE(navigator.orbitPivot()) << name;
    }
}
