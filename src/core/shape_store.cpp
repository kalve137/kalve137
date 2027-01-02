// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/shape_store.h"

#include "core/files.h"

#include "geometry/exchange.h"
#include "log/log.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <format>
#include <future>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace kalve137::core {

namespace {

constexpr const char* kShapeExtension = ".brep";
constexpr std::uint64_t kFnvOffset = 14695981039346656037ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;
constexpr std::size_t kFilesForcedAtOnce = 16;

constexpr std::size_t kHashDigits = 16;

std::string keyOf(std::string_view bytes)
{
    std::uint64_t hash = kFnvOffset;
    for (const char byte : bytes) {
        hash ^= static_cast<unsigned char>(byte);
        hash *= kFnvPrime;
    }
    return std::format("{:016x}-{:x}", hash, bytes.size());
}

std::uint64_t sizeOf(const std::string& key)
{
    std::uint64_t size = 0;
    const char* end = key.data() + key.size();
    const char* start = key.data() + std::min(key.size(), key.find('-') + 1);
    const auto [stop, error] = std::from_chars(start, end, size, 16);
    if (error != std::errc() || stop != end) {
        throw std::runtime_error("The stored shape is damaged");
    }
    return size;
}

bool isKey(const std::string& key)
{
    const auto isHex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
    const std::string_view text = key;
    return text.size() > kHashDigits + 1 && text[kHashDigits] == '-' &&
           std::ranges::all_of(text.substr(0, kHashDigits), isHex) &&
           std::ranges::all_of(text.substr(kHashDigits + 1), isHex);
}

std::uint64_t sizeOf(const std::vector<std::string>& keys, std::uint64_t most)
{
    std::uint64_t sum = 0;
    for (const std::string& key : keys) {
        const std::uint64_t size = sizeOf(key);
        if (size > most - sum) {
            throw std::runtime_error("The stored shapes are too large");
        }
        sum += size;
    }
    return sum;
}

ShapeBytes bytesIn(const ShapeBlock& block, std::uint64_t most)
{
    const std::string bytes = unpackBlock(block.packed, sizeOf(block.keys, most));
    ShapeBytes shapes;
    std::size_t offset = 0;
    for (const std::string& key : block.keys) {
        std::string shape = bytes.substr(offset, static_cast<std::size_t>(sizeOf(key)));
        if (keyOf(shape) != key) {
            throw std::runtime_error("The stored shape is damaged");
        }
        offset += shape.size();
        shapes.insert_or_assign(key, std::move(shape));
    }
    return shapes;
}

} // namespace

std::filesystem::path shapeFolder(const std::filesystem::path& recovery)
{
    std::filesystem::path folder = recovery;
    return folder.replace_extension(".shapes");
}

ShapeBytes unpackIntact(std::vector<ShapeBlock>& blocks)
{
    ShapeBytes shapes;
    std::uint64_t left = kMostUnpackedBytes;
    std::erase_if(blocks, [&](const ShapeBlock& block) {
        try {
            ShapeBytes unpacked = bytesIn(block, left);
            left -= sizeOf(block.keys, left);
            shapes.merge(unpacked);
            return false;
        } catch (const std::runtime_error& error) {
            K137_INFO(Io, "{} shapes can't be read here: {}", block.keys.size(), error.what());
            return true;
        }
    });
    return shapes;
}

ShapeStore::ShapeStore(std::filesystem::path folder) : m_folder(std::move(folder)) {}

void ShapeStore::setFolder(std::filesystem::path folder)
{
    m_folder = std::move(folder);
}

std::filesystem::path ShapeStore::pathOf(const std::string& key) const
{
    if (!isKey(key)) {
        throw std::runtime_error("The design is damaged, it names a shape in an unknown form");
    }
    return m_folder / (key + kShapeExtension);
}

bool ShapeStore::holds(const std::string& key) const
{
    if (m_unpacked.contains(key) || m_packed.contains(key)) {
        return true;
    }
    std::error_code error;
    return !m_folder.empty() && std::filesystem::is_regular_file(pathOf(key), error);
}

std::string ShapeStore::read(const std::string& key) const
{
    if (!holds(key)) {
        throw std::runtime_error("The design is missing its stored shape " + key);
    }
    if (const auto unpacked = m_unpacked.find(key); unpacked != m_unpacked.end()) {
        return unpacked->second;
    }
    if (!m_folder.empty()) {
        return readFile(pathOf(key));
    }
    const auto block = std::ranges::find_if(
        m_blocks, [&](const ShapeBlock& b) { return std::ranges::find(b.keys, key) != b.keys.end(); });
    return bytesIn(*block, kMostUnpackedBytes).at(key);
}

void ShapeStore::writeFiles()
{
    if (m_unpacked.empty()) {
        return;
    }
    std::filesystem::create_directories(m_folder);
    std::vector<const ShapeBytes::value_type*> files;
    std::ranges::transform(m_unpacked, std::back_inserter(files), [](const auto& entry) { return &entry; });
    std::atomic<std::size_t> next = 0;
    const auto writeNext = [&] {
        try {
            for (std::size_t i = next++; i < files.size(); i = next++) {
                writeFileAtomically(pathOf(files[i]->first), files[i]->second);
            }
        } catch (...) {
            next = files.size();
            throw;
        }
    };
    std::vector<std::future<void>> writers;
    for (std::size_t i = 0; i < std::min(files.size(), kFilesForcedAtOnce); ++i) {
        writers.push_back(std::async(std::launch::async, writeNext));
    }
    for (std::future<void>& writer : writers) {
        writer.get();
    }
    m_unpacked.clear();
}

std::string ShapeStore::put(const TopoDS_Shape& shape)
{
    if (const auto known = m_keys.find(shape); known != m_keys.end() && holds(known->second)) {
        return known->second;
    }
    const std::string bytes = geometry::toBinaryBrep(shape);
    std::string key = keyOf(bytes);
    if (!holds(key) || (!m_folder.empty() && read(key) != bytes)) {
        m_unpacked.insert_or_assign(key, bytes);
        ++m_writes;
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
    return restore(key, bytes);
}

TopoDS_Shape ShapeStore::restore(const std::string& key, const std::string& bytes)
{
    TopoDS_Shape shape = geometry::fromBinaryBrep(bytes);
    m_keys[shape] = key;
    return shape;
}

void ShapeStore::hold(std::vector<ShapeBlock> blocks)
{
    if (!m_folder.empty()) {
        return;
    }
    for (ShapeBlock& block : blocks) {
        if (std::ranges::all_of(block.keys, [this](const std::string& key) { return m_packed.contains(key); })) {
            continue;
        }
        m_packed.insert(block.keys.begin(), block.keys.end());
        m_blocks.push_back(std::move(block));
    }
}

const std::vector<ShapeBlock>& ShapeStore::pack(const std::vector<std::vector<std::string>>& imports)
{
    std::set<std::string> missing;
    for (const std::vector<std::string>& keys : imports) {
        missing.insert(keys.begin(), keys.end());
    }
    if (sizeOf({missing.begin(), missing.end()}, std::numeric_limits<std::uint64_t>::max()) > kMostUnpackedBytes) {
        throw std::runtime_error("The design was not saved, its imported shapes take more than 4 GB");
    }
    const auto take = [&missing](const std::vector<std::string>& keys) {
        std::vector<std::string> taken;
        std::ranges::copy_if(keys, std::back_inserter(taken), [&](const auto& key) { return missing.erase(key) > 0; });
        return taken;
    };
    const auto packed = [](std::vector<std::string> keys, const ShapeBytes& bytes) {
        std::string joined;
        for (const std::string& key : keys) {
            joined += bytes.at(key);
        }
        return ShapeBlock{std::move(keys), packBlock(joined)};
    };
    std::vector<ShapeBlock> blocks;
    for (const ShapeBlock& block : m_blocks) {
        std::vector<std::string> keys = take(block.keys);
        if (keys.size() == block.keys.size()) {
            blocks.push_back(block);
        } else if (!keys.empty()) {
            blocks.push_back(packed(std::move(keys), bytesIn(block, kMostUnpackedBytes)));
        }
    }
    for (const std::vector<std::string>& import : imports) {
        if (std::vector<std::string> keys = take(import); !keys.empty()) {
            blocks.push_back(packed(std::move(keys), m_unpacked));
        }
    }
    m_blocks.clear();
    m_packed.clear();
    m_unpacked.clear();
    hold(std::move(blocks));
    std::erase_if(m_keys, [this](const auto& entry) { return !m_packed.contains(entry.second); });
    return m_blocks;
}

void ShapeStore::prune(const std::set<std::string>& keep)
{
    std::erase_if(m_keys, [&](const auto& entry) { return !keep.contains(entry.second); });
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(m_folder, error)) {
        const std::filesystem::path& file = entry.path();
        if (file.extension() == kShapeExtension && !keep.contains(log::utf8(file.stem()))) {
            std::filesystem::remove(file, error);
        }
    }
}

} // namespace kalve137::core
