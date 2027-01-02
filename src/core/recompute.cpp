// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/recompute.h"

#include "core/body_names.h"
#include "core/naming.h"
#include "core/parameter_table.h"
#include "core/projection.h"
#include "core/references.h"

#include "geometry/modeling.h"
#include "geometry/shapes.h"
#include "geometry/topology.h"
#include "log/log.h"
#include "sketch/profiles.h"

#include <BRepBndLib.hxx>
#include <BRepTools_History.hxx>
#include <Bnd_Box.hxx>
#include <gp_Ax1.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace kalve137::core {

namespace {

constexpr double kTouchTolerance = 1e-6;
constexpr double kMinPatternSpacing = 1e-6;
constexpr double kParallelAngle = 1e-6;
constexpr double kThroughAllMargin = 0.01;

struct FeatureError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string lostMessage(std::size_t lost, const std::string& what)
{
    return std::to_string(lost) + " of the " + what + " could not be found again, pick " + (lost == 1 ? "it" : "them") +
           " once more";
}

std::string byPlaceMessage(std::size_t count, const std::string& what)
{
    return std::to_string(count) + " " + what + (count == 1 ? " was found by its" : " were found by their") +
           " place only, check " + (count == 1 ? "it" : "them");
}

std::string notClosedMessage(const std::vector<std::string>& open)
{
    return open.size() == 1 ? open.front() + " is not a closed solid, so this feature leaves it as it is"
                            : open.front() + " and " + std::to_string(open.size() - 1) +
                                  " more are not closed solids, so this feature leaves them as they are";
}

std::string idleMessage(const std::vector<std::string>& idle, const std::string& target, Operation operation)
{
    const bool one = idle.size() == 1;
    const std::string which = one ? idle.front() : idle.front() + " and " + std::to_string(idle.size() - 1) + " more";
    return operation == Operation::Cut
               ? which + (one ? " does" : " do") + " not intersect " + target + ", so " +
                     (one ? "it cuts" : "they cut") + " nothing"
               : which + (one ? " does" : " do") + " not touch " + target + ", so the result has separate pieces";
}

std::string sentences(const std::vector<std::string>& parts)
{
    std::string text;
    for (const std::string& part : parts) {
        text += text.empty() ? part : ". " + part;
    }
    return text;
}

class Builder {
public:
    explicit Builder(Model& model, FaceLookup* lookup = nullptr) : m_model(model), m_lookup(lookup) {}

    void build(const Feature& feature)
    {
        m_notes = {};
        if (const std::optional<std::string> problem = valueOutOfRange(feature)) {
            throw FeatureError(*problem);
        }
        std::visit([&](const auto& data) { buildFeature(feature, data); }, feature.data);
    }

    void skip(const Feature& feature)
    {
        m_notes = {};
        keepRefs(feature, m_model.bodies);
    }

    void keepRefs(const Feature& feature, const std::vector<Body>& bodiesBefore)
    {
        std::vector<std::optional<TopoRef>> refs;
        ShapeAncestors shapes(bodiesBefore);
        forEachRef(feature.data, [&](const TopoRef& ref, RefTo to) {
            const auto now = m_notes.now.find(&ref);
            refs.push_back(now == m_notes.now.end() ? followed(shapes, ref, to, feature.data)
                                                    : std::optional(now->second));
        });
        m_model.refsNow.insert_or_assign(feature.id, std::move(refs));
    }

private:
    void buildFeature(const Feature& feature, const SketchFeature& data)
    {
        SketchState state;
        state.plane = data.plane;
        if (data.planeFeature != 0) {
            auto plane = m_model.planes.find(data.planeFeature);
            if (plane == m_model.planes.end()) {
                throw FeatureError("The plane this sketch is on is missing or rolled back");
            }
            state.plane = plane->second.frame;
        }
        bool faceLost = false;
        ShapeAncestors shapes(m_model.bodies);
        if (data.face) {
            const std::optional<FaceHit> hit = faceOf(shapes, *data.face);
            const std::optional<gp_Ax3> frame = hit ? geometry::planarFrame(hit->face) : std::nullopt;
            if (frame) {
                state.plane = *frame;
            } else {
                faceLost = true;
            }
        }
        state.solved = data.sketch;
        const bool faceByPlace = !faceLost && m_notes.byPlace > 0;
        m_notes.byPlace = 0;
        state.lostProjections =
            followProjections(state.solved, data.projections, m_model.bodies, state.plane, &m_notes);
        state.solve = sketch::solveMoved(state.solved, data.sketch);
        state.profiles = sketch::findProfiles(state.solved, state.plane);
        std::vector<std::string> problems;
        if (faceLost) {
            problems.emplace_back("The face this sketch is on is gone, so the sketch stays where it was");
        }
        if (faceByPlace || m_notes.byPlace > 0) {
            m_model.foundByPlace.insert(feature.id);
        }
        if (faceByPlace) {
            problems.emplace_back("The face this sketch is on was found by its place only, check it");
        }
        if (!state.lostProjections.empty()) {
            problems.push_back(brokenProjectionsMessage(state.lostProjections.size()));
        }
        if (m_notes.byPlace > 0) {
            problems.push_back(
                byPlaceMessage(m_notes.byPlace, m_notes.byPlace == 1 ? "projected curve" : "projected curves"));
        }
        if (!state.solve.conflicting.empty()) {
            problems.emplace_back("The sketch has conflicting constraints, so it has the size from its last edit");
        } else if (!state.solve.solved) {
            problems.emplace_back("The sketch can't be solved, so it has the size from its last edit");
        }
        m_model.sketches.insert_or_assign(feature.id, std::move(state));
        if (!problems.empty()) {
            warn(feature.id, sentences(problems));
        }
    }

    void buildFeature(const Feature& feature, const ExtrudeFeature& data)
    {
        const SketchState& state = sketchState(data.profiles.sketch);
        const PickedProfiles picked = pickedProfiles(state, data.profiles);
        const gp_Vec normal(state.plane.Direction());
        gp_Vec from(0.0, 0.0, 0.0);
        gp_Vec to = normal * data.distance;
        switch (data.end) {
        case ExtrudeEnd::Distance:
            switch (data.extent) {
            case ExtrudeExtent::OneSide:
                break;
            case ExtrudeExtent::Symmetric:
                from = to * -0.5;
                to *= 0.5;
                break;
            case ExtrudeExtent::TwoSides: {
                const double side = data.distance < 0.0 ? 1.0 : -1.0;
                from = normal * (side * data.secondDistance);
                break;
            }
            }
            break;
        case ExtrudeEnd::ToObject:
            to = normal * distanceToObject(data, state.plane);
            break;
        case ExtrudeEnd::All: {
            const auto [below, above] = spanAlong(state.plane, picked.faces);
            const bool flipped = data.distance < 0.0;
            to = normal * (flipped ? below : above);
            if (data.extent != ExtrudeExtent::OneSide) {
                from = normal * (flipped ? above : below);
            }
            break;
        }
        }
        const std::vector<geometry::Swept> prisms =
            geometry::extrude(picked.faces, from, to, data.taperDegrees * std::numbers::pi / 180.0);
        std::vector<TopoDS_Shape> caps;
        std::ranges::transform(prisms, std::back_inserter(caps), &geometry::Swept::cap);
        const auto [tool, toolNames] = joinSwept(feature.id, prisms, picked, extrusionRoles(state, from, to));
        m_model.tool = {.feature = feature.id, .shape = tool, .caps = std::move(caps)};
        applyOperation(feature.id, data.bodyName, data.operation, tool, toolNames);
        if (m_notes.byPlace > 0) {
            warn(feature.id, "The face this extrude goes to was found by its place only, check it");
        }
    }

    static std::pair<TopoDS_Shape, geometry::FaceNames> joinSwept(FeatureId id,
                                                                  const std::vector<geometry::Swept>& solids,
                                                                  const PickedProfiles& picked, const FaceRoles& roles)
    {
        std::vector<TopoDS_Shape> shapes;
        std::vector<geometry::FaceNames> names;
        for (const geometry::Swept& solid : solids) {
            std::vector<std::string> picks;
            for (const int number : picked.numbers.at(solid.profile)) {
                picks.push_back(pickPrefix(id, 'p', number));
            }
            shapes.push_back(solid.shape);
            names.push_back(nameSolid(solid.shape, picks, roles));
        }
        return joinNamed(id, shapes, names);
    }

    double distanceToObject(const ExtrudeFeature& data, const gp_Ax3& sketchPlane)
    {
        std::optional<gp_Ax3> target;
        if (data.toPlane != 0) {
            const auto plane = m_model.planes.find(data.toPlane);
            if (plane == m_model.planes.end()) {
                throw FeatureError("The plane this extrude goes to is missing or rolled back");
            }
            target = plane->second.frame;
        } else if (data.toFace) {
            ShapeAncestors shapes(m_model.bodies);
            const std::optional<FaceHit> hit = faceOf(shapes, *data.toFace);
            if (!hit) {
                throw FeatureError("The face this extrude goes to is gone");
            }
            target = geometry::planarFrame(hit->face);
            if (!target) {
                throw FeatureError("Extrude To Object needs a flat face or a plane");
            }
        } else {
            throw FeatureError("No face or plane selected to extrude to");
        }
        if (!target->Direction().IsParallel(sketchPlane.Direction(), kParallelAngle)) {
            throw FeatureError("Extrude To Object needs a face or plane parallel to the sketch");
        }
        const double distance = gp_Vec(sketchPlane.Location(), target->Location()).Dot(gp_Vec(sketchPlane.Direction()));
        if (std::abs(distance) < kTouchTolerance) {
            throw FeatureError("The face or plane to extrude to is on the sketch plane");
        }
        return distance;
    }

    std::pair<double, double> spanAlong(const gp_Ax3& plane, const std::vector<TopoDS_Face>& faces) const
    {
        Bnd_Box box;
        for (const Body& body : m_model.bodies) {
            BRepBndLib::Add(body.shape, box);
        }
        for (const TopoDS_Face& face : faces) {
            BRepBndLib::Add(face, box);
        }
        if (box.IsVoid()) {
            throw FeatureError("There is nothing to extrude through");
        }
        double xmin = 0.0;
        double ymin = 0.0;
        double zmin = 0.0;
        double xmax = 0.0;
        double ymax = 0.0;
        double zmax = 0.0;
        box.Get(xmin, ymin, zmin, xmax, ymax, zmax);
        const gp_Vec normal(plane.Direction());
        double below = 0.0;
        double above = 0.0;
        for (const double x : {xmin, xmax}) {
            for (const double y : {ymin, ymax}) {
                for (const double z : {zmin, zmax}) {
                    const double height = gp_Vec(plane.Location(), gp_Pnt(x, y, z)).Dot(normal);
                    below = std::min(below, height);
                    above = std::max(above, height);
                }
            }
        }
        const double margin = std::max(1.0, (above - below) * kThroughAllMargin);
        return {below - margin, above + margin};
    }

    void buildFeature(const Feature& feature, const RevolveFeature& data)
    {
        const SketchState& state = sketchState(data.profiles.sketch);
        const PickedProfiles picked = pickedProfiles(state, data.profiles);
        const gp_Ax1 axis = resolveAxis(data.axis);
        const double angle = std::clamp(data.angleDegrees, 0.0, 360.0) * std::numbers::pi / 180.0;
        const auto [tool, toolNames] =
            joinSwept(feature.id, geometry::revolve(picked.faces, axis, angle), picked, revolutionRoles(state, axis));
        applyOperation(feature.id, data.bodyName, data.operation, tool, toolNames);
    }

    void buildFeature(const Feature& feature, const FilletFeature& data)
    {
        std::vector<const TopoRef*> refs;
        std::vector<double> radii;
        for (const FilletSet& set : data.sets) {
            std::ranges::transform(set.edges, std::back_inserter(refs), [](const TopoRef& ref) { return &ref; });
            radii.insert(radii.end(), set.edges.size(), set.radius);
        }
        modifyEdges(feature.id, refs, radii,
                    [&](const TopoDS_Shape& shape, const std::vector<TopoDS_Edge>& edges,
                        const std::vector<double>& sizes,
                        BRepTools_History* history) { return geometry::fillet(shape, edges, sizes, history); });
    }

    void buildFeature(const Feature& feature, const ChamferFeature& data)
    {
        std::vector<const TopoRef*> refs;
        std::ranges::transform(data.edges, std::back_inserter(refs), [](const TopoRef& ref) { return &ref; });
        modifyEdges(
            feature.id, refs, std::vector<double>(data.edges.size(), data.distance),
            [&](const TopoDS_Shape& shape, const std::vector<TopoDS_Edge>& edges, const std::vector<double>&,
                BRepTools_History* history) { return geometry::chamfer(shape, edges, data.distance, history); });
    }

    void buildFeature(const Feature& feature, const ImportFeature& data)
    {
        if (data.parts.empty() || data.lacksShapes()) {
            throw FeatureError("The imported shape is missing");
        }
        for (std::size_t i = 0; i < data.parts.size(); ++i) {
            const geometry::StepPart& part = data.parts[i];
            const geometry::FaceNames names =
                nameByIndex(part.shape, namePrefix(feature.id) + "/part" + std::to_string(i));
            m_model.bodies.push_back({feature.id, part.name, part.shape, part.color, part.faceColors,
                                      static_cast<int>(i), part.path, names});
        }
    }

    void buildFeature(const Feature& feature, const PlaneFeature& data)
    {
        if (data.baseName.empty()) {
            throw FeatureError(data.kind == PlaneKind::Angle ? "No line selected" : "No plane or face selected");
        }
        m_model.planes.insert_or_assign(feature.id, constructionPlane(data));
    }

    void buildFeature(const Feature& feature, const AxisFeature& data)
    {
        if (data.baseName.empty()) {
            throw FeatureError("No edge, face or points selected");
        }
        m_model.axes.insert_or_assign(feature.id, data.axis);
    }

    void buildFeature(const Feature& feature, const PointFeature& data)
    {
        if (data.baseName.empty()) {
            throw FeatureError("No vertex, edge or face selected");
        }
        m_model.points.insert_or_assign(feature.id, data.point);
    }

    void buildFeature(const Feature& feature, const ShellFeature& data)
    {
        modifyFaces(feature.id, data.faces,
                    [&](const TopoDS_Shape& shape, const std::vector<TopoDS_Face>& faces, BRepTools_History* history) {
                        return geometry::shell(shape, faces, data.thickness, data.inside, history);
                    });
    }

    void buildFeature(const Feature& feature, const OffsetFaceFeature& data)
    {
        modifyFaces(feature.id, data.faces,
                    [&](const TopoDS_Shape& shape, const std::vector<TopoDS_Face>& faces, BRepTools_History* history) {
                        return geometry::offsetFaces(shape, faces, data.distance, history);
                    });
    }

    void buildFeature(const Feature& feature, const HoleFeature& data)
    {
        std::vector<gp_Ax1> axes;
        std::vector<bool> found;
        std::vector<int> numbers;
        if (data.sketch != 0) {
            const SketchState& state = sketchState(data.sketch);
            const gp_Dir drill = data.flip ? state.plane.Direction() : state.plane.Direction().Reversed();
            for (const sketch::Id id : data.sketchPoints) {
                const sketch::Point* point = state.solved.point(id);
                found.push_back(point != nullptr);
                if (point != nullptr) {
                    axes.emplace_back(sketch::toWorld(state.plane, point->pos), drill);
                }
            }
            numbers = data.sketchPoints.numbers();
        } else {
            ShapeAncestors shapes(m_model.bodies);
            for (const TopoRef& ref : data.facePoints) {
                const std::optional<FaceHit> hit = faceOf(shapes, ref, Take::Drilled);
                const std::optional<gp_Ax1> axis = hit ? holeAxis(hit->face, ref.point) : std::nullopt;
                found.push_back(axis.has_value());
                if (axis) {
                    axes.push_back(*axis);
                }
            }
            numbers = data.facePoints.numbers();
        }
        const auto lost = std::ranges::count(found, false);
        if (axes.empty()) {
            throw FeatureError(lost > 0 ? "The hole positions no longer exist" : "No hole positions selected");
        }
        geometry::HoleParams params;
        switch (data.kind) {
        case HoleKind::Simple:
            params.head = geometry::HoleHead::None;
            break;
        case HoleKind::Counterbore:
            params.head = geometry::HoleHead::Counterbore;
            break;
        case HoleKind::Countersink:
            params.head = geometry::HoleHead::Countersink;
            break;
        }
        params.diameter = data.diameter;
        params.depth = data.throughAll ? throughDepth(axes) : data.depth;
        params.headDiameter = data.headDiameter;
        params.headDepth = data.headDepth;
        params.countersinkAngleDegrees = data.countersinkAngle;
        params.tipAngleDegrees = data.throughAll ? 0.0 : data.tipAngle;
        std::vector<TopoDS_Shape> holes;
        std::vector<geometry::FaceNames> names;
        for (std::size_t i = 0; i < found.size(); ++i) {
            if (!found[i]) {
                continue;
            }
            std::vector<geometry::HoleSide> sides;
            holes.push_back(geometry::holeTool(axes.at(holes.size()), params, &sides));
            const std::string pick = pickPrefix(feature.id, data.sketch != 0 ? 's' : 'p', numbers.at(i));
            geometry::FaceNames& own = names.emplace_back();
            for (const geometry::HoleSide& side : sides) {
                own.add(side.face, pick + "/" + side.part);
            }
            own.nameRest(holes.back(), pick);
        }
        const auto [tool, toolNames] = joinNamed(feature.id, holes, names);
        applyTool(feature.id, tool, toolNames, geometry::cut, "The hole misses every body");
        if (data.sketch == 0) {
            warnAboutPicks(feature.id, static_cast<std::size_t>(lost), "hole positions");
        } else if (lost > 0) {
            warn(feature.id, std::to_string(lost) + " of the hole positions no longer exist");
        }
    }

    void buildFeature(const Feature& feature, const MoveFeature& data)
    {
        if (data.bodies.empty()) {
            throw FeatureError("No bodies selected");
        }
        gp_Trsf rotation;
        rotation.SetRotation(gp_Ax1(data.pivot, worldAxis(data.rotateAxis)),
                             data.angleDegrees * std::numbers::pi / 180.0);
        gp_Trsf placement;
        placement.SetTranslation(data.translation);
        placement.Multiply(rotation);
        std::vector<bool> found;
        for (const MovedBody& moved : data.bodies) {
            found.push_back(m_model.body(moved.key) != nullptr);
        }
        const std::vector<int>& numbers = data.bodies.numbers();
        for (std::size_t i = 0; i < found.size(); ++i) {
            if (!found[i]) {
                continue;
            }
            const MovedBody& moved = data.bodies.items()[i];
            auto body = std::ranges::find(m_model.bodies, moved.key, &Body::key);
            if (!data.copy) {
                turnBody(*body, placement);
                continue;
            }
            Body copy = copyOf(*body, {feature.id, numbers[i]});
            if (!moved.copyName.empty()) {
                copy.name = moved.copyName;
            }
            turnBody(copy, placement);
            m_model.bodies.push_back(std::move(copy));
        }
        const auto lost = std::ranges::count(found, false);
        if (lost == std::ssize(found)) {
            throw FeatureError("The bodies this move uses no longer exist");
        }
        if (lost > 0) {
            warn(feature.id, std::to_string(lost) + " of the selected bodies no longer exist");
        }
    }

    void buildFeature(const Feature& feature, const AppearanceFeature& data)
    {
        if (data.bodies.empty() && data.faces.empty()) {
            throw FeatureError("No bodies or faces selected");
        }
        if (!data.color && !data.clear) {
            throw FeatureError("No color chosen");
        }
        std::size_t lost = 0;
        for (const BodyKey& key : data.bodies) {
            auto body = std::ranges::find(m_model.bodies, key, &Body::key);
            if (body == m_model.bodies.end()) {
                ++lost;
                continue;
            }
            body->color = data.color;
            body->faceColors.clear();
        }
        ShapeAncestors shapes(m_model.bodies);
        for (const TopoRef& ref : data.faces) {
            const std::vector<FaceHit> pieces = facesOf(shapes, ref);
            lost += pieces.empty() ? 1 : 0;
            for (const FaceHit& piece : pieces) {
                Body& body = m_model.bodies[piece.body];
                if (data.color) {
                    body.faceColors.set(piece.face, *data.color);
                } else {
                    body.faceColors.clear(piece.face);
                }
            }
        }
        if (lost == data.bodies.size() + data.faces.size()) {
            throw FeatureError("The bodies and faces this feature colors no longer exist");
        }
        warnAboutPicks(feature.id, lost, "selected bodies and faces");
    }

    void buildFeature(const Feature& feature, const CombineFeature& data)
    {
        if (data.target.feature == 0 || data.tools.empty() ||
            std::ranges::find(data.tools, data.target) != data.tools.end()) {
            throw FeatureError("Pick at least two bodies");
        }
        const Body* target = m_model.body(data.target);
        if (target == nullptr) {
            throw FeatureError("The body this combine keeps no longer exists");
        }
        requireClosed(*target);
        Body combined = *target;
        std::vector<BodyKey> used;
        std::vector<std::string> idle;
        std::vector<TopoDS_Shape> cutters;
        for (std::size_t i = 0; i < data.tools.size(); ++i) {
            const auto tool = std::ranges::find(m_model.bodies, data.tools.items()[i], &Body::key);
            if (tool == m_model.bodies.end()) {
                continue;
            }
            requireClosed(*tool);
            const BodyKey copyKey{feature.id, data.tools.numbers()[i]};
            const bool joins = data.operation == Operation::Join;
            Body copy = joins && !data.keepTools ? *tool : copyOf(*tool, copyKey);
            giveOwnFaces(copy);
            if (joins && data.keepTools) {
                markNames(*tool, copyMark(copyKey) + copyMark(copyKey));
            }
            if (!combineWith(combined, copy, data.operation, feature.id)) {
                idle.push_back(tool->name);
            }
            if (!geometry::holdsSolid(combined.shape)) {
                throw FeatureError((data.operation == Operation::Cut ? "The cut" : "The intersection") +
                                   (" leaves nothing of " + target->name));
            }
            used.push_back(tool->key());
            cutters.push_back(copy.shape);
        }
        if (used.empty()) {
            throw FeatureError("The bodies this combine uses no longer exist");
        }
        if (data.operation == Operation::Cut && idle.size() == used.size()) {
            throw FeatureError("The cut does not intersect " + target->name);
        }
        if (const std::size_t lost = data.tools.size() - used.size(); lost > 0) {
            warn(feature.id, std::to_string(lost) + " of the selected bodies no longer exist");
        }
        const bool apart = geometry::solidCount(combined.shape) > geometry::solidCount(target->shape);
        if (!idle.empty() && (data.operation == Operation::Cut || apart)) {
            warn(feature.id, idleMessage(idle, target->name, data.operation));
        }
        *std::ranges::find(m_model.bodies, data.target, &Body::key) = std::move(combined);
        if (!data.keepTools) {
            std::erase_if(m_model.bodies,
                          [&used](const Body& body) { return std::ranges::find(used, body.key()) != used.end(); });
        }
        if (data.operation == Operation::Cut && !data.keepTools) {
            m_model.tool = {.feature = feature.id, .shape = geometry::compound(cutters), .caps = {}};
        }
    }

    void buildFeature(const Feature& feature, const PatternFeature& data)
    {
        if (data.count < kMinPatternCount) {
            throw FeatureError("A pattern needs at least two copies");
        }
        if (data.count > kMaxPatternCount) {
            throw FeatureError("A pattern makes at most " + std::to_string(kMaxPatternCount) + " copies");
        }
        auto body = std::ranges::find(m_model.bodies, data.body, &Body::key);
        if (data.body.feature == 0 || body == m_model.bodies.end()) {
            throw FeatureError(data.body.feature == 0 ? "No body selected"
                                                      : "The body this pattern copies no longer exists");
        }
        if (data.kind == PatternKind::Linear && std::abs(data.spacing) < kMinPatternSpacing) {
            throw FeatureError("The spacing is zero, so every copy lands on the original");
        }
        const gp_Ax1 axis = resolveAxis(data.axis);
        const bool fullTurn = std::abs(std::abs(data.angleDegrees) - 360.0) < 1e-9;
        const double stepDegrees = data.angleDegrees / (fullTurn ? data.count : data.count - 1);
        std::vector<gp_Trsf> placements;
        for (int i = 1; i < data.count; ++i) {
            gp_Trsf placement;
            switch (data.kind) {
            case PatternKind::Linear:
                placement.SetTranslation(gp_Vec(axis.Direction()) * (data.spacing * i));
                break;
            case PatternKind::Circular:
                placement.SetRotation(axis, stepDegrees * i * std::numbers::pi / 180.0);
                break;
            }
            placements.push_back(placement);
        }
        requireSolid(*body);
        patternBody(*body, placements, feature.id);
    }

    const SketchState& sketchState(FeatureId id) const
    {
        auto it = m_model.sketches.find(id);
        if (it == m_model.sketches.end()) {
            throw FeatureError("The sketch this feature uses is missing or rolled back");
        }
        return it->second;
    }

    static PickedProfiles pickedProfiles(const SketchState& state, const ProfileRef& ref)
    {
        if (ref.seeds.empty()) {
            throw FeatureError("No profiles selected");
        }
        const std::vector<std::optional<std::size_t>> found = resolveProfiles(state, ref.seeds.items());
        if (std::ranges::any_of(found, [](const auto& index) { return !index; })) {
            throw FeatureError("A profile this feature uses no longer exists");
        }
        PickedProfiles picked;
        std::map<std::size_t, std::size_t> placeOf;
        for (std::size_t i = 0; i < found.size(); ++i) {
            const auto [place, added] = placeOf.try_emplace(*found[i], picked.faces.size());
            if (added) {
                picked.faces.push_back(state.profiles[*found[i]]);
                picked.numbers.emplace_back();
            }
            picked.numbers[place->second].push_back(ref.seeds.numbers()[i]);
        }
        return picked;
    }

    gp_Ax1 resolveAxis(const AxisRef& axis) const
    {
        switch (axis.kind) {
        case AxisKind::X:
        case AxisKind::Y:
        case AxisKind::Z:
            return gp_Ax1(gp::Origin(), worldAxis(axis.kind));
        case AxisKind::SketchLine:
            return sketchLineAxis(axis);
        case AxisKind::Construction: {
            auto it = m_model.axes.find(axis.construction);
            if (it == m_model.axes.end()) {
                throw FeatureError("The construction axis is missing or rolled back");
            }
            return it->second;
        }
        }
        throw FeatureError("Unknown axis");
    }

    static gp_Dir worldAxis(AxisKind kind)
    {
        switch (kind) {
        case AxisKind::X:
            return gp::DX();
        case AxisKind::Y:
            return gp::DY();
        case AxisKind::Z:
            return gp::DZ();
        case AxisKind::SketchLine:
        case AxisKind::Construction:
            break;
        }
        throw FeatureError("Only the X, Y and Z axes work here");
    }

    double throughDepth(const std::vector<gp_Ax1>& axes) const
    {
        Bnd_Box box;
        for (const Body& body : m_model.bodies) {
            BRepBndLib::Add(body.shape, box);
        }
        if (box.IsVoid()) {
            throw FeatureError("There are no bodies to drill through");
        }
        const double diagonal = std::sqrt(box.SquareExtent());
        const gp_Pnt center((box.CornerMin().XYZ() + box.CornerMax().XYZ()) * 0.5);
        double farthest = 0.0;
        for (const gp_Ax1& axis : axes) {
            farthest = std::max(farthest, axis.Location().Distance(center));
        }
        return farthest + diagonal;
    }

    gp_Ax1 sketchLineAxis(const AxisRef& axis) const
    {
        const SketchState& state = sketchState(axis.sketch);
        const sketch::Sketch* source = &state.solved;
        const sketch::Curve* line = source->curve(axis.line);
        if (line == nullptr || line->kind != sketch::CurveKind::Line) {
            throw FeatureError("The axis line no longer exists");
        }
        const gp_Pnt a = sketch::toWorld(state.plane, source->point(line->points[0])->pos);
        const gp_Pnt b = sketch::toWorld(state.plane, source->point(line->points[1])->pos);
        if (a.Distance(b) < 1e-9) {
            throw FeatureError("The axis line has no length");
        }
        return gp_Ax1(a, gp_Dir(gp_Vec(a, b)));
    }

    void applyOperation(FeatureId id, const std::string& bodyName, Operation op, const TopoDS_Shape& tool,
                        const geometry::FaceNames& toolNames)
    {
        auto& bodies = m_model.bodies;
        const auto addBody = [&] {
            Body body{id, bodyName, tool};
            body.faceNames = toolNames;
            bodies.push_back(std::move(body));
        };
        switch (op) {
        case Operation::NewBody:
            addBody();
            return;
        case Operation::Join: {
            std::vector<std::size_t> targets;
            std::vector<std::string> open;
            bool missed = false;
            for (std::size_t i = 0; i < bodies.size(); ++i) {
                if (!geometry::holdsSolid(bodies[i].shape)) {
                    continue;
                }
                if (!onBody(bodies[i], [&] { return geometry::touches(bodies[i].shape, tool); })) {
                    missed = true;
                } else if (geometry::everySolidIsClosed(bodies[i].shape)) {
                    targets.push_back(i);
                } else {
                    open.push_back(bodies[i].name);
                }
            }
            if (!open.empty()) {
                warn(id, notClosedMessage(open));
            }
            if (targets.empty()) {
                addBody();
                if (missed && open.empty()) {
                    warn(id, "This join touches no body, so it is a body of its own");
                }
                return;
            }
            Body& first = bodies[targets.front()];
            {
                BRepTools_History history;
                const TopoDS_Shape fused = onBody(first, [&] { return geometry::fuse(first.shape, tool, &history); });
                reshape(first, fused, history, id, tool, toolNames);
                first.joined.insert({id, 0});
            }
            for (std::size_t i = targets.size(); i-- > 1;) {
                absorb(first, bodies[targets[i]], id);
                bodies.erase(bodies.begin() + static_cast<std::ptrdiff_t>(targets[i]));
            }
            return;
        }
        case Operation::Cut:
            applyTool(id, tool, toolNames, geometry::cut, "The cut does not intersect any body");
            return;
        case Operation::Intersect:
            applyTool(id, tool, toolNames, geometry::common, "The intersection does not overlap any body");
            return;
        }
    }

    using ToolOperation = TopoDS_Shape (*)(const TopoDS_Shape&, const TopoDS_Shape&, BRepTools_History*);

    static bool reaches(const TopoDS_Shape& tool, const Body& body, std::vector<std::string>& open)
    {
        if (!geometry::holdsSolid(body.shape)) {
            return false;
        }
        try {
            return onBody(body, [&] { return geometry::overlaps(body.shape, tool); });
        } catch (const std::runtime_error&) {
            if (geometry::everySolidIsClosed(body.shape)) {
                throw;
            }
            open.push_back(body.name);
            return false;
        }
    }

    void applyTool(FeatureId id, const TopoDS_Shape& tool, const geometry::FaceNames& toolNames, ToolOperation op,
                   const char* missed)
    {
        auto& bodies = m_model.bodies;
        bool any = false;
        std::vector<std::string> open;
        for (auto body = bodies.begin(); body != bodies.end();) {
            if (reaches(tool, *body, open)) {
                BRepTools_History history;
                const TopoDS_Shape result = onBody(*body, [&] { return op(body->shape, tool, &history); });
                reshape(*body, result, history, id, tool, toolNames.marked(copyMark(body->key())));
                body->joinedBeforeCut.insert_or_assign({id, body->key()}, body->joined);
                any = true;
                if (!geometry::holdsSolid(body->shape)) {
                    body = bodies.erase(body);
                    continue;
                }
            }
            ++body;
        }
        if (!any) {
            throw FeatureError(open.empty() ? missed : notClosedMessage(open));
        }
        if (!open.empty()) {
            warn(id, notClosedMessage(open));
        }
    }

    static void requireSolid(const Body& body)
    {
        if (!geometry::holdsSolid(body.shape)) {
            throw FeatureError("This feature uses a body made of surfaces, which it can't change");
        }
    }

    static void requireClosed(const Body& body)
    {
        requireSolid(body);
        if (!geometry::everySolidIsClosed(body.shape)) {
            throw FeatureError(notClosedMessage({body.name}));
        }
    }

    template <typename Op>
    void modifyEdges(FeatureId id, const std::vector<const TopoRef*>& refs, const std::vector<double>& sizes, Op&& op)
    {
        if (refs.empty()) {
            throw FeatureError("No edges selected");
        }
        struct Picked {
            std::vector<TopoDS_Edge> edges;
            std::vector<double> sizes;
        };
        std::map<std::size_t, Picked> edgesByBody;
        std::size_t lost = 0;
        ShapeAncestors shapes(m_model.bodies);
        for (std::size_t i = 0; i < refs.size(); ++i) {
            TopoRef now;
            const std::vector<EdgeHit> pieces = resolveEdges(shapes, *refs[i], &now);
            if (pieces.empty()) {
                ++lost;
                continue;
            }
            m_notes.add(*refs[i], std::move(now), pieces.front().placeOnly);
            for (const EdgeHit& piece : pieces) {
                Picked& picked = edgesByBody[piece.body];
                if (std::ranges::none_of(picked.edges,
                                         [&](const TopoDS_Edge& edge) { return edge.IsSame(piece.edge); })) {
                    picked.edges.push_back(piece.edge);
                    picked.sizes.push_back(sizes.at(i));
                }
            }
        }
        if (edgesByBody.empty()) {
            throw FeatureError("The edges this feature uses no longer exist");
        }
        for (auto& [index, picked] : edgesByBody) {
            Body& body = m_model.bodies[index];
            requireSolid(body);
            BRepTools_History history;
            reshape(body, op(body.shape, picked.edges, picked.sizes, &history), history, id);
        }
        warnAboutPicks(id, lost, "selected edges");
    }

    template <typename Op>
    void modifyFaces(FeatureId id, const std::vector<TopoRef>& refs, Op&& op)
    {
        if (refs.empty()) {
            throw FeatureError("No faces selected");
        }
        std::map<std::size_t, std::vector<TopoDS_Face>> facesByBody;
        std::size_t lost = 0;
        ShapeAncestors shapes(m_model.bodies);
        for (const TopoRef& ref : refs) {
            const std::vector<FaceHit> pieces = facesOf(shapes, ref);
            lost += pieces.empty() ? 1 : 0;
            for (const FaceHit& piece : pieces) {
                std::vector<TopoDS_Face>& faces = facesByBody[piece.body];
                if (std::ranges::none_of(faces, [&](const TopoDS_Face& face) { return face.IsSame(piece.face); })) {
                    faces.push_back(piece.face);
                }
            }
        }
        if (facesByBody.empty()) {
            throw FeatureError("The faces this feature uses no longer exist");
        }
        for (auto& [index, faces] : facesByBody) {
            Body& body = m_model.bodies[index];
            requireSolid(body);
            BRepTools_History history;
            reshape(body, op(body.shape, faces, &history), history, id);
        }
        warnAboutPicks(id, lost, "selected faces");
    }

    void warn(FeatureId id, const std::string& message)
    {
        FeatureStatus& status = m_model.status[id];
        status = {FeatureHealth::Warning, status.message.empty() ? message : sentences({status.message, message})};
    }

    void warnAboutPicks(FeatureId id, std::size_t lost, const std::string& what)
    {
        if (lost > 0) {
            warn(id, lostMessage(lost, what));
        }
        if (m_notes.byPlace > 0) {
            warn(id, byPlaceMessage(m_notes.byPlace, "of the " + what));
        }
    }

    std::optional<FaceHit> faceOf(ShapeAncestors& shapes, const TopoRef& ref, Take take = Take::One)
    {
        TopoRef now;
        const std::optional<FaceHit> hit = resolveFace(shapes, ref, m_lookup, &now, take);
        if (hit) {
            m_notes.add(ref, std::move(now), hit->placeOnly);
        }
        return hit;
    }

    std::vector<FaceHit> facesOf(ShapeAncestors& shapes, const TopoRef& ref)
    {
        TopoRef now;
        std::vector<FaceHit> pieces = resolveFaces(shapes, ref, m_lookup, &now);
        if (!pieces.empty()) {
            m_notes.add(ref, std::move(now), pieces.front().placeOnly);
        }
        return pieces;
    }

    Model& m_model;
    FaceLookup* m_lookup = nullptr;
    RefNotes m_notes;
};

bool buildOne(Builder& builder, Model& model, const Feature& feature)
{
    model.tool = {};
    if (feature.suppressed) {
        model.status[feature.id] = {FeatureHealth::Suppressed, {}};
        builder.skip(feature);
        return false;
    }
    model.status[feature.id] = {FeatureHealth::Ok, {}};
    [[maybe_unused]] const auto start = std::chrono::steady_clock::now();
    std::vector<Body> bodiesBefore = model.bodies;
    std::string failure;
    try {
        builder.build(feature);
    } catch (const std::exception& error) {
        failure = error.what();
    } catch (...) {
        failure = "Unknown error";
    }
    builder.keepRefs(feature, bodiesBefore);
    const bool failed = !failure.empty();
    if (failed) {
        model.bodies = std::move(bodiesBefore);
        model.tool = {};
        model.sketches.erase(feature.id);
        model.planes.erase(feature.id);
        model.axes.erase(feature.id);
        model.points.erase(feature.id);
        model.status[feature.id] = {FeatureHealth::Failed, failure};
        K137_DEBUG(Core, "{} ({}) failed: {}", feature.name, typeName(feature.data), failure);
    }
    K137_TRACE(Core, "{} ({}) built in {} ms", feature.name, typeName(feature.data),
               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    return failed;
}

} // namespace

const Body* Model::body(BodyKey key) const&
{
    auto it = std::ranges::find(bodies, key, &Body::key);
    return it == bodies.end() ? nullptr : &*it;
}

std::vector<TopoDS_Shape> Model::shapes() const
{
    std::vector<TopoDS_Shape> result;
    result.reserve(bodies.size());
    for (const Body& body : bodies) {
        result.push_back(body.shape);
    }
    return result;
}

std::vector<geometry::StepPart> Model::stepParts() const
{
    std::vector<geometry::StepPart> result;
    result.reserve(bodies.size());
    for (const Body& body : bodies) {
        result.push_back({body.name, body.shape, body.color, body.faceColors, body.path});
    }
    return result;
}

Model recompute(const Document& document, FaceLookup* lookup, const std::function<bool()>& stopped)
{
    const auto start = std::chrono::steady_clock::now();
    Model model;
    Builder builder(model, lookup);
    const auto& features = document.features();
    std::size_t failed = 0;
    for (std::size_t i = 0; i < features.size(); ++i) {
        if (stopped && stopped()) {
            return model;
        }
        const Feature& feature = features[i];
        if (i >= document.marker()) {
            model.status[feature.id] = {FeatureHealth::RolledBack, {}};
            continue;
        }
        failed += buildOne(builder, model, feature) ? 1 : 0;
    }
    K137_DEBUG(Core, "Recomputed {} features, {} failed, {} bodies in {:.1f} ms", features.size(), failed,
               model.bodies.size(),
               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    return model;
}

Model extend(const Model& base, const Feature& feature)
{
    Model model = base;
    Builder builder(model);
    buildOne(builder, model, feature);
    return model;
}

} // namespace kalve137::core
