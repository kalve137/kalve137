// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/session/step_import.h"
#include "app/shell/batch_import.h"

#include "geometry/exchange.h"
#include "geometry/meshing.h"
#include "geometry/shapes.h"

#include <gtest/gtest.h>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <BRepTools.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace {

using kalve137::geometry::makeBox;
using kalve137::geometry::makeCylinder;
using kalve137::geometry::StepPart;

QJsonObject readResult(const std::filesystem::path& work)
{
    QFile file(QString::fromStdU16String((work / "result.json").u16string()));
    EXPECT_TRUE(file.open(QIODevice::ReadOnly));
    return QJsonDocument::fromJson(file.readAll()).object();
}

TEST(StepImport, MeshesPartsAtTheDisplayDeflection)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-import-mesh";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    kalve137::geometry::writeStep({{"Pin", makeCylinder(gp_Pnt(0.0, 0.0, 0.0), 5.0, 10.0), std::nullopt}},
                                  folder / "pin.step");

    std::vector<double> reported;
    const kalve137::app::ImportedStep imported =
        kalve137::app::readStepForImport(folder / "pin.step", [&](double done) {
            reported.push_back(done);
            return true;
        });

    ASSERT_EQ(imported.parts.size(), 1U);
    const TopoDS_Shape& shape = imported.parts.front().shape;
    EXPECT_TRUE(BRepTools::Triangulation(shape, kalve137::geometry::displayDeflection(shape)));
    ASSERT_EQ(imported.meshes.size(), 1U);
    EXPECT_EQ(imported.meshes.front()->faceCount, 3U);
    EXPECT_FALSE(imported.meshes.front()->triangles.empty());
    ASSERT_FALSE(reported.empty());
    EXPECT_TRUE(std::ranges::is_sorted(reported));
    std::filesystem::remove_all(folder);
}

TEST(StepImport, StopsWhenCanceled)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-import-cancel";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    kalve137::geometry::writeStep({{"Box", makeBox(10.0, 10.0, 10.0), std::nullopt}}, folder / "box.step");

    EXPECT_THROW(kalve137::app::readStepForImport(folder / "box.step", [](double) { return false; }),
                 kalve137::geometry::ImportCanceled);
    std::filesystem::remove_all(folder);
}

TEST(BatchImport, MeasuresOneFileEndToEnd)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-batch-import";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const std::vector<std::string> rig{"Rig"};
    kalve137::geometry::writeStep(
        {{"Base", makeBox(10.0, 10.0, 10.0), kalve137::geometry::Color{1.0, 0.0, 0.0}, {}, rig},
         {"Pin", makeCylinder(gp_Pnt(50.0, 0.0, 0.0), 5.0, 10.0), std::nullopt, {}, rig},
         {"Skin", TopExp_Explorer(makeBox(5.0, 5.0, 5.0), TopAbs_SHELL).Current(), std::nullopt, {}, rig}},
        folder / "rig.step");

    EXPECT_EQ(kalve137::app::runImportOne(folder / "rig.step", folder / "work"), 0);
    const QJsonObject result = readResult(folder / "work");
    EXPECT_EQ(result.value("status").toString(), "ok");
    EXPECT_EQ(result.value("parts").toInt(), 3);
    EXPECT_EQ(result.value("solids").toInt(), 2);
    EXPECT_EQ(result.value("faces").toInt(), 15);
    for (const char* column : {"surface_bodies", "reopen_surface_bodies", "roundtrip_surface_bodies"}) {
        EXPECT_EQ(result.value(column).toInt(-1), 1) << column;
    }
    EXPECT_EQ(result.value("components").toInt(), 1);
    EXPECT_EQ(result.value("colored").toInt(), 1);
    EXPECT_EQ(result.value("failed").toInt(), 0);
    EXPECT_EQ(result.value("reopen_solids").toInt(), 2);
    EXPECT_EQ(result.value("roundtrip").toString(), "same");
    EXPECT_GT(result.value("saved_kb").toDouble(), 0.0);
    EXPECT_NEAR(result.value("min_x").toDouble(), 0.0, 1e-6);
    EXPECT_NEAR(result.value("max_x").toDouble(), 55.0, 1e-6);
    EXPECT_NEAR(result.value("max_z").toDouble(), 10.0, 1e-6);
    EXPECT_GT(result.value("peak_mb").toDouble(), 0.0);
    std::filesystem::remove_all(folder);
}

TEST(BatchImport, AFileWithoutASolidIsNotOk)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-batch-import-skin";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    kalve137::geometry::writeStep(
        {{"Skin", TopExp_Explorer(makeBox(5.0, 5.0, 5.0), TopAbs_SHELL).Current(), std::nullopt}},
        folder / "skin.step");

    EXPECT_EQ(kalve137::app::runImportOne(folder / "skin.step", folder / "work"), 1);
    const QJsonObject result = readResult(folder / "work");
    EXPECT_EQ(result.value("status").toString(), "no solid");
    EXPECT_EQ(result.value("solids").toInt(-1), 0);
    EXPECT_EQ(result.value("surface_bodies").toInt(), 1);
    std::filesystem::remove_all(folder);
}

TEST(BatchImport, RecordsTheStageThatFailed)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-batch-import-broken";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    {
        std::ofstream broken(folder / "broken.step");
        broken << "not a step file\n";
    }

    EXPECT_EQ(kalve137::app::runImportOne(folder / "broken.step", folder / "work"), 1);
    const QJsonObject result = readResult(folder / "work");
    EXPECT_EQ(result.value("status").toString(), "failed");
    EXPECT_EQ(result.value("stage").toString(), "read");
    EXPECT_FALSE(result.value("error").toString().isEmpty());
    std::filesystem::remove_all(folder);
}

} // namespace
