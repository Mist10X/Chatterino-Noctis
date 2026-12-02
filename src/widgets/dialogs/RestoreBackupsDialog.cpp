// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "widgets/dialogs/RestoreBackupsDialog.hpp"

#include "common/QLogging.hpp"
#include "util/Backup.hpp"
#include "util/FilesystemHelpers.hpp"
#include "util/FormatTime.hpp"
#include "util/WidgetHelpers.hpp"
#include "widgets/helper/ContentSizedScrollArea.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QString>
#include <QStringBuilder>
#include <QVBoxLayout>

#include <chrono>
#include <filesystem>

using namespace Qt::Literals::StringLiterals;

namespace {

void closeApp()
{
    _Exit(1);
}

}  // namespace

namespace chatterino {

RestoreBackupsDialog::RestoreBackupsDialog(backup::FileData fileData,
                                           const QString &prevError,
                                           QWidget *parent)
    : QDialog(parent,
              QFlags{

                  Qt::Dialog,
                  Qt::CustomizeWindowHint,

                  Qt::WindowTitleHint,

                  Qt::WindowMinimizeButtonHint,
              })
    , fileData(std::move(fileData))
    , backupCombo(new QComboBox)
    , showButton(uiText(u"Show"_s))
    , corruptedBackupsWarning(
          uiText(u"Some backups are damaged or otherwise unreadable."_s))
{
    this->setAttribute(Qt::WA_DeleteOnClose);
    this->setWindowTitle(uiText(u"Chatterino Noctis - Restore Backup of ") %
                         this->fileData.fileKind % '?');

    auto *layout = new QVBoxLayout(this);

    auto *description =
        new QLabel(uiText(u"Chatterino Noctis ") % this->fileData.fileKind.toLower() %
                   uiText(u" failed to load: ") % prevError % u"<p>" %
                   this->fileData.fileDescription %
                   uiText(u"<p>There are backups of this file.<br>Do you want to "
                   u"restore the selected backup?"));
    description->setWordWrap(true);
    auto *descriptionScroll = new ContentSizedScrollArea(this);
    descriptionScroll->setFrameShape(QFrame::NoFrame);
    descriptionScroll->setWidgetResizable(true);
    descriptionScroll->setWidget(description);
    layout->addWidget(descriptionScroll, 1);

    auto *hbox = new QHBoxLayout;
    hbox->addWidget(&this->backupCombo, 1);
    hbox->addWidget(&this->showButton);
    layout->addLayout(hbox);

    this->corruptedBackupsWarning.hide();
    this->corruptedBackupsWarning.setWordWrap(true);
    layout->addWidget(&this->corruptedBackupsWarning);

    layout->addSpacing(10);

    auto *buttons = new QDialogButtonBox;
    layout->addWidget(buttons);
    auto *restoreButton = buttons->addButton(QDialogButtonBox::Yes);
    restoreButton->setText(uiText(u"Restore Backup"_s));
    auto *ignoreBtn = buttons->addButton(QDialogButtonBox::No);

    ignoreBtn->setText(uiText(u"Ignore"_s));
    auto *abortBtn = buttons->addButton(QDialogButtonBox::Abort);

    QObject::connect(restoreButton, &QAbstractButton::clicked, this, [this] {
        auto selected = this->backupCombo.currentData();
        auto *data = get_if<backup::BackupFile>(&selected);
        if (!data)
        {
            return;
        }

        bool retry = true;
        while (retry)
        {
            retry = false;
            std::error_code ec;
            qCDebug(chatterinoSettings)
                << "Copying" << stdPathToQString(data->path) << "to"
                << stdPathToQString(data->dstPath);
            if (!std::filesystem::copy_file(
                    data->path, data->dstPath,
                    std::filesystem::copy_options::overwrite_existing, ec))
            {
                retry = QMessageBox::critical(
                            this, uiText("Failed to restore file"),
                            uiText(u"Failed to copy '%1' to '%2': %3"_s).arg(
                                stdPathToQString(data->path),
                                stdPathToQString(data->dstPath),
                                QString::fromStdString(ec.message())),
                            QMessageBox::Retry | QMessageBox::Ok) ==
                        QMessageBox::Retry;
            }
        }

        this->hasChosenAnything = true;
        this->accept();
    });
    QObject::connect(ignoreBtn, &QAbstractButton::clicked, this, [this] {
        auto res = QMessageBox::question(
            this, uiText(u"Chatterino Noctis - Discard Backup?"_s),
            uiText(u"Are you sure you want to discard the backup? Doing so will "_s
            "overwrite and discard any previous settings."));
        if (res == QMessageBox::Yes)
        {
            this->hasChosenAnything = true;
            this->reject();
        }
    });
    QObject::connect(abortBtn, &QAbstractButton::clicked, this, &closeApp);

    QObject::connect(&this->showButton, &QPushButton::clicked, this, [this] {
        auto selected = this->backupCombo.currentData();
        auto *data = get_if<backup::BackupFile>(&selected);
        if (!data)
        {
            return;
        }
        auto url = QUrl::fromLocalFile(stdPathToQString(data->path));
        QDesktopServices::openUrl(url);
    });

    this->refreshBackups();
    const auto *screen = parent ? parent->screen() : this->screen();
    if (screen)
    {
        this->ensurePolished();
        const auto margins = layout->contentsMargins();
        const auto frameWidth = this->frameSize().width() - this->width();
        const auto availableWidth = screen->availableGeometry().width() -
            margins.left() - margins.right() - frameWidth;
        if (buttons->minimumSizeHint().width() > availableWidth)
        {
            buttons->setOrientation(Qt::Vertical);
        }
    }
    widgets::fitWindowToContent(this, screen, QSize(460, 0));
}

void RestoreBackupsDialog::closeEvent(QCloseEvent *)
{
    if (!this->hasChosenAnything)
    {
        closeApp();
    }
}

void RestoreBackupsDialog::keyPressEvent(QKeyEvent *event)
{
    event->ignore();
}

void RestoreBackupsDialog::refreshBackups()
{
    this->backupCombo.clear();

    auto availableBackups = backup::findBackupsFor(this->fileData.directory,
                                                   this->fileData.fileName);
    auto dtf = QLocale::system().dateTimeFormat(QLocale::ShortFormat);
    auto now = QDateTime::currentDateTime();

    bool anyCorrupt = false;
    for (const auto &backup : availableBackups)
    {
        if (backup.state != backup::BackupState::Ok)
        {
            anyCorrupt = true;
            continue;
        }

        QString itemStr = stdPathToQString(backup.path.filename());
        itemStr += QStringLiteral(" (");
        itemStr += backup.lastModified.toString(dtf);
        auto timeDiff = std::chrono::duration_cast<std::chrono::seconds>(
            now - backup.lastModified);
        if (timeDiff.count() > 0)
        {
            itemStr += QStringLiteral(" - ");
            itemStr += formatTime(timeDiff);
            itemStr += QStringLiteral(" ago");
        }
        itemStr += ')';

        this->backupCombo.addItem(itemStr, QVariant::fromValue(backup));
    }

    this->corruptedBackupsWarning.setVisible(anyCorrupt);

    bool anyBackups = this->backupCombo.count() > 0;
    auto *okButton = this->dialogButtons.button(QDialogButtonBox::Ok);
    if (okButton)
    {
        okButton->setEnabled(anyBackups);
    }
    this->showButton.setEnabled(anyBackups);
}

}  // namespace chatterino
