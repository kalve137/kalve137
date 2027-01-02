// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/document.h"
#include "core/files.h"
#include "core/shape_store.h"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <vector>

namespace kalve137::core {

inline constexpr const char* kHistoryFolderName = ".history";
inline constexpr std::size_t kKeptVersions = 50;

struct Version {
    int number = 0;
    std::filesystem::path path;
};

bool isDesign(const std::filesystem::path& file);

std::filesystem::path historyFolder(const std::filesystem::path& design);

std::optional<std::filesystem::path> designOfVersion(const std::filesystem::path& file);

void archiveVersion(const std::filesystem::path& design, std::size_t keep = kKeptVersions);

std::vector<Version> versions(const std::filesystem::path& design);

Document loadVersion(const std::filesystem::path& version, ShapeStore& shapes);

void setForeignHistoryAside(const std::filesystem::path& design);

void keepForeignShapes(const std::filesystem::path& design);

void pruneShapes(const std::filesystem::path& design);

} // namespace kalve137::core
