// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/undo_stack.h"

#include <utility>

namespace kalve137::core {

UndoStack::UndoStack(std::size_t limit) : m_limit(limit) {}

void UndoStack::push(std::string label, const Document& before)
{
    if (m_saved > m_undo.size()) {
        m_saved.reset();
    }
    ++m_pushes;
    m_undo.push_back({std::move(label), before});
    if (m_undo.size() > m_limit) {
        m_undo.erase(m_undo.begin());
        ++m_dropped;
        m_saved = m_saved && *m_saved > 0 ? std::optional(*m_saved - 1) : std::nullopt;
        if (m_scope && m_scope->oldest > 0) {
            --m_scope->oldest;
        }
    }
    if (m_scope) {
        m_scope->newest = m_undo.size();
    }
    m_redo.clear();
}

std::optional<std::string> UndoStack::undoLabel() const
{
    return canUndo() ? std::optional(m_undo.back().label) : std::nullopt;
}

std::optional<std::string> UndoStack::redoLabel() const
{
    return canRedo() ? std::optional(m_redo.back().label) : std::nullopt;
}

void UndoStack::undo(Document& current)
{
    if (!canUndo()) {
        return;
    }
    Entry entry = std::move(m_undo.back());
    m_undo.pop_back();
    entry.snapshot.visibility() = current.visibility();
    m_redo.push_back({entry.label, std::move(current)});
    current = std::move(entry.snapshot);
}

void UndoStack::redo(Document& current)
{
    if (!canRedo()) {
        return;
    }
    Entry entry = std::move(m_redo.back());
    m_redo.pop_back();
    entry.snapshot.visibility() = current.visibility();
    m_undo.push_back({entry.label, std::move(current)});
    current = std::move(entry.snapshot);
}

void UndoStack::clear()
{
    m_undo.clear();
    m_redo.clear();
    m_saved.reset();
    m_scope.reset();
}

} // namespace kalve137::core
