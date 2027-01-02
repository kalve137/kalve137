// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/shell/file_prompts.h"

#include "app/session/paths.h"
#include "app/shell/modal_scrim.h"

#include "log/log.h"

#include <QDir>
#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>

#include <system_error>

namespace kalve137::app {

namespace {

const char* const kLastFolderKey = "lastFolder";

bool confirmReplace(QWidget* parent, const QString& title, const std::filesystem::path& file)
{
    QMessageBox box(QMessageBox::Question, title,
                    QDialog::tr("%1 already exists. Replace it?").arg(toQString(file.filename())), QMessageBox::Cancel,
                    parent);
    const QPushButton* replace = box.addButton(QDialog::tr("Replace"), QMessageBox::AcceptRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    return box.clickedButton() == replace;
}

} // namespace

QString defaultFolder()
{
    QString last = QSettings().value(kLastFolderKey).toString();
    if (!last.isEmpty() && QDir(last).exists()) {
        return last;
    }
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
}

void rememberFolder(const std::filesystem::path& folder)
{
    QSettings().setValue(kLastFolderKey, toQString(folder));
}

void reportFailure(QWidget* parent, const QString& title, const QString& message)
{
    K137_ERROR(Io, "{}: {}", title.toStdString(), message.toStdString());
    QMessageBox::critical(parent, title, message);
}

void reportFailure(QWidget* parent, const QString& title, const std::exception& error)
{
    reportFailure(parent, title, QString::fromUtf8(error.what()));
}

std::filesystem::path askSavePath(QWidget* parent, const QString& title, QString suggested, const QString& filter,
                                  const std::function<std::filesystem::path(std::filesystem::path)>& withEnding)
{
    while (true) {
        const QString file =
            dimmed(parent, [&] { return QFileDialog::getSaveFileName(parent, title, suggested, filter); });
        if (file.isEmpty()) {
            return {};
        }
        const std::filesystem::path typed = toPath(file);
        std::filesystem::path path = withEnding(typed);
        std::error_code error;
        if (path == typed || !std::filesystem::exists(path, error) || confirmReplace(parent, title, path)) {
            rememberFolder(path.parent_path());
            return path;
        }
        suggested = toQString(path);
    }
}

} // namespace kalve137::app
