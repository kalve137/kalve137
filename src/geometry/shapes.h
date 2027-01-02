// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Bnd_Box.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include <functional>
#include <optional>
#include <vector>

class BRepTools_History;

namespace kalve137::geometry {

struct Integrated {
    double amount = 0.0;
    gp_Pnt center;
};

TopoDS_Shape makeBox(double dx, double dy, double dz);
TopoDS_Shape makeCylinder(const gp_Pnt& baseCenter, double radius, double height);
TopoDS_Shape cut(const TopoDS_Shape& base, const TopoDS_Shape& tool, BRepTools_History* history = nullptr);
bool everySolidIsClosed(const TopoDS_Shape& shape);
bool hasOneVolume(const TopoDS_Shape& solid);
std::optional<TopoDS_Shape> turnedOutward(const TopoDS_Shape& solid);
Bnd_Box boxAround(const TopoDS_Shape& shape, double reach = 0.0);
Integrated volumeAndCenter(const TopoDS_Shape& shape);
Integrated areaAndCenter(const TopoDS_Shape& shape);
std::optional<Integrated> volumeAndCenterUnless(const std::function<bool()>& stopped, const TopoDS_Shape& shape);
std::optional<Integrated> areaAndCenterUnless(const std::function<bool()>& stopped, const TopoDS_Shape& shape);
double volume(const TopoDS_Shape& shape);

struct Overlap {
    double volume = 0.0;
    Bnd_Box box;
};

Overlap overlapOf(const TopoDS_Shape& a, const TopoDS_Shape& b, const std::function<bool()>& stopped = {});
double commonVolume(const TopoDS_Shape& a, const TopoDS_Shape& b);
double commonVolumeUnlocked(const TopoDS_Shape& a, const TopoDS_Shape& b);
bool isValidSolid(const TopoDS_Shape& shape);
double area(const TopoDS_Shape& shape);
gp_Pnt areaCentroid(const TopoDS_Shape& shape);
double length(const TopoDS_Shape& shape);
double totalArea(const std::vector<TopoDS_Shape>& shapes);
double totalLength(const std::vector<TopoDS_Shape>& shapes);

} // namespace kalve137::geometry
