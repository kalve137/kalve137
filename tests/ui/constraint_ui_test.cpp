// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scenario.h"
#include "ui_test.h"

#include "app/session/design_session.h"
#include "core/document.h"
#include "core/feature.h"
#include "sketch/sketch.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <variant>
#include <vector>

namespace kalve137::uitest {
namespace {

using ConstraintTest = UiTest;

constexpr double kTolerance = 1e-6;

TEST_F(ConstraintTest, ConcentricJoinsTwoCircleCenters)
{
    ui->trigger("Create Sketch");
    ui->click(ui->originPlane(core::OriginPlane::XY));
    ASSERT_NE(ui->state()["sketch"], 0) << ui->state().dump(2);
    ui->trigger("Circle");
    ui->click(gp_Pnt(-20, 0, 0));
    ui->click(gp_Pnt(-10, 0, 0));
    ui->click(gp_Pnt(25, 5, 0));
    ui->click(gp_Pnt(31, 5, 0));

    ui->trigger("Concentric");
    ui->click(gp_Pnt(-10, 0, 0));
    ui->click(gp_Pnt(31, 5, 0));
    ui->save("concentric");
    ui->trigger("Finish Sketch");

    ASSERT_FALSE(ui->document().features().empty());
    const auto* feature = std::get_if<core::SketchFeature>(&ui->document().features().back().data);
    ASSERT_NE(feature, nullptr);
    const sketch::Sketch& s = feature->sketch;
    std::vector<sketch::Id> centers;
    for (const auto& [id, curve] : s.curves()) {
        ASSERT_EQ(curve.kind, sketch::CurveKind::Circle);
        centers.push_back(curve.points.front());
    }
    ASSERT_EQ(centers.size(), 2U);
    int joins = 0;
    for (const auto& [id, constraint] : s.constraints()) {
        if (constraint.kind == sketch::ConstraintKind::Coincident) {
            EXPECT_EQ(constraint.refs.size(), 2U);
            EXPECT_TRUE(std::ranges::is_permutation(constraint.refs, centers));
            ++joins;
        }
    }
    EXPECT_EQ(joins, 1);
    const sketch::Vec2 a = s.point(centers[0])->pos;
    const sketch::Vec2 b = s.point(centers[1])->pos;
    EXPECT_NEAR(a.x, b.x, kTolerance);
    EXPECT_NEAR(a.y, b.y, kTolerance);
}

TEST_F(ConstraintTest, FixTakesLinesAndCirclesThatHaveConstraints)
{
    sketchRectangle(*ui, core::OriginPlane::XY, gp_Pnt(-20, -10, 0), gp_Pnt(20, 10, 0));
    core::FeatureId id = 0;
    sketch::Id bottom = 0;
    sketch::Id circle = 0;
    sketch::Id width = 0;
    ui->session().edit(QStringLiteral("Dimensions"), [&](core::Document& document) {
        id = document.features().back().id;
        sketch::Sketch& s = std::get<core::SketchFeature>(document.find(id)->data).sketch;
        bottom = s.curves().begin()->first;
        width = s.addConstraint(sketch::ConstraintKind::Distance, {bottom}, 40.0);
        circle = s.addCircle(s.addPoint({0.0, 0.0}), 5.0);
        s.addConstraint(sketch::ConstraintKind::Diameter, {circle}, 10.0);
    });
    ui->doubleClick(ui->timelineChip(id));
    ASSERT_EQ(ui->state()["sketch"], id) << ui->state().dump(2);
    ui->trigger("Fix");
    ui->click(gp_Pnt(8, -10, 0));
    EXPECT_TRUE(lastSketch(*ui)->curve(bottom)->fixed) << ui->statusText().toStdString();
    ui->click(gp_Pnt(5, 0, 0));
    EXPECT_TRUE(lastSketch(*ui)->curve(circle)->fixed) << ui->statusText().toStdString();
    ui->save("fixed line and circle");

    const std::size_t constraints = lastSketch(*ui)->constraints().size();
    ui->trigger("Horizontal");
    ui->click(gp_Pnt(8, -10, 0));
    EXPECT_EQ(lastSketch(*ui)->constraints().size(), constraints) << "A constraint that adds nothing is still refused";
    editDimension(*ui, width, "50");
    EXPECT_NEAR(lastSketch(*ui)->constraint(width)->value, 40.0, kTolerance) << "A fixed line keeps its length";

    ui->trigger("Fix");
    ui->click(gp_Pnt(8, -10, 0));
    EXPECT_FALSE(lastSketch(*ui)->curve(bottom)->fixed);
}

} // namespace
} // namespace kalve137::uitest
