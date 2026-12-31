// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/document.h"

#include "geometry/face_names.h"

#include "sketch/solver.h"

#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pnt.hxx>
#include <gp_Quaternion.hxx>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace kalve137::core {

struct NameTurns {
    int made = 0;
    int split = 0;
    int changed = 0;
};

struct Body {
    FeatureId id = 0;
    std::string name;
    TopoDS_Shape shape;
    std::optional<geometry::Color> color;
    geometry::FaceColors faceColors;
    int part = 0;
    std::vector<std::string> path;
    geometry::FaceNames faceNames;
    geometry::FaceNames oldNames;
    gp_Quaternion turn;
    int turns = 0;
    std::map<std::string, NameTurns> nameTurns;
    std::set<BodyKey> joined;
    std::map<std::pair<FeatureId, BodyKey>, std::set<BodyKey>> joinedBeforeCut;

    BodyKey key() const { return {id, part}; }
};

struct SketchState {
    gp_Ax3 plane;
    std::vector<TopoDS_Face> profiles;
    sketch::SolveResult solve;
    sketch::Sketch solved;
    std::vector<sketch::Id> lostProjections;
};

enum class FeatureHealth { Ok, Warning, Failed, Suppressed, RolledBack };

struct FeatureStatus {
    FeatureHealth health = FeatureHealth::Ok;
    std::string message;
};

struct FeatureTool {
    FeatureId feature = 0;
    TopoDS_Shape shape;
    std::vector<TopoDS_Shape> caps;
};

struct Model {
    std::vector<Body> bodies;
    std::map<FeatureId, SketchState> sketches;
    std::map<FeatureId, ConstructionPlane> planes;
    std::map<FeatureId, gp_Ax1> axes;
    std::map<FeatureId, gp_Pnt> points;
    std::map<FeatureId, FeatureStatus> status;
    std::map<FeatureId, std::vector<int>> placeNumbers;
    std::map<FeatureId, std::vector<std::optional<TopoRef>>> refsNow;
    std::set<FeatureId> foundByPlace;
    bool keepsOldNames = false;
    FeatureTool tool;

    const Body* body(BodyKey key) const&;
    const Body* body(BodyKey key) const&& = delete;
    std::vector<TopoDS_Shape> shapes() const;
    std::vector<geometry::StepPart> stepParts() const;
};

class FaceLookup;

Model recompute(const Document& document, FaceLookup* lookup = nullptr, const std::function<bool()>& stopped = {});

Model extend(const Model& base, const Feature& feature);

} // namespace kalve137::core
