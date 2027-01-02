// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace kalve137::geometry {

enum class MeasuredRow {
    Distance,
    CenterToCenter,
    ToCenter,
    SmallestClearance,
    DiameterDifference,
    Wall,
    Step,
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

struct MeasuredPick {
    TopoDS_Shape shape;
    TopoDS_Shape body;
};

class OwnPicks {
public:
    explicit OwnPicks(const MeasuredPick& pick);
    OwnPicks(const MeasuredPick& a, const MeasuredPick& b);

    const std::vector<MeasuredPick>& picks() const { return m_picks; }

private:
    std::vector<MeasuredPick> m_picks;
};

struct StraightSpan {
    gp_Pnt from;
    gp_Pnt to;
};

struct MeasuredValue {
    MeasuredRow row;
    double value = 0.0;
    std::optional<StraightSpan> span;
    bool repeated = false;
};

struct Measured {
    std::vector<MeasuredThing> things;
    bool parallel = false;
    bool toAxis = false;
    std::optional<MeasuredRow> main;
    std::vector<MeasuredValue> rows;
    std::vector<MeasuredRow> failed;
    bool allFailed = false;

    const MeasuredValue* find(MeasuredRow row) const;
    RowState stateOf(MeasuredRow row) const;
};

std::string_view toString(MeasuredRow row);
MeasuredUnit unitOf(MeasuredRow row);
bool isDelta(MeasuredRow row);

Measured measure(const MeasuredPick& pick);
Measured measure(const MeasuredPick& a, const MeasuredPick& b);
std::optional<Measured> measureUnless(const std::function<bool()>& stopped, const MeasuredPick& a,
                                      const MeasuredPick& b);
std::optional<Measured> measureUnless(const std::function<bool()>& stopped, const OwnPicks& own);

struct BodyProperties {
    std::optional<double> volume;
    double area = 0.0;
    std::optional<gp_Pnt> centerOfMass;
    gp_Pnt boxMin;
    gp_Pnt boxMax;
};

BodyProperties properties(const TopoDS_Shape& shape);
std::optional<BodyProperties> propertiesUnless(const std::function<bool()>& stopped, const TopoDS_Shape& shape);

} // namespace kalve137::geometry
