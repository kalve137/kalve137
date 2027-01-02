// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace kalve137::core {

struct FileStamp {
    std::uintmax_t size = 0;
    std::filesystem::file_time_type time;

    bool operator==(const FileStamp&) const = default;
};

std::optional<FileStamp> stampOf(const std::filesystem::path& file);

inline constexpr std::chrono::minutes kSaveGrace{60};

bool isYoungerThan(const std::filesystem::directory_entry& file, std::chrono::minutes age);

std::string readFile(const std::filesystem::path& path);

std::filesystem::path linkTarget(const std::filesystem::path& path);

std::optional<FileStamp> writeFileAtomically(const std::filesystem::path& path, const std::string& contents,
                                             const std::function<bool(const std::filesystem::path&)>& mayReplace = {});

void writeFileUnforced(const std::filesystem::path& path, const std::string& contents);

void removeUnfinishedWrites(const std::filesystem::path& folder, std::string_view nameStart, std::chrono::minutes age);

enum class WriteStep { Forced, Replaced };
using WriteObserver = std::function<void(WriteStep, const std::filesystem::path&)>;
void observeWrites(WriteObserver observer);

} // namespace kalve137::core
