// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/document.h"
#include "core/naming.h"
#include "core/parameter_table.h"
#include "core/recompute.h"
#include "core/references.h"
#include "core/serialization.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "sketch/profiles.h"

#include "../geometry/free_shapes.h"
#include "name_designs.h"

#include <gtest/gtest.h>

#include <BRepAdaptor_Surface.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <numbers>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace kalve137;
using namespace kalve137::core;
using namespace kalve137::core::test;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kHoleRadius = 3.0;
constexpr const char* kFacesGone = "The faces this feature uses no longer exist";
constexpr const char* kEdgesGone = "The edges this feature uses no longer exist";
constexpr double kRounding = 2.0;
constexpr const char* kFaceByPlace = "1 of the selected faces was found by its place only, check it";

template <typename Data>
Data& dataOf(Document& doc, FeatureId id)
{
    return std::get<Data>(doc.find(id)->data);
}

FeatureStatus statusOf(const Document& doc, FeatureId id)
{
    return recompute(doc).status.at(id);
}

void expectOk(const Document& doc, FeatureId id)
{
    const FeatureStatus status = statusOf(doc, id);
    EXPECT_EQ(status.health, FeatureHealth::Ok) << status.message;
}

void expectFailed(const Document& doc, FeatureId id, const std::string& message)
{
    const FeatureStatus status = statusOf(doc, id);
    EXPECT_EQ(status.health, FeatureHealth::Failed);
    EXPECT_EQ(status.message, message);
}

void expectWarning(const Document& doc, FeatureId id, const std::string& message)
{
    const FeatureStatus status = statusOf(doc, id);
    EXPECT_EQ(status.health, FeatureHealth::Warning);
    EXPECT_EQ(status.message, message);
}

void expectEdgeAt(const Model& model, const TopoRef& ref, const gp_Pnt& middle)
{
    const std::optional<EdgeHit> hit = resolveEdge(model.bodies, ref);
    ASSERT_TRUE(hit.has_value());
    EXPECT_FALSE(hit->placeOnly);
    const gp_Pnt at = geometry::edgeMidpoint(hit->edge);
    EXPECT_LT(at.Distance(middle), 1e-6) << at.X() << " " << at.Y() << " " << at.Z();
}

double roundedOff(double length)
{
    return (1.0 - kPi / 4.0) * kRounding * kRounding * length;
}

double coneRing(double distance)
{
    return kPi * distance * distance * (kHoleRadius + distance / 3.0);
}

double holeVolume(const HoleFeature& hole)
{
    const double shaft = kPi * kHoleRadius * kHoleRadius * Size{}.height;
    const double head = hole.headDiameter / 2.0;
    return hole.kind == HoleKind::Simple ? shaft
                                         : shaft + kPi * (head * head - kHoleRadius * kHoleRadius) * hole.headDepth;
}

FeatureId addSlab(Document& doc, double x0, double x1, double height, Operation op = Operation::NewBody)
{
    return addExtrude(doc, addRectangle(doc, x0, 0, x1, 10), {(x0 + x1) / 2.0, 5}, height, op);
}

FeatureId addPattern(Document& doc, BodyKey body, PatternKind kind, AxisKind axis, int count, double spacing)
{
    PatternFeature pattern;
    pattern.body = body;
    pattern.kind = kind;
    pattern.axis.kind = axis;
    pattern.count = count;
    pattern.spacing = spacing;
    pattern.angleDegrees = 360.0;
    return doc.add(pattern);
}

FeatureId addThroughSlot(Document& doc, double from)
{
    const FeatureId sketch = addRectangle(doc, from, -5, from + 4.0, 35);
    const FeatureId slot = addExtrude(doc, sketch, {from + 2.0, 15}, 3.0, Operation::Cut);
    dataOf<ExtrudeFeature>(doc, slot).end = ExtrudeEnd::All;
    return slot;
}

void insertBefore(Document& doc, FeatureId later, const std::function<void()>& add)
{
    doc.setMarker(static_cast<std::size_t>(doc.indexOf(later)));
    add();
    doc.setMarker(doc.features().size());
}

enum class LaterFeature { Built, Suppressed, RolledBack };

void editBefore(Document& doc, FeatureId later, LaterFeature state, const std::vector<std::function<void()>>& edits)
{
    const auto saveAndOpen = [&] {
        settle(doc, recompute(doc));
        ShapeStore shapes;
        doc = fromJson(toJson(doc, shapes), shapes);
    };
    const auto putAway = [&](bool away) {
        if (state == LaterFeature::Suppressed) {
            doc.find(later)->suppressed = away;
        }
        const bool rolledBack = away && state == LaterFeature::RolledBack;
        doc.setMarker(rolledBack ? static_cast<std::size_t>(doc.indexOf(later)) : doc.features().size());
    };
    saveAndOpen();
    putAway(true);
    for (const std::function<void()>& edit : edits) {
        saveAndOpen();
        insertBefore(doc, later, edit);
        putAway(true);
    }
    saveAndOpen();
    putAway(false);
}

void redraw(Document& doc, FeatureId sketch, double x0, double y0, double x1, double y1)
{
    sketch::Sketch drawn;
    addSides(drawn, x0, y0, x1, y1);
    dataOf<SketchFeature>(doc, sketch).sketch = drawn;
}

} // namespace
TEST(Naming, AHoleWallStaysWhenAnEarlierHoleLeaves)
{
    const double chamfered = 0.5;
    for (const bool onSketch : {true, false}) {
        SCOPED_TRACE(onSketch ? "sketch points" : "face points");
        Block b = block();
        HoleFeature hole;
        hole.diameter = 2.0 * kHoleRadius;
        hole.throughAll = true;
        hole.headDiameter = 9.0;
        hole.headDepth = 2.0;
        if (onSketch) {
            SketchFeature points;
            points.plane = gp_Ax3(gp_Pnt(0, 0, 10), gp::DZ(), gp::DX());
            std::vector<sketch::Id> ids;
            for (const double x : {10.0, 30.0, 50.0}) {
                ids.push_back(points.sketch.addPoint({x, 15}));
            }
            hole.sketch = b.doc.add(std::move(points));
            std::ranges::for_each(ids, [&](sketch::Id id) { hole.sketchPoints.add(id); });
        } else {
            const Model base = recompute(b.doc);
            for (const double x : {10.0, 30.0, 50.0}) {
                hole.facePoints.add(faceAt(base, gp_Pnt(x, 15, 10)));
            }
        }
        const FeatureId holes = b.doc.add(std::move(hole));
        const Model drilled = recompute(b.doc);
        const Body& body = drilled.bodies.at(0);
        const auto rim = geometry::findEdge(body.shape, gp_Pnt(50 + kHoleRadius, 15, 0), 1e-6);
        ASSERT_TRUE(rim.has_value());
        const TopoRef ref = edgeRef(body, *rim, geometry::edgeMidpoint(*rim));
        const std::string wall =
            pickPrefix(holes, onSketch ? 's' : 'p', 2) + "/wall" + copyMark(drilled.bodies.at(0).key());
        EXPECT_NE(std::ranges::find(ref.faces, FaceKey{wall}), ref.faces.end());
        const FeatureId chamfer = b.doc.add(ChamferFeature{{ref}, chamfered});

        const auto expectHoles = [&](int count) {
            const HoleFeature& now = dataOf<HoleFeature>(b.doc, holes);
            const Model model = recompute(b.doc);
            EXPECT_EQ(model.status.at(chamfer).health, FeatureHealth::Ok) << model.status.at(chamfer).message;
            EXPECT_NEAR(totalVolume(model), box(Size{}) - count * holeVolume(now) - coneRing(chamfered), kTolerance);
            EXPECT_FALSE(geometry::findEdge(model.bodies.at(0).shape, gp_Pnt(50 + kHoleRadius, 15, 0), 1e-6));
        };
        const auto erase = [&](std::size_t index) {
            HoleFeature& now = dataOf<HoleFeature>(b.doc, holes);
            onSketch ? now.sketchPoints.eraseAt(index) : now.facePoints.eraseAt(index);
        };
        expectHoles(3);
        erase(0);
        expectHoles(2);
        dataOf<HoleFeature>(b.doc, holes).kind = HoleKind::Counterbore;
        expectHoles(2);
        erase(1);
        expectFailed(b.doc, chamfer, kEdgesGone);
    }
}

TEST(Naming, AFilletOnACopyStaysWhenThePatternChanges)
{
    Document doc;
    const FeatureId pad = addSlab(doc, 20, 30, 10.0);
    const FeatureId row = addPattern(doc, {pad, 0}, PatternKind::Linear, AxisKind::X, 3, 20.0);
    const Model base = recompute(doc);
    const TopoRef onFirst = edgeAt(base, gp_Pnt(40, 0, 5));
    const TopoRef onSecond = edgeAt(base, gp_Pnt(60, 0, 5));
    const FeatureId fillet = doc.add(FilletFeature{{FilletSet{{onFirst, onSecond}, 2.0}}});
    auto& pattern = dataOf<PatternFeature>(doc, row);
    const auto expectRounded = [&](const gp_Pnt& first, const gp_Pnt& second) {
        const Model model = recompute(doc);
        EXPECT_EQ(model.status.at(fillet).health, FeatureHealth::Ok) << model.status.at(fillet).message;
        const TopoDS_Shape& shape = model.bodies.at(0).shape;
        EXPECT_FALSE(geometry::findEdge(shape, first, 1e-6));
        EXPECT_FALSE(geometry::findEdge(shape, second, 1e-6));
        EXPECT_NEAR(totalVolume(model), 1000.0 * pattern.count - 2.0 * (1.0 - kPi / 4.0) * 4.0 * 10.0, kTolerance);
    };
    expectRounded(gp_Pnt(40, 0, 5), gp_Pnt(60, 0, 5));
    pattern.spacing = 30.0;
    expectRounded(gp_Pnt(50, 0, 5), gp_Pnt(80, 0, 5));
    pattern.count = 5;
    expectRounded(gp_Pnt(50, 0, 5), gp_Pnt(80, 0, 5));
    pattern.count = 2;
    expectWarning(doc, fillet, "1 of the selected edges could not be found again, pick it once more");

    pattern.count = 4;
    pattern.kind = PatternKind::Circular;
    pattern.axis.kind = AxisKind::Z;
    expectRounded(gp_Pnt(0, 20, 5), gp_Pnt(-20, 0, 5));

    pattern = PatternFeature{.body = {pad, 0}, .axis = {.kind = AxisKind::X}};
    const FeatureId rows = addPattern(doc, {pad, 0}, PatternKind::Linear, AxisKind::Y, 2, 40.0);
    const Model both = recompute(doc);
    const TopoRef ref = edgeAt(both, gp_Pnt(70, 40, 5));
    for (const FaceKey& key : ref.faces) {
        ASSERT_EQ(key.size(), 1u);
        EXPECT_TRUE(key.front().ends_with(copyMark({row, 2}) + copyMark({rows, 1}))) << key.front();
    }
    dataOf<PatternFeature>(doc, row).spacing = 25.0;
    dataOf<PatternFeature>(doc, row).count = 4;
    dataOf<PatternFeature>(doc, rows).spacing = 50.0;
    expectEdgeAt(recompute(doc), ref, gp_Pnt(80, 50, 5));
}

TEST(Naming, ACopyJoinedWithItsOriginalKeepsItsOwnNames)
{
    Block b = block();
    MoveFeature move;
    move.bodies.add(MovedBody(b.pad, 0));
    move.copy = true;
    move.translation = gp_Vec(100, 0, 0);
    const FeatureId copy = b.doc.add(std::move(move));
    const FeatureId bridge = addExtrude(b.doc, addRectangle(b.doc, 50, 10, 110, 20), {80, 15}, 5.0, Operation::Join);
    const Model model = recompute(b.doc);
    ASSERT_EQ(model.bodies.size(), 1u) << model.status.at(bridge).message;

    const FaceKey original = faceAt(model, gp_Pnt(0, 15, 5)).faces.at(0);
    const FaceKey copied = faceAt(model, gp_Pnt(100, 25, 5)).faces.at(0);
    ASSERT_EQ(original.size(), 1u);
    EXPECT_EQ(copied, FaceKey{original.front() + copyMark({copy, 0})});

    const TopoRef edge = edgeAt(model, gp_Pnt(160, 0, 5));
    const FeatureId fillet = b.doc.add(FilletFeature{{FilletSet{{edge}, 2.0}}});
    dataOf<MoveFeature>(b.doc, copy).translation = gp_Vec(105, 0, 0);
    expectOk(b.doc, fillet);
    const TopoDS_Shape shape = recompute(b.doc).bodies.at(0).shape;
    EXPECT_FALSE(geometry::findEdge(shape, gp_Pnt(165, 0, 5), 1e-6));
    EXPECT_TRUE(geometry::findEdge(shape, gp_Pnt(60, 0, 5), 1e-6));
}

TEST(Naming, ASettledReferenceKeepsTheNamesOfItsPick)
{
    Document doc;
    SketchFeature data;
    addSides(data.sketch, 0, 0, 20, 10);
    addSides(data.sketch, 20, 0, 40, 10);
    ExtrudeFeature pad;
    pad.profiles = {doc.add(std::move(data)), {{{10, 5}}}};
    pad.distance = 8.0;
    pad.bodyName = doc.takeBodyName();
    const FeatureId id = doc.add(std::move(pad));
    const FeatureId pull = doc.add(OffsetFaceFeature{{faceAt(recompute(doc), gp_Pnt(10, 5, 8))}, 2.0});
    settle(doc, recompute(doc));

    dataOf<ExtrudeFeature>(doc, id).profiles.seeds.add({{30, 5}});
    const Model joined = recompute(doc);
    EXPECT_EQ(joined.status.at(pull).health, FeatureHealth::Ok) << joined.status.at(pull).message;
    EXPECT_NEAR(totalVolume(joined), 40.0 * 10.0 * 10.0, kTolerance);
    settle(doc, joined);
    EXPECT_EQ(dataOf<OffsetFaceFeature>(doc, pull).faces.at(0).faces,
              (std::vector<FaceKey>{{pickPrefix(id, 'p', 0) + "/end"}}));

    dataOf<ExtrudeFeature>(doc, id).profiles.seeds.eraseAt(0);
    expectFailed(doc, pull, kFacesGone);
}

TEST(Naming, ACutThroughTwoBodiesNamesEachWall)
{
    Document doc;
    addSlab(doc, 0, 20, 10.0);
    addSlab(doc, 40, 60, 10.0);
    const FeatureId cut = addExtrude(doc, addRectangle(doc, -5, 4, 65, 6), {30, 5}, 5.0, Operation::Cut);
    const Model model = recompute(doc);
    ASSERT_EQ(model.status.at(cut).health, FeatureHealth::Ok) << model.status.at(cut).message;
    const TopoRef wall = faceAt(model, gp_Pnt(10, 4, 2));
    EXPECT_TRUE(wall.faces.at(0).front().ends_with(copyMark(model.bodies.at(0).key())));
    EXPECT_FALSE(wall.twin.has_value());
    const FeatureId pull = doc.add(OffsetFaceFeature{{wall}, -1.0});
    expectOk(doc, pull);

    insertBefore(doc, cut, [&] {
        const FeatureId shorter = addRectangle(doc, 35, 4, 65, 6);
        dataOf<ExtrudeFeature>(doc, cut).profiles = {shorter, {{{50, 5}}}};
    });
    expectFailed(doc, pull, kFacesGone);
}

TEST(Naming, AnotherSketchNeverReusesASideName)
{
    Document doc;
    const FeatureId other = addRectangle(doc, 0, 40, 20, 50);
    const FeatureId pad = addSlab(doc, 0, 20, 10.0);
    settle(doc, recompute(doc));
    const TopoRef side = faceAt(recompute(doc), gp_Pnt(10, 0, 5));
    const FeatureId pull = doc.add(OffsetFaceFeature{{side}, 2.0});
    expectOk(doc, pull);

    ProfileRef& profiles = dataOf<ExtrudeFeature>(doc, pad).profiles;
    profiles.seeds.changeSketch(profiles.sketch, other);
    profiles.sketch = other;
    profiles.seeds.add({{10, 45}});
    expectOk(doc, pad);
    expectFailed(doc, pull, kFacesGone);
}

TEST(Naming, ALostFaceIsReportedWhenAnotherLiesAtItsPoint)
{
    Document doc;
    SketchFeature data;
    const auto a = data.sketch.addPoint({0, 0});
    const auto b = data.sketch.addPoint({20, 0});
    const auto c = data.sketch.addPoint({20, 10});
    const auto d = data.sketch.addPoint({0, 10});
    data.sketch.addLine(a, b);
    const auto right = data.sketch.addLine(b, c);
    data.sketch.addLine(c, d);
    data.sketch.addLine(d, a);
    const FeatureId sketch = doc.add(std::move(data));
    addExtrude(doc, sketch, {10, 5}, 8.0, Operation::NewBody);
    const FeatureId pull = doc.add(OffsetFaceFeature{{faceAt(recompute(doc), gp_Pnt(20, 5, 4))}, 2.0});
    expectOk(doc, pull);

    Document drawnAgain = doc;
    sketch::Sketch& again = dataOf<SketchFeature>(drawnAgain, sketch).sketch;
    again.remove(right);
    again.addLine(b, c);
    expectWarning(drawnAgain, pull, kFaceByPlace);
    settle(drawnAgain, recompute(drawnAgain));
    expectWarning(drawnAgain, pull, kFaceByPlace);
    ShapeStore shapes;
    expectWarning(fromJson(toJson(drawnAgain, shapes), shapes), pull, kFaceByPlace);

    Document accepted = drawnAgain;
    Document before = drawnAgain;
    before.setMarker(static_cast<std::size_t>(before.indexOf(pull)));
    acceptPlaces(accepted.find(pull)->data, recompute(before).bodies);
    expectOk(accepted, pull);

    Document covered = drawnAgain;
    insertBefore(covered, pull, [&] { addSlab(covered, 20, 30, 8.0); });
    expectFailed(covered, pull, kFacesGone);

    Document rounded = doc;
    sketch::Sketch& round = dataOf<SketchFeature>(rounded, sketch).sketch;
    round.remove(right);
    round.addArc(round.addPoint({20.0 - 5.0, 5}), b, c);
    const Model bulged = recompute(rounded);
    const gp_Pnt onArc(15.0 + std::sqrt(50.0), 5, 4);
    dataOf<OffsetFaceFeature>(rounded, pull).faces.at(0).point = onArc;
    ASSERT_TRUE(geometry::findFace(bulged.bodies.at(0).shape, onArc, 1e-6));
    expectFailed(rounded, pull, kFacesGone);
}

TEST(Naming, APickThatLeftItsListIsLostWhenAnotherFaceLiesAtItsPoint)
{
    Slabs slabs = threeSlabs();
    addSlab(slabs.doc, 0, 20, 8.0);
    Model model = recompute(slabs.doc);
    ASSERT_EQ(model.bodies.size(), 2u);
    const FeatureId pull = slabs.doc.add(OffsetFaceFeature{{faceAt(model, gp_Pnt(10, 5, 8))}, 2.0});
    expectOk(slabs.doc, pull);
    slabs.picks().eraseAt(0);
    ASSERT_TRUE(geometry::findFace(recompute(slabs.doc).bodies.at(1).shape, gp_Pnt(10, 5, 8), 1e-6));
    expectFailed(slabs.doc, pull, kFacesGone);

    Document doc;
    const FeatureId pad = addSlab(doc, 0, 10, 8.0);
    const FeatureId row = addPattern(doc, {pad, 0}, PatternKind::Linear, AxisKind::X, 3, 20.0);
    addSlab(doc, 40, 50, 8.0);
    const FeatureId onCopy = doc.add(OffsetFaceFeature{{faceAt(recompute(doc), gp_Pnt(45, 5, 8))}, 2.0});
    expectOk(doc, onCopy);
    dataOf<PatternFeature>(doc, row).count = 2;
    ASSERT_TRUE(geometry::findFace(recompute(doc).bodies.at(1).shape, gp_Pnt(45, 5, 8), 1e-6));
    expectFailed(doc, onCopy, kFacesGone);
}

TEST(Naming, BothEndsOfACrossHoleStayApart)
{
    Document doc;
    SketchFeature ring;
    const auto center = ring.sketch.addPoint({0, 0});
    ring.sketch.addCircle(center, 10.0);
    ring.sketch.addCircle(center, 7.0);
    const FeatureId ringSketch = doc.add(std::move(ring));
    addExtrude(doc, ringSketch, {8.5, 0}, 40.0, Operation::NewBody);
    SketchFeature across;
    across.plane = originPlane(OriginPlane::XZ);
    across.planeName = "XZ";
    const auto middle = across.sketch.addPoint({0, 20});
    const auto circle = across.sketch.addCircle(middle, 3.0);
    const FeatureId crossSketch = doc.add(std::move(across));
    const FeatureId cut = addExtrude(doc, crossSketch, {0, 20}, 40.0, Operation::Cut);
    dataOf<ExtrudeFeature>(doc, cut).extent = ExtrudeExtent::Symmetric;
    keyProfiles(doc, recompute(doc));

    const auto rimOn = [](const Model& model, double side) {
        const Body& body = model.bodies.at(0);
        for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
            const TopoRef ref =
                edgeRef(body, TopoDS::Edge(it.Current()), geometry::edgeMidpoint(TopoDS::Edge(it.Current())));
            const bool outer = std::abs(std::hypot(ref.point.X(), ref.point.Y()) - 10.0) < 1e-6;
            if (outer && ref.kind == "freeform" && ref.point.Y() * side > 0.0) {
                return ref;
            }
        }
        ADD_FAILURE() << "No rim on side " << side;
        return TopoRef();
    };
    const auto expectSides = [&](const TopoRef& near, const TopoRef& far, double height) {
        const Model model = recompute(doc);
        ASSERT_EQ(model.status.at(cut).health, FeatureHealth::Ok) << model.status.at(cut).message;
        for (const auto& [ref, side] : {std::pair{near, -1.0}, std::pair{far, 1.0}}) {
            const std::optional<EdgeHit> hit = resolveEdge(model.bodies, ref);
            ASSERT_TRUE(hit.has_value()) << side;
            const gp_Pnt at = geometry::edgeMidpoint(hit->edge);
            EXPECT_GT(at.Y() * side, 0.0);
            EXPECT_LT(std::abs(at.Z() - height), 6.0);
        }
    };
    const Model model = recompute(doc);
    const TopoRef near = rimOn(model, -1.0);
    const TopoRef far = rimOn(model, 1.0);
    EXPECT_EQ(near.faces, far.faces);
    ASSERT_TRUE(near.twin && far.twin);
    EXPECT_EQ(near.twin->of, 2);
    EXPECT_LT(near.twin->fromMiddle.Y(), 0.0);
    EXPECT_GT(far.twin->fromMiddle.Y(), 0.0);

    expectSides(near, far, 20.0);
    sketch::Sketch& cross = dataOf<SketchFeature>(doc, crossSketch).sketch;
    cross.curve(circle)->radius = 4.5;
    expectSides(near, far, 20.0);
    cross.point(middle)->pos = {0, 30};
    expectSides(near, far, 30.0);
    dataOf<ExtrudeFeature>(doc, cut).distance = 60.0;
    expectSides(near, far, 30.0);
    cross.point(middle)->pos = {0, 20};
    cross.curve(circle)->radius = 3.0;
    sketch::Sketch& ringNow = dataOf<SketchFeature>(doc, ringSketch).sketch;
    ringNow.curve(ringNow.curves().begin()->first)->radius = 25.0;
    expectSides(near, far, 20.0);
    ringNow.curve(ringNow.curves().begin()->first)->radius = 10.0;

    dataOf<ExtrudeFeature>(doc, cut).extent = ExtrudeExtent::OneSide;
    const Model oneSided = recompute(doc);
    EXPECT_NE(resolveEdge(oneSided.bodies, near).has_value(), resolveEdge(oneSided.bodies, far).has_value());

    dataOf<ExtrudeFeature>(doc, cut).extent = ExtrudeExtent::Symmetric;
    MoveFeature turn;
    turn.bodies.add(MovedBody(recompute(doc).bodies.at(0).key()));
    turn.angleDegrees = 90.0;
    const FeatureId turned = doc.add(std::move(turn));
    const Model quarter = recompute(doc);
    const Body& body = quarter.bodies.at(0);
    TopoRef onTurned;
    for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
        const TopoRef ref = edgeRef(body, edge, geometry::edgeMidpoint(edge));
        onTurned = ref.faces == near.faces ? ref : onTurned;
    }
    ASSERT_TRUE(onTurned.twin.has_value());
    const auto middleBeforeTheMove = [&](double degrees) {
        dataOf<MoveFeature>(doc, turned).angleDegrees = degrees;
        const std::optional<EdgeHit> hit = resolveEdge(recompute(doc).bodies, onTurned);
        if (!hit || hit->placeOnly) {
            ADD_FAILURE() << "Not found for certain at " << degrees;
            return gp_Pnt();
        }
        return geometry::edgeMidpoint(hit->edge).Rotated(gp::OZ(), -degrees * kPi / 180.0);
    };
    const gp_Pnt picked = middleBeforeTheMove(90.0);
    for (const double degrees : {0.0, 100.0, 180.0, 270.0}) {
        EXPECT_LT(middleBeforeTheMove(degrees).Distance(picked), 1e-3) << degrees;
    }
}

TEST(Naming, AHalfMadeAfterAMoveStaysWhereItIsSeen)
{
    Block b = block();
    MoveFeature turn;
    turn.bodies.add(MovedBody(b.pad, 0));
    turn.pivot = gp_Pnt(30, 15, 0);
    const FeatureId turned = b.doc.add(std::move(turn));
    addExtrude(b.doc, addRectangle(b.doc, -5, 13, 65, 17), {30, 15}, 3.0, Operation::Cut);
    const TopoRef half = faceAt(recompute(b.doc), gp_Pnt(30, 5, 0));
    ASSERT_TRUE(half.twin.has_value());
    dataOf<MoveFeature>(b.doc, turned).angleDegrees = 180.0;
    const std::optional<FaceHit> hit = resolveFace(recompute(b.doc).bodies, half);
    ASSERT_TRUE(hit.has_value());
    EXPECT_FALSE(hit->placeOnly);
    EXPECT_LT(geometry::facePoint(hit->face).Y(), 13.0);
}

TEST(Naming, AHalfOnAPlaneThatTurnsAroundIsToldAsUnclear)
{
    Document doc;
    PlaneFeature tilted;
    tilted.kind = PlaneKind::Angle;
    tilted.baseName = "X";
    tilted.hinge = gp::OX();
    tilted.angleDegrees = 20.0;
    const FeatureId plane = doc.add(tilted);
    SketchFeature base;
    base.planeFeature = plane;
    addSides(base.sketch, 0, 0, 60, 30);
    addExtrude(doc, doc.add(std::move(base)), {30, 15}, 10.0, Operation::NewBody);
    SketchFeature across;
    across.planeFeature = plane;
    addSides(across.sketch, -5, 13, 65, 17);
    addExtrude(doc, doc.add(std::move(across)), {30, 15}, 3.0, Operation::Cut);
    const auto frame = [&] { return recompute(doc).planes.at(plane).frame; };
    const TopoRef half = faceAt(recompute(doc), sketch::toWorld(frame(), {30, 5}));
    ASSERT_TRUE(half.twin.has_value());
    const FeatureId pull = doc.add(OffsetFaceFeature{{half}, 2.0});
    for (const double degrees : {20.0, 40.0}) {
        dataOf<PlaneFeature>(doc, plane).angleDegrees = degrees;
        expectOk(doc, pull);
    }
    for (const double degrees : {65.0, 160.0, 200.0}) {
        dataOf<PlaneFeature>(doc, plane).angleDegrees = degrees;
        expectWarning(doc, pull, kFaceByPlace);
    }
}

TEST(Naming, APickedHalfStaysAHalfWhenItsSlotIsSwitchedOffAndOn)
{
    for (const bool moves : {false, true}) {
        SCOPED_TRACE(moves);
        Block b = block();
        const FeatureId sketch = addRectangle(b.doc, 28, -5, 32, 35);
        const FeatureId slot = addExtrude(b.doc, sketch, {30, 15}, 3.0, Operation::Cut);
        const auto turn = [&](bool on) {
            if (!moves) {
                b.doc.find(slot)->suppressed = !on;
                return;
            }
            const double from = on ? 28.0 : 128.0;
            sketch::Sketch drawn;
            addSides(drawn, from, -5, from + 4.0, 35);
            dataOf<SketchFeature>(b.doc, sketch).sketch = drawn;
        };
        const Model split = recompute(b.doc);
        const TopoRef left = faceAt(split, gp_Pnt(10, 15, 0));
        const TopoRef right = faceAt(split, gp_Pnt(50, 15, 0));
        const geometry::Color red{1.0, 0.0, 0.0};
        const geometry::Color blue{0.0, 0.0, 1.0};
        b.doc.add(AppearanceFeature{{}, {left}, red});
        b.doc.add(AppearanceFeature{{}, {right}, blue});
        b.doc.add(FilletFeature{
            {FilletSet{{edgeAt(split, gp_Pnt(14, 30, 0))}, 2.0}, FilletSet{{edgeAt(split, gp_Pnt(46, 30, 0))}, 1.0}}});
        const FeatureId pull = b.doc.add(OffsetFaceFeature{{left}, 2.0});
        const auto rebuild = [&] {
            const Model model = recompute(b.doc);
            EXPECT_EQ(model.status.at(pull).health, FeatureHealth::Ok) << model.status.at(pull).message;
            settle(b.doc, model);
            ShapeStore shapes;
            b.doc = fromJson(toJson(b.doc, shapes), shapes);
            return model;
        };
        const double volume = totalVolume(rebuild());
        turn(false);
        rebuild();
        resize(b, {.width = 80.0});
        rebuild();
        resize(b, {});
        rebuild();
        turn(true);
        const Model model = rebuild();
        EXPECT_NEAR(totalVolume(model), volume, kTolerance);
        const Body& body = model.bodies.at(0);
        for (const auto& [at, color] : {std::pair{gp_Pnt(10, 15, -2), red}, std::pair{gp_Pnt(50, 15, 0), blue}}) {
            const auto half = geometry::findFace(body.shape, at, 1e-6);
            ASSERT_TRUE(half.has_value()) << at.X();
            EXPECT_TRUE(body.faceColors.find(*half) == std::optional(color)) << at.X();
        }
    }
}

TEST(Naming, APieceIsFoundAgainWhenItsSlotsReturnOneByOne)
{
    Block b = block();
    const std::vector<FeatureId> slots{addThroughSlot(b.doc, 5.0), addThroughSlot(b.doc, 40.0)};
    const auto turn = [&](std::size_t slot, bool on) { b.doc.find(slots.at(slot))->suppressed = !on; };
    const Model split = recompute(b.doc);
    std::optional<TopoRef> piece;
    for (const Body& body : split.bodies) {
        if (const auto face = geometry::findFace(body.shape, gp_Pnt(2, 15, 10), 1e-6)) {
            piece = faceRef(body, *face, gp_Pnt(2, 15, 10));
        }
    }
    ASSERT_TRUE(piece && piece->twin);
    const FeatureId color = b.doc.add(AppearanceFeature{{}, {*piece}, geometry::Color{1.0, 0.0, 0.0}});
    const auto expectColored = [&](double height, double x, bool colored) {
        const Model model = recompute(b.doc);
        EXPECT_EQ(model.status.at(color).health, FeatureHealth::Ok) << model.status.at(color).message;
        const Body& body = model.bodies.at(0);
        const auto face = geometry::findFace(body.shape, gp_Pnt(x, 15, height), 1e-6);
        ASSERT_TRUE(face.has_value());
        EXPECT_EQ(body.faceColors.find(*face).has_value(), colored) << x;
        settle(b.doc, model);
    };
    turn(0, false);
    turn(1, false);
    expectColored(10.0, 50.0, true);
    resize(b, {.height = 12.0});
    expectColored(12.0, 50.0, true);
    turn(0, true);
    expectColored(12.0, 2.0, true);
    expectColored(12.0, 20.0, false);
    turn(1, true);
    expectColored(12.0, 2.0, true);
    expectColored(12.0, 20.0, false);
    expectColored(12.0, 50.0, false);
}

TEST(Naming, AHalfWhoseSlotReturnsWiderIsToldAsUnclear)
{
    Block b = block();
    const FeatureId sketch = addRectangle(b.doc, 28, -5, 32, 35);
    const FeatureId slot = addExtrude(b.doc, sketch, {30, 15}, 3.0, Operation::Cut);
    const FeatureId pull = b.doc.add(OffsetFaceFeature{{faceAt(recompute(b.doc), gp_Pnt(10, 15, 0))}, 2.0});
    settle(b.doc, recompute(b.doc));
    b.doc.find(slot)->suppressed = true;
    expectOk(b.doc, pull);
    settle(b.doc, recompute(b.doc));
    sketch::Sketch wide;
    addSides(wide, -5, -5, 32, 35);
    dataOf<SketchFeature>(b.doc, sketch).sketch = wide;
    b.doc.find(slot)->suppressed = false;
    expectWarning(b.doc, pull, kFaceByPlace);
    settle(b.doc, recompute(b.doc));
    sketch::Sketch narrow;
    addSides(narrow, 28, -5, 32, 35);
    dataOf<SketchFeature>(b.doc, sketch).sketch = narrow;
    expectOk(b.doc, pull);
    EXPECT_TRUE(geometry::findFace(recompute(b.doc).bodies.at(0).shape, gp_Pnt(10, 15, -2), 1e-6));
}

TEST(Naming, APickedHalfIsLostWhenAGrooveCoversIt)
{
    Block b = block();
    const FeatureId groove = addRectangle(b.doc, 28, -5, 32, 35);
    addExtrude(b.doc, groove, {30, 15}, 3.0, Operation::Cut);
    const Model model = recompute(b.doc);
    const TopoRef left = faceAt(model, gp_Pnt(10, 15, 0));
    const TopoRef right = faceAt(model, gp_Pnt(50, 15, 0));
    ASSERT_TRUE(left.twin && right.twin);

    sketch::Sketch wide;
    addSides(wide, -5, -5, 32, 35);
    dataOf<SketchFeature>(b.doc, groove).sketch = wide;
    const Model covered = recompute(b.doc);
    EXPECT_FALSE(resolveFace(covered.bodies, left).has_value());
    const std::optional<FaceHit> kept = resolveFace(covered.bodies, right);
    ASSERT_TRUE(kept.has_value());
    EXPECT_NEAR(geometry::area(kept->face), 28.0 * kDepth, kTolerance);
}

TEST(Naming, ALostHalfStaysLostUntilItsPlaceIsBack)
{
    for (const LaterFeature state : {LaterFeature::Built, LaterFeature::Suppressed, LaterFeature::RolledBack}) {
        for (const bool atOnce : {false, true}) {
            SCOPED_TRACE(testing::Message() << static_cast<int>(state) << " " << atOnce);
            Block b = block();
            const FeatureId slot = addRectangle(b.doc, 28, -5, 32, 35);
            addExtrude(b.doc, slot, {30, 15}, 3.0, Operation::Cut);
            const FeatureId pull = b.doc.add(OffsetFaceFeature{{faceAt(recompute(b.doc), gp_Pnt(14, 15, 0))}, 2.0});
            const auto cover = [&] { redraw(b.doc, slot, -5, -5, 32, 35); };
            const auto split = [&] {
                addExtrude(b.doc, addRectangle(b.doc, 45, -5, 49, 35), {47, 15}, 3.0, Operation::Cut);
            };
            if (atOnce) {
                editBefore(b.doc, pull, state, {[&] {
                               cover();
                               split();
                           }});
            } else {
                editBefore(b.doc, pull, state, {cover, split});
            }
            expectFailed(b.doc, pull, kFacesGone);
            editBefore(b.doc, pull, state, {[&] { redraw(b.doc, slot, 28, -5, 32, 35); }});
            expectOk(b.doc, pull);
            EXPECT_NEAR(totalVolume(recompute(b.doc)), box({}) - 8.0 * kDepth * 3.0 + 28.0 * kDepth * 2.0, kTolerance);
        }
    }
}

TEST(Naming, ACutThatLeavesItsWallNeverTakesThePickToAnother)
{
    Document doc;
    SketchFeature comb;
    const std::vector<sketch::Vec2> corners{{0, 0},   {50, 0},  {50, 20}, {40, 20}, {40, 5},  {30, 5},
                                            {30, 20}, {20, 20}, {20, 5},  {10, 5},  {10, 20}, {0, 20}};
    std::vector<sketch::Id> points;
    points.reserve(corners.size());
    for (const sketch::Vec2& corner : corners) {
        points.push_back(comb.sketch.addPoint(corner));
    }
    for (std::size_t i = 0; i < points.size(); ++i) {
        comb.sketch.addLine(points[i], points[(i + 1) % points.size()]);
    }
    addExtrude(doc, doc.add(std::move(comb)), {25, 2}, 10.0, Operation::NewBody);
    const FeatureId across = addRectangle(doc, -5, 10, 35, 14);
    addExtrude(doc, across, {15, 12}, 3.0, Operation::Cut);
    const TopoRef first = faceAt(recompute(doc), gp_Pnt(5, 12, 3));
    ASSERT_TRUE(first.twin.has_value());
    const FeatureId pull = doc.add(OffsetFaceFeature{{first}, 1.0});
    expectOk(doc, pull);
    settle(doc, recompute(doc));
    redraw(doc, across, 15, 10, 55, 14);
    expectFailed(doc, pull, kFacesGone);
}

TEST(Naming, ASlotMovedAcrossAPickedHalfNeverGivesItTheOther)
{
    for (const LaterFeature state : {LaterFeature::Built, LaterFeature::Suppressed, LaterFeature::RolledBack}) {
        for (const bool atOnce : {false, true}) {
            SCOPED_TRACE(testing::Message() << static_cast<int>(state) << " " << atOnce);
            Block b = block();
            const FeatureId slot = addRectangle(b.doc, 28, -5, 32, 35);
            addExtrude(b.doc, slot, {30, 15}, 3.0, Operation::Cut);
            const FeatureId pull = b.doc.add(OffsetFaceFeature{{faceAt(recompute(b.doc), gp_Pnt(14, 15, 0))}, 2.0});
            const auto move = [&] { redraw(b.doc, slot, 5, -5, 9, 35); };
            const auto split = [&] {
                addExtrude(b.doc, addRectangle(b.doc, 40, -5, 44, 35), {42, 15}, 3.0, Operation::Cut);
            };
            if (atOnce) {
                editBefore(b.doc, pull, state, {[&] {
                               move();
                               split();
                           }});
            } else {
                editBefore(b.doc, pull, state, {move, split});
            }
            expectOk(b.doc, pull);
            EXPECT_NEAR(totalVolume(recompute(b.doc)), box({}) - 8.0 * kDepth * 3.0 + 5.0 * kDepth * 2.0, kTolerance);
            EXPECT_TRUE(geometry::findFace(recompute(b.doc).bodies.at(0).shape, gp_Pnt(2, 15, -2), 1e-6));
        }
    }
}

TEST(Naming, ThePieceUnderThePointIsNotTakenWhenItIsTheOtherHalf)
{
    for (const LaterFeature state : {LaterFeature::Built, LaterFeature::Suppressed, LaterFeature::RolledBack}) {
        for (const bool split : {false, true}) {
            SCOPED_TRACE(testing::Message() << static_cast<int>(state) << " " << split);
            Block b = block();
            const FeatureId slot = addRectangle(b.doc, 28, -5, 32, 35);
            addExtrude(b.doc, slot, {30, 15}, 3.0, Operation::Cut);
            const FeatureId pull = b.doc.add(OffsetFaceFeature{{faceAt(recompute(b.doc), gp_Pnt(14, 15, 0))}, 2.0});
            editBefore(b.doc, pull, state, {[&] {
                           redraw(b.doc, slot, -5, -5, 9, 35);
                           if (split) {
                               addExtrude(b.doc, addRectangle(b.doc, 45, -5, 49, 35), {47, 15}, 3.0, Operation::Cut);
                           }
                       }});
            expectFailed(b.doc, pull, kFacesGone);
            editBefore(b.doc, pull, state, {[&] { resize(b, {.height = 12.0}); }});
            expectFailed(b.doc, pull, kFacesGone);
            editBefore(b.doc, pull, state, {[&] { redraw(b.doc, slot, 28, -5, 32, 35); }});
            expectOk(b.doc, pull);
        }
    }
}

TEST(Naming, EditsBehindTheMarkerFindTheSameHalfOrSaySo)
{
    for (const LaterFeature state : {LaterFeature::Built, LaterFeature::Suppressed, LaterFeature::RolledBack}) {
        SCOPED_TRACE(static_cast<int>(state));
        Block b = block();
        const FeatureId slot = addRectangle(b.doc, 28, -5, 32, 35);
        dataOf<ExtrudeFeature>(b.doc, addExtrude(b.doc, slot, {30, 15}, 3.0, Operation::Cut)).end = ExtrudeEnd::All;
        const FeatureId pull = b.doc.add(OffsetFaceFeature{{faceAt(recompute(b.doc), gp_Pnt(14, 15, 10))}, 2.0});
        editBefore(b.doc, pull, state,
                   {[&] { resize(b, {.height = 12.0}); }, [&] { redraw(b.doc, slot, 5, -5, 9, 35); }});
        expectOk(b.doc, pull);
        EXPECT_NEAR(totalVolume(recompute(b.doc)), 56.0 * kDepth * 12.0 + 5.0 * kDepth * 2.0, kTolerance);
        editBefore(b.doc, pull, state, {[&] { resize(b, {.height = 14.0}); }, [&] { addThroughSlot(b.doc, 40.0); }});
        if (state == LaterFeature::RolledBack) {
            expectFailed(b.doc, pull, kFacesGone);
            continue;
        }
        expectOk(b.doc, pull);
        EXPECT_NEAR(totalVolume(recompute(b.doc)), 52.0 * kDepth * 14.0 + 5.0 * kDepth * 2.0, kTolerance);
    }
}
TEST(Naming, AHalfCutTwiceBehindTheMarkerIsLostWhenItsMiddleLiesUnderThePoint)
{
    for (const LaterFeature state : {LaterFeature::Built, LaterFeature::RolledBack}) {
        SCOPED_TRACE(static_cast<int>(state));
        Block b = block();
        addExtrude(b.doc, addRectangle(b.doc, 28, -5, 32, 35), {30, 15}, 3.0, Operation::Cut);
        const FeatureId pull = b.doc.add(OffsetFaceFeature{{faceAt(recompute(b.doc), gp_Pnt(14, 15, 0))}, 2.0});
        const auto cutAt = [&](double from) {
            addExtrude(b.doc, addRectangle(b.doc, from, -5, from + 4.0, 35), {from + 2.0, 15}, 3.0, Operation::Cut);
        };
        editBefore(b.doc, pull, state, {[&] { cutAt(5.0); }, [&] { cutAt(19.0); }});
        if (state == LaterFeature::RolledBack) {
            expectFailed(b.doc, pull, kFacesGone);
        } else {
            expectOk(b.doc, pull);
        }
    }
}

TEST(Naming, ALostHalfOfATopStaysLostWhenTheHeightChangedMeanwhile)
{
    Block b = block();
    const FeatureId slot = addRectangle(b.doc, 28, -5, 32, 35);
    dataOf<ExtrudeFeature>(b.doc, addExtrude(b.doc, slot, {30, 15}, 3.0, Operation::Cut)).end = ExtrudeEnd::All;
    const FeatureId pull = b.doc.add(OffsetFaceFeature{{faceAt(recompute(b.doc), gp_Pnt(14, 15, 10))}, 2.0});
    editBefore(b.doc, pull, LaterFeature::Built,
               {[&] { redraw(b.doc, slot, -5, -5, 32, 35); }, [&] { resize(b, {.height = 12.0}); },
                [&] { redraw(b.doc, slot, 28, -5, 32, 35); }});
    expectFailed(b.doc, pull, kFacesGone);
    editBefore(b.doc, pull, LaterFeature::Built, {[&] { resize(b, {}); }});
    expectOk(b.doc, pull);
}

TEST(Naming, AHalfIsLostWhenItsBodyMovedAwayWhileItsSlotWasOff)
{
    for (const auto& [away, found] : {std::pair{40.0, false}, std::pair{-30.0, true}}) {
        SCOPED_TRACE(away);
        Block b = block();
        const FeatureId slot = addExtrude(b.doc, addRectangle(b.doc, 28, -5, 32, 35), {30, 15}, 3.0, Operation::Cut);
        MoveFeature aside;
        aside.bodies.add(MovedBody(b.pad, 0));
        const FeatureId move = b.doc.add(std::move(aside));
        const FeatureId pull = b.doc.add(OffsetFaceFeature{{faceAt(recompute(b.doc), gp_Pnt(14, 15, 0))}, 2.0});
        editBefore(b.doc, pull, LaterFeature::Built,
                   {[&] { b.doc.find(slot)->suppressed = true; },
                    [&] { dataOf<MoveFeature>(b.doc, move).translation = gp_Vec(away, 0, 0); },
                    [&] { b.doc.find(slot)->suppressed = false; }});
        if (!found) {
            expectFailed(b.doc, pull, kFacesGone);
            continue;
        }
        expectOk(b.doc, pull);
        EXPECT_TRUE(geometry::findFace(recompute(b.doc).bodies.at(0).shape, gp_Pnt(14 + away, 15, -2), 1e-6));
    }
}

TEST(Naming, AFilletOnAnEdgeThatIsSplitLaterRoundsBothPieces)
{
    for (const double from : {5.0, 28.0}) {
        SCOPED_TRACE(from);
        Block b = block();
        const TopoRef edge = edgeAt(recompute(b.doc), gp_Pnt(30, 0, 0));
        const FeatureId fillet = b.doc.add(FilletFeature{{FilletSet{{edge}, kRounding}}});
        FeatureId slot = 0;
        insertBefore(b.doc, fillet, [&] {
            slot =
                addExtrude(b.doc, addRectangle(b.doc, from, -5, from + 4.0, 35), {from + 2.0, 15}, 3.0, Operation::Cut);
        });
        const auto expectRounded = [&](double width, double slotWidth) {
            const Model model = recompute(b.doc);
            EXPECT_EQ(model.status.at(fillet).health, FeatureHealth::Ok) << model.status.at(fillet).message;
            const double solid = box({.width = width}) - slotWidth * kDepth * 3.0;
            EXPECT_NEAR(totalVolume(model), solid - roundedOff(width - slotWidth), kTolerance);
            settle(b.doc, model);
            const TopoRef& stored = dataOf<FilletFeature>(b.doc, fillet).sets.at(0).edges.at(0);
            EXPECT_EQ(stored.faces, edge.faces);
            EXPECT_FALSE(stored.twin.has_value());
        };
        expectRounded(60.0, 4.0);
        resize(b, {.width = 80.0});
        expectRounded(80.0, 4.0);
        b.doc.find(slot)->suppressed = true;
        expectRounded(80.0, 0.0);
    }
}

TEST(Naming, APickedFaceKeepsBothHalvesWhenASlotSplitsItInTheMiddle)
{
    Block b = block();
    const TopoRef bottom = faceAt(recompute(b.doc), gp_Pnt(30, 15, 0));
    const FeatureId pull = b.doc.add(OffsetFaceFeature{{bottom}, 2.0});
    const FeatureId color = b.doc.add(AppearanceFeature{{}, {bottom}, geometry::Color{1.0, 0.0, 0.0}});
    insertBefore(b.doc, pull,
                 [&] { addExtrude(b.doc, addRectangle(b.doc, 28, -5, 32, 35), {30, 15}, 3.0, Operation::Cut); });
    const Model model = recompute(b.doc);
    EXPECT_EQ(model.status.at(pull).health, FeatureHealth::Ok) << model.status.at(pull).message;
    EXPECT_EQ(model.status.at(color).health, FeatureHealth::Ok) << model.status.at(color).message;
    EXPECT_NEAR(totalVolume(model), 56.0 * kDepth * 12.0 + 4.0 * kDepth * 7.0, kTolerance);
    const Body& body = model.bodies.at(0);
    for (const double x : {10.0, 50.0}) {
        const auto half = geometry::findFace(body.shape, gp_Pnt(x, 15, -2), 1e-6);
        ASSERT_TRUE(half.has_value()) << x;
        EXPECT_TRUE(body.faceColors.find(*half).has_value()) << x;
    }
}

TEST(Naming, APickOnAMergedFaceKeepsBothFacesWhenTheyComeApart)
{
    Document doc;
    addSlab(doc, 0, 20, 8.0);
    const FeatureId joined = addExtrude(doc, addRectangle(doc, 20, 0, 40, 10), {30, 5}, 8.0, Operation::Join);
    const TopoRef merged = faceAt(recompute(doc), gp_Pnt(20, 5, 8));
    ASSERT_EQ(merged.faces.front().size(), 2U);
    const FeatureId pull = doc.add(OffsetFaceFeature{{merged}, 2.0});
    expectOk(doc, pull);
    EXPECT_NEAR(totalVolume(recompute(doc)), 40.0 * 10.0 * 10.0, kTolerance);
    dataOf<ExtrudeFeature>(doc, joined).distance = 12.0;
    expectOk(doc, pull);
    EXPECT_NEAR(totalVolume(recompute(doc)), 20.0 * 10.0 * (10.0 + 14.0), kTolerance);
}

TEST(Naming, ASketchOnASplitFaceKeepsThePieceUnderItsPoint)
{
    for (const double from : {5.0, 28.0}) {
        SCOPED_TRACE(from);
        Block b = block();
        SketchFeature data;
        data.face = faceAt(recompute(b.doc), gp_Pnt(30, 15, 10));
        data.planeName = "Face";
        addSides(data.sketch, 40, 10, 50, 20);
        const FeatureId sketch = b.doc.add(std::move(data));
        insertBefore(b.doc, sketch, [&] {
            const FeatureId across = addRectangle(b.doc, from, -5, from + 4.0, 35);
            dataOf<SketchFeature>(b.doc, across).plane = gp_Ax3(gp_Pnt(0, 0, 10), gp::DZ(), gp::DX());
            addExtrude(b.doc, across, {from + 2.0, 15}, -3.0, Operation::Cut);
        });
        if (from < 28.0) {
            expectOk(b.doc, sketch);
            continue;
        }
        const std::string message = "The face this sketch is on was found by its place only, check it";
        expectWarning(b.doc, sketch, message);
        settle(b.doc, recompute(b.doc));
        expectWarning(b.doc, sketch, message);
        Document before = b.doc;
        before.setMarker(static_cast<std::size_t>(before.indexOf(sketch)));
        acceptPlaces(b.doc.find(sketch)->data, recompute(before).bodies);
        expectOk(b.doc, sketch);
    }
}

TEST(Naming, CapsStayWhenAnExtrudeTurnsSymmetricAndBack)
{
    for (const auto& [distance, extent, end] : {
             std::tuple{10.0, ExtrudeExtent::OneSide, ExtrudeEnd::Distance},
             std::tuple{-10.0, ExtrudeExtent::OneSide, ExtrudeEnd::Distance},
             std::tuple{10.0, ExtrudeExtent::TwoSides, ExtrudeEnd::Distance},
             std::tuple{-10.0, ExtrudeExtent::TwoSides, ExtrudeEnd::Distance},
             std::tuple{10.0, ExtrudeExtent::OneSide, ExtrudeEnd::All},
             std::tuple{-10.0, ExtrudeExtent::OneSide, ExtrudeEnd::All},
         }) {
        SCOPED_TRACE(testing::Message() << distance << " " << toString(extent) << " " << toString(end));
        Document doc;
        const FeatureId pad = addSlab(doc, 0, 20, distance);
        dataOf<ExtrudeFeature>(doc, pad).extent = extent;
        dataOf<ExtrudeFeature>(doc, pad).end = end;
        const auto topOf = [](const Model& model) {
            double top = -1e9;
            for (TopExp_Explorer it(model.bodies.at(0).shape, TopAbs_VERTEX); it.More(); it.Next()) {
                top = std::max(top, BRep_Tool::Pnt(TopoDS::Vertex(it.Current())).Z());
            }
            return top;
        };
        const Model base = recompute(doc);
        const FeatureId pull = doc.add(OffsetFaceFeature{{faceAt(base, gp_Pnt(10, 5, topOf(base)))}, 2.0});
        const auto expectTopPulled = [&] {
            Document before = doc;
            before.setMarker(static_cast<std::size_t>(before.indexOf(pull)));
            const Model model = recompute(doc);
            EXPECT_EQ(model.status.at(pull).health, FeatureHealth::Ok) << model.status.at(pull).message;
            EXPECT_NEAR(topOf(model), topOf(recompute(before)) + 2.0, kTolerance);
            settle(doc, model);
        };
        expectTopPulled();
        dataOf<ExtrudeFeature>(doc, pad).extent = ExtrudeExtent::Symmetric;
        expectTopPulled();
        ASSERT_FALSE(setFieldExpression(doc, {.feature = pad, .key = "distance"}, "6 * 2"));
        expectTopPulled();
        dataOf<ExtrudeFeature>(doc, pad).extent = extent;
        expectTopPulled();
    }
}

TEST(Naming, APocketKeepsItsFloorWhenItTurnsSymmetric)
{
    Block b = block();
    const FeatureId across = addRectangle(b.doc, 20, 10, 30, 20);
    dataOf<SketchFeature>(b.doc, across).plane = gp_Ax3(gp_Pnt(0, 0, 10), gp::DZ(), gp::DX());
    const FeatureId pocket = addExtrude(b.doc, across, {25, 15}, -6.0, Operation::Cut);
    const FeatureId pull = b.doc.add(OffsetFaceFeature{{faceAt(recompute(b.doc), gp_Pnt(25, 15, 4))}, 1.0});
    expectOk(b.doc, pull);
    dataOf<ExtrudeFeature>(b.doc, pocket).extent = ExtrudeExtent::Symmetric;
    expectOk(b.doc, pull);
    EXPECT_NEAR(totalVolume(recompute(b.doc)), box({}) - 10.0 * 10.0 * 2.0, kTolerance);
}

TEST(Naming, AChamferOnAHoleStaysWhenItsBodyIsJoined)
{
    Document doc;
    const FeatureId first = addSlab(doc, 0, 20, 8.0);
    const FeatureId second = addSlab(doc, 20, 40, 8.0);
    HoleFeature hole;
    hole.diameter = 4.0;
    hole.throughAll = true;
    const auto onSecond = [&](const gp_Pnt& point) {
        const Model model = recompute(doc);
        const Body body = *model.body({second, 0});
        return faceRef(body, *geometry::findFace(body.shape, point, 1e-6), point);
    };
    hole.facePoints.add(onSecond(gp_Pnt(30, 5, 8)));
    const FeatureId drilled = doc.add(std::move(hole));
    const Model holed = recompute(doc);
    const Body body = *holed.body({second, 0});
    const auto rim = geometry::findEdge(body.shape, gp_Pnt(32, 5, 8), 1e-6);
    ASSERT_TRUE(rim.has_value());
    const FeatureId chamfer = doc.add(ChamferFeature{{edgeRef(body, *rim, geometry::edgeMidpoint(*rim))}, 0.5});
    const FeatureId color = doc.add(AppearanceFeature{{}, {onSecond(gp_Pnt(32, 5, 4))}, geometry::Color{1.0, 0, 0}});
    const auto expectChamfered = [&](double height) {
        const Model model = recompute(doc);
        for (const FeatureId id : {drilled, chamfer, color}) {
            EXPECT_EQ(model.status.at(id).health, FeatureHealth::Ok) << id << " " << model.status.at(id).message;
        }
        const double ring = kPi * 0.25 * (2.0 + 0.5 / 3.0);
        EXPECT_NEAR(totalVolume(model), 400.0 * height - kPi * 4.0 * height - ring, kTolerance);
        settle(doc, model);
    };
    expectChamfered(8.0);
    dataOf<ExtrudeFeature>(doc, second).operation = Operation::Join;
    expectChamfered(8.0);
    const std::string mark = copyMark({first, 0});
    const FaceKey& wall = dataOf<AppearanceFeature>(doc, color).faces.at(0).faces.at(0);
    EXPECT_EQ(wall, FaceKey{pickPrefix(drilled, 'p', 0) + "/wall" + mark});
    dataOf<ExtrudeFeature>(doc, first).distance = 12.0;
    dataOf<ExtrudeFeature>(doc, second).distance = 12.0;
    expectChamfered(12.0);
}

TEST(Naming, AWallOfOneBodyNeverStandsForTheWallOfAnother)
{
    for (const bool joinedBeforeCut : {false, true}) {
        SCOPED_TRACE(joinedBeforeCut);
        Document doc;
        addSlab(doc, 0, 20, 10.0);
        addSlab(doc, 40, 60, 10.0);
        const FeatureId groove = addRectangle(doc, -5, 4, 65, 6);
        const FeatureId cut = addExtrude(doc, groove, {30, 5}, 5.0, Operation::Cut);
        const gp_Pnt point(50, 4, 2);
        const Model apart = recompute(doc);
        const Body& second = apart.bodies.at(1);
        const auto wall = geometry::findFace(second.shape, point, 1e-6);
        ASSERT_TRUE(wall.has_value());
        const TopoRef picked = faceRef(second, *wall, point);
        const auto addBridge = [&] { addExtrude(doc, addRectangle(doc, 10, 7, 50, 9), {30, 8}, 5.0, Operation::Join); };
        if (!joinedBeforeCut) {
            addBridge();
        }
        const FeatureId pull = doc.add(OffsetFaceFeature{{picked}, -1.0});
        expectOk(doc, pull);
        settle(doc, recompute(doc));
        sketch::Sketch shorter;
        addSides(shorter, -5, 4, 25, 6);
        dataOf<SketchFeature>(doc, groove).sketch = shorter;
        dataOf<ExtrudeFeature>(doc, cut).profiles.seeds.begin()->point = {10, 5};
        expectFailed(doc, pull, kFacesGone);
        settle(doc, recompute(doc));
        if (joinedBeforeCut) {
            insertBefore(doc, groove, addBridge);
        }
        ASSERT_EQ(recompute(doc).bodies.size(), 1U);
        expectFailed(doc, pull, kFacesGone);
    }
}

TEST(Naming, TwoFacesPulledInwardKeepTheirNames)
{
    Block b = block();
    const Model base = recompute(b.doc);
    const TopoRef top = faceAt(base, gp_Pnt(30, 15, 10));
    const TopoRef front = faceAt(base, gp_Pnt(30, 0, 5));
    const FeatureId pull = b.doc.add(OffsetFaceFeature{{top, front}, -2.0});
    const Model pulled = recompute(b.doc);
    const TopoRef pulledTop = faceAt(pulled, gp_Pnt(30, 16, 8));
    EXPECT_EQ(pulledTop.faces, top.faces);
    EXPECT_EQ(faceAt(pulled, gp_Pnt(30, 2, 4)).faces, front.faces);

    const FeatureId later = b.doc.add(OffsetFaceFeature{{pulledTop}, 1.0});
    expectOk(b.doc, later);
    dataOf<OffsetFaceFeature>(b.doc, pull).faces.pop_back();
    expectOk(b.doc, later);
    EXPECT_NEAR(totalVolume(recompute(b.doc)), box({.height = 9.0}), kTolerance);
}

TEST(Naming, AHoleStaysWhenTheHeightChangesBeforeASlot)
{
    for (const bool onHalf : {false, true}) {
        SCOPED_TRACE(onHalf);
        Block b = block();
        if (onHalf) {
            addThroughSlot(b.doc, 28.0);
        }
        HoleFeature drill;
        drill.throughAll = true;
        drill.facePoints.add(faceAt(recompute(b.doc), gp_Pnt(10, 15, 10)));
        const FeatureId hole = b.doc.add(std::move(drill));
        const auto expectDrilled = [&](double height, int slots) {
            const Model model = recompute(b.doc);
            EXPECT_EQ(model.status.at(hole).health, FeatureHealth::Ok) << model.status.at(hole).message;
            const double area = (60.0 - 4.0 * slots) * kDepth - kPi * 2.5 * 2.5;
            EXPECT_NEAR(totalVolume(model), area * height, kTolerance);
            EXPECT_TRUE(geometry::findFace(model.bodies.at(0).shape, gp_Pnt(12.5, 15, 5), 1e-6));
            settle(b.doc, model);
        };
        const int first = onHalf ? 1 : 0;
        expectDrilled(10.0, first);
        resize(b, {.height = 12.0});
        expectDrilled(12.0, first);
        insertBefore(b.doc, hole, [&] { addThroughSlot(b.doc, 45.0); });
        expectDrilled(12.0, first + 1);
        resize(b, {.height = 8.0});
        expectDrilled(8.0, first + 1);
    }
}

TEST(Naming, EveryHoleSideHasItsPart)
{
    const std::vector<std::pair<HoleKind, std::vector<std::string>>> kinds{
        {HoleKind::Simple, {"tip", "wall"}},
        {HoleKind::Counterbore, {"head", "seat", "tip", "wall"}},
        {HoleKind::Countersink, {"head", "tip", "wall"}},
    };
    for (const auto& [kind, parts] : kinds) {
        Block b = block();
        HoleFeature hole;
        hole.kind = kind;
        hole.diameter = 4.0;
        hole.depth = 6.0;
        hole.headDiameter = 8.0;
        hole.headDepth = 2.0;
        hole.facePoints.add(faceAt(recompute(b.doc), gp_Pnt(30, 15, 10)));
        const FeatureId id = b.doc.add(std::move(hole));
        const Model model = recompute(b.doc);
        ASSERT_EQ(model.status.at(id).health, FeatureHealth::Ok) << model.status.at(id).message;
        std::vector<std::string> found;
        const std::string prefix = pickPrefix(id, 'p', 0) + "/";
        const std::string mark = copyMark({b.pad, 0});
        model.bodies.at(0).faceNames.forEach([&](const std::string& name) {
            if (name.starts_with(prefix)) {
                EXPECT_TRUE(name.ends_with(mark)) << name;
                found.push_back(name.substr(prefix.size(), name.size() - prefix.size() - mark.size()));
            }
        });
        std::ranges::sort(found);
        EXPECT_EQ(found, parts) << toString(kind);
    }
}

TEST(Naming, APickOnASplineFaceStaysWhenTheFaceIsCutElsewhere)
{
    for (const std::uint32_t seed : {4U, 26U, 52U}) {
        SCOPED_TRACE(seed);
        geometry::test::Dice dice(seed);
        const TopoDS_Face skin = geometry::test::bumps(dice, {}, 0.4);
        const BRepAdaptor_Surface surface(skin);
        Document doc;
        doc.add(ImportFeature{"skin.step", {{"Skin", BRepPrimAPI_MakePrism(skin, gp_Vec(0, 0, -10)).Shape()}}});
        const auto addSlot = [&](double from, double to) {
            const FeatureId across = addRectangle(doc, from, 0, to, 30);
            dataOf<SketchFeature>(doc, across).plane = gp_Ax3(gp_Pnt(0, 0, -4), gp::DZ(), gp::DX());
            addExtrude(doc, across, {(from + to) / 2.0, 15}, 40.0, Operation::Cut);
        };
        addSlot(4, 5);
        const Model picked = recompute(doc);
        AppearanceFeature color;
        color.color = geometry::Color{.red = 1.0};
        for (const int i : {20, 21, 22, 23}) {
            for (const int j : {1, 2, 12, 22, 23}) {
                color.faces.push_back(faceAt(picked, surface.Value(i / 24.0, j / 24.0)));
            }
        }
        const FeatureId id = doc.add(std::move(color));
        expectOk(doc, id);
        insertBefore(doc, id, [&] { addSlot(6, 7); });
        expectOk(doc, id);
    }
}
