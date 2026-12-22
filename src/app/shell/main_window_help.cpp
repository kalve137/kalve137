// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/shell/main_window.h"

#include "app/diagnostics/finding.h"
#include "app/diagnostics/finding_capture.h"
#include "app/diagnostics/report_dialog.h"
#include "app/feature/feature_panel.h"
#include "app/feature/measure_panel.h"
#include "app/session/design_session.h"
#include "app/session/paths.h"
#include "app/shell/shortcuts_dialog.h"
#include "app/theme/theme.h"

#include "log/log.h"
#include "platform/platform.h"
#include "render/rhi/viewport.h"
#include "viewer/occt_view_widget.h"

#include <QAction>
#include <QDesktopServices>
#include <QKeySequence>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QUrl>

#include <stdexcept>

namespace kalve137::app {

namespace {

void openFolder(const std::filesystem::path& folder)
{
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(folder)));
}

#ifndef NDEBUG
void addDiagnosticsMenu(QMenu* help, QWidget* parent)
{
    QMenu* menu = help->addMenu(QObject::tr("&Diagnostics"));
    for (log::Channel channel : log::kChannels) {
        const QString name =
            QString::fromUtf8(log::toString(channel).data(), static_cast<qsizetype>(log::toString(channel).size()));
        QAction* action = menu->addAction(QObject::tr("Trace %1").arg(name));
        action->setCheckable(true);
        action->setChecked(log::level(channel) == log::Level::trace);
        QObject::connect(menu, &QMenu::aboutToShow, action,
                         [action, channel] { action->setChecked(log::level(channel) == log::Level::trace); });
        QObject::connect(action, &QAction::toggled, action,
                         [channel](bool on) { log::setLevel(channel, on ? log::Level::trace : log::Level::debug); });
    }
    menu->addSeparator();
    menu->addAction(QObject::tr("Open Live Log"), parent, [] {
        log::flush();
        QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(log::currentFile())));
    });
    menu->addAction(QObject::tr("Throw an Exception"), parent,
                    [] { throw std::runtime_error("Test exception from Help > Diagnostics"); });
    menu->addAction(QObject::tr("Crash Now"), parent, [parent] {
        if (QMessageBox::question(parent, QObject::tr("Crash Now"),
                                  QObject::tr("Kalve 137 will crash and write a dump. Unsaved changes are lost "
                                              "except for autosave. Continue?")) == QMessageBox::Yes) {
            K137_WARN(App, "Crashing on request from Help > Diagnostics");
            platform::crashForTesting();
        }
    });
}
#endif

} // namespace

void MainWindow::createHelpMenu()
{
    QMenu* help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&Keyboard Shortcuts"), QKeySequence(Qt::CTRL | Qt::Key_Slash), this,
                    [this] { showShortcuts(this); });
    help->addAction(tr("Open &Sample"), this, &MainWindow::openSample);
    help->addSeparator();
    help->addAction(tr("&Report a Problem..."), this, [this] { showProblemReport(); });
    help->addAction(tr("Open &Log Folder"), this, [] { openFolder(diagnostics::logFolder()); });
#ifndef NDEBUG
    addDiagnosticsMenu(help, this);
#endif
    help->addSeparator();
    help->addAction(tr("&About Kalve 137"), this, &MainWindow::showAbout);
}

void MainWindow::offerCrashReport()
{
    std::optional<diagnostics::Crash> crash = diagnostics::takePendingCrash();
    if (!crash) {
        return;
    }
    QMessageBox box(this);
    box.setWindowTitle(tr("Kalve 137 Crashed"));
    box.setIcon(QMessageBox::Warning);
    box.setText(tr("Kalve 137 closed unexpectedly at %1.").arg(QLocale().toString(crash->time, QLocale::ShortFormat)));
    box.setInformativeText(tr("A crash report was saved. Sending it in an issue helps fix the cause."));
    QPushButton* report = box.addButton(tr("Report..."), QMessageBox::AcceptRole);
    box.addButton(tr("Not Now"), QMessageBox::RejectRole);
    box.setDefaultButton(report);
    box.exec();
    if (box.clickedButton() == report) {
        showProblemReport(std::move(crash));
    }
}

void MainWindow::showProblemReport(std::optional<diagnostics::Crash> crash)
{
    app::showProblemReport(this, std::move(crash), m_session->path());
}

void MainWindow::createFindingCapture(ViewKind view)
{
    m_findingCapture = new FindingCapture(*this, *m_autosave, [this, view] { return findingState(view); }, this);
    connect(m_findingCapture, &FindingCapture::saved, this, [this](const QString& folder) {
        statusBar()->showMessage(tr("Finding saved to %1").arg(folder), kMessageTimeoutMs);
    });
    connect(m_findingCapture, &FindingCapture::failed, this, [this](const QString& message) {
        QMessageBox::warning(this, tr("Capture Finding"), tr("The finding was not saved completely:\n%1").arg(message));
    });
}

FindingState MainWindow::findingState(ViewKind view) const
{
    FindingState state;
    state.view = view == ViewKind::New ? QStringLiteral("new") : QStringLiteral("old");
    state.command = activeCommand();
    state.selection = m_selectionStatus->text();
    state.theme = theme::isDark() ? QStringLiteral("dark") : QStringLiteral("light");
    state.camera = m_viewport != nullptr ? m_viewport->camera() : m_view->currentCamera();
    return state;
}

QString MainWindow::activeCommand() const
{
    if (m_featurePanel->isActive()) {
        return m_featurePanel->title();
    }
    if (m_measurePanel->isActive()) {
        return commandName(m_measure->text());
    }
    if (m_sketchEditor->isActive()) {
        const auto tool = m_toolActions.find(m_sketchEditor->tool());
        return tool != m_toolActions.end() ? tr("Sketch, %1").arg(commandName(tool->second->text())) : tr("Sketch");
    }
    if (m_pickingPlane) {
        return commandName(m_createSketch->text());
    }
    return {};
}

} // namespace kalve137::app
