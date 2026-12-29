// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "geometry/shape_lock.h"
#include "log/log.h"

#include <Standard_Failure.hxx>
#include <TopoDS_Shape.hxx>

class BRepAlgoAPI_BuilderAlgo;

namespace kalve137::geometry {

[[noreturn]] void fail(const char* what);
void requireWhole(const BRepAlgoAPI_BuilderAlgo& op, const char* what);

template <typename Op>
auto attempted(const char* what, Op&& op)
{
    try {
        return op();
    } catch (const Standard_Failure& failure) {
        K137_DEBUG(Geometry, "{}: OCCT failure {}", what, failure.what() != nullptr ? failure.what() : "");
        fail(what);
    }
}

template <typename Op>
auto locked(const char* what, Op&& op)
{
    const ShapeChangeLock lock;
    return attempted(what, op);
}

template <typename Op>
TopoDS_Shape guarded(const char* what, Op&& op)
{
    return locked(what, [&] {
        TopoDS_Shape result = op();
        if (result.IsNull()) {
            K137_DEBUG(Geometry, "{}: the result is empty", what);
            fail(what);
        }
        return result;
    });
}

} // namespace kalve137::geometry
