// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/dialogs/WhatsNewDialog.hpp"

#include "Application.hpp"
#include "common/Mist1XVersion.hpp"
#include "common/UiLanguage.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/network/PublicServerAccess.hpp"
#    include "common/network/PublicModsAccess.hpp"
#    include "common/StartupDiagnostics.hpp"
#    include "providers/twitch/Mist1XMark.hpp"
#    include "singletons/Theme.hpp"
#    include "util/Clipboard.hpp"
#    include "widgets/dialogs/LoginDialog.hpp"
#    include "widgets/dialogs/PublicSetup.hpp"
#    include "widgets/dialogs/WelcomeDialog.hpp"
#    include <QSignalBlocker>
#endif
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "util/WidgetHelpers.hpp"
#include "widgets/helper/ContentSizedScrollArea.hpp"

#include <QCheckBox>
#include <QCloseEvent>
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
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVersionNumber>

#include <algorithm>
#include <utility>

namespace chatterino {

namespace {

/// how many versions back the list goes at most
constexpr int MAX_VERSIONS = 3;

#ifdef NOCTIS_PUBLIC_RELAY
class ServerUpgradeDialog final : public QDialog
{
public:
    using QDialog::QDialog;
    static constexpr int OpenAccess = 2;

    void allowClosing()
    {
        this->canClose_ = true;
    }

    void done(int result) override
    {
        if (this->canClose_)
        {
            QDialog::done(result);
        }
    }

protected:
    void closeEvent(QCloseEvent *event) override
    {
        if (!this->canClose_)
        {
            event->ignore();
            return;
        }
        QDialog::closeEvent(event);
    }

private:
    bool canClose_ = false;
};
#endif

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

void showNoctisServerUpgradeNotice(QWidget *parent, const QString &sinceVersion,
                                  const QString &currentVersion,
                                  std::function<void()> onContinue)
{
#ifdef NOCTIS_PUBLIC_RELAY
    // Keep this aligned with the release that starts requiring server access
    // for both features. An empty previous version covers legacy upgrades.
    const QVersionNumber accessTransition(2, 1, 8);
    if (QVersionNumber::fromString(currentVersion) >= accessTransition &&
        QVersionNumber::fromString(sinceVersion) < accessTransition)
    {
        auto *dialog = new ServerUpgradeDialog(parent);
        dialog->setObjectName("NoctisServerAccessUpgrade");
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowModality(Qt::ApplicationModal);
        dialog->setWindowTitle(uiText("Noctis Server"));
        dialog->setProperty("noctisInitialDialogSized", true);
        const auto scale = std::max(0.9F, getSettings()->getClampedUiScale());
        auto *fonts = getApp()->getFonts();
        dialog->setFont(fonts->getFont(FontStyle::ChatMedium, scale));
        dialog->setStyleSheet(QStringLiteral(R"(
QDialog, QScrollArea, QWidget#NoctisServerAccessDetails { background: palette(window); }
QLabel { color: palette(window-text); }
QLabel#NoctisServerAccessTitle { color: palette(link); }
QWidget#NoctisServerDataDisclosure { background: palette(base); border-radius: 6px; }
QPushButton { background: palette(button); border: 1px solid palette(mid);
    border-radius: 6px; padding: 6px 12px; color: palette(button-text); }
QPushButton:enabled:hover { background: palette(highlight); color: palette(highlighted-text); }
QPushButton:disabled { color: palette(placeholder-text); }
QPushButton#NoctisOpenServerAccess:enabled, QPushButton:focus { border-color: palette(link); }
)"));
        auto *layout = new QVBoxLayout(dialog);
        layout->setContentsMargins(22, 18, 22, 18);
        layout->setSpacing(10);
        auto *title = new QLabel(uiText("Access to Noctis Server"), dialog);
        title->setObjectName("NoctisServerAccessTitle");
        title->setFont(fonts->getFont(FontStyle::ChatLarge, scale));
        title->setWordWrap(true);
        layout->addWidget(title);

        auto *details = new QWidget;
        details->setObjectName("NoctisServerAccessDetails");
        auto *detailsLayout = new QVBoxLayout(details);
        detailsLayout->setContentsMargins(0, 0, 8, 0);
        detailsLayout->setSpacing(5);
        const auto addText = [](QVBoxLayout *section, const char *key) {
            auto *label = new QLabel(uiText(key), section->parentWidget());
            label->setWordWrap(true);
            label->setTextFormat(Qt::PlainText);
            section->addWidget(label);
            return label;
        };
        const auto bold = fonts->getFont(FontStyle::ChatMediumBold, scale);
        addText(detailsLayout, "Sign in to Twitch and request access.");
        detailsLayout->addSpacing(4);
        addText(detailsLayout, "Ban database (test)")->setFont(bold);
        addText(detailsLayout,
                "Available after approval. May be unavailable during server outages.");
        detailsLayout->addSpacing(4);
        addText(detailsLayout, "Auto-replies")->setFont(bold);
        addText(detailsLayout,
                "You need server approval and Twitch moderation rights. After approval, auto-replies keep working during server outages.");
        addText(detailsLayout,
                "If you disconnect in settings or lose access, you need server approval again.");
        detailsLayout->addSpacing(4);
        addText(detailsLayout, "Your data")->setFont(bold);
        addText(detailsLayout,
                "The server receives your Twitch name and ID, plus information about requests and connections.");
        addText(detailsLayout,
                "Chatterino never sends your Twitch password, tokens or cookies, sent messages, whispers or auto-reply rules to Noctis Server.");

        const auto showData = uiText("Show all data sent");
        const auto hideData = uiText("Hide data details");
        auto *toggle = new QPushButton(showData, details);
        toggle->setObjectName("NoctisToggleServerData");
        toggle->setCheckable(true);
        toggle->setAutoDefault(false);
        detailsLayout->addWidget(toggle, 0, Qt::AlignLeft);

        auto *disclosure = new QWidget(details);
        disclosure->setObjectName("NoctisServerDataDisclosure");
        auto *disclosureLayout = new QVBoxLayout(disclosure);
        disclosureLayout->setContentsMargins(10, 8, 10, 8);
        disclosureLayout->setSpacing(5);
        const auto addDisclosure = [&](const char *name, const char *key) {
            addText(disclosureLayout, name)->setFont(bold);
            auto *label = addText(disclosureLayout, key);
            label->setObjectName("NoctisServerDataDetail");
            label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        };
        addDisclosure(
            "Access request",
            "Twitch login and ID, Chatterino version, client and installation IDs, how you applied, Noctis access key and verification proofs.");
        addDisclosure(
            "Lookups and updates",
            "Channel names or IDs and dates for public chat history, user IDs for ban lookups, and IDs for 7TV and BTTV updates. The server fetches public chat history on request.");
        addDisclosure(
            "Link and image previews",
            "Full link and image addresses when the server loads previews or originals. These can include link parameters.");
        addDisclosure(
            "Connection",
            "Request times and counts, data transferred, and connection route. The tunnel provider sees the connecting IP address.");
        detailsLayout->addWidget(disclosure);
        disclosure->hide();
        detailsLayout->addStretch();
        auto *scroll = new QScrollArea(dialog);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setWidgetResizable(true);
        scroll->setWidget(details);
        layout->addWidget(scroll, 1);

        auto *buttons = new QHBoxLayout;
        auto *access = new QPushButton(uiText("Open access request"), dialog);
        access->setObjectName("NoctisOpenServerAccess");
        access->setEnabled(false);
        QObject::connect(access, &QPushButton::clicked, dialog, [dialog] {
            dialog->done(ServerUpgradeDialog::OpenAccess);
        });
        buttons->addWidget(access);
        buttons->addStretch(1);
        auto *proceed = new QPushButton(dialog);
        proceed->setObjectName("NoctisContinueAfterServerNotice");
        proceed->setEnabled(false);
        QObject::connect(proceed, &QPushButton::clicked, dialog, &QDialog::accept);
        buttons->addWidget(proceed);
        layout->addLayout(buttons);

        constexpr int readingSeconds = 5;
        const auto countdown = uiText("Continue in %1 s");
        proceed->setText(countdown.arg(readingSeconds));
        auto *timer = new QTimer(dialog);
        timer->setTimerType(Qt::PreciseTimer);
        QObject::connect(timer, &QTimer::timeout, dialog,
                         [dialog, timer, proceed, access, countdown,
                          remaining = readingSeconds]() mutable {
            if (--remaining > 0)
            {
                proceed->setText(countdown.arg(remaining));
                return;
            }
            timer->stop();
            dialog->allowClosing();
            access->setEnabled(true);
            proceed->setText(uiText("Continue"));
            proceed->setEnabled(true);
            proceed->setDefault(true);
        });
        QObject::connect(dialog, &QDialog::finished, dialog,
                         [parent, onContinue = std::move(onContinue)](int result) {
            onContinue();
            if (result == ServerUpgradeDialog::OpenAccess)
            {
                showNoctisServerAccess(parent);
            }
        });

        const auto *owner = parent ? parent->window() : nullptr;
        const auto *screen = owner ? owner->screen() : dialog->screen();
        const auto area = screen ? screen->availableGeometry().adjusted(16, 16, -16, -16)
                                 : QRect(0, 0, 800, 640);
        const QRect ownerArea = owner && !owner->isMinimized()
            ? owner->frameGeometry().intersected(area) : QRect{};
        dialog->ensurePolished();
        const auto fit = [dialog, layout, title, detailsLayout, buttons,
                          area, scale, ownerArea](bool initial) {
            detailsLayout->invalidate();
            const auto minimum = layout->totalMinimumSize();
            const int width = std::min(area.width(), std::max(minimum.width(), qRound(580 * scale)));
            const auto margins = layout->contentsMargins();
            const int innerWidth = std::max(1, width - margins.left() - margins.right());
            // The common Noctis caption is installed as the menu widget at
            // polish time, outside the body items measured below.
            const auto *caption = layout->menuBar();
            const int captionHeight = caption ? caption->sizeHint().height() : 0;
            const int naturalHeight = captionHeight + margins.top() + margins.bottom() +
                                      2 * layout->spacing() +
                                      title->heightForWidth(innerWidth) +
                                      detailsLayout->totalHeightForWidth(innerWidth) +
                                      buttons->sizeHint().height();
            const int height = std::clamp(naturalHeight, std::min(minimum.height(), area.height()),
                                          area.height());
            dialog->resize(width, height);
            auto frame = dialog->frameGeometry();
            if (initial)
            {
                frame.moveCenter(ownerArea.isValid() ? ownerArea.center() : area.center());
            }
            dialog->move(
                std::clamp(frame.x(), area.left(),
                           area.left() + std::max(0, area.width() - frame.width())),
                std::clamp(frame.y(), area.top(),
                           area.top() + std::max(0, area.height() - frame.height())));
        };
        QObject::connect(toggle, &QPushButton::toggled, dialog,
                         [disclosure, toggle, showData, hideData, scroll, fit](bool expanded) {
            disclosure->setVisible(expanded);
            toggle->setText(expanded ? hideData : showData);
            fit(false);
            scroll->verticalScrollBar()->setValue(0);
        });
        fit(true);
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
        timer->start(1000);
        return;
    }
#else
    Q_UNUSED(parent);
    Q_UNUSED(sinceVersion);
    Q_UNUSED(currentVersion);
#endif
    onContinue();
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
    const auto rememberVersion = [] {
        QSaveFile marker(versionMarker());
        if (marker.open(QIODevice::WriteOnly) &&
            marker.write(MIST1X_VERSION) == qint64(sizeof(MIST1X_VERSION) - 1))
        {
            marker.commit();
        }
    };
    if (updated)
    {
        showNoctisServerUpgradeNotice(parent, previous, QStringLiteral(MIST1X_VERSION),
                                    [parent, previous, rememberVersion] {
            rememberVersion();
            showWhatsNewDialog(parent, previous);
        });
    }
    else
    {
        rememberVersion();
    }
}

#ifdef NOCTIS_PUBLIC_RELAY
QWidget *makePublicSetup(QWidget *parent, SetupView view)
{
    using Action = noctis::PublicServerAction;
    auto *box = new QWidget(parent);
    const bool welcome = view == SetupView::Welcome;
    const bool settings = view == SetupView::Settings;
    const auto scale = std::max(0.9F, getSettings()->getClampedUiScale());
    const auto px = [scale](int n) { return qRound(n * scale); };
    const auto *theme = getTheme();
    auto *fonts = getApp()->getFonts();
    box->setObjectName("noctisSetup");
    box->setFont(fonts->getFont(FontStyle::ChatMedium, scale));
    box->setStyleSheet(QStringLiteral(R"(
QWidget#noctisSetup { background: transparent; }
QWidget#noctisSetup QLabel, QWidget#noctisSetup QCheckBox { background: transparent; color: %1; }
QWidget#noctisSetup QLabel[secondary="true"] { color: %2; }
QWidget#noctisSetup QCheckBox::indicator {
    width: %10px; height: %10px; border-radius: %11px; border: 1px solid %8;
    background: %3;
}
QWidget#noctisSetup QCheckBox::indicator:checked { background: %8; image: url(:/buttons/menu-check-light.svg); }
QWidget#noctisSetup QCheckBox:disabled { color: %2; }
QWidget#noctisSetup QPushButton {
    background: %3; color: %1; border: 1px solid %4; border-radius: %5px;
    padding: %6px %7px;
}
QWidget#noctisSetup QPushButton#NoctisRequestServerAccess { border-color: %8; }
QWidget#noctisSetup QPushButton:hover, QWidget#noctisSetup QPushButton:focus {
    border-color: %8; background: %9;
}
)").arg(theme->window.text.name(), theme->messages.textColors.system.name(),
        theme->splits.input.background.name(), theme->splits.header.border.name())
        .arg(px(7)).arg(px(6)).arg(px(11)).arg(theme->accent.name(),
            theme->splits.header.background.name()).arg(px(15)).arg(px(4)));
    auto *layout = new QVBoxLayout(box);
    int pad = welcome ? 0 : px(settings ? 16 : 4);
    layout->setContentsMargins(pad, pad, pad, pad);
    layout->setSpacing(px(welcome ? 5 : 10));
    auto label = [=](const QString &text, bool strong = false) {
        auto *line = new QLabel(text, box);
        line->setTextFormat(Qt::PlainText);
        line->setWordWrap(true);
        line->setProperty("secondary", !strong);
        line->setFont(fonts->getFont(strong ? FontStyle::ChatMediumBold : FontStyle::ChatMedium,
                                     strong ? scale : scale * 0.94F));
        layout->addWidget(line);
        return line;
    };
    auto button = [=](const QString &text) {
        auto *b = new QPushButton(text, box);
        b->setCursor(Qt::PointingHandCursor);
        b->setAutoDefault(false);
        layout->addWidget(b, 0, Qt::AlignLeft);
        return b;
    };
    if (!welcome)
    {
        if (settings)
            label(uiText("Noctis Server"), true)->setFont(fonts->getFont(FontStyle::ChatLarge, scale));
        label(uiText("7TV without a VPN") + "  ·  " + uiText("Chat history and link previews") +
              "  ·  " + uiText("Ban database (test)"));
    }
    auto *account = label({}, true);
    auto *status = label({});
    auto *action = button({});
    action->setObjectName("NoctisRequestServerAccess");
    auto *stop = button(uiText("Stop retries"));
    auto *join = new QCheckBox(uiText("Join the Noctis users list"), box);
    auto *automatic = new QCheckBox(uiText("Automatically request Noctis Server access"), box);
    join->setFont(box->font());
    automatic->setFont(box->font());
    layout->addWidget(join);
    auto *hint = label(uiText("To use the server, share your Twitch ID, login and client version with Noctis. Chat works without it."));
    layout->addWidget(automatic);
    auto *immediate = label(uiText("Server preferences apply immediately to this installation, including after switching accounts."));
    auto *directory = label({});
    auto refresh = [=] {
        // Keep the action and account the user actually pressed until release.
        if (action->isDown() || stop->isDown() || join->isDown() || automatic->isDown())
            return;
        auto current = getApp()->getAccounts()->twitch.getCurrent();
        auto state = noctis::publicServerAction();
        bool guest = current->isAnon();
        if (guest)
            state = Action::SignIn;
        bool linked = getSettings()->mist1xShareId.getValue();
        bool autoApply = getSettings()->noctisAutoServerApplication.getValue();
        bool busy = noctis::canCancelPublicServerApplication();
        account->setVisible(!welcome);
        account->setText(guest ? uiText("Chat account not selected") :
                                uiText("Chat account • %1").arg(current->getUserName()));
        status->setText(guest ? uiText("Sign in, then apply from this page.") :
                                noctis::publicServerStatus());
        status->setVisible(!welcome || !guest);
        QString caption;
        switch (state)
        {
            case Action::SignIn: if (!welcome || !guest) caption = uiText("Sign in to chat"); break;
            case Action::Apply: caption = uiText("Apply for access"); break;
            case Action::Resume: if (!busy) caption = uiText("Resume application"); break;
            case Action::CheckStatus: caption = uiText("Check application status"); break;
            case Action::EnableParticipation:
            case Action::Sending:
            case Action::Connected:
            case Action::Unavailable: break;
        }
        action->setProperty("action", static_cast<int>(state));
        action->setProperty("account", current->getUserId());
        action->setText(caption);
        action->setVisible(!caption.isEmpty());
        stop->setText(autoApply ? uiText("Stop retries and turn off automatic requests") : uiText("Stop retries"));
        stop->setVisible(busy);
        QSignalBlocker guard(join), autoGuard(automatic);
        join->setChecked(linked);
        automatic->setChecked(autoApply);
        join->setVisible(!welcome || (!guest && !linked));
        hint->setVisible(!welcome || (!guest && state != Action::Connected));
        automatic->setVisible(!welcome || autoApply);
        automatic->setEnabled(autoApply || (!guest && linked));
        immediate->setVisible(!welcome || autoApply || (!guest && !linked));
        directory->setVisible(settings && linked && !guest);
        if (directory->isVisible())
            directory->setText(mist1xmark::registrationStatus());
    };
    QObject::connect(action, &QPushButton::clicked, box, [=] {
        const auto current = getApp()->getAccounts()->twitch.getCurrent();
        const auto state = current->isAnon() ? Action::SignIn : noctis::publicServerAction();
        if (static_cast<int>(state) != action->property("action").toInt() ||
            current->getUserId() != action->property("account").toString())
        {
            refresh();
            return;
        }
        if (state == Action::SignIn)
        {
            LoginDialog login(box->window());
            login.exec();
        }
        else if (state == Action::Apply || state == Action::Resume || state == Action::CheckStatus)
            noctis::requestPublicServerAccess();
        refresh();
    });
    QObject::connect(stop, &QPushButton::clicked, box, [=] {
        auto current = getApp()->getAccounts()->twitch.getCurrent();
        if (current->getUserId() == action->property("account").toString() &&
            automatic->isChecked() == getSettings()->noctisAutoServerApplication.getValue())
        {
            getSettings()->noctisAutoServerApplication.setValue(false);
            noctis::cancelPublicServerApplication();
            getSettings()->requestSave();
        }
        refresh();
    });
    auto sameUser = [=] {
        return getApp()->getAccounts()->twitch.getCurrent()->getUserId() ==
               action->property("account").toString();
    };
    QObject::connect(join, &QCheckBox::clicked, box, [=](bool enabled) {
        if (sameUser() && automatic->isChecked() == getSettings()->noctisAutoServerApplication.getValue())
        {
            getSettings()->mist1xShareId.setValue(enabled);
            getSettings()->requestSave();
        }
        refresh();
    });
    QObject::connect(automatic, &QCheckBox::clicked, box, [=](bool enabled) {
        if (sameUser() && (!enabled || (getSettings()->mist1xShareId &&
            !getApp()->getAccounts()->twitch.getCurrent()->isAnon())))
        {
            getSettings()->noctisAutoServerApplication.setValue(enabled);
            getSettings()->requestSave();
        }
        refresh();
    });
    if (settings)
    {
        layout->addSpacing(px(8));
        label(uiText("Help and diagnostics"), true);
        label(uiText("The startup report contains only timings, states and counters. Copy it to share it yourself."));
        auto *report = button(uiText("Copy startup report"));
        auto *id = button(uiText("Copy Mods installation ID"));
        id->setObjectName("CopyModsInstallationId");
        auto *start = button(uiText("Getting started"));
        auto *notice = label({});
        auto *reset = new QTimer(box);
        reset->setSingleShot(true);
        QObject::connect(reset, &QTimer::timeout, notice, &QLabel::clear);
        QObject::connect(report, &QPushButton::clicked, box, [=] {
            auto summary = QStringLiteral("Noctis • access=%1 history=%2 guest=%3\n")
                .arg(int(noctis::publicServerAction()))
                .arg(int(getSettings()->loadTwitchMessageHistoryOnConnect.getValue()))
                .arg(int(getApp()->getAccounts()->twitch.getCurrent()->isAnon()));
            crossPlatformCopy(summary + startupdiag::report());
            notice->setText(uiText("Report copied"));
            reset->start(3000);
        });
        QObject::connect(id, &QPushButton::clicked, box, [=] {
            auto value = noctis::modsaccess::installationId();
            if (!value.isEmpty())
                crossPlatformCopy(value);
            notice->setText(value.isEmpty() ? uiText("Cannot read the installation ID. Check your profile folder and try again.") : uiText("Copied"));
            reset->start(3000);
        });
        QObject::connect(start, &QPushButton::clicked, box, [=] {
            showWelcomeDialog(box->window());
        });
    }
    layout->addStretch();
    auto *timer = new QTimer(box);
    QObject::connect(timer, &QTimer::timeout, box, [=] {
        if (box->isVisible())
            refresh();
    });
    timer->start(500);
    refresh();
    return box;
}
#endif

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
    auto *layout = new QVBoxLayout(dialog);
    auto *area = new QScrollArea(dialog);
    area->setFrameShape(QFrame::NoFrame);
    area->setWidgetResizable(true);
    auto *panel = makePublicSetup(area, SetupView::Access);
    area->setWidget(panel);
    layout->addWidget(area);
    auto *done = new QPushButton(uiText("Close"), dialog);
    done->setFont(panel->font());
    done->setStyleSheet(QStringLiteral(
        "QPushButton { background: palette(button); border: 1px solid palette(mid); "
        "border-radius: 6px; padding: 5px 16px; } QPushButton:hover { border-color: palette(link); }"));
    QObject::connect(done, &QPushButton::clicked, dialog, &QDialog::accept);
    layout->addWidget(done, 0, Qt::AlignRight);
    const auto available = dialog->screen()->availableGeometry().size();
    const auto scale = std::max(0.9F, getSettings()->getClampedUiScale());
    dialog->resize(QSize(qRound(540 * scale), qRound(415 * scale))
                       .boundedTo(available - QSize(24, 40)));
    dialog->show();
    dialog->raise();
#else
    Q_UNUSED(parent);
#endif
}

}  // namespace chatterino
