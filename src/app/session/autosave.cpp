// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/session/autosave.h"

#include "app/session/design_session.h"
#include "app/session/paths.h"

#include "core/serialization.h"
#include "log/log.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <functional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace kalve137::app {

namespace {

constexpr int kIntervalMs = 30000;
constexpr int kBusyRetryMs = 2000;
const char* const kSourceKey = "source";
const char* const kNameKey = "name";
const char* const kSourceSizeKey = "sourceSize";
const char* const kSourceTimeKey = "sourceTime";
const char* const kUnreadableFolder = "unreadable";

std::filesystem::path recoveryFolder()
{
    return toPath(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)) / "recovery";
}

std::filesystem::path withExtension(std::filesystem::path file, const char* extension)
{
    return file.replace_extension(extension);
}

std::unique_ptr<QLockFile> makeLock(const std::filesystem::path& file)
{
    auto lock = std::make_unique<QLockFile>(toQString(withExtension(file, ".lock")));
    lock->setStaleLockTime(0);
    return lock;
}

void removeFiles(const std::filesystem::path& file)
{
    std::error_code error;
    std::filesystem::remove(file, error);
    std::filesystem::remove(withExtension(file, ".json"), error);
    std::filesystem::remove_all(core::shapeFolder(file), error);
    core::removeUnfinishedWrites(file.parent_path(), log::utf8(file.stem()), {});
}

QJsonObject noteOf(const DesignSession& session)
{
    QJsonObject note{{kSourceKey, toQString(session.path())}, {kNameKey, session.displayName()}};
    if (const std::optional<core::FileStamp>& stamp = session.onDisk()) {
        note[kSourceSizeKey] = static_cast<qint64>(stamp->size);
        note[kSourceTimeKey] = static_cast<qint64>(stamp->time.time_since_epoch().count());
    }
    return note;
}

std::optional<core::FileStamp> stampIn(const QJsonObject& note)
{
    using Time = std::filesystem::file_time_type;
    if (!note.contains(kSourceTimeKey)) {
        return std::nullopt;
    }
    return core::FileStamp{static_cast<std::uintmax_t>(note.value(kSourceSizeKey).toInteger()),
                           Time(Time::duration(note.value(kSourceTimeKey).toInteger()))};
}

std::filesystem::path placeAside(const std::filesystem::path& file)
{
    const std::filesystem::path folder = file.parent_path() / kUnreadableFolder;
    std::filesystem::path kept = folder / file.filename();
    std::error_code error;
    for (int number = 1; std::filesystem::exists(kept, error); ++number) {
        kept = folder / file.stem();
        kept += "-" + std::to_string(number) + core::kDesignExtension;
    }
    return kept;
}

bool isReadable(const std::filesystem::path& file)
{
    try {
        core::readFile(file);
        return true;
    } catch (const std::runtime_error&) {
        return false;
    }
}

void copyOrMoveUnreadable(const std::filesystem::path& file, const std::filesystem::path& target)
{
    std::error_code error;
    std::filesystem::copy_file(file, target, std::filesystem::copy_options::overwrite_existing, error);
    if (error && isReadable(file)) {
        throw std::filesystem::filesystem_error("copy_file", file, target, error);
    }
    if (error) {
        std::filesystem::rename(file, target);
    }
}

std::filesystem::path setAside(const std::filesystem::path& file)
{
    const std::filesystem::path kept = placeAside(file);
    const std::filesystem::path shapes = core::shapeFolder(file);
    const std::filesystem::path keptShapes = core::shapeFolder(kept);
    std::error_code error;
    std::filesystem::create_directories(kept.parent_path(), error);
    if (std::filesystem::exists(shapes, error)) {
        std::filesystem::rename(shapes, keptShapes, error);
        if (error) {
            return file;
        }
    }
    std::filesystem::rename(file, kept, error);
    if (error) {
        std::filesystem::rename(keptShapes, shapes, error);
        return file;
    }
    std::filesystem::rename(withExtension(file, ".json"), withExtension(kept, ".json"), error);
    return kept;
}

} // namespace

Autosave::Autosave(DesignSession& session, QObject* parent) : QObject(parent), m_session(session)
{
    m_file = recoveryFolder() / toPath(QUuid::createUuid().toString(QUuid::WithoutBraces) + core::kDesignExtension);
    m_lock = makeLock(m_file);
    claimFile();
    m_shapes.setFolder(core::shapeFolder(m_file));

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(kIntervalMs);
    connect(m_timer, &QTimer::timeout, this, &Autosave::write);
    connect(&m_session, &DesignSession::fileStateChanged, this, [this] {
        if (!m_session.isDirty()) {
            if (!holdsUndoneWork()) {
                discard();
            }
        } else if (!m_timer->isActive()) {
            m_timer->start();
        }
    });
}

bool Autosave::holdsUndoneWork() const
{
    const core::UndoStack& steps = m_session.undoStack();
    return steps.holdsRedo() && m_written && m_written->pushes == steps.pushes() &&
           m_written->position > steps.position();
}

void Autosave::claimFile()
{
    std::error_code error;
    std::filesystem::create_directories(m_file.parent_path(), error);
    if (!m_lock->isLocked()) {
        m_lock->tryLock(0);
    }
}

Autosave::~Autosave()
{
    waitForWrite();
}

void Autosave::discard()
{
    m_timer->stop();
    m_written.reset();
    waitForWrite();
    removeFiles(m_file);
}

void Autosave::takeOver(Recovery& recovery)
{
    discard();
    m_file = recovery.file;
    m_lock = std::move(recovery.lock);
    m_shapes.setFolder(core::shapeFolder(m_file));
}

void Autosave::waitForWrite()
{
    if (m_writing.valid()) {
        m_writing.wait();
    }
}

void Autosave::writeNow()
{
    waitForWrite();
    write();
    waitForWrite();
}

void Autosave::write()
{
    if (holdsUndoneWork()) {
        return;
    }
    if (!m_session.isDirty()) {
        discard();
        return;
    }
    m_timer->setInterval(kIntervalMs);
    if (m_writing.valid() && m_writing.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        m_timer->start(kBusyRetryMs);
        return;
    }
    claimFile();
    m_written = {m_session.undoStack().pushes(), m_session.undoStack().position()};
    m_writing = std::async(std::launch::async, [this, document = m_session.document(), note = noteOf(m_session)] {
        bool complete = false;
        try {
            core::saveDesign(document, m_file, m_shapes);
            m_shapes.prune(core::peekDesign(m_file).shapes);
            core::writeFileAtomically(withExtension(m_file, ".json"), QJsonDocument(note).toJson().toStdString());
            complete = true;
        } catch (const std::exception& error) {
            K137_WARN(Io, "Autosave failed: {}", error.what());
        }
        QMetaObject::invokeMethod(this, [this, complete] { onWritten(complete); }, Qt::QueuedConnection);
    });
}

void Autosave::onWritten(bool complete)
{
    if (complete) {
        m_failing = false;
        return;
    }
    m_written.reset();
    if (!m_session.isDirty()) {
        return;
    }
    if (!m_timer->isActive()) {
        m_timer->start();
    }
    if (!std::exchange(m_failing, true)) {
        emit failed();
    }
}

std::shared_future<void> Autosave::writeCopy(const std::filesystem::path& file)
{
    m_writing = std::async(std::launch::async, [previous = m_writing, document = m_session.document(), file] {
        if (previous.valid()) {
            previous.wait();
        }
        core::ShapeStore shapes;
        core::saveDesign(document, file, shapes);
    });
    return m_writing;
}

FoundRecoveries Autosave::findRecoveries()
{
    FoundRecoveries found;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(recoveryFolder(), error)) {
        if (!entry.is_regular_file(error)) {
            continue;
        }
        if (entry.path().extension() == ".lock") {
            if (!std::filesystem::exists(withExtension(entry.path(), core::kDesignExtension), error)) {
                makeLock(entry.path())->tryLock(0);
            }
            continue;
        }
        if (entry.path().extension() != core::kDesignExtension) {
            continue;
        }
        std::unique_ptr<QLockFile> lock = makeLock(entry.path());
        if (!lock->tryLock(0)) {
            continue;
        }
        const QFileInfo info(toQString(entry.path()));
        if (!info.exists()) {
            continue;
        }
        Recovery recovery;
        QFile file(toQString(withExtension(entry.path(), ".json")));
        if (file.open(QIODevice::ReadOnly)) {
            const QJsonObject note = QJsonDocument::fromJson(file.readAll()).object();
            recovery.source = toPath(note.value(kSourceKey).toString());
            recovery.name = note.value(kNameKey).toString();
            recovery.onDisk = stampIn(note);
        }
        if (recovery.name.isEmpty()) {
            recovery.name = tr("Untitled");
        }
        file.close();
        try {
            core::ShapeStore shapes(core::shapeFolder(entry.path()));
            recovery.document = core::loadDesign(entry.path(), shapes);
            recovery.lacksShapes = shapes.lost() > 0;
        } catch (const std::exception& failure) {
            const std::filesystem::path kept = setAside(entry.path());
            K137_WARN(Io, "Recovery {} could not be read and is kept in {}: {}", log::utf8(entry.path().filename()),
                      log::utf8(kept), failure.what());
            found.unreadable.push_back({recovery.name, kept, QString::fromUtf8(failure.what())});
            continue;
        }
        recovery.savedAt = info.lastModified();
        recovery.lock = std::move(lock);
        recovery.file = entry.path();
        found.newestFirst.push_back(std::move(recovery));
    }
    std::ranges::sort(found.newestFirst, std::ranges::greater{}, &Recovery::savedAt);
    return found;
}

void Autosave::keepCopy(const std::filesystem::path& recovery)
{
    const std::filesystem::path kept = placeAside(recovery);
    const std::filesystem::path shapes = core::shapeFolder(recovery);
    const std::filesystem::path keptShapes = core::shapeFolder(kept);
    try {
        std::filesystem::create_directories(keptShapes);
        if (std::filesystem::exists(shapes)) {
            for (const auto& entry : std::filesystem::directory_iterator(shapes)) {
                copyOrMoveUnreadable(entry.path(), keptShapes / entry.path().filename());
            }
        }
        std::filesystem::copy_file(recovery, kept);
        std::error_code unnamed;
        std::filesystem::copy_file(withExtension(recovery, ".json"), withExtension(kept, ".json"), unnamed);
    } catch (const std::filesystem::filesystem_error& error) {
        K137_WARN(Io, "Recovery {} could not be copied: {}", log::utf8(recovery.filename()), error.what());
        throw std::runtime_error(
            tr("Some shapes could not be read and the recovery could not be copied. It is offered again at the next "
               "start")
                .toStdString());
    }
    K137_WARN(Io, "Recovery {} lacks shapes and is kept as it was in {}", log::utf8(recovery.filename()),
              log::utf8(kept));
}

void Autosave::remove(const Recovery& recovery)
{
    removeFiles(recovery.file);
}

} // namespace kalve137::app
