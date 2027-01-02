// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/session/design_session.h"

#include "app/session/design_load.h"
#include "core/parameter_table.h"
#include "core/serialization.h"
#include "core/shape_store.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "log/log.h"

#include <gtest/gtest.h>

#include <QString>

#include <TopoDS_Face.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <nlohmann/json.hpp>
#include <spdlog/sinks/callback_sink.h>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace kalve137::app {
namespace {

constexpr double kTolerance = 1e-9;

class DesignSessionTest : public testing::Test {
protected:
    void SetUp() override
    {
        m_session.edit(QStringLiteral("Import"), [this](core::Document& document) {
            document.add(core::ImportFeature{"box.step", {{"Box", geometry::makeBox(10.0, 10.0, 10.0)}}});
            m_pin = document.add(
                core::ImportFeature{"pin.step", {{"Pin", geometry::makeCylinder(gp_Pnt(30.0, 0.0, 0.0), 2.0, 10.0)}}});
        });
        QObject::connect(&m_session, &DesignSession::historyJumped, [this] { ++m_jumps; });
    }

    void movePin()
    {
        m_session.edit(QStringLiteral("Move"), [this](core::Document& document) {
            core::MoveFeature move;
            move.bodies = {{m_pin, 0}};
            move.translation = gp_Vec(0.0, 20.0, 0.0);
            document.add(move);
        });
    }

    snapshot::Scene snapshots() { return m_session.snapshots().scene(m_session.model()); }

    DesignSession m_session;
    core::FeatureId m_pin = 0;
    int m_jumps = 0;
};

TEST_F(DesignSessionTest, AnOrdinaryEditKeepsTheSnapshots)
{
    snapshots();
    movePin();
    EXPECT_EQ(m_jumps, 0);
    EXPECT_EQ(m_session.snapshots().size(), 2U);
}

TEST_F(DesignSessionTest, UndoGivesThePreEditSnapshot)
{
    const snapshot::Scene before = snapshots();
    movePin();
    snapshots();
    m_session.undo();
    EXPECT_EQ(m_jumps, 1);
    EXPECT_EQ(m_session.snapshots().size(), 0U);
    const snapshot::Scene undone = snapshots();
    ASSERT_EQ(undone.bodies.size(), before.bodies.size());
    for (std::size_t i = 0; i < undone.bodies.size(); ++i) {
        EXPECT_EQ(undone.bodies[i]->mesh->vertices, before.bodies[i]->mesh->vertices);
        EXPECT_EQ(undone.bodies[i]->mesh->triangles, before.bodies[i]->mesh->triangles);
    }
}

TEST_F(DesignSessionTest, RedoDropsTheSnapshots)
{
    movePin();
    m_session.undo();
    snapshots();
    m_session.redo();
    EXPECT_EQ(m_jumps, 2);
    EXPECT_EQ(m_session.snapshots().size(), 0U);
}

TEST_F(DesignSessionTest, TimelineChangesDropTheSnapshots)
{
    snapshots();
    m_session.edit(QStringLiteral("Roll Back"), [](core::Document& document) { document.setMarker(1); });
    EXPECT_EQ(m_jumps, 1);
    snapshots();
    m_session.edit(QStringLiteral("Roll Forward"),
                   [](core::Document& document) { document.setMarker(document.features().size()); });
    EXPECT_EQ(m_jumps, 2);
    m_session.edit(QStringLiteral("Suppress"),
                   [this](core::Document& document) { document.find(m_pin)->suppressed = true; });
    EXPECT_EQ(m_jumps, 3);
    EXPECT_EQ(m_session.snapshots().size(), 0U);
}

TEST_F(DesignSessionTest, AVisibilityChangeMarksTheDesignUnsavedWithoutAnUndoStep)
{
    core::FeatureId sketch = 0;
    core::FeatureId plane = 0;
    m_session.edit(QStringLiteral("Sketch"), [&](core::Document& document) {
        sketch = document.add(core::SketchFeature{});
        plane = document.add(core::PlaneFeature{});
    });
    movePin();
    m_session.undo();
    int fileStates = 0;
    QObject::connect(&m_session, &DesignSession::fileStateChanged, [&fileStates] { ++fileStates; });
    const std::vector<std::function<void(bool)>> changes{
        [this](bool changed) { m_session.setOriginVisible(changed); },
        [this, plane](bool changed) { m_session.setVisible(plane, !changed); },
        [this, sketch](bool changed) { m_session.setVisible(sketch, !changed); },
        [this](bool changed) { m_session.setBodyVisible({m_pin, 0}, !changed); },
    };
    for (std::size_t i = 0; i < changes.size(); ++i) {
        SCOPED_TRACE(i);
        m_session.markSaved("part.k137");
        fileStates = 0;
        changes[i](false);
        EXPECT_FALSE(m_session.isDirty()) << "Setting the current state changes nothing";
        changes[i](true);
        EXPECT_TRUE(m_session.isDirty());
        EXPECT_EQ(fileStates, 1);
        changes[i](false);
        EXPECT_TRUE(m_session.isDirty());
        EXPECT_EQ(fileStates, 2) << "Autosave hears of every change";
        EXPECT_EQ(m_session.undoLabel(), QStringLiteral("Sketch"));
        EXPECT_EQ(m_session.redoLabel(), QStringLiteral("Move"));
    }
}

TEST_F(DesignSessionTest, UndoRedoAndRestoreKeepVisibility)
{
    const core::Document earlier = m_session.document();
    movePin();
    m_session.markSaved("part.k137");
    m_session.setOriginVisible(true);
    m_session.setBodyVisible({m_pin, 0}, false);
    const auto expectKept = [this](const char* step) {
        EXPECT_TRUE(m_session.isOriginVisible()) << step;
        EXPECT_FALSE(m_session.isBodyVisible({m_pin, 0})) << step;
        EXPECT_TRUE(m_session.isDirty()) << step;
    };
    m_session.undo();
    expectKept("undo");
    m_session.redo();
    expectKept("redo to the saved features");
    m_session.edit(QStringLiteral("Restore"), [&earlier](core::Document& document) { document = earlier; });
    expectKept("restore");
    m_session.undo();
    expectKept("undo of the restore");
}

TEST_F(DesignSessionTest, UndoBackToTheSaveIsSavedAgain)
{
    m_session.markSaved("part.k137");
    movePin();
    movePin();
    m_session.undo();
    EXPECT_TRUE(m_session.isDirty());
    m_session.undo();
    EXPECT_FALSE(m_session.isDirty());
    m_session.redo();
    EXPECT_TRUE(m_session.isDirty());

    m_session.markSaved("part.k137");
    m_session.undo();
    EXPECT_TRUE(m_session.isDirty()) << "Undo behind the save differs from the file";
    m_session.redo();
    EXPECT_FALSE(m_session.isDirty());
    m_session.undo();
    movePin();
    EXPECT_TRUE(m_session.isDirty()) << "Another edit took the place of the saved one";
    m_session.undo();
    EXPECT_TRUE(m_session.isDirty());

    m_session.markSaved("part.k137");
    movePin();
    m_session.setOriginVisible(true);
    m_session.undo();
    EXPECT_TRUE(m_session.isDirty()) << "Undo keeps visibility, so the file still differs";
}

TEST_F(DesignSessionTest, AnEditThatFailsToDrawIsStillAutosaved)
{
    const auto draw = QObject::connect(&m_session, &DesignSession::changed,
                                       [] { throw std::runtime_error("The graphics card is gone"); });
    const auto drawBodies = QObject::connect(&m_session, &DesignSession::bodiesVisibilityChanged,
                                             [] { throw std::runtime_error("The graphics card is gone"); });
    int told = 0;
    QObject::connect(&m_session, &DesignSession::fileStateChanged, [&] { told += m_session.isDirty() ? 1 : 0; });
    EXPECT_THROW(movePin(), std::runtime_error);
    EXPECT_EQ(told, 1) << "edit";
    EXPECT_THROW(m_session.undo(), std::runtime_error);
    EXPECT_EQ(told, 2) << "undo";
    EXPECT_THROW(m_session.redo(), std::runtime_error);
    EXPECT_EQ(told, 3) << "redo";
    m_session.markSaved("part.k137");
    EXPECT_THROW(m_session.setBodyVisible({m_pin, 0}, false), std::runtime_error);
    EXPECT_TRUE(m_session.isDirty()) << "visibility";
    EXPECT_EQ(told, 4) << "visibility";
    QObject::disconnect(draw);
    QObject::disconnect(drawBodies);
}

TEST_F(DesignSessionTest, ARecoveredDesignStaysUnsavedThroughUndo)
{
    LoadedDesign design;
    design.document = m_session.document();
    LoadProgress progress;
    prepareDesign(design, progress);
    m_session.adopt(design, true);
    movePin();
    m_session.undo();
    EXPECT_TRUE(m_session.isDirty());
}

TEST_F(DesignSessionTest, AnItemThatTakesAnUndoneIdStartsVisible)
{
    core::FeatureId first = 0;
    core::FeatureId second = 0;
    m_session.edit(QStringLiteral("Plane"),
                   [&first](core::Document& document) { first = document.add(core::PlaneFeature{}); });
    m_session.setVisible(first, false);
    m_session.undo();
    m_session.redo();
    EXPECT_FALSE(m_session.isVisible(first));
    m_session.undo();
    m_session.edit(QStringLiteral("Plane"),
                   [&second](core::Document& document) { second = document.add(core::PlaneFeature{}); });
    ASSERT_EQ(second, first);
    EXPECT_TRUE(m_session.isVisible(second));
}

TEST_F(DesignSessionTest, ABodyThatTakesAnUndoneNumberStartsVisible)
{
    core::FeatureId copies = 0;
    m_session.edit(QStringLiteral("Copy"), [&](core::Document& document) {
        core::MoveFeature move;
        move.bodies = {{m_pin, 0}};
        move.copy = true;
        copies = document.add(std::move(move));
    });
    const auto copyBox = [&] {
        m_session.edit(QStringLiteral("Copy Box"), [&](core::Document& document) {
            std::get<core::MoveFeature>(document.find(copies)->data).bodies.add({m_pin - 1, 0});
        });
        ASSERT_NE(m_session.model().body({copies, 1}), nullptr);
    };
    copyBox();
    m_session.setBodiesVisible({{copies, 0}, {copies, 1}}, false);
    m_session.undo();
    m_session.redo();
    EXPECT_FALSE(m_session.isBodyVisible({copies, 1}));
    m_session.undo();
    copyBox();
    EXPECT_TRUE(m_session.isBodyVisible({copies, 1}));
    EXPECT_FALSE(m_session.isBodyVisible({copies, 0}));
}

TEST_F(DesignSessionTest, ADesignStartsFromItsOwnVisibility)
{
    core::ShapeStore shapes;
    nlohmann::json root = nlohmann::json::parse(core::toJson(m_session.document(), shapes));
    root["visibility"] = {{"origin", true}, {"hidden_bodies", {{m_pin, 0}}}};
    LoadedDesign design;
    design.document = core::fromJson(root.dump(), shapes);
    LoadProgress progress;
    prepareDesign(design, progress);

    std::vector<std::pair<bool, bool>> shown;
    QObject::connect(&m_session, &DesignSession::changed, [this, &shown] {
        shown.emplace_back(m_session.isOriginVisible(), m_session.isBodyVisible({m_pin, 0}));
    });
    m_session.adopt(design, false);
    EXPECT_FALSE(m_session.isDirty());
    m_session.reset(core::Document{}, {});
    EXPECT_FALSE(m_session.isDirty());
    EXPECT_EQ(shown, (std::vector<std::pair<bool, bool>>{{true, false}, {false, true}}));
}

TEST(DesignSessionProfiles, AnOlderPickGainsCurvesAtTheNextEdit)
{
    core::Document older;
    core::SketchFeature circle;
    const sketch::Id center = circle.sketch.addPoint({0, 0});
    const sketch::Id outline = circle.sketch.addCircle(center, 2.0);
    const core::FeatureId sketch = older.add(std::move(circle));
    core::ExtrudeFeature pad;
    pad.profiles = {sketch, {{{0, 0}}}};
    const core::FeatureId extrude = older.add(std::move(pad));
    DesignSession session;
    session.reset(std::move(older), {});
    const auto curves = [&] {
        return std::get<core::ExtrudeFeature>(session.document().find(extrude)->data).profiles.seeds.front().curves;
    };
    EXPECT_TRUE(curves().empty());
    EXPECT_FALSE(session.isDirty());

    session.edit(QStringLiteral("Move Circle"), [&](core::Document& document) {
        std::get<core::SketchFeature>(document.find(sketch)->data).sketch.point(center)->pos = {30, 0};
    });
    EXPECT_EQ(curves(), std::vector<sketch::Id>{outline});
    EXPECT_EQ(session.model().status.at(extrude).health, core::FeatureHealth::Ok);

    session.undo();
    EXPECT_TRUE(curves().empty());
    EXPECT_EQ(session.model().status.at(extrude).health, core::FeatureHealth::Ok);
    session.redo();
    EXPECT_EQ(curves(), std::vector<sketch::Id>{outline});
    EXPECT_EQ(session.model().status.at(extrude).health, core::FeatureHealth::Ok);
}

TEST(DesignSessionProfiles, AnOlderListGainsNumbersAtTheNextEdit)
{
    core::Document older;
    core::SketchFeature circles;
    std::vector<core::ProfilePick> picks;
    for (const double x : {0.0, 10.0, 20.0}) {
        circles.sketch.addCircle(circles.sketch.addPoint({x, 0}), 2.0);
        picks.emplace_back(sketch::Vec2{x, 0});
    }
    core::ExtrudeFeature pad;
    pad.profiles = {older.add(std::move(circles)), core::PickList<core::ProfilePick>::withoutNumbers(picks)};
    const core::FeatureId extrude = older.add(std::move(pad));
    DesignSession session;
    session.reset(std::move(older), {});
    const auto numbers = [&] {
        return std::get<core::ExtrudeFeature>(session.document().find(extrude)->data).profiles.seeds.numbers();
    };
    EXPECT_TRUE(numbers().empty());
    EXPECT_FALSE(session.isDirty());

    session.edit(QStringLiteral("Remove First"), [&](core::Document& document) {
        std::get<core::ExtrudeFeature>(document.find(extrude)->data).profiles.seeds.eraseAt(0);
    });
    EXPECT_EQ(numbers(), (std::vector<int>{1, 2}));
    session.undo();
    EXPECT_TRUE(numbers().empty());
    EXPECT_FALSE(session.isDirty());
    session.redo();
    EXPECT_EQ(numbers(), (std::vector<int>{1, 2}));
}

TEST(DesignSessionReferences, AnOlderReferenceGainsNamesAtTheNextEdit)
{
    core::ShapeStore shapes;
    core::Document older;
    core::SketchFeature circle;
    circle.sketch.addCircle(circle.sketch.addPoint({0, 0}), 5.0);
    core::ExtrudeFeature pad;
    pad.profiles = {older.add(std::move(circle)), {{{0, 0}}}};
    older.add(std::move(pad));
    const core::FeatureId pull = older.add(core::OffsetFaceFeature{{gp_Pnt(0, 0, 10)}, 2.0});
    const std::string saved = core::toJson(older, shapes);
    DesignSession session;
    session.reset(std::move(older), {});
    EXPECT_EQ(core::toJson(session.document(), shapes), saved) << "Opening alone writes the old form back";

    session.edit(QStringLiteral("Pull"), [&](core::Document& document) {
        std::get<core::OffsetFaceFeature>(document.find(pull)->data).distance = 3.0;
    });
    const core::TopoRef& ref = std::get<core::OffsetFaceFeature>(session.document().find(pull)->data).faces.at(0);
    EXPECT_EQ(ref.faces, std::vector<core::FaceKey>{{"F2/p0/end"}});
    session.undo();
    EXPECT_EQ(core::toJson(session.document(), shapes), saved);
}

TEST(DesignSessionSketches, ASketchStaysAtItsLastPlaceWhenItsFaceGoes)
{
    DesignSession session;
    core::FeatureId block = 0;
    core::FeatureId sketch = 0;
    session.edit(QStringLiteral("Block"), [&block](core::Document& document) {
        core::SketchFeature circle;
        circle.sketch.addCircle(circle.sketch.addPoint({0, 0}), 5.0);
        core::ExtrudeFeature pad;
        pad.profiles = {document.add(std::move(circle)), {{{0, 0}}}};
        pad.distance = 10.0;
        block = document.add(std::move(pad));
    });
    session.edit(QStringLiteral("Sketch"), [&](core::Document& document) {
        const core::Body& body = session.model().bodies.front();
        const gp_Pnt top(0.0, 0.0, 10.0);
        const std::optional<TopoDS_Face> face = geometry::findFace(body.shape, top, 1e-6);
        ASSERT_TRUE(face.has_value());
        core::SketchFeature onTop;
        onTop.plane = *geometry::planarFrame(*face);
        onTop.face = core::faceRef(body, *face, top);
        sketch = document.add(std::move(onTop));
    });
    const auto height = [&] { return session.model().sketches.at(sketch).plane.Location().Z(); };
    session.edit(QStringLiteral("Grow"), [&](core::Document& document) {
        std::get<core::ExtrudeFeature>(document.find(block)->data).distance = 25.0;
    });
    ASSERT_NEAR(height(), 25.0, kTolerance);

    session.edit(QStringLiteral("Suppress"),
                 [&](core::Document& document) { document.find(block)->suppressed = true; });
    EXPECT_EQ(session.model().status.at(sketch).health, core::FeatureHealth::Warning);
    EXPECT_NEAR(height(), 25.0, kTolerance);
    session.edit(QStringLiteral("Rename"), [&](core::Document& document) { document.find(sketch)->name = "Lid"; });
    EXPECT_NEAR(height(), 25.0, kTolerance) << "Place holds through edits without the face";

    session.undo();
    session.undo();
    session.undo();
    EXPECT_NEAR(height(), 10.0, kTolerance);
}

TEST(DesignSessionTimeline, AnEditWhileRolledBackBuildsNothingBehindTheMarker)
{
    core::Document document;
    document.add(core::ImportFeature{"box.step", {{"Box", geometry::makeBox(10.0, 10.0, 10.0)}}});
    core::TopoRef gone(gp_Pnt(0, 0, 0));
    gone.faces = {{"F99/end/p1"}};
    gone.kind = "plane";
    const core::FeatureId pull = document.add(core::OffsetFaceFeature{{gone}, 2.0}, "Gone");
    int builds = 0;
    const auto count = [&](const spdlog::details::log_msg& line) {
        const std::string_view text(line.payload.data(), line.payload.size());
        builds += text.starts_with("Gone (") && text.find("failed") != std::string_view::npos ? 1 : 0;
    };
    spdlog::logger& core = log::channel(log::Channel::Core);
    const log::Level level = core.level();
    core.set_level(log::Level::debug);
    core.sinks().push_back(std::make_shared<spdlog::sinks::callback_sink_mt>(count));
    const auto buildsOf = [&](const std::function<void()>& change) {
        builds = 0;
        change();
        return builds;
    };

    DesignSession session;
    const auto moveMarker = [&](std::size_t to) {
        session.edit(QStringLiteral("Marker"), [to](core::Document& d) { d.setMarker(to); });
    };
    const auto rename = [&] { session.edit(QStringLiteral("Rename"), [](core::Document& d) { d.takeBodyName(); }); };
    EXPECT_EQ(buildsOf([&] { session.reset(document, {}); }), 1);
    EXPECT_EQ(buildsOf(rename), 1);
    const std::size_t end = document.features().size();
    EXPECT_EQ(buildsOf([&] { moveMarker(end - 1); }), 0);
    EXPECT_EQ(buildsOf(rename), 0);
    EXPECT_EQ(session.model().status.at(pull).health, core::FeatureHealth::RolledBack);
    EXPECT_EQ(buildsOf([&] { moveMarker(end); }), 1);
    core.sinks().pop_back();
    core.set_level(level);
}

TEST(DesignSessionParameters, OneEditIsOneUndoStep)
{
    DesignSession session;
    core::FeatureId extrude = 0;
    ASSERT_FALSE(session.tryEdit(QStringLiteral("Add w"), [&extrude](core::Document& document) {
        extrude = document.add(core::ExtrudeFeature{});
        if (std::optional<core::ExpressionError> error = core::addParameter(document, "w", "40 mm")) {
            return error;
        }
        return core::setFieldExpression(document, {extrude, "distance"}, "w * 2");
    }));
    const auto distance = [&] {
        return std::get<core::ExtrudeFeature>(session.document().find(extrude)->data).distance;
    };
    EXPECT_NEAR(distance(), 80.0, kTolerance);

    ASSERT_FALSE(session.tryEdit(QStringLiteral("Edit w"), [](core::Document& document) {
        return core::setParameterExpression(document, "w", "25 mm");
    }));
    EXPECT_NEAR(distance(), 50.0, kTolerance);
    EXPECT_TRUE(session.tryEdit(QStringLiteral("Edit w"), [](core::Document& document) {
        return core::setParameterExpression(document, "w", "0 mm");
    }));
    EXPECT_EQ(session.undoLabel(), QStringLiteral("Edit w"));

    session.undo();
    EXPECT_EQ(session.document().parameters().front().expression, "40 mm");
    EXPECT_NEAR(distance(), 80.0, kTolerance);
    EXPECT_EQ(session.undoLabel(), QStringLiteral("Add w"));
    session.redo();
    EXPECT_EQ(session.document().parameters().front().expression, "25 mm");
    EXPECT_NEAR(distance(), 50.0, kTolerance);
    EXPECT_FALSE(session.canRedo());
}

} // namespace
} // namespace kalve137::app
