// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/agent/talk.h"

#include <QByteArray>
#include <QObject>

class QLocalSocket;

namespace kalve137::app::agent {

class Connection : public QObject {
    Q_OBJECT

public:
    Connection(QLocalSocket* socket, const OpenDesign& design, QObject* parent);

    void turnAway(const Refusal& refusal);

signals:
    void left();

private:
    void read();
    void queueNext();
    void answerNext();

    QLocalSocket* m_socket;
    Talk m_talk;
    QByteArray m_received;
    qsizetype m_searched = 0;
    bool m_queued = false;
    bool m_leaving = false;
};

} // namespace kalve137::app::agent
