// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/diagnostics/finding.h"

#include "app/session/paths.h"

#include <gtest/gtest.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include <filesystem>
#include <future>
#include <stdexcept>
#include <system_error>

namespace kalve137::app {
namespace {

class FindingFiles : public testing::Test {
protected:
    void SetUp() override
    {
        m_folder = std::filesystem::temp_directory_path() /
                   ("kalve137-finding-" + std::string(testing::UnitTest::GetInstance()->current_test_info()->name()));
        std::error_code ignored;
        std::filesystem::remove_all(m_folder, ignored);
        std::filesystem::create_directories(m_folder);
        m_state.time = QDateTime(QDate(2026, 12, 17), QTime(1, 2, 3, 456));
        m_state.view = QStringLiteral("new");
        m_state.command = QStringLiteral("Extrude");
        m_state.selection = QStringLiteral("1 face");
        m_state.theme = QStringLiteral("dark");
        m_state.window = QImage(40, 30, QImage::Format_RGB32);
        m_state.window.fill(Qt::gray);
        m_state.viewport = m_state.window.copy(0, 10, 40, 20);
        m_state.log = {"first line\n", "second line\n"};
    }

    void TearDown() override
    {
        std::error_code ignored;
        std::filesystem::remove_all(m_folder, ignored);
    }

    QJsonObject written() const
    {
        QFile file(toQString(m_folder / kFindingFile));
        EXPECT_TRUE(file.open(QIODevice::ReadOnly));
        return QJsonDocument::fromJson(file.readAll()).object();
    }

    std::filesystem::path m_folder;
    FindingState m_state;
};

TEST(Finding, KindsHaveStableNames)
{
    EXPECT_EQ(toString(FindingKind::Polish), QStringLiteral("polish"));
    EXPECT_EQ(toString(FindingKind::Bug), QStringLiteral("bug"));
    EXPECT_EQ(toString(FindingKind::Gap), QStringLiteral("gap"));
}

TEST_F(FindingFiles, JsonCarriesTheStateAndTheNote)
{
    FindingNote note{.kind = FindingKind::Gap, .text = QStringLiteral("  No mirror for bodies  ")};
    const QJsonObject json = findingJson(m_state, note, {});
    EXPECT_EQ(json["time"].toString(), QStringLiteral("2026-12-17T01:02:03.456"));
    EXPECT_EQ(json["build"].toString(), QStringLiteral(KALVE137_GIT_HASH));
    EXPECT_EQ(json["view"].toString(), QStringLiteral("new"));
    EXPECT_EQ(json["command"].toString(), QStringLiteral("Extrude"));
    EXPECT_EQ(json["selection"].toString(), QStringLiteral("1 face"));
    EXPECT_EQ(json["theme"].toString(), QStringLiteral("dark"));
    EXPECT_EQ(json["kind"].toString(), QStringLiteral("gap"));
    EXPECT_EQ(json["note"].toString(), QStringLiteral("No mirror for bodies"));
    EXPECT_EQ(json["camera"]["projection"].toString(), QStringLiteral("orthographic"));
    EXPECT_EQ(json["files"].toArray(), QJsonArray({"window.png", "viewport.png", "log.txt"}));
}

TEST_F(FindingFiles, WritesTheImagesTheLogAndTheJsonLast)
{
    FindingNote note{.kind = FindingKind::Bug, .text = QStringLiteral("Edge flickers")};
    note.reference = QImage(8, 4, QImage::Format_RGB32);
    note.reference.fill(Qt::blue);
    writeFinding(m_folder, m_state, note, {});
    EXPECT_EQ(QImage(toQString(m_folder / kFindingWindowFile)).size(), QSize(40, 30));
    EXPECT_EQ(QImage(toQString(m_folder / kFindingViewportFile)).size(), QSize(40, 20));
    EXPECT_EQ(QImage(toQString(m_folder / kFindingReferenceFile)).size(), QSize(8, 4));
    EXPECT_EQ(std::filesystem::file_size(m_folder / kFindingLogFile), 23U);
    EXPECT_FALSE(std::filesystem::exists(m_folder / kFindingDesignFile));
    EXPECT_EQ(written()["files"].toArray().last().toString(), QStringLiteral("reference.png"));
}

TEST_F(FindingFiles, AFailedDesignCopyIsRecordedAndReported)
{
    FindingNote note{.includeDesign = true};
    std::promise<void> copy;
    copy.set_exception(std::make_exception_ptr(std::runtime_error("disk full")));
    EXPECT_THROW(writeFinding(m_folder, m_state, note, copy.get_future().share()), std::runtime_error);
    const QJsonObject json = written();
    EXPECT_EQ(json["designError"].toString(), QStringLiteral("disk full"));
    EXPECT_FALSE(json["files"].toArray().contains(QStringLiteral("design.k137")));
}

TEST_F(FindingFiles, ADesignCopyIsListed)
{
    FindingNote note{.includeDesign = true};
    std::promise<void> copy;
    copy.set_value();
    writeFinding(m_folder, m_state, note, copy.get_future().share());
    EXPECT_TRUE(written()["files"].toArray().contains(QStringLiteral("design.k137")));
}

} // namespace
} // namespace kalve137::app
