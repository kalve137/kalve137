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
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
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

void setHoursOld(const std::filesystem::path& file)
{
    std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now() - std::chrono::hours(2));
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
    EXPECT_TRUE(std::filesystem::is_regular_file(shapeFolder(m_design) / (key + ".brep")));

    ShapeStore fresh(shapeFolder(m_design));
    EXPECT_NEAR(geometry::volume(fresh.get(key)), 6000.0, 1e-6);
    EXPECT_THROW(fresh.get("missing"), std::runtime_error);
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

TEST_F(ShapeStoreTest, ASaveForcesEveryNewFileToDiskAndLeavesNoRest)
{
    std::vector<std::filesystem::path> forced;
    observeWrites([&](WriteStep step, const std::filesystem::path& file) {
        if (step == WriteStep::Forced) {
            forced.push_back(file);
        }
    });
    ShapeStore shapes(shapeFolder(m_design));
    const std::optional<FileStamp> written = saveDesign(importOf(2), m_design, shapes);
    EXPECT_EQ(written, stampOf(m_design));
    ASSERT_EQ(forced.size(), 3U);
    EXPECT_EQ(forced.back(), m_design) << "The design names shapes that may not be on disk yet";
    saveDesign(importOf(2), m_design, shapes);
    EXPECT_EQ(forced.size(), 4U) << "Unchanged shapes are written again";

    const std::string saved = readFile(m_design);
    observeWrites([](WriteStep, const std::filesystem::path&) { throw std::runtime_error("The disk is full"); });
    EXPECT_THROW(saveDesign(importOf(1), m_design, shapes), std::runtime_error);
    observeWrites({});
    EXPECT_FALSE(saveDesign(importOf(1), m_design, shapes, [] { return false; }));
    EXPECT_EQ(readFile(m_design), saved);
    EXPECT_EQ(fileCount(m_folder), 1U) << "A write that failed leaves its file";
}

TEST_F(ShapeStoreTest, PruningSparesTheShapesOfASaveInProgress)
{
    const auto makeOld = [this] {
        for (const auto& entry : std::filesystem::directory_iterator(shapeFolder(m_design))) {
            setHoursOld(entry.path());
        }
    };
    {
        ShapeStore shapes(shapeFolder(m_design));
        saveDesign(importOf(3), m_design, shapes);
        saveDesign(importOf(1), m_design, shapes);
    }
    for (const bool known : {false, true}) {
        SCOPED_TRACE(known ? "known shapes" : "shapes on disk");
        ShapeStore shapes(shapeFolder(m_design));
        const Document doc = importOf(4);
        if (known) {
            shapes.put(std::get<ImportFeature>(doc.features().front().data).parts[2].shape);
        }
        makeOld();
        observeWrites([this](WriteStep step, const std::filesystem::path& file) {
            if (step == WriteStep::Forced && file == m_design) {
                pruneShapes(m_design);
            }
        });
        saveDesign(doc, m_design, shapes);
        observeWrites({});
        ShapeStore reopened(shapeFolder(m_design));
        EXPECT_NO_THROW(loadDesign(m_design, reopened)) << "Another window took the shapes of a save";
        saveDesign(importOf(1), m_design, shapes);
    }
}

TEST_F(ShapeStoreTest, PruningKeepsShapesVersionsUse)
{
    ShapeStore shapes(shapeFolder(m_design));
    Document doc = importOf(2);
    saveDesign(doc, m_design, shapes);
    const std::set<std::string> first = peekDesign(m_design).shapes;

    archiveVersion(m_design);
    doc.remove(doc.features().front().id);
    doc.add(ImportFeature{"other.step", {{"Pin", geometry::makeCylinder(gp_Pnt(), 2.0, 10.0), std::nullopt}}});
    saveDesign(doc, m_design, shapes);
    std::filesystem::path orphan = shapeFolder(m_design) / "0000000000000000-0.brep";
    writeFileAtomically(orphan, "unused");
    setHoursOld(orphan);

    std::filesystem::path rest = m_design;
    rest += ".1234.saving";
    writeFileAtomically(rest, "left by a crash");
    pruneShapes(m_design);
    EXPECT_TRUE(std::filesystem::exists(rest)) << "Another window may still write it";
    setHoursOld(rest);

    pruneShapes(m_design);
    EXPECT_FALSE(std::filesystem::exists(rest));
    EXPECT_FALSE(std::filesystem::exists(orphan));
    EXPECT_EQ(fileCount(shapeFolder(m_design)), 3u);
    ShapeStore reopened(shapeFolder(m_design));
    for (const std::string& key : first) {
        EXPECT_NO_THROW(reopened.get(key));
    }

    std::filesystem::remove_all(historyFolder(m_design));
    pruneShapes(m_design);
    EXPECT_EQ(fileCount(shapeFolder(m_design)), 3u) << "Shapes went before another window could name them";
    for (const auto& entry : std::filesystem::directory_iterator(shapeFolder(m_design))) {
        setHoursOld(entry.path());
    }
    pruneShapes(m_design);
    EXPECT_EQ(fileCount(shapeFolder(m_design)), 1u);
}

TEST_F(ShapeStoreTest, PruningKeepsShapesOfOtherDesignsInTheFolder)
{
    ShapeStore shapes(shapeFolder(m_design));
    const std::filesystem::path copy = m_folder / "assembly-LAPTOP.K137";
    saveDesign(importOf(2), copy, shapes);
    saveDesign(importOf(1), m_design, shapes);
    const std::filesystem::path orphan = shapeFolder(m_design) / "0000000000000000-0.brep";
    writeFileAtomically(orphan, "unused");
    setHoursOld(orphan);
    const std::filesystem::path unreadable = m_folder / "newer.k137";
    writeFileAtomically(unreadable, "not a design");

    pruneShapes(m_design);
    EXPECT_TRUE(std::filesystem::exists(orphan)) << "A design that can't be read may use any shape";

    std::filesystem::remove(unreadable);
    pruneShapes(m_design);
    EXPECT_FALSE(std::filesystem::exists(orphan));
    ShapeStore reopened(shapeFolder(m_design));
    EXPECT_NEAR(totalVolume(recompute(loadDesign(copy, reopened))), 2000.0, 1e-6);
}

TEST_F(ShapeStoreTest, VersionsAndShapesSurviveNamesWithAnyLetters)
{
    const std::filesystem::path name = u8"d\u0117\u017e\u0117-\u90e8\u54c1";
    m_design = m_folder / name / name;
    m_design += kDesignExtension;
    std::filesystem::create_directories(m_design.parent_path());
    std::filesystem::create_directories(historyFolder(m_design));
    writeFileAtomically(historyFolder(m_design) / m_design.filename(), "not a version");

    ShapeStore shapes(shapeFolder(m_design));
    for (int count = 1; count <= 3; ++count) {
        archiveVersion(m_design);
        saveDesign(importOf(count), m_design, shapes);
    }
    const std::filesystem::path orphan = shapeFolder(m_design) / "0000000000000000-0.brep";
    writeFileAtomically(orphan, "unused");
    setHoursOld(orphan);
    const std::filesystem::path named = shapeFolder(m_design) / (name.native() + orphan.extension().native());
    writeFileAtomically(named, "unused");
    setHoursOld(named);

    pruneShapes(m_design);
    EXPECT_FALSE(std::filesystem::exists(orphan));
    EXPECT_EQ(fileCount(shapeFolder(m_design)), 3u);
    const std::vector<Version> found = versions(m_design);
    ASSERT_EQ(found.size(), 2u);
    ShapeStore reopened(shapeFolder(m_design));
    EXPECT_NEAR(totalVolume(recompute(loadDesign(m_design, reopened))), 3000.0, 1e-6);
    EXPECT_NEAR(totalVolume(recompute(loadDesign(found[0].path, reopened))), 2000.0, 1e-6);
    EXPECT_NEAR(totalVolume(recompute(loadDesign(found[1].path, reopened))), 1000.0, 1e-6);
}

std::uintmax_t folderSize(const std::filesystem::path& folder)
{
    std::uintmax_t size = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        size += entry.is_regular_file() ? entry.file_size() : 0;
    }
    return size;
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

    ShapeStore shapes(shapeFolder(m_design));
    start = Clock::now();
    saveDesign(doc, m_design, shapes);
    std::cout << "first save " << seconds(start) << " s, design " << std::filesystem::file_size(m_design)
              << " bytes, shapes " << folderSize(shapeFolder(m_design)) << " bytes\n";

    doc.find(doc.features().front().id)->name = "Renamed";
    start = Clock::now();
    saveDesign(doc, m_design, shapes);
    std::cout << "second save " << seconds(start) << " s\n";

    start = Clock::now();
    Document copy = doc;
    std::cout << "document copy " << seconds(start) << " s\n";

    ShapeStore fresh(shapeFolder(m_design));
    start = Clock::now();
    const Document loaded = loadDesign(m_design, fresh);
    std::cout << "load " << seconds(start) << " s\n";
    EXPECT_EQ(std::get<ImportFeature>(loaded.features().front().data).parts.size(), parts);
    EXPECT_EQ(copy.features().size(), doc.features().size());
}

} // namespace
