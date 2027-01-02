// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/design_file.h"
#include "core/history.h"
#include "core/project.h"
#include "core/recompute.h"
#include "core/serialization.h"
#include "geometry/shapes.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

using namespace kalve137;
using namespace kalve137::core;

class History : public ::testing::Test {
protected:
    void SetUp() override
    {
        m_folder = std::filesystem::temp_directory_path() / "kalve137-history-test" /
                   ::testing::UnitTest::GetInstance()->current_test_info()->name();
        std::filesystem::remove_all(m_folder);
        std::filesystem::create_directories(m_folder);
        m_design = m_folder / "part.k137";
    }

    void TearDown() override { std::filesystem::remove_all(m_folder); }

    void write(const std::string& text) const { std::ofstream(m_design, std::ios::binary) << text; }

    static std::string read(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    std::filesystem::path m_folder;
    std::filesystem::path m_design;
};

TEST_F(History, NothingToArchiveBeforeFirstSave)
{
    archiveVersion(m_design);
    EXPECT_TRUE(versions(m_design).empty());
}

TEST_F(History, KeepsEachEarlierSaveNewestFirst)
{
    write("first");
    archiveVersion(m_design);
    write("second");
    archiveVersion(m_design);
    write("third");

    const std::vector<Version> found = versions(m_design);
    ASSERT_EQ(found.size(), 2u);
    EXPECT_EQ(found[0].number, 2);
    EXPECT_EQ(read(found[0].path), "second");
    EXPECT_EQ(found[1].number, 1);
    EXPECT_EQ(read(found[1].path), "first");
}

TEST_F(History, PrunesOldestButNeverReusesNumbers)
{
    for (int i = 1; i <= 5; ++i) {
        write("save " + std::to_string(i));
        archiveVersion(m_design, 3);
    }
    const std::vector<Version> found = versions(m_design);
    ASSERT_EQ(found.size(), 3u);
    EXPECT_EQ(found[0].number, 5);
    EXPECT_EQ(found[2].number, 3);
    EXPECT_EQ(read(found[2].path), "save 3");
}

#ifdef _WIN32
TEST_F(History, AFileThatReadsOnlyInPartIsNoVersion)
{
    constexpr DWORD kPart = 100'000;
    const std::string whole(std::size_t{2} * kPart, 'a');
    write(whole);
    const HANDLE other = CreateFileW(m_design.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     nullptr, OPEN_EXISTING, 0, nullptr);
    ASSERT_NE(other, INVALID_HANDLE_VALUE);
    ASSERT_TRUE(LockFile(other, kPart, 0, kPart, 0));
    EXPECT_THROW(readFile(m_design), std::runtime_error);
    EXPECT_THROW(archiveVersion(m_design), std::runtime_error);
    CloseHandle(other);
    EXPECT_TRUE(versions(m_design).empty());
    EXPECT_TRUE(readFile(m_design) == whole);
}
#endif

TEST_F(History, ASaveThroughALinkWritesTheFileItPointsTo)
{
    std::filesystem::create_directories(m_folder / "synced");
    const std::filesystem::path real = m_folder / "synced" / "real.k137";
    ShapeStore shapes;
    Document doc;
    saveDesign(doc, real, shapes);
    std::error_code refused;
    std::filesystem::create_symlink(real, m_design, refused);
    if (refused) {
        GTEST_SKIP() << "This account may not make links";
    }
    std::filesystem::path unfinished;
    const std::string before = readFile(real);
    doc.add(PlaneFeature{});
    const auto written = saveDesign(doc, m_design, shapes, [&] {
        for (const auto& entry : std::filesystem::directory_iterator(real.parent_path())) {
            unfinished = entry.path().extension() == ".saving" ? entry.path() : unfinished;
        }
        archiveVersion(m_design);
        return true;
    });
    EXPECT_FALSE(unfinished.empty()) << "The unfinished file is not beside the file it replaces";
    EXPECT_TRUE(std::filesystem::is_symlink(m_design));
    EXPECT_EQ(peekDesign(real).features, 1U);
    EXPECT_EQ(written, stampOf(m_design));
    ASSERT_EQ(versions(m_design).size(), 1U);
    EXPECT_EQ(readFile(versions(m_design).front().path), before);
}

TEST_F(History, ProjectsDoNotListHistoryAsDesigns)
{
    const Project project = Project::create(m_folder, "History");
    write("first");
    archiveVersion(m_design);
    EXPECT_TRUE(std::filesystem::is_regular_file(m_folder / kHistoryFolderName / "part.k137" / "v1.k137"));
    ASSERT_EQ(project.designs().size(), 1u);
    EXPECT_EQ(project.designs().front().filename(), "part.k137");
}

class VersionsWithShapes : public History {
protected:
    static constexpr double kVolumePerBox = 1000.0;

    void SetUp() override
    {
        History::SetUp();
        m_design = m_folder / u8"d\u0117\u017e\u0117-\u90e8\u54c1.k137";
    }

    static Document boxes(int count)
    {
        Document doc;
        for (int i = 0; i < count; ++i) {
            const double height = 10.0 * (i + 1);
            doc.add(ImportFeature{"box.step", {{"Box", geometry::makeBox(10.0, 10.0, height)}}});
        }
        return doc;
    }

    void save(const Document& doc, std::size_t keep = kKeptVersions)
    {
        saveDesign(doc, m_design, m_shapes, [this, keep] {
            archiveVersion(m_design, keep);
            return true;
        });
    }

    std::vector<std::string> packs() const
    {
        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::directory_iterator(historyFolder(m_design))) {
            if (entry.path().extension() == ".zip") {
                names.push_back(entry.path().filename().string());
            }
        }
        std::ranges::sort(names);
        return names;
    }

    std::filesystem::path pack(const std::string& name) const { return historyFolder(m_design) / name; }

    static double volumeOf(const std::filesystem::path& version)
    {
        ShapeStore shapes;
        double sum = 0.0;
        for (const Body& body : recompute(loadVersion(version, shapes)).bodies) {
            sum += geometry::volume(body.shape);
        }
        return sum;
    }

    static void setHoursOld(const std::filesystem::path& file)
    {
        std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now() - std::chrono::hours(2));
    }

    ShapeStore m_shapes;
};

TEST_F(VersionsWithShapes, EveryVersionOpensWhenTheDesignIsGone)
{
    for (int count = 0; count <= 4; ++count) {
        save(boxes(count));
    }
    const auto saved = std::filesystem::last_write_time(m_design);
    save(Document{});
    std::filesystem::remove(m_design);
    const std::vector<Version> found = versions(m_design);
    ASSERT_EQ(found.size(), 5U);
    EXPECT_EQ(std::filesystem::last_write_time(found.front().path), saved) << "A version has the time it was saved";
    for (int count = 0; count <= 4; ++count) {
        EXPECT_NEAR(volumeOf(found[static_cast<std::size_t>(4 - count)].path), kVolumePerBox * count * (count + 1) / 2,
                    1e-6);
    }
    EXPECT_EQ(read(found.back().path).front(), '{') << "A version without imports is no longer text";
}

TEST_F(VersionsWithShapes, ShapesOfManyVersionsAreKeptOnce)
{
    Document doc = boxes(2);
    save(doc);
    for (int i = 0; i < 5; ++i) {
        doc.find(doc.features().front().id)->name = "Name " + std::to_string(i);
        save(doc);
    }
    EXPECT_EQ(versions(m_design).size(), 5U);
    EXPECT_EQ(packs(), std::vector<std::string>{"shapes-1.zip"});
    EXPECT_EQ(fromFileBytes(read(pack("shapes-1.zip"))).blocks, fromFileBytes(read(m_design)).blocks);
    for (const Version& version : versions(m_design)) {
        EXPECT_TRUE(fromFileBytes(read(version.path)).blocks.empty());
    }
    archiveVersion(m_design);
    archiveVersion(m_design);
    EXPECT_EQ(versions(m_design).size(), 6U) << "The same design is kept twice";
}

TEST_F(VersionsWithShapes, APackStaysWhileAKeptVersionNeedsIt)
{
    constexpr std::size_t kKeep = 2;
    save(boxes(1), kKeep);
    save(boxes(2), kKeep);
    Document one = boxes(1);
    for (const char* name : {"First", "Second", "Third"}) {
        one.find(one.features().front().id)->name = name;
        save(one, kKeep);
    }
    ASSERT_EQ(versions(m_design).back().number, 3);
    const std::vector<std::string> both = {"shapes-1.zip", "shapes-2.zip"};
    ASSERT_EQ(packs(), both) << "Another window may be about to use the young second pack";

    for (const std::string& name : both) {
        setHoursOld(pack(name));
    }
    Document empty;
    save(empty, kKeep);
    EXPECT_EQ(packs(), std::vector<std::string>{"shapes-1.zip"});
    for (const Version& version : versions(m_design)) {
        EXPECT_NEAR(volumeOf(version.path), kVolumePerBox, 1e-6);
    }
    for (int i = 0; i < 2; ++i) {
        empty.add(PlaneFeature{});
        save(empty, kKeep);
    }
    EXPECT_TRUE(packs().empty());
}

TEST_F(VersionsWithShapes, AStopBetweenPackAndVersionLosesNothing)
{
    save(boxes(1));
    save(boxes(2));
    const std::filesystem::path version = versions(m_design).front().path;
    archiveVersion(m_design);
    std::filesystem::remove(versions(m_design).front().path);
    ASSERT_EQ(packs(), (std::vector<std::string>{"shapes-1.zip", "shapes-2.zip"}));
    EXPECT_NEAR(volumeOf(version), kVolumePerBox, 1e-6);

    save(boxes(3));
    save(Document{});
    ASSERT_EQ(versions(m_design).size(), 3U);
    EXPECT_EQ(versions(m_design)[1].number, 3) << "A number is used twice";
    EXPECT_NEAR(volumeOf(versions(m_design)[1].path), 3 * kVolumePerBox, 1e-6);
    EXPECT_NEAR(volumeOf(versions(m_design)[0].path), 6 * kVolumePerBox, 1e-6);
}

TEST_F(VersionsWithShapes, ADamagedPackIsWrittenAgain)
{
    save(boxes(1));
    save(boxes(2));
    std::string damaged = read(pack("shapes-1.zip"));
    damaged[damaged.find("shapes/1.zst") + 40] ^= 1;
    std::ofstream(pack("shapes-1.zip"), std::ios::binary) << damaged;
    EXPECT_EQ(volumeOf(versions(m_design).front().path), 0.0);
    save(Document{});
    for (const Version& version : versions(m_design)) {
        EXPECT_GT(volumeOf(version.path), 0.0) << version.number;
    }

    save(boxes(3));
    archiveVersion(m_design);
    const std::filesystem::path newest = versions(m_design).front().path;
    for (const std::string& name : packs()) {
        std::filesystem::remove(pack(name));
    }
    ASSERT_EQ(volumeOf(newest), 0.0);
    archiveVersion(m_design);
    EXPECT_EQ(versions(m_design).front().path, newest) << "The same design is kept twice";
    EXPECT_NEAR(volumeOf(newest), 6 * kVolumePerBox, 1e-6);
}

TEST_F(VersionsWithShapes, ADesignWithADamagedBlockIsKeptWhole)
{
    save(boxes(2));
    std::string damaged = read(m_design);
    damaged[damaged.find("shapes/2.zst") + 40] ^= 1;
    write(damaged);
    save(Document{});
    ASSERT_EQ(versions(m_design).size(), 1U);
    EXPECT_EQ(read(versions(m_design).front().path), damaged);
    EXPECT_NEAR(volumeOf(versions(m_design).front().path), kVolumePerBox, 1e-6);
}

TEST_F(VersionsWithShapes, ADamagedDesignTakesItsShapesFromTheKeptPacks)
{
    Document doc = boxes(2);
    save(doc);
    doc.add(PlaneFeature{});
    save(doc);
    const std::string whole = read(m_design);
    std::string damaged = whole;
    damaged[damaged.find("shapes/2.zst") + 40] ^= 1;
    write(damaged);
    ShapeStore fresh;
    const Document opened = loadWithVersions(m_design, fresh);
    EXPECT_EQ(fresh.lost(), 0U);
    saveDesign(opened, m_design, fresh);
    EXPECT_EQ(fromFileBytes(read(m_design)).blocks, fromFileBytes(whole).blocks);

    write(damaged);
    std::filesystem::remove(pack("shapes-1.zip"));
    ShapeStore alone;
    loadWithVersions(m_design, alone);
    EXPECT_EQ(alone.lost(), 1U);
}

TEST_F(VersionsWithShapes, AVersionWithoutItsPackTakesTheShapesOfTheOpenDesign)
{
    save(boxes(2));
    save(boxes(3));
    std::filesystem::remove(pack("shapes-1.zip"));
    const std::filesystem::path version = versions(m_design).front().path;
    EXPECT_EQ(volumeOf(version), 0.0);
    const Document restored = loadVersion(version, m_shapes);
    EXPECT_EQ(m_shapes.lost(), 0U);
    save(restored);
    ShapeStore fresh;
    EXPECT_EQ(recompute(loadDesign(m_design, fresh)).bodies.size(), 2U);
}

} // namespace
