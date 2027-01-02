// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scenario.h"
#include "ui_test.h"

#include "app/agent/lines.h"
#include "app/session/design_session.h"
#include "app/session/preferences.h"
#include "app/shell/main_window.h"

#include <QByteArray>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDialog>
#include <QFile>
#include <QFileInfo>
#include <QLocalSocket>
#include <QString>
#include <QTest>
#include <QWidget>

#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <string>

namespace kalve137::uitest {
namespace {

using app::agent::Json;

constexpr int kAnswerMs = 10000;
constexpr const char* kHello = R"({"id": 1, "method": "hello", "params": {"protocol": 1, "client": "test"}})";
constexpr const char* kGetDesign = R"({"id": 2, "method": "get_design", "params": {}})";

class Client {
public:
    explicit Client(const QString& name) { m_socket.connectToServer(name); }

    bool connected() { return m_socket.waitForConnected(kAnswerMs); }

    void send(const QByteArray& bytes)
    {
        m_socket.write(bytes);
        m_socket.flush();
    }

    Json read()
    {
        if (!QTest::qWaitFor([this] { return m_socket.canReadLine(); }, kAnswerMs)) {
            ADD_FAILURE() << "no answer came";
            return Json::object();
        }
        return Json::parse(m_socket.readLine().toStdString());
    }

    Json ask(const QByteArray& line)
    {
        send(line + '\n');
        return read();
    }

    std::string code(const QByteArray& line)
    {
        const Json answer = ask(line);
        return answer.contains("error") ? answer.at("error").at("code").get<std::string>() : "ok";
    }

    bool isClosed()
    {
        return QTest::qWaitFor([this] { return m_socket.state() == QLocalSocket::UnconnectedState; }, kAnswerMs);
    }

    void leave() { m_socket.abort(); }

private:
    QLocalSocket m_socket;
};

class AgentSocketTest : public UiTest {
protected:
    void SetUp() override
    {
        m_file = QString::fromStdU16String((scratch() / "agent.json").u16string());
        qputenv("KALVE137_AGENT_FILE", m_file.toUtf8());
        UiTest::SetUp();
    }

    void TearDown() override
    {
        UiTest::TearDown();
        EXPECT_FALSE(QFileInfo::exists(m_file)) << "the agent file goes with the window";
        qunsetenv("KALVE137_AGENT_FILE");
    }

    void letAgentsConnect(bool on)
    {
        answerDialog([on](QWidget& dialog) {
            for (QCheckBox* box : dialog.findChildren<QCheckBox*>()) {
                if (box->text().contains("AI agents")) {
                    EXPECT_EQ(box->isChecked(), !on);
                    box->setChecked(on);
                    qobject_cast<QDialog*>(&dialog)->accept();
                    return;
                }
            }
            ADD_FAILURE() << "Preferences has no switch for agents";
            qobject_cast<QDialog*>(&dialog)->reject();
        });
        ui->trigger("Preferences...");
    }

    QString socketName() const
    {
        QFile file(m_file);
        EXPECT_TRUE(file.open(QIODevice::ReadOnly));
        const Json content = Json::parse(file.readAll().toStdString());
        EXPECT_EQ(content.at("protocol"), 1);
        EXPECT_EQ(content.at("pid"), QCoreApplication::applicationPid());
        EXPECT_EQ(content.at("version"), KALVE137_VERSION);
        return QString::fromStdString(content.at("socket").get<std::string>());
    }

    std::unique_ptr<Client> connected()
    {
        auto client = std::make_unique<Client>(socketName());
        EXPECT_TRUE(client->connected());
        return client;
    }

    std::unique_ptr<Client> greeted()
    {
        auto client = connected();
        EXPECT_EQ(client->code(kHello), "ok");
        return client;
    }

    QString m_file;
};

TEST_F(AgentSocketTest, NobodyCanConnectUntilTheUserSaysSo)
{
    EXPECT_FALSE(app::Preferences().agentsConnect);
    EXPECT_FALSE(QFileInfo::exists(m_file));

    letAgentsConnect(true);
    EXPECT_TRUE(app::Preferences::load().agentsConnect);
    ASSERT_TRUE(QFileInfo::exists(m_file));
    const QString first = socketName();
    const auto client = greeted();

    letAgentsConnect(false);
    EXPECT_FALSE(QFileInfo::exists(m_file));
    EXPECT_TRUE(client->isClosed());
    EXPECT_FALSE(Client(first).connected());

    letAgentsConnect(true);
    EXPECT_NE(socketName(), first) << "every start takes a new name";
    greeted();
}

TEST_F(AgentSocketTest, HelloComesFirstAndMistakesLeaveTheConnectionOpen)
{
    letAgentsConnect(true);
    const auto client = connected();
    EXPECT_EQ(client->code(kGetDesign), "hello_first");
    EXPECT_EQ(client->code("{broken"), "bad_json");
    EXPECT_EQ(client->code(kHello), "ok");
    EXPECT_EQ(client->code(R"({"id": 3, "method": "paint", "params": {}})"), "unknown_method");
    EXPECT_EQ(client->code(R"({"id": 4, "method": "get_design", "params": {"all": 1}})"), "bad_params");

    client->send(QByteArray(R"({"id": 5, "method": "get_design", )"));
    QTest::qWait(50);
    client->send("\"params\": {}}\n" + QByteArray(kGetDesign) + "\n");
    EXPECT_EQ(client->read().at("id"), 5) << "a request may come in pieces";
    EXPECT_EQ(client->read().at("id"), 2) << "and two at once";
}

TEST_F(AgentSocketTest, LineWithoutEndIsTurnedAway)
{
    letAgentsConnect(true);
    const auto fits = greeted();
    QByteArray longest = QByteArray(kGetDesign).leftJustified(static_cast<qsizetype>(app::agent::kMaxRequest), ' ');
    EXPECT_EQ(fits->code(longest), "ok");

    const auto client = greeted();
    client->send(QByteArray(static_cast<qsizetype>(app::agent::kMaxRequest) + 1, ' '));
    EXPECT_EQ(client->read().at("error").at("code"), "too_long");
    EXPECT_TRUE(client->isClosed());
    EXPECT_EQ(fits->code(kGetDesign), "ok");
}

TEST_F(AgentSocketTest, FifthProgramWaitsForAFreePlace)
{
    letAgentsConnect(true);
    std::array<std::unique_ptr<Client>, 4> four;
    for (std::unique_ptr<Client>& client : four) {
        client = greeted();
    }
    const auto fifth = connected();
    EXPECT_EQ(fifth->read().at("error").at("code"), "too_many_clients");
    EXPECT_TRUE(fifth->isClosed());
    EXPECT_EQ(four.back()->code(kGetDesign), "ok");

    four.front()->send(QByteArray(R"({"id": 9, "method": "get_design")"));
    four.front()->leave();
    QTest::qWait(100);
    EXPECT_EQ(greeted()->code(kGetDesign), "ok");
}

TEST_F(AgentSocketTest, ReadsGoOnWhileTheUserWorksAndWritingSaysWhyNot)
{
    letAgentsConnect(true);
    const auto client = greeted();
    const auto reason = [&] {
        const Json design = client->ask(kGetDesign).value("result", Json::object());
        EXPECT_EQ(design.value("writable", false), !design.contains("busy_reason"));
        return design.value("busy_reason", std::string());
    };
    EXPECT_EQ(reason(), "");
    const Json before = client->ask(kGetDesign).at("result").at("revision");
    block(*ui);
    EXPECT_GT(client->ask(kGetDesign).at("result").at("revision"), before);
    EXPECT_EQ(reason(), "");

    ui->trigger("Extrude");
    EXPECT_EQ(reason(), "The user is in a tool");
    ui->key(Qt::Key_Escape);
    EXPECT_EQ(reason(), "");

    ui->trigger("Create Sketch");
    EXPECT_EQ(reason(), "The user is picking a plane for a new sketch");
    ui->click(ui->originPlane(core::OriginPlane::XY));
    EXPECT_EQ(reason(), "The user is in a sketch");
    ui->trigger("Finish Sketch");
    EXPECT_EQ(reason(), "");

    QWidget popup(&ui->window(), Qt::Popup);
    popup.setGeometry(-20000, -20000, 1, 1);
    popup.ensurePolished();
    popup.setAttribute(Qt::WA_DontShowOnScreen, false);
    popup.show();
    EXPECT_EQ(reason(), "The user has a menu open");
    popup.close();

    std::string inDialog;
    answerDialog([&](QWidget& dialog) {
        inDialog = reason();
        qobject_cast<QDialog*>(&dialog)->reject();
    });
    ui->trigger("Preferences...");
    EXPECT_EQ(inDialog, "The user has a dialog open");
}

} // namespace
} // namespace kalve137::uitest
