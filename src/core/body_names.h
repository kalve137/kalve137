// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/recompute.h"

#include "geometry/face_names.h"

#include <BRepTools_History.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace kalve137::core {

template <typename Op>
auto onBody(const Body& body, Op&& op)
{
    try {
        return op();
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(body.name + ": " + error.what());
    }
}

void followColors(Body& body, const TopoDS_Shape& shape, const BRepTools_History& history);
void giveOwnFaces(Body& body);
void reshape(Body& body, const TopoDS_Shape& shape, const BRepTools_History& history, FeatureId id,
             const TopoDS_Shape& tool = {}, const geometry::FaceNames& toolNames = {});
void absorb(Body& body, Body& other, FeatureId id);
bool combineWith(Body& body, Body& tool, Operation operation, FeatureId id);
void markNames(Body& body, const std::string& mark);
Body copyOf(const Body& body, BodyKey key);
void turnBody(Body& body, const gp_Trsf& placement);
void patternBody(Body& body, const std::vector<gp_Trsf>& placements, FeatureId id);
std::pair<TopoDS_Shape, geometry::FaceNames> joinNamed(FeatureId id, const std::vector<TopoDS_Shape>& shapes,
                                                       const std::vector<geometry::FaceNames>& names);

} // namespace kalve137::core
