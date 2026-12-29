// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/shape_lock.h"

#include "geometry/body_mesh.h"
#include "geometry/exchange.h"
#include "geometry/meshing.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"

#include <gtest/gtest.h>

#include <BRepTools.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace kalve137::geometry {
namespace {

using namespace std::chrono_literals;

constexpr auto kBlocked = 50ms;
constexpr auto kFinishes = 30s;
constexpr int kWrites = 60;

TopoDS_Shape drilledPlate()
{
    TopoDS_Shape plate = makeBox(80.0, 80.0, 10.0);
    for (int x = 0; x < 4; ++x) {
        for (int y = 0; y < 4; ++y) {
            plate = cut(plate, makeCylinder(gp_Pnt(10.0 + 20.0 * x, 10.0 + 20.0 * y, -1.0), 5.0, 12.0));
        }
    }
    return plate;
}

int count(const TopoDS_Shape& shape, TopAbs_ShapeEnum kind)
{
    int found = 0;
    for (TopExp_Explorer it(shape, kind); it.More(); it.Next()) {
        ++found;
    }
    return found;
}

void expectSameShape(const TopoDS_Shape& read, const TopoDS_Shape& written)
{
    EXPECT_EQ(count(read, TopAbs_FACE), count(written, TopAbs_FACE));
    EXPECT_EQ(count(read, TopAbs_EDGE), count(written, TopAbs_EDGE));
    EXPECT_EQ(count(read, TopAbs_VERTEX), count(written, TopAbs_VERTEX));
    EXPECT_NEAR(volume(read), volume(written), 1e-6);
}

TEST(ShapeLock, WriteWaitsWhileAShapeChanges)
{
    const TopoDS_Shape plate = drilledPlate();
    std::optional<ShapeChangeLock> change(std::in_place);
    std::future<std::string> binary = std::async(std::launch::async, [&] { return toBinaryBrep(plate); });
    std::future<std::string> text = std::async(std::launch::async, [&] { return toBrep(plate); });
    EXPECT_EQ(binary.wait_for(kBlocked), std::future_status::timeout);
    EXPECT_EQ(text.wait_for(0ms), std::future_status::timeout);
    change.reset();
    expectSameShape(fromBinaryBrep(binary.get()), plate);
    expectSameShape(fromBrep(text.get()), plate);
}

TEST(ShapeLock, ChangesWaitWhileAShapeIsWritten)
{
    const std::filesystem::path stl = std::filesystem::temp_directory_path() / "kalve137_shape_lock_test.stl";
    const auto box = [] { return makeBox(10.0, 10.0, 10.0); };
    const auto edgeOf = [](const TopoDS_Shape& shape) {
        return TopoDS::Edge(TopExp_Explorer(shape, TopAbs_EDGE).Current());
    };
    const std::vector<std::function<void()>> changes{
        [shape = box()] { ensureMesh(shape); },
        [shape = box()] { meshBody(shape); },
        [a = box(), b = box()] { fuse(a, b); },
        [a = box(), b = box()] { overlaps(a, b); },
        [a = box(), b = makeCylinder(gp_Pnt(5.0, 5.0, -1.0), 2.0, 12.0)] { cut(a, b); },
        [shape = box(), edgeOf] { fillet(shape, {edgeOf(shape)}, 1.0); },
        [shape = box(), &stl] { writeStl({shape}, stl); },
    };
    std::optional<ShapeWriteLock> write(std::in_place);
    std::vector<std::future<void>> running;
    running.reserve(changes.size());
    for (const std::function<void()>& change : changes) {
        running.push_back(std::async(std::launch::async, change));
    }
    std::this_thread::sleep_for(kBlocked);
    for (std::size_t i = 0; i < running.size(); ++i) {
        EXPECT_EQ(running[i].wait_for(0ms), std::future_status::timeout) << "change " << i;
    }
    write.reset();
    for (std::future<void>& change : running) {
        EXPECT_NO_THROW(change.get());
    }
    std::filesystem::remove(stl);
}

TEST(ShapeLock, OwnCopiesAreMeasuredWhileAnotherShapeIsWritten)
{
    std::optional<ShapeWriteLock> write(std::in_place);
    std::future<double> shared = std::async(
        std::launch::async, [] { return commonVolumeUnlocked(makeBox(10.0, 10.0, 10.0), makeBox(4.0, 4.0, 4.0)); });
    EXPECT_EQ(shared.wait_for(kFinishes), std::future_status::ready);
    write.reset();
    EXPECT_NEAR(shared.get(), 64.0, 1e-9);
}

TEST(ShapeLock, TwoBodiesMeshAtTheSameTime)
{
    const TopoDS_Shape plate = drilledPlate();
    const ShapeChangeLock meshing;
    std::future<snapshot::Mesh> other = std::async(std::launch::async, [&] { return meshBody(plate); });
    ASSERT_EQ(other.wait_for(kFinishes), std::future_status::ready);
    EXPECT_TRUE(other.get().closed);
}

TEST(ShapeLock, NestedChangeFinishesWhileAWriteWaits)
{
    const TopoDS_Shape plate = drilledPlate();
    std::future<std::string> write;
    {
        const ShapeChangeLock change;
        write = std::async(std::launch::async, [&] { return toBinaryBrep(plate); });
        ASSERT_EQ(write.wait_for(kBlocked), std::future_status::timeout);
        EXPECT_TRUE(meshBody(plate).closed);
        EXPECT_EQ(write.wait_for(0ms), std::future_status::timeout);
    }
    expectSameShape(fromBinaryBrep(write.get()), plate);
}

TEST(ShapeLock, WriteTakesItsTurnBetweenBackToBackChanges)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    std::atomic<int> changes = 0;
    std::atomic<bool> stop = false;
    std::future<void> changer = std::async(std::launch::async, [&] {
        while (!stop) {
            const ShapeChangeLock change;
            ++changes;
            std::this_thread::sleep_for(5ms);
        }
    });
    while (changes == 0) {
        std::this_thread::yield();
    }
    const int before = changes;
    toBinaryBrep(box);
    const int after = changes;
    stop = true;
    changer.get();
    EXPECT_LE(after - before, 3);
}

TEST(ShapeLock, FailedChangeLetsTheWriteThrough)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const TopoDS_Edge edge = TopoDS::Edge(TopExp_Explorer(box, TopAbs_EDGE).Current());
    EXPECT_ANY_THROW(fillet(box, {edge}, 100.0));
    std::future<std::string> write = std::async(std::launch::async, [&] { return toBinaryBrep(box); });
    ASSERT_EQ(write.wait_for(kFinishes), std::future_status::ready);
    expectSameShape(fromBinaryBrep(write.get()), box);
}

TEST(ShapeLock, ShapeWrittenWhileItIsMeshedLoadsBack)
{
    const TopoDS_Shape plate = drilledPlate();
    std::atomic<bool> stop = false;
    std::future<void> mesher = std::async(std::launch::async, [&] {
        while (!stop) {
            const ShapeChangeLock change;
            BRepTools::Clean(plate);
            meshBody(plate);
        }
    });
    std::vector<std::string> written;
    written.reserve(kWrites);
    for (int i = 0; i < kWrites; ++i) {
        written.push_back(toBinaryBrep(plate));
    }
    stop = true;
    mesher.get();
    for (const std::string& bytes : written) {
        expectSameShape(fromBinaryBrep(bytes), plate);
    }
}

} // namespace
} // namespace kalve137::geometry
