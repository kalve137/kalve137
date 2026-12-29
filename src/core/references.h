// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/recompute.h"

#include <Bnd_Box.hxx>
#include <NCollection_DataMap.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Ax1.hxx>
#include <gp_Pnt.hxx>

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace kalve137::core {

inline constexpr double kRefTolerance = 1e-3;

struct FaceHit {
    std::size_t body = 0;
    TopoDS_Face face;
    bool placeOnly = false;
};

struct EdgeHit {
    std::size_t body = 0;
    TopoDS_Edge edge;
    bool placeOnly = false;
};

struct VertexHit {
    std::size_t body = 0;
    TopoDS_Vertex vertex;
    bool placeOnly = false;
};

using AncestorMap = NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher>;

class ShapeAncestors {
public:
    explicit ShapeAncestors(std::span<const Body> bodies);

    std::span<const Body> bodies() const { return m_bodies; }
    const AncestorMap& facesAround(std::size_t body, RefTo to);

private:
    std::span<const Body> m_bodies;
    std::vector<std::array<std::optional<AncestorMap>, 3>> m_maps;
};

class FaceLookup {
public:
    std::optional<FaceHit> atPoint(std::span<const Body> bodies, const gp_Pnt& point);
    void clear();

private:
    struct Found {
        gp_Pnt point;
        std::vector<TopoDS_Shape> shapes;
        std::optional<FaceHit> hit;
        int faceIndex = 0;
    };

    const Bnd_Box& boxOf(const TopoDS_Shape& shape);

    std::vector<Found> m_found;
    NCollection_DataMap<TopoDS_Shape, Bnd_Box, TopTools_ShapeMapHasher> m_boxes;
};

enum class Take { One, EveryPiece, Drilled };

struct RefNotes {
    void add(const TopoRef& ref, TopoRef refNow, bool placeOnly)
    {
        now.insert_or_assign(&ref, std::move(refNow));
        byPlace += placeOnly ? 1 : 0;
    }

    std::map<const TopoRef*, TopoRef> now;
    std::size_t byPlace = 0;
};

TopoRef faceRef(const Body& body, const TopoDS_Face& face, const gp_Pnt& point);
TopoRef edgeRef(const Body& body, const TopoDS_Edge& edge, const gp_Pnt& point);
TopoRef vertexRef(const Body& body, const TopoDS_Vertex& vertex);

std::optional<int> faceIndexOf(const TopoDS_Shape& shape, const TopoDS_Face& face);
std::optional<FaceHit> resolveFace(const std::vector<Body>& bodies, const TopoRef& ref, FaceLookup* lookup = nullptr);
std::optional<FaceHit> resolveFace(ShapeAncestors& shapes, const TopoRef& ref, FaceLookup* lookup = nullptr,
                                   TopoRef* now = nullptr, Take take = Take::One);
std::vector<FaceHit> resolveFaces(ShapeAncestors& shapes, const TopoRef& ref, FaceLookup* lookup = nullptr,
                                  TopoRef* now = nullptr);
std::optional<EdgeHit> resolveEdge(const std::vector<Body>& bodies, const TopoRef& ref);
std::optional<EdgeHit> resolveEdge(ShapeAncestors& shapes, const TopoRef& ref, TopoRef* now = nullptr);
std::vector<EdgeHit> resolveEdges(ShapeAncestors& shapes, const TopoRef& ref, TopoRef* now = nullptr);
std::optional<VertexHit> resolveVertex(const std::vector<Body>& bodies, const TopoRef& ref);
std::optional<VertexHit> resolveVertex(ShapeAncestors& shapes, const TopoRef& ref, TopoRef* now = nullptr);
std::optional<gp_Ax1> holeAxis(const TopoDS_Face& face, const gp_Pnt& point);

std::optional<TopoRef> followed(ShapeAncestors& shapes, const TopoRef& ref, RefTo to, const FeatureData& data);
bool holdsOlderNames(const Document& document);
void acceptPlaces(FeatureData& data, const std::vector<Body>& bodies);

} // namespace kalve137::core
