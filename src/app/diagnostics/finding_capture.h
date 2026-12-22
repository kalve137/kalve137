// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/diagnostics/finding.h"

#include <QKeySequence>
#include <QObject>
#include <QString>

#include <functional>
#include <future>
#include <vector>

class QAction;
class QMainWindow;

namespace kalve137::app {

class Autosave;

inline constexpr Qt::Key kCaptureKey = Qt::Key_F8;

class FindingCapture : public QObject {
    Q_OBJECT

public:
    FindingCapture(QMainWindow& window, Autosave& autosave, std::function<FindingState()> state, QObject* parent);
    ~FindingCapture() override;

    QAction* action() const { return m_action; }
    void capture();
    void waitForWrites();

signals:
    void boxShown(qint64 ms);
    void saved(const QString& folder);
    void failed(const QString& message);

private:
    void save(FindingState state, FindingNote note);

    QMainWindow& m_window;
    Autosave& m_autosave;
    std::function<FindingState()> m_state;
    QAction* m_action = nullptr;
    bool m_capturing = false;
    std::vector<std::future<void>> m_writes;
};

} // namespace kalve137::app
