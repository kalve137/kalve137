// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/shell/main_window.h"

#include "app/feature/feature_panel.h"
#include "app/feature/measure_panel.h"
#include "app/panels/browser_panel.h"
#include "app/panels/parameters_dialog.h"
#include "app/panels/project_panel.h"
#include "app/panels/timeline_widget.h"
#include "app/session/autosave.h"
#include "app/session/design_load.h"
#include "app/session/design_loader.h"
#include "app/session/design_session.h"
#include "app/session/paths.h"
#include "app/session/step_import.h"
#include "app/shell/command_search.h"
#include "app/shell/modal_scrim.h"
#include "app/shell/version_dialog.h"
#include "app/theme/theme.h"
#include "app/view/camera_commands.h"
#include "app/view/scene.h"

#include "core/history.h"
#include "core/serialization.h"
#include "geometry/exchange.h"
#include "log/log.h"
#include "render/rhi/viewport.h"
#include "viewer/occt_view_widget.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

namespace kalve137::app {

namespace {

constexpr int kMaxRecentProjects = 8;
const char* const kRecentProjectsKey = "recentProjects";
const char* const kLastFolderKey = "lastFolder";

QString defaultFolder()
{
    QString last = QSettings().value(kLastFolderKey).toString();
    if (!last.isEmpty() && QDir(last).exists()) {
        return last;
    }
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
}

void rememberFolder(const std::filesystem::path& folder)
{
    QSettings().setValue(kLastFolderKey, toQString(folder));
}

QStringList recentProjects()
{
    return QSettings().value(kRecentProjectsKey).toStringList();
}

class BusyCursor {
public:
    BusyCursor() { QGuiApplication::setOverrideCursor(Qt::WaitCursor); }
    ~BusyCursor() { QGuiApplication::restoreOverrideCursor(); }
    BusyCursor(const BusyCursor&) = delete;
    BusyCursor& operator=(const BusyCursor&) = delete;
};

constexpr int kImportProgressSteps = 1000;
constexpr int kImportDialogDelayMs = 300;
constexpr int kImportPollMs = 50;
constexpr int kImportDialogWidth = theme::kWidthNarrow;

class ImportDialog : public QDialog {
public:
    ImportDialog(QWidget* parent, const QString& fileName, std::function<void()> onCancel)
        : QDialog(parent, Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint),
          m_label(new QLabel(MainWindow::tr("Importing %1...").arg(fileName), this)), m_bar(new QProgressBar(this)),
          m_cancel(new QPushButton(MainWindow::tr("Cancel"), this)), m_onCancel(std::move(onCancel))
    {
        setObjectName("importProgress");
        setWindowTitle(MainWindow::tr("Import STEP"));
        setWindowModality(Qt::WindowModal);
        m_bar->setRange(0, 0);
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(m_label);
        layout->addWidget(m_bar);
        auto* buttons = new QHBoxLayout;
        buttons->addStretch();
        buttons->addWidget(m_cancel);
        layout->addLayout(buttons);
        setFixedWidth(std::max(sizeHint().width(), kImportDialogWidth));
        connect(m_cancel, &QPushButton::clicked, this, &ImportDialog::cancel);
        auto* delay = new QTimer(this);
        delay->setSingleShot(true);
        connect(delay, &QTimer::timeout, this, &QDialog::show);
        delay->start(kImportDialogDelayMs);
    }

    void setFraction(double done)
    {
        if (m_cancel->isEnabled()) {
            m_bar->setRange(0, kImportProgressSteps);
            m_bar->setValue(static_cast<int>(done * kImportProgressSteps));
        }
    }

    void reject() override { cancel(); }

protected:
    void closeEvent(QCloseEvent* event) override
    {
        event->ignore();
        cancel();
    }

private:
    void cancel()
    {
        if (!m_cancel->isEnabled()) {
            return;
        }
        m_cancel->setEnabled(false);
        m_label->setText(MainWindow::tr("Stopping import..."));
        m_bar->setRange(0, 0);
        m_onCancel();
    }

    QLabel* m_label;
    QProgressBar* m_bar;
    QPushButton* m_cancel;
    std::function<void()> m_onCancel;
};

ImportedStep readStepInBackground(QWidget* parent, const std::filesystem::path& path)
{
    std::atomic<double> fraction = 0.0;
    std::atomic<bool> stop = false;
    auto task = std::async(std::launch::async, [&] {
        return readStepForImport(path, [&](double done) {
            fraction = done;
            return !stop;
        });
    });

    ImportDialog dialog(parent, toQString(path.filename()), [&] { stop = true; });
    QEventLoop loop;
    QTimer poll;
    poll.start(kImportPollMs);
    while (task.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        const QEventLoop::ProcessEventsFlags heard =
            dialog.isVisible() ? QEventLoop::AllEvents : QEventLoop::ExcludeUserInputEvents;
        loop.processEvents(heard | QEventLoop::WaitForMoreEvents);
        if (const double done = fraction; done > 0.0) {
            dialog.setFraction(done);
        }
    }
    return task.get();
}

void reportFailure(QWidget* parent, const QString& title, const QString& message)
{
    K137_ERROR(Io, "{}: {}", title.toStdString(), message.toStdString());
    QMessageBox::critical(parent, title, message);
}

void reportFailure(QWidget* parent, const QString& title, const std::exception& error)
{
    reportFailure(parent, title, QString::fromUtf8(error.what()));
}

bool confirmReplace(QWidget* parent, const QString& title, const std::filesystem::path& file)
{
    QMessageBox box(QMessageBox::Question, title,
                    MainWindow::tr("%1 already exists. Replace it?").arg(toQString(file.filename())),
                    QMessageBox::Cancel, parent);
    const QPushButton* replace = box.addButton(MainWindow::tr("Replace"), QMessageBox::AcceptRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    return box.clickedButton() == replace;
}

std::filesystem::path askSavePath(QWidget* parent, const QString& title, QString suggested, const QString& filter,
                                  const std::function<std::filesystem::path(std::filesystem::path)>& withEnding)
{
    while (true) {
        const QString file =
            dimmed(parent, [&] { return QFileDialog::getSaveFileName(parent, title, suggested, filter); });
        if (file.isEmpty()) {
            return {};
        }
        const std::filesystem::path typed = toPath(file);
        std::filesystem::path path = withEnding(typed);
        std::error_code error;
        if (path == typed || !std::filesystem::exists(path, error) || confirmReplace(parent, title, path)) {
            rememberFolder(path.parent_path());
            return path;
        }
        suggested = toQString(path);
    }
}

void rememberProject(const std::filesystem::path& root)
{
    QStringList list = recentProjects();
    const QString path = toQString(root);
    list.removeAll(path);
    list.prepend(path);
    while (list.size() > kMaxRecentProjects) {
        list.removeLast();
    }
    QSettings().setValue(kRecentProjectsKey, list);
}

} // namespace

void MainWindow::restoreSession()
{
    const QStringList recent = recentProjects();
    if (m_preferences.reopenLastProject && !recent.isEmpty() &&
        core::Project::isProjectFolder(toPath(recent.front()))) {
        openProjectAt(toPath(recent.front()));
    }
    updateRecentProjects();
    QTimer::singleShot(0, this, [this] {
        offerCrashReport();
        offerRecoveries();
    });
}

void MainWindow::offerRecoveries()
{
    FoundRecoveries found = Autosave::findRecoveries();
    for (const UnreadableRecovery& unreadable : found.unreadable) {
        reportFailure(
            this, tr("Recovery Failed"),
            tr("Changes to %1 could not be recovered and were kept in %2. %3.")
                .arg(unreadable.name, QDir::toNativeSeparators(toQString(unreadable.file)), unreadable.reason));
    }
    m_waitingRecoveries = std::move(found.newestFirst);
    offerNextRecovery();
}

void MainWindow::offerNextRecovery()
{
    while (!m_waitingRecoveries.empty()) {
        const auto recovery = std::make_shared<Recovery>(std::move(m_waitingRecoveries.front()));
        m_waitingRecoveries.erase(m_waitingRecoveries.begin());
        if (wantsRecovery(*recovery) && maybeSave()) {
            recover(recovery);
            return;
        }
    }
    m_offeringRecoveries = false;
}

bool MainWindow::wantsRecovery(const Recovery& recovery)
{
    const QDateTime sourceSavedAt = QFileInfo(toQString(recovery.source)).lastModified();
    const bool outdated = sourceSavedAt.isValid() && sourceSavedAt > recovery.savedAt;
    const auto shortTime = [](const QDateTime& time) { return QLocale().toString(time, QLocale::ShortFormat); };
    QMessageBox box(this);
    box.setWindowTitle(tr("Recover Design"));
    box.setIcon(QMessageBox::Question);
    QPushButton* recover = box.addButton(tr("Recover"), QMessageBox::AcceptRole);
    QPushButton* discard = box.addButton(tr("Discard"), QMessageBox::DestructiveRole);
    QPushButton* later = box.addButton(tr("Not Now"), QMessageBox::RejectRole);
    if (outdated) {
        box.setText(tr("%1 was saved again after this recovery.").arg(recovery.name));
        box.setInformativeText(tr("The recovery holds changes up to %1, the design was saved %2. "
                                  "Recover the older state?")
                                   .arg(shortTime(recovery.savedAt), shortTime(sourceSavedAt)));
    } else {
        box.setText(tr("Kalve 137 closed before %1 was saved.").arg(recovery.name));
        box.setInformativeText(tr("Changes up to %1 were kept. Recover them?").arg(shortTime(recovery.savedAt)));
        later->hide();
    }
    box.setDefaultButton(outdated ? later : recover);
    box.setEscapeButton(later);
    box.exec();
    const QAbstractButton* clicked = box.clickedButton();
    const char* choice = clicked == recover ? "recovered" : clicked == discard ? "discarded" : "postponed";
    K137_INFO(App, "Recovery offered for {}, {}", recovery.name.toStdString(), choice);
    if (clicked == discard) {
        Autosave::remove(recovery);
    }
    return clicked == recover;
}

void MainWindow::recover(const std::shared_ptr<Recovery>& recovery)
{
    Opening opening{.name = recovery->name,
                    .failureTitle = tr("Recovery Failed"),
                    .doneMessage = tr("Recovered %1, save to keep it").arg(recovery->name),
                    .adopt = [this, recovery](LoadedDesign& design) {
                        m_autosave->takeOver(*recovery);
                        m_session->adopt(design, true);
                    }};
    startOpening(std::move(opening), [document = std::move(recovery->document), source = recovery->source,
                                      onDisk = recovery->onDisk ? recovery->onDisk : core::stampOf(recovery->source)](
                                         LoadProgress& progress) mutable {
        auto design = std::make_unique<LoadedDesign>();
        design->path = source;
        design->onDisk = onDisk;
        design->document = std::move(document);
        prepareDesign(*design, progress);
        return design;
    });
    connect(this, &MainWindow::openingFinished, this, &MainWindow::offerNextRecovery,
            static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::SingleShotConnection));
}

void MainWindow::showVersionHistory()
{
    if (m_session->path().empty()) {
        QMessageBox::information(this, tr("Version History"),
                                 tr("Save the design first. Every later save keeps the one before it."));
        return;
    }
    const std::optional<std::filesystem::path> chosen = chooseVersion(this, m_session->path());
    if (!chosen) {
        return;
    }
    core::Document document;
    try {
        document = core::loadDesign(*chosen, shapesOf(m_session->path()));
    } catch (const std::exception& error) {
        reportFailure(this, tr("Restore Failed"), error);
        return;
    }
    K137_INFO(App, "Restoring version {}", log::utf8(*chosen));
    leaveModes();
    m_session->edit(tr("Restore %1").arg(toQString(chosen->stem())),
                    [&](core::Document& current) { current = std::move(document); });
    statusBar()->showMessage(tr("Restored %1, undo to go back").arg(toQString(chosen->stem())), kMessageTimeoutMs);
}

bool MainWindow::maybeSave()
{
    const QString openTool = m_featurePanel->unsavedTool();
    if (!m_session->isDirty() && openTool.isEmpty()) {
        return true;
    }
    cancelOpening();
    QMessageBox box(QMessageBox::Question, tr("Kalve 137"), tr("Save changes to %1?").arg(m_session->displayName()),
                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
    box.button(QMessageBox::Discard)->setText(tr("Don't Save"));
    if (!openTool.isEmpty()) {
        box.setInformativeText(tr("The open %1 is not finished and won't be saved.").arg(openTool));
    }
    box.setDefaultButton(QMessageBox::Save);
    const auto answer = static_cast<QMessageBox::StandardButton>(box.exec());
    if (answer == QMessageBox::Save) {
        return save();
    }
    return answer == QMessageBox::Discard;
}

bool MainWindow::save()
{
    if (m_session->path().empty()) {
        return saveAs();
    }
    if (!core::stampOf(m_session->path())) {
        statusBar()->showMessage(
            tr("%1 is no longer in its folder, choose where to save it").arg(toQString(m_session->path().filename())),
            kMessageTimeoutMs);
        return saveAs();
    }
    if (m_session->isChangedOutside()) {
        QMessageBox box(
            QMessageBox::Warning, tr("Save Design"),
            tr("%1 was changed outside this window. Replace it?").arg(toQString(m_session->path().filename())),
            QMessageBox::Cancel, this);
        const QPushButton* replace = box.addButton(tr("Replace"), QMessageBox::AcceptRole);
        const QPushButton* elsewhere = box.addButton(tr("Save As"), QMessageBox::ActionRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() == elsewhere) {
            return saveAs();
        }
        if (box.clickedButton() != replace) {
            return false;
        }
    }
    return writeDesign(m_session->path());
}

core::ShapeStore& MainWindow::shapesOf(const std::filesystem::path& design)
{
    m_shapes.setFolder(core::shapeFolder(design));
    return m_shapes;
}

bool MainWindow::saveAs()
{
    QString folder = defaultFolder();
    std::error_code error;
    if (std::filesystem::exists(m_session->path().parent_path(), error)) {
        folder = toQString(m_session->path().parent_path());
    } else if (m_project && std::filesystem::exists(m_project->root(), error)) {
        folder = toQString(m_project->root());
    }
    const QString suggested = folder + "/" + m_session->displayName() + core::kDesignExtension;
    const std::filesystem::path path = askSavePath(this, tr("Save Design"), suggested, tr("Kalve 137 design (*.k137)"),
                                                   [](std::filesystem::path file) {
                                                       if (file.extension() != core::kDesignExtension) {
                                                           file += core::kDesignExtension;
                                                       }
                                                       return file;
                                                   });
    return !path.empty() && writeDesign(path);
}

bool MainWindow::writeDesign(const std::filesystem::path& path)
{
    const bool elsewhere = path != m_session->path();
    const bool changedOutside = !elsewhere && m_session->isChangedOutside();
    bool tellVersionLost = false;
    try {
        if (elsewhere) {
            core::setForeignHistoryAside(path);
        }
        if (elsewhere || m_session->isDirty() || changedOutside) {
            core::archiveVersion(path);
            m_toldVersionLost.reset();
        }
    } catch (const std::exception& error) {
        K137_WARN(Io, "Keeping the previous version failed: {}", error.what());
        tellVersionLost = changedOutside || m_toldVersionLost != path;
        m_toldVersionLost = path;
    }
    try {
        core::keepForeignShapes(path);
        core::saveDesign(m_session->document(), path, shapesOf(path));
    } catch (const std::exception& error) {
        reportFailure(this, tr("Save Failed"), error);
        return false;
    }
    try {
        core::pruneShapes(path);
    } catch (const std::exception& error) {
        K137_WARN(Io, "Removing unused shapes failed: {}", error.what());
    }
    m_session->markSaved(path);
    const QString file = toQString(path.filename());
    const QString openTool = m_featurePanel->unsavedTool();
    const QString saved =
        openTool.isEmpty() ? tr("Saved %1").arg(file) : tr("Saved %1 without the open %2").arg(file, openTool);
    statusBar()->showMessage(tellVersionLost ? tr("%1, the version before it could not be kept").arg(saved) : saved,
                             kMessageTimeoutMs);
    return true;
}

void MainWindow::newDesign()
{
    if (!maybeSave()) {
        return;
    }
    cancelOpening();
    showUntitled(core::Document{});
}

void MainWindow::showUntitled(core::Document document)
{
    leaveModes();
    hideSurfaceParts();
    m_session->reset(std::move(document), {});
    m_cameraCommands->home(CameraCommands::Move::Jump);
}

void MainWindow::openDesign()
{
    if (!maybeSave()) {
        return;
    }
    const QString folder = m_project ? toQString(m_project->root()) : defaultFolder();
    const QString file = dimmed(this, [&] {
        return QFileDialog::getOpenFileName(this, tr("Open Design"), folder,
                                            tr("Designs and STEP files (*.k137 *.step *.stp)") + ";;" +
                                                tr("Kalve 137 design (*.k137)") + ";;" + tr("STEP (*.step *.stp)"));
    });
    if (!file.isEmpty()) {
        rememberFolder(toPath(file).parent_path());
        openDesignAt(toPath(file));
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() != QEvent::FileOpen) {
        return QMainWindow::eventFilter(watched, event);
    }
    const std::filesystem::path path = toPath(static_cast<QFileOpenEvent*>(event)->file());
    const bool started = m_viewport != nullptr ? m_viewport->isReady() || m_viewport->hasFailed() : m_view->isReady();
    if (started) {
        openWhenFree(path);
    } else {
        openDesignWhenShown(path);
    }
    return true;
}

void MainWindow::openWhenFree(const std::filesystem::path& path)
{
    m_requestedDesign = path;
    announceOpening(path);
    openRequestedDesign();
}

void MainWindow::openRequestedDesign()
{
    if (!m_requestedDesign || !isVisible()) {
        return;
    }
    if (m_offeringRecoveries || m_readingStep || QApplication::activeModalWidget() != nullptr) {
        QTimer::singleShot(kOpenPollMs, this, &MainWindow::openRequestedDesign);
        return;
    }
    const std::filesystem::path path = *std::exchange(m_requestedDesign, std::nullopt);
    if (maybeSave()) {
        openDesignAt(path);
    } else {
        m_opensWhenShown = false;
        statusBar()->clearMessage();
    }
}

void MainWindow::announceOpening(const std::filesystem::path& path)
{
    m_opensWhenShown = true;
    statusBar()->showMessage(tr("Opening %1...").arg(toQString(path.filename())));
}

void MainWindow::openDesignWhenShown(const std::filesystem::path& path)
{
    announceOpening(path);
    auto connections = std::make_shared<std::vector<QMetaObject::Connection>>();
    const auto open = [this, path, connections](bool drawn) {
        if (drawn && !centralWidget()->isVisible()) {
            return;
        }
        for (const QMetaObject::Connection& connection : *connections) {
            disconnect(connection);
        }
        connections->clear();
        QTimer::singleShot(0, this, [this, path] { openWhenFree(path); });
    };
    if (centralWidget() == m_viewport) {
        connections->push_back(connect(m_viewport, &QRhiWidget::frameSubmitted, this, [open] { open(true); }));
        connections->push_back(connect(m_viewport, &render::Viewport::ready, this, [open] { open(false); }));
        connections->push_back(connect(m_viewport, &QRhiWidget::renderFailed, this, [open] { open(false); }));
    } else if (centralWidget() == m_view) {
        connections->push_back(connect(m_view, &viewer::OcctViewWidget::rendered, this, [open] { open(true); }));
    } else {
        open(false);
    }
}

void MainWindow::openDesignAt(const std::filesystem::path& path)
{
    m_opensWhenShown = false;
    if (isStepFile(path)) {
        openStepAt(path);
        return;
    }
    const QString fileName = toQString(path.filename());
    Opening opening{.name = fileName,
                    .failureTitle = tr("Open Failed"),
                    .doneMessage = tr("Opened %1").arg(fileName),
                    .adopt = [this](LoadedDesign& design) {
                        const std::filesystem::path folder = design.path.parent_path();
                        std::error_code ec;
                        if (core::Project::isProjectFolder(folder) &&
                            (!m_project || !std::filesystem::equivalent(m_project->root(), folder, ec))) {
                            try {
                                setProject(core::Project::open(folder));
                            } catch (const std::exception& error) {
                                K137_WARN(Io, "Opening the design's project failed: {}", error.what());
                            }
                        }
                        m_shapes = std::move(design.shapes);
                        m_session->adopt(design, false);
                    }};
    startOpening(std::move(opening), [path](LoadProgress& progress) {
        std::unique_ptr<LoadedDesign> design = readDesign(path, progress);
        prepareDesign(*design, progress);
        return design;
    });
}

void MainWindow::openStepAt(const std::filesystem::path& path)
{
    cancelOpening();
    std::optional<ImportedStep> imported = readStep(path);
    m_opened = imported.has_value();
    if (imported) {
        showUntitled(core::Document{});
        addImport(path, std::move(*imported));
    }
}

void MainWindow::startOpening(Opening opening, std::function<std::unique_ptr<LoadedDesign>(LoadProgress&)> job)
{
    if (m_opening) {
        K137_INFO(Io, "Opening {} superseded by {}", m_opening->name.toStdString(), opening.name.toStdString());
    } else {
        QGuiApplication::setOverrideCursor(Qt::BusyCursor);
    }
    leaveModes();
    m_measurePanel->stop();
    K137_INFO(Io, "Opening {} on the worker", opening.name.toStdString());
    opening.serial = ++m_openings;
    m_opening = std::move(opening);
    m_openTimer.start();
    m_loader->start(std::move(job));
    statusBar()->showMessage(tr("Opening %1...").arg(m_opening->name));
    showOpeningState();
}

void MainWindow::adoptOpened(const std::shared_ptr<LoadedDesign>& design)
{
    if (!m_opening) {
        return;
    }
    QElapsedTimer timer;
    timer.start();
    const qint64 worker = m_openTimer.elapsed();
    Opening& opening = *m_opening;
    opening.adopted = true;
    showOpeningState();
    leaveModes();
    hideSurfaceParts();
    opening.adopt(*design);
    const bool stepping = m_scene->isShowingBodies();
    m_cameraCommands->home(CameraCommands::Move::Jump, stepping ? design->bounds : Bnd_Box());
    K137_INFO(Io, "Opened {}: {} ms until ready on the worker, {} ms to swap in on the UI thread",
              opening.name.toStdString(), worker, timer.elapsed());
    if (!stepping) {
        endOpening(true);
        return;
    }
    connect(
        m_scene.get(), &Scene::bodiesShown, this,
        [this, serial = opening.serial] {
            if (m_opening && m_opening->serial == serial) {
                m_cameraCommands->home(CameraCommands::Move::Jump);
                endOpening(true);
            }
        },
        Qt::SingleShotConnection);
}

void MainWindow::failOpening(const QString& message)
{
    if (!m_opening) {
        return;
    }
    const QString title = m_opening->failureTitle;
    endOpening(false);
    statusBar()->clearMessage();
    reportFailure(this, title, message);
}

bool MainWindow::cancelOpening()
{
    if (!m_opening || m_opening->adopted) {
        return false;
    }
    m_loader->cancel();
    K137_INFO(Io, "Opening {} canceled", m_opening->name.toStdString());
    endOpening(false);
    statusBar()->showMessage(tr("Opening canceled"), kMessageTimeoutMs);
    return true;
}

void MainWindow::endOpening(bool opened)
{
    if (!m_opening) {
        return;
    }
    const QString done = m_opening->doneMessage;
    m_opening.reset();
    m_opened = opened;
    QGuiApplication::restoreOverrideCursor();
    showOpeningState();
    if (opened) {
        statusBar()->showMessage(done, kMessageTimeoutMs);
    }
    emit openingFinished(opened);
}

void MainWindow::showOpeningState()
{
    const bool opening = isOpening();
    const bool cancelable = m_opening.has_value() && !m_opening->adopted;
    centralWidget()->setEnabled(!opening);
    m_timeline->setEnabled(!opening);
    m_browser->setEnabled(!opening);
    if (m_parameters != nullptr) {
        m_parameters->setEnabled(!opening);
    }
    if (opening && m_openProgress->isHidden()) {
        statusBar()->addPermanentWidget(m_openProgress);
        statusBar()->addPermanentWidget(m_openCancel);
        m_openProgress->show();
    } else if (!opening) {
        statusBar()->removeWidget(m_openProgress);
        statusBar()->removeWidget(m_openCancel);
    }
    m_openCancel->setVisible(cancelable);
    if (cancelable) {
        m_openProgress->setRange(0, kOpenProgressSteps);
        m_openProgress->setValue(0);
        m_openPoll->start();
    } else {
        m_openProgress->setRange(0, 0);
        m_openPoll->stop();
    }
    updateActions();
}

bool MainWindow::waitUntilOpened()
{
    if (isOpening()) {
        QEventLoop loop;
        connect(this, &MainWindow::openingFinished, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return m_opened;
}

void MainWindow::openSample()
{
    if (!maybeSave()) {
        return;
    }
    cancelOpening();
    QFile file(QStringLiteral(":/kalve137/samples/dodecahedron.k137"));
    core::Document document;
    try {
        if (!file.open(QIODevice::ReadOnly)) {
            throw std::runtime_error(file.errorString().toStdString());
        }
        core::ShapeStore shapes;
        document = core::fromJson(file.readAll().toStdString(), shapes);
    } catch (const std::exception& error) {
        reportFailure(this, tr("Open Failed"), error);
        return;
    }
    showUntitled(std::move(document));
}

void MainWindow::newProject()
{
    bool ok = false;
    const QString name =
        QInputDialog::getText(this, tr("New Project"), tr("Project name"), QLineEdit::Normal, tr("My Project"), &ok)
            .trimmed();
    if (!ok || name.isEmpty()) {
        return;
    }
    const QString parent = dimmed(this, [&] {
        return QFileDialog::getExistingDirectory(this, tr("Where should the project folder go?"), defaultFolder());
    });
    if (parent.isEmpty()) {
        return;
    }
    rememberFolder(toPath(parent));
    const std::filesystem::path folder = toPath(parent) / toPath(name);
    try {
        setProject(core::Project::create(folder, name.toStdString()));
    } catch (const std::exception& error) {
        reportFailure(this, tr("New Project Failed"), error);
    }
}

void MainWindow::openProject()
{
    const QString folder = dimmed(this, [&] {
        return QFileDialog::getExistingDirectory(this, tr("Open Project Folder"),
                                                 m_project ? toQString(m_project->root()) : defaultFolder());
    });
    if (folder.isEmpty()) {
        return;
    }
    const std::filesystem::path path = toPath(folder);
    rememberFolder(path.parent_path());
    if (!core::Project::isProjectFolder(path)) {
        const auto answer = QMessageBox::question(
            this, tr("Open Project"),
            tr("This folder is not a Kalve 137 project yet. Make it one? Existing files stay as they are."));
        if (answer != QMessageBox::Yes) {
            return;
        }
        try {
            setProject(core::Project::create(path, toQString(path.filename()).toStdString()));
        } catch (const std::exception& error) {
            reportFailure(this, tr("Open Project Failed"), error);
        }
        return;
    }
    openProjectAt(path);
}

void MainWindow::openProjectAt(const std::filesystem::path& folder)
{
    try {
        setProject(core::Project::open(folder));
    } catch (const std::exception& error) {
        reportFailure(this, tr("Open Project Failed"), error);
    }
}

void MainWindow::setProject(std::optional<core::Project> project)
{
    m_project = std::move(project);
    if (m_project) {
        rememberProject(m_project->root());
        updateRecentProjects();
    }
    m_projectPanel->setProject(m_project);
    updateTitle();
}

void MainWindow::updateRecentProjects()
{
    m_recentMenu->clear();
    for (const QString& path : recentProjects()) {
        if (!core::Project::isProjectFolder(toPath(path))) {
            continue;
        }
        QAction* recent = m_recentMenu->addAction(QDir::toNativeSeparators(path), this,
                                                  [this, path] { openProjectAt(toPath(path)); });
        recent->setProperty(kHiddenFromCommandSearch, true);
    }
    m_recentMenu->setEnabled(!m_recentMenu->isEmpty());
}

std::filesystem::path MainWindow::exportPath(const QString& extension, const QString& filter)
{
    if (m_session->model().bodies.empty()) {
        QMessageBox::information(this, tr("Export"), tr("There are no bodies to export yet."));
        return {};
    }
    QString folder = defaultFolder();
    if (m_project) {
        try {
            folder = toQString(m_project->exportsFolder());
        } catch (const std::exception&) {
            folder = toQString(m_project->root());
        }
    } else if (!m_session->path().empty()) {
        folder = toQString(m_session->path().parent_path());
    }
    return askSavePath(this, tr("Export"), folder + "/" + m_session->displayName() + extension, filter,
                       [&extension](std::filesystem::path file) {
                           if (file.extension().empty()) {
                               file += extension.toStdString();
                           }
                           return file;
                       });
}

void MainWindow::importStep()
{
    const QString folder = m_project ? toQString(m_project->root()) : defaultFolder();
    const QString file = dimmed(
        this, [&] { return QFileDialog::getOpenFileName(this, tr("Import STEP"), folder, tr("STEP (*.step *.stp)")); });
    if (file.isEmpty()) {
        return;
    }
    const std::filesystem::path path = toPath(file);
    rememberFolder(path.parent_path());
    if (std::optional<ImportedStep> imported = readStep(path)) {
        addImport(path, std::move(*imported));
    }
}

std::optional<ImportedStep> MainWindow::readStep(const std::filesystem::path& path)
{
    statusBar()->showMessage(tr("Importing %1...").arg(toQString(path.filename())));
    QElapsedTimer timer;
    timer.start();
    const QScopedValueRollback reading(m_readingStep, true);
    try {
        ImportedStep imported = readStepInBackground(this, path);
        K137_INFO(Io, "Read {}: {} ms on the worker", log::utf8(path.filename()), timer.elapsed());
        return imported;
    } catch (const geometry::ImportCanceled&) {
        statusBar()->showMessage(tr("Import canceled"), kMessageTimeoutMs);
    } catch (const std::exception& error) {
        statusBar()->clearMessage();
        reportFailure(this, tr("Import Failed"), error);
    }
    return std::nullopt;
}

void MainWindow::addImport(const std::filesystem::path& path, ImportedStep imported)
{
    QElapsedTimer timer;
    timer.start();
    const bool anySolid = std::ssize(imported.parts) > imported.surfaceParts;
    leaveModes();
    {
        const BusyCursor busy;
        for (std::size_t i = 0; i < imported.meshes.size(); ++i) {
            m_session->snapshots().seed(imported.parts[i].shape, imported.meshes[i]);
        }
        m_session->edit(tr("Import %1").arg(toQString(path.stem())), [&](core::Document& document) {
            document.add(importFeature(path, std::move(imported.parts)));
        });
        m_cameraCommands->fit(CameraCommands::Move::Jump);
    }
    statusBar()->showMessage(tr("Imported %1").arg(toQString(path.filename())), kMessageTimeoutMs);
    showSurfaceParts(imported.surfaceParts, anySolid);
    const auto logFirstFrame = [timer, file = log::utf8(path.filename())] {
        K137_INFO(Io, "Imported {}: {} ms on the UI thread until the first frame", file, timer.elapsed());
    };
    if (m_viewport != nullptr) {
        connect(m_viewport, &QRhiWidget::frameSubmitted, this, logFirstFrame, Qt::SingleShotConnection);
    } else {
        connect(m_view, &viewer::OcctViewWidget::rendered, this, logFirstFrame, Qt::SingleShotConnection);
    }
}

void MainWindow::showSurfaceParts(int count, bool anySolid)
{
    hideSurfaceParts();
    if (count == 0) {
        return;
    }
    const QString surfaces = count == 1 ? tr("1 part is made of surfaces and can't be cut")
                                        : tr("%1 parts are made of surfaces and can't be cut").arg(count);
    m_surfaceParts->setText(anySolid ? surfaces : tr("No solid imported. %1").arg(surfaces));
    statusBar()->addPermanentWidget(m_surfaceParts);
    statusBar()->addPermanentWidget(m_surfaceDismiss);
    m_surfaceParts->show();
    m_surfaceDismiss->show();
    updateSoftwareNotice();
}

void MainWindow::hideSurfaceParts()
{
    statusBar()->removeWidget(m_surfaceParts);
    statusBar()->removeWidget(m_surfaceDismiss);
    updateSoftwareNotice();
}

void MainWindow::exportStep()
{
    const std::filesystem::path path = exportPath(QStringLiteral(".step"), tr("STEP (*.step *.stp)"));
    if (path.empty()) {
        return;
    }
    try {
        geometry::writeStep(m_session->model().stepParts(), path, std::string("Kalve 137 ") + KALVE137_VERSION);
        statusBar()->showMessage(tr("Exported %1").arg(toQString(path.filename())), kMessageTimeoutMs);
    } catch (const std::exception& error) {
        reportFailure(this, tr("Export Failed"), error);
    }
}

void MainWindow::exportStl()
{
    const std::filesystem::path path = exportPath(QStringLiteral(".stl"), tr("STL (*.stl)"));
    if (path.empty()) {
        return;
    }
    try {
        const int leftOut = geometry::writeStl(m_session->model().shapes(), path);
        const QString file = toQString(path.filename());
        const QString done =
            leftOut == 0   ? tr("Exported %1").arg(file)
            : leftOut == 1 ? tr("Exported %1 without 1 part made of surfaces").arg(file)
                           : tr("Exported %1 without %2 parts made of surfaces").arg(file, QString::number(leftOut));
        statusBar()->showMessage(done, kMessageTimeoutMs);
    } catch (const std::exception& error) {
        reportFailure(this, tr("Export Failed"), error);
    }
}

} // namespace kalve137::app
