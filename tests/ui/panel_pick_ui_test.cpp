// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pair_shots.h"
#include "scenario.h"
#include "ui_test.h"
#include "viewport_ui_support.h"

#include "app/shell/main_window.h"
#include "app/shell/startup_options.h"
#include "app/theme/theme.h"
#include "app/view/panel_picks.h"
#include "app/view/viewport_picker.h"
#include "camera/camera.h"
#include "render/chunk_set.h"
#include "render/draw_list.h"
#include "render/rhi/viewport.h"
#include "render/style.h"
#include "viewer/occt_view_widget.h"

#include <QColor>
#include <QImage>
#include <QPoint>
#include <QPointF>
#include <QRectF>
#include <QString>

#include <gp_Pnt.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace kalve137::uitest {
namespace {

constexpr int kReach = 3;
constexpr int kMinLift = 30;
constexpr int kGoldTolerance = 15;
constexpr int kRuleTolerance = 6;
constexpr QPointF kAway{6.0, 6.0};
constexpr double kBothBlocks = 140.0;
constexpr double kRimScale = 80.0;
constexpr double kEyeHeight = 160.0;
constexpr int kRimSamples = 20;
constexpr double kPulledIn = 6.0;
constexpr int kHoverLift = 15;
constexpr QPointF kArrowHead{0.0, 26.0};
constexpr QPointF kBesideArrow{24.0, 0.0};
constexpr int kGridSamples = 60;
constexpr int kLineSamples = 50;
constexpr int kLineContrast = 12;

enum class Shows { Edge, Face, Body };

struct Case {
    const char* name;
    const char* command;
    gp_Pnt at;
    Shows shows;
    bool oldPreviewCovers = false;
};

const gp_Pnt kTopFrontEdge(0, -kBlockDepth / 2, kBlockHeight);
const gp_Pnt kTopFace(5, 3, kBlockHeight);

render::Encoded encodedOf(QRgb color)
{
    return {static_cast<float>(qRed(color)) / 255.0F, static_cast<float>(qGreen(color)) / 255.0F,
            static_cast<float>(qBlue(color)) / 255.0F};
}

QRgb rgbOf(const render::Encoded& color)
{
    return QColor::fromRgbF(color[0], color[1], color[2]).rgb();
}

std::vector<QPoint> around(const QImage& image, QPointF at)
{
    const double ratio = image.devicePixelRatio();
    const QPoint center((at * ratio).toPoint());
    std::vector<QPoint> pixels;
    for (int dy = -kReach; dy <= kReach; ++dy) {
        for (int dx = -kReach; dx <= kReach; ++dx) {
            if (const QPoint pixel = center + QPoint(dx, dy); image.rect().contains(pixel)) {
                pixels.push_back(pixel);
            }
        }
    }
    return pixels;
}

int liftAt(const QImage& plain, const QImage& picked, QPointF at)
{
    int lift = 0;
    for (const QPoint& pixel : around(picked, at)) {
        lift = std::max(lift, gapOf(plain.pixel(pixel), picked.pixel(pixel)));
    }
    return lift;
}

QRgb toward(const render::Encoded& target, QRgb color, float weight)
{
    render::Encoded mixed = encodedOf(color);
    for (std::size_t c = 0; c < mixed.size(); ++c) {
        mixed.at(c) += (target.at(c) - mixed.at(c)) * weight;
    }
    return rgbOf(mixed);
}

QRgb medianAt(const QImage& image, QPointF at)
{
    std::vector<QRgb> colors;
    for (const QPoint& pixel : around(image, at)) {
        colors.push_back(image.pixel(pixel));
    }
    return median(colors);
}

int nearestTo(const QImage& image, QPointF at, QRgb target)
{
    int best = 255;
    for (const QPoint& pixel : around(image, at)) {
        best = std::min(best, gapOf(image.pixel(pixel), target));
    }
    return best;
}

void startPick(UiDriver& driver, const Case& pick)
{
    driver.trigger(QString::fromLatin1(pick.command));
    ASSERT_TRUE(driver.state()["featurePanel"]) << pick.name;
}

void pickAndLeave(UiDriver& driver, const Case& pick)
{
    driver.click(pick.at);
    driver.move(kAway);
}

void startBlock(UiDriver& driver, bool belowGrid)
{
    driver.session().reset({}, {});
    sketchRectangle(driver, core::OriginPlane::XY, gp_Pnt(-kBlockWidth / 2, -kBlockDepth / 2, 0),
                    gp_Pnt(kBlockWidth / 2, kBlockDepth / 2, 0));
    driver.trigger("Extrude");
    if (belowGrid) {
        driver.pressButton("Flip");
    }
    driver.fill("Distance", QString::number(kBlockHeight));
    ASSERT_NEAR(volume(driver), kBlockVolume, 1.0);
}

void lookFrom(UiDriver& driver, double height)
{
    driver.moveCamera([height](camera::Camera& camera) {
        EXPECT_TRUE(camera.setEyeAndCenter({150.0, -200.0, height}, {0.0, 0.0, 0.0}));
        EXPECT_TRUE(camera.setUp({0.0, 0.0, 1.0}));
        EXPECT_TRUE(camera.setScale(kRimScale));
    });
}

int goldSamples(UiDriver& driver, const QImage& image, const gp_Pnt& from, const gp_Pnt& to)
{
    const QRgb gold = rgbOf(render::encodedOf(render::kSelectedGold));
    int found = 0;
    for (int i = 1; i <= kRimSamples; ++i) {
        const double share = static_cast<double>(i) / (kRimSamples + 1);
        const gp_Pnt point(from.XYZ() + ((to.XYZ() - from.XYZ()) * share));
        found += nearestTo(image, driver.at(point), gold) <= kGoldTolerance ? 1 : 0;
    }
    return found;
}

using PanelPickPairTest = UiTest;

TEST_F(PanelPickPairTest, ShowsPickedEdgesFacesAndBodiesWhereTheOldViewDoes)
{
    if (ui->viewport() == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    slowBecause("it drives four feature panels on both views");
    UiDriver old(app::StartupOptions{.view = app::ViewKind::Old, .graphicsApi = std::nullopt});
    const bool oldColors = drawsReferenceColors(old.view());
    auto* picker = ui->window().findChild<app::ViewportPicker*>();
    ASSERT_NE(picker, nullptr);
    const QRgb gold = rgbOf(render::encodedOf(render::kSelectedGold));
    for (UiDriver* driver : {ui.get(), &old}) {
        block(*driver);
    }
    for (const Case& pick :
         {Case{"fillet", "Fillet", kTopFrontEdge, Shows::Edge},
          Case{"press pull", "Press Pull", kTopFace, Shows::Face, true}, Case{"move", "Move", kTopFace, Shows::Body},
          Case{"pattern", "Pattern", kTopFace, Shows::Body}}) {
        const std::string name = pick.name;
        for (UiDriver* driver : {ui.get(), &old}) {
            startPick(*driver, pick);
        }
        const QPointF at = ui->at(pick.at);
        const QImage plain = ui->canvasImage();
        const QImage oldPlain = old.canvasImage();
        for (UiDriver* driver : {ui.get(), &old}) {
            pickAndLeave(*driver, pick);
        }
        const QImage picked = ui->canvasImage();
        const QImage oldPicked = old.canvasImage();
        ui->save(name + " picked");

        const app::PanelItems& items = picker->panelItems();
        const render::Highlight& shown = ui->viewport()->chunks().highlight();
        const auto has = [](const std::set<render::PickedItem>& set, render::PickKind kind) {
            return std::ranges::any_of(set, [kind](const render::PickedItem& item) { return item.kind == kind; });
        };
        const render::BodyMeshes& overlaid = ui->viewport()->chunks().overlaid();
        const bool consumed = std::ranges::any_of(items.selected, [&](const render::PickedItem& item) {
            return overlaid.contains({item.feature, item.part});
        });
        switch (pick.shows) {
        case Shows::Edge:
            EXPECT_TRUE(has(items.selected, render::PickKind::Edge)) << name;
            break;
        case Shows::Face:
            EXPECT_TRUE(has(items.selected, render::PickKind::Face)) << name;
            EXPECT_FALSE(items.selectedOutline.empty()) << name;
            break;
        case Shows::Body:
            EXPECT_FALSE(items.tinted.empty()) << name;
            EXPECT_TRUE(has(ui->viewport()->chunks().tints(), render::PickKind::Face)) << name;
            EXPECT_TRUE(has(ui->viewport()->chunks().tints(), render::PickKind::Edge)) << name;
            break;
        }
        EXPECT_TRUE(std::ranges::includes(shown.selected, items.selected)) << name;
        EXPECT_TRUE(std::ranges::includes(shown.tinted, items.tinted)) << name;

        const int lift = liftAt(plain, picked, at);
        const int oldLift = liftAt(oldPlain, oldPicked, old.at(pick.at));
        int rule = 0;
        switch (pick.shows) {
        case Shows::Edge:
            rule = nearestTo(picked, at, gold);
            EXPECT_LE(rule, kGoldTolerance) << name << ": picked edge draws in selection gold";
            break;
        case Shows::Face:
        case Shows::Body: {
            const bool selected = pick.shows == Shows::Face;
            QRgb expected = rgbOf(render::highlighted(encodedOf(medianAt(plain, at)), !selected, selected));
            if (consumed) {
                const render::Highlight full = shown;
                render::Highlight bare = full;
                bare.selected.clear();
                bare.selectedOutline.clear();
                bare.selectedDrawn.clear();
                ui->viewport()->setHighlight(bare);
                const QRgb behind = medianAt(ui->canvasImage(), at);
                ui->viewport()->setHighlight(full);
                if (has(full.selectedDrawn, render::PickKind::Face)) {
                    expected = rgbOf(render::highlighted(encodedOf(behind), false, true));
                } else {
                    expected = toward(render::encodedOf(render::kSelectedGold), behind,
                                      pick.oldPreviewCovers ? render::kHiddenFaceWeight : render::kSelectedMix);
                }
            }
            rule = gapOf(expected, medianAt(picked, at));
            EXPECT_LE(rule, kRuleTolerance)
                << name << ": expected " << hex(expected) << ", drew " << hex(medianAt(picked, at));
            break;
        }
        }
        std::printf("%s: viewport lift %d, old view lift %d, rule gap %d\n", name.c_str(), lift, oldLift, rule);
        EXPECT_GE(lift, kMinLift) << name << ": viewport shows the pick";
        if (oldColors && !pick.oldPreviewCovers) {
            EXPECT_GE(oldLift, kMinLift) << name << ": old view shows the pick";
        }

        for (UiDriver* driver : {ui.get(), &old}) {
            driver->frame();
            driver->key(Qt::Key_Escape);
            ASSERT_FALSE(driver->state()["featurePanel"]) << name << (driver == &old ? " on the old view" : "");
        }
        EXPECT_EQ(picker->panelItems(), app::PanelItems{}) << name << ": cancel drops the picks";
        EXPECT_TRUE(ui->viewport()->chunks().highlight().selected.empty()) << name;
        EXPECT_TRUE(ui->viewport()->chunks().highlight().hovered.empty()) << name;
        EXPECT_TRUE(ui->viewport()->chunks().tints().empty()) << name;
    }
}

TEST_F(PanelPickPairTest, ShowsThePickedProfileUntilThePanelCloses)
{
    if (ui->viewport() == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    sketchRectangle(*ui, core::OriginPlane::XY, gp_Pnt(-20, -10, 0), gp_Pnt(20, 10, 0));
    ui->trigger("Extrude");
    ASSERT_TRUE(ui->state()["featurePanel"]);
    EXPECT_EQ(ui->viewport()->sketchLook().highlighted.size(), 1U);
    ui->click(gp_Pnt(-15, -5, 0));
    EXPECT_TRUE(ui->viewport()->sketchLook().highlighted.empty()) << "a second click drops the pick";
    ui->click(gp_Pnt(-15, -5, 0));
    EXPECT_EQ(ui->viewport()->sketchLook().highlighted.size(), 1U);
    ui->key(Qt::Key_Escape);
    ASSERT_FALSE(ui->state()["featurePanel"]);
    EXPECT_TRUE(ui->viewport()->sketchLook().highlighted.empty());
}

TEST_F(PanelPickPairTest, AMovedBodyIsTintedWhereItsPreviewShows)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    block(*ui);
    ui->trigger("Move");
    ui->click(kTopFace);
    ui->fill("X distance", "60", false);
    canvas->setCamera(obliqueAt({30.0, 0.0, kBlockHeight / 2.0}, kBothBlocks));
    ui->frame();
    ASSERT_TRUE(ui->state()["featurePanel"]);
    ASSERT_EQ(canvas->scene().bodies.size(), 1U);
    ASSERT_FALSE(canvas->chunks().overlaid().empty()) << "picks stay on the committed block";
    ASSERT_FALSE(canvas->chunks().tints().empty());

    const gp_Pnt left(-15.0, -5.0, kBlockHeight);
    const gp_Pnt moved(left.X() + 60.0, left.Y(), left.Z());
    ui->move(kAway);
    const QImage tinted = ui->canvasImage();
    ui->save("move preview tinted");
    const render::Highlight full = canvas->chunks().highlight();
    canvas->setHover(full.hovered, full.hoveredOutline, {});
    ui->frame();
    const QImage bare = ui->canvasImage();
    canvas->setHover(full.hovered, full.hoveredOutline, full.tinted);
    for (const gp_Pnt& point : {moved, left}) {
        ASSERT_TRUE(QRectF(QPointF(), canvas->size()).contains(ui->at(point))) << "both places show";
    }
    const int there = liftAt(bare, tinted, ui->at(moved));
    const int before = liftAt(bare, tinted, ui->at(left));
    std::printf("move tint: %d where the preview shows, %d where the block was\n", there, before);
    EXPECT_GE(there, kMinLift) << "tint lights the moved body";
    EXPECT_LT(before, kMinLift) << "and not the empty place it left";

    ui->key(Qt::Key_Escape);
    ASSERT_FALSE(ui->state()["featurePanel"]);
    EXPECT_TRUE(canvas->chunks().tints().empty());
}

TEST_F(PanelPickPairTest, PickedEdgesWithNothingBehindThemStayGoldOverTheGrid)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    ASSERT_TRUE(canvas->grid().settings().visible);
    const double x = kBlockWidth / 2;
    const double y = kBlockDepth / 2;
    const SchemeReset reset;
    struct Look {
        const char* name;
        bool belowGrid;
        bool fromBelow;
    };
    for (const Look& look : {Look{"block on the grid", false, false}, Look{"block under the grid", true, false},
                             Look{"block on the grid from below", false, true}}) {
        startBlock(*ui, look.belowGrid);
        const double top = look.belowGrid ? 0.0 : kBlockHeight;
        const double rim = look.fromBelow ? top - kBlockHeight : top;
        lookFrom(*ui, look.fromBelow ? -kEyeHeight : kEyeHeight);
        for (const auto& [scheme, theme] :
             {std::pair{app::theme::Scheme::Dark, "dark"}, std::pair{app::theme::Scheme::Light, "light"}}) {
            app::theme::setScheme(scheme);
            const std::string name = std::string(theme) + " " + look.name;
            ui->trigger("Fillet");
            ui->click(gp_Pnt(3, y, rim));
            ui->move(kAway);
            const QImage picked = ui->canvasImage();
            ui->save(name + " fillet");
            ASSERT_FALSE(canvas->chunks().overlaid().empty()) << name << ": preview rounds the picked edge away";
            const int gold = goldSamples(*ui, picked, gp_Pnt(-x, y, rim), gp_Pnt(x, y, rim));
            ui->key(Qt::Key_Escape);
            ASSERT_FALSE(ui->state()["featurePanel"]) << name;

            std::printf("%s: %d of %d edge samples in gold\n", name.c_str(), gold, kRimSamples);
            EXPECT_EQ(gold, kRimSamples) << name << ": grid leaves the picked edge alone";
        }
    }
}

TEST_F(PanelPickPairTest, AHoveredFaceStaysBrightOverTheGridWhereThePreviewTookItAway)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    ASSERT_TRUE(canvas->grid().settings().visible);
    startBlock(*ui, false);
    lookFrom(*ui, kEyeHeight);
    const SchemeReset reset;
    for (const auto& [scheme, theme] :
         {std::pair{app::theme::Scheme::Dark, "dark"}, std::pair{app::theme::Scheme::Light, "light"}}) {
        app::theme::setScheme(scheme);
        ui->trigger("Press Pull");
        ui->click(kTopFace);
        ui->fill("Distance", QString::number(-kPulledIn), false);
        ui->move(kAway);
        const QImage rest = ui->canvasImage();
        ui->move(ui->at(gp_Pnt(kBlockWidth / 2, 6, kBlockHeight - 2.0)));
        const QImage side = ui->canvasImage();
        ui->save(std::string("press pull hover ") + theme);
        ASSERT_EQ(canvas->chunks().highlight().hovered.size(), 1U) << theme;
        const QPointF gone = ui->at(gp_Pnt(kBlockWidth / 2, (kBlockDepth / 2) - 1.0, kBlockHeight - 1.0));
        const QPointF left = ui->at(gp_Pnt(kBlockWidth / 2, 0, 2.0));
        for (const auto& [at, what] : {std::pair{gone, "over the canvas"}, std::pair{left, "over the body"}}) {
            const QRgb plain = medianAt(rest, at);
            const QRgb hovered = medianAt(side, at);
            const QRgb expected = rgbOf(render::highlighted(encodedOf(plain), true, false));
            std::printf("%s %s: rest %s, hovered %s, expected %s\n", theme, what, hex(plain).c_str(),
                        hex(hovered).c_str(), hex(expected).c_str());
            EXPECT_LE(gapOf(expected, hovered), kRuleTolerance) << theme << " " << what;
            EXPECT_GE(gapOf(plain, hovered), kHoverLift) << theme << " " << what << ": hover shows";
        }

        ui->move(ui->at(gp_Pnt(-6, -kBlockDepth / 2, kBlockHeight - 2.0)));
        const QImage front = ui->canvasImage();
        const QPointF arrow = ui->at(gp_Pnt(0, 0, kBlockHeight - kPulledIn)) + kArrowHead;
        EXPECT_GE(gapOf(medianAt(rest, arrow + kBesideArrow), medianAt(front, arrow + kBesideArrow)), kHoverLift)
            << theme << ": hovered face lies behind the arrow";
        EXPECT_LE(gapOf(medianAt(rest, arrow), medianAt(front, arrow)), kColorTolerance)
            << theme << ": and leaves the arrow alone";
        ui->move(kAway);
        ui->key(Qt::Key_Escape);
        ASSERT_FALSE(ui->state()["featurePanel"]) << theme;
    }
}
using PanelPickTest = UiTest;

TEST_F(PanelPickTest, TheFacePressPullMovedShowsOverTheGrid)
{
    render::Viewport* canvas = ui->viewport();
    ASSERT_NE(canvas, nullptr);
    ASSERT_TRUE(canvas->grid().settings().visible);
    startBlock(*ui, true);
    lookFrom(*ui, kEyeHeight);
    const SchemeReset reset;
    for (const auto& [scheme, theme] :
         {std::pair{app::theme::Scheme::Dark, "dark"}, std::pair{app::theme::Scheme::Light, "light"}}) {
        app::theme::setScheme(scheme);
        ui->trigger("Press Pull");
        ui->click(gp_Pnt(5, 3, 0));
        ui->fill("Distance", QString::number(-kPulledIn), false);
        ui->move(kAway);
        const QImage picked = ui->canvasImage();
        ui->save(std::string("moved below the grid ") + theme);
        QImage alone;
        {
            const GridHidden hidden(*canvas);
            ui->frame();
            alone = ui->canvasImage();
        }
        const render::Highlight shown = canvas->chunks().highlight();
        ASSERT_FALSE(shown.selectedDrawn.empty()) << theme;
        canvas->setHighlight({});
        ui->frame();
        const QImage bare = ui->canvasImage();
        canvas->setHighlight(shown);
        ui->key(Qt::Key_Escape);
        ASSERT_FALSE(ui->state()["featurePanel"]) << theme;

        const auto pixelOf = [&](const gp_Pnt& point) { return (ui->at(point) * picked.devicePixelRatio()).toPoint(); };
        const auto onLine = [&](QPoint pixel) {
            return gapOf(bare.pixel(pixel), medianAt(bare, QPointF(pixel) / bare.devicePixelRatio())) >= kLineContrast;
        };
        int faceLines = 0;
        int faceGap = 0;
        int wallLines = 0;
        int wallGap = 0;
        for (int i = 0; i <= kGridSamples; ++i) {
            const double x = 6.0 + (12.0 * i / kGridSamples);
            for (int j = 0; j <= kGridSamples; ++j) {
                const double share = static_cast<double>(j) / kGridSamples;
                const QPoint face = pixelOf(gp_Pnt(x, -8.0 + (16.0 * share), -kPulledIn));
                faceGap = std::max(faceGap, gapOf(picked.pixel(face), alone.pixel(face)));
                faceLines += onLine(face) ? 1 : 0;
                const QPoint wall = pixelOf(gp_Pnt(x, -kBlockDepth / 2, -kPulledIn - 1.0 - (2.0 * share)));
                wallGap = std::max(wallGap, gapOf(picked.pixel(wall), bare.pixel(wall)));
                wallLines += onLine(wall) ? 1 : 0;
            }
        }
        std::printf("%s: %d face samples on grid lines, gap %d, %d wall samples on grid lines, gap %d\n", theme,
                    faceLines, faceGap, wallLines, wallGap);
        EXPECT_GE(faceLines, kLineSamples) << theme << ": grid lines cross the moved face";
        EXPECT_LE(faceGap, kRuleTolerance) << theme << ": moved face keeps the picked face's color under them";
        EXPECT_GE(wallLines, kLineSamples) << theme << ": grid lines cross the wall beside it";
        EXPECT_LE(wallGap, kRuleTolerance) << theme << ": and the wall keeps them";
    }
}

} // namespace
} // namespace kalve137::uitest
