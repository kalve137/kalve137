// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/shape_lock.h"

#include <cassert>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace kalve137::geometry {

namespace {

class TurnLock {
public:
    void lockShared()
    {
        std::unique_lock lock(m_mutex);
        const std::uint64_t turn = m_nextTurn++;
        m_changed.wait(lock, [&] { return m_turn == turn; });
        ++m_sharing;
        ++m_turn;
        m_changed.notify_all();
    }

    void unlockShared()
    {
        const std::scoped_lock lock(m_mutex);
        --m_sharing;
        m_changed.notify_all();
    }

    void lock()
    {
        std::unique_lock lock(m_mutex);
        const std::uint64_t turn = m_nextTurn++;
        m_changed.wait(lock, [&] { return m_turn == turn && m_sharing == 0; });
    }

    void unlock()
    {
        const std::scoped_lock lock(m_mutex);
        ++m_turn;
        m_changed.notify_all();
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::uint64_t m_nextTurn = 0;
    std::uint64_t m_turn = 0;
    int m_sharing = 0;
};

TurnLock g_shapes;
thread_local int g_changeDepth = 0;

} // namespace

ShapeChangeLock::ShapeChangeLock()
{
    if (g_changeDepth == 0) {
        g_shapes.lockShared();
    }
    ++g_changeDepth;
}

ShapeChangeLock::~ShapeChangeLock()
{
    if (--g_changeDepth == 0) {
        g_shapes.unlockShared();
    }
}

ShapeWriteLock::ShapeWriteLock()
{
    assert(g_changeDepth == 0);
    g_shapes.lock();
}

ShapeWriteLock::~ShapeWriteLock()
{
    g_shapes.unlock();
}

} // namespace kalve137::geometry
