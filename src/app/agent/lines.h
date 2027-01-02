// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_XYZ.hxx>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace kalve137::app::agent {

using Json = nlohmann::ordered_json;
using RequestId = std::optional<std::uint64_t>;

inline constexpr int kProtocol = 1;
inline constexpr std::size_t kMaxRequest = std::size_t{1} << 20;
inline constexpr std::size_t kMaxAnswer = std::size_t{32} << 20;
inline constexpr int kMaxDepth = 32;
inline constexpr int kMaxKeys = 256;
inline constexpr const char* kFailed = "failed";

class Refusal : public std::runtime_error {
public:
    Refusal(std::string code, const std::string& message, std::string hint = {}, Json data = nullptr);

    const std::string& code() const { return m_code; }
    Json json(std::uint64_t revision) const;

private:
    std::string m_code;
    std::string m_hint;
    Json m_data;
};

Refusal badField(const std::string& field, const std::string& message, std::string hint = {});

Json parseLine(std::string_view line);
void refuseUnknownFields(const Json& object, const std::vector<std::string_view>& known);
const std::string& textField(const Json& object, const char* field);
std::string resultLine(std::uint64_t id, Json result);
std::string errorLine(RequestId id, const Refusal& refusal, std::uint64_t revision);

Json number(double value);
Json triple(const gp_XYZ& value);
inline Json triple(const gp_Pnt& point)
{
    return triple(point.XYZ());
}
inline Json triple(const gp_Dir& direction)
{
    return triple(direction.XYZ());
}

} // namespace kalve137::app::agent
