// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/recompute.h"

#include "geometry/face_names.h"

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax1.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace kalve137::core {

std::string namePrefix(FeatureId id);
std::string pickPrefix(FeatureId id, char list, int number);
std::string copyMark(BodyKey copy);
FeatureId featureOfName(const std::string& name);
FeatureId featureOfFace(const Body& body, const TopoDS_Face& face);
FeatureId featureOfEdge(const Body& body, const TopoDS_Edge& edge);
bool namesFeature(const Body& body, FeatureId id);
std::vector<BodyKey> bodiesOf(const Model& model, const Feature& feature);

std::optional<ProfilePick> profilePick(const SketchState& state, std::size_t profile);
std::vector<std::optional<std::size_t>> resolveProfiles(const SketchState& state,
                                                        const std::vector<ProfilePick>& picks);
void keyProfiles(Document& document, const Model& model);
void settle(Document& document, const Model& model);

struct PickedProfiles {
    std::vector<TopoDS_Face> faces;
    std::vector<std::vector<int>> numbers;
};

struct FaceRole {
    std::string part;
    std::optional<gp_Pnt> capAt;
};
using FaceRoles = std::function<FaceRole(const TopoDS_Face&)>;

FaceRoles extrusionRoles(const SketchState& state, const gp_Vec& from, const gp_Vec& to);
FaceRoles revolutionRoles(const SketchState& state, const gp_Ax1& axis);
geometry::FaceNames nameSolid(const TopoDS_Shape& solid, const std::vector<std::string>& picks, const FaceRoles& roles);
geometry::FaceNames olderSweepNames(const TopoDS_Shape& tool, const std::string& prefix, const SketchState& state,
                                    const PickedProfiles& picked, const FaceRoles& roles);
geometry::FaceNames nameByIndex(const TopoDS_Shape& shape, const std::string& prefix);

} // namespace kalve137::core
