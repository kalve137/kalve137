// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry/exchange.h"

#include "geometry/modeling.h"
#include "geometry/shape_lock.h"
#include "geometry/shapes.h"

#include "log/log.h"

#include <APIHeaderSection_MakeHeader.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <BinTools.hxx>
#include <DESTEP_Parameters.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Interface_InterfaceModel.hxx>
#include <Message_ProgressIndicator.hxx>
#include <Message_ProgressScope.hxx>
#include <NCollection_DataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <NCollection_Sequence.hxx>
#include <OSD_Parallel.hxx>
#include <Quantity_Color.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <STEPControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <Standard_Transient.hxx>
#include <StepData_StepModel.hxx>
#include <StepRepr_RepresentationItem.hxx>
#include <StepShape_ManifoldSolidBrep.hxx>
#include <StepShape_ShellBasedSurfaceModel.hxx>
#include <StlAPI_Writer.hxx>
#include <TCollection_AsciiString.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TCollection_HAsciiString.hxx>
#include <TDF_Label.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Solid.hxx>
#include <TopoDS_TShape.hxx>
#include <TransferBRep.hxx>
#include <Transfer_TransientProcess.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <XSControl_TransferReader.hxx>
#include <XSControl_WorkSession.hxx>

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace kalve137::geometry {

namespace {

constexpr double kStlDeflection = 0.01;
constexpr double kStlAngle = 0.2;

TopoDS_Compound compound(const std::vector<TopoDS_Shape>& shapes)
{
    BRep_Builder builder;
    TopoDS_Compound result;
    builder.MakeCompound(result);
    for (const TopoDS_Shape& shape : shapes) {
        builder.Add(result, shape);
    }
    return result;
}

std::string utf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

struct Xcaf {
    Handle(TDocStd_Document) document;
    Handle(XCAFDoc_ShapeTool) shapes;
    Handle(XCAFDoc_ColorTool) colors;
};

Xcaf newXcaf()
{
    static std::once_flag automaticNamesOff;
    std::call_once(automaticNamesOff, [] { XCAFDoc_ShapeTool::SetAutoNaming(false); });
    Xcaf xcaf;
    xcaf.document = new TDocStd_Document("MDTV-XCAF");
    XCAFApp_Application::GetApplication()->InitDocument(xcaf.document);
    xcaf.shapes = XCAFDoc_DocumentTool::ShapeTool(xcaf.document->Main());
    xcaf.colors = XCAFDoc_DocumentTool::ColorTool(xcaf.document->Main());
    return xcaf;
}

std::string nameOf(const TDF_Label& label)
{
    Handle(TDataStd_Name) name;
    if (!label.FindAttribute(TDataStd_Name::GetID(), name)) {
        return {};
    }
    return TCollection_AsciiString(name->Get()).ToCString();
}

void setName(const TDF_Label& label, const std::string& name)
{
    if (!name.empty()) {
        TDataStd_Name::Set(label, TCollection_ExtendedString(name.c_str(), true));
    }
}

std::optional<Color> colorOf(const Xcaf& xcaf, const TDF_Label& label)
{
    Quantity_Color color;
    if (!xcaf.colors->GetColor(label, XCAFDoc_ColorSurf, color) &&
        !xcaf.colors->GetColor(label, XCAFDoc_ColorGen, color)) {
        return std::nullopt;
    }
    Color result;
    color.Values(result.red, result.green, result.blue, Quantity_TOC_sRGB);
    return result;
}

std::optional<Color> ownColorOf(const Xcaf& xcaf, const TDF_Label& label, const TopoDS_Shape& piece)
{
    TDF_Label pieceLabel;
    return xcaf.shapes->FindSubShape(label, piece, pieceLabel) ? colorOf(xcaf, pieceLabel) : std::nullopt;
}

FaceColors faceColorsOf(const Xcaf& xcaf, const TDF_Label& label, const TopoDS_Shape& piece,
                        const std::optional<Color>& bodyColor)
{
    FaceColors colors;
    const std::optional<Color> pieceColor = ownColorOf(xcaf, label, piece);
    for (TopExp_Explorer it(piece, TopAbs_FACE); it.More(); it.Next()) {
        const std::optional<Color> faceColor = ownColorOf(xcaf, label, it.Current());
        const std::optional<Color>& color = faceColor ? faceColor : pieceColor;
        if (color && color != bodyColor) {
            colors.set(TopoDS::Face(it.Current()), *color);
        }
    }
    return colors;
}

using BodyMap = NCollection_DataMap<TopoDS_Shape, TopoDS_Shape, TopTools_ShapeMapHasher>;

TopoDS_Shape shellsOf(const TopoDS_Shape& solid)
{
    std::vector<TopoDS_Shape> shells;
    for (TopExp_Explorer it(solid, TopAbs_SHELL); it.More(); it.Next()) {
        shells.push_back(it.Current());
    }
    return shells.size() == 1 ? shells.front() : compound(shells);
}

enum class SolidCheck { Side, Everything };

std::optional<TopoDS_Shape> checkedSolid(const TopoDS_Shape& solid, SolidCheck check)
{
    try {
        std::optional<TopoDS_Shape> body = turnedOutward(solid);
        if (check == SolidCheck::Everything && body &&
            (!BRepCheck_Analyzer(*body, true, true).IsValid() || !hasOneVolume(*body))) {
            body.reset();
        }
        return body;
    } catch (const Standard_Failure& failure) {
        K137_WARN(Io, "Could not check which side of a solid is inside: {}", failure.what());
        return check == SolidCheck::Everything ? std::nullopt : std::optional(solid);
    }
}

TopoDS_Shape solidIfClosed(const TopoDS_Shape& surface)
{
    if (surface.ShapeType() != TopAbs_SHELL || !BRep_Tool::IsClosed(surface)) {
        return surface;
    }
    BRep_Builder builder;
    TopoDS_Solid solid;
    builder.MakeSolid(solid);
    builder.Add(solid, surface);
    return checkedSolid(solid, SolidCheck::Everything).value_or(surface);
}

BodyMap outwardSolids(const NCollection_Sequence<TDF_Label>& roots, SolidCheck check)
{
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> solids;
    for (const TDF_Label& root : roots) {
        for (TopExp_Explorer it(XCAFDoc_ShapeTool::GetShape(root), TopAbs_SOLID); it.More(); it.Next()) {
            solids.Add(it.Current().Located(TopLoc_Location()));
        }
    }
    std::vector<std::optional<TopoDS_Shape>> turned(static_cast<std::size_t>(solids.Extent()));
    OSD_Parallel::For(
        0, solids.Extent(), [&](int i) { turned[static_cast<std::size_t>(i)] = checkedSolid(solids(i + 1), check); },
        check == SolidCheck::Everything);
    BodyMap bodies;
    for (int i = 1; i <= solids.Extent(); ++i) {
        const std::optional<TopoDS_Shape>& body = turned[static_cast<std::size_t>(i - 1)];
        if (!body) {
            K137_WARN(Io, "A solid from STEP has no clear inside and is read as surfaces");
        } else if (!body->IsSame(solids(i))) {
            K137_INFO(Io, "Turned a solid that STEP stored inside out");
        }
        bodies.Bind(solids(i), body ? *body : shellsOf(solids(i)));
    }
    return bodies;
}

void collectSurfaces(const Xcaf& xcaf, const TDF_Label& label, const TopLoc_Location& location, StepPart part,
                     bool named, BodyMap& bodies, StepContent& content)
{
    const TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(label);
    const std::vector<TopoDS_Shape> surfaces = looseSurfaces(shape);
    if (surfaces.empty()) {
        return;
    }
    if (!bodies.IsBound(shape)) {
        TopoDS_Shape body = surfaces.size() == 1 ? surfaces.front() : compound(surfaces);
        if (surfaces.size() == 1 && !holdsSolid(shape)) {
            body = solidIfClosed(body);
        }
        bodies.Bind(shape, body);
    }
    part.shape = bodies.Find(shape).Moved(location);
    const bool closed = holdsSolid(part.shape);
    if (!closed && !named) {
        part.name += " surfaces";
    }
    const auto colorOfPiece = [&](const TopoDS_Shape& surface) { return ownColorOf(xcaf, label, surface); };
    if (std::ranges::all_of(surfaces, [&](const auto& surface) { return colorOfPiece(surface).has_value(); })) {
        part.color = colorOfPiece(surfaces.front());
    }
    for (const TopoDS_Shape& surface : surfaces) {
        part.faceColors.merge(faceColorsOf(xcaf, label, surface, part.color));
    }
    content.parts.push_back(std::move(part));
    content.surfaceParts += closed ? 0 : 1;
}

void collectParts(const Xcaf& xcaf, const TDF_Label& label, const TopLoc_Location& location, const std::string& ownName,
                  const std::optional<Color>& color, const std::vector<std::string>& path, const BodyMap& solidBodies,
                  BodyMap& surfaceBodies, StepContent& content)
{
    const std::string name = ownName.empty() ? path.back() : ownName;
    std::vector<std::string> inner = path;
    if (!ownName.empty()) {
        inner.push_back(ownName);
    }
    if (XCAFDoc_ShapeTool::IsAssembly(label)) {
        NCollection_Sequence<TDF_Label> components;
        XCAFDoc_ShapeTool::GetComponents(label, components);
        for (int i = 1; i <= components.Length(); ++i) {
            const TDF_Label& component = components.Value(i);
            TDF_Label referred;
            if (!XCAFDoc_ShapeTool::GetReferredShape(component, referred)) {
                continue;
            }
            std::string partName = nameOf(referred);
            if (partName.empty()) {
                partName = nameOf(component);
            }
            std::optional<Color> partColor = colorOf(xcaf, component);
            if (!partColor) {
                partColor = colorOf(xcaf, referred);
            }
            collectParts(xcaf, referred, location * XCAFDoc_ShapeTool::GetLocation(component), partName,
                         partColor ? partColor : color, inner, solidBodies, surfaceBodies, content);
        }
        return;
    }
    const TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(label);
    int solids = 0;
    for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
        ++solids;
    }
    int index = 0;
    for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
        ++index;
        std::optional<Color> solidColor = color;
        std::string solidName;
        TDF_Label solidLabel;
        if (xcaf.shapes->FindSubShape(label, it.Current(), solidLabel)) {
            if (const std::optional<Color> own = colorOf(xcaf, solidLabel)) {
                solidColor = own;
            }
            solidName = nameOf(solidLabel);
        }
        if (solids == 1) {
            solidName = name;
        } else if (solidName.empty()) {
            solidName = name + " " + std::to_string(index);
        }
        const TopLoc_Location& own = it.Current().Location();
        const TopoDS_Shape body = solidBodies.Find(it.Current().Located(TopLoc_Location())).Moved(location * own);
        content.surfaceParts += holdsSolid(body) ? 0 : 1;
        content.parts.push_back({solidName, body, solidColor, faceColorsOf(xcaf, label, it.Current(), solidColor),
                                 solids > 1 ? inner : path});
    }
    collectSurfaces(xcaf, label, location, {name, {}, color, {}, solids > 1 ? inner : path},
                    !ownName.empty() && solids == 0, surfaceBodies, content);
}

struct Product {
    const StepPart* first;
    TopoDS_Shape shape;
    FaceColors faceColors;
};

using Products = std::map<const TopoDS_TShape*, std::vector<Product>>;

const Product& productOf(const StepPart& part, Products& products)
{
    std::vector<Product>& sameSolid = products[part.shape.TShape().get()];
    const bool inFolder = !part.path.empty();
    for (const Product& product : sameSolid) {
        const StepPart& first = *product.first;
        if (inFolder && !first.path.empty() && first.name == part.name && first.color == part.color &&
            first.faceColors == part.faceColors) {
            return product;
        }
    }
    Product product{&part, inFolder ? part.shape.Located(TopLoc_Location()) : part.shape, part.faceColors};
    if (!sameSolid.empty()) {
        product.shape = BRepBuilderAPI_Copy(product.shape, false).Shape();
        product.faceColors = FaceColors::fromIndices(product.shape, part.faceColors.toIndices(part.shape));
    }
    if (!inFolder) {
        product.shape = compound({product.shape});
    }
    return sameSolid.emplace_back(std::move(product));
}

class CallbackProgress : public Message_ProgressIndicator {
public:
    explicit CallbackProgress(const ProgressCallback& callback) : m_callback(callback) {}

    bool UserBreak() override
    {
        if (!m_stopped && !m_callback(GetPosition())) {
            m_stopped = true;
        }
        return m_stopped;
    }

    void Show(const Message_ProgressScope&, const bool) override { UserBreak(); }

private:
    const ProgressCallback& m_callback;
    bool m_stopped = false;
};

bool transferWithoutProducts(STEPCAFControl_Reader& reader, const Xcaf& xcaf, CallbackProgress& progress)
{
    STEPControl_Reader& file = reader.ChangeReader();
    file.SetWS(file.WS(), false);
    DESTEP_Parameters& parameters = file.StepModel()->InternalParameters;
    parameters.ReadProductMode = false;
    parameters.ReadAllShapes = true;
    if (!reader.Transfer(xcaf.document, progress.Start())) {
        return false;
    }
    const Handle(Interface_InterfaceModel) model = file.Model();
    const Handle(Transfer_TransientProcess) process = file.WS()->TransferReader()->TransientProcess();
    for (int i = 1; i <= model->NbEntities(); ++i) {
        const Handle(Standard_Transient) entity = model->Value(i);
        if (!entity->IsKind(STANDARD_TYPE(StepShape_ManifoldSolidBrep)) &&
            !entity->IsKind(STANDARD_TYPE(StepShape_ShellBasedSurfaceModel))) {
            continue;
        }
        const Handle(TCollection_HAsciiString) name = Handle(StepRepr_RepresentationItem)::DownCast(entity)->Name();
        const TopoDS_Shape shape = TransferBRep::ShapeResult(process, entity);
        TDF_Label label;
        if (!name.IsNull() && !shape.IsNull() && xcaf.shapes->Search(shape, label)) {
            setName(label, name->ToCString());
        }
    }
    return true;
}

} // namespace

std::vector<TopoDS_Shape> looseSurfaces(const TopoDS_Shape& shape)
{
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> known;
    for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
        TopExp::MapShapes(it.Current(), TopAbs_SHELL, known);
        TopExp::MapShapes(it.Current(), TopAbs_FACE, known);
    }
    std::vector<TopoDS_Shape> surfaces;
    for (TopExp_Explorer it(shape, TopAbs_SHELL); it.More(); it.Next()) {
        if (!known.Contains(it.Current())) {
            known.Add(it.Current());
            TopExp::MapShapes(it.Current(), TopAbs_FACE, known);
            surfaces.push_back(it.Current());
        }
    }
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        if (!known.Contains(it.Current())) {
            known.Add(it.Current());
            surfaces.push_back(it.Current());
        }
    }
    return surfaces;
}

void writeStep(const std::vector<StepPart>& parts, const std::filesystem::path& path, const std::string& application)
{
    if (parts.empty()) {
        throw std::runtime_error("Nothing to export");
    }
    const Xcaf xcaf = newXcaf();
    std::map<std::vector<std::string>, TDF_Label> assemblies;
    const auto assemblyAt = [&](const std::vector<std::string>& path) {
        TDF_Label parent;
        for (std::size_t depth = 1; depth <= path.size(); ++depth) {
            const std::vector<std::string> prefix(path.begin(), path.begin() + static_cast<std::ptrdiff_t>(depth));
            auto [it, added] = assemblies.try_emplace(prefix);
            if (added) {
                it->second = xcaf.shapes->NewShape();
                setName(it->second, prefix.back());
                if (!parent.IsNull()) {
                    xcaf.shapes->AddComponent(parent, it->second, TopLoc_Location());
                }
            }
            parent = it->second;
        }
        return parent;
    };
    Products products;
    for (const StepPart& part : parts) {
        const TDF_Label assembly = assemblyAt(part.path);
        const auto& [first, shape, faceColors] = productOf(part, products);
        const TDF_Label label = xcaf.shapes->AddShape(shape, false);
        setName(label, part.name);
        if (part.color) {
            xcaf.colors->SetColor(
                label, Quantity_Color(part.color->red, part.color->green, part.color->blue, Quantity_TOC_sRGB),
                XCAFDoc_ColorGen);
        }
        for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
            const std::optional<Color> color = faceColors.find(TopoDS::Face(it.Current()));
            if (!color) {
                continue;
            }
            const TDF_Label face = xcaf.shapes->AddSubShape(label, it.Current());
            if (!face.IsNull()) {
                xcaf.colors->SetColor(face, Quantity_Color(color->red, color->green, color->blue, Quantity_TOC_sRGB),
                                      XCAFDoc_ColorSurf);
            }
        }
        if (!assembly.IsNull()) {
            xcaf.shapes->AddComponent(assembly, label, part.shape.Location());
        }
    }
    xcaf.shapes->UpdateAssemblies();
    STEPCAFControl_Writer writer;
    writer.SetNameMode(true);
    writer.SetColorMode(true);
    if (!writer.Transfer(xcaf.document, STEPControl_AsIs)) {
        throw std::runtime_error("STEP translation failed");
    }
    APIHeaderSection_MakeHeader header(writer.ChangeWriter().Model());
    header.SetName(new TCollection_HAsciiString(utf8(path.filename()).c_str()));
    header.SetOriginatingSystem(new TCollection_HAsciiString(application.c_str()));
    if (writer.Write(utf8(path).c_str()) != IFSelect_RetDone) {
        throw std::runtime_error("Could not write " + utf8(path));
    }
    K137_INFO(Io, "Exported {} bodies as STEP to {}", parts.size(), utf8(path));
}

int writeStl(const std::vector<TopoDS_Shape>& shapes, const std::filesystem::path& path)
{
    if (shapes.empty()) {
        throw std::runtime_error("Nothing to export");
    }
    std::vector<TopoDS_Shape> solids;
    std::ranges::copy_if(shapes, std::back_inserter(solids), holdsSolid);
    if (solids.empty()) {
        throw std::runtime_error("No solids to export");
    }
    const ShapeChangeLock lock;
    const TopoDS_Compound all = compound(solids);
    BRepMesh_IncrementalMesh mesh(all, kStlDeflection, false, kStlAngle, true);
    StlAPI_Writer writer;
    writer.ASCIIMode() = false;
    std::ofstream file(path, std::ios::binary);
    const bool written = writer.Write(all, file);
    file.close();
    if (!written || !file) {
        throw std::runtime_error("Could not write " + utf8(path));
    }
    const auto leftOut = static_cast<int>(shapes.size() - solids.size());
    K137_INFO(Io, "Exported {} shapes as STL to {}, left out {} made of surfaces", solids.size(), utf8(path), leftOut);
    return leftOut;
}

StepContent readStep(const std::filesystem::path& path, const ProgressCallback& progress)
{
    const ProgressCallback report = progress ? progress : [](double) { return true; };
    STEPCAFControl_Reader reader;
    reader.SetNameMode(true);
    reader.SetColorMode(true);
    DESTEP_Parameters parameters;
    parameters.InitFromStatic();
    parameters.ReadSubshapeNames = true;
    if (reader.ReadFile(utf8(path).c_str(), parameters) != IFSelect_RetDone) {
        throw std::runtime_error("Could not read " + utf8(path) + " as STEP");
    }
    if (!report(0.0)) {
        throw ImportCanceled();
    }
    const Xcaf xcaf = newXcaf();
    const Handle(CallbackProgress) indicator = new CallbackProgress(report);
    bool transferred = reader.Transfer(xcaf.document, indicator->Start());
    NCollection_Sequence<TDF_Label> roots;
    xcaf.shapes->GetFreeShapes(roots);
    const bool withoutProducts = roots.IsEmpty() && !indicator->UserBreak();
    if (withoutProducts) {
        transferred = transferWithoutProducts(reader, xcaf, *indicator) || transferred;
        xcaf.shapes->GetFreeShapes(roots);
    }
    if (indicator->UserBreak()) {
        throw ImportCanceled();
    }
    if (!transferred) {
        throw std::runtime_error("STEP translation failed for " + utf8(path));
    }
    const BodyMap solidBodies = outwardSolids(roots, withoutProducts ? SolidCheck::Everything : SolidCheck::Side);
    BodyMap surfaceBodies;
    StepContent content;
    for (int i = 1; i <= roots.Length(); ++i) {
        const TDF_Label& root = roots.Value(i);
        std::string name = nameOf(root);
        if (name.empty()) {
            name = roots.Length() == 1 ? utf8(path.stem()) : utf8(path.stem()) + " " + std::to_string(i);
        }
        collectParts(xcaf, root, TopLoc_Location(), name, colorOf(xcaf, root), {}, solidBodies, surfaceBodies, content);
    }
    if (content.parts.empty()) {
        throw std::runtime_error("The STEP file holds no solids or surfaces");
    }
    if (!report(1.0)) {
        throw ImportCanceled();
    }
    K137_INFO(Io, "Read {} bodies from STEP {}, {} made of surfaces", content.parts.size(), utf8(path),
              content.surfaceParts);
    return content;
}

std::string toBrep(const TopoDS_Shape& shape)
{
    const ShapeWriteLock lock;
    std::ostringstream out;
    BRepTools::Write(shape, out);
    return out.str();
}

TopoDS_Shape fromBrep(const std::string& text)
{
    std::istringstream in(text);
    TopoDS_Shape shape;
    BRep_Builder builder;
    try {
        BRepTools::Read(shape, in, builder);
    } catch (const Standard_Failure&) {
        shape.Nullify();
    }
    if (shape.IsNull()) {
        throw std::runtime_error("The stored shape is damaged");
    }
    return shape;
}

std::string toBinaryBrep(const TopoDS_Shape& shape)
{
    const ShapeWriteLock lock;
    std::ostringstream out(std::ios::binary);
    BinTools::Write(shape, out, false, false, BinTools_FormatVersion_CURRENT);
    return out.str();
}

TopoDS_Shape fromBinaryBrep(const std::string& bytes)
{
    std::istringstream in(bytes, std::ios::binary);
    TopoDS_Shape shape;
    try {
        BinTools::Read(shape, in);
    } catch (const Standard_Failure&) {
        shape.Nullify();
    }
    if (shape.IsNull()) {
        throw std::runtime_error("The stored shape is damaged");
    }
    return shape;
}

} // namespace kalve137::geometry
