// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/measure.h"

#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "geometry/topology.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax3.hxx>
#include <gp_Circ.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <gp_Sphere.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace kalve137::geometry {

namespace {

constexpr double kZeroLength = 0.0005;
constexpr double kZeroAngle = 0.005 * std::numbers::pi / 180.0;
constexpr double kTurnTolerance = 1e-3;

enum class Form { Point, Line, Round, Plane, Free };

struct Range {
    double low = 0.0;
    double high = 0.0;

    double middle() const { return (low + high) / 2.0; }
};

struct Item {
    TopoDS_Shape shape;
    MeasuredThing thing = MeasuredThing::Face;
    Form form = Form::Free;
    gp_Ax1 axis;
    Range along;
    gp_Ax3 frame;
    Range turn;
    std::optional<double> radius;

    gp_Pnt at(double distance) const { return axis.Location().Translated(gp_Vec(axis.Direction()) * distance); }
    gp_Pnt middle() const { return at(along.middle()); }
    gp_Dir outward(double angle) const
    {
        return gp_Dir(gp_Vec(frame.XDirection()) * std::cos(angle) + gp_Vec(frame.YDirection()) * std::sin(angle));
    }
};

gp_Pnt moved(const gp_Pnt& point, const gp_Dir& direction, double distance)
{
    return point.Translated(gp_Vec(direction) * distance);
}

bool isHalfTurn(const Range& turn)
{
    return turn.high - turn.low >= std::numbers::pi - kTurnTolerance;
}

bool facesAxis(const TopoDS_Face& face, const BRepAdaptor_Surface& surface, const gp_Ax1& axis)
{
    gp_Pnt point;
    gp_Vec du;
    gp_Vec dv;
    surface.D1((surface.FirstUParameter() + surface.LastUParameter()) / 2.0,
               (surface.FirstVParameter() + surface.LastVParameter()) / 2.0, point, du, dv);
    const gp_Vec along(axis.Direction());
    const gp_Vec offset(axis.Location(), point);
    const double side = du.Crossed(dv).Dot(offset - along * offset.Dot(along));
    return face.Orientation() == TopAbs_REVERSED ? side > 0.0 : side < 0.0;
}

Item edgeItem(const TopoDS_Edge& edge)
{
    Item item;
    item.shape = edge;
    item.thing = MeasuredThing::Edge;
    if (const std::optional<gp_Ax1> line = lineAlong(edge)) {
        item.form = Form::Line;
        item.axis = *line;
        item.along = {0.0, length(edge)};
        return item;
    }
    const BRepAdaptor_Curve curve(edge);
    if (curve.GetType() != GeomAbs_Circle) {
        return item;
    }
    const gp_Circ circle = curve.Circle();
    item.axis = circle.Axis();
    item.frame = gp_Ax3(circle.Position());
    item.turn = {curve.FirstParameter(), curve.LastParameter()};
    item.radius = circle.Radius();
    if (isHalfTurn(item.turn)) {
        item.form = Form::Round;
        item.thing = MeasuredThing::Circle;
    }
    return item;
}

Item faceItem(const TopoDS_Face& face)
{
    Item item;
    item.shape = face;
    if (const std::optional<gp_Ax3> plane = planarFrame(face)) {
        item.form = Form::Plane;
        item.axis = plane->Axis();
        return item;
    }
    const BRepAdaptor_Surface surface(face);
    if (surface.GetType() == GeomAbs_Sphere) {
        const gp_Sphere sphere = surface.Sphere();
        item.frame = sphere.Position();
        item.axis = item.frame.Axis();
        item.turn = {surface.FirstUParameter(), surface.LastUParameter()};
        item.radius = sphere.Radius();
    } else if (surface.GetType() == GeomAbs_Cylinder) {
        const gp_Cylinder cylinder = surface.Cylinder();
        item.frame = cylinder.Position();
        item.axis = item.frame.Axis();
        item.along = {surface.FirstVParameter(), surface.LastVParameter()};
        item.turn = {surface.FirstUParameter(), surface.LastUParameter()};
        item.radius = cylinder.Radius();
        if (isHalfTurn(item.turn)) {
            item.form = Form::Round;
            item.thing = facesAxis(face, surface, item.axis) ? MeasuredThing::Hole : MeasuredThing::Cylinder;
        }
    }
    return item;
}

std::optional<Item> itemOf(const TopoDS_Shape& shape)
{
    if (shape.IsNull()) {
        return std::nullopt;
    }
    switch (shape.ShapeType()) {
    case TopAbs_VERTEX: {
        Item item;
        item.shape = shape;
        item.thing = MeasuredThing::Vertex;
        item.form = Form::Point;
        item.axis.SetLocation(BRep_Tool::Pnt(TopoDS::Vertex(shape)));
        return item;
    }
    case TopAbs_EDGE:
        return edgeItem(TopoDS::Edge(shape));
    case TopAbs_FACE:
        return faceItem(TopoDS::Face(shape));
    case TopAbs_COMPOUND:
    case TopAbs_COMPSOLID:
    case TopAbs_SOLID:
    case TopAbs_SHELL:
    case TopAbs_WIRE:
    case TopAbs_SHAPE:
        return std::nullopt;
    }
    return std::nullopt;
}

bool isFinite(const gp_Pnt& point)
{
    return std::isfinite(point.X()) && std::isfinite(point.Y()) && std::isfinite(point.Z());
}

void add(Measured& m, MeasuredRow row, double value, const std::optional<MeasuredSpan>& span = std::nullopt)
{
    if (!m.main) {
        m.main = row;
    }
    if (!std::isfinite(value) || (span && (!isFinite(span->from) || !isFinite(span->to)))) {
        m.failed.push_back(row);
        return;
    }
    m.rows.push_back({.row = row, .value = value, .span = span});
}

void addSpan(Measured& m, MeasuredRow row, const MeasuredSpan& span)
{
    add(m, row, span.from.Distance(span.to), span);
}

void addClosest(Measured& m, const std::optional<MeasuredSpan>& closest)
{
    if (!closest) {
        if (!m.main) {
            m.main = MeasuredRow::Closest;
        }
        m.failed.push_back(MeasuredRow::Closest);
        return;
    }
    const double value = closest->from.Distance(closest->to);
    const bool repeated = std::ranges::any_of(m.rows, [&](const MeasuredValue& other) {
        return (other.row == m.main || other.row == MeasuredRow::Gap) && unitOf(other.row) == MeasuredUnit::Length &&
               std::abs(other.value - value) < kZeroLength;
    });
    addSpan(m, MeasuredRow::Closest, *closest);
    if (!m.rows.empty() && m.rows.back().row == MeasuredRow::Closest) {
        m.rows.back().repeated = repeated;
    }
}

void addDeltas(Measured& m, const std::optional<MeasuredSpan>& span)
{
    if (!span) {
        m.failed.insert(m.failed.end(), {MeasuredRow::DeltaX, MeasuredRow::DeltaY, MeasuredRow::DeltaZ});
        return;
    }
    const gp_Pnt afterX(span->to.X(), span->from.Y(), span->from.Z());
    const gp_Pnt afterY(span->to.X(), span->to.Y(), span->from.Z());
    addSpan(m, MeasuredRow::DeltaX, {span->from, afterX});
    addSpan(m, MeasuredRow::DeltaY, {afterX, afterY});
    addSpan(m, MeasuredRow::DeltaZ, {afterY, span->to});
}

void addSize(Measured& m, MeasuredRow diameter, MeasuredRow radius, const Item& item)
{
    if (!item.radius) {
        return;
    }
    const gp_Pnt center = item.middle();
    const gp_Dir out = item.outward(item.turn.middle());
    const gp_Pnt rim = moved(center, out, *item.radius);
    if (item.form == Form::Round) {
        addSpan(m, diameter, {moved(center, out, -*item.radius), rim});
    } else {
        addSpan(m, radius, {center, rim});
    }
}

void addSizes(Measured& m, const Item& a, const Item& b)
{
    addSize(m, MeasuredRow::FirstDiameter, MeasuredRow::FirstRadius, a);
    addSize(m, MeasuredRow::SecondDiameter, MeasuredRow::SecondRadius, b);
}

void addAngles(Measured& m, double angle)
{
    const double degrees = angle * 180.0 / std::numbers::pi;
    add(m, MeasuredRow::Angle, degrees);
    add(m, MeasuredRow::OtherAngle, 180.0 - degrees);
}

std::optional<MeasuredSpan> closestPoints(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    try {
        const BRepExtrema_DistShapeShape extrema(a, b);
        if (extrema.IsDone() && extrema.NbSolution() > 0) {
            return MeasuredSpan{extrema.PointOnShape1(1), extrema.PointOnShape2(1)};
        }
    } catch (const Standard_Failure&) {
        return std::nullopt;
    }
    return std::nullopt;
}

gp_Pnt footOnLine(const gp_Pnt& point, const gp_Ax1& line)
{
    return moved(line.Location(), line.Direction(), gp_Vec(line.Location(), point).Dot(gp_Vec(line.Direction())));
}

gp_Pnt footOnPlane(const gp_Pnt& point, const gp_Ax1& normal)
{
    return moved(point, normal.Direction(), gp_Vec(point, normal.Location()).Dot(gp_Vec(normal.Direction())));
}

std::pair<double, double> nearestAlong(const gp_Ax1& a, const gp_Ax1& b)
{
    const gp_Vec da(a.Direction());
    const gp_Vec db(b.Direction());
    const gp_Vec between(a.Location(), b.Location());
    const double cosine = da.Dot(db);
    const double onB = (cosine * between.Dot(da) - between.Dot(db)) / da.CrossSquareMagnitude(db);
    return {between.Dot(da) + cosine * onB, onB};
}

std::optional<gp_Dir> sideOf(const Range& range, const gp_Dir& direction)
{
    const bool forward = range.low >= -kZeroLength;
    const bool backward = range.high <= kZeroLength;
    if (forward == backward) {
        return std::nullopt;
    }
    return forward ? direction : direction.Reversed();
}

std::optional<gp_Dir> sideOf(const Item& line, double spot)
{
    return sideOf(Range{line.along.low - spot, line.along.high - spot}, line.axis.Direction());
}

std::optional<gp_Dir> sideOf(const TopoDS_Shape& face, const gp_Pnt& spot, const gp_Dir& direction)
{
    gp_Trsf toSpot;
    toSpot.SetTransformation(gp_Ax3(spot, direction));
    Bnd_Box box;
    BRepBndLib::AddOptimal(face.Moved(TopLoc_Location(toSpot)), box, false, false);
    if (box.IsVoid()) {
        return std::nullopt;
    }
    return sideOf(Range{box.CornerMin().Z(), box.CornerMax().Z()}, direction);
}

double opening(const std::optional<gp_Dir>& sideA, const std::optional<gp_Dir>& sideB, const gp_Dir& a, const gp_Dir& b)
{
    if (sideA && sideB) {
        return sideA->Angle(*sideB);
    }
    const double angle = a.Angle(b);
    return std::min(angle, std::numbers::pi - angle);
}

double angleOfLines(const Item& a, const Item& b)
{
    const gp_Dir& da = a.axis.Direction();
    const gp_Dir& db = b.axis.Direction();
    const auto [onA, onB] = nearestAlong(a.axis, b.axis);
    if (a.at(onA).Distance(b.at(onB)) > kZeroLength) {
        return opening(std::nullopt, std::nullopt, da, db);
    }
    return opening(sideOf(a, onA), sideOf(b, onB), da, db);
}

double angleToPlane(const Item& line, const Item& plane)
{
    const gp_Dir& direction = line.axis.Direction();
    const gp_Vec normal(plane.axis.Direction());
    const double rise = gp_Vec(direction).Dot(normal);
    const gp_Vec flat = gp_Vec(direction) - normal * rise;
    if (flat.Magnitude() < kZeroAngle) {
        return std::numbers::pi / 2.0;
    }
    const gp_Dir across(flat);
    const double spot = gp_Vec(line.axis.Location(), plane.axis.Location()).Dot(normal) / rise;
    return opening(sideOf(line, spot), sideOf(plane.shape, line.at(spot), across), direction, across);
}

double angleOfPlanes(const Item& a, const Item& b)
{
    const gp_Dir& na = a.axis.Direction();
    const gp_Dir& nb = b.axis.Direction();
    const gp_Dir fold = na.Crossed(nb);
    const gp_Dir acrossA = fold.Crossed(na);
    const gp_Dir acrossB = fold.Crossed(nb);
    const double toFold =
        gp_Vec(a.axis.Location(), b.axis.Location()).Dot(gp_Vec(nb)) / gp_Vec(acrossA).Dot(gp_Vec(nb));
    const gp_Pnt spot = moved(a.axis.Location(), acrossA, toFold);
    return opening(sideOf(a.shape, spot, acrossA), sideOf(b.shape, spot, acrossB), acrossA, acrossB);
}

bool reaches(const Item& round, const gp_Dir& direction)
{
    const gp_Vec out(direction);
    const double angle =
        std::atan2(out.Dot(gp_Vec(round.frame.YDirection())), out.Dot(gp_Vec(round.frame.XDirection())));
    constexpr double kTurn = 2.0 * std::numbers::pi;
    const double past = std::fmod(std::fmod(angle - round.turn.low, kTurn) + kTurn, kTurn);
    return past <= round.turn.high - round.turn.low + kTurnTolerance || past >= kTurn - kTurnTolerance;
}

std::optional<gp_Pnt> rimToward(const Item& round, const gp_Pnt& center, const gp_Pnt& target)
{
    if (center.Distance(target) <= *round.radius) {
        return std::nullopt;
    }
    const gp_Dir out(gp_Vec(center, target));
    return reaches(round, out) ? std::optional(moved(center, out, *round.radius)) : std::nullopt;
}

void addGapBetween(Measured& m, const Item& a, const Item& b, const MeasuredSpan& centers)
{
    const double distance = centers.from.Distance(centers.to);
    const double ra = *a.radius;
    const double rb = *b.radius;
    const gp_Dir toB(gp_Vec(centers.from, centers.to));
    gp_Dir outA = toB;
    gp_Dir outB = toB;
    if (distance >= ra + rb) {
        outB.Reverse();
    } else if (distance > std::abs(ra - rb)) {
        return;
    } else if (rb > ra) {
        outA.Reverse();
        outB.Reverse();
    }
    if (reaches(a, outA) && reaches(b, outB)) {
        addSpan(m, MeasuredRow::Gap, {moved(centers.from, outA, ra), moved(centers.to, outB, rb)});
    }
}

void addWall(Measured& m, const Item& a, const Item& b)
{
    gp_Dir out = a.outward(a.turn.middle());
    if (const gp_Dir other = b.outward(b.turn.middle()); !reaches(b, out) && reaches(a, other)) {
        out = other;
    }
    const gp_Pnt center = a.middle();
    addSpan(m, MeasuredRow::Wall, {moved(center, out, *a.radius), moved(center, out, *b.radius)});
}

void measureRounds(Measured& m, const Item& a, const Item& b, const std::optional<MeasuredSpan>& closest)
{
    if (!a.axis.Direction().IsParallel(b.axis.Direction(), kZeroAngle)) {
        addAngles(m, angleOfLines(a, b));
        addClosest(m, closest);
        return;
    }
    const gp_Pnt center = a.middle();
    const MeasuredSpan centers{center, footOnLine(center, b.axis)};
    if (centers.from.Distance(centers.to) < kZeroLength) {
        if (std::abs(*a.radius - *b.radius) >= kZeroLength) {
            addWall(m, a, b);
        }
        addClosest(m, closest);
    } else {
        addSpan(m, MeasuredRow::CenterToCenter, centers);
        addGapBetween(m, a, b, centers);
        addClosest(m, closest);
        addDeltas(m, centers);
    }
    addSizes(m, a, b);
}

void measureFromPoint(Measured& m, const Item& a, const Item& b, const std::optional<MeasuredSpan>& closest)
{
    const gp_Pnt point = a.axis.Location();
    if (b.form == Form::Round) {
        addSpan(m, MeasuredRow::ToCenter, {point, footOnLine(point, b.axis)});
        addClosest(m, closest);
        return;
    }
    const gp_Pnt other = b.form == Form::Point  ? b.axis.Location()
                         : b.form == Form::Line ? footOnLine(point, b.axis)
                                                : footOnPlane(point, b.axis);
    const MeasuredSpan span{point, other};
    addSpan(m, MeasuredRow::Distance, span);
    addClosest(m, closest);
    addDeltas(m, span);
}

void measureFromLine(Measured& m, const Item& a, const Item& b, const std::optional<MeasuredSpan>& closest)
{
    const gp_Dir& direction = a.axis.Direction();
    const gp_Dir& other = b.axis.Direction();
    const gp_Pnt start = closest ? closest->from : a.middle();
    if (b.form == Form::Plane) {
        m.parallel = direction.IsNormal(other, kZeroAngle);
        if (m.parallel) {
            addSpan(m, MeasuredRow::Distance, {start, footOnPlane(start, b.axis)});
        } else {
            addAngles(m, angleToPlane(a, b));
        }
        addClosest(m, closest);
        return;
    }
    const bool parallel = direction.IsParallel(other, kZeroAngle);
    if (b.form == Form::Round) {
        if (!parallel && !direction.IsNormal(other, kZeroAngle)) {
            addAngles(m, angleOfLines(a, b));
            addClosest(m, closest);
            return;
        }
        MeasuredSpan span{footOnLine(b.middle(), a.axis), b.middle()};
        if (!parallel) {
            const auto [onLine, onAxis] = nearestAlong(a.axis, b.axis);
            span = {a.at(onLine), b.at(onAxis)};
        }
        addSpan(m, MeasuredRow::ToCenter, span);
        if (const std::optional<gp_Pnt> rim = rimToward(b, span.to, span.from)) {
            addSpan(m, MeasuredRow::Gap, {span.from, *rim});
        }
        addClosest(m, closest);
        return;
    }
    m.parallel = parallel;
    if (!parallel) {
        addAngles(m, angleOfLines(a, b));
        addClosest(m, closest);
        addDeltas(m, closest);
        return;
    }
    const MeasuredSpan span{start, footOnLine(start, b.axis)};
    addSpan(m, MeasuredRow::Distance, span);
    addClosest(m, closest);
    addDeltas(m, span);
}

void measureToPlane(Measured& m, const Item& round, const Item& plane, const std::optional<MeasuredSpan>& closest)
{
    const gp_Dir& axis = round.axis.Direction();
    const gp_Dir& normal = plane.axis.Direction();
    const gp_Pnt center = round.middle();
    const MeasuredSpan toPlane{center, footOnPlane(center, plane.axis)};
    if (axis.IsNormal(normal, kZeroAngle)) {
        addSpan(m, MeasuredRow::ToCenter, toPlane);
        if (const std::optional<gp_Pnt> rim = rimToward(round, toPlane.from, toPlane.to)) {
            addSpan(m, MeasuredRow::Gap, {*rim, toPlane.to});
        }
        addClosest(m, closest);
        return;
    }
    if (!axis.IsParallel(normal, kZeroAngle)) {
        addAngles(m, angleToPlane(round, plane));
        addClosest(m, closest);
        return;
    }
    if (round.thing == MeasuredThing::Circle) {
        addSpan(m, MeasuredRow::Height, toPlane);
    }
    addClosest(m, closest);
    addSize(m, MeasuredRow::FirstDiameter, MeasuredRow::FirstRadius, round);
}

void measurePlanes(Measured& m, const Item& a, const Item& b, const std::optional<MeasuredSpan>& closest)
{
    m.parallel = a.axis.Direction().IsParallel(b.axis.Direction(), kZeroAngle);
    if (m.parallel) {
        const gp_Pnt start = closest ? closest->from : facePoint(TopoDS::Face(a.shape));
        addSpan(m, MeasuredRow::Distance, {start, footOnPlane(start, b.axis)});
    } else {
        addAngles(m, angleOfPlanes(a, b));
    }
    addClosest(m, closest);
}

void measureInOrder(Measured& m, const Item& a, const Item& b)
{
    const std::optional<MeasuredSpan> closest = closestPoints(a.shape, b.shape);
    if (b.form == Form::Free) {
        addClosest(m, closest);
        addSizes(m, a, b);
        return;
    }
    switch (a.form) {
    case Form::Point:
        measureFromPoint(m, a, b, closest);
        break;
    case Form::Line:
        measureFromLine(m, a, b, closest);
        break;
    case Form::Round:
        if (b.form == Form::Round) {
            measureRounds(m, a, b, closest);
        } else {
            measureToPlane(m, a, b, closest);
        }
        break;
    case Form::Plane:
        measurePlanes(m, a, b, closest);
        break;
    case Form::Free:
        break;
    }
}

MeasuredRow ofOther(MeasuredRow row)
{
    switch (row) {
    case MeasuredRow::FirstDiameter:
        return MeasuredRow::SecondDiameter;
    case MeasuredRow::SecondDiameter:
        return MeasuredRow::FirstDiameter;
    case MeasuredRow::FirstRadius:
        return MeasuredRow::SecondRadius;
    case MeasuredRow::SecondRadius:
        return MeasuredRow::FirstRadius;
    default:
        return row;
    }
}

void swapPicks(Measured& m)
{
    for (MeasuredValue& value : m.rows) {
        value.row = ofOther(value.row);
        if (value.span) {
            std::swap(value.span->from, value.span->to);
        }
    }
    for (MeasuredRow& row : m.failed) {
        row = ofOther(row);
    }
}

void failAll(Measured& m)
{
    m.main.reset();
    m.rows.clear();
    m.failed.clear();
    m.allFailed = true;
}

void addPoint(Measured& m, const gp_Pnt& point, const std::array<MeasuredRow, 3>& rows)
{
    add(m, rows[0], point.X());
    add(m, rows[1], point.Y());
    add(m, rows[2], point.Z());
}

void addExtent(Measured& m, const Item& item)
{
    if (item.shape.ShapeType() == TopAbs_FACE) {
        add(m, MeasuredRow::Area, area(item.shape));
    } else if (item.shape.ShapeType() == TopAbs_EDGE) {
        const BRepAdaptor_Curve curve(TopoDS::Edge(item.shape));
        add(m, MeasuredRow::Length, length(item.shape),
            MeasuredSpan{curve.Value(curve.FirstParameter()), curve.Value(curve.LastParameter())});
    }
}

void addRadius(Measured& m, const Item& item)
{
    const gp_Pnt center = item.middle();
    addSpan(m, MeasuredRow::Radius, {center, moved(center, item.outward(item.turn.middle()), *item.radius)});
}

void addDiameter(Measured& m, const Item& item)
{
    const gp_Pnt center = item.middle();
    const gp_Dir out = item.outward(item.turn.middle());
    addSpan(m, MeasuredRow::Diameter, {moved(center, out, -*item.radius), moved(center, out, *item.radius)});
}

void measureOne(Measured& m, const Item& item)
{
    if (item.form == Form::Point) {
        addPoint(m, item.axis.Location(), {MeasuredRow::X, MeasuredRow::Y, MeasuredRow::Z});
        return;
    }
    if (item.form == Form::Round) {
        addDiameter(m, item);
        addRadius(m, item);
        if (item.thing != MeasuredThing::Circle) {
            addSpan(m, MeasuredRow::Depth, {item.at(item.along.low), item.at(item.along.high)});
        }
        addExtent(m, item);
        addPoint(m, item.middle(), {MeasuredRow::CenterX, MeasuredRow::CenterY, MeasuredRow::CenterZ});
        return;
    }
    if (item.radius) {
        addRadius(m, item);
    }
    addExtent(m, item);
    if (item.radius) {
        addDiameter(m, item);
    }
}

} // namespace

const MeasuredValue* Measured::find(MeasuredRow row) const
{
    const auto found = std::ranges::find(rows, row, &MeasuredValue::row);
    return found == rows.end() ? nullptr : &*found;
}

RowState Measured::stateOf(MeasuredRow row) const
{
    if (find(row) != nullptr) {
        return RowState::Measured;
    }
    return allFailed || std::ranges::find(failed, row) != failed.end() ? RowState::Failed : RowState::Absent;
}

std::string_view toString(MeasuredRow row)
{
    switch (row) {
    case MeasuredRow::Distance:
        return "distance";
    case MeasuredRow::CenterToCenter:
        return "centers";
    case MeasuredRow::ToCenter:
        return "to_center";
    case MeasuredRow::Wall:
        return "wall";
    case MeasuredRow::Height:
        return "height";
    case MeasuredRow::Closest:
        return "closest";
    case MeasuredRow::Gap:
        return "gap";
    case MeasuredRow::Angle:
        return "angle";
    case MeasuredRow::OtherAngle:
        return "other_angle";
    case MeasuredRow::DeltaX:
        return "delta_x";
    case MeasuredRow::DeltaY:
        return "delta_y";
    case MeasuredRow::DeltaZ:
        return "delta_z";
    case MeasuredRow::FirstDiameter:
        return "first_diameter";
    case MeasuredRow::SecondDiameter:
        return "second_diameter";
    case MeasuredRow::FirstRadius:
        return "first_radius";
    case MeasuredRow::SecondRadius:
        return "second_radius";
    case MeasuredRow::Diameter:
        return "diameter";
    case MeasuredRow::Radius:
        return "radius";
    case MeasuredRow::Length:
        return "length";
    case MeasuredRow::Depth:
        return "depth";
    case MeasuredRow::Area:
        return "area";
    case MeasuredRow::CenterX:
        return "center_x";
    case MeasuredRow::CenterY:
        return "center_y";
    case MeasuredRow::CenterZ:
        return "center_z";
    case MeasuredRow::X:
        return "x";
    case MeasuredRow::Y:
        return "y";
    case MeasuredRow::Z:
        return "z";
    }
    return {};
}

MeasuredUnit unitOf(MeasuredRow row)
{
    switch (row) {
    case MeasuredRow::Angle:
    case MeasuredRow::OtherAngle:
        return MeasuredUnit::Angle;
    case MeasuredRow::Area:
        return MeasuredUnit::Area;
    case MeasuredRow::CenterX:
    case MeasuredRow::CenterY:
    case MeasuredRow::CenterZ:
    case MeasuredRow::X:
    case MeasuredRow::Y:
    case MeasuredRow::Z:
        return MeasuredUnit::Coordinate;
    default:
        return MeasuredUnit::Length;
    }
}

Measured measure(const TopoDS_Shape& shape)
{
    Measured m;
    try {
        if (const std::optional<Item> item = itemOf(shape)) {
            m.things = {item->thing};
            measureOne(m, *item);
        }
    } catch (const Standard_Failure&) {
        failAll(m);
    }
    return m;
}

Measured measure(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    Measured m;
    try {
        const std::optional<Item> first = itemOf(a);
        const std::optional<Item> second = itemOf(b);
        if (!first || !second) {
            return m;
        }
        m.things = {first->thing, second->thing};
        if (first->form <= second->form) {
            measureInOrder(m, *first, *second);
        } else {
            measureInOrder(m, *second, *first);
            swapPicks(m);
        }
    } catch (const Standard_Failure&) {
        failAll(m);
    }
    return m;
}

BodyProperties properties(const TopoDS_Shape& shape)
{
    BodyProperties result;
    if (holdsSolid(shape)) {
        GProp_GProps volumeProps;
        BRepGProp::VolumeProperties(shape, volumeProps);
        result.volume = volumeProps.Mass();
        result.centerOfMass = volumeProps.CentreOfMass();
    }
    GProp_GProps surfaceProps;
    BRepGProp::SurfaceProperties(shape, surfaceProps);
    result.area = surfaceProps.Mass();
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, false, false);
    if (!box.IsVoid()) {
        result.boxMin = box.CornerMin();
        result.boxMax = box.CornerMax();
    }
    return result;
}

} // namespace kalve137::geometry
