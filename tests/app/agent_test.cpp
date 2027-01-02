// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../core/name_designs.h"
#include "app/agent/refs.h"
#include "app/agent/talk.h"
#include "app/session/design_session.h"
#include "core/parameter_table.h"
#include "core/serialization.h"
#include "core/shape_store.h"
#include "geometry/shapes.h"

#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Shell.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numbers>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace kalve137::app::agent {
namespace {

using core::BodyKey;
using core::Document;
using core::FeatureId;
using core::test::addExtrude;
using core::test::addRectangle;

constexpr double kTolerance = 1e-6;

struct Example {
    std::string kind;
    Json json;
};

std::string contractText()
{
    std::ifstream file(std::filesystem::path(KALVE137_SOURCE_DIR) / "mcp" / "PROTOCOL.md");
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

std::vector<Example> examples()
{
    const std::string opening = "```json example ";
    std::istringstream text(contractText());
    std::vector<Example> found;
    for (std::string line; std::getline(text, line);) {
        if (!line.starts_with(opening)) {
            continue;
        }
        const std::string kind = line.substr(opening.size());
        std::string block;
        while (std::getline(text, line) && line != "```") {
            block += line + "\n";
        }
        found.push_back({kind, Json::parse(block)});
    }
    return found;
}

Json exampleOf(const std::string& kind, int id)
{
    for (const Example& example : examples()) {
        if (example.kind == kind && example.json.at("id") == id) {
            return example.json;
        }
    }
    ADD_FAILURE() << "No " << kind << " example " << id;
    return {};
}

void collectFields(const Json& value, const std::string& parent, std::set<std::string>& fields)
{
    if (value.is_array()) {
        for (const Json& item : value) {
            collectFields(item, parent, fields);
        }
    } else if (value.is_object()) {
        for (const auto& [name, field] : value.items()) {
            fields.insert(parent + name);
            collectFields(field, parent + name + ".", fields);
        }
    }
}

std::set<std::string> fieldsOf(const Json& value)
{
    std::set<std::string> fields;
    collectFields(value, "", fields);
    return fields;
}

TopoDS_Shape boxWithoutLid()
{
    BRep_Builder builder;
    TopoDS_Shell shell;
    builder.MakeShell(shell);
    TopExp_Explorer face(geometry::makeBox(4.0, 4.0, 4.0), TopAbs_FACE);
    for (face.Next(); face.More(); face.Next()) {
        builder.Add(shell, face.Current());
    }
    return BRepBuilderAPI_MakeSolid(shell).Solid();
}

void addPoint(Document& document)
{
    document.add(core::PointFeature{gp_Pnt(0.0, 0.0, 50.0), "Vertex"});
}

Document contractDesign()
{
    Document document;
    document.setParameters({{"wall", "2 mm"}, {"thickness", "wall + 1 mm"}});
    addPoint(document);
    addPoint(document);
    core::SketchFeature plate;
    core::test::addSides(plate.sketch, 0.0, 0.0, 60.0, 40.0);
    plate.sketch.addCircle(plate.sketch.addPoint({5.0, 5.0}), 1.6);
    plate.sketch.addCircle(plate.sketch.addPoint({55.0, 5.0}), 1.6);
    const FeatureId pad =
        addExtrude(document, document.add(std::move(plate)), {30.0, 20.0}, 3.0, core::Operation::NewBody);
    document.find(pad)->expressions["distance"] = "thickness";
    core::FilletFeature fillet;
    fillet.sets.front().edges = {core::test::edgeAt(core::recompute(document), gp_Pnt(0.0, 20.0, 3.0))};
    fillet.sets.front().radius = 500.0;
    document.add(fillet);
    addPoint(document);
    addPoint(document);
    addExtrude(document, addRectangle(document, 50.0, 30.0, 70.0, 50.0), {60.0, 45.0}, 2.0, core::Operation::NewBody);
    document.add(core::ImportFeature{"open.step", {{"Open", boxWithoutLid()}}});
    EXPECT_FALSE(core::applyParameters(document));
    return document;
}

class AgentTest : public testing::Test {
protected:
    AgentTest()
    {
        m_design.session = &m_session;
        m_design.busyReason = [this] { return m_busy; };
        m_design.selected = [this] { return m_selected; };
        m_design.revision = 12;
    }

    void open(Document document) { m_session.reset(std::move(document), "plate.k137"); }

    Json send(const Json& request) { return Json::parse(m_talk.answer(request.dump())); }

    Json ask(const std::string& method, const Json& params = Json::object())
    {
        if (!m_talk.greeted()) {
            EXPECT_TRUE(send(exampleOf("request", 1)).contains("result"));
        }
        Json answer = send({{"id", 7}, {"method", method}, {"params", params}});
        EXPECT_EQ(answer.at("id"), 7);
        return answer;
    }

    Json result(const std::string& method, const Json& params = Json::object())
    {
        const Json answer = ask(method, params);
        EXPECT_TRUE(answer.contains("result")) << answer.dump(2);
        return answer.value("result", Json::object());
    }

    Json error(const std::string& method, const Json& params = Json::object())
    {
        const Json answer = ask(method, params);
        EXPECT_TRUE(answer.contains("error")) << answer.dump(2);
        return answer.value("error", Json{{"code", ""}});
    }

    Target found(const std::string& ref) { return find(m_session.document(), m_session.model(), ref); }

    std::vector<std::string> expectRefsBothWays()
    {
        std::vector<std::string> all;
        for (const core::Body& body : m_session.model().bodies) {
            EXPECT_EQ(found(refOf(body.key())).body, &body);
            const BodyRefs refs(body);
            for (const core::RefTo to : {core::RefTo::Face, core::RefTo::Edge}) {
                for (const BodyRefs::Entry& entry : refs.all(to)) {
                    const Target target = found(entry.ref);
                    EXPECT_TRUE(target.shape.IsSame(entry.shape)) << entry.ref;
                    EXPECT_EQ(target.body, &body);
                    EXPECT_EQ(refs.entryOf(target.shape), &entry);
                    all.push_back(entry.ref);
                }
            }
        }
        for (const core::Feature& feature : m_session.document().features()) {
            EXPECT_EQ(found(featureRef(feature.id)).feature, &feature);
        }
        for (const auto& [sketch, state] : m_session.model().sketches) {
            for (int i = 0; i < static_cast<int>(state.profiles.size()); ++i) {
                const Target target = found(profileRef(sketch, i));
                EXPECT_EQ(target.feature->id, sketch);
                EXPECT_EQ(target.profile, i);
            }
        }
        EXPECT_EQ(std::set<std::string>(all.begin(), all.end()).size(), all.size()) << "every ref names one thing";
        return all;
    }

    void saveAndLoad()
    {
        const std::filesystem::path folder = std::filesystem::temp_directory_path() / "kalve137-agent-test";
        core::ShapeStore shapes(folder);
        const std::string text = core::toJson(m_session.document(), shapes);
        open(core::fromJson(text, shapes));
        std::error_code ignored;
        std::filesystem::remove_all(folder, ignored);
    }

    DesignSession m_session;
    QString m_busy;
    std::vector<Pick> m_selected;

    OpenDesign m_design;

private:
    Talk m_talk{m_design};
};

TEST_F(AgentTest, EveryExampleOfTheContractParsesAndItsRequestsAreAccepted)
{
    open(contractDesign());
    const std::set<std::string> known{"agent-file", "request", "answer", "sketch-report"};
    int requests = 0;
    for (const Example& example : examples()) {
        EXPECT_TRUE(known.contains(example.kind)) << example.kind;
        if (example.kind != "request") {
            continue;
        }
        ++requests;
        const Json answer = send(example.json);
        EXPECT_EQ(answer.at("id"), example.json.at("id"));
        const std::string method = example.json.at("method");
        if (method == "hello" || methodNamed(method) != nullptr) {
            EXPECT_TRUE(answer.contains("result")) << answer.dump(2);
        } else {
            EXPECT_EQ(answer.at("error").at("code"), "unknown_method") << method;
        }
    }
    EXPECT_GT(requests, 20);
}

TEST_F(AgentTest, AnswersHaveTheFieldsOfTheExamples)
{
    open(contractDesign());
    const BodyRefs refs(m_session.model().bodies.front());
    Pick pick;
    pick.feature = refs.body().id;
    pick.index = refs.body().part;
    pick.shape = refs.faces().front().shape;
    m_selected = {pick};
    const std::string contract = contractText();
    for (const int id : {1, 2, 3, 4, 5, 6, 25}) {
        const std::set<std::string> expected = fieldsOf(exampleOf("answer", id).at("result"));
        const Json answer = send(exampleOf("request", id));
        const std::set<std::string> real = fieldsOf(answer.at("result"));
        for (const std::string& field : expected) {
            EXPECT_TRUE(real.contains(field)) << id << " lacks " << field;
        }
        for (const std::string& field : real) {
            const std::string name = field.substr(field.rfind('.') + 1);
            EXPECT_TRUE(expected.contains(field) || contract.find("`" + name + "`") != std::string::npos ||
                        contract.find("\"" + name + "\":") != std::string::npos)
                << id << " has " << field << ", which the contract doesn't name";
        }
    }
    const Json refusal = error("get_body", {{"body", "body:99.0"}});
    EXPECT_EQ(refusal.at("code"), "unknown_ref");
    EXPECT_EQ(refusal.at("data").at("ref"), "body:99.0");
}

TEST_F(AgentTest, ConnectionRulesHoldBeforeAnythingIsRead)
{
    const auto code = [this](const std::string& line) {
        Talk talk{m_design};
        const Json answer = Json::parse(talk.answer(line));
        return answer.contains("error") ? answer.at("error").at("code").get<std::string>() : std::string("ok");
    };
    EXPECT_EQ(code("{"), "bad_json");
    EXPECT_EQ(code("[1]"), "bad_json");
    EXPECT_EQ(code("{\"id\": 1, \"method\": \"\xff\"}"), "bad_json");
    EXPECT_EQ(code(R"({"id": 1, "method": "get_design", "params": {}})"), "hello_first");
    EXPECT_EQ(code(R"({"id": 1, "method": "hello", "params": {"protocol": 2, "later": true}})"), "wrong_protocol");
    EXPECT_EQ(code(R"({"id": -1, "method": "hello", "params": {}})"), "bad_params");
    EXPECT_EQ(code(R"({"id": 1, "method": "hello", "params": {"protocol": 1, "client": "a", "x": 1}})"), "bad_params");
    EXPECT_EQ(code(R"({"id": 1, "method": "hello", "params": {"protocol": 1, "client": "a"}, "x": 1})"), "bad_params");
    EXPECT_EQ(code(R"({"id": 1, "method": "hello", "params": {"protocol": 1, "client": "a"}})"), "ok");
    const auto nested = [](int depth) {
        return R"({"id": )" + std::string(static_cast<std::size_t>(depth), '[') +
               std::string(static_cast<std::size_t>(depth), ']') + "}";
    };
    EXPECT_EQ(code(nested(kMaxDepth - 1)), "bad_params");
    EXPECT_EQ(code(nested(kMaxDepth)), "bad_json");
    EXPECT_EQ(code(nested(500000)), "bad_json");
}

TEST_F(AgentTest, WrongParametersAreRefusedByName)
{
    open(contractDesign());
    EXPECT_EQ(error("get_everything").at("code"), "unknown_method");
    const auto refusedField = [this](const std::string& method, const Json& params) {
        const Json refusal = error(method, params);
        EXPECT_EQ(refusal.at("code"), "bad_params") << refusal.dump();
        return refusal.contains("data") ? refusal.at("data").value("field", std::string()) : std::string();
    };
    EXPECT_EQ(refusedField("get_design", {{"verbose", true}}), "verbose");
    EXPECT_EQ(refusedField("get_body", {{"body", 4}}), "body");
    EXPECT_EQ(refusedField("get_body", Json::object()), "body");
    EXPECT_EQ(refusedField("get_body", {{"body", "feature:4"}}), "body");
    EXPECT_EQ(refusedField("get_body", {{"body", "body:4.0"}, {"kinds", Json::array()}}), "kinds");
    EXPECT_EQ(refusedField("get_body", {{"body", "body:4.0"}, {"kinds", {"corners"}}}), "kinds");
    EXPECT_EQ(refusedField("get_body", {{"body", "body:4.0"}, {"offset", -1}}), "offset");
    EXPECT_EQ(refusedField("measure", {{"a", "param:wall"}}), "a");
    EXPECT_EQ(refusedField("measure", {{"a", "face:4.0:F4/p0/end"}, {"b", "body:4.0"}}), "b");
}

TEST_F(AgentTest, NumbersAreFiniteAndRounded)
{
    EXPECT_EQ(number(0.1 + 0.2).dump(), "0.3");
    EXPECT_EQ(number(-1e-9).dump(), "0.0");
    EXPECT_TRUE(number(std::numeric_limits<double>::infinity()).is_null());
    EXPECT_TRUE(number(std::nan("")).is_null());
}

TEST_F(AgentTest, DesignSaysWhatIsThereAndWhetherItCanBeWritten)
{
    open(contractDesign());
    const Json design = result("get_design");
    EXPECT_EQ(design.at("design"), "plate");
    EXPECT_EQ(design.at("revision"), 12);
    EXPECT_TRUE(design.at("saved"));
    EXPECT_TRUE(design.at("writable"));
    EXPECT_FALSE(design.contains("busy_reason"));
    EXPECT_EQ(design.at("parameters").at(1).at("used_by"), Json::array({"Extrude1 distance"}));
    EXPECT_EQ(design.at("features").at(4).at("state"), "failed");
    const Json plate = design.at("bodies").at(0);
    EXPECT_EQ(plate.at("size"), Json::array({60.0, 40.0, 3.0}));
    EXPECT_NEAR(plate.at("volume").get<double>(), 7200.0 - 2.0 * std::numbers::pi * 1.6 * 1.6 * 3.0, kTolerance);

    m_busy = "The user is in a tool";
    m_session.edit("Point", [](Document& document) { addPoint(document); });
    const Json later = result("get_design");
    EXPECT_FALSE(later.at("writable"));
    EXPECT_FALSE(later.at("saved"));
    EXPECT_EQ(later.at("busy_reason"), "The user is in a tool");
}

TEST_F(AgentTest, FeatureListsOnlyTheValuesThatCount)
{
    Document document = contractDesign();
    core::HoleFeature hole;
    hole.kind = core::HoleKind::Counterbore;
    hole.throughAll = true;
    const FeatureId id = document.add(hole);
    open(std::move(document));
    const auto keys = [this](FeatureId feature) {
        std::vector<std::string> listed;
        const Json answer = result("get_feature", {{"feature", featureRef(feature)}});
        for (const Json& value : answer.at("values")) {
            listed.push_back(value.at("key"));
        }
        return listed;
    };
    EXPECT_EQ(keys(4), (std::vector<std::string>{"distance", "taper"}));
    EXPECT_EQ(keys(5), (std::vector<std::string>{"sets.0.radius"}));
    EXPECT_EQ(keys(id), (std::vector<std::string>{"diameter", "head_diameter", "head_depth"}));

    const Json pad = result("get_feature", {{"feature", "feature:4"}});
    EXPECT_EQ(pad.at("values").at(0).at("expression"), "thickness");
    EXPECT_EQ(pad.at("uses"), Json::array({"feature:3"}));
    EXPECT_EQ(pad.at("bodies"), Json::array({"body:4.0"}));
    const Json sketch = result("get_feature", {{"feature", "feature:3"}});
    EXPECT_EQ(sketch.at("plane"), "plane:xy");
    EXPECT_EQ(sketch.at("solve"), "free");
    EXPECT_EQ(sketch.at("profiles").size(), 3U);
}

TEST_F(AgentTest, RefsGoBothWaysThroughSaveAndLoad)
{
    std::vector<std::pair<std::string, Document>> designs;
    designs.emplace_back("plate with holes", contractDesign());
    designs.emplace_back("two bodies and more from one feature", core::test::threeSlabs().doc);

    core::test::Block rounded = core::test::block();
    core::FilletFeature fillet;
    fillet.sets.front().edges = {core::test::edgeAt(core::recompute(rounded.doc), gp_Pnt(0.0, 15.0, 10.0))};
    fillet.sets.front().radius = 2.0;
    rounded.doc.add(fillet);
    core::PatternFeature pattern;
    pattern.body = {rounded.pad, 0};
    pattern.count = 3;
    pattern.spacing = 40.0;
    rounded.doc.add(pattern);
    designs.emplace_back("fillet and overlapping pattern", std::move(rounded.doc));

    for (auto& [name, document] : designs) {
        SCOPED_TRACE(name);
        open(std::move(document));
        const std::vector<std::string> before = expectRefsBothWays();
        EXPECT_GT(before.size(), 20U);
        saveAndLoad();
        EXPECT_EQ(expectRefsBothWays(), before);
    }
}

TEST_F(AgentTest, FaceThatGrewTogetherCarriesAllItsNames)
{
    Document document;
    const FeatureId left =
        addExtrude(document, addRectangle(document, 0.0, 0.0, 20.0, 10.0), {10.0, 5.0}, 8.0, core::Operation::NewBody);
    const FeatureId right =
        addExtrude(document, addRectangle(document, 20.0, 0.0, 40.0, 10.0), {30.0, 5.0}, 8.0, core::Operation::Join);
    open(std::move(document));
    const std::string top = "face:" + std::to_string(left) + ".0:" + core::namePrefix(left) + "/p0/end&" +
                            core::namePrefix(right) + "/p0/end";
    EXPECT_NEAR(geometry::area(found(top).shape), 400.0, kTolerance);
    expectRefsBothWays();
    const Json half = error("measure", {{"a", top.substr(0, top.find('&'))}});
    EXPECT_EQ(half.at("code"), "unknown_ref") << "a part of the names is never taken for the face";
    EXPECT_EQ(half.at("data").at("candidates").at(0), top);
}

TEST_F(AgentTest, NameThatFitsSeveralIsRefusedWithAllOfThem)
{
    core::test::Block design = core::test::block();
    core::HoleFeature hole;
    hole.throughAll = true;
    hole.facePoints = {core::test::faceAt(core::recompute(design.doc), gp_Pnt(30.0, 15.0, 10.0))};
    hole.diameter = 4.0;
    const FeatureId down = design.doc.add(hole);
    core::HoleFeature cross = hole;
    cross.facePoints = {core::test::faceAt(core::recompute(design.doc), gp_Pnt(30.0, 0.0, 5.0))};
    cross.diameter = 2.0;
    design.doc.add(cross);
    open(std::move(design.doc));
    const std::vector<std::string> all = expectRefsBothWays();
    const auto twin = std::ranges::find_if(all, [](const std::string& ref) { return ref.ends_with("#1"); });
    ASSERT_NE(twin, all.end()) << "drill " << down << " and the cross drill meet in two like edges";
    const std::string name = twin->substr(0, twin->size() - 2);
    const Json refusal = error("measure", {{"a", name}});
    EXPECT_EQ(refusal.at("code"), "ambiguous_ref");
    EXPECT_EQ(refusal.at("data").at("candidates"), Json::array({name + "#1", name + "#2"}));
    EXPECT_EQ(error("measure", {{"a", name + "#3"}}).at("code"), "unknown_ref");
}

TEST_F(AgentTest, RefThatIsWrittenAnotherWayIsUnknown)
{
    open(contractDesign());
    for (const char* ref : {"body:4", "body:04.0", "body:4.0 ", "feature:+4", "feature:99", "face:4.0", "face:4.0:top",
                            "edge:4.0:F4/p0/end", "profile:3", "profile:3:9", "param:", "param:none", "plane:XY",
                            "axis:construction", "top", ""}) {
        EXPECT_EQ(error("get_feature", {{"feature", ref}}).at("code"), "unknown_ref") << ref;
    }
}

TEST_F(AgentTest, BodyTellsFacesAndEdgesInWordsAndPages)
{
    open(contractDesign());
    const Json body = result("get_body", {{"body", "body:4.0"}});
    const auto named = [](const Json& entries, const std::string& name) {
        const auto found = std::ranges::find_if(entries, [&](const Json& entry) { return entry.at("ref") == name; });
        EXPECT_NE(found, entries.end()) << name;
        return found != entries.end() ? *found : Json::object();
    };
    const Json top = named(body.at("faces"), "face:4.0:F4/p0/end");
    EXPECT_EQ(top.at("hint"), "top face of Extrude1, flat, 60 x 40 mm, facing +Z");
    EXPECT_EQ(top.at("sketch").at("origin"), Json::array({0.0, 0.0, 3.0}));
    int holes = 0;
    for (const Json& face : body.at("faces")) {
        if (face.at("kind") == "cylinder") {
            ++holes;
            EXPECT_TRUE(face.at("hollow"));
            EXPECT_EQ(face.at("radius"), 1.6);
            EXPECT_EQ(face.at("center").at(1), 5.0);
            EXPECT_EQ(face.at("hint"), "hole face of Extrude1, 3.2 mm across, along Z");
        }
    }
    EXPECT_EQ(holes, 2);
    int outer = 0;
    for (const Json& edge : body.at("edges")) {
        outer += edge.at("convex") == true ? 1 : 0;
    }
    EXPECT_EQ(outer, 16) << "all but the seams of the two holes";
    EXPECT_EQ(body.at("faces").size(), 8U);

    const Json rest = result("get_body", {{"body", "body:4.0"}, {"kinds", {"faces"}}, {"offset", 6}});
    EXPECT_EQ(rest.at("faces").size(), 2U);
    EXPECT_TRUE(rest.at("edges").empty());
    EXPECT_EQ(rest.at("faces").at(0), body.at("faces").at(6));
    EXPECT_TRUE(result("get_body", {{"body", "body:4.0"}, {"from_feature", "feature:9"}}).at("faces").empty());
}

TEST_F(AgentTest, PocketFloorIsNotTheTopAndItsCornersAreInner)
{
    core::test::Block design = core::test::block();
    core::SketchFeature pocket;
    pocket.plane = gp_Ax3(gp_Pnt(0.0, 0.0, 10.0), gp::DZ(), gp::DX());
    core::test::addSides(pocket.sketch, 10.0, 10.0, 20.0, 20.0);
    const FeatureId cut =
        addExtrude(design.doc, design.doc.add(std::move(pocket)), {15.0, 15.0}, -4.0, core::Operation::Cut);
    open(std::move(design.doc));
    const Json made = result("get_body", {{"body", refOf(BodyKey{design.pad, 0})}, {"from_feature", featureRef(cut)}});
    ASSERT_EQ(made.at("faces").size(), 5U);
    const auto floor = std::ranges::find_if(
        made.at("faces"), [](const Json& face) { return face.at("normal") == Json::array({0.0, 0.0, 1.0}); });
    ASSERT_NE(floor, made.at("faces").end());
    EXPECT_TRUE(floor->at("hint").get<std::string>().starts_with("flat face of "));
    int inner = 0;
    for (const Json& edge : made.at("edges")) {
        inner += edge.at("convex") == false ? 1 : 0;
    }
    EXPECT_EQ(inner, 8);
    EXPECT_EQ(made.at("edges").size(), 12U);
}

TEST_F(AgentTest, TwoHolesGiveSpacingAndGapAsTwoNumbers)
{
    open(contractDesign());
    const Json holes = result("measure", exampleOf("request", 5).at("params"));
    EXPECT_EQ(holes.dump(), exampleOf("answer", 5).at("result").dump()) << holes.dump(2);
    const Json body = result("measure", {{"a", "body:9.0"}});
    EXPECT_EQ(body.at("main"), "volume");
    EXPECT_EQ(body.at("rows").at(0).at("value"), 800.0);
    const Json face = result("measure", {{"a", "face:4.0:F4/p0/end"}});
    EXPECT_EQ(face.at("main"), "area");
}

TEST_F(AgentTest, HoleInRoundOfItsOwnBodyLeavesWall)
{
    Document document;
    core::SketchFeature ring;
    ring.sketch.addCircle(ring.sketch.addPoint({0.0, 0.0}), 10.0);
    ring.sketch.addCircle(ring.sketch.addPoint({0.0, 0.0}), 3.0);
    addExtrude(document, document.add(std::move(ring)), {5.0, 0.0}, 5.0, core::Operation::NewBody);
    open(std::move(document));
    std::vector<Json> rounds;
    const Json body = result("get_body", {{"body", refOf(m_session.model().bodies.front().key())}});
    for (const Json& face : body.at("faces")) {
        if (face.at("kind") == "cylinder") {
            rounds.push_back(face.at("ref"));
        }
    }
    ASSERT_EQ(rounds.size(), 2U);
    const Json wall = result("measure", {{"a", rounds.front()}, {"b", rounds.back()}});
    EXPECT_EQ(wall.at("main"), "wall") << wall.dump(2);
    EXPECT_EQ(wall.at("rows").at(0).at("value"), 7.0);
}

TEST_F(AgentTest, SelectionNamesWhatWasPicked)
{
    open(contractDesign());
    Pick corner;
    corner.kind = Pick::Kind::Vertex;
    corner.feature = 4;
    corner.index = 0;
    Pick region;
    region.kind = Pick::Kind::Profile;
    region.feature = 3;
    region.index = 1;
    Pick plane;
    plane.kind = Pick::Kind::OriginPlane;
    Pick preview;
    preview.feature = 4;
    preview.index = 0;
    preview.shape = geometry::makeBox(1.0, 1.0, 1.0);
    m_selected = {corner, region, plane, preview};
    const Json listed = result("get_selection").at("selected");
    ASSERT_EQ(listed.size(), 4U);
    EXPECT_TRUE(listed.at(0).at("ref").is_null());
    EXPECT_EQ(listed.at(1).at("ref"), "profile:3:1");
    EXPECT_EQ(listed.at(2).at("ref"), "plane:xy");
    EXPECT_TRUE(listed.at(3).at("ref").is_null());
}

TEST_F(AgentTest, CheckFindsFailedFeaturesOpenBodiesAndOverlaps)
{
    open(contractDesign());
    const Json check = result("check_design");
    EXPECT_FALSE(check.at("ok"));
    ASSERT_EQ(check.at("failed").size(), 1U);
    EXPECT_EQ(check.at("failed").at(0).at("ref"), "feature:5");
    ASSERT_EQ(check.at("invalid_bodies").size(), 1U);
    EXPECT_EQ(check.at("invalid_bodies").at(0).at("name"), "Open");
    ASSERT_EQ(check.at("overlaps").size(), 1U);
    EXPECT_EQ(check.at("overlaps").at(0).at("volume"), 200.0);
    ASSERT_EQ(check.at("unchecked").size(), 1U) << "the open body can't be compared with the plate";

    Document sound;
    addExtrude(sound, addRectangle(sound, 0.0, 0.0, 10.0, 10.0), {5.0, 5.0}, 5.0, core::Operation::NewBody);
    addExtrude(sound, addRectangle(sound, 10.0, 0.0, 20.0, 10.0), {15.0, 5.0}, 5.0, core::Operation::NewBody);
    open(std::move(sound));
    EXPECT_TRUE(result("check_design").at("ok")) << "touching isn't an overlap";
}

TEST_F(AgentTest, LargeDesignIsMeasuredAndCheckedOverSeveralCalls)
{
    Document document;
    for (const double x : {0.0, 5.0, 10.0}) {
        addExtrude(document, addRectangle(document, x, 0.0, x + 10.0, 10.0), {x + 1.0, 5.0}, 5.0,
                   core::Operation::NewBody);
    }
    open(std::move(document));
    m_design.readTime = std::chrono::milliseconds(0);
    const auto measured = [this] {
        const Json design = result("get_design");
        return std::ranges::count_if(design.at("bodies"), [](const Json& body) { return body.at("size").is_array(); });
    };
    EXPECT_EQ(measured(), 1);
    EXPECT_EQ(measured(), 2);
    EXPECT_EQ(measured(), 3);

    const auto left = [this] {
        const Json check = result("check_design");
        EXPECT_FALSE(check.at("ok"));
        return check.at("unchecked").size();
    };
    EXPECT_EQ(left(), 3U) << "two bodies and one of the two pairs";
    EXPECT_EQ(left(), 1U);
    EXPECT_EQ(left(), 0U);
    EXPECT_EQ(result("check_design").at("overlaps").size(), 2U);
}

} // namespace
} // namespace kalve137::app::agent
