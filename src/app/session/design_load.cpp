// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/session/design_load.h"

#include "core/history.h"
#include "core/serialization.h"
#include "geometry/body_mesh.h"
#include "geometry/meshing.h"
#include "log/log.h"

#include <OSD_Parallel.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_TShape.hxx>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace kalve137::app {

namespace {

constexpr double kReadShare = 0.1;
constexpr double kRecomputeShare = 0.2;

double millisecondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

std::vector<bool> sharesTopology(const std::vector<core::Body>& bodies)
{
    std::unordered_map<const TopoDS_TShape*, std::size_t> owners;
    std::vector<bool> shared(bodies.size(), false);
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        for (const TopAbs_ShapeEnum kind : {TopAbs_FACE, TopAbs_EDGE}) {
            for (TopExp_Explorer it(bodies[i].shape, kind); it.More(); it.Next()) {
                const auto [owner, added] = owners.try_emplace(it.Current().TShape().get(), i);
                if (!added && owner->second != i) {
                    shared[i] = true;
                    shared[owner->second] = true;
                }
            }
        }
    }
    return shared;
}

void addBounds(Bnd_Box& bounds, const snapshot::Mesh& mesh)
{
    if (!mesh.vertices.empty()) {
        bounds.Update(mesh.low[0], mesh.low[1], mesh.low[2], mesh.high[0], mesh.high[1], mesh.high[2]);
    }
}

} // namespace

void LoadProgress::check() const
{
    if (stopped()) {
        throw LoadCanceled();
    }
}

std::unique_ptr<LoadedDesign> readDesign(const std::filesystem::path& path, LoadProgress& progress)
{
    if (!core::isDesign(path)) {
        throw std::runtime_error(log::utf8(path.filename()) +
                                 " is neither a design nor a STEP file, Kalve 137 opens .k137, .step and .stp");
    }
    auto design = std::make_unique<LoadedDesign>();
    const std::optional<std::filesystem::path> original = core::designOfVersion(path);
    if (original) {
        design->copyOf = *original;
    } else {
        design->path = path;
        design->onDisk = core::stampOf(path);
    }
    const std::filesystem::path recoveryShapes = core::shapeFolder(path);
    if (original) {
        design->document = core::loadVersion(path, design->shapes);
    } else if (std::filesystem::is_directory(recoveryShapes)) {
        core::ShapeStore beside(recoveryShapes);
        design->document = core::loadWithVersions(path, beside);
    } else {
        design->document = core::loadWithVersions(path, design->shapes);
    }
    progress.check();
    progress.report(kReadShare);
    return design;
}

void prepareDesign(LoadedDesign& design, LoadProgress& progress)
{
    const auto start = std::chrono::steady_clock::now();
    const double base = progress.fraction();
    const auto stopped = [&progress] { return progress.stopped(); };
    design.model = core::recompute(design.document, &design.faces, stopped);
    progress.check();
    design.recomputeMs = millisecondsSince(start);
    const double meshBase = base + (1.0 - base) * kRecomputeShare;
    progress.report(meshBase);

    const auto meshStart = std::chrono::steady_clock::now();
    const std::vector<core::Body>& bodies = design.model.bodies;
    std::vector<std::shared_ptr<const snapshot::Mesh>> meshes(bodies.size());
    std::atomic<std::size_t> meshed = 0;
    std::mutex failureLock;
    std::exception_ptr failure;
    const auto meshOne = [&](std::size_t i) {
        if (progress.stopped()) {
            return;
        }
        try {
            meshes[i] = std::make_shared<const snapshot::Mesh>(geometry::meshBody(bodies[i].shape, stopped));
        } catch (const geometry::MeshStopped&) {
            return;
        } catch (...) {
            const std::scoped_lock lock(failureLock);
            if (!failure) {
                failure = std::current_exception();
            }
            progress.stop();
        }
        progress.report(meshBase +
                        (1.0 - meshBase) * static_cast<double>(++meshed) / static_cast<double>(bodies.size()));
    };
    const std::vector<bool> shared = sharesTopology(bodies);
    std::vector<std::size_t> alone;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        if (!shared[i]) {
            alone.push_back(i);
        }
    }
    OSD_Parallel::For(0, static_cast<int>(alone.size()), [&](int k) { meshOne(alone[static_cast<std::size_t>(k)]); });
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        if (shared[i]) {
            meshOne(i);
        }
    }
    if (failure) {
        std::rethrow_exception(failure);
    }
    progress.check();
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        design.snapshots.seed(bodies[i].shape, meshes[i]);
        addBounds(design.bounds, *meshes[i]);
    }
    design.snapshots.scene(design.model);
    K137_INFO(App, "Prepared {} bodies on the worker: recompute {:.0f} ms, meshing {:.0f} ms, {} meshed apart",
              bodies.size(), design.recomputeMs, millisecondsSince(meshStart), alone.size());
}

} // namespace kalve137::app
