// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/server.h"

#include "app/agent/connection.h"
#include "app/session/design_session.h"
#include "log/log.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QStandardPaths>

#include <utility>

namespace kalve137::app::agent {

namespace {

constexpr int kMostClients = 4;
constexpr quint32 kFirstRevisions = 1U << 30U;
constexpr const char* kAgentFileVariable = "KALVE137_AGENT_FILE";

} // namespace

Server::Server(const DesignSession& session, std::function<QString()> busyReason,
               std::function<std::vector<Pick>()> selected, QObject* parent)
    : QObject(parent), m_design{&session, std::move(busyReason), std::move(selected),
                                QRandomGenerator::global()->bounded(kFirstRevisions)}
{
    connect(&session, &DesignSession::changed, this, [this] { ++m_design.revision; });
}

Server::~Server()
{
    stop();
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
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("agent.json");
}

void Server::start()
{
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server, &QLocalServer::newConnection, this, &Server::accept);
    const QString name =
        QStringLiteral("kalve137-agent-%1").arg(QRandomGenerator::system()->generate64(), 16, 16, QLatin1Char('0'));
    if (!m_server->listen(name) || !writeAgentFile()) {
        K137_ERROR(App, "Agents can't connect: {}", m_server->errorString().toStdString());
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
    m_clients = 0;
}

void Server::accept()
{
    while (QLocalSocket* socket = m_server->nextPendingConnection()) {
        auto* connection = new Connection(socket, m_design, m_server);
        connect(connection, &Connection::left, connection, &QObject::deleteLater);
        if (m_clients == kMostClients) {
            connection->turnAway({"too_many_clients", "Four programs are connected already"});
            continue;
        }
        ++m_clients;
        connect(connection, &Connection::left, this, [this] { --m_clients; });
    }
}

bool Server::writeAgentFile() const
{
    const QString path = agentFile();
    QDir().mkpath(QFileInfo(path).absolutePath());
    const Json content{{"protocol", kProtocol},
                       {"socket", m_server->fullServerName().toStdString()},
                       {"pid", QCoreApplication::applicationPid()},
                       {"version", KALVE137_VERSION}};
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(QByteArray::fromStdString(content.dump())) > 0 &&
           file.commit();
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
