// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/feature/measure_panel.h"

#include "app/feature/value_edit.h"
#include "app/theme/theme.h"
#include "app/view/view_projection.h"

#include "geometry/meshing.h"
#include "viewer/occt_view_widget.h"
#include "viewer/style.h"

#include <OcctQtTools.h>

#include <AIS_InteractiveContext.hxx>
#include <AIS_Shape.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <Prs3d_LineAspect.hxx>
#include <Prs3d_PointAspect.hxx>
#include <Prs3d_ShadingAspect.hxx>

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace kalve137::app {

namespace style = viewer::style;

namespace {

constexpr double kSameSpot = 1e-9;
constexpr int kLengthDecimals = 3;
constexpr int kAngleDecimals = 2;

Quantity_Color occt(const QColor& color)
{
    return OcctQtTools::qtColorToOcct(color);
}

QString valueText(const geometry::MeasuredValue& measured)
{
    switch (geometry::unitOf(measured.row)) {
    case geometry::MeasuredUnit::Length:
        return formatValue(geometry::isDelta(measured.row) ? std::abs(measured.value) : measured.value,
                           core::Quantity::Length, kLengthDecimals);
    case geometry::MeasuredUnit::Coordinate:
        return formatValue(measured.value, core::Quantity::Length, kLengthDecimals);
    case geometry::MeasuredUnit::Angle:
        return formatValue(measured.value, core::Quantity::Angle, kAngleDecimals);
    case geometry::MeasuredUnit::Area:
        return formatValue(measured.value, core::Quantity::Count, kLengthDecimals) + QStringLiteral(" mm\u00B2");
    }
    return {};
}

QString nameOf(geometry::MeasuredThing thing)
{
    switch (thing) {
    case geometry::MeasuredThing::Vertex:
        return MeasurePanel::tr("Vertex");
    case geometry::MeasuredThing::Edge:
        return MeasurePanel::tr("Edge");
    case geometry::MeasuredThing::Face:
        return MeasurePanel::tr("Face");
    case geometry::MeasuredThing::Circle:
        return MeasurePanel::tr("Circle");
    case geometry::MeasuredThing::Hole:
        return MeasurePanel::tr("Hole");
    case geometry::MeasuredThing::Cylinder:
        return MeasurePanel::tr("Cylinder");
    }
    return {};
}

QString pickName(const geometry::Measured& measured, std::size_t index)
{
    const QString name = nameOf(measured.things[index]);
    return measured.things.front() == measured.things.back() ? QStringLiteral("%1 %2").arg(name).arg(index + 1) : name;
}

QString toCenterText(const geometry::Measured& measured)
{
    for (const geometry::MeasuredThing thing : measured.things) {
        if (thing == geometry::MeasuredThing::Edge) {
            return MeasurePanel::tr("Center to edge");
        }
        if (thing == geometry::MeasuredThing::Face) {
            return MeasurePanel::tr("Center to face");
        }
    }
    return measured.toAxis ? MeasurePanel::tr("To axis") : MeasurePanel::tr("To center");
}

QString rowText(const geometry::Measured& measured, geometry::MeasuredRow row)
{
    using Row = geometry::MeasuredRow;
    switch (row) {
    case Row::Distance:
        return MeasurePanel::tr("Distance");
    case Row::CenterToCenter:
        return MeasurePanel::tr("Center to center");
    case Row::ToCenter:
        return toCenterText(measured);
    case Row::SmallestClearance:
        return MeasurePanel::tr("Smallest clearance");
    case Row::DiameterDifference:
        return MeasurePanel::tr("Diameter difference");
    case Row::Wall:
        return MeasurePanel::tr("Wall");
    case Row::Step:
        return MeasurePanel::tr("Step");
    case Row::Height:
        return MeasurePanel::tr("Height over face");
    case Row::Closest:
        return MeasurePanel::tr("Closest");
    case Row::Gap:
        return MeasurePanel::tr("Gap");
    case Row::Angle:
        return MeasurePanel::tr("Angle");
    case Row::OtherAngle:
        return MeasurePanel::tr("Other side");
    case Row::DeltaX:
        return QStringLiteral("\u0394X");
    case Row::DeltaY:
        return QStringLiteral("\u0394Y");
    case Row::DeltaZ:
        return QStringLiteral("\u0394Z");
    case Row::FirstDiameter:
        return MeasurePanel::tr("%1 \u00D8").arg(pickName(measured, 0));
    case Row::SecondDiameter:
        return MeasurePanel::tr("%1 \u00D8").arg(pickName(measured, 1));
    case Row::FirstRadius:
        return MeasurePanel::tr("%1 radius").arg(pickName(measured, 0));
    case Row::SecondRadius:
        return MeasurePanel::tr("%1 radius").arg(pickName(measured, 1));
    case Row::Diameter:
        return MeasurePanel::tr("Diameter");
    case Row::Radius:
        return MeasurePanel::tr("Radius");
    case Row::Length:
        return MeasurePanel::tr("Length");
    case Row::Depth:
        return measured.things.front() == geometry::MeasuredThing::Hole ? MeasurePanel::tr("Depth")
                                                                        : MeasurePanel::tr("Height");
    case Row::Area:
        return MeasurePanel::tr("Area");
    case Row::CenterX:
        return MeasurePanel::tr("Center X");
    case Row::CenterY:
        return MeasurePanel::tr("Center Y");
    case Row::CenterZ:
        return MeasurePanel::tr("Center Z");
    case Row::X:
        return QStringLiteral("X");
    case Row::Y:
        return QStringLiteral("Y");
    case Row::Z:
        return QStringLiteral("Z");
    }
    return {};
}

QString tableRow(const QString& name, const QString& value)
{
    return QStringLiteral("<tr><td style='color:%1; padding-right:%2px'>%3</td><td>%4</td></tr>")
        .arg(theme::palette().chrome.textDim.name())
        .arg(theme::kSpaceL)
        .arg(name, value);
}

} // namespace

MeasurePanel::MeasurePanel(Scene& scene, PickSource& picks, const ViewProjection& projection, QWidget* parent)
    : QWidget(parent), m_scene(scene), m_source(picks), m_projection(projection), m_view(projection.view())
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(theme::kPanelMargins);
    auto* title = new QLabel(tr("Measure"), this);
    title->setObjectName("panelTitle");
    layout->addWidget(title);
    m_selection = new QLabel(this);
    m_selection->setObjectName("panelHint");
    m_selection->setWordWrap(true);
    layout->addWidget(m_selection);
    m_name = new QLabel(this);
    m_name->setObjectName("measureName");
    m_value = new QLabel(this);
    m_value->setObjectName("measureValue");
    m_value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* main = new QVBoxLayout();
    main->setSpacing(0);
    main->addWidget(m_name);
    main->addWidget(m_value);
    layout->addLayout(main);
    m_results = new QLabel(this);
    m_results->setObjectName("measureRows");
    m_results->setTextFormat(Qt::RichText);
    m_results->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_results);

    auto* buttons = new QHBoxLayout();
    buttons->addStretch();
    auto* restart = new QPushButton(tr("Restart"), this);
    connect(restart, &QPushButton::clicked, this, [this] {
        m_picks.clear();
        measurePicks();
    });
    buttons->addWidget(restart);
    auto* close = new QPushButton(tr("Close"), this);
    close->setObjectName("primaryButton");
    connect(close, &QPushButton::clicked, this, &MeasurePanel::stop);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(&picks, &PickSource::selectionChanged, this, &MeasurePanel::onSelectionChanged);
    connect(theme::notifier(), &theme::Notifier::changed, this, [this] {
        if (m_active) {
            showMeasured();
        }
    });
}

void MeasurePanel::start()
{
    if (m_active) {
        return;
    }
    m_active = true;
    m_scene.setPickMode(PickMode::Measure);
    m_picks = m_scene.takePreselection();
    const bool tooMany = m_picks.size() > 2;
    if (tooMany) {
        m_picks.clear();
    }
    measurePicks();
    if (tooMany) {
        m_selection->setText(tr("Measure takes one or two picks. Click a face, edge or vertex."));
    }
    emit activeChanged(true);
}

void MeasurePanel::stop()
{
    if (!m_active) {
        return;
    }
    m_active = false;
    m_picks.clear();
    clearOverlay();
    showPicks(std::nullopt);
    m_scene.setPickMode(PickMode::None);
    emit activeChanged(false);
}

void MeasurePanel::onSelectionChanged()
{
    if (!m_active) {
        return;
    }
    const std::vector<Pick> picks = m_source.takePicks();
    if (picks.empty()) {
        m_picks.clear();
    }
    for (const Pick& pick : picks) {
        const auto same = std::ranges::find_if(m_picks, [&](const Pick& p) { return p.shape.IsSame(pick.shape); });
        if (same != m_picks.end()) {
            m_picks.erase(same);
            continue;
        }
        if (m_picks.size() == 2) {
            m_picks.clear();
        }
        m_picks.push_back(pick);
    }
    measurePicks();
}

void MeasurePanel::measurePicks()
{
    std::vector<geometry::MeasuredPick> picks;
    for (const Pick& pick : m_picks) {
        const core::Body* body = m_scene.model().body(pick.body());
        picks.push_back({pick.shape, body != nullptr ? body->shape : TopoDS_Shape()});
    }
    m_measured = picks.empty()       ? geometry::Measured()
                 : picks.size() == 1 ? geometry::measure(picks.front())
                                     : geometry::measure(picks[0], picks[1]);
    showMeasured();
}

void MeasurePanel::showMeasured()
{
    clearOverlay();
    m_results->clear();
    m_name->setVisible(!m_picks.empty());
    m_value->setVisible(!m_picks.empty());
    if (m_picks.empty()) {
        showPicks(std::nullopt);
        m_selection->setText(tr("Click a face, edge or vertex. Click a second one to measure between them."));
        m_results->hide();
        return;
    }

    QStringList names;
    for (const geometry::MeasuredThing thing : m_measured.things) {
        names << nameOf(thing);
    }
    const QString joined = names.join(QStringLiteral(" + "));
    m_selection->setText(m_measured.parallel ? tr("%1, parallel").arg(joined) : joined);

    const geometry::MeasuredValue* main = m_measured.main ? m_measured.find(*m_measured.main) : nullptr;
    m_name->setText(m_measured.main ? rowText(m_measured, *m_measured.main) : QString());
    m_name->setVisible(m_measured.main.has_value());
    m_value->setText(main != nullptr ? valueText(*main) : tr("Can't be measured"));

    QString table;
    for (const geometry::MeasuredValue& value : m_measured.rows) {
        if (&value != main && !value.repeated) {
            table += tableRow(rowText(m_measured, value.row), valueText(value));
        }
    }
    m_results->setText(QStringLiteral("<table>%1</table>").arg(table));
    m_results->setVisible(!table.isEmpty());

    const bool drawn = m_picks.size() == 2 && main != nullptr && main->span && std::abs(main->value) > kSameSpot;
    showPicks(drawn ? main->span : std::nullopt);
}

void MeasurePanel::showPicks(const Span& span)
{
    if (m_projection.viewport() != nullptr) {
        publish(span);
        return;
    }
    showOldOverlay(span);
    m_view->redraw();
}

void MeasurePanel::showOldOverlay(const Span& span)
{
    const Quantity_Color accent = occt(theme::palette().chrome.accent);
    for (const Pick& pick : m_picks) {
        geometry::ensureMesh(pick.shape);
        Handle(AIS_Shape) highlight = new AIS_Shape(pick.shape);
        highlight->SetColor(accent);
        highlight->SetWidth(style::kStrokeBold);
        highlight->Attributes()->SetPointAspect(new Prs3d_PointAspect(Aspect_TOM_BALL, accent, style::kMarkerSmall));
        highlight->SetTransparency(style::kTintStrong);
        highlight->SetPolygonOffsets(Aspect_POM_Fill, -1.0f, -1.0f);
        showOverlay(highlight);
    }
    if (!span) {
        return;
    }
    Handle(AIS_Shape) line = new AIS_Shape(BRepBuilderAPI_MakeEdge(span->from, span->to));
    line->SetColor(accent);
    line->Attributes()->SetWireAspect(new Prs3d_LineAspect(accent, Aspect_TOL_DASH, style::kStrokeRegular));
    line->SetZLayer(Graphic3d_ZLayerId_Topmost);
    showOverlay(line);
    for (const gp_Pnt& end : {span->from, span->to}) {
        Handle(AIS_Shape) dot = new AIS_Shape(BRepBuilderAPI_MakeVertex(end));
        dot->Attributes()->SetPointAspect(new Prs3d_PointAspect(Aspect_TOM_BALL, accent, style::kMarkerSmall));
        dot->SetZLayer(Graphic3d_ZLayerId_Topmost);
        showOverlay(dot);
    }
}

void MeasurePanel::clearOverlay()
{
    for (const Handle(AIS_InteractiveObject)& object : m_overlay) {
        m_view->aisContext()->Remove(object, false);
    }
    m_overlay.clear();
}

void MeasurePanel::showOverlay(const Handle(AIS_InteractiveObject)& object)
{
    m_view->aisContext()->Display(object, AIS_Shaded, -1, false);
    m_overlay.push_back(object);
}

} // namespace kalve137::app
