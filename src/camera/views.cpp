// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-FileCopyrightText: 1999-2014 OPEN CASCADE SAS
// SPDX-License-Identifier: GPL-3.0-or-later AND LGPL-2.1-only WITH OCCT-exception-1.0

#include "camera/views.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace kalve137::camera {

namespace {

constexpr double kMinAxisAlignment = 0.9999;
constexpr double kMinLevelReach = 1e-9;
constexpr double kMinLevelTurn = 1e-12;
constexpr double kSameDirection = 1e-12;
constexpr double kEdgeSlack = 1e-9;
constexpr Vec3 kX{1.0, 0.0, 0.0};
constexpr Vec3 kY{0.0, 1.0, 0.0};
constexpr Vec3 kZ{0.0, 0.0, 1.0};

bool isAxisAligned(const Vec3& direction)
{
    return std::max({std::abs(direction.x), std::abs(direction.y), std::abs(direction.z)}) >= kMinAxisAlignment;
}

Vec3 nearestAxis(const Vec3& direction)
{
    const double x = std::abs(direction.x);
    const double y = std::abs(direction.y);
    const double z = std::abs(direction.z);
    if (x >= y && x >= z) {
        return {std::copysign(1.0, direction.x), 0.0, 0.0};
    }
    if (y >= z) {
        return {0.0, std::copysign(1.0, direction.y), 0.0};
    }
    return {0.0, 0.0, std::copysign(1.0, direction.z)};
}

Vec3 defaultUp(const Vec3& back)
{
    const Vec3 hint = std::abs(back.z) >= kMinAxisAlignment ? Vec3{0.0, back.z, 0.0} : kZ;
    return normalized(hint - back * dot(hint, back));
}

std::array<Vec3, 5> edgePlanes(const Camera& camera)
{
    const Vec3 ahead = normalized(camera.direction());
    const Vec3 up = camera.orthogonalizedUp();
    const Vec3 right = cross(ahead, up);
    const Vec3 size = camera.viewDimensions(1.0) * 0.5;
    const auto edge = [&](const Vec3& across, double reach) {
        return camera.isOrthographic() ? across / reach : (across / reach) - ahead;
    };
    return {edge(right, size.x), edge(-right, size.x), edge(up, size.y), edge(-up, size.y),
            camera.isOrthographic() ? Vec3{} : -ahead};
}

double pastEdge(const Camera& camera, const Vec3& plane, const Vec3& point)
{
    return dot(plane, point - camera.eye()) - (camera.isOrthographic() ? 1.0 : 0.0);
}

} // namespace

void orient(Camera& camera, const Vec3& back, const Vec3& up)
{
    const Vec3 origin = camera.worldToView({});
    const double reach = length(camera.eye());
    camera.setEyeAndCenter(back * reach, {});
    camera.setDirectionFromEye(-back);
    camera.setUp(up);
    camera.orthogonalizeUp();
    const Vec3 size = camera.viewDimensions();
    camera.translateInView(-origin.x, -origin.y);
    camera.scaleTo(size.x, size.y);
}

void homeView(Camera& camera)
{
    orient(camera, normalized(Vec3{1.0, -1.0, 1.0}), kZ);
}

void standardView(Camera& camera, StandardView view)
{
    switch (view) {
    case StandardView::Front:
        orient(camera, -kY, kZ);
        return;
    case StandardView::Back:
        orient(camera, kY, kZ);
        return;
    case StandardView::Left:
        orient(camera, -kX, kZ);
        return;
    case StandardView::Right:
        orient(camera, kX, kZ);
        return;
    case StandardView::Top:
        orient(camera, kZ, kY);
        return;
    case StandardView::Bottom:
        orient(camera, -kZ, -kY);
        return;
    }
}

void lookAt(Camera& camera, const Vec3& normal, const Vec3& yDirection)
{
    camera.setDirection(-normal);
    camera.setUp(yDirection);
}

void faceDirection(Camera& camera, const Vec3& back)
{
    if (!isFinite(back) || length(back) <= 0.0) {
        return;
    }
    const Vec3 toward = normalized(back);
    const Vec3 upright = defaultUp(toward);
    const Vec3 side = cross(toward, upright);
    const Vec3 current = camera.orthogonalizedUp();
    Vec3 best = upright;
    if (angle(camera.direction(), -toward) > kSameDirection) {
        for (const Vec3& up : {-side, -upright, side}) {
            if (angle(up, current) < angle(best, current) - kSameDirection) {
                best = up;
            }
        }
    }
    camera.setDirection(-toward);
    camera.setUp(best);
}

bool facesStandardView(const Camera& camera)
{
    return isAxisAligned(camera.direction()) && isAxisAligned(camera.up());
}

void turn(Camera& camera, ViewTurn way)
{
    const Vec3 direction = nearestAxis(camera.direction());
    const Vec3 up = nearestAxis(camera.up());
    const Vec3 right = cross(direction, up);
    Vec3 newDirection = direction;
    Vec3 newUp = up;
    switch (way) {
    case ViewTurn::Up:
        newDirection = -up;
        newUp = direction;
        break;
    case ViewTurn::Down:
        newDirection = up;
        newUp = -direction;
        break;
    case ViewTurn::Left:
        newDirection = right;
        break;
    case ViewTurn::Right:
        newDirection = -right;
        break;
    case ViewTurn::RollClockwise:
        newUp = -right;
        break;
    case ViewTurn::RollCounterclockwise:
        newUp = right;
        break;
    }
    const Vec3 center = camera.center();
    camera.setEyeAndCenter(center - newDirection * camera.distance(), center);
    camera.setUp(newUp);
}

bool level(Camera& camera, const Vec3& pivot)
{
    const Vec3 direction = camera.direction();
    const Vec3 flat = kZ - direction * dot(kZ, direction);
    if (!isFinite(pivot) || length(flat) < kMinLevelReach) {
        return false;
    }
    const Vec3 target = normalized(flat);
    const Vec3 up = camera.orthogonalizedUp();
    const double radians = std::atan2(dot(cross(up, target), direction), dot(up, target));
    if (std::abs(radians) < kMinLevelTurn) {
        return false;
    }
    camera.transform(Motion::rotationAbout(pivot, direction, radians));
    camera.setUp(target);
    return true;
}

bool centerAtDepthOf(Camera& camera, const Vec3& point)
{
    const double depth = dot(point - camera.eye(), camera.direction());
    if (!camera.isOrthographic() && depth <= 0.0) {
        return false;
    }
    const Vec3 middle = camera.eye() + camera.direction() * depth;
    const Vec3 eye = camera.isOrthographic() ? middle - camera.direction() * camera.distance() : camera.eye();
    return camera.setEyeAndCenter(eye, middle);
}

bool showsAll(const Camera& camera, const std::optional<Box>& bounds)
{
    if (!bounds) {
        return true;
    }
    const std::array<Vec3, 8> corners = bounds->corners();
    return std::ranges::all_of(edgePlanes(camera), [&](const Vec3& plane) {
        return std::ranges::all_of(corners,
                                   [&](const Vec3& corner) { return pastEdge(camera, plane, corner) <= kEdgeSlack; });
    });
}

bool showsAny(const Camera& camera, const std::optional<Box>& bounds)
{
    if (!bounds) {
        return false;
    }
    const std::array<Vec3, 8> corners = bounds->corners();
    return std::ranges::all_of(edgePlanes(camera), [&](const Vec3& plane) {
        return std::ranges::any_of(corners,
                                   [&](const Vec3& corner) { return pastEdge(camera, plane, corner) <= kEdgeSlack; });
    });
}

bool fit(Camera& camera, const std::optional<Box>& bounds)
{
    if (!bounds) {
        return false;
    }
    Camera fitted = camera;
    if (!fitted.fit(*bounds, kFitMargin) || !fitted.isUsable()) {
        return false;
    }
    camera = fitted;
    return true;
}

bool fitAround(Camera& camera, double halfSize)
{
    if (!std::isfinite(halfSize) || halfSize <= 0.0) {
        return false;
    }
    return fit(camera, Box{{-halfSize, -halfSize, -halfSize}, {halfSize, halfSize, halfSize}});
}

} // namespace kalve137::camera
