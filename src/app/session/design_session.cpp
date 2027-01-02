// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/session/design_session.h"

#include "app/session/paths.h"
#include "core/naming.h"
#include "core/parameter_table.h"

#include "log/log.h"

#include <QElapsedTimer>

#include <set>
#include <utility>

namespace kalve137::app {

namespace {

bool isActive(const core::Document& document, const core::Feature& feature)
{
    return !feature.suppressed && !document.isRolledBack(feature.id);
}

bool movesTimeline(const core::Document& before, const core::Document& after)
{
    for (const core::Feature& feature : after.features()) {
        const core::Feature* earlier = before.find(feature.id);
        if (earlier != nullptr && isActive(before, *earlier) != isActive(after, feature)) {
            return true;
        }
    }
    return false;
}

} // namespace

DesignSession::DesignSession(QObject* parent) : QObject(parent)
{
    rebuild();
}

bool DesignSession::edit(const QString& label, const std::function<void(core::Document&)>& change)
{
    const std::optional<core::ExpressionError> error = tryEdit(label, [&change](core::Document& document) {
        change(document);
        return std::optional<core::ExpressionError>();
    });
    if (error) {
        QString text = QString::fromStdString(error->message);
        if (!error->hint.empty()) {
            text += QStringLiteral(". ") + QString::fromStdString(error->hint);
        }
        emit editRefused(text);
    }
    return !error;
}

std::optional<core::ExpressionError>
DesignSession::tryEdit(const QString& label,
                       const std::function<std::optional<core::ExpressionError>(core::Document&)>& change)
{
    core::Document candidate = m_document;
    core::settle(candidate, m_model);
    std::optional<core::ExpressionError> error = change(candidate);
    if (!error) {
        core::reconcileExpressions(m_document, candidate);
        error = core::applyParameters(candidate, &m_document);
    }
    if (error) {
        K137_INFO(App, "Edit refused: {}: {}", label.toStdString(), error->message);
        return error;
    }
    const core::Document before = std::exchange(m_document, std::move(candidate));
    core::Visibility& visibility = m_document.visibility() = before.visibility();
    const auto isUndone = [&before](core::FeatureId id) { return id >= before.nextId(); };
    const auto isUndoneCopy = [&before](const core::BodyKey& key) {
        const core::Feature* feature = before.find(key.feature);
        const auto* move = feature != nullptr ? std::get_if<core::MoveFeature>(&feature->data) : nullptr;
        return move != nullptr && key.part >= move->bodies.next();
    };
    std::erase_if(visibility.features, [&](const auto& item) { return isUndone(item.first); });
    std::erase_if(visibility.hiddenBodies,
                  [&](const core::BodyKey& key) { return isUndone(key.feature) || isUndoneCopy(key); });
    K137_INFO(App, "Edit: {}", label.toStdString());
    m_undo.push(label.toStdString(), before);
    if (movesTimeline(before, m_document)) {
        jump();
    }
    rebuild();
    return std::nullopt;
}

QString DesignSession::undoLabel() const
{
    return QString::fromStdString(m_undo.undoLabel().value_or(std::string{}));
}

QString DesignSession::redoLabel() const
{
    return QString::fromStdString(m_undo.redoLabel().value_or(std::string{}));
}

void DesignSession::undo()
{
    if (!m_undo.canUndo()) {
        return;
    }
    K137_INFO(App, "Undo: {}", m_undo.undoLabel().value_or(std::string{}));
    m_undo.undo(m_document);
    jump();
    rebuild();
}

void DesignSession::redo()
{
    if (!m_undo.canRedo()) {
        return;
    }
    K137_INFO(App, "Redo: {}", m_undo.redoLabel().value_or(std::string{}));
    m_undo.redo(m_document);
    jump();
    rebuild();
}

void DesignSession::reset(core::Document document, std::filesystem::path path)
{
    m_document = std::move(document);
    m_path = std::move(path);
    m_copyOf.clear();
    m_onDisk = core::stampOf(m_path);
    K137_INFO(App, "Design reset to {} with {} features", m_path.empty() ? "a new design" : log::utf8(m_path),
              m_document.features().size());
    m_undo.clear();
    m_undo.markSaved();
    m_visibilityUnsaved = false;
    jump();
    rebuild();
    emit visibilityChanged();
}

void DesignSession::adopt(LoadedDesign& design, bool dirty)
{
    m_document = std::move(design.document);
    m_path = std::move(design.path);
    m_copyOf = std::move(design.copyOf);
    m_onDisk = design.onDisk;
    K137_INFO(App, "Design replaced by {} with {} features", m_path.empty() ? "a new design" : log::utf8(m_path),
              m_document.features().size());
    m_undo.clear();
    if (!dirty) {
        m_undo.markSaved();
    }
    m_visibilityUnsaved = false;
    jump();
    m_faces = std::move(design.faces);
    m_snapshots = std::move(design.snapshots);
    m_model = std::move(design.model);
    m_recomputeMs = design.recomputeMs;
    publish();
    emit visibilityChanged();
}

void DesignSession::markSaved(std::filesystem::path path, std::optional<core::FileStamp> written)
{
    m_path = std::move(path);
    m_copyOf.clear();
    m_onDisk = written ? written : core::stampOf(m_path);
    m_undo.markSaved();
    m_visibilityUnsaved = false;
    emit fileStateChanged();
}

bool DesignSession::isChangedOutside() const
{
    const std::optional<core::FileStamp> now = core::stampOf(m_path);
    return now && now != m_onDisk;
}

QString DesignSession::displayName() const
{
    return homePath().empty() ? tr("Untitled") : toQString(homePath().stem());
}

gp_Ax3 DesignSession::sketchPlane(core::FeatureId sketch) const
{
    if (auto state = m_model.sketches.find(sketch); state != m_model.sketches.end()) {
        return state->second.plane;
    }
    const core::Feature* feature = m_document.find(sketch);
    const auto* data = feature != nullptr ? std::get_if<core::SketchFeature>(&feature->data) : nullptr;
    return data != nullptr ? data->plane : core::originPlane(core::OriginPlane::XY);
}

void DesignSession::setVisible(core::FeatureId id, bool visible)
{
    if (isVisible(id) == visible) {
        return;
    }
    m_document.visibility().features[id] = visible;
    markVisibilityUnsaved();
    emit visibilityChanged();
}

void DesignSession::setBodyVisible(core::BodyKey key, bool visible)
{
    setBodiesVisible({key}, visible);
}

void DesignSession::setBodiesVisible(const std::vector<core::BodyKey>& keys, bool visible)
{
    std::set<core::BodyKey>& hidden = m_document.visibility().hiddenBodies;
    std::vector<core::BodyKey> changed;
    for (const core::BodyKey& key : keys) {
        if (isBodyVisible(key) == visible) {
            continue;
        }
        if (visible) {
            hidden.erase(key);
        } else {
            hidden.insert(key);
        }
        changed.push_back(key);
    }
    if (!changed.empty()) {
        markVisibilityUnsaved();
        emit bodiesVisibilityChanged(changed, visible);
    }
}

void DesignSession::setOriginVisible(bool visible)
{
    if (isOriginVisible() == visible) {
        return;
    }
    m_document.visibility().origin = visible;
    markVisibilityUnsaved();
    emit visibilityChanged();
}

void DesignSession::markVisibilityUnsaved()
{
    m_visibilityUnsaved = true;
    emit fileStateChanged();
}

void DesignSession::jump()
{
    m_snapshots.clear();
    m_faces.clear();
    emit historyJumped();
}

void DesignSession::rebuild()
{
    QElapsedTimer timer;
    timer.start();
    m_model = core::recompute(m_document, &m_faces);
    m_recomputeMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
    publish();
}

void DesignSession::publish()
{
    for (const core::Feature& feature : m_document.features()) {
        const core::FeatureStatus& status = m_model.status.at(feature.id);
        if (status.health == core::FeatureHealth::Failed) {
            K137_WARN(Core, "{} failed: {}", feature.name, status.message);
        }
    }
    emit fileStateChanged();
    emit changed();
}

} // namespace kalve137::app
