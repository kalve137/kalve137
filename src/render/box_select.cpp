// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/box_select.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace kalve137::render {

namespace {

using camera::ScreenPoint;

double cross(ScreenPoint origin, ScreenPoint a, ScreenPoint b)
{
    return ((a.x - origin.x) * (b.y - origin.y)) - ((a.y - origin.y) * (b.x - origin.x));
}

bool segmentsCross(ScreenPoint a, ScreenPoint b, ScreenPoint c, ScreenPoint d)
{
    const double abc = cross(a, b, c);
    const double abd = cross(a, b, d);
    const double cda = cross(c, d, a);
    const double cdb = cross(c, d, b);
    return ((abc <= 0.0 && abd >= 0.0) || (abc >= 0.0 && abd <= 0.0)) &&
           ((cda <= 0.0 && cdb >= 0.0) || (cda >= 0.0 && cdb <= 0.0));
}

std::array<ScreenPoint, 4> cornersOf(const ScreenRect& rect)
{
    return {ScreenPoint{rect.left, rect.top}, ScreenPoint{rect.right, rect.top}, ScreenPoint{rect.right, rect.bottom},
            ScreenPoint{rect.left, rect.bottom}};
}

bool segmentTouches(ScreenPoint a, ScreenPoint b, const ScreenRect& rect)
{
    if (rect.contains(a) || rect.contains(b)) {
        return true;
    }
    if (std::max(a.x, b.x) < rect.left || std::min(a.x, b.x) > rect.right || std::max(a.y, b.y) < rect.top ||
        std::min(a.y, b.y) > rect.bottom) {
        return false;
    }
    const std::array<ScreenPoint, 4> corners = cornersOf(rect);
    for (std::size_t i = 0; i < corners.size(); ++i) {
        if (segmentsCross(a, b, corners[i], corners[(i + 1) % corners.size()])) {
            return true;
        }
    }
    return false;
}

bool polygonHolds(std::span<const ScreenPoint> polygon, ScreenPoint point)
{
    bool left = true;
    bool right = true;
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const double side = cross(polygon[i], polygon[(i + 1) % polygon.size()], point);
        left = left && side >= 0.0;
        right = right && side <= 0.0;
    }
    return left || right;
}

bool polygonTouches(std::span<const ScreenPoint> polygon, const ScreenRect& rect)
{
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        if (segmentTouches(polygon[i], polygon[(i + 1) % polygon.size()], rect)) {
            return true;
        }
    }
    return !polygon.empty() && polygonHolds(polygon, {rect.left, rect.top});
}

constexpr ScreenPoint kUnseen{std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()};

bool isSeen(ScreenPoint point)
{
    return !std::isnan(point.x);
}

class Projector {
public:
    Projector(const camera::Camera& camera, const camera::Viewport& viewport) : m_camera(camera), m_viewport(viewport)
    {
        m_camera.setAspect(viewport.aspect());
    }

    ScreenPoint operator()(const snapshot::Point& point) const
    {
        return m_camera.isOrthographic() || depthPastNear(point) >= 0.0 ? project(point) : kUnseen;
    }

    ScreenPoint whereSeenEnds(const snapshot::Point& from, const snapshot::Point& to) const
    {
        const double start = depthPastNear(from);
        const double share = start / (start - depthPastNear(to));
        return project({from[0] + ((to[0] - from[0]) * share), from[1] + ((to[1] - from[1]) * share),
                        from[2] + ((to[2] - from[2]) * share)});
    }

private:
    double depthPastNear(const snapshot::Point& point) const
    {
        const camera::Vec3 fromEye = camera::Vec3{point[0], point[1], point[2]} - m_camera.eye();
        return camera::dot(fromEye, m_camera.direction()) - m_camera.zNear();
    }

    ScreenPoint project(const snapshot::Point& point) const
    {
        return m_camera.project({point[0], point[1], point[2]}, m_viewport);
    }

    camera::Camera m_camera;
    camera::Viewport m_viewport;
};

enum class State : std::uint8_t { Unseen, In, Out };

void collect(const std::vector<State>& states, const snapshot::Body& body, PickKind kind,
             std::vector<PickedItem>& items)
{
    for (std::size_t index = 0; index < states.size(); ++index) {
        if (states[index] == State::In) {
            items.push_back(
                {.feature = body.feature, .part = body.part, .kind = kind, .index = static_cast<std::uint32_t>(index)});
        }
    }
}

bool clippedTouches(const std::array<snapshot::Point, 3>& triangle, const std::array<ScreenPoint, 3>& screen,
                    const Projector& project, const ScreenRect& rect)
{
    std::array<ScreenPoint, 4> seen;
    std::size_t count = 0;
    for (std::size_t i = 0; i < triangle.size(); ++i) {
        const std::size_t next = (i + 1) % triangle.size();
        if (isSeen(screen[i])) {
            seen[count++] = screen[i];
        }
        if (isSeen(screen[i]) != isSeen(screen[next])) {
            seen[count++] = project.whereSeenEnds(triangle[i], triangle[next]);
        }
    }
    return polygonTouches(std::span(seen).first(count), rect);
}

void boxFaces(const snapshot::Body& body, const std::vector<ScreenPoint>& screen, const Projector& project,
              const ScreenRect& rect, bool crossing, std::vector<PickedItem>& items)
{
    const snapshot::Mesh& mesh = *body.mesh;
    std::vector<State> states(mesh.faceCount, State::Unseen);
    for (std::size_t t = 0; t < mesh.triangles.size() && t < mesh.faces.size(); ++t) {
        const std::uint32_t face = mesh.faces[t];
        if (face >= states.size()) {
            continue;
        }
        State& state = states[face];
        const snapshot::Triangle& corners = mesh.triangles[t];
        const std::array<ScreenPoint, 3> triangle = {screen[corners[0]], screen[corners[1]], screen[corners[2]]};
        if (crossing) {
            if (state == State::In) {
                continue;
            }
            const bool touches =
                std::ranges::all_of(triangle, isSeen)
                    ? polygonTouches(triangle, rect)
                    : clippedTouches({mesh.vertices[corners[0]], mesh.vertices[corners[1]], mesh.vertices[corners[2]]},
                                     triangle, project, rect);
            if (touches) {
                state = State::In;
            }
        } else if (state != State::Out) {
            const bool inside = std::ranges::all_of(triangle, [&](ScreenPoint point) { return rect.contains(point); });
            state = inside ? State::In : State::Out;
        }
    }
    collect(states, body, PickKind::Face, items);
}

void boxEdges(const snapshot::Body& body, const Projector& project, const ScreenRect& rect, bool crossing,
              std::vector<PickedItem>& items)
{
    const snapshot::Mesh& mesh = *body.mesh;
    std::vector<State> states(mesh.edgeCount, State::Unseen);
    std::vector<ScreenPoint> screen;
    for (const snapshot::Edge& edge : mesh.edges) {
        if (edge.id >= states.size() || edge.points.empty()) {
            continue;
        }
        screen.clear();
        for (const snapshot::Point& point : edge.points) {
            screen.push_back(project(point));
        }
        bool in = false;
        if (crossing) {
            in = screen.size() == 1 ? rect.contains(screen.front()) : false;
            for (std::size_t i = 1; i < screen.size() && !in; ++i) {
                ScreenPoint from = screen[i - 1];
                ScreenPoint to = screen[i];
                if (!isSeen(from) && !isSeen(to)) {
                    continue;
                }
                if (!isSeen(from)) {
                    from = project.whereSeenEnds(edge.points[i], edge.points[i - 1]);
                } else if (!isSeen(to)) {
                    to = project.whereSeenEnds(edge.points[i - 1], edge.points[i]);
                }
                in = segmentTouches(from, to, rect);
            }
        } else {
            in = std::ranges::all_of(screen, [&](ScreenPoint point) { return rect.contains(point); });
        }
        states[edge.id] = in ? State::In : State::Out;
    }
    collect(states, body, PickKind::Edge, items);
}

void boxPoints(const snapshot::Body& body, const Projector& project, const ScreenRect& rect,
               std::vector<PickedItem>& items)
{
    const snapshot::Mesh& mesh = *body.mesh;
    std::vector<State> states(mesh.pointCount, State::Unseen);
    for (const snapshot::Vertex& vertex : mesh.points) {
        if (vertex.id < states.size()) {
            states[vertex.id] = rect.contains(project(vertex.point)) ? State::In : State::Out;
        }
    }
    collect(states, body, PickKind::Point, items);
}

} // namespace

ScreenRect ScreenRect::spanning(camera::ScreenPoint from, camera::ScreenPoint to)
{
    return {.left = std::min(from.x, to.x),
            .top = std::min(from.y, to.y),
            .right = std::max(from.x, to.x),
            .bottom = std::max(from.y, to.y)};
}

bool ScreenRect::contains(camera::ScreenPoint point) const
{
    return point.x >= left && point.x <= right && point.y >= top && point.y <= bottom;
}

bool isCrossingBox(camera::ScreenPoint from, camera::ScreenPoint to)
{
    return to.x < from.x;
}

std::vector<PickedItem> boxCandidates(const std::vector<std::shared_ptr<const snapshot::Body>>& bodies,
                                      const camera::Camera& camera, const camera::Viewport& viewport,
                                      const ScreenRect& rect, bool crossing, const PickKinds& kinds)
{
    const Projector project(camera, viewport);
    std::vector<PickedItem> items;
    std::vector<ScreenPoint> screen;
    for (const auto& body : bodies) {
        if (body == nullptr || body->mesh == nullptr) {
            continue;
        }
        const snapshot::Mesh& mesh = *body->mesh;
        if (kinds.faces) {
            screen.resize(mesh.vertices.size());
            for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
                screen[i] = project(mesh.vertices[i]);
            }
            boxFaces(*body, screen, project, rect, crossing, items);
        }
        if (kinds.edges) {
            boxEdges(*body, project, rect, crossing, items);
        }
        if (kinds.points) {
            boxPoints(*body, project, rect, items);
        }
    }
    return items;
}

} // namespace kalve137::render
