// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/document.h"
#include "core/recompute.h"
#include "core/serialization.h"
#include "geometry/exchange.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"

#include <gtest/gtest.h>

#include <BRep_Tool.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <gp.hxx>
#include <gp_Ax3.hxx>
#include <gp_Trsf.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

using namespace kalve137;
using namespace kalve137::core;

namespace {

constexpr double kPi = std::numbers::pi;

double totalVolume(const Model& model)
{
    double total = 0.0;
    for (const Body& body : model.bodies) {
        total += geometry::volume(body.shape);
    }
    return total;
}

FeatureId addBlock(Document& doc)
{
    return doc.add(ImportFeature{"block.step", {{"Block", geometry::makeBox(40.0, 20.0, 10.0), std::nullopt}}});
}

void nameCopies(MoveFeature& move, const std::vector<std::string>& names)
{
    ASSERT_EQ(names.size(), move.bodies.size());
    std::ranges::transform(names, move.bodies, move.bodies.begin(), [](const std::string& name, MovedBody moved) {
        moved.copyName = name;
        return moved;
    });
}

bool hasVertexAt(const TopoDS_Shape& shape, const gp_Pnt& point)
{
    for (TopExp_Explorer it(shape, TopAbs_VERTEX); it.More(); it.Next()) {
        if (BRep_Tool::Pnt(TopoDS::Vertex(it.Current())).Distance(point) < 1e-6) {
            return true;
        }
    }
    return false;
}

HoleFeature faceHole(double diameter, double depth)
{
    HoleFeature hole;
    hole.facePoints = {gp_Pnt(20, 10, 10)};
    hole.diameter = diameter;
    hole.depth = depth;
    hole.tipAngle = 0.0;
    return hole;
}

double removedBy(const HoleFeature& hole)
{
    Document doc;
    addBlock(doc);
    const FeatureId id = doc.add(hole);
    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(id).health, FeatureHealth::Ok) << model.status.at(id).message;
    return 8000.0 - totalVolume(model);
}

TopoDS_Shape boxAt(double x, double y, double z, double dx, double dy, double dz)
{
    gp_Trsf place;
    place.SetTranslation(gp_Vec(x, y, z));
    return geometry::makeBox(dx, dy, dz).Moved(TopLoc_Location(place));
}

std::vector<double> tolerancesOf(const TopoDS_Shape& shape)
{
    std::vector<double> tolerances;
    for (TopExp_Explorer it(shape, TopAbs_EDGE); it.More(); it.Next()) {
        tolerances.push_back(BRep_Tool::Tolerance(TopoDS::Edge(it.Current())));
    }
    for (TopExp_Explorer it(shape, TopAbs_VERTEX); it.More(); it.Next()) {
        tolerances.push_back(BRep_Tool::Tolerance(TopoDS::Vertex(it.Current())));
    }
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        tolerances.push_back(BRep_Tool::Tolerance(TopoDS::Face(it.Current())));
    }
    return tolerances;
}

struct Combined {
    Combined(const std::vector<TopoDS_Shape>& shapes, Operation operation, bool keepTools = false)
    {
        ImportFeature import;
        import.source = "parts.step";
        for (const TopoDS_Shape& shape : shapes) {
            import.parts.push_back({.name = "Body" + std::to_string(import.parts.size() + 1), .shape = shape});
        }
        const FeatureId bodies = doc.add(std::move(import));
        CombineFeature data;
        data.operation = operation;
        data.keepTools = keepTools;
        for (std::size_t i = 0; i < shapes.size(); ++i) {
            keys.push_back({bodies, static_cast<int>(i)});
            if (i > 0) {
                data.tools.add(keys.back());
            }
        }
        data.target = keys.front();
        combine = doc.add(std::move(data));
    }

    Document doc;
    FeatureId combine = 0;
    std::vector<BodyKey> keys;
};

} // namespace

TEST(OffsetFace, PushesAndPullsAFlatFace)
{
    for (const double distance : {5.0, -5.0}) {
        Document doc;
        addBlock(doc);
        const FeatureId id = doc.add(OffsetFaceFeature{{gp_Pnt(20, 10, 10)}, distance});
        const Model model = recompute(doc);
        EXPECT_EQ(model.status.at(id).health, FeatureHealth::Ok) << model.status.at(id).message;
        EXPECT_NEAR(totalVolume(model), 40.0 * 20.0 * (10.0 + distance), 1e-3);
    }
}

TEST(OffsetFace, RefusesCurvedFaces)
{
    Document doc;
    doc.add(ImportFeature{"pin.step", {{"Pin", geometry::makeCylinder(gp_Pnt(0, 0, 0), 5.0, 10.0), std::nullopt}}});
    const FeatureId id = doc.add(OffsetFaceFeature{{gp_Pnt(5, 0, 5)}, 2.0});
    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(id).health, FeatureHealth::Failed);
    EXPECT_EQ(model.status.at(id).message, "Press Pull moves flat faces only");
}

TEST(Hole, SimpleHoleWithFlatAndPointedBottom)
{
    const double r = 2.5;
    EXPECT_NEAR(removedBy(faceHole(5.0, 6.0)), kPi * r * r * 6.0, 1e-3);
    HoleFeature pointed = faceHole(5.0, 6.0);
    pointed.tipAngle = 118.0;
    const double tip = r / std::tan(59.0 * kPi / 180.0);
    EXPECT_NEAR(removedBy(pointed), kPi * r * r * (6.0 + tip / 3.0), 1e-3);
}

TEST(Hole, CounterboreAndCountersink)
{
    HoleFeature bore = faceHole(5.0, 8.0);
    bore.kind = HoleKind::Counterbore;
    bore.headDiameter = 9.0;
    bore.headDepth = 3.0;
    EXPECT_NEAR(removedBy(bore), kPi * (4.5 * 4.5 * 3.0 + 2.5 * 2.5 * 5.0), 1e-3);

    HoleFeature sink = faceHole(5.0, 8.0);
    sink.kind = HoleKind::Countersink;
    sink.headDiameter = 9.0;
    sink.countersinkAngle = 90.0;
    const double cone = kPi * 2.0 / 3.0 * (4.5 * 4.5 + 4.5 * 2.5 + 2.5 * 2.5);
    EXPECT_NEAR(removedBy(sink), cone + kPi * 2.5 * 2.5 * 6.0, 1e-3);

    HoleFeature tooSmall = bore;
    tooSmall.headDiameter = 4.0;
    Document doc;
    addBlock(doc);
    const FeatureId id = doc.add(tooSmall);
    EXPECT_EQ(recompute(doc).status.at(id).health, FeatureHealth::Failed);
}

TEST(Hole, ThroughAllCutsTheWholeBlock)
{
    HoleFeature hole = faceHole(4.0, 1.0);
    hole.throughAll = true;
    hole.tipAngle = 118.0;
    EXPECT_NEAR(removedBy(hole), kPi * 4.0 * 10.0, 1e-3);
}

TEST(Hole, SketchPointHoleFollowsThePoint)
{
    Document doc;
    addBlock(doc);
    SketchFeature sketch;
    sketch.plane = gp_Ax3(gp_Pnt(0, 0, 10), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
    sketch.planeName = "Face";
    const sketch::Id point = sketch.sketch.addPoint({10, 10});
    const FeatureId sketchId = doc.add(std::move(sketch));
    HoleFeature hole;
    hole.sketch = sketchId;
    hole.sketchPoints = {point};
    hole.diameter = 5.0;
    hole.throughAll = true;
    doc.add(hole);

    Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_TRUE(geometry::findFace(model.bodies[0].shape, gp_Pnt(12.5, 10, 5), 1e-6));

    std::get<SketchFeature>(doc.find(sketchId)->data).sketch.point(point)->pos = {30, 10};
    model = recompute(doc);
    EXPECT_TRUE(geometry::findFace(model.bodies[0].shape, gp_Pnt(32.5, 10, 5), 1e-6));
    EXPECT_FALSE(geometry::findFace(model.bodies[0].shape, gp_Pnt(12.5, 10, 5), 1e-6));
    EXPECT_NEAR(totalVolume(model), 8000.0 - kPi * 6.25 * 10.0, 1e-3);
}

TEST(Move, TranslatesAndRotatesKeepingTheKey)
{
    Document doc;
    const FeatureId block =
        doc.add(ImportFeature{"cube.step", {{"Cube", geometry::makeBox(10.0, 10.0, 10.0), std::nullopt}}});
    MoveFeature move;
    move.bodies = {{block, 0}};
    move.translation = gp_Vec(5, 0, 0);
    move.rotateAxis = AxisKind::Z;
    move.angleDegrees = 90.0;
    move.pivot = gp_Pnt(5, 5, 5);
    doc.add(move);

    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_EQ(model.bodies[0].key(), (BodyKey{block, 0}));
    EXPECT_TRUE(hasVertexAt(model.bodies[0].shape, gp_Pnt(15, 0, 0)));
}

TEST(Move, CopyAddsABodyAndKeepsTheSource)
{
    Document doc;
    const FeatureId block =
        doc.add(ImportFeature{"cube.step", {{"Cube", geometry::makeBox(10.0, 10.0, 10.0), geometry::Color{1, 0, 0}}}});
    MoveFeature move;
    move.bodies = {{block, 0}};
    move.translation = gp_Vec(0, 20, 0);
    move.copy = true;
    const FeatureId moveId = doc.add(move);

    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 2u);
    EXPECT_EQ(model.bodies[0].key(), (BodyKey{block, 0}));
    EXPECT_TRUE(hasVertexAt(model.bodies[0].shape, gp_Pnt(0, 0, 0)));
    EXPECT_EQ(model.bodies[1].key(), (BodyKey{moveId, 0}));
    EXPECT_EQ(model.bodies[1].name, "Cube");
    EXPECT_EQ(model.bodies[1].color, model.bodies[0].color);
    EXPECT_TRUE(hasVertexAt(model.bodies[1].shape, gp_Pnt(0, 20, 0)));
}

TEST(Move, CopyTakesItsAcceptedName)
{
    Document doc;
    const FeatureId block = doc.add(ImportFeature{"cube.step", {{"Cube", geometry::makeBox(10.0, 10.0, 10.0)}}});
    MoveFeature move;
    move.bodies = {{block, 0}};
    move.translation = gp_Vec(0, 20, 0);
    move.copy = true;
    nameCopies(move, {"Body2"});
    doc.add(move);

    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 2u);
    EXPECT_EQ(model.bodies[0].name, "Cube");
    EXPECT_EQ(model.bodies[1].name, "Body2");
}

TEST(Move, CopiesKeepKeyAndNameWhenAnEarlierBodyLeaves)
{
    Document doc;
    MoveFeature move;
    for (const double x : {0.0, 20.0, 40.0}) {
        gp_Trsf shift;
        shift.SetTranslation(gp_Vec(x, 0, 0));
        const TopoDS_Shape cube = geometry::makeBox(10.0, 10.0, 10.0).Moved(TopLoc_Location(shift));
        move.bodies.add({doc.add(ImportFeature{"cube.step", {{"Cube", cube}}}), 0});
    }
    nameCopies(move, {"First", "Second", "Third"});
    move.translation = gp_Vec(0, 20, 0);
    move.copy = true;
    const FeatureId moveId = doc.add(move);
    const geometry::Color blue{0, 0, 1};
    doc.add(AppearanceFeature{{{moveId, 1}}, {}, blue});

    std::get<MoveFeature>(doc.find(moveId)->data).bodies.eraseAt(0);
    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 5u);
    const Body* second = model.body({moveId, 1});
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(second->name, "Second");
    EXPECT_EQ(second->color, blue);
    EXPECT_TRUE(hasVertexAt(second->shape, gp_Pnt(20, 20, 0)));
    const Body* third = model.body({moveId, 2});
    ASSERT_NE(third, nullptr);
    EXPECT_EQ(third->name, "Third");
    EXPECT_FALSE(third->color.has_value());
}

TEST(Move, LaterFilletFindsTheMovedEdge)
{
    Document doc;
    const FeatureId block =
        doc.add(ImportFeature{"cube.step", {{"Cube", geometry::makeBox(10.0, 10.0, 10.0), std::nullopt}}});
    MoveFeature move;
    move.bodies = {{block, 0}};
    move.translation = gp_Vec(20, 0, 0);
    doc.add(move);
    const FeatureId fillet = doc.add(FilletFeature{{FilletSet{{gp_Pnt(25, 0, 10)}, 1.0}}});

    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(fillet).health, FeatureHealth::Ok) << model.status.at(fillet).message;
    EXPECT_LT(totalVolume(model), 1000.0 - 1e-3);
}

TEST(Construction, PlaneAtAngleTurnsAboutTheLine)
{
    PlaneFeature plane;
    plane.kind = PlaneKind::Angle;
    plane.base = originPlane(OriginPlane::XY);
    plane.baseName = "X";
    plane.hinge = gp_Ax1(gp::Origin(), gp::DX());
    plane.angleDegrees = 90.0;
    const ConstructionPlane placed = constructionPlane(plane);
    EXPECT_TRUE(placed.frame.Direction().IsEqual(gp_Dir(0, -1, 0), 1e-9));
    EXPECT_TRUE(placed.frame.XDirection().IsEqual(gp::DX(), 1e-9));
    EXPECT_TRUE(placed.frame.Location().IsEqual(gp::Origin(), 1e-9));
}

TEST(Construction, MidplaneOfParallelAndCrossingPicks)
{
    PlaneFeature parallel;
    parallel.kind = PlaneKind::Midplane;
    parallel.base = originPlane(OriginPlane::XY);
    parallel.baseName = "XY";
    parallel.second = gp_Ax3(gp_Pnt(3, 4, 10), gp_Dir(0, 0, -1), gp_Dir(1, 0, 0));
    parallel.secondName = "Face";
    parallel.secondCenter = gp_Pnt(20, 10, 10);
    const ConstructionPlane middle = constructionPlane(parallel);
    EXPECT_NEAR(middle.frame.Location().Z(), 5.0, 1e-9);
    EXPECT_TRUE(middle.frame.Direction().IsParallel(gp::DZ(), 1e-9));
    EXPECT_NEAR(middle.center.Z(), 5.0, 1e-9);

    PlaneFeature crossing;
    crossing.kind = PlaneKind::Midplane;
    crossing.base = gp_Ax3(gp_Pnt(10, 0, 0), gp::DX(), gp::DY());
    crossing.baseName = "Face";
    crossing.second = gp_Ax3(gp_Pnt(0, 0, 10), gp::DZ(), gp::DX());
    crossing.secondName = "Face";
    const ConstructionPlane bisector = constructionPlane(crossing);
    EXPECT_TRUE(bisector.frame.Location().IsEqual(gp_Pnt(10, 0, 10), 1e-9));
    EXPECT_TRUE(bisector.frame.Direction().IsParallel(gp_Dir(1, 0, -1), 1e-9));
    EXPECT_TRUE(bisector.frame.XDirection().IsParallel(gp::DY(), 1e-9));

    crossing.secondName.clear();
    EXPECT_THROW(constructionPlane(crossing), std::runtime_error);
}

TEST(Construction, AxisThroughTwoPoints)
{
    const auto axis = axisThrough(gp_Pnt(1, 2, 3), gp_Pnt(1, 2, 13));
    ASSERT_TRUE(axis);
    EXPECT_TRUE(axis->Location().IsEqual(gp_Pnt(1, 2, 3), 1e-12));
    EXPECT_TRUE(axis->Direction().IsEqual(gp::DZ(), 1e-12));
    EXPECT_FALSE(axisThrough(gp_Pnt(1, 2, 3), gp_Pnt(1, 2, 3)));
}

TEST(Construction, RevolveAboutAConstructionAxis)
{
    Document doc;
    const FeatureId axis = doc.add(AxisFeature{AxisSource::TwoPoints, gp_Ax1(gp::Origin(), gp::DY()), "Points"});
    SketchFeature data;
    sketch::Sketch& s = data.sketch;
    const auto a = s.addPoint({10, 0});
    const auto b = s.addPoint({20, 0});
    const auto c = s.addPoint({20, 10});
    const auto d = s.addPoint({10, 10});
    s.addLine(a, b);
    s.addLine(b, c);
    s.addLine(c, d);
    s.addLine(d, a);
    const FeatureId sketchId = doc.add(std::move(data));
    RevolveFeature revolve;
    revolve.profiles = {sketchId, {{{15, 5}}}};
    revolve.axis.kind = AxisKind::Construction;
    revolve.axis.construction = axis;
    revolve.bodyName = "Body1";
    const FeatureId revolveId = doc.add(revolve);

    Model model = recompute(doc);
    EXPECT_EQ(model.status.at(revolveId).health, FeatureHealth::Ok) << model.status.at(revolveId).message;
    EXPECT_NEAR(totalVolume(model), kPi * (400.0 - 100.0) * 10.0, 1e-3);

    doc.find(axis)->suppressed = true;
    model = recompute(doc);
    EXPECT_EQ(model.status.at(revolveId).health, FeatureHealth::Failed);
}

TEST(Appearance, BodyColorReplacesFaceColors)
{
    Document doc;
    const FeatureId block = addBlock(doc);
    doc.add(AppearanceFeature{{}, {gp_Pnt(20, 10, 10)}, geometry::Color{0, 0, 1}});
    const FeatureId whole = doc.add(AppearanceFeature{{{block, 0}}, {}, geometry::Color{1, 0, 0}});

    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(whole).health, FeatureHealth::Ok) << model.status.at(whole).message;
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_EQ(model.bodies[0].color, (geometry::Color{1, 0, 0}));
    EXPECT_TRUE(model.bodies[0].faceColors.empty());
}

TEST(Appearance, FaceColorSurvivesLaterFeatures)
{
    Document doc;
    addBlock(doc);
    const geometry::Color blue{0.2, 0.4, 0.8};
    doc.add(AppearanceFeature{{}, {gp_Pnt(20, 10, 10)}, blue});
    doc.add(OffsetFaceFeature{{gp_Pnt(20, 10, 10)}, 5.0});
    doc.add(faceHole(5.0, 4.0));

    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 1u);
    const auto top = geometry::findFace(model.bodies[0].shape, gp_Pnt(5, 5, 15), 1e-3);
    ASSERT_TRUE(top);
    EXPECT_EQ(model.bodies[0].faceColors.find(*top), blue);
    EXPECT_EQ(model.bodies[0].faceColors.size(), 1u);
}

TEST(Appearance, CopiedBodyCarriesTheFaceColor)
{
    Document doc;
    const FeatureId block =
        doc.add(ImportFeature{"cube.step", {{"Cube", geometry::makeBox(10.0, 10.0, 10.0), std::nullopt}}});
    const geometry::Color blue{0.2, 0.4, 0.8};
    doc.add(AppearanceFeature{{}, {gp_Pnt(5, 5, 10)}, blue});
    MoveFeature move;
    move.bodies = {{block, 0}};
    move.translation = gp_Vec(0, 20, 0);
    move.copy = true;
    doc.add(move);

    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 2u);
    const auto copied = geometry::findFace(model.bodies[1].shape, gp_Pnt(5, 25, 10), 1e-3);
    ASSERT_TRUE(copied);
    EXPECT_EQ(model.bodies[1].faceColors.find(*copied), blue);
}

TEST(Appearance, NoColorPutsTheFaceBack)
{
    Document doc;
    addBlock(doc);
    doc.add(AppearanceFeature{{}, {gp_Pnt(20, 10, 10)}, geometry::Color{0, 0, 1}});
    const FeatureId back = doc.add(AppearanceFeature{{}, {gp_Pnt(20, 10, 10)}, std::nullopt, true});

    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(back).health, FeatureHealth::Ok) << model.status.at(back).message;
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_TRUE(model.bodies[0].faceColors.empty());
}

TEST(Appearance, WaitsForAColor)
{
    Document doc;
    const FeatureId block = addBlock(doc);
    const FeatureId waiting = doc.add(AppearanceFeature{{{block, 0}}, {}, std::nullopt});

    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(waiting).health, FeatureHealth::Failed);
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_FALSE(model.bodies[0].color);
}

TEST(Appearance, ReportsTargetsThatAreGone)
{
    Document doc;
    addBlock(doc);
    const FeatureId lost = doc.add(AppearanceFeature{{}, {gp_Pnt(500, 500, 500)}, geometry::Color{0, 0, 1}});

    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(lost).health, FeatureHealth::Failed);
}

TEST(Combine, JoinsCutsAndIntersects)
{
    struct Case {
        Operation operation;
        double volume;
    };
    for (const auto& [operation, volume] :
         {Case{Operation::Join, 6000.0}, {Operation::Cut, 2000.0}, {Operation::Intersect, 2000.0}}) {
        for (const bool keepTools : {false, true}) {
            SCOPED_TRACE(std::string(toString(operation)) + (keepTools ? " and keeps" : ""));
            Combined parts({boxAt(0, 0, 0, 20, 20, 10), boxAt(10, 0, 0, 20, 20, 10)}, operation, keepTools);
            const Model model = recompute(parts.doc);
            EXPECT_EQ(model.status.at(parts.combine).message, "");
            ASSERT_EQ(model.bodies.size(), keepTools ? 2U : 1U);
            EXPECT_EQ(model.bodies.front().key(), parts.keys.front());
            EXPECT_EQ(model.bodies.front().name, "Body1");
            EXPECT_NEAR(geometry::volume(model.bodies.front().shape), volume, 1e-6);
            if (keepTools) {
                EXPECT_NEAR(geometry::volume(model.bodies.back().shape), 4000.0, 1e-6);
            }
        }
    }
}

TEST(Combine, IntersectKeepsWhatEveryBodyHasInCommon)
{
    const Combined parts({boxAt(0, 0, 0, 20, 20, 10), boxAt(10, 0, 0, 20, 20, 10), boxAt(0, 15, 0, 40, 10, 10)},
                         Operation::Intersect);
    const Model model = recompute(parts.doc);
    ASSERT_EQ(model.bodies.size(), 1U);
    EXPECT_NEAR(geometry::volume(model.bodies.front().shape), 10.0 * 5.0 * 10.0, 1e-6);
}

TEST(Combine, AKeptToolComesOutUntouched)
{
    const double almost = 1.5e-7;
    gp_Trsf turn;
    turn.SetRotation(gp::OZ(), 0.7);
    for (const Operation operation : {Operation::Join, Operation::Cut, Operation::Intersect}) {
        SCOPED_TRACE(toString(operation));
        const Combined parts({geometry::makeCylinder(gp_Pnt(0, 0, 0), 5.0, 20.0),
                              geometry::makeCylinder(gp_Pnt(almost, 0, 10), 5.0, 20.0).Moved(TopLoc_Location(turn))},
                             operation, true);
        const TopoDS_Shape tool = std::get<ImportFeature>(parts.doc.features().front().data).parts.back().shape;
        const std::vector<double> before = tolerancesOf(tool);
        const Model model = recompute(parts.doc);
        ASSERT_EQ(model.status.at(parts.combine).health, FeatureHealth::Ok) << model.status.at(parts.combine).message;
        ASSERT_EQ(model.bodies.size(), 2U);
        EXPECT_TRUE(model.bodies.back().shape.IsSame(tool));
        EXPECT_EQ(tolerancesOf(model.bodies.back().shape), before);
        EXPECT_FALSE(geometry::sharesFaces(model.bodies.front().shape, tool));
        EXPECT_NEAR(geometry::volume(model.bodies.back().shape), std::numbers::pi * 25.0 * 20.0, 1e-3);
    }
}

TEST(Combine, SaysWhatIsWrong)
{
    const TopoDS_Shape block = boxAt(0, 0, 0, 20, 20, 10);
    const TopoDS_Shape inside = boxAt(5, 5, 5, 5, 5, 20);
    const TopoDS_Shape around = boxAt(-5, -5, -5, 40, 40, 40);
    const TopoDS_Shape far = boxAt(100, 0, 0, 20, 20, 10);
    const TopoDS_Shape beside = boxAt(20, 0, 0, 20, 20, 10);
    const TopoDS_Shape sheet = TopExp_Explorer(far, TopAbs_FACE).Current();
    struct Case {
        std::vector<TopoDS_Shape> bodies;
        Operation operation;
        FeatureHealth health;
        std::string message;
        std::size_t left;
    };
    const std::vector<Case> cases{
        {{block}, Operation::Join, FeatureHealth::Failed, "Pick at least two bodies", 1},
        {{block, sheet},
         Operation::Join,
         FeatureHealth::Failed,
         "This feature uses a body made of surfaces, which it can't change",
         2},
        {{block, far}, Operation::Cut, FeatureHealth::Failed, "The cut does not intersect Body1", 2},
        {{block, beside}, Operation::Cut, FeatureHealth::Failed, "The cut does not intersect Body1", 2},
        {{block, around}, Operation::Cut, FeatureHealth::Failed, "The cut leaves nothing of Body1", 2},
        {{block, far}, Operation::Intersect, FeatureHealth::Failed, "The intersection leaves nothing of Body1", 2},
        {{block, inside, far},
         Operation::Cut,
         FeatureHealth::Warning,
         "Body3 does not intersect Body1, so it cuts nothing",
         1},
        {{block, far},
         Operation::Join,
         FeatureHealth::Warning,
         "Body2 does not touch Body1, so the result has separate pieces",
         1},
        {{block, boxAt(40, 0, 0, 20, 20, 10), beside}, Operation::Join, FeatureHealth::Ok, "", 1},
    };
    for (const Case& wrong : cases) {
        SCOPED_TRACE(std::string(toString(wrong.operation)) + ": " + wrong.message);
        const Combined parts(wrong.bodies, wrong.operation);
        const Model model = recompute(parts.doc);
        EXPECT_EQ(model.status.at(parts.combine).health, wrong.health);
        EXPECT_EQ(model.status.at(parts.combine).message, wrong.message);
        EXPECT_EQ(model.bodies.size(), wrong.left);
    }
}

TEST(Combine, SaysWhichBodiesAreGone)
{
    Combined parts({boxAt(0, 0, 0, 20, 20, 10), boxAt(10, 0, 0, 20, 20, 10), boxAt(0, 10, 0, 20, 20, 10)},
                   Operation::Join);
    const auto told = [&](BodyKey target, PickList<BodyKey> tools) {
        auto& data = std::get<CombineFeature>(parts.doc.find(parts.combine)->data);
        data.target = target;
        data.tools = std::move(tools);
        return recompute(parts.doc).status.at(parts.combine);
    };
    const BodyKey gone{99, 0};
    EXPECT_EQ(told(gone, {parts.keys[1]}).message, "The body this combine keeps no longer exists");
    EXPECT_EQ(told(parts.keys[0], {gone}).message, "The bodies this combine uses no longer exist");
    const FeatureStatus some = told(parts.keys[0], {parts.keys[1], gone});
    EXPECT_EQ(some.health, FeatureHealth::Warning);
    EXPECT_EQ(some.message, "1 of the selected bodies no longer exist");
}

TEST(Serialization, ACombineThatMakesANewBodyIsRefused)
{
    const Combined parts({boxAt(0, 0, 0, 20, 20, 10), boxAt(10, 0, 0, 20, 20, 10)}, Operation::Cut, true);
    ShapeStore shapes;
    const std::string text = toJson(parts.doc, shapes);
    EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);
    nlohmann::json damaged = nlohmann::json::parse(text);
    damaged["features"].back()["data"]["operation"] = "new_body";
    EXPECT_THROW(fromJson(damaged.dump(), shapes), std::runtime_error);
}

TEST(Serialization, AppearanceRoundTrips)
{
    Document doc;
    const FeatureId block = addBlock(doc);
    doc.add(AppearanceFeature{{{block, 0}}, {gp_Pnt(20, 10, 10)}, geometry::Color{0.25, 0.5, 0.75}});
    doc.add(AppearanceFeature{{}, {gp_Pnt(20, 10, 0)}, std::nullopt, true});

    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    const Document loaded = fromJson(text, shapes);
    EXPECT_EQ(toJson(loaded, shapes), text);
    const auto& colored = std::get<AppearanceFeature>(loaded.features()[1].data);
    ASSERT_TRUE(colored.color);
    EXPECT_NEAR(colored.color->green, 0.5, 1e-12);
    EXPECT_EQ(colored.bodies.size(), 1u);
    EXPECT_EQ(colored.faces.size(), 1u);
    const auto& back = std::get<AppearanceFeature>(loaded.features()[2].data);
    EXPECT_FALSE(back.color);
    EXPECT_TRUE(back.clear);
}

TEST(Serialization, AnImportWithoutFaceColorsLoads)
{
    using nlohmann::json;
    ShapeStore shapes;
    const std::string key = shapes.put(geometry::makeBox(10.0, 10.0, 10.0));
    const json part = {{"name", "Cube"}, {"shape", key}, {"color", {1.0, 0.0, 0.0}}};
    const json data = {{"source", "cube.step"}, {"parts", json::array({part})}};
    const json feature = {{"id", 1}, {"type", "import"}, {"name", "Cube"}, {"suppressed", false}, {"data", data}};
    const json design = {
        {"format", "kalve137-design"}, {"version", kDesignFormatVersion},   {"marker", 1}, {"next_id", 2},
        {"counters", json::object()},  {"features", json::array({feature})}};

    const Document doc = fromJson(design.dump(), shapes);
    const auto& imported = std::get<ImportFeature>(doc.features().front().data);
    ASSERT_EQ(imported.parts.size(), 1u);
    EXPECT_TRUE(imported.parts[0].faceColors.empty());
    ASSERT_TRUE(imported.parts[0].color);
    EXPECT_NEAR(imported.parts[0].color->red, 1.0, 1e-12);
}

TEST(Serialization, NewFeatureTypesRoundTrip)
{
    Document doc;
    const FeatureId block = addBlock(doc);
    doc.add(OffsetFaceFeature{{gp_Pnt(20, 10, 10)}, -2.0});
    HoleFeature hole = faceHole(3.0, 4.0);
    hole.kind = HoleKind::Countersink;
    doc.add(hole);
    MoveFeature move;
    move.bodies = {{block, 0}};
    move.translation = gp_Vec(1, 2, 3);
    move.rotateAxis = AxisKind::Y;
    move.angleDegrees = 30.0;
    move.pivot = gp_Pnt(20, 10, 5);
    move.copy = true;
    nameCopies(move, {"Body2"});
    doc.add(move);
    PlaneFeature angle;
    angle.kind = PlaneKind::Angle;
    angle.baseName = "X";
    angle.hinge = gp_Ax1(gp::Origin(), gp::DX());
    angle.angleDegrees = 30.0;
    doc.add(angle);
    PlaneFeature middle;
    middle.kind = PlaneKind::Midplane;
    middle.baseName = "XY";
    middle.second = gp_Ax3(gp_Pnt(0, 0, 8), gp::DZ(), gp::DX());
    middle.secondName = "Face";
    doc.add(middle);
    const FeatureId axis = doc.add(AxisFeature{AxisSource::Cylinder, gp_Ax1(gp_Pnt(1, 1, 0), gp::DZ()), "Cylinder"});
    doc.add(PointFeature{gp_Pnt(4, 5, 6), "Vertex"});
    PatternFeature pattern;
    pattern.body = {block, 0};
    pattern.kind = PatternKind::Circular;
    pattern.axis.kind = AxisKind::Construction;
    pattern.axis.construction = axis;
    doc.add(pattern);

    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    const Document loaded = fromJson(text, shapes);
    EXPECT_EQ(toJson(loaded, shapes), text);
    EXPECT_EQ(loaded.features()[1].name, "OffsetFace1");
    EXPECT_EQ(std::get<PlaneFeature>(loaded.features()[4].data).kind, PlaneKind::Angle);
    EXPECT_EQ(std::get<MoveFeature>(loaded.features()[3].data).bodies.front().copyName, "Body2");
}

TEST(Serialization, PickNumbersRoundTripAndDamagedOnesAreRefused)
{
    using nlohmann::json;
    Document doc;
    const FeatureId block = addBlock(doc);
    HoleFeature hole = faceHole(3.0, 4.0);
    hole.facePoints.add(gp_Pnt(10, 10, 10));
    hole.facePoints.eraseAt(0);
    hole.sketchPoints = {4, 5};
    hole.sketchPoints.clear();
    doc.add(hole);
    MoveFeature move;
    move.bodies = {{block, 0}, {block, 0}, {block, 0}};
    move.copy = true;
    nameCopies(move, {"First", "Second", "Third"});
    move.bodies.eraseAt(1);
    move.bodies.add({block, 0});
    doc.add(move);

    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);
    const json root = json::parse(text);
    const json& drilled = root["features"][1]["data"];
    EXPECT_EQ(drilled["face_points_numbers"], json({1}));
    EXPECT_FALSE(drilled.contains("face_points_next"));
    EXPECT_FALSE(drilled.contains("sketch_points_numbers"));
    EXPECT_EQ(drilled["sketch_points_next"], 2);
    const json& copied = root["features"][2]["data"];
    EXPECT_EQ(copied["bodies_numbers"], json({0, 2, 3}));
    EXPECT_EQ(copied["copy_names"], json({"First", "Third"}));

    for (const char* numbers : {"[0, 2]", "[0, 2, 2]", "[-1, 2, 3]", "[0, 2, 2147483647]", "[0, 2, \"3\"]", "7"}) {
        json damaged = root;
        damaged["features"][2]["data"]["bodies_numbers"] = json::parse(numbers);
        EXPECT_THROW(fromJson(damaged.dump(), shapes), std::runtime_error) << numbers;
    }
    json damaged = root;
    damaged["features"][1]["data"]["sketch_points_next"] = -1;
    EXPECT_THROW(fromJson(damaged.dump(), shapes), std::runtime_error);
    damaged = root;
    damaged["features"][2]["data"].erase("bodies_numbers");
    EXPECT_THROW(fromJson(damaged.dump(), shapes), std::runtime_error) << "Several picks without numbers";
}

TEST(Serialization, NumbersThatWereOnlyTriedDontCountAsAChange)
{
    MoveFeature move;
    move.bodies = {{1, 0}, {2, 0}};
    MoveFeature tried = move;
    tried.bodies.add({3, 0});
    tried.bodies.eraseAt(2);
    EXPECT_TRUE(savesTheSame(move, tried));
    tried.bodies.eraseAt(1);
    tried.bodies.add({2, 0});
    EXPECT_FALSE(savesTheSame(move, tried)) << "Another number is another copy";
}

TEST(ExtrudeTool, KeepsThePrismAndItsEndCapFromTheSameBuild)
{
    Document doc;
    addBlock(doc);
    SketchFeature sketch;
    sketch.plane = gp_Ax3(gp::Origin(), gp::DZ(), gp::DX());
    sketch.planeName = "XY";
    const sketch::Id a = sketch.sketch.addPoint({30, 5});
    const sketch::Id b = sketch.sketch.addPoint({50, 5});
    const sketch::Id c = sketch.sketch.addPoint({50, 15});
    const sketch::Id d = sketch.sketch.addPoint({30, 15});
    sketch.sketch.addLine(a, b);
    sketch.sketch.addLine(b, c);
    sketch.sketch.addLine(c, d);
    sketch.sketch.addLine(d, a);
    const FeatureId sketchId = doc.add(std::move(sketch));
    const Model base = recompute(doc);

    for (const double taper : {0.0, 5.0}) {
        ExtrudeFeature cut;
        cut.profiles = {sketchId, {{{40, 10}}}};
        cut.distance = 5.0;
        cut.taperDegrees = taper;
        cut.operation = Operation::Cut;
        Feature feature{.id = 99, .name = "Extrude1", .data = cut};
        const Model model = extend(base, feature);
        ASSERT_EQ(model.status.at(99).health, FeatureHealth::Ok) << model.status.at(99).message;
        EXPECT_EQ(model.tool.feature, 99);
        ASSERT_FALSE(model.tool.shape.IsNull());
        EXPECT_NEAR(geometry::volume(model.tool.shape), 1000.0, taper == 0.0 ? 1e-6 : 200.0);
        ASSERT_EQ(model.tool.caps.size(), 1u);
        int corners = 0;
        for (TopExp_Explorer it(model.tool.caps.front(), TopAbs_VERTEX); it.More(); it.Next()) {
            EXPECT_NEAR(BRep_Tool::Pnt(TopoDS::Vertex(it.Current())).Z(), 5.0, 1e-6) << taper;
            ++corners;
        }
        EXPECT_GE(corners, 4) << taper;
        EXPECT_EQ(hasVertexAt(model.tool.caps.front(), gp_Pnt(30, 5, 5)), taper == 0.0) << "taper moves the cap in";

        std::get<ExtrudeFeature>(feature.data).distance = -5.0;
        const Model missed = extend(base, feature);
        EXPECT_EQ(missed.status.at(99).health, FeatureHealth::Failed);
        EXPECT_EQ(missed.tool.feature, 0) << "failed build keeps no tool";
    }
}
