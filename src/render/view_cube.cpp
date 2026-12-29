// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/view_cube.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>

namespace kalve137::render {

namespace {

using camera::ScreenPoint;
using camera::Vec3;

constexpr double kHalfSide = kCubeSide / 2.0;
constexpr double kHalfLine = kCubeLineWidth / 2.0;
constexpr double kAxisStart = -(kCubeHalfSize + kCubeAxisPadding);
constexpr double kFacing = 1e-6;
constexpr int kAxisSides = 24;
constexpr int kBallRings = 4;
constexpr std::array<Vec3, 3> kAxes{Vec3{1.0, 0.0, 0.0}, Vec3{0.0, 1.0, 0.0}, Vec3{0.0, 0.0, 1.0}};
constexpr Vec3 kStart{kAxisStart, kAxisStart, kAxisStart};
constexpr snapshot::Color kBallColor{1.0F, 1.0F, 1.0F};

struct FaceText {
    Vec3 normal;
    Vec3 up;
};
constexpr std::array<FaceText, kCubeFaceTexts> kFaceTexts{{{{0.0, -1.0, 0.0}, {0.0, 0.0, 1.0}},
                                                           {{0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}},
                                                           {{-1.0, 0.0, 0.0}, {0.0, 0.0, 1.0}},
                                                           {{1.0, 0.0, 0.0}, {0.0, 0.0, 1.0}},
                                                           {{0.0, 0.0, 1.0}, {0.0, 1.0, 0.0}},
                                                           {{0.0, 0.0, -1.0}, {0.0, -1.0, 0.0}}}};

struct Material {
    double ambient = 1.0;
    double glow = 0.0;
    double diffuse = 0.0;
};
constexpr Material kAxisMaterial{.ambient = kCubeAxisAmbient, .glow = kCubeAxisGlow, .diffuse = 1.0};

double part(const Vec3& v, std::size_t axis)
{
    return dot(v, kAxes.at(axis));
}

Vec3 anyAcross(const Vec3& normal)
{
    const Vec3 hint = std::abs(normal.z) < 0.9 ? kAxes[2] : kAxes[0];
    return normalized(cross(hint, normal));
}

struct Border {
    Vec3 from;
    Vec3 to;
    Vec3 inward;
};

std::vector<Vec3> cut(const std::vector<Vec3>& shape, const Vec3& toward, double start)
{
    std::vector<Vec3> kept;
    for (std::size_t i = 0; i < shape.size(); ++i) {
        const Vec3& from = shape.at(i);
        const Vec3& to = shape.at((i + 1) % shape.size());
        const double before = dot(from, toward) - start;
        const double after = dot(to, toward) - start;
        if (before >= 0.0) {
            kept.push_back(from);
        }
        if (before * after < 0.0) {
            kept.push_back(from + (to - from) * (before / (before - after)));
        }
    }
    return kept;
}

CubeFacet makeFacet(const std::array<int, 3>& toward)
{
    CubeFacet facet;
    const auto count = std::ranges::count_if(toward, [](int sign) { return sign != 0; });
    facet.kind = count == 1 ? CubeFacetKind::Side : count == 2 ? CubeFacetKind::Edge : CubeFacetKind::Corner;
    facet.normal = normalized(
        Vec3{static_cast<double>(toward[0]), static_cast<double>(toward[1]), static_cast<double>(toward[2])});
    for (std::size_t far = 0; far < kAxes.size(); ++far) {
        if (toward.at(far) == 0) {
            continue;
        }
        std::vector<Vec3> points{kAxes.at(far) * (toward.at(far) * kCubeHalfSize)};
        for (std::size_t axis = 0; axis < kAxes.size(); ++axis) {
            if (axis == far) {
                continue;
            }
            std::vector<Vec3> spread;
            for (const int sign : {-1, 1}) {
                if (toward.at(axis) != -sign) {
                    for (const Vec3& point : points) {
                        spread.push_back(point + kAxes.at(axis) * (sign * kHalfSide));
                    }
                }
            }
            points = std::move(spread);
        }
        facet.corners.insert(facet.corners.end(), points.begin(), points.end());
    }
    const Vec3 across = anyAcross(facet.normal);
    const Vec3 along = cross(facet.normal, across);
    std::ranges::sort(facet.corners, {},
                      [&](const Vec3& corner) { return std::atan2(dot(corner, along), dot(corner, across)); });
    return facet;
}

class Builder {
public:
    Builder(const CubeView& view, const ViewCubeStyle& style)
        : m_view(view), m_style(style),
          m_light(normalized(view.back + view.up * kLightFromUp + view.right * kLightFromRight))
    {}

    ViewCubeGeometry build(std::optional<std::size_t> hovered)
    {
        const Vec3& back = m_view.back;
        const bool ballInFront = std::min({back.x, back.y, back.z}) < 0.0;
        std::array<bool, 3> inFront{};
        for (std::size_t axis = 0; axis < kAxes.size(); ++axis) {
            inFront.at(axis) = part(back, (axis + 1) % 3) < 0.0 || part(back, (axis + 2) % 3) < 0.0;
        }
        addAxes(inFront, false);
        if (!ballInFront) {
            addBall();
        }
        for (std::size_t axis = 0; axis < kAxes.size(); ++axis) {
            if (!labelInFront(inFront, axis)) {
                addAxisLabel(axis);
            }
        }
        closeLayer(0);
        addFacets(hovered);
        addLines();
        closeLayer(1);
        addAxes(inFront, true);
        if (ballInFront) {
            addBall();
        }
        for (std::size_t axis = 0; axis < kAxes.size(); ++axis) {
            if (labelInFront(inFront, axis)) {
                addAxisLabel(axis);
            }
        }
        closeLayer(2);
        return std::move(m_out);
    }

private:
    bool labelInFront(const std::array<bool, 3>& inFront, std::size_t axis) const
    {
        return inFront.at(axis) || part(m_view.back, axis) > 0.0;
    }

    void closeLayer(std::size_t layer)
    {
        m_out.layers.at(layer) = {.triangleEnd = static_cast<std::uint32_t>(m_out.triangles.size()),
                                  .labelEnd = static_cast<std::uint32_t>(m_out.labels.size())};
    }

    VertexColor shaded(const snapshot::Color& color, const Material& material, const Vec3& normal) const
    {
        const double reach = std::max(0.0, dot(normal, m_light));
        const auto channel = [&](float encoded) {
            const double light = (material.ambient * material.glow) + (material.diffuse * reach);
            return std::min(1.0F, toSrgb(toLinear(encoded) * static_cast<float>(light)));
        };
        return vertexColor({channel(color.red), channel(color.green), channel(color.blue)});
    }

    void add(const Vec3& point, const VertexColor& color)
    {
        const ScreenPoint at = m_view.at(point);
        m_out.triangles.push_back(
            {.position = {static_cast<float>(at.x), static_cast<float>(at.y), 0.0F}, .color = color});
    }

    void addTriangle(const std::array<Vec3, 3>& points, const std::array<VertexColor, 3>& colors)
    {
        for (std::size_t i = 0; i < points.size(); ++i) {
            add(points.at(i), colors.at(i));
        }
    }

    void addPolygon(const std::vector<Vec3>& points, const VertexColor& color)
    {
        for (std::size_t i = 2; i < points.size(); ++i) {
            addTriangle({points.front(), points.at(i - 1), points.at(i)}, {color, color, color});
        }
    }

    bool isVisible(const CubeFacet& facet) const { return dot(facet.normal, m_view.back) > kFacing; }

    void addFacets(std::optional<std::size_t> hovered)
    {
        const Material material{.ambient = 1.0, .glow = m_style.glow, .diffuse = m_style.diffuse};
        const std::vector<CubeFacet>& facets = cubeFacets();
        for (std::size_t i = 0; i < facets.size(); ++i) {
            const CubeFacet& facet = facets.at(i);
            if (!isVisible(facet)) {
                continue;
            }
            const snapshot::Color& tone = facet.kind == CubeFacetKind::Side   ? m_style.side
                                          : facet.kind == CubeFacetKind::Edge ? m_style.edge
                                                                              : m_style.corner;
            const VertexColor color = i == hovered ? vertexColor(m_style.hover) : shaded(tone, material, facet.normal);
            addPolygon(facet.corners, color);
            if (facet.kind == CubeFacetKind::Side) {
                addFaceLabel(facet.normal, vertexColor(i == hovered ? m_style.hoverLabel : m_style.label));
            }
        }
    }

    void addLines()
    {
        std::vector<Border> borders;
        for (const CubeFacet& facet : cubeFacets()) {
            if (isVisible(facet)) {
                const std::vector<Vec3> shape = flattened(facet.corners);
                const std::vector<Border> sides = bordersOf(shape);
                addInnerHalves(shape, sides);
                borders.insert(borders.end(), sides.begin(), sides.end());
            }
        }
        addOuterHalves(borders);
    }

    std::vector<Vec3> flattened(const std::vector<Vec3>& corners) const
    {
        std::vector<Vec3> flat = corners;
        for (Vec3& corner : flat) {
            corner = corner - m_view.back * dot(corner, m_view.back);
        }
        return flat;
    }

    std::vector<Border> bordersOf(const std::vector<Vec3>& shape) const
    {
        std::vector<Border> borders;
        for (std::size_t i = 0; i < shape.size(); ++i) {
            const Vec3& from = shape.at(i);
            const Vec3& to = shape.at((i + 1) % shape.size());
            borders.push_back({.from = from, .to = to, .inward = normalized(cross(m_view.back, to - from))});
        }
        return borders;
    }

    void addInnerHalves(const std::vector<Vec3>& shape, const std::vector<Border>& sides)
    {
        for (std::size_t i = 0; i < sides.size(); ++i) {
            const Border& side = sides.at(i);
            const double start = dot(side.from, side.inward);
            std::vector<Vec3> half = cut(shape, -side.inward, -start - kHalfLine);
            for (std::size_t j = 0; j < sides.size(); ++j) {
                if (j != i) {
                    const Border& other = sides.at(j);
                    half = cut(half, other.inward - side.inward, dot(other.from, other.inward) - start);
                }
            }
            addPolygon(half, vertexColor(m_style.line));
        }
    }

    void addOuterHalves(const std::vector<Border>& borders)
    {
        std::vector<Border> outline;
        std::ranges::copy_if(borders, std::back_inserter(outline), [&](const Border& border) {
            return std::ranges::none_of(
                borders, [&](const Border& other) { return other.from == border.to && other.to == border.from; });
        });
        const auto outside = [](const Vec3& corner, const Border& a, const Border& b) {
            return corner - (a.inward + b.inward) * (kHalfLine / (1.0 + dot(a.inward, b.inward)));
        };
        for (const Border& border : outline) {
            const Border& before = *std::ranges::find(outline, border.from, &Border::to);
            const Border& after = *std::ranges::find(outline, border.to, &Border::from);
            addPolygon(
                {border.from, outside(border.from, before, border), outside(border.to, border, after), border.to},
                vertexColor(m_style.line));
        }
    }

    void addFaceLabel(const Vec3& normal, const VertexColor& color)
    {
        const auto face = std::ranges::find(kFaceTexts, normal, &FaceText::normal);
        m_out.labels.push_back({.text = static_cast<std::size_t>(face - kFaceTexts.begin()),
                                .at = m_view.at(normal * kCubeHalfSize),
                                .right = m_view.along(cross(face->up, normal)),
                                .down = m_view.along(-face->up),
                                .color = color});
    }

    void addAxisLabel(std::size_t axis)
    {
        m_out.labels.push_back({.text = kCubeFaceTexts + axis,
                                .at = m_view.at(kStart + kAxes.at(axis) * kCubeAxisLabelAt),
                                .right = {1.0, 0.0},
                                .down = {0.0, 1.0},
                                .color = vertexColor(m_style.axes.at(axis))});
    }

    void addAxes(const std::array<bool, 3>& inFront, bool front)
    {
        std::vector<std::size_t> order;
        for (std::size_t axis = 0; axis < kAxes.size(); ++axis) {
            if (inFront.at(axis) == front) {
                order.push_back(axis);
            }
        }
        std::ranges::sort(order, {}, [&](std::size_t axis) { return part(m_view.back, axis); });
        for (const std::size_t axis : order) {
            addAxis(axis);
        }
    }

    void addAxis(std::size_t axis)
    {
        const Vec3& along = kAxes.at(axis);
        const snapshot::Color& color = m_style.axes.at(axis);
        const Vec3 neck = kStart + along * (kCubeAxisLength - kCubeAxisHeadLength);
        const Vec3 tip = kStart + along * kCubeAxisLength;
        const bool towardViewer = dot(along, m_view.back) > 0.0;
        if (towardViewer) {
            addShaft(along, neck, color);
        }
        addHead(along, neck, tip, color);
        if (!towardViewer) {
            addShaft(along, neck, color);
        }
    }

    Vec3 around(const Vec3& along, int side) const
    {
        const double turn = 2.0 * std::numbers::pi * side / kAxisSides;
        const Vec3 across = anyAcross(along);
        return across * std::cos(turn) + cross(along, across) * std::sin(turn);
    }

    void addShaft(const Vec3& along, const Vec3& neck, const snapshot::Color& color)
    {
        for (int side = 0; side < kAxisSides; ++side) {
            const Vec3 a = around(along, side);
            const Vec3 b = around(along, side + 1);
            if (dot(a + b, m_view.back) <= 0.0) {
                continue;
            }
            const VertexColor first = shaded(color, kAxisMaterial, a);
            const VertexColor second = shaded(color, kAxisMaterial, b);
            const Vec3 low = kStart + a * kCubeAxisRadius;
            const Vec3 high = neck + b * kCubeAxisRadius;
            addTriangle({low, kStart + b * kCubeAxisRadius, high}, {first, second, second});
            addTriangle({low, high, neck + a * kCubeAxisRadius}, {first, second, first});
        }
    }

    void addHead(const Vec3& along, const Vec3& neck, const Vec3& tip, const snapshot::Color& color)
    {
        const bool baseSeen = dot(along, m_view.back) < 0.0;
        const VertexColor base = shaded(color, kAxisMaterial, -along);
        for (int side = 0; side < kAxisSides; ++side) {
            const Vec3 a = around(along, side);
            const Vec3 b = around(along, side + 1);
            const auto slope = [&](const Vec3& out) {
                return normalized(out * kCubeAxisHeadLength + along * kCubeAxisHeadRadius);
            };
            const Vec3 middle = slope(normalized(a + b));
            const Vec3 low = neck + a * kCubeAxisHeadRadius;
            const Vec3 high = neck + b * kCubeAxisHeadRadius;
            if (dot(middle, m_view.back) > 0.0) {
                addTriangle({low, high, tip},
                            {shaded(color, kAxisMaterial, slope(a)), shaded(color, kAxisMaterial, slope(b)),
                             shaded(color, kAxisMaterial, middle)});
            }
            if (baseSeen) {
                addTriangle({neck, low, high}, {base, base, base});
            }
        }
    }

    void addBall()
    {
        const auto normalAt = [&](int ring, int side) {
            const double tilt = 0.5 * std::numbers::pi * ring / kBallRings;
            const double turn = 2.0 * std::numbers::pi * side / kAxisSides;
            return m_view.back * std::cos(tilt) +
                   (m_view.right * std::cos(turn) + m_view.up * std::sin(turn)) * std::sin(tilt);
        };
        for (int ring = 0; ring < kBallRings; ++ring) {
            for (int side = 0; side < kAxisSides; ++side) {
                const std::array normals{normalAt(ring, side), normalAt(ring + 1, side), normalAt(ring + 1, side + 1),
                                         normalAt(ring, side + 1)};
                std::array<Vec3, 4> points{};
                std::array<VertexColor, 4> colors{};
                for (std::size_t i = 0; i < normals.size(); ++i) {
                    points.at(i) = kStart + normals.at(i) * kCubeAxisHeadRadius;
                    colors.at(i) = shaded(kBallColor, kAxisMaterial, normals.at(i));
                }
                addTriangle({points[0], points[1], points[2]}, {colors[0], colors[1], colors[2]});
                addTriangle({points[0], points[2], points[3]}, {colors[0], colors[2], colors[3]});
            }
        }
    }

    const CubeView& m_view;
    const ViewCubeStyle& m_style;
    Vec3 m_light;
    ViewCubeGeometry m_out;
};

} // namespace

ScreenPoint CubeView::at(const Vec3& point) const
{
    const ScreenPoint offset = along(point);
    return {center.x + offset.x, center.y + offset.y};
}

ScreenPoint CubeView::along(const Vec3& direction) const
{
    return {dot(direction, right), -dot(direction, up)};
}

const std::vector<CubeFacet>& cubeFacets()
{
    static const std::vector<CubeFacet> kFacets = [] {
        std::vector<CubeFacet> all;
        for (const int x : {-1, 0, 1}) {
            for (const int y : {-1, 0, 1}) {
                for (const int z : {-1, 0, 1}) {
                    if (x != 0 || y != 0 || z != 0) {
                        all.push_back(makeFacet({x, y, z}));
                    }
                }
            }
        }
        return all;
    }();
    return kFacets;
}

ScreenPoint cubeCenter(double viewHeight, const std::optional<ScreenBox>& bar)
{
    const ScreenPoint low{kCubeCenterLeft, viewHeight - kCubeCenterBottom};
    if (!bar) {
        return low;
    }
    const double dx = low.x - std::clamp(low.x, bar->left, std::max(bar->left, bar->right));
    const double dy = low.y - std::clamp(low.y, bar->top, std::max(bar->top, bar->bottom));
    return std::hypot(dx, dy) < kCubeReach ? ScreenPoint{low.x, viewHeight - kCubeRaisedBottom} : low;
}

CubeView cubeView(const camera::Camera& camera, const ScreenPoint& center)
{
    const Vec3 ahead = normalized(camera.direction());
    const Vec3 up = camera.orthogonalizedUp();
    return {.right = cross(ahead, up), .up = up, .back = -ahead, .center = center};
}

std::optional<std::size_t> cubeFacetAt(const CubeView& view, const ScreenPoint& point)
{
    static const double kEdgeOn = std::sin(kCubeEdgeOnDegrees * std::numbers::pi / 180.0);
    const std::vector<CubeFacet>& facets = cubeFacets();
    for (std::size_t i = 0; i < facets.size(); ++i) {
        const CubeFacet& facet = facets.at(i);
        if (dot(facet.normal, view.back) <= kEdgeOn) {
            continue;
        }
        bool inside = true;
        for (std::size_t corner = 0; corner < facet.corners.size() && inside; ++corner) {
            const ScreenPoint a = view.at(facet.corners.at(corner));
            const ScreenPoint b = view.at(facet.corners.at((corner + 1) % facet.corners.size()));
            inside = ((b.x - a.x) * (point.y - a.y)) - ((b.y - a.y) * (point.x - a.x)) <= 0.0;
        }
        if (inside) {
            return i;
        }
    }
    return std::nullopt;
}

ViewCubeGeometry placeViewCube(const CubeView& view, const ViewCubeStyle& style, std::optional<std::size_t> hovered)
{
    return Builder(view, style).build(hovered);
}

} // namespace kalve137::render
