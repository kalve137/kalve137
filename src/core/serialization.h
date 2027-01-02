// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/design_file.h"
#include "core/document.h"
#include "core/files.h"
#include "core/shape_store.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kalve137::core {

inline constexpr int kDesignFormatVersion = 9;
inline constexpr const char* kDesignExtension = ".k137";

std::string toJson(const Document& document, ShapeStore& shapes);
Document fromJson(const std::string& text, ShapeStore& shapes);
bool savesTheSame(const FeatureData& a, const FeatureData& b);

std::optional<FileStamp> saveDesign(const Document& document, const std::filesystem::path& path, ShapeStore& shapes,
                                    const std::function<bool()>& mayReplace = {});
using FindShapes = std::function<std::vector<ShapeBlock>(std::set<std::string> missing)>;

Document loadDesign(const std::filesystem::path& path, ShapeStore& shapes, const FindShapes& findMissing = {});

struct DesignInfo {
    std::size_t features = 0;
    std::set<std::string> shapes;
};
DesignInfo peekDesign(const std::filesystem::path& path);
DesignInfo describeDesign(const std::string& text);

std::string toShapePack(const std::vector<ShapeBlock>& blocks);
std::vector<ShapeBlock> shapesInFile(const std::string& contents);

} // namespace kalve137::core
