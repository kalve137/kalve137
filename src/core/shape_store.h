// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/design_file.h"

#include <TopoDS_Shape.hxx>

#include <cstddef>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace kalve137::core {

std::filesystem::path shapeFolder(const std::filesystem::path& recovery);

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

    void writeFiles();
    void hold(std::vector<ShapeBlock> blocks);
    const std::vector<ShapeBlock>& pack(const std::vector<std::vector<std::string>>& imports);

    void prune(const std::set<std::string>& keep);

    const std::vector<ShapeBlock>& blocks() const { return m_blocks; }

    std::size_t writes() const { return m_writes; }

    void countLost() { ++m_lost; }
    std::size_t lost() const { return m_lost; }

private:
    std::filesystem::path pathOf(const std::string& key) const;
    bool holds(const std::string& key) const;
    std::string read(const std::string& key) const;

    std::filesystem::path m_folder;
    std::unordered_map<TopoDS_Shape, std::string> m_keys;
    ShapeBytes m_unpacked;
    std::vector<ShapeBlock> m_blocks;
    std::set<std::string> m_packed;
    std::size_t m_writes = 0;
    std::size_t m_lost = 0;
};

} // namespace kalve137::core
