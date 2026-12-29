// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/references.h"

#include "core/naming.h"
#include "geometry/closest_points.h"
#include "geometry/modeling.h"
#include "geometry/topology.h"
#include "log/log.h"

#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRep_Tool.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <gp_Trsf.hxx>
#include <gp_XYZ.hxx>

#include <algorithm>
#include <cctype>
#include <exception>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <string_view>
#include <utility>

namespace kalve137::core {

namespace {

constexpr std::size_t kKeptPoints = 256;
constexpr std::size_t kBoxesPerBody = 2;
constexpr std::size_t kSpareBoxes = 64;
constexpr double kShortestOffset = 0.1;
constexpr double kLargestTurn = std::numbers::pi / 6.0;

struct Found {
    std::size_t body = 0;
    TopoDS_Shape shape;
    bool placeOnly = false;
    std::optional<Twin> twin = std::nullopt;
    std::vector<FaceKey> renamed = {};
};

struct NamedPick {
    std::string list;
    std::string pick;
};

bool hasName(const geometry::FaceNames& names, const TopoDS_Shape& face, const std::string& name)
{
    const std::vector<std::string>* list = names.find(face);
    return list != nullptr && std::ranges::find(*list, name) != list->end();
}

bool samePlace(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
    if (a.IsEqual(b)) {
        return true;
    }
    if (a.TShape() != b.TShape() || a.Orientation() != b.Orientation()) {
        return false;
    }
    const gp_Trsf& first = a.Location().Transformation();
    const gp_Trsf& second = b.Location().Transformation();
    for (int row = 1; row <= 3; ++row) {
        for (int column = 1; column <= 4; ++column) {
            if (first.Value(row, column) != second.Value(row, column)) {
                return false;
            }
        }
    }
    return true;
}

TopoDS_Face faceAt(const TopoDS_Shape& shape, int index)
{
    TopExp_Explorer it(shape, TopAbs_FACE);
    for (int i = 0; i < index && it.More(); ++i) {
        it.Next();
    }
    return TopoDS::Face(it.Current());
}

int sharedNames(const std::vector<std::string>& held, const std::vector<std::string>& wanted)
{
    return static_cast<int>(std::ranges::count_if(
        wanted, [&](const std::string& name) { return std::ranges::find(held, name) != held.end(); }));
}

int sharedNames(const geometry::FaceNames& names, const TopoDS_Shape& face, const std::vector<std::string>& wanted)
{
    const std::vector<std::string>* held = names.find(face);
    return held == nullptr ? 0 : sharedNames(*held, wanted);
}

int sharedAround(const geometry::FaceNames& names, const NCollection_List<TopoDS_Shape>& around,
                 const std::vector<FaceKey>& wanted)
{
    std::vector<int> best(wanted.size(), 0);
    for (const TopoDS_Shape& face : around) {
        bool known = false;
        for (std::size_t i = 0; i < wanted.size(); ++i) {
            const int shared = sharedNames(names, face, wanted[i]);
            best[i] = std::max(best[i], shared);
            known = known || shared > 0;
        }
        if (!known) {
            return 0;
        }
    }
    int total = 0;
    for (const int shared : best) {
        if (shared == 0) {
            return 0;
        }
        total += shared;
    }
    return total;
}

bool hasLength(const TopoDS_Shape& shape)
{
    return shape.ShapeType() != TopAbs_EDGE || !BRep_Tool::Degenerated(TopoDS::Edge(shape));
}

gp_Pnt pointOf(const TopoDS_Shape& shape)
{
    switch (shape.ShapeType()) {
    case TopAbs_FACE:
        return geometry::facePoint(TopoDS::Face(shape));
    case TopAbs_EDGE:
        return geometry::edgeMidpoint(TopoDS::Edge(shape));
    default:
        return BRep_Tool::Pnt(TopoDS::Vertex(shape));
    }
}

std::string kindOf(const TopoDS_Shape& shape)
{
    switch (shape.ShapeType()) {
    case TopAbs_FACE:
        return std::string(geometry::surfaceKind(TopoDS::Face(shape)));
    case TopAbs_EDGE:
        return std::string(geometry::curveKind(TopoDS::Edge(shape)));
    default:
        return "vertex";
    }
}

std::vector<FaceKey> keysAround(const geometry::FaceNames& names, const NCollection_List<TopoDS_Shape>& around,
                                RefTo to)
{
    std::vector<FaceKey> keys;
    for (const TopoDS_Shape& face : around) {
        const std::vector<std::string>* held = names.find(face);
        if (held == nullptr) {
            return {};
        }
        keys.push_back(*held);
    }
    if (to == RefTo::Edge && keys.size() == 1) {
        keys.push_back(keys.front());
    }
    std::ranges::sort(keys);
    return keys;
}

std::vector<Found> named(ShapeAncestors& shapes, const std::vector<FaceKey>& wanted, RefTo to)
{
    std::vector<Found> found;
    int best = 1;
    for (std::size_t i = 0; i < shapes.bodies().size(); ++i) {
        const geometry::FaceNames& names = shapes.bodies()[i].faceNames;
        if (!std::ranges::all_of(wanted, [&](const FaceKey& key) { return names.holdsAnyOf(key); })) {
            continue;
        }
        const AncestorMap& facesAround = shapes.facesAround(i, to);
        for (int at = 1; at <= facesAround.Extent(); ++at) {
            const TopoDS_Shape& shape = facesAround.FindKey(at);
            const int shared = facesAround(at).IsEmpty() ? 0 : sharedAround(names, facesAround(at), wanted);
            if (shared < best || !hasLength(shape)) {
                continue;
            }
            if (shared > best) {
                found.clear();
                best = shared;
            }
            found.push_back({.body = i, .shape = shape});
        }
    }
    return found;
}

struct Spread {
    std::vector<gp_Vec> fromMiddle;
    std::vector<gp_Vec> fromMiddleInBody;

    double apart(std::size_t place) const
    {
        double nearest = std::numeric_limits<double>::max();
        for (std::size_t i = 0; i < fromMiddle.size(); ++i) {
            if (i != place) {
                nearest = std::min(nearest, (fromMiddle[i] - fromMiddle[place]).Magnitude());
            }
        }
        return nearest;
    }
};

Spread spreadOf(std::span<const Body> bodies, const std::vector<Found>& twins)
{
    const auto count = static_cast<double>(twins.size());
    std::vector<gp_Pnt> points;
    gp_XYZ middle;
    for (const Found& twin : twins) {
        points.push_back(pointOf(twin.shape));
        middle += points.back().XYZ() / count;
    }
    double size = 0.0;
    for (const gp_Pnt& point : points) {
        size += point.Distance(gp_Pnt(middle)) / count;
    }
    Spread spread;
    for (std::size_t i = 0; i < twins.size(); ++i) {
        const gp_Vec offset = gp_Vec(gp_Pnt(middle), points[i]) / std::max(size, kRefTolerance);
        spread.fromMiddle.push_back(offset);
        spread.fromMiddleInBody.push_back(bodies[twins[i].body].turn.Inverted().Multiply(offset));
    }
    return spread;
}

std::set<std::string> namesBeside(ShapeAncestors& shapes, const Found& found)
{
    const bool isFace = found.shape.ShapeType() == TopAbs_FACE;
    const AncestorMap& facesAround = shapes.facesAround(found.body, isFace ? RefTo::Edge : RefTo::Vertex);
    const geometry::FaceNames& names = shapes.bodies()[found.body].faceNames;
    std::set<std::string> beside;
    for (TopExp_Explorer it(found.shape, isFace ? TopAbs_EDGE : TopAbs_VERTEX); it.More(); it.Next()) {
        const NCollection_List<TopoDS_Shape>* around = facesAround.Seek(it.Current());
        if (around == nullptr) {
            continue;
        }
        for (const TopoDS_Shape& face : *around) {
            const std::vector<std::string>* held = face.IsSame(found.shape) ? nullptr : names.find(face);
            if (held != nullptr) {
                beside.insert(held->begin(), held->end());
            }
        }
    }
    return beside;
}

std::set<std::string> namesOnlyBeside(ShapeAncestors& shapes, const std::vector<Found>& twins, std::size_t place)
{
    std::set<std::string> own = namesBeside(shapes, twins[place]);
    for (std::size_t i = 0; i < twins.size(); ++i) {
        if (i != place) {
            const std::set<std::string> others = namesBeside(shapes, twins[i]);
            std::erase_if(own, [&](const std::string& name) { return others.contains(name); });
        }
    }
    return own;
}

std::optional<Twin> twinOf(ShapeAncestors& shapes, const std::vector<Found>& twins, std::size_t place)
{
    if (twins.size() < 2) {
        return std::nullopt;
    }
    const Spread spread = spreadOf(shapes.bodies(), twins);
    return Twin{.of = static_cast<int>(twins.size()),
                .fromMiddle = spread.fromMiddle[place],
                .fromMiddleInBody = spread.fromMiddleInBody[place],
                .apart = spread.apart(place),
                .beside = namesOnlyBeside(shapes, twins, place)};
}

std::optional<Twin> twinNow(ShapeAncestors& shapes, const std::vector<Found>& twins, std::size_t place,
                            const TopoRef& ref)
{
    if (!ref.twin || twins.size() > 1) {
        return twinOf(shapes, twins, place);
    }
    Twin kept = *ref.twin;
    kept.merged = true;
    kept.lost = false;
    return kept;
}

bool isMerged(const std::optional<Twin>& twin)
{
    return twin && twin->merged;
}

bool isLost(const std::optional<Twin>& twin)
{
    return twin && twin->lost;
}

std::optional<gp_Pnt> footOn(const TopoDS_Shape& shape, const gp_Pnt& point)
{
    const auto ends = geometry::closestPoints(BRepBuilderAPI_MakeVertex(point).Vertex(), shape);
    if (!ends) {
        return std::nullopt;
    }
    const gp_Pnt foot = ends->second;
    if (shape.ShapeType() == TopAbs_FACE) {
        const std::optional<gp_Dir> normal = geometry::faceNormal(TopoDS::Face(shape), foot);
        const bool upright = normal && gp_Vec(foot, point).CrossMagnitude(gp_Vec(*normal)) < kRefTolerance;
        return upright ? std::optional(foot) : std::nullopt;
    }
    for (TopExp_Explorer it(shape, TopAbs_VERTEX); it.More(); it.Next()) {
        if (foot.Distance(BRep_Tool::Pnt(TopoDS::Vertex(it.Current()))) < kRefTolerance) {
            return std::nullopt;
        }
    }
    return foot;
}

bool holds(const TopoDS_Shape& shape, const TopoRef& ref, Take take)
{
    return geometry::distanceWithin(ref.point, shape, kRefTolerance) ||
           ((take == Take::Drilled || isMerged(ref.twin)) && footOn(shape, ref.point));
}

struct Placed {
    std::size_t place = 0;
    bool unclear = false;
};

enum class SeenFrom { Design, Body, Both };

SeenFrom viewFor(std::span<const Body> bodies, const std::vector<Found>& twins, const std::vector<FaceKey>& faces)
{
    const std::size_t first = twins.front().body;
    if (!std::ranges::all_of(twins, [&](const Found& twin) { return twin.body == first; })) {
        return SeenFrom::Both;
    }
    const Body& body = bodies[first];
    if (body.turns == 0) {
        return SeenFrom::Both;
    }
    const auto turnsOf = [&](const std::string& name) {
        const auto known = body.nameTurns.find(name);
        return known == body.nameTurns.end() ? NameTurns() : known->second;
    };
    const bool isFace = twins.front().shape.ShapeType() == TopAbs_FACE;
    const auto sinceLastTurn = [&](const FaceKey& key) {
        return std::ranges::all_of(key, [&](const std::string& name) {
            const NameTurns turns = turnsOf(name);
            return turns.made == body.turns || (isFace && turns.split == body.turns);
        });
    };
    if (std::ranges::any_of(faces, sinceLastTurn)) {
        return SeenFrom::Design;
    }
    const bool beforeAnyTurn = std::ranges::all_of(faces, [&](const FaceKey& key) {
        return std::ranges::all_of(key, [&](const std::string& name) { return turnsOf(name).changed == 0; });
    });
    return beforeAnyTurn ? SeenFrom::Body : SeenFrom::Both;
}

std::optional<Placed> placeByPosition(const Spread& spread, const Twin& twin, SeenFrom from)
{
    const auto nearest = [](const std::vector<gp_Vec>& offsets, const gp_Vec& stored) {
        const auto away = [&](const gp_Vec& offset) { return (offset - stored).Magnitude(); };
        return static_cast<std::size_t>(std::ranges::min_element(offsets, {}, away) - offsets.begin());
    };
    const bool inBody = from == SeenFrom::Body;
    const std::vector<gp_Vec>& offsets = inBody ? spread.fromMiddleInBody : spread.fromMiddle;
    const gp_Vec& stored = inBody ? twin.fromMiddleInBody : twin.fromMiddle;
    const std::size_t place = nearest(offsets, stored);
    if (from == SeenFrom::Both && nearest(spread.fromMiddleInBody, twin.fromMiddleInBody) != place) {
        return std::nullopt;
    }
    const double reach = std::min(twin.apart, spread.apart(place)) / 2.0;
    if ((offsets[place] - stored).Magnitude() >= reach) {
        return std::nullopt;
    }
    const bool hasDirection = std::min(stored.Magnitude(), offsets[place].Magnitude()) > kShortestOffset;
    return Placed{.place = place, .unclear = hasDirection && stored.Angle(offsets[place]) > kLargestTurn};
}

bool isStillBeside(ShapeAncestors& shapes, const Found& found, const Twin& twin)
{
    if (twin.beside.empty()) {
        return true;
    }
    const std::set<std::string> now = namesBeside(shapes, found);
    return std::ranges::any_of(twin.beside, [&](const std::string& name) { return now.contains(name); });
}

std::optional<Placed> placeByNote(ShapeAncestors& shapes, const std::vector<Found>& twins, const TopoRef& ref,
                                  Take take)
{
    const std::span<const Body> bodies = shapes.bodies();
    const Twin& twin = *ref.twin;
    std::optional<Placed> placed = placeByPosition(spreadOf(bodies, twins), twin, viewFor(bodies, twins, ref.faces));
    if (!placed) {
        return std::nullopt;
    }
    const auto holdsPoint = [&](const Found& found) { return holds(found.shape, ref, take); };
    const auto isBeside = [&](const Found& found) { return isStillBeside(shapes, found, twin); };
    const bool known = isBeside(twins[placed->place]);
    if (known && holdsPoint(twins[placed->place])) {
        return placed;
    }
    const bool sameFaces = !twin.lost && (known || std::ranges::any_of(twins, isBeside)) &&
                           (!twin.merged || std::ranges::any_of(twins, holdsPoint));
    if (!sameFaces) {
        return std::nullopt;
    }
    placed->unclear = placed->unclear || !known;
    return placed;
}

std::optional<Placed> placeByNames(ShapeAncestors& shapes, const std::vector<Found>& twins, const Twin& twin,
                                   std::size_t held)
{
    std::vector<std::size_t> beside;
    for (std::size_t i = 0; i < twins.size(); ++i) {
        if (isStillBeside(shapes, twins[i], twin)) {
            beside.push_back(i);
        }
    }
    if (std::ranges::find(beside, held) != beside.end()) {
        return Placed{.place = held};
    }
    if (twin.lost) {
        return std::nullopt;
    }
    if (twin.merged && twins.size() == 1) {
        return Placed{.unclear = true};
    }
    return beside.size() == 1 ? std::optional(Placed{.place = beside.front()}) : std::nullopt;
}

std::optional<Placed> placeAmong(ShapeAncestors& shapes, const std::vector<Found>& twins, const TopoRef& ref, Take take)
{
    if (!ref.twin && twins.size() == 1) {
        return Placed{};
    }
    if (ref.twin && twins.size() == static_cast<std::size_t>(ref.twin->of)) {
        return placeByNote(shapes, twins, ref, take);
    }
    std::optional<std::size_t> held;
    for (std::size_t i = 0; i < twins.size(); ++i) {
        if (!holds(twins[i].shape, ref, take)) {
            continue;
        }
        if (held) {
            return std::nullopt;
        }
        held = i;
    }
    if (!held) {
        const bool isWhole = isMerged(ref.twin) && !isLost(ref.twin) && twins.size() == 1;
        return isWhole ? std::optional(Placed{.unclear = true}) : std::nullopt;
    }
    if (ref.twin && take != Take::Drilled) {
        return placeByNames(shapes, twins, *ref.twin, *held);
    }
    return Placed{.place = *held};
}

std::size_t pastDigits(std::string_view text, std::size_t at)
{
    while (at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])) != 0) {
        ++at;
    }
    return at;
}

std::vector<NamedPick> picksIn(std::string_view name)
{
    std::vector<NamedPick> picks;
    for (std::size_t at = name.find('F'); at != std::string_view::npos; at = name.find('F', at + 1)) {
        const std::size_t separator = pastDigits(name, at + 1);
        if (separator == at + 1 || separator + 1 >= name.size()) {
            continue;
        }
        const bool copy = name[separator] == '.';
        const bool pick = name[separator] == '/' && (name[separator + 1] == 'p' || name[separator + 1] == 's');
        const std::size_t number = separator + (copy ? 1 : 2);
        const std::size_t end = pastDigits(name, number);
        if ((!copy && !pick) || end == number) {
            continue;
        }
        picks.push_back({.list = std::string(name.substr(at, separator + 1 - at)),
                         .pick = std::string(name.substr(separator + 1, end - separator - 1))});
    }
    return picks;
}

bool leftItsList(std::span<const Body> bodies, const std::vector<FaceKey>& keys)
{
    std::map<std::string, std::set<std::string>> standing;
    for (const Body& body : bodies) {
        body.faceNames.forEach([&](const std::string& name) {
            for (NamedPick& found : picksIn(name)) {
                standing[found.list].insert(std::move(found.pick));
            }
        });
    }
    const auto isGone = [&](const std::string& name) {
        return std::ranges::any_of(picksIn(name), [&](const NamedPick& wanted) {
            const auto list = standing.find(wanted.list);
            return list != standing.end() && !list->second.contains(wanted.pick);
        });
    };
    return std::ranges::any_of(keys, [&](const FaceKey& key) { return std::ranges::all_of(key, isGone); });
}

std::optional<Found> atPlace(ShapeAncestors& shapes, const TopoRef& ref, RefTo to)
{
    std::optional<Found> found;
    for (std::size_t i = 0; i < shapes.bodies().size(); ++i) {
        if (!geometry::mayHold(geometry::geometryBox(shapes.bodies()[i].shape), ref.point, kRefTolerance)) {
            continue;
        }
        const AncestorMap& facesAround = shapes.facesAround(i, to);
        for (int at = 1; at <= facesAround.Extent(); ++at) {
            const TopoDS_Shape& shape = facesAround.FindKey(at);
            if (!hasLength(shape) || !geometry::distanceWithin(ref.point, shape, kRefTolerance)) {
                continue;
            }
            if (found) {
                return std::nullopt;
            }
            found = Found{.body = i, .shape = shape, .placeOnly = true};
        }
    }
    if (!found || kindOf(found->shape) != ref.kind || leftItsList(shapes.bodies(), ref.faces)) {
        return std::nullopt;
    }
    return found;
}

std::string nameSinceJoined(std::string name, const Body& body)
{
    for (const auto& [cut, joined] : body.joinedBeforeCut) {
        const std::string tool = namePrefix(cut.first) + "/";
        for (const BodyKey& before : joined) {
            const std::string mark = copyMark(before);
            for (std::size_t at = name.find(mark); at != std::string::npos; at = name.find(mark, at + 1)) {
                const std::size_t end = at + mark.size();
                const std::string head = name.substr(0, at);
                const std::string made = head.substr(head.find_last_of("(|&@)") + 1);
                const bool isPick = made.starts_with(tool + "p") || made.starts_with(tool + "s");
                if (isPick && pastDigits(name, end) == end) {
                    name.replace(at, mark.size(), copyMark(cut.second));
                }
            }
        }
    }
    return name;
}

std::optional<Found> sinceJoined(ShapeAncestors& shapes, const TopoRef& ref, RefTo to, Take take)
{
    std::vector<Found> same;
    for (std::size_t i = 0; i < shapes.bodies().size(); ++i) {
        std::vector<FaceKey> renamed = ref.faces;
        for (FaceKey& key : renamed) {
            std::ranges::transform(key, key.begin(), [&](std::string& name) {
                return nameSinceJoined(std::move(name), shapes.bodies()[i]);
            });
        }
        if (renamed == ref.faces) {
            continue;
        }
        std::ranges::sort(renamed);
        for (Found& found : named(shapes, renamed, to)) {
            if (found.body == i) {
                found.renamed = renamed;
                same.push_back(std::move(found));
            }
        }
    }
    if (same.size() != 1 || !holds(same.front().shape, ref, take)) {
        return std::nullopt;
    }
    same.front().twin = twinNow(shapes, same, 0, ref);
    return std::move(same.front());
}

std::size_t nearestTo(const gp_Pnt& point, const std::vector<Found>& found)
{
    if (found.size() == 1) {
        return 0;
    }
    std::vector<std::pair<double, std::size_t>> byBox;
    byBox.reserve(found.size());
    for (std::size_t i = 0; i < found.size(); ++i) {
        byBox.emplace_back(geometry::geometryBox(found[i].shape).Distance(Bnd_Box(point, point)), i);
    }
    std::ranges::sort(byBox);
    std::size_t nearest = byBox.front().second;
    double best = std::numeric_limits<double>::max();
    for (const auto& [toBox, i] : byBox) {
        const std::optional<double> distance = geometry::distanceWithin(point, found[i].shape, best);
        if (distance && *distance < best) {
            nearest = i;
            best = *distance;
        }
    }
    return nearest;
}

std::vector<Found> alone(std::optional<Found> found)
{
    return found ? std::vector{std::move(*found)} : std::vector<Found>();
}

std::vector<Found> find(ShapeAncestors& shapes, const TopoRef& ref, RefTo to, Take take)
{
    std::vector<Found> same = named(shapes, ref.faces, to);
    if (same.empty()) {
        std::optional<Found> renamed = sinceJoined(shapes, ref, to, take);
        return alone(renamed ? std::move(renamed) : atPlace(shapes, ref, to));
    }
    const bool cameApart = !ref.twin && same.size() > 1;
    if (cameApart && take == Take::EveryPiece) {
        return same;
    }
    const std::optional<Placed> held = placeAmong(shapes, same, ref, take);
    if (!held && !cameApart) {
        return {};
    }
    const std::size_t place = held ? held->place : nearestTo(ref.point, same);
    Found found = same[place];
    found.placeOnly = !held || held->unclear;
    found.twin = twinNow(shapes, same, place, ref);
    return {std::move(found)};
}

Take takeOf(const FeatureData& data)
{
    if (std::holds_alternative<HoleFeature>(data)) {
        return Take::Drilled;
    }
    const bool everyPiece =
        std::holds_alternative<FilletFeature>(data) || std::holds_alternative<ChamferFeature>(data) ||
        std::holds_alternative<ShellFeature>(data) || std::holds_alternative<OffsetFaceFeature>(data) ||
        std::holds_alternative<AppearanceFeature>(data);
    return everyPiece ? Take::EveryPiece : Take::One;
}

TopoRef refTo(ShapeAncestors& shapes, std::size_t body, const TopoDS_Shape& shape, RefTo to, const gp_Pnt& point)
{
    TopoRef ref(point);
    const NCollection_List<TopoDS_Shape>* around = shapes.facesAround(body, to).Seek(shape);
    if (around == nullptr || around->IsEmpty()) {
        return ref;
    }
    ref.faces = keysAround(shapes.bodies()[body].faceNames, *around, to);
    if (ref.faces.empty()) {
        return ref;
    }
    ref.kind = kindOf(shape);
    const std::vector<Found> twins = named(shapes, ref.faces, to);
    const auto own =
        std::ranges::find_if(twins, [&](const Found& twin) { return twin.body == body && twin.shape.IsSame(shape); });
    if (own != twins.end()) {
        ref.twin = twinOf(shapes, twins, static_cast<std::size_t>(own - twins.begin()));
    }
    return ref;
}

gp_Pnt pointNear(const TopoRef& ref, const TopoDS_Shape& shape)
{
    if (geometry::distanceWithin(ref.point, shape, kRefTolerance)) {
        return ref.point;
    }
    const std::optional<gp_Pnt> foot = isMerged(ref.twin) ? footOn(shape, ref.point) : std::nullopt;
    return foot ? *foot : pointOf(shape);
}

void bringUpToDate(ShapeAncestors& shapes, const TopoRef& ref, const Found& found, RefTo to, TopoRef& now)
{
    now = ref;
    if (found.placeOnly) {
        return;
    }
    const gp_Pnt point = pointNear(ref, found.shape);
    if (ref.isOlder()) {
        TopoRef named = refTo(shapes, found.body, found.shape, to, point);
        if (!named.isOlder()) {
            now = std::move(named);
        }
        return;
    }
    now.point = point;
    now.kind = kindOf(found.shape);
    now.twin = found.twin;
    if (!found.renamed.empty()) {
        now.faces = found.renamed;
    }
}

std::optional<Found> olderFace(std::span<const Body> bodies, const TopoRef& ref, FaceLookup* lookup)
{
    std::optional<Found> best;
    int bestShared = 0;
    double bestDistance = std::numeric_limits<double>::max();
    if (!ref.names.empty()) {
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            for (TopExp_Explorer it(bodies[i].shape, TopAbs_FACE); it.More(); it.Next()) {
                const int shared = sharedNames(bodies[i].oldNames, it.Current(), ref.names);
                if (shared == 0 || shared < bestShared) {
                    continue;
                }
                const double distance = geometry::distanceTo(ref.point, it.Current());
                if (shared > bestShared || distance < bestDistance) {
                    best = Found{.body = i, .shape = it.Current()};
                    bestShared = shared;
                    bestDistance = distance;
                }
            }
        }
        if (best) {
            return best;
        }
    }
    if (lookup != nullptr) {
        const std::optional<FaceHit> hit = lookup->atPoint(bodies, ref.point);
        return hit ? std::optional(Found{.body = hit->body, .shape = hit->face}) : std::nullopt;
    }
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        if (!geometry::mayHold(geometry::geometryBox(bodies[i].shape), ref.point, kRefTolerance)) {
            continue;
        }
        if (auto face = geometry::findFace(bodies[i].shape, ref.point, kRefTolerance)) {
            return Found{.body = i, .shape = *face};
        }
    }
    return std::nullopt;
}

std::optional<Found> olderEdge(ShapeAncestors& shapes, const TopoRef& ref)
{
    const std::span<const Body> bodies = shapes.bodies();
    if (ref.names.size() == 2) {
        std::optional<Found> best;
        double bestDistance = std::numeric_limits<double>::max();
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            const geometry::FaceNames& names = bodies[i].oldNames;
            const AncestorMap& edgeFaces = shapes.facesAround(i, RefTo::Edge);
            for (int e = 1; e <= edgeFaces.Extent(); ++e) {
                const NCollection_List<TopoDS_Shape>& faces = edgeFaces(e);
                if (faces.IsEmpty()) {
                    continue;
                }
                const TopoDS_Shape& first = faces.First();
                const TopoDS_Shape& last = faces.Last();
                const bool matches = (hasName(names, first, ref.names[0]) && hasName(names, last, ref.names[1])) ||
                                     (hasName(names, first, ref.names[1]) && hasName(names, last, ref.names[0]));
                if (!matches) {
                    continue;
                }
                const double distance = geometry::distanceTo(ref.point, edgeFaces.FindKey(e));
                if (distance < bestDistance) {
                    best = Found{.body = i, .shape = edgeFaces.FindKey(e)};
                    bestDistance = distance;
                }
            }
        }
        if (best) {
            return best;
        }
    }
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        if (auto edge = geometry::findEdge(bodies[i].shape, ref.point, kRefTolerance)) {
            return Found{.body = i, .shape = *edge};
        }
    }
    return std::nullopt;
}

bool holdsAnyOf(const geometry::FaceNames& names, const TopoDS_Shape& face, const std::vector<std::string>& wanted)
{
    return std::ranges::any_of(wanted, [&](const std::string& name) { return hasName(names, face, name); });
}

bool facesMatch(const geometry::FaceNames& names, const NCollection_List<TopoDS_Shape>& faces,
                const std::vector<std::string>& wanted)
{
    if (faces.IsEmpty()) {
        return false;
    }
    for (const TopoDS_Shape& face : faces) {
        if (!holdsAnyOf(names, face, wanted)) {
            return false;
        }
    }
    for (const std::string& name : wanted) {
        bool held = false;
        for (const TopoDS_Shape& face : faces) {
            held = held || hasName(names, face, name);
        }
        if (!held) {
            return false;
        }
    }
    return true;
}

std::optional<Found> olderVertex(ShapeAncestors& shapes, const TopoRef& ref)
{
    const std::span<const Body> bodies = shapes.bodies();
    std::optional<Found> named;
    double namedDistance = std::numeric_limits<double>::max();
    std::optional<Found> near;
    double nearDistance = kRefTolerance;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const AncestorMap& vertexFaces = shapes.facesAround(i, RefTo::Vertex);
        for (int v = 1; v <= vertexFaces.Extent(); ++v) {
            const TopoDS_Vertex& vertex = TopoDS::Vertex(vertexFaces.FindKey(v));
            const double distance = ref.point.Distance(BRep_Tool::Pnt(vertex));
            if (!ref.names.empty() && distance < namedDistance &&
                facesMatch(bodies[i].oldNames, vertexFaces(v), ref.names)) {
                named = Found{.body = i, .shape = vertex};
                namedDistance = distance;
            }
            if (distance <= nearDistance) {
                near = Found{.body = i, .shape = vertex};
                nearDistance = distance;
            }
        }
    }
    return named ? named : near;
}

std::optional<Found> older(ShapeAncestors& shapes, const TopoRef& ref, RefTo to, FaceLookup* lookup)
{
    switch (to) {
    case RefTo::Face:
        return olderFace(shapes.bodies(), ref, lookup);
    case RefTo::Edge:
        return olderEdge(shapes, ref);
    case RefTo::Vertex:
        return olderVertex(shapes, ref);
    }
    return std::nullopt;
}

std::vector<Found> resolve(ShapeAncestors& shapes, const TopoRef& ref, RefTo to, Take take, FaceLookup* lookup,
                           TopoRef* now)
{
    std::vector<Found> found = ref.isOlder() ? alone(older(shapes, ref, to, lookup)) : find(shapes, ref, to, take);
    if (!found.empty() && now != nullptr) {
        bringUpToDate(shapes, ref, found[nearestTo(ref.point, found)], to, *now);
        if (take == Take::Drilled) {
            now->point = ref.point;
        }
    }
    return found;
}

FaceHit faceHit(const Found& found)
{
    return {found.body, TopoDS::Face(found.shape), found.placeOnly};
}

EdgeHit edgeHit(const Found& found)
{
    return {found.body, TopoDS::Edge(found.shape), found.placeOnly};
}

} // namespace

std::optional<int> faceIndexOf(const TopoDS_Shape& shape, const TopoDS_Face& face)
{
    int index = 0;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next(), ++index) {
        if (it.Current().IsEqual(face)) {
            return index;
        }
    }
    return std::nullopt;
}

ShapeAncestors::ShapeAncestors(std::span<const Body> bodies) : m_bodies(bodies), m_maps(bodies.size()) {}

const AncestorMap& ShapeAncestors::facesAround(std::size_t body, RefTo to)
{
    std::optional<AncestorMap>& map = m_maps.at(body).at(static_cast<std::size_t>(to));
    if (map) {
        return *map;
    }
    map.emplace();
    const TopoDS_Shape& shape = m_bodies[body].shape;
    switch (to) {
    case RefTo::Face:
        for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
            NCollection_List<TopoDS_Shape> self;
            self.Append(it.Current());
            map->Add(it.Current(), self);
        }
        break;
    case RefTo::Edge:
        TopExp::MapShapesAndUniqueAncestors(shape, TopAbs_EDGE, TopAbs_FACE, *map);
        break;
    case RefTo::Vertex:
        TopExp::MapShapesAndUniqueAncestors(shape, TopAbs_VERTEX, TopAbs_FACE, *map);
        break;
    }
    return *map;
}

TopoRef faceRef(const Body& body, const TopoDS_Face& face, const gp_Pnt& point)
{
    ShapeAncestors shapes(std::span(&body, 1));
    return refTo(shapes, 0, face, RefTo::Face, point);
}

TopoRef edgeRef(const Body& body, const TopoDS_Edge& edge, const gp_Pnt& point)
{
    ShapeAncestors shapes(std::span(&body, 1));
    return refTo(shapes, 0, edge, RefTo::Edge, point);
}

TopoRef vertexRef(const Body& body, const TopoDS_Vertex& vertex)
{
    ShapeAncestors shapes(std::span(&body, 1));
    return refTo(shapes, 0, vertex, RefTo::Vertex, BRep_Tool::Pnt(vertex));
}

void FaceLookup::clear()
{
    m_found.clear();
    m_boxes.Clear();
}

const Bnd_Box& FaceLookup::boxOf(const TopoDS_Shape& shape)
{
    if (const Bnd_Box* box = m_boxes.Seek(shape)) {
        return *box;
    }
    return *m_boxes.Bound(shape, geometry::geometryBox(shape));
}

std::optional<FaceHit> FaceLookup::atPoint(std::span<const Body> bodies, const gp_Pnt& point)
{
    const auto kept = std::ranges::find_if(m_found, [&](const Found& old) { return old.point.IsEqual(point, 0.0); });
    const Found* last = kept == m_found.end() ? nullptr : &*kept;
    if (static_cast<std::size_t>(m_boxes.Extent()) > kBoxesPerBody * bodies.size() + kSpareBoxes) {
        m_boxes.Clear();
    }
    Found found{point, {}, std::nullopt, 0};
    for (std::size_t i = 0; i < bodies.size() && !found.hit; ++i) {
        const TopoDS_Shape& shape = bodies[i].shape;
        found.shapes.push_back(shape);
        if (last != nullptr && i < last->shapes.size() && samePlace(last->shapes[i], shape)) {
            if (last->hit && last->hit->body == i) {
                found.hit = FaceHit{i, faceAt(shape, last->faceIndex)};
                found.faceIndex = last->faceIndex;
            }
            continue;
        }
        if (!geometry::mayHold(boxOf(shape), point, kRefTolerance)) {
            continue;
        }
        if (auto face = geometry::findFace(shape, point, kRefTolerance)) {
            const std::optional<int> index = faceIndexOf(shape, *face);
            if (!index) {
                if (last != nullptr) {
                    m_found.erase(kept);
                }
                return FaceHit{i, *face};
            }
            found.hit = FaceHit{i, *face};
            found.faceIndex = *index;
        }
    }
    if (last != nullptr) {
        *kept = std::move(found);
        return kept->hit;
    }
    if (m_found.size() >= kKeptPoints) {
        m_found.erase(m_found.begin());
    }
    m_found.push_back(std::move(found));
    return m_found.back().hit;
}

std::optional<FaceHit> resolveFace(const std::vector<Body>& bodies, const TopoRef& ref, FaceLookup* lookup)
{
    ShapeAncestors shapes(bodies);
    return resolveFace(shapes, ref, lookup);
}

std::optional<FaceHit> resolveFace(ShapeAncestors& shapes, const TopoRef& ref, FaceLookup* lookup, TopoRef* now,
                                   Take take)
{
    const std::vector<Found> found = resolve(shapes, ref, RefTo::Face, take, lookup, now);
    return found.empty() ? std::nullopt : std::optional(faceHit(found.front()));
}

std::vector<FaceHit> resolveFaces(ShapeAncestors& shapes, const TopoRef& ref, FaceLookup* lookup, TopoRef* now)
{
    std::vector<FaceHit> hits;
    std::ranges::transform(resolve(shapes, ref, RefTo::Face, Take::EveryPiece, lookup, now), std::back_inserter(hits),
                           faceHit);
    return hits;
}

std::optional<EdgeHit> resolveEdge(const std::vector<Body>& bodies, const TopoRef& ref)
{
    ShapeAncestors shapes(bodies);
    return resolveEdge(shapes, ref);
}

std::optional<EdgeHit> resolveEdge(ShapeAncestors& shapes, const TopoRef& ref, TopoRef* now)
{
    const std::vector<Found> found = resolve(shapes, ref, RefTo::Edge, Take::One, nullptr, now);
    return found.empty() ? std::nullopt : std::optional(edgeHit(found.front()));
}

std::vector<EdgeHit> resolveEdges(ShapeAncestors& shapes, const TopoRef& ref, TopoRef* now)
{
    std::vector<EdgeHit> hits;
    std::ranges::transform(resolve(shapes, ref, RefTo::Edge, Take::EveryPiece, nullptr, now), std::back_inserter(hits),
                           edgeHit);
    return hits;
}

std::optional<VertexHit> resolveVertex(const std::vector<Body>& bodies, const TopoRef& ref)
{
    ShapeAncestors shapes(bodies);
    return resolveVertex(shapes, ref);
}

std::optional<VertexHit> resolveVertex(ShapeAncestors& shapes, const TopoRef& ref, TopoRef* now)
{
    const std::vector<Found> found = resolve(shapes, ref, RefTo::Vertex, Take::One, nullptr, now);
    return found.empty() ? std::nullopt
                         : std::optional(VertexHit{found.front().body, TopoDS::Vertex(found.front().shape),
                                                   found.front().placeOnly});
}

std::optional<gp_Ax1> holeAxis(const TopoDS_Face& face, const gp_Pnt& point)
{
    gp_Pnt at = point;
    BRepExtrema_DistShapeShape distance(BRepBuilderAPI_MakeVertex(point).Vertex(), face);
    if (distance.IsDone() && distance.NbSolution() > 0) {
        at = distance.PointOnShape2(1);
    }
    const std::optional<gp_Dir> outward = geometry::faceNormal(face, at);
    return outward ? std::optional<gp_Ax1>(gp_Ax1(at, outward->Reversed())) : std::nullopt;
}

std::optional<TopoRef> followed(ShapeAncestors& shapes, const TopoRef& ref, RefTo to, const FeatureData& data)
{
    if (ref.isOlder()) {
        return std::nullopt;
    }
    TopoRef now;
    try {
        if (!resolve(shapes, ref, to, takeOf(data), nullptr, &now).empty()) {
            return now;
        }
    } catch (const std::exception& error) {
        K137_DEBUG(Core, "A pick can't be followed: {}", error.what());
    }
    if (!ref.twin) {
        return std::nullopt;
    }
    Twin lost = *ref.twin;
    lost.lost = true;
    now = ref;
    now.twin = std::move(lost);
    return now;
}

bool holdsOlderNames(const Document& document)
{
    return std::ranges::any_of(document.features(), [](const Feature& feature) {
        bool older = false;
        forEachRef(feature.data,
                   [&](const TopoRef& ref, RefTo) { older = older || (ref.isOlder() && !ref.names.empty()); });
        return older;
    });
}

void acceptPlaces(FeatureData& data, const std::vector<Body>& bodies)
{
    ShapeAncestors shapes(bodies);
    const Take take = takeOf(data);
    forEachRef(data, [&](TopoRef& ref, RefTo to) {
        const std::vector<Found> found = ref.isOlder() ? std::vector<Found>() : find(shapes, ref, to, take);
        if (!found.empty() && found.front().placeOnly) {
            ref = refTo(shapes, found.front().body, found.front().shape, to, ref.point);
        }
    });
}

} // namespace kalve137::core
