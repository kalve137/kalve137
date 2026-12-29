// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/document.h"
#include "core/naming.h"
#include "core/recompute.h"
#include "core/references.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"

#include <gtest/gtest.h>

#include <BRep_Tool.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>

#include <optional>
#include <utility>

namespace kalve137::core::test {

using sketch::ConstraintKind;

inline constexpr double kDepth = 30.0;
inline constexpr double kTolerance = 1e-2;

struct Size {
    double width = 60.0;
    double height = 10.0;
};

struct Block {
    Document doc;
    FeatureId sketch = 0;
    sketch::Id width = 0;
    FeatureId pad = 0;
};

inline Block block()
{
    Block b;
    SketchFeature base;
    sketch::Sketch& s = base.sketch;
    const auto p1 = s.addPoint({50, 0});
    const auto p2 = s.addPoint({50, 25});
    const auto p3 = s.addPoint({0, 25});
    const auto bottom = s.addLine(sketch::kOriginId, p1);
    const auto right = s.addLine(p1, p2);
    const auto top = s.addLine(p2, p3);
    const auto left = s.addLine(p3, sketch::kOriginId);
    s.addConstraint(ConstraintKind::Horizontal, {bottom});
    s.addConstraint(ConstraintKind::Horizontal, {top});
    s.addConstraint(ConstraintKind::Vertical, {right});
    s.addConstraint(ConstraintKind::Vertical, {left});
    b.width = s.addConstraint(ConstraintKind::Distance, {bottom}, Size{}.width);
    s.addConstraint(ConstraintKind::Distance, {left}, kDepth);
    b.sketch = b.doc.add(std::move(base));
    ExtrudeFeature pad;
    pad.profiles = {b.sketch, {{{5, 5}}}};
    pad.distance = Size{}.height;
    pad.bodyName = b.doc.takeBodyName();
    b.pad = b.doc.add(std::move(pad));
    return b;
}

inline void resize(Block& b, Size size)
{
    std::get<ExtrudeFeature>(b.doc.find(b.pad)->data).distance = size.height;
    std::get<SketchFeature>(b.doc.find(b.sketch)->data).sketch.constraint(b.width)->value = size.width;
}

inline void addSides(sketch::Sketch& s, double x0, double y0, double x1, double y1)
{
    const auto a = s.addPoint({x0, y0});
    const auto b = s.addPoint({x1, y0});
    const auto c = s.addPoint({x1, y1});
    const auto d = s.addPoint({x0, y1});
    s.addLine(a, b);
    s.addLine(b, c);
    s.addLine(c, d);
    s.addLine(d, a);
}

inline FeatureId addRectangle(Document& doc, double x0, double y0, double x1, double y1)
{
    SketchFeature data;
    addSides(data.sketch, x0, y0, x1, y1);
    return doc.add(std::move(data));
}

inline FeatureId addExtrude(Document& doc, FeatureId sketch, sketch::Vec2 seed, double distance, Operation op)
{
    ExtrudeFeature data;
    data.profiles = {sketch, {seed}};
    data.distance = distance;
    data.operation = op;
    if (op == Operation::NewBody || op == Operation::Join) {
        data.bodyName = doc.takeBodyName();
    }
    return doc.add(std::move(data));
}

inline double totalVolume(const Model& model)
{
    double total = 0.0;
    for (const Body& body : model.bodies) {
        total += geometry::volume(body.shape);
    }
    return total;
}

inline double box(Size size)
{
    return size.width * kDepth * size.height;
}

inline TopoRef edgeAt(const Model& model, const gp_Pnt& point)
{
    const Body& body = model.bodies.at(0);
    const std::optional<TopoDS_Edge> edge = geometry::findEdge(body.shape, point, 1e-6);
    if (!edge) {
        ADD_FAILURE() << "No edge at " << point.X() << " " << point.Y() << " " << point.Z();
        return point;
    }
    TopoRef ref = edgeRef(body, *edge, point);
    EXPECT_EQ(ref.faces.size(), 2u);
    return ref;
}

inline TopoRef faceAt(const Model& model, const gp_Pnt& point)
{
    const Body& body = model.bodies.at(0);
    const std::optional<TopoDS_Face> face = geometry::findFace(body.shape, point, 1e-6);
    if (!face) {
        ADD_FAILURE() << "No face at " << point.X() << " " << point.Y() << " " << point.Z();
        return point;
    }
    TopoRef ref = faceRef(body, *face, point);
    EXPECT_EQ(ref.faces.size(), 1u);
    return ref;
}

inline TopoRef vertexAt(const Model& model, const gp_Pnt& point)
{
    const Body& body = model.bodies.at(0);
    for (TopExp_Explorer it(body.shape, TopAbs_VERTEX); it.More(); it.Next()) {
        const TopoDS_Vertex& vertex = TopoDS::Vertex(it.Current());
        if (BRep_Tool::Pnt(vertex).Distance(point) < 1e-6) {
            TopoRef ref = vertexRef(body, vertex);
            EXPECT_EQ(ref.faces.size(), 3u);
            return ref;
        }
    }
    ADD_FAILURE() << "No vertex at " << point.X() << " " << point.Y() << " " << point.Z();
    return point;
}

struct Slabs {
    Document doc;
    FeatureId pad = 0;

    PickList<ProfilePick>& picks() { return std::get<ExtrudeFeature>(doc.find(pad)->data).profiles.seeds; }
};

inline Slabs threeSlabs()
{
    Slabs slabs;
    SketchFeature data;
    for (const double x : {0.0, 40.0, 80.0}) {
        addSides(data.sketch, x, 0, x + 20, 10);
    }
    ExtrudeFeature pad;
    pad.profiles = {slabs.doc.add(std::move(data)), {{{10, 5}}, {{50, 5}}, {{90, 5}}}};
    pad.distance = 8.0;
    pad.bodyName = slabs.doc.takeBodyName();
    slabs.pad = slabs.doc.add(std::move(pad));
    keyProfiles(slabs.doc, recompute(slabs.doc));
    return slabs;
}

} // namespace kalve137::core::test
