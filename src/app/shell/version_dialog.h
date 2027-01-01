// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QString>

#include <filesystem>
#include <optional>
#include <vector>

class QWidget;

namespace kalve137::app {

struct ListedVersion {
    std::filesystem::path file;
    QString text;
    bool readable = false;
};

std::vector<ListedVersion> listVersions(const std::filesystem::path& design);

std::optional<std::filesystem::path> chooseVersion(QWidget* parent, const std::filesystem::path& design);

std::optional<std::filesystem::path> offerVersions(QWidget* parent, const QString& design,
                                                   const std::vector<ListedVersion>& versions, const QString& title,
                                                   const QString& failure);

} // namespace kalve137::app
