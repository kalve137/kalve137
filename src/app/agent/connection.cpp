// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/connection.h"

#include <QLocalSocket>
#include <QTimer>

namespace kalve137::app::agent {

namespace {

constexpr int kHelloMs = 10000;
constexpr int kGoodbyeMs = 1000;
constexpr qsizetype kMostReceived = static_cast<qsizetype>(kMaxRequest) + 1;

} // namespace

Connection::Connection(QLocalSocket* socket, const OpenDesign& design, QObject* parent)
    : QObject(parent), m_socket(socket), m_design(&design), m_talk(design)
{
    m_lastWord.start();
    m_socket->setParent(this);
    m_socket->setReadBufferSize(kMostReceived);
    connect(m_socket, &QLocalSocket::readyRead, this, &Connection::read);
    connect(m_socket, &QLocalSocket::bytesWritten, this, [this] {
        m_lastWord.restart();
        queueNext();
    });
    connect(m_socket, &QLocalSocket::disconnected, this, &Connection::left);
    QTimer::singleShot(kHelloMs, this, [this] {
        if (!m_talk.greeted()) {
            turnAway({"hello_first", "No hello came within 10 seconds"});
        }
    });
    QMetaObject::invokeMethod(this, &Connection::read, Qt::QueuedConnection);
}

void Connection::turnAway(const Refusal& refusal)
{
    if (m_leaving) {
        return;
    }
    m_leaving = true;
    m_received.clear();
    m_socket->write(QByteArray::fromStdString(errorLine(std::nullopt, refusal, m_design->revision)));
    m_socket->flush();
    QTimer::singleShot(kGoodbyeMs, m_socket, &QLocalSocket::abort);
}

void Connection::read()
{
    if (m_leaving) {
        m_socket->readAll();
        return;
    }
    m_lastWord.restart();
    m_received += m_socket->read(kMostReceived - m_received.size());
    queueNext();
}

void Connection::queueNext()
{
    if (m_queued || m_leaving || m_socket->bytesToWrite() > 0) {
        return;
    }
    const qsizetype end = m_received.indexOf('\n', m_searched);
    if (end < 0) {
        m_searched = m_received.size();
        if (m_received.size() == kMostReceived) {
            turnAway({"too_long", "A request line holds 1 MiB at most"});
        }
        return;
    }
    m_searched = end;
    m_queued = true;
    emit requested();
}

void Connection::answerNext()
{
    m_queued = false;
    if (m_leaving || m_socket->state() != QLocalSocket::ConnectedState) {
        return;
    }
    const QByteArray line = m_received.first(m_searched);
    m_received.remove(0, m_searched + 1);
    m_searched = 0;
    m_socket->write(
        QByteArray::fromStdString(m_talk.answer({line.constData(), static_cast<std::size_t>(line.size())})));
    m_socket->flush();
    read();
}

} // namespace kalve137::app::agent
