// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/diagnostics/finding.h"

#include "app/diagnostics/diagnostics.h"
#include "app/session/paths.h"

#include "log/log.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

#include <exception>
#include <stdexcept>
#include <system_error>

namespace kalve137::app {

namespace {

constexpr int kMaxSameSecondFolders = 100;

QJsonArray toJson(const camera::Vec3& v)
{
    return {v.x, v.y, v.z};
}

QJsonObject cameraJson(const camera::Camera& camera)
{
    return {
        {"eye", toJson(camera.eye())},         {"center", toJson(camera.center())},
        {"up", toJson(camera.up())},           {"projection", camera.isOrthographic() ? "orthographic" : "perspective"},
        {"scale", camera.orthographicScale()}, {"fovY", camera.fovY()},
    };
}

void saveImage(const QImage& image, const std::filesystem::path& file)
{
    if (!image.save(toQString(file), "PNG")) {
        throw std::runtime_error("Could not write " + log::utf8(file.filename()));
    }
}

void saveBytes(const QByteArray& bytes, const std::filesystem::path& file)
{
    QSaveFile out(toQString(file));
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit()) {
        throw std::runtime_error("Could not write " + log::utf8(file.filename()));
    }
}

} // namespace

QString toString(FindingKind kind)
{
    switch (kind) {
    case FindingKind::Polish:
        return QStringLiteral("polish");
    case FindingKind::Bug:
        return QStringLiteral("bug");
    case FindingKind::Gap:
        return QStringLiteral("gap");
    }
    return QStringLiteral("polish");
}

std::filesystem::path findingsFolder()
{
    return diagnostics::logFolder().parent_path() / "findings";
}

std::filesystem::path newFindingFolder(const QDateTime& time)
{
    const std::filesystem::path root = findingsFolder();
    std::filesystem::create_directories(root);
    const QString stamp = time.toString(QStringLiteral("yyyyMMdd-HHmmss"));
    for (int i = 1; i <= kMaxSameSecondFolders; ++i) {
        const std::filesystem::path folder = root / toPath(i == 1 ? stamp : QStringLiteral("%1-%2").arg(stamp).arg(i));
        if (std::filesystem::create_directory(folder)) {
            return folder;
        }
    }
    throw std::runtime_error("Too many findings in one second");
}

QJsonObject findingJson(const FindingState& state, const FindingNote& note, const QString& designError)
{
    QJsonArray files{kFindingWindowFile, kFindingViewportFile, kFindingLogFile};
    if (note.includeDesign && designError.isEmpty()) {
        files.append(kFindingDesignFile);
    }
    if (!note.reference.isNull()) {
        files.append(kFindingReferenceFile);
    }
    QJsonObject json{
        {"time", state.time.toString(Qt::ISODateWithMs)},
        {"version", KALVE137_VERSION},
        {"build", KALVE137_GIT_HASH},
        {"view", state.view},
        {"command", state.command},
        {"selection", state.selection},
        {"camera", cameraJson(state.camera)},
        {"theme", state.theme},
        {"kind", toString(note.kind)},
        {"note", note.text.trimmed()},
        {"files", files},
        {"system", diagnostics::systemInfo()},
    };
    if (!designError.isEmpty()) {
        json.insert("designError", designError);
    }
    return json;
}

void writeFinding(const std::filesystem::path& folder, const FindingState& state, const FindingNote& note,
                  const std::shared_future<void>& design)
{
    saveImage(state.window, folder / kFindingWindowFile);
    saveImage(state.viewport, folder / kFindingViewportFile);
    if (!note.reference.isNull()) {
        saveImage(note.reference, folder / kFindingReferenceFile);
    }
    QByteArray log;
    for (const std::string& line : state.log) {
        log.append(line.data(), static_cast<qsizetype>(line.size()));
    }
    saveBytes(log, folder / kFindingLogFile);
    QString designError;
    if (design.valid()) {
        try {
            design.get();
        } catch (const std::exception& error) {
            designError = QString::fromUtf8(error.what());
        }
    }
    saveBytes(QJsonDocument(findingJson(state, note, designError)).toJson(), folder / kFindingFile);
    if (!designError.isEmpty()) {
        throw std::runtime_error("The design copy failed: " + designError.toStdString());
    }
}

} // namespace kalve137::app
