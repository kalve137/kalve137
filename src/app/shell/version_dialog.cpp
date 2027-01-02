// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/shell/version_dialog.h"

#include "app/session/paths.h"
#include "app/theme/theme.h"

#include "core/history.h"
#include "core/serialization.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <exception>
#include <iterator>
#include <vector>

namespace kalve137::app {

namespace {

constexpr int kDialogWidth = theme::kWidthRegular;
constexpr int kDialogHeight = 360;

ListedVersion describe(const core::Version& version)
{
    const QString when = QLocale().toString(QFileInfo(toQString(version.path)).lastModified(), QLocale::ShortFormat);
    ListedVersion listed{.file = version.path};
    QString features;
    try {
        const std::size_t count = core::peekDesign(version.path).features;
        features = count == 1 ? QDialog::tr("1 feature") : QDialog::tr("%1 features").arg(count);
        listed.readable = true;
    } catch (const std::exception&) {
        features = QDialog::tr("unreadable");
    }
    listed.text = QDialog::tr("Version %1    %2    %3").arg(version.number).arg(when, features);
    return listed;
}

std::optional<std::filesystem::path> choose(QWidget* parent, const std::vector<ListedVersion>& versions,
                                            const QString& title, const QString& introduction, const QString& action)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.resize(theme::onScreen(dialog, {kDialogWidth, kDialogHeight}));
    auto* layout = new QVBoxLayout(&dialog);
    auto* intro = new QLabel(introduction, &dialog);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* list = new QListWidget(&dialog);
    layout->addWidget(list);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    auto* accept = new QPushButton(action, buttons);
    accept->setObjectName("primaryButton");
    buttons->addButton(accept, QDialogButtonBox::AcceptRole);
    layout->addWidget(buttons);

    for (const ListedVersion& version : versions) {
        list->addItem(version.text);
    }
    list->setHidden(versions.empty());
    accept->setEnabled(!versions.empty());
    const auto readable = std::ranges::find(versions, true, &ListedVersion::readable);
    list->setCurrentRow(readable == versions.end() ? 0 : static_cast<int>(readable - versions.begin()));
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);

    if (dialog.exec() != QDialog::Accepted || list->currentRow() < 0) {
        return std::nullopt;
    }
    return versions[static_cast<std::size_t>(list->currentRow())].file;
}

} // namespace

std::vector<ListedVersion> listVersions(const std::filesystem::path& design)
{
    std::vector<ListedVersion> listed;
    std::ranges::transform(core::versions(design), std::back_inserter(listed), describe);
    return listed;
}

std::optional<std::filesystem::path> chooseVersion(QWidget* parent, const std::filesystem::path& design)
{
    const std::vector<ListedVersion> versions = listVersions(design);
    return choose(parent, versions, QDialog::tr("Version History"),
                  versions.empty()
                      ? QDialog::tr("No earlier versions yet. Each save keeps the one before it here.")
                      : QDialog::tr("Each save keeps the one before it. Restoring replaces the design with "
                                    "the version and can be undone."),
                  QDialog::tr("Restore"));
}

std::optional<std::filesystem::path> offerVersions(QWidget* parent, const QString& design,
                                                   const std::vector<ListedVersion>& versions, const QString& title,
                                                   const QString& failure)
{
    return choose(parent, versions, title,
                  QDialog::tr("%1.\n\nKalve 137 kept these earlier versions of %2. The one you open is a copy and "
                              "Save asks where to put it.")
                      .arg(failure, design),
                  QDialog::tr("Open"));
}

} // namespace kalve137::app
