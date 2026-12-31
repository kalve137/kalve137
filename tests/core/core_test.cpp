// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/document.h"
#include "core/naming.h"
#include "core/project.h"
#include "core/projection.h"
#include "core/recompute.h"
#include "core/references.h"
#include "core/serialization.h"
#include "core/undo_stack.h"
#include "geometry/exchange.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "sketch/edit.h"
#include "sketch/offset.h"

#include <gtest/gtest.h>

#include <BRepClass3d_SolidClassifier.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <TopoDS_Vertex.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace kalve137;
using namespace kalve137::core;

namespace {

FeatureId addBaseSketch(Document& doc)
{
    SketchFeature data;
    sketch::Sketch& s = data.sketch;
    const auto a = s.addPoint({0, 0});
    const auto b = s.addPoint({40, 0});
    const auto c = s.addPoint({40, 20});
    const auto d = s.addPoint({0, 20});
    s.addLine(a, b);
    s.addLine(b, c);
    s.addLine(c, d);
    s.addLine(d, a);
    return doc.add(std::move(data));
}

FeatureId addHoleSketch(Document& doc, double radius)
{
    SketchFeature data;
    data.sketch.addCircle(data.sketch.addPoint({20, 10}), radius);
    return doc.add(std::move(data));
}

FeatureId addExtrude(Document& doc, FeatureId sketch, sketch::Vec2 seed, double distance, Operation op)
{
    ExtrudeFeature data;
    data.profiles = {sketch, {seed}};
    data.distance = distance;
    data.operation = op;
    if (op == Operation::NewBody || op == Operation::Join) {
        data.bodyName = doc.takeBodyName();
    }
    return doc.add(std::move(data));
}

double totalVolume(const Model& model)
{
    double total = 0.0;
    for (const Body& body : model.bodies) {
        total += geometry::volume(body.shape);
    }
    return total;
}

double totalVolumeOfSolids(const Model& model)
{
    double total = 0.0;
    for (const Body& body : model.bodies) {
        total += geometry::holdsSolid(body.shape) ? geometry::volume(body.shape) : 0.0;
    }
    return total;
}

Document blockWithHole()
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    addExtrude(doc, base, {5, 5}, 10.0, Operation::NewBody);
    const FeatureId hole = addHoleSketch(doc, 5.0);
    addExtrude(doc, hole, {20, 10}, 10.0, Operation::Cut);
    return doc;
}

struct PickedSketch {
    Document doc;
    FeatureId sketch = 0;
    FeatureId extrude = 0;

    sketch::Sketch& curves() { return std::get<SketchFeature>(doc.find(sketch)->data).sketch; }
    const PickList<ProfilePick>& picks() const
    {
        return std::get<ExtrudeFeature>(doc.find(extrude)->data).profiles.seeds;
    }
    void expectFails(const char* what) const
    {
        const Model model = recompute(doc);
        EXPECT_EQ(model.status.at(extrude).health, FeatureHealth::Failed) << what;
        EXPECT_EQ(model.status.at(extrude).message, "A profile this feature uses no longer exists") << what;
    }
    void expectVolume(double volume, const char* what) const
    {
        const Model model = recompute(doc);
        EXPECT_EQ(model.status.at(extrude).health, FeatureHealth::Ok) << what << model.status.at(extrude).message;
        EXPECT_NEAR(totalVolume(model), volume, 1e-3) << what;
    }
};

PickedSketch pickedAt(FeatureId (*addSketch)(Document&), sketch::Vec2 at)
{
    PickedSketch result;
    result.sketch = addSketch(result.doc);
    result.extrude = addExtrude(result.doc, result.sketch, at, 10.0, Operation::NewBody);
    keyProfiles(result.doc, recompute(result.doc));
    return result;
}

FeatureId addRingSketch(Document& doc)
{
    SketchFeature data;
    data.plane = originPlane(OriginPlane::XZ);
    data.sketch.addCircle(data.sketch.addPoint({50, 0}), 20.0);
    data.sketch.addCircle(data.sketch.addPoint({60, 0}), 3.0);
    return doc.add(std::move(data));
}

TopoDS_Shape boxAt(const gp_Pnt& corner, double dx, double dy, double dz)
{
    gp_Trsf move;
    move.SetTranslation(gp_Vec(gp_Pnt(), corner));
    return geometry::makeBox(dx, dy, dz).Moved(TopLoc_Location(move));
}

TopoDS_Shape skinAt(const gp_Pnt& corner, double dx, double dy, double dz)
{
    return TopExp_Explorer(boxAt(corner, dx, dy, dz), TopAbs_SHELL).Current();
}

enum class FirstFace { Missing, InsideOut };

TopoDS_Shape boxWithFirstFace(FirstFace first)
{
    BRep_Builder builder;
    TopoDS_Shell shell;
    builder.MakeShell(shell);
    TopExp_Explorer face(geometry::makeBox(10.0, 10.0, 10.0), TopAbs_FACE);
    if (first == FirstFace::InsideOut) {
        builder.Add(shell, face.Current().Reversed());
    }
    for (face.Next(); face.More(); face.Next()) {
        builder.Add(shell, face.Current());
    }
    TopoDS_Solid solid;
    builder.MakeSolid(solid);
    builder.Add(solid, shell);
    return solid;
}

TopoDS_Shape togetherWith(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    BRep_Builder builder;
    TopoDS_Compound all;
    builder.MakeCompound(all);
    builder.Add(all, a);
    builder.Add(all, b);
    return all;
}

const double kBlockWithHoleVolume = 40.0 * 20.0 * 10.0 - std::numbers::pi * 25.0 * 10.0;

} // namespace

TEST(Document, DefaultNamesAndMarker)
{
    Document doc;
    const FeatureId sketch = addBaseSketch(doc);
    const FeatureId extrude = addExtrude(doc, sketch, {5, 5}, 10.0, Operation::NewBody);
    EXPECT_EQ(doc.find(sketch)->name, "Sketch1");
    EXPECT_EQ(doc.find(extrude)->name, "Extrude1");
    EXPECT_EQ(doc.marker(), 2u);

    doc.setMarker(1);
    const FeatureId inserted = addBaseSketch(doc);
    EXPECT_EQ(doc.indexOf(inserted), 1);
    EXPECT_EQ(doc.marker(), 2u);
    EXPECT_TRUE(doc.isRolledBack(extrude));
}

TEST(Recompute, ExtrudeAndCut)
{
    const Model model = recompute(blockWithHole());
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_EQ(model.bodies[0].name, "Body1");
    EXPECT_NEAR(totalVolume(model), kBlockWithHoleVolume, 1e-3);
    for (const auto& [id, status] : model.status) {
        EXPECT_EQ(status.health, FeatureHealth::Ok) << status.message;
    }
}

TEST(Recompute, SymmetricAndReversedExtrude)
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    const FeatureId extrude = addExtrude(doc, base, {5, 5}, -10.0, Operation::NewBody);
    std::get<ExtrudeFeature>(doc.find(extrude)->data).extent = ExtrudeExtent::Symmetric;
    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_NEAR(totalVolume(model), 8000.0, 1e-3);
}

TEST(Recompute, TwoSidedExtrudeSpansBothDistances)
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    const FeatureId extrude = addExtrude(doc, base, {5, 5}, 10.0, Operation::NewBody);
    auto& data = std::get<ExtrudeFeature>(doc.find(extrude)->data);
    data.extent = ExtrudeExtent::TwoSides;
    data.secondDistance = 5.0;
    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_NEAR(totalVolume(model), 12000.0, 1e-3);
    EXPECT_TRUE(geometry::findFace(model.bodies[0].shape, gp_Pnt(20, 10, -5), 1e-6).has_value());

    ShapeStore shapes;
    const Document loaded = fromJson(toJson(doc, shapes), shapes);
    const auto& reloaded = std::get<ExtrudeFeature>(loaded.find(extrude)->data);
    EXPECT_EQ(reloaded.extent, ExtrudeExtent::TwoSides);
    EXPECT_DOUBLE_EQ(reloaded.secondDistance, 5.0);
}

TEST(Recompute, ExtendMatchesRecomputeAndKeepsUntouchedBodies)
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    addExtrude(doc, base, {5, 5}, 10.0, Operation::NewBody);
    const Model before = recompute(doc);

    SketchFeature far;
    far.plane = gp_Ax3(gp_Pnt(0, 100, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
    far.planeName = "Face";
    far.sketch.addCircle(far.sketch.addPoint({0, 0}), 5.0);
    const FeatureId circle = doc.add(std::move(far));
    const Model withSketch = extend(before, *doc.find(circle));
    const FeatureId pad = addExtrude(doc, circle, {0, 0}, 10.0, Operation::NewBody);

    const Model extended = extend(withSketch, *doc.find(pad));
    const Model full = recompute(doc);
    ASSERT_EQ(extended.bodies.size(), full.bodies.size());
    EXPECT_NEAR(totalVolume(extended), totalVolume(full), 1e-6);
    EXPECT_EQ(extended.status.at(pad).health, FeatureHealth::Ok);
    EXPECT_TRUE(extended.bodies[0].shape.IsSame(before.bodies[0].shape));
}

TEST(Recompute, JoinFusesTouchingBodies)
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    addExtrude(doc, base, {5, 5}, 10.0, Operation::NewBody);
    SketchFeature top;
    top.plane = gp_Ax3(gp_Pnt(0, 0, 10), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
    top.planeName = "Face";
    top.sketch.addCircle(top.sketch.addPoint({20, 10}), 5.0);
    const FeatureId boss = doc.add(std::move(top));
    addExtrude(doc, boss, {20, 10}, 5.0, Operation::Join);
    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_NEAR(totalVolume(model), 8000.0 + std::numbers::pi * 25.0 * 5.0, 1e-3);
}

TEST(Recompute, JoinThatTouchesNoBodyWarns)
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    const FeatureId plate = addExtrude(doc, base, {5, 5}, 10.0, Operation::Join);
    const FeatureId boss = addExtrude(doc, addHoleSketch(doc, 5.0), {20, 10}, 15.0, Operation::Join);
    Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 1U);
    EXPECT_EQ(model.status.at(plate).health, FeatureHealth::Ok) << "First body has nothing to join";
    EXPECT_EQ(model.status.at(boss).health, FeatureHealth::Ok) << model.status.at(boss).message;

    sketch::Sketch& s = std::get<SketchFeature>(doc.find(base)->data).sketch;
    for (const auto& [id, curve] : s.curves()) {
        const sketch::Id corner = curve.points[0];
        s.point(corner)->pos.x = std::min(s.point(corner)->pos.x, 10.0);
    }
    model = recompute(doc);
    EXPECT_EQ(model.bodies.size(), 2U);
    EXPECT_EQ(model.status.at(plate).health, FeatureHealth::Ok) << model.status.at(plate).message;
    EXPECT_EQ(model.status.at(boss).health, FeatureHealth::Warning);
    EXPECT_EQ(model.status.at(boss).message, "This join touches no body, so it is a body of its own");
}

TEST(Recompute, JoinSearchesNoneOfTheBodiesFarAway)
{
    constexpr int kFar = 700;
    std::vector<geometry::StepPart> parts{{"Block", boxAt({0, 0, 0}, 40.0, 20.0, 10.0)}};
    for (int i = 0; i < kFar; ++i) {
        parts.push_back({"Far " + std::to_string(i), boxAt({100.0 + 20.0 * i, 0, 0}, 10.0, 10.0, 10.0)});
    }
    Document doc;
    doc.add(ImportFeature{"assembly.step", std::move(parts)});
    const FeatureId boss = addExtrude(doc, addHoleSketch(doc, 5.0), {20, 10}, 15.0, Operation::Join);

    const std::size_t before = geometry::touchSearches();
    const Model model = recompute(doc);
    EXPECT_EQ(geometry::touchSearches() - before, 1U) << "only the block it stands in";
    EXPECT_EQ(model.status.at(boss).health, FeatureHealth::Ok) << model.status.at(boss).message;
    EXPECT_EQ(model.bodies.size(), kFar + 1U);
    EXPECT_NEAR(geometry::volume(model.bodies.front().shape), 8000.0 + std::numbers::pi * 25.0 * 5.0, 1e-3);
}

TEST(Recompute, ToolsKeepSurfaceBodies)
{
    const std::vector<geometry::StepPart> parts{
        {"Left", boxAt({0, 0, 0}, 19.0, 20.0, 10.0)},
        {"Through", skinAt({15, 5, -10}, 10.0, 10.0, 30.0)},
        {"Right", boxAt({21, 0, 0}, 19.0, 20.0, 10.0)},
        {"Away", skinAt({100, 0, 0}, 5.0, 5.0, 5.0)},
        {"Touching", TopExp_Explorer(boxAt({15, 5, 15}, 10.0, 10.0, 5.0), TopAbs_FACE).Current()},
        {"Both", togetherWith(skinAt({18, 8, 2}, 4.0, 4.0, 4.0), skinAt({200, 0, 0}, 5.0, 5.0, 5.0))},
    };
    const auto check = [&](const char* what, const auto& addTool, std::size_t solids, auto&& changed) {
        Document doc;
        doc.add(ImportFeature{"board.step", parts});
        const double before = totalVolumeOfSolids(recompute(doc));
        const FeatureId tool = addTool(doc);
        const Model model = recompute(doc);
        EXPECT_EQ(model.status.at(tool).health, FeatureHealth::Ok) << what << model.status.at(tool).message;
        EXPECT_TRUE(changed(before, totalVolumeOfSolids(model))) << what;
        std::size_t left = 0;
        for (const Body& body : model.bodies) {
            left += geometry::holdsSolid(body.shape) ? 1 : 0;
        }
        EXPECT_EQ(left, solids) << what;
        for (const geometry::StepPart& part : parts) {
            if (geometry::holdsSolid(part.shape)) {
                continue;
            }
            EXPECT_EQ(std::ranges::count_if(
                          model.bodies,
                          [&](const Body& body) { return body.name == part.name && body.shape.IsSame(part.shape); }),
                      1)
                << what << " changed " << part.name;
        }
    };
    const auto extrudeWith = [](Operation op) {
        return [op](Document& doc) { return addExtrude(doc, addHoleSketch(doc, 5.0), {20, 10}, 15.0, op); };
    };
    const auto less = [](double before, double after) { return after < before - 1.0; };
    const auto more = [](double before, double after) { return after > before + 1.0; };
    check("Cut", extrudeWith(Operation::Cut), 2, less);
    check("Intersect", extrudeWith(Operation::Intersect), 2, less);
    check("Join", extrudeWith(Operation::Join), 1, more);
    check(
        "Hole",
        [](Document& doc) {
            SketchFeature data;
            data.plane = gp_Ax3(gp_Pnt(0, 0, 10), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
            data.planeName = "Face";
            const sketch::Id center = data.sketch.addPoint({20, 10});
            HoleFeature hole;
            hole.sketch = doc.add(std::move(data));
            hole.sketchPoints = {center};
            hole.throughAll = true;
            return doc.add(std::move(hole));
        },
        2, less);
}

TEST(Recompute, AToolThatMeetsOnlySurfacesTreatsThemAsMissed)
{
    const auto run = [](Operation op) {
        Document doc;
        doc.add(ImportFeature{"skin.step", {{"Skin", skinAt({10, 0, 0}, 20.0, 20.0, 10.0)}}});
        const FeatureId tool = addExtrude(doc, addHoleSketch(doc, 5.0), {20, 10}, 15.0, op);
        const Model model = recompute(doc);
        return std::pair(model.status.at(tool).message, model.bodies.size());
    };
    EXPECT_EQ(run(Operation::Cut), std::pair(std::string("The cut does not intersect any body"), std::size_t{1}));
    EXPECT_EQ(run(Operation::Intersect),
              std::pair(std::string("The intersection does not overlap any body"), std::size_t{1}));
    EXPECT_EQ(run(Operation::Join), std::pair(std::string(), std::size_t{2})) << "a join with no solid adds a body";
}

TEST(Recompute, ACutStillErasesABodyItRemoves)
{
    Document doc;
    doc.add(ImportFeature{"parts.step",
                          {{"Gone", boxAt({2, 2, 2}, 3.0, 3.0, 3.0)},
                           {"Gone too", boxAt({10, 2, 2}, 3.0, 3.0, 3.0)},
                           {"Skin", skinAt({20, 2, 2}, 3.0, 3.0, 3.0)},
                           {"Trimmed", boxAt({30, 0, 0}, 20.0, 20.0, 10.0)},
                           {"Gone last", boxAt({2, 10, 2}, 3.0, 3.0, 3.0)}}});
    addExtrude(doc, addBaseSketch(doc), {5, 5}, 10.0, Operation::Cut);
    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 2u);
    EXPECT_EQ(model.bodies[0].name, "Skin");
    EXPECT_EQ(model.bodies[1].name, "Trimmed");
    EXPECT_NEAR(geometry::volume(model.bodies[1].shape), 10.0 * 20.0 * 10.0, 1e-3);
}

TEST(Recompute, AToolThatFailsOnOneBodyFailsTheFeature)
{
    const std::vector<geometry::StepPart> parts{{"Whole", boxAt({20, 0, 0}, 20.0, 20.0, 10.0)},
                                                {"Broken", boxWithFirstFace(FirstFace::InsideOut)}};
    const auto run = [&](Operation op) {
        Document doc;
        doc.add(ImportFeature{"parts.step", parts});
        SketchFeature data;
        data.sketch.addCircle(data.sketch.addPoint({15, 5}), 8.0);
        const FeatureId sketch = doc.add(std::move(data));
        const FeatureId tool = addExtrude(doc, sketch, {15, 5}, 5.0, op);
        const Model model = recompute(doc);
        EXPECT_EQ(model.status.at(tool).health, FeatureHealth::Failed);
        EXPECT_EQ(model.bodies.size(), parts.size());
        for (std::size_t i = 0; i < std::min(model.bodies.size(), parts.size()); ++i) {
            EXPECT_TRUE(model.bodies[i].shape.IsSame(parts[i].shape)) << parts[i].name;
        }
        return model.status.at(tool).message;
    };
    EXPECT_EQ(run(Operation::Cut), "Broken: Could not check for overlap");
    EXPECT_EQ(run(Operation::Intersect), "Broken: Could not check for overlap");
    EXPECT_EQ(run(Operation::Join), "Broken: Join failed");
}

TEST(Recompute, HolesAroundAnOpenBodyStillCutTheOthers)
{
    const TopoDS_Shape open = boxWithFirstFace(FirstFace::Missing);
    for (const Operation op : {Operation::Cut, Operation::Intersect}) {
        SCOPED_TRACE(toString(op));
        Document doc;
        doc.add(ImportFeature{"parts.step", {{"Open", open}, {"Plate", boxAt({-20, -20, -10}, 50.0, 50.0, 5.0)}}});
        SketchFeature data;
        data.plane = gp_Ax3(gp_Pnt(0, 0, -12), gp::DZ(), gp::DX());
        ExtrudeFeature holes;
        for (const double x : {-15.0, 25.0}) {
            for (const double y : {-15.0, 25.0}) {
                data.sketch.addCircle(data.sketch.addPoint({x, y}), 2.0);
                holes.profiles.seeds.add({{x, y}});
            }
        }
        holes.profiles.sketch = doc.add(std::move(data));
        holes.distance = 24.0;
        holes.operation = op;
        const FeatureId tool = doc.add(std::move(holes));
        const Model model = recompute(doc);
        EXPECT_EQ(model.status.at(tool).health, FeatureHealth::Warning);
        EXPECT_EQ(model.status.at(tool).message, "Open is not a closed solid, so this feature leaves it as it is");
        ASSERT_EQ(model.bodies.size(), 2U);
        EXPECT_TRUE(model.bodies[0].shape.IsSame(open));
        const double pins = 4.0 * std::numbers::pi * 4.0 * 5.0;
        EXPECT_NEAR(geometry::volume(model.bodies[1].shape), op == Operation::Cut ? 50.0 * 50.0 * 5.0 - pins : pins,
                    1e-3);
    }
}

TEST(Recompute, AJoinLeavesAnOpenBodyAlone)
{
    const TopoDS_Shape open = boxWithFirstFace(FirstFace::Missing);
    const auto run = [&](const std::vector<geometry::StepPart>& parts, const std::string& message) {
        Document doc;
        doc.add(ImportFeature{"parts.step", parts});
        SketchFeature data;
        data.sketch.addCircle(data.sketch.addPoint({15, 5}), 8.0);
        const FeatureId tool = addExtrude(doc, doc.add(std::move(data)), {15, 5}, 5.0, Operation::Join);
        Model model = recompute(doc);
        EXPECT_EQ(model.status.at(tool).health, FeatureHealth::Warning);
        EXPECT_EQ(model.status.at(tool).message, message);
        EXPECT_TRUE(model.bodies.at(0).shape.IsSame(open));
        return model;
    };
    const std::string one = "Open is not a closed solid, so this feature leaves it as it is";
    const TopoDS_Shape whole = boxAt({20, 0, 0}, 20.0, 20.0, 10.0);
    const Model joined = run({{"Open", open}, {"Whole", whole}}, one);
    ASSERT_EQ(joined.bodies.size(), 2U);
    EXPECT_GT(geometry::volume(joined.bodies[1].shape), 4000.0);
    const Model apart = run({{"Open", open}, {"Open too", open}, {"Far", boxAt({90, 0, 0}, 5.0, 5.0, 5.0)}},
                            "Open and 1 more are not closed solids, so this feature leaves them as they are");
    ASSERT_EQ(apart.bodies.size(), 4U);
    EXPECT_NEAR(geometry::volume(apart.bodies[3].shape), std::numbers::pi * 64.0 * 5.0, 1e-3);
}

TEST(Recompute, ACutIgnoresAnOpenBodyItDoesNotReach)
{
    Document doc;
    doc.add(ImportFeature{
        "parts.step",
        {{"Open", boxWithFirstFace(FirstFace::Missing)}, {"Whole", boxAt({20, 0, 0}, 20.0, 20.0, 10.0)}}});
    SketchFeature data;
    data.sketch.addCircle(data.sketch.addPoint({30, 10}), 5.0);
    const FeatureId sketch = doc.add(std::move(data));
    const FeatureId tool = addExtrude(doc, sketch, {30, 10}, 10.0, Operation::Cut);
    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(tool).health, FeatureHealth::Ok) << model.status.at(tool).message;
    ASSERT_EQ(model.bodies.size(), 2U);
    EXPECT_NEAR(geometry::volume(model.bodies[1].shape), 4000.0 - std::numbers::pi * 25.0 * 10.0, 1e-3);
}

TEST(Recompute, ToolsRefuseASurfaceBody)
{
    const TopoDS_Shape skin = skinAt({0, 0, 0}, 40.0, 20.0, 10.0);
    PatternFeature pattern;
    pattern.body = {1, 0};
    pattern.count = 3;
    pattern.spacing = 50.0;
    const gp_Pnt top(20, 10, 10);
    const gp_Pnt edge(20, 0, 10);
    const std::vector<std::pair<const char*, FeatureData>> tools{
        {"Fillet", FilletFeature{{FilletSet{{edge}, 1.0}}}},
        {"Chamfer", ChamferFeature{{edge}, 1.0}},
        {"Shell", ShellFeature{{top}, 1.0}},
        {"Press Pull", OffsetFaceFeature{{top}, 2.0}},
        {"Pattern", pattern},
    };
    for (const auto& [name, data] : tools) {
        Document doc;
        doc.add(ImportFeature{"skin.step", {{"Skin", skin}}});
        const FeatureId tool = doc.add(data);
        const Model model = recompute(doc);
        EXPECT_EQ(model.status.at(tool).health, FeatureHealth::Failed) << name;
        EXPECT_EQ(model.status.at(tool).message, "This feature uses a body made of surfaces, which it can't change")
            << name;
        ASSERT_EQ(model.bodies.size(), 1u) << name;
        EXPECT_TRUE(model.bodies[0].shape.IsSame(skin)) << name;
    }
}

TEST(Recompute, RollbackHidesLaterFeatures)
{
    Document doc = blockWithHole();
    doc.setMarker(2);
    const Model model = recompute(doc);
    EXPECT_NEAR(totalVolume(model), 8000.0, 1e-3);
    EXPECT_EQ(model.status.at(doc.features()[3].id).health, FeatureHealth::RolledBack);
}

TEST(Recompute, StopsBeforeTheNextFeatureWhenAsked)
{
    const Document doc = blockWithHole();
    int asked = 0;
    const Model model = recompute(doc, nullptr, [&asked] { return ++asked > 2; });
    EXPECT_EQ(asked, 3);
    EXPECT_EQ(model.status.size(), 2U);
    EXPECT_NEAR(totalVolume(model), 8000.0, 1e-3);
}

TEST(Recompute, SuppressedFeatureIsSkipped)
{
    Document doc = blockWithHole();
    doc.find(doc.features()[3].id)->suppressed = true;
    EXPECT_NEAR(totalVolume(recompute(doc)), 8000.0, 1e-3);
}

TEST(Recompute, MissingProfileFailsOnlyThatFeature)
{
    Document doc = blockWithHole();
    auto& cut = std::get<ExtrudeFeature>(doc.find(doc.features()[3].id)->data);
    cut.profiles.seeds = {{{100, 100}}};
    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(doc.features()[3].id).health, FeatureHealth::Failed);
    EXPECT_NEAR(totalVolume(model), 8000.0, 1e-3);
}

TEST(Recompute, ANestedCircleKeepsItsPickWhenItsOldPointLandsInTheRing)
{
    PickedSketch ring = pickedAt(addRingSketch, {60, 0});
    RevolveFeature revolve;
    revolve.profiles = {ring.sketch, ring.picks()};
    revolve.axis = {AxisKind::Z, 0, 0};
    const FeatureId revolved = ring.doc.add(std::move(revolve));
    ring.doc.find(ring.extrude)->suppressed = true;

    const sketch::Id small = ring.curves().curves().rbegin()->first;
    ring.curves().point(ring.curves().curve(small)->points.front())->pos = {40, 0};
    const double area = std::numbers::pi * 9.0;
    const Model model = recompute(ring.doc);
    ASSERT_EQ(model.status.at(revolved).health, FeatureHealth::Ok) << model.status.at(revolved).message;
    EXPECT_NEAR(totalVolume(model), area * 2.0 * std::numbers::pi * 40.0, 1e-2);

    ring.doc.find(revolved)->suppressed = true;
    ring.doc.find(ring.extrude)->suppressed = false;
    ring.expectVolume(area * 10.0, "extrude");
}

TEST(Recompute, APickFollowsAFilletedCornerAndANewHole)
{
    PickedSketch block = pickedAt(addBaseSketch, {5, 5});
    sketch::Sketch& s = block.curves();
    const sketch::Id corner = s.curves().begin()->second.points.front();
    const std::optional<sketch::Sketch> rounded = sketch::filletCorner(s, corner, 2.0);
    ASSERT_TRUE(rounded);
    s = *rounded;
    const double roundedVolume = 8000.0 - ((4.0 - std::numbers::pi) * 10.0);
    block.expectVolume(roundedVolume, "fillet");

    s.addCircle(s.addPoint({5, 5}), 1.0);
    block.expectVolume(roundedVolume - (std::numbers::pi * 10.0), "hole over the old point");
}

TEST(Recompute, ASplitOrDeletedProfileFailsInsteadOfGuessing)
{
    PickedSketch block = pickedAt(addBaseSketch, {5, 5});
    const Document whole = block.doc;
    block.curves().addLine(block.curves().addPoint({20, -5}), block.curves().addPoint({20, 25}));
    block.expectFails("line across the rectangle");
    block.doc = whole;
    block.curves().remove(block.curves().curves().begin()->first);
    block.expectFails("side deleted");

    PickedSketch disk = pickedAt([](Document& doc) { return addHoleSketch(doc, 5.0); }, {20, 10});
    disk.curves().addLine(disk.curves().addPoint({10, 9}), disk.curves().addPoint({30, 9}));
    disk.expectFails("chord across the circle");
}

TEST(Recompute, APickWhoseCurvesAreAllGoneFails)
{
    PickedSketch ring = pickedAt(addRingSketch, {60, 0});
    const Document whole = ring.doc;
    const sketch::Id small = ring.curves().curves().rbegin()->first;
    ring.curves().curve(small)->construction = true;
    ring.expectFails("circle made construction");
    ring.doc = whole;
    ring.curves().remove(small);
    ring.expectFails("circle deleted");
}

TEST(Recompute, APickWithoutCurvesResolvesByPoint)
{
    PickedSketch ring = pickedAt(addRingSketch, {60, 0});
    std::get<ExtrudeFeature>(ring.doc.find(ring.extrude)->data).profiles.seeds = {{{60, 0}}};
    ring.expectVolume(std::numbers::pi * 90.0, "point in the small circle");
    const sketch::Id small = ring.curves().curves().rbegin()->first;
    ring.curves().remove(small);
    ring.expectVolume(std::numbers::pi * 4000.0, "point in what is left");
}

TEST(Recompute, RevolveAroundSketchLine)
{
    Document doc;
    SketchFeature data;
    data.plane = originPlane(OriginPlane::XZ);
    sketch::Sketch& s = data.sketch;
    const auto a = s.addPoint({0, 0});
    const auto b = s.addPoint({10, 0});
    const auto c = s.addPoint({10, 30});
    const auto d = s.addPoint({0, 30});
    s.addLine(a, b);
    s.addLine(b, c);
    s.addLine(c, d);
    const auto axisLine = s.addLine(d, a);
    const FeatureId sketch = doc.add(std::move(data));

    RevolveFeature revolve;
    revolve.profiles = {sketch, {{{5, 15}}}};
    revolve.axis = {AxisKind::SketchLine, sketch, axisLine};
    revolve.bodyName = doc.takeBodyName();
    doc.add(std::move(revolve));

    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_NEAR(totalVolume(model), std::numbers::pi * 100.0 * 30.0, 1e-2);
}

TEST(Recompute, FilletAndChamferFindEdgesByPointOnEdge)
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    addExtrude(doc, base, {5, 5}, 10.0, Operation::NewBody);
    doc.add(FilletFeature{{FilletSet{{gp_Pnt(0, 0, 5)}, 2.0}}});
    doc.add(ChamferFeature{{gp_Pnt(20, 0, 10)}, 1.0});

    const Model model = recompute(doc);
    for (const auto& [id, status] : model.status) {
        EXPECT_EQ(status.health, FeatureHealth::Ok) << status.message;
    }
    const double filletLoss = (4.0 - std::numbers::pi) * 10.0;
    const double chainLength = 38.0 + std::numbers::pi + 18.0;
    EXPECT_NEAR(totalVolume(model), 8000.0 - filletLoss - 0.5 * chainLength, 0.5);
}

TEST(Recompute, ShellOpensTopFaceInside)
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    addExtrude(doc, base, {5, 5}, 10.0, Operation::NewBody);
    doc.add(ShellFeature{{gp_Pnt(10, 20, 10)}, 2.0, true});

    const Model model = recompute(doc);
    for (const auto& [id, status] : model.status) {
        EXPECT_EQ(status.health, FeatureHealth::Ok) << status.message;
    }
    EXPECT_NEAR(totalVolume(model), 8000.0 - 16.0 * 36.0 * 8.0, 1e-3);
}

TEST(Recompute, ShellOutsideKeepsCavityAtBodySize)
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    addExtrude(doc, base, {5, 5}, 10.0, Operation::NewBody);
    doc.add(ShellFeature{{gp_Pnt(10, 20, 10)}, 2.0, false});

    const Model model = recompute(doc);
    EXPECT_NEAR(totalVolume(model), 24.0 * 44.0 * 12.0 - 8000.0, 1e-3);
}

TEST(Recompute, ShellReportsMissingFaces)
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    addExtrude(doc, base, {5, 5}, 10.0, Operation::NewBody);
    const FeatureId shell = doc.add(ShellFeature{{gp_Pnt(100, 100, 100)}, 2.0, true});

    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(shell).health, FeatureHealth::Failed);
    EXPECT_NEAR(totalVolume(model), 8000.0, 1e-3);
}

TEST(Recompute, ShellOpensAFaceWhereARoundMeetsAChamfer)
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    addExtrude(doc, base, {5, 5}, 20.0, Operation::NewBody);
    doc.add(FilletFeature{{FilletSet{{gp_Pnt(20, 0, 20)}, 3.0}}});
    doc.add(ChamferFeature{{gp_Pnt(40, 10, 20)}, 2.0});
    const FeatureId shell = doc.add(ShellFeature{{gp_Pnt(40, 10, 5)}, 2.0, true});

    const Model model = recompute(doc);
    ASSERT_EQ(model.status.at(shell).health, FeatureHealth::Ok) << model.status.at(shell).message;
    const TopoDS_Shape& body = model.bodies.at(0).shape;
    const auto state = [&](const gp_Pnt& point) {
        BRepClass3d_SolidClassifier classifier(body, point, 1e-6);
        return classifier.State();
    };
    EXPECT_EQ(state(gp_Pnt(20, 10, 10)), TopAbs_OUT);
    EXPECT_EQ(state(gp_Pnt(39, 10, 10)), TopAbs_OUT);
    EXPECT_EQ(state(gp_Pnt(20, 10, 19)), TopAbs_IN);
    EXPECT_EQ(state(gp_Pnt(20, 1, 10)), TopAbs_IN);
    EXPECT_EQ(state(gp_Pnt(1, 10, 10)), TopAbs_IN);
    EXPECT_EQ(state(gp_Pnt(20, 10, 1)), TopAbs_IN);
}

TEST(Recompute, ShellFailsRatherThanDroppingWalls)
{
    for (const bool withHole : {false, true}) {
        SCOPED_TRACE(withHole ? "with hole" : "without hole");
        Document doc;
        SketchFeature data;
        sketch::Sketch& s = data.sketch;
        const auto a = s.addPoint({0, 0});
        const auto b = s.addPoint({60, 0});
        const auto c = s.addPoint({60, 30});
        const auto d = s.addPoint({0, 30});
        s.addLine(a, b);
        s.addLine(b, c);
        s.addLine(c, d);
        s.addLine(d, a);
        const FeatureId base = doc.add(std::move(data));
        addExtrude(doc, base, {5, 5}, 20.0, Operation::NewBody);
        doc.add(FilletFeature{{FilletSet{{gp_Pnt(30, 0, 20)}, 3.0}}});
        doc.add(ChamferFeature{{gp_Pnt(60, 15, 20),
                                gp_Pnt(60, 3.0 - 1.5 * std::numbers::sqrt2, 17.0 + 1.5 * std::numbers::sqrt2),
                                gp_Pnt(60, 0, 8.5)},
                               2.0});
        if (withHole) {
            HoleFeature hole;
            hole.facePoints = {gp_Pnt(30, 15, 20)};
            hole.diameter = 5.0;
            hole.depth = 10.0;
            doc.add(hole);
        }
        const FeatureId shell = doc.add(ShellFeature{{gp_Pnt(60, 15, 5)}, 2.0, true});

        const Model model = recompute(doc);
        if (model.status.at(shell).health != FeatureHealth::Ok) {
            EXPECT_EQ(model.status.at(shell).health, FeatureHealth::Failed);
            EXPECT_FALSE(model.status.at(shell).message.empty());
            continue;
        }
        const TopoDS_Shape& body = model.bodies.at(0).shape;
        const auto state = [&](const gp_Pnt& point) {
            BRepClass3d_SolidClassifier classifier(body, point, 1e-6);
            return classifier.State();
        };
        EXPECT_EQ(state(gp_Pnt(15, 15, 10)), TopAbs_OUT);
        for (const gp_Pnt& wall : {gp_Pnt(15, 15, 1), gp_Pnt(15, 29, 10), gp_Pnt(15, 1, 10), gp_Pnt(1, 15, 10)}) {
            EXPECT_EQ(state(wall), TopAbs_IN) << wall.X() << " " << wall.Y() << " " << wall.Z();
        }
    }
}
TEST(Recompute, SketchFollowsItsOffsetPlane)
{
    Document doc;
    PlaneFeature offset;
    offset.base = originPlane(OriginPlane::XZ);
    offset.baseName = "XZ";
    offset.offset = 15.0;
    const FeatureId plane = doc.add(offset);
    const FeatureId base = addBaseSketch(doc);
    auto& sketch = std::get<SketchFeature>(doc.find(base)->data);
    sketch.planeFeature = plane;
    sketch.planeName = "Plane1";
    addExtrude(doc, base, {5, 5}, 10.0, Operation::NewBody);

    Model model = recompute(doc);
    ASSERT_EQ(model.planes.size(), 1u);
    EXPECT_NEAR(model.planes.at(plane).frame.Location().Y(), -15.0, 1e-9);
    EXPECT_NEAR(totalVolume(model), 8000.0, 1e-3);
    EXPECT_TRUE(geometry::findFace(model.bodies[0].shape, gp_Pnt(20, -25, 10), 1e-6).has_value());

    std::get<PlaneFeature>(doc.find(plane)->data).offset = 30.0;
    model = recompute(doc);
    EXPECT_TRUE(geometry::findFace(model.bodies[0].shape, gp_Pnt(20, -40, 10), 1e-6).has_value());

    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);
    EXPECT_TRUE(geometry::findFace(recompute(fromJson(text, shapes)).bodies[0].shape, gp_Pnt(20, -40, 10), 1e-6));

    doc.remove(plane);
    model = recompute(doc);
    EXPECT_EQ(model.status.at(base).health, FeatureHealth::Failed);
}

TEST(Recompute, OffsetPlaneFromFace)
{
    PlaneFeature offset;
    offset.base = gp_Ax3(gp_Pnt(0, 0, 10), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
    offset.baseName = "Face";
    offset.center = gp_Pnt(20, 10, 10);
    offset.offset = -4.0;
    const ConstructionPlane placed = constructionPlane(offset);
    EXPECT_NEAR(placed.frame.Location().Z(), 6.0, 1e-9);
    EXPECT_TRUE(placed.frame.Direction().IsEqual(gp_Dir(0, 0, 1), 1e-12));
    EXPECT_TRUE(placed.frame.XDirection().IsEqual(gp_Dir(1, 0, 0), 1e-12));
    EXPECT_TRUE(placed.center.IsEqual(gp_Pnt(20, 10, 6), 1e-9));

    Document doc;
    doc.add(PlaneFeature{});
    EXPECT_EQ(recompute(doc).status.at(doc.features().front().id).health, FeatureHealth::Failed);
}

TEST(Serialization, ShellRoundTrips)
{
    Document doc;
    const FeatureId base = addBaseSketch(doc);
    addExtrude(doc, base, {5, 5}, 10.0, Operation::NewBody);
    doc.add(ShellFeature{{gp_Pnt(10, 20, 10), gp_Pnt(10, 0, 5)}, 1.5, false});
    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);
}

TEST(Serialization, ImportedBodySurvivesSaveAndLoad)
{
    const kalve137::geometry::Color red{0.8, 0.1, 0.1};
    Document doc;
    const std::vector<std::string> path{"Rig", "Arm"};
    doc.add(ImportFeature{"block.step", {{"Block", kalve137::geometry::makeBox(10.0, 20.0, 30.0), red, {}, path}}});
    const FeatureId base = addBaseSketch(doc);
    addExtrude(doc, base, {5, 5}, 10.0, Operation::Cut);

    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_EQ(model.bodies.front().name, "Block");
    EXPECT_EQ(model.bodies.front().color, red);
    const double expected = 6000.0 - 10.0 * 20.0 * 10.0;
    EXPECT_NEAR(totalVolume(model), expected, 1e-3);

    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);
    const Model reloaded = recompute(fromJson(text, shapes));
    EXPECT_NEAR(totalVolume(reloaded), expected, 1e-3);
    EXPECT_EQ(reloaded.bodies.front().color, red);
    EXPECT_EQ(reloaded.bodies.front().path, path);
    EXPECT_EQ(reloaded.stepParts().front().path, path);
}

TEST(Serialization, SurfaceBodySurvivesSaveAndLoad)
{
    const kalve137::geometry::Color red{0.8, 0.1, 0.1};
    const kalve137::geometry::Color blue{0.2, 0.4, 0.8};
    const std::vector<std::string> path{"Rig", "Arm"};
    const TopoDS_Shape jack = togetherWith(skinAt({5, 5, -5}, 5.0, 5.0, 20.0), skinAt({100, 0, 0}, 5.0, 5.0, 5.0));
    kalve137::geometry::FaceColors marked;
    marked.set(TopoDS::Face(TopExp_Explorer(jack, TopAbs_FACE).Current()), blue);
    Document doc;
    doc.add(ImportFeature{"jack.step",
                          {{"Jack", jack, red, marked, path},
                           {"Block", kalve137::geometry::makeBox(10.0, 20.0, 30.0), std::nullopt, {}, path}}});
    addExtrude(doc, addBaseSketch(doc), {5, 5}, 10.0, Operation::Cut);

    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);
    const Model model = recompute(fromJson(text, shapes));
    ASSERT_EQ(model.bodies.size(), 2u);
    const Body& read = model.bodies.front();
    EXPECT_EQ(read.name, "Jack");
    EXPECT_EQ(read.path, path);
    EXPECT_EQ(read.color, red);
    EXPECT_EQ(read.faceColors.toIndices(read.shape), marked.toIndices(jack));
    EXPECT_FALSE(kalve137::geometry::holdsSolid(read.shape));
    EXPECT_EQ(kalve137::geometry::looseSurfaces(read.shape).size(), 2u);
    EXPECT_NEAR(kalve137::geometry::area(read.shape), kalve137::geometry::area(jack), 1e-6);
}

TEST(Serialization, ImportMakesOneBodyPerPart)
{
    Document doc;
    doc.add(
        ImportFeature{"pair.step",
                      {{"Box", kalve137::geometry::makeBox(10.0, 10.0, 10.0), std::nullopt},
                       {"Pin", kalve137::geometry::makeCylinder(gp_Pnt(30.0, 0.0, 0.0), 2.0, 10.0), std::nullopt}}});
    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 2u);
    EXPECT_EQ(model.bodies[0].name, "Box");
    EXPECT_EQ(model.bodies[1].name, "Pin");
    EXPECT_FALSE(model.bodies[1].color);
    EXPECT_EQ(model.body({1, 1}), &model.bodies[1]);
}

TEST(Serialization, PatternCopiesOnlyTheChosenImportedPart)
{
    Document doc;
    const FeatureId import = doc.add(
        ImportFeature{"pair.step",
                      {{"Box", kalve137::geometry::makeBox(10.0, 10.0, 10.0), std::nullopt},
                       {"Pin", kalve137::geometry::makeCylinder(gp_Pnt(30.0, 0.0, 0.0), 2.0, 10.0), std::nullopt}}});
    PatternFeature pattern;
    pattern.body = {import, 1};
    pattern.axis = {AxisKind::Y, 0, 0};
    pattern.count = 3;
    pattern.spacing = 10.0;
    doc.add(pattern);

    const double pin = std::numbers::pi * 4.0 * 10.0;
    const double expected = 1000.0 + 3.0 * pin;
    EXPECT_NEAR(totalVolume(recompute(doc)), expected, 1e-3);
    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);
    EXPECT_NEAR(totalVolume(recompute(fromJson(text, shapes))), expected, 1e-3);
}

TEST(Serialization, VersionOneImportLoadsAsOnePart)
{
    using nlohmann::json;
    const json data = {{"source", "block.step"},
                       {"body_name", "Block"},
                       {"brep", kalve137::geometry::toBrep(kalve137::geometry::makeBox(10.0, 20.0, 30.0))}};
    const json feature = {{"id", 1}, {"type", "import"}, {"name", "Import1"}, {"suppressed", false}, {"data", data}};
    const json legacy = {{"format", "kalve137-design"},
                         {"version", 1},
                         {"marker", 1},
                         {"next_id", 2},
                         {"features", json::array({feature})}};

    ShapeStore shapes;
    const Model model = recompute(fromJson(legacy.dump(), shapes));
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_EQ(model.bodies.front().name, "Block");
    EXPECT_FALSE(model.bodies.front().color);
    EXPECT_NEAR(totalVolume(model), 6000.0, 1e-3);
}

TEST(Serialization, RoundTripRebuildsSameModel)
{
    const Document doc = blockWithHole();
    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    const Document loaded = fromJson(text, shapes);
    EXPECT_EQ(toJson(loaded, shapes), text);
    EXPECT_NEAR(totalVolume(recompute(loaded)), kBlockWithHoleVolume, 1e-3);
}

TEST(Serialization, DimensionLabelsRoundTrip)
{
    Document doc = blockWithHole();
    sketch::Sketch& s = std::get<SketchFeature>(doc.find(doc.features().front().id)->data).sketch;
    const sketch::Id line = s.curves().begin()->first;
    const sketch::Id placed = s.addConstraint(sketch::ConstraintKind::Distance, {line}, 1.0);
    s.constraint(placed)->labelOffset = sketch::Vec2{2.5, -7.0};
    const sketch::Id automatic = s.addConstraint(sketch::ConstraintKind::Distance, {line}, 1.0);
    ShapeStore shapes;
    const Document loaded = fromJson(toJson(doc, shapes), shapes);
    const sketch::Sketch& read = std::get<SketchFeature>(loaded.find(loaded.features().front().id)->data).sketch;
    ASSERT_TRUE(read.constraint(placed)->labelOffset);
    EXPECT_DOUBLE_EQ(read.constraint(placed)->labelOffset->x, 2.5);
    EXPECT_DOUBLE_EQ(read.constraint(placed)->labelOffset->y, -7.0);
    EXPECT_FALSE(read.constraint(automatic)->labelOffset);
}

TEST(Serialization, ANewCurveNeverTakesTheIdOfADeletedOne)
{
    Document doc = blockWithHole();
    const FeatureId base = doc.features().front().id;
    sketch::Sketch& s = std::get<SketchFeature>(doc.find(base)->data).sketch;
    ShapeStore shapes;
    const auto savedSketch = [&] {
        return nlohmann::json::parse(toJson(doc, shapes))["features"][0]["data"]["sketch"];
    };
    EXPECT_FALSE(savedSketch().contains("next_id"));

    const sketch::Id deleted = s.addCircle(s.addPoint({20, 10}), 3.0);
    s.remove(deleted);
    EXPECT_EQ(savedSketch()["next_id"], deleted + 1);
    Document loaded = fromJson(toJson(doc, shapes), shapes);
    EXPECT_EQ(toJson(loaded, shapes), toJson(doc, shapes));
    sketch::Sketch& read = std::get<SketchFeature>(loaded.find(base)->data).sketch;
    EXPECT_GT(read.addCircle(sketch::kOriginId, 3.0), deleted);

    nlohmann::json lowered = nlohmann::json::parse(toJson(doc, shapes));
    lowered["features"][0]["data"]["sketch"]["next_id"] = 2;
    const Document raised = fromJson(lowered.dump(), shapes);
    const sketch::Sketch& kept = std::get<SketchFeature>(raised.find(base)->data).sketch;
    EXPECT_EQ(kept.nextId(), kept.curves().rbegin()->first + 1);
}

TEST(Serialization, ProfileCurvesRoundTripAndDamagedOnesAreRefused)
{
    Document doc = blockWithHole();
    ShapeStore shapes;
    const auto profilesOf = [](nlohmann::json& design) -> nlohmann::json& {
        return design["features"][1]["data"]["profiles"];
    };
    nlohmann::json plain = nlohmann::json::parse(toJson(doc, shapes));
    EXPECT_FALSE(profilesOf(plain).contains("curves"));

    keyProfiles(doc, recompute(doc));
    const std::string text = toJson(doc, shapes);
    nlohmann::json good = nlohmann::json::parse(text);
    EXPECT_EQ(profilesOf(good)["curves"].size(), 1U);
    EXPECT_EQ(profilesOf(good)["curves"][0].size(), 4U);
    EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);

    const auto rejects = [&](const char* what, const nlohmann::json& curves) {
        nlohmann::json design = good;
        profilesOf(design)["curves"] = curves;
        try {
            fromJson(design.dump(), shapes);
            ADD_FAILURE() << what << " loaded";
        } catch (const std::runtime_error& error) {
            EXPECT_NE(std::string(error.what()).find("damaged"), std::string::npos) << what << ": " << error.what();
        }
    };
    rejects("fewer keys than picks", nlohmann::json::array());
    rejects("curve 0", {{0}});
    rejects("a word for a curve", {{"six"}});
    rejects("no list", 6);
}

TEST(Serialization, RejectsOtherFiles)
{
    ShapeStore shapes;
    EXPECT_THROW(fromJson("{}", shapes), std::runtime_error);
    EXPECT_THROW(fromJson("not json", shapes), std::runtime_error);
    EXPECT_THROW(fromJson(R"({"format":"kalve137-design","version":99,"features":[]})", shapes), std::runtime_error);
}

TEST(Serialization, RejectsDamagedSketches)
{
    ShapeStore shapes;
    const nlohmann::json good = nlohmann::json::parse(toJson(blockWithHole(), shapes));
    const auto rejects = [&](const char* what, const auto& damage) {
        nlohmann::json design = good;
        damage(design["features"][0]["data"]["sketch"]);
        try {
            fromJson(design.dump(), shapes);
            ADD_FAILURE() << what << " loaded";
        } catch (const std::runtime_error& error) {
            EXPECT_NE(std::string(error.what()).find("damaged"), std::string::npos) << what << ": " << error.what();
        }
    };
    rejects("missing point", [](nlohmann::json& s) { s["curves"][0]["points"][1] = 999; });
    rejects("too few points", [](nlohmann::json& s) { s["curves"][0]["points"].erase(1); });
    rejects("non-finite position", [](nlohmann::json& s) { s["points"][1]["x"] = nullptr; });
    rejects("dead constraint reference", [](nlohmann::json& s) {
        s["constraints"].push_back(
            {{"id", 900}, {"kind", "horizontal"}, {"refs", nlohmann::json::array({999})}, {"value", 0.0}});
    });
    rejects("shared id", [](nlohmann::json& s) {
        s["constraints"].push_back({{"id", s["curves"][0]["id"]},
                                    {"kind", "horizontal"},
                                    {"refs", nlohmann::json::array({s["curves"][1]["id"]})},
                                    {"value", 0.0}});
    });
}

TEST(Serialization, OffsetRoundTripsWithItsSides)
{
    Document doc = blockWithHole();
    sketch::Sketch& s = std::get<SketchFeature>(doc.find(doc.features().front().id)->data).sketch;
    std::vector<sketch::Id> sides;
    for (const auto& [id, curve] : s.curves()) {
        sides.push_back(id);
    }
    const std::optional<sketch::Offset> offset = sketch::addOffset(s, sides, 3.0);
    ASSERT_TRUE(offset);
    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    const nlohmann::json saved = nlohmann::json::parse(text)["features"][0]["data"]["sketch"]["constraints"].back();
    EXPECT_EQ(saved["kind"], "offset");
    EXPECT_EQ(saved["refs"].size(), 8U);
    EXPECT_EQ(saved["sides"].size(), 4U);
    ASSERT_EQ(saved["joints"].size(), 4U);
    EXPECT_EQ(saved["joints"][0]["tangent"], false);
    EXPECT_EQ(saved["value"], 3.0);
    const Document loaded = fromJson(text, shapes);
    EXPECT_EQ(toJson(loaded, shapes), text);
    const sketch::Sketch& read = std::get<SketchFeature>(loaded.find(loaded.features().front().id)->data).sketch;
    const sketch::Constraint* constraint = read.constraint(offset->constraint);
    ASSERT_NE(constraint, nullptr);
    EXPECT_EQ(constraint->refs, s.constraint(offset->constraint)->refs);
    EXPECT_EQ(constraint->sides, s.constraint(offset->constraint)->sides);
    EXPECT_EQ(constraint->joints, s.constraint(offset->constraint)->joints);
    EXPECT_NEAR(totalVolume(recompute(loaded)), kBlockWithHoleVolume, 1e-3);
}

TEST(Serialization, AngleRoundTripsWithAndWithoutSides)
{
    ShapeStore shapes;
    const nlohmann::json good = nlohmann::json::parse(toJson(blockWithHole(), shapes));
    const auto expectKept = [&](const std::vector<int>& sides) {
        nlohmann::json design = good;
        nlohmann::json& s = design["features"][0]["data"]["sketch"];
        nlohmann::json angle = {{"id", 900}, {"kind", "angle"}, {"value", 90.0}};
        angle["refs"] = {s["curves"][0]["id"], s["curves"][1]["id"]};
        if (!sides.empty()) {
            angle["sides"] = sides;
        }
        s["constraints"].push_back(angle);
        const nlohmann::json saved = nlohmann::json::parse(toJson(fromJson(design.dump(), shapes), shapes));
        EXPECT_EQ(saved["features"][0]["data"]["sketch"]["constraints"].back(), angle);
    };
    expectKept({});
    expectKept({-1, 1});
    EXPECT_THROW(expectKept({1}), std::runtime_error);
    EXPECT_THROW(expectKept({1, 1, 1}), std::runtime_error);
    EXPECT_THROW(expectKept({1, 0}), std::runtime_error);
}

TEST(Serialization, RejectsDamagedOffsets)
{
    ShapeStore shapes;
    const nlohmann::json good = nlohmann::json::parse(toJson(blockWithHole(), shapes));
    const auto rejects = [&](const char* what, const auto& damage) {
        nlohmann::json design = good;
        nlohmann::json& s = design["features"][0]["data"]["sketch"];
        nlohmann::json offset = {{"id", 900}, {"kind", "offset"}, {"value", 2.0}};
        damage(s, offset);
        s["constraints"].push_back(offset);
        try {
            fromJson(design.dump(), shapes);
            ADD_FAILURE() << what << " loaded";
        } catch (const std::runtime_error& error) {
            EXPECT_NE(std::string(error.what()).find("damaged"), std::string::npos) << what << ": " << error.what();
        }
    };
    const auto curve = [](const nlohmann::json& s, int i) { return s["curves"][i]["id"]; };
    rejects("unknown curve", [&](nlohmann::json& s, nlohmann::json& o) {
        o["refs"] = {curve(s, 0), 999};
        o["sides"] = {1};
    });
    rejects("unpaired curves", [&](nlohmann::json& s, nlohmann::json& o) {
        o["refs"] = {curve(s, 0), curve(s, 1), curve(s, 2)};
        o["sides"] = {1};
    });
    rejects("missing sides", [&](nlohmann::json& s, nlohmann::json& o) { o["refs"] = {curve(s, 0), curve(s, 2)}; });
    rejects("extra sides", [&](nlohmann::json& s, nlohmann::json& o) {
        o["refs"] = {curve(s, 0), curve(s, 2)};
        o["sides"] = {1, 1};
    });
    rejects("point as curve", [&](nlohmann::json& s, nlohmann::json& o) {
        o["refs"] = {curve(s, 0), s["points"][1]["id"]};
        o["sides"] = {1};
    });
    rejects("line paired with circle", [&](nlohmann::json& s, nlohmann::json& o) {
        s["curves"].push_back({{"id", 800}, {"kind", "circle"}, {"points", {s["points"][1]["id"]}}, {"radius", 3.0}});
        o["refs"] = {curve(s, 0), 800};
        o["sides"] = {1};
    });
    rejects("curve used twice", [&](nlohmann::json& s, nlohmann::json& o) {
        o["refs"] = {curve(s, 0), curve(s, 1), curve(s, 2), curve(s, 1)};
        o["sides"] = {1, 1};
    });
    rejects("no side", [&](nlohmann::json& s, nlohmann::json& o) {
        o["refs"] = {curve(s, 0), curve(s, 2)};
        o["sides"] = {0};
    });
    rejects("no distance", [&](nlohmann::json& s, nlohmann::json& o) {
        o["refs"] = {curve(s, 0), curve(s, 2)};
        o["sides"] = {1};
        o["value"] = 0.0;
    });
    rejects("sides on another kind", [&](nlohmann::json& s, nlohmann::json& o) {
        o["kind"] = "parallel";
        o["refs"] = {curve(s, 0), curve(s, 2)};
        o["sides"] = {1};
    });
    const auto joint = [](const nlohmann::json& point) { return nlohmann::json{{"point", point}, {"tangent", false}}; };
    rejects("missing joint", [&](nlohmann::json& s, nlohmann::json& o) {
        o["refs"] = {curve(s, 0), curve(s, 1), curve(s, 2), curve(s, 3)};
        o["sides"] = {1, 1};
    });
    rejects("joint that no two curves share", [&](nlohmann::json& s, nlohmann::json& o) {
        o["refs"] = {curve(s, 0), curve(s, 2)};
        o["sides"] = {1};
        o["joints"] = {joint(s["curves"][2]["points"][0])};
    });
    rejects("joint without a flag", [&](nlohmann::json& s, nlohmann::json& o) {
        o["refs"] = {curve(s, 0), curve(s, 2)};
        o["sides"] = {1};
        o["joints"] = {{{"point", s["curves"][2]["points"][0]}}};
    });
    rejects("joints on another kind", [&](nlohmann::json& s, nlohmann::json& o) {
        o["kind"] = "parallel";
        o["refs"] = {curve(s, 0), curve(s, 2)};
        o["joints"] = {joint(s["curves"][2]["points"][0])};
    });
}

TEST(Serialization, ProjectionsRoundTripWithTheirLinks)
{
    Document doc = blockWithHole();
    const Model model = recompute(doc);
    const Body& block = model.bodies.front();
    SketchFeature data;
    for (const gp_Pnt& at : {gp_Pnt(20, 0, 0), gp_Pnt(20, 15, 10)}) {
        const TopoDS_Edge edge = *geometry::findEdge(block.shape, at, 1e-6);
        addProjectedEdge(data, *projectEdge(edge, data.plane), edgeRef(block, edge, at));
    }
    for (TopExp_Explorer it(block.shape, TopAbs_VERTEX); it.More(); it.Next()) {
        const TopoDS_Vertex& vertex = TopoDS::Vertex(it.Current());
        if (BRep_Tool::Pnt(vertex).Distance(gp_Pnt(40, 20, 10)) < 1e-6) {
            addProjectedVertex(data, *projectVertex(vertex, data.plane), vertexRef(block, vertex));
            break;
        }
    }
    const std::vector<Projection> links = data.projections;
    ASSERT_EQ(links.size(), 3U);
    const FeatureId id = doc.add(std::move(data));

    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    const nlohmann::json saved = nlohmann::json::parse(text)["features"].back()["data"];
    const nlohmann::json& projections = saved["projections"];
    ASSERT_EQ(projections.size(), 3U);
    EXPECT_EQ(projections[0]["kind"], "edge");
    EXPECT_EQ(projections[0]["curve"], links[0].curve);
    EXPECT_FALSE(projections[0].contains("point"));
    EXPECT_EQ(projections[0]["ref"]["faces"].size(), 2U);
    EXPECT_EQ(projections[0]["ref"]["kind"], "line");
    EXPECT_EQ(projections[2]["kind"], "vertex");
    EXPECT_EQ(projections[2]["point"], links[2].point);
    EXPECT_EQ(projections[2]["ref"]["faces"].size(), 3U);
    const auto projectedIn = [](const nlohmann::json& list) {
        return std::ranges::count_if(list, [](const nlohmann::json& j) { return j.value("projected", false); });
    };
    EXPECT_EQ(projectedIn(saved["sketch"]["curves"]), 2);
    EXPECT_EQ(projectedIn(saved["sketch"]["points"]), 4);

    const Document loaded = fromJson(text, shapes);
    EXPECT_EQ(toJson(loaded, shapes), text);
    const std::vector<Projection>& read = std::get<SketchFeature>(loaded.find(id)->data).projections;
    ASSERT_EQ(read.size(), links.size());
    for (std::size_t i = 0; i < links.size(); ++i) {
        EXPECT_EQ(read[i].kind, links[i].kind);
        EXPECT_EQ(read[i].curve, links[i].curve);
        EXPECT_EQ(read[i].point, links[i].point);
        EXPECT_EQ(read[i].ref.faces, links[i].ref.faces);
        EXPECT_TRUE(read[i].ref.point.IsEqual(links[i].ref.point, 1e-12));
    }
    EXPECT_NEAR(totalVolume(recompute(loaded)), kBlockWithHoleVolume, 1e-3);
}

TEST(Serialization, RejectsDamagedProjections)
{
    Document doc = blockWithHole();
    const Model model = recompute(doc);
    const Body& block = model.bodies.front();
    SketchFeature data;
    const TopoDS_Edge edge = *geometry::findEdge(block.shape, gp_Pnt(20, 0, 0), 1e-6);
    const Projection line = addProjectedEdge(data, *projectEdge(edge, data.plane), edgeRef(block, edge, {20, 0, 0}));
    const Projection vertex = addProjectedVertex(data, {40, 20}, gp_Pnt(40, 20, 10));
    doc.add(std::move(data));
    ShapeStore shapes;
    const nlohmann::json good = nlohmann::json::parse(toJson(doc, shapes));
    ASSERT_NO_THROW(fromJson(good.dump(), shapes));
    const auto rejects = [&](const char* what, const auto& damage) {
        nlohmann::json design = good;
        nlohmann::json& feature = design["features"].back()["data"];
        damage(feature["projections"], feature["sketch"]);
        try {
            fromJson(design.dump(), shapes);
            ADD_FAILURE() << what << " loaded";
        } catch (const std::runtime_error& error) {
            EXPECT_NE(std::string(error.what()).find("damaged"), std::string::npos) << what << ": " << error.what();
        }
    };
    const auto curveEntry = [](nlohmann::json& s, sketch::Id id) -> nlohmann::json& {
        return *std::ranges::find_if(s["curves"], [id](const nlohmann::json& c) { return c["id"] == id; });
    };
    rejects("missing curve", [](nlohmann::json& p, nlohmann::json&) { p[0]["curve"] = 999; });
    rejects("curve not projected",
            [&](nlohmann::json&, nlohmann::json& s) { curveEntry(s, line.curve).erase("projected"); });
    rejects("point as curve", [&](nlohmann::json& p, nlohmann::json&) { p[0]["curve"] = vertex.point; });
    rejects("curve as point", [&](nlohmann::json& p, nlohmann::json&) { p[1]["point"] = line.curve; });
    rejects("vertex linking a curve", [&](nlohmann::json& p, nlohmann::json&) {
        p[1].erase("point");
        p[1]["curve"] = line.curve;
    });
    rejects("curve and point", [&](nlohmann::json& p, nlohmann::json&) { p[0]["point"] = vertex.point; });
    rejects("no target", [](nlohmann::json& p, nlohmann::json&) { p[0].erase("curve"); });
    rejects("same curve twice", [](nlohmann::json& p, nlohmann::json&) { p.push_back(p[0]); });
    rejects("no ref", [](nlohmann::json& p, nlohmann::json&) { p[0].erase("ref"); });
    rejects("ref without a point", [](nlohmann::json& p, nlohmann::json&) { p[0]["ref"]["point"] = nullptr; });
    rejects("bare point ref", [](nlohmann::json& p, nlohmann::json&) { p[0]["ref"] = p[0]["ref"]["point"]; });
    rejects("ref without names", [](nlohmann::json& p, nlohmann::json&) { p[0]["ref"].erase("faces"); });
    rejects("face without a name", [](nlohmann::json& p, nlohmann::json&) { p[0]["ref"]["faces"][1].clear(); });
    rejects("no faces", [](nlohmann::json& p, nlohmann::json&) { p[0]["ref"]["faces"].clear(); });
    rejects("ref without a kind", [](nlohmann::json& p, nlohmann::json&) { p[0]["ref"].erase("kind"); });
    for (const auto& [of, apart] : {std::pair{1, 2.0}, std::pair{2, -1.0}}) {
        rejects("twin out of range", [&](nlohmann::json& p, nlohmann::json&) {
            p[0]["ref"]["twin"] = {{"of", of}, {"from_middle", {0, 0, 1}}, {"apart", apart}};
        });
    }
    rejects("twin merged by a number", [](nlohmann::json& p, nlohmann::json&) {
        p[0]["ref"]["twin"] = {{"of", 2}, {"from_middle", {0, 0, 1}}, {"apart", 1}, {"merged", 1}};
    });
    rejects("twin lost by a number", [](nlohmann::json& p, nlohmann::json&) {
        p[0]["ref"]["twin"] = {{"of", 2}, {"from_middle", {0, 0, 1}}, {"apart", 1}, {"lost", 1}};
    });
    rejects("twin beside a number", [](nlohmann::json& p, nlohmann::json&) {
        p[0]["ref"]["twin"] = {{"of", 2}, {"from_middle", {0, 0, 1}}, {"apart", 1}, {"beside", {1}}};
    });
    rejects("twin without the others",
            [](nlohmann::json& p, nlohmann::json&) { p[0]["ref"]["twin"] = {{"of", 2}, {"from_middle", {0, 0, 1}}}; });

    nlohmann::json unknown = good;
    unknown["features"].back()["data"]["projections"][0]["kind"] = "face";
    EXPECT_THROW(fromJson(unknown.dump(), shapes), std::runtime_error);
}

TEST(Serialization, RejectsDuplicateFeatureIds)
{
    ShapeStore shapes;
    nlohmann::json design = nlohmann::json::parse(toJson(blockWithHole(), shapes));
    design["features"][1]["id"] = design["features"][0]["id"];
    EXPECT_THROW(fromJson(design.dump(), shapes), std::runtime_error);
}

TEST(Serialization, RejectsOversizedPatterns)
{
    Document doc = blockWithHole();
    PatternFeature pattern;
    pattern.body = {doc.features()[1].id, 0};
    pattern.count = kMaxPatternCount;
    doc.add(pattern);
    ShapeStore shapes;
    nlohmann::json design = nlohmann::json::parse(toJson(doc, shapes));
    EXPECT_NO_THROW(fromJson(design.dump(), shapes));
    design["features"].back()["data"]["count"] = 2000000000;
    EXPECT_THROW(fromJson(design.dump(), shapes), std::runtime_error);
}

TEST(Recompute, FailedFeatureLeavesEveryBodyUnchanged)
{
    Document doc;
    const FeatureId tall = addBaseSketch(doc);
    addExtrude(doc, tall, {5, 5}, 10.0, Operation::NewBody);
    SketchFeature thin;
    sketch::Sketch& s = thin.sketch;
    const auto a = s.addPoint({100, 0});
    const auto b = s.addPoint({140, 0});
    const auto c = s.addPoint({140, 20});
    const auto d = s.addPoint({100, 20});
    s.addLine(a, b);
    s.addLine(b, c);
    s.addLine(c, d);
    s.addLine(d, a);
    const FeatureId thinSketch = doc.add(std::move(thin));
    addExtrude(doc, thinSketch, {105, 5}, 2.0, Operation::NewBody);
    const Model before = recompute(doc);
    ASSERT_EQ(before.bodies.size(), 2u);

    const FeatureId fillet = doc.add(FilletFeature{{FilletSet{{gp_Pnt(20, 0, 10), gp_Pnt(120, 0, 2)}, 3.0}}});
    const Model model = recompute(doc);
    ASSERT_EQ(model.status.at(fillet).health, FeatureHealth::Failed);
    ASSERT_EQ(model.bodies.size(), 2u);
    for (std::size_t i = 0; i < 2; ++i) {
        EXPECT_NEAR(geometry::volume(model.bodies[i].shape), geometry::volume(before.bodies[i].shape), 1e-6);
    }
}

TEST(UndoStack, UndoAndRedoRestoreSnapshots)
{
    Document doc;
    UndoStack undo;
    undo.push("Sketch", doc);
    const FeatureId sketch = addBaseSketch(doc);
    undo.push("Extrude", doc);
    addExtrude(doc, sketch, {5, 5}, 10.0, Operation::NewBody);

    undo.undo(doc);
    EXPECT_EQ(doc.features().size(), 1u);
    EXPECT_EQ(undo.redoLabel(), "Extrude");
    undo.redo(doc);
    EXPECT_EQ(doc.features().size(), 2u);
    undo.undo(doc);
    undo.undo(doc);
    EXPECT_TRUE(doc.features().empty());
    EXPECT_FALSE(undo.canUndo());
}

TEST(UndoStack, ForgetsASaveThatFellOffTheEnd)
{
    Document doc;
    UndoStack undo(2);
    undo.push("One", doc);
    undo.markSaved();
    undo.push("Two", doc);
    undo.push("Three", doc);
    undo.undo(doc);
    EXPECT_FALSE(undo.isSaved());
    undo.undo(doc);
    EXPECT_TRUE(undo.isSaved()) << "Save is still the oldest state";
    undo.redo(doc);
    undo.redo(doc);
    undo.push("Four", doc);
    undo.undo(doc);
    undo.undo(doc);
    EXPECT_FALSE(undo.canUndo());
    EXPECT_FALSE(undo.isSaved());
}

TEST(UndoStack, ScopeKeepsUndoAndRedoToItsOwnSteps)
{
    Document doc;
    UndoStack undo(3);
    undo.push("One", doc);
    undo.push("Two", doc);
    undo.undo(doc);
    undo.beginScope();
    EXPECT_FALSE(undo.canUndo());
    EXPECT_FALSE(undo.canRedo()) << "Two was undone before the scope began";
    EXPECT_EQ(undo.undoLabel(), std::nullopt);
    EXPECT_EQ(undo.redoLabel(), std::nullopt);
    undo.endScope();
    EXPECT_EQ(undo.undoLabel(), "One");
    EXPECT_EQ(undo.redoLabel(), "Two");

    undo.beginScope();
    for (const char* step : {"Three", "Four", "Five"}) {
        undo.push(step, doc);
    }
    for (const char* step : {"Five", "Four", "Three"}) {
        EXPECT_EQ(undo.undoLabel(), step);
        undo.undo(doc);
    }
    EXPECT_FALSE(undo.canUndo()) << "One fell off the end";
    undo.redo(doc);
    undo.push("Six", doc);
    undo.undo(doc);
    undo.undo(doc);
    EXPECT_FALSE(undo.canUndo());
    undo.redo(doc);
    undo.redo(doc);
    EXPECT_EQ(undo.undoLabel(), "Six");
    EXPECT_FALSE(undo.canRedo());
}

TEST(Project, CreateSaveAndList)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-project";
    std::filesystem::remove_all(folder);
    const Project project = Project::create(folder, "Bracket");
    EXPECT_EQ(project.name(), "Bracket");
    EXPECT_TRUE(std::filesystem::is_directory(project.exportsFolder()));

    const auto path = project.freeDesignPath("Bracket");
    ShapeStore shapes(shapeFolder(path));
    saveDesign(blockWithHole(), path, shapes);
    EXPECT_EQ(project.freeDesignPath("Bracket").filename(), "Bracket 2.k137");
    ASSERT_EQ(project.designs().size(), 1u);

    const Project reopened = Project::open(folder / kProjectFileName);
    EXPECT_EQ(reopened.designs().front(), path);
    EXPECT_NEAR(totalVolume(recompute(loadDesign(path, shapes))), kBlockWithHoleVolume, 1e-3);
    std::filesystem::remove_all(folder);
}
