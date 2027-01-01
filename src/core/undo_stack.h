// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/document.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace kalve137::core {

class UndoStack {
public:
    explicit UndoStack(std::size_t limit = 200);

    void push(std::string label, const Document& before);

    void beginScope() { m_scope = Scope{m_undo.size(), m_undo.size()}; }
    void endScope() { m_scope.reset(); }

    bool canUndo() const { return m_undo.size() > (m_scope ? m_scope->oldest : 0); }
    bool canRedo() const { return !m_redo.empty() && (!m_scope || m_undo.size() < m_scope->newest); }
    std::optional<std::string> undoLabel() const;
    std::optional<std::string> redoLabel() const;

    bool holdsRedo() const { return !m_redo.empty(); }
    std::size_t position() const { return m_dropped + m_undo.size(); }
    std::size_t pushes() const { return m_pushes; }

    void undo(Document& current);
    void redo(Document& current);
    void clear();

    void markSaved() { m_saved = m_undo.size(); }
    bool isSaved() const { return m_saved == m_undo.size(); }

private:
    struct Entry {
        std::string label;
        Document snapshot;
    };
    struct Scope {
        std::size_t oldest = 0;
        std::size_t newest = 0;
    };

    std::vector<Entry> m_undo;
    std::vector<Entry> m_redo;
    std::size_t m_limit;
    std::size_t m_dropped = 0;
    std::size_t m_pushes = 0;
    std::optional<std::size_t> m_saved = 0;
    std::optional<Scope> m_scope;
};

} // namespace kalve137::core
