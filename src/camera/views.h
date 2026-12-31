// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "camera/camera.h"
#include "camera/navigation.h"

#include <optional>

namespace kalve137::camera {

inline constexpr double kFitMargin = 0.3;

void orient(Camera& camera, const Vec3& back, const Vec3& up);

void homeView(Camera& camera);
void standardView(Camera& camera, StandardView view);
void lookAt(Camera& camera, const Vec3& normal, const Vec3& yDirection);
void faceDirection(Camera& camera, const Vec3& back);

bool facesStandardView(const Camera& camera);
void turn(Camera& camera, ViewTurn way);
bool level(Camera& camera, const Vec3& pivot);

bool centerAtDepthOf(Camera& camera, const Vec3& point);

bool showsAll(const Camera& camera, const std::optional<Box>& bounds);
bool showsAny(const Camera& camera, const std::optional<Box>& bounds);

bool fit(Camera& camera, const std::optional<Box>& bounds);
bool fitAround(Camera& camera, double halfSize);

} // namespace kalve137::camera
