// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui_test.h"

#include "app/session/preferences.h"
#include "app/shell/main_window.h"
#include "app/theme/theme.h"
#include "app/view/camera_commands.h"
#include "app/view/view_cube_arrows.h"
#include "camera/camera.h"
#include "camera/views.h"
#include "render/rhi/viewport.h"
#include "render/view_cube.h"
#include "viewer/occt_view_widget.h"
#include "viewport_ui_support.h"

#include <QAbstractButton>
#include <QApplication>
#include <QColor>
#include <QImage>
#include <QLineF>
#include <QList>
#include <QMouseEvent>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QRgb>
#include <QSignalSpy>
#include <QWidget>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace kalve137::uitest {
namespace {

using ViewCubeTest = UiTest;

constexpr double kFacetFloor = 1.3;
constexpr double kLineFloor = 1.2;
constexpr double kTextFloor = 4.5;
constexpr double kStrokeFloor = 3.0;
constexpr double kBesideLine = 3.0;
constexpr double kBesideCube = 30.0;
constexpr double kInsideCube = 40.0;
constexpr int kMargin = 40;
constexpr int kFacetPixels = 150;
constexpr int kVisibleFacets = 5;
constexpr int kBackgroundRing = 12;
constexpr int kGoldTolerance = 8;
constexpr int kLabelGap = 8;
constexpr int kHoverLabelPixels = 20;
constexpr QPointF kFrontOffset(-0.33, 0.15);
constexpr int kFlightMilliseconds = 800;
constexpr int kNarrowestWindow = 400;
constexpr int kWidestWindow = 1600;
constexpr int kWidthStep = 20;

double luminance(QRgb rgb)
{
    const auto channel = [](int value) {
        const double v = value / 255.0;
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(qRed(rgb)) + 0.7152 * channel(qGreen(rgb)) + 0.0722 * channel(qBlue(rgb));
}

double contrast(QRgb a, QRgb b)
{
    const double first = luminance(a);
    const double second = luminance(b);
    return (std::max(first, second) + 0.05) / (std::min(first, second) + 0.05);
}

bool similar(QRgb a, QRgb b, int tolerance)
{
    return std::abs(qRed(a) - qRed(b)) <= tolerance && std::abs(qGreen(a) - qGreen(b)) <= tolerance &&
           std::abs(qBlue(a) - qBlue(b)) <= tolerance;
}

std::string hex(QRgb rgb)
{
    return QColor(rgb).name().toStdString();
}

struct CubeShot {
    QImage image;
    QRect cube;
    QPointF center;
};

CubeShot shootCube(UiDriver& ui, const std::string& name)
{
    const QRect cube = ui.viewCubeRect().toAlignedRect();
    const QRect area = cube.adjusted(-kMargin, -kMargin, kMargin, kMargin);
    const QPoint corner = ui.canvas()->mapTo(ui.canvas()->window(), area.topLeft());
    const std::filesystem::path folder = ui.save(name).parent_path();
    CubeShot shot{ui.shot().copy(QRect(corner, area.size())).convertToFormat(QImage::Format_RGB32),
                  QRect(QPoint(kMargin, kMargin), cube.size()), ui.viewCubeRect().center() - area.topLeft()};
    shot.image.save(QString::fromStdU16String((folder / (name + " cube.png")).u16string()));
    return shot;
}

struct Facets {
    QRgb canvas = 0;
    std::map<QRgb, int> colors;
};

Facets facetsOf(const CubeShot& shot)
{
    std::map<QRgb, int> inside;
    std::map<QRgb, int> outside;
    const QRect core = shot.image.rect().adjusted(kBackgroundRing, kBackgroundRing, -kBackgroundRing, -kBackgroundRing);
    for (int y = 0; y < shot.image.height(); ++y) {
        for (int x = 0; x < shot.image.width(); ++x) {
            const QRgb rgb = shot.image.pixel(x, y) & RGB_MASK;
            if (shot.cube.contains(x, y)) {
                ++inside[rgb];
            } else if (!core.contains(x, y)) {
                ++outside[rgb];
            }
        }
    }
    Facets facets;
    facets.canvas = std::max_element(outside.begin(), outside.end(), [](const auto& a, const auto& b) {
                        return a.second < b.second;
                    })->first;
    for (const auto& [rgb, count] : inside) {
        if (count >= kFacetPixels && !outside.contains(rgb)) {
            facets.colors[rgb] = count;
        }
    }
    return facets;
}

const std::vector<camera::Vec3>& cornersToward(const camera::Vec3& direction)
{
    return std::ranges::max_element(
               render::cubeFacets(), {},
               [&](const render::CubeFacet& facet) { return dot(facet.normal, normalized(direction)); })
        ->corners;
}

double lineContrast(const CubeShot& shot, const camera::Camera& camera, const camera::Vec3& facet,
                    const camera::Vec3& neighbor)
{
    const render::CubeView view = render::cubeView(camera, {shot.center.x(), shot.center.y()});
    const std::vector<camera::Vec3>& others = cornersToward(neighbor);
    std::vector<QPointF> ends;
    for (const camera::Vec3& corner : cornersToward(facet)) {
        if (std::ranges::find(others, corner) != others.end()) {
            const camera::ScreenPoint at = view.at(corner);
            ends.emplace_back(at.x, at.y);
        }
    }
    const QLineF border(ends.at(0), ends.at(1));
    const QLineF across = border.normalVector().unitVector();
    const auto pixel = [&](double offset) {
        const QPointF at = border.center() + QPointF(across.dx(), across.dy()) * offset;
        return shot.image.pixel(static_cast<int>(std::floor(at.x())), static_cast<int>(std::floor(at.y())));
    };
    double best = 0.0;
    for (const double offset : {-0.5, 0.0, 0.5}) {
        best = std::max(
            best, std::min(contrast(pixel(offset), pixel(-kBesideLine)), contrast(pixel(offset), pixel(kBesideLine))));
    }
    return best;
}

int holesIn(const QImage& image, QRgb fill)
{
    int holes = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = kLabelGap; x < image.width() - kLabelGap; ++x) {
            if (similar(image.pixel(x, y), fill, kGoldTolerance)) {
                continue;
            }
            bool left = false;
            bool right = false;
            for (int d = 1; d <= kLabelGap; ++d) {
                left = left || similar(image.pixel(x - d, y), fill, kGoldTolerance);
                right = right || similar(image.pixel(x + d, y), fill, kGoldTolerance);
            }
            holes += left && right && contrast(image.pixel(x, y), fill) >= kStrokeFloor ? 1 : 0;
        }
    }
    return holes;
}

void expectReadableCube(UiDriver& ui, const app::theme::Palette& palette, const std::string& theme)
{
    if (ui.viewport() == nullptr && !drawsReferenceColors(ui.view())) {
        GTEST_SKIP() << "Old view's cube colors need OpenGL 3.2";
    }
    ui.trigger("Open Sample");
    ui.move(ui.centerOf(ui.canvas()));
    const CubeShot rest = shootCube(ui, theme);
    const Facets facets = facetsOf(rest);
    EXPECT_GE(static_cast<int>(facets.colors.size()), kVisibleFacets) << theme;
    const QRgb label = palette.viewport.cubeLabel.rgb() & RGB_MASK;
    for (const auto& [rgb, count] : facets.colors) {
        EXPECT_GE(contrast(rgb, facets.canvas), kFacetFloor)
            << theme << " facet " << hex(rgb) << " of " << count << " pixels on canvas " << hex(facets.canvas);
        EXPECT_GE(contrast(label, rgb), kTextFloor) << theme << " label " << hex(label) << " on facet " << hex(rgb);
    }

    if (ui.viewport() != nullptr) {
        const std::vector<std::pair<camera::Vec3, camera::Vec3>> merging = {
            {{1.0, -1.0, 1.0}, {1.0, -1.0, 0.0}},
            {{1.0, -1.0, -1.0}, {1.0, 0.0, -1.0}},
            {{1.0, -1.0, -1.0}, {0.0, -1.0, -1.0}},
        };
        for (const auto& [facet, neighbor] : merging) {
            EXPECT_GE(lineContrast(rest, ui.viewport()->camera(), facet, neighbor), kLineFloor)
                << theme << " line from facet " << facet.x << facet.y << facet.z << " to " << neighbor.x << neighbor.y
                << neighbor.z;
        }
    }

    const QRectF cube = ui.viewCubeRect();
    ui.move(cube.center() + QPointF(kFrontOffset.x() * cube.width(), kFrontOffset.y() * cube.height()));
    const CubeShot hovered = shootCube(ui, theme + " hover");
    const QRgb gold = palette.chrome.accentFill.rgb() & RGB_MASK;
    int goldPixels = 0;
    for (int y = 0; y < hovered.image.height(); ++y) {
        for (int x = 0; x < hovered.image.width(); ++x) {
            goldPixels += similar(hovered.image.pixel(x, y), gold, kGoldTolerance) ? 1 : 0;
        }
    }
    EXPECT_GE(goldPixels, kFacetPixels) << theme << " hover gold " << hex(gold) << " is blended";
    EXPECT_GE(holesIn(hovered.image, gold), kHoverLabelPixels) << theme << " hovered label doesn't read on the gold";
    EXPECT_GE(contrast(palette.chrome.onAccentFill.rgb(), gold), kTextFloor) << theme;
    ui.move(ui.centerOf(ui.canvas()));

    ui.trigger("Bottom");
    ui.settle(kFlightMilliseconds);
    shootCube(ui, theme + " bottom");
}

TEST_F(ViewCubeTest, FacetsLabelsAndHoverReadInDark)
{
    expectReadableCube(*ui, app::theme::kDarkPalette, "dark");
}

TEST_F(ViewCubeTest, FacetsLabelsAndHoverReadInLight)
{
    app::Preferences preferences = app::Preferences::load();
    preferences.colorScheme = app::theme::Scheme::Light;
    preferences.save(app::Preferences::load());
    ui = std::make_unique<UiDriver>();
    expectReadableCube(*ui, app::theme::kLightPalette, "light");
}

TEST_F(ViewCubeTest, HoverOverTheCubeKeepsTheModelBehindItQuiet)
{
    if (ui->viewport() == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    ui->move(ui->centerOf(ui->canvas()));
    const QSignalSpy moves(ui->viewport(), &render::Viewport::mouseMoved);
    const QSignalSpy leaves(ui->viewport(), &render::Viewport::mouseLeft);
    const QPointF center = ui->viewCubeRect().center();
    ui->move(center);
    ui->move(center + QPointF(1.0, 1.0));
    EXPECT_EQ(moves.count(), 0);
    EXPECT_EQ(leaves.count(), 1);
    ui->move(ui->centerOf(ui->canvas()));
    EXPECT_EQ(moves.count(), 1);
}

TEST_F(ViewCubeTest, SelectionBehindTheCubeDoesNotShowThroughIt)
{
    render::Viewport* canvas = ui->viewport();
    if (canvas == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    ui->trigger("Open Sample");
    const QRectF cube = ui->viewCubeRect();
    ui->window().cameraCommands()->navigate([&](camera::Camera& camera, const camera::Viewport&) {
        const camera::Vec3 under =
            camera.unproject({(2.0 * cube.center().x() / canvas->width()) - 1.0,
                              1.0 - (2.0 * cube.center().y() / canvas->height()), camera.project(camera.center()).z});
        const camera::Vec3 shift = camera.center() - under;
        return camera.setEyeAndCenter(camera.eye() + shift, camera.center() + shift);
    });
    ui->settle();
    const QPointF beside(cube.right() + kBesideCube, cube.center().y());
    const auto shoot = [&] {
        ui->move(ui->centerOf(canvas));
        return ui->shot();
    };
    const auto changedInside = [&](const QImage& a, const QImage& b) {
        const QPointF center = canvas->mapTo(canvas->window(), cube.center());
        int changed = 0;
        for (int y = 0; y < a.height(); ++y) {
            for (int x = 0; x < a.width(); ++x) {
                const bool inside = QLineF(center, QPointF(x, y)).length() < kInsideCube;
                changed += inside && a.pixel(x, y) != b.pixel(x, y) ? 1 : 0;
            }
        }
        return changed;
    };
    const QImage plain = shoot();
    ui->click(beside);
    EXPECT_EQ(changedInside(plain, shoot()), 0);
    const ViewCubeHidden cubeOff(*canvas);
    const QImage selected = shoot();
    ui->click(ui->centerOf(canvas));
    EXPECT_GT(changedInside(selected, shoot()), kFacetPixels) << "selection reaches under the cube";
}

TEST_F(ViewCubeTest, ArrowsShowNearTheCubeAndTurnWithoutZooming)
{
    const auto camera = [this] {
        return ui->viewport() != nullptr ? ui->viewport()->camera() : ui->view().currentCamera();
    };
    const auto point = [this](QPointF at) {
        QMouseEvent event(QEvent::MouseMove, at, ui->canvas()->mapToGlobal(at), Qt::NoButton, Qt::NoButton, {});
        QApplication::sendEvent(ui->canvas(), &event);
    };
    ui->trigger("Open Sample");
    const auto arrow = [this](const char* name) {
        const QList<QAbstractButton*> buttons = ui->canvas()->findChildren<QAbstractButton*>();
        const auto found =
            std::ranges::find_if(buttons, [&](const auto* button) { return button->accessibleName() == name; });
        return found == buttons.end() ? nullptr : *found;
    };
    for (const char* name :
         {"Turn Up", "Turn Down", "Turn Left", "Turn Right", "Roll Clockwise", "Roll Counterclockwise"}) {
        QAbstractButton* button = arrow(name);
        ASSERT_NE(button, nullptr) << name;
        ui->trigger("Home");
        ui->settle();
        const QRectF cube = ui->viewCubeRect();
        const QPointF beside(cube.center().x(), cube.top() - app::kArrowHoverMargin + 2.0);
        point(beside);
        EXPECT_TRUE(button->isHidden()) << name << " in the home view";
        ui->trigger("Front");
        ui->settle();
        point(beside);
        EXPECT_FALSE(button->isHidden()) << name;
        point(beside - QPointF(0.0, 4.0));
        EXPECT_TRUE(button->isHidden()) << name << " outside the hover zone";
        const camera::Camera before = camera();
        button->click();
        ui->settle();
        const camera::Camera after = camera();
        EXPECT_NEAR(after.scale(), before.scale(), 1e-9 * before.scale()) << name;
        EXPECT_TRUE(camera::facesStandardView(after)) << name;
        EXPECT_GT(camera::distance(after.up(), before.up()) + camera::distance(after.direction(), before.direction()),
                  1.0)
            << name;
    }
}

TEST_F(ViewCubeTest, LowerTurnArrowFitsUnderTheCubeAtEveryWidth)
{
    if (ui->viewport() == nullptr) {
        GTEST_SKIP() << "Runs with KALVE137_VIEW=new";
    }
    const auto* bar = ui->window().findChild<QWidget*>("navBar");
    ASSERT_NE(bar, nullptr);
    int switches = 0;
    double lastGap = 0.0;
    for (int width = kNarrowestWindow; width <= kWidestWindow; width += kWidthStep) {
        ui->window().resize(width, ui->window().minimumHeight());
        ui->settle();
        const QRectF cube = ui->viewCubeRect();
        QRectF arrow(0.0, 0.0, app::kArrowHitSize, app::kArrowHitSize);
        arrow.moveCenter({cube.center().x(), cube.bottom() + app::kArrowDistance});
        EXPECT_LE(arrow.bottom(), ui->canvas()->height()) << width;
        EXPECT_LE(cube.bottom() + app::kArrowHoverMargin, ui->canvas()->height()) << width;
        EXPECT_FALSE(arrow.intersects(QRectF(bar->geometry()))) << width;
        const double gap = ui->canvas()->height() - cube.bottom();
        switches += gap != lastGap && width != kNarrowestWindow ? 1 : 0;
        lastGap = gap;
    }
    EXPECT_EQ(switches, 1);
}

} // namespace
} // namespace kalve137::uitest
