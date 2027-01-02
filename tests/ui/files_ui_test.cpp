// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scenario.h"
#include "ui_test.h"

#include "app/diagnostics/problem_report.h"
#include "app/feature/feature_panel.h"
#include "app/panels/parameters_dialog.h"
#include "app/panels/project_panel.h"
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
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSessionManager>
#include <QSettings>
#include <QSize>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTest>
#include <QTimer>
#include <QToolButton>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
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

#ifdef _WIN32
#include <windows.h>
#endif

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

std::filesystem::path blockedWrite(std::filesystem::path file)
{
    file += "." + std::to_string(QCoreApplication::applicationPid()) + ".saving";
    return file;
}

std::filesystem::path plantRecovery(const std::filesystem::path& design, const std::string& name)
{
    std::filesystem::create_directories(recoveryFolder());
    std::filesystem::path recovery = recoveryFolder() / (name + ".k137");
    std::filesystem::copy_file(design, recovery);
    return recovery;
}

void noteRecovery(const std::filesystem::path& recovery, const std::string& name, const std::filesystem::path& source)
{
    std::filesystem::path note = recovery;
    note.replace_extension(".json");
    std::ofstream(note) << nlohmann::json{{"name", name}, {"source", log::utf8(source)}}.dump();
}

std::size_t designsUnder(const std::filesystem::path& folder)
{
    std::size_t count = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(folder, ec)) {
        count += entry.path().extension() == ".k137" && entry.is_regular_file() ? 1 : 0;
    }
    return count;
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

void choose(QWidget& widget, const QString& choice)
{
    for (QAbstractButton* button : widget.findChildren<QAbstractButton*>()) {
        if (button->text() == choice) {
            button->click();
            return;
        }
    }
    ADD_FAILURE() << "No " << choice.toStdString() << " button";
    widget.close();
}

void answerRecovery(const QString& choice)
{
    answerDialog([choice](QWidget& widget) {
        EXPECT_EQ(widget.windowTitle(), QStringLiteral("Recover Design"));
        choose(widget, choice);
    });
}

void answerRecoveryOf(const QString& name, const QString& choice, bool& asked)
{
    answerDialog([name, choice, &asked](QWidget& widget) {
        const auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        EXPECT_EQ(box->text(), QStringLiteral("Kalve 137 closed before %1 was saved.").arg(name));
        asked = true;
        choose(widget, choice);
    });
}

void answerReplace(const QString& question, const QString& choice)
{
    answerDialog([question, choice](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr) << widget.windowTitle().toStdString();
        EXPECT_EQ(box->text(), question);
        EXPECT_EQ(box->defaultButton(), box->button(QMessageBox::Cancel));
        choose(*box, choice);
    });
}

app::Autosave& autosaveOf(UiDriver& ui)
{
    return *ui.window().findChild<app::Autosave*>();
}

QTimer* autosaveTimer(UiDriver& ui)
{
    return autosaveOf(ui).findChild<QTimer*>();
}

bool autosave(UiDriver& ui)
{
    QTimer* timer = autosaveTimer(ui);
    autosaveOf(ui).waitForWrite();
    timer->start(0);
    const bool started = QTest::qWaitFor([timer] { return !timer->isActive(); });
    autosaveOf(ui).waitForWrite();
    return started;
}

bool failAutosave(UiDriver& ui)
{
    QTimer* timer = autosaveTimer(ui);
    autosaveOf(ui).waitForWrite();
    timer->start(0);
    return QTest::qWaitFor([timer] { return timer->remainingTime() > 0; });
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
    ui->trigger("Import STEP...");
    ui->settle(500);
    ASSERT_EQ(ui->state()["bodies"].size(), 1U) << ui->state().dump(2);
    EXPECT_NEAR(volume(*ui), kBlockVolume, kTolerance);
    EXPECT_EQ(surfaceNotice(ui->window()), QString()) << "The file holds solids only";
    ui->save("imported");
}

TEST_F(FilesTest, OnlyASlowImportShowsItsProgress)
{
    const std::filesystem::path step = scratch() / "box.step";
    geometry::writeStep({{"Box", geometry::makeBox(kBoxSide, kBoxSide, kBoxSide), std::nullopt}}, step);
    for (const bool slow : {false, true}) {
        SCOPED_TRACE(slow ? "slow" : "fast");
        bool found = false;
        bool shown = false;
        QTimer watch;
        QObject::connect(&watch, &QTimer::timeout, &watch, [&] {
            auto* progress = ui->window().findChild<QDialog*>("importProgress");
            if (progress == nullptr) {
                return;
            }
            watch.stop();
            found = true;
            EXPECT_FALSE(progress->isVisible());
            auto* delay = progress->findChild<QTimer*>();
            ASSERT_NE(delay, nullptr);
            EXPECT_TRUE(delay->isActive());
            if (slow) {
                delay->start(0);
                shown = QTest::qWaitFor([progress] { return progress->isVisible(); });
            } else {
                QObject::connect(delay, &QTimer::timeout, progress, [&shown] { shown = true; });
                delay->start(kStartupOpenMs);
            }
        });
        watch.start(0);
        answerFile(step);
        ui->trigger("Import STEP...");
        EXPECT_TRUE(found);
        EXPECT_EQ(shown, slow);
        EXPECT_EQ(ui->window().findChild<QDialog*>("importProgress"), nullptr);
    }
    EXPECT_EQ(ui->state()["bodies"].size(), 2U) << ui->state().dump(2);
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

    ASSERT_TRUE(autosave(*ui));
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
    const auto side = [] {
        return TopExp_Explorer(geometry::makeBox(kBoxSide, kBoxSide, kBoxSide), TopAbs_FACE).Current();
    };
    const TopoDS_Shape skin = side();
    const TopoDS_Shape patch = side();
    const auto choose = [this](const std::vector<geometry::StepPart>& parts) {
        const std::filesystem::path step = scratch() / "mixed.step";
        geometry::writeStep(parts, step);
        answerFile(step);
    };
    const auto importParts = [this, choose](const std::vector<geometry::StepPart>& parts) {
        choose(parts);
        ui->trigger("Import STEP...");
        ui->settle(kLateResultMs);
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
    EXPECT_EQ(surfaceNotice(ui->window()),
              QStringLiteral("No solid imported. 1 part is made of surfaces and can't be cut"));
    ui->save("no solid imported");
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

TEST_F(FilesTest, AnOpenToolWithAResultCountsAsUnsaved)
{
    const std::vector<std::pair<const char*, std::function<void()>>> ways{
        {"New Design", [this] { ui->trigger("New Design"); }},
        {"Open Design", [this] { ui->trigger("Open Design..."); }},
        {"Open Sample", [this] { ui->trigger("Open Sample"); }},
        {"file open event", [] { requestOpen(sample()); }},
        {"close", [this] { EXPECT_FALSE(ui->window().close()); }},
    };
    const auto expectQuestion = [&](const QString& tool) {
        for (const auto& [name, leave] : ways) {
            SCOPED_TRACE(name);
            answerDialog([&tool](QWidget& widget) {
                const auto* box = qobject_cast<QMessageBox*>(&widget);
                EXPECT_EQ(box != nullptr ? box->informativeText().toStdString() : "no question",
                          "The open " + tool.toStdString() + " is not finished and won't be saved.");
                widget.close();
            });
            leave();
            EXPECT_EQ(pendingAnswers(), 0U) << "The open tool went without a question";
            EXPECT_TRUE(ui->state()["featurePanel"]);
        }
    };
    const auto saved = [this] {
        ui->trigger("Save");
        return ui->statusText().toStdString();
    };

    block(*ui);
    answerFile(scratch() / "part.k137");
    ui->trigger("Save");
    ui->trigger("Fillet");
    ASSERT_TRUE(ui->state()["featurePanel"]);
    EXPECT_EQ(saved(), "Saved part.k137") << "A tool without a result has nothing to lose";
    ui->key(Qt::Key_Escape);

    ui->trigger("Offset Plane");
    ui->click(ui->originPlane(core::OriginPlane::XY));
    ASSERT_TRUE(ui->button("OK")->isEnabled());
    expectQuestion("Offset Plane");
    EXPECT_EQ(saved(), "Saved part.k137 without the open Offset Plane");
    EXPECT_TRUE(ui->state()["featurePanel"]);
    ui->key(Qt::Key_Escape);
    ASSERT_FALSE(ui->state()["featurePanel"]);

    auto* panel = ui->window().findChild<app::FeaturePanel*>();
    panel->edit(ui->document().features().back().id);
    ASSERT_TRUE(ui->button("OK")->isEnabled());
    EXPECT_EQ(saved(), "Saved part.k137") << "An edit that changes nothing has nothing to lose";
    ui->fill("Distance", "25", false);
    expectQuestion("Extrude");
    EXPECT_EQ(saved(), "Saved part.k137 without the open Extrude");

    answerMessage(QMessageBox::Discard);
    ui->trigger("New Design");
    EXPECT_TRUE(ui->document().features().empty());
    EXPECT_FALSE(ui->state()["featurePanel"]);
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
    struct Refused {
        const char* file;
        const char* title;
        const char* message;
        const char* text = "not a design";
    };
    constexpr std::array kRefused{
        Refused{"broken.k137", "Open Failed", "The design file is damaged"},
        Refused{"older.k137", "Open Failed",
                "The design was saved by an older Kalve 137 (format version 7) and this version can't open it",
                R"({"format": "kalve137-design", "version": 7, "features": []})"},
        Refused{"notes.txt", "Open Failed",
                "notes.txt is neither a design nor a STEP file, Kalve 137 opens .k137, .step and .stp"},
        Refused{"broken.step", "Import Failed", nullptr},
    };
    block(*ui);
    const std::set<std::string> before = enabledActions(ui->window());
    for (const Refused& refused : kRefused) {
        SCOPED_TRACE(refused.file);
        const std::filesystem::path broken = scratch() / refused.file;
        std::ofstream(broken) << refused.text;
        allowProblem(refused.title);

        QString title;
        QString message;
        answerDialog([&](QWidget& widget) {
            auto* box = qobject_cast<QMessageBox*>(&widget);
            ASSERT_NE(box, nullptr);
            title = box->windowTitle();
            message = box->text();
            box->close();
        });
        ui->window().openDesignAt(broken);
        EXPECT_FALSE(ui->window().waitUntilOpened());
        ui->settle();

        EXPECT_EQ(pendingAnswers(), 0U);
        EXPECT_EQ(title, QString(refused.title));
        EXPECT_FALSE(message.isEmpty());
        if (refused.message != nullptr) {
            EXPECT_EQ(message, QString(refused.message));
        }
        EXPECT_EQ(enabledActions(ui->window()), before);
        EXPECT_EQ(ui->document().features().size(), 2U) << ui->state().dump(2);
        EXPECT_TRUE(ui->state()["dirty"]);
        EXPECT_TRUE(ui->window().centralWidget()->isEnabled());
    }
}

TEST_F(FilesTest, EveryWayToOpenTakesAStepFileAsANewDesign)
{
    const std::filesystem::path step = scratch() / "pair.STEP";
    geometry::writeStep({{"Box", geometry::makeBox(kBoxSide, kBoxSide, kBoxSide), std::nullopt},
                         {"Slab", geometry::makeBox(kBoxSide, kBoxSide, 1.0), std::nullopt}},
                        step);
    const std::vector<std::pair<const char*, std::function<void()>>> ways{
        {"Open Design",
         [this, &step] {
             answerFile(step);
             ui->trigger("Open Design...");
         }},
        {"command line",
         [this, &step] {
             ui->window().openDesignWhenShown(step);
             drawFrame(*ui);
         }},
        {"file open event", [&step] { requestOpen(step); }},
        {"project panel",
         [this, &step] { emit ui->window().findChild<app::ProjectPanel*>()->openDesignRequested(step); }},
    };
    for (const auto& [name, open] : ways) {
        SCOPED_TRACE(name);
        ui->window().openDesignAt(sample());
        ASSERT_TRUE(ui->window().waitUntilOpened());
        open();
        ASSERT_TRUE(QTest::qWaitFor([this] { return ui->session().path().empty(); }, kStartupOpenMs));
        ui->settle();
        EXPECT_EQ(ui->document().features().size(), 1U) << ui->state().dump(2);
        EXPECT_EQ(ui->state()["bodies"].size(), 2U);
        EXPECT_TRUE(ui->state()["dirty"]);
        EXPECT_EQ(ui->window().statusBar()->currentMessage(), QStringLiteral("Imported pair.STEP"));
        ui->trigger("Undo");
        EXPECT_TRUE(ui->document().features().empty()) << "Undo ends at an empty design";
    }
}

TEST_F(FilesTest, AFileGivenWhileAStepFileIsReadWaitsAndAsks)
{
    const std::filesystem::path step = scratch() / "box.step";
    geometry::writeStep({{"Box", geometry::makeBox(kBoxSide, kBoxSide, kBoxSide), std::nullopt}}, step);
    bool given = false;
    QTimer watch;
    QObject::connect(&watch, &QTimer::timeout, &watch, [&] {
        if (ui->window().findChild<QDialog*>("importProgress") != nullptr) {
            watch.stop();
            given = true;
            requestOpen(sample());
        }
    });
    watch.start(0);
    ui->window().openDesignAt(step);
    EXPECT_TRUE(given);
    ASSERT_EQ(ui->document().features().size(), 1U) << ui->state().dump(2);

    bool asked = false;
    answerDialog([&asked](QWidget& widget) {
        asked = true;
        choose(widget, QStringLiteral("Cancel"));
    });
    EXPECT_TRUE(QTest::qWaitFor([&asked] { return asked; }, kStartupOpenMs)) << "Import was replaced unasked";
    EXPECT_EQ(ui->document().features().size(), 1U) << ui->state().dump(2);
    EXPECT_TRUE(ui->state()["dirty"]);
}

TEST_F(FilesTest, ARecoveryOlderThanTheSavedDesignSaysSo)
{
    block(*ui);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ui.reset();
    const std::filesystem::path recovery = plantRecovery(design, "older");
    noteRecovery(recovery, "part", design);
    const auto shortTime = [](const std::filesystem::path& file) {
        const QFileInfo info(QString::fromStdU16String(file.u16string()));
        return QLocale().toString(info.lastModified(), QLocale::ShortFormat);
    };
    std::filesystem::last_write_time(recovery, std::filesystem::last_write_time(design) - std::chrono::hours(1));

    answerDialog([&](QWidget& widget) {
        auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        EXPECT_EQ(box->text(), QStringLiteral("part was saved again after this recovery."));
        const QString details = box->informativeText();
        EXPECT_TRUE(details.contains(shortTime(recovery))) << details.toStdString();
        EXPECT_TRUE(details.contains(shortTime(design))) << details.toStdString();
        EXPECT_TRUE(details.endsWith("Recover the older state?")) << details.toStdString();
        ASSERT_NE(box->defaultButton(), nullptr);
        EXPECT_EQ(box->defaultButton()->text(), QStringLiteral("Not Now"));
        EXPECT_FALSE(box->defaultButton()->isHidden());
        box->defaultButton()->click();
    });
    ui = std::make_unique<UiDriver>();
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_TRUE(ui->document().features().empty());
    EXPECT_TRUE(std::filesystem::exists(recovery));
}

TEST_F(FilesTest, EveryWaitingRecoveryIsOfferedNewestFirst)
{
    block(*ui);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ui.reset();
    const auto plant = [&design](const std::string& name, int hoursAgo) {
        const std::filesystem::path recovery = plantRecovery(design, name);
        noteRecovery(recovery, name, {});
        std::filesystem::last_write_time(recovery,
                                         std::filesystem::last_write_time(design) - std::chrono::hours(hoursAgo));
        return recovery;
    };
    const std::filesystem::path third = plant("alpha", 3);
    const std::filesystem::path first = plant("bravo", 1);
    const std::filesystem::path fourth = plant("charlie", 4);
    const std::filesystem::path second = plant("delta", 2);

    std::array<bool, 4> asked{};
    answerRecoveryOf("bravo", "Discard", asked[0]);
    answerRecoveryOf("delta", "Recover", asked[1]);
    answerRecoveryOf("alpha", "Recover", asked[2]);
    answerMessage(QMessageBox::Cancel);
    answerRecoveryOf("charlie", "Discard", asked[3]);
    ui = std::make_unique<UiDriver>();
    EXPECT_TRUE(QTest::qWaitFor([&asked] { return asked[3]; }, kStartupOpenMs));
    ui->settle(kLateResultMs);
    EXPECT_EQ(asked, (std::array<bool, 4>{true, true, true, true}));
    EXPECT_FALSE(std::filesystem::exists(first));
    EXPECT_TRUE(std::filesystem::exists(second)) << "The recovered design has no file on disk";
    EXPECT_TRUE(std::filesystem::exists(third)) << "Cancel before a second recovery threw it away";
    EXPECT_FALSE(std::filesystem::exists(fourth));
    EXPECT_EQ(ui->document().features().size(), 2U);
    EXPECT_TRUE(ui->state()["dirty"]);
}

TEST_F(FilesTest, ADesignGivenDuringRecoveryWaitsAndAsks)
{
    block(*ui);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ui.reset();
    const std::filesystem::path recovery = plantRecovery(design, "manual-recovery");

    for (const bool atLaunch : {false, true}) {
        SCOPED_TRACE(atLaunch ? "command line" : "file open event");
        app::MainWindow window(app::startupFromEnvironment());
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.resize(kStartupWindowSize);
        const auto* session = window.findChild<app::DesignSession*>();
        ASSERT_NE(session, nullptr);
        answerDialog([atLaunch, &window](QWidget& widget) {
            QTest::qWait(kLateResultMs);
            if (!atLaunch) {
                QTimer::singleShot(0, &window, [&window] {
                    EXPECT_TRUE(window.isOpening());
                    requestOpen(sample());
                });
            }
            choose(widget, "Recover");
        });
        bool asked = false;
        answerDialog([&asked, session](QWidget& widget) {
            const auto* box = qobject_cast<QMessageBox*>(&widget);
            ASSERT_NE(box, nullptr);
            EXPECT_EQ(box->text(), QStringLiteral("Save changes to Untitled?"));
            EXPECT_EQ(session->document().features().size(), 2U);
            asked = true;
            box->button(QMessageBox::Cancel)->click();
        });
        if (atLaunch) {
            window.openDesignWhenShown(sample());
        }
        window.show();
        EXPECT_TRUE(QTest::qWaitFor([&asked] { return asked; }, kStatusTimeoutMs))
            << "The given design pushed the recovered one out";
        QTest::qWait(kLateResultMs);
        EXPECT_EQ(session->document().features().size(), 2U);
        EXPECT_TRUE(session->isDirty());
        EXPECT_TRUE(std::filesystem::exists(recovery));
        pendingAnswers();
    }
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
        EXPECT_TRUE(secondStart.newestFirst.empty()) << "A second Kalve offers what the first one holds";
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
    answerRecovery("Recover");
    ui = std::make_unique<UiDriver>();
    ASSERT_TRUE(ui->window().waitUntilOpened());
    importBoxes(*ui, 2);

    const std::filesystem::path blocker = recoveryFolder() / blockedWrite("manual-recovery.k137");
    std::filesystem::create_directories(blocker);
    allowProblem("Autosave failed");
    EXPECT_TRUE(failAutosave(*ui)) << "Autosave gave up";
    ui.reset();
    std::filesystem::remove(blocker);
    EXPECT_EQ(recoveries(), std::vector{recovery});

    answerRecovery("Recover");
    ui = std::make_unique<UiDriver>();
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(ui->state()["bodies"].size(), 1U) << "A failed autosave cost the recovery";
    importBoxes(*ui, 2);
    EXPECT_TRUE(autosave(*ui));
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

TEST_F(FilesTest, AFailingAutosaveSaysSoOnceAndTriesAgain)
{
    allowProblem("Autosave failed");
    const QTimer* timer = autosaveTimer(*ui);
    const auto autosaveFails = [&] {
        importBoxes(*ui, 1);
        ui->window().statusBar()->clearMessage();
        EXPECT_TRUE(failAutosave(*ui)) << "Autosave gave up";
        return ui->window().statusBar()->currentMessage().toStdString();
    };
    importBoxes(*ui, 1);
    EXPECT_TRUE(autosave(*ui));
    ASSERT_EQ(recoveries().size(), 1U);
    const std::filesystem::path recovery = recoveries().front();
    const std::filesystem::path blocker = blockedWrite(recovery);

    for (const char* run : {"first run of failures", "second run of failures"}) {
        SCOPED_TRACE(run);
        std::filesystem::create_directories(blocker);
        EXPECT_EQ(autosaveFails(), "Autosave failed, save to keep your changes");
        EXPECT_EQ(autosaveFails(), "") << "The same run of failures is told twice";

        std::filesystem::remove(blocker);
        EXPECT_TRUE(autosave(*ui));
        EXPECT_EQ(core::peekDesign(recovery).features, ui->document().features().size());
        ui->settle(kLateResultMs);
        EXPECT_FALSE(timer->isActive());
    }
}

TEST_F(FilesTest, SigningOutKeepsUnsavedWorkWithoutAsking)
{
    block(*ui);
    EXPECT_TRUE(recoveries().empty());
    alignas(QSessionManager) std::array<std::byte, sizeof(QSessionManager)> manager{};
    emit qApp->commitDataRequest(*reinterpret_cast<QSessionManager*>(manager.data()));
    ASSERT_EQ(recoveries().size(), 1U) << "Signing out loses what changed since the last autosave";
    EXPECT_EQ(core::peekDesign(recoveries().front()).features, 2U);
}

TEST_F(FilesTest, SaveSaysOnceWhenTheVersionBeforeItIsNotKept)
{
    allowProblem("Keeping the previous version failed");
    const std::filesystem::path design = scratch() / "part.k137";
    const std::filesystem::path history = scratch() / core::kHistoryFolderName;
    const auto savedMessage = [this] {
        importBoxes(*ui, 1);
        ui->trigger("Save");
        EXPECT_FALSE(ui->state()["dirty"]);
        return ui->statusText().toStdString();
    };
    answerFile(design);
    EXPECT_EQ(savedMessage(), "Saved part.k137");
    for (const char* run : {"first run of failures", "second run of failures"}) {
        SCOPED_TRACE(run);
        std::filesystem::remove_all(history);
        std::ofstream(history) << "in the way";
        EXPECT_EQ(savedMessage(), "Saved part.k137, the version before it could not be kept");
        EXPECT_EQ(savedMessage(), "Saved part.k137");
        std::filesystem::remove(history);
        EXPECT_EQ(savedMessage(), "Saved part.k137");
        EXPECT_EQ(core::versions(design).size(), 1U);
    }
}

TEST_F(FilesTest, ARecoveryThatCannotBeReadIsKeptAndReportedOnce)
{
    importBoxes(*ui, 1);
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    ui->trigger("Save");
    ui.reset();

    const std::filesystem::path healthy = plantRecovery(design, "healthy");
    std::filesystem::last_write_time(healthy, std::filesystem::last_write_time(healthy) - std::chrono::hours(1));

    const std::filesystem::path unreadable = recoveryFolder() / "newer.k137";
    core::ShapeStore beside(core::shapeFolder(unreadable));
    core::ShapeStore inFile;
    core::saveDesign(core::loadDesign(design, inFile), unreadable, beside);
    nlohmann::json newer = nlohmann::json::parse(core::readFile(unreadable));
    newer["version"] = 99;
    std::ofstream(unreadable) << newer.dump();
    std::ofstream(recoveryFolder() / "newer.json") << R"({"name": "bracket", "source": ""})";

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
    EXPECT_EQ(message, QStringLiteral("Changes to bracket could not be recovered and were kept in %1. "
                                      "The design was saved by a newer Kalve 137 (format version 99).")
                           .arg(QDir::toNativeSeparators(QString::fromStdU16String(kept.u16string()))));
    EXPECT_FALSE(std::filesystem::exists(unreadable));
    ASSERT_TRUE(std::filesystem::exists(kept));
    newer["version"] = core::kDesignFormatVersion;
    std::ofstream(kept) << newer.dump();
    answerMessage(QMessageBox::Discard);
    ui->trigger("New Design");
    ui->window().openDesignAt(kept);
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(ui->state()["bodies"].size(), 1U) << "A Kalve that knows the format can't open it";
    ui.reset();
    ui = std::make_unique<UiDriver>();
    ui->settle(kLateResultMs);
    EXPECT_TRUE(std::filesystem::exists(kept));
}

TEST_F(FilesTest, ARecoveryWithALostShapeOpensWithTheRestAndIsKept)
{
    const std::filesystem::path design = scratch() / "part.k137";
    answerFile(design);
    importBoxes(*ui, 2);
    ui->trigger("Save");
    const core::Document document = ui->document();
    const QString lost = QString::fromStdString(document.features().back().name);
    ui.reset();

    std::filesystem::create_directories(recoveryFolder());
    const std::filesystem::path recovery = recoveryFolder() / "manual-recovery.k137";
    core::ShapeStore beside(core::shapeFolder(recovery));
    core::saveDesign(document, recovery, beside);
    noteRecovery(recovery, "part", design);
    const std::string text = core::readFile(recovery);
    const std::string key = nlohmann::json::parse(text)["features"].back()["data"]["parts"][0]["shape"];
    const std::string damagedName = key + ".brep";
    std::ofstream(core::shapeFolder(recovery) / damagedName, std::ios::binary) << "cut";

    allowProblem("lacks shapes and is kept");
    allowProblem("The imported shape is missing");
    answerRecovery("Recover");
    ui = std::make_unique<UiDriver>();
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(ui->state()["bodies"].size(), 1U) << ui->state().dump(2);
    EXPECT_EQ(ui->statusText(),
              QStringLiteral("Recovered part, save to keep it. Shapes of %1 could not be read").arg(lost));

    ui->session().setOriginVisible(true);
    EXPECT_TRUE(autosave(*ui));
    EXPECT_FALSE(std::filesystem::exists(core::shapeFolder(recovery) / damagedName));
    const std::filesystem::path kept = recoveryFolder() / "unreadable" / "manual-recovery.k137";
    EXPECT_EQ(core::readFile(kept), text);
    EXPECT_EQ(core::readFile(core::shapeFolder(kept) / damagedName), "cut");

    answerReplace(QStringLiteral("Shapes of %1 could not be read. Replace part.k137 without them?").arg(lost),
                  "Replace");
    ui->trigger("Save");
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_FALSE(ui->state()["dirty"]);
    EXPECT_TRUE(std::filesystem::exists(kept));
}

TEST_F(FilesTest, SaveAsksOnceBeforeReplacingAFileThatChangedOutside)
{
    const std::filesystem::path design = scratch() / "part.k137";
    const std::filesystem::path other = scratch() / "other.k137";
    const QString question = QStringLiteral("part.k137 was changed outside this window. Replace it?");
    const auto featuresIn = [](const std::filesystem::path& file) { return core::peekDesign(file).features; };
    const auto changeOutside = [&design] {
        core::ShapeStore shapes;
        core::saveDesign(core::Document{}, design, shapes);
    };
    block(*ui);
    answerFile(design);
    ui->trigger("Save");
    ui->trigger("Save");
    EXPECT_TRUE(core::versions(design).empty()) << "Save without a change kept a version";

    changeOutside();
    answerReplace(question, "Cancel");
    ui->trigger("Save");
    EXPECT_EQ(featuresIn(design), 0U) << "Cancel replaced the file";

    answerReplace(question, "Save As");
    answerFile(other);
    ui->trigger("Save");
    EXPECT_EQ(featuresIn(design), 0U) << "Save As replaced the changed file";
    EXPECT_EQ(featuresIn(other), 2U);

    ui->window().openDesignAt(design);
    ASSERT_TRUE(ui->window().waitUntilOpened());
    ui->trigger("Save");
    EXPECT_EQ(pendingAnswers(), 0U) << "Save asked nothing about the changed file";
    std::filesystem::copy_file(other, design, std::filesystem::copy_options::overwrite_existing);
    answerReplace(question, "Replace");
    ui->trigger("Save");
    EXPECT_EQ(pendingAnswers(), 0U) << "Save asked nothing about the changed file";
    EXPECT_EQ(featuresIn(design), 0U);
    ASSERT_EQ(core::versions(design).size(), 1U) << "The replaced file is gone";
    EXPECT_EQ(featuresIn(core::versions(design).front().path), 2U);
    ui->trigger("Save");
    EXPECT_EQ(core::versions(design).size(), 1U);
}

TEST_F(FilesTest, SaveAsksWhereWhenTheDesignIsNoLongerInItsPlace)
{
    const std::filesystem::path folder = scratch() / "gone";
    const std::filesystem::path design = folder / "part.k137";
    const std::filesystem::path renamed = folder / "bracket.k137";
    std::filesystem::create_directories(folder);
    importBoxes(*ui, 1);
    answerFile(design);
    ui->trigger("Save");
    const auto saveAndCancel = [this](const std::filesystem::path& start) {
        answerDialog([start](QWidget& widget) {
            const auto* dialog = qobject_cast<QFileDialog*>(&widget);
            ASSERT_NE(dialog, nullptr);
            std::error_code ec;
            const std::filesystem::path shown(dialog->directory().absolutePath().toStdU16String());
            EXPECT_TRUE(std::filesystem::equivalent(shown, start, ec)) << log::utf8(shown);
            const QStringList names = dialog->selectedFiles();
            EXPECT_EQ(QFileInfo(names.value(0)).fileName(), QStringLiteral("part.k137"));
            widget.close();
        });
        ui->trigger("Save");
        EXPECT_EQ(pendingAnswers(), 0U) << "Save went to the old place";
        EXPECT_TRUE(ui->state()["dirty"]);
        EXPECT_EQ(ui->statusText(), QStringLiteral("part.k137 is no longer in its folder, choose where to save it"));
    };

    std::filesystem::rename(design, renamed);
    importBoxes(*ui, 1);
    saveAndCancel(folder);
    EXPECT_FALSE(std::filesystem::exists(design)) << "Save made a second file at the old place";

    std::filesystem::rename(folder, scratch() / "moved");
    QSettings().setValue("lastFolder", QString::fromStdU16String(scratch().u16string()));
    saveAndCancel(scratch());
    EXPECT_FALSE(std::filesystem::exists(folder)) << "Save built the old folder again";

    answerFile(scratch() / "moved" / "bracket.k137");
    answerMessage(QMessageBox::Yes);
    ui->trigger("Save");
    EXPECT_FALSE(ui->state()["dirty"]);
    EXPECT_EQ(core::peekDesign(scratch() / "moved" / "bracket.k137").features, 2U);
}

TEST_F(FilesTest, AFileWhoseEndingKalveAddsIsNotReplacedUnasked)
{
    block(*ui);
    for (const auto& [command, ending] : std::vector<std::pair<const char*, const char*>>{
             {"Save As...", ".k137"}, {"Export STEP...", ".step"}, {"Export STL...", ".stl"}}) {
        SCOPED_TRACE(command);
        const std::filesystem::path file = scratch() / (std::string("part") + ending);
        const QString question = QStringLiteral("part%1 already exists. Replace it?").arg(ending);
        std::ofstream(file) << "taken";
        const auto isUntouched = [&file] { return core::readFile(file) == "taken"; };

        answerFile(scratch() / "part");
        answerReplace(question, "Cancel");
        answerDialog([](QWidget& widget) {
            EXPECT_NE(qobject_cast<QFileDialog*>(&widget), nullptr) << "Cancel didn't lead back to the file dialog";
            widget.close();
        });
        ui->trigger(command);
        EXPECT_EQ(pendingAnswers(), 0U);
        EXPECT_TRUE(isUntouched());

        answerFile(scratch() / "part");
        answerReplace(question, "Replace");
        ui->trigger(command);
        EXPECT_EQ(pendingAnswers(), 0U);
        EXPECT_FALSE(isUntouched());
    }
}

TEST_F(FilesTest, ANewDesignWithTheNameOfARenamedOneLeavesItsVersions)
{
    const std::filesystem::path design = scratch() / "part.k137";
    const std::filesystem::path renamed = scratch() / "moved" / "renamed.k137";
    const auto versionSizes = [&design] {
        std::vector<std::size_t> sizes;
        for (const core::Version& version : core::versions(design)) {
            sizes.push_back(core::peekDesign(version.path).features);
        }
        return sizes;
    };
    importBoxes(*ui, 2);
    answerFile(design);
    ui->trigger("Save");
    importBoxes(*ui, 2);
    ui->trigger("Save");
    ASSERT_EQ(versionSizes(), std::vector<std::size_t>{2});
    ui->trigger("New Design");
    std::filesystem::create_directories(renamed.parent_path());
    std::filesystem::rename(design, renamed);

    importBoxes(*ui, 1);
    answerFile(design);
    ui->trigger("Save");
    ui->session().setOriginVisible(true);
    ui->trigger("Save");
    EXPECT_FALSE(ui->state()["dirty"]);
    core::ShapeStore shapes;
    EXPECT_EQ(core::loadDesign(renamed, shapes).features().size(), 4U);
    EXPECT_EQ(versionSizes(), std::vector<std::size_t>{1}) << "The new design lists versions of the renamed one";
    EXPECT_EQ(designsUnder(scratch() / ".history"), 2U) << "A version of the renamed design is gone";

    const std::filesystem::path other = scratch() / "other.k137";
    ui->trigger("New Design");
    importBoxes(*ui, 2);
    answerFile(other);
    ui->trigger("Save");
    ui->trigger("New Design");
    importBoxes(*ui, 1);
    answerFile(other);
    answerMessage(QMessageBox::Yes);
    ui->trigger("Save As...");
    EXPECT_FALSE(ui->state()["dirty"]);
    const std::vector<core::Version> versions = core::versions(other);
    ASSERT_EQ(versions.size(), 1U);
    EXPECT_EQ(core::loadVersion(versions.front().path, shapes).features().size(), 2U);
}

TEST_F(FilesTest, ADesignWithImportsIsOneFileToMoveRenameAndCopy)
{
    const std::filesystem::path design = scratch() / "part.k137";
    const std::filesystem::path moved = scratch() / "elsewhere" / u8"d\u0117\u017e\u0117.k137";
    const std::filesystem::path copy = scratch() / "copy" / "part.k137";
    const std::filesystem::path savedAs = scratch() / "as" / "part.k137";
    for (const std::filesystem::path& file : {moved, copy, savedAs}) {
        std::filesystem::create_directories(file.parent_path());
    }
    importBoxes(*ui, 2);
    answerFile(design);
    ui->trigger("Save");
    EXPECT_FALSE(std::filesystem::exists(scratch() / ".shapes"));
    answerFile(savedAs);
    ui->trigger("Save As...");
    ui->trigger("New Design");
    std::filesystem::copy_file(design, copy);
    std::filesystem::rename(design, moved);
    for (const std::filesystem::path& file : {moved, copy, savedAs}) {
        SCOPED_TRACE(log::utf8(file));
        EXPECT_EQ(std::ranges::distance(std::filesystem::directory_iterator(file.parent_path())), 1);
        ui->window().openDesignAt(file);
        ASSERT_TRUE(ui->window().waitUntilOpened());
        EXPECT_EQ(ui->state()["bodies"].size(), 2U);
    }

    while (!ui->document().features().empty()) {
        ui->session().edit(QStringLiteral("Delete"),
                           [](core::Document& document) { document.remove(document.features().back().id); });
    }
    ui->trigger("Save");
    EXPECT_TRUE(core::readFile(savedAs).starts_with("{")) << "A design without imports is no text file";
    ui->trigger("Undo");
    ui->trigger("Undo");
    ui->trigger("Save");
    ui->trigger("New Design");
    ui->window().openDesignAt(savedAs);
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(ui->state()["bodies"].size(), 2U);
}

TEST_F(FilesTest, SaveAsksBeforeItReplacesAFileWithDamagedShapes)
{
    const std::filesystem::path design = scratch() / "part.k137";
    importBoxes(*ui, 2);
    answerFile(design);
    ui->trigger("Save");
    ui->trigger("New Design");
    std::string damaged = core::readFile(design);
    damaged[damaged.find("shapes/2.zst") + 40] ^= 1;
    std::ofstream(design, std::ios::binary) << damaged;

    allowProblem("shapes/2.zst can't be read from the design file");
    allowProblem("The imported shape is missing");
    ui->window().openDesignAt(design);
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(ui->state()["bodies"].size(), 1U);
    const QString lost = QString::fromStdString(ui->document().features().back().name);
    EXPECT_EQ(ui->statusText(), QStringLiteral("Opened part.k137. Shapes of %1 could not be read").arg(lost));
    const auto answer = [&](const QString& button) {
        answerReplace(QStringLiteral("Shapes of %1 could not be read. Replace part.k137 without them?").arg(lost),
                      button);
    };
    ui->session().setOriginVisible(true);
    answer("Cancel");
    ui->trigger("Save");
    EXPECT_EQ(core::readFile(design), damaged);
    EXPECT_TRUE(ui->state()["dirty"]);

    const std::filesystem::path history = scratch() / core::kHistoryFolderName;
    std::ofstream(history) << "in the way";
    allowProblem("Keeping the previous version failed");
    allowProblem("Save Failed");
    answer("Replace");
    answerMessage(QMessageBox::Ok);
    ui->trigger("Save");
    EXPECT_EQ(core::readFile(design), damaged) << "The only copy of the shapes is gone";
    std::filesystem::remove(history);

    answer("Replace");
    ui->trigger("Save");
    EXPECT_FALSE(ui->state()["dirty"]);
    ASSERT_EQ(core::versions(design).size(), 1U);
    EXPECT_EQ(core::readFile(core::versions(design).front().path), damaged);
    ui->session().setOriginVisible(false);
    ui->trigger("Save");
    EXPECT_FALSE(ui->state()["dirty"]) << "Save asks again";
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_EQ(ui->document().features().size(), 2U);
}

TEST_F(FilesTest, ADamagedDesignOffersItsVersions)
{
    const std::filesystem::path design = scratch() / "part.k137";
    importBoxes(*ui, 1);
    answerFile(design);
    ui->trigger("Save");
    importBoxes(*ui, 1);
    ui->trigger("Save");
    ASSERT_EQ(core::versions(design).size(), 1U);
    allowProblem("Open Failed");
    for (const bool gone : {false, true}) {
        SCOPED_TRACE(gone ? "gone" : "cut in half");
        ui->trigger("New Design");
        if (gone) {
            std::filesystem::remove(design);
        } else {
            std::filesystem::resize_file(design, std::filesystem::file_size(design) / 2);
        }
        answerDialog([gone](QWidget& widget) {
            EXPECT_EQ(widget.windowTitle(), QStringLiteral("Open Failed"));
            const auto* list = widget.findChild<QListWidget*>();
            if (list == nullptr) {
                ADD_FAILURE() << "No version is offered";
                widget.close();
                return;
            }
            EXPECT_EQ(list->count(), gone ? 2 : 1);
            EXPECT_TRUE(list->item(0)->text().startsWith(gone ? "Version 2" : "Version 1"));
            EXPECT_TRUE(list->currentItem()->text().startsWith("Version 1")) << "An unreadable version is suggested";
            const auto* message = widget.findChild<QLabel*>();
            EXPECT_TRUE(message->text().startsWith(gone ? "Could not open" : "The design file is damaged"))
                << message->text().toStdString();
            choose(widget, "Open");
        });
        ui->window().openDesignAt(design);
        EXPECT_FALSE(ui->window().waitUntilOpened());
        EXPECT_TRUE(ui->window().waitUntilOpened());
        EXPECT_EQ(ui->state()["bodies"].size(), 1U) << ui->state().dump(2);
        EXPECT_TRUE(ui->session().path().empty());
        EXPECT_EQ(ui->session().displayName(), QStringLiteral("part"));

        answerFile(design);
        if (!gone) {
            answerMessage(QMessageBox::Yes);
        }
        ui->trigger("Save");
        EXPECT_EQ(pendingAnswers(), 0U);
        EXPECT_EQ(ui->session().path(), design);
        EXPECT_EQ(core::peekDesign(design).features, 1U);
        EXPECT_EQ(core::versions(design).size(), 2U) << "Saving the version put the others out of reach";
    }
}

TEST_F(FilesTest, AVersionOpenedByHandIsACopyOfItsDesign)
{
    const std::filesystem::path design = scratch() / "part.k137";
    importBoxes(*ui, 1);
    answerFile(design);
    ui->trigger("Save");
    importBoxes(*ui, 1);
    ui->trigger("Save");
    ASSERT_EQ(core::versions(design).size(), 1U);
    const std::filesystem::path version = core::versions(design).front().path;
    const std::string kept = core::readFile(version);
    ui->window().openDesignAt(version);
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(ui->state()["bodies"].size(), 1U);
    EXPECT_EQ(ui->session().displayName(), QStringLiteral("part"));

    importBoxes(*ui, 2);
    answerDialog([&design](QWidget& widget) {
        const auto* dialog = qobject_cast<QFileDialog*>(&widget);
        if (dialog != nullptr) {
            const std::filesystem::path shown(dialog->selectedFiles().value(0).toStdU16String());
            std::error_code ec;
            EXPECT_TRUE(std::filesystem::equivalent(shown, design, ec)) << log::utf8(shown);
        }
        widget.close();
    });
    ui->trigger("Save");
    EXPECT_EQ(pendingAnswers(), 0U) << "Save wrote without asking where";
    EXPECT_EQ(core::readFile(version), kept) << "Save wrote over the version";
}

TEST_F(FilesTest, ClosingAsksWhenTheSavedFileIsGoneOrReplaced)
{
    const std::filesystem::path design = scratch() / "part.k137";
    const std::vector<std::pair<const char*, std::function<void()>>> ways{
        {"New Design", [this] { ui->trigger("New Design"); }},
        {"Open Design", [this] { ui->trigger("Open Design..."); }},
        {"Open Sample", [this] { ui->trigger("Open Sample"); }},
        {"file open event", [] { requestOpen(sample()); }},
        {"project panel", [this] { emit ui->window().findChild<app::ProjectPanel*>()->openDesignRequested(sample()); }},
        {"close", [this] { EXPECT_FALSE(ui->window().close()); }},
    };
    block(*ui);
    answerFile(design);
    ui->trigger("Save");
    for (const bool gone : {false, true}) {
        SCOPED_TRACE(gone ? "gone" : "replaced");
        const QString question = gone ? QStringLiteral("part.k137 is no longer in its folder. Save it again?")
                                      : QStringLiteral("part.k137 was changed outside this window. Replace it?");
        if (gone) {
            std::filesystem::remove(design);
        } else {
            std::filesystem::copy_file(sample(), design, std::filesystem::copy_options::overwrite_existing);
        }
        for (const auto& [name, leave] : ways) {
            SCOPED_TRACE(name);
            answerDialog([&question](QWidget& widget) {
                const auto* box = qobject_cast<QMessageBox*>(&widget);
                EXPECT_EQ(box != nullptr ? box->text() : widget.windowTitle(), question);
                widget.close();
            });
            leave();
            EXPECT_EQ(pendingAnswers(), 0U) << "The last copy went without a question";
            ASSERT_EQ(ui->document().features().size(), 2U);
        }
        EXPECT_FALSE(ui->state()["dirty"]);
        answerDialog([gone](QWidget& widget) { choose(widget, gone ? "Save" : "Replace"); });
        if (gone) {
            answerFile(design);
        }
        ui->trigger("New Design");
        EXPECT_EQ(pendingAnswers(), 0U);
        EXPECT_EQ(core::peekDesign(design).features, 2U);
        EXPECT_TRUE(ui->document().features().empty());
        ui->window().openDesignAt(design);
        ASSERT_TRUE(ui->window().waitUntilOpened());
    }
    std::filesystem::remove(design);
    answerDialog([](QWidget& widget) { choose(widget, "Don't Save"); });
    ui->trigger("New Design");
    EXPECT_TRUE(ui->document().features().empty());
}

TEST_F(FilesTest, AWriteDuringASaveIsNotTakenForOurs)
{
    const std::filesystem::path design = scratch() / "part.k137";
    const QString question = QStringLiteral("part.k137 was changed outside this window. Replace it?");
    const auto featuresIn = [](const std::filesystem::path& file) { return core::peekDesign(file).features; };
    int hoursAgo = 0;
    const auto changeWhen = [&design, &hoursAgo](core::WriteStep moment, const std::filesystem::path& folder) {
        core::observeWrites(
            [&design, &hoursAgo, moment, folder](core::WriteStep step, const std::filesystem::path& file) {
                if (step == moment && file.parent_path() == folder) {
                    core::observeWrites({});
                    std::filesystem::copy_file(sample(), design, std::filesystem::copy_options::overwrite_existing);
                    std::filesystem::last_write_time(design, std::filesystem::last_write_time(design) -
                                                                 std::chrono::hours(++hoursAgo));
                }
            });
    };
    const std::size_t foreign = featuresIn(sample());
    block(*ui);
    ASSERT_NE(foreign, 2U);

    answerFile(design);
    changeWhen(core::WriteStep::Replaced, scratch());
    ui->trigger("Save");
    EXPECT_FALSE(ui->state()["dirty"]);
    answerReplace(question, "Cancel");
    ui->trigger("Save");
    EXPECT_EQ(pendingAnswers(), 0U) << "The write right after the save was taken for ours";
    EXPECT_EQ(featuresIn(design), foreign);

    answerReplace(question, "Replace");
    ui->trigger("Save");
    ASSERT_EQ(featuresIn(design), 2U);
    ASSERT_EQ(core::versions(design).size(), 1U);
    ui->session().setOriginVisible(true);
    changeWhen(core::WriteStep::Forced, scratch());
    answerReplace(question, "Cancel");
    ui->trigger("Save");
    EXPECT_EQ(pendingAnswers(), 0U) << "A write during the save was replaced unasked";
    EXPECT_EQ(featuresIn(design), foreign);
    EXPECT_TRUE(ui->state()["dirty"]);

    answerReplace(question, "Replace");
    changeWhen(core::WriteStep::Forced, scratch());
    answerReplace(question, "Replace");
    ui->trigger("Save");
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_FALSE(ui->state()["dirty"]);
    EXPECT_EQ(featuresIn(design), 2U);
    EXPECT_EQ(featuresIn(core::versions(design).front().path), foreign) << "The replaced file is no version";

    ui->session().setOriginVisible(false);
    changeWhen(core::WriteStep::Replaced, core::historyFolder(design));
    answerReplace(question, "Cancel");
    ui->trigger("Save");
    EXPECT_EQ(pendingAnswers(), 0U) << "A write while the version was kept was replaced unasked";
    EXPECT_EQ(featuresIn(design), foreign);
}

TEST_F(FilesTest, TheRecoveryGoesOnlyAfterTheDesignIsOnDisk)
{
    const std::filesystem::path design = scratch() / "part.k137";
    importBoxes(*ui, 1);
    ASSERT_TRUE(autosave(*ui));
    std::vector<std::size_t> kept;
    core::observeWrites(
        [&kept](core::WriteStep, const std::filesystem::path&) { kept.push_back(recoveries().size()); });
    answerFile(design);
    ui->trigger("Save");
    core::observeWrites({});
    EXPECT_EQ(kept, (std::vector<std::size_t>{1, 1}));
    EXPECT_TRUE(recoveries().empty());
}

TEST_F(FilesTest, ASecondRecoveryOfTheSameDesignSaysItIsOlder)
{
    const std::filesystem::path design = scratch() / "part.k137";
    const std::filesystem::path newer = scratch() / "newer.k137";
    block(*ui);
    answerFile(design);
    ui->trigger("Save");
    core::ShapeStore shapes;
    core::saveDesign(core::Document{}, newer, shapes);
    ui.reset();
    std::filesystem::last_write_time(design, std::filesystem::last_write_time(design) - std::chrono::hours(5));
    const auto plant = [&design](const std::filesystem::path& content, const std::string& name, int hoursAgo) {
        const std::filesystem::path recovery = plantRecovery(content, name);
        noteRecovery(recovery, "part", design);
        std::filesystem::last_write_time(recovery,
                                         std::filesystem::last_write_time(design) + std::chrono::hours(5 - hoursAgo));
        return recovery;
    };
    plant(newer, "newer", 1);
    const std::filesystem::path older = plant(design, "older", 2);

    bool asked = false;
    answerRecoveryOf("part", "Recover", asked);
    bool told = false;
    answerDialog([&told](QWidget& widget) {
        const auto* box = qobject_cast<QMessageBox*>(&widget);
        ASSERT_NE(box, nullptr);
        EXPECT_EQ(box->text(), QStringLiteral("This recovery of part is older than the one that is open."));
        EXPECT_TRUE(box->informativeText().endsWith("Recover the older state?"))
            << box->informativeText().toStdString();
        ASSERT_NE(box->defaultButton(), nullptr);
        EXPECT_EQ(box->defaultButton()->text(), QStringLiteral("Not Now"));
        EXPECT_FALSE(box->defaultButton()->isHidden());
        told = true;
        choose(widget, "Recover");
    });
    answerMessage(QMessageBox::Save);
    ui = std::make_unique<UiDriver>();
    EXPECT_TRUE(QTest::qWaitFor([&told] { return told; }, kStartupOpenMs));
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_EQ(core::peekDesign(design).features, 0U) << "The newer recovery was not saved";
    ASSERT_EQ(ui->document().features().size(), 2U);
    EXPECT_TRUE(std::filesystem::exists(older));

    ui->trigger("Save");
    EXPECT_FALSE(ui->state()["dirty"]);
    EXPECT_EQ(core::peekDesign(design).features, 2U);
    EXPECT_EQ(core::versions(design).size(), 2U);
}

TEST_F(FilesTest, UndoToTheSavedStateKeepsTheAutosaveWhileRedoIsLeft)
{
    const std::filesystem::path design = scratch() / "part.k137";
    importBoxes(*ui, 1);
    answerFile(design);
    ui->trigger("Save");
    const auto keptFeatures = [] {
        const std::vector<std::filesystem::path> found = recoveries();
        return found.size() == 1 ? core::peekDesign(found.front()).features : 0U;
    };
    importBoxes(*ui, 1);
    importBoxes(*ui, 1);
    ASSERT_TRUE(autosave(*ui));
    ASSERT_EQ(keptFeatures(), 3U);
    ui->session().undo();
    ASSERT_TRUE(autosave(*ui));
    EXPECT_EQ(keptFeatures(), 3U) << "An autosave during undo cost the work redo still holds";
    ui->session().undo();
    EXPECT_FALSE(ui->state()["dirty"]);
    EXPECT_EQ(keptFeatures(), 3U) << "Undo to the save cost the work redo still holds";
    ASSERT_TRUE(autosave(*ui));
    EXPECT_EQ(keptFeatures(), 3U);

    ui->trigger("Save");
    EXPECT_TRUE(recoveries().empty()) << "Saved work is offered again";
    ui->session().redo();
    ASSERT_TRUE(autosave(*ui));
    EXPECT_EQ(keptFeatures(), 2U);
    ui->session().undo();
    importBoxes(*ui, 3);
    ASSERT_TRUE(autosave(*ui));
    EXPECT_EQ(keptFeatures(), 4U) << "An edit after undo is not kept";
    importBoxes(*ui, 1);
    ASSERT_TRUE(autosave(*ui));
    EXPECT_EQ(keptFeatures(), 5U);
    ui->session().undo();
    importBoxes(*ui, 2);
    ui->session().undo();
    ASSERT_TRUE(autosave(*ui));
    EXPECT_EQ(keptFeatures(), 4U) << "The recovery holds an edit that another one replaced";
    ui->session().undo();
    ui->trigger("New Design");
    EXPECT_TRUE(recoveries().empty()) << "Dropped work is offered again";
}

#ifdef _WIN32
TEST_F(FilesTest, AFailedSaveKeepsNoSecondCopy)
{
    const std::filesystem::path design = scratch() / "part.k137";
    block(*ui);
    answerFile(design);
    ui->trigger("Save");
    ui->session().setOriginVisible(true);
    HANDLE held = CreateFileW(design.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(held, INVALID_HANDLE_VALUE);
    allowProblem("Save Failed");
    for (int i = 0; i < 3; ++i) {
        QString message;
        answerDialog([&message](QWidget& widget) {
            const auto* box = qobject_cast<QMessageBox*>(&widget);
            message = box != nullptr ? box->text() : widget.windowTitle();
            widget.close();
        });
        ui->trigger("Save");
        EXPECT_TRUE(message.endsWith("part.k137, another program holds it")) << message.toStdString();
        EXPECT_TRUE(ui->state()["dirty"]);
    }
    EXPECT_EQ(core::versions(design).size(), 1U);

    std::thread release([held] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CloseHandle(held);
    });
    ui->trigger("Save");
    release.join();
    EXPECT_FALSE(ui->state()["dirty"]) << "Save gave up on a file that was held for a moment";
    EXPECT_EQ(core::versions(design).size(), 1U);
}
#endif

TEST_F(FilesTest, ImportingAsksBeforeDroppingAnOpenTool)
{
    const std::filesystem::path design = scratch() / "part.k137";
    const std::filesystem::path step = scratch() / "box.step";
    geometry::writeStep({{"Box", geometry::makeBox(kBoxSide, kBoxSide, kBoxSide), std::nullopt}}, step);
    block(*ui);
    answerFile(design);
    ui->trigger("Save");
    ui->session().setOriginVisible(true);
    ui->trigger("Save");
    ui->trigger("Offset Plane");
    ui->click(ui->originPlane(core::OriginPlane::XY));
    ASSERT_TRUE(ui->button("OK")->isEnabled());

    const auto answerDrop = [](const QString& action, const QString& choice) {
        answerDialog([action, choice](QWidget& widget) {
            const auto* box = qobject_cast<QMessageBox*>(&widget);
            if (box == nullptr) {
                ADD_FAILURE() << "No question before " << action.toStdString();
                widget.close();
                return;
            }
            EXPECT_EQ(box->text(), QStringLiteral("The open Offset Plane is not finished. %1 drops it.").arg(action));
            EXPECT_EQ(box->defaultButton(), box->button(QMessageBox::Cancel));
            choose(widget, choice);
        });
    };
    answerDrop("Importing", "Cancel");
    ui->trigger("Import STEP...");
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_TRUE(ui->state()["featurePanel"]);
    answerDialog([](QWidget& widget) { choose(widget, "Restore"); });
    answerDrop("Restoring", "Cancel");
    ui->trigger("Version History...");
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_TRUE(ui->state()["featurePanel"]);
    EXPECT_FALSE(ui->state()["dirty"]);

    answerDrop("Importing", "Import");
    answerFile(step);
    ui->trigger("Import STEP...");
    EXPECT_EQ(pendingAnswers(), 0U);
    EXPECT_FALSE(ui->state()["featurePanel"]);
    EXPECT_EQ(ui->document().features().size(), 3U);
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
    ASSERT_TRUE(autosave(*ui));
    ui->session().setOriginVisible(true);
    ASSERT_TRUE(timer->isActive()) << "Autosave heard only of the first change";
    ASSERT_TRUE(autosave(*ui));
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
