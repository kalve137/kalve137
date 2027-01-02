// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/design_file.h"
#include "core/document.h"
#include "core/files.h"
#include "core/recompute.h"
#include "core/serialization.h"
#include "core/shape_store.h"
#include "geometry/shapes.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace kalve137;
using namespace kalve137::core;

const std::filesystem::path kFixture =
    std::filesystem::path(KALVE137_SOURCE_DIR) / "tests" / "core" / "fixtures" / "two-imports.k137";
constexpr double kBoxVolume = 6000.0;
constexpr double kPinHeight = 10.0;
constexpr const char* kKeyOfNothing = "cbf29ce484222325-0";
constexpr const char* kDamaged = "The design file is damaged";

ImportFeature boxImport()
{
    const TopoDS_Shape box = geometry::makeBox(10.0, 20.0, 30.0);
    geometry::FaceColors faces = geometry::FaceColors::fromIndices(box, {{2, {1.0, 0.5, 0.0}}});
    return {"box.step", {{"Box", box, geometry::Color{0.1, 0.2, 0.3}, faces, {"Frame", "Left"}}}};
}

ImportFeature pinImport()
{
    ImportFeature pins{"pins.step", {}};
    for (const double radius : {1.0, 2.0, 3.0}) {
        pins.parts.push_back(
            {"Pin " + std::to_string(pins.parts.size()), geometry::makeCylinder(gp_Pnt(), radius, kPinHeight)});
    }
    return pins;
}

Document twoImports()
{
    Document doc;
    doc.add(boxImport());
    doc.add(pinImport());
    return doc;
}

const std::vector<geometry::StepPart>& partsOf(const Document& doc, std::size_t index)
{
    return std::get<ImportFeature>(doc.features().at(index).data).parts;
}

bool lacksShapes(const Document& doc, std::size_t index)
{
    return std::ranges::any_of(partsOf(doc, index), [](const auto& part) { return part.shape.IsNull(); });
}

std::string bytesOfFrame(std::uint8_t windowExponent, std::uint64_t size, std::string_view block)
{
    std::string frame = "\x28\xB5\x2F\xFD\xC0";
    frame += static_cast<char>(windowExponent << 3U);
    for (int i = 0; i < 8; ++i) {
        frame += static_cast<char>(size >> (8 * i) & 0xFFU);
    }
    return frame.append(block);
}

std::string blockHeader(std::uint32_t size, std::uint32_t type)
{
    const std::uint32_t header = size << 3U | type << 1U | 1U;
    return {static_cast<char>(header & 0xFFU), static_cast<char>(header >> 8U & 0xFFU),
            static_cast<char>(header >> 16U & 0xFFU)};
}

class DesignFileTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        m_folder = std::filesystem::temp_directory_path() / "kalve137-design-file-test" /
                   ::testing::UnitTest::GetInstance()->current_test_info()->name();
        std::filesystem::remove_all(m_folder);
        std::filesystem::create_directories(m_folder);
        m_design = m_folder / u8"d\u0117\u017e\u0117-\u90e8\u54c1.k137";
    }

    void TearDown() override { std::filesystem::remove_all(m_folder); }

    std::string saved(const Document& doc, ShapeStore& shapes) const
    {
        saveDesign(doc, m_design, shapes);
        return readFile(m_design);
    }

    std::string saved(const Document& doc) const
    {
        ShapeStore shapes;
        return saved(doc, shapes);
    }

    Document loaded(const std::string& bytes) const
    {
        writeFileAtomically(m_design, bytes);
        ShapeStore shapes;
        return loadDesign(m_design, shapes);
    }

    std::string refusal(const std::string& bytes) const
    {
        try {
            loaded(bytes);
        } catch (const std::runtime_error& error) {
            return error.what();
        }
        return "opened";
    }

    std::filesystem::path m_folder;
    std::filesystem::path m_design;
};

TEST_F(DesignFileTest, BothFormsGiveTheSameDocument)
{
    const Document doc = twoImports();
    ShapeStore plain;
    const std::string text = toJson(doc, plain);
    EXPECT_TRUE(saved(doc).starts_with("PK"));
    EXPECT_EQ(std::ranges::distance(std::filesystem::directory_iterator(m_folder)), 1);
    ShapeStore shapes;
    const Document fromOneFile = loadDesign(m_design, shapes);
    EXPECT_EQ(toJson(fromOneFile, shapes), text);
    EXPECT_EQ(peekDesign(m_design).features, 2U);
    EXPECT_EQ(peekDesign(m_design).shapes.size(), 4U);

    ShapeStore folder(shapeFolder(m_design));
    saveDesign(doc, m_design, folder);
    EXPECT_EQ(readFile(m_design), text);
    ShapeStore reopened(shapeFolder(m_design));
    EXPECT_EQ(toJson(loadDesign(m_design, reopened), reopened), text);
}

TEST_F(DesignFileTest, OnlyADesignWithImportsIsPacked)
{
    ShapeStore shapes;
    Document doc = twoImports();
    const Document before = doc;
    const std::string packed = saved(doc, shapes);
    doc.remove(doc.features().back().id);
    doc.remove(doc.features().back().id);
    EXPECT_EQ(saved(doc, shapes), toJson(doc, shapes));
    EXPECT_EQ(saved(before, shapes), packed) << "The shapes of an undone removal are not the same";
}

TEST_F(DesignFileTest, TheSameDesignGivesTheSameBytes)
{
    EXPECT_EQ(saved(twoImports()), saved(twoImports()));
}

TEST_F(DesignFileTest, ALaterSaveKeepsTheBlocksItHas)
{
    Document doc = twoImports();
    const std::vector<std::string> first = fromFileBytes(saved(doc)).blocks;
    ASSERT_EQ(first.size(), 2U);

    ShapeStore shapes;
    doc = loadDesign(m_design, shapes);
    doc.add(ImportFeature{"more.step",
                          {{"Known", partsOf(doc, 0).front().shape}, {"New", geometry::makeBox(1.0, 1.0, 1.0)}}});
    const DesignFile second = fromFileBytes(saved(doc, shapes));
    EXPECT_EQ(shapes.writes(), 1U) << "Known shapes are packed again";
    ASSERT_EQ(second.blocks.size(), 3U);
    EXPECT_EQ(second.blocks[0], first[0]);
    EXPECT_EQ(second.blocks[1], first[1]);
    EXPECT_EQ(nlohmann::json::parse(second.text)["shape_blocks"][2].size(), 1U);

    std::get<ImportFeature>(doc.find(doc.features()[1].id)->data).parts.pop_back();
    const DesignFile third = fromFileBytes(saved(doc, shapes));
    ASSERT_EQ(third.blocks.size(), 3U);
    EXPECT_EQ(third.blocks[0], first[0]);
    EXPECT_EQ(nlohmann::json::parse(third.text)["shape_blocks"][1].size(), 2U);
    const Document reopened = loaded(readFile(m_design));
    EXPECT_FALSE(lacksShapes(reopened, 0) || lacksShapes(reopened, 1) || lacksShapes(reopened, 2));
}

TEST_F(DesignFileTest, DamageIsRefusedOrCostsOnlyTheImportItHits)
{
    constexpr std::size_t kCuts = 40;
    const std::string intact = saved(twoImports());
    for (std::size_t length = 0; length < intact.size(); length += intact.size() / kCuts) {
        EXPECT_NE(refusal(intact.substr(0, length)), "opened") << length << " bytes";
    }
    ShapeStore names;
    const std::string expected = toJson(twoImports(), names);
    std::size_t withoutShapes = 0;
    for (std::size_t i = 0; i < intact.size(); i += 17) {
        std::string changed = intact;
        changed[i] = static_cast<char>(changed[i] ^ 0x10);
        try {
            const Document doc = loaded(changed);
            ShapeStore shapes;
            const bool hit = lacksShapes(doc, 0) || lacksShapes(doc, 1);
            EXPECT_FALSE(lacksShapes(doc, 0) && lacksShapes(doc, 1)) << "Byte " << i << " cost both imports";
            EXPECT_EQ(toJson(doc, shapes) == expected, !hit) << "Byte " << i;
            withoutShapes += hit ? 1 : 0;
        } catch (const std::runtime_error& error) {
            EXPECT_STREQ(error.what(), kDamaged) << "Byte " << i;
        }
    }
    EXPECT_GT(withoutShapes, 0U);
}

TEST_F(DesignFileTest, AnImportWithoutItsShapesFailsAloneAndStaysWhenSaved)
{
    saved(twoImports());
    const DesignFile file = fromFileBytes(readFile(m_design));
    const std::string withoutFirst = toFileBytes(file.text, {{{}, "not a block"}, {{}, file.blocks[1]}});
    const std::string withoutSecond = toFileBytes(file.text, {{{}, file.blocks[0]}});
    nlohmann::json wrong = nlohmann::json::parse(file.text);
    std::swap(wrong["shape_blocks"][1][0], wrong["shape_blocks"][1][1]);
    const std::string withWrongKeys = toFileBytes(wrong.dump(), {{{}, file.blocks[0]}, {{}, file.blocks[1]}});
    nlohmann::json unreadable = nlohmann::json::parse(file.text);
    unreadable["shape_blocks"][0].push_back(kKeyOfNothing);
    unreadable["features"][0]["data"]["parts"][0]["shape"] = kKeyOfNothing;
    const std::string withUnreadableFirst =
        toFileBytes(unreadable.dump(), {{{}, file.blocks[0]}, {{}, file.blocks[1]}});
    for (const auto& [bytes, damaged] : {std::pair{withoutFirst, 0U}, std::pair{withoutSecond, 1U},
                                         std::pair{withWrongKeys, 1U}, std::pair{withUnreadableFirst, 0U}}) {
        SCOPED_TRACE(damaged);
        writeFileAtomically(m_design, bytes);
        ShapeStore shapes;
        Document doc = loadDesign(m_design, shapes);
        for (int pass = 0; pass < 2; ++pass) {
            const Model model = recompute(doc);
            EXPECT_EQ(model.status.at(doc.features()[damaged].id).message, "The imported shape is missing");
            EXPECT_EQ(model.status.at(doc.features()[1 - damaged].id).health, FeatureHealth::Ok);
            EXPECT_EQ(partsOf(doc, 0).front().name, "Box");
            EXPECT_EQ(partsOf(doc, 1).size(), 3U);
            saveDesign(doc, m_design, shapes);
            ShapeStore fresh;
            doc = loadDesign(m_design, fresh);
        }
    }

    ShapeStore shapes;
    EXPECT_THROW(fromJson(toJson(twoImports(), shapes), *std::make_unique<ShapeStore>()), std::runtime_error);
}

TEST_F(DesignFileTest, RefusesRepeatedNamesAndFalseSizes)
{
    constexpr std::string_view kDirectoryEntry = "PK\x01\x02";
    constexpr std::size_t kUnpackedSize = 24;
    const std::string intact = saved(twoImports());
    std::string repeated = intact;
    for (std::size_t at = 0; (at = repeated.find("shapes/2.zst", at)) != std::string::npos;) {
        repeated.replace(at, 12, "shapes/1.zst");
    }
    EXPECT_EQ(refusal(repeated), kDamaged);

    for (const std::string size : {"\xFF\xFF\xFF\x7F", "\x01"}) {
        std::string lying = intact;
        lying.replace(lying.find(kDirectoryEntry) + kUnpackedSize, size.size(), size);
        EXPECT_EQ(refusal(lying), kDamaged);
    }
    EXPECT_EQ(refusal("PK"), kDamaged);
}

TEST(DesignFile, BlocksPastALimitAreRefused)
{
    constexpr std::uint8_t kWindow64 = 16;
    const std::string hello = blockHeader(5, 0) + "hello";
    EXPECT_EQ(unpackBlock(bytesOfFrame(kWindow64, 5, hello), 5), "hello");
    EXPECT_THROW(unpackBlock(bytesOfFrame(kWindow64 + 1, 5, hello), 5), std::runtime_error) << "A window of 128 MB";
    EXPECT_THROW(unpackBlock(bytesOfFrame(kWindow64, 5, hello), 6), std::runtime_error);
    EXPECT_THROW(unpackBlock(bytesOfFrame(kWindow64, 6, hello), 6), std::runtime_error);
    EXPECT_THROW(unpackBlock("", 0), std::runtime_error);

    EXPECT_EQ(unpackBlock(bytesOfFrame(kWindow64, 10'000, blockHeader(10'000, 1) + "a"), 10'000),
              std::string(10'000, 'a'));
    EXPECT_THROW(unpackBlock(bytesOfFrame(kWindow64, 100'000, blockHeader(100'000, 1) + "a"), 100'000),
                 std::runtime_error);
    const std::uint64_t tooMuch = kMostUnpackedBytes + 1;
    const std::string large = bytesOfFrame(kWindow64, tooMuch, std::string(tooMuch / kMostUnpackedPerPackedByte, 'a'));
    EXPECT_THROW(unpackBlock(large, tooMuch), std::runtime_error);

    const std::string even(8'000'000, 'a');
    EXPECT_EQ(unpackBlock(packBlock(even), even.size()), even) << "A block Kalve writes is past its own limit";
}

TEST(DesignFile, BlocksTogetherStayUnderTheLimit)
{
    const std::string half = "0000000000000000-77359400";
    std::vector<ShapeBlock> blocks = {{{half, half, half}, "packed"}, {{"no size"}, "packed"}, {{""}, "packed"}};
    EXPECT_TRUE(unpackIntact(blocks).empty());
}

TEST_F(DesignFileTest, FixtureWithImportsLoadsAndSavesAsItIs)
{
    if (const char* update = std::getenv("KALVE137_UPDATE_SAMPLES"); update != nullptr && std::string(update) == "1") {
        writeFileAtomically(kFixture, saved(twoImports()));
    }
    ShapeStore shapes;
    const Document doc = loadDesign(kFixture, shapes);
    const Model model = recompute(doc);
    ASSERT_EQ(model.bodies.size(), 4U);
    EXPECT_NEAR(geometry::volume(model.bodies.front().shape), kBoxVolume, 1e-6);
    EXPECT_EQ(partsOf(doc, 0).front().path, (std::vector<std::string>{"Frame", "Left"}));
    const DesignFile fixture = fromFileBytes(readFile(kFixture));
    const DesignFile again = fromFileBytes(saved(doc, shapes));
    EXPECT_EQ(again.text, fixture.text) << "Run with KALVE137_UPDATE_SAMPLES=1 to refresh it";
    EXPECT_EQ(again.blocks, fixture.blocks);
}

} // namespace
