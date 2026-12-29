// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <BRepBuilderAPI_MakeFace.hxx>
#include <GeomAPI_PointsToBSplineSurface.hxx>
#include <Geom_BSplineSurface.hxx>
#include <NCollection_Array2.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <cmath>
#include <cstdint>
#include <limits>

namespace kalve137::geometry::test {

class Dice {
public:
    explicit Dice(std::uint32_t seed) : m_state(seed) {}

    double roll(double low, double high)
    {
        m_state = m_state * 1664525U + 1013904223U;
        return std::lerp(low, high, static_cast<double>(m_state) / std::numeric_limits<std::uint32_t>::max());
    }

    gp_Trsf place()
    {
        const double x = roll(-1, 1);
        const double y = roll(-1, 1);
        const double z = roll(0.1, 1);
        gp_Trsf turn;
        turn.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(x, y, z)), roll(0, 6));
        const double dx = roll(-14, 14);
        const double dy = roll(-14, 14);
        const double dz = roll(-14, 14);
        gp_Trsf shift;
        shift.SetTranslation(gp_Vec(dx, dy, dz));
        return shift * turn;
    }

private:
    std::uint32_t m_state;
};

inline TopoDS_Face bumps(Dice& dice, const gp_Trsf& where, double height = 1.0)
{
    NCollection_Array2<gp_Pnt> points(1, 8, 1, 8);
    for (int i = 1; i <= 8; ++i) {
        for (int j = 1; j <= 8; ++j) {
            points(i, j) = gp_Pnt(3.0 * i, 3.0 * j, dice.roll(-height, height)).Transformed(where);
        }
    }
    GeomAPI_PointsToBSplineSurface fit;
    fit.Interpolate(points);
    return BRepBuilderAPI_MakeFace(fit.Surface(), 1e-6).Face();
}

} // namespace kalve137::geometry::test
