// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/server.h"

#include "app/agent/connection.h"
#include "app/session/design_session.h"
#include "log/log.h"
#include "platform/platform.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <chrono>
#include <utility>

namespace kalve137::app::agent {

namespace {

constexpr std::size_t kMostClients = 4;
constexpr int kReadingShownMs = 1500;
constexpr quint32 kFirstRevisions = 1U << 30U;
constexpr const char* kAgentFileVariable = "KALVE137_AGENT_FILE";

QDir agentFolder()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/agents");
}

void removeFilesOfCrashes()
{
    const QDir folder = agentFolder();
    for (const QFileInfo& file : folder.entryInfoList({"*.json"}, QDir::Files)) {
        bool isNumber = false;
        const qint64 process = file.completeBaseName().toLongLong(&isNumber);
        if (isNumber && process > 0 && !platform::isRunning(process)) {
            QFile::remove(file.filePath());
        }
    }
}

} // namespace

Server::Server(const DesignSession& session, std::function<QString()> busyReason, std::function<HeldPicks()> selected,
               QObject* parent)
    : QObject(parent), m_design{&session, std::move(busyReason), std::move(selected),
                                QRandomGenerator::global()->bounded(kFirstRevisions)},
      m_name(session.displayName())
{
    connect(&session, &DesignSession::changed, this, &Server::moveOn);
    connect(&session, &DesignSession::fileStateChanged, this, [this] {
        if (m_design.session->displayName() != m_name) {
            moveOn();
        }
    });
    if (qEnvironmentVariableIsEmpty(kAgentFileVariable)) {
        removeFilesOfCrashes();
    }
    m_turn.setSingleShot(true);
    m_turn.setTimerType(Qt::PreciseTimer);
    connect(&m_turn, &QTimer::timeout, this, &Server::answerWaiting);
    m_quiet.setSingleShot(true);
    m_quiet.setInterval(kReadingShownMs);
    connect(&m_quiet, &QTimer::timeout, this, [this] {
        if (m_waiting.empty()) {
            setReading(false);
        } else {
            m_quiet.start();
        }
    });
}

Server::~Server()
{
    stop();
}

void Server::moveOn()
{
    ++m_design.revision;
    m_name = m_design.session->displayName();
    m_design.memo->keepOnly(m_design.session->model());
}

void Server::setListening(bool on)
{
    if (on == isListening()) {
        return;
    }
    if (on) {
        start();
    } else {
        stop();
    }
}

QString Server::agentFile()
{
    if (const QString file = qEnvironmentVariable(kAgentFileVariable); !file.isEmpty()) {
        return file;
    }
    return agentFolder().filePath(QString::number(QCoreApplication::applicationPid()) + ".json");
}

void Server::start()
{
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server, &QLocalServer::newConnection, this, &Server::accept);
    const QString name =
        QStringLiteral("kalve137-agent-%1").arg(QRandomGenerator::system()->generate64(), 16, 16, QLatin1Char('0'));
    const QString problem = m_server->listen(name) ? writeAgentFile() : m_server->errorString();
    if (!problem.isEmpty()) {
        K137_ERROR(App, "Agents can't connect: {}", problem.toStdString());
        stop();
        emit failed();
        return;
    }
    K137_INFO(App, "Agents can connect");
}

void Server::stop()
{
    if (m_server == nullptr) {
        return;
    }
    removeAgentFile();
    delete std::exchange(m_server, nullptr);
    m_clients.clear();
    m_waiting.clear();
    m_turn.stop();
    m_quiet.stop();
    setReading(false);
    *m_design.memo = {};
}

void Server::accept()
{
    while (QLocalSocket* socket = m_server->nextPendingConnection()) {
        auto* connection = new Connection(socket, m_design, m_server);
        connect(connection, &Connection::left, connection, &QObject::deleteLater);
        connect(connection, &Connection::requested, this, [this, connection] { queue(*connection); });
        connect(connection, &Connection::left, this, [this, connection] { std::erase(m_clients, connection); });
        if (m_clients.size() == kMostClients) {
            makeRoom();
        }
        if (m_clients.size() == kMostClients) {
            connection->turnAway(
                {"too_many_clients", "Four programs are at work already", "Try again when one of them is done"});
        } else {
            m_clients.push_back(connection);
        }
    }
}

void Server::makeRoom()
{
    const auto quietest = std::ranges::max_element(
        m_clients, {}, [](const Connection* client) { return client->isAtWork() ? -1 : client->quietMs(); });
    if (!(*quietest)->isAtWork()) {
        (*quietest)->turnAway(
            {"closed", "Kalve closed this connection to make room for another program", "Connect again"});
        m_clients.erase(quietest);
    }
}

void Server::queue(Connection& connection)
{
    if (!connection.isGreeted()) {
        QMetaObject::invokeMethod(&connection, [this, &connection] { answer(connection); }, Qt::QueuedConnection);
        return;
    }
    m_waiting.emplace_back(&connection);
    setReading(true);
    takeTurn();
}

void Server::takeTurn()
{
    if (!m_waiting.empty()) {
        m_turn.start(std::chrono::ceil<std::chrono::milliseconds>(m_pauseEnd.remainingTimeAsDuration()));
    }
}

void Server::answerWaiting()
{
    while (!m_waiting.empty()) {
        const QPointer<Connection> next = m_waiting.front();
        m_waiting.pop_front();
        if (next) {
            answer(*next);
            return;
        }
    }
}

void Server::answer(Connection& connection)
{
    QElapsedTimer worked;
    worked.start();
    connection.answerNext();
    m_pauseEnd = std::max(m_pauseEnd, QDeadlineTimer(worked.durationElapsed(), Qt::PreciseTimer));
    m_quiet.start();
    takeTurn();
}

void Server::setReading(bool active)
{
    if (std::exchange(m_reading, active) != active) {
        emit reading(active);
    }
}

QString Server::writeAgentFile() const
{
    const QString path = agentFile();
    QDir().mkpath(QFileInfo(path).absolutePath());
    const Json content{{"protocol", kProtocol},
                       {"socket", m_server->fullServerName().toStdString()},
                       {"pid", QCoreApplication::applicationPid()},
                       {"version", KALVE137_VERSION}};
    QSaveFile file(path);
    const bool written =
        file.open(QIODevice::WriteOnly) && file.write(QByteArray::fromStdString(content.dump())) > 0 && file.commit();
    return written ? QString() : QStringLiteral("the agent file can't be written, ") + file.errorString();
}

void Server::removeAgentFile() const
{
    QFile file(agentFile());
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const Json content = Json::parse(file.readAll().toStdString(), nullptr, false);
    file.close();
    if (content.is_object() && content.contains("socket") &&
        content.at("socket") == m_server->fullServerName().toStdString()) {
        file.remove();
    }
}

} // namespace kalve137::app::agent
