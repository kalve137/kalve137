// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/document.h"
#include "core/history.h"
#include "core/recompute.h"
#include "core/references.h"
#include "core/shape_store.h"
#include "core/snapshot_cache.h"

#include <Bnd_Box.hxx>

#include <atomic>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>

namespace kalve137::app {

class LoadCanceled : public std::exception {
public:
    const char* what() const noexcept override { return "Loading the design was canceled"; }
};

class LoadProgress {
public:
    void stop() { m_stopped = true; }
    bool stopped() const { return m_stopped; }
    void check() const;
    void report(double fraction) { m_fraction = fraction; }
    double fraction() const { return m_fraction; }

private:
    std::atomic<bool> m_stopped = false;
    std::atomic<double> m_fraction = 0.0;
};

struct LoadedDesign {
    std::filesystem::path path;
    std::filesystem::path copyOf;
    std::optional<core::FileStamp> onDisk;
    core::Document document;
    core::ShapeStore shapes;
    core::Model model;
    core::FaceLookup faces;
    core::SnapshotCache snapshots;
    Bnd_Box bounds;
    double recomputeMs = 0.0;
};

std::unique_ptr<LoadedDesign> readDesign(const std::filesystem::path& path, LoadProgress& progress);

void prepareDesign(LoadedDesign& design, LoadProgress& progress);

} // namespace kalve137::app
