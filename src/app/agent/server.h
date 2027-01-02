// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/agent/methods.h"

#include <QDeadlineTimer>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <deque>
#include <functional>
#include <vector>

class QLocalServer;

namespace kalve137::app::agent {

class Connection;

class Server : public QObject {
    Q_OBJECT

public:
    Server(const DesignSession& session, std::function<QString()> busyReason, std::function<HeldPicks()> selected,
           QObject* parent = nullptr);
    ~Server() override;

    void setListening(bool on);
    bool isListening() const { return m_server != nullptr; }

    static QString agentFile();

signals:
    void failed();
    void reading(bool active);

private:
    void moveOn();
    void start();
    void stop();
    void accept();
    void makeRoom();
    void queue(Connection& connection);
    void takeTurn();
    void answerWaiting();
    void answer(Connection& connection);
    void setReading(bool active);
    QString writeAgentFile() const;
    void removeAgentFile() const;

    OpenDesign m_design;
    QString m_name;
    QLocalServer* m_server = nullptr;
    std::vector<Connection*> m_clients;
    std::deque<QPointer<Connection>> m_waiting;
    QTimer m_turn;
    QDeadlineTimer m_pauseEnd;
    QTimer m_quiet;
    bool m_reading = false;
};

} // namespace kalve137::app::agent
