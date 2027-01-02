// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/history.h"

#include "core/files.h"
#include "core/serialization.h"
#include "core/shape_store.h"

#include "log/log.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <exception>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>

namespace kalve137::core {

namespace {

constexpr const char* kForeignShapesMark = "foreign";

std::optional<int> versionNumber(const std::filesystem::path& file)
{
    if (file.extension() != kDesignExtension) {
        return std::nullopt;
    }
    const std::string stem = log::utf8(file.stem());
    if (stem.size() < 2 || stem.front() != 'v') {
        return std::nullopt;
    }
    int number = 0;
    const auto [end, error] = std::from_chars(stem.data() + 1, stem.data() + stem.size(), number);
    if (error != std::errc() || end != stem.data() + stem.size() || number <= 0) {
        return std::nullopt;
    }
    return number;
}

bool holdsTheSame(const std::filesystem::path& a, const std::filesystem::path& b)
{
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(a, error);
    return !error && size == std::filesystem::file_size(b, error) && !error && readFile(a) == readFile(b);
}

} // namespace

bool isDesign(const std::filesystem::path& file)
{
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return std::ranges::equal(log::utf8(file.extension()), std::string_view(kDesignExtension), {}, lower);
}

std::filesystem::path historyFolder(const std::filesystem::path& design)
{
    return design.parent_path() / kHistoryFolderName / design.filename();
}

std::optional<std::filesystem::path> designOfVersion(const std::filesystem::path& file)
{
    std::error_code error;
    const std::filesystem::path folder = std::filesystem::absolute(file, error).parent_path();
    const std::filesystem::path history = folder.parent_path();
    if (!versionNumber(file) || history.filename() != kHistoryFolderName) {
        return std::nullopt;
    }
    return history.parent_path() / (isDesign(folder) ? folder.filename() : folder.stem());
}

void archiveVersion(const std::filesystem::path& design, std::size_t keep)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(design, error)) {
        return;
    }
    const std::filesystem::path folder = historyFolder(design);
    std::filesystem::create_directories(folder);
    std::vector<Version> existing = versions(design);
    if (!existing.empty() && holdsTheSame(existing.front().path, design)) {
        return;
    }
    const int next = existing.empty() ? 1 : existing.front().number + 1;
    std::filesystem::copy_file(design, folder / ("v" + std::to_string(next) + kDesignExtension),
                               std::filesystem::copy_options::overwrite_existing);
    for (std::size_t i = keep > 0 ? keep - 1 : 0; i < existing.size(); ++i) {
        std::filesystem::remove(existing[i].path, error);
    }
}

std::vector<Version> versions(const std::filesystem::path& design)
{
    std::vector<Version> result;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(historyFolder(design), error)) {
        if (!entry.is_regular_file(error)) {
            continue;
        }
        if (const std::optional<int> number = versionNumber(entry.path())) {
            result.push_back({*number, entry.path()});
        }
    }
    std::ranges::sort(result, std::ranges::greater{}, &Version::number);
    return result;
}

void setForeignHistoryAside(const std::filesystem::path& design)
{
    const std::filesystem::path folder = historyFolder(design);
    std::error_code error;
    if (std::filesystem::exists(design, error) || !std::filesystem::exists(folder, error)) {
        return;
    }
    std::filesystem::path aside;
    int number = 0;
    do {
        aside = folder;
        aside += "." + std::to_string(++number);
    } while (std::filesystem::exists(aside, error));
    std::filesystem::rename(folder, aside);
}

void keepForeignShapes(const std::filesystem::path& design)
{
    const std::filesystem::path folder = shapeFolder(design);
    std::error_code error;
    if (!std::filesystem::exists(design, error) && std::filesystem::exists(folder, error)) {
        writeFileAtomically(folder / kForeignShapesMark, {});
    }
}

void pruneShapes(const std::filesystem::path& design)
{
    removeUnfinishedWrites(std::filesystem::absolute(design).parent_path(), log::utf8(design.filename()), kSaveGrace);
    removeUnfinishedWrites(shapeFolder(design), {}, kSaveGrace);
    std::error_code error;
    if (std::filesystem::exists(shapeFolder(design) / kForeignShapesMark, error)) {
        return;
    }
    const std::filesystem::path folder = shapeFolder(design);
    try {
        std::set<std::string> used = peekDesign(design).shapes;
        for (const Version& version : versions(design)) {
            used.merge(peekDesign(version.path).shapes);
        }
        if (unusedShapes(folder, used, kSaveGrace).empty()) {
            return;
        }
        for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::absolute(design).parent_path())) {
            if (isDesign(entry.path())) {
                used.merge(peekDesign(entry.path()).shapes);
            }
        }
        pruneShapeFolder(folder, used, kSaveGrace);
    } catch (const std::exception& unreadable) {
        K137_INFO(Io, "Unused shapes stay: {}", unreadable.what());
    }
}

} // namespace kalve137::core
