// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/session/design_loader.h"

#include <QMetaObject>

#include <algorithm>
#include <exception>
#include <utility>

namespace kalve137::app {

DesignLoader::DesignLoader(QObject* parent) : QObject(parent) {}

DesignLoader::~DesignLoader()
{
    for (const std::shared_ptr<Run>& run : m_runs) {
        run->progress.stop();
    }
    for (const std::shared_ptr<Run>& run : m_runs) {
        if (run->thread.joinable()) {
            run->thread.join();
        }
    }
}

void DesignLoader::start(Job job)
{
    cancel();
    auto run = std::make_shared<Run>();
    m_current = run;
    m_runs.push_back(run);
    run->thread = std::thread([this, self = run.get(), job = std::move(job)] {
        std::unique_ptr<LoadedDesign> design;
        QString error;
        try {
            design = job(self->progress);
            self->progress.check();
            if (design == nullptr) {
                error = tr("The design could not be read");
            }
        } catch (const LoadCanceled&) {
            design.reset();
        } catch (const std::exception& failure) {
            error = QString::fromUtf8(failure.what());
            if (error.isEmpty()) {
                error = tr("The design could not be read");
            }
        } catch (...) {
            error = tr("The design could not be read");
        }
        if (self->progress.stopped()) {
            design.reset();
            error.clear();
        }
        std::shared_ptr<LoadedDesign> shared(std::move(design));
        QMetaObject::invokeMethod(
            this, [this, self, shared, error] { finish(self, shared, error); }, Qt::QueuedConnection);
    });
}

bool DesignLoader::cancel()
{
    if (m_current == nullptr) {
        return false;
    }
    m_current->progress.stop();
    m_current.reset();
    return true;
}

double DesignLoader::progress() const
{
    return m_current != nullptr ? m_current->progress.fraction() : 0.0;
}

void DesignLoader::finish(Run* run, const std::shared_ptr<LoadedDesign>& design, const QString& error)
{
    const auto found = std::ranges::find_if(m_runs, [run](const std::shared_ptr<Run>& r) { return r.get() == run; });
    if (found == m_runs.end()) {
        return;
    }
    const std::shared_ptr<Run> finished = std::move(*found);
    m_runs.erase(found);
    finished->thread.join();
    if (finished != m_current) {
        return;
    }
    m_current.reset();
    if (!error.isEmpty()) {
        emit failed(error);
    } else if (design != nullptr) {
        emit loaded(design);
    }
}

} // namespace kalve137::app
