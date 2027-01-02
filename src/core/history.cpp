// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/history.h"

#include "core/files.h"
#include "core/serialization.h"
#include "core/shape_store.h"

#include "log/log.h"

#include <algorithm>
#include <charconv>
#include <exception>
#include <iterator>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace kalve137::core {

namespace {

constexpr const char* kForeignShapesMark = "foreign";

constexpr const char* kVersionStart = "v";
constexpr const char* kPackStart = "shapes-";
constexpr const char* kPackExtension = ".zip";

std::optional<int> numberIn(const std::filesystem::path& file, std::string_view start, const char* extension)
{
    const std::string stem = log::utf8(file.stem());
    if (file.extension() != extension || !stem.starts_with(start)) {
        return std::nullopt;
    }
    int number = 0;
    const char* end = stem.data() + stem.size();
    const auto [stop, error] = std::from_chars(stem.data() + start.size(), end, number);
    if (error != std::errc() || stop != end || number <= 0) {
        return std::nullopt;
    }
    return number;
}

std::vector<Version> newestFirst(const std::filesystem::path& folder, std::string_view start, const char* extension)
{
    std::vector<Version> result;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        if (!entry.is_regular_file(error)) {
            continue;
        }
        if (const std::optional<int> number = numberIn(entry.path(), start, extension)) {
            result.push_back({*number, entry.path()});
        }
    }
    std::ranges::sort(result, std::ranges::greater{}, &Version::number);
    return result;
}

std::vector<Version> packsIn(const std::filesystem::path& folder)
{
    return newestFirst(folder, kPackStart, kPackExtension);
}

std::string textOrAll(const std::string& contents)
{
    try {
        return textInFile(contents);
    } catch (const std::runtime_error&) {
        return contents;
    }
}

std::set<std::string> shapesNamedIn(const std::string& text)
{
    try {
        return describeDesign(text).shapes;
    } catch (const std::runtime_error&) {
        return {};
    }
}

std::vector<ShapeBlock> takeBlocksWith(std::set<std::string>& wanted, std::vector<ShapeBlock> blocks)
{
    std::erase_if(blocks, [&wanted](const ShapeBlock& block) {
        std::size_t found = 0;
        for (const std::string& key : block.keys) {
            found += wanted.erase(key);
        }
        return found == 0;
    });
    return blocks;
}

std::vector<ShapeBlock> takeFromPacks(std::set<std::string>& wanted, const std::filesystem::path& folder)
{
    std::vector<ShapeBlock> taken;
    for (const Version& pack : packsIn(folder)) {
        if (wanted.empty()) {
            break;
        }
        try {
            std::ranges::move(takeBlocksWith(wanted, shapesInFile(readFile(pack.path))), std::back_inserter(taken));
        } catch (const std::runtime_error& error) {
            K137_WARN(Io, "{} can't be read: {}", log::utf8(pack.path), error.what());
        }
    }
    return taken;
}

std::vector<ShapeBlock> shapesBeside(const std::filesystem::path& design, const std::set<std::string>& keys)
{
    std::vector<ShapeBlock> blocks;
    if (std::optional<ShapeBlock> block = ShapeStore(shapeFolder(design)).packFiles(keys)) {
        blocks.push_back(std::move(*block));
    }
    return blocks;
}

void removeUnusedPacks(const std::filesystem::path& folder, const std::vector<Version>& kept)
{
    for (const Version& pack : packsIn(folder)) {
        const std::filesystem::directory_entry file(pack.path);
        if (std::ranges::find(kept, pack.number, &Version::number) != kept.end() || isYoungerThan(file, kSaveGrace)) {
            continue;
        }
        const std::vector<ShapeBlock> blocks = shapesInFile(readFile(pack.path));
        const bool used = std::ranges::any_of(kept | std::views::reverse, [&](const Version& version) {
            const std::set<std::string> shapes = describeDesign(textInFile(readFile(version.path))).shapes;
            return std::ranges::any_of(blocks, [&shapes](const ShapeBlock& block) {
                return std::ranges::any_of(block.keys, [&](const std::string& key) { return shapes.contains(key); });
            });
        });
        if (!used) {
            std::filesystem::remove(pack.path);
        }
    }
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
    if (!numberIn(file, kVersionStart, kDesignExtension) || history.filename() != kHistoryFolderName) {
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
    const std::string contents = readFile(design);
    const std::string text = textOrAll(contents);
    const std::vector<Version> existing = versions(design);
    if (!existing.empty() && textOrAll(readFile(existing.front().path)) == text) {
        return;
    }
    const std::filesystem::path folder = historyFolder(design);
    std::filesystem::create_directories(folder);
    int number = 1;
    for (const std::vector<Version>& numbered : {existing, packsIn(folder)}) {
        number = std::max(number, numbered.empty() ? 1 : numbered.front().number + 1);
    }

    const std::set<std::string> shapes = shapesNamedIn(text);
    std::set<std::string> missing = shapes;
    takeFromPacks(missing, folder);
    if (!missing.empty()) {
        std::vector<ShapeBlock> added = takeBlocksWith(missing, shapesInFile(contents));
        std::ranges::move(takeBlocksWith(missing, shapesBeside(design, missing)), std::back_inserter(added));
        if (!added.empty()) {
            writeFileUnforced(folder / (kPackStart + std::to_string(number) + kPackExtension), toShapePack(added));
        }
    }
    const std::filesystem::path version = folder / (kVersionStart + std::to_string(number) + kDesignExtension);
    const bool ownsItsShapes = !shapes.empty() && missing.empty();
    writeFileUnforced(version, ownsItsShapes ? toZipBytes(text, {}) : contents);
    if (const std::optional<FileStamp> saved = stampOf(design)) {
        std::filesystem::last_write_time(version, saved->time, error);
    }

    for (std::size_t i = keep > 0 ? keep - 1 : 0; i < existing.size(); ++i) {
        std::filesystem::remove(existing[i].path, error);
    }
    removeUnfinishedWrites(folder, {}, kSaveGrace);
    try {
        removeUnusedPacks(folder, versions(design));
    } catch (const std::exception& unreadable) {
        K137_INFO(Io, "Unused shapes of versions stay: {}", unreadable.what());
    }
}

std::vector<Version> versions(const std::filesystem::path& design)
{
    return newestFirst(historyFolder(design), kVersionStart, kDesignExtension);
}

Document loadVersion(const std::filesystem::path& version, ShapeStore& shapes)
{
    std::set<std::string> wanted = shapesNamedIn(textOrAll(readFile(version)));
    return loadDesign(version, shapes, takeFromPacks(wanted, version.parent_path()));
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
