// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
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

struct FileStamp {
    std::uintmax_t size = 0;
    std::filesystem::file_time_type time;

    bool operator==(const FileStamp&) const = default;
};

bool isDesign(const std::filesystem::path& file);

std::optional<FileStamp> stampOf(const std::filesystem::path& file);

std::filesystem::path historyFolder(const std::filesystem::path& design);

void archiveVersion(const std::filesystem::path& design, std::size_t keep = kKeptVersions);

std::vector<Version> versions(const std::filesystem::path& design);

void setForeignHistoryAside(const std::filesystem::path& design);

void keepForeignShapes(const std::filesystem::path& design);

void pruneShapes(const std::filesystem::path& design);

} // namespace kalve137::core
