// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/session/design_session.h"
#include "app/session/step_import.h"
#include "core/document.h"
#include "core/naming.h"
#include "core/parameter_table.h"
#include "core/recompute.h"
#include "core/references.h"
#include "core/serialization.h"
#include "core/shape_store.h"
#include "geometry/exchange.h"
#include "geometry/measure.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "sketch/build.h"
#include "sketch/profiles.h"

#include "../core/name_designs.h"

#include <gtest/gtest.h>

#include <QString>

#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace kalve137;
using namespace kalve137::core;
using namespace kalve137::core::test;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kVolumeTolerance = 0.1;
constexpr double kPlaceTolerance = 1e-6;
constexpr double kLengthTolerance = 1e-4;
constexpr double kPlate = 60.0 * 30.0 * 10.0;
constexpr double kRoundedPerLength = 4.0 - kPi;
constexpr const char* kEdgesGone = "The edges this feature uses no longer exist";
constexpr const char* kFacesGone = "The faces this feature uses no longer exist";
constexpr const char* kHolesGone = "The hole positions no longer exist";

struct FoundFace {
    const Body* body = nullptr;
    TopoDS_Face face;
};

struct FoundEdge {
    const Body* body = nullptr;
    TopoDS_Edge edge;
};

struct SizedRectangle {
    sketch::Id fromYAxis = 0;
    std::vector<sketch::Id> lines;
};

SizedRectangle addSizedRectangle(sketch::Sketch& s, double x0, double y0, double x1, double y1)
{
    const auto a = s.addPoint({x0, y0});
    const auto b = s.addPoint({x1, y0});
    const auto c = s.addPoint({x1, y1});
    const auto d = s.addPoint({x0, y1});
    const auto front = s.addLine(a, b);
    const auto right = s.addLine(b, c);
    const auto back = s.addLine(c, d);
    const auto left = s.addLine(d, a);
    s.addConstraint(ConstraintKind::Horizontal, {front});
    s.addConstraint(ConstraintKind::Vertical, {right});
    s.addConstraint(ConstraintKind::Horizontal, {back});
    s.addConstraint(ConstraintKind::Vertical, {left});
    s.addConstraint(ConstraintKind::Distance, {front}, x1 - x0);
    s.addConstraint(ConstraintKind::Distance, {left}, y1 - y0);
    if (y0 == 0.0) {
        s.addConstraint(ConstraintKind::Horizontal, {sketch::kOriginId, a});
    } else {
        s.addConstraint(ConstraintKind::VerticalDistance, {sketch::kOriginId, a}, std::abs(y0));
    }
    const auto fromYAxis = s.addConstraint(ConstraintKind::HorizontalDistance, {sketch::kOriginId, a}, x0);
    return {.fromYAxis = fromYAxis, .lines = {front, right, back, left}};
}

double chamfered(double distance, double length)
{
    return distance * distance / 2.0 * length;
}

double chamferedRim(double radius)
{
    return kPi * (radius + 1.0 / 3.0);
}

class EditTasks : public testing::TestWithParam<bool> {
protected:
    const Model& model() const { return m_session.model(); }

    void change(const std::function<void(Document&)>& edit)
    {
        ASSERT_TRUE(m_session.edit(QStringLiteral("Edit"), edit));
    }

    template <typename Data>
    void change(FeatureId id, const std::function<void(Data&)>& edit)
    {
        change([&](Document& doc) { edit(std::get<Data>(doc.find(id)->data)); });
    }

    void saveAndOpenAgain()
    {
        if (!GetParam()) {
            return;
        }
        ShapeStore shapes;
        m_session.reset(fromJson(toJson(m_session.document(), shapes), shapes), {});
    }

    FeatureId add(FeatureData data)
    {
        FeatureId id = 0;
        change([&](Document& doc) {
            auto* extrude = std::get_if<ExtrudeFeature>(&data);
            if (extrude != nullptr &&
                (extrude->operation == Operation::NewBody || extrude->operation == Operation::Join)) {
                extrude->bodyName = doc.takeBodyName();
            }
            if (auto* revolve = std::get_if<RevolveFeature>(&data)) {
                revolve->bodyName = doc.takeBodyName();
            }
            id = doc.add(std::move(data));
        });
        EXPECT_EQ(model().status.at(id).health, FeatureHealth::Ok) << model().status.at(id).message;
        return id;
    }

    std::optional<FoundFace> faceNear(const gp_Pnt& point) const
    {
        for (const Body& body : model().bodies) {
            if (const auto face = geometry::findFace(body.shape, point, kPlaceTolerance)) {
                return FoundFace{.body = &body, .face = *face};
            }
        }
        return std::nullopt;
    }

    std::optional<FoundEdge> edgeNear(const gp_Pnt& point) const
    {
        for (const Body& body : model().bodies) {
            if (const auto edge = geometry::findEdge(body.shape, point, kPlaceTolerance)) {
                return FoundEdge{.body = &body, .edge = *edge};
            }
        }
        return std::nullopt;
    }

    TopoRef clickedFace(const gp_Pnt& point) const
    {
        const auto found = faceNear(point);
        if (!found) {
            ADD_FAILURE() << "No face at " << point.X() << " " << point.Y() << " " << point.Z();
            return point;
        }
        return faceRef(*found->body, found->face, point);
    }

    TopoRef wholeFace(const gp_Pnt& point) const
    {
        const auto found = faceNear(point);
        return clickedFace(found ? geometry::facePoint(found->face) : point);
    }

    TopoRef wholeEdge(const gp_Pnt& point) const
    {
        const auto found = edgeNear(point);
        if (!found) {
            ADD_FAILURE() << "No edge at " << point.X() << " " << point.Y() << " " << point.Z();
            return point;
        }
        return edgeRef(*found->body, found->edge, geometry::edgeMidpoint(found->edge));
    }

    SketchFeature sketchOnFace(const gp_Pnt& point) const
    {
        SketchFeature data;
        data.face = clickedFace(point);
        data.planeName = "Face";
        if (const auto found = faceNear(point)) {
            data.plane = geometry::planarFrame(found->face).value_or(data.plane);
        }
        return data;
    }

    FeatureId addRectangleOn(SketchFeature data, double x0, double y0, double x1, double y1)
    {
        addSides(data.sketch, x0, y0, x1, y1);
        return add(std::move(data));
    }

    ProfileRef profilesAt(FeatureId sketch, const std::vector<sketch::Vec2>& points) const
    {
        const SketchState& state = model().sketches.at(sketch);
        ProfileRef profiles;
        profiles.sketch = sketch;
        for (const sketch::Vec2& point : points) {
            const auto index = sketch::profileAt(state.profiles, state.plane, point);
            const auto pick = index ? profilePick(state, *index) : std::nullopt;
            if (pick) {
                profiles.seeds.add(*pick);
            } else {
                ADD_FAILURE() << "No profile at " << point.x << " " << point.y;
            }
        }
        return profiles;
    }

    FeatureId addExtrudeOf(FeatureId sketch, const std::vector<sketch::Vec2>& points, double distance, Operation op)
    {
        ExtrudeFeature data;
        data.profiles = profilesAt(sketch, points);
        data.distance = distance;
        data.operation = op;
        return add(std::move(data));
    }

    FeatureId addBox(double x0, double y0, double x1, double y1, double height, Operation op = Operation::NewBody)
    {
        const FeatureId sketch = addRectangleOn({}, x0, y0, x1, y1);
        return addExtrudeOf(sketch, {{(x0 + x1) / 2.0, (y0 + y1) / 2.0}}, height, op);
    }

    FeatureId addPlate() { return addBox(0, 0, 60, 30, 10); }

    FeatureId addHole(const gp_Pnt& point, double diameter, std::optional<double> depth)
    {
        HoleFeature data;
        data.facePoints.add(clickedFace(point));
        data.diameter = diameter;
        data.throughAll = !depth;
        data.depth = depth.value_or(data.depth);
        data.tipAngle = 0.0;
        return add(std::move(data));
    }

    FeatureId addPull(const gp_Pnt& point) { return add(OffsetFaceFeature{{wholeFace(point)}, 2.0}); }

    FeatureId addChamfer(const gp_Pnt& point, double distance)
    {
        return add(ChamferFeature{{wholeEdge(point)}, distance});
    }

    void moveSide(FeatureId sketch, double sketch::Vec2::* axis, double from, double to)
    {
        change<SketchFeature>(sketch, [&](SketchFeature& data) {
            int moved = 0;
            for (const auto& [id, point] : std::map(data.sketch.points())) {
                if (id != sketch::kOriginId && std::abs(point.pos.*axis - from) < kPlaceTolerance) {
                    data.sketch.point(id)->pos.*axis = to;
                    ++moved;
                }
            }
            EXPECT_EQ(moved, 2);
        });
    }

    void rollBackTo(FeatureId id)
    {
        change([&](Document& doc) { doc.setMarker(static_cast<std::size_t>(doc.indexOf(id))); });
    }

    void rollForward()
    {
        change([](Document& doc) { doc.setMarker(doc.features().size()); });
    }

    void expectPart(double volume, int solids) const
    {
        EXPECT_NEAR(totalVolume(model()), volume, kVolumeTolerance);
        int count = 0;
        for (const Body& body : model().bodies) {
            for (TopExp_Explorer it(body.shape, TopAbs_SOLID); it.More(); it.Next()) {
                ++count;
            }
        }
        EXPECT_EQ(count, solids);
    }

    void expectRight(double volume, int solids) const
    {
        for (const auto& [id, status] : model().status) {
            EXPECT_EQ(status.health, FeatureHealth::Ok)
                << m_session.document().find(id)->name << ": " << status.message;
        }
        expectPart(volume, solids);
    }

    void expectLoud(FeatureId id, const std::string& message, double volume, int solids) const
    {
        const FeatureStatus& status = model().status.at(id);
        EXPECT_EQ(status.health, FeatureHealth::Failed);
        EXPECT_EQ(status.message, message);
        expectPart(volume, solids);
    }

    void expectHeights(double lowest, double highest) const
    {
        double low = std::numeric_limits<double>::max();
        double high = std::numeric_limits<double>::lowest();
        for (const Body& body : model().bodies) {
            const geometry::BodyProperties properties = geometry::properties(body.shape);
            low = std::min(low, properties.boxMin.Z());
            high = std::max(high, properties.boxMax.Z());
        }
        EXPECT_NEAR(low, lowest, kLengthTolerance);
        EXPECT_NEAR(high, highest, kLengthTolerance);
    }

    void expectFace(const gp_Pnt& point, double area) const
    {
        const auto found = faceNear(point);
        ASSERT_TRUE(found) << "No face at " << point.X() << " " << point.Y() << " " << point.Z();
        EXPECT_NEAR(geometry::area(found->face), area, kVolumeTolerance);
    }

    void expectEdge(const gp_Pnt& point, double length) const
    {
        const auto found = edgeNear(point);
        ASSERT_TRUE(found) << "No edge at " << point.X() << " " << point.Y() << " " << point.Z();
        EXPECT_NEAR(geometry::length(found->edge), length, kLengthTolerance);
    }

    void expectNoFace(const gp_Pnt& point) const { EXPECT_FALSE(faceNear(point)); }

    double distanceBetween(const gp_Pnt& first, const gp_Pnt& second) const
    {
        const auto a = faceNear(first);
        const auto b = faceNear(second);
        if (!a || !b) {
            ADD_FAILURE() << "No wall to measure";
            return 0.0;
        }
        const geometry::Measured measured =
            geometry::measure({.shape = a->face, .body = a->body->shape}, {.shape = b->face, .body = b->body->shape});
        const geometry::MeasuredValue* distance = measured.find(geometry::MeasuredRow::Distance);
        EXPECT_NE(distance, nullptr);
        return distance != nullptr ? distance->value : 0.0;
    }

    app::DesignSession m_session;
};

INSTANTIATE_TEST_SUITE_P(Design, EditTasks, testing::Bool(),
                         [](const testing::TestParamInfo<bool>& run) { return run.param ? "Saved" : "Open"; });

} // namespace

TEST_P(EditTasks, NotchReachesAChamferedEdge)
{
    addPlate();
    const FeatureId sketch = addRectangleOn({}, 5, 10, 9, 30);
    addExtrudeOf(sketch, {{7, 20}}, 4.0, Operation::Cut);
    addChamfer(gp_Pnt(30, 0, 0), 2.0);
    expectRight(kPlate - 4.0 * 20.0 * 4.0 - chamfered(2.0, 60), 1);
    saveAndOpenAgain();

    moveSide(sketch, &sketch::Vec2::y, 10, 0);
    expectRight(kPlate - 4.0 * 30.0 * 4.0 - chamfered(2.0, 5 + 51), 1);
    expectEdge(gp_Pnt(2.5, 2, 0), 5);
    expectEdge(gp_Pnt(34.5, 2, 0), 51);
}

TEST_P(EditTasks, TwoEdgePiecesBecomeOne)
{
    addPlate();
    const FeatureId sketch = addRectangleOn(sketchOnFace(gp_Pnt(30, 15, 10)), 28, 0, 32, 30);
    addExtrudeOf(sketch, {{30, 15}}, -4.0, Operation::Cut);
    add(FilletFeature{{FilletSet{{wholeEdge(gp_Pnt(14, 0, 10)), wholeEdge(gp_Pnt(46, 0, 10))}, 2.0}}});
    expectRight(kPlate - 480.0 - 56.0 * kRoundedPerLength, 1);
    saveAndOpenAgain();

    moveSide(sketch, &sketch::Vec2::y, 0, 10);
    expectRight(kPlate - 4.0 * 20.0 * 4.0 - 60.0 * kRoundedPerLength, 1);
    expectEdge(gp_Pnt(30, 2, 10), 60);
    expectEdge(gp_Pnt(30, 0, 8), 60);
}

TEST_P(EditTasks, SlotOffAndOnAgain)
{
    addPlate();
    const FeatureId slot = addBox(28, 0, 32, 30, 4.0, Operation::Cut);
    addPull(gp_Pnt(14, 15, 0));
    const double pulled = kPlate - 480.0 + 28.0 * 30.0 * 2.0;
    expectRight(pulled, 1);
    saveAndOpenAgain();

    change([&](Document& doc) { doc.find(slot)->suppressed = true; });
    change([&](Document& doc) { doc.find(slot)->suppressed = false; });
    expectRight(pulled, 1);
    expectFace(gp_Pnt(14, 15, -2), 28.0 * 30.0);
    expectFace(gp_Pnt(46, 15, 0), 28.0 * 30.0);
}

TEST_P(EditTasks, SymmetricAndBack)
{
    const FeatureId pad = addBox(0, 0, 40, 20, -10.0);
    addPull(gp_Pnt(20, 10, 0));
    const double pulled = 40.0 * 20.0 * 12.0;
    expectRight(pulled, 1);
    expectHeights(-10, 2);
    saveAndOpenAgain();

    change<ExtrudeFeature>(pad, [](ExtrudeFeature& data) { data.extent = ExtrudeExtent::Symmetric; });
    expectRight(pulled, 1);
    expectHeights(-5, 7);
    change<ExtrudeFeature>(pad, [](ExtrudeFeature& data) { data.extent = ExtrudeExtent::OneSide; });
    expectRight(pulled, 1);
    expectHeights(-10, 2);
}

TEST_P(EditTasks, TheFaceUnderAHoleIsCutAway)
{
    addPlate();
    const FeatureId padSketch = addRectangleOn(sketchOnFace(gp_Pnt(50, 15, 10)), 40, 0, 60, 30);
    addExtrudeOf(padSketch, {{50, 15}}, 5.0, Operation::Join);
    const FeatureId cutSketch = addRectangleOn(sketchOnFace(gp_Pnt(50, 15, 15)), 55, 0, 60, 30);
    addExtrudeOf(cutSketch, {{57.5, 15}}, -5.0, Operation::Cut);
    const FeatureId hole = addHole(gp_Pnt(48, 15, 15), 6.0, 3.0);
    expectRight(kPlate + 3000.0 - 750.0 - kPi * 9.0 * 3.0, 1);
    saveAndOpenAgain();

    moveSide(cutSketch, &sketch::Vec2::x, 55, 40);
    expectLoud(hole, kHolesGone, kPlate, 1);
    expectHeights(0, 10);
}

TEST_P(EditTasks, ARedPocketFloorIsSplit)
{
    addPlate();
    const FeatureId pocket = addRectangleOn(sketchOnFace(gp_Pnt(30, 15, 10)), 10, 5, 50, 25);
    addExtrudeOf(pocket, {{30, 15}}, -4.0, Operation::Cut);
    const FeatureId rib = addRectangleOn(sketchOnFace(gp_Pnt(20, 15, 6)), 28, 5, 32, 15);
    addExtrudeOf(rib, {{30, 10}}, 4.0, Operation::Join);
    add(AppearanceFeature{{}, {wholeFace(gp_Pnt(20, 15, 6))}, geometry::Color{1.0, 0.0, 0.0}});
    const auto expectRed = [&](double wanted) {
        double red = 0.0;
        for (const Body& body : model().bodies) {
            for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
                const TopoDS_Face& face = TopoDS::Face(it.Current());
                if (body.faceColors.find(face)) {
                    red += geometry::area(face);
                    EXPECT_NEAR(geometry::facePoint(face).Z(), 6.0, kPlaceTolerance);
                }
            }
        }
        EXPECT_NEAR(red, wanted, kVolumeTolerance);
    };
    expectRight(kPlate - 3200.0 + 4.0 * 10.0 * 4.0, 1);
    expectRed(760);
    saveAndOpenAgain();

    moveSide(rib, &sketch::Vec2::y, 15, 25);
    expectRight(kPlate - 3200.0 + 4.0 * 20.0 * 4.0, 1);
    expectRed(720);
    expectFace(gp_Pnt(19, 15, 6), 360);
    expectFace(gp_Pnt(41, 15, 6), 360);
}

TEST_P(EditTasks, ASlotMadeAgainBeforeAFilletInPlaceOfAReorder)
{
    addPlate();
    const FeatureId fillet = add(FilletFeature{{FilletSet{{wholeEdge(gp_Pnt(30, 0, 10))}, 2.0}}});
    const auto addSlot = [&] {
        PlaneFeature raised;
        raised.baseName = "XY";
        raised.offset = 6.0;
        SketchFeature data;
        data.planeName = "Plane";
        data.planeFeature = add(std::move(raised));
        data.plane = model().planes.at(data.planeFeature).frame;
        const FeatureId plane = data.planeFeature;
        const FeatureId sketch = addRectangleOn(std::move(data), 28, 0, 32, 30);
        const FeatureId cut = addExtrudeOf(sketch, {{30, 15}}, 4.0, Operation::Cut);
        return std::vector{cut, sketch, plane};
    };
    const std::vector<FeatureId> slot = addSlot();
    const double expected = kPlate - 480.0 - 56.0 * kRoundedPerLength;
    expectRight(expected, 1);
    saveAndOpenAgain();

    for (const FeatureId id : slot) {
        change([&](Document& doc) { doc.remove(id); });
    }
    rollBackTo(fillet);
    addSlot();
    rollForward();
    expectRight(expected, 1);
    expectEdge(gp_Pnt(14, 2, 10), 28);
    expectEdge(gp_Pnt(46, 2, 10), 28);
}

TEST_P(EditTasks, PatternCountDownAndUp)
{
    const FeatureId pad = addBox(0, 0, 10, 10, 10);
    PatternFeature row;
    row.body = {pad, 0};
    row.count = 4;
    row.spacing = 20.0;
    const FeatureId pattern = add(row);
    const FeatureId chamfer = addChamfer(gp_Pnt(50, 5, 10), 1.0);
    expectRight(4000.0 - chamfered(1.0, 10), 4);
    saveAndOpenAgain();

    change<PatternFeature>(pattern, [](PatternFeature& data) { data.count = 2; });
    expectLoud(chamfer, kEdgesGone, 2000, 2);
    change<PatternFeature>(pattern, [](PatternFeature& data) { data.count = 4; });
    expectRight(4000.0 - chamfered(1.0, 10), 4);
    expectEdge(gp_Pnt(49, 5, 10), 10);
    expectEdge(gp_Pnt(50, 5, 9), 10);
}

TEST_P(EditTasks, MirroredBossesMoveApart)
{
    addBox(-30, -15, 30, 15, 10);
    SketchFeature data = sketchOnFace(gp_Pnt(0, 0, 10));
    const SizedRectangle original = addSizedRectangle(data.sketch, 10, -5, 20, 5);
    const auto axis = data.sketch.addLine(sketch::kOriginId, data.sketch.addPoint({0, 40}), true);
    data.sketch.addConstraint(ConstraintKind::Vertical, {axis});
    ASSERT_TRUE(sketch::addMirror(data.sketch, original.lines, axis));
    const FeatureId sketch = add(std::move(data));
    addExtrudeOf(sketch, {{15, 0}, {-15, 0}}, 5.0, Operation::Join);
    addChamfer(gp_Pnt(-20, 0, 15), 1.0);
    const double expected = kPlate + 1000.0 - chamfered(1.0, 10);
    expectRight(expected, 1);
    saveAndOpenAgain();

    change<SketchFeature>(sketch,
                          [&](SketchFeature& edited) { edited.sketch.constraint(original.fromYAxis)->value = 18.0; });
    expectRight(expected, 1);
    expectFace(gp_Pnt(-22, 0, 15), 90);
    expectEdge(gp_Pnt(-27, 0, 15), 10);
    expectEdge(gp_Pnt(-18, 0, 15), 10);
    expectFace(gp_Pnt(23, 0, 15), 100);
}

TEST_P(EditTasks, ASlotSplitsTheFaceWithAHole)
{
    addPlate();
    const FeatureId sketch = addRectangleOn(sketchOnFace(gp_Pnt(10, 10, 10)), 28, 15, 32, 30);
    addExtrudeOf(sketch, {{30, 22}}, -4.0, Operation::Cut);
    const double drilled = kPi * 9.0 * 5.0;
    addHole(gp_Pnt(14, 15, 10), 6.0, 5.0);
    expectRight(kPlate - 240.0 - drilled, 1);
    saveAndOpenAgain();

    moveSide(sketch, &sketch::Vec2::y, 15, 0);
    expectRight(kPlate - 480.0 - drilled, 1);
    expectFace(gp_Pnt(14, 15, 5), kPi * 9.0);
    expectFace(gp_Pnt(17, 15, 7), 2.0 * kPi * 3.0 * 5.0);
    expectFace(gp_Pnt(11, 15, 7), 2.0 * kPi * 3.0 * 5.0);
}

TEST_P(EditTasks, AShelledBoxGrows)
{
    const FeatureId pad = addBox(0, 0, 40, 30, 20);
    add(ShellFeature{{wholeFace(gp_Pnt(20, 15, 20))}, 2.0});
    expectRight(24000.0 - 36.0 * 26.0 * 18.0, 1);
    saveAndOpenAgain();

    change<ExtrudeFeature>(pad, [](ExtrudeFeature& data) { data.distance = 50.0; });
    expectRight(60000.0 - 36.0 * 26.0 * 48.0, 1);
    expectNoFace(gp_Pnt(20, 15, 50));
    expectFace(gp_Pnt(20, 15, 2), 36.0 * 26.0);
    expectHeights(0, 50);
}

TEST_P(EditTasks, AMovedBodyTurnsAround)
{
    const FeatureId pad = addBox(0, 0, 40, 20, 10);
    const FeatureId sketch = addRectangleOn(sketchOnFace(gp_Pnt(20, 10, 10)), 10, 0, 14, 20);
    addExtrudeOf(sketch, {{12, 10}}, -4.0, Operation::Cut);
    MoveFeature turn;
    turn.bodies.add(MovedBody(pad, 0));
    turn.angleDegrees = 90.0;
    turn.pivot = gp_Pnt(20, 10, 0);
    const FeatureId turned = add(std::move(turn));
    addPull(gp_Pnt(20, -5, 10));
    const double expected = 8000.0 - 320.0 + 400.0;
    expectRight(expected, 1);
    saveAndOpenAgain();

    change<MoveFeature>(turned, [](MoveFeature& data) { data.angleDegrees = 270.0; });
    expectRight(expected, 1);
    expectFace(gp_Pnt(20, 25, 12), 200);
    expectFace(gp_Pnt(20, 3, 10), 26.0 * 20.0);
}

TEST_P(EditTasks, AJoinedTopGetsAStep)
{
    const FeatureId blockA = addBox(0, 0, 20, 20, 10);
    addBox(20, 0, 40, 20, 10, Operation::Join);
    SketchFeature data = sketchOnFace(gp_Pnt(30, 10, 10));
    data.sketch.addCircle(data.sketch.addPoint({30, 10}), 4.0);
    const FeatureId sketch = add(std::move(data));
    addExtrudeOf(sketch, {{30, 10}}, 5.0, Operation::Join);
    const double boss = kPi * 16.0 * 5.0;
    expectRight(8000.0 + boss, 1);
    saveAndOpenAgain();

    change<ExtrudeFeature>(blockA, [](ExtrudeFeature& edited) { edited.distance = 14.0; });
    expectRight(5600.0 + 4000.0 + boss, 1);
    expectFace(gp_Pnt(30, 10, 15), kPi * 16.0);
    expectHeights(0, 15);
}

TEST_P(EditTasks, ACombinedBodyKeepsItsFilletWhenItGrows)
{
    const FeatureId base = addBox(0, 0, 40, 20, 10);
    const FeatureId tower = addBox(20, 0, 30, 20, 25);
    CombineFeature data;
    data.target = {base, 0};
    data.tools.add({tower, 0});
    const FeatureId combine = add(std::move(data));
    FilletFeature rounded;
    rounded.sets = {{{wholeEdge(gp_Pnt(20, 10, 25))}, 2.0}};
    add(std::move(rounded));
    const double removed = kRoundedPerLength * 20.0;
    expectRight(8000.0 + 3000.0 - removed, 1);
    saveAndOpenAgain();

    change<ExtrudeFeature>(tower, [](ExtrudeFeature& edited) { edited.distance = 32.0; });
    expectRight(8000.0 + 4400.0 - removed, 1);
    expectHeights(0, 32);
    expectNoFace(gp_Pnt(20, 10, 32));

    change<CombineFeature>(combine, [](CombineFeature& edited) { edited.keepTools = true; });
    expectLoud(m_session.document().features().back().id, kEdgesGone, 8000.0 + 4400.0 + 6400.0, 2);
}

TEST_P(EditTasks, ACutBodyKeepsTheFilletOnItsWall)
{
    const FeatureId base = addBox(0, 0, 40, 20, 10);
    const FeatureId slotted = addBox(15, 0, 25, 20, 6);
    CombineFeature data;
    data.target = {base, 0};
    data.tools.add({slotted, 0});
    data.operation = Operation::Cut;
    add(std::move(data));
    FilletFeature rounded;
    rounded.sets = {{{wholeEdge(gp_Pnt(15, 10, 0))}, 2.0}};
    add(std::move(rounded));
    const double removed = kRoundedPerLength * 20.0;
    expectRight(8000.0 - 1200.0 - removed, 1);
    saveAndOpenAgain();

    change<ExtrudeFeature>(slotted, [](ExtrudeFeature& edited) { edited.distance = 8.0; });
    expectRight(8000.0 - 1600.0 - removed, 1);
    expectNoFace(gp_Pnt(15, 10, 0));
}

TEST_P(EditTasks, ABodyOfItsOwnBecomesAJoin)
{
    addBox(0, 0, 20, 20, 10);
    const FeatureId blockB = addBox(20, 0, 40, 20, 10);
    addHole(gp_Pnt(30, 10, 10), 8.0, std::nullopt);
    addChamfer(gp_Pnt(34, 10, 10), 1.0);
    const double expected = 8000.0 - kPi * 16.0 * 10.0 - chamferedRim(4);
    expectRight(expected, 2);
    saveAndOpenAgain();

    change<ExtrudeFeature>(blockB, [](ExtrudeFeature& data) { data.operation = Operation::Join; });
    expectRight(expected, 1);
    expectEdge(gp_Pnt(35, 10, 10), 10.0 * kPi);
    expectEdge(gp_Pnt(34, 10, 0), 8.0 * kPi);
}

TEST_P(EditTasks, ADistanceThatChangesSignIsRefused)
{
    const auto trySetting = [&](const std::function<std::optional<ExpressionError>(Document&)>& edit) {
        return m_session.tryEdit(QStringLiteral("Edit"), edit);
    };
    for (const auto& [name, text] : {std::pair{"a", "20 mm"}, std::pair{"b", "15 mm"}, std::pair{"shift", "a - b"}}) {
        ASSERT_FALSE(trySetting([&](Document& doc) { return addParameter(doc, name, text); }));
    }
    addBox(-30, -15, 30, 15, 10);
    SketchFeature data = sketchOnFace(gp_Pnt(0, 0, 10));
    const auto point = data.sketch.addPoint({5, 0});
    data.sketch.addConstraint(ConstraintKind::Horizontal, {sketch::kOriginId, point});
    const auto across = data.sketch.addConstraint(ConstraintKind::HorizontalDistance, {sketch::kOriginId, point}, 5.0);
    const FeatureId sketch = add(std::move(data));
    ASSERT_FALSE(trySetting([&](Document& doc) { return setFieldExpression(doc, {sketch, {}, across}, "shift"); }));
    HoleFeature drill;
    drill.sketch = sketch;
    drill.sketchPoints.add(point);
    drill.diameter = 6.0;
    drill.throughAll = true;
    add(std::move(drill));
    const double expected = kPlate - kPi * 9.0 * 10.0;
    expectRight(expected, 1);
    expectFace(gp_Pnt(8, 0, 5), 2.0 * kPi * 3.0 * 10.0);
    saveAndOpenAgain();

    const auto refused = trySetting([](Document& doc) { return setParameterExpression(doc, "a", "10 mm"); });
    ASSERT_TRUE(refused);
    EXPECT_EQ(refused->message, m_session.document().find(sketch)->name + " horizontal distance 5 mm can't be -5 mm");
    EXPECT_EQ(m_session.document().parameter("a")->expression, "20 mm");
    expectRight(expected, 1);
    expectFace(gp_Pnt(8, 0, 5), 2.0 * kPi * 3.0 * 10.0);
}

TEST_P(EditTasks, ABossAndAHoleOnAnImportedPlate)
{
    const std::filesystem::path path =
        std::filesystem::path(KALVE137_SOURCE_DIR) / "tests" / "core" / "fixtures" / "plate_100_holes.step";
    add(app::importFeature(path, geometry::readStep(path).parts));
    const double imported = (10000.0 - 16.0 * (4.0 - kPi) - 100.0 * 9.0 * kPi) * 10.0;
    expectRight(imported, 1);
    const FeatureId sketch = addRectangleOn(sketchOnFace(gp_Pnt(50, 50, 10)), 44, 44, 56, 56);
    const FeatureId boss = addExtrudeOf(sketch, {{50, 50}}, 5.0, Operation::Join);
    addHole(gp_Pnt(50, 50, 15), 6.0, 3.0);
    addChamfer(gp_Pnt(53, 50, 15), 1.0);
    const double removed = kPi * 9.0 * 3.0 + chamferedRim(3);
    expectRight(imported + 144.0 * 5.0 - removed, 1);
    saveAndOpenAgain();

    change<ExtrudeFeature>(boss, [](ExtrudeFeature& data) { data.distance = 9.0; });
    expectRight(imported + 144.0 * 9.0 - removed, 1);
    expectFace(gp_Pnt(50, 50, 16), 9.0 * kPi);
    expectEdge(gp_Pnt(54, 50, 19), 8.0 * kPi);
    expectEdge(gp_Pnt(5, 8, 10), 6.0 * kPi);
}

TEST_P(EditTasks, WallsMeasuredAgainAfterASlotMoved)
{
    addPlate();
    SketchFeature data = sketchOnFace(gp_Pnt(30, 15, 10));
    const SizedRectangle first = addSizedRectangle(data.sketch, 10, 0, 14, 30);
    addSizedRectangle(data.sketch, 40, 0, 44, 30);
    const FeatureId sketch = add(std::move(data));
    addExtrudeOf(sketch, {{12, 15}, {42, 15}}, -4.0, Operation::Cut);
    expectRight(kPlate - 960.0, 1);
    EXPECT_NEAR(distanceBetween(gp_Pnt(14, 15, 8), gp_Pnt(40, 15, 8)), 26.0, kLengthTolerance);
    saveAndOpenAgain();

    change<SketchFeature>(sketch,
                          [&](SketchFeature& edited) { edited.sketch.constraint(first.fromYAxis)->value = 20.0; });
    expectRight(kPlate - 960.0, 1);
    EXPECT_NEAR(distanceBetween(gp_Pnt(24, 15, 8), gp_Pnt(40, 15, 8)), 16.0, kLengthTolerance);
}

TEST_P(EditTasks, ALostHalfDoesNotComeBackElsewhere)
{
    addPlate();
    const FeatureId sketch = addRectangleOn({}, 28, 0, 32, 30);
    addExtrudeOf(sketch, {{30, 15}}, 4.0, Operation::Cut);
    const FeatureId pull = addPull(gp_Pnt(14, 15, 0));
    expectRight(kPlate - 480.0 + 1680.0, 1);
    saveAndOpenAgain();

    moveSide(sketch, &sketch::Vec2::x, 28, 0);
    expectLoud(pull, kFacesGone, 14160, 1);
    rollBackTo(pull);
    addBox(45, 0, 49, 30, 4.0, Operation::Cut);
    rollForward();
    expectLoud(pull, kFacesGone, 13680, 1);
    expectHeights(0, 10);
}

TEST_P(EditTasks, AStepEdgeDisappears)
{
    addBox(0, 0, 20, 20, 10);
    const FeatureId blockB = addBox(20, 0, 40, 20, 6, Operation::Join);
    const FeatureId chamfer = addChamfer(gp_Pnt(20, 10, 10), 2.0);
    expectRight(6400.0 - chamfered(2.0, 20), 1);
    saveAndOpenAgain();

    change<ExtrudeFeature>(blockB, [](ExtrudeFeature& data) { data.distance = 10.0; });
    expectLoud(chamfer, kEdgesGone, 8000, 1);
}

TEST_P(EditTasks, AFullTurnBecomesAHalfTurn)
{
    SketchFeature data;
    data.plane = originPlane(OriginPlane::XZ);
    data.planeName = "XZ";
    const FeatureId sketch = addRectangleOn(std::move(data), 5, 0, 15, 10);
    RevolveFeature turn;
    turn.profiles = profilesAt(sketch, {{10, 5}});
    const FeatureId ring = add(std::move(turn));
    addChamfer(gp_Pnt(0, 15, 10), 1.0);
    const double full = 2000.0 * kPi - kPi * (15.0 - 1.0 / 3.0);
    expectRight(full, 1);
    saveAndOpenAgain();

    change<RevolveFeature>(ring, [](RevolveFeature& edited) { edited.angleDegrees = 180.0; });
    expectRight(full / 2.0, 1);
    expectEdge(gp_Pnt(0, 14, 10), 14.0 * kPi);
    expectEdge(gp_Pnt(0, 15, 9), 15.0 * kPi);
    expectEdge(gp_Pnt(0, 5, 10), 5.0 * kPi);
}
