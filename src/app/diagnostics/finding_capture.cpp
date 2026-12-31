// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/diagnostics/finding_capture.h"

#include "app/diagnostics/finding_box.h"
#include "app/session/autosave.h"
#include "app/session/paths.h"

#include "log/log.h"

#include <QAction>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QScopeGuard>
#include <QSettings>

#include <chrono>
#include <exception>
#include <utility>

namespace kalve137::app {

namespace {

const char* const kIncludeDesignKey = "findingIncludesDesign";

QImage viewportPart(const QImage& window, const QMainWindow& mainWindow)
{
    const QWidget* canvas = mainWindow.centralWidget();
    if (canvas == nullptr) {
        return window;
    }
    const qreal ratio = window.devicePixelRatio();
    const QRect logical(canvas->mapTo(&mainWindow, QPoint()), canvas->size());
    const QRect device(QPoint(qRound(logical.x() * ratio), qRound(logical.y() * ratio)),
                       QSize(qRound(logical.width() * ratio), qRound(logical.height() * ratio)));
    return window.copy(device);
}

} // namespace

FindingCapture::FindingCapture(QMainWindow& window, Autosave& autosave, std::function<FindingState()> state,
                               QObject* parent)
    : QObject(parent), m_window(window), m_autosave(autosave), m_state(std::move(state))
{
    m_action = new QAction(tr("Capture Finding"), &window);
    m_action->setShortcut(QKeySequence(kCaptureKey));
    m_action->setShortcutContext(Qt::ApplicationShortcut);
    window.addAction(m_action);
    connect(m_action, &QAction::triggered, this, &FindingCapture::capture);
    K137_INFO(App, "Finding capture is on, press {} to capture", QKeySequence(kCaptureKey).toString().toStdString());
}

FindingCapture::~FindingCapture()
{
    waitForWrites();
}

void FindingCapture::waitForWrites()
{
    for (std::future<void>& write : m_writes) {
        write.wait();
    }
    m_writes.clear();
}

void FindingCapture::capture()
{
    if (m_capturing) {
        return;
    }
    m_capturing = true;
    const auto release = qScopeGuard([this] { m_capturing = false; });
    QElapsedTimer timer;
    timer.start();
    FindingState state = m_state();
    state.time = QDateTime::currentDateTime();
    state.log = log::recentLines();
    state.window = m_window.grab().toImage();
    state.viewport = viewportPart(state.window, m_window);

    FindingBox box(QSettings().value(kIncludeDesignKey, false).toBool(), &m_window);
    connect(&box, &FindingBox::firstPainted, this, [this, &timer] {
        const qint64 ms = timer.elapsed();
        K137_INFO(App, "Finding box shown {} ms after the key", ms);
        emit boxShown(ms);
    });
    if (box.exec() != QDialog::Accepted) {
        return;
    }
    FindingNote note = box.note();
    QSettings().setValue(kIncludeDesignKey, note.includeDesign);
    save(std::move(state), std::move(note));
}

void FindingCapture::save(FindingState state, FindingNote note)
{
    std::filesystem::path folder;
    try {
        folder = newFindingFolder(state.time);
    } catch (const std::exception& error) {
        K137_ERROR(App, "Finding not saved: {}", error.what());
        emit failed(QString::fromUtf8(error.what()));
        return;
    }
    std::shared_future<void> design;
    if (note.includeDesign) {
        design = m_autosave.writeCopy(folder / kFindingDesignFile);
    }
    std::erase_if(m_writes, [](const std::future<void>& write) {
        return write.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    });
    m_writes.push_back(std::async(std::launch::async, [this, folder, state = std::move(state), note = std::move(note),
                                                       design = std::move(design)] {
        try {
            writeFinding(folder, state, note, design);
            K137_INFO(App, "Finding saved to {}", log::utf8(folder));
            QMetaObject::invokeMethod(this, [this, folder] { emit saved(toQString(folder)); }, Qt::QueuedConnection);
        } catch (const std::exception& error) {
            K137_ERROR(App, "Finding at {} is incomplete: {}", log::utf8(folder), error.what());
            const QString message = QString::fromUtf8(error.what());
            QMetaObject::invokeMethod(this, [this, message] { emit failed(message); }, Qt::QueuedConnection);
        }
    }));
}

} // namespace kalve137::app
