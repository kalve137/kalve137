// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/document.h"
#include "core/history.h"
#include "core/shape_store.h"

#include <QDateTime>
#include <QLockFile>
#include <QObject>
#include <QString>

#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <vector>

class QTimer;

namespace kalve137::app {

class DesignSession;

struct Recovery {
    core::Document document;
    std::filesystem::path source;
    std::optional<core::FileStamp> onDisk;
    QString name;
    QDateTime savedAt;
    std::unique_ptr<QLockFile> lock;
    std::filesystem::path file;
    bool lacksShapes = false;
};

struct UnreadableRecovery {
    QString name;
    std::filesystem::path file;
    QString reason;
};

struct FoundRecoveries {
    std::vector<Recovery> newestFirst;
    std::vector<UnreadableRecovery> unreadable;
};

class Autosave : public QObject {
    Q_OBJECT

public:
    explicit Autosave(DesignSession& session, QObject* parent = nullptr);
    ~Autosave() override;

    void discard();
    void writeNow();
    void waitForWrite();
    void takeOver(Recovery& recovery);
    std::shared_future<void> writeCopy(const std::filesystem::path& file);

    static FoundRecoveries findRecoveries();
    static void keepCopy(const std::filesystem::path& recovery);
    static void remove(const Recovery& recovery);

signals:
    void failed();

private:
    struct Written {
        std::size_t pushes = 0;
        std::size_t position = 0;
    };

    void claimFile();
    void write();
    void onWritten(bool complete);
    bool holdsUndoneWork() const;

    DesignSession& m_session;
    QTimer* m_timer = nullptr;
    std::filesystem::path m_file;
    std::unique_ptr<QLockFile> m_lock;
    core::ShapeStore m_shapes;
    std::shared_future<void> m_writing;
    std::optional<Written> m_written;
    bool m_failing = false;
};

} // namespace kalve137::app
