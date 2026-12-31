// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "sketch/sketch.h"

#include <optional>
#include <utility>
#include <vector>

namespace kalve137::sketch {

inline constexpr double kSmallestAngle = 0.001;
inline constexpr double kLargestAngle = 180.0 - kSmallestAngle;

bool holdsAngle(double degrees);

struct AngleOpening {
    Vec2 corner;
    Vec2 first;
    Vec2 second;
    double reach = 0.0;
    std::vector<int> sides;

    double degrees() const;
};

std::optional<AngleOpening> angleOpening(const Sketch& sketch, const Constraint& constraint);
std::optional<AngleOpening> angleOpeningAt(const Sketch& sketch, const Constraint& constraint, Vec2 at);
std::optional<std::pair<Vec2, Vec2>> measuredPoints(const Sketch& sketch, const Constraint& constraint);
std::optional<Vec2> dimensionAnchor(const Sketch& sketch, const Constraint& constraint);
std::optional<Vec2> labelPosition(const Sketch& sketch, const Constraint& constraint);
std::optional<Vec2> lineCorner(Vec2 firstFrom, Vec2 firstTo, Vec2 secondFrom, Vec2 secondTo);
ConstraintKind pointDistanceKind(Vec2 a, Vec2 b, Vec2 cursor);

} // namespace kalve137::sketch
