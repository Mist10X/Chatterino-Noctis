// SPDX-License-Identifier: MIT
#pragma once

#include "common/UiLanguage.hpp"
#include "providers/twitch/api/AppealActions.hpp"
#include "singletons/Theme.hpp"

#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QTabBar>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <functional>
#include <utility>

namespace chatterino {

// Keep only the selected request's private history. A callback from a previous
// selection (including A -> B -> A) must never be able to populate this view.
class AppealHistory final : public QWidget
{
    enum Section { Chat, Actions, Notes };
    struct Entry {
        QString id;
        QDateTime time;
        QString label;
        QString body;
        QString category;
    };
    struct Feed {
        QVector<Entry> entries;
        QSet<QString> ids, cursors;
        QString cursor;
        bool started = false, loading = false, failed = false, partial = false;
        int offsetFromEnd = 0;
    };

public:
    AppealHistory(QWidget *parent, QLabel *totals, QString room, bool preview,
                  std::function<bool()> valid, std::function<std::pair<QString, bool>()> token)
        : QWidget(parent)
        , totals_(totals)
        , room_(std::move(room))
        , preview_(preview)
        , valid_(std::move(valid))
        , token_(std::move(token))
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(5);
        auto *bar = new QHBoxLayout;
        tabs_ = new QTabBar(this);
        tabs_->setObjectName("AppealHistoryTabs");
        tabs_->setExpanding(false);
        tabs_->setElideMode(Qt::ElideRight);
        tabs_->setUsesScrollButtons(true);
        tabs_->setDrawBase(false);
        tabs_->addTab(uiText("Messages"));
        tabs_->addTab(uiText("Punishments"));
        tabs_->addTab(uiText("Mod notes"));
        bar->addWidget(tabs_, 1);
        more_ = new QPushButton(uiText("Earlier entries"), this);
        more_->setObjectName("AppealEarlier");
        bar->addWidget(more_);
        layout->addLayout(bar);
        status_ = new QLabel(this);
        status_->setObjectName("SecondaryText");
        status_->setWordWrap(true);
        layout->addWidget(status_);
        text_ = new QTextEdit(this);
        text_->setObjectName("AppealHistoryText");
        text_->setReadOnly(true);
        text_->setAcceptRichText(false);
        text_->setUndoRedoEnabled(false);
        text_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        text_->setMinimumHeight(fontMetrics().lineSpacing() * 3 + 16);
        layout->addWidget(text_, 1);
        connect(tabs_, &QTabBar::currentChanged, this, [this](int index) {
            saveOffset();
            current_ = index;
            render();
            activate();
        });
        connect(more_, &QPushButton::clicked, this, [this] {
            fetch(current_);
        });
        connect(text_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int v) {
            const auto &feed = feeds_[current_];
            if (v == 0 && !rendering_ && !feed.cursor.isEmpty() && !feed.failed &&
                !feed.loading && text_->verticalScrollBar()->maximum() > 0)
                fetch(current_);
        });
    }

    void selectRequest(const QString &key, const QString &uid, const QString &login)
    {
        if (key_ == key && uid_ == uid) return;
        key_ = key;
        uid_ = uid;
        login_ = login;
        banTime_ = {};
        reload();
    }

    void setBanTime(const QDateTime &stamp)
    {
        if (banTime_ == stamp) return;
        banTime_ = stamp;
        autoPages_ = 0;
        focusBan_ = stamp.isValid();
        if (current_ == Chat)
        {
            saveOffset();
            render();
        }
        seekBan();
    }

    void reload()
    {
        ++generation_;
        autoPages_ = 0;
        focusBan_ = banTime_.isValid();
        feeds_ = {};
        totals_->clear();
        const QSignalBlocker block(tabs_);
        current_ = Chat;
        tabs_->setCurrentIndex(Chat);
        render();
        activate();
    }

    void activate()
    {
        if (!isVisible() || uid_.isEmpty() || scheduled_) return;
        scheduled_ = true;
        QTimer::singleShot(120, this, [this] {
            scheduled_ = false;
            if (!isVisible() || uid_.isEmpty() || (!preview_ && !valid_())) return;
            for (int section : {int(Chat), int(Actions), int(Notes)})
                if ((section != Notes || current_ == Notes) && !feeds_[section].started)
                    fetch(section);
        });
    }

    void setCompact(bool compact, int row)
    {
        text_->setMinimumHeight(row * (compact ? 2 : 3) + 16);
        tabs_->setTabText(Chat, uiText(compact ? "Chat" : "Messages"));
        tabs_->setTabText(Notes, uiText(compact ? "Notes" : "Mod notes"));
    }

    void refreshColors()
    {
        saveOffset();
        render();
    }

private:
    const Entry *beforeBan() const
    {
        if (!banTime_.isValid()) return nullptr;
        return appealcontext::lastBefore(feeds_[Chat].entries, banTime_);
    }

    void seekBan()
    {
        const auto &feed = feeds_[Chat];
        if (!isVisible() || !banTime_.isValid() || feed.loading || feed.failed ||
            feed.cursor.isEmpty() || autoPages_ >= 3 || beforeBan()) return;
        ++autoPages_;
        fetch(Chat);
    }

    bool accepts(quint64 generation) const
    {
        return generation == generation_ && !uid_.isEmpty() && (preview_ || valid_());
    }

    void fetch(int section)
    {
        auto &feed = feeds_[section];
        if (uid_.isEmpty() || !isVisible() || feed.loading || (!preview_ && !valid_())) return;
        feed.started = feed.loading = true;
        feed.failed = false;
        if (current_ == section) updateControls();
        QPointer<AppealHistory> self(this);
        auto done = [self, section, generation = generation_](QVector<Entry> rows,
                           QString cursor, bool failed, bool partial = false) {
            if (self && self->accepts(generation))
                self->receive(section, std::move(rows), cursor, failed, partial);
        };
        if (preview_)
        {
            const auto rows = fixture(section, !feed.cursor.isEmpty());
            const bool more = section == Chat && feed.cursor.isEmpty();
            QTimer::singleShot(55, this, [done, rows, more] {
                done(rows, more ? QStringLiteral("previous") : QString{}, false);
            });
            return;
        }
        const auto [token, tv] = token_();
        const auto failure = [done] { done({}, {}, true); };
        if (section == Chat)
        {
            TwitchGql::getAppealMessages(room_, uid_, feed.cursor, token, this,
                [done, uid = uid_](GqlUsercardMessagePage page) {
                    QVector<Entry> rows;
                    for (const auto &msg : page.messages)
                    {
                        if (msg.senderId != uid) continue;
                        const auto time = QDateTime::fromString(msg.sentAt, Qt::ISODateWithMs);
                        if (!time.isValid()) continue;
                        auto label = msg.isDeleted ? uiText("Deleted") : QString{};
                        if (msg.isDeleted && !msg.deletedBy.isEmpty())
                            label += " · " + msg.deletedBy;
                        rows.push_back({msg.id, time, label, msg.text, {}});
                    }
                    done(std::move(rows), page.hasNextPage ? page.nextCursor : QString{}, false);
                }, [failure](const QString &) { failure(); }, tv);
            return;
        }
        const auto query = section == Notes ? TwitchGql::getAppealComments
                                            : TwitchGql::getAppealActions;
        query(room_, uid_, feed.cursor, token, this,
            [done, section, uid = uid_](GqlModerationActionLogPage page, bool partial) {
                QVector<Entry> rows;
                for (const auto &action : page.actions)
                {
                    if (action.targetId != uid || !action.createdAt.isValid()) continue;
                    auto label = section == Notes ? action.moderatorDisplayName : title(action.category);
                    if (section == Notes && label.isEmpty()) label = action.moderatorLogin;
                    rows.push_back({action.id, action.createdAt, label, action.text, action.category});
                }
                done(std::move(rows), page.hasNextPage ? page.nextCursor : QString{}, false, partial);
            }, failure, tv);
    }

    static QString title(const QString &type)
    {
        if (type == "BAN") return uiText("Ban");
        if (type == "TIMEOUT") return uiText("Timeout");
        if (type == "UNBAN") return uiText("Unban");
        if (type == "UNTIMEOUT") return uiText("Untimeout");
        if (type == "WARN") return uiText("Warning");
        if (type == "ACKNOWLEDGE_WARNING") return uiText("Warning acknowledged");
        if (type == "UNBAN_REQUEST_CREATED") return uiText("Unban request");
        if (type == "UNBAN_REQUEST_APPROVED") return uiText("Request approved");
        if (type == "UNBAN_REQUEST_DENIED") return uiText("Request denied");
        return uiText("Moderation log");
    }

    void receive(int section, QVector<Entry> rows, const QString &cursor, bool failed, bool partial)
    {
        auto &feed = feeds_[section];
        feed.loading = false;
        feed.failed = failed || (!cursor.isEmpty() && feed.cursors.contains(cursor));
        if (feed.failed)
        {
            if (current_ == section) updateControls();
            return;
        }
        if (current_ == section)
        {
            saveOffset();
            if (!feed.cursor.isEmpty() && text_->verticalScrollBar()->value() == 0)
                feed.offsetFromEnd += text_->viewport()->height() / 2;
        }
        feed.partial |= partial;
        feed.cursor = cursor;
        if (!cursor.isEmpty()) feed.cursors.insert(cursor);
        for (auto &row : rows)
        {
            if (row.id.isEmpty() || feed.ids.contains(row.id)) continue;
            feed.ids.insert(row.id);
            feed.entries.push_back(std::move(row));
        }
        std::stable_sort(feed.entries.begin(), feed.entries.end(),
                         [](const Entry &a, const Entry &b) { return a.time < b.time; });
        if (section == Actions)
        {
            int bans = 0, timeouts = 0;
            for (const auto &row : feed.entries)
            {
                bans += row.category == "BAN";
                timeouts += row.category == "TIMEOUT";
            }
            if (!feed.partial)
                totals_->setText(uiText("Bans: %1 · Timeouts: %2").arg(bans).arg(timeouts) +
                                 (cursor.isEmpty() ? QString{} : "  ·  " + uiText("Partial history")));
            else
                totals_->setText(uiText("Partial history"));
        }
        if (current_ == section) render();
        if (section == Chat) seekBan();
    }

    void saveOffset()
    {
        auto *bar = text_->verticalScrollBar();
        feeds_[current_].offsetFromEnd = bar->maximum() - bar->value();
    }

    void updateControls()
    {
        const auto &feed = feeds_[current_];
        more_->setVisible(feed.failed || !feed.cursor.isEmpty());
        more_->setEnabled(!feed.loading);
        more_->setText(feed.failed ? uiText("Retry") : uiText("Earlier entries"));
        QString notice;
        if (feed.failed) notice = uiText("Twitch could not load this history. Check access or retry.");
        else if (feed.partial) notice = uiText("Twitch returned only part of this history.");
        else if (current_ == Chat && banTime_.isValid() && feed.started &&
                 !feed.loading && !beforeBan())
            notice = feed.cursor.isEmpty() ? uiText("No earlier chat message returned by Twitch.")
                                           : uiText("No message before the ban on loaded pages.");
        status_->setText(notice);
        status_->setVisible(!notice.isEmpty());
        QString empty;
        if (!feed.failed && !feed.partial)
        {
            if (!feed.started || feed.loading) empty = uiText("Loading history from Twitch…");
            else if (!feed.cursor.isEmpty()) empty = uiText("No entries on this page. Load earlier entries.");
            else if (current_ == Chat) empty = uiText("Twitch returned no chat messages.");
            else if (current_ == Notes) empty = uiText("No moderator notes on this channel.");
            else empty = uiText("Twitch returned no moderation actions.");
        }
        text_->setPlaceholderText(empty);
    }

    void render()
    {
        rendering_ = true;
        updateControls();
        text_->setUpdatesEnabled(false);
        text_->clear();
        const auto *theme = getTheme();
        auto *doc = text_->document();
        doc->setLayoutEnabled(false);
        QTextCursor out(doc);
        QTextCharFormat muted, normal, accent;
        muted.setForeground(QColor(theme->isLightTheme() ? "#625d72" : "#b0acc2"));
        normal.setForeground(theme->messages.textColors.regular);
        accent.setFontWeight(QFont::DemiBold);
        const bool light = theme->isLightTheme();
        const auto &feed = feeds_[current_];
        const auto *context = current_ == Chat ? beforeBan() : nullptr;
        int focus = -1;
        QDate date;
        for (const auto &row : feed.entries)
        {
            const auto local = row.time.toLocalTime();
            if (date != local.date())
            {
                if (out.position()) out.insertBlock();
                date = local.date();
                out.insertText(date.toString("dd.MM.yyyy"), muted);
            }
            out.insertBlock();
            QTextBlockFormat line;
            line.setTopMargin(4);
            out.setBlockFormat(line);
            if (&row == context)
            {
                focus = out.position();
                accent.setForeground(QColor(light ? "#7043aa" : "#c2b1ff"));
                out.insertText(uiText("Before ban") + "  ·  ", accent);
            }
            out.insertText(local.toString("HH:mm:ss") + "   ", muted);
            if (!row.label.isEmpty())
            {
                const bool red = row.category == "BAN" || row.category == "UNBAN_REQUEST_DENIED";
                const bool green = row.category == "UNBAN" || row.category == "UNTIMEOUT" ||
                                   row.category == "UNBAN_REQUEST_APPROVED";
                const bool amber = row.category == "TIMEOUT" || row.category == "WARN";
                accent.setForeground(QColor(red ? (light ? "#a32939" : "#f29aa5") :
                                           green ? (light ? "#217754" : "#85cfb5") :
                                           amber ? (light ? "#8d6300" : "#edc78d") :
                                                   (light ? "#6345ac" : "#c2b1ff")));
                out.insertText(row.label + "   ", accent);
            }
            if (current_ == Chat && row.body.isEmpty())
                out.insertText(uiText("Twitch withheld the message text."), muted);
            else
                out.insertText(row.body, normal);
        }
        doc->setLayoutEnabled(true);
        auto *scroll = text_->verticalScrollBar();
        scroll->setValue(scroll->maximum() - feed.offsetFromEnd);
        if (focusBan_ && focus >= 0)
        {
            focusBan_ = false;
            QTextCursor cursor(doc);
            cursor.setPosition(focus);
            text_->setTextCursor(cursor);
            text_->ensureCursorVisible();
        }
        text_->setUpdatesEnabled(true);
        rendering_ = false;
    }

    QVector<Entry> fixture(int section, bool older) const
    {
        const auto when = QDateTime::fromString("2026-12-02T01:05:48Z", Qt::ISODate);
        if (section == Notes)
            return {{"n1", when.addDays(-2), "NoteExample", uiText("Previously warned about spoilers."), {}}};
        if (section == Actions)
            return {{"a1", when, uiText("Ban"), "ModExample · " + uiText("Spoilers"), "BAN"},
                    {"a2", when.addDays(-2), uiText("Timeout"), "ModExample · 10 min", "TIMEOUT"}};
        Entry last{"c1", when.addSecs(-3), {}, login_ + " <chat>", {}};
        if (older) return {last, {"c0", when.addDays(-2), {}, "Older #1", {}}};
        return {{"c3", when.addSecs(-122), {}, uiText("Which level is this?"), {}},
                {"c2", when.addSecs(-21), uiText("Deleted"), uiText("The key is behind the door."), {}}, last};
    }

    QLabel *totals_, *status_;
    QTabBar *tabs_;
    QPushButton *more_;
    QTextEdit *text_;
    QString room_, key_, uid_, login_;
    bool preview_, scheduled_ = false, rendering_ = false;
    std::function<bool()> valid_;
    std::function<std::pair<QString, bool>()> token_;
    quint64 generation_ = 0;
    QDateTime banTime_;
    int autoPages_ = 0;
    bool focusBan_ = false;
    int current_ = Chat;
    std::array<Feed, 3> feeds_;
};

}  // namespace chatterino
