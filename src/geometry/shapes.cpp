// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/shapes.h"

#include "geometry/guard.h"
#include "geometry/modeling.h"
#include "geometry/shape_history.h"
#include "geometry/shape_lock.h"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_IndexedMap.hxx>
#include <OSD_Parallel.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>

#include <cmath>
#include <cstddef>
#include <numeric>

namespace kalve137::geometry {

namespace {

constexpr double kLostShare = 1e-3;
constexpr const char* kNotClosed = "Not a closed solid";

double solidVolume(const TopoDS_Shape& shape)
{
    double total = 0.0;
    for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
        total += std::abs(volume(it.Current()));
    }
    return total;
}

template <typename Measure>
double sumOver(const std::vector<TopoDS_Shape>& shapes, Measure measure)
{
    std::vector<double> values(shapes.size(), 0.0);
    OSD_Parallel::For(0, static_cast<int>(shapes.size()), [&](int i) {
        values[static_cast<std::size_t>(i)] = measure(shapes[static_cast<std::size_t>(i)]);
    });
    return std::accumulate(values.begin(), values.end(), 0.0);
}

} // namespace

TopoDS_Shape makeBox(double dx, double dy, double dz)
{
    return BRepPrimAPI_MakeBox(dx, dy, dz).Shape();
}

TopoDS_Shape makeCylinder(const gp_Pnt& baseCenter, double radius, double height)
{
    const gp_Ax2 axis(baseCenter, gp_Dir(0.0, 0.0, 1.0));
    return BRepPrimAPI_MakeCylinder(axis, radius, height).Shape();
}

TopoDS_Shape cut(const TopoDS_Shape& base, const TopoDS_Shape& tool, BRepTools_History* history)
{
    return guarded("Cut failed", [&] {
        BRepAlgoAPI_Cut op(base, tool);
        requireWhole(op, "Cut failed");
        if (holdsSolid(base) && !holdsSolid(op.Shape())) {
            const double whole = solidVolume(base);
            if (whole - commonVolume(base, tool) > kLostShare * whole) {
                fail("Cut failed");
            }
        }
        record(history, op.History());
        return op.Shape();
    });
}

bool everySolidIsClosed(const TopoDS_Shape& shape)
{
    for (TopExp_Explorer solid(shape, TopAbs_SOLID); solid.More(); solid.Next()) {
        TopExp_Explorer shell(solid.Current(), TopAbs_SHELL);
        if (!shell.More()) {
            return false;
        }
        for (; shell.More(); shell.Next()) {
            if (!BRep_Tool::IsClosed(shell.Current())) {
                return false;
            }
        }
    }
    return true;
}

Bnd_Box boxAround(const TopoDS_Shape& shape, double reach)
{
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    box.Enlarge(reach);
    return box;
}

double commonVolume(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    const ShapeChangeLock lock;
    return commonVolumeUnlocked(a, b);
}

double commonVolumeUnlocked(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    constexpr const char* kFailed = "Could not check for overlap";
    return attempted(kFailed, [&] {
        if (!holdsSolid(a) || !holdsSolid(b)) {
            fail(kNotClosed);
        }
        if (boxAround(a).IsOut(boxAround(b))) {
            return 0.0;
        }
        if (!everySolidIsClosed(a) || !everySolidIsClosed(b)) {
            fail(kNotClosed);
        }
        BRepAlgoAPI_Common op;
        op.SetArguments(only(a));
        op.SetTools(only(b));
        op.SetNonDestructive(true);
        op.Build();
        requireWhole(op, kFailed);
        const double shared = solidVolume(op.Shape());
        if (!std::isfinite(shared)) {
            fail(kFailed);
        }
        return shared;
    });
}

double volume(const TopoDS_Shape& shape)
{
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.Mass();
}

double area(const TopoDS_Shape& shape)
{
    GProp_GProps props;
    BRepGProp::SurfaceProperties(shape, props);
    return props.Mass();
}

gp_Pnt areaCentroid(const TopoDS_Shape& shape)
{
    GProp_GProps props;
    BRepGProp::SurfaceProperties(shape, props);
    return props.CentreOfMass();
}

double length(const TopoDS_Shape& shape)
{
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapes(shape, TopAbs_EDGE, edges);
    double total = 0.0;
    for (int i = 1; i <= edges.Extent(); ++i) {
        GProp_GProps props;
        BRepGProp::LinearProperties(edges(i), props);
        total += props.Mass();
    }
    return total;
}

double totalArea(const std::vector<TopoDS_Shape>& shapes)
{
    return sumOver(shapes, [](const TopoDS_Shape& shape) { return area(shape); });
}

double totalLength(const std::vector<TopoDS_Shape>& shapes)
{
    return sumOver(shapes, [](const TopoDS_Shape& shape) { return length(shape); });
}

} // namespace kalve137::geometry
