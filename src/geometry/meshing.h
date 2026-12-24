// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "snapshot/chord.h"

#include <TopoDS_Shape.hxx>

#include <exception>
#include <functional>

namespace kalve137::geometry {

class MeshStopped : public std::exception {
public:
    const char* what() const noexcept override { return "Meshing was stopped"; }
};

inline constexpr double kDisplayDeviationCoefficient = snapshot::kDeviationCoefficient;
inline constexpr double kDisplayDeviationAngle = snapshot::kDeviationAngle;

double displayDeflection(const TopoDS_Shape& shape);

void ensureMesh(const TopoDS_Shape& shape, const std::function<bool()>& stopped = {});

} // namespace kalve137::geometry
