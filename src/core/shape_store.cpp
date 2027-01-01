// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/shape_store.h"

#include "core/files.h"

#include "geometry/exchange.h"
#include "log/log.h"

#include <cstdint>
#include <format>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace kalve137::core {

namespace {

constexpr const char* kShapeExtension = ".brep";
constexpr std::uint64_t kFnvOffset = 14695981039346656037ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

std::string keyOf(const std::string& bytes)
{
    std::uint64_t hash = kFnvOffset;
    for (const char byte : bytes) {
        hash ^= static_cast<unsigned char>(byte);
        hash *= kFnvPrime;
    }
    return std::format("{:016x}-{:x}", hash, bytes.size());
}

} // namespace

std::filesystem::path shapeFolder(const std::filesystem::path& design)
{
    return design.parent_path() / kShapeFolderName / design.filename();
}

ShapeStore::ShapeStore(std::filesystem::path folder) : m_folder(std::move(folder)) {}

void ShapeStore::setFolder(std::filesystem::path folder)
{
    m_folder = std::move(folder);
}

std::filesystem::path ShapeStore::pathOf(const std::string& key) const
{
    return m_folder / (key + kShapeExtension);
}

bool ShapeStore::holds(const std::string& key) const
{
    if (m_folder.empty()) {
        return m_memory.contains(key);
    }
    std::error_code error;
    return std::filesystem::is_regular_file(pathOf(key), error);
}

bool ShapeStore::reuse(const std::string& key) const
{
    if (m_folder.empty()) {
        return holds(key);
    }
    std::error_code error;
    const std::filesystem::directory_entry stored(pathOf(key), error);
    if (!stored.is_regular_file(error)) {
        return false;
    }
    if (!isYoungerThan(stored, kSaveGrace / 2)) {
        std::filesystem::last_write_time(stored.path(), std::filesystem::file_time_type::clock::now(), error);
    }
    return true;
}

std::string ShapeStore::read(const std::string& key) const
{
    if (!holds(key)) {
        throw std::runtime_error("The design is missing its stored shape " + key);
    }
    return m_folder.empty() ? m_memory.at(key) : readFile(pathOf(key));
}

void ShapeStore::write(const std::string& key, const std::string& bytes)
{
    if (m_folder.empty()) {
        m_memory.insert_or_assign(key, bytes);
    } else {
        std::filesystem::create_directories(m_folder);
        writeFileAtomically(pathOf(key), bytes);
    }
    ++m_writes;
}

std::string ShapeStore::put(const TopoDS_Shape& shape)
{
    if (const auto known = m_keys.find(shape); known != m_keys.end() && reuse(known->second)) {
        return known->second;
    }
    const std::string bytes = geometry::toBinaryBrep(shape);
    std::string key = keyOf(bytes);
    if (!reuse(key) || read(key) != bytes) {
        write(key, bytes);
    }
    m_keys[shape] = key;
    return key;
}

TopoDS_Shape ShapeStore::get(const std::string& key)
{
    const std::string bytes = read(key);
    if (keyOf(bytes) != key) {
        throw std::runtime_error("The stored shape is damaged");
    }
    TopoDS_Shape shape = geometry::fromBinaryBrep(bytes);
    m_keys[shape] = key;
    return shape;
}

void ShapeStore::prune(const std::set<std::string>& keep)
{
    std::erase_if(m_keys, [&](const auto& entry) { return !keep.contains(entry.second); });
    if (m_folder.empty()) {
        std::erase_if(m_memory, [&](const auto& entry) { return !keep.contains(entry.first); });
    } else {
        pruneShapeFolder(m_folder, keep, {});
    }
}

std::vector<std::filesystem::path> unusedShapes(const std::filesystem::path& folder, const std::set<std::string>& keep,
                                                std::chrono::minutes grace)
{
    std::vector<std::filesystem::path> unused;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        const std::filesystem::path& file = entry.path();
        if (file.extension() == kShapeExtension && !keep.contains(log::utf8(file.stem())) &&
            !isYoungerThan(entry, grace)) {
            unused.push_back(file);
        }
    }
    return unused;
}

void pruneShapeFolder(const std::filesystem::path& folder, const std::set<std::string>& keep,
                      std::chrono::minutes grace)
{
    std::error_code error;
    for (const std::filesystem::path& file : unusedShapes(folder, keep, grace)) {
        std::filesystem::remove(file, error);
    }
}

} // namespace kalve137::core
