// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../core/name_designs.h"
#include "app/agent/refs.h"
#include "app/agent/talk.h"
#include "app/session/design_session.h"
#include "core/feature.h"
#include "core/parameter_table.h"
#include "core/serialization.h"
#include "core/shape_store.h"
#include "geometry/measure.h"
#include "geometry/shapes.h"
#include "log/log.h"

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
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
#include <stdexcept>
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
constexpr int kCrossHoleRequest = 27;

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

std::ptrdiff_t linesLoggedWith(const std::string& text)
{
    return std::ranges::count_if(log::recentLines(),
                                 [&](const std::string& line) { return line.find(text) != std::string::npos; });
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

struct Counts {
    int bodies = 0;
    int surfaceBodies = 0;
    int hiddenBodies = 0;
    int rolledBack = 0;
    int suppressed = 0;
    int pairsGivenUp = 0;
};

Json checkedCounts(const Counts& counts)
{
    return {{"bodies", counts.bodies},
            {"surface_bodies", counts.surfaceBodies},
            {"hidden_bodies", counts.hiddenBodies},
            {"rolled_back_features", counts.rolledBack},
            {"suppressed_features", counts.suppressed},
            {"pairs_given_up", counts.pairsGivenUp}};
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
        m_design.selected = [this] { return HeldPicks{m_tool, m_selected, m_bodies}; };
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

    std::string roundFace(std::size_t body, bool hollow)
    {
        const std::string ref = refOf(m_session.model().bodies.at(body).key());
        const Json listed = result("get_body", {{"body", ref}});
        for (const Json& face : listed.at("faces")) {
            if (face.at("kind") == "cylinder" && face.at("hollow") == hollow) {
                return face.at("ref");
            }
        }
        ADD_FAILURE() << "No round face on " << ref;
        return {};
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
    QString m_tool;
    std::vector<Pick> m_selected;
    std::vector<BodyKey> m_bodies;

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
        if (example.json.at("id") == kCrossHoleRequest) {
            EXPECT_EQ(answer.at("error").at("code"), "unknown_ref") << "the design has no cross hole";
        } else if (method == "hello" || methodNamed(method) != nullptr) {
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
        m_busy = id == 25 ? "The user is in a tool, reads give the design without it" : "";
        m_tool = id == 25 ? "Shell" : "";
        const Json answer = send(exampleOf("request", id));
        if (id == 25) {
            const Json example = exampleOf("answer", id).at("result");
            EXPECT_EQ(answer.at("result").value("busy_reason", Json()), example.at("busy_reason"));
            EXPECT_EQ(answer.at("result").value("note", Json()), example.at("note"));
        }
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

TEST_F(AgentTest, ObjectWithTooManyKeysIsRefusedWhileItIsRead)
{
    const auto withKeys = [](int count, const std::string& name) {
        std::string line = "{";
        for (int i = 0; i < count; ++i) {
            line += (i > 0 ? ",\"" : "\"") + name + (name.empty() ? std::to_string(i) : "") + "\":1";
        }
        return line + "}";
    };
    const auto code = [this](const std::string& line) {
        Talk talk{m_design};
        return Json::parse(talk.answer(line)).at("error").at("code").get<std::string>();
    };
    const auto begin = std::chrono::steady_clock::now();
    EXPECT_EQ(code(withKeys(100000, "")), "bad_json");
    EXPECT_LT(std::chrono::steady_clock::now() - begin, std::chrono::milliseconds(200));
    EXPECT_EQ(code(withKeys(kMaxKeys, "")), "bad_params") << "refused for its fields and not for their number";
    EXPECT_EQ(code(withKeys(kMaxKeys + 1, "")), "bad_json");
    EXPECT_EQ(code(withKeys(kMaxKeys + 1, "id")), "bad_json") << "a repeated key counts each time";
    const std::string half = withKeys(kMaxKeys / 2 + 1, "");
    EXPECT_EQ(code("{\"a\": [" + half + "," + half + "], \"b\": " + half + "}"), "bad_params")
        << "every object counts its own keys";
}

TEST_F(AgentTest, RequestWithoutGoodIdSaysSo)
{
    for (const char* id : {"", "\"id\": null, ", "\"id\": -1, ", "\"id\": 1.5, ", "\"id\": \"1\", "}) {
        Talk talk{m_design};
        const Json answer = Json::parse(talk.answer("{" + std::string(id) + R"("method": "hello", "params": {}})"));
        EXPECT_TRUE(answer.at("id").is_null()) << id;
        EXPECT_EQ(answer.at("error").at("code"), "bad_params") << id;
        EXPECT_EQ(answer.at("error").at("data").at("field"), "id") << id;
    }
}

TEST_F(AgentTest, OnlyTheFirstHelloIsLogged)
{
    for (const char* client : {"first hello", "second hello"}) {
        EXPECT_TRUE(send({{"id", 1}, {"method", "hello"}, {"params", {{"protocol", 1}, {"client", client}}}})
                        .contains("result"));
    }
    EXPECT_EQ(linesLoggedWith("first hello"), 1);
    EXPECT_EQ(linesLoggedWith("second hello"), 0);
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

TEST_F(AgentTest, EveryAnswerCarriesTheRevision)
{
    open(contractDesign());
    for (const std::string line :
         {"{", "[1]", R"({"method": "hello"})", R"({"id": 1, "method": "paint", "params": {}})"}) {
        Talk talk{m_design};
        EXPECT_EQ(Json::parse(talk.answer(line)).at("error").value("revision", 0), 12) << line;
    }
    for (const auto& [method, params] : std::vector<std::pair<std::string, Json>>{
             {"get_design", Json::object()},
             {"get_feature", {{"feature", "feature:4"}}},
             {"get_body", {{"body", "body:4.0"}}},
             {"get_selection", Json::object()},
             {"measure", {{"a", "body:4.0"}}},
             {"check_design", Json::object()},
         }) {
        EXPECT_EQ(result(method, params).value("revision", 0), 12) << method;
        Json later = params;
        later["expected_revision"] = 12;
        EXPECT_EQ(result(method, later).value("revision", 0), 12) << method;
        later["expected_revision"] = 11;
        const Json changed = error(method, later);
        EXPECT_EQ(changed.at("code"), "changed") << method;
        EXPECT_EQ(changed.value("revision", 0), 12) << method;
        later["expected_revision"] = "12";
        EXPECT_EQ(error(method, later).at("code"), "bad_params") << method;
    }
    EXPECT_EQ(error("measure", {{"a", "body:99.0"}, {"expected_revision", 11}}).at("code"), "changed")
        << "nothing is looked at in another design";
}

TEST_F(AgentTest, RefsOfOneRevisionNeedIt)
{
    open(contractDesign());
    m_design.revision = 13;
    EXPECT_TRUE(send(exampleOf("request", 1)).contains("result"));
    Json request = exampleOf("request", kCrossHoleRequest);
    EXPECT_EQ(send(request), exampleOf("answer", kCrossHoleRequest));
    request.at("params").erase("expected_revision");
    request.at("id") = 28;
    EXPECT_EQ(send(request), exampleOf("answer", 28));

    const Json profile = error("get_feature", {{"feature", "profile:3:0"}});
    EXPECT_EQ(profile.at("code"), "bad_params");
    EXPECT_EQ(profile.at("data").at("field"), "expected_revision");
    EXPECT_EQ(error("get_feature", {{"feature", "profile:3:0"}, {"expected_revision", 13}}).at("data").at("field"),
              "feature");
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

TEST_F(AgentTest, ImportWithoutItsShapesIsFailedAndNotLeftOut)
{
    Document document;
    document.add(core::ImportFeature{"whole.step", {{"Whole", geometry::makeBox(4.0, 4.0, 4.0)}}});
    const FeatureId lost =
        document.add(core::ImportFeature{"lost.step", {{"Kept", geometry::makeBox(2.0, 2.0, 2.0)}, {"Lost", {}}}});
    open(std::move(document));
    const Json design = result("get_design");
    EXPECT_EQ(design.at("features").at(0).at("state"), "ok");
    EXPECT_EQ(design.at("features").at(1).at("state"), "failed");
    EXPECT_EQ(design.at("features").at(1).at("message"), "The imported shape is missing");
    EXPECT_EQ(design.at("bodies").size(), 1U);
    EXPECT_EQ(result("get_feature", {{"feature", featureRef(lost)}}).at("state"), "failed");
    const Json check = result("check_design");
    EXPECT_FALSE(check.at("ok"));
    EXPECT_EQ(check.at("failed").at(0).at("ref"), featureRef(lost));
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
    EXPECT_EQ(error("measure", {{"a", name + "#3"}, {"expected_revision", 12}}).at("code"), "unknown_ref");
    EXPECT_EQ(error("measure", {{"a", *twin}}).at("code"), "bad_params");
    EXPECT_EQ(result("measure", {{"a", *twin}, {"expected_revision", 12}}).at("main"), "diameter");
}

TEST_F(AgentTest, RefThatIsWrittenAnotherWayIsUnknown)
{
    open(contractDesign());
    for (const char* ref : {"body:4", "body:04.0", "body:4.0 ", "feature:+4", "feature:99", "face:4.0", "face:4.0:top",
                            "edge:4.0:F4/p0/end", "profile:3", "profile:3:9", "param:", "param:none", "plane:XY",
                            "axis:construction", "top", ""}) {
        EXPECT_EQ(error("get_feature", {{"feature", ref}, {"expected_revision", 12}}).at("code"), "unknown_ref") << ref;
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
    const Json wall = result("measure", {{"a", roundFace(0, false)}, {"b", roundFace(0, true)}});
    EXPECT_EQ(wall.at("main"), "wall") << wall.dump(2);
    EXPECT_EQ(wall.at("rows").at(0).at("value"), 7.0);
}

TEST_F(AgentTest, PinInAHoleGivesClearanceAndDiameterDifference)
{
    Document document;
    core::SketchFeature ring;
    ring.sketch.addCircle(ring.sketch.addPoint({0.0, 0.0}), 10.0);
    ring.sketch.addCircle(ring.sketch.addPoint({0.0, 0.0}), 3.0);
    addExtrude(document, document.add(std::move(ring)), {5.0, 0.0}, 5.0, core::Operation::NewBody);
    core::SketchFeature pin;
    pin.sketch.addCircle(pin.sketch.addPoint({0.3, 0.0}), 2.8);
    addExtrude(document, document.add(std::move(pin)), {0.3, 0.0}, 5.0, core::Operation::NewBody);
    open(std::move(document));
    const Json fit = result("measure", {{"a", roundFace(0, true)}, {"b", roundFace(1, false)}});
    EXPECT_EQ(fit.at("main"), "smallest_clearance") << fit.dump(2);
    const Json& clearance = fit.at("rows").at(0);
    EXPECT_EQ(clearance.at("name"), "smallest_clearance");
    EXPECT_EQ(clearance.at("value"), -0.1);
    EXPECT_TRUE(clearance.contains("from") && clearance.contains("to"));
    const Json difference{{"name", "diameter_difference"}, {"value", 0.4}, {"unit", "mm"}};
    EXPECT_EQ(fit.at("rows").at(1), difference) << "a difference lies between no two points";
}

TEST_F(AgentTest, ContractNamesEveryRowOfMeasure)
{
    const std::string contract = contractText();
    for (int row = 0; row <= static_cast<int>(geometry::MeasuredRow::Z); ++row) {
        const std::string name(toString(static_cast<geometry::MeasuredRow>(row)));
        EXPECT_NE(contract.find("`" + name + "`"), std::string::npos) << name;
    }
}

TEST_F(AgentTest, ContractNamesEveryKindOfFeature)
{
    const std::string contract = contractText();
    for (const std::string_view name : core::typeNames()) {
        EXPECT_NE(contract.find("`" + std::string(name) + "`"), std::string::npos) << name;
    }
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

TEST_F(AgentTest, EveryReadSaysWhatTheUserIsDoing)
{
    open(contractDesign());
    for (const auto& [method, params] : std::vector<std::pair<std::string, Json>>{
             {"get_design", Json::object()},
             {"get_feature", {{"feature", "feature:4"}}},
             {"get_body", {{"body", "body:4.0"}}},
             {"get_selection", Json::object()},
             {"measure", {{"a", "body:4.0"}}},
             {"check_design", Json::object()},
         }) {
        m_busy = "The user is measuring";
        EXPECT_EQ(result(method, params).value("busy_reason", ""), "The user is measuring") << method;
        m_busy.clear();
        EXPECT_FALSE(result(method, params).contains("busy_reason")) << method;
    }
}

TEST_F(AgentTest, SelectionNamesTheToolAndItsBodies)
{
    open(contractDesign());
    EXPECT_FALSE(result("get_selection").contains("note"));
    m_tool = "Move";
    m_bodies = {{4, 0}};
    Pick old;
    old.feature = 4;
    old.index = 0;
    old.shape = TopExp_Explorer(geometry::makeBox(1.0, 1.0, 1.0), TopAbs_FACE).Current();
    m_selected = {old};
    const Json selection = result("get_selection");
    EXPECT_EQ(selection.at("note"), "These are the picks of Move, which the user has open");
    EXPECT_EQ(selection.at("selected"), Json::parse(R"([{"ref": "body:4.0", "hint": "Body1"},
                              {"ref": null, "hint": "face of Body1 as it was before Move"}])"));
}

TEST_F(AgentTest, PatternFindsItsCopies)
{
    Document document;
    const FeatureId pad =
        addExtrude(document, addRectangle(document, 0.0, 0.0, 10.0, 10.0), {5.0, 5.0}, 5.0, core::Operation::NewBody);
    core::PatternFeature row;
    row.body = {pad, 0};
    row.axis.kind = core::AxisKind::X;
    row.count = 3;
    row.spacing = 20.0;
    const FeatureId pattern = document.add(row);
    open(std::move(document));
    const std::string body = refOf(BodyKey{pad, 0});
    const auto facesFrom = [&](FeatureId feature) {
        return result("get_body", {{"body", body}, {"from_feature", featureRef(feature)}}).at("faces").size();
    };
    EXPECT_EQ(facesFrom(pad), 18U);
    EXPECT_EQ(facesFrom(pattern), 12U) << "the copies";
    EXPECT_EQ(result("get_feature", {{"feature", featureRef(pattern)}}).at("bodies"), Json::array({body}));
}

TEST_F(AgentTest, FailureHasAHintAndALogLine)
{
    m_design.selected = []() -> HeldPicks { throw std::runtime_error("no luck today"); };
    const Json refusal = error("get_selection");
    EXPECT_EQ(refusal.at("code"), "failed");
    EXPECT_EQ(refusal.at("message"), "no luck today");
    EXPECT_FALSE(refusal.value("hint", "").empty());
    EXPECT_EQ(linesLoggedWith("get_selection failed: no luck today"), 1);
}

TEST_F(AgentTest, BrokenParameterIsNamedAndTheOthersKeepTheirValues)
{
    Document document;
    document.setParameters({{"good", "2 mm"}, {"bad", "nothing + 1"}, {"next", "bad * 2"}, {"last", "good + 1 mm"}});
    open(std::move(document));
    const Json parameters = result("get_design").at("parameters");
    ASSERT_EQ(parameters.size(), 4U);
    EXPECT_EQ(parameters.at(0).at("value"), 2.0);
    EXPECT_FALSE(parameters.at(0).contains("message"));
    EXPECT_TRUE(parameters.at(1).at("value").is_null());
    EXPECT_NE(parameters.at(1).value("message", "").find("nothing"), std::string::npos);
    EXPECT_TRUE(parameters.at(2).at("value").is_null());
    EXPECT_EQ(parameters.at(2).value("message", ""), "Parameter next: bad has no value");
    EXPECT_EQ(parameters.at(3).at("value"), 3.0);
}

TEST_F(AgentTest, LargeSelectionComesInPart)
{
    constexpr int kSides = 1000;
    BRepBuilderAPI_MakePolygon outline;
    for (int i = 0; i < kSides; ++i) {
        const double angle = 2.0 * std::numbers::pi * i / kSides;
        outline.Add(gp_Pnt(100.0 * std::cos(angle), 100.0 * std::sin(angle), 0.0));
    }
    outline.Close();
    const TopoDS_Shape drum =
        BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(outline.Wire()).Face(), gp_Vec(0.0, 0.0, 10.0)).Shape();
    Document document;
    const FeatureId import = document.add(core::ImportFeature{"drum.step", {{"Drum", drum}}});
    open(document);
    for (TopExp_Explorer face(m_session.model().bodies.front().shape, TopAbs_FACE); face.More(); face.Next()) {
        Pick pick;
        pick.feature = import;
        pick.index = 0;
        pick.shape = face.Current();
        m_selected.push_back(pick);
    }
    const auto begin = std::chrono::steady_clock::now();
    const Json selection = result("get_selection");
    EXPECT_LT(std::chrono::steady_clock::now() - begin, std::chrono::seconds(1));
    EXPECT_EQ(selection.at("selected").size(), 100U);
    EXPECT_EQ(selection.value("more", 0), kSides + 2 - 100);
}

TEST_F(AgentTest, WorkThatTakesTooLongIsStopped)
{
    open(contractDesign());
    m_design.mostTime = std::chrono::milliseconds(0);
    const Json single = error("measure", {{"a", "body:4.0"}});
    EXPECT_EQ(single.at("code"), "failed");
    EXPECT_TRUE(single.contains("hint"));
    const Json listed = error("get_body", {{"body", "body:4.0"}});
    EXPECT_EQ(listed.at("code"), "failed");
    EXPECT_TRUE(listed.contains("hint"));
    const BodyRefs refs(m_session.model().bodies.front());
    const Json pair = error("measure", {{"a", refs.faces().front().ref}, {"b", refs.faces().back().ref}});
    EXPECT_EQ(pair.at("code"), "failed");
    EXPECT_TRUE(pair.contains("hint"));

    const auto known = [this] {
        const Json design = result("get_design");
        return std::pair(design.at("waiting"), design.at("bodies").front().at("size").is_null());
    };
    m_design.readTime = std::chrono::milliseconds(0);
    EXPECT_EQ(known(), std::pair(Json(2), true)) << "the first body is given up and doesn't wait";
    m_design.mostTime = std::chrono::seconds(10);
    EXPECT_EQ(known(), std::pair(Json(1), true)) << "and isn't tried again";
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
    EXPECT_EQ(check.at("unchecked").at(0).value("message", ""), "Comparing Body1 and Open failed: Not a closed solid");
    EXPECT_EQ(check.value("waiting", -1), 0);
    EXPECT_EQ(check.value("checked", Json::object()), checkedCounts({.bodies = 3, .pairsGivenUp = 1}));

    Document sound;
    addExtrude(sound, addRectangle(sound, 0.0, 0.0, 10.0, 10.0), {5.0, 5.0}, 5.0, core::Operation::NewBody);
    addExtrude(sound, addRectangle(sound, 10.0, 0.0, 20.0, 10.0), {15.0, 5.0}, 5.0, core::Operation::NewBody);
    open(std::move(sound));
    EXPECT_TRUE(result("check_design").at("ok")) << "touching isn't an overlap";
}

TEST_F(AgentTest, CheckSaysWhatItLeftOut)
{
    const Json empty = result("check_design");
    EXPECT_TRUE(empty.at("ok"));
    EXPECT_EQ(empty.value("checked", Json::object()), checkedCounts({}));

    const TopoDS_Shape sheet = TopExp_Explorer(geometry::makeBox(4.0, 4.0, 4.0), TopAbs_FACE).Current();
    Document document;
    const FeatureId import = document.add(core::ImportFeature{"sheet.step", {{"Sheet", sheet}}});
    core::MoveFeature copy;
    copy.bodies.add(BodyKey{import, 0});
    copy.copy = true;
    document.add(copy);
    const FeatureId pad =
        addExtrude(document, addRectangle(document, 0.0, 0.0, 10.0, 10.0), {5.0, 5.0}, 5.0, core::Operation::NewBody);
    const FeatureId other =
        addExtrude(document, addRectangle(document, 5.0, 0.0, 15.0, 10.0), {12.0, 5.0}, 5.0, core::Operation::NewBody);
    document.visibility().hiddenBodies.insert({other, 0});
    open(document);
    const Json sheets = result("check_design");
    EXPECT_TRUE(sheets.at("ok")) << "a surface that was imported as one is fine" << sheets.dump(2);
    EXPECT_EQ(sheets.value("checked", Json::object()),
              checkedCounts({.bodies = 2, .surfaceBodies = 2, .hiddenBodies = 1}));

    m_session.edit("Suppress", [other](Document& edited) { edited.find(other)->suppressed = true; });
    const Json suppressed = result("check_design");
    EXPECT_TRUE(suppressed.at("ok")) << "the user chose that";
    EXPECT_EQ(suppressed.value("checked", Json::object()),
              checkedCounts({.bodies = 1, .surfaceBodies = 2, .suppressed = 1}));

    m_session.edit("Marker",
                   [pad](Document& edited) { edited.setMarker(static_cast<std::size_t>(edited.indexOf(pad)) + 1); });
    const Json rolledBack = result("check_design");
    EXPECT_FALSE(rolledBack.at("ok")) << "what lies behind the marker isn't checked";
    EXPECT_EQ(rolledBack.value("checked", Json::object()),
              checkedCounts({.bodies = 1, .surfaceBodies = 2, .rolledBack = 2}));
}

TEST_F(AgentTest, SurfacesWhereASolidShouldBeAreInvalid)
{
    LoadedDesign loaded;
    addExtrude(loaded.document, addRectangle(loaded.document, 0.0, 0.0, 10.0, 10.0), {5.0, 5.0}, 5.0,
               core::Operation::NewBody);
    loaded.model = core::recompute(loaded.document);
    core::Body& body = loaded.model.bodies.front();
    body.shape = TopExp_Explorer(body.shape, TopAbs_SHELL).Current();
    m_session.adopt(loaded, false);
    const Json check = result("check_design");
    EXPECT_FALSE(check.at("ok"));
    EXPECT_EQ(check.value("checked", Json::object()), checkedCounts({.surfaceBodies = 1}));
    ASSERT_EQ(check.at("invalid_bodies").size(), 1U);
    EXPECT_EQ(check.at("invalid_bodies").at(0).at("name"), body.name);
}

TEST_F(AgentTest, PairThatTakesTooLongIsGivenUp)
{
    Document document;
    for (const double x : {0.0, 5.0}) {
        addExtrude(document, addRectangle(document, x, 0.0, x + 10.0, 10.0), {x + 1.0, 5.0}, 5.0,
                   core::Operation::NewBody);
    }
    open(std::move(document));
    m_design.pairTime = std::chrono::milliseconds(0);
    const Json check = result("check_design");
    EXPECT_FALSE(check.at("ok"));
    EXPECT_EQ(check.at("waiting"), 0) << "another call won't change that";
    EXPECT_EQ(check.at("checked"), checkedCounts({.bodies = 2, .pairsGivenUp = 1}));
    EXPECT_EQ(check.at("unchecked").at(0).at("message"), "Comparing Body1 and Body2 takes too long");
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
        const auto known =
            std::ranges::count_if(design.at("bodies"), [](const Json& body) { return body.at("size").is_array(); });
        EXPECT_EQ(design.value("waiting", -1), 3 - known);
        return known;
    };
    EXPECT_EQ(measured(), 1);
    EXPECT_EQ(measured(), 2);
    EXPECT_EQ(measured(), 3);

    EXPECT_EQ(result("get_design").value("waiting", -1), 0);

    const auto left = [this] {
        const Json check = result("check_design");
        EXPECT_FALSE(check.at("ok"));
        EXPECT_EQ(check.value("waiting", 0U), check.at("unchecked").size());
        return check.at("unchecked").size();
    };
    EXPECT_EQ(left(), 3U) << "two bodies and one of the two pairs";
    EXPECT_EQ(left(), 1U);
    EXPECT_EQ(left(), 0U);
    EXPECT_EQ(result("check_design").at("overlaps").size(), 2U);
}

} // namespace
} // namespace kalve137::app::agent
