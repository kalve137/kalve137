// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/feature/feature_panel.h"
#include "app/session/design_session.h"
#include "app/session/step_import.h"
#include "app/shell/main_window.h"
#include "app/view/camera_commands.h"
#include "camera/camera.h"
#include "core/references.h"
#include "core/serialization.h"
#include "core/shape_store.h"
#include "geometry/exchange.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "scenario.h"
#include "ui_test.h"

#include <gtest/gtest.h>

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QComboBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStatusBar>
#include <QTest>
#include <QTextBrowser>

#include <algorithm>
#include <cstdio>
#include <format>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

namespace kalve137::uitest {
namespace {

constexpr double kTolerance = 1e-3;
constexpr int kPreviewWaitMs = 50;
const gp_Pnt kTopFrontEdge(0, -kBlockDepth / 2, kBlockHeight);
const gp_Pnt kTopFace(5, 3, kBlockHeight);

class FeatureTest : public UiTest {
protected:
    void SetUp() override
    {
        UiTest::SetUp();
        block(*ui);
        ASSERT_NEAR(volume(*ui), kBlockVolume, kTolerance) << ui->state().dump(2);
    }

    void expectHealthy()
    {
        const nlohmann::json state = ui->state();
        for (const nlohmann::json& feature : state["features"]) {
            EXPECT_EQ(feature["health"], "ok") << feature.dump();
        }
    }
};

TEST_F(FeatureTest, FilletsAnEdge)
{
    ui->trigger("Fillet");
    ui->click(kTopFrontEdge);
    ui->save("fillet picked");
    ui->fill("Radius", "2");
    ui->save("fillet");
    const double removed = (4.0 - std::numbers::pi) * kBlockWidth;
    EXPECT_NEAR(volume(*ui), kBlockVolume - removed, kTolerance) << ui->state().dump(2);
    EXPECT_EQ(faces(*ui), 7);
    expectHealthy();
}

TEST_F(FeatureTest, KeysInARowPreviewOnceAndEnterTakesWhatIsTyped)
{
    if (ui->viewport() == nullptr) {
        GTEST_SKIP() << "Typing is the same in both views";
    }
    int previews = 0;
    QObject::connect(ui->window().findChild<app::FeaturePanel*>(), &app::FeaturePanel::previewed, &ui->window(),
                     [&previews] { ++previews; });
    for (const bool atArrow : {false, true}) {
        SCOPED_TRACE(atArrow ? "box at the arrow" : "box in the panel");
        ui->trigger("Fillet");
        ui->click(kTopFrontEdge);
        ui->settle(kPreviewWaitMs);
        auto* box = qobject_cast<QLineEdit*>(atArrow ? ui->focused() : ui->field("Radius"));
        ASSERT_NE(box, nullptr);
        EXPECT_EQ(box->objectName() == "canvasInput", atArrow);
        box->setFocus();
        ui->settle(kPreviewWaitMs);
        box->selectAll();
        previews = 0;
        QTest::keyClicks(box, "25");
        EXPECT_EQ(previews, 0) << "A key previews at once";
        EXPECT_TRUE(QTest::qWaitFor([&previews] { return previews > 0; }));
        ui->settle(kPreviewWaitMs);
        EXPECT_EQ(previews, 1);
        EXPECT_FALSE(ui->button("OK")->isEnabled()) << "Radius is larger than the block";

        box->selectAll();
        previews = 0;
        QTest::keyClicks(box, "2");
        QTest::keyClick(box, Qt::Key_Return);
        EXPECT_EQ(previews, 1) << "Enter decides on a preview of what is typed";
        EXPECT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
        EXPECT_NEAR(volume(*ui), kBlockVolume - ((4.0 - std::numbers::pi) * kBlockWidth), kTolerance);
        ui->trigger("Undo");
    }
}

TEST_F(FeatureTest, FilletsTwoSetsWithTheirOwnRadius)
{
    ui->trigger("Fillet");
    ui->click(kTopFrontEdge);
    ui->fill("Radius", "2", false);
    ui->pressButton("Add set");
    ASSERT_NE(ui->field("Set"), nullptr) << "set chooser shows once there are two sets";
    ui->click(gp_Pnt(0, kBlockDepth / 2, kBlockHeight));
    ui->save("second set");
    ui->fill("Radius", "3");
    ui->save("fillet sets");
    ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    const double corner = 1.0 - std::numbers::pi / 4.0;
    EXPECT_NEAR(volume(*ui), kBlockVolume - corner * kBlockWidth * (4.0 + 9.0), kTolerance) << ui->state().dump(2);
    EXPECT_EQ(faces(*ui), 8);
    expectHealthy();
}

TEST_F(FeatureTest, CutsThroughAll)
{
    sketchRectangle(*ui, core::OriginPlane::XY, gp_Pnt(-5, -5, 0), gp_Pnt(5, 5, 0));
    ui->trigger("Extrude");
    ui->choose("End", "All");
    ui->choose("Operation", "Cut");
    ui->save("cut through all");
    ui->pressButton("OK");
    ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    EXPECT_NEAR(volume(*ui), kBlockVolume - 100.0 * kBlockHeight, kTolerance) << ui->state().dump(2);
    expectHealthy();
}

TEST_F(FeatureTest, ExtrudesUpToAFaceWithATaper)
{
    sketchRectangle(*ui, core::OriginPlane::XY, gp_Pnt(24, -5, 0), gp_Pnt(34, 5, 0));
    ui->trigger("Extrude");
    ui->choose("End", "To object");
    ui->click(kTopFace);
    ui->save("up to the top face");
    ui->fill("Taper", "5");
    ui->save("tapered");
    ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    const double top = 10.0 - 2.0 * kBlockHeight * std::tan(5.0 * std::numbers::pi / 180.0);
    EXPECT_NEAR(volume(*ui, 1), kBlockHeight / 3.0 * (100.0 + top * top + 10.0 * top), kTolerance)
        << ui->state().dump(2);
    expectHealthy();
}

TEST_F(FeatureTest, ChamfersAnEdge)
{
    ui->trigger("Chamfer");
    ui->click(kTopFrontEdge);
    ui->fill("Distance", "2");
    ui->save("chamfer");
    EXPECT_NEAR(volume(*ui), kBlockVolume - 2.0 * kBlockWidth, kTolerance) << ui->state().dump(2);
    EXPECT_EQ(faces(*ui), 7);
    expectHealthy();
}

TEST_F(FeatureTest, ShellsOpenAtTheTop)
{
    ui->trigger("Shell");
    ui->click(kTopFace);
    ui->save("shell picked");
    ui->fill("Thickness", "2");
    ui->save("shell");
    const double inside = (kBlockWidth - 4) * (kBlockDepth - 4) * (kBlockHeight - 2);
    EXPECT_NEAR(volume(*ui), kBlockVolume - inside, kTolerance) << ui->state().dump(2);
    expectHealthy();
}

TEST_F(FeatureTest, PressPullsTheTopFace)
{
    ui->trigger("Press Pull");
    ui->click(kTopFace);
    ui->save("press pull picked");
    ui->fill("Distance", "5");
    ui->save("press pull");
    EXPECT_NEAR(volume(*ui), kBlockWidth * kBlockDepth * (kBlockHeight + 5), kTolerance) << ui->state().dump(2);
    expectHealthy();
}

TEST_F(FeatureTest, DrillsAHoleInTheTopFace)
{
    ui->trigger("Hole");
    ui->click(gp_Pnt(0, 0, kBlockHeight));
    ui->save("hole picked");
    ui->fill("Diameter", "6", false);
    ui->fill("Depth", "8");
    ui->save("hole");
    EXPECT_LT(volume(*ui), kBlockVolume - std::numbers::pi * 9.0 * 8.0 + kTolerance) << ui->state().dump(2);
    EXPECT_GT(faces(*ui), 6);
    expectHealthy();
}

constexpr double kSkinSide = 16.0;
const gp_Pnt kSkinTop(40, 0, kSkinSide);
const gp_Pnt kSkinEdge(40, -kSkinSide / 2, kSkinSide);
const QString kSurfaceRefusal =
    QStringLiteral("Pick a solid body. This one is made of surfaces, which this tool can't change");

TopoDS_Shape skinAt(const gp_Pnt& corner, double width, double depth, double height)
{
    gp_Trsf move;
    move.SetTranslation(gp_Vec(gp_Pnt(), corner));
    return TopExp_Explorer(geometry::makeBox(width, depth, height), TopAbs_SHELL)
        .Current()
        .Moved(TopLoc_Location(move));
}

void addSkin(UiDriver& ui, const TopoDS_Shape& skin)
{
    ui.window().addImport("skin.step", {.parts = {{"Skin", skin, std::nullopt}}, .meshes = {}, .surfaceParts = 1});
    homeView(ui);
}

TEST_F(FeatureTest, ASurfaceBodyIsRefusedByFilletAndTakenByMove)
{
    addSkin(*ui, skinAt(gp_Pnt(40 - kSkinSide / 2, -kSkinSide / 2, 0), kSkinSide, kSkinSide, kSkinSide));
    ASSERT_EQ(ui->state()["bodies"].size(), 2U) << ui->state().dump(2);
    const std::size_t features = ui->document().features().size();
    struct Refused {
        const char* command;
        gp_Pnt at;
    };
    for (const auto& [command, at] :
         {Refused{"Fillet", kSkinEdge}, Refused{"Chamfer", kSkinEdge}, Refused{"Shell", kSkinTop},
          Refused{"Press Pull", kSkinTop}, Refused{"Press Pull", kSkinEdge}, Refused{"Pattern", kSkinTop},
          Refused{"Hole", kSkinTop}}) {
        SCOPED_TRACE(command);
        ui->trigger(command);
        ui->click(at);
        EXPECT_EQ(ui->statusText(), kSurfaceRefusal);
        EXPECT_TRUE(ui->state()["featurePanel"]) << "a refused pick keeps the tool open";
        ui->save(std::string("refused by ") + command);
        ui->key(Qt::Key_Escape);
        ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    }
    EXPECT_EQ(ui->document().features().size(), features);

    ui->trigger("Fillet");
    ui->window().statusBar()->clearMessage();
    const QPointF corner(10, 10);
    ui->drag(corner, QPointF(ui->canvas()->width() - 10, ui->canvas()->height() - 10));
    EXPECT_TRUE(ui->selectionText().startsWith("9 Edges")) << ui->selectionText().toStdString();
    EXPECT_NE(ui->statusText(), kSurfaceRefusal) << "a box selection skips surfaces quietly";
    ui->key(Qt::Key_Escape);

    ui->trigger("Move");
    ui->click(kSkinTop);
    ui->fill("Z distance", "5");
    ui->save("moved skin");
    ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    EXPECT_EQ(ui->document().features().size(), features + 1);
    EXPECT_NEAR(geometry::areaCentroid(ui->session().model().bodies[1].shape).Z(), kSkinSide / 2 + 5.0, kTolerance);
    EXPECT_NEAR(volume(*ui), kBlockVolume, kTolerance);
    expectHealthy();
}

TEST_F(FeatureTest, PropertiesGiveASurfaceBodyNoVolume)
{
    addSkin(*ui, skinAt(gp_Pnt(40 - kSkinSide / 2, -kSkinSide / 2, 0), kSkinSide, kSkinSide, kSkinSide));
    QString text;
    answerDialog([&text](QWidget& widget) {
        text = widget.findChild<QTextBrowser*>()->toPlainText();
        widget.close();
    });
    ui->trigger("Properties...");
    const QString volumeRow = QStringLiteral("%1 mm³").arg(kBlockVolume, 0, 'f', 2);
    EXPECT_EQ(text.count("Surface area"), 3) << text.toStdString();
    EXPECT_EQ(text.count("Volume"), 2) << text.toStdString();
    EXPECT_EQ(text.count("Center of mass"), 2) << text.toStdString();
    EXPECT_EQ(text.count(volumeRow), 2) << "the total leaves the surface out\n" << text.toStdString();
}

TEST_F(FeatureTest, ASurfaceOnASolidLeavesItsFacesAndEdgesPickable)
{
    ui->session().reset({}, {});
    const gp_Pnt corner(-kBlockWidth / 2, -kBlockDepth / 2, 0);
    const TopoDS_Shape skin = skinAt(corner, kBlockWidth, kBlockDepth, kBlockHeight);
    gp_Trsf move;
    move.SetTranslation(gp_Vec(gp_Pnt(), corner));
    const TopoDS_Shape solid = geometry::makeBox(kBlockWidth, kBlockDepth, kBlockHeight).Moved(TopLoc_Location(move));
    ui->window().addImport(
        "coated.step",
        {.parts = {{"Skin", skin, std::nullopt}, {"Block", solid, std::nullopt}}, .meshes = {}, .surfaceParts = 1});
    homeView(*ui);
    ui->session().setBodyVisible(ui->session().model().bodies[0].key(), false);
    ui->settle();

    const auto pick = [this](const char* command, const gp_Pnt& at, const QString& field, const QString& value) {
        SCOPED_TRACE(command);
        ui->trigger(command);
        ui->click(at);
        ui->fill(field, value);
        ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
        expectHealthy();
        EXPECT_LT(volume(*ui, 1), kBlockVolume - 1.0);
        ui->trigger("Undo");
        EXPECT_NEAR(volume(*ui, 1), kBlockVolume, kTolerance);
    };
    pick("Fillet", kTopFrontEdge, "Radius", "2");
    pick("Shell", kTopFace, "Thickness", "2");
    pick("Hole", gp_Pnt(0, 0, kBlockHeight), "Depth", "8");
}

void lookFromBelow(UiDriver& ui)
{
    ui.moveCamera([](camera::Camera& camera) {
        EXPECT_TRUE(camera.setEyeAndCenter({60.0, -200.0, -150.0}, {5.0, 0.0, 10.0}));
        EXPECT_TRUE(camera.setUp({0.0, 0.0, 1.0}));
        EXPECT_TRUE(camera.setScale(90.0));
    });
}

TEST_F(FeatureTest, APickOnTouchingBodiesStaysOnTheBodyThatWasClicked)
{
    constexpr std::size_t kLower = 0;
    constexpr std::size_t kUpper = 1;
    core::Document stack;
    const auto slab = [](double x, double width, double z) {
        return BRepPrimAPI_MakeBox(gp_Pnt(x, -10, z), width, 20.0, 10.0).Shape();
    };
    stack.add(core::ImportFeature{"stack.step", {{"Lower", slab(-10, 20, 0)}, {"Upper", slab(-20, 40, 10)}}});
    core::SketchFeature post;
    const auto a = post.sketch.addPoint({30, -5});
    const auto b = post.sketch.addPoint({40, -5});
    const auto c = post.sketch.addPoint({35, 5});
    post.sketch.addLine(a, b);
    post.sketch.addLine(b, c);
    post.sketch.addLine(c, a);
    stack.add(std::move(post));
    ui->session().reset(std::move(stack), {});
    ui->settle();
    lookFromBelow(*ui);
    const double lower = volume(*ui, kLower);
    const double upper = volume(*ui, kUpper);
    const auto expectUpperChanged = [&] {
        ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
        EXPECT_NEAR(volume(*ui, kLower), lower, kTolerance);
        EXPECT_LT(volume(*ui, kUpper), upper - 1.0);
        expectHealthy();
        ui->trigger("Undo");
        EXPECT_NEAR(volume(*ui, kUpper), upper, kTolerance);
    };
    for (const bool hidden : {false, true}) {
        SCOPED_TRACE(hidden ? "lower hidden" : "both shown");
        ui->session().setBodyVisible(ui->session().model().bodies[kLower].key(), !hidden);
        ui->settle();
        ui->trigger("Fillet");
        ui->click(gp_Pnt(15, -10, 10));
        ui->save(hidden ? "edge with lower hidden" : "edge");
        ui->fill("Radius", "2");
        expectUpperChanged();

        const gp_Pnt under(hidden ? 0 : 16, -4, 10);
        ui->trigger("Hole");
        ui->click(under);
        ui->fill("Depth", "5");
        const auto holes = std::get<core::HoleFeature>(ui->document().features().back().data).facePoints;
        ASSERT_EQ(holes.size(), 1U);
        EXPECT_LT(volume(*ui, kUpper), upper - 90.0);
        ui->trigger("Undo");
        const std::optional<core::FaceHit> drilled = core::resolveFace(ui->session().model().bodies, holes.front());
        ASSERT_TRUE(drilled.has_value());
        EXPECT_EQ(drilled->body, kUpper);
        if (ui->viewport() == nullptr) {
            continue;
        }

        ui->trigger("Extrude");
        ui->choose("End", "To object");
        ui->click(under);
        ui->pressButton("OK");
        ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
        const auto& data = std::get<core::ExtrudeFeature>(ui->document().features().back().data);
        ASSERT_TRUE(data.toFace.has_value());
        const std::optional<core::FaceHit> hit = core::resolveFace(ui->session().model().bodies, *data.toFace);
        ASSERT_TRUE(hit.has_value());
        EXPECT_EQ(hit->body, kUpper);
        ui->trigger("Undo");
    }
}

TEST_F(FeatureTest, AColorLandsOnTheSolidUnderASurface)
{
    constexpr std::size_t kSheet = 0;
    constexpr std::size_t kSolid = 1;
    ui->session().reset({}, {});
    const gp_Pln top(gp_Pnt(0, 0, kBlockHeight), gp::DZ());
    const TopoDS_Shape sheet = BRepBuilderAPI_MakeFace(top, -6, 6, -4, 4).Shape();
    const TopoDS_Shape solid =
        BRepPrimAPI_MakeBox(gp_Pnt(-kBlockWidth / 2, -kBlockDepth / 2, 0), kBlockWidth, kBlockDepth, kBlockHeight)
            .Shape();
    ui->window().addImport(
        "covered.step",
        {.parts = {{"Sheet", sheet, std::nullopt}, {"Solid", solid, std::nullopt}}, .meshes = {}, .surfaceParts = 1});
    homeView(*ui);
    const gp_Pnt besideTheSheet(14, 0, kBlockHeight);
    const auto choose = [this](const char* color) {
        for (QPushButton* swatch : ui->window().findChildren<QPushButton*>()) {
            if (swatch->toolTip() == QLatin1String(color) && swatch->isVisible()) {
                ui->click(swatch);
                return;
            }
        }
        ADD_FAILURE() << "No color " << color;
    };
    const auto expectSolidColored = [this](const char* when) {
        const std::vector<core::Body>& bodies = ui->session().model().bodies;
        ASSERT_EQ(bodies.size(), 2U) << when;
        EXPECT_TRUE(bodies[kSheet].faceColors.empty()) << when;
        ASSERT_EQ(bodies[kSolid].faceColors.size(), 1U) << when;
        const core::FeatureData& data = ui->document().features().back().data;
        const std::vector<std::pair<int, geometry::Color>> colored =
            bodies[kSolid].faceColors.toIndices(bodies[kSolid].shape);
        ASSERT_EQ(colored.size(), 1U) << when;
        EXPECT_EQ(colored.front().second, std::get<core::AppearanceFeature>(data).color) << when;
        expectHealthy();
    };
    ui->trigger("Appearance");
    ui->choose("Apply to", "Faces");
    ui->click(besideTheSheet);
    choose("Red");
    ui->save("preview");
    ui->pressButton("OK");
    ui->save("colored");
    expectSolidColored("after OK");

    core::ShapeStore shapes;
    ui->session().reset(core::fromJson(core::toJson(ui->document(), shapes), shapes), {});
    ui->settle();
    expectSolidColored("after save and load");

    ui->doubleClick(ui->timelineChip(ui->document().features().back().id));
    ui->pressButton("OK");
    EXPECT_FALSE(ui->session().isDirty()) << "Opening the feature changes nothing";
    ui->doubleClick(ui->timelineChip(ui->document().features().back().id));
    choose("Blue");
    ui->save("edit");
    ui->pressButton("OK");
    expectSolidColored("after an edit");
    ui->doubleClick(ui->timelineChip(ui->document().features().back().id));
    if (ui->viewport() != nullptr) {
        ui->click(besideTheSheet);
        EXPECT_FALSE(ui->button("OK")->isEnabled()) << "Same click takes the face out again";
    }
    ui->pressButton("Cancel");
}

TEST_F(FeatureTest, PanelTellsWhichHiddenBodiesChange)
{
    ui->session().edit(QStringLiteral("Import"), [](core::Document& document) {
        const auto post = [](double x) { return BRepPrimAPI_MakeBox(gp_Pnt(x, -5, 0), 4.0, 10.0, 15.0).Shape(); };
        document.add(core::ImportFeature{"posts.step", {{"Rail", post(22)}, {"Clip", post(28)}, {"Cap", post(34)}}});
    });
    homeView(*ui);
    sketchRectangle(*ui, core::OriginPlane::XY, gp_Pnt(15, -3, 0), gp_Pnt(42, 3, 0));
    ui->trigger("Extrude");
    const auto told = [this] {
        ui->settle(kPreviewWaitMs);
        for (const QLabel* label : ui->window().findChildren<QLabel*>("panelHint")) {
            if (label->isVisible()) {
                return label->text().toStdString();
            }
        }
        return std::string();
    };
    const std::vector<core::Body> bodies = ui->session().model().bodies;
    ASSERT_EQ(bodies.size(), 4U);
    ui->session().setBodyVisible(bodies[1].key(), false);
    ui->choose("Operation", "New Body");
    EXPECT_EQ(told(), "") << "New body leaves the others alone";
    ui->choose("Operation", "Cut");
    EXPECT_EQ(told(), "Also changes Rail, which is hidden");
    ui->save("cut through a hidden body");
    ui->choose("Operation", "Join");
    EXPECT_EQ(told(), "Also changes Rail, which is hidden") << "Join takes the hidden body in";
    ui->choose("Operation", "Cut");
    ui->session().setBodyVisible(bodies[2].key(), false);
    EXPECT_EQ(told(), "Also changes Rail and Clip, which are hidden");
    ui->session().setBodyVisible(bodies[3].key(), false);
    EXPECT_EQ(told(), "Also changes 3 hidden bodies");
    ui->session().setBodiesVisible({bodies[1].key(), bodies[2].key(), bodies[3].key()}, true);
    EXPECT_EQ(told(), "");
}

class OperationFeatureTest : public FeatureTest {
protected:
    void SetUp() override
    {
        FeatureTest::SetUp();
        ui->session().edit(QStringLiteral("Import"), [](core::Document& document) {
            const auto bar = [](double z) { return BRepPrimAPI_MakeBox(gp_Pnt(-5, -5, z), 39.0, 10.0, 4.0).Shape(); };
            document.add(core::ImportFeature{"bars.step", {{"Above", bar(30)}, {"Below", bar(-34)}}});
        });
        homeView(*ui);
        sketchRectangle(*ui, core::OriginPlane::XY, gp_Pnt(24, -5, 0), gp_Pnt(34, 5, 0));
    }

    void expectOperation(const char* operation, const char* error = "")
    {
        ui->settle(kPreviewWaitMs);
        EXPECT_EQ(qobject_cast<QComboBox*>(ui->field("Operation"))->currentText().toStdString(), operation);
        const auto* told = ui->window().findChild<QLabel*>("panelError");
        ASSERT_NE(told, nullptr);
        EXPECT_EQ(told->text().toStdString(), error);
    }

    core::ExtrudeFeature extrudeData() const
    {
        return std::get<core::ExtrudeFeature>(ui->document().features().back().data);
    }

    static constexpr const char* kMissed = "This join touches no body, so it is a body of its own";
};

TEST_F(OperationFeatureTest, FollowsWhatTheExtrudeTouches)
{
    ui->trigger("Extrude");
    expectOperation("New Body");
    ui->save("apart");
    ui->fill("Distance", "31", false);
    expectOperation("Join");
    ui->fill("Distance", "10", false);
    expectOperation("New Body");
    ui->pressButton("OK");
    ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    EXPECT_EQ(ui->session().model().bodies.size(), 4U);
    expectHealthy();
    const core::ExtrudeFeature byItself = extrudeData();
    EXPECT_EQ(byItself.operation, core::Operation::NewBody);

    ui->trigger("Undo");
    ui->trigger("Extrude");
    ui->choose("Operation", "Cut");
    ui->choose("Operation", "New Body");
    ui->fill("Distance", "10");
    EXPECT_TRUE(core::savesTheSame(byItself, extrudeData())) << "Same feature as one chosen by hand";
}

TEST_F(OperationFeatureTest, FollowsAHiddenBodyToo)
{
    ui->session().setBodyVisible(ui->session().model().bodies[1].key(), false);
    ui->trigger("Extrude");
    ui->fill("Distance", "31", false);
    expectOperation("Join");
    const QList<QLabel*> hints = ui->window().findChildren<QLabel*>("panelHint");
    EXPECT_TRUE(std::ranges::any_of(hints, [](const QLabel* hint) {
        return hint->isVisible() && hint->text() == QStringLiteral("Also changes Above, which is hidden");
    }));
}

TEST_F(OperationFeatureTest, EnterAtTheArrowTakesTheOperationOfTheTypedDistance)
{
    ui->trigger("Extrude");
    ASSERT_NE(ui->focused(), nullptr);
    ASSERT_EQ(ui->focused()->objectName(), "canvasInput");
    ui->enterValue(QStringLiteral("31"));
    ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    EXPECT_EQ(extrudeData().operation, core::Operation::Join);
    EXPECT_EQ(ui->session().model().bodies.size(), 3U);
}

TEST_F(OperationFeatureTest, AChoiceMadeByHandStays)
{
    ui->trigger("Extrude");
    ui->choose("Operation", "Join");
    expectOperation("Join", kMissed);
    ui->fill("Distance", "31", false);
    expectOperation("Join");
    ui->fill("Distance", "10", false);
    expectOperation("Join", kMissed);
    ui->choose("Operation", "New Body");
    ui->fill("Distance", "31", false);
    expectOperation("New Body");
    ui->pressButton("Cancel");

    ui->trigger("Extrude");
    ui->fill("Distance", "31", false);
    expectOperation("Join");
    ui->pressButton("Flip");
    ui->settle(kPreviewWaitMs);
    ui->fill("Distance", "10", false);
    EXPECT_EQ(qobject_cast<QComboBox*>(ui->field("Operation"))->currentText(), "Cut") << "Flip out of a join cuts";
    ui->pressButton("Flip");
    expectOperation("Join", kMissed);
}

TEST_F(OperationFeatureTest, ASymmetricExtrudeHasNoFlip)
{
    ui->trigger("Extrude");
    ui->fill("Distance", "62", false);
    expectOperation("Join");
    const QAbstractButton* flip = ui->button("Flip");
    ASSERT_NE(flip, nullptr);
    ui->choose("Extent", "Symmetric");
    EXPECT_FALSE(flip->isVisible());
    ui->save("symmetric");
    ui->fill("Distance", "-62", false);
    expectOperation("Join");
    ui->pressButton("OK");
    ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    EXPECT_EQ(extrudeData().extent, core::ExtrudeExtent::Symmetric);
    EXPECT_EQ(extrudeData().distance, 62.0);
    EXPECT_EQ(extrudeData().operation, core::Operation::Join);
}

TEST_F(OperationFeatureTest, ASymmetricExtrudeKeepsTheDirectionItHad)
{
    ui->trigger("Extrude");
    ui->choose("Operation", "New Body");
    ui->fill("Distance", "10");
    const core::FeatureId pad = ui->document().features().back().id;
    const auto edit = [&](const char* extent, bool flips) {
        ui->doubleClick(ui->timelineChip(pad));
        if (flips) {
            ui->choose("Extent", "One side");
            ui->pressButton("Flip");
        }
        ui->choose("Extent", extent);
        ui->settle(kPreviewWaitMs);
        ui->pressButton("OK");
        ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    };
    edit("Symmetric", true);
    EXPECT_EQ(extrudeData().extent, core::ExtrudeExtent::Symmetric);
    EXPECT_EQ(extrudeData().distance, 10.0) << "Flip on the way to Symmetric turns nothing around";
    edit("One side", true);
    EXPECT_EQ(extrudeData().distance, -10.0);
    edit("Symmetric", false);
    EXPECT_EQ(extrudeData().distance, -10.0);
    edit("One side", false);
    EXPECT_EQ(extrudeData().distance, -10.0) << "Back to the side it went to";
    ui->doubleClick(ui->timelineChip(pad));
    ui->choose("End", "All");
    const QAbstractButton* flip = ui->button("Flip");
    ASSERT_NE(flip, nullptr);
    ui->choose("Extent", "Two sides");
    EXPECT_FALSE(flip->isVisible()) << "All goes to both ends either way";
}

TEST_F(OperationFeatureTest, AnArrowThroughTheFaceCuts)
{
    ui->session().setBodyVisible(ui->session().model().bodies[1].key(), false);
    ui->trigger("Create Sketch");
    ui->click(gp_Pnt(-16, 6, kBlockHeight));
    ASSERT_NEAR(ui->session().sketchPlane(ui->document().features().back().id).Location().Z(), kBlockHeight,
                kTolerance);
    ui->trigger("Rectangle");
    ui->click(gp_Pnt(-5, -5, kBlockHeight));
    ui->click(gp_Pnt(5, 5, kBlockHeight));
    ui->trigger("Finish Sketch");
    ui->trigger("Extrude");
    expectOperation("Join");
    ASSERT_EQ(ui->focused()->objectName(), "canvasInput");
    ui->enterValue(QStringLiteral("-5"));
    ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    EXPECT_EQ(extrudeData().operation, core::Operation::Cut);
    EXPECT_NEAR(volume(*ui), kBlockVolume - 500.0, kTolerance);
}

TEST_F(OperationFeatureTest, PickingTheShownOperationInTheListKeepsIt)
{
    ui->trigger("Extrude");
    auto* list = qobject_cast<QComboBox*>(ui->field("Operation"));
    ASSERT_NE(list, nullptr);
    ui->click(list);
    ASSERT_TRUE(list->view()->isVisible());
    QTest::keyClick(list->view(), Qt::Key_Return);
    ui->settle();
    ui->fill("Distance", "31", false);
    expectOperation("New Body");
}

TEST_F(OperationFeatureTest, AnEditStays)
{
    ui->trigger("Extrude");
    ui->fill("Distance", "10");
    const core::FeatureId pad = ui->document().features().back().id;
    ui->doubleClick(ui->timelineChip(pad));
    ui->fill("Distance", "31", false);
    expectOperation("New Body");
    ui->choose("Operation", "Join");
    ui->pressButton("OK");
    ui->doubleClick(ui->timelineChip(pad));
    ui->fill("Distance", "10", false);
    expectOperation("Join", kMissed);
}

TEST_F(OperationFeatureTest, FollowsWhatTheRevolveTouches)
{
    ui->trigger("Revolve");
    ui->choose("Axis", "Y axis");
    ui->fill("Angle", "45", false);
    expectOperation("New Body");
    ui->fill("Angle", "120", false);
    expectOperation("Join");
    ui->fill("Angle", "45", false);
    expectOperation("New Body");
}

TEST_F(FeatureTest, AnAppearanceOpensOnWhatItColors)
{
    const core::FeatureId onFaces = 3;
    const core::FeatureId onBody = 4;
    ui->session().edit(QStringLiteral("Color"), [&](core::Document& document) {
        const geometry::Color red{0.8F, 0.1F, 0.1F};
        const gp_Pnt back(0, kBlockDepth / 2, kBlockHeight / 2);
        EXPECT_EQ(document.add(core::AppearanceFeature{{}, {kTopFace, back}, red}), onFaces);
        EXPECT_EQ(document.add(core::AppearanceFeature{{{2, 0}}, {}, red}), onBody);
    });
    ui->settle();
    const auto colored = [this](core::FeatureId id) {
        return std::get<core::AppearanceFeature>(ui->document().find(id)->data);
    };
    const auto appliesTo = [this] { return qobject_cast<QComboBox*>(ui->field("Apply to"))->currentText(); };

    ui->doubleClick(ui->timelineChip(onFaces));
    EXPECT_EQ(appliesTo(), QStringLiteral("Faces"));
    ui->click(gp_Pnt(0, -kBlockDepth / 2, kBlockHeight / 2));
    ui->save("third face picked");
    ui->pressButton("OK");
    ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    EXPECT_EQ(colored(onFaces).faces.size(), 3U);
    EXPECT_TRUE(colored(onFaces).bodies.empty());

    ui->doubleClick(ui->timelineChip(onBody));
    EXPECT_EQ(appliesTo(), QStringLiteral("Bodies"));
    ui->pressButton("OK");
    EXPECT_EQ(colored(onBody).bodies.size(), 1U);
    EXPECT_TRUE(colored(onBody).faces.empty());
}

TEST_F(FeatureTest, OkWithoutAChangeIsNoEdit)
{
    core::PlaneFeature plane;
    plane.baseName = "XY";
    core::FeatureId pulled = 0;
    ui->session().edit(QStringLiteral("Build"), [&](core::Document& document) {
        const gp_Pnt side(kBlockWidth / 2, 0, kBlockHeight / 2);
        core::MoveFeature move;
        move.bodies = {{2, 0}};
        move.translation = gp_Vec(1.0 / 3.0, 0, 0);
        document.add(core::FilletFeature{{{{kTopFrontEdge}, 5.0 / 3.0}}});
        document.add(core::ChamferFeature{{gp_Pnt(0, kBlockDepth / 2, kBlockHeight)}, 1.0});
        pulled = document.add(core::OffsetFaceFeature{{side}, 2.0 / 3.0});
        document.add(core::HoleFeature{.facePoints = {kTopFace}});
        document.add(core::ShellFeature{{gp_Pnt(0, 0, 0)}, 0.5, true});
        document.add(move);
        document.add(core::PatternFeature{.body = {2, 0}, .spacing = 60.0});
        document.add(core::AppearanceFeature{{{2, 0}}, {}, geometry::Color{0.8F, 0.1F, 0.1F}});
        document.add(plane);
    });
    ui->settle();
    ui->session().edit(QStringLiteral("Last"), [&](core::Document& document) { document.add(plane); });
    ui->trigger("Undo");
    ui->session().markSaved(scratch() / "same.k137");
    const std::vector<core::Feature> features = ui->document().features();
    for (std::size_t i = 1; i < features.size(); ++i) {
        SCOPED_TRACE(features[i].name);
        ui->doubleClick(ui->timelineChip(features[i].id));
        ASSERT_TRUE(ui->state()["featurePanel"]) << ui->state().dump(2);
        ui->pressButton("OK");
        ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
        EXPECT_FALSE(ui->session().isDirty());
        EXPECT_EQ(ui->session().undoLabel(), QStringLiteral("Build"));
        EXPECT_EQ(ui->session().redoLabel(), QStringLiteral("Last"));
    }
    ui->doubleClick(ui->timelineChip(pulled));
    ui->fill("Distance", "1");
    EXPECT_TRUE(ui->session().isDirty());
    EXPECT_FALSE(ui->session().canRedo());
    ui->trigger("Undo");
    EXPECT_FALSE(ui->session().isDirty());
    EXPECT_FALSE(ui->window().windowTitle().contains('*')) << ui->window().windowTitle().toStdString();
}

TEST_F(FeatureTest, OkAcceptsAnEdgeFoundByItsPlaceOnly)
{
    core::FeatureId chamfer = 0;
    ui->session().edit(QStringLiteral("Chamfer"), [&](core::Document& document) {
        core::TopoRef edge(kTopFrontEdge);
        edge.faces = {{"F2/p0/end"}, {"F2/p0/side/c99"}};
        edge.kind = "line";
        chamfer = document.add(core::ChamferFeature{{edge}, 2.0});
    });
    ui->settle();
    const auto status = [&] { return ui->session().model().status.at(chamfer); };
    EXPECT_EQ(status().health, core::FeatureHealth::Warning);
    EXPECT_EQ(status().message, "1 of the selected edges was found by its place only, check it");

    ui->doubleClick(ui->timelineChip(chamfer));
    ui->save("found by place");
    ui->pressButton("OK");
    ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    EXPECT_NEAR(volume(*ui), kBlockVolume - 2.0 * kBlockWidth, kTolerance);
    expectHealthy();
    ui->trigger("Undo");
    EXPECT_EQ(status().health, core::FeatureHealth::Warning);
}

TEST_F(FeatureTest, AnEdgeSplitLaterIsStillOneRowInThePanel)
{
    const core::Body body = ui->session().model().bodies.front();
    const auto edge = geometry::findEdge(body.shape, kTopFrontEdge, kTolerance);
    ASSERT_TRUE(edge.has_value());
    core::FeatureId chamfer = 0;
    ui->session().edit(QStringLiteral("Slot"), [&](core::Document& document) {
        const std::size_t before = document.features().size();
        chamfer = document.add(core::ChamferFeature{{core::edgeRef(body, *edge, kTopFrontEdge)}, 2.0});
        document.setMarker(before);
        core::SketchFeature slot;
        slot.plane = gp_Ax3(gp_Pnt(0, 0, kBlockHeight), gp::DZ(), gp::DX());
        slot.sketch.addCircle(slot.sketch.addPoint({0, -kBlockDepth / 2}), 3.0);
        core::ExtrudeFeature cut;
        cut.profiles = {document.add(std::move(slot)), {{{0, -kBlockDepth / 2}}}};
        cut.distance = -5.0;
        cut.operation = core::Operation::Cut;
        document.add(std::move(cut));
        document.setMarker(document.features().size());
    });
    ui->settle();
    expectHealthy();
    ui->doubleClick(ui->timelineChip(chamfer));
    const auto rows = [this] {
        QStringList texts;
        for (const QLabel* row : ui->window().findChildren<QLabel*>("selectionItem")) {
            if (row->isVisible()) {
                texts << row->text();
            }
        }
        return texts.join(", ").toStdString();
    };
    EXPECT_EQ(rows(), std::format("Edge 1   {:.2f} mm", kBlockWidth - 6.0));
    ui->save("split edge");
    ui->click(gp_Pnt(kBlockWidth / 4, -kBlockDepth / 2, kBlockHeight));
    ui->settle(kPreviewWaitMs);
    EXPECT_EQ(rows(), "") << "A click on one piece takes back the pick";
}

TEST_F(FeatureTest, PicksPutBackAreNoEdit)
{
    core::Document older;
    core::SketchFeature circles;
    for (const double x : {-20.0, 0.0, 20.0}) {
        circles.sketch.addCircle(circles.sketch.addPoint({x, 0}), 6.0);
    }
    core::ExtrudeFeature pad;
    const core::FeatureId sketch = older.add(std::move(circles));
    older.visibility().features[sketch] = true;
    pad.profiles = {sketch, core::PickList<core::ProfilePick>::withoutNumbers({{{-20, 0}}, {{0, 0}}})};
    pad.distance = -10.0;
    const core::FeatureId extrude = older.add(std::move(pad));
    ui->session().reset(std::move(older), {});
    ui->settle();
    const auto edit = [&](const std::vector<std::pair<double, const char*>>& clicks) {
        ui->doubleClick(ui->timelineChip(extrude));
        for (const auto& [x, selected] : clicks) {
            ui->click(gp_Pnt(x, 0, 0));
            EXPECT_TRUE(ui->selectionText().startsWith(QLatin1String(selected)))
                << x << ": " << ui->selectionText().toStdString();
        }
        ui->save("edit");
        ui->pressButton("OK");
        ASSERT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    };
    edit({});
    EXPECT_FALSE(ui->session().isDirty()) << "An older list alone is no change";
    edit({{0, "1 Profile "}, {3, "2 Profiles "}});
    EXPECT_FALSE(ui->session().isDirty()) << "The same profile removed and picked again";
    edit({{20, "3 Profiles "}, {23, "2 Profiles "}});
    EXPECT_FALSE(ui->session().isDirty()) << "Another profile picked and removed";
    edit({{-20, "1 Profile "}});
    EXPECT_TRUE(ui->session().isDirty());
    const core::ProfileRef& left = std::get<core::ExtrudeFeature>(ui->document().find(extrude)->data).profiles;
    EXPECT_EQ(left.seeds.numbers(), std::vector<int>{1});
    expectHealthy();
}

TEST_F(FeatureTest, UndoesToEmptyAndRedoesToTheEnd)
{
    ui->trigger("Fillet");
    ui->click(kTopFrontEdge);
    ui->fill("Radius", "2");
    const double filleted = volume(*ui);
    const std::size_t features = ui->document().features().size();
    ASSERT_NE(ui->action("Undo"), nullptr);
    ASSERT_NE(ui->action("Redo"), nullptr);
    while (ui->action("Undo")->isEnabled()) {
        ui->trigger("Undo");
    }
    EXPECT_TRUE(ui->document().features().empty()) << ui->state().dump(2);
    EXPECT_TRUE(ui->state()["bodies"].empty());
    while (ui->action("Redo")->isEnabled()) {
        ui->trigger("Redo");
    }
    EXPECT_EQ(ui->document().features().size(), features);
    EXPECT_NEAR(volume(*ui), filleted, kTolerance);
    expectHealthy();
}

TEST_F(FeatureTest, UndoAndRedoNameTheStepInsideASketch)
{
    ui->trigger("Fillet");
    ui->click(kTopFrontEdge);
    ui->fill("Radius", "2");
    ui->doubleClick(ui->timelineChip(1));
    ASSERT_EQ(ui->state()["sketch"], 1) << ui->state().dump(2);
    ui->trigger("Line");
    ui->click(gp_Pnt(-5, 0, 0));
    ui->click(gp_Pnt(5, 3, 0));
    ui->click(gp_Pnt(5, -4, 0));
    ui->key(Qt::Key_Escape);
    for (const char* step : {"Undo", "Undo", "Redo", "Redo"}) {
        const QString menu = ui->action(step)->text().remove('&');
        ui->trigger(step);
        const QString told = ui->statusText();
        EXPECT_EQ(told.section(' ', 1), menu.section(' ', 1)) << told.toStdString();
        EXPECT_EQ(told.section(' ', 0, 0), step == std::string("Undo") ? "Undid" : "Redid") << told.toStdString();
    }
    EXPECT_EQ(ui->statusText(), QStringLiteral("Redid Line"));
    ui->trigger("Finish Sketch");
    for (const char* told : {"Undid Line", "Undid Line", "Undid Fillet"}) {
        ui->trigger("Undo");
        EXPECT_EQ(ui->statusText(), QLatin1String(told));
    }
}

void expectUndoStaysInSketch(UiDriver& ui, core::FeatureId id)
{
    const auto shown = [&] { return std::get<core::SketchFeature>(ui.document().find(id)->data).sketch; };
    ASSERT_EQ(ui.state()["sketch"], id) << ui.state().dump(2);
    const sketch::Sketch opened = shown();
    const std::size_t features = ui.document().features().size();
    EXPECT_FALSE(ui.action("Undo")->isEnabled());
    EXPECT_FALSE(ui.action("Redo")->isEnabled());

    ui.trigger("Line");
    ui.click(gp_Pnt(-5, 0, 0));
    ui.click(gp_Pnt(5, 3, 0));
    ui.click(gp_Pnt(5, -4, 0));
    ui.key(Qt::Key_Escape);
    const sketch::Sketch drawn = shown();
    ASSERT_EQ(drawn.curves().size(), opened.curves().size() + 2) << ui.state().dump(2);
    ui.key(Qt::Key_Z, Qt::ControlModifier);
    ui.click(gp_Pnt(-6, -4, 0));
    ui.key(Qt::Key_Escape);
    ui.key(Qt::Key_Z, Qt::ControlModifier);
    ui.key(Qt::Key_Z, Qt::ControlModifier);

    EXPECT_EQ(ui.state()["sketch"], id) << ui.state().dump(2);
    EXPECT_EQ(shown(), opened);
    EXPECT_EQ(ui.document().features().size(), features);
    EXPECT_FALSE(ui.action("Undo")->isEnabled());
    EXPECT_EQ(ui.action("Undo")->text(), QStringLiteral("Undo"));
    ui.save("undo stopped in the sketch");

    ui.trigger("Redo");
    ui.trigger("Redo");
    EXPECT_EQ(shown(), drawn);
    EXPECT_FALSE(ui.action("Redo")->isEnabled());
    ui.trigger("Undo");
    ui.trigger("Undo");
    EXPECT_FALSE(ui.action("Undo")->isEnabled());
}

TEST_F(FeatureTest, UndoStaysInASketchOpenedFromTheTimeline)
{
    ui->trigger("Fillet");
    ui->click(kTopFrontEdge);
    ui->fill("Radius", "2");
    const double filleted = volume(*ui);
    ui->trigger("Undo");
    ui->doubleClick(ui->timelineChip(1));
    EXPECT_FALSE(ui->action("Redo")->isEnabled()) << "Fillet was undone before the sketch opened";
    ui->trigger("Finish Sketch");
    ui->trigger("Redo");
    EXPECT_NEAR(volume(*ui), filleted, kTolerance) << ui->state().dump(2);

    ui->doubleClick(ui->timelineChip(1));
    expectUndoStaysInSketch(*ui, 1);
    EXPECT_NEAR(volume(*ui), filleted, kTolerance) << ui->state().dump(2);
    ui->trigger("Finish Sketch");
    EXPECT_EQ(ui->action("Undo")->text(), QStringLiteral("Undo Fillet"));
}

TEST_F(FeatureTest, UndoStaysInANewSketch)
{
    ui->trigger("Create Sketch");
    ui->click(kTopFace);
    const core::FeatureId sketch = ui->document().features().back().id;
    expectUndoStaysInSketch(*ui, sketch);
    ui->trigger("Finish Sketch");
    ui->trigger("Undo Create Sketch");
    EXPECT_EQ(ui->document().find(sketch), nullptr);
    EXPECT_NEAR(volume(*ui), kBlockVolume, kTolerance) << ui->state().dump(2);
}

TEST_F(FeatureTest, EscapeCancelsAFeatureWithoutChanges)
{
    ui->trigger("Fillet");
    ui->click(kTopFrontEdge);
    ASSERT_TRUE(ui->state()["featurePanel"]);
    ui->key(Qt::Key_Escape);
    EXPECT_FALSE(ui->state()["featurePanel"]) << ui->state().dump(2);
    EXPECT_NEAR(volume(*ui), kBlockVolume, kTolerance);
    EXPECT_EQ(ui->document().features().size(), 2U);
}

TEST_F(FeatureTest, ClosesWithEveryCommandOpen)
{
    slowBecause("it starts a fresh window for each of 17 commands");
    for (const char* command :
         {"Extrude", "Revolve", "Fillet", "Chamfer", "Shell", "Press Pull", "Hole", "Move", "Appearance", "Pattern",
          "Offset Plane", "Plane at Angle", "Midplane", "Axis", "Point", "Measure", "Create Sketch"}) {
        SCOPED_TRACE(command);
        ui->trigger(command);
        ui->click(kTopFace);
        ui.reset();
        ui = std::make_unique<UiDriver>();
        ui->session().reset(blockDocument(), {});
        ui->window().cameraCommands()->home(app::CameraCommands::Move::Jump);
        ASSERT_NEAR(volume(*ui), kBlockVolume, kTolerance) << ui->state().dump(2);
    }
}

TEST_F(FeatureTest, IdleHoverAndSelectStayFast)
{
    constexpr int kRounds = 10;
    constexpr qint64 kBudgetMs = 150;
    const QPointF face = ui->at(kTopFace);
    const QPointF empty(20, 20);
    qint64 worstHover = 0;
    qint64 worstSelect = 0;
    for (int i = 0; i < kRounds; ++i) {
        ui->move(empty);
        QElapsedTimer timer;
        timer.start();
        ui->move(face);
        worstHover = std::max(worstHover, timer.elapsed());
        timer.restart();
        ui->click(face);
        worstSelect = std::max(worstSelect, timer.elapsed());
        ASSERT_FALSE(ui->selectionText().isEmpty());
        ui->key(Qt::Key_Escape);
    }
    const qint64 budget = timeBudgetMs(kBudgetMs);
    RecordProperty("worst_hover_ms", static_cast<int>(worstHover));
    RecordProperty("worst_select_ms", static_cast<int>(worstSelect));
    RecordProperty("budget_ms", static_cast<int>(budget));
    std::printf("worst hover %lld ms, worst select %lld ms, budget %lld ms\n", worstHover, worstSelect, budget);
#ifdef NDEBUG
    EXPECT_LT(worstHover, budget);
    EXPECT_LT(worstSelect, budget);
#endif
}

TEST_F(FeatureTest, IdleClickSelectsAFaceAndEscapeClears)
{
    ui->click(kTopFace);
    ui->save("face selected");
    EXPECT_FALSE(ui->selectionText().isEmpty()) << ui->state().dump(2);
    ui->key(Qt::Key_Escape);
    EXPECT_TRUE(ui->selectionText().isEmpty()) << ui->selectionText().toStdString();
}

} // namespace
} // namespace kalve137::uitest
