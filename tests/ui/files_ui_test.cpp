// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scenario.h"
#include "ui_test.h"

#include "app/session/design_session.h"
#include "app/shell/main_window.h"
#include "app/shell/startup_options.h"
#include "render/rhi/viewport.h"
#include "viewer/occt_view_widget.h"

#include <QAbstractButton>
#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QSize>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTest>
#include <QToolButton>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <system_error>

namespace kalve137::uitest {
namespace {

constexpr double kTolerance = 1e-3;
constexpr QSize kStartupWindowSize{1000, 700};
constexpr int kStartupOpenMs = 20000;

constexpr int kLateResultMs = 200;

using FilesTest = UiTest;

std::filesystem::path sample()
{
    return std::filesystem::path(KALVE137_SOURCE_DIR) / "assets" / "samples" / "dodecahedron.k137";
}

QToolButton* openCancel(app::MainWindow& window)
{
    for (QToolButton* button : window.findChildren<QToolButton*>()) {
        if (button->toolTip().startsWith(QStringLiteral("Stop opening"))) {
            return button;
        }
    }
    return nullptr;
}

TEST_F(FilesTest, SavesReopensExportsAndImports)
{
    block(*ui);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ASSERT_TRUE(std::filesystem::exists(design)) << ui->state().dump(2);
    EXPECT_FALSE(ui->state()["dirty"]);
    EXPECT_NE(ui->state()["title"].get<std::string>().find("part"), std::string::npos);

    ui->trigger("New Design");
    EXPECT_TRUE(ui->document().features().empty());

    answerFile(design);
    ui->trigger("Open Design...");
    ASSERT_TRUE(ui->window().waitUntilOpened());
    ASSERT_EQ(ui->document().features().size(), 2U) << ui->state().dump(2);
    EXPECT_NEAR(volume(*ui), kBlockVolume, kTolerance);
    ui->save("reopened");

    const std::filesystem::path step = scratch() / "part.step";
    answerFile(step);
    ui->trigger("Export STEP...");
    ASSERT_TRUE(std::filesystem::exists(step));
    EXPECT_GT(std::filesystem::file_size(step), 0U);

    const std::filesystem::path stl = scratch() / "part.stl";
    answerFile(stl);
    ui->trigger("Export STL...");
    ASSERT_TRUE(std::filesystem::exists(stl));
    EXPECT_GT(std::filesystem::file_size(stl), 0U);

    ui->trigger("New Design");
    answerFile(step);
    answerDialog([](QWidget& widget) { EXPECT_EQ(widget.windowTitle(), QStringLiteral("Import STEP")); });
    ui->trigger("Import STEP...");
    ui->settle(500);
    EXPECT_LE(pendingAnswers(), 1U);
    ASSERT_EQ(ui->state()["bodies"].size(), 1U) << ui->state().dump(2);
    EXPECT_NEAR(volume(*ui), kBlockVolume, kTolerance);
    ui->save("imported");
}

TEST_F(FilesTest, OpenStartsInTheLastUsedFolder)
{
    block(*ui);
    answerFile(scratch() / "part.k137");
    ui->trigger("Save");
    ui->trigger("New Design");

    QString start;
    answerDialog([&start](QWidget& widget) {
        if (const auto* dialog = qobject_cast<QFileDialog*>(&widget)) {
            start = dialog->directory().absolutePath();
        }
        widget.close();
    });
    ui->trigger("Open Design...");
    std::error_code ec;
    EXPECT_TRUE(std::filesystem::equivalent(std::filesystem::path(start.toStdU16String()), scratch(), ec))
        << start.toStdString();
    EXPECT_TRUE(ui->document().features().empty());
}

TEST_F(FilesTest, VersionHistoryMarksRestoreAsPrimary)
{
    block(*ui);
    answerFile(scratch() / "part.k137");
    ui->trigger("Save");
    ui->trigger("Undo");
    ui->trigger("Save");

    bool gold = false;
    answerDialog([&gold](QWidget& widget) {
        for (QPushButton* button : widget.findChildren<QPushButton*>()) {
            if (button->text() == QStringLiteral("Restore")) {
                gold = paintsAccent(*button);
            }
        }
        widget.close();
    });
    ui->trigger("Version History...");
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_TRUE(gold);
}

TEST_F(FilesTest, NewDesignAsksBeforeDroppingChanges)
{
    block(*ui);
    answerMessage(QMessageBox::Cancel);
    ui->trigger("New Design");
    EXPECT_EQ(ui->document().features().size(), 2U);

    QString discardText;
    answerDialog([&discardText](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        discardText = box->button(QMessageBox::Discard)->text();
        EXPECT_EQ(box->defaultButton(), box->button(QMessageBox::Save));
        EXPECT_TRUE(paintsAccent(*box->button(QMessageBox::Save)));
        EXPECT_FALSE(paintsAccent(*box->button(QMessageBox::Discard)));
        box->button(QMessageBox::Discard)->click();
    });
    ui->trigger("New Design");
    EXPECT_EQ(discardText, QStringLiteral("Don't Save"));
    EXPECT_TRUE(ui->document().features().empty());
    EXPECT_FALSE(ui->state()["dirty"]);
}

TEST_F(FilesTest, ClosingTheRecoveryPromptKeepsTheAutosave)
{
    block(*ui);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ui.reset();

    const std::filesystem::path folder =
        std::filesystem::path(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).toStdU16String()) /
        "recovery";
    std::filesystem::create_directories(folder);
    const std::filesystem::path recovery = folder / "manual-recovery.k137";
    std::filesystem::copy_file(design, recovery);

    const auto closeAndCheck = [](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        EXPECT_EQ(box->windowTitle(), QStringLiteral("Recover Design"));
        EXPECT_NE(box->escapeButton(), nullptr) << "Close button is disabled without an escape button";
        EXPECT_EQ(box->defaultButton()->text(), QStringLiteral("Recover"));
        EXPECT_TRUE(paintsAccent(*box->defaultButton()));
        box->close();
    };
    answerDialog(closeAndCheck);
    ui = std::make_unique<UiDriver>();
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_TRUE(std::filesystem::exists(recovery)) << "Closing prompt must not delete autosave";
    EXPECT_TRUE(ui->document().features().empty());
    ui.reset();

    answerDialog([](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        for (QAbstractButton* button : box->buttons()) {
            if (button->text() == QStringLiteral("Discard")) {
                button->click();
                return;
            }
        }
        ADD_FAILURE() << "No Discard button";
        box->close();
    });
    ui = std::make_unique<UiDriver>();
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_FALSE(std::filesystem::exists(recovery));
}

TEST_F(FilesTest, OpenSampleOpensAnUntitledCopyOfTheDodecahedron)
{
    ui->trigger("Open Sample");
    const nlohmann::json state = ui->state();
    ASSERT_EQ(state["bodies"].size(), 1U) << state.dump(2);
    EXPECT_EQ(state["bodies"][0]["faces"], 12) << state.dump(2);
    EXPECT_FALSE(state["dirty"]);
    EXPECT_NE(state["title"].get<std::string>().find("Untitled"), std::string::npos) << state["title"];
    ui->save("sample");

    const std::filesystem::path copy = scratch() / "dodecahedron.k137";
    answerFile(copy);
    ui->trigger("Save");
    EXPECT_TRUE(std::filesystem::exists(copy));
    EXPECT_EQ(pendingAnswers(), 0U);
}

TEST_F(FilesTest, OpenRunsBehindTheWindowAndLocksEditingUntilDone)
{
    ui->window().openDesignAt(sample());
    EXPECT_TRUE(ui->window().isOpening());
    EXPECT_FALSE(ui->window().centralWidget()->isEnabled());
    EXPECT_FALSE(ui->action("Save")->isEnabled());
    ASSERT_NE(openCancel(ui->window()), nullptr);
    EXPECT_FALSE(openCancel(ui->window())->isHidden());
    EXPECT_EQ(ui->statusText(), QStringLiteral("Opening dodecahedron.k137..."));

    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_FALSE(ui->window().isOpening());
    EXPECT_TRUE(ui->window().centralWidget()->isEnabled());
    EXPECT_TRUE(ui->action("Save")->isEnabled());
    EXPECT_TRUE(openCancel(ui->window())->isHidden());
    EXPECT_EQ(ui->state()["bodies"].size(), 1U) << ui->state().dump(2);
    EXPECT_FALSE(ui->state()["dirty"]);
    EXPECT_EQ(ui->statusText(), QStringLiteral("Opened dodecahedron.k137"));
}

TEST_F(FilesTest, CancelingAnOpenKeepsTheCurrentDesign)
{
    block(*ui);
    ui->window().openDesignAt(sample());
    openCancel(ui->window())->click();

    EXPECT_FALSE(ui->window().isOpening());
    EXPECT_FALSE(ui->window().waitUntilOpened());
    ui->settle(kLateResultMs);
    EXPECT_EQ(ui->document().features().size(), 2U) << ui->state().dump(2);
    EXPECT_NEAR(volume(*ui), kBlockVolume, kTolerance);
    EXPECT_TRUE(ui->window().centralWidget()->isEnabled());
    EXPECT_EQ(ui->statusText(), QStringLiteral("Opening canceled"));
}

TEST_F(FilesTest, ALaterOpenSupersedesTheRunningOne)
{
    block(*ui);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ui->trigger("New Design");

    int finished = 0;
    QObject::connect(&ui->window(), &app::MainWindow::openingFinished, [&finished] { ++finished; });
    ui->window().openDesignAt(sample());
    ui->window().openDesignAt(design);
    ASSERT_TRUE(ui->window().waitUntilOpened());
    ui->settle(kLateResultMs);

    EXPECT_EQ(finished, 1);
    EXPECT_EQ(ui->document().features().size(), 2U) << ui->state().dump(2);
    EXPECT_NE(ui->state()["title"].get<std::string>().find("part"), std::string::npos) << ui->state()["title"];
}

TEST_F(FilesTest, AFailedOpenKeepsTheCurrentDesignAndSaysWhy)
{
    block(*ui);
    const std::filesystem::path broken = scratch() / "broken.k137";
    std::ofstream(broken) << "not a design";
    allowProblem("Open Failed");

    QString title;
    answerDialog([&title](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        title = box->windowTitle();
        EXPECT_FALSE(box->text().isEmpty());
        box->close();
    });
    ui->window().openDesignAt(broken);
    EXPECT_FALSE(ui->window().waitUntilOpened());
    ui->settle();

    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_EQ(title, QStringLiteral("Open Failed"));
    EXPECT_EQ(ui->document().features().size(), 2U) << ui->state().dump(2);
    EXPECT_TRUE(ui->state()["dirty"]);
    EXPECT_TRUE(ui->window().centralWidget()->isEnabled());
}

TEST_F(FilesTest, RecoveringRemovesTheAutosaveOnceTheDesignIsBack)
{
    block(*ui);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ui.reset();

    const std::filesystem::path folder =
        std::filesystem::path(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).toStdU16String()) /
        "recovery";
    std::filesystem::create_directories(folder);
    const std::filesystem::path recovery = folder / "manual-recovery.k137";
    std::filesystem::copy_file(design, recovery);

    answerDialog([](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        box->defaultButton()->click();
    });
    ui = std::make_unique<UiDriver>();
    ASSERT_TRUE(ui->window().waitUntilOpened());

    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_FALSE(std::filesystem::exists(recovery));
    EXPECT_EQ(ui->document().features().size(), 2U) << ui->state().dump(2);
    EXPECT_TRUE(ui->state()["dirty"]);
}

TEST_F(FilesTest, ADesignFromTheCommandLineOpensAfterTheWindowHasDrawn)
{
    app::MainWindow window(app::startupFromEnvironment());
    window.setAttribute(Qt::WA_DontShowOnScreen);
    window.resize(kStartupWindowSize);
    const auto* session = window.findChild<app::DesignSession*>();
    ASSERT_NE(session, nullptr);
    std::optional<QSize> lastEmptyFrame;
    const auto recordFrame = [&](const QWidget& view) {
        if (session->document().features().empty()) {
            lastEmptyFrame = view.size();
        }
    };
    if (render::Viewport* canvas = window.viewport()) {
        QObject::connect(canvas, &render::Viewport::ready, &window, [&, canvas] { recordFrame(*canvas); });
    } else {
        viewer::OcctViewWidget* view = window.oldView();
        QObject::connect(view, &viewer::OcctViewWidget::rendered, &window, [&, view] { recordFrame(*view); });
    }

    window.openDesignWhenShown(std::filesystem::path(KALVE137_SOURCE_DIR) / "assets" / "samples" / "dodecahedron.k137");
    EXPECT_EQ(window.statusBar()->currentMessage(), QStringLiteral("Opening dodecahedron.k137..."));
    window.show();
    ASSERT_TRUE(QTest::qWaitFor([&] { return !session->document().features().empty(); }, kStartupOpenMs));

    ASSERT_TRUE(lastEmptyFrame.has_value()) << "Design loaded before the window drew";
    EXPECT_EQ(*lastEmptyFrame, window.centralWidget()->size());
    EXPECT_EQ(window.statusBar()->currentMessage(), QStringLiteral("Opened dodecahedron.k137"));
}

} // namespace
} // namespace kalve137::uitest
