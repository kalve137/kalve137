// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/document.h"

#include <algorithm>
#include <cctype>
#include <utility>
#include <variant>

namespace kalve137::core {

namespace {

bool usesSketch(const FeatureData& data, FeatureId sketch)
{
    return std::visit(Overloaded{
                          [](const SketchFeature&) { return false; },
                          [&](const ExtrudeFeature& f) { return f.profiles.sketch == sketch; },
                          [&](const RevolveFeature& f) {
                              return f.profiles.sketch == sketch ||
                                     (f.axis.kind == AxisKind::SketchLine && f.axis.sketch == sketch);
                          },
                          [](const FilletFeature&) { return false; },
                          [](const ChamferFeature&) { return false; },
                          [](const ShellFeature&) { return false; },
                          [](const PatternFeature&) { return false; },
                          [](const ImportFeature&) { return false; },
                          [](const PlaneFeature&) { return false; },
                          [](const OffsetFaceFeature&) { return false; },
                          [&](const HoleFeature& f) { return f.sketch == sketch; },
                          [](const MoveFeature&) { return false; },
                          [](const AxisFeature&) { return false; },
                          [](const PointFeature&) { return false; },
                          [](const AppearanceFeature&) { return false; },
                          [](const CombineFeature&) { return false; },
                      },
                      data);
}

} // namespace

const Feature* Document::find(FeatureId id) const
{
    auto it = std::ranges::find(m_features, id, &Feature::id);
    return it == m_features.end() ? nullptr : &*it;
}

Feature* Document::find(FeatureId id)
{
    auto it = std::ranges::find(m_features, id, &Feature::id);
    return it == m_features.end() ? nullptr : &*it;
}

int Document::indexOf(FeatureId id) const
{
    auto it = std::ranges::find(m_features, id, &Feature::id);
    return it == m_features.end() ? -1 : static_cast<int>(it - m_features.begin());
}

FeatureId Document::add(FeatureData data, std::string name)
{
    Feature feature;
    feature.id = m_nextId++;
    feature.name = name.empty() ? defaultName(data) : std::move(name);
    feature.data = std::move(data);
    const FeatureId id = feature.id;
    m_features.insert(m_features.begin() + static_cast<std::ptrdiff_t>(m_marker), std::move(feature));
    ++m_marker;
    return id;
}

void Document::remove(FeatureId id)
{
    const int index = indexOf(id);
    if (index < 0) {
        return;
    }
    m_features.erase(m_features.begin() + index);
    if (static_cast<std::size_t>(index) < m_marker) {
        --m_marker;
    }
}

void Document::setMarker(std::size_t marker)
{
    m_marker = std::min(marker, m_features.size());
}

bool Document::isRolledBack(FeatureId id) const
{
    const int index = indexOf(id);
    return index >= 0 && static_cast<std::size_t>(index) >= m_marker;
}

std::string Document::takeBodyName()
{
    return "Body" + std::to_string(++m_counters["body"]);
}

void Document::restore(std::vector<Feature> features, std::size_t marker, std::map<std::string, int> counters,
                       FeatureId nextId)
{
    m_features = std::move(features);
    m_counters = std::move(counters);
    m_nextId = nextId;
    for (const Feature& feature : m_features) {
        m_nextId = std::max(m_nextId, feature.id + 1);
    }
    setMarker(marker);
}

const Parameter* Document::parameter(std::string_view name) const
{
    auto it = std::ranges::find(m_parameters, name, &Parameter::name);
    return it == m_parameters.end() ? nullptr : &*it;
}

const Feature* Document::featureNamed(std::string_view name) const
{
    auto it = std::ranges::find(m_features, name, &Feature::name);
    return it == m_features.end() ? nullptr : &*it;
}

bool Document::isVisible(FeatureId id) const
{
    const auto it = m_visibility.features.find(id);
    return it != m_visibility.features.end() ? it->second : isVisibleByDefault(id);
}

bool Document::isVisibleByDefault(FeatureId id) const
{
    const Feature* feature = find(id);
    if (feature == nullptr || !std::holds_alternative<SketchFeature>(feature->data)) {
        return true;
    }
    for (const Feature& other : m_features) {
        if (other.id == id || other.suppressed || isRolledBack(other.id)) {
            continue;
        }
        if (indexOf(other.id) > indexOf(id) && usesSketch(other.data, id)) {
            return false;
        }
    }
    return true;
}

std::string Document::defaultName(const FeatureData& data)
{
    const std::string type(typeName(data));
    std::string prefix;
    bool upper = true;
    for (const char c : type) {
        if (c == '_') {
            upper = true;
            continue;
        }
        prefix += upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
        upper = false;
    }
    std::string name = prefix + std::to_string(++m_counters[type]);
    while (parameter(name) != nullptr) {
        name = prefix + std::to_string(++m_counters[type]);
    }
    return name;
}

} // namespace kalve137::core
