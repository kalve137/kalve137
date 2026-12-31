// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/measure.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "geometry/topology.h"

#include "free_shapes.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>
#include <BRep_Builder.hxx>
#include <GeomAPI_PointsToBSpline.hxx>
#include <Geom_BSplineCurve.hxx>
#include <NCollection_Array1.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Ax3.hxx>
#include <gp_Circ.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Elips.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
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
using kalve137::geometry::measure;
using kalve137::geometry::test::bumps;
using kalve137::geometry::test::Dice;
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

TopoDS_Shape boxAt(const gp_Pnt& corner, double dx, double dy, double dz)
{
    return BRepPrimAPI_MakeBox(corner, dx, dy, dz).Shape();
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

TopoDS_Shape line(const gp_Pnt& from, const gp_Pnt& to)
{
    return BRepBuilderAPI_MakeEdge(from, to).Edge();
}

Measured measure(const TopoDS_Shape& shape)
{
    return measure(MeasuredPick{shape, {}});
}

Measured measure(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    return measure(MeasuredPick{a, {}}, MeasuredPick{b, {}});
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
    EXPECT_EQ(m.stateOf(Row::DiameterDifference), m.stateOf(Row::SmallestClearance));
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
    const StraightSpan& span = *m.find(Row::Distance)->span;
    EXPECT_NEAR(span.from.Z(), 12.0, kNear);
    EXPECT_NEAR(span.to.Z(), 2.0, kNear);
    EXPECT_NEAR(gp_Vec(span.from, span.to).Magnitude(), std::abs(span.to.Z() - span.from.Z()), kNear);

    const Measured edges = measure(edgeAt(shape, {0, 10, 12}), edgeAt(shape, {30, 10, 2}));
    expectMain(edges, Row::Distance, std::hypot(30.0, 10.0));
    EXPECT_NEAR(valueOf(edges, Row::DeltaX), 30.0, kNear);
    EXPECT_NEAR(valueOf(edges, Row::DeltaY), 0.0, kNear);
    EXPECT_NEAR(valueOf(edges, Row::DeltaZ), -10.0, kNear);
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
    const StraightSpan& axes = *rims.find(Row::CenterToCenter)->span;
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
    const Measured wall = measure({faceAt(ring, {-5, 0, 6}), ring}, {faceAt(ring, {-8, 0, 6}), ring});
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

TEST(Measure, APocketRimShowsTheOpeningNotTheSmallerAngle)
{
    const TopoDS_Shape pocketed = cut(makeBox(40.0, 40.0, 10.0), boxAt({10, 10, 5}, 20.0, 20.0, 10.0));
    const TopoDS_Shape rim = chamfer(pocketed, {*findEdge(pocketed, {10, 20, 10}, 1e-4)}, 2.0);
    const TopoDS_Shape top = faceAt(rim, {3, 20, 10});
    const TopoDS_Shape slope = faceAt(rim, {9, 20, 9});
    expectAngle(measure(top, slope), 135.0);
    expectAngle(measure(slope, top), 135.0);
    expectAngle(measure(faceAt(rim, {10, 20, 6}), slope), 135.0);
    expectAngle(measure(top, edgeAt(rim, {9, 10, 9})), 135.0);

    const auto shiftedCopy = [](const TopoDS_Shape& shape) {
        gp_Trsf shift;
        shift.SetTranslation(gp_Vec(0.0, 0.0, 0.001));
        return BRepBuilderAPI_Transform(shape, shift, true).Shape();
    };
    expectAngle(measure(top, shiftedCopy(slope)), 135.0);

    const TopoDS_Shape block = makeBox(20.0, 40.0, 10.0);
    const TopoDS_Shape plate = chamfer(block, {*findEdge(block, {20, 20, 10}, 1e-4)}, 2.0);
    expectAngle(measure(faceAt(plate, {5, 20, 10}), faceAt(plate, {19, 20, 9})), 135.0);
    const TopoDS_Shape corner = cut(makeBox(40.0, 40.0, 10.0), boxAt({20, 20, 0}, 20.0, 20.0, 10.0));
    const TopoDS_Shape withLeg = chamfer(corner, {*findEdge(corner, {20, 30, 10}, 1e-4)}, 2.0);
    expectAngle(measure(faceAt(withLeg, {5, 20, 10}), faceAt(withLeg, {19, 30, 9})), 135.0);
}

TEST(Measure, ADraftedBossOpensMoreThanASquareOne)
{
    constexpr double kDraft = std::numbers::pi / 180.0;
    const TopoDS_Shape foot = faceAt(boxAt({15, 15, 0}, 10.0, 10.0, 10.0), {20, 20, 10});
    const std::vector<Swept> boss = extrude({TopoDS::Face(foot)}, gp_Vec(), gp_Vec(0, 0, 10), kDraft);
    ASSERT_EQ(boss.size(), 1U);
    const TopoDS_Shape shape = fuse(makeBox(40.0, 40.0, 10.0), boss.front().shape);
    const TopoDS_Shape wall = faceAt(shape, {25 - 5 * std::tan(kDraft), 20, 15});
    expectAngle(measure(faceAt(shape, {5, 5, 10}), wall), 91.0);
    expectAngle(measure(wall, faceAt(shape, {5, 5, 10})), 91.0);
}

TEST(Measure, ACornerThatMissesByAMicronKeepsItsAngle)
{
    const double rise = 10.0 * std::numbers::sqrt3;
    const TopoDS_Shape flat = line({0, 0, 0}, {20, 0, 0});
    expectAngle(measure(flat, line({0, 0, 0}, {-10, rise, 0})), 120.0);
    expectAngle(measure(flat, line({0, 0, 0.001}, {-10, rise, 0.001})), 120.0);
    expectAngle(measure(line({-0.001, 0, 0}, {20, 0, 0}), line({0, 0, 0}, {-10, rise, 0})), 120.0);
    expectAngle(measure(line({-5, 0, 0}, {20, 0, 0}), line({0, 0, 0}, {-10, rise, 0})), 60.0);
    expectAngle(measure(flat, line({0, 0, 0.1}, {-10, rise, 0.1})), 60.0);
}

TEST(Measure, DrillingDeeperKeepsTheAngleOfTwoHoles)
{
    const auto wallFrom = [](const gp_Pnt& base, const gp_Dir& axis, double height) {
        return partsOf(BRepPrimAPI_MakeCylinder(gp_Ax2(base, axis), 1.0, height), TopAbs_FACE).front();
    };
    const gp_Dir slanted(-0.5, 0.0, std::numbers::sqrt3 / 2.0);
    const TopoDS_Shape other = wallFrom(gp_Pnt(0, 0, 0).Translated(gp_Vec(slanted) * 5.0), slanted, 10.0);
    for (const double start : {5.0, -1.0}) {
        const TopoDS_Shape drilled = wallFrom({start, 0, 0}, {1, 0, 0}, 20.0 - start);
        expectAngle(measure(drilled, other), 60.0);
        expectAngle(measure(other, drilled), 60.0);
        const TopoDS_Shape edge = line(gp_Pnt(gp_Vec(slanted).XYZ() * 5.0), gp_Pnt(gp_Vec(slanted).XYZ() * 9.0));
        expectAngle(measure(drilled, edge), 60.0);
    }
}

TEST(Measure, APinLargerThanItsHoleIsNotAWall)
{
    const TopoDS_Shape plate = cut(boxAt({-10, -10, 0}, 20.0, 20.0, 10.0), makeCylinder({0, 0, 0}, 2.5, 10.0));
    const MeasuredPick hole{faceAt(plate, {-2.5, 0, 5}), plate};
    const MeasuredPick holeRim{edgeAt(plate, {-2.5, 0, 10}), plate};
    const auto pinAt = [](double radius, double x) {
        const TopoDS_Shape pin = makeCylinder({x, 0, 0}, radius, 10.0);
        return std::pair<MeasuredPick, MeasuredPick>{{faceAt(pin, {x - radius, 0, 5}), pin},
                                                     {edgeAt(pin, {x - radius, 0, 10}), pin}};
    };
    for (const double offset : {0.0, 0.0004, 0.0006, 0.05}) {
        for (const double radius : {2.4, 2.6}) {
            const auto [pin, pinRim] = pinAt(radius, offset);
            const double clearance = 2.5 - radius - offset;
            for (const Measured& m : {measure(hole, pin), measure(pin, hole), measure(holeRim, pinRim)}) {
                expectMain(m, Row::SmallestClearance, clearance);
                ASSERT_GE(m.rows.size(), 2U);
                EXPECT_EQ(m.rows[0].row, Row::SmallestClearance);
                EXPECT_EQ(m.rows[1].row, Row::DiameterDifference);
                EXPECT_NEAR(m.rows[1].value, 5.0 - 2.0 * radius, kNear) << offset;
                EXPECT_FALSE(m.rows[1].span);
                EXPECT_EQ(m.stateOf(Row::Wall), RowState::Absent);
                EXPECT_EQ(m.stateOf(Row::Gap), RowState::Absent);
                EXPECT_EQ(m.stateOf(Row::DeltaX), RowState::Absent);
            }
        }
    }
    const auto [boss, bossRim] = pinAt(2.4, 12.0);
    expectMain(measure(hole, boss), Row::CenterToCenter, 12.0);
    EXPECT_NEAR(valueOf(measure(hole, boss), Row::Gap), 7.1, kNear);
    EXPECT_EQ(measure(hole, boss).stateOf(Row::SmallestClearance), RowState::Absent);

    const TopoDS_Shape post = fuse(cut(boxAt({-20, -20, 0}, 40.0, 40.0, 10.0), makeCylinder({0, 0, 4}, 8.0, 10.0)),
                                   makeCylinder({0, 0, 2}, 3.0, 8.0));
    const Measured around = measure({faceAt(post, {-8, 0, 7}), post}, {faceAt(post, {-3, 0, 7}), post});
    expectMain(around, Row::SmallestClearance, 5.0);
    EXPECT_NEAR(valueOf(around, Row::DiameterDifference), 10.0, kNear);
}

TEST(Measure, WallNeedsMaterialAndStepNeedsOneAxis)
{
    const TopoDS_Shape block = cut(boxAt({-20, -20, 0}, 40.0, 40.0, 10.0), makeCylinder({0, 0, 0}, 2.5, 10.0));
    const TopoDS_Shape bored = cut(block, makeCylinder({0, 0, 6}, 5.0, 10.0));
    const MeasuredPick narrow{faceAt(bored, {-2.5, 0, 3}), bored};
    const MeasuredPick wide{faceAt(bored, {-5, 0, 8}), bored};
    expectMain(measure(narrow, wide), Row::Step, 2.5);
    expectMain(measure(wide, narrow), Row::Step, 2.5);
    expectMain(measure({edgeAt(bored, {-2.5, 0, 0}), bored}, {edgeAt(bored, {-5, 0, 10}), bored}), Row::Step, 2.5);

    const auto tube = [](double offset) {
        return cut(makeCylinder({0, 0, 0}, 8.0, 12.0), makeCylinder({offset, 0, 0}, 5.0, 12.0));
    };
    const TopoDS_Shape centered = tube(0.0);
    expectMain(measure({edgeAt(centered, {-5, 0, 12}), centered}, {edgeAt(centered, {-8, 0, 12}), centered}), Row::Wall,
               3.0);
    const TopoDS_Shape shifted = tube(1.0);
    const Measured thin = measure({faceAt(shifted, {-4, 0, 6}), shifted}, {faceAt(shifted, {-8, 0, 6}), shifted});
    expectMain(thin, Row::CenterToCenter, 1.0);
    EXPECT_NEAR(valueOf(thin, Row::Wall), 2.0, kNear);
    EXPECT_NEAR(valueOf(thin, Row::Closest), 2.0, kNear);
    const TopoDS_Shape open = tube(4.0);
    const Measured broken = measure({faceAt(open, {-1, 0, 6}), open}, {faceAt(open, {-8, 0, 6}), open});
    EXPECT_EQ(broken.stateOf(Row::Wall), RowState::Absent) << "the outer face is open where the wall was thinnest";

    const TopoDS_Shape shaft = fuse(cut(makeCylinder({0, 0, 0}, 8.0, 10.0), makeCylinder({0, 0, 0}, 3.0, 4.0)),
                                    makeCylinder({0, 0, 10}, 5.0, 10.0));
    expectMain(measure({faceAt(shaft, {-3, 0, 2}), shaft}, {faceAt(shaft, {-5, 0, 15}), shaft}), Row::Step, 2.0);
}

TEST(Measure, GapIsNegativeWhereRoundsOverlap)
{
    constexpr double kTurn = 2.0 * std::numbers::pi;
    const Measured apart = measure(arc({0, 0, 0}, 3.0, 0.0, kTurn), arc({10, 0, 0}, 4.0, 0.0, kTurn));
    EXPECT_NEAR(valueOf(apart, Row::Gap), 3.0, kNear);
    const Measured over = measure(arc({0, 0, 0}, 3.0, 0.0, kTurn), arc({5, 0, 0}, 4.0, 0.0, kTurn));
    expectMain(over, Row::CenterToCenter, 5.0);
    EXPECT_NEAR(valueOf(over, Row::Gap), -2.0, kNear);

    const TopoDS_Shape rim = arc({0, 0, 0}, 3.0, 0.0, kTurn);
    for (const auto& [x, gap] : {std::pair{4.0, 1.0}, std::pair{2.0, -1.0}, std::pair{0.0, -3.0}}) {
        const TopoDS_Shape side = faceAt(boxAt({x, -10, -5}, 20.0, 20.0, 10.0), {x, 1, 1});
        EXPECT_NEAR(valueOf(measure(rim, side), Row::Gap), gap, kNear);
        EXPECT_NEAR(valueOf(measure(line({x, -10, 0}, {x, 10, 0}), rim), Row::Gap), gap, kNear);
    }
}

TEST(Measure, ConcentricHolesStillHaveACenterDistance)
{
    constexpr double kTurn = 2.0 * std::numbers::pi;
    for (const double offset : {0.0, 0.0004, 0.0006}) {
        const Measured rims = measure(arc({0, 0, 0}, 5.0, 0.0, kTurn), arc({offset, 0, 0}, 8.0, 0.0, kTurn));
        EXPECT_EQ(rims.stateOf(Row::CenterToCenter), RowState::Measured);
        EXPECT_NEAR(valueOf(rims, Row::CenterToCenter), offset, kNear);
        EXPECT_NEAR(valueOf(rims, Row::Step), 3.0, kNear);
        EXPECT_EQ(rims.main, offset < 0.0005 ? Row::Step : Row::CenterToCenter);
    }
    const Measured ends = measure(arc({0, 0, 0}, 5.0, 0.0, kTurn), arc({0, 0, 12}, 5.0, 0.0, kTurn));
    expectMain(ends, Row::Closest, 12.0);
    EXPECT_NEAR(valueOf(ends, Row::CenterToCenter), 0.0, kNear);
}

TEST(Measure, EitherHalfOfASplitHoleGivesTheSameRows)
{
    const auto half = [](const gp_Dir& start) {
        return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), start), 3.0, 10.0, std::numbers::pi)
            .Shape();
    };
    const TopoDS_Shape block = boxAt({-10, -10, 0}, 20.0, 40.0, 10.0);
    const TopoDS_Shape split = cut(cut(block, half({1, 0, 0})), half({-1, 0, 0}));
    const MeasuredPick near{faceAt(split, {0, 3, 5}), split};
    const MeasuredPick far{faceAt(split, {0, -3, 5}), split};
    const MeasuredPick nearRim{edgeAt(split, {0, 3, 10}), split};
    const MeasuredPick farRim{edgeAt(split, {0, -3, 10}), split};
    ASSERT_FALSE(near.shape.IsSame(far.shape));
    ASSERT_FALSE(nearRim.shape.IsSame(farRim.shape));
    const MeasuredPick other{arc({0, 20, 10}, 4.0, 0.0, 2.0 * std::numbers::pi), {}};
    const MeasuredPick side{faceAt(split, {0, -10, 5}), split};
    for (const auto& [first, second] : {std::pair{near, far}, std::pair{nearRim, farRim}}) {
        for (const MeasuredPick& target : {other, side}) {
            const Measured a = measure(first, target);
            const Measured b = measure(second, target);
            ASSERT_EQ(a.rows.size(), b.rows.size());
            for (std::size_t i = 0; i < a.rows.size(); ++i) {
                EXPECT_EQ(toString(a.rows[i].row), toString(b.rows[i].row));
                EXPECT_NEAR(a.rows[i].value, b.rows[i].value, kNear) << toString(a.rows[i].row);
            }
        }
        EXPECT_NEAR(valueOf(measure(first, other), Row::Gap), 13.0, kNear);
        EXPECT_NEAR(valueOf(measure(second, other), Row::Closest), 13.0, kNear);
        EXPECT_NEAR(valueOf(measure(first, side), Row::Gap), 7.0, kNear);
    }
}

TEST(Measure, DeltasPointFromTheFirstPickToTheSecond)
{
    const Measured down = measure(vertexAt({1, 2, 12}), vertexAt({4, 1, 2}));
    EXPECT_NEAR(valueOf(down, Row::DeltaX), 3.0, kNear);
    EXPECT_NEAR(valueOf(down, Row::DeltaY), -1.0, kNear);
    EXPECT_NEAR(valueOf(down, Row::DeltaZ), -10.0, kNear);
    EXPECT_NEAR(valueOf(measure(vertexAt({4, 1, 2}), vertexAt({1, 2, 12})), Row::DeltaZ), 10.0, kNear);
    const TopoDS_Shape top = faceAt(makeBox(10.0, 10.0, 10.0), {5, 5, 10});
    EXPECT_NEAR(valueOf(measure(vertexAt({5, 5, 13}), top), Row::DeltaZ), -3.0, kNear);
    EXPECT_NEAR(valueOf(measure(top, vertexAt({5, 5, 13})), Row::DeltaZ), 3.0, kNear);
}

TEST(Measure, DeltasDoNotChangeMeaningWhenAnEdgeTilts)
{
    const TopoDS_Shape low = line({0, 0, 0}, {0, 0, 10});
    const Measured parallel = measure(low, line({30, 0, 20}, {30, 0, 30}));
    EXPECT_NEAR(valueOf(parallel, Row::DeltaX), 30.0, kNear);
    EXPECT_NEAR(valueOf(parallel, Row::DeltaZ), 0.0, kNear);
    const double lean = 10.0 * std::tan(0.01 * std::numbers::pi / 180.0);
    const Measured tilted = measure(low, line({30, 0, 20}, {30, lean, 30}));
    expectMain(tilted, Row::Angle, 0.01);
    for (const Row row : {Row::DeltaX, Row::DeltaY, Row::DeltaZ}) {
        EXPECT_EQ(tilted.stateOf(row), RowState::Absent);
    }
}

TEST(Measure, APointAndARimSayWhetherTheyShareAPlane)
{
    const TopoDS_Shape rim = arc({0, 0, 0}, 3.0, 0.0, 2.0 * std::numbers::pi);
    const Measured above = measure(vertexAt({0, 0, 10}), rim);
    expectMain(above, Row::ToCenter, 0.0);
    EXPECT_NEAR(valueOf(above, Row::Closest), std::hypot(3.0, 10.0), kNear);
    EXPECT_TRUE(above.toAxis);
    const Measured beside = measure(rim, vertexAt({7, 0, 0}));
    expectMain(beside, Row::ToCenter, 7.0);
    EXPECT_FALSE(beside.toAxis);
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
    EXPECT_NEAR(valueOf(points, Row::DeltaX), -3.0, kNear);
    EXPECT_NEAR(valueOf(points, Row::DeltaY), -4.0, kNear);
    EXPECT_NEAR(valueOf(points, Row::DeltaZ), -12.0, kNear);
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

TEST(Measure, AHoleWithACurvedEndHasItsRealDepth)
{
    const TopoDS_Shape tube = cut(makeCylinder({0, 0, -20}, 10.0, 40.0), makeCylinder({0, 0, -20}, 8.0, 40.0));
    for (const double radius : {5.0, 7.99}) {
        const TopoDS_Shape drilled =
            cut(tube, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0)), radius, 20.0).Shape());
        const double inner = std::sqrt(64.0 - radius * radius);
        const double outer = std::sqrt(100.0 - radius * radius);
        const Measured hole = measure(faceAt(drilled, {(inner + outer) / 2.0, radius, 0}));
        EXPECT_NEAR(valueOf(hole, Row::Depth), 10.0 - inner, 1e-5);
        EXPECT_NEAR(valueOf(hole, Row::CenterX), (10.0 + inner) / 2.0, 1e-5);
    }
    const TopoDS_Shape ring = cut(BRepPrimAPI_MakeTorus(20.0, 8.0).Shape(), makeCylinder({20, 0, -20}, 5.0, 40.0));
    const Measured through = measure(faceAt(ring, {15, 0, 0}));
    EXPECT_NEAR(valueOf(through, Row::Depth), 16.0, 1e-5);
    EXPECT_NEAR(valueOf(through, Row::CenterZ), 0.0, 1e-5);
}

TEST(Measure, OnlyAStraightLengthHasASpan)
{
    const Measured straight = measure(line({0, 0, 0}, {3, 4, 0}));
    expectMain(straight, Row::Length, 5.0);
    ASSERT_TRUE(straight.find(Row::Length)->span);
    EXPECT_NEAR(straight.find(Row::Length)->span->from.Distance(straight.find(Row::Length)->span->to), 5.0, kNear);
    for (const double turn : {0.5, 1.0, 2.0}) {
        const Measured curved = measure(arc({0, 0, 0}, 3.0, 0.0, turn * std::numbers::pi));
        EXPECT_NEAR(valueOf(curved, Row::Length), 3.0 * turn * std::numbers::pi, kNear);
        EXPECT_FALSE(curved.find(Row::Length)->span);
    }
}

TEST(Measure, CrossingAndSkewAxesMeasureTheirAngle)
{
    const auto post = [](const gp_Pnt& from, const gp_Dir& along, double radius) {
        const TopoDS_Shape body = BRepPrimAPI_MakeCylinder(gp_Ax2(from, along), radius, 40.0).Shape();
        const std::vector<TopoDS_Shape> faces = partsOf(body, TopAbs_FACE);
        return *std::ranges::find_if(faces, [](const TopoDS_Shape& face) {
            return BRepAdaptor_Surface(TopoDS::Face(face)).GetType() == GeomAbs_Cylinder;
        });
    };
    const TopoDS_Shape level = post({-20, 0, 0}, {1, 0, 0}, 2.0);
    const Measured skew = measure(level, post({0, -20, 10}, {0, 1, 0}, 3.0));
    expectMain(skew, Row::Angle, 90.0);
    EXPECT_NEAR(valueOf(skew, Row::Closest), 5.0, kNear);
    EXPECT_EQ(skew.stateOf(Row::CenterToCenter), RowState::Absent);

    const Measured crossing = measure(level, post({10, 0, 0}, {1, 0, 1}, 1.0));
    expectMain(crossing, Row::Angle, 45.0);
    EXPECT_NEAR(valueOf(crossing, Row::Closest), 0.0, kNear);
}

TEST(Measure, AMovedOrMirroredBodyMeasuresTheSame)
{
    const TopoDS_Shape drafted = bar({{0, 0}, {40, 0}, {36, 10}, {0, 10}}, 20.0);
    const TopoDS_Shape body = cut(drafted, makeCylinder({12, 10, 4}, 4.0, 6.0));
    gp_Trsf turned;
    turned.SetRotation(gp_Ax1(gp_Pnt(3, 4, 5), gp_Dir(1, 2, 3)), 0.7);
    gp_Trsf shifted;
    shifted.SetTranslation(gp_Vec(30, -20, 10));
    gp_Trsf mirrored;
    mirrored.SetMirror(gp_Ax2(gp_Pnt(5, 0, 0), gp_Dir(1, 0, 0)));
    const auto partsOfBody = [](const TopoDS_Shape& shape) {
        std::vector<TopoDS_Shape> parts = partsOf(shape, TopAbs_FACE);
        for (const TopoDS_Shape& edge : partsOf(shape, TopAbs_EDGE)) {
            parts.push_back(edge);
        }
        return parts;
    };
    const std::vector<TopoDS_Shape> parts = partsOfBody(body);
    for (const TopoDS_Shape& other :
         {body.Moved(TopLoc_Location(shifted * turned)), BRepBuilderAPI_Transform(body, mirrored, true).Shape()}) {
        const std::vector<TopoDS_Shape> otherParts = partsOfBody(other);
        ASSERT_EQ(parts.size(), otherParts.size());
        for (std::size_t i = 0; i < parts.size(); ++i) {
            for (std::size_t j = i + 1; j < parts.size(); ++j) {
                const Measured m = measure({parts[i], body}, {parts[j], body});
                const Measured same = measure({otherParts[i], other}, {otherParts[j], other});
                EXPECT_EQ(m.main, same.main);
                EXPECT_EQ(m.things, same.things);
                ASSERT_EQ(m.rows.size(), same.rows.size());
                for (const MeasuredValue& value : m.rows) {
                    if (!isDelta(value.row)) {
                        EXPECT_NEAR(valueOf(same, value.row), value.value, 1e-5) << toString(value.row);
                    }
                }
            }
        }
    }
}

TEST(Measure, ConeSphereAndTorusMeasureTheClosestPoints)
{
    const auto curved = [](const TopoDS_Shape& body) {
        const std::vector<TopoDS_Shape> faces = partsOf(body, TopAbs_FACE);
        return *std::ranges::find_if(faces, [](const TopoDS_Shape& face) {
            return BRepAdaptor_Surface(TopoDS::Face(face)).GetType() != GeomAbs_Plane;
        });
    };
    const TopoDS_Shape ball = curved(BRepPrimAPI_MakeSphere(gp_Pnt(0, 0, 0), 6.0).Shape());
    const TopoDS_Shape ring =
        curved(BRepPrimAPI_MakeTorus(gp_Ax2(gp_Pnt(40, 0, 0), gp_Dir(0, 0, 1)), 10.0, 3.0).Shape());
    const TopoDS_Shape cone =
        curved(BRepPrimAPI_MakeCone(gp_Ax2(gp_Pnt(0, 0, 20), gp_Dir(0, 0, 1)), 10.0, 0.0, 10.0).Shape());
    expectMain(measure(ball, ring), Row::Closest, 21.0);
    expectMain(measure(vertexAt({40, 0, 0}), ring), Row::Closest, 7.0);
    expectMain(measure(vertexAt({0, 0, 1}), ball), Row::Closest, 5.0);
    expectMain(measure(vertexAt({10, 0, 30}), cone), Row::Closest, 10.0 / std::numbers::sqrt2);
    expectMain(measure(ball, cone), Row::Closest, std::hypot(10.0, 20.0) - 6.0);
    expectMain(measure(ball, faceAt(makeBox(1.0, 1.0, 9.0), {0.5, 0.5, 9})), Row::Closest, 9.0 - 6.0);
}

TEST(Measure, ClosestOnFreeShapesMatchesASampledSearch)
{
    Dice dice(7);
    const auto wave = [&]() -> TopoDS_Shape {
        const gp_Trsf where = dice.place();
        NCollection_Array1<gp_Pnt> points(1, 7);
        for (int i = 1; i <= 7; ++i) {
            points(i) = gp_Pnt(4.0 * i, dice.roll(-4, 4), dice.roll(-4, 4)).Transformed(where);
        }
        return BRepBuilderAPI_MakeEdge(GeomAPI_PointsToBSpline(points).Curve()).Edge();
    };
    const auto ellipse = [&]() -> TopoDS_Shape {
        return BRepBuilderAPI_MakeEdge(gp_Elips(gp_Ax2(), 10.0, 4.0).Transformed(dice.place())).Edge();
    };
    const auto torus = [&]() -> TopoDS_Shape {
        const TopoDS_Shape body =
            BRepBuilderAPI_Transform(BRepPrimAPI_MakeTorus(10.0, 3.0).Shape(), dice.place(), true).Shape();
        return partsOf(body, TopAbs_FACE).front();
    };
    const auto sampled = [](const TopoDS_Shape& shape) {
        std::vector<gp_Pnt> points;
        if (shape.ShapeType() == TopAbs_FACE) {
            constexpr int kSteps = 40;
            const BRepAdaptor_Surface surface(TopoDS::Face(shape));
            for (int i = 0; i <= kSteps; ++i) {
                for (int j = 0; j <= kSteps; ++j) {
                    points.push_back(surface.Value(
                        std::lerp(surface.FirstUParameter(), surface.LastUParameter(), static_cast<double>(i) / kSteps),
                        std::lerp(surface.FirstVParameter(), surface.LastVParameter(),
                                  static_cast<double>(j) / kSteps)));
                }
            }
        } else {
            const BRepAdaptor_Curve curve(TopoDS::Edge(shape));
            for (int i = 0; i <= 400; ++i) {
                points.push_back(curve.Value(std::lerp(curve.FirstParameter(), curve.LastParameter(), i / 400.0)));
            }
        }
        return points;
    };
    for (int round = 0; round < 10; ++round) {
        const TopoDS_Shape face = bumps(dice, dice.place());
        const std::vector<gp_Pnt> onFace = sampled(face);
        for (std::size_t k = 0; k < onFace.size(); k += 81) {
            EXPECT_NEAR(valueOf(measure(vertexAt(onFace[k]), face), Row::Closest), 0.0, 1e-5);
        }
        for (const TopoDS_Shape& other : {wave(), ellipse(), torus(), TopoDS_Shape(bumps(dice, dice.place()))}) {
            const Measured m = measure(face, other);
            ASSERT_EQ(m.main, Row::Closest);
            const StraightSpan& span = *m.find(Row::Closest)->span;
            EXPECT_NEAR(valueOf(measure(vertexAt(span.from), face), Row::Closest), 0.0, 1e-5);
            EXPECT_NEAR(valueOf(measure(vertexAt(span.to), other), Row::Closest), 0.0, 1e-5);
            double nearest = std::numeric_limits<double>::infinity();
            for (const gp_Pnt& point : sampled(other)) {
                for (const gp_Pnt& near : onFace) {
                    nearest = std::min(nearest, point.SquareDistance(near));
                }
            }
            EXPECT_LE(valueOf(m, Row::Closest), std::sqrt(nearest) + 1e-4) << round;
        }
    }
}

TEST(Topology, APointKnowsHowFarASplineFaceIs)
{
    constexpr int kSteps = 24;
    const auto expectAway = [](const TopoDS_Face& face, const std::vector<double>& offsets, int stride) {
        const BRepAdaptor_Surface surface(face);
        for (int i = 0; i <= kSteps; i += stride) {
            for (int j = 0; j <= kSteps; j += stride) {
                gp_Pnt point;
                gp_Vec du;
                gp_Vec dv;
                surface.D1(std::lerp(surface.FirstUParameter(), surface.LastUParameter(), i / double{kSteps}),
                           std::lerp(surface.FirstVParameter(), surface.LastVParameter(), j / double{kSteps}), point,
                           du, dv);
                const gp_Vec normal = du.Crossed(dv).Normalized();
                for (const double off : offsets) {
                    EXPECT_NEAR(distanceTo(point.Translated(normal * off), face), std::abs(off), kNear)
                        << i << " " << j;
                }
            }
        }
    };
    Dice dice(11);
    for (int round = 0; round < 6; ++round) {
        SCOPED_TRACE(round);
        expectAway(bumps(dice, dice.place()), {0.0}, 1);
        expectAway(bumps(dice, dice.place(), 0.1), {0.0, 0.05, -0.1}, 4);
    }
}

TEST(Topology, APointOnASplineEdgeIsNoDistanceAway)
{
    constexpr int kSteps = 200;
    Dice dice(3);
    for (int round = 0; round < 60; ++round) {
        for (const TopoDS_Shape& edge : partsOf(bumps(dice, dice.place()), TopAbs_EDGE)) {
            const BRepAdaptor_Curve curve(TopoDS::Edge(edge));
            for (int i = 0; i <= kSteps; ++i) {
                const double at = std::lerp(curve.FirstParameter(), curve.LastParameter(), i / double{kSteps});
                EXPECT_NEAR(distanceTo(curve.Value(at), edge), 0.0, kNear) << round << " " << i;
            }
        }
    }
}

TEST(Measure, ABrokenEdgeFailsAndDoesNotThrow)
{
    TopoDS_Edge broken;
    BRep_Builder().MakeEdge(broken);
    const TopoDS_Shape face = faceAt(makeBox(10.0, 10.0, 10.0), {5, 5, 10});
    for (const Measured& m : {measure(broken), measure(broken, face), measure(face, broken)}) {
        EXPECT_FALSE(m.main);
        EXPECT_EQ(m.stateOf(Row::Closest), RowState::Failed);
    }
}

bool spansBothPicks(Row row)
{
    constexpr std::array kRows{Row::Distance, Row::CenterToCenter, Row::ToCenter, Row::SmallestClearance,
                               Row::Wall,     Row::Step,           Row::Height,   Row::Closest,
                               Row::Gap};
    return std::ranges::find(kRows, row) != kRows.end();
}

double offEndless(const TopoDS_Shape& shape, const gp_Pnt& point)
{
    if (shape.ShapeType() == TopAbs_FACE) {
        const TopoDS_Face& face = TopoDS::Face(shape);
        if (const std::optional<gp_Ax3> plane = planarFrame(face)) {
            return gp_Pln(*plane).Distance(point);
        }
        const gp_Cylinder cylinder = BRepAdaptor_Surface(face).Cylinder();
        const double fromAxis = gp_Lin(cylinder.Axis()).Distance(point);
        return std::min(fromAxis, std::abs(fromAxis - cylinder.Radius()));
    }
    if (shape.ShapeType() == TopAbs_EDGE) {
        const BRepAdaptor_Curve curve(TopoDS::Edge(shape));
        if (curve.GetType() == GeomAbs_Line) {
            return gp_Lin(curve.Line()).Distance(point);
        }
        const double fromAxis = gp_Lin(curve.Circle().Axis()).Distance(point);
        return std::min(fromAxis, std::abs(fromAxis - curve.Circle().Radius()));
    }
    return distanceTo(point, shape);
}

TEST(Measure, EveryPairHoldsInBothOrders)
{
    const TopoDS_Shape box = steppedPlate();
    const TopoDS_Shape rounded = fillet(box, {*findEdge(box, {0, 0, 5}, 1e-4)}, 3.0);
    const TopoDS_Shape shape = chamfer(rounded, {*findEdge(rounded, {40, 10, 4}, 1e-4)}, 1.0);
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
            const Measured m = measure({a, shape}, {b, shape});
            const Measured back = measure({b, shape}, {a, shape});
            ASSERT_TRUE(m.main);
            ASSERT_NE(m.find(*m.main), nullptr);
            EXPECT_EQ(m.main, back.main);
            EXPECT_TRUE(m.failed.empty());
            ASSERT_EQ(m.rows.size(), back.rows.size());
            for (const MeasuredValue& value : m.rows) {
                EXPECT_NEAR(valueOf(back, otherRow(value.row)), isDelta(value.row) ? -value.value : value.value, 1e-5)
                    << toString(value.row);
                ASSERT_EQ(value.span.has_value(), unitOf(value.row) == MeasuredUnit::Length) << toString(value.row);
                if (value.span) {
                    EXPECT_NEAR(value.span->from.Distance(value.span->to), std::abs(value.value), kNear)
                        << toString(value.row);
                }
                if (spansBothPicks(value.row)) {
                    const bool exact = value.row == Row::Closest;
                    EXPECT_NEAR(exact ? distanceTo(value.span->from, a) : offEndless(a, value.span->from), 0.0, 1e-5)
                        << toString(value.row);
                    EXPECT_NEAR(exact ? distanceTo(value.span->to, b) : offEndless(b, value.span->to), 0.0, 1e-5)
                        << toString(value.row);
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
    EXPECT_FALSE(names.contains("play"));
    EXPECT_EQ(toString(Row::SmallestClearance), "smallest_clearance");
    EXPECT_EQ(toString(Row::DiameterDifference), "diameter_difference");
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
    for (const Measured& lost : {measure(TopoDS_Shape(), face), measure(face, box), measure(TopoDS_Shape()),
                                 measure(box), measure(partsOf(box, TopAbs_WIRE).front())}) {
        EXPECT_FALSE(lost.main);
        EXPECT_TRUE(lost.rows.empty());
        EXPECT_EQ(lost.stateOf(Row::Distance), RowState::Failed);
    }
}

TEST(Measure, ParallelFacesFindWhereTheyLieOverEachOther)
{
    const TopoDS_Shape plate = cut(makeBox(20.0, 20.0, 5.0), makeCylinder({10, 10, 0}, 6.0, 5.0));
    const TopoDS_Shape top = faceAt(plate, {1, 10, 5});
    const auto topOfBox = [](const gp_Pnt& corner, double dx, double dy) {
        const TopoDS_Shape box = boxAt(corner, dx, dy, 1.0);
        return faceAt(box, {corner.X() + dx / 2.0, corner.Y() + dy / 2.0, corner.Z() + 1.0});
    };
    const auto closest = [&](const TopoDS_Shape& other) {
        const double value = valueOf(measure(top, other), Row::Closest);
        EXPECT_NEAR(valueOf(measure(other, top), Row::Closest), value, kNear);
        return value;
    };
    EXPECT_NEAR(closest(faceAt(plate, {1, 10, 0})), 5.0, kNear);
    EXPECT_NEAR(closest(topOfBox({1, 9.9, 14}, 18.0, 0.2)), 10.0, kNear) << "a strip across the hole";
    EXPECT_NEAR(closest(topOfBox({-50, -50, 14}, 100.0, 100.0)), 10.0, kNear) << "a face around the whole plate";
    EXPECT_NEAR(closest(topOfBox({9, 9, 14}, 2.0, 2.0)), std::hypot(10.0, 6.0 - std::numbers::sqrt2), kNear)
        << "a face over the hole alone";
    EXPECT_NEAR(closest(topOfBox({30, 0, 14}, 5.0, 5.0)), std::hypot(10.0, 10.0), kNear) << "a face beside";
}

TEST(Measure, AWorkerMeasuresItsOwnCopies)
{
    const TopoDS_Shape shape = stairs();
    const TopoDS_Shape a = faceAt(shape, {5, 10, 12});
    const TopoDS_Shape b = faceAt(shape, {10, 10, 10});
    const OwnPicks own({a, shape}, {b, shape});
    ASSERT_EQ(own.picks().size(), 2U);
    EXPECT_FALSE(own.picks().front().shape.IsPartner(a));
    EXPECT_TRUE(own.picks().front().body.IsSame(own.picks().back().body));
    const std::optional<Measured> m = std::async(std::launch::async, [&] { return measureUnless({}, own); }).get();
    ASSERT_TRUE(m);
    const Measured expected = measure({a, shape}, {b, shape});
    ASSERT_EQ(m->rows.size(), expected.rows.size());
    for (const MeasuredValue& value : expected.rows) {
        EXPECT_NEAR(valueOf(*m, value.row), value.value, kNear) << toString(value.row);
    }
    const std::optional<Measured> alone = measureUnless({}, OwnPicks({a, shape}));
    ASSERT_TRUE(alone);
    expectMain(*alone, Row::Area, 200.0);
}

TEST(Measure, AStoppedMeasureGivesNothing)
{
    const TopoDS_Shape shape = stairs();
    const OwnPicks own({faceAt(shape, {5, 10, 12}), shape}, {faceAt(shape, {30, 10, 1}), shape});
    EXPECT_FALSE(measureUnless([] { return true; }, own));
    int asked = 0;
    EXPECT_FALSE(measureUnless([&] { return ++asked > 1; }, own)) << "stops while the search runs";
    EXPECT_TRUE(measureUnless([] { return false; }, own));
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
