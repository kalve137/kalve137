// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/measure.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>
#include <gp_Vec.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <future>
#include <limits>
#include <numbers>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace kalve137::geometry;
using Row = MeasuredRow;

constexpr double kNear = 1e-6;

std::vector<TopoDS_Shape> partsOf(const TopoDS_Shape& shape, TopAbs_ShapeEnum kind)
{
    std::vector<TopoDS_Shape> parts;
    for (TopExp_Explorer it(shape, kind); it.More(); it.Next()) {
        parts.push_back(it.Current());
    }
    return parts;
}

TopoDS_Shape bar(const std::vector<std::pair<double, double>>& outline, double depth)
{
    BRepBuilderAPI_MakePolygon polygon;
    for (const auto& [x, z] : outline) {
        polygon.Add(gp_Pnt(x, 0.0, z));
    }
    polygon.Close();
    return BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(polygon.Wire()), gp_Vec(0.0, depth, 0.0));
}

TopoDS_Shape faceAt(const TopoDS_Shape& shape, const gp_Pnt& point)
{
    const std::optional<TopoDS_Face> face = findFace(shape, point, 1e-4);
    EXPECT_TRUE(face);
    return face.value_or(TopoDS_Face());
}

TopoDS_Shape edgeAt(const TopoDS_Shape& shape, const gp_Pnt& point)
{
    const std::optional<TopoDS_Edge> edge = findEdge(shape, point, 1e-4);
    EXPECT_TRUE(edge);
    return edge.value_or(TopoDS_Edge());
}

TopoDS_Shape vertexAt(const gp_Pnt& point)
{
    return BRepBuilderAPI_MakeVertex(point).Vertex();
}

TopoDS_Shape arc(const gp_Pnt& center, double radius, double from, double to)
{
    return BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(center, gp_Dir(0, 0, 1), gp_Dir(1, 0, 0)), radius), from, to).Edge();
}

double valueOf(const Measured& m, Row row)
{
    const MeasuredValue* found = m.find(row);
    return found != nullptr ? found->value : std::numeric_limits<double>::quiet_NaN();
}

void expectMain(const Measured& m, Row row, double value)
{
    ASSERT_TRUE(m.main);
    EXPECT_EQ(toString(*m.main), toString(row));
    EXPECT_NEAR(valueOf(m, row), value, kNear);
}

void expectAngle(const Measured& m, double angle)
{
    expectMain(m, Row::Angle, angle);
    EXPECT_NEAR(valueOf(m, Row::OtherAngle), 180.0 - angle, kNear);
}

TopoDS_Shape stairs()
{
    return bar({{0, 0}, {30, 0}, {30, 2}, {20, 2}, {20, 8}, {10, 8}, {10, 12}, {0, 12}}, 20.0);
}

TopoDS_Shape steppedPlate()
{
    const TopoDS_Shape plate = bar({{0, 0}, {40, 0}, {40, 4}, {20, 4}, {20, 10}, {0, 10}}, 20.0);
    return cut(cut(plate, makeCylinder(gp_Pnt(10, 10, 0), 2.5, 10.0)), makeCylinder(gp_Pnt(30, 10, 0), 3.0, 10.0));
}

TEST(Measure, BoxFacesDistanceAndAngle)
{
    const TopoDS_Shape box = makeBox(10.0, 20.0, 30.0);
    const std::vector<TopoDS_Shape> faces = partsOf(box, TopAbs_FACE);
    ASSERT_EQ(faces.size(), 6U);
    const Measured opposite = measure(faces[0], faces[1]);
    expectMain(opposite, Row::Distance, 10.0);
    EXPECT_TRUE(opposite.parallel);
    ASSERT_NE(opposite.find(Row::Closest), nullptr);
    EXPECT_TRUE(opposite.find(Row::Closest)->repeated);
    EXPECT_EQ(opposite.stateOf(Row::Angle), RowState::Absent);

    expectAngle(measure(faces[0], faces[2]), 90.0);
    expectMain(measure(faces[4]), Row::Area, 200.0);
}

TEST(Measure, StairFacesMeasureBetweenTheirPlanes)
{
    const TopoDS_Shape shape = stairs();
    const Measured m = measure(faceAt(shape, {5, 10, 12}), faceAt(shape, {25, 10, 2}));
    expectMain(m, Row::Distance, 10.0);
    const MeasuredValue* closest = m.find(Row::Closest);
    ASSERT_NE(closest, nullptr);
    EXPECT_NEAR(closest->value, std::hypot(10.0, 10.0), kNear);
    EXPECT_FALSE(closest->repeated);
    const MeasuredSpan& span = *m.find(Row::Distance)->span;
    EXPECT_NEAR(span.from.Z(), 12.0, kNear);
    EXPECT_NEAR(span.to.Z(), 2.0, kNear);
    EXPECT_NEAR(gp_Vec(span.from, span.to).Magnitude(), std::abs(span.to.Z() - span.from.Z()), kNear);

    const Measured edges = measure(edgeAt(shape, {0, 10, 12}), edgeAt(shape, {30, 10, 2}));
    expectMain(edges, Row::Distance, std::hypot(30.0, 10.0));
    EXPECT_NEAR(valueOf(edges, Row::DeltaX), 30.0, kNear);
    EXPECT_NEAR(valueOf(edges, Row::DeltaY), 0.0, kNear);
    EXPECT_NEAR(valueOf(edges, Row::DeltaZ), 10.0, kNear);
}

TEST(Measure, HolesAtTwoHeightsMeasureBetweenTheirAxes)
{
    const TopoDS_Shape plate = steppedPlate();
    const TopoDS_Shape highRim = edgeAt(plate, {7.5, 10, 10});
    const TopoDS_Shape lowRim = edgeAt(plate, {27, 10, 4});
    const Measured rims = measure(highRim, lowRim);
    expectMain(rims, Row::CenterToCenter, 20.0);
    EXPECT_NEAR(valueOf(rims, Row::Gap), 14.5, kNear);
    EXPECT_NEAR(valueOf(rims, Row::Closest), std::hypot(14.5, 6.0), kNear);
    EXPECT_NEAR(valueOf(rims, Row::DeltaX), 20.0, kNear);
    EXPECT_NEAR(valueOf(rims, Row::DeltaZ), 0.0, kNear);
    EXPECT_NEAR(valueOf(rims, Row::FirstDiameter), 5.0, kNear);
    EXPECT_NEAR(valueOf(rims, Row::SecondDiameter), 6.0, kNear);
    const MeasuredSpan& axes = *rims.find(Row::CenterToCenter)->span;
    EXPECT_NEAR(axes.from.Distance({10, 10, 10}), 0.0, kNear);
    EXPECT_NEAR(axes.to.Distance({30, 10, 10}), 0.0, kNear);

    const Measured walls = measure(faceAt(plate, {7.5, 10, 5}), faceAt(plate, {27, 10, 2}));
    expectMain(walls, Row::CenterToCenter, 20.0);
    EXPECT_EQ(walls.things, (std::vector{MeasuredThing::Hole, MeasuredThing::Hole}));
    EXPECT_TRUE(walls.find(Row::Closest)->repeated) << "closest equals the gap";
}

TEST(Measure, SameAxisMeasuresTheWall)
{
    const TopoDS_Shape ring = cut(makeCylinder({0, 0, 0}, 8.0, 12.0), makeCylinder({0, 0, 0}, 5.0, 12.0));
    const Measured wall = measure(faceAt(ring, {-5, 0, 6}), faceAt(ring, {-8, 0, 6}));
    expectMain(wall, Row::Wall, 3.0);
    EXPECT_EQ(wall.things, (std::vector{MeasuredThing::Hole, MeasuredThing::Cylinder}));
    EXPECT_NEAR(valueOf(wall, Row::FirstDiameter), 10.0, kNear);
    EXPECT_NEAR(valueOf(wall, Row::SecondDiameter), 16.0, kNear);

    const Measured ends = measure(edgeAt(ring, {-5, 0, 0}), edgeAt(ring, {-5, 0, 12}));
    expectMain(ends, Row::Closest, 12.0);
    EXPECT_EQ(ends.stateOf(Row::Wall), RowState::Absent) << "two rims of one hole have no wall";
}

TEST(Measure, AnglesReachFromZeroTo180)
{
    const double rise = 10.0 * std::numbers::sqrt3;
    const TopoDS_Shape shape = bar({{0, 0}, {20, 0}, {10, rise}, {-10, rise}}, 20.0);
    const TopoDS_Shape bottom = edgeAt(shape, {10, 0, 0});
    expectAngle(measure(bottom, edgeAt(shape, {-5, 0, rise / 2})), 120.0);
    expectAngle(measure(bottom, edgeAt(shape, {15, 0, rise / 2})), 60.0);
    expectAngle(measure(faceAt(shape, {10, 10, 0}), faceAt(shape, {-5, 10, rise / 2})), 120.0);
    expectAngle(measure(bottom, faceAt(shape, {-5, 10, rise / 2})), 120.0);

    const TopoDS_Shape passing = edgeAt(shape, {-5, 20, rise / 2});
    expectAngle(measure(bottom, passing), 60.0);
    EXPECT_NEAR(valueOf(measure(bottom, passing), Row::Closest), 20.0, kNear);

    const std::optional<TopoDS_Edge> corner = findEdge(shape, {0, 10, 0}, 1e-4);
    ASSERT_TRUE(corner);
    const TopoDS_Shape rounded = fillet(shape, {*corner}, 3.0);
    expectAngle(measure(faceAt(rounded, {15, 10, 0}), faceAt(rounded, {-8, 10, 0.8 * rise})), 120.0);
}

TEST(Measure, ChamferAndCornersShowTheOpening)
{
    const TopoDS_Shape box = makeBox(20.0, 20.0, 20.0);
    const TopoDS_Shape cutBox = chamfer(box, {*findEdge(box, {20, 10, 20}, 1e-4)}, 4.0);
    const TopoDS_Shape slope = faceAt(cutBox, {18, 10, 18});
    expectAngle(measure(slope, faceAt(cutBox, {5, 10, 20})), 135.0);
    expectAngle(measure(faceAt(cutBox, {20, 10, 5}), slope), 135.0);

    const TopoDS_Shape angle = bar({{0, 0}, {30, 0}, {30, 5}, {5, 5}, {5, 30}, {0, 30}}, 20.0);
    expectAngle(measure(faceAt(angle, {20, 10, 5}), faceAt(angle, {5, 10, 20})), 90.0);

    const double lean = 20.0 * std::tan(0.7 * std::numbers::pi / 180.0);
    const TopoDS_Shape drafted = bar({{0, 0}, {30, 0}, {30 - lean, 20}, {0, 20}}, 20.0);
    const TopoDS_Shape wall = faceAt(drafted, {30 - lean / 2, 10, 10});
    expectAngle(measure(wall, faceAt(drafted, {10, 10, 20})), 90.7);
    expectAngle(measure(wall, faceAt(drafted, {10, 10, 0})), 89.3);

    const TopoDS_Shape rib =
        bar({{0, 0}, {40, 0}, {40, 5}, {25, 5}, {20, 5 + 5 * std::numbers::sqrt3}, {15, 5}, {0, 5}}, 20.0);
    const TopoDS_Shape floor = faceAt(rib, {20, 10, 0});
    const TopoDS_Shape side = faceAt(rib, {22.5, 10, 5 + 2.5 * std::numbers::sqrt3});
    expectAngle(measure(floor, side), 60.0);
}

TEST(Measure, RoundCountsFromItsCenter)
{
    const TopoDS_Shape plate = steppedPlate();
    const TopoDS_Shape rim = edgeAt(plate, {7.5, 10, 10});
    const TopoDS_Shape hole = faceAt(plate, {7.5, 10, 5});
    const TopoDS_Shape side = faceAt(plate, {0, 10, 5});
    for (const Measured& m : {measure(rim, side), measure(side, hole), measure(edgeAt(plate, {0, 10, 10}), rim),
                              measure(hole, edgeAt(plate, {0, 0, 5}))}) {
        ASSERT_TRUE(m.main);
        EXPECT_EQ(*m.main, Row::ToCenter);
    }
    const Measured toFace = measure(side, hole);
    expectMain(toFace, Row::ToCenter, 10.0);
    EXPECT_NEAR(valueOf(toFace, Row::Gap), 7.5, kNear);
    EXPECT_NEAR(toFace.find(Row::Gap)->span->from.X(), 0.0, kNear);
    EXPECT_NEAR(toFace.find(Row::Gap)->span->to.X(), 7.5, kNear);
    const Measured toEdge = measure(rim, edgeAt(plate, {0, 10, 10}));
    expectMain(toEdge, Row::ToCenter, 10.0);
    EXPECT_NEAR(valueOf(toEdge, Row::Gap), 7.5, kNear);
    EXPECT_NEAR(toEdge.find(Row::Gap)->span->from.X(), 7.5, kNear);

    const Measured height = measure(rim, faceAt(plate, {35, 10, 4}));
    expectMain(height, Row::Height, 6.0);
    EXPECT_NEAR(valueOf(height, Row::FirstDiameter), 5.0, kNear);

    const Measured point = measure(vertexAt({0, 10, 0}), hole);
    expectMain(point, Row::ToCenter, 10.0);
    EXPECT_NEAR(valueOf(point, Row::Closest), 7.5, kNear);
}

TEST(Measure, RoundedCornerIsNoHole)
{
    const TopoDS_Shape box = makeBox(20.0, 20.0, 20.0);
    const TopoDS_Shape rounded = fillet(box, {*findEdge(box, {20, 20, 10}, 1e-4)}, 4.0);
    const double middle = 16.0 + 4.0 / std::numbers::sqrt2;
    const TopoDS_Shape corner = faceAt(rounded, {middle, middle, 10});
    const Measured m = measure(faceAt(rounded, {0, 5, 5}), corner);
    expectMain(m, Row::Closest, 16.0);
    EXPECT_NEAR(valueOf(m, Row::SecondRadius), 4.0, kNear);
    EXPECT_EQ(m.stateOf(Row::ToCenter), RowState::Absent);
    expectMain(measure(corner), Row::Radius, 4.0);

    constexpr double kPi = std::numbers::pi;
    const TopoDS_Shape leftEnd = arc({0, 0, 0}, 3.0, kPi / 2, 3 * kPi / 2);
    const TopoDS_Shape rightEnd = arc({20, 0, 0}, 3.0, -kPi / 2, kPi / 2);
    const Measured slot = measure(leftEnd, rightEnd);
    expectMain(slot, Row::CenterToCenter, 20.0);
    EXPECT_EQ(slot.stateOf(Row::Gap), RowState::Absent) << "no material where the circles would face each other";
    EXPECT_NEAR(valueOf(slot, Row::Closest), 20.0, kNear);
}

TEST(Measure, PointsMeasureSquareToEdgesAndFaces)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const TopoDS_Shape point = vertexAt({14.0, 5.0, 13.0});
    const Measured face = measure(point, faceAt(box, {5, 5, 10}));
    expectMain(face, Row::Distance, 3.0);
    EXPECT_NEAR(valueOf(face, Row::Closest), 5.0, kNear);
    expectMain(measure(edgeAt(box, {5, 0, 10}), vertexAt({14.0, 4.0, 13.0})), Row::Distance, 5.0);
    const Measured points = measure(point, vertexAt({11.0, 1.0, 1.0}));
    expectMain(points, Row::Distance, 13.0);
    EXPECT_NEAR(valueOf(points, Row::DeltaX), 3.0, kNear);
    EXPECT_NEAR(valueOf(points, Row::DeltaY), 4.0, kNear);
    EXPECT_NEAR(valueOf(points, Row::DeltaZ), 12.0, kNear);
    expectMain(measure(point), Row::X, 14.0);
}

TEST(Measure, OnePickStartsWithItsSize)
{
    const TopoDS_Shape plate = steppedPlate();
    const Measured hole = measure(faceAt(plate, {7.5, 10, 5}));
    expectMain(hole, Row::Diameter, 5.0);
    EXPECT_NEAR(valueOf(hole, Row::Radius), 2.5, kNear);
    EXPECT_NEAR(valueOf(hole, Row::Depth), 10.0, kNear);
    EXPECT_NEAR(valueOf(hole, Row::CenterX), 10.0, kNear);
    EXPECT_NEAR(valueOf(hole, Row::CenterY), 10.0, kNear);

    const Measured rim = measure(edgeAt(plate, {27, 10, 4}));
    expectMain(rim, Row::Diameter, 6.0);
    EXPECT_NEAR(valueOf(rim, Row::Length), 6.0 * std::numbers::pi, kNear);
    EXPECT_NEAR(valueOf(rim, Row::CenterZ), 4.0, kNear);
    EXPECT_EQ(rim.stateOf(Row::Depth), RowState::Absent);

    expectMain(measure(edgeAt(plate, {0, 10, 10})), Row::Length, 20.0);
}

TEST(Measure, EveryPairHoldsInBothOrders)
{
    const TopoDS_Shape box = steppedPlate();
    const TopoDS_Shape shape = fillet(box, {*findEdge(box, {0, 0, 5}, 1e-4)}, 3.0);
    std::vector<TopoDS_Shape> parts = partsOf(shape, TopAbs_FACE);
    for (const TopoDS_Shape& edge : partsOf(shape, TopAbs_EDGE)) {
        parts.push_back(edge);
    }
    parts.push_back(vertexAt({1, 2, 3}));
    const auto otherRow = [](Row row) {
        switch (row) {
        case Row::FirstDiameter:
            return Row::SecondDiameter;
        case Row::SecondDiameter:
            return Row::FirstDiameter;
        case Row::FirstRadius:
            return Row::SecondRadius;
        case Row::SecondRadius:
            return Row::FirstRadius;
        default:
            return row;
        }
    };
    for (const TopoDS_Shape& a : parts) {
        for (const TopoDS_Shape& b : parts) {
            if (a.IsSame(b)) {
                continue;
            }
            const Measured m = measure(a, b);
            const Measured back = measure(b, a);
            ASSERT_TRUE(m.main);
            ASSERT_NE(m.find(*m.main), nullptr);
            EXPECT_EQ(m.main, back.main);
            EXPECT_TRUE(m.failed.empty());
            ASSERT_EQ(m.rows.size(), back.rows.size());
            for (const MeasuredValue& value : m.rows) {
                EXPECT_NEAR(valueOf(back, otherRow(value.row)), value.value, 1e-5) << toString(value.row);
                ASSERT_EQ(value.span.has_value(), unitOf(value.row) == MeasuredUnit::Length) << toString(value.row);
                if (value.span) {
                    EXPECT_NEAR(value.span->from.Distance(value.span->to), value.value, kNear) << toString(value.row);
                }
            }
        }
    }
}

TEST(Measure, RowsHaveFixedNames)
{
    std::set<std::string_view> names;
    for (int row = 0; row <= static_cast<int>(Row::Z); ++row) {
        names.insert(toString(static_cast<Row>(row)));
    }
    EXPECT_EQ(names.size(), static_cast<std::size_t>(Row::Z) + 1);
    EXPECT_FALSE(names.contains(""));
    EXPECT_EQ(toString(Row::CenterToCenter), "centers");
    EXPECT_EQ(toString(Row::Closest), "closest");
}

TEST(Measure, AMissingRowIsToldApartFromAFailedOne)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const TopoDS_Shape face = faceAt(box, {5, 5, 10});
    const Measured far = measure(vertexAt({std::numeric_limits<double>::quiet_NaN(), 0, 0}), face);
    EXPECT_EQ(far.stateOf(Row::Distance), RowState::Failed);
    EXPECT_EQ(far.stateOf(Row::CenterToCenter), RowState::Absent);
    const Measured nothing = measure(TopoDS_Shape(), face);
    EXPECT_FALSE(nothing.main);
    EXPECT_EQ(nothing.stateOf(Row::Distance), RowState::Absent);
}

TEST(Measure, RunsOnAWorkerThread)
{
    const TopoDS_Shape shape = stairs();
    const TopoDS_Shape a = faceAt(shape, {5, 10, 12});
    const TopoDS_Shape b = faceAt(shape, {25, 10, 2});
    expectMain(std::async(std::launch::async, [&] { return measure(a, b); }).get(), Row::Distance, 10.0);
}

TEST(Properties, BoxWithHole)
{
    const TopoDS_Shape block = cut(makeBox(20.0, 20.0, 10.0), makeCylinder(gp_Pnt(5.0, 10.0, 0.0), 2.0, 10.0));
    const BodyProperties p = properties(block);
    const double hole = std::numbers::pi * 4.0 * 10.0;
    ASSERT_TRUE(p.volume);
    ASSERT_TRUE(p.centerOfMass);
    EXPECT_NEAR(*p.volume, 4000.0 - hole, 1e-6);
    EXPECT_NEAR(p.area, 2.0 * 400.0 + 4.0 * 200.0 - 2.0 * std::numbers::pi * 4.0 + 2.0 * std::numbers::pi * 2.0 * 10.0,
                1e-6);
    EXPECT_NEAR(p.centerOfMass->X(), (4000.0 * 10.0 - hole * 5.0) / (4000.0 - hole), 1e-6);
    EXPECT_NEAR(p.centerOfMass->Y(), 10.0, 1e-6);
    EXPECT_NEAR(p.boxMin.Distance(gp_Pnt(0.0, 0.0, 0.0)), 0.0, 1e-6);
    EXPECT_NEAR(p.boxMax.Distance(gp_Pnt(20.0, 20.0, 10.0)), 0.0, 1e-6);
}

TEST(Properties, SurfaceBodyHasAreaAndNoVolume)
{
    const BodyProperties p = properties(partsOf(makeBox(20.0, 20.0, 10.0), TopAbs_SHELL).front());
    EXPECT_FALSE(p.volume);
    EXPECT_FALSE(p.centerOfMass);
    EXPECT_NEAR(p.area, 1600.0, 1e-6);
    EXPECT_NEAR(p.boxMax.Distance(gp_Pnt(20.0, 20.0, 10.0)), 0.0, 1e-6);
}

} // namespace
