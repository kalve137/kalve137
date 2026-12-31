// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "camera/camera.h"

#include <QDateTime>
#include <QImage>
#include <QJsonObject>
#include <QString>

#include <filesystem>
#include <future>
#include <string>
#include <vector>

namespace kalve137::app {

enum class FindingKind { Polish, Bug, Gap };

inline constexpr const char* kFindingFile = "finding.json";
inline constexpr const char* kFindingWindowFile = "window.png";
inline constexpr const char* kFindingViewportFile = "viewport.png";
inline constexpr const char* kFindingLogFile = "log.txt";
inline constexpr const char* kFindingDesignFile = "design.k137";
inline constexpr const char* kFindingReferenceFile = "reference.png";

struct FindingState {
    QDateTime time;
    QString view;
    QString command;
    QString selection;
    QString theme;
    camera::Camera camera;
    QImage window;
    QImage viewport;
    std::vector<std::string> log;
};

struct FindingNote {
    FindingKind kind = FindingKind::Polish;
    QString text;
    QImage reference;
    bool includeDesign = false;
};

QString toString(FindingKind kind);
std::filesystem::path findingsFolder();
std::filesystem::path newFindingFolder(const QDateTime& time);
QJsonObject findingJson(const FindingState& state, const FindingNote& note, const QString& designError);
void writeFinding(const std::filesystem::path& folder, const FindingState& state, const FindingNote& note,
                  const std::shared_future<void>& design);

} // namespace kalve137::app
