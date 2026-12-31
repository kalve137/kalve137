// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pair_shots.h"
#include "scenario.h"
#include "ui_test.h"
#include "viewport_ui_support.h"

#include "app/feature/measure_panel.h"
#include "app/session/design_session.h"
#include "app/shell/main_window.h"
#include "app/theme/theme.h"
#include "app/view/pick.h"
#include "app/view/viewport_picker.h"
#include "core/document.h"
#include "core/feature.h"
#include "core/parameter_table.h"
#include "render/draw_list.h"
#include "render/rhi/viewport.h"
#include "snapshot/body.h"

#include <QImage>
#include <QLabel>
#include <QMessageBox>
#include <QPointF>
#include <QString>

#include <gp.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pnt.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kalve137::uitest {
namespace {

constexpr int kChangedPixels = 10;
constexpr double kOnPoint = 1.0;
constexpr QPointF kAwayFromBlock{6.0, 6.0};
const gp_Pnt kTopFace(5, 3, kBlockHeight);
const gp_Pnt kFrontFace(5, -kBlockDepth / 2, 5);
const gp_Pnt kRightFace(kBlockWidth / 2, 2, 5);
constexpr core::FeatureId kSketch = 1;
constexpr core::FeatureId kExtrude = 2;
const gp_Pnt kBottomCorner(-kBlockWidth / 2, -kBlockDepth / 2, 0);
const gp_Pnt kTopCorner(-kBlockWidth / 2, -kBlockDepth / 2, kBlockHeight);

QString labelText(const app::MeasurePanel& panel, const char* name)
{
    const auto* label = panel.findChild<QLabel*>(name);
    return label != nullptr && label->isVisible() ? label->text() : QString();
}

double pixelsBetween(QPointF a, QPointF b)
{
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

std::ptrdiff_t markersAt(const UiDriver& ui, const render::Viewport& canvas, const gp_Pnt& point)
{
    const snapshot::Point& origin = canvas.scene().origin;
    const QPointF target = ui.at(point);
    return std::ranges::count_if(canvas.markerDraw().markers, [&](const render::Marker& marker) {
        const gp_Pnt at(origin[0] + marker.position[0], origin[1] + marker.position[1], origin[2] + marker.position[2]);
        return pixelsBetween(ui.at(at), target) <= kOnPoint;
    });
}

struct Case {
    const char* name;
    std::vector<gp_Pnt> picks;
    const char* row;
    const char* value;
    double lineLength;
    const char* difference = nullptr;
};

void expectMainNumbers(UiDriver& ui, const std::vector<Case>& cases)
{
    const auto* panel = ui.window().findChild<app::MeasurePanel*>();
    ASSERT_NE(panel, nullptr);
    const SchemeReset reset;
    for (const auto& [scheme, theme] :
         {std::pair{app::theme::Scheme::Dark, "dark"}, std::pair{app::theme::Scheme::Light, "light"}}) {
        app::theme::setScheme(scheme);
        ui.settle();
        for (const Case& typical : cases) {
            ui.trigger("Measure");
            for (const gp_Pnt& pick : typical.picks) {
                ui.click(pick);
            }
            ui.move(kAwayFromBlock);
            ui.save(std::string("measure ") + typical.name + " " + theme);
            EXPECT_EQ(labelText(*panel, "measureName").toStdString(), typical.row) << typical.name;
            EXPECT_EQ(labelText(*panel, "measureValue").toStdString(), typical.value) << typical.name;
            const QString rows = labelText(*panel, "measureRows");
            EXPECT_EQ(rows.contains(QStringLiteral("Diameter difference")), typical.difference != nullptr)
                << typical.name;
            if (typical.difference != nullptr) {
                EXPECT_TRUE(
                    rows.contains(QStringLiteral(">Diameter difference</td><td>%1</td>").arg(typical.difference)))
                    << typical.name << " " << rows.toStdString();
            }
            for (const char* name : {"measureName", "measureValue", "measureRows"}) {
                const auto* label = panel->findChild<QLabel*>(name);
                ASSERT_NE(label, nullptr);
                EXPECT_LE(label->sizeHint().width(), label->contentsRect().width()) << typical.name << " " << name;
            }
            if (const render::Viewport* canvas = ui.viewport()) {
                const std::optional<render::MeasureLine>& line = canvas->measure().line;
                ASSERT_EQ(line.has_value(), typical.lineLength > 0.0) << typical.name;
                if (line) {
                    EXPECT_NEAR(
                        std::hypot(line->to.x - line->from.x, line->to.y - line->from.y, line->to.z - line->from.z),
                        typical.lineLength, 1e-6)
                        << typical.name;
                }
            }
            ui.pressButton("Close");
        }
    }
}

using MeasureTest = UiTest;

TEST_F(MeasureTest, ShowsDistanceBetweenTwoPicks)
{
    block(*ui);
    homeView(*ui);
    auto* panel = ui->window().findChild<app::MeasurePanel*>();
    ASSERT_NE(panel, nullptr);
    ui->trigger("Measure");
    ASSERT_TRUE(panel->isActive());

    ui->move(kAwayFromBlock);
    const QImage away = ui->canvasImage();
    ui->move(ui->at(kBottomCorner));
    const QImage hovered = ui->canvasImage();
    ui->save("measure hovers a vertex");
    if (ui->viewport() != nullptr) {
        auto* picker = ui->window().findChild<app::ViewportPicker*>();
        ASSERT_NE(picker, nullptr);
        ASSERT_TRUE(picker->hovered());
        EXPECT_EQ(picker->hovered()->kind, app::Pick::Kind::Vertex);
        EXPECT_GE(markerChangeAround(away, hovered, ui->at(kBottomCorner)), kChangedPixels) << "hovered vertex shows";
    }

    ui->click(kTopFace);
    ui->click(kBottomCorner);
    ui->move(kAwayFromBlock);
    ui->save("measure");
    EXPECT_EQ(labelText(*panel, "panelHint"), QStringLiteral("Face + Vertex"));
    EXPECT_EQ(labelText(*panel, "measureName"), QStringLiteral("Distance"));
    EXPECT_EQ(labelText(*panel, "measureValue"), QStringLiteral("15 mm"));

    if (render::Viewport* canvas = ui->viewport()) {
        const QPointF vertex = ui->at(kBottomCorner) * ui->canvasImage().devicePixelRatio();
        const std::ptrdiff_t atVertex = markersAt(*ui, *canvas, kBottomCorner);
        const std::ptrdiff_t atFace = markersAt(*ui, *canvas, kTopCorner);
        std::printf("picked vertex at pixel %.0f %.0f: %td markers there, %td at the face end\n", vertex.x(),
                    vertex.y(), atVertex, atFace);
        EXPECT_EQ(atVertex, 1) << "picker's ball alone marks the picked vertex";
        EXPECT_EQ(atFace, 1) << "measure marks the face end";
        ASSERT_EQ(canvas->vertexMarks().size(), 1U);
        EXPECT_EQ(canvas->vertexMarks().front().shape, render::MarkerShape::Ball);

        const render::MeasureItems& measure = canvas->measure();
        ASSERT_TRUE(measure.line);
        ASSERT_EQ(measure.markers.size(), 1U);
        const render::MarkerItem& marker = measure.markers.front();
        EXPECT_EQ(marker.shape, render::MarkerShape::Ball);
        EXPECT_EQ(marker.scale, render::MarkerScale::Small);
        EXPECT_EQ(marker.flags, render::kMarkerTopmost);
        const QPointF drawn = ui->at(gp_Pnt(marker.anchor.x, marker.anchor.y, marker.anchor.z));
        EXPECT_LE(pixelsBetween(drawn, ui->at(kTopCorner)), kOnPoint);
        auto* picker = ui->window().findChild<app::ViewportPicker*>();
        ASSERT_NE(picker, nullptr);
        EXPECT_EQ(picker->panelItems().selected.size(), 2U) << "face and the vertex show picked";
    }

    {
        const SchemeReset reset;
        app::theme::setScheme(app::theme::Scheme::Light);
        ui->settle();
        EXPECT_EQ(labelText(*panel, "measureValue"), QStringLiteral("15 mm")) << "a new theme keeps the numbers";
        EXPECT_FALSE(labelText(*panel, "measureRows").isEmpty());
    }
    ui->settle();

    ui->pressButton("Close");
    EXPECT_FALSE(panel->isActive());
    if (render::Viewport* canvas = ui->viewport()) {
        EXPECT_EQ(canvas->measure(), render::MeasureItems{});
        EXPECT_TRUE(ui->window().findChild<app::ViewportPicker*>()->panelItems().selected.empty());
    }
}

TEST_F(MeasureTest, PicksMadeBeforeStay)
{
    block(*ui);
    const auto* panel = ui->window().findChild<app::MeasurePanel*>();
    ASSERT_NE(panel, nullptr);
    ui->click(kTopFace);
    ui->click(kFrontFace, Qt::ShiftModifier);
    ui->trigger("Measure");
    ASSERT_TRUE(panel->isActive());
    EXPECT_EQ(labelText(*panel, "panelHint"), QStringLiteral("Face + Face"));
    EXPECT_EQ(labelText(*panel, "measureName"), QStringLiteral("Angle"));
    EXPECT_EQ(labelText(*panel, "measureValue"), QString::fromUtf8("90\u00B0"));
    if (render::Viewport* canvas = ui->viewport()) {
        EXPECT_FALSE(canvas->measure().line) << "an angle has no line";
        EXPECT_EQ(ui->window().findChild<app::ViewportPicker*>()->panelItems().selected.size(), 2U);
    }
    ui->trigger("Measure");
    EXPECT_EQ(labelText(*panel, "measureName"), QStringLiteral("Angle")) << "starting again keeps the picks";
    ui->pressButton("Close");

    ui->click(kTopFace);
    ui->click(kFrontFace, Qt::ShiftModifier);
    ui->click(kRightFace, Qt::ShiftModifier);
    ui->trigger("Measure");
    EXPECT_TRUE(labelText(*panel, "panelHint").startsWith(QStringLiteral("Measure takes one or two picks")));
    EXPECT_TRUE(labelText(*panel, "measureValue").isEmpty());
    ui->click(kTopFace);
    EXPECT_EQ(labelText(*panel, "measureName"), QStringLiteral("Area"));
}

TEST_F(MeasureTest, NumbersNeverOutliveTheDesign)
{
    block(*ui);
    ui->session().edit(QStringLiteral("Name"), [](core::Document& document) {
        EXPECT_FALSE(core::addParameter(document, "h", "15 mm"));
        document.find(kExtrude)->expressions["distance"] = "h";
    });
    homeView(*ui);
    const auto* panel = ui->window().findChild<app::MeasurePanel*>();
    ASSERT_NE(panel, nullptr);
    const auto measureHeight = [&](double height) {
        ui->trigger("Measure");
        ui->click(gp_Pnt(5, 3, height));
        ui->click(kBottomCorner);
        ASSERT_TRUE(panel->isActive());
        EXPECT_EQ(labelText(*panel, "measureValue"), QStringLiteral("%1 mm").arg(height));
    };
    const auto expectGone = [&](const char* step) {
        EXPECT_FALSE(panel->isActive()) << step;
        EXPECT_FALSE(panel->isVisible()) << step;
        if (render::Viewport* canvas = ui->viewport()) {
            EXPECT_EQ(canvas->measure(), render::MeasureItems{}) << step;
            EXPECT_TRUE(ui->window().findChild<app::ViewportPicker*>()->panelItems().selected.empty()) << step;
        }
    };

    measureHeight(15);
    ui->session().tryEdit(QStringLiteral("Taller"), [](core::Document& document) {
        return core::setParameterExpression(document, "h", "20 mm");
    });
    ui->settle();
    expectGone("parameter changed");

    homeView(*ui);
    measureHeight(20);
    ui->trigger("Undo");
    expectGone("undone");

    homeView(*ui);
    measureHeight(15);
    ui->doubleClick(ui->timelineChip(kExtrude));
    EXPECT_TRUE(ui->state()["featurePanel"]);
    expectGone("extrude opened from the timeline");
    ui->pressButton("Cancel");

    measureHeight(15);
    ui->doubleClick(ui->timelineChip(kSketch));
    EXPECT_NE(ui->state()["sketch"], 0);
    expectGone("sketch opened from the timeline");
    ui->trigger("Finish Sketch");

    homeView(*ui);
    measureHeight(15);
    answerMessage(QMessageBox::Discard);
    ui->trigger("New Design");
    EXPECT_TRUE(ui->document().features().empty());
    expectGone("new design");
}

TEST_F(MeasureTest, TypicalPicksShowTheirMainNumber)
{
    core::Document document = blockDocument();
    document.add(core::HoleFeature{.facePoints = {gp_Pnt(-10, 0, kBlockHeight), gp_Pnt(10, 0, kBlockHeight)},
                                   .diameter = 6.0,
                                   .throughAll = true});
    document.add(core::ChamferFeature{{gp_Pnt(0, -kBlockDepth / 2, kBlockHeight)}, 3.0});
    core::SketchFeature base;
    const auto corner = base.sketch.addPoint({30, -10});
    const auto right = base.sketch.addPoint({50, -10});
    const auto opposite = base.sketch.addPoint({50, 10});
    const auto left = base.sketch.addPoint({30, 10});
    base.sketch.addLine(corner, right);
    base.sketch.addLine(right, opposite);
    base.sketch.addLine(opposite, left);
    base.sketch.addLine(left, corner);
    core::ExtrudeFeature low;
    low.profiles = {document.add(std::move(base)), {{{40.0, 0.0}}}};
    low.distance = 5.0;
    low.bodyName = document.takeBodyName();
    document.add(std::move(low));
    ui->session().reset(std::move(document), {});
    ui->settle();
    ASSERT_EQ(ui->session().model().bodies.size(), 2U) << ui->state().dump(2);
    homeView(*ui);

    const std::vector<Case> cases{
        {"hole", {{-7, 0, kBlockHeight}}, "Diameter", "6 mm", 0.0},
        {"two holes", {{-7, 0, kBlockHeight}, {13, 0, kBlockHeight}}, "Center to center", "20 mm", 20.0},
        {"hole and edge", {{-7, 0, kBlockHeight}, {-20, 3, kBlockHeight}}, "Center to edge", "10 mm", 10.0},
        {"shifted faces", {{0, 5, kBlockHeight}, {40, 0, 5}}, "Distance", "10 mm", 10.0},
        {"chamfer", {{0, 5, kBlockHeight}, {0, -8.5, 13.5}}, "Angle", "135\u00B0", 0.0},
        {"parallel edges", {{20, 3, kBlockHeight}, {20, 3, 0}}, "Distance", "15 mm", 15.0},
    };
    expectMainNumbers(*ui, cases);
}

TEST_F(MeasureTest, HolesPinsAndPocketsShowWhatTheyMean)
{
    core::Document document = blockDocument();
    document.add(core::HoleFeature{.kind = core::HoleKind::Counterbore,
                                   .facePoints = {gp_Pnt(-10, 0, kBlockHeight)},
                                   .diameter = 5.0,
                                   .throughAll = true,
                                   .headDiameter = 11.0,
                                   .headDepth = 3.0});
    document.add(core::HoleFeature{
        .facePoints = {gp_Pnt(0, 0, kBlockHeight), gp_Pnt(8, 0, kBlockHeight), gp_Pnt(16, 0, kBlockHeight)},
        .diameter = 5.0,
        .throughAll = true});
    const auto extrude = [&](core::SketchFeature base, sketch::Vec2 inside, double distance,
                             core::Operation operation) {
        core::ExtrudeFeature feature;
        feature.profiles = {document.add(std::move(base)), {{inside}}};
        feature.distance = distance;
        feature.operation = operation;
        if (operation == core::Operation::NewBody) {
            feature.bodyName = document.takeBodyName();
        }
        document.add(std::move(feature));
    };
    const auto rectangle = [](double left, double right, double half) {
        core::SketchFeature base;
        const auto a = base.sketch.addPoint({left, -half});
        const auto b = base.sketch.addPoint({right, -half});
        const auto c = base.sketch.addPoint({right, half});
        const auto d = base.sketch.addPoint({left, half});
        base.sketch.addLine(a, b);
        base.sketch.addLine(b, c);
        base.sketch.addLine(c, d);
        base.sketch.addLine(d, a);
        return base;
    };
    const auto pin = [&](double x, double radius, double bottom, double length) {
        core::SketchFeature base;
        base.plane = gp_Ax3(gp_Pnt(0, 0, bottom), gp::DZ(), gp::DX());
        base.sketch.addCircle(base.sketch.addPoint({x, 0}), radius);
        extrude(std::move(base), {x, 0}, length, core::Operation::NewBody);
    };
    pin(0, 2.4, 0, 20);
    pin(8.05, 2.4, 0, 20);
    pin(16, 2.6, 25, 5);
    extrude(rectangle(30, 70, 20), {50, 0}, 10.0, core::Operation::NewBody);
    extrude(rectangle(40, 60, 10), {50, 0}, 10.0, core::Operation::Cut);
    document.add(core::ChamferFeature{{gp_Pnt(50, 10, 10)}, 3.0});
    ui->session().reset(std::move(document), {});
    ui->settle();
    ASSERT_EQ(ui->session().model().bodies.size(), 5U) << ui->state().dump(2);
    homeView(*ui);
    expectMainNumbers(
        *ui,
        {
            {"pocket rim", {{50, 17, 10}, {50, 11.5, 8.5}}, "Angle", "135\u00B0", 0.0},
            {"pin in hole", {{0, -2.5, kBlockHeight}, {0, -2.4, 20}}, "Smallest clearance", "0.1 mm", 0.1, "0.2 mm"},
            {"pin off center",
             {{8, -2.5, kBlockHeight}, {8.05, -2.4, 20}},
             "Smallest clearance",
             "0.05 mm",
             0.05,
             "0.2 mm"},
            {"pin too large",
             {{16, -2.5, kBlockHeight}, {16, -2.6, 30}},
             "Smallest clearance",
             "-0.1 mm",
             0.1,
             "-0.2 mm"},
            {"concentric holes", {{-10, 5.5, kBlockHeight - 1.5}, {-10, 2.5, kBlockHeight - 3}}, "Step", "3 mm", 3.0},
        });
}

} // namespace
} // namespace kalve137::uitest
