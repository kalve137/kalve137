// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/session/preferences.h"

#include <QCoreApplication>
#include <QKeySequence>
#include <QSettings>

#include <array>

namespace kalve137::app {

namespace {

using viewer::NavigationPreset;

constexpr std::array kPresets = {NavigationPreset::MiddleOrbitsCtrlPans, NavigationPreset::MiddlePansShiftOrbits,
                                 NavigationPreset::MiddleOrbitsShiftPans, NavigationPreset::RightOrbitsCtrlPans};
constexpr std::array kStyles = {VisualStyle::Shaded, VisualStyle::ShadedWithEdges, VisualStyle::Wireframe,
                                VisualStyle::VisibleEdges};
constexpr std::array kSchemes = {theme::Scheme::System, theme::Scheme::Light, theme::Scheme::Dark};

const char* keyOf(NavigationPreset preset)
{
    switch (preset) {
    case NavigationPreset::MiddleOrbitsCtrlPans:
        return "orbit-ctrl-pan";
    case NavigationPreset::MiddlePansShiftOrbits:
        return "pan-shift-orbit";
    case NavigationPreset::MiddleOrbitsShiftPans:
        return "orbit-shift-pan";
    case NavigationPreset::RightOrbitsCtrlPans:
        return "right-orbit-ctrl-pan";
    }
    return "orbit-ctrl-pan";
}

const char* keyOf(VisualStyle style)
{
    switch (style) {
    case VisualStyle::Shaded:
        return "shaded";
    case VisualStyle::ShadedWithEdges:
        return "shadedWithEdges";
    case VisualStyle::Wireframe:
        return "wireframe";
    case VisualStyle::VisibleEdges:
        return "visibleEdges";
    }
    return "shadedWithEdges";
}

const char* keyOf(theme::Scheme scheme)
{
    switch (scheme) {
    case theme::Scheme::System:
        return "system";
    case theme::Scheme::Light:
        return "light";
    case theme::Scheme::Dark:
        return "dark";
    }
    return "system";
}

template <typename Enum, std::size_t N>
Enum readEnum(const QSettings& settings, const char* key, const std::array<Enum, N>& values, Enum fallback)
{
    const QString stored = settings.value(key, QString::fromLatin1(keyOf(fallback))).toString();
    for (const Enum value : values) {
        if (stored == QLatin1String(keyOf(value))) {
            return value;
        }
    }
    return fallback;
}

double positive(const QSettings& settings, const char* key, double fallback)
{
    bool ok = false;
    const double value = settings.value(key, fallback).toDouble(&ok);
    return ok && value > 0.0 ? value : fallback;
}

QString tr(const char* text)
{
    return QCoreApplication::translate("Preferences", text);
}

QString nativeName(Qt::Modifier modifier)
{
    QString name = QKeySequence(modifier).toString(QKeySequence::NativeText);
    if (name.endsWith('+')) {
        name.chop(1);
    }
    return name;
}

} // namespace

Preferences Preferences::load()
{
    const Preferences defaults;
    Preferences p;
    QSettings settings;
    settings.beginGroup("preferences");
    p.reopenLastProject = settings.value("reopenLastProject", defaults.reopenLastProject).toBool();
    p.colorScheme = readEnum(settings, "appearance/theme", kSchemes, defaults.colorScheme);

    p.navigation.preset = readEnum(settings, "navigation/mouseScheme", kPresets, defaults.navigation.preset);
    p.navigation.reverseZoom = settings.value("navigation/reverseZoom", defaults.navigation.reverseZoom).toBool();
    p.navigation.zoomToCursor = settings.value("navigation/zoomToCursor", defaults.navigation.zoomToCursor).toBool();
    p.navigation.orbitAroundCursor =
        settings.value("navigation/orbitAroundCursor", defaults.navigation.orbitAroundCursor).toBool();
    p.navigation.constrainedOrbit =
        settings.value("navigation/constrainedOrbit", defaults.navigation.constrainedOrbit).toBool();
    p.navigation.animateTransitions =
        settings.value("navigation/animateTransitions", defaults.navigation.animateTransitions).toBool();

    p.visualStyle = readEnum(settings, "display/visualStyle", kStyles, defaults.visualStyle);
    p.perspective = settings.value("display/perspective", defaults.perspective).toBool();
    p.showGrid = settings.value("display/showGrid", defaults.showGrid).toBool();

    p.lookAtSketch = settings.value("sketch/lookAt", defaults.lookAtSketch).toBool();
    p.sketchProfiles = settings.value("sketch/profiles", defaults.sketchProfiles).toBool();
    p.sketchPoints = settings.value("sketch/points", defaults.sketchPoints).toBool();
    p.sketchDimensions = settings.value("sketch/dimensions", defaults.sketchDimensions).toBool();
    p.constraintGlyphs = settings.value("sketch/constraintGlyphs", defaults.constraintGlyphs).toBool();
    p.sketchConstruction = settings.value("sketch/construction", defaults.sketchConstruction).toBool();
    p.sketchGridLabels = settings.value("sketch/gridLabels", defaults.sketchGridLabels).toBool();
    p.sketchGridSnap = settings.value("sketch/gridSnap", defaults.sketchGridSnap).toBool();

    p.gridAdaptive = settings.value("grid/adaptive", defaults.gridAdaptive).toBool();
    p.gridSpacing = positive(settings, "grid/spacing", defaults.gridSpacing);
    p.incrementalMove = settings.value("grid/incrementalMove", defaults.incrementalMove).toBool();
    p.moveIncrement = positive(settings, "grid/moveIncrement", defaults.moveIncrement);
    p.angleIncrement = positive(settings, "grid/angleIncrement", defaults.angleIncrement);

    p.agentsConnect = settings.value("agents/connect", defaults.agentsConnect).toBool();

    p.logLevels = settings.value("diagnostics/logLevels", defaults.logLevels).toString();
    return p;
}

void Preferences::save(const Preferences& before) const
{
    QSettings settings;
    settings.sync();
    settings.beginGroup("preferences");
    const auto write = [&settings](const char* key, const auto& value, const auto& old) {
        if (value != old) {
            settings.setValue(key, value);
        }
    };
    const auto writeEnum = [&write](const char* key, auto value, auto old) {
        write(key, QString::fromLatin1(keyOf(value)), QString::fromLatin1(keyOf(old)));
    };
    write("reopenLastProject", reopenLastProject, before.reopenLastProject);
    writeEnum("appearance/theme", colorScheme, before.colorScheme);

    settings.remove("navigation/preset");
    writeEnum("navigation/mouseScheme", navigation.preset, before.navigation.preset);
    write("navigation/reverseZoom", navigation.reverseZoom, before.navigation.reverseZoom);
    write("navigation/zoomToCursor", navigation.zoomToCursor, before.navigation.zoomToCursor);
    write("navigation/orbitAroundCursor", navigation.orbitAroundCursor, before.navigation.orbitAroundCursor);
    write("navigation/constrainedOrbit", navigation.constrainedOrbit, before.navigation.constrainedOrbit);
    write("navigation/animateTransitions", navigation.animateTransitions, before.navigation.animateTransitions);

    writeEnum("display/visualStyle", visualStyle, before.visualStyle);
    write("display/perspective", perspective, before.perspective);
    write("display/showGrid", showGrid, before.showGrid);

    write("sketch/lookAt", lookAtSketch, before.lookAtSketch);
    write("sketch/profiles", sketchProfiles, before.sketchProfiles);
    write("sketch/points", sketchPoints, before.sketchPoints);
    write("sketch/dimensions", sketchDimensions, before.sketchDimensions);
    write("sketch/constraintGlyphs", constraintGlyphs, before.constraintGlyphs);
    write("sketch/construction", sketchConstruction, before.sketchConstruction);
    write("sketch/gridLabels", sketchGridLabels, before.sketchGridLabels);
    write("sketch/gridSnap", sketchGridSnap, before.sketchGridSnap);

    write("grid/adaptive", gridAdaptive, before.gridAdaptive);
    write("grid/spacing", gridSpacing, before.gridSpacing);
    write("grid/incrementalMove", incrementalMove, before.incrementalMove);
    write("grid/moveIncrement", moveIncrement, before.moveIncrement);
    write("grid/angleIncrement", angleIncrement, before.angleIncrement);

    write("agents/connect", agentsConnect, before.agentsConnect);

    write("diagnostics/logLevels", logLevels, before.logLevels);
}

QString displayName(NavigationPreset preset)
{
    switch (preset) {
    case NavigationPreset::MiddleOrbitsCtrlPans:
        return tr("Middle Orbits, %1 Pans").arg(nativeName(Qt::CTRL));
    case NavigationPreset::MiddlePansShiftOrbits:
        return tr("Middle Pans, %1 Orbits").arg(nativeName(Qt::SHIFT));
    case NavigationPreset::MiddleOrbitsShiftPans:
        return tr("Middle Orbits, %1 Pans").arg(nativeName(Qt::SHIFT));
    case NavigationPreset::RightOrbitsCtrlPans:
        return tr("Right Orbits, %1 Pans").arg(nativeName(Qt::CTRL));
    }
    return {};
}

QString displayName(VisualStyle style)
{
    switch (style) {
    case VisualStyle::Shaded:
        return tr("Shaded");
    case VisualStyle::ShadedWithEdges:
        return tr("Shaded with Edges");
    case VisualStyle::Wireframe:
        return tr("Wireframe");
    case VisualStyle::VisibleEdges:
        return tr("Visible Edges Only");
    }
    return {};
}

QString displayName(theme::Scheme scheme)
{
    switch (scheme) {
    case theme::Scheme::System:
        return tr("Use System Setting");
    case theme::Scheme::Light:
        return tr("Light");
    case theme::Scheme::Dark:
        return tr("Dark");
    }
    return {};
}

QString navigationHint(NavigationPreset preset)
{
    const QString ctrl = nativeName(Qt::CTRL);
    const QString shift = nativeName(Qt::SHIFT);
    switch (preset) {
    case NavigationPreset::MiddleOrbitsCtrlPans:
        return tr("Orbit: middle drag   Pan: %1 + middle drag   Zoom: wheel or %2 + middle drag   Fit: F6")
            .arg(ctrl, shift);
    case NavigationPreset::MiddlePansShiftOrbits:
        return tr("Orbit: %1 + middle drag   Pan: middle drag   Zoom: wheel or %2 + middle drag   Fit: F6")
            .arg(shift, ctrl);
    case NavigationPreset::MiddleOrbitsShiftPans:
        return tr("Orbit: middle drag   Pan: %1 + middle drag   Zoom: wheel or %2 + middle drag   Fit: F6")
            .arg(shift, ctrl);
    case NavigationPreset::RightOrbitsCtrlPans:
        return tr("Orbit: right drag   Pan: %1 + right drag   Zoom: wheel or %2 + right drag   Menu: middle click   "
                  "Fit: F6")
            .arg(ctrl, shift);
    }
    return {};
}

} // namespace kalve137::app
