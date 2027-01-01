// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/session/design_load.h"
#include "core/document.h"
#include "core/history.h"
#include "core/recompute.h"
#include "core/references.h"
#include "core/snapshot_cache.h"
#include "core/undo_stack.h"
#include "pick/scene_rays.h"

#include <QObject>
#include <QString>

#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

namespace kalve137::app {

class DesignSession : public QObject {
    Q_OBJECT

public:
    explicit DesignSession(QObject* parent = nullptr);

    const core::Document& document() const { return m_document; }
    const core::Model& model() const { return m_model; }
    double lastRecomputeMs() const { return m_recomputeMs; }
    core::SnapshotCache& snapshots() { return m_snapshots; }
    pick::SceneRays& rays() { return m_rays; }
    gp_Ax3 sketchPlane(core::FeatureId sketch) const;

    bool edit(const QString& label, const std::function<void(core::Document&)>& change);
    std::optional<core::ExpressionError>
    tryEdit(const QString& label, const std::function<std::optional<core::ExpressionError>(core::Document&)>& change);
    bool canUndo() const { return m_undo.canUndo(); }
    bool canRedo() const { return m_undo.canRedo(); }
    QString undoLabel() const;
    QString redoLabel() const;
    void undo();
    void redo();
    const core::UndoStack& undoStack() const { return m_undo; }
    void beginUndoScope() { m_undo.beginScope(); }
    void endUndoScope() { m_undo.endScope(); }

    void reset(core::Document document, std::filesystem::path path);
    void adopt(LoadedDesign& design, bool dirty);
    const std::filesystem::path& path() const { return m_path; }
    const std::filesystem::path& homePath() const { return m_path.empty() ? m_copyOf : m_path; }
    bool isDirty() const { return m_visibilityUnsaved || !m_undo.isSaved(); }
    void markSaved(std::filesystem::path path, std::optional<core::FileStamp> written = std::nullopt);
    const std::optional<core::FileStamp>& onDisk() const { return m_onDisk; }
    bool isChangedOutside() const;
    bool isMissing() const { return !m_path.empty() && !core::stampOf(m_path); }
    QString displayName() const;

    bool isVisible(core::FeatureId id) const { return m_document.isVisible(id); }
    void setVisible(core::FeatureId id, bool visible);
    bool isBodyVisible(core::BodyKey key) const { return !m_document.visibility().hiddenBodies.contains(key); }
    void setBodyVisible(core::BodyKey key, bool visible);
    void setBodiesVisible(const std::vector<core::BodyKey>& keys, bool visible);
    bool isOriginVisible() const { return m_document.visibility().origin; }
    void setOriginVisible(bool visible);

signals:
    void changed();
    void fileStateChanged();
    void visibilityChanged();
    void bodiesVisibilityChanged(const std::vector<core::BodyKey>& keys, bool visible);
    void historyJumped();
    void editRefused(const QString& message);

private:
    void rebuild();
    void publish();
    void jump();
    void markVisibilityUnsaved();

    core::Document m_document;
    core::Model m_model;
    core::FaceLookup m_faces;
    core::SnapshotCache m_snapshots;
    pick::SceneRays m_rays;
    core::UndoStack m_undo;
    std::filesystem::path m_path;
    std::filesystem::path m_copyOf;
    std::optional<core::FileStamp> m_onDisk;
    bool m_visibilityUnsaved = false;
    double m_recomputeMs = 0.0;
};

} // namespace kalve137::app
