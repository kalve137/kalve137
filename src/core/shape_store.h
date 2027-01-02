// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/design_file.h"

#include <TopoDS_Shape.hxx>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace kalve137::core {

inline constexpr const char* kShapeFolderName = ".shapes";
inline constexpr std::chrono::minutes kSaveGrace{60};

std::filesystem::path shapeFolder(const std::filesystem::path& design);

using ShapeBytes = std::map<std::string, std::string>;

ShapeBytes unpackIntact(std::vector<ShapeBlock>& blocks);

class ShapeStore {
public:
    ShapeStore() = default;
    explicit ShapeStore(std::filesystem::path folder);

    const std::filesystem::path& folder() const { return m_folder; }
    void setFolder(std::filesystem::path folder);

    std::string put(const TopoDS_Shape& shape);
    TopoDS_Shape get(const std::string& key);
    TopoDS_Shape restore(const std::string& key, const std::string& bytes);

    std::optional<ShapeBlock> packFiles(const std::set<std::string>& keys) const;

    void hold(std::vector<ShapeBlock> blocks);
    const std::vector<ShapeBlock>& pack(const std::vector<std::vector<std::string>>& imports);

    void prune(const std::set<std::string>& keep);

    std::size_t writes() const { return m_writes; }

private:
    std::filesystem::path pathOf(const std::string& key) const;
    bool holds(const std::string& key) const;
    bool reuse(const std::string& key) const;
    std::string read(const std::string& key) const;
    void write(const std::string& key, const std::string& bytes);

    std::filesystem::path m_folder;
    std::unordered_map<TopoDS_Shape, std::string> m_keys;
    ShapeBytes m_unpacked;
    std::vector<ShapeBlock> m_blocks;
    std::set<std::string> m_packed;
    std::size_t m_writes = 0;
};

std::vector<std::filesystem::path> unusedShapes(const std::filesystem::path& folder, const std::set<std::string>& keep,
                                                std::chrono::minutes grace);

void pruneShapeFolder(const std::filesystem::path& folder, const std::set<std::string>& keep,
                      std::chrono::minutes grace);

} // namespace kalve137::core
