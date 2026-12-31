// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/session/design_load.h"
#include "app/session/design_loader.h"
#include "core/document.h"
#include "core/serialization.h"
#include "core/shape_store.h"
#include "geometry/shapes.h"
#include "snapshot/body.h"

#include <gtest/gtest.h>

#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include <QCoreApplication>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <thread>
#include <utility>

using namespace kalve137;
using app::DesignLoader;
using app::LoadedDesign;
using app::LoadProgress;

namespace {

constexpr int kWaitMs = 10000;
constexpr int kTickMs = 5;
constexpr int kLateResultMs = 200;
constexpr int kMinTicks = 10;
constexpr double kFractionTolerance = 1e-9;
constexpr int kPostsPerSize = 60;
constexpr int kSizes = 10;
constexpr double kMidMeshing = 0.6;
constexpr double kTooSmallToMesh = 1e-5;
constexpr auto kSlowJob = std::chrono::milliseconds(300);
constexpr auto kPoll = std::chrono::milliseconds(1);

std::filesystem::path sample()
{
    return std::filesystem::path(KALVE137_SOURCE_DIR) / "assets" / "samples" / "dodecahedron.k137";
}

std::unique_ptr<LoadedDesign> named(const std::filesystem::path& path)
{
    auto design = std::make_unique<LoadedDesign>();
    design->path = path;
    return design;
}

void waitUntilStopped(const LoadProgress& progress)
{
    while (!progress.stopped()) {
        std::this_thread::sleep_for(kPoll);
    }
}

TopoDS_Shape posts(int count)
{
    TopoDS_Compound all;
    BRep_Builder builder;
    builder.MakeCompound(all);
    for (int i = 0; i < count; ++i) {
        const int row = i / 20;
        const int column = i % 20;
        builder.Add(all, geometry::makeCylinder(gp_Pnt(4.0 * column, 4.0 * row, 0.0), 1.5, 5.0));
    }
    return all;
}

core::Document slowToMesh()
{
    core::ImportFeature import{"posts.step", {}};
    for (int size = 1; size <= kSizes; ++size) {
        import.parts.push_back({"Posts", posts(kPostsPerSize * size), {}, {}, {}});
    }
    core::Document document;
    document.add(std::move(import));
    return document;
}

void expectSameMeshes(LoadedDesign& design, LoadedDesign& whole)
{
    const snapshot::Scene scene = design.snapshots.scene(design.model);
    const snapshot::Scene expected = whole.snapshots.scene(whole.model);
    ASSERT_EQ(scene.bodies.size(), expected.bodies.size());
    for (std::size_t i = 0; i < scene.bodies.size(); ++i) {
        const snapshot::Mesh& mesh = *scene.bodies[i]->mesh;
        EXPECT_FALSE(mesh.triangles.empty());
        EXPECT_EQ(mesh.triangles.size(), expected.bodies[i]->mesh->triangles.size());
        EXPECT_EQ(mesh.faceDeflections, expected.bodies[i]->mesh->faceDeflections);
        EXPECT_EQ(mesh.edges, expected.bodies[i]->mesh->edges);
    }
}

std::filesystem::path loadedPath(const QSignalSpy& spy)
{
    return spy.at(0).at(0).value<std::shared_ptr<LoadedDesign>>()->path;
}

} // namespace

TEST(DesignLoader, LoadsOnAWorkerWhileTheEventLoopKeepsRunning)
{
    DesignLoader loader;
    QSignalSpy loaded(&loader, &DesignLoader::loaded);
    QSignalSpy failed(&loader, &DesignLoader::failed);
    std::atomic<std::thread::id> worker;
    int ticks = 0;
    QTimer tick;
    QObject::connect(&tick, &QTimer::timeout, [&ticks] { ++ticks; });
    tick.start(kTickMs);

    loader.start([&worker](LoadProgress&) {
        worker = std::this_thread::get_id();
        std::this_thread::sleep_for(kSlowJob);
        return named("slow.k137");
    });
    EXPECT_TRUE(loader.isBusy());
    ASSERT_TRUE(loaded.wait(kWaitMs));

    EXPECT_NE(worker.load(), std::this_thread::get_id());
    EXPECT_GT(ticks, kMinTicks) << "The event loop stalled while the worker ran";
    EXPECT_EQ(loadedPath(loaded), "slow.k137");
    EXPECT_TRUE(failed.isEmpty());
    EXPECT_FALSE(loader.isBusy());
}

TEST(DesignLoader, ANewerStartSupersedesTheRunningOne)
{
    DesignLoader loader;
    QSignalSpy loaded(&loader, &DesignLoader::loaded);
    QSignalSpy failed(&loader, &DesignLoader::failed);
    std::atomic<bool> firstStopped = false;

    loader.start([&firstStopped](LoadProgress& progress) {
        waitUntilStopped(progress);
        firstStopped = true;
        return named("first.k137");
    });
    loader.start([](LoadProgress&) { return named("second.k137"); });
    ASSERT_TRUE(loaded.wait(kWaitMs));
    QTest::qWait(kLateResultMs);

    EXPECT_TRUE(firstStopped);
    ASSERT_EQ(loaded.size(), 1);
    EXPECT_EQ(loadedPath(loaded), "second.k137");
    EXPECT_TRUE(failed.isEmpty());
}

TEST(DesignLoader, CancelDropsTheResult)
{
    DesignLoader loader;
    QSignalSpy loaded(&loader, &DesignLoader::loaded);
    QSignalSpy failed(&loader, &DesignLoader::failed);
    std::atomic<bool> returned = false;

    loader.start([&returned](LoadProgress& progress) {
        waitUntilStopped(progress);
        returned = true;
        return named("dropped.k137");
    });
    EXPECT_TRUE(loader.cancel());
    EXPECT_FALSE(loader.isBusy());
    EXPECT_FALSE(loader.cancel());
    ASSERT_TRUE(QTest::qWaitFor([&returned] { return returned.load(); }, kWaitMs));
    QTest::qWait(kLateResultMs);

    EXPECT_TRUE(loaded.isEmpty());
    EXPECT_TRUE(failed.isEmpty());
}

TEST(DesignLoader, AFailureReportsItsMessage)
{
    DesignLoader loader;
    QSignalSpy loaded(&loader, &DesignLoader::loaded);
    QSignalSpy failed(&loader, &DesignLoader::failed);

    loader.start([](LoadProgress&) -> std::unique_ptr<LoadedDesign> { throw std::runtime_error("Broken file"); });
    ASSERT_TRUE(failed.wait(kWaitMs));

    EXPECT_EQ(failed.at(0).at(0).toString(), QStringLiteral("Broken file"));
    EXPECT_TRUE(loaded.isEmpty());
    EXPECT_FALSE(loader.isBusy());
}

TEST(DesignLoader, DestructionStopsAndJoinsTheWorker)
{
    std::atomic<bool> returned = false;
    {
        DesignLoader loader;
        loader.start([&returned](LoadProgress& progress) {
            waitUntilStopped(progress);
            returned = true;
            return named("abandoned.k137");
        });
    }
    EXPECT_TRUE(returned);
    QCoreApplication::processEvents();
}

TEST(DesignLoad, PreparesEveryBodyWithItsMeshAndBounds)
{
    LoadProgress progress;
    std::unique_ptr<LoadedDesign> design = app::readDesign(sample(), progress);
    app::prepareDesign(*design, progress);

    ASSERT_FALSE(design->model.bodies.empty());
    const snapshot::Scene scene = design->snapshots.scene(design->model);
    ASSERT_EQ(scene.bodies.size(), design->model.bodies.size());
    for (const std::shared_ptr<const snapshot::Body>& body : scene.bodies) {
        ASSERT_NE(body->mesh, nullptr);
        EXPECT_FALSE(body->mesh->vertices.empty());
    }
    EXPECT_FALSE(design->bounds.IsVoid());
    EXPECT_NEAR(progress.fraction(), 1.0, kFractionTolerance);
}

TEST(DesignLoad, AStoppedPrepareThrowsCanceled)
{
    LoadProgress progress;
    std::unique_ptr<LoadedDesign> design = app::readDesign(sample(), progress);
    progress.stop();
    EXPECT_THROW(app::prepareDesign(*design, progress), app::LoadCanceled);
}

TEST(DesignLoad, ReopeningAfterACancelDuringMeshingMeshesEveryBody)
{
    const QTemporaryDir folder;
    const std::filesystem::path file = std::filesystem::path(folder.path().toStdU16String()) / "posts.k137";
    core::ShapeStore shapes(core::shapeFolder(file));
    core::saveDesign(slowToMesh(), file, shapes);
    const auto read = [&file](LoadProgress& progress) { return app::readDesign(file, progress); };
    LoadProgress unstopped;
    const std::unique_ptr<LoadedDesign> whole = read(unstopped);
    app::prepareDesign(*whole, unstopped);

    core::Document kept;
    std::atomic<bool> canceled = false;
    DesignLoader loader;
    QSignalSpy loaded(&loader, &DesignLoader::loaded);
    QSignalSpy failed(&loader, &DesignLoader::failed);
    loader.start([&](LoadProgress& progress) {
        std::unique_ptr<LoadedDesign> design = read(progress);
        kept = design->document;
        try {
            app::prepareDesign(*design, progress);
        } catch (const app::LoadCanceled&) {
            canceled = true;
            throw;
        }
        return design;
    });
    while (loader.progress() < kMidMeshing) {
        std::this_thread::sleep_for(kPoll);
    }
    loader.cancel();
    ASSERT_TRUE(QTest::qWaitFor([&canceled] { return canceled.load(); }, kWaitMs)) << "Meshing ended before the cancel";
    QTest::qWait(kLateResultMs);
    EXPECT_TRUE(loaded.isEmpty());
    EXPECT_TRUE(failed.isEmpty());

    for (const bool sameShapes : {false, true}) {
        SCOPED_TRACE(sameShapes ? "shapes of the canceled load" : "file");
        LoadProgress progress;
        std::unique_ptr<LoadedDesign> again = read(progress);
        if (sameShapes) {
            again->document = kept;
        }
        app::prepareDesign(*again, progress);
        expectSameMeshes(*again, *whole);
    }
}

TEST(DesignLoad, ABodyThatFailsToMeshStopsTheOthersAndIsReported)
{
    core::Document document = slowToMesh();
    const double side = kTooSmallToMesh;
    document.add(core::ImportFeature{"speck.step", {{"Speck", geometry::makeBox(side, side, side), {}, {}, {}}}});
    std::atomic<bool> stopped = false;
    DesignLoader loader;
    QSignalSpy loaded(&loader, &DesignLoader::loaded);
    QSignalSpy failed(&loader, &DesignLoader::failed);
    loader.start([&](LoadProgress& progress) {
        auto design = std::make_unique<LoadedDesign>();
        design->document = document;
        try {
            app::prepareDesign(*design, progress);
        } catch (...) {
            stopped = progress.stopped();
            throw;
        }
        return design;
    });
    ASSERT_TRUE(failed.wait(kWaitMs));
    EXPECT_TRUE(stopped);
    EXPECT_TRUE(failed.at(0).at(0).toString().contains(QStringLiteral("invalid parameter value")))
        << failed.at(0).at(0).toString().toStdString();
    EXPECT_TRUE(loaded.isEmpty());
}

TEST(DesignLoad, AMissingFileThrows)
{
    LoadProgress progress;
    EXPECT_ANY_THROW(app::readDesign("missing.k137", progress));
}
