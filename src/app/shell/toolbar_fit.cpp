// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/shell/toolbar_fit.h"

#include <QEvent>
#include <QLayout>
#include <QMainWindow>
#include <QMargins>
#include <QStyle>
#include <QToolBar>
#include <QToolButton>

#include <algorithm>
#include <utility>

namespace kalve137::app {

namespace {

constexpr int kCompactIconSize = 24;

} // namespace

ToolBarFit::ToolBarFit(QMainWindow* window, std::vector<QToolBar*> row)
    : QObject(window), m_window(window), m_row(std::move(row)), m_iconSize(m_row.front()->iconSize())
{
    window->installEventFilter(this);
    for (QToolBar* bar : m_row) {
        bar->installEventFilter(this);
        for (QToolButton* button : bar->findChildren<QToolButton*>(Qt::FindDirectChildrenOnly)) {
            if (button->toolButtonStyle() == Qt::ToolButtonTextUnderIcon && button->objectName() != "finishSketch") {
                m_labeled.emplace_back(button);
            }
        }
    }
}

bool ToolBarFit::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == (watched == m_window ? QEvent::Resize : QEvent::Show)) {
        fit();
    }
    return false;
}

void ToolBarFit::fit()
{
    if (!std::ranges::all_of(m_row, &QToolBar::isVisible)) {
        return;
    }
    if (!m_compact) {
        m_fullWidth = 0;
        for (const QToolBar* bar : m_row) {
            m_fullWidth += bar->sizeHint().width();
        }
    }
    setCompact(m_fullWidth > m_window->width());
}

void ToolBarFit::setCompact(bool compact)
{
    if (compact == m_compact) {
        return;
    }
    m_compact = compact;
    const QSize iconSize = compact ? QSize(kCompactIconSize, kCompactIconSize) : m_iconSize;
    for (const QPointer<QToolButton>& button : m_labeled) {
        if (button) {
            button->setIconSize(iconSize);
            button->setToolButtonStyle(compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextUnderIcon);
        }
    }
    for (QToolBar* bar : m_row) {
        bar->setIconSize(iconSize);
        bar->setProperty("compact", compact);
        bar->style()->unpolish(bar);
        bar->style()->polish(bar);
        for (QToolButton* button : bar->findChildren<QToolButton*>()) {
            button->style()->unpolish(button);
            button->style()->polish(button);
        }
    }
    int rowHeight = 0;
    for (const QToolBar* bar : m_row) {
        const QMargins margins = bar->layout()->contentsMargins();
        rowHeight = std::max(rowHeight, bar->sizeHint().height() - margins.top() - margins.bottom());
    }
    for (const QToolBar* bar : m_row) {
        bar->findChild<QToolButton*>("qt_toolbar_ext_button")->setMinimumHeight(rowHeight);
    }
}

} // namespace kalve137::app
