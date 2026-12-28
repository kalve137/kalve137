// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kalve137::sketch {

struct Vec2 {
    double x = 0.0;
    double y = 0.0;

    bool operator==(const Vec2&) const = default;
};

inline Vec2 operator+(Vec2 a, Vec2 b)
{
    return {a.x + b.x, a.y + b.y};
}
inline Vec2 operator-(Vec2 a, Vec2 b)
{
    return {a.x - b.x, a.y - b.y};
}
inline Vec2 operator*(Vec2 a, double s)
{
    return {a.x * s, a.y * s};
}

inline double dot(Vec2 a, Vec2 b)
{
    return (a.x * b.x) + (a.y * b.y);
}

inline double cross(Vec2 a, Vec2 b)
{
    return (a.x * b.y) - (a.y * b.x);
}

inline double length(Vec2 a)
{
    return std::hypot(a.x, a.y);
}

inline Vec2 unit(Vec2 a)
{
    constexpr double kZeroLength = 1e-12;
    const double l = length(a);
    return l > kZeroLength ? a * (1.0 / l) : Vec2{1.0, 0.0};
}

inline Vec2 leftOf(Vec2 a)
{
    return {-a.y, a.x};
}

double distance(Vec2 a, Vec2 b);

using Id = int;

inline constexpr Id kOriginId = 1;

struct Point {
    Vec2 pos;
    bool fixed = false;
    bool projected = false;

    bool operator==(const Point&) const = default;
};

enum class CurveKind {
    Line,
    Circle,
    Arc,
};

struct Curve {
    CurveKind kind = CurveKind::Line;
    std::vector<Id> points;
    double radius = 0.0;
    bool construction = false;
    bool fixed = false;
    bool projected = false;

    bool operator==(const Curve&) const = default;
};

enum class ConstraintKind {
    Coincident,
    Horizontal,
    Vertical,
    Parallel,
    Perpendicular,
    Tangent,
    Equal,
    PointOnCurve,
    Midpoint,
    Distance,
    HorizontalDistance,
    VerticalDistance,
    Radius,
    Diameter,
    Angle,
    Symmetric,
    Offset,
};

std::string_view toString(ConstraintKind kind);
std::optional<ConstraintKind> constraintKindFromString(std::string_view name);
std::string_view toString(CurveKind kind);
std::optional<CurveKind> curveKindFromString(std::string_view name);

bool isDimension(ConstraintKind kind);

struct OffsetJoint {
    Id point = 0;
    bool tangent = false;

    bool operator==(const OffsetJoint&) const = default;
};

struct Constraint {
    ConstraintKind kind = ConstraintKind::Coincident;
    std::vector<Id> refs;
    double value = 0.0;
    std::optional<Vec2> labelOffset;
    std::vector<int> sides;
    std::vector<OffsetJoint> joints;
    std::string expression;

    bool operator==(const Constraint&) const = default;
};

struct OffsetPair {
    Id source = 0;
    Id offset = 0;
    int side = 1;
};

class Sketch;

std::vector<OffsetPair> offsetPairs(const Constraint& constraint);
Constraint offsetConstraint(const std::vector<OffsetPair>& pairs, double distance,
                            std::vector<OffsetJoint> joints = {});
std::vector<Id> offsetJointPoints(const Sketch& sketch, const std::vector<OffsetPair>& pairs);

class Sketch {
public:
    Sketch();

    Id addPoint(Vec2 pos, bool fixed = false);
    Id addLine(Id start, Id end, bool construction = false);
    Id addCircle(Id center, double radius, bool construction = false);
    Id addArc(Id center, Id start, Id end, bool construction = false);
    Id addConstraint(ConstraintKind kind, std::vector<Id> refs, double value = 0.0);

    void remove(Id id);
    void dropOffsetPairs(Id curve);

    void insertPoint(Id id, Point point);
    void insertCurve(Id id, Curve curve);
    void insertConstraint(Id id, Constraint constraint);

    const std::map<Id, Point>& points() const { return m_points; }
    const std::map<Id, Curve>& curves() const { return m_curves; }
    const std::map<Id, Constraint>& constraints() const { return m_constraints; }

    const Point* point(Id id) const;
    Point* point(Id id);
    const Curve* curve(Id id) const;
    Curve* curve(Id id);
    const Constraint* constraint(Id id) const;
    Constraint* constraint(Id id);

    bool isPoint(Id id) const { return m_points.contains(id); }
    bool isCurve(Id id) const { return m_curves.contains(id); }

    std::vector<Id> curvesUsing(Id point) const;
    std::optional<Vec2> midpoint(Id line) const;

    Id nextId() const { return m_nextId; }
    void raiseNextId(Id next);

    bool operator==(const Sketch&) const = default;

private:
    Id takeId();
    void dropUnusedPoints(const std::vector<Id>& candidates);

    std::map<Id, Point> m_points;
    std::map<Id, Curve> m_curves;
    std::map<Id, Constraint> m_constraints;
    Id m_nextId = kOriginId + 1;
};

std::optional<std::string> validate(const Sketch& sketch);

} // namespace kalve137::sketch
