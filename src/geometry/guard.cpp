// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/guard.h"

#include <BOPAlgo_Alerts.hxx>
#include <BRepAlgoAPI_BuilderAlgo.hxx>
#include <Standard_Type.hxx>

#include <stdexcept>

namespace kalve137::geometry {

void fail(const char* what)
{
    throw std::runtime_error(what);
}

void requireWhole(const BRepAlgoAPI_BuilderAlgo& op, const char* what)
{
    if (!op.IsDone() || op.HasErrors()) {
        fail(what);
    }
    for (const Handle(Standard_Type)& lost :
         {STANDARD_TYPE(BOPAlgo_AlertFaceBuilderUnusedEdges), STANDARD_TYPE(BOPAlgo_AlertShellSplitterFailed),
          STANDARD_TYPE(BOPAlgo_AlertSolidBuilderFailed), STANDARD_TYPE(BOPAlgo_AlertSolidBuilderUnusedFaces)}) {
        if (op.HasWarning(lost)) {
            K137_DEBUG(Geometry, "{}: {}", what, lost->Name());
            fail(what);
        }
    }
}

} // namespace kalve137::geometry
