// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/session/design_load.h"

#include <QObject>
#include <QString>

#include <functional>
#include <memory>
#include <thread>
#include <vector>

namespace kalve137::app {

class DesignLoader : public QObject {
    Q_OBJECT

public:
    using Job = std::function<std::unique_ptr<LoadedDesign>(LoadProgress&)>;

    explicit DesignLoader(QObject* parent = nullptr);
    ~DesignLoader() override;
    DesignLoader(const DesignLoader&) = delete;
    DesignLoader& operator=(const DesignLoader&) = delete;
    DesignLoader(DesignLoader&&) = delete;
    DesignLoader& operator=(DesignLoader&&) = delete;

    void start(Job job);
    bool cancel();
    bool isBusy() const { return m_current != nullptr; }
    double progress() const;

signals:
    void loaded(const std::shared_ptr<LoadedDesign>& design);
    void failed(const QString& message);

private:
    struct Run {
        LoadProgress progress;
        std::thread thread;
    };

    void finish(Run* run, const std::shared_ptr<LoadedDesign>& design, const QString& error);

    std::shared_ptr<Run> m_current;
    std::vector<std::shared_ptr<Run>> m_runs;
};

} // namespace kalve137::app
