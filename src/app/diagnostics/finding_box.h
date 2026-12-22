// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/diagnostics/finding.h"

#include <QDialog>
#include <QImage>

#include <array>

class QCheckBox;
class QLabel;
class QLineEdit;
class QRadioButton;

namespace kalve137::app {

class FindingBox : public QDialog {
    Q_OBJECT

public:
    FindingBox(bool includeDesign, QWidget* parent);

    FindingNote note() const;

signals:
    void firstPainted();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void pasteReference();

    std::array<QRadioButton*, 3> m_kinds{};
    QLineEdit* m_text = nullptr;
    QCheckBox* m_design = nullptr;
    QLabel* m_referenceStatus = nullptr;
    QImage m_reference;
    bool m_painted = false;
};

} // namespace kalve137::app
