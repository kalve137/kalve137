// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scenario.h"
#include "ui_test.h"

#include "app/diagnostics/problem_report.h"
#include "app/panels/parameters_dialog.h"
#include "app/session/autosave.h"
#include "app/session/design_load.h"
#include "app/session/design_loader.h"
#include "app/session/design_session.h"
#include "app/shell/main_window.h"
#include "app/shell/startup_options.h"
#include "app/theme/theme.h"
#include "app/view/camera_commands.h"
#include "core/history.h"
#include "core/serialization.h"
#include "core/shape_store.h"
#include "geometry/exchange.h"
#include "geometry/shapes.h"
#include "log/log.h"
#include "log/report_zip.h"
#include "render/rhi/viewport.h"
#include "viewer/occt_view_widget.h"

#include <AIS_InteractiveContext.hxx>
#include <NCollection_List.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Shape.hxx>

#include <QAbstractButton>
#include <QAction>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileOpenEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSize>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTest>
#include <QTimer>
#include <QToolButton>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace kalve137::uitest {
namespace {

constexpr double kTolerance = 1e-3;
constexpr QSize kStartupWindowSize{1000, 700};
constexpr int kStartupOpenMs = 20000;

constexpr int kLateResultMs = 200;
constexpr int kStatusTimeoutMs = 10000;
constexpr int kNarrowWindowWidth = 640;
constexpr double kBoxSide = 20.0;
constexpr auto kHoldPoll = std::chrono::milliseconds(1);
constexpr auto kOutliveWindow = std::chrono::milliseconds(500);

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

QString surfaceNotice(const app::MainWindow& window)
{
    const auto* notice = window.findChild<QLabel*>("surfaceParts");
    return notice != nullptr && notice->isVisible() ? notice->text() : QString();
}

std::set<std::string> enabledActions(const app::MainWindow& window)
{
    std::set<std::string> names;
    for (const QAction* action : window.findChildren<QAction*>()) {
        const auto* menu = qobject_cast<const QMenu*>(action->parent());
        const bool diagnostics = menu != nullptr && menu->title() == QStringLiteral("&Diagnostics");
        const QString name = action->text().isEmpty() ? action->shortcut().toString() : action->text().remove('&');
        if (action->isEnabled() && !name.isEmpty() && action->menu() == nullptr && !diagnostics) {
            names.insert(name.toStdString());
        }
    }
    return names;
}

struct HeldOpen {
    std::atomic<bool> running = false;
    std::atomic<bool> stopped = false;
    std::atomic<bool> release = false;
    std::atomic<bool> returned = false;
};

std::shared_ptr<HeldOpen> openHeld(UiDriver& ui, const std::filesystem::path& design)
{
    auto held = std::make_shared<HeldOpen>();
    QObject::connect(&ui.session(), &QObject::destroyed, [held] { held->release = true; });
    ui.window().openDesignAt(design);
    ui.window().findChild<app::DesignLoader*>()->start([held, design](app::LoadProgress& progress) {
        std::unique_ptr<app::LoadedDesign> loaded = app::readDesign(design, progress);
        app::prepareDesign(*loaded, progress);
        held->running = true;
        while (!held->release) {
            held->stopped = progress.stopped();
            std::this_thread::sleep_for(kHoldPoll);
        }
        std::this_thread::sleep_for(kOutliveWindow);
        held->returned = true;
        return loaded;
    });
    return held;
}

void answerOnceLoaded(const std::shared_ptr<HeldOpen>& held, QMessageBox::StandardButton button)
{
    answerDialog([held, button](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        held->release = true;
        EXPECT_TRUE(QTest::qWaitFor([&held] { return held->returned.load(); }, kStartupOpenMs));
        QTest::qWait(kLateResultMs);
        box->button(button)->click();
    });
}

std::filesystem::path copySample(const std::filesystem::path& folder)
{
    std::filesystem::path copy = folder / "opened.k137";
    std::filesystem::copy_file(sample(), copy);
    return copy;
}

void requestOpen(const std::filesystem::path& design)
{
    QFileOpenEvent event(QString::fromStdU16String(design.u16string()));
    QCoreApplication::sendEvent(qApp, &event);
}

std::filesystem::path recoveryFolder()
{
    return std::filesystem::path(
               QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).toStdU16String()) /
           "recovery";
}

std::filesystem::path plantRecovery(const std::filesystem::path& design, const std::string& name)
{
    std::filesystem::create_directories(recoveryFolder());
    std::filesystem::path recovery = recoveryFolder() / (name + ".k137");
    std::filesystem::copy_file(design, recovery);
    return recovery;
}

void drawFrame(UiDriver& ui)
{
    if (render::Viewport* canvas = ui.viewport()) {
        emit canvas->frameSubmitted();
    } else {
        ui.window().centralWidget()->update();
    }
}

std::vector<std::filesystem::path> recoveries()
{
    std::vector<std::filesystem::path> found;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(recoveryFolder(), ec)) {
        if (entry.path().extension() == ".k137") {
            found.push_back(entry.path());
        }
    }
    return found;
}

void answerRecovery(const QString& choice)
{
    answerDialog([choice](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        EXPECT_EQ(box->windowTitle(), QStringLiteral("Recover Design"));
        for (QAbstractButton* button : box->buttons()) {
            if (button->text() == choice) {
                button->click();
                return;
            }
        }
        ADD_FAILURE() << "No " << choice.toStdString() << " button";
        box->close();
    });
}

QTimer* autosaveTimer(UiDriver& ui)
{
    return ui.window().findChild<app::Autosave*>()->findChild<QTimer*>();
}

void importBoxes(UiDriver& ui, int count)
{
    ui.session().edit(QStringLiteral("Import"), [count](core::Document& document) {
        for (int i = 1; i <= count; ++i) {
            document.add(
                core::ImportFeature{"box.step", {{"Box", geometry::makeBox(kBoxSide * i, kBoxSide, kBoxSide)}}});
        }
    });
}

std::size_t displayedObjects(viewer::OcctViewWidget& view)
{
    NCollection_List<Handle(AIS_InteractiveObject)> shown;
    view.aisContext()->DisplayedObjects(shown);
    return static_cast<std::size_t>(shown.Size());
}

TEST_F(FilesTest, SavesReopensExportsAndImports)
{
    block(*ui);
    const core::FeatureId sketch = ui->document().features().front().id;
    const core::BodyKey body = ui->session().model().bodies.front().key();
    const auto expectVisibility = [&](bool changed) {
        EXPECT_EQ(ui->session().isOriginVisible(), changed);
        EXPECT_EQ(ui->action("Show Origin")->isChecked(), changed);
        EXPECT_EQ(ui->session().isVisible(sketch), changed);
        EXPECT_EQ(ui->session().isBodyVisible(body), !changed);
    };
    expectVisibility(false);
    ui->session().setOriginVisible(true);
    ui->session().setVisible(sketch, true);
    ui->session().setBodyVisible(body, false);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ASSERT_TRUE(std::filesystem::exists(design)) << ui->state().dump(2);
    EXPECT_FALSE(ui->state()["dirty"]);
    EXPECT_NE(ui->state()["title"].get<std::string>().find("part"), std::string::npos);

    ui->trigger("New Design");
    EXPECT_TRUE(ui->document().features().empty());
    EXPECT_FALSE(ui->session().isOriginVisible());

    std::optional<std::size_t> firstDisplayed;
    std::optional<std::pair<std::size_t, std::size_t>> firstBodies;
    if (render::Viewport* canvas = ui->viewport()) {
        QObject::connect(canvas, &render::Viewport::sceneChanged, &ui->window(), [&, canvas] {
            const snapshot::Scene& scene = canvas->scene();
            if (!firstBodies && scene.bodies.size() + scene.hidden.size() > 0) {
                firstBodies = {scene.bodies.size(), scene.hidden.size()};
            }
        });
    } else {
        QObject::connect(&ui->view(), &viewer::OcctViewWidget::rendered, &ui->window(), [&] {
            if (!firstDisplayed && !ui->document().features().empty()) {
                firstDisplayed = displayedObjects(ui->view());
            }
        });
    }
    answerFile(design);
    ui->trigger("Open Design...");
    ASSERT_TRUE(ui->window().waitUntilOpened());
    ui->settle();
    expectVisibility(true);
    EXPECT_FALSE(ui->state()["dirty"]);
    if (ui->viewport() != nullptr) {
        EXPECT_EQ(firstBodies, std::pair(std::size_t{0}, std::size_t{1}))
            << "bodies shown and hidden in first scene with bodies";
    } else {
        EXPECT_EQ(firstDisplayed, displayedObjects(ui->view())) << "first frame shows what stays";
    }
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
    EXPECT_EQ(surfaceNotice(ui->window()), QString()) << "The file holds solids only";
    ui->save("imported");
}

TEST_F(FilesTest, WorkSurvivesFolderAndFileNamesWithAnyLetters)
{
    const std::filesystem::path name = u8"d\u0117\u017e\u0117-\u90e8\u54c1";
    const QString shown = QString::fromStdU16String(name.u16string());
    const std::filesystem::path folder = scratch() / name;
    std::filesystem::create_directories(folder);
    const auto file = [&](const char* extension) {
        std::filesystem::path path = folder / name;
        path += extension;
        return path;
    };
    const auto logged = [](const std::string& text) {
        return std::ranges::any_of(log::recentLines(),
                                   [&](const std::string& line) { return line.find(text) != std::string::npos; });
    };
    const QStatusBar& bar = *ui->window().statusBar();

    block(*ui);
    for (const char* extension : {".step", ".stl"}) {
        answerFile(file(extension));
        ui->trigger(QStringLiteral("Export %1...").arg(QString(extension + 1).toUpper()));
        EXPECT_EQ(bar.currentMessage(), QStringLiteral("Exported %1%2").arg(shown, QString(extension)));
        ASSERT_TRUE(std::filesystem::exists(file(extension)));
        EXPECT_GT(std::filesystem::file_size(file(extension)), 0U);
    }
    ui->session().markSaved({});
    ui->trigger("New Design");

    answerFile(file(".step"));
    ui->trigger("Import STEP...");
    EXPECT_EQ(bar.currentMessage(), QStringLiteral("Imported %1.step").arg(shown));
    drawFrame(*ui);
    ui->settle(kLateResultMs);
    ASSERT_EQ(ui->state()["bodies"].size(), 1U) << ui->state().dump(2);
    EXPECT_NEAR(volume(*ui), kBlockVolume, kTolerance);
    const std::string step = log::utf8(file(".step").filename());
    EXPECT_TRUE(logged("Read " + step + ": ")) << "The log misses the import";
    EXPECT_TRUE(logged("Imported " + step + ": ")) << "The log misses the first frame";

    const std::filesystem::path design = file(".k137");
    answerFile(design);
    ui->trigger("Save");
    ASSERT_TRUE(std::filesystem::exists(design)) << ui->state().dump(2);
    importBoxes(*ui, 1);
    ui->trigger("Save");
    EXPECT_FALSE(ui->state()["dirty"]);
    ASSERT_EQ(core::versions(design).size(), 1U);
    answerDialog([](QWidget& widget) {
        for (QPushButton* button : widget.findChildren<QPushButton*>()) {
            if (button->text() == QStringLiteral("Restore")) {
                button->click();
            }
        }
    });
    ui->trigger("Version History...");
    EXPECT_EQ(ui->state()["bodies"].size(), 1U) << "The first version is not back";

    QTimer* timer = autosaveTimer(*ui);
    timer->start(0);
    ASSERT_TRUE(QTest::qWaitFor([timer] { return !timer->isActive(); }));
    ui.reset();
    answerRecovery("Recover");
    ui = std::make_unique<UiDriver>();
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(ui->state()["bodies"].size(), 1U) << ui->state().dump(2);
    EXPECT_EQ(ui->session().path(), design);
    ui->trigger("Save");
    EXPECT_EQ(core::versions(design).size(), 2U);

    ui->trigger("New Design");
    ui->window().openDesignWhenShown(design);
    drawFrame(*ui);
    EXPECT_TRUE(QTest::qWaitFor([this] { return ui->window().isOpening(); }, kStartupOpenMs));
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(ui->session().path(), design);
    EXPECT_NEAR(volume(*ui), kBlockVolume, kTolerance);

    app::ProblemReport report;
    report.design = design;
    log::writeZip(file(".zip"), app::reportEntries(report));
    const std::vector<std::string> packed = log::zipEntries(file(".zip"));
    EXPECT_EQ(std::ranges::count(packed, "design/" + log::utf8(design.filename())), 1);
}

TEST_F(FilesTest, ImportSaysHowManyPartsAreSurfacesUntilDismissed)
{
    const TopoDS_Shape box = geometry::makeBox(kBoxSide, kBoxSide, kBoxSide);
    const auto apart = [](TopAbs_ShapeEnum kind) {
        return TopExp_Explorer(geometry::makeBox(kBoxSide, kBoxSide, kBoxSide), kind).Current();
    };
    const TopoDS_Shape skin = apart(TopAbs_SHELL);
    const TopoDS_Shape patch = apart(TopAbs_FACE);
    const auto choose = [this](const std::vector<geometry::StepPart>& parts) {
        const std::filesystem::path step = scratch() / "mixed.step";
        geometry::writeStep(parts, step);
        answerFile(step);
    };
    const auto importParts = [this, choose](const std::vector<geometry::StepPart>& parts) {
        choose(parts);
        answerDialog([](QWidget& widget) { EXPECT_EQ(widget.windowTitle(), QStringLiteral("Import STEP")); });
        ui->trigger("Import STEP...");
        ui->settle(kLateResultMs);
        EXPECT_LE(pendingAnswers(), 1U);
    };
    const QStatusBar& bar = *ui->window().statusBar();

    importParts({{"Box", box, std::nullopt}, {"Skin", skin, std::nullopt}, {"Patch", patch, std::nullopt}});
    ASSERT_EQ(ui->state()["bodies"].size(), 3U) << ui->state().dump(2);
    const QString two = QStringLiteral("2 parts are made of surfaces and can't be cut");
    EXPECT_EQ(surfaceNotice(ui->window()), two);
    EXPECT_EQ(bar.currentMessage(), QStringLiteral("Imported mixed.step"));
    const auto* hint = bar.findChild<QLabel*>("statusHint");
    EXPECT_FALSE(hint->isVisible()) << "The navigation hint shows under the message";
    ui->save("import message");
    ASSERT_TRUE(QTest::qWaitFor([&bar] { return bar.currentMessage().isEmpty(); }, kStatusTimeoutMs));
    EXPECT_TRUE(hint->isVisible()) << "The navigation hint stayed away after the message";
    EXPECT_EQ(surfaceNotice(ui->window()), two) << "The notice went with the status message";

    const QSize wide = ui->window().size();
    for (const app::theme::Scheme scheme : {app::theme::Scheme::Dark, app::theme::Scheme::Light}) {
        app::theme::setScheme(scheme);
        const std::string theme = scheme == app::theme::Scheme::Dark ? "dark" : "light";
        ui->save(theme + " surface parts");
        ui->window().resize(kNarrowWindowWidth, wide.height());
        ui->settle(kLateResultMs);
        ASSERT_EQ(ui->window().width(), kNarrowWindowWidth);
        for (const char* name : {"surfaceParts", "surfaceDismiss"}) {
            const auto* part = bar.findChild<QWidget*>(name);
            EXPECT_TRUE(bar.rect().contains(part->geometry())) << name << " leaves a narrow window";
            EXPECT_GE(part->width(), part->sizeHint().width()) << name << " is cut off in a narrow window";
        }
        ui->save(theme + " surface parts narrow");
        ui->window().resize(wide);
        ui->settle(kLateResultMs);
    }
    app::theme::setScheme(app::theme::Scheme::Dark);

    ui->click(bar.findChild<QToolButton*>("surfaceDismiss"));
    EXPECT_EQ(surfaceNotice(ui->window()), QString());

    importParts({{"Box", box, std::nullopt}, {"Skin", skin, std::nullopt}});
    EXPECT_EQ(surfaceNotice(ui->window()), QStringLiteral("1 part is made of surfaces and can't be cut"));
    importParts({{"Box", box, std::nullopt}});
    EXPECT_EQ(surfaceNotice(ui->window()), QString()) << "The last import holds solids only";

    importParts({{"Box", box, std::nullopt}, {"Skin", skin, std::nullopt}});
    EXPECT_NE(surfaceNotice(ui->window()), QString());
    ui->session().markSaved({});
    ui->trigger("New Design");
    EXPECT_EQ(surfaceNotice(ui->window()), QString()) << "The notice outlived its design";

    const auto exportStl = [this](const char* name) {
        const std::filesystem::path stl = scratch() / name;
        answerFile(stl);
        ui->trigger("Export STL...");
        return std::filesystem::exists(stl);
    };
    importParts({{"Skin", skin, std::nullopt}});
    ASSERT_EQ(ui->state()["bodies"].size(), 1U) << "A file with only surfaces opens";
    EXPECT_EQ(surfaceNotice(ui->window()), QStringLiteral("1 part is made of surfaces and can't be cut"));
    allowProblem("Export Failed");
    QString refusal;
    answerFile(scratch() / "none.stl");
    answerDialog([&refusal](QWidget& widget) {
        if (const auto* message = qobject_cast<QMessageBox*>(&widget)) {
            refusal = message->text();
        }
        widget.close();
    });
    ui->trigger("Export STL...");
    EXPECT_EQ(refusal, QStringLiteral("No solids to export"));

    importParts({{"Box", box, std::nullopt}});
    EXPECT_TRUE(exportStl("one.stl"));
    EXPECT_EQ(bar.currentMessage(), QStringLiteral("Exported one.stl without 1 part made of surfaces"));
    importParts({{"Patch", patch, std::nullopt}});
    EXPECT_TRUE(exportStl("two.stl"));
    EXPECT_EQ(bar.currentMessage(), QStringLiteral("Exported two.stl without 2 parts made of surfaces"));
}

TEST_F(FilesTest, EveryWayToStartADesignLeavesOriginBehind)
{
    const std::vector<std::pair<const char*, std::function<void()>>> starts{
        {"New Design", [this] { ui->trigger("New Design"); }},
        {"Open Sample", [this] { ui->trigger("Open Sample"); }},
        {"open", [this] { ui->window().openDesignAt(sample()); }},
        {"command line",
         [this] {
             ui->window().openDesignWhenShown(sample());
             drawFrame(*ui);
             EXPECT_TRUE(QTest::qWaitFor([this] { return ui->window().isOpening(); }, kStartupOpenMs));
         }},
        {"file open event", [] { requestOpen(sample()); }},
    };
    for (const auto& [name, start] : starts) {
        SCOPED_TRACE(name);
        ui->session().setOriginVisible(true);
        ui->session().markSaved({});
        start();
        ui->window().waitUntilOpened();
        EXPECT_FALSE(ui->session().isOriginVisible());
        EXPECT_FALSE(ui->action("Show Origin")->isChecked());
        EXPECT_FALSE(ui->state()["dirty"]);
    }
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

    const std::filesystem::path recovery = plantRecovery(design, "manual-recovery");

    const auto closeAndCheck = [](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        EXPECT_EQ(box->windowTitle(), QStringLiteral("Recover Design"));
        EXPECT_EQ(box->text(), QStringLiteral("Kalve 137 closed before Untitled was saved."));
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

    answerRecovery("Discard");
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
    const std::set<std::string> before = enabledActions(ui->window());
    const std::shared_ptr<HeldOpen> held = openHeld(*ui, sample());
    EXPECT_TRUE(ui->window().isOpening());
    EXPECT_FALSE(ui->window().centralWidget()->isEnabled());
    EXPECT_FALSE(ui->action("Save")->isEnabled());
    if (ui->viewport() != nullptr) {
        ui->click(ui->viewCubeRect().center());
        for (QAbstractButton* button : ui->viewport()->findChildren<QAbstractButton*>()) {
            EXPECT_FALSE(button->isEnabled()) << button->accessibleName().toStdString();
            button->click();
        }
        EXPECT_FALSE(ui->window().cameraCommands()->isAnimating()) << "cube and arrows wait for the design";
    }
    ASSERT_NE(openCancel(ui->window()), nullptr);
    EXPECT_FALSE(openCancel(ui->window())->isHidden());
    EXPECT_EQ(ui->statusText(), QStringLiteral("Opening dodecahedron.k137..."));

    held->release = true;
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_FALSE(ui->window().isOpening());
    EXPECT_TRUE(ui->window().centralWidget()->isEnabled());
    EXPECT_EQ(enabledActions(ui->window()), before);
    EXPECT_TRUE(openCancel(ui->window())->isHidden());
    EXPECT_EQ(ui->state()["bodies"].size(), 1U) << ui->state().dump(2);
    EXPECT_FALSE(ui->state()["dirty"]);
    EXPECT_EQ(ui->statusText(), QStringLiteral("Opened dodecahedron.k137"));
}

TEST_F(FilesTest, OnlyActionsThatLeaveShapesAloneStayEnabledDuringAnOpen)
{
    block(*ui);
    ui->trigger("Parameters...");
    const auto* parameters = ui->window().findChild<app::ParametersDialog*>();
    ASSERT_NE(parameters, nullptr);
    EXPECT_TRUE(parameters->isEnabled());

    const std::shared_ptr<HeldOpen> held = openHeld(*ui, sample());
    ASSERT_TRUE(QTest::qWaitFor([&held] { return held->running.load(); }, kStartupOpenMs));
    const QStatusBar& bar = *ui->window().statusBar();
    EXPECT_EQ(bar.currentMessage(), QStringLiteral("Opening dodecahedron.k137..."));
    EXPECT_FALSE(bar.findChild<QLabel*>("statusHint")->isVisible()) << "The navigation hint shows under the message";
    ui->save("opening");
    const std::set<std::string> expected{"About Kalve 137",
                                         "Back",
                                         "Bottom",
                                         "Browser",
                                         "Constrained Orbit",
                                         "Create",
                                         "Esc",
                                         "Exit",
                                         "Fit All",
                                         "Front",
                                         "Grid Settings...",
                                         "Home",
                                         "Keyboard Shortcuts",
                                         "Left",
                                         "New Design",
                                         "New Project...",
                                         "Open Design...",
                                         "Open Log Folder",
                                         "Open Project...",
                                         "Open Sample",
                                         "Orthographic",
                                         "Perspective",
                                         "Preferences...",
                                         "Project",
                                         "Report a Problem...",
                                         "Right",
                                         "Search Commands...",
                                         "Shaded",
                                         "Shaded with Edges",
                                         "Show Grid",
                                         "Sketch",
                                         "Snap to Grid",
                                         "Top",
                                         "Visible Edges Only",
                                         "Wireframe"};
    const std::set<std::string> enabled = enabledActions(ui->window());
    std::vector<std::string> changed;
    std::ranges::set_symmetric_difference(enabled, expected, std::back_inserter(changed));
    EXPECT_EQ(changed, std::vector<std::string>()) << "Decide whether each action may run while a design opens";
    EXPECT_FALSE(parameters->isEnabled());

    held->release = true;
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_TRUE(parameters->isEnabled());
}

TEST_F(FilesTest, EveryWayToLeaveAnOpenStopsTheWorker)
{
    const std::vector<std::pair<const char*, std::function<void()>>> ways{
        {"Cancel", [this] { openCancel(ui->window())->click(); }},
        {"Esc", [this] { ui->key(Qt::Key_Escape); }},
        {"another open", [this] { ui->window().openDesignAt(sample()); }},
        {"New Design", [this] { ui->trigger("New Design"); }},
        {"close", [this] { EXPECT_TRUE(ui->window().close()); }},
    };
    for (const auto& [name, leave] : ways) {
        SCOPED_TRACE(name);
        const std::shared_ptr<HeldOpen> held = openHeld(*ui, sample());
        ASSERT_TRUE(QTest::qWaitFor([&held] { return held->running.load(); }, kStartupOpenMs));
        EXPECT_FALSE(held->stopped);
        leave();
        EXPECT_TRUE(QTest::qWaitFor([&held] { return held->stopped.load(); }, kStartupOpenMs));
        held->release = true;
        ui->window().waitUntilOpened();
    }
}

TEST_F(FilesTest, CancelingAnOpenKeepsTheCurrentDesign)
{
    block(*ui);
    const std::set<std::string> before = enabledActions(ui->window());
    ui->window().openDesignAt(sample());
    EXPECT_NE(enabledActions(ui->window()), before);
    openCancel(ui->window())->click();
    EXPECT_EQ(enabledActions(ui->window()), before);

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

TEST_F(FilesTest, AFileOpenEventAsksBeforeDroppingChangesAndReplacesARunningOpen)
{
    block(*ui);
    const std::filesystem::path opened = copySample(scratch());

    answerMessage(QMessageBox::Cancel);
    requestOpen(opened);
    EXPECT_EQ(pendingAnswers(), 0U) << "Unsaved work was not asked about";
    EXPECT_FALSE(ui->window().isOpening());
    EXPECT_EQ(ui->document().features().size(), 2U);
    EXPECT_TRUE(ui->state()["dirty"]);

    answerMessage(QMessageBox::Discard);
    requestOpen(sample());
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_NE(ui->state()["title"].get<std::string>().find("dodecahedron"), std::string::npos) << ui->state()["title"];

    int finished = 0;
    QObject::connect(&ui->window(), &app::MainWindow::openingFinished, [&finished] { ++finished; });
    requestOpen(sample());
    EXPECT_TRUE(ui->window().isOpening());
    requestOpen(opened);
    ASSERT_TRUE(ui->window().waitUntilOpened());
    ui->settle(kLateResultMs);
    EXPECT_EQ(finished, 1);
    EXPECT_EQ(ui->state()["bodies"].size(), 1U) << ui->state().dump(2);
    EXPECT_NE(ui->state()["title"].get<std::string>().find("opened"), std::string::npos) << ui->state()["title"];
}

TEST_F(FilesTest, AFileOpenEventWaitsUntilAnOpenPromptIsAnswered)
{
    block(*ui);
    const std::filesystem::path kept = scratch() / "kept.k137";
    const std::filesystem::path opened = copySample(scratch());

    answerDialog([this, &opened](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        requestOpen(opened);
        EXPECT_FALSE(ui->window().isOpening());
        box->button(QMessageBox::Save)->click();
    });
    answerFile(kept);
    int finished = 0;
    QObject::connect(&ui->window(), &app::MainWindow::openingFinished, [&finished] { ++finished; });
    ui->trigger("New Design");
    EXPECT_EQ(pendingAnswers(), 0U) << "Save never asked where to keep the unsaved design";
    ASSERT_TRUE(QTest::qWaitFor([&finished] { return finished == 1; }, kStartupOpenMs));
    EXPECT_NE(ui->state()["title"].get<std::string>().find("opened"), std::string::npos) << ui->state()["title"];

    ui->window().openDesignAt(kept);
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_NEAR(volume(*ui), kBlockVolume, kTolerance);
}

TEST_F(FilesTest, ClosingDuringAnOpenDropsItsResult)
{
    const std::filesystem::path opened = copySample(scratch());
    for (const bool resultArrives : {true, false}) {
        SCOPED_TRACE(resultArrives ? "result arrives in the closed window" : "window goes while the worker runs");
        if (ui == nullptr) {
            ui = std::make_unique<UiDriver>();
        }
        const std::shared_ptr<HeldOpen> held = openHeld(*ui, opened);
        ASSERT_TRUE(QTest::qWaitFor([&held] { return held->running.load(); }, kStartupOpenMs));

        EXPECT_TRUE(ui->window().close());
        EXPECT_FALSE(held->returned) << "Closing waited for the load";
        EXPECT_FALSE(ui->window().isVisible());
        EXPECT_FALSE(ui->window().isOpening());

        if (resultArrives) {
            held->release = true;
            EXPECT_TRUE(QTest::qWaitFor([&held] { return held->returned.load(); }, kStartupOpenMs));
            QTest::qWait(kLateResultMs);
            EXPECT_TRUE(ui->document().features().empty()) << ui->state().dump(2);
        }
        ui.reset();
        EXPECT_TRUE(held->returned) << "The window went without joining the worker";
    }
}

TEST_F(FilesTest, SavingOnCloseDuringAnOpenSavesTheCurrentDesign)
{
    block(*ui);
    const std::filesystem::path kept = scratch() / "kept.k137";
    const std::shared_ptr<HeldOpen> held = openHeld(*ui, copySample(scratch()));
    ASSERT_TRUE(QTest::qWaitFor([&held] { return held->running.load(); }, kStartupOpenMs));

    answerOnceLoaded(held, QMessageBox::Save);
    answerFile(kept);
    EXPECT_TRUE(ui->window().close());
    EXPECT_EQ(pendingAnswers(), 0U) << "Save never asked where to keep the unsaved design";
    EXPECT_TRUE(std::filesystem::exists(kept));
    EXPECT_EQ(ui->document().features().size(), 2U) << "The opened design replaced the unsaved one behind the prompt";
}

TEST_F(FilesTest, NewDuringAnOpenKeepsTheUnsavedDesign)
{
    block(*ui);
    const std::filesystem::path kept = scratch() / "kept.k137";
    const std::filesystem::path opened = copySample(scratch());

    std::shared_ptr<HeldOpen> held = openHeld(*ui, opened);
    ASSERT_TRUE(QTest::qWaitFor([&held] { return held->running.load(); }, kStartupOpenMs));
    answerOnceLoaded(held, QMessageBox::Cancel);
    ui->trigger("New Design");
    EXPECT_FALSE(ui->window().isOpening());
    EXPECT_EQ(ui->document().features().size(), 2U) << "The opened design replaced the unsaved one behind the prompt";
    EXPECT_TRUE(ui->state()["dirty"]);

    held = openHeld(*ui, opened);
    ASSERT_TRUE(QTest::qWaitFor([&held] { return held->running.load(); }, kStartupOpenMs));
    answerOnceLoaded(held, QMessageBox::Save);
    answerFile(kept);
    ui->trigger("New Design");
    EXPECT_EQ(pendingAnswers(), 0U) << "Save never asked where to keep the unsaved design";
    EXPECT_TRUE(ui->document().features().empty());

    ASSERT_TRUE(std::filesystem::exists(kept));
    ui->window().openDesignAt(kept);
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(ui->document().features().size(), 2U) << ui->state().dump(2);
    EXPECT_NEAR(volume(*ui), kBlockVolume, kTolerance);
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
    const std::set<std::string> before = enabledActions(ui->window());
    ui->window().openDesignAt(broken);
    EXPECT_FALSE(ui->window().waitUntilOpened());
    ui->settle();

    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_EQ(title, QStringLiteral("Open Failed"));
    EXPECT_EQ(enabledActions(ui->window()), before);
    EXPECT_EQ(ui->document().features().size(), 2U) << ui->state().dump(2);
    EXPECT_TRUE(ui->state()["dirty"]);
    EXPECT_TRUE(ui->window().centralWidget()->isEnabled());
}

TEST_F(FilesTest, RecoveringKeepsTheAutosaveUntilTheDesignIsSaved)
{
    block(*ui);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ui.reset();

    const std::filesystem::path recovery = plantRecovery(design, "manual-recovery");
    for (const char* start : {"first start", "start after a second crash"}) {
        SCOPED_TRACE(start);
        ui.reset();
        answerRecovery("Recover");
        ui = std::make_unique<UiDriver>();
        ASSERT_TRUE(ui->window().waitUntilOpened());

        EXPECT_EQ(pendingAnswers(), 0U);
        EXPECT_TRUE(std::filesystem::exists(recovery));
        EXPECT_EQ(ui->document().features().size(), 2U) << ui->state().dump(2);
        EXPECT_TRUE(ui->state()["dirty"]);
        const app::FoundRecoveries secondStart = app::Autosave::findRecoveries();
        EXPECT_FALSE(secondStart.newest.has_value()) << "A second Kalve offers what the first one holds";
        EXPECT_TRUE(secondStart.unreadable.empty());
    }

    answerFile(scratch() / "saved.k137");
    ui->trigger("Save");
    EXPECT_FALSE(ui->state()["dirty"]);
    EXPECT_TRUE(recoveries().empty()) << "Saved work is offered again";
}

TEST_F(FilesTest, AutosaveAfterRecoveringReplacesTheOldOneOnlyWhenComplete)
{
    importBoxes(*ui, 1);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ui.reset();

    const std::filesystem::path recovery = plantRecovery(design, "manual-recovery");
    std::filesystem::copy(scratch() / ".shapes" / "part.k137", recoveryFolder() / "manual-recovery.shapes");
    answerRecovery("Recover");
    ui = std::make_unique<UiDriver>();
    ASSERT_TRUE(ui->window().waitUntilOpened());
    importBoxes(*ui, 2);

    const auto autosave = [this] {
        QTimer* timer = autosaveTimer(*ui);
        timer->start(0);
        EXPECT_TRUE(QTest::qWaitFor([timer] { return !timer->isActive(); }));
    };
    const std::filesystem::path blocker = recoveryFolder() / "manual-recovery.k137.saving";
    std::filesystem::create_directories(blocker);
    allowProblem("Autosave failed");
    autosave();
    ui.reset();
    std::filesystem::remove(blocker);
    EXPECT_EQ(recoveries(), std::vector{recovery});

    answerRecovery("Recover");
    ui = std::make_unique<UiDriver>();
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(ui->state()["bodies"].size(), 1U) << "A failed autosave cost the recovery";
    importBoxes(*ui, 2);
    autosave();
    ui.reset();
    EXPECT_EQ(recoveries(), std::vector{recovery}) << "The next start offers the same work twice";

    answerRecovery("Recover");
    ui = std::make_unique<UiDriver>();
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(ui->state()["bodies"].size(), 3U) << ui->state().dump(2);

    answerMessage(QMessageBox::Discard);
    ui->trigger("New Design");
    EXPECT_TRUE(recoveries().empty()) << "Discarded work is offered again";
}

TEST_F(FilesTest, ARecoveryThatCannotBeReadIsKeptAndReportedOnce)
{
    importBoxes(*ui, 1);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ui.reset();

    const std::filesystem::path healthy = plantRecovery(design, "healthy");
    std::filesystem::copy(scratch() / ".shapes" / "part.k137", recoveryFolder() / "healthy.shapes");
    std::filesystem::last_write_time(healthy, std::filesystem::last_write_time(healthy) - std::chrono::hours(1));

    std::ifstream saved(design);
    nlohmann::json newer = nlohmann::json::parse(saved);
    newer["version"] = 99;
    const std::filesystem::path unreadable = recoveryFolder() / "newer.k137";
    std::ofstream(unreadable) << newer.dump();
    std::ofstream(recoveryFolder() / "newer.json") << R"({"name": "bracket", "source": ""})";
    std::filesystem::copy(scratch() / ".shapes" / "part.k137", recoveryFolder() / "newer.shapes");

    allowProblem("could not be read");
    allowProblem("Recovery Failed");
    QString title;
    QString message;
    answerDialog([&](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        title = box->windowTitle();
        message = box->text();
        box->close();
    });
    answerRecovery("Recover");
    ui = std::make_unique<UiDriver>();
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_EQ(ui->state()["bodies"].size(), 1U) << "The older healthy recovery was not offered";

    const std::filesystem::path kept = recoveryFolder() / "unreadable" / "newer.k137";
    EXPECT_EQ(title, QStringLiteral("Recovery Failed"));
    EXPECT_EQ(message, QStringLiteral("Changes to bracket could not be recovered and were kept in %1.")
                           .arg(QDir::toNativeSeparators(QString::fromStdU16String(kept.u16string()))));
    EXPECT_FALSE(std::filesystem::exists(unreadable));
    ASSERT_TRUE(std::filesystem::exists(kept));
    newer["version"] = core::kDesignFormatVersion;
    std::ofstream(kept) << newer.dump();
    core::ShapeStore shapes(core::shapeFolder(kept));
    EXPECT_EQ(core::loadDesign(kept, shapes).features().size(), 1U) << "A Kalve that knows the format can't open it";

    answerMessage(QMessageBox::Discard);
    ui->trigger("New Design");
    ui.reset();
    ui = std::make_unique<UiDriver>();
    ui->settle(kLateResultMs);
    EXPECT_TRUE(std::filesystem::exists(kept));
}

TEST_F(FilesTest, ANewDesignWithTheNameOfARenamedOneLeavesItsShapes)
{
    const std::filesystem::path design = scratch() / "part.k137";
    const std::filesystem::path renamed = scratch() / "renamed.k137";
    importBoxes(*ui, 2);
    answerFile(design);
    ui->trigger("Save");
    ui->trigger("New Design");
    std::filesystem::rename(design, renamed);

    importBoxes(*ui, 1);
    answerFile(design);
    ui->trigger("Save");
    ui->session().setOriginVisible(true);
    ui->trigger("Save");
    EXPECT_FALSE(ui->state()["dirty"]);
    core::ShapeStore shapes(core::shapeFolder(design));
    EXPECT_EQ(core::loadDesign(renamed, shapes).features().size(), 2U);

    const std::filesystem::path other = scratch() / "other.k137";
    ui->trigger("New Design");
    importBoxes(*ui, 2);
    answerFile(other);
    ui->trigger("Save");
    const std::filesystem::path unused = core::shapeFolder(other) / "0000000000000000-0.brep";
    std::ofstream(unused) << "unused";
    ui->trigger("New Design");
    importBoxes(*ui, 1);
    answerFile(other);
    answerMessage(QMessageBox::Yes);
    ui->trigger("Save As...");
    EXPECT_FALSE(ui->state()["dirty"]);
    EXPECT_FALSE(std::filesystem::exists(unused)) << "Saving over a design stopped removing unused shapes";
    const std::vector<core::Version> versions = core::versions(other);
    ASSERT_EQ(versions.size(), 1U);
    core::ShapeStore replaced(core::shapeFolder(other));
    EXPECT_EQ(core::loadDesign(versions.front().path, replaced).features().size(), 2U);
}

TEST_F(FilesTest, ADesignGivenAtLaunchAsksBeforeReplacingChanges)
{
    block(*ui);
    answerMessage(QMessageBox::Cancel);
    ui->window().openDesignWhenShown(sample());
    drawFrame(*ui);
    ui->settle(kLateResultMs);
    ui->window().waitUntilOpened();
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_EQ(ui->document().features().size(), 2U) << ui->state().dump(2);
    EXPECT_TRUE(ui->state()["dirty"]);
}

TEST_F(FilesTest, AVisibilityChangeAloneIsKeptForRecovery)
{
    block(*ui);
    answerFile(scratch() / "part.k137");
    ui->trigger("Save");
    const core::BodyKey body = ui->session().model().bodies.front().key();
    QTimer* timer = autosaveTimer(*ui);
    ASSERT_NE(timer, nullptr);
    EXPECT_FALSE(timer->isActive());
    ui->session().setBodyVisible(body, false);
    ASSERT_TRUE(timer->isActive()) << "Autosave never heard of the change";
    timer->start(0);
    ASSERT_TRUE(QTest::qWaitFor([timer] { return !timer->isActive(); }));
    ui->session().setOriginVisible(true);
    ASSERT_TRUE(timer->isActive()) << "Autosave heard only of the first change";
    timer->start(0);
    ASSERT_TRUE(QTest::qWaitFor([timer] { return !timer->isActive(); }));
    ui.reset();

    answerRecovery("Recover");
    ui = std::make_unique<UiDriver>();
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_TRUE(ui->session().isOriginVisible());
    EXPECT_FALSE(ui->session().isBodyVisible(body));
    EXPECT_TRUE(ui->state()["dirty"]);
}

TEST_F(FilesTest, ADesignGivenAtLaunchOpensAfterTheWindowHasDrawn)
{
    for (const bool fromEvent : {false, true}) {
        SCOPED_TRACE(fromEvent ? "file open event" : "command line");
        app::MainWindow window(app::startupFromEnvironment());
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.resize(kStartupWindowSize);
        const auto* session = window.findChild<app::DesignSession*>();
        ASSERT_NE(session, nullptr);
        bool drewEmptyWindow = false;
        const auto recordFrame = [&](const QWidget& view) {
            if (view.isVisible() && session->document().features().empty()) {
                drewEmptyWindow = true;
            }
        };
        if (render::Viewport* canvas = window.viewport()) {
            QObject::connect(canvas, &render::Viewport::ready, &window, [&, canvas] { recordFrame(*canvas); });
            QObject::connect(
                session, &app::DesignSession::changed, &window,
                [canvas] { EXPECT_EQ(canvas->idPasses(), 0U) << "pick setup holds up a design given at launch"; },
                Qt::SingleShotConnection);
        } else {
            viewer::OcctViewWidget* view = window.oldView();
            QObject::connect(view, &viewer::OcctViewWidget::rendered, &window, [&, view] {
                if (fromEvent || !window.isOpening()) {
                    recordFrame(*view);
                }
                const auto drawn = view->viewport();
                ASSERT_TRUE(drawn.has_value());
                EXPECT_EQ(QSize(drawn->width, drawn->height), view->size() * view->devicePixelRatioF());
            });
        }

        if (fromEvent) {
            window.show();
            requestOpen(sample());
        } else {
            window.openDesignWhenShown(sample());
        }
        EXPECT_EQ(window.statusBar()->currentMessage(), QStringLiteral("Opening dodecahedron.k137..."));
        window.show();
        ASSERT_TRUE(QTest::qWaitFor([&] { return !session->document().features().empty(); }, kStartupOpenMs));

        ASSERT_TRUE(drewEmptyWindow) << "Design loaded before the window drew";
        EXPECT_EQ(window.statusBar()->currentMessage(), QStringLiteral("Opened dodecahedron.k137"));
    }
}

} // namespace
} // namespace kalve137::uitest
