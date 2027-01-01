// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/shell/main_window.h"

#include "app/feature/feature_panel.h"
#include "app/session/design_session.h"
#include "app/session/paths.h"
#include "app/session/step_import.h"
#include "app/shell/file_prompts.h"
#include "app/shell/modal_scrim.h"
#include "app/theme/theme.h"
#include "app/view/camera_commands.h"

#include "geometry/exchange.h"
#include "log/log.h"
#include "render/rhi/viewport.h"
#include "viewer/occt_view_widget.h"

#include <QCloseEvent>
#include <QDialog>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScopedValueRollback>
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
#include <optional>
#include <utility>

namespace kalve137::app {

namespace {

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

} // namespace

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
    } else if (!m_session->homePath().empty()) {
        folder = toQString(m_session->homePath().parent_path());
    }
    return askSavePath(this, tr("Export"), folder + "/" + m_session->displayName() + extension, filter,
                       [&extension](std::filesystem::path file) {
                           if (file.extension().empty()) {
                               file += extension.toStdString();
                           }
                           return file;
                       });
}

bool MainWindow::mayDropTool(const QString& question, const QString& action)
{
    const QString openTool = m_featurePanel->unsavedTool();
    if (openTool.isEmpty()) {
        return true;
    }
    QMessageBox box(QMessageBox::Question, tr("Kalve 137"), question.arg(openTool), QMessageBox::Cancel, this);
    const QPushButton* drop = box.addButton(action, QMessageBox::AcceptRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    return box.clickedButton() == drop;
}

void MainWindow::importStep()
{
    if (!mayDropTool(tr("The open %1 is not finished. Importing drops it."), tr("Import"))) {
        return;
    }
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
