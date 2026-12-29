// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scenario.h"
#include "sketch/sketch.h"
#include "ui_test.h"

#include <QLabel>
#include <QLineEdit>
#include <QRectF>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace kalve137::uitest {
namespace {

using LineTest = UiTest;

constexpr int kSamples = 64;

const QLineEdit* angleBox(UiDriver& ui)
{
    for (const QLineEdit* edit : ui.canvas()->findChildren<QLineEdit*>("sketchInput")) {
        if (edit->isVisible() && edit->text().endsWith(QChar(0x00B0))) {
            return edit;
        }
    }
    return nullptr;
}

void expectClear(UiDriver& ui, const gp_Pnt& from, const gp_Pnt& to)
{
    const QLineEdit* box = angleBox(ui);
    ASSERT_NE(box, nullptr) << "Angle box is showing";
    ASSERT_NE(box->text(), QString::fromUtf8("0.0\u00B0")) << "Line snapped flat";
    const QRectF rect(box->geometry());
    const QPointF a = ui.at(from);
    const QPointF b = ui.at(to);
    for (int i = 0; i <= kSamples; ++i) {
        const QPointF p = a + (b - a) * (static_cast<double>(i) / kSamples);
        ASSERT_FALSE(rect.contains(p)) << "Angle box covers line at " << p.x() << ", " << p.y();
    }
}

TEST_F(LineTest, AngleBoxStaysOffAShallowLine)
{
    ui->trigger("Create Sketch");
    ui->click(ui->originPlane(core::OriginPlane::XY));
    ASSERT_NE(ui->state()["sketch"], 0) << ui->state().dump(2);
    ui->trigger("Line");

    const gp_Pnt start(-60, 0, 0);
    const gp_Pnt joint(60, 15, 0);
    const gp_Pnt end(-60, 25, 0);
    ui->click(start);
    ui->move(ui->at(joint));
    ui->save("shallow first segment");
    expectClear(*ui, start, joint);

    ui->click(joint);
    ui->move(ui->at(end));
    ui->save("sharp fold back");
    expectClear(*ui, joint, end);
    expectClear(*ui, start, joint);
}

TEST_F(LineTest, TypedCornerHoldsWhatWasTyped)
{
    startSketch(*ui, "Line");
    ui->click(gp_Pnt(-30, 0, 0));
    ui->click(gp_Pnt(20, 0, 0));
    ui->move(ui->at(gp_Pnt(0, 25, 0)));
    ui->type("30");
    ui->key(Qt::Key_Tab);
    ui->type("60");
    ui->key(Qt::Key_Return);
    ui->save("corner of 60");

    const sketch::Sketch* s = lastSketch(*ui);
    ASSERT_NE(s, nullptr);
    const auto angle = std::ranges::find_if(
        s->constraints(), [](const auto& entry) { return entry.second.kind == sketch::ConstraintKind::Angle; });
    ASSERT_NE(angle, s->constraints().end());
    EXPECT_NEAR(angle->second.value, 60.0, 1e-9);
    const sketch::Id id = angle->first;
    const std::vector<sketch::Id> lines = angle->second.refs;
    const auto cornerDegrees = [&] {
        const sketch::Sketch& now = *lastSketch(*ui);
        const std::vector<sketch::Id>& first = now.curve(lines[0])->points;
        const std::vector<sketch::Id>& second = now.curve(lines[1])->points;
        const sketch::Vec2 back = now.point(first[0])->pos - now.point(first[1])->pos;
        const sketch::Vec2 out = now.point(second[1])->pos - now.point(second[0])->pos;
        return std::abs(std::atan2(cross(back, out), dot(back, out))) * 180.0 / std::numbers::pi;
    };
    EXPECT_NEAR(cornerDegrees(), 60.0, 1e-6);

    editDimension(*ui, id, "45");
    ui->save("corner of 45");
    EXPECT_NEAR(lastSketch(*ui)->constraint(id)->value, 45.0, 1e-9);
    EXPECT_NEAR(cornerDegrees(), 45.0, 1e-6);
}

TEST_F(LineTest, TypedCornerThatCantBeHeldIsRefused)
{
    startSketch(*ui, "Line");
    ui->click(gp_Pnt(-30, 0, 0));
    ui->click(gp_Pnt(20, 0, 0));
    ui->move(ui->at(gp_Pnt(0, 25, 0)));
    ui->key(Qt::Key_Tab);
    for (const char* refused : {"180", "200", "0", "-30"}) {
        ui->enterValue(refused);
        EXPECT_EQ(lastSketch(*ui)->curves().size(), 1U) << refused;
        const auto errors = ui->canvas()->findChildren<QLabel*>("fieldError");
        const auto shown = std::ranges::find_if(errors, [](const QLabel* label) { return label->isVisible(); });
        ASSERT_NE(shown, errors.end()) << refused;
        EXPECT_EQ((*shown)->text(), QString::fromUtf8("%1\u00B0 is out of range\nAngles go from above 0 to below 180")
                                        .arg(QString::fromLatin1(refused)));
        ui->save("corner refused");
    }
    ui->click(gp_Pnt(0, 25, 0));
    EXPECT_EQ(lastSketch(*ui)->curves().size(), 1U) << "A click takes the refused angle no more than Enter";
    ui->enterValue("90");
    EXPECT_EQ(lastSketch(*ui)->curves().size(), 2U);
}

TEST_F(LineTest, FirstLineTakesAnglesFromZeroToAHalfTurn)
{
    startSketch(*ui, "Line");
    ui->click(gp_Pnt(-10, 0, 0));
    ui->move(ui->at(gp_Pnt(5, 20, 0)));
    ui->type("20");
    ui->key(Qt::Key_Tab);
    ui->enterValue("200");
    EXPECT_TRUE(lastSketch(*ui)->curves().empty());
    ui->enterValue("0");
    const sketch::Sketch* s = lastSketch(*ui);
    ASSERT_EQ(s->curves().size(), 1U);
    const std::vector<sketch::Id>& ends = s->curves().begin()->second.points;
    EXPECT_NEAR(s->point(ends[1])->pos.x - s->point(ends[0])->pos.x, 20.0, 1e-6);
    EXPECT_NEAR(s->point(ends[1])->pos.y, s->point(ends[0])->pos.y, 1e-6);
}

} // namespace
} // namespace kalve137::uitest
