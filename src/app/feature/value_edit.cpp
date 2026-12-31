// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/feature/value_edit.h"

#include "app/theme/theme.h"

#include <QFocusEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QStyle>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>

namespace kalve137::app {

namespace {

constexpr int kRefusedDecimals = 6;
constexpr int kTypingPauseMs = 150;

} // namespace

QString formatValue(double value, core::Quantity quantity, int decimals)
{
    QString text = QString::number(value, 'f', decimals);
    if (text.contains('.')) {
        while (text.endsWith('0')) {
            text.chop(1);
        }
        if (text.endsWith('.')) {
            text.chop(1);
        }
    }
    if (text == QStringLiteral("-0")) {
        text = QStringLiteral("0");
    }
    switch (quantity) {
    case core::Quantity::Length:
        return text + QStringLiteral(" mm");
    case core::Quantity::Angle:
        return text + QString::fromUtf8("\u00B0");
    case core::Quantity::Count:
        return text;
    }
    return text;
}

std::optional<double> parseValue(const QString& text, core::Quantity quantity)
{
    const QByteArray utf8 = text.trimmed().toUtf8();
    return core::evaluate(std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())), quantity);
}

core::ExpressionError outOfRange(double value, core::Quantity quantity, const QString& hint)
{
    return {"range",
            ValueEdit::tr("%1 is out of range").arg(formatValue(value, quantity, kRefusedDecimals)).toStdString(),
            hint.toStdString()};
}

ValueEdit::ValueEdit(core::Quantity quantity, double value, QWidget* parent)
    : QLineEdit(parent), m_quantity(quantity), m_value(value), m_committed(value), m_pause(new QTimer(this))
{
    m_pause->setSingleShot(true);
    m_pause->setInterval(kTypingPauseMs);
    connect(m_pause, &QTimer::timeout, this, &ValueEdit::previewTyped);
    setObjectName("valueEdit");
    setToolTip(tr("Type a value or an expression, such as 30/2 or 1in"));
    showValue();
    connect(this, &QLineEdit::editingFinished, this, [this] {
        if (!commit()) {
            showText();
        }
    });
    connect(this, &QLineEdit::textEdited, this, [this] {
        if (m_error != nullptr) {
            m_error->dismiss();
        }
        setInvalid(entered().error.has_value());
        m_pause->start();
    });
}

bool ValueEdit::isPreviewWaiting() const
{
    return m_pause->isActive();
}

void ValueEdit::previewTyped()
{
    m_pause->stop();
    const TypedValue typed = entered();
    const double value = valueOf(typed);
    if (!typed.error && whole(value) && allows(value)) {
        preview(value, turnsAround(typed));
    }
}

void ValueEdit::acceptNames(ParameterSource source)
{
    m_source = std::move(source);
    if (m_completer == nullptr) {
        m_completer = new NameCompleter(this, [this] { return m_source(); });
    }
}

void ValueEdit::setExpression(const QString& canonical)
{
    m_expression = canonical;
    showValue();
}

void ValueEdit::setValue(double value)
{
    const double clamped = std::clamp(value, m_range.minimum, m_range.maximum);
    if (const TypedValue typed = entered(); hasFocus() && !typed.error && typed.value == clamped) {
        m_value = clamped;
        return;
    }
    m_turned = false;
    const bool unchanged = clamped == m_value && clamped == m_committed;
    if (clamped != m_value) {
        dropExpression();
    }
    m_value = clamped;
    m_committed = clamped;
    if (unchanged) {
        if (!hasFocus()) {
            showText();
        }
    } else {
        showValue();
    }
}

void ValueEdit::replaceValue(double value)
{
    dropExpression();
    setValue(value);
}

void ValueEdit::chooseValue(double value)
{
    if (!allows(value)) {
        setText(formatValue(value, m_quantity, kRefusedDecimals));
        setModified(true);
        commit();
        return;
    }
    m_value = value;
    m_committed = value;
    dropExpression();
    showValue();
    selectAll();
    emit valueChanged(m_value);
}

void ValueEdit::dropExpression()
{
    if (m_expression.isEmpty()) {
        return;
    }
    m_expression.clear();
    emit expressionChanged(m_expression);
}

void ValueEdit::setRange(const ValueRange& range)
{
    if (range == m_range) {
        return;
    }
    m_range = range;
    setValue(m_value);
}

void ValueEdit::setDecimals(int decimals)
{
    m_decimals = decimals;
    showValue();
}

void ValueEdit::keyPressEvent(QKeyEvent* event)
{
    switch (event->key()) {
    case Qt::Key_Up:
        step(1);
        return;
    case Qt::Key_Down:
        step(-1);
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (m_completer != nullptr && m_completer->justCompleted()) {
            return;
        }
        if (commit()) {
            selectAll();
            emit accepted();
        }
        return;
    default:
        QLineEdit::keyPressEvent(event);
    }
}

void ValueEdit::wheelEvent(QWheelEvent* event)
{
    if (!hasFocus()) {
        event->ignore();
        return;
    }
    const int steps = event->angleDelta().y() / 120;
    if (steps != 0) {
        step(steps);
    }
    event->accept();
}

void ValueEdit::focusInEvent(QFocusEvent* event)
{
    QLineEdit::focusInEvent(event);
    if (!m_expression.isEmpty()) {
        showValue();
    }
    QTimer::singleShot(0, this, &QLineEdit::selectAll);
}

void ValueEdit::focusOutEvent(QFocusEvent* event)
{
    QLineEdit::focusOutEvent(event);
    if (m_completer != nullptr) {
        m_completer->hide();
    }
    if (event->reason() != Qt::PopupFocusReason) {
        showText();
    }
}

void ValueEdit::resizeEvent(QResizeEvent* event)
{
    QLineEdit::resizeEvent(event);
    showMark();
}

TypedValue ValueEdit::entered() const
{
    if (!isModified()) {
        return {.value = m_committed, .canonical = m_expression.toStdString(), .error = {}};
    }
    return readTyped(text(), m_quantity, m_source);
}

bool ValueEdit::turnsAround(const TypedValue& typed) const
{
    return m_minusTurnsAround && typed.canonical.empty() && typed.value < 0.0;
}

double ValueEdit::valueOf(const TypedValue& typed) const
{
    return turnsAround(typed) ? -typed.value : typed.value;
}

bool ValueEdit::allows(double value) const
{
    return value >= m_range.minimum && value <= m_range.maximum && std::abs(value) >= m_range.smallest;
}

void ValueEdit::preview(double value, bool turned)
{
    const bool changed = value != m_value;
    m_value = value;
    if (std::exchange(m_turned, turned) != turned) {
        emit turnedAround();
    }
    if (changed) {
        emit valueChanged(m_value);
    }
}

bool ValueEdit::commit()
{
    m_pause->stop();
    if (m_completer != nullptr) {
        m_completer->hide();
    }
    if (!isModified()) {
        showValue();
        return true;
    }
    const TypedValue typed = entered();
    std::optional<core::ExpressionError> error = typed.error;
    if (!error && !whole(typed.value)) {
        error = core::ExpressionError{
            "range",
            tr("%1 is not a whole number").arg(formatValue(typed.value, m_quantity, kRefusedDecimals)).toStdString(),
            tr("Use a whole number from %1 to %2")
                .arg(formatValue(m_range.minimum, m_quantity, 0), formatValue(m_range.maximum, m_quantity, 0))
                .toStdString()};
    }
    const double value = valueOf(typed);
    if (!error && !allows(value)) {
        const QString hint =
            m_range.smallest > 0.0 ? tr("Use a value from %1 to %2 other than 0") : tr("Use a value from %1 to %2");
        error = outOfRange(typed.value, m_quantity,
                           hint.arg(formatValue(m_range.minimum, m_quantity, m_decimals),
                                    formatValue(m_range.maximum, m_quantity, m_decimals)));
    }
    if (error) {
        setInvalid(true);
        if (m_error == nullptr) {
            m_error = new FieldError(this);
        }
        m_error->showError(*error);
        preview(m_committed, false);
        return false;
    }
    preview(value, turnsAround(typed));
    m_turned = false;
    const QString expression = QString::fromStdString(typed.canonical);
    const bool rewritten = expression != m_expression;
    m_committed = value;
    m_expression = expression;
    showValue();
    if (rewritten) {
        emit expressionChanged(m_expression);
    }
    emit textCommitted(m_value);
    return true;
}

void ValueEdit::showValue()
{
    showText();
    if (m_error != nullptr) {
        m_error->dismiss();
    }
}

void ValueEdit::showText()
{
    const bool driven = !m_expression.isEmpty();
    setText(driven && hasFocus() ? m_expression : formatValue(m_value, m_quantity, m_decimals));
    setInvalid(false);
    showMark();
}

void ValueEdit::showMark()
{
    const bool shown = !m_expression.isEmpty() && !hasFocus();
    if (shown && m_mark == nullptr) {
        m_mark = new QLabel(QStringLiteral("fx"), this);
        m_mark->setObjectName("fxMark");
    }
    if (m_mark == nullptr) {
        return;
    }
    m_mark->setVisible(shown);
    if (shown) {
        m_mark->adjustSize();
        m_mark->move(theme::kSpaceS, (height() - m_mark->height()) / 2);
    }
    setTextMargins(shown ? m_mark->width() + theme::kSpaceS : 0, 0, 0, 0);
}

bool ValueEdit::whole(double value) const
{
    return m_quantity != core::Quantity::Count || value == std::round(value);
}

void ValueEdit::setInvalid(bool invalid)
{
    if (property("invalid").toBool() == invalid) {
        return;
    }
    setProperty("invalid", invalid);
    style()->unpolish(this);
    style()->polish(this);
}

void ValueEdit::step(int steps)
{
    if (const TypedValue typed = entered(); !typed.error) {
        m_value = valueOf(typed);
    }
    double value = m_value + steps * m_step;
    if (std::abs(value) < m_range.smallest) {
        value += std::copysign(m_step, steps);
    }
    m_value = std::clamp(value, m_range.minimum, m_range.maximum);
    m_committed = m_value;
    m_turned = false;
    dropExpression();
    showValue();
    selectAll();
    emit valueChanged(m_value);
}

void previewFocusedValue(const QWidget& window)
{
    if (auto* focused = qobject_cast<ValueEdit*>(window.focusWidget()); focused && focused->isPreviewWaiting()) {
        focused->previewTyped();
    }
}

bool commitFocusedValue(const QWidget& window)
{
    auto* focused = qobject_cast<ValueEdit*>(window.focusWidget());
    return focused == nullptr || focused->commit();
}

} // namespace kalve137::app
