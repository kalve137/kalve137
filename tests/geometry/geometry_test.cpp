// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/body_mesh.h"
#include "geometry/exchange.h"
#include "geometry/face_colors.h"
#include "geometry/measure.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "geometry/topology.h"

#include "free_shapes.h"

#include <gtest/gtest.h>

#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_NurbsConvert.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepTools.hxx>
#include <BRepTools_History.hxx>
#include <BRepTools_ReShape.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <DESTEP_Parameters.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <Geom_BSplineCurve.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <NCollection_HArray1.hxx>
#include <NCollection_IndexedMap.hxx>
#include <Precision.hxx>
#include <Quantity_Color.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TDF_Label.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_CompSolid.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <TopoDS_Wire.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp.hxx>
#include <gp_Ax2.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <regex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace kalve137::geometry;

class Blockers {
public:
    explicit Blockers(const std::vector<TopoDS_Shape>& shapes)
    {
        m_meshes.reserve(shapes.size());
        for (const TopoDS_Shape& shape : shapes) {
            m_meshes.push_back(meshBody(shape));
        }
        std::vector<const kalve137::snapshot::Mesh*> meshes;
        meshes.reserve(m_meshes.size());
        for (const kalve137::snapshot::Mesh& mesh : m_meshes) {
            meshes.push_back(&mesh);
        }
        m_blockers = std::make_unique<ViewBlockers>(meshes);
    }

    bool blocks(const gp_Pnt& point, const gp_Dir& towardViewer,
                double viewerDistance = std::numeric_limits<double>::infinity()) const
    {
        return m_blockers->blocks(point, towardViewer, viewerDistance);
    }

private:
    std::vector<kalve137::snapshot::Mesh> m_meshes;
    std::unique_ptr<ViewBlockers> m_blockers;
};

TopoDS_Shape boxAt(const gp_Pnt& corner, double side)
{
    gp_Trsf move;
    move.SetTranslation(gp_Vec(gp_Pnt(), corner));
    return makeBox(side, side, side).Moved(TopLoc_Location(move));
}

enum class FirstFace { Missing, InsideOut };

TopoDS_Shape boxWithFirstFace(FirstFace first)
{
    BRep_Builder builder;
    TopoDS_Shell shell;
    builder.MakeShell(shell);
    TopExp_Explorer face(makeBox(10.0, 10.0, 10.0), TopAbs_FACE);
    if (first == FirstFace::InsideOut) {
        builder.Add(shell, face.Current().Reversed());
    }
    for (face.Next(); face.More(); face.Next()) {
        builder.Add(shell, face.Current());
    }
    TopoDS_Solid solid;
    builder.MakeSolid(solid);
    builder.Add(solid, shell);
    return solid;
}

TEST(Geometry, BoxVolume)
{
    EXPECT_NEAR(volume(makeBox(100.0, 50.0, 90.0)), 450000.0, 1e-6);
}

TEST(Geometry, BoxAreaAndEdgeLength)
{
    const TopoDS_Shape box = makeBox(10.0, 20.0, 30.0);
    EXPECT_NEAR(area(box), 2.0 * (10.0 * 20.0 + 10.0 * 30.0 + 20.0 * 30.0), 1e-6);
    EXPECT_NEAR(length(box), 4.0 * (10.0 + 20.0 + 30.0), 1e-6);
}

struct Loop {
    TopoDS_Face face;
    double area = 0.0;
    double length = 0.0;
    double turnedVolume = 0.0;
    double turnedArea = 0.0;
};

Loop wavyLoop()
{
    constexpr int kPoints = 20;
    constexpr int kSteps = 400000;
    test::Dice dice(137);
    const Handle(NCollection_HArray1<gp_Pnt>) points = new NCollection_HArray1<gp_Pnt>(1, kPoints);
    for (int i = 1; i <= kPoints; ++i) {
        const double angle = 2.0 * std::numbers::pi * i / kPoints;
        const double radius = dice.roll(18.0, 22.0);
        points->SetValue(i, gp_Pnt(60.0 + radius * std::cos(angle), radius * std::sin(angle), 0.0));
    }
    GeomAPI_Interpolate through(points, true, Precision::Confusion());
    through.Perform();
    const Handle(Geom_BSplineCurve) curve = through.Curve();
    Loop loop;
    loop.face = BRepBuilderAPI_MakeFace(gp_Pln(gp::XOY()),
                                        BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(curve).Edge()).Wire())
                    .Face();
    const double first = curve->FirstParameter();
    const double span = curve->LastParameter() - first;
    gp_Pnt from = curve->Value(first);
    for (int i = 1; i <= kSteps; ++i) {
        const gp_Pnt to = curve->Value(first + span * i / kSteps);
        const double rise = to.Y() - from.Y();
        const double side = from.Distance(to);
        loop.area += (from.X() + to.X()) / 2.0 * rise;
        loop.length += side;
        loop.turnedVolume +=
            std::numbers::pi * (from.X() * from.X() + from.X() * to.X() + to.X() * to.X()) / 3.0 * rise;
        loop.turnedArea += std::numbers::pi * (from.X() + to.X()) * side;
        from = to;
    }
    return loop;
}

std::vector<TopoDS_Face> flatFaces(const TopoDS_Shape& shape)
{
    std::vector<TopoDS_Face> flat;
    for (TopExp_Explorer face(shape, TopAbs_FACE); face.More(); face.Next()) {
        if (BRepAdaptor_Surface(TopoDS::Face(face.Current())).GetType() == GeomAbs_Plane) {
            flat.push_back(TopoDS::Face(face.Current()));
        }
    }
    return flat;
}

TEST(Geometry, SplineBodiesMeasureAsTheirFormula)
{
    constexpr double kPi = std::numbers::pi;
    struct Case {
        const char* name;
        TopoDS_Shape shape;
        double volume;
        double area;
        std::optional<gp_Pnt> center;
        std::optional<gp_Pnt> corner;
    };
    const auto fromStep = [](const char* file) {
        const std::vector<StepPart> parts =
            readStep(std::filesystem::path(KALVE137_SOURCE_DIR) / "tests" / "geometry" / "fixtures" / file).parts;
        return parts.size() == 1 ? parts.front().shape : TopoDS_Shape();
    };
    constexpr double kHeight = 10.0;
    constexpr double kWall = 0.5;
    const Loop loop = wavyLoop();
    const TopoDS_Shape extruded = extrude({loop.face}, gp_Vec(), gp_Vec(0.0, 0.0, kHeight)).front().shape;
    const double wallArea = loop.length * kWall + kPi * kWall * kWall;
    const std::vector<Case> cases{
        {"cylinder", fromStep("cylinder_nurbs.step"), 3000.0 * kPi, 800.0 * kPi, {{0, 0, 15}}, {{10, 10, 30}}},
        {"dome", fromStep("dome_nurbs.step"), 16000.0 * kPi / 3.0, 1200.0 * kPi, {{0, 0, 7.5}}, {{20, 20, 20}}},
        {"torus ring",
         fromStep("torus_ring_nurbs.step"),
         500.0 * kPi * kPi,
         400.0 * kPi + 200.0 * kPi * kPi,
         {{0, 0, 20.0 / (3.0 * kPi)}},
         {{25, 25, 5}}},
        {"extruded", extruded, loop.area * kHeight, 2.0 * loop.area + loop.length * kHeight, {}, {}},
        {"revolved",
         revolve({loop.face}, gp::OY(), 2.0 * kPi).front().shape,
         loop.turnedVolume,
         loop.turnedArea,
         {},
         {}},
        {"offset wall",
         shell(extruded, flatFaces(extruded), kWall, false),
         wallArea * kHeight,
         2.0 * wallArea + 2.0 * (loop.length + kPi * kWall) * kHeight,
         {},
         {}},
    };
    for (const Case& test : cases) {
        ASSERT_FALSE(test.shape.IsNull()) << test.name;
        const BodyProperties read = properties(test.shape);
        ASSERT_TRUE(read.volume && read.centerOfMass) << test.name;
        const auto tolerance = [](double exact) { return std::max(1e-3, 1e-7 * exact); };
        EXPECT_NEAR(*read.volume, test.volume, tolerance(test.volume)) << test.name;
        EXPECT_NEAR(read.area, test.area, tolerance(test.area)) << test.name;
        EXPECT_NEAR(volume(test.shape), test.volume, tolerance(test.volume)) << test.name;
        EXPECT_NEAR(volume(test.shape.Reversed()), -test.volume, tolerance(test.volume)) << test.name << " inside out";
        if (test.center) {
            EXPECT_LT(read.centerOfMass->Distance(*test.center), 1e-5) << test.name;
        }
        if (test.corner) {
            EXPECT_LT(read.boxMax.Distance(*test.corner), 1e-3) << test.name;
        }
    }
}

TEST(Geometry, CutCylinderThroughBox)
{
    const TopoDS_Shape box = makeBox(100.0, 50.0, 90.0);
    const TopoDS_Shape hole = makeCylinder(gp_Pnt(50.0, 25.0, 0.0), 10.0, 90.0);

    const double expected = 450000.0 - std::numbers::pi * 10.0 * 10.0 * 90.0;
    EXPECT_NEAR(volume(cut(box, hole)), expected, 1e-3);
}

TopoDS_Shape solidOf(const std::vector<TopoDS_Shape>& shells)
{
    BRep_Builder builder;
    TopoDS_Solid solid;
    builder.MakeSolid(solid);
    for (const TopoDS_Shape& shell : shells) {
        builder.Add(solid, shell);
    }
    return solid;
}

TEST(Geometry, ASolidStoredInsideOutIsTurnedOrRefused)
{
    const TopoDS_Shape big = TopExp_Explorer(makeBox(10.0, 10.0, 10.0), TopAbs_SHELL).Current();
    const auto smallAt = [](double x) { return TopExp_Explorer(boxAt({x, 2.0, 2.0}, 5.0), TopAbs_SHELL).Current(); };
    struct Case {
        const char* what;
        TopoDS_Shape solid;
        double stored;
        std::optional<double> turned;
    };
    const std::vector<Case> cases{
        {"right", solidOf({big}), 1000.0, 1000.0},
        {"right with a cavity", solidOf({big, smallAt(2.0).Reversed()}), 875.0, 875.0},
        {"faces inward", solidOf({big.Reversed()}), -1000.0, 1000.0},
        {"reversed as a whole", solidOf({big}).Reversed(), -1000.0, 1000.0},
        {"hollow and inside out", solidOf({big.Reversed(), smallAt(2.0)}), -875.0, 875.0},
        {"one lump inside out", solidOf({smallAt(30.0).Reversed(), big}), 875.0, std::nullopt},
    };
    for (const Case& test : cases) {
        EXPECT_NEAR(volume(test.solid), test.stored, 1e-6) << test.what;
        const std::optional<TopoDS_Shape> turned = turnedOutward(test.solid);
        ASSERT_EQ(turned.has_value(), test.turned.has_value()) << test.what;
        if (turned) {
            EXPECT_NEAR(volume(*turned), *test.turned, 1e-6) << test.what;
            EXPECT_EQ(turned->IsSame(test.solid), test.stored > 0.0) << test.what;
        }
        EXPECT_TRUE(hasOneVolume(test.solid)) << test.what;
    }
    EXPECT_FALSE(hasOneVolume(boxWithFirstFace(FirstFace::InsideOut)));
    EXPECT_FALSE(hasOneVolume(boxWithFirstFace(FirstFace::Missing)));
}

TEST(Modeling, BooleansThatLoseFacesFail)
{
    const TopoDS_Shape open = boxWithFirstFace(FirstFace::Missing);
    const TopoDS_Shape tool = boxAt(gp_Pnt(5.0, 5.0, 5.0), 10.0);
    EXPECT_THROW(cut(open, tool), std::runtime_error);
    EXPECT_THROW(fuse(open, tool), std::runtime_error);
    EXPECT_THROW(common(open, tool), std::runtime_error);
    EXPECT_THROW(overlaps(open, tool), std::runtime_error);
}

TEST(CommonVolume, CountsOnlyWhatBothBodiesFill)
{
    const TopoDS_Shape box = boxAt(gp_Pnt(0.0, 0.0, 0.0), 10.0);
    EXPECT_NEAR(commonVolume(box, boxAt(gp_Pnt(5.0, 6.0, 7.0), 10.0)), 5.0 * 4.0 * 3.0, 1e-9);
    EXPECT_NEAR(commonVolume(box, makeCylinder(gp_Pnt(5.0, 5.0, 4.0), 2.0, 20.0)), std::numbers::pi * 4.0 * 6.0, 1e-6);
    EXPECT_NEAR(commonVolume(box, boxAt(gp_Pnt(4.0, 4.0, 4.0), 2.0)), 8.0, 1e-9) << "one inside the other";
    EXPECT_NEAR(commonVolume(boxAt(gp_Pnt(4.0, 4.0, 4.0), 2.0), box), 8.0, 1e-9) << "the other way around";
    EXPECT_NEAR(commonVolume(box, box), 1000.0, 1e-9);
    EXPECT_EQ(commonVolume(box, boxAt(gp_Pnt(10.0, 0.0, 0.0), 10.0)), 0.0) << "touching faces";
    EXPECT_EQ(commonVolume(box, boxAt(gp_Pnt(100.0, 0.0, 0.0), 10.0)), 0.0) << "far apart";
}

TEST(CommonVolume, AnErrorIsNeverZero)
{
    const TopoDS_Shape tool = boxAt(gp_Pnt(5.0, 5.0, 5.0), 10.0);
    const auto errorOf = [&](const TopoDS_Shape& shape) -> std::string {
        try {
            return std::format("{} mm3", commonVolume(shape, tool));
        } catch (const std::runtime_error& error) {
            return error.what();
        }
    };
    const TopoDS_Shape skin = TopExp_Explorer(makeBox(10.0, 10.0, 10.0), TopAbs_SHELL).Current();
    EXPECT_EQ(errorOf(skin), "Not a closed solid");
    EXPECT_EQ(errorOf(boxWithFirstFace(FirstFace::Missing)), "Not a closed solid");
    EXPECT_EQ(errorOf(TopoDS_Shape()), "Not a closed solid");
    EXPECT_EQ(errorOf(boxWithFirstFace(FirstFace::InsideOut)), "Could not check for overlap");
}

TEST(CommonVolume, LeavesBothBodiesAsTheyWere)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const TopoDS_Shape other = boxAt(gp_Pnt(3.0, -1.5e-7, 10.0), 5.0);
    commonVolume(box, other);
    for (const TopoDS_Shape& shape : {box, other}) {
        for (TopExp_Explorer it(shape, TopAbs_VERTEX); it.More(); it.Next()) {
            EXPECT_EQ(BRep_Tool::Tolerance(TopoDS::Vertex(it.Current())), Precision::Confusion());
        }
    }
}

TEST(Modeling, TouchesFindsContactAndNothingElse)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const TopoDS_Shape pin = makeCylinder(gp_Pnt(5.0, 5.0, 0.0), 3.0, 10.0);
    meshBody(pin);
    const TopoDS_Shape hollow = shell(makeBox(40.0, 40.0, 40.0), {}, 2.0, true);
    const auto at = [](double x, double y, double z, double size = 10.0) { return boxAt(gp_Pnt(x, y, z), size); };
    struct Case {
        const char* what;
        TopoDS_Shape body;
        TopoDS_Shape tool;
        bool touches;
    };
    const std::vector<Case> cases{
        {"face to face", box, at(10, 2, 2), true},
        {"edge to edge", box, at(10, 10, 0), true},
        {"corner to corner", box, at(10, 10, 10), true},
        {"through each other", box, at(5, 5, 5), true},
        {"tool inside the body", box, at(4, 4, 4, 2), true},
        {"body inside the tool", box, at(-5, -5, -5, 30), true},
        {"within the touch distance", box, at(10.0 + 5e-7, 0, 0), true},
        {"just apart", box, at(10.0 + 1e-5, 0, 0), false},
        {"far apart", box, at(100, 0, 0), false},
        {"flat on a round side", pin, at(8, 0, 0), true},
        {"just off a round side", pin, at(8.0 + 1e-5, 0, 0), false},
        {"boxes meet beside a round side", pin, at(7.5, 7.5, 0), false},
        {"on the wall of a cavity", hollow, at(2, 10, 10), true},
        {"free in a cavity", hollow, at(15, 15, 15), false},
        {"far from an inside out body", box.Reversed(), at(100, 0, 0), false},
    };
    for (const Case& c : cases) {
        EXPECT_EQ(touches(c.body, c.tool), c.touches) << c.what;
    }
}

TEST(Modeling, ShellWithoutOpenFacesLeavesClosedCavity)
{
    const TopoDS_Shape hollow = shell(makeBox(20.0, 40.0, 10.0), {}, 2.0, true);
    EXPECT_NEAR(volume(hollow), 8000.0 - 16.0 * 36.0 * 6.0, 1e-3);
}

TEST(Modeling, ShellRejectsWallsThickerThanBody)
{
    const TopoDS_Shape box = makeBox(20.0, 40.0, 10.0);
    const std::optional<TopoDS_Face> top = findFace(box, gp_Pnt(10.0, 20.0, 10.0), 1e-3);
    ASSERT_TRUE(top);
    EXPECT_THROW(shell(box, {*top}, 15.0, true), std::runtime_error);
}

TEST(Modeling, ShellThickerThanRoundsLeavesSharpInnerCorners)
{
    const TopoDS_Shape box = makeBox(20.0, 40.0, 10.0);
    std::vector<TopoDS_Edge> edges;
    for (TopExp_Explorer it(box, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
        if (edgeMidpoint(edge).Z() < 9.0) {
            edges.push_back(edge);
        }
    }
    const TopoDS_Shape rounded = fillet(box, edges, 1.0);
    const std::optional<TopoDS_Face> top = findFace(rounded, gp_Pnt(10.0, 20.0, 10.0), 1e-3);
    ASSERT_TRUE(top);

    EXPECT_NEAR(volume(shell(rounded, {*top}, 2.0, true)), volume(rounded) - 16.0 * 36.0 * 8.0, 1e-3);
    EXPECT_GT(volume(shell(rounded, {*top}, 0.5, true)), 0.0);
}

TEST(Modeling, ShellNamesTheRoundAnOpenFaceRunsInto)
{
    const TopoDS_Shape box = makeBox(60.0, 30.0, 10.0);
    std::vector<TopoDS_Edge> edges;
    for (TopExp_Explorer it(box, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
        if (edgeMidpoint(edge).Distance(gp_Pnt(30.0, 0.0, 10.0)) < 1e-6) {
            edges.push_back(edge);
        }
    }
    const TopoDS_Shape rounded = fillet(box, edges, 3.0);
    const std::optional<TopoDS_Face> top = findFace(rounded, gp_Pnt(30.0, 15.0, 10.0), 1e-3);
    ASSERT_TRUE(top);

    try {
        shell(rounded, {*top}, 2.0, true);
        SUCCEED();
    } catch (const std::runtime_error& error) {
        EXPECT_NE(std::string(error.what()).find("runs smoothly into a round"), std::string::npos) << error.what();
    }
}

TEST(Modeling, ShellNamesWallsAnOpenFaceCutsOff)
{
    const auto pocketedBox = [](double depth) {
        gp_Trsf at;
        at.SetTranslation(gp_Vec(15.0, 10.0, 80.0 - depth));
        return cut(makeBox(60.0, 40.0, 80.0), makeBox(30.0, 20.0, depth).Moved(TopLoc_Location(at)));
    };
    for (const double depth : {10.0, 2.0}) {
        const TopoDS_Shape pocketed = pocketedBox(depth);
        const std::optional<TopoDS_Face> top = findFace(pocketed, gp_Pnt(5.0, 5.0, 80.0), 1e-3);
        ASSERT_TRUE(top);
        for (const bool inside : {true, false}) {
            try {
                shell(pocketed, {*top}, 2.0, inside);
                ADD_FAILURE() << depth << " " << inside;
            } catch (const std::runtime_error& error) {
                EXPECT_NE(std::string(error.what()).find("separate pieces"), std::string::npos)
                    << depth << " " << inside << " " << error.what();
            }
        }

        std::vector<TopoDS_Face> open{*top};
        for (const gp_Pnt& point : {gp_Pnt(30.0, 20.0, 80.0 - depth), gp_Pnt(15.0, 20.0, 80.0 - depth / 2.0),
                                    gp_Pnt(45.0, 20.0, 80.0 - depth / 2.0), gp_Pnt(30.0, 10.0, 80.0 - depth / 2.0),
                                    gp_Pnt(30.0, 30.0, 80.0 - depth / 2.0)}) {
            const std::optional<TopoDS_Face> face = findFace(pocketed, point, 1e-3);
            ASSERT_TRUE(face);
            open.push_back(*face);
        }
        EXPECT_NEAR(volume(shell(pocketed, open, 2.0, true)), 60.0 * 40.0 * 80.0 - 56.0 * 36.0 * 78.0, 1e-3) << depth;
    }

    for (const double depth : {10.0, 1.0}) {
        const TopoDS_Shape pocketed = pocketedBox(depth);
        const std::optional<TopoDS_Face> floor = findFace(pocketed, gp_Pnt(30.0, 20.0, 80.0 - depth), 1e-3);
        ASSERT_TRUE(floor);
        try {
            shell(pocketed, {*floor}, 2.0, true);
            ADD_FAILURE() << depth;
        } catch (const std::runtime_error& error) {
            EXPECT_NE(std::string(error.what()).find("can't be hollowed through"), std::string::npos)
                << depth << " " << error.what();
        }
    }
}

TEST(Modeling, PressPullMovesFlatFreeformFaces)
{
    const TopoDS_Shape box = BRepBuilderAPI_NurbsConvert(makeBox(40.0, 20.0, 10.0)).Shape();
    for (const double z : {10.0, 0.0}) {
        const std::optional<TopoDS_Face> face = findFace(box, gp_Pnt(20.0, 10.0, z), 1e-3);
        ASSERT_TRUE(face);
        ASSERT_NE(BRepAdaptor_Surface(*face).GetType(), GeomAbs_Plane);
        for (const double distance : {5.0, -5.0}) {
            const TopoDS_Shape moved = offsetFaces(box, {*face}, distance);
            EXPECT_NEAR(volume(moved), 40.0 * 20.0 * (10.0 + distance), 1e-3) << z << " " << distance;
            EXPECT_TRUE(BRepCheck_Analyzer(moved).IsValid()) << z << " " << distance;
        }
    }
}

TEST(Modeling, PressPullRefusesCurvedFreeformFaces)
{
    const TopoDS_Shape pin = BRepBuilderAPI_NurbsConvert(makeCylinder(gp_Pnt(0.0, 0.0, 0.0), 5.0, 10.0)).Shape();
    const std::optional<TopoDS_Face> side = findFace(pin, gp_Pnt(5.0, 0.0, 5.0), 1e-3);
    ASSERT_TRUE(side);
    ASSERT_EQ(BRepAdaptor_Surface(*side).GetType(), GeomAbs_BSplineSurface);
    try {
        offsetFaces(pin, {*side}, 2.0);
        ADD_FAILURE() << "a curved face moved";
    } catch (const std::runtime_error& error) {
        EXPECT_STREQ(error.what(), "Press Pull moves flat faces only");
    }
}

TEST(Modeling, FacePointAvoidsHoles)
{
    const TopoDS_Shape block = cut(makeBox(100.0, 50.0, 90.0), makeCylinder(gp_Pnt(50.0, 25.0, 0.0), 10.0, 90.0));
    const std::optional<TopoDS_Face> top = findFace(block, gp_Pnt(5.0, 5.0, 90.0), 1e-3);
    ASSERT_TRUE(top);
    const gp_Pnt point = facePoint(*top);
    EXPECT_NEAR(point.Z(), 90.0, 1e-6);
    EXPECT_GT(gp_Pnt(50.0, 25.0, 90.0).Distance(point), 10.0);
    const std::optional<TopoDS_Face> found = findFace(block, point, 1e-3);
    ASSERT_TRUE(found);
    EXPECT_TRUE(found->IsSame(*top));
}

TEST(Topology, TangentChainFollowsFilletedCorner)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const std::optional<TopoDS_Edge> corner = findEdge(box, gp_Pnt(10.0, 10.0, 5.0), 1e-3);
    ASSERT_TRUE(corner);
    const TopoDS_Shape rounded = fillet(box, {*corner}, 2.0);

    const std::optional<TopoDS_Edge> top = findEdge(rounded, gp_Pnt(4.0, 10.0, 10.0), 1e-3);
    ASSERT_TRUE(top);
    const std::vector<TopoDS_Edge> chain = tangentChain(rounded, *top);
    ASSERT_EQ(chain.size(), 3u);
    double total = 0.0;
    for (const TopoDS_Edge& edge : chain) {
        total += length(edge);
    }
    EXPECT_NEAR(total, 8.0 + 8.0 + std::numbers::pi, 1e-6);

    const std::optional<TopoDS_Edge> sharp = findEdge(box, gp_Pnt(5.0, 0.0, 0.0), 1e-3);
    ASSERT_TRUE(sharp);
    EXPECT_EQ(tangentChain(box, *sharp).size(), 1u);
}

TEST(Topology, BlendSourceMapsPreviewPicksToSelectedEdges)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const std::optional<TopoDS_Edge> corner = findEdge(box, gp_Pnt(10.0, 10.0, 5.0), 1e-3);
    const std::optional<TopoDS_Edge> bottom = findEdge(box, gp_Pnt(5.0, 0.0, 0.0), 1e-3);
    ASSERT_TRUE(corner && bottom);
    const std::vector<TopoDS_Edge> edges = {*corner, *bottom};
    const TopoDS_Shape rounded = fillet(box, edges, 2.0);
    const double inset = 2.0 - std::numbers::sqrt2;

    const std::optional<TopoDS_Face> cornerFace = findFace(rounded, gp_Pnt(10.0 - inset, 10.0 - inset, 5.0), 1e-3);
    ASSERT_TRUE(cornerFace);
    const std::optional<TopoDS_Edge> source = blendSource(box, edges, 2.0, Blend::Fillet, *cornerFace);
    ASSERT_TRUE(source);
    EXPECT_TRUE(source->IsSame(*corner));

    const std::optional<TopoDS_Edge> arc = findEdge(rounded, gp_Pnt(10.0 - inset, 10.0 - inset, 10.0), 1e-3);
    ASSERT_TRUE(arc);
    const std::optional<TopoDS_Edge> fromArc = blendSource(box, edges, 2.0, Blend::Fillet, *arc);
    ASSERT_TRUE(fromArc);
    EXPECT_TRUE(fromArc->IsSame(*corner));

    const std::optional<TopoDS_Face> bottomFace = findFace(rounded, gp_Pnt(5.0, inset, inset), 1e-3);
    ASSERT_TRUE(bottomFace);
    const std::optional<TopoDS_Edge> fromBottom = blendSource(box, edges, 2.0, Blend::Fillet, *bottomFace);
    ASSERT_TRUE(fromBottom);
    EXPECT_TRUE(fromBottom->IsSame(*bottom));

    const std::optional<TopoDS_Face> side = findFace(rounded, gp_Pnt(5.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(side);
    EXPECT_FALSE(blendSource(box, edges, 2.0, Blend::Fillet, *side));
}

TEST(Topology, BisectorAndNormalPointWhereHandlesGo)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const std::optional<TopoDS_Edge> corner = findEdge(box, gp_Pnt(10.0, 10.0, 5.0), 1e-3);
    ASSERT_TRUE(corner);
    const std::optional<gp_Dir> inward = edgeBisector(box, *corner);
    ASSERT_TRUE(inward);
    EXPECT_TRUE(inward->IsEqual(gp_Dir(-1.0, -1.0, 0.0), 1e-9));

    const std::optional<TopoDS_Face> top = findFace(box, gp_Pnt(5.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(top);
    const std::optional<gp_Dir> up = faceNormal(*top, gp_Pnt(5.0, 5.0, 10.0));
    ASSERT_TRUE(up);
    EXPECT_TRUE(up->IsEqual(gp_Dir(0.0, 0.0, 1.0), 1e-9));
}

TEST(Exchange, WritesStepAndStl)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-export";
    std::filesystem::create_directories(folder);
    const std::vector<TopoDS_Shape> shapes = {makeBox(10.0, 10.0, 10.0)};

    writeStep({{"Box", shapes.front(), std::nullopt}}, folder / "box.step");
    std::ifstream step(folder / "box.step");
    std::string header;
    std::getline(step, header);
    EXPECT_EQ(header.rfind("ISO-10303-21", 0), 0u);

    writeStl(shapes, folder / "box.stl");
    const auto size = std::filesystem::file_size(folder / "box.stl");
    EXPECT_EQ((size - 84) % 50, 0u);
    EXPECT_GE((size - 84) / 50, 12u);

    step.close();
    std::filesystem::remove_all(folder);
}

TEST(Exchange, ReadsBackWrittenStep)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-import";
    std::filesystem::create_directories(folder);
    const Color red{0.8, 0.1, 0.1};
    writeStep({{"Bracket \xC3\xA9", makeBox(10.0, 20.0, 30.0), red},
               {"Pin", makeCylinder(gp_Pnt(50.0, 0.0, 0.0), 5.0, 10.0), std::nullopt}},
              folder / "two.step");

    const std::vector<StepPart> parts = readStep(folder / "two.step").parts;
    ASSERT_EQ(parts.size(), 2u);
    EXPECT_EQ(parts[0].name, "Bracket \xC3\xA9");
    EXPECT_NEAR(volume(parts[0].shape), 6000.0, 1e-3);
    ASSERT_TRUE(parts[0].color);
    EXPECT_NEAR(parts[0].color->red, red.red, 1e-3);
    EXPECT_NEAR(parts[0].color->green, red.green, 1e-3);
    EXPECT_NEAR(parts[0].color->blue, red.blue, 1e-3);
    EXPECT_EQ(parts[1].name, "Pin");
    EXPECT_NEAR(volume(parts[1].shape), std::numbers::pi * 250.0, 1e-3);
    EXPECT_FALSE(parts[1].color);
    EXPECT_THROW(readStep(folder / "missing.step"), std::runtime_error);
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepKeepsAssemblyPaths)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-assembly";
    std::filesystem::create_directories(folder);
    const std::vector<std::string> rig{"Rig"};
    const std::vector<std::string> arm{"Rig", "Arm"};
    writeStep({{"Base", makeBox(10.0, 10.0, 10.0), std::nullopt, {}, rig},
               {"Pin", makeCylinder(gp_Pnt(50.0, 0.0, 0.0), 5.0, 10.0), std::nullopt, {}, arm},
               {"Loose", makeCylinder(gp_Pnt(0.0, 50.0, 0.0), 2.0, 10.0), std::nullopt, {}, {}}},
              folder / "rig.step");

    const std::vector<StepPart> parts = readStep(folder / "rig.step").parts;
    ASSERT_EQ(parts.size(), 3u);
    const auto find = [&](const std::string& name) { return std::ranges::find(parts, name, &StepPart::name); };
    ASSERT_NE(find("Base"), parts.end());
    EXPECT_EQ(find("Base")->path, rig);
    ASSERT_NE(find("Pin"), parts.end());
    EXPECT_EQ(find("Pin")->path, arm);
    EXPECT_NEAR(areaCentroid(find("Pin")->shape).X(), 50.0, 1e-6);
    ASSERT_NE(find("Loose"), parts.end());
    EXPECT_TRUE(find("Loose")->path.empty());
    std::filesystem::remove_all(folder);
}

void writeOneProduct(const std::filesystem::path& file, const std::string& product,
                     const std::vector<std::pair<std::string, TopoDS_Shape>>& bodies)
{
    const Handle(TDocStd_Document) document = new TDocStd_Document("MDTV-XCAF");
    XCAFApp_Application::GetApplication()->InitDocument(document);
    const Handle(XCAFDoc_ShapeTool) shapes = XCAFDoc_DocumentTool::ShapeTool(document->Main());
    BRep_Builder builder;
    TopoDS_Compound all;
    builder.MakeCompound(all);
    for (const auto& [name, body] : bodies) {
        builder.Add(all, body);
    }
    const TDF_Label label = shapes->AddShape(all, false);
    TDataStd_Name::Set(label, TCollection_ExtendedString(product.c_str(), true));
    for (const auto& [name, body] : bodies) {
        if (!name.empty()) {
            TDataStd_Name::Set(shapes->AddSubShape(label, body), TCollection_ExtendedString(name.c_str(), true));
        }
    }
    DESTEP_Parameters parameters;
    parameters.InitFromStatic();
    parameters.WriteSubshapeNames = true;
    STEPCAFControl_Writer writer;
    writer.SetNameMode(true);
    ASSERT_TRUE(writer.Transfer(document, parameters, STEPControl_AsIs));
    ASSERT_EQ(writer.Write(file.string().c_str()), IFSelect_RetDone);
}

TEST(Exchange, StepProductWithSeveralBodiesBecomesAFolderOfNamedBodies)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-product";
    std::filesystem::create_directories(folder);
    writeOneProduct(folder / "supply.step", "Supply",
                    {{"Body1", makeBox(10.0, 10.0, 10.0)}, {"Body2", makeCylinder(gp_Pnt(50.0, 0.0, 0.0), 5.0, 10.0)}});

    const std::vector<StepPart> parts = readStep(folder / "supply.step").parts;
    ASSERT_EQ(parts.size(), 2u);
    const auto find = [&](const std::string& name) { return std::ranges::find(parts, name, &StepPart::name); };
    ASSERT_NE(find("Body1"), parts.end());
    ASSERT_NE(find("Body2"), parts.end());
    EXPECT_EQ(find("Body1")->path, std::vector<std::string>{"Supply"});
    EXPECT_EQ(find("Body2")->path, std::vector<std::string>{"Supply"});
    EXPECT_NEAR(areaCentroid(find("Body2")->shape).X(), 50.0, 1e-6);
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepBodiesWithoutNamesAreNumberedAfterTheirProduct)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-unnamed";
    std::filesystem::create_directories(folder);
    writeOneProduct(folder / "front.step", "Front",
                    {{"", makeBox(10.0, 10.0, 10.0)}, {"", makeCylinder(gp_Pnt(50.0, 0.0, 0.0), 5.0, 10.0)}});

    const std::vector<StepPart> parts = readStep(folder / "front.step").parts;
    ASSERT_EQ(parts.size(), 2u);
    EXPECT_EQ(parts[0].name, "Front 1");
    EXPECT_EQ(parts[1].name, "Front 2");
    EXPECT_EQ(parts[0].path, std::vector<std::string>{"Front"});
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepProductWithOneBodyKeepsItsName)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-single";
    std::filesystem::create_directories(folder);
    writeOneProduct(folder / "pin.step", "Pin", {{"Body1", makeCylinder(gp_Pnt(0.0, 0.0, 0.0), 5.0, 10.0)}});

    const std::vector<StepPart> parts = readStep(folder / "pin.step").parts;
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_EQ(parts[0].name, "Pin");
    EXPECT_TRUE(parts[0].path.empty());
    std::filesystem::remove_all(folder);
}

TopLoc_Location shifted(double x)
{
    gp_Trsf move;
    move.SetTranslation(gp_Vec(x, 0.0, 0.0));
    return {move};
}

TopoDS_Shape shiftedBox(double x)
{
    return makeBox(10.0, 10.0, 10.0).Moved(shifted(x));
}

TopoDS_Compound together(const std::vector<TopoDS_Shape>& shapes)
{
    BRep_Builder builder;
    TopoDS_Compound all;
    builder.MakeCompound(all);
    for (const TopoDS_Shape& shape : shapes) {
        builder.Add(all, shape);
    }
    return all;
}

std::vector<std::string> placesOf(const std::vector<StepPart>& parts)
{
    std::vector<std::string> places;
    places.reserve(parts.size());
    for (const StepPart& part : parts) {
        std::string place;
        for (const std::string& folder : part.path) {
            place += folder + " / ";
        }
        places.push_back(place + part.name);
    }
    return places;
}

void rewrite(const std::filesystem::path& file, const std::regex& from, const std::string& to)
{
    std::ifstream in(file);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    in.close();
    ASSERT_TRUE(std::regex_search(text, from));
    std::ofstream(file) << std::regex_replace(text, from, to);
}

TEST(Exchange, StepMovedBodiesKeepTheirNamesPlacesAndColors)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-moved";
    std::filesystem::create_directories(folder);
    const Color gray{0.5, 0.5, 0.5};
    const Color blue{0.2, 0.4, 0.8};
    const TopoDS_Shape box = shiftedBox(20.0);
    const std::optional<TopoDS_Face> top = findFace(box, gp_Pnt(25.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(top);
    FaceColors colors;
    colors.set(*top, blue);
    gp_Trsf aside;
    aside.SetTranslation(gp_Vec(0.0, 50.0, 0.0));
    std::vector<StepPart> parts = {
        {"Solid", box, gray, colors},
        {"Wrapped", together({makeBox(10.0, 10.0, 10.0)}).Moved(TopLoc_Location(aside)), gray},
        {"Twin", box.Moved(TopLoc_Location(aside)), blue},
    };

    for (const char* file : {"first.step", "second.step"}) {
        writeStep(parts, folder / file);
        parts = readStep(folder / file).parts;
        ASSERT_EQ(placesOf(parts), (std::vector<std::string>{"Solid", "Wrapped", "Twin"})) << file;
        EXPECT_NEAR(areaCentroid(parts[0].shape).X(), 25.0, 1e-6);
        EXPECT_NEAR(areaCentroid(parts[1].shape).Y(), 55.0, 1e-6);
        EXPECT_NEAR(areaCentroid(parts[2].shape).X(), 25.0, 1e-6);
        EXPECT_NEAR(areaCentroid(parts[2].shape).Y(), 55.0, 1e-6);
        for (const StepPart& part : parts) {
            EXPECT_NEAR(volume(part.shape), 1000.0, 1e-3) << part.name;
            ASSERT_TRUE(part.color) << part.name;
        }
        EXPECT_NEAR(parts[0].color->blue, gray.blue, 1e-3);
        EXPECT_NEAR(parts[1].color->blue, gray.blue, 1e-3);
        EXPECT_NEAR(parts[2].color->blue, blue.blue, 1e-3);
        const std::optional<TopoDS_Face> readTop = findFace(parts[0].shape, gp_Pnt(25.0, 5.0, 10.0), 1e-3);
        ASSERT_TRUE(readTop);
        const std::optional<Color> read = parts[0].faceColors.find(*readTop);
        ASSERT_TRUE(read) << file;
        EXPECT_NEAR(read->blue, blue.blue, 1e-3);
        EXPECT_EQ(parts[0].faceColors.size(), 1u);
    }
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepBodyWithTwoSolidsKeepsItsNamesOverTwoRoundTrips)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-two-solids";
    std::filesystem::create_directories(folder);
    const TopoDS_Shape pair = together({makeBox(10.0, 10.0, 10.0), shiftedBox(20.0)});
    gp_Trsf aside;
    aside.SetTranslation(gp_Vec(0.0, 50.0, 0.0));
    std::vector<StepPart> parts = {
        {"Pair", pair, std::nullopt},
        {"Moved", pair.Moved(TopLoc_Location(aside)), std::nullopt},
        {"Placed", pair.Moved(TopLoc_Location(aside)), std::nullopt, {}, {"Rig"}},
    };
    const std::vector<std::string> places{"Pair / Pair 1",   "Pair / Pair 2",           "Moved / Moved 1",
                                          "Moved / Moved 2", "Rig / Placed / Placed 1", "Rig / Placed / Placed 2"};
    for (const char* file : {"first.step", "second.step", "third.step"}) {
        writeStep(parts, folder / file);
        parts = readStep(folder / file).parts;
        std::vector<std::string> read = placesOf(parts);
        ASSERT_TRUE(std::ranges::is_permutation(read, places)) << file << ": " << testing::PrintToString(read);
        for (const StepPart& part : parts) {
            EXPECT_NEAR(volume(part.shape), 1000.0, 1e-3) << part.name;
            EXPECT_NEAR(areaCentroid(part.shape).X(), part.name.ends_with("1") ? 5.0 : 25.0, 1e-6) << part.name;
            EXPECT_NEAR(areaCentroid(part.shape).Y(), part.name.starts_with("Pair") ? 5.0 : 55.0, 1e-6) << part.name;
        }
    }
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepCopiesInAFolderKeepTheirOwnNamesAndColors)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-copies";
    std::filesystem::create_directories(folder);
    const Color gray{0.5, 0.5, 0.5};
    const Color blue{0.2, 0.4, 0.8};
    const std::vector<std::string> rig{"Rig"};
    const TopoDS_Shape pin = makeBox(10.0, 10.0, 10.0);
    const std::optional<TopoDS_Face> top = findFace(pin, gp_Pnt(5.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(top);
    FaceColors marked;
    marked.set(*top, blue);
    writeStep({{"Pin", pin, gray, {}, rig},
               {"Pin", pin.Moved(shifted(20.0)), gray, {}, rig},
               {"Copy", pin.Moved(shifted(40.0)), gray, marked, rig},
               {"Pin", pin.Moved(shifted(60.0)), blue, {}, rig}},
              folder / "rig.step");

    const std::vector<StepPart> parts = readStep(folder / "rig.step").parts;
    ASSERT_EQ(placesOf(parts), (std::vector<std::string>{"Rig / Pin", "Rig / Pin", "Rig / Copy", "Rig / Pin"}));
    const std::vector<double> blues{gray.blue, gray.blue, gray.blue, blue.blue};
    for (std::size_t i = 0; i < parts.size(); ++i) {
        EXPECT_NEAR(areaCentroid(parts[i].shape).X(), 5.0 + 20.0 * static_cast<double>(i), 1e-6);
        ASSERT_TRUE(parts[i].color);
        EXPECT_NEAR(parts[i].color->blue, blues[i], 1e-3) << i;
        EXPECT_EQ(parts[i].faceColors.size(), i == 2 ? 1u : 0u) << i;
    }
    EXPECT_TRUE(parts[0].shape.IsPartner(parts[1].shape)) << "equal copies stay one product";
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepUnnamedProductTakesTheFileName)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-file-name";
    std::filesystem::create_directories(folder);
    const auto placesWithoutName = [&](const std::string& file, const std::vector<StepPart>& parts) {
        writeStep(parts, folder / file);
        rewrite(folder / file, std::regex(R"(PRODUCT\('Blank','Blank')"), "PRODUCT('',''");
        return placesOf(readStep(folder / file).parts);
    };
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const TopoDS_Shape pin = makeCylinder(gp_Pnt(50.0, 0.0, 0.0), 5.0, 10.0);

    EXPECT_EQ(placesWithoutName("bracket v2.step", {{"Blank", box, std::nullopt}}),
              (std::vector<std::string>{"bracket v2"}));
    EXPECT_EQ(placesWithoutName("pair.step", {{"Blank", together({box, pin}), std::nullopt}}),
              (std::vector<std::string>{"pair / pair 1", "pair / pair 2"}));
    EXPECT_EQ(placesWithoutName("rig.step", {{"Base", box, std::nullopt, {}, {"Blank"}}}),
              (std::vector<std::string>{"rig / Base"}));
    EXPECT_EQ(placesWithoutName("mixed.step", {{"Base", box, std::nullopt}, {"Blank", pin, std::nullopt}}),
              (std::vector<std::string>{"Base", "mixed 2"}));
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepUnnamedComponentsTakeTheirFoldersNameWithoutASecondFolder)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-unnamed-components";
    std::filesystem::create_directories(folder);
    writeStep({{"Board",
                together({makeBox(10.0, 10.0, 10.0), shiftedBox(20.0), makeBox(5.0, 5.0, 5.0).Moved(shifted(40.0))}),
                std::nullopt,
                {},
                {"Rig"}}},
              folder / "board.step");
    rewrite(folder / "board.step",
            std::regex(R"((#\d+) = SHAPE_REPRESENTATION\('',\((#\d+),(#\d+),(#\d+),\s*(#\d+)\),\s*(#\d+)\);)"),
            "$1 = SHAPE_REPRESENTATION('',($2),$6);\n"
            "#900001 = ADVANCED_BREP_SHAPE_REPRESENTATION('',($2,$3,$4),$6);\n"
            "#900002 = ADVANCED_BREP_SHAPE_REPRESENTATION('',($2,$5),$6);\n"
            "#900003 = SHAPE_REPRESENTATION_RELATIONSHIP('','',$1,#900001);\n"
            "#900004 = SHAPE_REPRESENTATION_RELATIONSHIP('','',$1,#900002);");

    std::vector<StepPart> parts = readStep(folder / "board.step").parts;
    const std::vector<std::string> places{"Rig / Board / Board", "Rig / Board / Board 1", "Rig / Board / Board 2"};
    for (const char* file : {"first.step", "second.step"}) {
        std::vector<std::string> read = placesOf(parts);
        std::ranges::sort(read);
        EXPECT_EQ(read, places) << "before " << file;
        writeStep(parts, folder / file);
        parts = readStep(folder / file).parts;
    }
    EXPECT_TRUE(std::ranges::is_permutation(placesOf(parts), places));
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepProductsNamedAfterShapeTypesKeepTheirNames)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-shape-type-names";
    std::filesystem::create_directories(folder);
    const TopoDS_Shape pair = together({makeBox(10.0, 10.0, 10.0), shiftedBox(20.0)});
    writeStep({{"SOLID", shiftedBox(50.0), std::nullopt},
               {"SOLID", makeBox(5.0, 5.0, 5.0), std::nullopt, {}, {"Rig"}},
               {"COMPOUND", pair, std::nullopt, {}, {"Rig"}}},
              folder / "types.step");
    const std::vector<std::string> places{"SOLID", "Rig / SOLID", "Rig / COMPOUND / COMPOUND 1",
                                          "Rig / COMPOUND / COMPOUND 2"};
    const std::vector<std::string> read = placesOf(readStep(folder / "types.step").parts);
    EXPECT_TRUE(std::ranges::is_permutation(read, places)) << testing::PrintToString(read);
    std::filesystem::remove_all(folder);
}

TopoDS_Shape firstOf(const TopoDS_Shape& shape, TopAbs_ShapeEnum kind)
{
    return TopExp_Explorer(shape, kind).Current();
}

TEST(Exchange, StepWithoutProductsTakesItsNamesFromSolidsAndFile)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-no-product";
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "loose.step";
    const auto dropProducts = [&] {
        rewrite(file, std::regex(R"(#\d+\s*=\s*(PRODUCT|SHAPE_DEFINITION_REPRESENTATION)[A-Z_]*\([^;]*;)"), "");
    };
    const auto dome =
        std::filesystem::path(KALVE137_SOURCE_DIR) / "tests" / "geometry" / "fixtures" / "dome_nurbs.step";
    constexpr double kDomeVolume = 16000.0 * std::numbers::pi / 3.0;
    constexpr double kMetersToMillimeters = 1e9;
    struct Edit {
        const char* from;
        const char* to;
        const char* name;
        double volume;
    };
    for (const Edit& edit :
         {Edit{"BREP\\(''", "BREP(''", "loose", kDomeVolume}, Edit{"BREP\\(''", "BREP('Dome'", "Dome", kDomeVolume},
          Edit{"\\.MILLI\\.", "$$", "loose", kDomeVolume * kMetersToMillimeters}}) {
        std::filesystem::copy_file(dome, file, std::filesystem::copy_options::overwrite_existing);
        rewrite(file, std::regex(edit.from), edit.to);
        dropProducts();
        const StepContent content = readStep(file);
        EXPECT_EQ(placesOf(content.parts), std::vector<std::string>{edit.name}) << edit.to;
        EXPECT_EQ(content.surfaceParts, 0) << edit.to;
        EXPECT_NEAR(volume(content.parts.front().shape) / edit.volume, 1.0, 1e-6) << edit.to;
    }

    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    writeOneProduct(file, "Pair", {{"Left", box}, {"", shiftedBox(20.0)}});
    dropProducts();
    EXPECT_EQ(placesOf(readStep(file).parts), (std::vector<std::string>{"loose / Left", "loose / loose 2"}));

    const Color blue{0.2, 0.4, 0.8};
    writeStep({{"First", box, blue}, {"Second", shiftedBox(20.0), std::nullopt}}, file, "Kalve 137");
    dropProducts();
    const std::vector<StepPart> parts = readStep(file).parts;
    ASSERT_EQ(parts.size(), 2U);
    EXPECT_NE(parts[0].name, parts[1].name);
    ASSERT_TRUE(parts[0].color);
    EXPECT_NEAR(parts[0].color->blue, blue.blue, 1e-3);
    EXPECT_FALSE(parts[1].color);

    writeOneProduct(file, "Skin", {{"", firstOf(box, TopAbs_FACE)}});
    dropProducts();
    EXPECT_EQ(readStep(file).surfaceParts, 1);

    writeOneProduct(file, "Wire", {{"", firstOf(box, TopAbs_EDGE)}});
    dropProducts();
    EXPECT_THROW(readStep(file), std::runtime_error);
    std::filesystem::remove_all(folder);
}

TopoDS_Shape openSkin(double side)
{
    BRep_Builder builder;
    TopoDS_Shell shell;
    builder.MakeShell(shell);
    TopExp_Explorer face(makeBox(side, side, side), TopAbs_FACE);
    for (face.Next(); face.More(); face.Next()) {
        builder.Add(shell, face.Current());
    }
    return shell;
}

TEST(Exchange, StepSurfacesBecomeOneBodyPerComponent)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-surfaces";
    std::filesystem::create_directories(folder);
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const TopoDS_Shape skin = firstOf(makeBox(5.0, 5.0, 5.0), TopAbs_SHELL).Moved(shifted(20.0));
    const TopoDS_Shape openShell = openSkin(5.0).Moved(shifted(20.0));
    const TopoDS_Shape patch = firstOf(makeBox(3.0, 3.0, 3.0), TopAbs_FACE).Moved(shifted(40.0));
    const TopoDS_Shape wire = firstOf(makeBox(2.0, 2.0, 2.0), TopAbs_EDGE).Moved(shifted(60.0));
    const std::string alone = "Mixed";
    const std::string beside = "Mixed surfaces";
    const std::string inside = "Mixed / Mixed surfaces";
    const std::vector<std::string> pair{"Mixed / Mixed 1", "Mixed / Mixed 2", inside};
    struct Case {
        const char* what;
        std::vector<TopoDS_Shape> shapes;
        std::vector<std::string> places;
        double area;
        double volume = 1000.0;
    };
    const std::vector<Case> cases{
        {"one solid", {box}, {alone}, 0.0},
        {"an edge is no surface", {box, wire}, {alone}, 0.0},
        {"a closed shell", {skin}, {alone}, 0.0, 125.0},
        {"a closed shell that faces inward", {skin.Reversed()}, {alone}, 0.0, 125.0},
        {"a closed shell and an edge", {skin, wire}, {alone}, 0.0, 125.0},
        {"a shell with a face missing", {openShell}, {alone}, 125.0, 0.0},
        {"two closed shells", {skin, skin.Moved(shifted(30.0))}, {alone}, 300.0, 0.0},
        {"a face", {patch}, {alone}, 9.0, 0.0},
        {"a shell and a face", {skin, patch}, {alone}, 159.0, 0.0},
        {"a solid and a shell", {box, skin}, {alone, beside}, 150.0},
        {"a solid and a face", {box, patch}, {alone, beside}, 9.0},
        {"a solid, a shell and a face", {box, skin, patch}, {alone, beside}, 159.0},
        {"one shell in two places", {box, skin, skin.Moved(shifted(30.0))}, {alone, beside}, 300.0},
        {"two solids and a shell", {box, shiftedBox(100.0), skin}, pair, 150.0, 2000.0},
    };
    for (const Case& test : cases) {
        std::vector<std::pair<std::string, TopoDS_Shape>> bodies;
        bodies.reserve(test.shapes.size());
        for (const TopoDS_Shape& shape : test.shapes) {
            bodies.emplace_back("", shape);
        }
        writeOneProduct(folder / "mixed.step", "Mixed", bodies);
        const StepContent content = readStep(folder / "mixed.step");
        EXPECT_EQ(placesOf(content.parts), test.places) << test.what;
        EXPECT_EQ(content.surfaceParts, test.area > 0.0 ? 1 : 0) << test.what;
        EXPECT_EQ(std::ranges::count_if(content.parts, [](const StepPart& part) { return !holdsSolid(part.shape); }),
                  content.surfaceParts)
            << test.what;
        if (test.area > 0.0) {
            EXPECT_NEAR(area(content.parts.back().shape), test.area, 1e-6) << test.what;
        }
        double solids = 0.0;
        for (const StepPart& part : content.parts) {
            solids += holdsSolid(part.shape) ? volume(part.shape) : 0.0;
        }
        EXPECT_NEAR(solids, test.volume, 1e-6) << test.what;
    }
    std::filesystem::remove_all(folder);
}

TEST(Exchange, SharedSurfacesCountOnceInOneShape)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const TopoDS_Shape skin = firstOf(makeBox(5.0, 5.0, 5.0), TopAbs_SHELL);
    const auto count = [](const std::vector<TopoDS_Shape>& shapes) { return looseSurfaces(together(shapes)).size(); };
    EXPECT_EQ(looseSurfaces(box).size(), 0u);
    EXPECT_EQ(looseSurfaces(skin).size(), 1u);
    EXPECT_EQ(count({skin, skin}), 1u);
    EXPECT_EQ(count({skin, skin.Reversed()}), 1u);
    EXPECT_EQ(count({skin, skin.Moved(shifted(20.0))}), 2u);
    EXPECT_EQ(count({skin, firstOf(skin, TopAbs_FACE)}), 1u);
    EXPECT_EQ(count({box, firstOf(box, TopAbs_SHELL)}), 0u);
    EXPECT_EQ(count({box, firstOf(box, TopAbs_FACE)}), 0u);
}

std::vector<TopoDS_Shape> jackPieces()
{
    constexpr int kPieces = 57;
    std::vector<TopoDS_Shape> pieces;
    for (int i = 0; i < kPieces; ++i) {
        const TopoDS_Shape box = makeBox(5.0, 5.0, 5.0).Moved(shifted(10.0 * i));
        switch (i % 3) {
        case 0:
            pieces.push_back(firstOf(box, TopAbs_SHELL));
            break;
        case 1: {
            BRep_Builder builder;
            TopoDS_Shell open;
            builder.MakeShell(open);
            TopExp_Explorer face(box, TopAbs_FACE);
            for (int side = 0; side < 3; ++side, face.Next()) {
                builder.Add(open, face.Current());
            }
            pieces.push_back(open);
            break;
        }
        default:
            pieces.push_back(firstOf(box, TopAbs_FACE));
        }
    }
    return pieces;
}

TEST(Exchange, ManySurfacePiecesRoundTripAsOneBody)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-many-surfaces";
    std::filesystem::create_directories(folder);
    gp_Trsf aside;
    aside.SetTranslation(gp_Vec(0.0, 50.0, 0.0));
    const TopoDS_Shape jack = together(jackPieces());
    const std::vector<std::string> board{"Rig", "Board"};
    std::vector<StepPart> parts{{"Jack", jack, std::nullopt},
                                {"Jack", together(jackPieces()).Moved(TopLoc_Location(aside)), std::nullopt, {}, board},
                                {"Base", makeBox(10.0, 10.0, 10.0), std::nullopt, {}, board}};
    std::vector<std::string> places{"Jack", "Rig / Board / Jack", "Rig / Board / Base"};
    std::ranges::sort(places);
    for (const char* file : {"first.step", "second.step", "third.step"}) {
        writeStep(parts, folder / file);
        const StepContent content = readStep(folder / file);
        parts = content.parts;
        std::vector<std::string> read = placesOf(parts);
        std::ranges::sort(read);
        EXPECT_EQ(read, places) << file;
        EXPECT_EQ(content.surfaceParts, 2) << file;
        for (const StepPart& part : parts) {
            if (part.name == "Base") {
                continue;
            }
            EXPECT_EQ(looseSurfaces(part.shape).size(), jackPieces().size()) << file << " " << part.name;
            EXPECT_NEAR(area(part.shape), area(jack), 1e-6) << file << " " << part.name;
        }
    }
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepSurfacesOfAnUnnamedComponentTakeTheirFoldersNameOnce)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-unnamed-surfaces";
    std::filesystem::create_directories(folder);
    const TopoDS_Shape skin = firstOf(makeBox(5.0, 5.0, 5.0), TopAbs_SHELL);
    writeStep({{"Board",
                together({makeBox(10.0, 10.0, 10.0), skin.Moved(shifted(20.0)), skin.Moved(shifted(40.0))}),
                std::nullopt,
                {},
                {"Rig"}}},
              folder / "board.step");
    rewrite(folder / "board.step",
            std::regex(R"((#\d+) = SHAPE_REPRESENTATION\('',\((#\d+),(#\d+),(#\d+),\s*(#\d+)\),\s*(#\d+)\);)"),
            "$1 = SHAPE_REPRESENTATION('',($2),$6);\n"
            "#900001 = ADVANCED_BREP_SHAPE_REPRESENTATION('',($2,$3),$6);\n"
            "#900002 = MANIFOLD_SURFACE_SHAPE_REPRESENTATION('',($2,$4,$5),$6);\n"
            "#900003 = SHAPE_REPRESENTATION_RELATIONSHIP('','',$1,#900001);\n"
            "#900004 = SHAPE_REPRESENTATION_RELATIONSHIP('','',$1,#900002);");

    std::vector<StepPart> parts = readStep(folder / "board.step").parts;
    for (const char* file : {"first.step", "second.step"}) {
        EXPECT_TRUE(std::ranges::is_permutation(
            placesOf(parts), std::vector<std::string>{"Rig / Board / Board", "Rig / Board / Board surfaces"}))
            << "before " << file << testing::PrintToString(placesOf(parts));
        writeStep(parts, folder / file);
        parts = readStep(folder / file).parts;
    }
    EXPECT_TRUE(std::ranges::is_permutation(
        placesOf(parts), std::vector<std::string>{"Rig / Board / Board", "Rig / Board / Board surfaces"}));
    std::filesystem::remove_all(folder);
}

TEST(Exchange, SurfaceBodyKeepsNameFolderAndColors)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-surface-colors";
    std::filesystem::create_directories(folder);
    const Color gray{0.5, 0.5, 0.5};
    const Color blue{0.2, 0.4, 0.8};
    const TopoDS_Shape shell = openSkin(5.0);
    const TopoDS_Shape jack = together({shell, firstOf(makeBox(3.0, 3.0, 3.0), TopAbs_SHELL).Moved(shifted(20.0))});
    FaceColors marked;
    marked.set(TopoDS::Face(firstOf(shell, TopAbs_FACE)), blue);
    const std::vector<std::string> rig{"Rig"};
    const std::vector<std::string> arm{"Rig", "Arm"};
    std::vector<StepPart> parts{{"Clip", shell, gray, marked},
                                {"Clip", shell.Moved(shifted(120.0)), gray, marked, rig},
                                {"Jack", jack.Moved(shifted(170.0)), gray, marked},
                                {"Jack", jack.Moved(shifted(20.0)), gray, marked, rig},
                                {"Jack", jack.Moved(shifted(70.0)), gray, marked, arm},
                                {"Base", makeBox(10.0, 10.0, 10.0), std::nullopt, {}, rig}};
    for (const char* file : {"first.step", "second.step"}) {
        writeStep(parts, folder / file);
        parts = readStep(folder / file).parts;
        ASSERT_TRUE(std::ranges::is_permutation(
            placesOf(parts),
            std::vector<std::string>{"Clip", "Rig / Clip", "Jack", "Rig / Jack", "Rig / Arm / Jack", "Rig / Base"}))
            << file << testing::PrintToString(placesOf(parts));
        std::vector<const StepPart*> jacks;
        for (const StepPart& part : parts) {
            if (part.name == "Base") {
                continue;
            }
            ASSERT_TRUE(part.color) << file << " " << part.name;
            EXPECT_NEAR(part.color->blue, gray.blue, 1e-3) << file << " " << part.name;
            const std::vector<std::pair<int, Color>> colors = part.faceColors.toIndices(part.shape);
            ASSERT_EQ(colors.size(), 1u) << file << " " << part.name;
            EXPECT_NEAR(colors.front().second.blue, blue.blue, 1e-3) << file << " " << part.name;
            if (part.name == "Jack" && !part.path.empty()) {
                jacks.push_back(&part);
            }
        }
        ASSERT_EQ(jacks.size(), 2u) << file;
        std::ranges::sort(jacks, {}, [](const StepPart* part) { return part->path.size(); });
        EXPECT_NEAR(areaCentroid(jacks[1]->shape).X() - areaCentroid(jacks[0]->shape).X(), 50.0, 1e-6) << file;
        EXPECT_TRUE(jacks[0]->shape.IsPartner(jacks[1]->shape)) << file << ": equal copies stay one product";
    }
    std::filesystem::remove_all(folder);
}

TEST(Exchange, MixedProductPlacedTwiceSharesItsSurfaceBody)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-placed-surfaces";
    std::filesystem::create_directories(folder);
    const TopoDS_Shape mixed =
        together({makeBox(10.0, 10.0, 10.0), firstOf(makeBox(5.0, 5.0, 5.0), TopAbs_SHELL).Moved(shifted(20.0)),
                  firstOf(makeBox(3.0, 3.0, 3.0), TopAbs_SHELL).Moved(shifted(40.0))});
    const std::vector<std::string> rig{"Rig"};
    std::vector<StepPart> parts{{"Port", mixed, std::nullopt, {}, rig},
                                {"Port", mixed.Moved(shifted(100.0)), std::nullopt, {}, rig}};
    for (const char* file : {"first.step", "second.step"}) {
        writeStep(parts, folder / file);
        const StepContent content = readStep(folder / file);
        parts = content.parts;
        EXPECT_TRUE(std::ranges::is_permutation(
            placesOf(parts),
            std::vector<std::string>{"Rig / Port", "Rig / Port", "Rig / Port surfaces", "Rig / Port surfaces"}))
            << file << testing::PrintToString(placesOf(parts));
        EXPECT_EQ(content.surfaceParts, 2) << file;
        std::vector<TopoDS_Shape> surfaces;
        for (const StepPart& part : parts) {
            if (!holdsSolid(part.shape)) {
                surfaces.push_back(part.shape);
            }
        }
        ASSERT_EQ(surfaces.size(), 2u) << file;
        EXPECT_TRUE(surfaces[0].IsPartner(surfaces[1])) << file;
        EXPECT_NEAR(std::abs(areaCentroid(surfaces[0]).X() - areaCentroid(surfaces[1]).X()), 100.0, 1e-6) << file;
    }
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepShellColorGoesToItsFaces)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-shell-color";
    std::filesystem::create_directories(folder);
    const Color gray{0.5, 0.5, 0.5};
    const Color blue{0.2, 0.4, 0.8};
    const TopoDS_Shape plain = firstOf(makeBox(5.0, 5.0, 5.0), TopAbs_SHELL);
    const TopoDS_Shape painted = firstOf(makeBox(3.0, 3.0, 3.0), TopAbs_SHELL).Moved(shifted(20.0));
    const Handle(TDocStd_Document) document = new TDocStd_Document("MDTV-XCAF");
    XCAFApp_Application::GetApplication()->InitDocument(document);
    const Handle(XCAFDoc_ShapeTool) shapes = XCAFDoc_DocumentTool::ShapeTool(document->Main());
    const Handle(XCAFDoc_ColorTool) colors = XCAFDoc_DocumentTool::ColorTool(document->Main());
    const auto toQuantity = [](const Color& color) {
        return Quantity_Color(color.red, color.green, color.blue, Quantity_TOC_sRGB);
    };
    const TDF_Label label = shapes->AddShape(together({plain, painted}), false);
    TDataStd_Name::Set(label, "Jack");
    colors->SetColor(label, toQuantity(gray), XCAFDoc_ColorGen);
    colors->SetColor(shapes->AddSubShape(label, painted), toQuantity(blue), XCAFDoc_ColorSurf);
    STEPCAFControl_Writer writer;
    writer.SetNameMode(true);
    writer.SetColorMode(true);
    ASSERT_TRUE(writer.Transfer(document, STEPControl_AsIs));
    ASSERT_EQ(writer.Write((folder / "jack.step").string().c_str()), IFSelect_RetDone);

    std::vector<StepPart> parts = readStep(folder / "jack.step").parts;
    for (const char* file : {"first.step", "second.step"}) {
        ASSERT_EQ(parts.size(), 1u);
        ASSERT_TRUE(parts[0].color);
        EXPECT_NEAR(parts[0].color->blue, gray.blue, 1e-3) << "before " << file;
        const auto painted6 = parts[0].faceColors.toIndices(parts[0].shape);
        EXPECT_EQ(painted6.size(), 6u) << "before " << file;
        for (const auto& [index, color] : painted6) {
            EXPECT_NEAR(color.blue, blue.blue, 1e-3) << "before " << file;
        }
        writeStep(parts, folder / file);
        parts = readStep(folder / file).parts;
    }
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepCompSolidLeavesNoSurfacesBehind)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-compsolid";
    std::filesystem::create_directories(folder);
    BRep_Builder builder;
    TopoDS_CompSolid pair;
    builder.MakeCompSolid(pair);
    builder.Add(pair, makeBox(10.0, 10.0, 10.0));
    builder.Add(pair, makeBox(10.0, 10.0, 10.0).Moved(shifted(10.0)));
    writeStep({{"Pair", pair, std::nullopt}}, folder / "pair.step");

    const StepContent content = readStep(folder / "pair.step");
    EXPECT_EQ(content.parts.size(), 2u);
    EXPECT_EQ(content.surfaceParts, 0);
    std::filesystem::remove_all(folder);
}

TopoDS_Shape ballWithAHoleInItsBorder()
{
    TopoDS_Shape ball = BRepPrimAPI_MakeSphere(10.0).Shape();
    for (const gp_Pnt& start : {gp_Pnt(-30.0, 2.0, 4.0), gp_Pnt(-30.0, 0.0, -4.0)}) {
        ball = cut(ball, BRepPrimAPI_MakeCylinder(gp_Ax2(start, gp_Dir(1.0, 0.0, 0.0)), 2.0, 60.0).Shape());
    }
    TopoDS_Shape skin;
    for (TopExp_Explorer it(ball, TopAbs_FACE); it.More(); it.Next()) {
        if (BRepAdaptor_Surface(TopoDS::Face(it.Current())).GetType() == GeomAbs_Sphere) {
            skin = it.Current().Oriented(TopAbs_FORWARD);
        }
    }
    const TopoDS_Wire outer = BRepTools::OuterWire(TopoDS::Face(skin));
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> corners;
    TopExp::MapShapes(outer, TopAbs_VERTEX, corners);
    BRep_Builder builder;
    TopoDS_Wire border;
    builder.MakeWire(border);
    TopoDS_Shape joined = skin.EmptyCopied();
    for (TopoDS_Iterator wire(skin); wire.More(); wire.Next()) {
        if (!corners.Contains(TopExp_Explorer(wire.Value(), TopAbs_VERTEX).Current())) {
            builder.Add(joined, wire.Value());
            continue;
        }
        for (TopoDS_Iterator edge(wire.Value()); edge.More(); edge.Next()) {
            builder.Add(border, edge.Value());
        }
    }
    border.Closed(true);
    builder.Add(joined, border);
    BRepTools_ReShape swap;
    swap.Replace(skin, joined);
    return swap.Apply(ball);
}

TEST(Exchange, OpenCascadeReadsABallWithAHoleInItsBorderWrong)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-ball-border";
    std::filesystem::create_directories(folder);
    const TopoDS_Shape ball = ballWithAHoleInItsBorder();
    EXPECT_NEAR(volume(ball), 3739.898, 1e-3);
    writeStep({{"Ball", ball, std::nullopt}}, folder / "ball.step");
    const std::vector<StepPart> parts = readStep(folder / "ball.step").parts;
    ASSERT_EQ(parts.size(), 1U);
    EXPECT_NEAR(volume(parts.front().shape), 448.892, 1e-2)
        << "3739.898 means OpenCascade reads it right now, so expect that from here on";
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepWithoutSolidsAndSurfacesSaysSo)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-no-solids";
    std::filesystem::create_directories(folder);
    writeStep({{"Loose", firstOf(makeBox(10.0, 10.0, 10.0), TopAbs_EDGE), std::nullopt}}, folder / "loose.step");
    std::string refusal;
    try {
        readStep(folder / "loose.step");
    } catch (const std::runtime_error& error) {
        refusal = error.what();
    }
    EXPECT_EQ(refusal, "The STEP file holds no solids or surfaces");
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StlLeavesSurfaceBodiesOut)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-stl-surfaces";
    std::filesystem::create_directories(folder);
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const TopoDS_Shape skin = firstOf(makeBox(5.0, 5.0, 5.0), TopAbs_SHELL).Moved(shifted(20.0));
    EXPECT_EQ(writeStl({box}, folder / "box.stl"), 0);
    EXPECT_EQ(writeStl({skin, box, skin}, folder / "mixed.stl"), 2);
    EXPECT_EQ(std::filesystem::file_size(folder / "mixed.stl"), std::filesystem::file_size(folder / "box.stl"));
    std::string refusal;
    try {
        writeStl({skin}, folder / "skin.stl");
    } catch (const std::runtime_error& error) {
        refusal = error.what();
    }
    EXPECT_EQ(refusal, "No solids to export");
    EXPECT_FALSE(std::filesystem::exists(folder / "skin.stl"));
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepHeaderNamesTheApplication)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-header";
    std::filesystem::create_directories(folder);
    writeStep({{"Box", makeBox(10.0, 20.0, 30.0), std::nullopt}}, folder / "box.step", "Kalve 137 9.9.9");
    std::ifstream in(folder / "box.step");
    std::string fileName;
    for (std::string line; std::getline(in, line);) {
        if (line.starts_with("FILE_NAME")) {
            fileName = line;
            for (std::string more; fileName.find(';') == std::string::npos && std::getline(in, more);) {
                fileName += more;
            }
            break;
        }
    }
    EXPECT_NE(fileName.find("'box.step'"), std::string::npos) << fileName;
    EXPECT_NE(fileName.find("'Kalve 137 9.9.9'"), std::string::npos) << fileName;
    in.close();
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepReadReportsProgressAndCancels)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-progress";
    std::filesystem::create_directories(folder);
    writeStep({{"Box", makeBox(10.0, 20.0, 30.0), std::nullopt}}, folder / "box.step");

    double last = -1.0;
    bool increasing = true;
    readStep(folder / "box.step", [&](double done) {
        increasing = increasing && done >= last;
        last = done;
        return true;
    });
    EXPECT_TRUE(increasing);
    EXPECT_GE(last, 0.0);
    EXPECT_LE(last, 1.0);

    EXPECT_THROW(readStep(folder / "box.step", [](double) { return false; }), ImportCanceled);
    std::filesystem::remove_all(folder);
}

TEST(FaceColors, FilletCarriesColorsOverAndLeavesNewFacesPlain)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const std::optional<TopoDS_Face> top = findFace(box, gp_Pnt(5.0, 5.0, 10.0), 1e-3);
    const std::optional<TopoDS_Face> bottom = findFace(box, gp_Pnt(5.0, 5.0, 0.0), 1e-3);
    ASSERT_TRUE(top);
    ASSERT_TRUE(bottom);
    const Color blue{0.2, 0.4, 0.8};
    const Color green{0.1, 0.7, 0.2};
    FaceColors colors;
    colors.set(*top, blue);
    colors.set(*bottom, green);

    std::vector<TopoDS_Edge> edges;
    for (TopExp_Explorer it(*top, TopAbs_EDGE); it.More(); it.Next()) {
        edges.push_back(TopoDS::Edge(it.Current()));
    }
    BRepTools_History history;
    const TopoDS_Shape rounded = fillet(box, edges, 2.0, &history);
    colors.remap(box, history);
    colors.prune(rounded);

    const std::optional<TopoDS_Face> roundedTop = findFace(rounded, gp_Pnt(5.0, 5.0, 10.0), 1e-3);
    const std::optional<TopoDS_Face> roundedBottom = findFace(rounded, gp_Pnt(5.0, 5.0, 0.0), 1e-3);
    ASSERT_TRUE(roundedTop);
    ASSERT_TRUE(roundedBottom);
    EXPECT_EQ(colors.find(*roundedTop), blue);
    EXPECT_EQ(colors.find(*roundedBottom), green);
    EXPECT_EQ(colors.size(), 2u);
}

TEST(FaceColors, CutDropsTheColorsOfRemovedFaces)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const std::optional<TopoDS_Face> top = findFace(box, gp_Pnt(5.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(top);
    FaceColors colors;
    colors.set(*top, Color{1.0, 0.0, 0.0});

    gp_Trsf up;
    up.SetTranslation(gp_Vec(0.0, 0.0, 5.0));
    BRepTools_History history;
    const TopoDS_Shape lower = cut(box, makeBox(10.0, 10.0, 10.0).Moved(TopLoc_Location(up)), &history);
    colors.remap(box, history);
    colors.prune(lower);

    EXPECT_TRUE(colors.empty());
}

TEST(FaceColors, PatternGivesEveryCopyTheColorsOfTheOriginal)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const std::optional<TopoDS_Face> top = findFace(box, gp_Pnt(5.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(top);
    const Color blue{0.2, 0.4, 0.8};
    FaceColors colors;
    colors.set(*top, blue);

    gp_Trsf aside;
    aside.SetTranslation(gp_Vec(20.0, 0.0, 0.0));
    BRepTools_History history;
    const TopoDS_Shape pair = pattern(box, {aside}, &history);
    colors.remap(box, history);
    colors.prune(pair);

    const std::optional<TopoDS_Face> first = findFace(pair, gp_Pnt(5.0, 5.0, 10.0), 1e-3);
    const std::optional<TopoDS_Face> second = findFace(pair, gp_Pnt(25.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    EXPECT_EQ(colors.find(*first), blue);
    EXPECT_EQ(colors.find(*second), blue);
}

TEST(FaceColors, IndicesRoundTripThroughTheSameShape)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const std::optional<TopoDS_Face> top = findFace(box, gp_Pnt(5.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(top);
    const Color blue{0.2, 0.4, 0.8};
    FaceColors colors;
    colors.set(*top, blue);

    const std::vector<std::pair<int, Color>> entries = colors.toIndices(box);
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(FaceColors::fromIndices(box, entries), colors);
    EXPECT_TRUE(FaceColors::fromIndices(box, {{999, blue}}).empty());
}

TEST(FaceColors, MovedBodyKeepsThem)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const std::optional<TopoDS_Face> top = findFace(box, gp_Pnt(5.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(top);
    const Color blue{0.2, 0.4, 0.8};
    FaceColors colors;
    colors.set(*top, blue);

    gp_Trsf aside;
    aside.SetTranslation(gp_Vec(0.0, 0.0, 40.0));
    const TopoDS_Shape moved = box.Moved(TopLoc_Location(aside));
    const std::optional<TopoDS_Face> movedTop = findFace(moved, gp_Pnt(5.0, 5.0, 50.0), 1e-3);
    ASSERT_TRUE(movedTop);
    EXPECT_EQ(colors.find(*movedTop), blue);
}

TEST(Exchange, StepRoundTripsFaceColors)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-face-colors";
    std::filesystem::create_directories(folder);
    const TopoDS_Shape box = makeBox(10.0, 20.0, 30.0);
    const std::optional<TopoDS_Face> top = findFace(box, gp_Pnt(5.0, 10.0, 30.0), 1e-3);
    ASSERT_TRUE(top);
    const Color body{0.5, 0.5, 0.5};
    const Color blue{0.2, 0.4, 0.8};
    FaceColors colors;
    colors.set(*top, blue);
    writeStep({{"Plate", box, body, colors}}, folder / "plate.step");

    const std::vector<StepPart> parts = readStep(folder / "plate.step").parts;
    ASSERT_EQ(parts.size(), 1u);
    ASSERT_EQ(parts[0].faceColors.size(), 1u);
    const std::optional<TopoDS_Face> readTop = findFace(parts[0].shape, gp_Pnt(5.0, 10.0, 30.0), 1e-3);
    ASSERT_TRUE(readTop);
    const std::optional<Color> read = parts[0].faceColors.find(*readTop);
    ASSERT_TRUE(read);
    EXPECT_NEAR(read->red, blue.red, 1e-3);
    EXPECT_NEAR(read->green, blue.green, 1e-3);
    EXPECT_NEAR(read->blue, blue.blue, 1e-3);
    std::filesystem::remove_all(folder);
}

TEST(Exchange, StepKeepsFaceColorsOfPartsInAssemblies)
{
    const auto folder = std::filesystem::temp_directory_path() / "kalve137-test-assembly-colors";
    std::filesystem::create_directories(folder);
    gp_Trsf aside;
    aside.SetTranslation(gp_Vec(50.0, 0.0, 0.0));
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0).Moved(TopLoc_Location(aside));
    const std::optional<TopoDS_Face> top = findFace(box, gp_Pnt(55.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(top);
    const Color blue{0.2, 0.4, 0.8};
    FaceColors colors;
    colors.set(*top, blue);
    writeStep({{"Plate", box, std::nullopt, colors, {"Rig"}}}, folder / "rig.step");

    const std::vector<StepPart> parts = readStep(folder / "rig.step").parts;
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_EQ(parts[0].path, std::vector<std::string>{"Rig"});
    const std::optional<TopoDS_Face> readTop = findFace(parts[0].shape, gp_Pnt(55.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(readTop);
    const std::optional<Color> read = parts[0].faceColors.find(*readTop);
    ASSERT_TRUE(read);
    EXPECT_NEAR(read->blue, blue.blue, 1e-3);
    std::filesystem::remove_all(folder);
}

TEST(Exchange, BrepRoundTrips)
{
    const TopoDS_Shape box = makeBox(10.0, 20.0, 30.0);
    EXPECT_NEAR(volume(fromBinaryBrep(toBinaryBrep(box))), 6000.0, 1e-6);
    EXPECT_THROW(fromBinaryBrep("not a shape"), std::runtime_error);
}

TEST(Topology, BlocksViewOnlyWhenTheBodyIsInTheWay)
{
    const Blockers box({makeBox(10.0, 10.0, 10.0)});
    const gp_Pnt onTop(5.0, 5.0, 10.0);
    EXPECT_FALSE(box.blocks(onTop, gp_Dir(0, 0, 1)));
    EXPECT_TRUE(box.blocks(gp_Pnt(5.0, 5.0, 0.0), gp_Dir(0, 0, 1)));
    EXPECT_FALSE(box.blocks(gp_Pnt(10.0, 0.0, 10.0), gp_Dir(1, -1, 1)));
    EXPECT_TRUE(box.blocks(gp_Pnt(0.0, 10.0, 0.0), gp_Dir(1, -1, 1)));
}

TEST(Topology, BlocksViewAcrossSeveralBodies)
{
    gp_Trsf aside;
    aside.SetTranslation(gp_Vec(0.0, 0.0, 20.0));
    const Blockers stack({makeBox(10.0, 10.0, 10.0), makeBox(10.0, 10.0, 10.0).Moved(TopLoc_Location(aside))});
    EXPECT_TRUE(stack.blocks(gp_Pnt(5.0, 5.0, 10.0), gp_Dir(0, 0, 1)));
    EXPECT_FALSE(stack.blocks(gp_Pnt(5.0, 5.0, 30.0), gp_Dir(0, 0, 1)));
    EXPECT_FALSE(stack.blocks(gp_Pnt(15.0, 5.0, 0.0), gp_Dir(0, 0, 1)));
    EXPECT_FALSE(Blockers({}).blocks(gp_Pnt(5.0, 5.0, 0.0), gp_Dir(0, 0, 1)));
}

TEST(Topology, ABodyBeyondTheEyeBlocksNothing)
{
    gp_Trsf aside;
    aside.SetTranslation(gp_Vec(0.0, 0.0, 20.0));
    const Blockers beyond({makeBox(10.0, 10.0, 10.0).Moved(TopLoc_Location(aside))});
    const gp_Pnt point(5.0, 5.0, 0.0);
    const gp_Dir up(0, 0, 1);
    EXPECT_FALSE(beyond.blocks(point, up, 15.0));
    EXPECT_TRUE(beyond.blocks(point, up, 25.0)) << "the eye is inside the body";
    EXPECT_TRUE(beyond.blocks(point, up, 40.0));
}

TEST(Topology, SamplePointsLieOnTheShape)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const std::optional<TopoDS_Edge> edge = findEdge(box, gp_Pnt(5.0, 0.0, 0.0), 1e-6);
    ASSERT_TRUE(edge);
    const std::vector<gp_Pnt> points = samplePoints(*edge);
    ASSERT_EQ(points.size(), 5u);
    for (const gp_Pnt& point : points) {
        EXPECT_NEAR(point.Y(), 0.0, 1e-9);
        EXPECT_NEAR(point.Z(), 0.0, 1e-9);
        EXPECT_GT(point.X(), 0.0);
        EXPECT_LT(point.X(), 10.0);
    }
    EXPECT_TRUE(samplePoints(box).empty());
}

TEST(Topology, FaceSamplesSeePastAShadeOverItsMiddle)
{
    const TopoDS_Shape box = makeBox(10.0, 10.0, 10.0);
    const std::optional<TopoDS_Face> top = findFace(box, gp_Pnt(5.0, 5.0, 10.0), 1e-3);
    ASSERT_TRUE(top);
    gp_Trsf above;
    above.SetTranslation(gp_Vec(0.0, 0.0, 12.0));
    const Blockers shade({makeBox(6.0, 10.0, 2.0).Moved(TopLoc_Location(above))});
    const gp_Dir up(0, 0, 1);

    const std::vector<gp_Pnt> points = samplePoints(*top);
    ASSERT_GT(points.size(), 1u);
    EXPECT_TRUE(shade.blocks(points.front(), up));
    EXPECT_TRUE(std::ranges::any_of(points, [&](const gp_Pnt& point) { return !shade.blocks(point, up); }));
    for (const gp_Pnt& point : points) {
        EXPECT_NEAR(point.Z(), 10.0, 1e-9);
    }
}

} // namespace
