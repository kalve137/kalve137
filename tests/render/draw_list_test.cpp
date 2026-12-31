// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "camera/camera.h"
#include "render/chunk_set.h"
#include "render/draw_list.h"
#include "render/style.h"
#include "snapshot/body.h"
#include "test_meshes.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <vector>

namespace kalve137::render {
namespace {

constexpr snapshot::Color kCanvas{0.1F, 0.2F, 0.3F};
constexpr snapshot::Color kBody{0.6F, 0.65F, 0.7F};
constexpr snapshot::Color kRed{1.0F, 0.0F, 0.0F};
constexpr snapshot::Color kGreen{0.0F, 1.0F, 0.0F};
constexpr float kTolerance = 1e-5F;
constexpr std::size_t kBoxVertices = 24;
constexpr std::size_t kBoxTriangles = 12;

ViewportStyle styleOf(VisualStyle visual)
{
    return {.background = kCanvas, .body = kBody, .visualStyle = visual, .pixelRatio = 1.0, .cullClosed = true};
}

Frame frameAt(const snapshot::Point& origin)
{
    return makeFrame(camera::Camera(), {640, 480, 1.0}, origin, kCanvas);
}

const Entry& entryAt(const Chunk& chunk, std::size_t index)
{
    return chunk.palette[entryOf(chunk.vertices[chunk.indices[index]])];
}

VertexColor colorAt(const Chunk& chunk, std::size_t index)
{
    const Entry& entry = entryAt(chunk, index);
    return {entry[0], entry[1], entry[2], 255};
}

std::set<VertexColor> colorsOf(const Chunk& chunk)
{
    std::set<VertexColor> colors;
    for (std::size_t i = 0; i < chunk.indices.size(); ++i) {
        colors.insert(colorAt(chunk, i));
    }
    return colors;
}

std::shared_ptr<const snapshot::Body> boxBody(int part, const snapshot::Point& low = {0.0, 0.0, 0.0},
                                              snapshot::Appearance appearance = {})
{
    return test::shared(
        test::bodyOf(test::box(low, {low[0] + 1.0, low[1] + 1.0, low[2] + 1.0}), std::move(appearance), part));
}

DrawList drawn(ChunkSet& chunks, const snapshot::Scene& scene, const ViewportStyle& style)
{
    chunks.update(scene, style);
    return chunks.draw(frameAt(scene.origin));
}

TEST(DrawList, PacksNormalsAndEntriesIntoSixteenBytes)
{
    double worst = 1.0;
    for (int i = 0; i < 64; ++i) {
        for (int j = 0; j <= 32; ++j) {
            const double a = 2.0 * std::numbers::pi * i / 64;
            const double b = (std::numbers::pi * j / 32) - (std::numbers::pi / 2);
            const Normal normal{static_cast<float>(std::cos(b) * std::cos(a)),
                                static_cast<float>(std::cos(b) * std::sin(a)), static_cast<float>(std::sin(b))};
            const Vertex vertex = packVertex({1.0F, 2.0F, 3.0F}, normal, 0xBEEFU);
            const Normal back = decodeNormal(vertex.packed[0], vertex.packed[1]);
            worst = std::min(
                worst, static_cast<double>((normal[0] * back[0]) + (normal[1] * back[1]) + (normal[2] * back[2])));
            EXPECT_EQ(entryOf(vertex), 0xBEEFU);
        }
    }
    EXPECT_GT(worst, std::cos(1.5 * std::numbers::pi / 180.0)) << "packed normal turns by less than 1.5 degrees";
}

TEST(DrawList, SceneBoundsHoldTheDrawnBodiesOnly)
{
    EXPECT_FALSE(sceneBounds(snapshot::Scene{}).has_value());
    const auto first = test::shared(test::bodyOf(test::box({0.0, 0.0, 0.0}, {10.0, 10.0, 10.0})));
    const auto second = test::shared(test::bodyOf(test::box({20.0, -5.0, 3.0}, {25.0, 5.0, 40.0}), {}, 1));
    const auto hidden = test::shared(test::bodyOf(test::box({-500.0, 0.0, 0.0}, {-400.0, 1.0, 1.0}), {}, 2));
    const snapshot::Scene scene{.bodies = {first, second}, .origin = {}, .hidden = {hidden}};
    EXPECT_EQ(bodyBounds(scene).size(), 2U);
    const std::optional<camera::Box> bounds = sceneBounds(scene);
    ASSERT_TRUE(bounds.has_value());
    EXPECT_EQ(bounds->min.x, 0.0);
    EXPECT_EQ(bounds->min.y, -5.0);
    EXPECT_EQ(bounds->min.z, 0.0);
    EXPECT_EQ(bounds->max.x, 25.0);
    EXPECT_EQ(bounds->max.y, 10.0);
    EXPECT_EQ(bounds->max.z, 40.0);
    EXPECT_FALSE(sceneBounds(snapshot::Scene{.bodies = {}, .origin = {}, .hidden = {hidden}}).has_value());
}

TEST(DrawList, SketchBoundsHoldTheCurvesOnly)
{
    EXPECT_FALSE(sketchBounds({}).has_value());
    snapshot::Sketch sketch;
    sketch.points.push_back({.id = 1, .point = {-900.0, 0.0, 0.0}, .flags = snapshot::kSketchPointOrigin});
    sketch.profiles.vertices.push_back({0.0, 900.0, 0.0});
    EXPECT_FALSE(sketchBounds(std::vector{sketch}).has_value()) << "points and profiles alone add no extent";
    sketch.curves.push_back({.id = 2,
                             .kind = snapshot::SketchCurveKind::Line,
                             .construction = false,
                             .points = {{10.0, 20.0, 5.0}, {40.0, -10.0, 5.0}}});
    snapshot::Sketch other;
    other.curves.push_back({.id = 3,
                            .kind = snapshot::SketchCurveKind::Arc,
                            .construction = true,
                            .points = {{0.0, 0.0, -30.0}, {5.0, 5.0, -30.0}}});
    const std::optional<camera::Box> bounds = sketchBounds(std::vector{sketch, other});
    ASSERT_TRUE(bounds.has_value());
    EXPECT_EQ(bounds->min.x, 0.0);
    EXPECT_EQ(bounds->min.y, -10.0);
    EXPECT_EQ(bounds->min.z, -30.0);
    EXPECT_EQ(bounds->max.x, 40.0);
    EXPECT_EQ(bounds->max.y, 20.0);
    EXPECT_EQ(bounds->max.z, 5.0);
}

TEST(ChunkSet, ShadedPaintsTheThemeColorThenTheBodyColorThenFaceColors)
{
    snapshot::Appearance faces{.color = kRed, .faces = {}};
    faces.faces.resize(6);
    faces.faces[3] = kGreen;
    const auto themed = boxBody(0);
    const auto colored = boxBody(1, {}, {.color = kRed, .faces = {}});
    const auto painted = boxBody(2, {}, faces);
    const snapshot::Scene scene{.bodies = {themed, colored, painted}, .origin = {}, .hidden = {}};
    const auto mesh = scene.bodies[0]->mesh;
    ChunkSet chunks;
    for (const VisualStyle visual : {VisualStyle::Shaded, VisualStyle::ShadedWithEdges}) {
        const DrawList list = drawn(chunks, scene, styleOf(visual));
        EXPECT_TRUE(list.lit);
        ASSERT_EQ(list.chunks.size(), 1U) << "three small bodies share one chunk";
        const Chunk& chunk = list.chunks[0];
        EXPECT_TRUE(chunk.closed);
        EXPECT_EQ(chunk.vertices.size(), std::size_t{3} * kBoxVertices);
        ASSERT_EQ(chunk.indices.size(), std::size_t{9} * kBoxTriangles);
        for (std::size_t i = 0; i < kBoxTriangles; ++i) {
            EXPECT_EQ(colorAt(chunk, 3 * i), vertexColor(kBody));
            EXPECT_EQ(colorAt(chunk, 3 * (kBoxTriangles + i)), vertexColor(kRed));
            const snapshot::Color expected = mesh->faces[i] == 3 ? kGreen : kRed;
            EXPECT_EQ(colorAt(chunk, 3 * ((2 * kBoxTriangles) + i)), vertexColor(expected));
        }
    }
}

TEST(ChunkSet, VisibleEdgesFillsBodiesWithTheCanvasUnlit)
{
    ChunkSet chunks;
    const auto body = boxBody(0, {}, {.color = kRed, .faces = {}});
    const DrawList list =
        drawn(chunks, {.bodies = {body}, .origin = {}, .hidden = {}}, styleOf(VisualStyle::VisibleEdges));
    ASSERT_EQ(list.chunks.size(), 1U);
    EXPECT_FALSE(list.lit);
    EXPECT_EQ(colorsOf(list.chunks[0]), std::set{vertexColor(kCanvas)});
}

TEST(ChunkSet, WireframeDrawsNoFaces)
{
    ChunkSet chunks;
    const auto body = boxBody(0);
    EXPECT_TRUE(
        drawn(chunks, {.bodies = {body}, .origin = {}, .hidden = {}}, styleOf(VisualStyle::Wireframe)).chunks.empty())
        << "body without edges draws nothing in wireframe";
    const auto edged = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0})));
    const DrawList list =
        drawn(chunks, {.bodies = {edged}, .origin = {}, .hidden = {}}, styleOf(VisualStyle::Wireframe));
    EXPECT_FALSE(list.faces);
    EXPECT_TRUE(list.edges);
    ASSERT_EQ(list.chunks.size(), 1U);
    EXPECT_EQ(list.chunks[0].segments.size(), 12U);
}

ViewportStyle edgedStyleOf(VisualStyle visual)
{
    ViewportStyle style = styleOf(visual);
    style.bodyEdge = kRed;
    style.wire = kGreen;
    return style;
}

TEST(ChunkSet, EachStyleDrawsItsEdgesInItsColorAndWidth)
{
    struct Expected {
        VisualStyle visual;
        bool faces;
        bool edges;
        snapshot::Color color;
        double width;
    };
    const auto body = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0})));
    ChunkSet chunks;
    for (const Expected& expected : {Expected{VisualStyle::Shaded, true, false, {}, 0.0},
                                     Expected{VisualStyle::ShadedWithEdges, true, true, kRed, kBodyEdgeWidth},
                                     Expected{VisualStyle::Wireframe, false, true, kGreen, kWireWidth},
                                     Expected{VisualStyle::VisibleEdges, true, true, kGreen, kBodyEdgeWidth}}) {
        const DrawList list =
            drawn(chunks, {.bodies = {body}, .origin = {}, .hidden = {}}, edgedStyleOf(expected.visual));
        EXPECT_EQ(list.faces, expected.faces) << static_cast<int>(expected.visual);
        EXPECT_EQ(list.edges, expected.edges) << static_cast<int>(expected.visual);
        if (expected.edges) {
            EXPECT_EQ(vertexColor(list.edgeColor), vertexColor(expected.color)) << static_cast<int>(expected.visual);
            EXPECT_EQ(list.edgeWidth, expected.width) << static_cast<int>(expected.visual);
        }
    }
    EXPECT_EQ(chunks.meshBuilds(), 1U) << "style change rebuilds no mesh";
}

TEST(ChunkSet, EdgesBecomeSegmentsWithOneEntryPerEdge)
{
    snapshot::Mesh mesh = *test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0});
    mesh.edges.push_back({.id = mesh.edgeCount++, .points = {{0.0, 0.0, 2.0}, {1.0, 0.0, 2.0}, {1.0, 1.0, 2.0}}});
    const auto body = test::shared(test::bodyOf(std::make_shared<const snapshot::Mesh>(std::move(mesh))));
    const snapshot::Point origin{0.5, 0.5, 0.5};
    ChunkSet chunks;
    const DrawList list =
        drawn(chunks, {.bodies = {body}, .origin = origin, .hidden = {}}, styleOf(VisualStyle::ShadedWithEdges));
    ASSERT_EQ(list.chunks.size(), 1U);
    const Chunk& chunk = list.chunks[0];
    ASSERT_EQ(chunk.segments.size(), 14U) << "twelve lines and one polyline of two segments";
    ASSERT_EQ(chunk.edgePalette.size(), 13U);
    std::set<std::uint32_t> entries;
    for (const Segment& segment : chunk.segments) {
        entries.insert(entryOf(segment));
    }
    EXPECT_EQ(entries.size(), 13U);
    EXPECT_EQ(entryOf(chunk.segments[12]), entryOf(chunk.segments[13])) << "polyline keeps its edge entry";
    EXPECT_EQ(chunk.segments[13].end, relativePosition({1.0, 1.0, 2.0}, origin));
    for (const Entry& entry : chunk.edgePalette) {
        EXPECT_EQ(entry[0], static_cast<std::uint8_t>(EdgeState::Normal));
        EXPECT_EQ(entry[3], kEntryVisible);
    }
    EXPECT_EQ(chunks.segmentCount(), 14U);
}

TEST(ChunkSet, HidingABodyHidesItsEdges)
{
    const auto shown = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0}), {}, 0));
    const auto other = test::shared(test::bodyOf(test::edgedBox({5.0, 0.0, 0.0}, {6.0, 1.0, 1.0}), {}, 1));
    ChunkSet chunks;
    const ViewportStyle style = styleOf(VisualStyle::Wireframe);
    const Chunk first = drawn(chunks, {.bodies = {shown, other}, .origin = {}, .hidden = {}}, style).chunks.at(0);
    const DrawList hidden = drawn(chunks, {.bodies = {other}, .origin = {}, .hidden = {shown}}, style);
    ASSERT_EQ(hidden.chunks.size(), 1U);
    const Chunk& chunk = hidden.chunks[0];
    EXPECT_EQ(chunk.meshRevision, first.meshRevision);
    ASSERT_EQ(chunk.segments.size(), 24U);
    for (std::size_t i = 0; i < chunk.segments.size(); ++i) {
        const bool visible = (chunk.edgePalette[entryOf(chunk.segments[i])][3] & kEntryVisible) != 0;
        EXPECT_EQ(visible, i >= 12) << "segment " << i;
    }
    EXPECT_TRUE(drawn(chunks, {.bodies = {}, .origin = {}, .hidden = {shown, other}}, style).chunks.empty());
}

TEST(ChunkSet, ABodyAboveTheEdgeLimitSplitsIntoPieces)
{
    snapshot::Mesh mesh = *test::box({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0});
    const std::uint32_t edges = kPaletteEntries + 100;
    for (std::uint32_t edge = 0; edge < edges; ++edge) {
        const double x = static_cast<double>(edge) / edges;
        mesh.edges.push_back({.id = edge, .points = {{x, 0.0, 0.0}, {x, 1.0, 0.0}}});
    }
    mesh.edgeCount = edges;
    const auto body = test::shared(test::bodyOf(std::make_shared<const snapshot::Mesh>(std::move(mesh))));
    ChunkSet chunks;
    const DrawList list =
        drawn(chunks, {.bodies = {body}, .origin = {}, .hidden = {}}, styleOf(VisualStyle::ShadedWithEdges));
    ASSERT_EQ(list.chunks.size(), 2U);
    std::size_t segments = 0;
    std::size_t triangles = 0;
    for (const Chunk& chunk : list.chunks) {
        EXPECT_LE(chunk.edgePalette.size(), kPaletteEntries);
        for (const Segment& segment : chunk.segments) {
            ASSERT_LT(entryOf(segment), chunk.edgePalette.size());
        }
        segments += chunk.segments.size();
        triangles += chunk.indices.size() / 3;
    }
    EXPECT_EQ(segments, edges);
    EXPECT_EQ(triangles, kBoxTriangles) << "faces stay whole";
}

TEST(ChunkSet, PositionsAreRelativeToTheSceneOrigin)
{
    const snapshot::Point origin{1000000.0, -2000000.0, 3000000.0};
    const auto body = boxBody(0, {1000001.0, -1999998.0, 3000003.0});
    ChunkSet chunks;
    const DrawList list =
        drawn(chunks, {.bodies = {body}, .origin = origin, .hidden = {}}, styleOf(VisualStyle::Shaded));
    ASSERT_EQ(list.chunks.size(), 1U);
    std::set<Position> expected;
    for (const snapshot::Point& vertex : body->mesh->vertices) {
        expected.insert(relativePosition(vertex, origin));
    }
    std::set<Position> seen;
    for (const Vertex& vertex : list.chunks[0].vertices) {
        seen.insert(vertex.position);
    }
    EXPECT_EQ(seen, expected);
}

TEST(ChunkSet, AColorEditOrAThemeChangeRewritesOnlyThePalette)
{
    const auto body = boxBody(0);
    ChunkSet chunks;
    const ViewportStyle style = styleOf(VisualStyle::Shaded);
    const Chunk first = drawn(chunks, {.bodies = {body}, .origin = {}, .hidden = {}}, style).chunks.at(0);
    const auto recolored = test::shared(test::bodyOf(body->mesh, {.color = kRed, .faces = {}}));
    const Chunk second = drawn(chunks, {.bodies = {recolored}, .origin = {}, .hidden = {}}, style).chunks.at(0);
    EXPECT_EQ(second.meshRevision, first.meshRevision);
    EXPECT_EQ(second.vertices.data(), first.vertices.data());
    EXPECT_NE(second.paletteRevision, first.paletteRevision);
    EXPECT_EQ(colorsOf(second), std::set{vertexColor(kRed)});
    const Chunk again = drawn(chunks, {.bodies = {recolored}, .origin = {}, .hidden = {}}, style).chunks.at(0);
    EXPECT_EQ(again.paletteRevision, second.paletteRevision) << "same scene changes nothing";

    ViewportStyle light = style;
    light.body = {0.9F, 0.9F, 0.9F};
    const Chunk themed = drawn(chunks, {.bodies = {body}, .origin = {}, .hidden = {}}, light).chunks.at(0);
    EXPECT_EQ(themed.meshRevision, first.meshRevision);
    EXPECT_EQ(colorsOf(themed), std::set{vertexColor(light.body)});
    EXPECT_EQ(chunks.meshBuilds(), 1U);
}

TEST(ChunkSet, HidingABodyClearsItsEntriesAndKeepsTheMesh)
{
    const auto shown = boxBody(0);
    const auto other = boxBody(1, {5.0, 0.0, 0.0});
    ChunkSet chunks;
    const ViewportStyle style = styleOf(VisualStyle::Shaded);
    const Chunk first = drawn(chunks, {.bodies = {shown, other}, .origin = {}, .hidden = {}}, style).chunks.at(0);
    const DrawList hidden = drawn(chunks, {.bodies = {other}, .origin = {}, .hidden = {shown}}, style);
    ASSERT_EQ(hidden.chunks.size(), 1U);
    const Chunk& chunk = hidden.chunks[0];
    EXPECT_EQ(chunk.meshRevision, first.meshRevision);
    EXPECT_NE(chunk.paletteRevision, first.paletteRevision);
    for (std::size_t i = 0; i < chunk.indices.size(); ++i) {
        const bool visible = (entryAt(chunk, i)[3] & kEntryVisible) != 0;
        EXPECT_EQ(visible, i >= 3 * kBoxTriangles) << "index " << i;
    }
    EXPECT_TRUE(drawn(chunks, {.bodies = {}, .origin = {}, .hidden = {shown, other}}, style).chunks.empty())
        << "chunk with nothing visible is not drawn";
    EXPECT_EQ(chunks.chunkCount(), 1U);
    EXPECT_EQ(chunks.meshBuilds(), 1U);
}

TEST(ChunkSet, MovingOneBodyRebuildsOnlyItsChunk)
{
    ChunkSet chunks(2 * kBoxVertices);
    const ViewportStyle style = styleOf(VisualStyle::Shaded);
    std::vector<std::shared_ptr<const snapshot::Body>> bodies;
    bodies.reserve(6);
    for (int part = 0; part < 6; ++part) {
        bodies.push_back(boxBody(part, {2.0 * part, 0.0, 0.0}));
    }
    const DrawList before = drawn(chunks, {.bodies = bodies, .origin = {}, .hidden = {}}, style);
    ASSERT_EQ(before.chunks.size(), 3U) << "two boxes fit the budget of each chunk";
    bodies[3] = boxBody(3, {6.0, 5.0, 0.0});
    const DrawList after = drawn(chunks, {.bodies = bodies, .origin = {}, .hidden = {}}, style);
    ASSERT_EQ(after.chunks.size(), 3U);
    int rebuilt = 0;
    for (std::size_t i = 0; i < after.chunks.size(); ++i) {
        EXPECT_EQ(after.chunks[i].id, before.chunks[i].id);
        rebuilt += after.chunks[i].meshRevision != before.chunks[i].meshRevision ? 1 : 0;
    }
    EXPECT_EQ(rebuilt, 1);

    bodies.erase(bodies.begin() + 2, bodies.begin() + 4);
    const DrawList removed = drawn(chunks, {.bodies = bodies, .origin = {}, .hidden = {}}, style);
    EXPECT_EQ(removed.chunks.size(), 2U) << "empty chunk goes away";
    EXPECT_EQ(chunks.triangleCount(), 4 * kBoxTriangles);
}

TEST(ChunkSet, AnOriginMoveRebuildsEveryMesh)
{
    const auto body = boxBody(0);
    ChunkSet chunks;
    const ViewportStyle style = styleOf(VisualStyle::Shaded);
    const Chunk first = drawn(chunks, {.bodies = {body}, .origin = {}, .hidden = {}}, style).chunks.at(0);
    const snapshot::Point moved{1000.0, 0.0, 0.0};
    const Chunk second = drawn(chunks, {.bodies = {body}, .origin = moved, .hidden = {}}, style).chunks.at(0);
    EXPECT_NE(second.meshRevision, first.meshRevision);
    for (const Vertex& vertex : second.vertices) {
        EXPECT_LE(vertex.position[0], -999.0F);
    }
}

TEST(ChunkSet, OpenAndClosedBodiesKeepSeparateChunks)
{
    const auto closed = boxBody(0);
    const auto open = test::shared(test::bodyOf(test::box({3.0, 0.0, 0.0}, {4.0, 1.0, 1.0}, false), {}, 1));
    ChunkSet chunks;
    const DrawList list =
        drawn(chunks, {.bodies = {closed, open}, .origin = {}, .hidden = {}}, styleOf(VisualStyle::Shaded));
    ASSERT_EQ(list.chunks.size(), 2U);
    EXPECT_NE(list.chunks[0].closed, list.chunks[1].closed);
    EXPECT_TRUE(list.cullClosed);
    ViewportStyle section = styleOf(VisualStyle::Shaded);
    section.cullClosed = false;
    EXPECT_FALSE(drawn(chunks, {.bodies = {closed, open}, .origin = {}, .hidden = {}}, section).cullClosed);
}

TEST(ChunkSet, AVertexSharedByTwoFacesIsSplit)
{
    snapshot::Mesh mesh;
    mesh.vertices = {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {1.0, 1.0, 0.0}, {0.0, 1.0, 0.0}};
    mesh.triangles = {{0, 1, 2}, {0, 2, 3}};
    mesh.faces = {0, 1};
    mesh.faceCount = 2;
    snapshot::Appearance appearance{.color = kRed, .faces = {std::nullopt, kGreen}};
    const auto body =
        test::shared(test::bodyOf(std::make_shared<const snapshot::Mesh>(std::move(mesh)), std::move(appearance)));
    ChunkSet chunks;
    const Chunk chunk =
        drawn(chunks, {.bodies = {body}, .origin = {}, .hidden = {}}, styleOf(VisualStyle::Shaded)).chunks.at(0);
    EXPECT_EQ(chunk.vertices.size(), 6U) << "diagonal's two vertices belong to both faces";
    EXPECT_EQ(colorAt(chunk, 0), vertexColor(kRed));
    EXPECT_EQ(colorAt(chunk, 3), vertexColor(kGreen));
}

snapshot::Color colorOfFace(std::uint32_t face)
{
    return {static_cast<float>(face & 0xFFU) / 255.0F, static_cast<float>((face >> 8) & 0xFFU) / 255.0F,
            static_cast<float>((face >> 16) & 0xFFU) / 255.0F};
}

TEST(ChunkSet, ABodyAboveThePaletteLimitKeepsEveryFaceColor)
{
    const auto mesh = test::grid({0.0, 0.0, 0.0}, 100.0, 257);
    ASSERT_GT(mesh->faceCount, kPaletteEntries);
    snapshot::Appearance appearance;
    for (std::uint32_t face = 0; face < mesh->faceCount; ++face) {
        appearance.faces.emplace_back(colorOfFace(face));
    }
    const auto body = test::shared(test::bodyOf(mesh, std::move(appearance)));
    ChunkSet chunks;
    const DrawList list = drawn(chunks, {.bodies = {body}, .origin = {}, .hidden = {}}, styleOf(VisualStyle::Shaded));
    ASSERT_EQ(list.chunks.size(), 2U) << "body splits into two pieces";
    std::size_t triangle = 0;
    for (const Chunk& chunk : list.chunks) {
        EXPECT_LE(chunk.palette.size(), kPaletteEntries);
        for (std::size_t i = 0; i < chunk.indices.size(); i += 3, ++triangle) {
            const std::uint32_t face = mesh->faces[triangle];
            ASSERT_EQ(colorAt(chunk, i), vertexColor(colorOfFace(face))) << "face " << face;
        }
    }
    EXPECT_EQ(triangle, mesh->triangles.size());

    for (const std::uint32_t face : {0U, kPaletteEntries - 1, kPaletteEntries, mesh->faceCount - 1}) {
        const std::optional<FaceEntry> found = chunks.entryOf(1, 0, face);
        ASSERT_TRUE(found) << face;
        const auto chunk = std::ranges::find(list.chunks, found->chunk, &Chunk::id);
        ASSERT_NE(chunk, list.chunks.end());
        const Entry& entry = chunk->palette[found->entry];
        EXPECT_EQ((VertexColor{entry[0], entry[1], entry[2], 255}), vertexColor(colorOfFace(face))) << face;
    }
    EXPECT_FALSE(chunks.entryOf(1, 0, mesh->faceCount));
    EXPECT_FALSE(chunks.entryOf(2, 0, 0));
}

TEST(ChunkSet, APixelRatioChangeShowsInTheNextDrawAndRebuildsNothing)
{
    ChunkSet chunks;
    ViewportStyle style = styleOf(VisualStyle::Shaded);
    const auto body = boxBody(0);
    const snapshot::Scene scene{.bodies = {body}, .origin = {}, .hidden = {}};
    EXPECT_EQ(drawn(chunks, scene, style).pixelRatio, 1.0);
    const std::uint64_t meshes = chunks.meshBuilds();
    const std::uint64_t palettes = chunks.paletteBuilds();
    style.pixelRatio = 2.0;
    EXPECT_EQ(drawn(chunks, scene, style).pixelRatio, 2.0);
    EXPECT_EQ(chunks.meshBuilds(), meshes);
    EXPECT_EQ(chunks.paletteBuilds(), palettes);
}

PickedItem itemOf(PickKind kind, std::uint32_t index)
{
    return {.feature = 1, .part = 0, .kind = kind, .index = index};
}

TEST(ChunkSet, AHighlightPatchesThePaletteEntriesAndRebuildsNothing)
{
    const auto body = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0})));
    const snapshot::Scene scene{.bodies = {body}, .origin = {}, .hidden = {}};
    const ViewportStyle style = styleOf(VisualStyle::ShadedWithEdges);
    ChunkSet chunks;
    const Chunk first = drawn(chunks, scene, style).chunks.at(0);
    const std::vector<Entry> palette(first.palette.begin(), first.palette.end());
    const std::vector<Entry> edgePalette(first.edgePalette.begin(), first.edgePalette.end());
    const std::uint64_t palettes = chunks.paletteBuilds();
    const std::uint32_t face = chunks.entryOf(1, 0, 2)->entry;

    chunks.setHighlight({.hovered = {itemOf(PickKind::Face, 2), itemOf(PickKind::Edge, 3)},
                         .selected = {itemOf(PickKind::Edge, 5)},
                         .hoveredOutline = {},
                         .selectedOutline = {}});
    const Chunk lit = chunks.draw(frameAt({})).chunks.at(0);
    EXPECT_EQ(lit.meshRevision, first.meshRevision);
    EXPECT_NE(lit.paletteRevision, first.paletteRevision);
    EXPECT_EQ(chunks.paletteBuilds(), palettes) << "highlight patches entries instead of building the palette";
    EXPECT_EQ(chunks.highlightWrites(), 1U);
    for (std::uint32_t entry = 0; entry < lit.palette.size(); ++entry) {
        const int flags = entry == face ? kEntryVisible | kEntryHovered : kEntryVisible;
        EXPECT_EQ(lit.palette[entry][3], flags) << "face entry " << entry;
        EXPECT_EQ(lit.palette[entry][0], palette[entry][0]) << "color stays";
    }
    for (std::uint32_t edge = 0; edge < lit.edgePalette.size(); ++edge) {
        const EdgeState state = edge == 3 ? EdgeState::Hovered : edge == 5 ? EdgeState::Selected : EdgeState::Normal;
        EXPECT_EQ(lit.edgePalette[edge][0], static_cast<std::uint8_t>(state)) << "edge " << edge;
        EXPECT_EQ(lit.edgePalette[edge][3], kEntryVisible);
    }

    chunks.setHighlight({.hovered = {itemOf(PickKind::Face, 2)},
                         .selected = {itemOf(PickKind::Face, 2)},
                         .hoveredOutline = {},
                         .selectedOutline = {}});
    EXPECT_EQ(chunks.draw(frameAt({})).chunks.at(0).palette[face][3], kEntryVisible | kEntrySelected | kEntryHovered)
        << "face can be both";
    chunks.setHighlight({});
    const Chunk cleared = chunks.draw(frameAt({})).chunks.at(0);
    EXPECT_TRUE(std::ranges::equal(cleared.palette, palette));
    EXPECT_TRUE(std::ranges::equal(cleared.edgePalette, edgePalette));
    chunks.setHighlight({});
    EXPECT_EQ(chunks.highlightWrites(), 3U) << "same highlight writes nothing";
    EXPECT_EQ(chunks.meshBuilds(), 1U);
}

TEST(ChunkSet, AnEdgeIsSelectedAndHoveredByItselfOrByAnOutline)
{
    const auto body = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0})));
    const snapshot::Scene scene{.bodies = {body}, .origin = {}, .hidden = {}};
    ChunkSet chunks;
    drawn(chunks, scene, styleOf(VisualStyle::ShadedWithEdges));
    chunks.setHighlight({.hovered = {itemOf(PickKind::Face, 2), itemOf(PickKind::Edge, 4)},
                         .selected = {itemOf(PickKind::Face, 2), itemOf(PickKind::Edge, 1)},
                         .hoveredOutline = {itemOf(PickKind::Edge, 1), itemOf(PickKind::Edge, 2)},
                         .selectedOutline = {itemOf(PickKind::Edge, 2), itemOf(PickKind::Edge, 3)}});
    const Chunk chunk = chunks.draw(frameAt({})).chunks.at(0);
    EXPECT_EQ(chunk.palette[chunks.entryOf(1, 0, 2)->entry][3], kEntryVisible | kEntrySelected | kEntryHovered)
        << "hovered selected face is both";
    const std::array expected{EdgeState::Normal,   EdgeState::SelectedHovered, EdgeState::SelectedHovered,
                              EdgeState::Selected, EdgeState::Hovered,         EdgeState::Normal};
    for (std::uint32_t edge = 0; edge < expected.size(); ++edge) {
        EXPECT_EQ(chunk.edgePalette[edge][0], static_cast<std::uint8_t>(expected.at(edge))) << "edge " << edge;
    }

    chunks.setHighlight({});
    for (const Entry& entry : chunks.draw(frameAt({})).chunks.at(0).edgePalette) {
        EXPECT_EQ(entry[0], static_cast<std::uint8_t>(EdgeState::Normal)) << "clearing an outline clears its edges";
    }
}

TEST(ChunkSet, AFaceOutlineDrawsInEveryStyle)
{
    const auto body = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0})));
    const snapshot::Scene scene{.bodies = {body}, .origin = {}, .hidden = {}};
    for (const VisualStyle visual :
         {VisualStyle::Shaded, VisualStyle::ShadedWithEdges, VisualStyle::Wireframe, VisualStyle::VisibleEdges}) {
        ChunkSet chunks;
        drawn(chunks, scene, styleOf(visual));
        chunks.setHighlight({.hovered = {itemOf(PickKind::Face, 0)},
                             .selected = {},
                             .hoveredOutline = {itemOf(PickKind::Edge, 0)},
                             .selectedOutline = {}});
        EXPECT_TRUE(chunks.draw(frameAt({})).edges) << static_cast<int>(visual);
    }
}

TEST(ChunkSet, AHighlightOutlivesAPaletteBuild)
{
    const auto body = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0})));
    ChunkSet chunks;
    const ViewportStyle style = styleOf(VisualStyle::ShadedWithEdges);
    drawn(chunks, {.bodies = {body}, .origin = {}, .hidden = {}}, style);
    chunks.setHighlight({.hovered = {itemOf(PickKind::Edge, 1)},
                         .selected = {itemOf(PickKind::Face, 4)},
                         .hoveredOutline = {},
                         .selectedOutline = {}});
    const auto recolored = test::shared(test::bodyOf(body->mesh, {.color = kRed, .faces = {}}));
    const Chunk chunk = drawn(chunks, {.bodies = {recolored}, .origin = {}, .hidden = {}}, style).chunks.at(0);
    EXPECT_EQ(chunk.palette[chunks.entryOf(1, 0, 4)->entry][3], kEntryVisible | kEntrySelected);
    EXPECT_EQ(chunk.edgePalette[1][0], static_cast<std::uint8_t>(EdgeState::Hovered));
    EXPECT_EQ(colorsOf(chunk), std::set{vertexColor(kRed)});
}

TEST(ChunkSet, ShadedDrawsOnlyTheHighlightedEdges)
{
    const auto body = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0})));
    const snapshot::Scene scene{.bodies = {body}, .origin = {}, .hidden = {}};
    const ViewportStyle style = styleOf(VisualStyle::Shaded);
    ChunkSet chunks;
    EXPECT_FALSE(drawn(chunks, scene, style).edges);
    chunks.setHighlight(
        {.hovered = {itemOf(PickKind::Face, 0)}, .selected = {}, .hoveredOutline = {}, .selectedOutline = {}});
    EXPECT_FALSE(chunks.draw(frameAt({})).edges) << "face highlight draws no edges";
    chunks.setHighlight(
        {.hovered = {itemOf(PickKind::Edge, 0)}, .selected = {}, .hoveredOutline = {}, .selectedOutline = {}});
    const DrawList list = chunks.draw(frameAt({}));
    EXPECT_TRUE(list.edges);
    EXPECT_TRUE(list.highlightedEdgesOnly);
    EXPECT_EQ(list.edgeWidth, kBodyEdgeWidth);
    EXPECT_FALSE(list.highlight.lines.empty()) << "hovered edge gets a halo";
    const DrawList picks = chunks.pickList(frameAt({}));
    EXPECT_FALSE(picks.highlightedEdgesOnly) << "id pass keeps every edge";
    EXPECT_TRUE(picks.highlight.empty()) << "and draws no highlight";
    EXPECT_FALSE(drawn(chunks, scene, styleOf(VisualStyle::ShadedWithEdges)).highlightedEdgesOnly);
}

TEST(ChunkSet, AHighlightCarriesItsHaloAndHiddenGeometry)
{
    const auto body = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0})));
    const snapshot::Scene scene{.bodies = {body}, .origin = {}, .hidden = {}};
    ChunkSet chunks;
    drawn(chunks, scene, styleOf(VisualStyle::ShadedWithEdges));
    EXPECT_TRUE(chunks.draw(frameAt({})).highlight.empty());
    chunks.setHighlight({.hovered = {itemOf(PickKind::Face, 1), itemOf(PickKind::Edge, 0)},
                         .selected = {itemOf(PickKind::Face, 4), itemOf(PickKind::Edge, 5)},
                         .hoveredOutline = {itemOf(PickKind::Edge, 6)},
                         .selectedOutline = {itemOf(PickKind::Edge, 7), itemOf(PickKind::Edge, 8)}});
    const DrawList list = chunks.draw(frameAt({}));
    const HighlightDraw& highlight = list.highlight;
    EXPECT_EQ(highlight.lines.size(), 5U) << "every highlighted edge, one segment each";
    EXPECT_EQ(highlight.selectedEdges.size(), 1U) << "only a selected edge dashes when hidden, not an outline";
    EXPECT_EQ(highlight.selectedFaces.size(), 6U) << "two triangles";
    EXPECT_EQ(highlight.hoveredFaces.size(), 6U);
    EXPECT_TRUE(highlight.hidden);
    EXPECT_FALSE(highlight.wireFill);
    const std::uint64_t revision = highlight.revision;
    chunks.setHighlight({.hovered = {itemOf(PickKind::Face, 1), itemOf(PickKind::Edge, 0)},
                         .selected = {itemOf(PickKind::Face, 4), itemOf(PickKind::Edge, 5)},
                         .hoveredOutline = {itemOf(PickKind::Edge, 6)},
                         .selectedOutline = {itemOf(PickKind::Edge, 7), itemOf(PickKind::Edge, 8)}});
    EXPECT_EQ(chunks.draw(frameAt({})).highlight.revision, revision) << "same highlight uploads nothing";

    const HighlightDraw wire = drawn(chunks, scene, styleOf(VisualStyle::Wireframe)).highlight;
    EXPECT_FALSE(wire.hidden) << "nothing hides in Wireframe";
    EXPECT_TRUE(wire.wireFill);
    EXPECT_EQ(wire.selectedFaces.size(), 6U) << "highlight outlives a style change";
}

TEST(ChunkSet, AnOverlaidBodyDrawsItsHighlightFromTheModelMesh)
{
    const auto preview = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0})));
    const auto model = test::edgedBox({4.0, 0.0, 0.0}, {5.0, 1.0, 1.0});
    const snapshot::Scene scene{.bodies = {preview}, .origin = {}, .hidden = {}};
    ChunkSet chunks;
    drawn(chunks, scene, styleOf(VisualStyle::ShadedWithEdges));
    chunks.setHighlight({.hovered = {itemOf(PickKind::Edge, 7)},
                         .selected = {itemOf(PickKind::Edge, 0), itemOf(PickKind::Face, 4)},
                         .hoveredOutline = {},
                         .selectedOutline = {}});
    const std::uint64_t paletteBuilds = chunks.paletteBuilds();
    const std::uint64_t highlightWrites = chunks.highlightWrites();
    EXPECT_TRUE(chunks.draw(frameAt({})).highlight.overlayEdges.empty()) << "drawn body takes the palette";

    chunks.setOverlaid({{{1, 0}, model}});
    const DrawList list = chunks.draw(frameAt({}));
    const HighlightDraw& highlight = list.highlight;
    EXPECT_EQ(chunks.paletteBuilds(), paletteBuilds);
    EXPECT_GT(chunks.highlightWrites(), highlightWrites) << "preview's palette drops the model's picks";
    EXPECT_EQ(highlight.overlayEdges.size(), 1U) << "picked edge draws in gold from the model mesh";
    ASSERT_EQ(highlight.overlayFaces.size(), 6U) << "and the picked face, two triangles";
    EXPECT_GE(highlight.overlayFaces.front()[0], 4.0F) << "where the model's face is";
    EXPECT_EQ(highlight.lines.size(), 2U) << "hovered and picked edges keep their halo";
    ASSERT_EQ(highlight.selectedFaces.size(), 6U);
    EXPECT_GE(highlight.selectedFaces.front()[0], 4.0F);
    EXPECT_TRUE(highlight.overlayHoverFaces.empty());

    chunks.setHighlight(
        {.hovered = {itemOf(PickKind::Face, 2)}, .selected = {}, .hoveredOutline = {}, .selectedOutline = {}});
    const DrawList hovered = chunks.draw(frameAt({}));
    ASSERT_EQ(hovered.highlight.overlayHoverFaces.size(), 6U) << "hovered face tints the model mesh";
    EXPECT_GE(hovered.highlight.overlayHoverFaces.front()[0], 4.0F);

    chunks.setHighlight({.hovered = {itemOf(PickKind::Edge, 7)},
                         .selected = {itemOf(PickKind::Edge, 0), itemOf(PickKind::Face, 4)},
                         .hoveredOutline = {},
                         .selectedOutline = {}});
    chunks.setOverlaid({});
    const DrawList after = chunks.draw(frameAt({}));
    const HighlightDraw& back = after.highlight;
    EXPECT_TRUE(back.overlayEdges.empty()) << "without a model behind it the drawn body shows the picks again";
    EXPECT_TRUE(back.overlayFaces.empty());
    ASSERT_EQ(back.selectedFaces.size(), 6U);
    EXPECT_LE(back.selectedFaces.front()[0], 1.0F);
}

TEST(ChunkSet, AMovedFaceStaysClearOfTheGridUnlessItsBodyIsTransparent)
{
    const auto model = test::edgedBox({4.0, 0.0, 0.0}, {5.0, 1.0, 1.0});
    for (const float opacity : {1.0F, 0.5F}) {
        auto moved = test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0}));
        moved.opacity = opacity;
        const auto preview = test::shared(moved);
        const snapshot::Scene scene{.bodies = {preview}, .origin = {}, .hidden = {}};
        ChunkSet chunks;
        drawn(chunks, scene, styleOf(VisualStyle::ShadedWithEdges));
        chunks.setOverlaid({{{1, 0}, model}});
        chunks.setHighlight({.hovered = {},
                             .selected = {itemOf(PickKind::Face, 4)},
                             .hoveredOutline = {},
                             .selectedOutline = {},
                             .selectedDrawn = {itemOf(PickKind::Face, 4), itemOf(PickKind::Edge, 0)}});
        const DrawList list = chunks.draw(frameAt({}));
        EXPECT_EQ(list.highlight.gridlessFaces.size(), opacity < 1.0F ? 0U : 6U) << opacity;
        EXPECT_EQ(list.highlight.overlayEdges.size(), 1U) << opacity << ": its outline draws over the grid";
        EXPECT_TRUE(list.highlight.overlayFaces.empty()) << opacity;
    }
}

TEST(ChunkSet, ATintedBodyFollowsTheDrawnMeshWhileItsPicksStayOnTheModel)
{
    const auto preview = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0})));
    const auto model = test::edgedBox({4.0, 0.0, 0.0}, {5.0, 1.0, 1.0});
    const snapshot::Scene scene{.bodies = {preview}, .origin = {}, .hidden = {}};
    ChunkSet chunks;
    drawn(chunks, scene, styleOf(VisualStyle::ShadedWithEdges));
    chunks.setOverlaid({{{1, 0}, model}});
    const std::pair key{preview->feature, preview->part};

    chunks.setHover({itemOf(PickKind::Face, 2)}, {}, {key});
    const DrawList list = chunks.draw(frameAt({}));
    EXPECT_EQ(chunks.tints().size(), 6U + preview->mesh->edges.size());
    for (const Entry& entry : list.chunks.at(0).palette) {
        EXPECT_NE(entry[3] & kEntryHovered, 0) << "every face of the drawn body is tinted";
    }
    const auto onPreview =
        std::ranges::count_if(list.highlight.hoveredFaces, [](const Position& at) { return at[0] <= 1.0F; });
    EXPECT_EQ(onPreview, 6 * 2 * 3) << "tint draws every face of the drawn mesh";
    ASSERT_EQ(list.highlight.lines.size(), preview->mesh->edges.size()) << "with its outline";
    ASSERT_EQ(list.highlight.overlayHoverFaces.size(), 6U) << "hovered face still tints the model mesh";
    EXPECT_GE(list.highlight.overlayHoverFaces.front()[0], 4.0F);

    chunks.setHover({}, {}, {});
    const DrawList cleared = chunks.draw(frameAt({}));
    EXPECT_TRUE(chunks.tints().empty());
    for (const Entry& entry : cleared.chunks.at(0).palette) {
        EXPECT_EQ(entry[3] & kEntryHovered, 0) << "dropping the tint clears the drawn body";
    }
    EXPECT_TRUE(cleared.highlight.hoveredFaces.empty());
    EXPECT_TRUE(cleared.highlight.lines.empty());
}

TEST(ChunkSet, AHoverAloneMatchesTheWholeHighlightAndKeepsTheSelection)
{
    const auto body = test::shared(test::bodyOf(test::edgedBox({0.0, 0.0, 0.0}, {1.0, 1.0, 1.0})));
    const snapshot::Scene scene{.bodies = {body}, .origin = {}, .hidden = {}};
    const ViewportStyle style = styleOf(VisualStyle::ShadedWithEdges);
    const std::set selected{itemOf(PickKind::Face, 4), itemOf(PickKind::Edge, 5)};
    const std::set selectedOutline{itemOf(PickKind::Edge, 7), itemOf(PickKind::Edge, 8)};
    const std::set hovered{itemOf(PickKind::Face, 1), itemOf(PickKind::Edge, 0)};
    const std::set hoveredOutline{itemOf(PickKind::Edge, 6), itemOf(PickKind::Edge, 7)};
    ChunkSet hover;
    drawn(hover, scene, style);
    hover.setHighlight({.hovered = {itemOf(PickKind::Face, 2)},
                        .selected = selected,
                        .hoveredOutline = {},
                        .selectedOutline = selectedOutline});
    hover.setHover(hovered, hoveredOutline);
    ChunkSet whole;
    drawn(whole, scene, style);
    whole.setHighlight({.hovered = hovered,
                        .selected = selected,
                        .hoveredOutline = hoveredOutline,
                        .selectedOutline = selectedOutline});

    EXPECT_EQ(hover.highlight(), whole.highlight());
    const DrawList a = hover.draw(frameAt({}));
    const DrawList b = whole.draw(frameAt({}));
    EXPECT_TRUE(std::ranges::equal(a.chunks.at(0).palette, b.chunks.at(0).palette));
    EXPECT_TRUE(std::ranges::equal(a.chunks.at(0).edgePalette, b.chunks.at(0).edgePalette));
    const auto bytesOf = [](const auto& span) {
        return std::vector<std::uint8_t>(reinterpret_cast<const std::uint8_t*>(span.data()),
                                         reinterpret_cast<const std::uint8_t*>(span.data() + span.size()));
    };
    EXPECT_EQ(bytesOf(a.highlight.lines), bytesOf(b.highlight.lines));
    EXPECT_EQ(a.highlight.lines.size(), 5U) << "edge both selected and hovered gets one halo";
    EXPECT_EQ(bytesOf(a.highlight.selectedEdges), bytesOf(b.highlight.selectedEdges));
    EXPECT_EQ(bytesOf(a.highlight.selectedFaces), bytesOf(b.highlight.selectedFaces));
    EXPECT_EQ(bytesOf(a.highlight.hoveredFaces), bytesOf(b.highlight.hoveredFaces));

    const std::uint64_t writes = hover.highlightWrites();
    hover.setHover(hovered, hoveredOutline);
    EXPECT_EQ(hover.highlightWrites(), writes) << "same hover writes nothing";
    hover.setHover({}, {});
    const DrawList cleared = hover.draw(frameAt({}));
    EXPECT_EQ(cleared.highlight.lines.size(), 3U) << "selection keeps its halo";
    EXPECT_EQ(cleared.highlight.selectedFaces.size(), 6U);
    EXPECT_TRUE(cleared.highlight.hoveredFaces.empty());
}

TEST(Highlighted, LiftsTowardWhiteAndGildsHalfway)
{
    const Encoded gray{0.5F, 0.5F, 0.5F};
    const Encoded lifted = highlighted(gray, true, false);
    for (const float channel : lifted) {
        EXPECT_FLOAT_EQ(channel, 0.5F + (0.5F * kHoverStep)) << "hover lifts 30% toward white";
    }
    const Encoded gold = encodedOf(kSelectedGold);
    const Encoded selected = highlighted(gray, false, true);
    for (std::size_t c = 0; c < gray.size(); ++c) {
        EXPECT_FLOAT_EQ(selected.at(c), 0.5F + ((gold.at(c) - 0.5F) * kSelectedMix)) << c;
    }
    const Encoded both = highlighted(gray, true, true);
    EXPECT_EQ(both, pushAway(selected, kHoverStep)) << "hovering a selected item lifts its gold";
    EXPECT_EQ(highlighted(gray, false, false), gray);

    EXPECT_EQ(highlighted(gold, false, true), gold) << "painted gold face stays gold";
    const Encoded white{0.95F, 0.95F, 0.95F};
    const Encoded paled = highlighted(white, false, true);
    EXPECT_LT(paled[2], 0.5F) << "near-white face turns clearly gold";
    const Encoded dimmed = highlighted(white, true, false);
    EXPECT_FLOAT_EQ(dimmed[0], 0.95F * (1.0F - kHoverStep)) << "hover darkens a near-white face";
}

TEST(Highlighted, PushesByLuminance)
{
    EXPECT_FLOAT_EQ(luminanceOf({1.0F, 1.0F, 1.0F}), 1.0F);
    EXPECT_NEAR(luminanceOf({0.0F, 1.0F, 0.0F}), 0.7152F, 1e-4F);
    EXPECT_GT(pushAway({0.79F, 0.79F, 0.79F}, 0.5F)[0], 0.79F) << "under the near-white line moves toward white";
    EXPECT_LT(pushAway({0.8F, 0.8F, 0.8F}, 0.5F)[0], 0.8F) << "at the line moves toward black";
    EXPECT_EQ(pushAway({0.3F, 0.4F, 0.5F}, 0.0F), (Encoded{0.3F, 0.4F, 0.5F}));
}

TEST(HaloBounds, ReachesTheHaloAroundTheHighlightOnly)
{
    DrawList list;
    list.frame.viewProjection = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    list.frame.width = 200;
    list.frame.height = 100;
    list.edgeWidth = 1.0;
    EXPECT_FALSE(haloBounds(list)) << "nothing highlighted";

    const std::vector<Segment> lines{packSegment({-0.5F, 0.5F, 0.0F}, {0.5F, 0.5F, 0.0F}, 0)};
    list.highlight.lines = lines;
    EXPECT_EQ(haloBounds(list), (PixelRect{.x = 44, .y = 19, .width = 112, .height = 12}));

    const std::vector<Segment> outside{packSegment({5.0F, 0.0F, 0.0F}, {6.0F, 0.0F, 0.0F}, 0)};
    list.highlight.lines = outside;
    EXPECT_FALSE(haloBounds(list)) << "highlight right of the frame";

    list.frame.viewProjection[11] = 1.0F;
    const std::vector<Segment> behind{packSegment({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -2.0F}, 0)};
    list.highlight.lines = behind;
    EXPECT_EQ(haloBounds(list), (PixelRect{.x = 0, .y = 0, .width = 200, .height = 100}));

    list.highlight.lines = {};
    const std::vector<Position> faces{{0.0F, 0.0F, 0.0F}, {0.125F, 0.0F, 0.0F}, {0.0F, 0.25F, 0.0F}};
    list.highlight.hoveredFaces = faces;
    EXPECT_FALSE(haloBounds(list)) << "hovered face pushes nothing outside Wireframe";
    list.highlight.wireFill = true;
    EXPECT_EQ(haloBounds(list), (PixelRect{.x = 98, .y = 35, .width = 17, .height = 17}));

    list.highlight.hoveredFaces = {};
    list.highlight.overlayHoverFaces = faces;
    list.frame.background = {.red = 0.2F, .green = 0.2F, .blue = 0.2F};
    EXPECT_FALSE(haloBounds(list)) << "on a dark canvas the hover blends toward white";
    list.frame.background = {.red = 0.9F, .green = 0.9F, .blue = 0.9F};
    EXPECT_EQ(haloBounds(list), (PixelRect{.x = 98, .y = 35, .width = 17, .height = 17}))
        << "on a near-white canvas every pixel takes its own direction";
}

TEST(Light, FollowsTheLookFormula)
{
    camera::Camera camera;
    ASSERT_TRUE(camera.setEyeAndCenter({0.0, 0.0, 100.0}, {0.0, 0.0, 0.0}));
    ASSERT_TRUE(camera.setUp({0.0, 1.0, 0.0}));
    const Frame frame = makeFrame(camera, {640, 480, 1.0}, {}, kCanvas);
    const double length = std::sqrt((1.0 * 1.0) + (0.6 * 0.6) + (0.35 * 0.35));
    EXPECT_NEAR(frame.light[0], 0.35 / length, kTolerance) << "light comes from the viewer's right";
    EXPECT_NEAR(frame.light[1], 0.6 / length, kTolerance);
    EXPECT_NEAR(frame.light[2], 1.0 / length, kTolerance);
    EXPECT_FALSE(frame.perspective);

    const Linear gray{0.5F, 0.25F, 0.125F};
    const Normal toEye{0.0F, 0.0F, 1.0F};
    const double half =
        (1.0 / length + 1.0) / std::sqrt((0.35 * 0.35 / (length * length)) + (0.36 / (length * length)) +
                                         ((1.0 / length + 1.0) * (1.0 / length + 1.0)));
    const double shine = std::pow(half, 83.2);
    const Linear facing = lit(toEye, frame.eye, gray, frame);
    for (std::size_t i = 0; i < 3; ++i) {
        const double specular = std::array{0.992, 0.941, 0.808}[i];
        EXPECT_NEAR(facing[i], (gray[i] * (0.0875 + (1.0 / length))) + (specular * shine), kTolerance);
    }
    EXPECT_EQ(lit({0.0F, 0.0F, -1.0F}, frame.eye, gray, frame), facing) << "back faces shade like front faces";
    const Linear away = lit({-1.0F, 0.0F, 0.0F}, frame.eye, gray, frame);
    for (std::size_t i = 0; i < 3; ++i) {
        EXPECT_NEAR(away[i], gray[i] * 0.0875F, kTolerance) << "side turned from the light gets ambient";
    }
}

TEST(Light, EncodesLikeSrgb)
{
    EXPECT_NEAR(toSrgb(0.5F), 0.735357F, kTolerance);
    EXPECT_NEAR(toSrgb(0.002F), 0.02584F, kTolerance);
    EXPECT_NEAR(toSrgb(2.0F), 1.0F, kTolerance) << "values past white clamp";
    for (const float value : {0.0F, 0.01F, 0.2F, 0.5F, 0.9F, 1.0F}) {
        EXPECT_NEAR(toSrgb(toLinear(value)), value, kTolerance);
    }
    EXPECT_NEAR(linearOf({0x8A, 0x90, 0x99, 0xFF})[0], 0.254152F, kTolerance);
}

TEST(Light, PerspectiveViewsFromTheEye)
{
    camera::Camera camera;
    ASSERT_TRUE(camera.setEyeAndCenter({10.0, 0.0, 100.0}, {10.0, 0.0, 0.0}));
    camera.setProjectionType(camera::Projection::Perspective);
    const Frame frame = makeFrame(camera, {640, 480, 1.0}, {10.0, 0.0, 0.0}, kCanvas);
    EXPECT_TRUE(frame.perspective);
    const Normal view = viewAt({0.0F, 0.0F, 0.0F}, frame);
    EXPECT_NEAR(view[2], 1.0F, kTolerance) << "eye sits straight above the origin";
    const Normal slanted = viewAt({100.0F, 0.0F, 0.0F}, frame);
    EXPECT_NEAR(slanted[0], -std::sqrt(0.5F), kTolerance);
}

} // namespace
} // namespace kalve137::render
