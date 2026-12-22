// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui_test.h"

#include "app/diagnostics/finding.h"
#include "app/diagnostics/finding_box.h"
#include "app/diagnostics/finding_capture.h"
#include "app/session/paths.h"
#include "app/shell/main_window.h"

#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMimeData>
#include <QRadioButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>

namespace kalve137::uitest {
namespace {

constexpr int kSaveTimeoutMs = 120000;
constexpr int kStallPollMs = 5;
constexpr QSize kBenchWindow{1600, 1000};
constexpr int kBenchSettleMs = 5000;

class ClipboardKeeper {
public:
    ClipboardKeeper()
    {
        if (const QMimeData* current = QGuiApplication::clipboard()->mimeData()) {
            for (const QString& format : current->formats()) {
                m_saved->setData(format, current->data(format));
            }
        }
    }
    ~ClipboardKeeper() { QGuiApplication::clipboard()->setMimeData(m_saved.release()); }
    ClipboardKeeper(const ClipboardKeeper&) = delete;
    ClipboardKeeper& operator=(const ClipboardKeeper&) = delete;

private:
    std::unique_ptr<QMimeData> m_saved = std::make_unique<QMimeData>();
};

QJsonObject readJson(const std::filesystem::path& file)
{
    QFile in(app::toQString(file));
    EXPECT_TRUE(in.open(QIODevice::ReadOnly)) << file.string();
    return QJsonDocument::fromJson(in.readAll()).object();
}

void answerNote(const QString& text, bool includeDesign, bool pasteReference)
{
    answerDialog([text, includeDesign, pasteReference](QWidget& widget) {
        auto* box = qobject_cast<app::FindingBox*>(&widget);
        if (box == nullptr) {
            ADD_FAILURE() << "Expected the finding box, got " << widget.windowTitle().toStdString();
            widget.close();
            return;
        }
        auto* note = box->findChild<QLineEdit*>();
        ASSERT_NE(note, nullptr);
        EXPECT_EQ(box->focusWidget(), note) << "The note takes the keys";
        for (QRadioButton* kind : box->findChildren<QRadioButton*>()) {
            if (kind->text().remove('&') == QStringLiteral("Bug")) {
                kind->setChecked(true);
            }
        }
        box->findChild<QCheckBox*>()->setChecked(includeDesign);
        if (pasteReference) {
            QTest::keyClick(note, Qt::Key_V, Qt::ControlModifier);
        }
        QTest::keyClicks(note, text);
        QTest::keyClick(note, Qt::Key_Return);
    });
}

class FindingTest : public UiTest {
protected:
    void startWithCapture()
    {
        ui.reset();
        app::StartupOptions options = app::startupFromEnvironment();
        options.capture = true;
        ui = std::make_unique<UiDriver>(options);
    }

    app::FindingCapture& capture() { return *ui->window().findingCapture(); }
};

TEST_F(FindingTest, IsOffWithoutTheFlag)
{
    EXPECT_EQ(ui->window().findingCapture(), nullptr);
    EXPECT_EQ(ui->action(QStringLiteral("Capture Finding")), nullptr);
}

TEST_F(FindingTest, CaptureWritesEveryNamedFile)
{
    startWithCapture();
    ui->trigger(QStringLiteral("Create Sketch"));
    ui->click(ui->originPlane(core::OriginPlane::XY));
    ui->trigger(QStringLiteral("Line"));

    const ClipboardKeeper keeper;
    QImage reference(32, 16, QImage::Format_RGB32);
    reference.fill(Qt::red);
    QGuiApplication::clipboard()->setImage(reference);

    QSignalSpy saved(&capture(), &app::FindingCapture::saved);
    answerNote(QStringLiteral("Line preview lags the cursor"), true, true);
    ui->key(app::kCaptureKey);
    ASSERT_TRUE(saved.count() > 0 || saved.wait(kSaveTimeoutMs)) << "No finding saved";
    EXPECT_EQ(ui->statusText(), QStringLiteral("Finding saved to %1").arg(saved.front().front().toString()));
    const std::filesystem::path folder = app::toPath(saved.front().front().toString());
    EXPECT_EQ(folder.parent_path(), app::findingsFolder());

    for (const char* name : {app::kFindingFile, app::kFindingWindowFile, app::kFindingViewportFile,
                             app::kFindingLogFile, app::kFindingDesignFile, app::kFindingReferenceFile}) {
        EXPECT_TRUE(std::filesystem::is_regular_file(folder / name)) << name;
    }
    const QJsonObject json = readJson(folder / app::kFindingFile);
    EXPECT_EQ(json["kind"].toString(), QStringLiteral("bug"));
    EXPECT_EQ(json["note"].toString(), QStringLiteral("Line preview lags the cursor"));
    EXPECT_EQ(json["command"].toString(), QStringLiteral("Sketch, Line"));
    EXPECT_EQ(json["theme"].toString(), QStringLiteral("dark"));
    EXPECT_EQ(json["build"].toString(), QStringLiteral(KALVE137_GIT_HASH));
    EXPECT_EQ(json["view"].toString(), ui->viewport() != nullptr ? QStringLiteral("new") : QStringLiteral("old"));
    EXPECT_EQ(json["camera"].toObject()["eye"].toArray().size(), 3);
    EXPECT_TRUE(json.contains("selection"));
    EXPECT_TRUE(json.contains("time"));
    EXPECT_EQ(json["files"].toArray().size(), 5);
    EXPECT_FALSE(json.contains("designError"));

    EXPECT_EQ(QImage(app::toQString(folder / app::kFindingReferenceFile)).size(), reference.size());
    const QImage window(app::toQString(folder / app::kFindingWindowFile));
    const QImage viewport(app::toQString(folder / app::kFindingViewportFile));
    EXPECT_EQ(window.size(), ui->window().size() * ui->window().devicePixelRatio());
    EXPECT_FALSE(viewport.isNull());
    EXPECT_LT(viewport.width(), window.width());
    EXPECT_GT(std::filesystem::file_size(folder / app::kFindingLogFile), 0U);
    EXPECT_TRUE(QSettings().value("findingIncludesDesign").toBool()) << "The design checkbox is remembered";
}

TEST_F(FindingTest, EscapeKeepsNothing)
{
    startWithCapture();
    answerDialog([](QWidget& widget) { QTest::keyClick(&widget, Qt::Key_Escape); });
    ui->key(app::kCaptureKey);
    capture().waitForWrites();
    std::error_code ignored;
    EXPECT_TRUE(std::filesystem::is_empty(app::findingsFolder(), ignored) ||
                !std::filesystem::exists(app::findingsFolder(), ignored));
}

TEST_F(FindingTest, LargeDesignStaysResponsive)
{
    const char* design = std::getenv("KALVE137_FINDING_BENCH");
    if (design == nullptr) {
        GTEST_SKIP() << "Set KALVE137_FINDING_BENCH to a design to time capture on it";
    }
    startWithCapture();
    ui->window().resize(kBenchWindow);
    ui->window().openDesignAt(std::filesystem::path(QString::fromLocal8Bit(design).toStdU16String()));
    ASSERT_TRUE(ui->window().waitUntilOpened());
    ui->settle(kBenchSettleMs);

    qint64 shownMs = -1;
    qint64 paintedMs = -1;
    QElapsedTimer sincePress;
    QObject::connect(&capture(), &app::FindingCapture::boxShown, &capture(),
                     [&paintedMs](qint64 ms) { paintedMs = ms; });
    answerDialog([&shownMs, &sincePress](QWidget& widget) {
        shownMs = sincePress.elapsed();
        auto* note = widget.findChild<QLineEdit*>();
        widget.findChild<QCheckBox*>()->setChecked(true);
        QTest::keyClicks(note, QStringLiteral("Bench"));
        QTest::keyClick(note, Qt::Key_Return);
    });

    QSignalSpy saved(&capture(), &app::FindingCapture::saved);
    qint64 longestGapMs = 0;
    QElapsedTimer sinceTick;
    QTimer poll;
    poll.setInterval(kStallPollMs);
    QObject::connect(&poll, &QTimer::timeout, [&] { longestGapMs = std::max(longestGapMs, sinceTick.restart()); });
    sincePress.start();
    ui->key(app::kCaptureKey);
    sinceTick.start();
    poll.start();
    QElapsedTimer writing;
    writing.start();
    ASSERT_TRUE(saved.count() > 0 || saved.wait(kSaveTimeoutMs)) << "No finding saved";
    poll.stop();
    const std::filesystem::path folder = app::toPath(saved.front().front().toString());
    std::printf("Finding bench: box ready %lld ms, painted %lld ms, write %lld ms, longest UI gap %lld ms, "
                "design %llu bytes\n",
                static_cast<long long>(shownMs), static_cast<long long>(paintedMs),
                static_cast<long long>(writing.elapsed()), static_cast<long long>(longestGapMs),
                static_cast<unsigned long long>(std::filesystem::file_size(folder / app::kFindingDesignFile)));
    EXPECT_LT(shownMs, 200);
    EXPECT_LT(longestGapMs, 200);
}

} // namespace
} // namespace kalve137::uitest
