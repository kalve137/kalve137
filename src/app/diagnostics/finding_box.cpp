// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/diagnostics/finding_box.h"

#include "app/theme/theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

namespace kalve137::app {

namespace {

constexpr std::array kKinds{FindingKind::Polish, FindingKind::Bug, FindingKind::Gap};

QString kindLabel(FindingKind kind)
{
    switch (kind) {
    case FindingKind::Polish:
        return QDialog::tr("&Polish");
    case FindingKind::Bug:
        return QDialog::tr("&Bug");
    case FindingKind::Gap:
        return QDialog::tr("&Gap");
    }
    return {};
}

} // namespace

FindingBox::FindingBox(bool includeDesign, QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("Capture Finding"));
    auto* layout = new QVBoxLayout(this);

    auto* kinds = new QHBoxLayout;
    for (std::size_t i = 0; i < kKinds.size(); ++i) {
        m_kinds[i] = new QRadioButton(kindLabel(kKinds[i]), this);
        kinds->addWidget(m_kinds[i]);
    }
    m_kinds.front()->setChecked(true);
    kinds->addStretch(1);
    layout->addLayout(kinds);

    m_text = new QLineEdit(this);
    m_text->setPlaceholderText(tr("What did you notice?"));
    m_text->installEventFilter(this);
    layout->addWidget(m_text);

    m_referenceStatus = new QLabel(tr("Paste an image with %1 to add a reference")
                                       .arg(QKeySequence(QKeySequence::Paste).toString(QKeySequence::NativeText)),
                                   this);
    m_referenceStatus->setObjectName("panelHint");
    layout->addWidget(m_referenceStatus);

    m_design = new QCheckBox(tr("Include a copy of the design"), this);
    m_design->setChecked(includeDesign);
    layout->addWidget(m_design);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    QPushButton* save = buttons->addButton(tr("Save"), QDialogButtonBox::AcceptRole);
    save->setObjectName("primaryButton");
    save->setDefault(true);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    installEventFilter(this);
    resize(theme::onScreen(*this, {theme::kWidthRegular, sizeHint().height()}));
    m_text->setFocus();
}

FindingNote FindingBox::note() const
{
    FindingNote note;
    for (std::size_t i = 0; i < kKinds.size(); ++i) {
        if (m_kinds[i]->isChecked()) {
            note.kind = kKinds[i];
        }
    }
    note.text = m_text->text();
    note.reference = m_reference;
    note.includeDesign = m_design->isChecked();
    return note;
}

bool FindingBox::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == this && event->type() == QEvent::Paint && !m_painted) {
        m_painted = true;
        emit firstPainted();
    }
    const bool isKey = event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride;
    if (isKey && static_cast<QKeyEvent*>(event)->matches(QKeySequence::Paste)) {
        const QMimeData* mime = QApplication::clipboard()->mimeData();
        if (mime != nullptr && mime->hasImage()) {
            if (event->type() == QEvent::KeyPress) {
                pasteReference();
            }
            event->accept();
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void FindingBox::pasteReference()
{
    const QImage image = QApplication::clipboard()->image();
    if (image.isNull()) {
        return;
    }
    m_reference = image;
    m_referenceStatus->setText(tr("Reference image added, %1 by %2").arg(image.width()).arg(image.height()));
}

} // namespace kalve137::app
