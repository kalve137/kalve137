// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/recompute.h"
#include "geometry/measure.h"
#include "geometry/shapes.h"

#include <TopoDS_Shape.hxx>

#include <map>
#include <optional>
#include <string>
#include <utility>

namespace kalve137::app::agent {

class Memo {
public:
    struct OfBody {
        TopoDS_Shape shape;
        std::optional<geometry::BodyProperties> properties;
        std::optional<bool> valid;
        bool tooLongToMeasure = false;
    };

    struct OfPair {
        TopoDS_Shape a;
        TopoDS_Shape b;
        std::optional<geometry::Overlap> overlap;
        std::string problem;

        bool isDone() const { return overlap || !problem.empty(); }
    };

    void keepOnly(const core::Model& model);
    OfBody& of(const core::Body& body);
    OfPair& of(const core::Body& a, const core::Body& b);

private:
    std::map<core::BodyKey, OfBody> m_bodies;
    std::map<std::pair<core::BodyKey, core::BodyKey>, OfPair> m_pairs;
};

} // namespace kalve137::app::agent
