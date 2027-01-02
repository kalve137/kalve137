// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/session/design_session.h"
#include "scenario.h"
#include "ui_test.h"

#include <gtest/gtest.h>

#include <BRepPrimAPI_MakeBox.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include <QAbstractButton>
#include <QCheckBox>
#include <QLabel>

#include <algorithm>
#include <string>
#include <vector>

namespace kalve137::uitest {
namespace {

constexpr double kTolerance = 1e-3;
constexpr int kPreviewWaitMs = 50;
constexpr double kPlate = 40.0 * 30.0 * 8.0;
constexpr double kPost = 20.0 * 14.0 * 20.0;
constexpr double kShared = 10.0 * 14.0 * 8.0;
const gp_Pnt kPlateTop(-15, 0, 8);
const gp_Pnt kPostTop(20, 0, 20);

TopoDS_Shape boxAt(const gp_Pnt& corner, double x, double y, double z)
{
    return BRepPrimAPI_MakeBox(corner, x, y, z).Shape();
}

class PartToolTest : public UiTest {
protected:
    void SetUp() override
    {
        UiTest::SetUp();
        ui->session().edit(QStringLiteral("Import"), [](core::Document& document) {
            document.add(core::ImportFeature{
                "parts.step",
                {{"Plate", boxAt(gp_Pnt(-25, -15, 0), 40, 30, 8)}, {"Post", boxAt(gp_Pnt(5, -7, 0), 20, 14, 20)}}});
        });
        homeView(*ui);
    }

    std::vector<std::string> rows() const
    {
        std::vector<std::string> texts;
        for (const QLabel* label : ui->window().findChildren<QLabel*>("selectionItem")) {
            if (label->isVisible()) {
                texts.push_back(label->text().toStdString());
            }
        }
        return texts;
    }

    bool says(const char* text) const
    {
        return std::ranges::any_of(ui->window().findChildren<QLabel*>(), [&](const QLabel* label) {
            return label->isVisible() && label->text() == QLatin1String(text);
        });
    }
};

using Rows = std::vector<std::string>;

TEST_F(PartToolTest, CombineCutsOneBodyWithAnother)
{
    ui->trigger("Combine");
    EXPECT_TRUE(says("Click the body to keep"));
    ui->click(kPlateTop);
    EXPECT_TRUE(says("Click bodies to combine with Plate"));
    EXPECT_FALSE(ui->button("OK")->isEnabled());
    ui->click(kPostTop);
    EXPECT_EQ(rows(), (Rows{"Target: Plate", "Post"}));
    EXPECT_TRUE(ui->button("OK")->isEnabled());
    ui->save("combine-join");
    ui->choose("Operation", "Cut");
    ui->settle(kPreviewWaitMs);
    ui->save("combine-cut");
    ui->pressButton("OK");

    ASSERT_EQ(ui->session().model().bodies.size(), 1U);
    EXPECT_EQ(ui->session().model().bodies.front().name, "Plate");
    EXPECT_NEAR(volume(*ui), kPlate - kShared, kTolerance);
    ui->trigger("Undo Combine");
    EXPECT_EQ(ui->session().model().bodies.size(), 2U);
}

TEST_F(PartToolTest, CombineTakesSelectedBodiesAndKeepsTheTool)
{
    ui->click(kPostTop);
    ui->click(kPlateTop, Qt::ShiftModifier);
    ui->trigger("Combine");
    EXPECT_EQ(rows(), (Rows{"Target: Post", "Plate"}));
    ui->click(kPostTop);
    EXPECT_EQ(rows(), Rows{"Target: Plate"}) << "Next body takes over when target is taken out";
    ui->click(kPostTop);
    static_cast<QCheckBox*>(ui->button("Keep tools"))->click();
    ui->pressButton("OK");

    ASSERT_EQ(ui->session().model().bodies.size(), 2U);
    EXPECT_NEAR(volume(*ui, 0), kPlate + kPost - kShared, kTolerance);
    EXPECT_NEAR(volume(*ui, 1), kPost, kTolerance);
}

} // namespace
} // namespace kalve137::uitest
