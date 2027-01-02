// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/hints.h"

#include "core/naming.h"
#include "core/parameters.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "geometry/topology.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Sphere.hxx>
#include <gp_Torus.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace kalve137::app::agent {

namespace {

constexpr double kShownScale = 1000.0;
constexpr double kAlong = 1e-6;
constexpr double kAtSide = 1e-3;
constexpr double kHalfTurn = std::numbers::pi - 1e-6;
constexpr double kFullTurn = 2.0 * std::numbers::pi - 1e-6;

std::string shown(double value)
{
    const double rounded = std::round(value * kShownScale) / kShownScale;
    return core::formatNumber(rounded == 0.0 ? 0.0 : rounded);
}

std::array<double, 3> parts(const gp_XYZ& value)
{
    return {value.X(), value.Y(), value.Z()};
}

std::string shown(const gp_Dir& direction)
{
    std::string text = "[";
    for (const double part : parts(direction.XYZ())) {
        text += (text.size() > 1 ? ", " : "") + shown(part);
    }
    return text + "]";
}

struct Along {
    std::size_t axis = 0;
    bool positive = true;
};

std::optional<Along> alongAxis(const gp_Dir& direction)
{
    const std::array<double, 3> values = parts(direction.XYZ());
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (std::abs(values.at(i)) > 1.0 - kAlong) {
            return Along{i, values.at(i) > 0.0};
        }
    }
    return std::nullopt;
}

std::string facing(const gp_Dir& direction)
{
    const std::optional<Along> along = alongAxis(direction);
    return along ? std::string(along->positive ? "+" : "-") + "XYZ"[along->axis] : shown(direction);
}

std::string along(const gp_Dir& direction)
{
    const std::optional<Along> found = alongAxis(direction);
    return "along " + (found ? std::string(1, "XYZ"[found->axis]) : shown(direction));
}

std::string sizeIn(const gp_Ax3& frame, const TopoDS_Shape& face)
{
    gp_Trsf toFrame;
    toFrame.SetTransformation(frame);
    Bnd_Box box;
    BRepBndLib::AddOptimal(face.Moved(TopLoc_Location(toFrame)), box, false, false);
    if (box.IsVoid()) {
        return {};
    }
    const gp_Pnt low = box.CornerMin();
    const gp_Pnt high = box.CornerMax();
    return shown(high.X() - low.X()) + " x " + shown(high.Y() - low.Y()) + " mm, ";
}

} // namespace

FaceFacts factsOf(const TopoDS_Face& face)
{
    FaceFacts facts;
    if (const std::optional<gp_Ax3> plane = geometry::planarFrame(face)) {
        facts.kind = "plane";
        facts.plane = plane;
        facts.center = geometry::areaCentroid(face);
        return facts;
    }
    facts.kind = geometry::surfaceKind(face);
    const BRepAdaptor_Surface surface(face);
    const double middle = (surface.FirstVParameter() + surface.LastVParameter()) / 2.0;
    switch (surface.GetType()) {
    case GeomAbs_Cylinder: {
        const gp_Cylinder cylinder = surface.Cylinder();
        facts.axis = cylinder.Axis().Direction();
        facts.center = cylinder.Location().Translated(gp_Vec(*facts.axis) * middle);
        facts.radius = cylinder.Radius();
        facts.hollow = geometry::isHollow(face);
        break;
    }
    case GeomAbs_Cone: {
        const gp_Cone cone = surface.Cone();
        facts.axis = cone.Axis().Direction();
        facts.center = cone.Location().Translated(gp_Vec(*facts.axis) * (middle * std::cos(cone.SemiAngle())));
        facts.hollow = geometry::isHollow(face);
        break;
    }
    case GeomAbs_Sphere:
        facts.center = surface.Sphere().Location();
        facts.radius = surface.Sphere().Radius();
        break;
    case GeomAbs_Torus: {
        const gp_Torus torus = surface.Torus();
        facts.axis = torus.Axis().Direction();
        facts.center = torus.Location();
        facts.radius = torus.MajorRadius();
        facts.tubeRadius = torus.MinorRadius();
        break;
    }
    default:
        facts.kind = "other";
        facts.center = geometry::areaCentroid(face);
        break;
    }
    facts.mostlyAround = surface.LastUParameter() - surface.FirstUParameter() >= kHalfTurn;
    return facts;
}

EdgeFacts factsOf(const TopoDS_Edge& edge)
{
    EdgeFacts facts;
    const BRepAdaptor_Curve curve(edge);
    facts.length = geometry::length(edge);
    facts.from = curve.Value(curve.FirstParameter());
    facts.to = curve.Value(curve.LastParameter());
    facts.kind = geometry::lineAlong(edge) ? "line" : "other";
    if (curve.GetType() == GeomAbs_Circle) {
        facts.kind = "circle";
        facts.center = curve.Circle().Location();
        facts.axis = curve.Circle().Axis().Direction();
        facts.radius = curve.Circle().Radius();
    }
    return facts;
}

Hints::Hints(const core::Document& document, const BodyRefs& refs)
    : m_document(&document), m_refs(&refs), m_box(geometry::geometryBox(refs.body().shape))
{}

std::string_view Hints::sideOf(const FaceFacts& facts) const
{
    if (!facts.plane || m_box.IsVoid()) {
        return {};
    }
    const std::optional<Along> direction = alongAxis(facts.plane->Direction());
    if (!direction) {
        return {};
    }
    const gp_XYZ corner = direction->positive ? m_box.CornerMax().XYZ() : m_box.CornerMin().XYZ();
    if (std::abs(parts(corner).at(direction->axis) - parts(facts.center.XYZ()).at(direction->axis)) > kAtSide) {
        return {};
    }
    constexpr std::array<std::string_view, 3> kHigh{"right", "back", "top"};
    constexpr std::array<std::string_view, 3> kLow{"left", "front", "bottom"};
    return (direction->positive ? kHigh : kLow).at(direction->axis);
}

std::string_view Hints::wordFor(const FaceFacts& facts) const
{
    if (facts.plane) {
        const std::string_view side = sideOf(facts);
        return side.empty() ? "flat" : side;
    }
    if (facts.kind == "cylinder") {
        return facts.hollow && facts.mostlyAround ? "hole" : "round";
    }
    if (facts.kind == "cone") {
        return "conical";
    }
    if (facts.kind == "sphere") {
        return "spherical";
    }
    return facts.kind == "torus" ? "ring" : "curved";
}

std::string Hints::makerOf(const BodyRefs::Entry& entry) const
{
    core::FeatureId latest = 0;
    for (const std::string& name : entry.names) {
        latest = std::max(latest, core::featureOfName(name));
    }
    const core::Feature* feature = m_document->find(latest);
    return feature != nullptr ? feature->name : m_refs->body().name;
}

std::string Hints::ofFace(const BodyRefs::Entry& face, const FaceFacts& facts) const
{
    const std::string_view word = wordFor(facts);
    std::string text = std::string(word) + " face of " + makerOf(face);
    if (facts.plane) {
        text += word == "flat" ? ", " : ", flat, ";
        return text + sizeIn(*facts.plane, face.shape) + "facing " + facing(facts.plane->Direction());
    }
    if (facts.tubeRadius) {
        text += ", " + shown(*facts.tubeRadius) + " mm tube radius";
    } else if (facts.radius) {
        text += ", " + shown(2.0 * *facts.radius) + " mm across";
    }
    return facts.axis ? text + ", " + along(*facts.axis) : text;
}

std::string Hints::ofEdge(const BodyRefs::Entry& edge, const EdgeFacts& facts) const
{
    const std::vector<const BodyRefs::Entry*> faces = m_refs->facesBeside(edge);
    const auto word = [this](const BodyRefs::Entry& face) {
        const auto [known, isNew] = m_words.try_emplace(&face);
        if (isNew) {
            known->second = wordFor(factsOf(TopoDS::Face(face.shape)));
        }
        return std::string(known->second);
    };
    std::string text = "edge of " + makerOf(edge);
    if (faces.size() == 1) {
        text = "edge on " + word(*faces.front()) + " face of " + makerOf(*faces.front());
    } else if (faces.size() == 2) {
        const std::string first = word(*faces.front());
        const std::string second = word(*faces.back());
        const std::string firstMaker = makerOf(*faces.front());
        const std::string secondMaker = makerOf(*faces.back());
        if (firstMaker != secondMaker) {
            text = "edge between " + first + " face of " + firstMaker + " and " + second + " face of " + secondMaker;
        } else if (first == second) {
            text = "edge between two " + first + " faces of " + firstMaker;
        } else {
            text = "edge between " + first + " and " + second + " face of " + firstMaker;
        }
    }
    if (facts.kind == "line") {
        const gp_Vec run(facts.from, facts.to);
        text += ", line, " + shown(facts.length) + " mm";
        return run.Magnitude() > kAtSide ? text + ", " + along(gp_Dir(run)) : text;
    }
    if (facts.radius) {
        const bool whole = facts.length >= *facts.radius * kFullTurn;
        return text + (whole ? ", circle, " + shown(2.0 * *facts.radius) + " mm across"
                             : ", arc, " + shown(*facts.radius) + " mm radius");
    }
    return text + ", curve, " + shown(facts.length) + " mm";
}

} // namespace kalve137::app::agent
