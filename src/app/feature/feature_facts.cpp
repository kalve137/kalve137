// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/feature/feature_facts.h"

#include "app/feature/feature_panel.h"

#include <variant>

namespace kalve137::app {

namespace {

QString titleOf(core::PlaneKind kind)
{
    switch (kind) {
    case core::PlaneKind::Offset:
        return FeaturePanel::tr("Offset Plane");
    case core::PlaneKind::Angle:
        return FeaturePanel::tr("Plane at Angle");
    case core::PlaneKind::Midplane:
        return FeaturePanel::tr("Midplane");
    }
    return FeaturePanel::tr("Plane");
}

} // namespace

FeatureFacts factsOf(const core::FeatureData& data)
{
    return std::visit(
        core::Overloaded{
            [](const core::SketchFeature&) -> FeatureFacts { return {.title = FeaturePanel::tr("Sketch")}; },
            [](const core::ExtrudeFeature&) -> FeatureFacts {
                return {.title = FeaturePanel::tr("Extrude"),
                        .pickMode = PickMode::Profiles,
                        .changesOtherBodies = true,
                        .drawsGhosts = true};
            },
            [](const core::RevolveFeature&) -> FeatureFacts {
                return {.title = FeaturePanel::tr("Revolve"),
                        .pickMode = PickMode::ProfilesAndLines,
                        .changesOtherBodies = true,
                        .drawsGhosts = true};
            },
            [](const core::FilletFeature&) -> FeatureFacts {
                return {.title = FeaturePanel::tr("Fillet"),
                        .pickMode = PickMode::Edges,
                        .takesPreselection = true,
                        .changesSolids = true};
            },
            [](const core::ChamferFeature&) -> FeatureFacts {
                return {.title = FeaturePanel::tr("Chamfer"),
                        .pickMode = PickMode::Edges,
                        .takesPreselection = true,
                        .changesSolids = true};
            },
            [](const core::ShellFeature&) -> FeatureFacts {
                return {.title = FeaturePanel::tr("Shell"),
                        .pickMode = PickMode::Faces,
                        .takesPreselection = true,
                        .changesSolids = true};
            },
            [](const core::PatternFeature&) -> FeatureFacts {
                return {.title = FeaturePanel::tr("Pattern"),
                        .pickMode = PickMode::Faces,
                        .takesPreselection = true,
                        .changesSolids = true};
            },
            [](const core::ImportFeature&) -> FeatureFacts { return {.title = FeaturePanel::tr("Import")}; },
            [](const core::PlaneFeature& f) -> FeatureFacts {
                return {.title = titleOf(f.kind),
                        .pickMode = f.kind == core::PlaneKind::Angle ? PickMode::Lines : PickMode::Planes,
                        .takesPreselection = true};
            },
            [](const core::OffsetFaceFeature&) -> FeatureFacts {
                return {.title = FeaturePanel::tr("Press Pull"),
                        .pickMode = PickMode::Faces,
                        .takesPreselection = true,
                        .changesSolids = true};
            },
            [](const core::HoleFeature&) -> FeatureFacts {
                return {.title = FeaturePanel::tr("Hole"),
                        .pickMode = PickMode::HolePlacement,
                        .changesSolids = true,
                        .changesOtherBodies = true};
            },
            [](const core::MoveFeature&) -> FeatureFacts {
                return {.title = FeaturePanel::tr("Move"), .pickMode = PickMode::Faces, .takesPreselection = true};
            },
            [](const core::AxisFeature&) -> FeatureFacts {
                return {
                    .title = FeaturePanel::tr("Axis"), .pickMode = PickMode::AxisSources, .takesPreselection = true};
            },
            [](const core::PointFeature&) -> FeatureFacts {
                return {
                    .title = FeaturePanel::tr("Point"), .pickMode = PickMode::PointSources, .takesPreselection = true};
            },
            [](const core::AppearanceFeature&) -> FeatureFacts {
                return {
                    .title = FeaturePanel::tr("Appearance"), .pickMode = PickMode::Faces, .takesPreselection = true};
            },
            [](const core::CombineFeature&) -> FeatureFacts {
                return {.title = FeaturePanel::tr("Combine"),
                        .pickMode = PickMode::Faces,
                        .takesPreselection = true,
                        .changesSolids = true};
            },
        },
        data);
}

} // namespace kalve137::app
