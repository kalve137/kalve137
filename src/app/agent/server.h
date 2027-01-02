// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/agent/methods.h"

#include <QObject>
#include <QString>

#include <functional>
#include <vector>

class QLocalServer;

namespace kalve137::app::agent {

class Server : public QObject {
    Q_OBJECT

public:
    Server(const DesignSession& session, std::function<QString()> busyReason,
           std::function<std::vector<Pick>()> selected, QObject* parent = nullptr);
    ~Server() override;

    void setListening(bool on);
    bool isListening() const { return m_server != nullptr; }

    static QString agentFile();

signals:
    void failed();

private:
    void start();
    void stop();
    void accept();
    bool writeAgentFile() const;
    void removeAgentFile() const;

    OpenDesign m_design;
    QLocalServer* m_server = nullptr;
    int m_clients = 0;
};

} // namespace kalve137::app::agent
