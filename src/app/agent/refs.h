// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/references.h"

#include <TopoDS_Shape.hxx>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kalve137::app::agent {

std::string refOf(core::BodyKey body);
std::string refOf(core::OriginPlane plane);
std::string refOf(core::AxisKind originAxis);
std::string featureRef(core::FeatureId feature);
std::string profileRef(core::FeatureId sketch, int index);
std::string parameterRef(std::string_view name);

class BodyRefs {
public:
    struct Entry {
        TopoDS_Shape shape;
        std::string ref;
        std::vector<std::string> names;
    };

    explicit BodyRefs(const core::Body& body);

    const core::Body& body() const { return m_shapes.bodies().front(); }
    const std::vector<Entry>& faces() const { return m_faces; }
    const std::vector<Entry>& edges() const { return m_edges; }
    const std::vector<Entry>& all(core::RefTo to) const { return to == core::RefTo::Face ? m_faces : m_edges; }
    const Entry* entryOf(const TopoDS_Shape& shape) const;
    std::vector<const Entry*> facesBeside(const Entry& edge) const;

private:
    std::vector<Entry> entries(core::RefTo to);

    mutable core::ShapeAncestors m_shapes;
    std::vector<Entry> m_faces;
    std::vector<Entry> m_edges;
};

enum class RefKind { Feature, Body, Face, Edge, Profile, Plane, Axis, Parameter };

struct Target {
    RefKind kind = RefKind::Feature;
    const core::Feature* feature = nullptr;
    const core::Body* body = nullptr;
    TopoDS_Shape shape;
    int profile = 0;
    core::OriginPlane plane = core::OriginPlane::XY;
    core::AxisKind axis = core::AxisKind::X;
    const core::Parameter* parameter = nullptr;
};

bool holdsForOneRevision(std::string_view ref);
Target find(const core::Document& document, const core::Model& model, const std::string& ref);

} // namespace kalve137::app::agent
