// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QString>

#include <exception>
#include <filesystem>
#include <functional>

class QWidget;

namespace kalve137::app {

QString defaultFolder();
void rememberFolder(const std::filesystem::path& folder);

void reportFailure(QWidget* parent, const QString& title, const QString& message);
void reportFailure(QWidget* parent, const QString& title, const std::exception& error);

std::filesystem::path askSavePath(QWidget* parent, const QString& title, QString suggested, const QString& filter,
                                  const std::function<std::filesystem::path(std::filesystem::path)>& withEnding);

} // namespace kalve137::app
