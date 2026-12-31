// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

namespace kalve137::geometry {

class ShapeChangeLock {
public:
    ShapeChangeLock();
    ~ShapeChangeLock();
    ShapeChangeLock(const ShapeChangeLock&) = delete;
    ShapeChangeLock& operator=(const ShapeChangeLock&) = delete;
};

class ShapeWriteLock {
public:
    ShapeWriteLock();
    ~ShapeWriteLock();
    ShapeWriteLock(const ShapeWriteLock&) = delete;
    ShapeWriteLock& operator=(const ShapeWriteLock&) = delete;
};

} // namespace kalve137::geometry
