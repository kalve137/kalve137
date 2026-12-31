// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/document.h"
#include "core/parameter_table.h"
#include "core/projection.h"
#include "core/recompute.h"
#include "core/references.h"
#include "core/serialization.h"
#include "core/undo_stack.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "same_document.h"
#include "sketch/offset.h"

#include <gtest/gtest.h>

#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_NurbsConvert.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Trsf.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

using namespace kalve137;
using namespace kalve137::core;

namespace {

using Step = std::function<void(Document&)>;

const std::filesystem::path kFixtures = std::filesystem::path(KALVE137_SOURCE_DIR) / "tests" / "core" / "fixtures";
const std::filesystem::path kSamples = std::filesystem::path(KALVE137_SOURCE_DIR) / "assets" / "samples";

SketchFeature rectangle(double x0, double y0, double x1, double y1, OriginPlane plane = OriginPlane::XY)
{
    SketchFeature data;
    data.plane = originPlane(plane);
    data.planeName = std::string(toString(plane));
    sketch::Sketch& s = data.sketch;
    const auto a = s.addPoint({x0, y0});
    const auto b = s.addPoint({x1, y0});
    const auto c = s.addPoint({x1, y1});
    const auto d = s.addPoint({x0, y1});
    s.addLine(a, b);
    s.addLine(b, c);
    s.addLine(c, d);
    s.addLine(d, a);
    return data;
}

FeatureId lastId(const Document& doc)
{
    return doc.features().back().id;
}

FeatureId idAt(const Document& doc, std::size_t index)
{
    return doc.features().at(index).id;
}

void extrudeLast(Document& doc, sketch::Vec2 seed, double distance)
{
    ExtrudeFeature data;
    data.profiles = {lastId(doc), {seed}};
    data.distance = distance;
    data.bodyName = doc.takeBodyName();
    doc.add(std::move(data));
}

std::vector<Step> everyKindSteps()
{
    std::vector<Step> steps;
    steps.emplace_back([](Document& doc) { doc.add(rectangle(0, 0, 40, 20)); });
    steps.emplace_back([](Document& doc) { extrudeLast(doc, {5, 5}, 10.0); });
    steps.emplace_back([](Document& doc) { doc.add(FilletFeature{{FilletSet{{gp_Pnt(20, 0, 10)}, 2.0}}}); });
    steps.emplace_back([](Document& doc) { doc.add(ChamferFeature{{gp_Pnt(20, 20, 10)}, 1.0}); });
    steps.emplace_back([](Document& doc) {
        HoleFeature hole;
        hole.facePoints = {gp_Pnt(30, 10, 10)};
        hole.diameter = 4.0;
        hole.depth = 5.0;
        doc.add(hole);
    });
    steps.emplace_back([](Document& doc) { doc.add(OffsetFaceFeature{{gp_Pnt(0, 10, 5)}, 2.0}); });
    steps.emplace_back([](Document& doc) { doc.add(rectangle(60, 0, 80, 20)); });
    steps.emplace_back([](Document& doc) { extrudeLast(doc, {65, 5}, 10.0); });
    steps.emplace_back([](Document& doc) { doc.add(ShellFeature{{gp_Pnt(70, 10, 10)}, 1.0, true}); });
    steps.emplace_back([](Document& doc) {
        PatternFeature pattern;
        pattern.body = {idAt(doc, 7), 0};
        pattern.axis = {AxisKind::Y, 0, 0};
        pattern.count = 2;
        pattern.spacing = 30.0;
        doc.add(pattern);
    });
    steps.emplace_back([](Document& doc) { doc.add(rectangle(100, 0, 110, 10, OriginPlane::XZ)); });
    steps.emplace_back([](Document& doc) {
        RevolveFeature revolve;
        revolve.profiles = {lastId(doc), {{{105, 5}}}};
        revolve.axis = {AxisKind::Z, 0, 0};
        revolve.angleDegrees = 90.0;
        revolve.bodyName = doc.takeBodyName();
        doc.add(std::move(revolve));
    });
    steps.emplace_back([](Document& doc) {
        MoveFeature move;
        move.bodies = {{lastId(doc), 0}};
        move.translation = gp_Vec(0, 0, 20);
        doc.add(move);
    });
    steps.emplace_back([](Document& doc) {
        AppearanceFeature appearance;
        appearance.bodies = {{idAt(doc, 1), 0}};
        appearance.color = geometry::Color{0.8, 0.6, 0.2};
        doc.add(appearance);
    });
    steps.emplace_back([](Document& doc) {
        PlaneFeature plane;
        plane.baseName = "XY";
        plane.offset = 30.0;
        doc.add(plane);
    });
    steps.emplace_back([](Document& doc) {
        PlaneFeature plane;
        plane.kind = PlaneKind::Angle;
        plane.baseName = "XY";
        plane.hinge = gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0));
        plane.angleDegrees = 30.0;
        doc.add(plane);
    });
    steps.emplace_back([](Document& doc) {
        PlaneFeature plane;
        plane.kind = PlaneKind::Midplane;
        plane.baseName = "XY";
        plane.second = gp_Ax3(gp_Pnt(0, 0, 10), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
        plane.secondName = "Face";
        plane.secondCenter = gp_Pnt(0, 0, 10);
        doc.add(plane);
    });
    steps.emplace_back([](Document& doc) {
        doc.add(AxisFeature{AxisSource::TwoPoints, gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), "Points"});
    });
    steps.emplace_back([](Document& doc) { doc.add(PointFeature{gp_Pnt(1, 2, 3), "Point"}); });
    steps.emplace_back([](Document& doc) {
        SketchFeature data = rectangle(0, 40, 20, 50);
        std::vector<sketch::Id> sides;
        for (const auto& [id, curve] : data.sketch.curves()) {
            sides.push_back(id);
        }
        sketch::addOffset(data.sketch, sides, 2.0);
        const Model model = recompute(doc);
        const Body& block = model.bodies.front();
        for (const gp_Pnt& at : {gp_Pnt(20, 0, 0), gp_Pnt(30, 12, 10), gp_Pnt(40, 0, 5)}) {
            const TopoDS_Edge edge = *geometry::findEdge(block.shape, at, 1e-6);
            addProjectedEdge(data, *projectEdge(edge, data.plane), edgeRef(block, edge, at));
        }
        for (TopExp_Explorer it(block.shape, TopAbs_VERTEX); it.More(); it.Next()) {
            const TopoDS_Vertex& vertex = TopoDS::Vertex(it.Current());
            if (BRep_Tool::Pnt(vertex).Distance(gp_Pnt(40, 20, 0)) < 1e-6) {
                addProjectedVertex(data, *projectVertex(vertex, data.plane), vertexRef(block, vertex));
                break;
            }
        }
        doc.add(std::move(data));
    });
    return steps;
}

Document everyKind()
{
    Document doc;
    for (const Step& step : everyKindSteps()) {
        step(doc);
    }
    return doc;
}

void expectSameVolumes(const Model& actual, const Model& expected)
{
    ASSERT_EQ(actual.bodies.size(), expected.bodies.size());
    for (std::size_t i = 0; i < actual.bodies.size(); ++i) {
        EXPECT_EQ(actual.bodies[i].name, expected.bodies[i].name);
        EXPECT_NEAR(geometry::volume(actual.bodies[i].shape), geometry::volume(expected.bodies[i].shape), 1e-6);
    }
}

void expectSound(const Model& model)
{
    for (const auto& [id, status] : model.status) {
        if (status.health == FeatureHealth::Failed || status.health == FeatureHealth::Warning) {
            EXPECT_FALSE(status.message.empty()) << "feature " << id;
        }
    }
    for (const Body& body : model.bodies) {
        EXPECT_FALSE(body.shape.IsNull()) << body.name;
        if (body.shape.IsNull()) {
            continue;
        }
        EXPECT_TRUE(BRepCheck_Analyzer(body.shape).IsValid()) << body.name;
        const double v = geometry::volume(body.shape);
        EXPECT_TRUE(std::isfinite(v) && v > 0.0) << body.name << " volume " << v;
    }
}

template <typename Data>
void sweep(const char* what, const std::vector<double>& values, const std::function<void(Data&, double)>& set)
{
    const Document base = everyKind();
    for (std::size_t index = 0; index < base.features().size(); ++index) {
        if (!std::holds_alternative<Data>(base.features()[index].data)) {
            continue;
        }
        for (const double value : values) {
            SCOPED_TRACE(std::string(what) + " " + base.features()[index].name + " = " + std::to_string(value));
            Document doc = base;
            Feature* feature = doc.find(idAt(doc, index));
            set(std::get<Data>(feature->data), value);
            const Model model = recompute(doc);
            expectSound(model);
        }
    }
}

} // namespace

TEST(Sweep, EveryKindRecomputesCleanly)
{
    const Document doc = everyKind();
    const Model model = recompute(doc);
    for (const Feature& feature : doc.features()) {
        EXPECT_EQ(model.status.at(feature.id).health, FeatureHealth::Ok)
            << feature.name << ": " << model.status.at(feature.id).message;
    }
    expectSound(model);
    EXPECT_EQ(model.bodies.size(), 3u);
}

TEST(Sweep, EveryKindRoundTripsThroughJson)
{
    const Document doc = everyKind();
    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    const Document loaded = fromJson(text, shapes);
    EXPECT_EQ(toJson(loaded, shapes), text);
    expectSameVolumes(recompute(loaded), recompute(doc));
}

TEST(Sweep, EveryReferenceAndListOfEveryKindIsVisited)
{
    ShapeStore shapes;
    const Document doc = everyKind();
    std::size_t refs = 0;
    std::size_t lists = 0;
    for (const Feature& feature : doc.features()) {
        forEachRef(feature.data, [&](const TopoRef&, RefTo) { ++refs; });
        FeatureData data = feature.data;
        forEachPickList(data, [&](const auto&) { ++lists; });
    }
    std::size_t savedRefs = 0;
    std::size_t savedLists = 0;
    const std::function<void(const nlohmann::json&)> count = [&](const nlohmann::json& j) {
        if (j.is_object()) {
            savedRefs += j.contains("faces") && j.contains("point") ? 1 : 0;
            savedRefs += j.contains("names") && j.contains("point") ? 1 : 0;
            savedLists += j.contains("seeds") ? 1 : 0;
            savedLists += j.contains("face_points") ? 1 : 0;
            savedLists += j.contains("sketch_points") ? 1 : 0;
            savedLists += j.contains("pivot") ? 1 : 0;
        }
        if (j.is_structured()) {
            std::ranges::for_each(j, count);
        }
    };
    count(nlohmann::json::parse(toJson(doc, shapes)));
    EXPECT_GT(refs, 5u);
    EXPECT_EQ(refs, savedRefs);
    EXPECT_EQ(lists, savedLists);
}

TEST(Sweep, EveryKindSurvivesSaveAndLoad)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-sweep";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const auto path = folder / "every-kind.k137";
    const Document doc = everyKind();
    {
        ShapeStore shapes(shapeFolder(path));
        saveDesign(doc, path, shapes);
    }
    ShapeStore shapes(shapeFolder(path));
    expectSameVolumes(recompute(loadDesign(path, shapes)), recompute(doc));
    std::filesystem::remove_all(folder);
}

TEST(Sweep, VisibilityRoundTripsWithoutDefaultsAndUnknownItems)
{
    using nlohmann::json;
    ShapeStore shapes;
    const Document doc = everyKind();
    const std::string plain = toJson(doc, shapes);
    EXPECT_FALSE(json::parse(plain).contains("visibility"));
    const auto item = [](FeatureId id, bool visible) { return json{{"id", id}, {"visible", visible}}; };
    const FeatureId usedSketch = idAt(doc, 0);
    const FeatureId body = idAt(doc, 1);
    const FeatureId plane = idAt(doc, 14);
    const FeatureId axis = idAt(doc, 17);
    const FeatureId point = idAt(doc, 18);
    const FeatureId freeSketch = idAt(doc, 19);

    json changed = json::parse(plain);
    changed["visibility"] = {{"origin", true},
                             {"features", json::array({item(usedSketch, true), item(plane, false), item(axis, false),
                                                       item(point, false), item(freeSketch, false)})},
                             {"hidden_bodies", json::array({json::array({body, 0})})}};
    const std::string text = changed.dump(2) + "\n";
    EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);

    json unknown = changed;
    unknown["visibility"]["features"].push_back(item(999, false));
    unknown["visibility"]["hidden_bodies"].push_back(json::array({999, 0}));
    EXPECT_EQ(toJson(fromJson(unknown.dump(), shapes), shapes), text);

    json defaults = json::parse(plain);
    defaults["visibility"] = {{"origin", false},
                              {"features", json::array({item(usedSketch, false), item(plane, true)})},
                              {"hidden_bodies", json::array()}};
    EXPECT_EQ(toJson(fromJson(defaults.dump(), shapes), shapes), plain);
}

TEST(Sweep, DamagedVisibilityFailsTheLoad)
{
    using nlohmann::json;
    ShapeStore shapes;
    json root = json::parse(toJson(everyKind(), shapes));
    for (const char* damaged : {"true", R"({"origin": "yes"})", R"({"features": [{"id": 1}]})",
                                R"({"features": [{"id": 1, "visible": 0}]})", R"({"hidden_bodies": [2]})"}) {
        root["visibility"] = json::parse(damaged);
        EXPECT_THROW(fromJson(root.dump(), shapes), std::runtime_error) << damaged;
    }
}

TEST(Sweep, RemovingAnyFeatureKeepsTheRestSound)
{
    const Document base = everyKind();
    for (const Feature& feature : base.features()) {
        SCOPED_TRACE("without " + feature.name);
        Document doc = base;
        doc.remove(feature.id);
        Model model;
        ASSERT_NO_THROW(model = recompute(doc));
        expectSound(model);
        ShapeStore shapes;
        const std::string text = toJson(doc, shapes);
        EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);
    }
}

TEST(Sweep, RollingBackToAnyMarkerMatchesAShorterHistory)
{
    const std::vector<Step> steps = everyKindSteps();
    const Document full = everyKind();
    Document prefix;
    for (std::size_t marker = 0; marker <= steps.size(); ++marker) {
        SCOPED_TRACE("marker " + std::to_string(marker));
        Document rolled = full;
        rolled.setMarker(marker);
        const Model model = recompute(rolled);
        expectSound(model);
        expectSameVolumes(model, recompute(prefix));
        if (marker < steps.size()) {
            steps[marker](prefix);
        }
    }
}

TEST(Sweep, UndoToEmptyAndRedoToTheEndRestoresEveryStep)
{
    ShapeStore shapes;
    Document doc;
    UndoStack undo;
    std::vector<std::string> states{toJson(doc, shapes)};
    for (const Step& step : everyKindSteps()) {
        undo.push("Step", doc);
        step(doc);
        states.push_back(toJson(doc, shapes));
    }
    for (std::size_t i = states.size() - 1; i > 0; --i) {
        ASSERT_TRUE(undo.canUndo());
        undo.undo(doc);
        EXPECT_EQ(toJson(doc, shapes), states[i - 1]) << "undo to " << i - 1;
    }
    EXPECT_FALSE(undo.canUndo());
    for (std::size_t i = 1; i < states.size(); ++i) {
        ASSERT_TRUE(undo.canRedo());
        undo.redo(doc);
        EXPECT_EQ(toJson(doc, shapes), states[i]) << "redo to " << i;
    }
    EXPECT_FALSE(undo.canRedo());
    expectSameVolumes(recompute(doc), recompute(everyKind()));
}

TEST(Sweep, ExtrudeDistances)
{
    sweep<ExtrudeFeature>("distance", {-50.0, -1.0, 0.0, 1e-4, 0.01, 1.0, 500.0, 1e6},
                          [](ExtrudeFeature& data, double value) { data.distance = value; });
}

TEST(Sweep, FilletRadii)
{
    sweep<FilletFeature>("radius", {-1.0, 0.0, 0.01, 1.0, 4.99, 5.0, 9.99, 10.0, 20.0, 100.0},
                         [](FilletFeature& data, double value) { data.sets.front().radius = value; });
}

TEST(Sweep, ChamferDistances)
{
    sweep<ChamferFeature>("distance", {-1.0, 0.0, 0.01, 1.0, 4.99, 5.0, 9.99, 10.0, 20.0, 100.0},
                          [](ChamferFeature& data, double value) { data.distance = value; });
}

TEST(Sweep, ShellThicknesses)
{
    sweep<ShellFeature>("thickness", {-1.0, 0.0, 0.01, 1.0, 4.9, 5.0, 9.9, 10.0, 50.0},
                        [](ShellFeature& data, double value) { data.thickness = value; });
}

TEST(Sweep, HoleSizes)
{
    sweep<HoleFeature>("diameter", {-1.0, 0.0, 0.01, 1.0, 15.9, 16.0, 40.0, 1000.0},
                       [](HoleFeature& data, double value) { data.diameter = value; });
    sweep<HoleFeature>("depth", {-1.0, 0.0, 0.01, 10.0, 10.01, 100.0},
                       [](HoleFeature& data, double value) { data.depth = value; });
}

TEST(Sweep, OffsetFaceDistances)
{
    sweep<OffsetFaceFeature>("distance", {-100.0, -40.0, -39.99, -5.0, 0.0, 5.0, 1000.0},
                             [](OffsetFaceFeature& data, double value) { data.distance = value; });
}

TEST(Sweep, PatternSpacings)
{
    sweep<PatternFeature>("spacing", {-30.0, -1.0, 0.0, 1.0, 19.99, 20.0, 1000.0},
                          [](PatternFeature& data, double value) { data.spacing = value; });
    sweep<PatternFeature>("count", {kMinPatternCount, 10.0, kMaxPatternCount},
                          [](PatternFeature& data, double value) { data.count = static_cast<int>(value); });
}

TEST(Sweep, RevolveAngles)
{
    sweep<RevolveFeature>("angle", {-360.0, -90.0, 0.0, 0.01, 180.0, 359.99, 360.0, 720.0},
                          [](RevolveFeature& data, double value) { data.angleDegrees = value; });
}

TEST(Sweep, PlaneOffsetsAndAngles)
{
    sweep<PlaneFeature>("offset", {-1e6, -30.0, 0.0, 30.0, 1e6},
                        [](PlaneFeature& data, double value) { data.offset = value; });
    sweep<PlaneFeature>("angle", {-360.0, -90.0, 0.0, 90.0, 180.0, 360.0},
                        [](PlaneFeature& data, double value) { data.angleDegrees = value; });
}

namespace {

struct FaceSketchDesign {
    Document doc;
    FeatureId base = 0;
    FeatureId sketch = 0;
};

FaceSketchDesign sketchOnTopFace()
{
    FaceSketchDesign design;
    Document& doc = design.doc;
    doc.add(rectangle(0, 0, 40, 20));
    extrudeLast(doc, {5, 5}, 10.0);
    design.base = lastId(doc);
    const Model model = recompute(doc);
    const Body& body = model.bodies.front();
    const gp_Pnt onTop(20, 10, 10);
    const auto top = geometry::findFace(body.shape, onTop, 1e-6);
    EXPECT_TRUE(top.has_value());

    SketchFeature data = rectangle(5, 5, 15, 15);
    data.plane = *geometry::planarFrame(*top);
    data.planeName = "Face";
    data.face = faceRef(body, *top, onTop);
    design.sketch = doc.add(std::move(data));
    extrudeLast(doc, {10, 10}, 5.0);
    return design;
}

double topOf(const Model& model, std::size_t body)
{
    Bnd_Box box;
    BRepBndLib::Add(model.bodies.at(body).shape, box);
    return box.CornerMax().Z();
}

} // namespace

TEST(SketchOnFace, FollowsTheFaceWhenTheBaseGrows)
{
    FaceSketchDesign design = sketchOnTopFace();
    Model model = recompute(design.doc);
    ASSERT_EQ(model.bodies.size(), 2u);
    EXPECT_NEAR(topOf(model, 1), 15.0, 1e-6);

    std::get<ExtrudeFeature>(design.doc.find(design.base)->data).distance = 25.0;
    model = recompute(design.doc);
    EXPECT_EQ(model.status.at(design.sketch).health, FeatureHealth::Ok) << model.status.at(design.sketch).message;
    EXPECT_NEAR(model.sketches.at(design.sketch).plane.Location().Z(), 25.0, 1e-6);
    EXPECT_NEAR(topOf(model, 1), 30.0, 1e-6);
    EXPECT_NEAR(geometry::volume(model.bodies[1].shape), 10.0 * 10.0 * 5.0, 1e-6);
}

TEST(SketchOnFace, SitsOnAFlatFreeformFace)
{
    Document doc;
    doc.add(ImportFeature{
        "freeform.step",
        {{"Freeform", BRepBuilderAPI_NurbsConvert(geometry::makeBox(40.0, 20.0, 10.0)).Shape(), std::nullopt}}});
    const Model imported = recompute(doc);
    const Body& body = imported.bodies.front();
    const gp_Pnt onTop(20, 10, 10);
    const auto top = geometry::findFace(body.shape, onTop, 1e-6);
    ASSERT_TRUE(top.has_value());
    ASSERT_NE(BRepAdaptor_Surface(*top).GetType(), GeomAbs_Plane);
    const std::optional<gp_Ax3> frame = geometry::planarFrame(*top);
    ASSERT_TRUE(frame.has_value());

    SketchFeature data = rectangle(5, 5, 15, 15);
    data.plane = *frame;
    data.planeName = "Face";
    data.face = faceRef(body, *top, onTop);
    const FeatureId sketch = doc.add(std::move(data));
    extrudeLast(doc, {10, 10}, 5.0);
    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(sketch).health, FeatureHealth::Ok) << model.status.at(sketch).message;
    EXPECT_NEAR(model.sketches.at(sketch).plane.Location().Z(), 10.0, 1e-6);
    EXPECT_NEAR(model.sketches.at(sketch).plane.Direction().Z(), 1.0, 1e-9);
    ASSERT_EQ(model.bodies.size(), 2u);
    EXPECT_NEAR(topOf(model, 1), 15.0, 1e-6);
}

TEST(SketchOnFace, KeepsItsLastPlaceWhenTheFaceIsGone)
{
    FaceSketchDesign design = sketchOnTopFace();
    design.doc.find(design.base)->suppressed = true;
    const Model model = recompute(design.doc);
    EXPECT_EQ(model.status.at(design.sketch).health, FeatureHealth::Warning);
    EXPECT_NEAR(model.sketches.at(design.sketch).plane.Location().Z(), 10.0, 1e-6);
    ASSERT_EQ(model.bodies.size(), 1u);
    EXPECT_NEAR(topOf(model, 0), 15.0, 1e-6);
}

TEST(SketchOnFace, RoundTripsTheFaceReference)
{
    const FaceSketchDesign design = sketchOnTopFace();
    ShapeStore shapes;
    const std::string text = toJson(design.doc, shapes);
    EXPECT_EQ(nlohmann::json::parse(text)["version"], kDesignFormatVersion);
    const Document loaded = fromJson(text, shapes);
    EXPECT_EQ(toJson(loaded, shapes), text);
    const auto& sketch = std::get<SketchFeature>(loaded.find(design.sketch)->data);
    ASSERT_TRUE(sketch.face.has_value());
    EXPECT_FALSE(sketch.face->isOlder());
}

TEST(FilletSets, EachSetUsesItsOwnRadius)
{
    Document doc;
    doc.add(rectangle(0, 0, 40, 20));
    extrudeLast(doc, {5, 5}, 10.0);
    FilletFeature fillet;
    fillet.sets = {FilletSet{{gp_Pnt(20, 0, 10)}, 2.0}, FilletSet{{gp_Pnt(20, 20, 0)}, 3.0}};
    const FeatureId id = doc.add(fillet);
    const Model model = recompute(doc);
    ASSERT_EQ(model.status.at(id).health, FeatureHealth::Ok) << model.status.at(id).message;
    const double corner = 1.0 - std::numbers::pi / 4.0;
    EXPECT_NEAR(geometry::volume(model.bodies.front().shape), 8000.0 - corner * 40.0 * (4.0 + 9.0), 1e-3);

    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    EXPECT_EQ(nlohmann::json::parse(text)["features"].back()["data"]["sets"].size(), 2u);
    EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);
}

TEST(FilletSets, AnEdgeInTwoSetsIsFilletedOnce)
{
    Document doc;
    doc.add(rectangle(0, 0, 40, 20));
    extrudeLast(doc, {5, 5}, 10.0);
    FilletFeature fillet;
    fillet.sets = {FilletSet{{gp_Pnt(20, 0, 10)}, 2.0}, FilletSet{{gp_Pnt(20, 0, 10)}, 3.0}};
    const FeatureId id = doc.add(fillet);
    const Model model = recompute(doc);
    ASSERT_EQ(model.status.at(id).health, FeatureHealth::Ok) << model.status.at(id).message;
    EXPECT_NEAR(geometry::volume(model.bodies.front().shape), 8000.0 - (4.0 - std::numbers::pi) * 40.0, 1e-3);
}

TEST(FilletSets, RejectsAFileWithNoSets)
{
    ShapeStore shapes;
    nlohmann::json design = nlohmann::json::parse(toJson(everyKind(), shapes));
    for (nlohmann::json& feature : design["features"]) {
        if (feature["type"] == "fillet") {
            feature["data"]["sets"] = nlohmann::json::array();
        }
    }
    EXPECT_THROW(fromJson(design.dump(), shapes), std::runtime_error);
}

namespace {

FeatureId extrudeWith(Document& doc, sketch::Vec2 seed, const std::function<void(ExtrudeFeature&)>& set)
{
    ExtrudeFeature data;
    data.profiles = {lastId(doc), {seed}};
    data.bodyName = doc.takeBodyName();
    set(data);
    return doc.add(std::move(data));
}

double frustum(double side, double height, double taperDegrees)
{
    const double top = side - 2.0 * height * std::tan(taperDegrees * std::numbers::pi / 180.0);
    return height / 3.0 * (side * side + top * top + side * top);
}

Document block()
{
    Document doc;
    doc.add(rectangle(0, 0, 40, 20));
    extrudeLast(doc, {5, 5}, 10.0);
    return doc;
}

} // namespace

TEST(ExtrudeEnds, AllCutsThroughWhateverTheBodyBecomes)
{
    Document doc = block();
    const FeatureId base = lastId(doc);
    doc.add(rectangle(10, 5, 20, 15));
    const FeatureId cut = extrudeWith(doc, {15, 10}, [](ExtrudeFeature& data) {
        data.distance = 1.0;
        data.end = ExtrudeEnd::All;
        data.operation = Operation::Cut;
    });
    Model model = recompute(doc);
    ASSERT_EQ(model.status.at(cut).health, FeatureHealth::Ok) << model.status.at(cut).message;
    EXPECT_NEAR(geometry::volume(model.bodies.front().shape), 8000.0 - 1000.0, 1e-3);

    std::get<ExtrudeFeature>(doc.find(base)->data).distance = 25.0;
    model = recompute(doc);
    ASSERT_EQ(model.status.at(cut).health, FeatureHealth::Ok) << model.status.at(cut).message;
    EXPECT_NEAR(geometry::volume(model.bodies.front().shape), 40.0 * 20.0 * 25.0 - 100.0 * 25.0, 1e-3);
}

TEST(ExtrudeEnds, AllBothWaysCutsBodiesOnEitherSide)
{
    Document doc = block();
    PlaneFeature mid;
    mid.baseName = "XY";
    mid.offset = 5.0;
    const FeatureId plane = doc.add(mid);
    SketchFeature sketch = rectangle(10, 5, 20, 15);
    sketch.planeFeature = plane;
    doc.add(std::move(sketch));
    const FeatureId cut = extrudeWith(doc, {15, 10}, [](ExtrudeFeature& data) {
        data.end = ExtrudeEnd::All;
        data.extent = ExtrudeExtent::Symmetric;
        data.operation = Operation::Cut;
    });
    const Model model = recompute(doc);
    ASSERT_EQ(model.status.at(cut).health, FeatureHealth::Ok) << model.status.at(cut).message;
    EXPECT_NEAR(geometry::volume(model.bodies.front().shape), 8000.0 - 1000.0, 1e-3);
}

TEST(ExtrudeEnds, ToObjectStopsAtAPlaneOrAFlatFace)
{
    Document doc = block();
    PlaneFeature high;
    high.baseName = "XY";
    high.offset = 30.0;
    const FeatureId plane = doc.add(high);
    doc.add(rectangle(50, 0, 60, 10));
    const FeatureId toPlane = extrudeWith(doc, {55, 5}, [&](ExtrudeFeature& data) {
        data.end = ExtrudeEnd::ToObject;
        data.toPlane = plane;
    });
    Model model = recompute(doc);
    ASSERT_EQ(model.status.at(toPlane).health, FeatureHealth::Ok) << model.status.at(toPlane).message;
    EXPECT_NEAR(geometry::volume(model.bodies.at(1).shape), 100.0 * 30.0, 1e-3);

    const Body& base = model.bodies.front();
    const gp_Pnt onTop(20, 10, 10);
    const auto top = geometry::findFace(base.shape, onTop, 1e-6);
    ASSERT_TRUE(top.has_value());
    const TopoRef topRef = faceRef(base, *top, onTop);
    doc.add(rectangle(70, 0, 80, 10));
    const FeatureId toFace = extrudeWith(doc, {75, 5}, [&](ExtrudeFeature& data) {
        data.end = ExtrudeEnd::ToObject;
        data.toFace = topRef;
    });
    model = recompute(doc);
    ASSERT_EQ(model.status.at(toFace).health, FeatureHealth::Ok) << model.status.at(toFace).message;
    EXPECT_NEAR(geometry::volume(model.bodies.at(2).shape), 100.0 * 10.0, 1e-3);

    gp_Trsf beside;
    beside.SetTranslation(gp_Vec(90.0, 0.0, 0.0));
    const TopoDS_Shape freeform =
        BRepBuilderAPI_NurbsConvert(geometry::makeBox(10.0, 10.0, 20.0)).Shape().Moved(TopLoc_Location(beside));
    doc.add(ImportFeature{"freeform.step", {{"Freeform", freeform, std::nullopt}}});
    model = recompute(doc);
    const gp_Pnt onFreeform(95, 5, 20);
    const auto freeformTop = geometry::findFace(model.bodies.at(3).shape, onFreeform, 1e-6);
    ASSERT_TRUE(freeformTop.has_value());
    ASSERT_NE(BRepAdaptor_Surface(*freeformTop).GetType(), GeomAbs_Plane);
    const TopoRef freeformRef = faceRef(model.bodies.at(3), *freeformTop, onFreeform);
    doc.add(rectangle(110, 0, 120, 10));
    const FeatureId toFreeform = extrudeWith(doc, {115, 5}, [&](ExtrudeFeature& data) {
        data.end = ExtrudeEnd::ToObject;
        data.toFace = freeformRef;
    });
    model = recompute(doc);
    ASSERT_EQ(model.status.at(toFreeform).health, FeatureHealth::Ok) << model.status.at(toFreeform).message;
    EXPECT_NEAR(geometry::volume(model.bodies.at(4).shape), 100.0 * 20.0, 1e-3);

    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    const Document loaded = fromJson(text, shapes);
    EXPECT_EQ(toJson(loaded, shapes), text);
    const auto& data = std::get<ExtrudeFeature>(loaded.find(toFace)->data);
    EXPECT_EQ(data.end, ExtrudeEnd::ToObject);
    ASSERT_TRUE(data.toFace.has_value());
    EXPECT_FALSE(data.toFace->isOlder());
}

TEST(ExtrudeEnds, ToObjectRejectsATiltedPlane)
{
    Document doc;
    PlaneFeature tilted;
    tilted.kind = PlaneKind::Angle;
    tilted.baseName = "XY";
    tilted.hinge = gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0));
    tilted.angleDegrees = 30.0;
    const FeatureId plane = doc.add(tilted);
    doc.add(rectangle(0, 0, 10, 10));
    const FeatureId id = extrudeWith(doc, {5, 5}, [&](ExtrudeFeature& data) {
        data.end = ExtrudeEnd::ToObject;
        data.toPlane = plane;
    });
    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(id).health, FeatureHealth::Failed);
}

TEST(ExtrudeEnds, TaperNarrowsOrWidensTheExtrude)
{
    for (const double taper : {5.0, -5.0, 20.0}) {
        for (const double distance : {10.0, -10.0}) {
            Document doc;
            doc.add(rectangle(0, 0, 10, 10));
            const FeatureId id = extrudeWith(doc, {5, 5}, [&](ExtrudeFeature& data) {
                data.distance = distance;
                data.taperDegrees = taper;
            });
            const Model model = recompute(doc);
            ASSERT_EQ(model.status.at(id).health, FeatureHealth::Ok)
                << taper << " " << distance << ": " << model.status.at(id).message;
            EXPECT_NEAR(geometry::volume(model.bodies.front().shape), frustum(10.0, 10.0, taper), 1e-3)
                << taper << " " << distance;
            Bnd_Box box;
            BRepBndLib::Add(model.bodies.front().shape, box);
            EXPECT_NEAR(distance > 0.0 ? box.CornerMax().Z() : box.CornerMin().Z(), distance, 1e-3);
        }
    }
}

TEST(ExtrudeEnds, SymmetricTaperNarrowsBothWays)
{
    Document doc;
    doc.add(rectangle(0, 0, 10, 10));
    const FeatureId id = extrudeWith(doc, {5, 5}, [](ExtrudeFeature& data) {
        data.extent = ExtrudeExtent::Symmetric;
        data.taperDegrees = 10.0;
    });
    const Model model = recompute(doc);
    ASSERT_EQ(model.status.at(id).health, FeatureHealth::Ok) << model.status.at(id).message;
    EXPECT_NEAR(geometry::volume(model.bodies.front().shape), 2.0 * frustum(10.0, 5.0, 10.0), 1e-3);
}

TEST(ExtrudeEnds, TaperedCircleBecomesACone)
{
    Document doc;
    SketchFeature circle;
    circle.plane = originPlane(OriginPlane::XY);
    circle.planeName = "XY";
    circle.sketch.addCircle(circle.sketch.addPoint({0, 0}), 5.0);
    doc.add(std::move(circle));
    const FeatureId id = extrudeWith(doc, {0, 0}, [](ExtrudeFeature& data) { data.taperDegrees = 10.0; });
    const Model model = recompute(doc);
    ASSERT_EQ(model.status.at(id).health, FeatureHealth::Ok) << model.status.at(id).message;
    const double top = 5.0 - 10.0 * std::tan(10.0 * std::numbers::pi / 180.0);
    EXPECT_NEAR(geometry::volume(model.bodies.front().shape),
                std::numbers::pi * 10.0 / 3.0 * (25.0 + top * top + 5.0 * top), 1e-3);
}

TEST(ExtrudeEnds, TooSteepATaperIsAnError)
{
    Document doc;
    doc.add(rectangle(0, 0, 10, 10));
    const FeatureId id = extrudeWith(doc, {5, 5}, [](ExtrudeFeature& data) {
        data.distance = 50.0;
        data.taperDegrees = 30.0;
    });
    const Model model = recompute(doc);
    EXPECT_EQ(model.status.at(id).health, FeatureHealth::Failed);
}

TEST(ExtrudeEnds, TaperAndEndRoundTrip)
{
    Document doc;
    doc.add(rectangle(0, 0, 10, 10));
    extrudeWith(doc, {5, 5}, [](ExtrudeFeature& data) {
        data.taperDegrees = 3.5;
        data.end = ExtrudeEnd::All;
    });
    ShapeStore shapes;
    const std::string text = toJson(doc, shapes);
    const nlohmann::json saved = nlohmann::json::parse(text)["features"].back()["data"];
    EXPECT_EQ(saved["end"], "all");
    EXPECT_EQ(saved["taper"], 3.5);
    EXPECT_EQ(toJson(fromJson(text, shapes), shapes), text);
}

TEST(Sweep, VersionSixFixtureStillLoads)
{
    const auto fixture = kFixtures / "every-kind-v6.k137";
    ASSERT_TRUE(std::filesystem::exists(fixture)) << fixture;
    ShapeStore shapes;
    const std::string text = readFile(fixture);
    ASSERT_EQ(nlohmann::json::parse(text)["version"], 6);
    const Document loaded = fromJson(text, shapes);
    const Model model = recompute(loaded);
    for (const Feature& feature : loaded.features()) {
        EXPECT_EQ(model.status.at(feature.id).health, FeatureHealth::Ok) << feature.name;
    }
    expectSameVolumes(model, recompute(everyKind()));
}

TEST(Sweep, VersionSevenFixtureFromTheFirstReleaseStillLoads)
{
    const auto fixture = kFixtures / "dodecahedron-v7.k137";
    ASSERT_TRUE(std::filesystem::exists(fixture)) << fixture;
    ShapeStore shapes;
    const std::string text = readFile(fixture);
    ASSERT_EQ(nlohmann::json::parse(text)["version"], 7);
    const Document loaded = fromJson(text, shapes);
    const Model model = recompute(loaded);
    for (const Feature& feature : loaded.features()) {
        EXPECT_EQ(model.status.at(feature.id).health, FeatureHealth::Ok) << feature.name;
    }
    ASSERT_EQ(model.bodies.size(), 1U);
    const std::string shipped = readFile(kSamples / "dodecahedron.k137");
    expectSameVolumes(model, recompute(fromJson(shipped, shapes)));
    test::expectSameDocument(nlohmann::json::parse(shipped), nlohmann::json::parse(toJson(loaded, shapes)), "");
}

TEST(Sweep, VersionEightFixtureWritesBackUnchanged)
{
    ShapeStore shapes;
    const std::string text = readFile(kFixtures / "every-kind-v8.k137");
    const nlohmann::json saved = nlohmann::json::parse(toJson(fromJson(text, shapes), shapes));
    test::expectSameDocument(nlohmann::json::parse(text), saved, "");
    const nlohmann::json& features = saved.at("features");
    const auto plane = std::find_if(features.begin(), features.end(),
                                    [](const nlohmann::json& feature) { return feature.at("name") == "Plane2"; });
    ASSERT_NE(plane, features.end());
    EXPECT_EQ((*plane)["data"]["angle"], 30.0);
}

TEST(Sweep, VersionEightFixtureLoadsItsOffset)
{
    const auto fixture = kFixtures / "every-kind-v8.k137";
    ASSERT_TRUE(std::filesystem::exists(fixture)) << fixture;
    ShapeStore shapes;
    const std::string text = readFile(fixture);
    ASSERT_EQ(nlohmann::json::parse(text)["version"], 8);
    const Document loaded = fromJson(text, shapes);
    const Model model = recompute(loaded);
    for (const Feature& feature : loaded.features()) {
        EXPECT_EQ(model.status.at(feature.id).health, FeatureHealth::Ok) << feature.name;
    }
    expectSameVolumes(model, recompute(everyKind()));
    const sketch::Sketch& s = std::get<SketchFeature>(loaded.features().back().data).sketch;
    const auto offset = std::ranges::find(s.constraints(), sketch::ConstraintKind::Offset,
                                          [](const auto& entry) { return entry.second.kind; });
    ASSERT_NE(offset, s.constraints().end());
    EXPECT_EQ(sketch::offsetPairs(offset->second).size(), 4U);
    EXPECT_DOUBLE_EQ(offset->second.value, 2.0);
    ASSERT_EQ(offset->second.joints.size(), 4U);
    EXPECT_TRUE(std::ranges::none_of(offset->second.joints, &sketch::OffsetJoint::tangent));
}

TEST(Sweep, VersionEightFixtureLoadsItsParameters)
{
    ShapeStore shapes;
    const std::string text = readFile(kFixtures / "every-kind-v8.k137");
    Document loaded = fromJson(text, shapes);
    ASSERT_EQ(loaded.parameters().size(), 4U);
    EXPECT_EQ(loaded.parameters()[1].name, "rim");
    EXPECT_EQ(loaded.parameters()[1].expression, "height / 5");
    const auto named = [&](const char* name) -> const Feature& { return *loaded.featureNamed(name); };
    EXPECT_EQ(named("Extrude1").expressions.at("distance"), "height");
    EXPECT_EQ(named("Fillet1").expressions.at("sets.0.radius"), "rim");
    EXPECT_EQ(named("Pattern1").expressions.at("count"), "copies");
    EXPECT_EQ(named("Plane2").expressions.at("angle"), "tilt");
    const sketch::Sketch& s = std::get<SketchFeature>(named("Sketch1").data).sketch;
    EXPECT_EQ(s.constraint(10)->expression, "4 * height");
    EXPECT_EQ(s.constraint(11)->expression, "2 * height");
    const std::string saved = toJson(loaded, shapes);
    EXPECT_EQ(nlohmann::json::parse(saved)["parameters"], nlohmann::json::parse(text)["parameters"]);
    EXPECT_EQ(toJson(fromJson(saved, shapes), shapes), saved);

    ASSERT_FALSE(setParameterExpression(loaded, "height", "12 mm"));
    EXPECT_DOUBLE_EQ(std::get<ExtrudeFeature>(named("Extrude1").data).distance, 12.0);
    EXPECT_DOUBLE_EQ(std::get<PatternFeature>(named("Pattern1").data).spacing, 36.0);
    EXPECT_DOUBLE_EQ(std::get<SketchFeature>(named("Sketch1").data).sketch.constraint(10)->value, 48.0);
    const Model model = recompute(loaded);
    EXPECT_EQ(model.status.at(named("Sketch1").id).health, FeatureHealth::Ok);
    EXPECT_EQ(model.status.at(named("Extrude1").id).health, FeatureHealth::Ok);
}

TEST(Sweep, VersionEightFixtureLoadsItsProjections)
{
    ShapeStore shapes;
    const Document loaded = fromJson(readFile(kFixtures / "every-kind-v8.k137"), shapes);
    const SketchFeature& data = std::get<SketchFeature>(loaded.features().back().data);
    const sketch::Sketch& s = data.sketch;
    ASSERT_EQ(data.projections.size(), 4U);
    const auto at = [&](sketch::Id point) { return s.point(point)->pos; };
    const auto near = [](sketch::Vec2 a, sketch::Vec2 b) { return sketch::distance(a, b) < 1e-6; };

    const Projection& bottom = data.projections[0];
    EXPECT_EQ(bottom.kind, ProjectionKind::Edge);
    ASSERT_NE(s.curve(bottom.curve), nullptr);
    EXPECT_EQ(s.curve(bottom.curve)->kind, sketch::CurveKind::Line);
    const std::vector<sketch::Id>& ends = s.curve(bottom.curve)->points;
    EXPECT_TRUE((near(at(ends[0]), {-2, 0}) && near(at(ends[1]), {40, 0})) ||
                (near(at(ends[0]), {40, 0}) && near(at(ends[1]), {-2, 0})));

    const Projection& rim = data.projections[1];
    ASSERT_NE(s.curve(rim.curve), nullptr);
    EXPECT_EQ(s.curve(rim.curve)->kind, sketch::CurveKind::Circle);
    EXPECT_NEAR(s.curve(rim.curve)->radius, 2.0, 1e-6);
    EXPECT_TRUE(near(at(s.curve(rim.curve)->points[0]), {30, 10}));

    const Projection& upright = data.projections[2];
    EXPECT_EQ(upright.kind, ProjectionKind::Edge);
    EXPECT_EQ(upright.curve, 0);
    EXPECT_TRUE(near(at(upright.point), {40, 0}));

    const Projection& corner = data.projections[3];
    EXPECT_EQ(corner.kind, ProjectionKind::Vertex);
    EXPECT_TRUE(near(at(corner.point), {40, 20}));
    EXPECT_EQ(corner.ref.names.size(), 3U);
    for (const Projection& link : {bottom, rim, upright}) {
        EXPECT_EQ(link.ref.names.size(), 2U);
    }
}
