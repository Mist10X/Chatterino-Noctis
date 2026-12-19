// SPDX-License-Identifier: MIT
#pragma once

#include "common/UiLanguage.hpp"
#include "providers/twitch/AutomationDialog.hpp"
#include "providers/twitch/RepeatCommand.hpp"
#include "singletons/Theme.hpp"
#include "widgets/dialogs/MoltorinoDialogTheme.hpp"

#include <QDialog>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

#include <algorithm>

namespace chatterino::autoreply {

// Only construct the visible page. The other pages keep their own text
// selections and scroll positions once opened.
inline void populateGuidePage(QScrollArea *scroll, int page, const QFont &font)
{
    auto *content = new QWidget;
    content->setObjectName("ModeratorHelpContent");
    auto *sections = new QVBoxLayout(content);
    sections->setContentsMargins(0, 0, 8, 0);
    sections->setSpacing(10);
    sections->setAlignment(Qt::AlignTop);
    scroll->setWidget(content);

    QGridLayout *box = nullptr;
    int row = 0;
    const auto label = [&](const QString &text, const char *name) {
        auto *item = new QLabel(box->parentWidget());
        item->setObjectName(QString::fromLatin1(name));
        item->setTextFormat(Qt::PlainText);
        item->setText(text);
        item->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        item->setWordWrap(true);
        item->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        item->setFont(font);
        return item;
    };
    auto strong = font;
    strong.setWeight(QFont::DemiBold);
    const auto section = [&](const QString &title) {
        auto *card = new QFrame;
        card->setObjectName("ModeratorHelpSection");
        sections->addWidget(card);
        box = new QGridLayout(card);
        box->setContentsMargins(12, 10, 12, 11);
        box->setHorizontalSpacing(14);
        box->setVerticalSpacing(8);
        box->setColumnStretch(1, 1);
        auto *heading = label(title, "ModeratorHelpHeading");
        heading->setFont(strong);
        box->addWidget(heading, 0, 0, 1, 2);
        row = 1;
    };
    const auto token = [&](const QString &name, const QString &description) {
        auto *key = label(name, "GuideToken");
        key->setWordWrap(false);
        key->setFont(strong);
        box->addWidget(key, row, 0);
        box->addWidget(label(description, "GuideText"), row++, 1);
    };
    const auto paragraph = [&](const QString &text) {
        box->addWidget(label(text, "GuideText"), row++, 0, 1, 2);
    };
    const auto sample = [&](const QString &text) {
        box->addWidget(label(text, "GuideSample"), row++, 0, 1, 2);
    };

    if (page == 0)
    {
        section(uiText("People in chat"));
        token(QStringLiteral("{user}"), uiText("Who sent the message or command. Use @{user} to mention them."));
        token(QStringLiteral("{target}"), uiText("Whoever was tagged in a fun command with <user>. Without a tag, a random participant."));
        token(QStringLiteral("{random_user}"), uiText("A random participant, even if the command includes a tag."));
        paragraph(uiText("Use these in reply text. In a command pattern, <user> allows an optional @name. See Examples for both cases."));
        paragraph(uiText("Random picks include silent chatters and exclude the author and the sending account. If no one is eligible, that reply variant is skipped."));
        token(QStringLiteral("{followage}"), uiText("The date the author followed this Twitch channel, in local time (DD.MM.YYYY). Requires permission to read that follow. If Twitch cannot provide it, the reply says the date is unavailable."));
        sample(uiText("!followage\n@{user} · {followage}"));
        section(uiText("Random results • Fun commands"));
        token(QStringLiteral("{slots}"), uiText("Draw three symbols independently. Repeats are possible."));
        token(QStringLiteral("{slots:A|B|C}"), uiText("Use your own symbols or emote codes. Separate options with |."));
        token(QStringLiteral("{pick:A|B}"), uiText("Choose one option. Each option can be a phrase."));
        token(QStringLiteral("{random:1:100}"), uiText("Draw an integer including both limits. Replace 1 and 100 with your limits."));
        token(QStringLiteral("{dice}"), uiText("Roll a die from 1 to 6. Each occurrence rolls again."));
        section(uiText("Stream and timer"));
        token(QStringLiteral("{game}"), uiText("Current Twitch category name."));
        token(QStringLiteral("{game_time}"), uiText("Time since the latest switch to this category."));
        token(QStringLiteral("{game_since}"), uiText("Local time of that switch, such as 20:15."));
        token(QStringLiteral("{game_total}"), uiText("Total time in this category on this stream, including earlier visits."));
        token(QStringLiteral("{timer}"), uiText("Elapsed time on the channel’s manual timer. Start it in Manual timer."));
        paragraph(uiText("Use these in rules and fun commands during a live stream. Category replies are skipped in Just Chatting. A running timer still works there."));
        section(uiText("Event auto-replies"));
        token(QStringLiteral("{user}"), uiText("Reward redeemer, paid subscriber or gifter, depending on the event."));
        token(QStringLiteral("{count}"), uiText("Number of subscriptions in this gift batch."));
        token(QStringLiteral("{raider}"), uiText("Channel that started the incoming raid."));
        token(QStringLiteral("{viewers}"), uiText("Number of viewers in that raid."));
        paragraph(uiText("Each event has its own variables. For raids use {raider} and {viewers}. The event editor lists the available variables and shows a preview."));
    }
    else if (page == 1)
    {
        section(uiText("Slots • Fun commands"));
        paragraph(uiText("Use the first line as the command and the second as the reply. A moderator can also run it once by typing the command in chat."));
        sample(uiText("!spin\n{user}, your result is {slots}"));
        paragraph(uiText("You can also choose the symbols yourself or draw a phrase."));
        sample(uiText("{user} → {slots:Kappa|PogChamp|HeyGuys}\n{user} → {pick:heads|tails}"));
        section(uiText("Snowball • Fun commands"));
        paragraph(uiText("Add a command. Enter the first line as the command and the second as the reply."));
        sample(uiText("!snowball <user>\n{user} threw a snowball at {target}"));
        paragraph(uiText("If Alex sends !snowball @Sam, the reply is “Alex threw a snowball at Sam”. With !snowball alone, the target is picked at random."));
        section(uiText("How long have they been playing?"));
        sample(uiText("Playing {game} since {game_since}. This time {game_time}, total today {game_total}."));
        paragraph(uiText("If the streamer played for 40 minutes, switched away and returned at 20:15, at 20:35 the current stretch is 20 minutes and the total is 1 hour."));
        section(uiText("Reward or paid subscription"));
        sample(uiText("@{user}, enjoy your reward!"));
        sample(uiText("@{user}, thanks for subscribing!"));
        section(uiText("Gift batch"));
        sample(uiText("@{user}, thanks for the gifts! Total in this batch • {count}"));
        section(uiText("Incoming raid"));
        sample(uiText("Thanks for the raid, @{raider}! Welcome to all {viewers} viewers!"));
    }
    else
    {
        section(uiText("Quick start"));
        paragraph(uiText("Select a channel, enable replies and add a rule. Enter one question per line and at least one reply. Enable the rule and save. Choose who to answer in Options."));
        paragraph(uiText("A direct reply counts as a mention. A rule for @Alex hi also matches hi sent as a reply to Alex."));
        section(uiText("Full match"));
        paragraph(uiText("The entire message must match. Capitalization and extra spaces are ignored, punctuation matters. Use this for commands such as !playlist."));
        section(uiText("Contains phrase"));
        paragraph(uiText("The phrase can appear anywhere, even inside another word. The trigger cat also matches category."));
        section(uiText("All words"));
        paragraph(uiText("All words from one line must occur as whole words in any order. Words from separate lines are never combined."));
        section(uiText("Reply variants and delay"));
        paragraph(uiText("Enter one reply per line. One is chosen at random for each match. For an event, the whole batch uses the same reply."));
        paragraph(uiText("A delay of 0 sends immediately. A delay of 2 waits two seconds before the first send. Account and channel permissions are checked again before sending."));
        section(uiText("Reply format"));
        paragraph(uiText("In Options choose a threaded reply or an @mention. Fun commands and replies starting with {user} are sent as standalone messages."));
        section(uiText("Fun commands"));
        paragraph(uiText("Anyone in chat can use these commands. Regular rules take priority. All aliases of a command share its cooldowns."));
        paragraph(uiText("With a 5-second global cooldown and 10 seconds per user, someone else can use the command after 5 seconds and the same person after 10. Set either to 0 to disable it. Twitch limits still apply."));
        section(uiText("Manual timer"));
        paragraph(uiText("Choose a channel and start now, a number of minutes ago or at a specific time. The timer survives a restart. Stop it when done."));
        section(uiText("Repeat commands"));
        paragraph(uiText("In Auto moderation → Commands, set up !tg with your text. Type !tg 5 as a moderator and press Enter. Only the saved text is posted five times. Use a count from 1 to %1.").arg(repeatcommand::MaxMessages));
    }
}

inline void openGuide(QDialog &parent, const QFont &font)
{
    QDialog help(&parent);
    help.setObjectName("ModeratorHelpDialog");
    help.setWindowTitle(uiText("Auto-reply guide"));
    help.setFont(font);
    // Style the empty dialog before adding the scroll areas. Restyling
    // them later repeatedly measures every wrapped label, even on hidden tabs.
    installMoltorinoDialogTheme(&help, [&help] {
        const auto *t = getTheme();
        help.setStyleSheet(QStringLiteral(R"(
QDialog#ModeratorHelpDialog, QScrollArea, QWidget#ModeratorHelpContent, QStackedWidget {
 background:%1; color:%2; border:0;
}
QFrame#ModeratorHelpSection { background:%3; border:1px solid %4; border-radius:8px; }
QLabel { background:transparent; color:%2; }
QLabel#ModeratorHelpHeading { color:%5; }
QLabel#GuideSample { background:%1; border-radius:5px; padding:7px; }
QTabBar::tab { background:transparent; color:%2; padding:5px 12px; border-bottom:1px solid %4; }
QTabBar::tab:selected { border-bottom:2px solid %5; }
QTabBar::tab:hover { background:%3; }
QPushButton#ModeratorHelpClose { background:%3; color:%2; border:1px solid %4; border-radius:5px; padding:5px 14px; }
QPushButton#ModeratorHelpClose:hover { border-color:%5; }
QScrollBar:vertical { width:10px; background:transparent; }
QScrollBar::handle:vertical { background:%4; min-height:26px; border-radius:4px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
)").arg(t->messages.backgrounds.regular.name(), t->messages.textColors.regular.name(),
        t->messages.backgrounds.alternate.name(), t->tabs.dividerLine.name(),
        t->tabs.selected.line.regular.name()));
    });
    const auto screen = parent.screen()->availableGeometry();
    help.resize(std::min(640, screen.width() - 36), std::min(630, screen.height() - 48));
    auto *layout = new QVBoxLayout(&help);
    layout->setContentsMargins(14, 10, 14, 12);
    layout->setSpacing(10);
    auto *tabs = new QTabBar(&help);
    tabs->setObjectName("AutoReplyGuideTabs");
    tabs->setExpanding(false);
    tabs->setDrawBase(false);
    layout->addWidget(tabs);
    auto *pages = new QStackedWidget(&help);
    layout->addWidget(pages, 1);
    QObject::connect(tabs, &QTabBar::currentChanged, pages, &QStackedWidget::setCurrentIndex);

    QObject::connect(pages, &QStackedWidget::currentChanged, pages, [pages, font](int index) {
        auto *scroll = qobject_cast<QScrollArea *>(pages->widget(index));
        if (scroll && !scroll->widget())
        {
            populateGuidePage(scroll, index, font);
        }
    });
    const auto page = [&](const QString &title) {
        auto *scroll = new QScrollArea(pages);
        scroll->setObjectName("ModeratorHelpScroll");
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        pages->addWidget(scroll);
        tabs->addTab(title);
    };
    page(uiText("Variables"));
    page(uiText("Examples"));
    page(uiText("Reply rules"));

    auto *close = new QPushButton(uiText("Close"), &help);
    close->setObjectName("ModeratorHelpClose");
    layout->addWidget(close, 0, Qt::AlignRight);
    QObject::connect(close, &QPushButton::clicked, &help, &QDialog::accept);
    automationdialog::run(help);
}

}  // namespace chatterino::autoreply
