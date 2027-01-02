// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/agent/talk.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>

class QLocalSocket;

namespace kalve137::app::agent {

class Connection : public QObject {
    Q_OBJECT

public:
    Connection(QLocalSocket* socket, const OpenDesign& design, QObject* parent);

    void turnAway(const Refusal& refusal);
    void answerNext();
    bool isGreeted() const { return m_talk.greeted(); }
    bool isAtWork() const { return m_queued; }
    qint64 quietMs() const { return m_lastWord.elapsed(); }

signals:
    void requested();
    void left();

private:
    void read();
    void queueNext();

    QLocalSocket* m_socket;
    const OpenDesign* m_design;
    Talk m_talk;
    QByteArray m_received;
    qsizetype m_searched = 0;
    QElapsedTimer m_lastWord;
    bool m_queued = false;
    bool m_leaving = false;
};

} // namespace kalve137::app::agent
