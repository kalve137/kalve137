// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/feature/feature_panel.h"

#include "app/feature/feature_panel_detail.h"
#include "app/feature/value_edit.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QMetaObject>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <variant>

namespace kalve137::app {

using feature_panel_detail::kMaxLength;
using feature_panel_detail::kMinLength;
using feature_panel_detail::makeLengthBox;

namespace {

bool sketchesOnFace(const core::Document& document, core::FeatureId sketch)
{
    const core::Feature* feature = document.find(sketch);
    const auto* data = feature != nullptr ? std::get_if<core::SketchFeature>(&feature->data) : nullptr;
    return data != nullptr && data->face.has_value();
}

bool goesBothWaysAlike(const core::ExtrudeFeature& extrude)
{
    return extrude.extent == core::ExtrudeExtent::Symmetric ||
           (extrude.extent == core::ExtrudeExtent::TwoSides && extrude.end == core::ExtrudeEnd::All);
}

} // namespace

ValueEdit* feature_panel_detail::makeLengthBox(double value, double minimum, QWidget* parent)
{
    auto* box = new ValueEdit(core::Quantity::Length, value, parent);
    box->setRange({.minimum = minimum, .maximum = kMaxLength});
    return box;
}

ValueEdit* feature_panel_detail::makeAngleBox(double value, double minimum, double maximum, QWidget* parent)
{
    auto* box = new ValueEdit(core::Quantity::Angle, value, parent);
    box->setRange({.minimum = minimum, .maximum = maximum});
    box->setDecimals(2);
    box->setStep(15.0);
    return box;
}

namespace {

constexpr double kMaxTaper = 89.0;

} // namespace

using feature_panel_detail::titleOf;

QComboBox* FeaturePanel::makeOperationBox(core::Operation op)
{
    m_operation = new QComboBox(m_form);
    m_operation->addItems({tr("New Body"), tr("Join"), tr("Cut"), tr("Intersect")});
    m_operation->setCurrentIndex(static_cast<int>(op));
    const auto choose = [this] { m_operationChosen = true; };
    connect(m_operation, &QComboBox::activated, this, choose);
    connect(m_operation, &QComboBox::currentIndexChanged, this, choose);
    return m_operation;
}

void FeaturePanel::buildForm()
{
    delete m_form;
    m_form = new QWidget(this);
    m_layout->insertWidget(0, m_form);
    auto* layout = new QVBoxLayout(m_form);
    layout->setContentsMargins(0, 0, 0, 0);

    auto* title = new QLabel(m_editing != 0 ? tr("Edit %1").arg(titleOf(*m_data)) : titleOf(*m_data), m_form);
    title->setObjectName("panelTitle");
    layout->addWidget(title);

    m_selection = new QLabel(m_form);
    m_selection->setWordWrap(true);
    layout->addWidget(m_selection);

    m_itemsArea = new QScrollArea(m_form);
    m_itemsArea->setObjectName("selectionItems");
    m_itemsArea->setFrameShape(QFrame::NoFrame);
    m_itemsArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_itemsArea->setWidgetResizable(true);
    m_items = new QWidget(m_itemsArea);
    m_itemsLayout = new QVBoxLayout(m_items);
    m_itemsLayout->setContentsMargins(0, 0, 0, 0);
    m_itemsLayout->setSpacing(0);
    m_itemsArea->setWidget(m_items);
    m_itemsArea->hide();
    layout->addWidget(m_itemsArea);

    auto* fields = new QFormLayout();
    layout->addLayout(fields);
    const auto changed = [this] { updatePreview(); };
    const auto addTangentChain = [&] {
        auto* chain = new QCheckBox(tr("Tangent chain"), m_form);
        chain->setChecked(m_tangentChain);
        chain->setToolTip(tr("Clicking an edge also picks edges that run smoothly on from it"));
        fields->addRow(QString(), chain);
        connect(chain, &QCheckBox::toggled, this, [this](bool on) { m_tangentChain = on; });
    };

    std::visit(core::Overloaded{
                   [](core::SketchFeature&) {},
                   [&](core::ExtrudeFeature& f) {
                       auto* distance = makeLengthBox(std::abs(f.distance), kMinLength, m_form);
                       auto* extent = new QComboBox(m_form);
                       extent->addItems({tr("One side"), tr("Symmetric"), tr("Two sides")});
                       extent->setCurrentIndex(static_cast<int>(f.extent));
                       auto* second = makeLengthBox(f.secondDistance, kMinLength, m_form);
                       auto* flip = new QPushButton(tr("Flip"), m_form);
                       flip->setCheckable(true);
                       flip->setChecked(f.distance < 0.0);
                       auto* operation = makeOperationBox(f.operation);
                       auto* end = new QComboBox(m_form);
                       end->addItems({tr("Distance"), tr("To object"), tr("All")});
                       end->setCurrentIndex(static_cast<int>(f.end));
                       m_target = new QPushButton(extrudeTargetName(f), m_form);
                       m_target->setToolTip(tr("Click, then pick flat face or construction plane to stop at"));
                       auto* taper = feature_panel_detail::makeAngleBox(f.taperDegrees, -kMaxTaper, kMaxTaper, m_form);
                       taper->setStep(1.0);
                       distance->setMinusTurnsAround();
                       bindField(distance, "distance");
                       bindField(second, "second_distance");
                       bindField(taper, "taper");
                       m_distance = distance;
                       m_secondDistance = second;
                       m_flip = flip;
                       fields->addRow(tr("Extent"), extent);
                       fields->addRow(tr("End"), end);
                       fields->addRow(tr("Distance"), distance);
                       fields->addRow(tr("Second side"), second);
                       fields->addRow(tr("Up to"), m_target);
                       fields->addRow(tr("Direction"), flip);
                       fields->addRow(tr("Taper"), taper);
                       fields->addRow(tr("Operation"), operation);
                       const auto showRows = [fields, extent, distance, second, flip](const core::ExtrudeFeature& shown,
                                                                                      QPushButton* target) {
                           const bool toObject = shown.end == core::ExtrudeEnd::ToObject;
                           const bool byDistance = shown.end == core::ExtrudeEnd::Distance;
                           fields->setRowVisible(extent, !toObject);
                           fields->setRowVisible(distance, byDistance);
                           fields->setRowVisible(second, byDistance && shown.extent == core::ExtrudeExtent::TwoSides);
                           fields->setRowVisible(target, toObject);
                           fields->setRowVisible(flip, !toObject && !goesBothWaysAlike(shown));
                       };
                       showRows(f, m_target);
                       const auto apply = [this, distance, extent, end, second, flip, taper, operation, showRows,
                                           changed, openedFlipped = f.distance < 0.0] {
                           auto& data = std::get<core::ExtrudeFeature>(*m_data);
                           data.extent = static_cast<core::ExtrudeExtent>(extent->currentIndex());
                           data.secondDistance = second->value();
                           data.operation = static_cast<core::Operation>(operation->currentIndex());
                           data.taperDegrees = taper->value();
                           const auto chosen = static_cast<core::ExtrudeEnd>(end->currentIndex());
                           if (chosen != data.end) {
                               data.end = chosen;
                               setPickingTarget(chosen == core::ExtrudeEnd::ToObject && !data.toFace &&
                                                data.toPlane == 0);
                           }
                           const bool keepsCaps = m_editing != 0 && goesBothWaysAlike(data);
                           const bool flipped = keepsCaps ? openedFlipped : flip->isChecked();
                           data.distance = distance->value() * (flipped ? -1.0 : 1.0);
                           showRows(data, m_target);
                           changed();
                       };
                       connect(distance, &ValueEdit::valueChanged, this, apply);
                       connect(distance, &ValueEdit::turnedAround, flip, [extent, flip] {
                           if (extent->currentIndex() != static_cast<int>(core::ExtrudeExtent::Symmetric)) {
                               flip->toggle();
                           }
                       });
                       connect(distance, &ValueEdit::accepted, this, &FeaturePanel::accept);
                       connect(second, &ValueEdit::valueChanged, this, apply);
                       connect(second, &ValueEdit::accepted, this, &FeaturePanel::accept);
                       connect(taper, &ValueEdit::valueChanged, this, apply);
                       connect(taper, &ValueEdit::accepted, this, &FeaturePanel::accept);
                       connect(extent, &QComboBox::currentIndexChanged, this, apply);
                       connect(end, &QComboBox::currentIndexChanged, this, apply);
                       connect(m_target, &QPushButton::clicked, this, [this] {
                           setPickingTarget(true);
                           updatePreview();
                       });
                       connect(flip, &QPushButton::toggled, this, [operation](bool flipped) {
                           const auto join = static_cast<int>(core::Operation::Join);
                           const auto cut = static_cast<int>(core::Operation::Cut);
                           if (flipped && operation->currentIndex() == join) {
                               operation->setCurrentIndex(cut);
                           } else if (!flipped && operation->currentIndex() == cut) {
                               operation->setCurrentIndex(join);
                           }
                       });
                       connect(flip, &QPushButton::toggled, this, apply);
                       connect(operation, &QComboBox::currentIndexChanged, this, [this, flip](int index) {
                           if (!sketchesOnFace(m_base, std::get<core::ExtrudeFeature>(*m_data).profiles.sketch)) {
                               return;
                           }
                           const auto chosen = static_cast<core::Operation>(index);
                           const QSignalBlocker blocker(flip);
                           flip->setChecked(chosen == core::Operation::Cut || chosen == core::Operation::Intersect);
                       });
                       connect(operation, &QComboBox::currentIndexChanged, this, apply);
                   },
                   [&](core::RevolveFeature& f) {
                       m_axis = new QComboBox(m_form);
                       m_axis->addItems(
                           {tr("Sketch line"), tr("X axis"), tr("Y axis"), tr("Z axis"), tr("Construction axis")});
                       m_axis->setCurrentIndex(static_cast<int>(f.axis.kind));
                       auto* angle = new ValueEdit(core::Quantity::Angle, f.angleDegrees, m_form);
                       angle->setRange({.minimum = 0.1, .maximum = 360.0});
                       angle->setDecimals(2);
                       angle->setStep(15.0);
                       bindField(angle, "angle");
                       auto* operation = makeOperationBox(f.operation);
                       fields->addRow(tr("Axis"), m_axis);
                       fields->addRow(tr("Angle"), angle);
                       fields->addRow(tr("Operation"), operation);
                       connect(m_axis, &QComboBox::currentIndexChanged, this, [this, changed](int index) {
                           auto& data = std::get<core::RevolveFeature>(*m_data);
                           const auto kind = static_cast<core::AxisKind>(index);
                           if (kind == core::AxisKind::SketchLine || kind == core::AxisKind::Construction) {
                               if (data.axis.kind != kind) {
                                   emit message(kind == core::AxisKind::SketchLine
                                                    ? tr("Click a sketch line to use as the axis")
                                                    : tr("Click a construction axis in the view"));
                               }
                               return;
                           }
                           data.axis = {kind, 0, 0};
                           changed();
                       });
                       connect(angle, &ValueEdit::valueChanged, this, [this, changed](double value) {
                           std::get<core::RevolveFeature>(*m_data).angleDegrees = value;
                           changed();
                       });
                       connect(angle, &ValueEdit::accepted, this, &FeaturePanel::accept);
                       connect(operation, &QComboBox::currentIndexChanged, this, [this, changed](int index) {
                           std::get<core::RevolveFeature>(*m_data).operation = static_cast<core::Operation>(index);
                           changed();
                       });
                   },
                   [&](core::FilletFeature& f) {
                       const core::FilletSet& active = activeSet(f);
                       auto* set = new QComboBox(m_form);
                       for (std::size_t i = 0; i < f.sets.size(); ++i) {
                           set->addItem(tr("Set %1").arg(i + 1));
                       }
                       set->setCurrentIndex(static_cast<int>(m_filletSet));
                       auto* add = new QPushButton(tr("Add set"), m_form);
                       add->setToolTip(tr("Starts a new set of edges with its own radius"));
                       m_size = makeLengthBox(active.radius, kMinLength, m_form);
                       bindField(m_size, "sets." + std::to_string(m_filletSet) + ".radius");
                       auto* clear = new QPushButton(tr("Clear edges"), m_form);
                       fields->addRow(tr("Set"), set);
                       fields->setRowVisible(set, f.sets.size() > 1);
                       fields->addRow(tr("Radius"), m_size);
                       addTangentChain();
                       fields->addRow(QString(), clear);
                       fields->addRow(QString(), add);
                       const auto rebuild = [this] {
                           QMetaObject::invokeMethod(
                               this,
                               [this] {
                                   buildForm();
                                   updatePreview();
                               },
                               Qt::QueuedConnection);
                       };
                       connect(set, &QComboBox::currentIndexChanged, this, [this, rebuild](int index) {
                           m_filletSet = static_cast<std::size_t>(std::max(index, 0));
                           rebuild();
                       });
                       connect(add, &QPushButton::clicked, this, [this, rebuild] {
                           auto& data = std::get<core::FilletFeature>(*m_data);
                           data.sets.push_back({{}, activeSet(data).radius});
                           m_filletSet = data.sets.size() - 1;
                           rebuild();
                       });
                       connect(m_size, &ValueEdit::valueChanged, this, [this, changed](double value) {
                           activeSet(std::get<core::FilletFeature>(*m_data)).radius = value;
                           changed();
                       });
                       connect(m_size, &ValueEdit::accepted, this, &FeaturePanel::accept);
                       connect(clear, &QPushButton::clicked, this, [this, changed] {
                           activeSet(std::get<core::FilletFeature>(*m_data)).edges.clear();
                           changed();
                       });
                   },
                   [&](core::ChamferFeature& f) {
                       m_size = makeLengthBox(f.distance, kMinLength, m_form);
                       bindField(m_size, "distance");
                       auto* clear = new QPushButton(tr("Clear edges"), m_form);
                       fields->addRow(tr("Distance"), m_size);
                       addTangentChain();
                       fields->addRow(QString(), clear);
                       connect(m_size, &ValueEdit::valueChanged, this, [this, changed](double value) {
                           std::get<core::ChamferFeature>(*m_data).distance = value;
                           changed();
                       });
                       connect(m_size, &ValueEdit::accepted, this, &FeaturePanel::accept);
                       connect(clear, &QPushButton::clicked, this, [this, changed] {
                           std::get<core::ChamferFeature>(*m_data).edges.clear();
                           changed();
                       });
                   },
                   [&](core::ShellFeature& f) {
                       m_size = makeLengthBox(f.thickness, kMinLength, m_form);
                       bindField(m_size, "thickness");
                       auto* direction = new QComboBox(m_form);
                       direction->addItems({tr("Inside"), tr("Outside")});
                       direction->setCurrentIndex(f.inside ? 0 : 1);
                       auto* clear = new QPushButton(tr("Clear faces"), m_form);
                       fields->addRow(tr("Thickness"), m_size);
                       fields->addRow(tr("Direction"), direction);
                       fields->addRow(QString(), clear);
                       connect(m_size, &ValueEdit::valueChanged, this, [this, changed](double value) {
                           std::get<core::ShellFeature>(*m_data).thickness = value;
                           changed();
                       });
                       connect(m_size, &ValueEdit::accepted, this, &FeaturePanel::accept);
                       connect(direction, &QComboBox::currentIndexChanged, this, [this, changed](int index) {
                           std::get<core::ShellFeature>(*m_data).inside = index == 0;
                           changed();
                       });
                       connect(clear, &QPushButton::clicked, this, [this, changed] {
                           std::get<core::ShellFeature>(*m_data).faces.clear();
                           changed();
                       });
                   },
                   [&](core::PatternFeature& f) {
                       auto* kind = new QComboBox(m_form);
                       kind->addItems({tr("Linear"), tr("Circular")});
                       kind->setCurrentIndex(static_cast<int>(f.kind));
                       auto* axis = new QComboBox(m_form);
                       m_axis = axis;
                       axis->addItems({tr("X axis"), tr("Y axis"), tr("Z axis"), tr("Construction axis")});
                       axis->setCurrentIndex(static_cast<int>(f.axis.kind) - 1);
                       auto* count = new ValueEdit(core::Quantity::Count, f.count, m_form);
                       count->setRange({.minimum = core::kMinPatternCount, .maximum = core::kMaxPatternCount});
                       count->setDecimals(0);
                       auto* spacing = makeLengthBox(f.spacing, -kMaxLength, m_form);
                       auto* angle = new ValueEdit(core::Quantity::Angle, f.angleDegrees, m_form);
                       angle->setRange({.minimum = 0.1, .maximum = 360.0});
                       angle->setDecimals(2);
                       angle->setStep(15.0);
                       bindField(count, "count");
                       bindField(spacing, "spacing");
                       bindField(angle, "angle");
                       fields->addRow(tr("Type"), kind);
                       fields->addRow(tr("Axis"), axis);
                       fields->addRow(tr("Count"), count);
                       fields->addRow(tr("Spacing"), spacing);
                       fields->addRow(tr("Angle"), angle);
                       const auto showRows = [fields, spacing, angle](core::PatternKind patternKind) {
                           fields->setRowVisible(spacing, patternKind == core::PatternKind::Linear);
                           fields->setRowVisible(angle, patternKind == core::PatternKind::Circular);
                       };
                       showRows(f.kind);
                       connect(kind, &QComboBox::currentIndexChanged, this, [this, changed, showRows](int index) {
                           auto& data = std::get<core::PatternFeature>(*m_data);
                           data.kind = static_cast<core::PatternKind>(index);
                           showRows(data.kind);
                           changed();
                       });
                       connect(axis, &QComboBox::currentIndexChanged, this, [this, changed](int index) {
                           auto& data = std::get<core::PatternFeature>(*m_data);
                           const auto kind = static_cast<core::AxisKind>(index + 1);
                           if (kind == core::AxisKind::Construction) {
                               if (data.axis.kind != kind) {
                                   emit message(tr("Click a construction axis in the view"));
                               }
                               return;
                           }
                           data.axis = {kind, 0, 0};
                           changed();
                       });
                       connect(count, &ValueEdit::valueChanged, this, [this, changed](double value) {
                           std::get<core::PatternFeature>(*m_data).count = static_cast<int>(std::lround(value));
                           changed();
                       });
                       connect(count, &ValueEdit::accepted, this, &FeaturePanel::accept);
                       connect(spacing, &ValueEdit::valueChanged, this, [this, changed](double value) {
                           std::get<core::PatternFeature>(*m_data).spacing = value;
                           changed();
                       });
                       connect(spacing, &ValueEdit::accepted, this, &FeaturePanel::accept);
                       connect(angle, &ValueEdit::valueChanged, this, [this, changed](double value) {
                           std::get<core::PatternFeature>(*m_data).angleDegrees = value;
                           changed();
                       });
                       connect(angle, &ValueEdit::accepted, this, &FeaturePanel::accept);
                   },
                   [](core::ImportFeature&) {},
                   [&](core::PlaneFeature& f) { buildPlaneForm(f, fields); },
                   [&](core::OffsetFaceFeature& f) { buildOffsetFaceForm(f, fields); },
                   [&](core::HoleFeature& f) { buildHoleForm(f, fields); },
                   [&](core::MoveFeature& f) { buildMoveForm(f, fields); },
                   [](core::AxisFeature&) {},
                   [](core::PointFeature&) {},
                   [&](core::AppearanceFeature& f) { buildAppearanceForm(f, fields); },
               },
               *m_data);

    m_hidden = new QLabel(m_form);
    m_hidden->setObjectName("panelHint");
    m_hidden->setWordWrap(true);
    m_hidden->hide();
    layout->addWidget(m_hidden);

    m_error = new QLabel(m_form);
    m_error->setObjectName("panelError");
    m_error->setWordWrap(true);
    layout->addWidget(m_error);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, m_form);
    m_ok = new QPushButton(tr("OK"), buttons);
    m_ok->setObjectName("primaryButton");
    m_ok->setFocusPolicy(Qt::TabFocus);
    buttons->addButton(m_ok, QDialogButtonBox::AcceptRole);
    connect(buttons, &QDialogButtonBox::accepted, this, &FeaturePanel::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &FeaturePanel::cancel);
    layout->addWidget(buttons);
}

} // namespace kalve137::app
