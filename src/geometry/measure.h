// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include <optional>
#include <string_view>
#include <vector>

namespace kalve137::geometry {

enum class MeasuredRow {
    Distance,
    CenterToCenter,
    ToCenter,
    Wall,
    Height,
    Closest,
    Gap,
    Angle,
    OtherAngle,
    DeltaX,
    DeltaY,
    DeltaZ,
    FirstDiameter,
    SecondDiameter,
    FirstRadius,
    SecondRadius,
    Diameter,
    Radius,
    Length,
    Depth,
    Area,
    CenterX,
    CenterY,
    CenterZ,
    X,
    Y,
    Z,
};

enum class MeasuredUnit { Length, Angle, Area, Coordinate };

enum class MeasuredThing { Vertex, Edge, Face, Circle, Hole, Cylinder };

enum class RowState { Measured, Absent, Failed };

struct MeasuredSpan {
    gp_Pnt from;
    gp_Pnt to;
};

struct MeasuredValue {
    MeasuredRow row;
    double value = 0.0;
    std::optional<MeasuredSpan> span;
    bool repeated = false;
};

struct Measured {
    std::vector<MeasuredThing> things;
    bool parallel = false;
    std::optional<MeasuredRow> main;
    std::vector<MeasuredValue> rows;
    std::vector<MeasuredRow> failed;
    bool allFailed = false;

    const MeasuredValue* find(MeasuredRow row) const;
    RowState stateOf(MeasuredRow row) const;
};

std::string_view toString(MeasuredRow row);
MeasuredUnit unitOf(MeasuredRow row);

Measured measure(const TopoDS_Shape& shape);
Measured measure(const TopoDS_Shape& a, const TopoDS_Shape& b);

struct BodyProperties {
    std::optional<double> volume;
    double area = 0.0;
    std::optional<gp_Pnt> centerOfMass;
    gp_Pnt boxMin;
    gp_Pnt boxMax;
};

BodyProperties properties(const TopoDS_Shape& shape);

} // namespace kalve137::geometry
