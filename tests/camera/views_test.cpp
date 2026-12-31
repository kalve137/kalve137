// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "occt_compare.h"

#include "camera/transition.h"
#include "camera/views.h"
#include "viewer/camera_sync.h"
#include "viewer/view_turn.h"

#include <gtest/gtest.h>

#include <Bnd_Box.hxx>
#include <Graphic3d_Camera.hxx>
#include <gp.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax3.hxx>
#include <gp_Dir.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

using namespace kalve137;
using camera::Camera;
using camera::Projection;
using camera::StandardView;
using camera::Vec3;
using camera::ViewTurn;
using test::expectSame;
using test::toDir;

namespace {

constexpr double kTolerance = 1e-9;

Camera placed(Projection projection)
{
    Camera camera;
    camera.setProjectionType(projection);
    camera.setEyeAndCenter({120.0, -340.0, 260.0}, {10.0, 20.0, -5.0});
    camera.setUp({0.0, 0.0, 1.0});
    camera.setScale(300.0);
    camera.setAspect(1.6);
    camera.setZRange(5.0, 2000.0);
    return camera;
}

Handle(Graphic3d_Camera) toOcct(const Camera& camera)
{
    Handle(Graphic3d_Camera) result = new Graphic3d_Camera();
    viewer::applyCamera(camera, *result);
    return result;
}

void occtScale(Graphic3d_Camera& camera, double width, double height)
{
    const double aspect = camera.Aspect();
    camera.SetScale(aspect > 1.0 ? std::max(width / aspect, height) : std::max(width, height * aspect));
}

void occtOrient(Graphic3d_Camera& camera, const gp_Dir& back, const gp_Dir& up)
{
    const gp_Pnt origin = camera.ConvertWorld2View(gp::Origin());
    const double reach = camera.Eye().Distance(gp::Origin());
    camera.SetEyeAndCenter(gp_Pnt(back.XYZ() * reach), gp::Origin());
    camera.SetDirectionFromEye(back.Reversed());
    camera.SetUp(up);
    camera.OrthogonalizeUp();
    const gp_Pnt size = camera.ViewDimensions();
    const gp_Ax3 frame(camera.Center(), camera.Direction().Reversed(), camera.Direction() ^ camera.Up());
    gp_Trsf pan;
    pan.SetTranslation(gp_Vec(frame.XDirection()) * -origin.X() + gp_Vec(frame.YDirection()) * -origin.Y());
    camera.Transform(pan);
    occtScale(camera, size.X(), size.Y());
}

} // namespace

TEST(Views, StandardViewsMatchTheViewCubeOrientations)
{
    const std::vector<std::pair<StandardView, std::pair<gp_Dir, gp_Dir>>> views{
        {StandardView::Front, {gp::DY().Reversed(), gp::DZ()}},
        {StandardView::Back, {gp::DY(), gp::DZ()}},
        {StandardView::Left, {gp::DX().Reversed(), gp::DZ()}},
        {StandardView::Right, {gp::DX(), gp::DZ()}},
        {StandardView::Top, {gp::DZ(), gp::DY()}},
        {StandardView::Bottom, {gp::DZ().Reversed(), gp::DY().Reversed()}},
    };
    for (const Projection projection : {Projection::Perspective, Projection::Orthographic}) {
        for (const auto& [view, axes] : views) {
            Camera ours = placed(projection);
            const Handle(Graphic3d_Camera) theirs = toOcct(ours);
            camera::standardView(ours, view);
            occtOrient(*theirs, axes.first, axes.second);
            expectSame(ours, *theirs, kTolerance);
        }
        Camera ours = placed(projection);
        const Handle(Graphic3d_Camera) theirs = toOcct(ours);
        camera::homeView(ours);
        occtOrient(*theirs, gp_Dir(1.0, -1.0, 1.0), gp::DZ());
        expectSame(ours, *theirs, kTolerance);
    }
}

TEST(Views, OrientKeepsTheOriginOnScreen)
{
    Camera camera = placed(Projection::Orthographic);
    const Vec3 before = camera.worldToView({});
    camera::standardView(camera, StandardView::Top);
    const Vec3 after = camera.worldToView({});
    EXPECT_NEAR(after.x, before.x, 1e-9);
    EXPECT_NEAR(after.y, before.y, 1e-9);
}

TEST(Views, FacesACubeDirectionWithTheUpTheOldViewPicks)
{
    const std::vector<Vec3> ups{{0.0, 0.0, 1.0}, {0.3, 0.2, -1.0}, {1.0, 0.4, 0.1}, {-1.0, 0.1, 0.2}, {0.2, -1.0, 0.5}};
    for (const Projection projection : {Projection::Perspective, Projection::Orthographic}) {
        for (const Vec3& up : ups) {
            for (int place = 0; place < 27; ++place) {
                const int layer = place / 9;
                const int row = (place / 3) % 3;
                const int column = place % 3;
                const Vec3 toward{layer - 1.0, row - 1.0, column - 1.0};
                if (toward == Vec3{}) {
                    continue;
                }
                Camera ours = placed(projection);
                ours.setUp(up);
                ours.orthogonalizeUp();
                const Camera before = ours;
                camera::faceDirection(ours, toward);

                const gp_Dir back = toDir(toward);
                const bool polar = toward.x == 0.0 && toward.y == 0.0;
                const gp_Dir hint = polar ? gp_Dir(0.0, toward.z, 0.0) : gp::DZ();
                const gp_Dir upright = back.Crossed(hint.Crossed(back));
                const gp_Ax1 ahead(gp::Origin(), back.Reversed());
                gp_Dir best = upright;
                for (const double quarter : {1.0, 2.0, 3.0}) {
                    const gp_Dir turned = upright.Rotated(ahead, quarter * std::numbers::pi / 2.0);
                    if (turned.Angle(toDir(before.up())) < best.Angle(toDir(before.up())) - 1e-9) {
                        best = turned;
                    }
                }
                test::expectNear(ours.direction(), back.Reversed().XYZ(), kTolerance);
                test::expectNear(ours.up(), best.XYZ(), kTolerance);
                EXPECT_LT(camera::distance(ours.center(), before.center()), 1e-9);
                EXPECT_NEAR(ours.scale(), before.scale(), 1e-9);
            }
        }
    }
}

TEST(Views, FacingTheSameDirectionAgainResetsTheUp)
{
    Camera camera = placed(Projection::Orthographic);
    camera.setUp({1.0, 0.0, 0.0});
    camera::faceDirection(camera, {0.0, 0.0, 1.0});
    EXPECT_LT(camera::distance(camera.up(), {1.0, 0.0, 0.0}), kTolerance);
    camera::faceDirection(camera, {0.0, 0.0, 1.0});
    EXPECT_LT(camera::distance(camera.up(), {0.0, 1.0, 0.0}), kTolerance);
    const Camera before = camera;
    camera::faceDirection(camera, {});
    camera::faceDirection(camera, {std::numeric_limits<double>::quiet_NaN(), 0.0, 1.0});
    EXPECT_EQ(camera.direction(), before.direction());
    EXPECT_EQ(camera.up(), before.up());
}

TEST(Views, TellsWhetherTheDesignIsInView)
{
    const camera::Box box{{-50.0, -20.0, -10.0}, {50.0, 20.0, 10.0}};
    for (const Projection projection : {Projection::Perspective, Projection::Orthographic}) {
        Camera camera = placed(projection);
        EXPECT_TRUE(camera::showsAll(camera, std::nullopt));
        EXPECT_FALSE(camera::showsAny(camera, std::nullopt));
        ASSERT_TRUE(camera::fit(camera, box));
        EXPECT_TRUE(camera::showsAll(camera, box));
        EXPECT_TRUE(camera::showsAny(camera, box));

        Camera close = camera;
        close.setScale(camera.scale() / 4.0);
        EXPECT_FALSE(camera::showsAll(close, box));
        EXPECT_TRUE(camera::showsAny(close, box));

        Camera aside = camera;
        aside.translateInView(camera.viewDimensions().x * 2.0, 0.0);
        EXPECT_FALSE(camera::showsAll(aside, box));
        EXPECT_FALSE(camera::showsAny(aside, box));
    }
    Camera past = placed(Projection::Perspective);
    ASSERT_TRUE(camera::fit(past, box));
    past.setEyeAndCenter(past.eye() + past.direction() * 1000.0, past.center() + past.direction() * 1000.0);
    EXPECT_FALSE(camera::showsAll(past, box));
    EXPECT_FALSE(camera::showsAny(past, box));
}

TEST(Views, LooksAtAPlaneLikeTheOldView)
{
    Camera ours = placed(Projection::Orthographic);
    const Handle(Graphic3d_Camera) theirs = toOcct(ours);
    const Vec3 normal = camera::normalized(Vec3{0.0, -1.0, 1.0});
    const Vec3 yDirection = camera::normalized(Vec3{0.0, 1.0, 1.0});
    camera::lookAt(ours, normal, yDirection);
    theirs->SetDirection(toDir(normal).Reversed());
    theirs->SetUp(toDir(yDirection));
    expectSame(ours, *theirs, kTolerance);
}

TEST(Views, TurnsLikeTheViewer)
{
    for (const ViewTurn way : {ViewTurn::Up, ViewTurn::Down, ViewTurn::Left, ViewTurn::Right, ViewTurn::RollClockwise,
                               ViewTurn::RollCounterclockwise}) {
        Camera ours = placed(Projection::Orthographic);
        camera::standardView(ours, StandardView::Front);
        const Handle(Graphic3d_Camera) theirs = toOcct(ours);
        ASSERT_TRUE(camera::facesStandardView(ours));
        ASSERT_TRUE(viewer::facesStandardView(*theirs));
        camera::turn(ours, way);
        viewer::turn(*theirs, way);
        expectSame(ours, *theirs, kTolerance);
    }
    const Camera isometric = [] {
        Camera camera = placed(Projection::Orthographic);
        camera::homeView(camera);
        return camera;
    }();
    EXPECT_FALSE(camera::facesStandardView(isometric));
    EXPECT_FALSE(viewer::facesStandardView(*toOcct(isometric)));
}

TEST(Views, FitAroundAndFitNeedFiniteBounds)
{
    Camera camera = placed(Projection::Orthographic);
    const Camera start = camera;
    EXPECT_FALSE(camera::fit(camera, std::nullopt));
    EXPECT_FALSE(camera::fitAround(camera, std::numeric_limits<double>::quiet_NaN()));
    EXPECT_FALSE(camera::fitAround(camera, 0.0));
    EXPECT_EQ(camera.eye(), start.eye());
    EXPECT_EQ(camera.scale(), start.scale());
    EXPECT_TRUE(camera::fitAround(camera, 100.0));
    EXPECT_NE(camera.scale(), start.scale());
}

TEST(Transition, MatchesTheOldViewAnimationAlongTheWay)
{
    std::vector<std::pair<Camera, Camera>> moves;
    {
        Camera start = placed(Projection::Orthographic);
        camera::homeView(start);
        Camera end = start;
        camera::standardView(end, StandardView::Front);
        camera::fitAround(end, 50.0);
        moves.emplace_back(start, end);
    }
    {
        Camera start = placed(Projection::Orthographic);
        camera::standardView(start, StandardView::Front);
        Camera end = start;
        camera::standardView(end, StandardView::Back);
        moves.emplace_back(start, end);
    }
    {
        Camera start = placed(Projection::Perspective);
        Camera end = start;
        end.setEyeAndCenter({-80.0, 200.0, 150.0}, {30.0, 0.0, 10.0});
        end.setUp({0.0, 0.3, 1.0});
        end.orthogonalizeUp();
        moves.emplace_back(start, end);
    }
    {
        Camera start = placed(Projection::Orthographic);
        camera::standardView(start, StandardView::Top);
        Camera end = start;
        camera::turn(end, ViewTurn::RollClockwise);
        moves.emplace_back(start, end);
    }
    for (const auto& [start, end] : moves) {
        const camera::Transition transition(start, end);
        const Handle(Graphic3d_Camera) occtStart = toOcct(start);
        const Handle(Graphic3d_Camera) occtEnd = toOcct(end);
        for (const double t : {0.0, 0.25, 0.5, 0.75, 1.0}) {
            Handle(Graphic3d_Camera) theirs = new Graphic3d_Camera();
            Graphic3d_Camera::Interpolate(occtStart, occtEnd, t, theirs);
            expectSame(transition.at(t * camera::kTransitionSeconds), *theirs, kTolerance);
        }
    }
}

TEST(Transition, EndsOnTheTargetAndCopesWithBadTime)
{
    const Camera start = placed(Projection::Orthographic);
    Camera end = start;
    camera::standardView(end, StandardView::Right);
    const camera::Transition transition(start, end);
    EXPECT_TRUE(transition.isDone(camera::kTransitionSeconds));
    EXPECT_EQ(transition.at(10.0).eye(), end.eye());
    EXPECT_EQ(transition.at(std::numeric_limits<double>::quiet_NaN()).eye(), end.eye());
    EXPECT_EQ(transition.at(-1.0).eye(), start.eye());
    const camera::Transition instant(start, end, 0.0);
    EXPECT_EQ(instant.at(0.0).eye(), end.eye());
}

TEST(CameraViews, CenterMovesToTheDepthOfAPointWithoutChangingThePicture)
{
    for (const Projection projection : {Projection::Orthographic, Projection::Perspective}) {
        const Camera before = placed(projection);
        Camera camera = before;
        const Vec3 point = before.center() + before.direction() * -90.0 + before.up() * 25.0;
        ASSERT_TRUE(camera::centerAtDepthOf(camera, point));
        EXPECT_NEAR(dot(camera.center() - point, before.direction()), 0.0, kTolerance);
        EXPECT_LT(distance(camera.direction(), before.direction()), kTolerance);
        for (const Vec3& seen : {point, Vec3{0.0, 0.0, 0.0}, Vec3{40.0, -20.0, 15.0}}) {
            const Vec3 was = before.project(seen);
            const Vec3 is = camera.project(seen);
            EXPECT_NEAR(is.x, was.x, kTolerance);
            EXPECT_NEAR(is.y, was.y, kTolerance);
        }
    }
    Camera behind = placed(Projection::Perspective);
    const Vec3 center = behind.center();
    EXPECT_FALSE(camera::centerAtDepthOf(behind, behind.eye() - behind.direction() * 10.0));
    EXPECT_LT(distance(behind.center(), center), kTolerance);
}
