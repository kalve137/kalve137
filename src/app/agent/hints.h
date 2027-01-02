// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/agent/refs.h"

#include <Bnd_Box.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Ax3.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>

#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace kalve137::app::agent {

struct FaceFacts {
    std::string_view kind;
    gp_Pnt center;
    std::optional<gp_Ax3> plane;
    std::optional<gp_Dir> axis;
    std::optional<double> radius;
    std::optional<double> tubeRadius;
    bool hollow = false;
    bool mostlyAround = false;
};

struct EdgeFacts {
    std::string_view kind;
    double length = 0.0;
    gp_Pnt from;
    gp_Pnt to;
    std::optional<gp_Pnt> center;
    std::optional<gp_Dir> axis;
    std::optional<double> radius;
};

FaceFacts factsOf(const TopoDS_Face& face);
EdgeFacts factsOf(const TopoDS_Edge& edge);

class Hints {
public:
    Hints(const core::Document& document, const BodyRefs& refs);

    std::string ofFace(const BodyRefs::Entry& face, const FaceFacts& facts) const;
    std::string ofEdge(const BodyRefs::Entry& edge, const EdgeFacts& facts) const;

private:
    std::string_view sideOf(const FaceFacts& facts) const;
    std::string_view wordFor(const FaceFacts& facts) const;
    std::string makerOf(const BodyRefs::Entry& entry) const;

    const core::Document* m_document;
    const BodyRefs* m_refs;
    Bnd_Box m_box;
    mutable std::map<const BodyRefs::Entry*, std::string_view> m_words;
};

} // namespace kalve137::app::agent
