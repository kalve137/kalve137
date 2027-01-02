// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/view/pick.h"
#include "core/feature.h"

#include <QString>

namespace kalve137::app {

struct FeatureFacts {
    QString title;
    PickMode pickMode = PickMode::None;
    bool takesPreselection = false;
    bool changesSolids = false;
    bool changesOtherBodies = false;
    bool drawsGhosts = false;
};

FeatureFacts factsOf(const core::FeatureData& data);

} // namespace kalve137::app
