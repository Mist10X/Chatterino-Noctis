// SPDX-License-Identifier: MIT
#pragma once

#include "common/UiLanguage.hpp"
#include "providers/twitch/BulkModeration.hpp"
#include "providers/twitch/LiveRestriction.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/api/TimedChatRestriction.hpp"
#include "singletons/Theme.hpp"

#include <QComboBox>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace chatterino::bulkmoderation {

class Page final : public QWidget
{
public:
    using Credentials = std::function<std::pair<QString, bool>()>;

    Page(QWidget *parent, std::shared_ptr<TwitchChannel> channel, QString room, QString actor,
         bool fixture, std::function<bool()> valid, Credentials credentials)
        : QWidget(parent)
        , channel_(std::move(channel))
        , room_(std::move(room))
        , actor_(std::move(actor))
        , preview_(fixture)
        , valid_(std::move(valid))
        , credentials_(std::move(credentials))
        , name_(fixture ? QStringLiteral("example_channel") : channel_->getName())
    {
        setObjectName("BulkModerationPage");
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 3, 0, 0);
        layout->setSpacing(8);
        auto *title = new QHBoxLayout;
        back = button("BulkBack", uiText("Back to panel"));
        title->addWidget(back);
        auto *heading = new QLabel(uiText("Bulk moderation"), this);
        heading->setObjectName("BulkHeading");
        title->addWidget(heading);
        title->addStretch();
        layout->addLayout(title);

        filters_ = new QWidget(this);
        auto *inputs = new QVBoxLayout(filters_);
        inputs->setContentsMargins(0, 0, 0, 0);
        auto *search = new QHBoxLayout;
        term_ = new QLineEdit(filters_);
        term_->setObjectName("BulkQuery");
        term_->setMaxLength(100);
        term_->setPlaceholderText(uiText("Word or phrase from chat"));
        term_->setClearButtonEnabled(true);
        search->addWidget(term_, 1);
        mode_ = new QComboBox(filters_);
        mode_->addItems({uiText("Whole word"), uiText("Contains")});
        search->addWidget(mode_);
        find_ = button("BulkFind", uiText("Find matches"));
        search->addWidget(find_);
        inputs->addLayout(search);

        auto *range = new QHBoxLayout;
        range->addWidget(new QLabel(uiText("Latest authors"), filters_));
        limit_ = number("BulkLimit", 50, 10);
        range->addWidget(limit_);
        range->addSpacing(8);
        range->addWidget(new QLabel(uiText("Time range"), filters_));
        window_ = new QComboBox(filters_);
        for (const int minutes : {1, 3, 5, 10, 15, 30, 60})
            window_->addItem(uiText("%1 min").arg(minutes), minutes);
        window_->setCurrentIndex(2);
        range->addWidget(window_);
        range->addStretch();
        inputs->addLayout(range);
        auto *actionRow = new QHBoxLayout;
        action_ = new QComboBox(filters_);
        action_->setObjectName("BulkAction");
        action_->addItems({uiText("Timeout"), uiText("Delete message"), uiText("Permanent ban")});
        actionRow->addWidget(action_);
        duration_ = number("BulkDuration", 1209600, 10);
        actionRow->addWidget(duration_);
        unit_ = new QComboBox(filters_);
        unit_->addItem(uiText("sec"), 1);
        unit_->addItem(uiText("min"), 60);
        unit_->addItem(uiText("hr"), 3600);
        unit_->addItem(uiText("days"), 86400);
        unit_->setCurrentIndex(1);
        actionRow->addWidget(unit_);
        reason_ = new QLineEdit(filters_);
        reason_->setPlaceholderText(uiText("Reason (optional)"));
        reason_->setMaxLength(200);
        actionRow->addWidget(reason_, 1);
        inputs->addLayout(actionRow);
        layout->addWidget(filters_);

        status_ = new QLabel(this);
        status_->setObjectName("BulkStatus");
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        layout->addWidget(status_);
        table_ = new QTableWidget(0, 4, this);
        table_->setObjectName("BulkMatches");
        table_->setHorizontalHeaderLabels({uiText("Author"), uiText("Time"),
                                          uiText("Matching message"), uiText("Status")});
        table_->setSelectionMode(QAbstractItemView::NoSelection);
        table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table_->setAlternatingRowColors(true);
        table_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        table_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        table_->verticalHeader()->hide();
        auto *header = table_->horizontalHeader();
        header->setMinimumSectionSize(46);
        header->setSectionResizeMode(QHeaderView::ResizeToContents);
        header->setSectionResizeMode(2, QHeaderView::Stretch);
        table_->verticalHeader()->setMinimumSectionSize(fontMetrics().height() + 14);
        layout->addWidget(table_, 1);
        auto *footer = new QHBoxLayout;
        all_ = button("BulkAll", uiText("Clear selection"));
        footer->addWidget(all_);
        footer->addStretch();
        typed_ = new QLineEdit(this);
        typed_->setObjectName("BulkConfirmChannel");
        typed_->setPlaceholderText(uiText("Type the channel name"));
        typed_->setMaxLength(30);
        footer->addWidget(typed_, 1);
        cancel_ = button("BulkCancel", uiText("Cancel"));
        footer->addWidget(cancel_);
        apply_ = button("BulkApply", {});
        footer->addWidget(apply_);
        layout->addLayout(footer);

        connect(term_, &QLineEdit::textChanged, this, [this] { clear(); });
        connect(term_, &QLineEdit::returnPressed, this, [this] { if (find_->isEnabled()) searchChat(); });
        connect(limit_, &QSpinBox::valueChanged, this, [this] { clear(); });
        for (auto *combo : {window_, mode_})
            connect(combo, &QComboBox::currentIndexChanged, this, [this] { clear(); });
        connect(action_, &QComboBox::currentIndexChanged, this, [this] {
            duration_->setVisible(action() == Action::Timeout);
            unit_->setVisible(action() == Action::Timeout);
            reason_->setVisible(action() != Action::Remove);
            updateSelection();
        });
        connect(unit_, &QComboBox::currentIndexChanged, this, [this] {
            duration_->setMaximum(1209600 / unit_->currentData().toInt());
        });
        duration_->setMaximum(20160);
        connect(typed_, &QLineEdit::textChanged, this, [this] {
            if (confirming_ && action() == Action::Ban)
                apply_->setEnabled(typed_->text().trimmed().compare(name_, Qt::CaseInsensitive) == 0);
        });
        connect(find_, &QPushButton::clicked, this, [this] { searchChat(); });
        connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
            if (item->column() == 0 && !running_ && !finished_) updateSelection();
        });
        connect(header, &QHeaderView::sectionResized, this, [this](int col) {
            if (col == 2) fitRows();
        });
        connect(all_, &QPushButton::clicked, this, [this] {
            const bool selectAll = checked().size() != rows_.size();
            const QSignalBlocker block(table_);
            for (int i = 0; i < rows_.size(); ++i)
                table_->item(i, 0)->setCheckState(selectAll ? Qt::Checked : Qt::Unchecked);
            updateSelection();
        });
        connect(cancel_, &QPushButton::clicked, this, [this] {
            if (!running_) { enableReview(); return; }
            stopping_ = true;
            cancel_->setEnabled(false);
            status_->setText(uiText("Stopping after the current request…"));
            if (!sending_) finish();
        });
        connect(apply_, &QPushButton::clicked, this, [this] {
            if (finished_ || running_ || !authorized()) return;
            if (!age_.isValid() || age_.hasExpired(90000))
            {
                clear();
                status_->setText(uiText("Selection expired. Search again."));
                return;
            }
            if (!confirming_) confirm();
            else if (action() != Action::Ban || typed_->text().trimmed().compare(name_, Qt::CaseInsensitive) == 0)
                start();
        });
        clear();
    }

    QPushButton *back = nullptr;

    void openPage()
    {
        if (!finished_) clear();
        term_->setFocus();
    }

    void leave()
    {
        if (!running_) clear();
    }

private:
    QPushButton *button(const char *id, const QString &caption)
    {
        auto *b = new QPushButton(caption, this);
        b->setObjectName(id);
        b->setAutoDefault(false);
        return b;
    }

    QSpinBox *number(const char *id, int max, int value)
    {
        auto *spin = new QSpinBox(filters_);
        spin->setObjectName(id);
        spin->setRange(1, max);
        spin->setValue(value);
        spin->setAlignment(Qt::AlignCenter);
        return spin;
    }

    Action action() const { return static_cast<Action>(action_->currentIndex()); }
    bool authorized() const { return isVisible() && (preview_ || valid_()); }

    void clear()
    {
        if (running_) return;
        rows_.clear();
        age_.invalidate();
        table_->setRowCount(0);
        find_->setEnabled(!term_->text().trimmed().isEmpty());
        enableReview();
    }

    void enableReview()
    {
        confirming_ = finished_ = false;
        typed_->clear();
        typed_->hide();
        filters_->setEnabled(true);
        table_->setEnabled(true);
        cancel_->hide();
        cancel_->setEnabled(true);
        back->setEnabled(true);
        apply_->show();
        updateSelection();
    }

    QVector<int> checked() const
    {
        QVector<int> result;
        for (int i = 0; i < rows_.size(); ++i)
            if (const auto *item = table_->item(i, 0); item && item->checkState() == Qt::Checked)
                result.append(i);
        return result;
    }

    void updateSelection()
    {
        if (running_ || finished_ || confirming_) return;
        const auto count = checked().size();
        all_->setVisible(!rows_.isEmpty());
        all_->setText(count == rows_.size() ? uiText("Clear selection") : uiText("Select all"));
        apply_->setText(uiText("Review selection (%1)").arg(count));
        apply_->setEnabled(count > 0);
        status_->setText(!age_.isValid() ? uiText("Search recent live chat. Broadcaster, moderators, VIPs and your account are excluded.") :
            rows_.isEmpty() ? uiText("No matches in the loaded live chat.") :
            (action() == Action::Remove ? uiText("One matching message per author will be deleted.") :
             uiText("One row per author. Uncheck anyone you want to exclude.")));
    }

    void fitRows()
    {
        const auto w = std::max(40, table_->columnWidth(2) - 16);
        for (int i = 0; i < table_->rowCount(); ++i)
            if (auto *label = qobject_cast<QLabel *>(table_->cellWidget(i, 2)))
                table_->setRowHeight(i, std::max(label->fontMetrics().height() + 16,
                                                label->heightForWidth(w) + 10));
    }

    std::vector<MessagePtr> fixture() const
    {
        std::vector<MessagePtr> result;
        const auto now = QDateTime::currentDateTimeUtc();
        const QStringList bodies{uiText("Is this a spoiler?"), uiText("Spoiler in the next scene"),
            uiText("Spoiler in the next scene"), uiText("Please hide the spoiler"),
            uiText("Spoiler in the next scene")};
        for (int i = 0; i < bodies.size(); ++i)
        {
            auto m = std::make_shared<Message>();
            m->userID = QString::number(101 + (i == 2 ? 1 : i));
            m->loginName = QStringList{"acorn", "river", "river", "lime", "melon"}.at(i);
            m->channelName = name_;
            m->id = "test-" + QString::number(i);
            m->messageText = bodies[i];
            m->serverReceivedTime = now.addSecs(-90 + 10 * i);
            result.push_back(m);
        }
        return result;
    }

    void searchChat()
    {
        if (!authorized() || confirming_ || running_) return;
        const auto snapshot = preview_ ? fixture() : channel_->getMessageSnapshot();
        clear();
        rows_ = bulkmoderation::select(snapshot, name_, room_, actor_, term_->text(),
            mode_->currentIndex() == 0, window_->currentData().toInt(), limit_->value(),
            QDateTime::currentDateTimeUtc());
        age_.start();
        {
            const QSignalBlocker block(table_);
            table_->setRowCount(int(rows_.size()));
            for (int i = 0; i < rows_.size(); ++i)
            {
                const auto &m = rows_[i];
                auto *user = new QTableWidgetItem(m.login);
                user->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
                user->setCheckState(Qt::Checked);
                table_->setItem(i, 0, user);
                table_->setItem(i, 1, new QTableWidgetItem(m.sent.toLocalTime().toString("HH:mm:ss")));
                auto *body = new QLabel(table_);
                body->setFont(table_->font());
                body->setTextFormat(Qt::RichText);
                body->setWordWrap(true);
                body->setMargin(5);
                body->setMinimumWidth(1);
                const QString accent = getTheme()->isLightTheme() ? "#8b4600" : "#ffd08b";
                body->setText(m.body.first(m.start).toHtmlEscaped() + "<b style='color:" +
                    accent + "'>" + m.body.mid(m.start, m.length).toHtmlEscaped() + "</b>" +
                    m.body.sliced(m.start + m.length).toHtmlEscaped());
                table_->setCellWidget(i, 2, body);
                table_->setItem(i, 3, new QTableWidgetItem(uiText("Ready")));
            }
        }
        updateSelection();
        QTimer::singleShot(0, this, [this] { fitRows(); });
    }

    void confirm()
    {
        queue_ = checked();
        if (queue_.isEmpty()) return;
        confirming_ = true;
        filters_->setEnabled(false);
        all_->hide();
        table_->setEnabled(false);
        typed_->setVisible(action() == Action::Ban);
        cancel_->setText(uiText("Cancel"));
        cancel_->show();
        const auto label = action_->currentText() + (action() == Action::Timeout
            ? " · " + duration_->text() + " " + unit_->currentText() : QString{});
        status_->setText(uiText("%1 · %2 · Selected authors: %3").arg(name_, label).arg(queue_.size()) +
            (action() == Action::Ban ? "  " + uiText("Confirm by typing the channel name.") : QString{}));
        apply_->setText(uiText("Confirm action"));
        apply_->setEnabled(false);
        QTimer::singleShot(400, this, [this, token = ++generation_] {
            if (token == generation_ && confirming_ && action() != Action::Ban)
                apply_->setEnabled(true);
        });
        if (action() == Action::Ban) typed_->setFocus();
    }


    bool stillEligible(const Match &item) const
    {
        if (preview_) return true;
        if (!unchanged(item, channel_->findMessageByID(item.message), name_, room_, actor_)) return false;
        if (const auto fact = liveRestriction::lookup(actor_, room_, item.user);
            fact && (fact->kind != liveRestriction::Kind::Lift || fact->at >= item.sent)) return false;
        for (const auto &m : channel_->getMessageSnapshot())
            if (m && m->userID == item.user && m->serverReceivedTime >= item.sent &&
                m->channelName.compare(name_, Qt::CaseInsensitive) == 0 && protectedRole(*m)) return false;
        return true;
    }

    void start()
    {
        const auto key = room_ + "/" + actor_;
        if (active_.value(key))
        {
            status_->setText(uiText("A batch is already running on this channel."));
            return;
        }
        if (queue_.isEmpty() || queue_ != checked()) { enableReview(); return; }
        active_.insert(key, this);
        running_ = true;
        confirming_ = stopping_ = sending_ = false;
        ++generation_;
        progress_ = applied_ = 0;
        typed_->hide();
        cancel_->setText(uiText("Stop"));
        back->setEnabled(false);
        apply_->hide();
        table_->setEnabled(true);
        for (int i = 0; i < table_->rowCount(); ++i)
        {
            auto *user = table_->item(i, 0);
            user->setFlags(Qt::ItemIsEnabled);
            table_->item(i, 3)->setText(queue_.contains(i) ? uiText("Queued") : uiText("Excluded"));
        }
        next();
    }

    bool current(int generation) const
    {
        return generation == generation_ && running_ && !stopping_ && authorized();
    }

    void next()
    {
        if (!running_) return;
        if (!authorized() || stopping_ || progress_ == queue_.size() || age_.hasExpired(180000))
        {
            finish();
            return;
        }
        const int row = queue_[progress_];
        auto *cell = table_->item(row, 3);
        cell->setText(uiText("Checking…"));
        table_->scrollToItem(cell);
        status_->setText(uiText("Checking %1 of %2 · Applied: %3").arg(progress_ + 1).arg(queue_.size()).arg(applied_));
        const auto &item = rows_[row];
        if (!stillEligible(item)) { result(uiText("Skipped"), false); return; }
        QPointer<Page> self(this);
        auto checkedStatus = [self, run = generation_, row](std::optional<bool> clear) {
            if (!self || run != self->generation_ || !self->running_) return;
            if (!self->current(run)) { self->finish(); return; }
            if (!clear) { self->result(uiText("Not verified"), false, true); return; }
            if (!*clear) { self->result(uiText("Already restricted"), false); return; }
            if (!self->stillEligible(self->rows_[row])) { self->result(uiText("Skipped"), false); return; }
            self->send(row);
        };
        if (preview_)
        {
            QTimer::singleShot(75, this, [checkedStatus, row] { checkedStatus(row != 1); });
            return;
        }
        const auto [token, tv] = credentials_();
        if (token.isEmpty()) { checkedStatus(std::nullopt); return; }
        TwitchGql::getTimedChatRestriction(room_, item.user, token,
            [checkedStatus](GqlChatRestrictionStatus state, QDateTime) {
                checkedStatus(!state.permanentlyBanned && !state.timeoutExpiresAt.isValid());
            }, [checkedStatus](const QString &) { checkedStatus(std::nullopt); }, tv);
    }

    void send(int row)
    {
        sending_ = true;
        table_->item(row, 3)->setText(uiText("Sending…"));
        QPointer<Page> self(this);
        const auto complete = [self, run = generation_](bool ok, bool skip) {
            if (!self || run != self->generation_ || !self->running_) return;
            self->result(ok ? uiText("Applied") : skip ? uiText("Skipped") : uiText("Not confirmed"), ok, !ok && !skip);
        };
        if (preview_)
        {
            QTimer::singleShot(30, this, [complete] { complete(true, false); });
            return;
        }
        const auto &item = rows_[row];
        if (action() == Action::Remove)
        {
            // Helix treats an empty message ID as a request to clear the entire chat.
            if (item.message.trimmed().isEmpty()) { complete(false, true); return; }
            getHelix()->deleteChatMessages(room_, actor_, item.message,
                [complete] { complete(true, false); },
                [complete](HelixDeleteChatMessagesError error, const QString &) {
                    complete(false, error == HelixDeleteChatMessagesError::MessageUnavailable);
                });
            return;
        }
        auto duration = seconds(duration_->value(), unit_->currentData().toInt());
        if (action() == Action::Ban) duration.reset();
        else if (action() != Action::Timeout || !duration) { complete(false, false); return; }
        getHelix()->banUser(room_, actor_, item.user, duration, reason_->text().trimmed(),
            [complete] { complete(true, false); },
            [complete](HelixBanUserError error, const QString &) {
                complete(false, error == HelixBanUserError::TargetBanned ||
                                error == HelixBanUserError::CannotBanUser);
            });
    }

    void result(const QString &label, bool applied, bool halt = false)
    {
        sending_ = false;
        table_->item(queue_[progress_++], 3)->setText(label);
        if (applied) ++applied_;
        if (halt || stopping_ || progress_ == queue_.size()) { finish(halt); return; }
        QTimer::singleShot(preview_ ? 35 : 350, this, [this, run = generation_] {
            if (run == generation_) next();
        });
    }

    void finish(bool failure = false)
    {
        ++generation_;
        active_.remove(room_ + "/" + actor_);
        finished_ = true;
        running_ = sending_ = false;
        for (int n = progress_; n < queue_.size(); ++n)
            table_->item(queue_[n], 3)->setText(uiText("Not sent"));
        status_->setText((failure ? uiText("Stopped. Check Twitch access and the moderation log.") + " " : QString{}) +
            uiText("Applied: %1 · Skipped or unconfirmed: %2 · Not sent: %3")
                .arg(applied_).arg(progress_ - applied_).arg(queue_.size() - progress_));
        filters_->setEnabled(true);
        back->setEnabled(true);
        cancel_->hide();
    }

    void hideEvent(QHideEvent *event) override
    {
        if (running_)
        {
            stopping_ = true;
            if (!sending_) finish();
        }
        QWidget::hideEvent(event);
    }

    inline static QHash<QString, QPointer<Page>> active_;
    std::shared_ptr<TwitchChannel> channel_;
    QString room_, actor_;
    bool preview_;
    std::function<bool()> valid_;
    Credentials credentials_;
    QString name_;
    QWidget *filters_{};
    QLabel *status_{};
    QLineEdit *term_{}, *reason_{}, *typed_{};
    QSpinBox *duration_{}, *limit_{};
    QComboBox *mode_{}, *window_{}, *unit_{}, *action_{};
    QPushButton *find_{}, *all_{}, *apply_{}, *cancel_{};
    QTableWidget *table_{};
    QVector<Match> rows_;
    QVector<int> queue_;
    QElapsedTimer age_;
    bool confirming_ = false, running_ = false, stopping_ = false, finished_ = false, sending_ = false;
    int generation_ = 0, progress_ = 0, applied_ = 0;
};

} // namespace chatterino::bulkmoderation
