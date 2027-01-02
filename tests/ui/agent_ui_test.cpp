// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scenario.h"
#include "ui_test.h"

#include "app/agent/lines.h"
#include "app/agent/server.h"
#include "app/feature/feature_panel.h"
#include "app/session/design_session.h"
#include "app/session/preferences.h"
#include "app/shell/main_window.h"
#include "log/log.h"
#include "platform/platform.h"

#include <QByteArray>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLocalSocket>
#include <QObject>
#include <QStandardPaths>
#include <QStatusBar>
#include <QString>
#include <QTest>
#include <QTimer>
#include <QWidget>
#include <QWindow>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace kalve137::uitest {
namespace {

using app::agent::Json;

constexpr int kAnswerMs = 10000;
constexpr const char* kHello = R"({"id": 1, "method": "hello", "params": {"protocol": 1, "client": "test"}})";
constexpr const char* kGetSelection = R"({"id": 3, "method": "get_selection", "params": {}})";
constexpr const char* kGetDesign = R"({"id": 2, "method": "get_design", "params": {}})";

class Client {
public:
    explicit Client(const QString& name, qint64 mostHeld = 0)
    {
        m_socket.setReadBufferSize(mostHeld);
        m_socket.connectToServer(name);
    }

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

class PaintCount : public QObject {
public:
    explicit PaintCount(QWidget* watched) : QObject(watched) { watched->installEventFilter(this); }

    int count = 0;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        count += event->type() == QEvent::Paint ? 1 : 0;
        return QObject::eventFilter(watched, event);
    }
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

TEST_F(AgentSocketTest, FifthProgramTakesThePlaceOfTheQuietest)
{
    letAgentsConnect(true);
    std::array<std::unique_ptr<Client>, 4> four;
    for (std::unique_ptr<Client>& client : four) {
        client = greeted();
        QTest::qWait(20);
    }
    EXPECT_EQ(four.front()->code(kGetDesign), "ok") << "the first one spoke again, so the second is quietest";
    const auto fifth = greeted();
    const Json last = four.at(1)->read();
    EXPECT_TRUE(last.at("id").is_null());
    EXPECT_EQ(last.at("error").at("code"), "closed");
    EXPECT_FALSE(last.at("error").value("hint", "").empty());
    EXPECT_TRUE(four.at(1)->isClosed());
    for (Client* client : {four.front().get(), four.at(2).get(), four.back().get(), fifth.get()}) {
        EXPECT_EQ(client->code(kGetDesign), "ok");
    }

    four.front()->send(QByteArray(R"({"id": 9, "method": "get_design")"));
    four.front()->leave();
    QTest::qWait(100);
    EXPECT_EQ(greeted()->code(kGetDesign), "ok");
    EXPECT_EQ(four.at(2)->code(kGetDesign), "ok") << "a free place costs nobody theirs";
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
    EXPECT_EQ(reason(), "The user is in a tool, reads give the design without it");
    ui->key(Qt::Key_Escape);
    EXPECT_EQ(reason(), "");

    ui->trigger("Create Sketch");
    EXPECT_EQ(reason(), "The user is picking a plane for a new sketch");
    ui->click(ui->originPlane(core::OriginPlane::XY));
    EXPECT_EQ(reason(), "The user is in a sketch, reads give what is drawn so far");
    ui->trigger("Finish Sketch");
    EXPECT_EQ(reason(), "");

    ui->trigger("Measure");
    EXPECT_EQ(reason(), "The user is measuring");
    ui->key(Qt::Key_Escape);
    EXPECT_EQ(reason(), "");

    QWindow* window = ui->window().windowHandle();
    ASSERT_NE(window, nullptr);
    QTest::mousePress(window, Qt::LeftButton, {}, {1, 1});
    EXPECT_EQ(reason(), "The user is holding a mouse button");
    QTest::mouseRelease(window, Qt::LeftButton, {}, {1, 1});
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
    EXPECT_EQ(inDialog, "The user has a dialog open, reads give the design without what it changes");
}

TEST_F(AgentSocketTest, PicksOfAnOpenToolAreGiven)
{
    letAgentsConnect(true);
    block(*ui);
    const auto client = greeted();
    const auto selection = [&] { return client->ask(kGetSelection).value("result", Json::object()); };
    const auto refs = [&] {
        std::vector<std::string> listed;
        for (const Json& pick : selection().value("selected", Json::array())) {
            listed.push_back(pick.at("ref").is_null() ? "" : pick.at("ref").get<std::string>());
        }
        return listed;
    };
    const auto note = [&] { return selection().value("note", ""); };
    const gp_Pnt top(kBlockWidth / 4, 0, kBlockHeight);
    EXPECT_EQ(note(), "");

    ui->trigger("Shell");
    EXPECT_EQ(refs(), std::vector<std::string>());
    ui->click(top);
    EXPECT_EQ(note(), "These are the picks of Shell, which the user has open");
    const std::vector<std::string> shelled = refs();
    ASSERT_EQ(shelled.size(), 1U);
    EXPECT_TRUE(shelled.front().starts_with("face:"));
    ui->key(Qt::Key_Escape);
    EXPECT_EQ(note(), "");

    ui->trigger("Measure");
    ui->click(top);
    EXPECT_EQ(refs(), shelled);
    EXPECT_EQ(note(), "These are the picks of Measure, which the user has open");
    ui->key(Qt::Key_Escape);
    ui->key(Qt::Key_Escape);

    ui->trigger("Move");
    ui->click(top);
    EXPECT_EQ(refs().size(), 1U);
    EXPECT_TRUE(refs().front().starts_with("body:"));
    ui->key(Qt::Key_Escape);

    ui->trigger("Fillet");
    ui->click(gp_Pnt(0, -kBlockDepth / 2, kBlockHeight));
    ui->fill("Radius", "2");
    ui->window().findChild<app::FeaturePanel*>()->edit(ui->document().features().back().id);
    EXPECT_EQ(note(), "These are the picks of Edit Fillet, which the user has open");
    EXPECT_EQ(refs(), std::vector<std::string>{""}) << "that edge is gone from the design";
    ui->key(Qt::Key_Escape);

    ui->window().findChild<app::FeaturePanel*>()->edit(2);
    ASSERT_EQ(refs().size(), 1U);
    EXPECT_EQ(refs().front(), "profile:1:0");
    ui->key(Qt::Key_Escape);
}

TEST_F(AgentSocketTest, RevisionMovesWithEveryChangeAndOnlyThen)
{
    letAgentsConnect(true);
    const auto client = greeted();
    std::uint64_t last = 0;
    const auto moved = [&] {
        const auto now = client->ask(kGetDesign).at("result").at("revision").get<std::uint64_t>();
        const bool up = now > last;
        EXPECT_GE(now, last);
        last = now;
        return up;
    };
    const auto saveAs = [&](const char* name) {
        answerFile(scratch() / name);
        ui->trigger("Save As...");
    };
    EXPECT_TRUE(moved());
    EXPECT_FALSE(moved()) << "asking changes nothing";
    block(*ui);
    EXPECT_TRUE(moved()) << "an edit";
    ui->trigger("Undo");
    EXPECT_TRUE(moved()) << "undo";
    ui->trigger("Redo");
    EXPECT_TRUE(moved()) << "redo";
    ui->session().edit(
        "Suppress", [](core::Document& document) { document.find(document.features().back().id)->suppressed = true; });
    EXPECT_TRUE(moved()) << "suppress";
    ui->session().edit("Marker", [](core::Document& document) { document.setMarker(0); });
    EXPECT_TRUE(moved()) << "the timeline marker";
    ui->session().setOriginVisible(!ui->session().isOriginVisible());
    EXPECT_FALSE(moved()) << "hiding";
    saveAs("one.k137");
    EXPECT_TRUE(moved()) << "a first name";
    ui->session().setOriginVisible(!ui->session().isOriginVisible());
    ui->trigger("Save");
    EXPECT_FALSE(moved()) << "saving under the same name";
    saveAs("two.k137");
    EXPECT_TRUE(moved()) << "another name";
    ui->trigger("New Design");
    EXPECT_TRUE(moved()) << "new";
    ui->window().openDesignAt(scratch() / "one.k137");
    ASSERT_TRUE(ui->window().waitUntilOpened());
    EXPECT_TRUE(moved()) << "open";
}

class OwnServer {
public:
    OwnServer(const app::DesignSession& session, std::chrono::milliseconds work)
        : m_work(work), m_server(
                            session, [] { return QString(); },
                            [this] {
                                const auto begin = Clock::now();
                                std::this_thread::sleep_for(m_work);
                                m_slices.push_back({begin, Clock::now()});
                                return app::HeldPicks();
                            })
    {
        m_server.setListening(true);
    }

    void stop() { m_server.setListening(false); }
    bool isListening() const { return m_server.isListening(); }
    std::size_t answered() const { return m_slices.size(); }

    void expectPauses() const
    {
        for (std::size_t i = 1; i < m_slices.size(); ++i) {
            EXPECT_GE(m_slices[i].begin - m_slices[i - 1].end, m_work) << i;
        }
    }

private:
    using Clock = std::chrono::steady_clock;

    struct Slice {
        Clock::time_point begin;
        Clock::time_point end;
    };

    std::chrono::milliseconds m_work;
    std::vector<Slice> m_slices;
    app::agent::Server m_server;
};

TEST_F(AgentSocketTest, WindowGetsAsMuchTimeAsTheAgents)
{
    const OwnServer server(ui->session(), std::chrono::milliseconds(250));
    const auto first = greeted();
    const auto second = greeted();
    int ticks = 0;
    QTimer window;
    QObject::connect(&window, &QTimer::timeout, [&ticks] { ++ticks; });
    window.start(10);
    for (int i = 0; i < 2; ++i) {
        first->send(kGetSelection + QByteArray("\n"));
        second->send(kGetSelection + QByteArray("\n"));
    }
    EXPECT_EQ(first->read().at("id"), 3);
    QElapsedTimer waited;
    waited.start();
    const auto third = greeted();
    EXPECT_LT(waited.elapsed(), 240) << "hello doesn't wait";
    second->read();
    first->read();
    second->read();
    EXPECT_EQ(server.answered(), 4U);
    server.expectPauses();
    EXPECT_GT(ticks, 25);
}

TEST_F(AgentSocketTest, ClientThatDoesNotReadHoldsNobodyUp)
{
    OwnServer server(ui->session(), std::chrono::milliseconds(0));
    Client deaf(socketName(), 1);
    ASSERT_TRUE(deaf.connected());
    deaf.send(kHello + QByteArray("\n"));
    constexpr int kAsked = 200;
    for (int i = 0; i < kAsked; ++i) {
        deaf.send(kGetSelection + QByteArray("\n"));
    }
    const auto other = greeted();
    EXPECT_EQ(other->code(kGetSelection), "ok");
    QTest::qWait(200);
    const std::size_t answered = server.answered();
    EXPECT_LT(answered, static_cast<std::size_t>(kAsked)) << "answers nobody takes don't pile up";
    EXPECT_EQ(other->code(kGetSelection), "ok");
    server.stop();
    QTest::qWait(50);
}

TEST_F(AgentSocketTest, ClientThatLeavesTakesItsRequestsAlong)
{
    letAgentsConnect(true);
    block(*ui);
    const auto stays = greeted();
    for (int i = 0; i < 3; ++i) {
        const auto leaves = greeted();
        leaves->send((QByteArray(kGetDesign) + "\n").repeated(20));
        QTest::qWait(i * 20);
        leaves->leave();
        EXPECT_EQ(stays->code(kGetDesign), "ok");
    }
}

TEST_F(AgentSocketTest, NothingIsReadOnceTheSettingIsOff)
{
    OwnServer server(ui->session(), std::chrono::milliseconds(300));
    const auto client = greeted();
    client->send((QByteArray(kGetSelection) + "\n").repeated(3));
    client->read();
    ASSERT_EQ(server.answered(), 1U);
    server.stop();
    EXPECT_TRUE(client->isClosed());
    QTest::qWait(500);
    EXPECT_EQ(server.answered(), 1U);
}

TEST_F(AgentSocketTest, MeasuredBodiesAreForgotten)
{
    block(*ui);
    ui->settle();
    OwnServer server(ui->session(), std::chrono::milliseconds(0));
    const auto client = greeted();
    const TopoDS_Shape body = ui->session().model().bodies.front().shape;
    const int unread = body.TShape()->GetRefCount();
    EXPECT_EQ(client->code(kGetDesign), "ok");
    EXPECT_GT(body.TShape()->GetRefCount(), unread);
    server.stop();
    EXPECT_EQ(body.TShape()->GetRefCount(), unread) << "the setting went off";

    OwnServer again(ui->session(), std::chrono::milliseconds(0));
    EXPECT_EQ(greeted()->code(kGetDesign), "ok");
    const int read = body.TShape()->GetRefCount();
    EXPECT_GT(read, unread);
    ui->session().edit("Clear", [](core::Document& document) { document = {}; });
    ui->settle();
    const int cleared = body.TShape()->GetRefCount();
    again.stop();
    EXPECT_EQ(body.TShape()->GetRefCount(), cleared) << "the design has no such body any more";
}

TEST_F(AgentSocketTest, StatusBarSaysThatAnAgentReads)
{
    letAgentsConnect(true);
    const auto* notice = ui->window().findChild<QLabel*>("agentReading");
    ASSERT_NE(notice, nullptr);
    const auto client = greeted();
    EXPECT_FALSE(notice->isVisible()) << "a hello reads nothing";
    PaintCount painted(ui->window().statusBar());
    EXPECT_EQ(client->code(kGetDesign), "ok");
    EXPECT_TRUE(notice->isVisible());
    EXPECT_GT(painted.count, 0);
    EXPECT_EQ(notice->text(), "An AI agent is reading the design");
    ui->save("agent reading");
    EXPECT_TRUE(QTest::qWaitFor([notice] { return !notice->isVisible(); }, kAnswerMs));

    EXPECT_EQ(client->code(kGetDesign), "ok");
    EXPECT_TRUE(notice->isVisible());
    letAgentsConnect(false);
    EXPECT_FALSE(notice->isVisible());
}

TEST_F(AgentSocketTest, ProgramsAtWorkKeepTheirPlace)
{
    const OwnServer server(ui->session(), std::chrono::milliseconds(300));
    std::array<std::unique_ptr<Client>, 4> four;
    for (std::unique_ptr<Client>& client : four) {
        client = greeted();
    }
    for (const std::unique_ptr<Client>& client : four) {
        client->send((QByteArray(kGetSelection) + "\n").repeated(2));
    }
    four.front()->read();
    const auto fifth = connected();
    const Json refusal = fifth->read().at("error");
    EXPECT_EQ(refusal.at("code"), "too_many_clients");
    EXPECT_FALSE(refusal.value("hint", "").empty());
    EXPECT_TRUE(fifth->isClosed());
    EXPECT_EQ(four.back()->read().at("id"), 3);
}

TEST_F(AgentSocketTest, EachServerIsFoundByItsOwnName)
{
    auto first = std::make_unique<OwnServer>(ui->session(), std::chrono::milliseconds(0));
    const auto toFirst = greeted();
    const QString firstName = socketName();
    const OwnServer second(ui->session(), std::chrono::milliseconds(0));
    const auto toSecond = greeted();
    EXPECT_NE(socketName(), firstName);
    EXPECT_EQ(toFirst->code(kGetSelection), "ok");
    EXPECT_EQ(toSecond->code(kGetSelection), "ok");
    first.reset();
    EXPECT_TRUE(toFirst->isClosed());
    EXPECT_EQ(toSecond->code(kGetSelection), "ok");
    EXPECT_TRUE(QFileInfo::exists(m_file)) << "the file belongs to the second";
}

TEST_F(AgentSocketTest, EveryKalveHasItsOwnFile)
{
    qunsetenv("KALVE137_AGENT_FILE");
    QDir folder(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/agents");
    ASSERT_TRUE(folder.mkpath("."));
    const qint64 self = QCoreApplication::applicationPid();
    const QString gone = "2147483644.json";
    for (const QString& name : {gone, QString("notes.json")}) {
        QFile file(folder.filePath(name));
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write("{}");
    }
    EXPECT_TRUE(platform::isRunning(self));
    {
        const OwnServer server(ui->session(), std::chrono::milliseconds(0));
        EXPECT_EQ(QFileInfo(app::agent::Server::agentFile()),
                  QFileInfo(folder.filePath(QString::number(self) + ".json")));
        EXPECT_TRUE(QFileInfo::exists(app::agent::Server::agentFile()));
        EXPECT_FALSE(folder.exists(gone)) << "its process is gone";
        EXPECT_TRUE(folder.exists("notes.json")) << "not a file of ours";
    }
    EXPECT_EQ(folder.entryList(QDir::Files), QStringList{"notes.json"});
    EXPECT_TRUE(folder.removeRecursively());
    qputenv("KALVE137_AGENT_FILE", m_file.toUtf8());
}

TEST_F(AgentSocketTest, FileThatCannotBeWrittenIsNamedInTheLog)
{
    allowProblem("Agents can't connect");
    QFile inTheWay(m_file);
    ASSERT_TRUE(inTheWay.open(QIODevice::WriteOnly));
    inTheWay.close();
    qputenv("KALVE137_AGENT_FILE", (m_file + "/agent.json").toUtf8());
    const OwnServer server(ui->session(), std::chrono::milliseconds(0));
    EXPECT_FALSE(server.isListening());
    EXPECT_TRUE(std::ranges::any_of(log::recentLines(), [](const std::string& line) {
        return line.find("Agents can't connect: the agent file can't be written") != std::string::npos;
    }));
    qputenv("KALVE137_AGENT_FILE", m_file.toUtf8());
    EXPECT_TRUE(inTheWay.remove());
}

} // namespace
} // namespace kalve137::uitest
