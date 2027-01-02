// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/document.h"
#include "core/history.h"
#include "core/recompute.h"
#include "core/serialization.h"
#include "core/shape_store.h"
#include "geometry/exchange.h"
#include "geometry/shapes.h"

#include <gtest/gtest.h>

#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace kalve137;
using namespace kalve137::core;

constexpr int kManyParts = 50;
constexpr std::size_t kBytesPerPart = 200;

double totalVolume(const Model& model)
{
    double sum = 0.0;
    for (const Body& body : model.bodies) {
        sum += geometry::volume(body.shape);
    }
    return sum;
}

Document importOf(int count)
{
    std::vector<geometry::StepPart> parts;
    for (int i = 0; i < count; ++i) {
        gp_Trsf shift;
        shift.SetTranslation(gp_Vec(20.0 * i, 0.0, 0.0));
        parts.push_back({"Box " + std::to_string(i), geometry::makeBox(10.0, 10.0, 10.0).Moved(shift), std::nullopt});
    }
    Document doc;
    doc.add(ImportFeature{"boxes.step", std::move(parts)});
    return doc;
}

std::size_t fileCount(const std::filesystem::path& folder)
{
    std::size_t count = 0;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        count += entry.is_regular_file() ? 1 : 0;
    }
    return count;
}

std::filesystem::path unfinishedOf(const std::filesystem::path& file)
{
    for (const auto& entry : std::filesystem::directory_iterator(file.parent_path())) {
        if (entry.path().extension() == ".saving") {
            return entry.path();
        }
    }
    throw std::runtime_error("No write is under way");
}

void changeAShapeIn(const std::filesystem::path& file)
{
    constexpr std::size_t kPastTheName = 100;
    std::string bytes = readFile(file);
    const std::size_t at = bytes.find("shapes/1.zst") + kPastTheName;
    ASSERT_LT(at, bytes.size());
    bytes[at] = static_cast<char>(bytes[at] ^ 1);
    std::ofstream(file, std::ios::binary) << bytes;
    ASSERT_EQ(textInFile(readFile(file)), textInFile(bytes));
}

class ShapeStoreTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        m_folder = std::filesystem::temp_directory_path() / "kalve137-shape-store-test" /
                   ::testing::UnitTest::GetInstance()->current_test_info()->name();
        std::filesystem::remove_all(m_folder);
        std::filesystem::create_directories(m_folder);
        m_design = m_folder / "assembly.k137";
    }

    void TearDown() override { std::filesystem::remove_all(m_folder); }

    std::filesystem::path m_folder;
    std::filesystem::path m_design;
};

TEST_F(ShapeStoreTest, RoundTripsAShape)
{
    ShapeStore shapes(shapeFolder(m_design));
    const std::string key = shapes.put(geometry::makeBox(10.0, 20.0, 30.0));
    shapes.writeFiles();
    EXPECT_TRUE(std::filesystem::is_regular_file(shapeFolder(m_design) / (key + ".brep")));

    ShapeStore fresh(shapeFolder(m_design));
    EXPECT_NEAR(geometry::volume(fresh.get(key)), 6000.0, 1e-6);
    std::string unknown = key;
    unknown.back() = unknown.back() == '0' ? '1' : '0';
    EXPECT_THROW(fresh.get(unknown), std::runtime_error);
    for (const std::string& name : {std::string("missing"), "../" + key, "//server/share/" + key, key + "/x"}) {
        try {
            fresh.get(name);
            ADD_FAILURE() << name << " became a path";
        } catch (const std::runtime_error& error) {
            EXPECT_STREQ(error.what(), "The design is damaged, it names a shape in an unknown form");
        }
    }
}

struct Damage {
    std::string name;
    std::string bytes;
};

std::vector<Damage> damagesOf(const std::string& intact)
{
    constexpr std::size_t kHeader = 64;
    constexpr std::size_t kHole = 512;
    const std::size_t middle = intact.size() / 2;
    std::string header = intact;
    header.replace(kHeader, kHeader, kHeader, 'x');
    std::string hole = intact;
    hole.replace(middle, kHole, kHole, '\0');
    std::string flipped = intact;
    flipped[middle] = static_cast<char>(flipped[middle] ^ 1);
    return {{"cut in half", intact.substr(0, middle)},
            {"empty", ""},
            {"overwritten near the start", header},
            {"zeros in the middle", hole},
            {"one byte changed", flipped}};
}

TEST_F(ShapeStoreTest, DamagedShapesAreRefusedAndRepairedByTheNextSave)
{
    const TopoDS_Shape box = geometry::makeBox(10.0, 20.0, 30.0);
    ShapeStore shapes(shapeFolder(m_design));
    const std::string key = shapes.put(box);
    shapes.writeFiles();
    const std::filesystem::path file = shapeFolder(m_design) / (key + ".brep");
    const std::string intact = readFile(file);
    ASSERT_GT(intact.size(), 2048u);

    for (const Damage& damage : damagesOf(intact)) {
        SCOPED_TRACE(damage.name);
        ASSERT_NE(damage.bytes, intact);
        writeFileAtomically(file, damage.bytes);
        ShapeStore reopened(shapeFolder(m_design));
        try {
            reopened.get(key);
            ADD_FAILURE() << "the damaged shape loaded";
        } catch (const std::runtime_error& error) {
            EXPECT_STREQ(error.what(), "The stored shape is damaged");
        }

        ShapeStore saving(shapeFolder(m_design));
        EXPECT_EQ(saving.put(box), key);
        saving.writeFiles();
        EXPECT_EQ(saving.writes(), 1u);
        EXPECT_EQ(readFile(file), intact);
        EXPECT_NEAR(geometry::volume(saving.get(key)), 6000.0, 1e-6);
    }

    ShapeStore untouched(shapeFolder(m_design));
    EXPECT_EQ(untouched.put(box), key);
    EXPECT_EQ(untouched.writes(), 0u);
}

TEST_F(ShapeStoreTest, SavingAgainWritesNoShapes)
{
    const Document doc = importOf(3);
    ShapeStore shapes(shapeFolder(m_design));
    saveDesign(doc, m_design, shapes);
    EXPECT_EQ(shapes.writes(), 3u);
    saveDesign(doc, m_design, shapes);
    EXPECT_EQ(shapes.writes(), 3u);

    ShapeStore reopened(shapeFolder(m_design));
    const Document loaded = loadDesign(m_design, reopened);
    saveDesign(loaded, m_design, reopened);
    EXPECT_EQ(reopened.writes(), 0u);
    EXPECT_NEAR(totalVolume(recompute(loaded)), 3000.0, 1e-6);
}

TEST_F(ShapeStoreTest, NewFolderGetsTheShapesItLacks)
{
    const Document doc = importOf(2);
    ShapeStore shapes(shapeFolder(m_design));
    saveDesign(doc, m_design, shapes);
    const std::filesystem::path copy = m_folder / "copy.k137";
    shapes.setFolder(shapeFolder(copy));
    saveDesign(doc, copy, shapes);
    EXPECT_EQ(fileCount(shapeFolder(copy)), 2u);

    ShapeStore reopened(shapeFolder(copy));
    EXPECT_NEAR(totalVolume(recompute(loadDesign(copy, reopened))), 2000.0, 1e-6);
}

TEST_F(ShapeStoreTest, ManyPartsKeepTheDesignSmall)
{
    ShapeStore shapes(shapeFolder(m_design));
    saveDesign(importOf(kManyParts), m_design, shapes);
    EXPECT_LT(std::filesystem::file_size(m_design), kManyParts * kBytesPerPart);
    EXPECT_EQ(peekDesign(m_design).shapes.size(), static_cast<std::size_t>(kManyParts));
}

TEST_F(ShapeStoreTest, SaveRefusesWhatItCannotReadBack)
{
    ShapeStore shapes(shapeFolder(m_design));
    Document doc = importOf(1);
    saveDesign(doc, m_design, shapes);
    const std::string saved = readFile(m_design);
    doc.add(OffsetFaceFeature{{gp_Pnt(std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0)}, 2.0});
    EXPECT_THROW(saveDesign(doc, m_design, shapes), std::runtime_error);
    EXPECT_EQ(readFile(m_design), saved);
}

TEST_F(ShapeStoreTest, ASaveIsOneForcedFileAndLeavesNoRest)
{
    std::vector<std::filesystem::path> forced;
    observeWrites([&](WriteStep step, const std::filesystem::path& file) {
        if (step == WriteStep::Forced) {
            forced.push_back(file);
        }
    });
    ShapeStore shapes;
    const std::optional<FileStamp> written = saveDesign(importOf(2), m_design, shapes, [this] {
        archiveVersion(m_design);
        return true;
    });
    EXPECT_EQ(written, stampOf(m_design));
    saveDesign(importOf(3), m_design, shapes, [this] {
        archiveVersion(m_design);
        return true;
    });
    EXPECT_EQ(forced, std::vector(2, m_design));

    const std::string saved = readFile(m_design);
    observeWrites([](WriteStep, const std::filesystem::path&) { throw std::runtime_error("The disk is full"); });
    EXPECT_THROW(saveDesign(importOf(1), m_design, shapes), std::runtime_error);
    observeWrites([](WriteStep step, const std::filesystem::path& file) {
        if (step == WriteStep::Forced) {
            const std::filesystem::path unfinished = unfinishedOf(file);
            std::filesystem::resize_file(unfinished, std::filesystem::file_size(unfinished) / 2);
        }
    });
    EXPECT_THROW(saveDesign(importOf(1), m_design, shapes), std::runtime_error) << "The file was not read back";
    observeWrites([](WriteStep step, const std::filesystem::path& file) {
        if (step == WriteStep::Forced) {
            changeAShapeIn(unfinishedOf(file));
        }
    });
    EXPECT_THROW(saveDesign(importOf(1), m_design, shapes), std::runtime_error) << "The shapes were not compared";
    observeWrites({});
    EXPECT_FALSE(saveDesign(importOf(1), m_design, shapes, [] { return false; }));
    EXPECT_EQ(readFile(m_design), saved);
    EXPECT_EQ(fileCount(m_folder), 1U) << "A write that failed leaves its file";
    saveDesign(importOf(4), m_design, shapes);
    ShapeStore reopened;
    EXPECT_NEAR(totalVolume(recompute(loadDesign(m_design, reopened))), 4000.0, 1e-6)
        << "Shapes went with a save that failed";
}

TEST_F(ShapeStoreTest, ASaveOfShapesPastTheLimitFailsAndKeepsTheFile)
{
    const std::string half = "0000000000000001-77359400";
    const std::string rest = "0000000000000002-77359400";
    const std::string oneByte = "0000000000000003-1";
    ShapeStore shapes;
    saveDesign(importOf(1), m_design, shapes);
    const std::string saved = readFile(m_design);
    shapes.hold({{{half, rest}, "packed"}, {{oneByte}, "packed"}});
    EXPECT_EQ(shapes.pack({{half, rest}}).size(), 1U) << "Shapes at the limit are refused";

    shapes.hold({{{oneByte}, "packed"}});
    Document doc;
    ImportFeature import{"large.step", {}};
    for (const std::string& key : {half, rest, oneByte}) {
        const std::string brep = geometry::toBinaryBrep(geometry::makeBox(1.0, 1.0, 1.0));
        import.parts.push_back({key, shapes.restore(key, brep)});
    }
    doc.add(std::move(import));
    try {
        saveDesign(doc, m_design, shapes);
        ADD_FAILURE() << "The design was saved";
    } catch (const std::runtime_error& error) {
        EXPECT_STREQ(error.what(), "The design was not saved, its imported shapes take more than 4 GB");
    }
    EXPECT_TRUE(readFile(m_design) == saved);
    EXPECT_EQ(fileCount(m_folder), 1U);
    EXPECT_EQ(shapes.pack({{half, rest}}).size(), 1U) << "The refused save lost shapes";
}

TEST_F(ShapeStoreTest, ARecoveryIsReplacedOnlyWhenItsShapesAreOnDisk)
{
    using Write = std::pair<WriteStep, std::filesystem::path>;
    std::mutex mutex;
    std::vector<Write> writes;
    observeWrites([&](WriteStep step, const std::filesystem::path& file) {
        const std::scoped_lock lock(mutex);
        writes.emplace_back(step, file);
    });
    ShapeStore shapes(shapeFolder(m_design));
    saveDesign(importOf(kManyParts), m_design, shapes);
    ASSERT_EQ(writes.size(), 2U * (kManyParts + 1));
    EXPECT_EQ(writes[writes.size() - 2], Write(WriteStep::Forced, m_design));
    EXPECT_EQ(writes.back(), Write(WriteStep::Replaced, m_design));
    EXPECT_EQ(std::set(writes.begin(), writes.end()).size(), writes.size()) << "A shape is written twice";

    const std::string recovery = readFile(m_design);
    int left = kManyParts / 2;
    observeWrites([&](WriteStep step, const std::filesystem::path&) {
        const std::scoped_lock lock(mutex);
        if (step == WriteStep::Forced && --left < 0) {
            throw std::runtime_error("The disk is full");
        }
    });
    EXPECT_THROW(saveDesign(importOf(2 * kManyParts), m_design, shapes), std::runtime_error);
    observeWrites({});
    EXPECT_EQ(readFile(m_design), recovery);
    ShapeStore previous(shapeFolder(m_design));
    EXPECT_NEAR(totalVolume(recompute(loadDesign(m_design, previous))), 1000.0 * kManyParts, 1e-6);

    saveDesign(importOf(2 * kManyParts), m_design, shapes);
    ShapeStore reopened(shapeFolder(m_design));
    EXPECT_NEAR(totalVolume(recompute(loadDesign(m_design, reopened))), 2000.0 * kManyParts, 1e-6);
    EXPECT_EQ(fileCount(shapeFolder(m_design)), 2U * kManyParts);
}

TEST_F(ShapeStoreTest, PruningKeepsOnlyWhatTheRecoveryNames)
{
    ShapeStore shapes(shapeFolder(m_design));
    saveDesign(importOf(3), m_design, shapes);
    saveDesign(importOf(1), m_design, shapes);
    EXPECT_EQ(fileCount(shapeFolder(m_design)), 3u);
    shapes.prune(peekDesign(m_design).shapes);
    EXPECT_EQ(fileCount(shapeFolder(m_design)), 1u);
    ShapeStore reopened(shapeFolder(m_design));
    EXPECT_NEAR(totalVolume(recompute(loadDesign(m_design, reopened))), 1000.0, 1e-6);
}

TEST_F(ShapeStoreTest, LargeImportSave)
{
    char* value = nullptr;
#ifdef _WIN32
    std::size_t length = 0;
    _dupenv_s(&value, &length, "KALVE137_BENCH_STEP");
    const std::string step = value != nullptr ? value : "";
    std::free(value);
#else
    value = std::getenv("KALVE137_BENCH_STEP");
    const std::string step = value != nullptr ? value : "";
#endif
    if (step.empty()) {
        GTEST_SKIP() << "KALVE137_BENCH_STEP is not set";
    }
    using Clock = std::chrono::steady_clock;
    const auto seconds = [](Clock::time_point since) {
        return std::chrono::duration<double>(Clock::now() - since).count();
    };

    Clock::time_point start = Clock::now();
    Document doc;
    doc.add(ImportFeature{"bench.step", geometry::readStep(step).parts});
    const std::size_t parts = std::get<ImportFeature>(doc.features().front().data).parts.size();
    std::cout << "read " << parts << " parts in " << seconds(start) << " s\n";

    ShapeStore shapes;
    start = Clock::now();
    saveDesign(doc, m_design, shapes);
    std::cout << "first save " << seconds(start) << " s, design " << std::filesystem::file_size(m_design) << " bytes\n";

    doc.find(doc.features().front().id)->name = "Renamed";
    start = Clock::now();
    saveDesign(doc, m_design, shapes);
    std::cout << "second save " << seconds(start) << " s\n";

    start = Clock::now();
    Document copy = doc;
    std::cout << "document copy " << seconds(start) << " s\n";

    ShapeStore fresh;
    start = Clock::now();
    const Document loaded = loadDesign(m_design, fresh);
    std::cout << "load " << seconds(start) << " s\n";
    EXPECT_EQ(std::get<ImportFeature>(loaded.features().front().data).parts.size(), parts);

    start = Clock::now();
    saveDesign(loaded, m_design, fresh);
    std::cout << "first save after opening " << seconds(start) << " s\n";

    const std::filesystem::path recovery = m_folder / "recovery.k137";
    ShapeStore beside(shapeFolder(recovery));
    start = Clock::now();
    saveDesign(loaded, recovery, beside);
    std::cout << "first autosave " << seconds(start) << " s\n";
    start = Clock::now();
    saveDesign(loaded, recovery, beside);
    std::cout << "second autosave " << seconds(start) << " s\n";
    EXPECT_EQ(copy.features().size(), doc.features().size());
}

} // namespace
