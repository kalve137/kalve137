// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include <functional>
#include <limits>
#include <optional>
#include <utility>

namespace kalve137::geometry {

std::optional<std::pair<gp_Pnt, gp_Pnt>> closestPoints(const TopoDS_Shape& a, const TopoDS_Shape& b,
                                                       const std::function<bool()>& stopped = {},
                                                       double reach = std::numeric_limits<double>::max());

} // namespace kalve137::geometry
