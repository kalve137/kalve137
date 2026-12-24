// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/meshing.h"

#include "geometry/shape_lock.h"

#include <BRepBndLib.hxx>
#include <BRepMesh_Context.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <Bnd_Box.hxx>
#include <IMeshData_Status.hxx>
#include <Message_ProgressIndicator.hxx>

#include <algorithm>

namespace kalve137::geometry {

namespace {

class StopProgress : public Message_ProgressIndicator {
public:
    explicit StopProgress(const std::function<bool()>& stopped) : m_stopped(stopped) {}

    bool UserBreak() override { return m_stopped && m_stopped(); }

    void Show(const Message_ProgressScope&, const bool) override {}

private:
    const std::function<bool()>& m_stopped;
};

class StopContext : public BRepMesh_Context {
public:
    explicit StopContext(const Handle(StopProgress)& progress) : m_progress(progress) {}

    bool BuildModel() override { return !m_progress->UserBreak() && BRepMesh_Context::BuildModel(); }

    bool DiscretizeEdges() override { return !m_progress->UserBreak() && BRepMesh_Context::DiscretizeEdges(); }

    bool HealModel() override { return !m_progress->UserBreak() && BRepMesh_Context::HealModel(); }

    bool PreProcessModel() override { return !m_progress->UserBreak() && BRepMesh_Context::PreProcessModel(); }

private:
    Handle(StopProgress) m_progress;
};

} // namespace

double displayDeflection(const TopoDS_Shape& shape)
{
    Bnd_Box box;
    BRepBndLib::Add(shape, box, false);
    if (box.IsVoid()) {
        return 0.0;
    }
    double xMin = 0.0;
    double yMin = 0.0;
    double zMin = 0.0;
    double xMax = 0.0;
    double yMax = 0.0;
    double zMax = 0.0;
    box.Get(xMin, yMin, zMin, xMax, yMax, zMax);
    const double side = std::max({xMax - xMin, yMax - yMin, zMax - zMin});
    return snapshot::chordDeflection(side);
}

void ensureMesh(const TopoDS_Shape& shape, const std::function<bool()>& stopped)
{
    const double deflection = displayDeflection(shape);
    if (deflection <= 0.0 || BRepTools::Triangulation(shape, deflection)) {
        return;
    }
    const ShapeChangeLock lock;
    BRepMesh_IncrementalMesh mesher;
    mesher.SetShape(shape);
    mesher.ChangeParameters().Deflection = deflection;
    mesher.ChangeParameters().Angle = kDisplayDeviationAngle;
    mesher.ChangeParameters().InParallel = true;
    const Handle(StopProgress) progress = new StopProgress(stopped);
    mesher.Perform(new StopContext(progress), progress->Start());
    if ((mesher.GetStatusFlags() & IMeshData_UserBreak) != 0) {
        BRepTools::Clean(shape);
        throw MeshStopped();
    }
}

} // namespace kalve137::geometry
