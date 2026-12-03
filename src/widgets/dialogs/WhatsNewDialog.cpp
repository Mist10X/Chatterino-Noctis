// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/dialogs/WhatsNewDialog.hpp"

#include "Application.hpp"
#include "common/Mist1XVersion.hpp"
#include "common/UiLanguage.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/network/PublicServerAccess.hpp"
#endif
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "util/WidgetHelpers.hpp"
#include "widgets/helper/ContentSizedScrollArea.hpp"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScreen>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVersionNumber>

#include <algorithm>

namespace chatterino {

namespace {

/// how many versions back the list goes at most
constexpr int MAX_VERSIONS = 3;

QString versionMarker()
{
    return QDir(getApp()->getPaths().miscDirectory).filePath("last-version");
}

struct Note {
    QString text;
    bool heading = false;
};

struct Section {
    QVersionNumber version;
    QList<Note> points;
};

/// "Chatterino Noctis 1.2.4" / "=====" / "- point" (continued on indented
/// lines), newest first.
QList<Section> readNotes()
{
    QFile file(QDir(QCoreApplication::applicationDirPath())
                   .filePath(QStringLiteral("Что нового.txt")));
    if (!file.open(QIODevice::ReadOnly))
    {
        return {};
    }
    static const QRegularExpression heading(
        QStringLiteral(R"(^(?:#{1,6}\s+)?Chatterino Noctis (\d+(?:\.\d+)+)\s*$)"));
    static const QRegularExpression subheading(
        QStringLiteral(R"(^#{2,6}\s+(.+)$)"));
    QList<Section> sections;
    for (const auto &raw : QString::fromUtf8(file.readAll()).split(u'\n'))
    {
        auto line = raw.trimmed();
        line.replace(QStringLiteral("Chatterino by Mist1X"),
                     QStringLiteral("Chatterino Noctis"));
        if (auto match = heading.match(line); match.hasMatch())
        {
            sections.append({QVersionNumber::fromString(match.captured(1)), {}});
        }
        else if (sections.isEmpty() || line.isEmpty() || line.startsWith(u'='))
        {
            continue;
        }
        else if (line.startsWith(QStringLiteral("- ")))
        {
            sections.last().points.append(Note{line.mid(2)});
        }
        else if (auto match = subheading.match(line); match.hasMatch())
        {
            sections.last().points.append(Note{match.captured(1), true});
        }
        else if (!sections.last().points.isEmpty() &&
                 !sections.last().points.last().heading)
        {
            sections.last().points.last().text += u' ' + line;
        }
    }
    return sections;
}

}  // namespace

void showWhatsNewDialog(QWidget *parent, const QString &sinceVersion)
{
    const auto current = QVersionNumber::fromString(MIST1X_VERSION);
    const auto since = QVersionNumber::fromString(sinceVersion);
    QList<Section> shown;
    for (const auto &section : readNotes())
    {
        const bool wanted = since.isNull() ? section.version == current
                                           : section.version > since &&
                                                 section.version <= current;
        if (wanted && !section.points.isEmpty() &&
            shown.size() < MAX_VERSIONS)
        {
            shown.append(section);
        }
    }
    if (shown.isEmpty())
    {
        return;
    }

    auto *dialog = new QDialog(parent);
    dialog->setObjectName(QStringLiteral("NoctisWhatsNew"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(uiText("What's new"));
    const auto scale = std::max(1.F, getSettings()->getClampedUiScale());
    auto *fonts = getApp()->getFonts();
    dialog->setFont(fonts->getFont(FontStyle::ChatMedium, scale));
    dialog->setStyleSheet(QStringLiteral(R"(
QDialog, QScrollArea, QWidget#notes { background: palette(window); }
QLabel { color: palette(window-text); }
QLabel#version, QLabel#bullet { color: palette(link); }
QLabel#muted { color: palette(placeholder-text); }
QPushButton { background: palette(button); border: 1px solid palette(mid); border-radius: 6px;
              padding: 5px 14px; color: palette(button-text); }
QPushButton:hover { background: palette(highlight); color: palette(highlighted-text); }
QPushButton#done, QPushButton:focus { border-color: palette(link); }
)"));

    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(24, 20, 24, 18);
    layout->setSpacing(6);
    auto *heading = new QLabel(
        uiText("Chatterino Noctis has been updated to %1")
            .arg(QStringLiteral(MIST1X_VERSION)));
    heading->setObjectName("heading");
    auto headingFont = fonts->getFont(FontStyle::ChatLarge, scale);
    headingFont.setWeight(QFont::DemiBold);
    heading->setFont(headingFont);
    heading->setWordWrap(true);
    layout->addWidget(heading);
    auto *intro = new QLabel(uiText("Here is what changed:"));
    intro->setObjectName("muted");
    layout->addWidget(intro);
    layout->addSpacing(6);

    auto *notes = new QWidget;
    notes->setObjectName("notes");
    auto *notesLayout = new QVBoxLayout(notes);
    notesLayout->setContentsMargins(0, 0, 8, 0);
    notesLayout->setSpacing(6);
    for (const auto &section : shown)
    {
        if (shown.size() > 1)
        {
            auto *version = new QLabel(
                uiText("Version %1").arg(section.version.toString()));
            version->setObjectName("version");
            version->setFont(fonts->getFont(FontStyle::ChatMediumBold, scale));
            notesLayout->addSpacing(4);
            notesLayout->addWidget(version);
        }
        for (const auto &point : section.points)
        {
            if (point.heading)
            {
                auto *subtitle = new QLabel(point.text);
                subtitle->setFont(fonts->getFont(FontStyle::ChatMediumBold, scale));
                subtitle->setWordWrap(true);
                notesLayout->addSpacing(4);
                notesLayout->addWidget(subtitle);
                continue;
            }
            auto *row = new QHBoxLayout;
            row->setSpacing(8);
            auto *bullet = new QLabel(QStringLiteral("•"));
            bullet->setObjectName("bullet");
            row->addWidget(bullet, 0, Qt::AlignTop);
            auto *text = new QLabel(point.text);
            text->setWordWrap(true);
            text->setTextInteractionFlags(Qt::TextSelectableByMouse);
            row->addWidget(text, 1);
            notesLayout->addLayout(row);
        }
    }
    notesLayout->addStretch(1);
    auto *scroll = new ContentSizedScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(notes);
    layout->addWidget(scroll, 1);

    layout->addSpacing(8);
    auto *buttons = new QHBoxLayout;
    auto *all = new QPushButton(uiText("All changes"));
    QObject::connect(all, &QPushButton::clicked, dialog, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral(
            "https://github.com/Mist10X/chatterino-noctis/releases")));
    });
    buttons->addWidget(all);
    buttons->addStretch(1);
    auto *done = new QPushButton(uiText("Got it"));
    done->setObjectName("done");
    done->setDefault(true);
    QObject::connect(done, &QPushButton::clicked, dialog, &QDialog::accept);
    buttons->addWidget(done);
    layout->addLayout(buttons);

    // Long notes scroll inside the dialog. The generic first-show fit would
    // otherwise grow the window to the full height of the work area again.
    dialog->setProperty("noctisInitialDialogSized", true);
    const auto *owner = parent ? parent->window() : nullptr;
    const auto *screen = owner ? owner->screen() : dialog->screen();
    const auto area = screen ? screen->availableGeometry().adjusted(16, 16, -16, -16) : QRect{};
    dialog->ensurePolished();
    layout->activate();
    const auto minimum = layout->totalMinimumSize();
    const int widthLimit = area.isValid() ? area.width() : 640;
    const int width = std::min(widthLimit, std::max(minimum.width(), qRound(620 * scale)));
    const int heightLimit = area.isValid() ? std::min(720, area.height() * 3 / 4) : 720;
    const int measured = layout->totalHeightForWidth(width);
    const int contentHeight = measured < 0 ? layout->totalSizeHint().height() : measured;
    dialog->resize(width, std::min(contentHeight, std::max(minimum.height(), heightLimit)));

    if (area.isValid())
    {
        const auto ownerArea = owner && !owner->isMinimized() ? owner->frameGeometry().intersected(area) : QRect{};
        auto frame = dialog->frameGeometry();
        frame.moveCenter(ownerArea.isValid() ? ownerArea.center() : area.center());
        dialog->move(std::clamp(frame.x(), area.left(), area.left() + std::max(0, area.width() - frame.width())),
                     std::clamp(frame.y(), area.top(), area.top() + std::max(0, area.height() - frame.height())));
    }
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void showWhatsNewIfUpdated(QWidget *parent)
{
    QString previous;
    QFile marker(versionMarker());
    const bool known = marker.open(QIODevice::ReadOnly);
    if (known)
    {
        previous = QString::fromUtf8(marker.readAll()).trimmed();
        marker.close();
    }
    if (previous == QStringLiteral(MIST1X_VERSION))
    {
        return;
    }
    // A copy that ran before this marker existed (1.2.4 and older): it has
    // shown "Getting started" or has someone logged in. A fresh install has
    // neither and gets "Getting started" instead.
    const bool updated =
        known ||
        QFileInfo::exists(QDir(getApp()->getPaths().miscDirectory)
                              .filePath(QStringLiteral("welcome-shown"))) ||
        !getApp()->getAccounts()->twitch.getCurrent()->isAnon();
    if (marker.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
        marker.write(MIST1X_VERSION);
        marker.close();
    }
    if (updated)
    {
        showWhatsNewDialog(parent, previous);
    }
}

void showNoctisServerIntro(QWidget *parent)
{
#ifdef NOCTIS_PUBLIC_RELAY
    const auto markerPath = QDir(getApp()->getPaths().miscDirectory)
                                .filePath(QStringLiteral("noctis-server-intro-213"));
    if (QFileInfo::exists(markerPath))
    {
        return;
    }
    const auto remember = [&markerPath] {
        QSaveFile marker(markerPath);
        if (marker.open(QIODevice::WriteOnly))
        {
            marker.write("1");
            marker.commit();
        }
    };
    if (noctis::hasPublicServerRequest() ||
        getSettings()->noctisAutoServerApplication)
    {
        remember();
        return;
    }

    if (!noctis::shouldShowPublicServerPrompt())
    {
        return;
    }
    showNoctisServerAccess(parent);
    remember();
#else
    Q_UNUSED(parent);
#endif
}

void showNoctisServerAccess(QWidget *parent)
{
#ifdef NOCTIS_PUBLIC_RELAY
    static QPointer<QDialog> existing;
    if (existing)
    {
        existing->show();
        existing->raise();
        existing->activateWindow();
        return;
    }

    auto *dialog = new QDialog(parent);
    existing = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("NoctisServerIntro");
    dialog->setWindowTitle(uiText("Noctis Server"));
    const auto scale = std::max(0.9F, getSettings()->getClampedUiScale());
    auto *fonts = getApp()->getFonts();
    dialog->setFont(fonts->getFont(FontStyle::ChatMedium, scale));
    dialog->setStyleSheet(QStringLiteral(R"(
QDialog { background: palette(window); color: palette(window-text); }
QLabel { color: palette(window-text); }
QPushButton { background: palette(button); color: palette(button-text); border: 1px solid palette(mid);
              border-radius: 7px; padding: 6px 20px; }
QPushButton:hover { background: palette(highlight); color: palette(highlighted-text); }
)"));
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(22, 20, 22, 18);
    layout->setSpacing(12);
    auto *title = new QLabel(uiText("7TV without a VPN"));
    auto titleFont = fonts->getFont(FontStyle::ChatLarge, scale);
    titleFont.setWeight(QFont::DemiBold);
    title->setFont(titleFont);
    layout->addWidget(title);
    auto *description = new QLabel(uiText("Noctis Server helps load 7TV, chat history and link previews without a VPN. Access requires manual approval. You can allow Noctis to submit an application automatically when you sign in and participate in the users list."));
    description->setWordWrap(true);
    description->setMaximumWidth(int(425 * scale));
    layout->addWidget(description);
    auto *status = new QLabel(noctis::publicServerStatus(), dialog);
    status->setWordWrap(true);
    status->setMaximumWidth(int(425 * scale));
    layout->addWidget(status);
    auto *automatic = new QCheckBox(uiText("Automatically request Noctis Server access"), dialog);
    automatic->setChecked(getSettings()->noctisAutoServerApplication);
    QObject::connect(automatic, &QCheckBox::toggled, dialog, [](bool checked) {
        getSettings()->noctisAutoServerApplication.setValue(checked);
    });
    layout->addWidget(automatic);
    auto *refresh = new QTimer(dialog);
    QObject::connect(refresh, &QTimer::timeout, dialog, [status, automatic] {
        status->setText(noctis::publicServerStatus());
        if (automatic->isChecked() != getSettings()->noctisAutoServerApplication.getValue())
            automatic->setChecked(getSettings()->noctisAutoServerApplication);
    });
    refresh->start(1000);
    auto *done = new QPushButton(uiText("Close"));
    QObject::connect(done, &QPushButton::clicked, dialog, &QDialog::accept);
    layout->addWidget(done, 0, Qt::AlignRight);
    dialog->show();
    dialog->raise();
#else
    Q_UNUSED(parent);
#endif
}

}  // namespace chatterino
