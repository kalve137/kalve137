// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kalve137::core {

inline constexpr std::uint64_t kMostUnpackedBytes = 4'000'000'000;
inline constexpr std::uint64_t kMostUnpackedPerPackedByte = 1000;
inline constexpr std::uint64_t kWidestWindow = std::uint64_t{64} << 20;

struct ShapeBlock {
    std::vector<std::string> keys;
    std::string packed;
};

std::string packBlock(std::string_view bytes);
std::string unpackBlock(std::string_view packed, std::uint64_t size);

struct DesignFile {
    std::string text;
    std::vector<std::string> blocks;
};

std::string toZipBytes(const std::string& text, const std::vector<ShapeBlock>& blocks);
std::string toFileBytes(const std::string& text, const std::vector<ShapeBlock>& blocks);
DesignFile fromFileBytes(std::string_view bytes);
std::string textInFile(std::string_view bytes);

} // namespace kalve137::core
