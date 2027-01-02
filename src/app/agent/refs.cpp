// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/refs.h"

#include "app/agent/lines.h"
#include "core/naming.h"

#include <BRep_Tool.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <charconv>
#include <iterator>
#include <map>
#include <ranges>
#include <span>
#include <utility>

namespace kalve137::app::agent {

namespace {

constexpr std::size_t kNearest = 5;
constexpr std::size_t kMostCandidates = 20;
constexpr std::string_view kFace = "face:";
constexpr std::string_view kEdge = "edge:";
constexpr std::string_view kProfile = "profile:";
constexpr std::string_view kFeature = "feature:";
constexpr std::string_view kBody = "body:";
constexpr std::string_view kParameter = "param:";

std::string prefixed(std::string_view prefix, std::string_view rest)
{
    return std::string(prefix).append(rest);
}

std::string keyText(core::BodyKey key)
{
    return std::to_string(key.feature) + "." + std::to_string(key.part);
}

std::string joined(std::vector<std::string> names, char separator)
{
    std::ranges::sort(names);
    std::string text;
    for (const std::string& name : names) {
        text += (text.empty() ? "" : std::string(1, separator)) + name;
    }
    return text;
}

std::string nameOf(const core::Body& body, const TopoDS_Shape& face)
{
    const std::vector<std::string>* names = body.faceNames.find(face);
    return names != nullptr ? joined(*names, '&') : std::string();
}

std::string nameOf(const core::Body& body, const NCollection_List<TopoDS_Shape>& faces, core::RefTo to)
{
    std::vector<std::string> names;
    for (const TopoDS_Shape& face : faces) {
        names.push_back(nameOf(body, face));
    }
    if (to == core::RefTo::Edge && names.size() == 1) {
        names.push_back(names.front());
    }
    return joined(std::move(names), '|');
}

std::vector<std::string> allNames(const core::Body& body, const NCollection_List<TopoDS_Shape>& faces)
{
    std::vector<std::string> all;
    for (const TopoDS_Shape& face : faces) {
        if (const std::vector<std::string>* names = body.faceNames.find(face)) {
            all.insert(all.end(), names->begin(), names->end());
        }
    }
    return all;
}

std::optional<int> wholeNumber(std::string_view text)
{
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc() && end == text.data() + text.size() && value >= 0 ? std::optional(value) : std::nullopt;
}

std::optional<std::pair<int, int>> numberPair(std::string_view text, char separator)
{
    const std::size_t at = text.find(separator);
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    const std::optional<int> first = wholeNumber(text.substr(0, at));
    const std::optional<int> second = wholeNumber(text.substr(at + 1));
    return first && second ? std::optional(std::pair(*first, *second)) : std::nullopt;
}

Refusal unknown(const std::string& ref, const std::string& message, std::string hint, const Json& candidates = nullptr)
{
    Json data{{"ref", ref}};
    if (!candidates.is_null() && !candidates.empty()) {
        data["candidates"] = candidates;
    }
    return {"unknown_ref", message, std::move(hint), std::move(data)};
}

Json nearest(const std::vector<BodyRefs::Entry>& entries, const std::string& ref)
{
    std::vector<std::pair<std::ptrdiff_t, const BodyRefs::Entry*>> ranked;
    for (const BodyRefs::Entry& entry : entries) {
        const auto differs = std::ranges::mismatch(ref, entry.ref);
        ranked.emplace_back(differs.in1 - ref.begin(), &entry);
    }
    std::ranges::stable_sort(ranked, std::ranges::greater{}, [](const auto& item) { return item.first; });
    Json refs = Json::array();
    for (const auto& item : ranked | std::views::take(kNearest)) {
        refs.push_back(item.second->ref);
    }
    return refs;
}

const core::Body& bodyWith(const core::Model& model, std::string_view key, const std::string& ref)
{
    const std::optional<std::pair<int, int>> numbers = numberPair(key, '.');
    const core::Body* body = numbers ? model.body({numbers->first, numbers->second}) : nullptr;
    if (body == nullptr || keyText(body->key()) != key) {
        throw unknown(ref, "The design has no body \"" + std::string(key) + "\"",
                      "Call get_design for the bodies it has now");
    }
    return *body;
}

Target shapeAt(const core::Model& model, const std::string& ref, RefKind kind)
{
    const std::string_view rest = std::string_view(ref).substr(kFace.size());
    const std::size_t colon = rest.find(':');
    const core::Body& body = bodyWith(model, rest.substr(0, colon), ref);
    const core::RefTo to = kind == RefKind::Face ? core::RefTo::Face : core::RefTo::Edge;
    const BodyRefs refs(body);
    const std::vector<BodyRefs::Entry>& entries = refs.all(to);
    const auto found = std::ranges::find(entries, ref, &BodyRefs::Entry::ref);
    if (found != entries.end()) {
        Target target;
        target.kind = kind;
        target.body = &body;
        target.shape = found->shape;
        return target;
    }
    const std::string word = kind == RefKind::Face ? "face" : "edge";
    const std::string name = colon == std::string_view::npos ? std::string() : std::string(rest.substr(colon + 1));
    Json twins = Json::array();
    std::size_t count = 0;
    for (const BodyRefs::Entry& entry : entries) {
        const std::string numbered = ref + "#";
        if (entry.ref.starts_with(numbered) && wholeNumber(std::string_view(entry.ref).substr(numbered.size()))) {
            ++count;
            if (twins.size() < kMostCandidates) {
                twins.push_back(entry.ref);
            }
        }
    }
    if (count > 0) {
        throw Refusal(
            "ambiguous_ref", "\"" + name + "\" fits " + std::to_string(count) + " " + word + "s of " + body.name,
            "Take one of data.candidates with this revision as \"expected_revision\", get_body tells them apart",
            Json{{"ref", ref}, {"candidates", std::move(twins)}});
    }
    throw unknown(ref, body.name + " has no " + word + " \"" + name + "\"",
                  "Call get_body for the faces and edges it has now", nearest(entries, ref));
}

Target featureAt(const core::Document& document, const std::string& ref)
{
    const std::optional<int> id = wholeNumber(std::string_view(ref).substr(kFeature.size()));
    const core::Feature* feature = id ? document.find(*id) : nullptr;
    if (feature == nullptr || featureRef(feature->id) != ref) {
        throw unknown(ref, "The design has no feature \"" + ref.substr(kFeature.size()) + "\"",
                      "Call get_design for the features it has now");
    }
    Target target;
    target.feature = feature;
    return target;
}

Target profileAt(const core::Document& document, const core::Model& model, const std::string& ref)
{
    const auto [id, index] = numberPair(std::string_view(ref).substr(kProfile.size()), ':').value_or(std::pair(-1, -1));
    const auto sketch = model.sketches.find(id);
    if (sketch == model.sketches.end() || std::cmp_greater_equal(index, sketch->second.profiles.size()) ||
        profileRef(id, index) != ref) {
        throw unknown(ref, "The design has no profile \"" + ref.substr(kProfile.size()) + "\"",
                      "Call get_feature with the sketch for the profiles it has now");
    }
    Target target;
    target.kind = RefKind::Profile;
    target.feature = document.find(id);
    target.profile = index;
    target.shape = sketch->second.profiles[static_cast<std::size_t>(index)];
    return target;
}

} // namespace

std::string refOf(core::BodyKey body)
{
    return prefixed(kBody, keyText(body));
}

std::string refOf(core::OriginPlane plane)
{
    switch (plane) {
    case core::OriginPlane::XY:
        return "plane:xy";
    case core::OriginPlane::XZ:
        return "plane:xz";
    case core::OriginPlane::YZ:
        return "plane:yz";
    }
    return {};
}

std::string refOf(core::AxisKind originAxis)
{
    return prefixed("axis:", core::toString(originAxis));
}

std::string featureRef(core::FeatureId feature)
{
    return prefixed(kFeature, std::to_string(feature));
}

std::string profileRef(core::FeatureId sketch, int index)
{
    return prefixed(kProfile, std::to_string(sketch) + ":" + std::to_string(index));
}

std::string parameterRef(std::string_view name)
{
    return prefixed(kParameter, name);
}

BodyRefs::BodyRefs(const core::Body& body)
    : m_shapes(std::span(&body, 1)), m_faces(entries(core::RefTo::Face)), m_edges(entries(core::RefTo::Edge))
{}

std::vector<BodyRefs::Entry> BodyRefs::entries(core::RefTo to)
{
    const core::AncestorMap& map = m_shapes.facesAround(0, to);
    const std::string prefix = prefixed(to == core::RefTo::Face ? kFace : kEdge, keyText(body().key()) + ":");
    std::vector<Entry> listed;
    std::map<std::string, int> uses;
    for (int i = 1; i <= map.Extent(); ++i) {
        const TopoDS_Shape& shape = map.FindKey(i);
        if (to == core::RefTo::Edge && BRep_Tool::Degenerated(TopoDS::Edge(shape))) {
            continue;
        }
        const NCollection_List<TopoDS_Shape>& faces = map.FindFromIndex(i);
        listed.push_back({shape, prefix + nameOf(body(), faces, to), allNames(body(), faces)});
        ++uses[listed.back().ref];
    }
    std::map<std::string, int> given;
    for (Entry& entry : listed) {
        if (uses.at(entry.ref) > 1) {
            const int number = ++given[entry.ref];
            entry.ref += "#" + std::to_string(number);
        }
    }
    return listed;
}

const BodyRefs::Entry* BodyRefs::entryOf(const TopoDS_Shape& shape) const
{
    const std::vector<Entry>& entries = shape.ShapeType() == TopAbs_FACE ? m_faces : m_edges;
    const auto found =
        std::ranges::find_if(entries, [&shape](const Entry& entry) { return entry.shape.IsSame(shape); });
    return found == entries.end() ? nullptr : &*found;
}

std::vector<const BodyRefs::Entry*> BodyRefs::facesBeside(const Entry& edge) const
{
    std::vector<const Entry*> faces;
    for (const TopoDS_Shape& face : m_shapes.facesAround(0, core::RefTo::Edge).FindFromKey(edge.shape)) {
        if (const Entry* entry = entryOf(face)) {
            faces.push_back(entry);
        }
    }
    return faces;
}

bool holdsForOneRevision(std::string_view ref)
{
    if (ref.starts_with(kProfile)) {
        return true;
    }
    const std::size_t number = ref.rfind('#');
    return (ref.starts_with(kFace) || ref.starts_with(kEdge)) && number != std::string_view::npos &&
           wholeNumber(ref.substr(number + 1));
}

Target find(const core::Document& document, const core::Model& model, const std::string& ref)
{
    if (ref.starts_with(kFace)) {
        return shapeAt(model, ref, RefKind::Face);
    }
    if (ref.starts_with(kEdge)) {
        return shapeAt(model, ref, RefKind::Edge);
    }
    if (ref.starts_with(kBody)) {
        Target target;
        target.kind = RefKind::Body;
        target.body = &bodyWith(model, std::string_view(ref).substr(kBody.size()), ref);
        return target;
    }
    if (ref.starts_with(kFeature)) {
        return featureAt(document, ref);
    }
    if (ref.starts_with(kProfile)) {
        return profileAt(document, model, ref);
    }
    if (ref.starts_with(kParameter)) {
        Target target;
        target.kind = RefKind::Parameter;
        target.parameter = document.parameter(std::string_view(ref).substr(kParameter.size()));
        if (target.parameter != nullptr) {
            return target;
        }
        throw unknown(ref, "The design has no parameter \"" + ref.substr(kParameter.size()) + "\"",
                      "Call get_design for the parameters it has now");
    }
    for (const core::OriginPlane plane : {core::OriginPlane::XY, core::OriginPlane::XZ, core::OriginPlane::YZ}) {
        if (ref == refOf(plane)) {
            Target target;
            target.kind = RefKind::Plane;
            target.plane = plane;
            return target;
        }
    }
    for (const core::AxisKind axis : {core::AxisKind::X, core::AxisKind::Y, core::AxisKind::Z}) {
        if (ref == refOf(axis)) {
            Target target;
            target.kind = RefKind::Axis;
            target.axis = axis;
            return target;
        }
    }
    throw unknown(ref, "\"" + ref + "\" isn't a ref", "Take refs from the answers and pass them on unchanged");
}

} // namespace kalve137::app::agent
