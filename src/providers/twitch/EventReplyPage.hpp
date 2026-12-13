#pragma once

#include "common/UiLanguage.hpp"
#include "providers/twitch/AutoModeration.hpp"
#include "providers/twitch/AutoModerationRules.hpp"
#include "providers/twitch/AutoReplyDelay.hpp"
#include "providers/twitch/EventReplies.hpp"
#include "providers/twitch/ReplyVariants.hpp"
#include "providers/twitch/RepeatCommand.hpp"
#include "providers/twitch/api/TwitchGql.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace chatterino::eventreply {

class EventReplyPage : public QWidget
{
public:
    using VerifyRoom = std::function<bool(const QString &, const QString &)>;

    EventReplyPage(QWidget *parent, QString accountId, const QString &sender,
                   VerifyRoom verifyRoom, AutoModerationRewardsFetcher fetchRewards)
        : QWidget(parent)
        , accountId_(std::move(accountId))
        , verifyRoom_(std::move(verifyRoom))
        , fetchRewards_(std::move(fetchRewards))
        , rules_(loadRules(this->accountId_))
    {
        this->setObjectName("EventReplyPage");
        auto *layout = new QVBoxLayout(this);
        auto *scope = new QFormLayout;
        this->channel_ = new QComboBox(this);
        this->channel_->setObjectName("EventReplyChannel");
        this->channel_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        this->channel_->setMinimumContentsLength(12);
        scope->addRow(uiText("Channel"), this->channel_);
        auto *hint = new QLabel(
            uiText("Enable the rule and keep the channel open to respond to live events."), this);
        hint->setObjectName("MutedText");
        hint->setWordWrap(true);
        scope->addRow(hint);
        layout->addLayout(scope);

        auto *split = new QSplitter(this);
        this->rulesList_ = new QListWidget(split);
        this->rulesList_->setObjectName("EventReplyRules");
        this->rulesList_->setWordWrap(true);
        this->rulesList_->setTextElideMode(Qt::ElideNone);
        this->rulesList_->setMinimumWidth(150);
        this->rulesList_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
        auto *scroll = new QScrollArea(split);
        scroll->setObjectName("EventReplyEditorScroll");
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
        this->editor_ = new QWidget(scroll);
        this->editor_->setObjectName("EventReplyEditor");
        scroll->setWidget(this->editor_);
        auto *editorLayout = new QVBoxLayout(this->editor_);
        editorLayout->setContentsMargins(8, 0, 8, 4);
        editorLayout->setSpacing(6);
        this->form_ = new QFormLayout;
        this->form_->setRowWrapPolicy(QFormLayout::WrapLongRows);
        this->form_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        this->kind_ = new QComboBox(this->editor_);
        this->kind_->setObjectName("EventReplyKind");
        for (const auto kind : {Kind::Reward, Kind::PaidSubscription, Kind::GiftBatch, Kind::Raid})
        {
            this->kind_->addItem(kindText(kind), int(kind));
        }
        this->form_->addRow(uiText("Event"), this->kind_);
        this->preset_ = new QComboBox(this->editor_);
        this->preset_->setObjectName("EventReplyPreset");
        this->preset_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        this->form_->addRow(uiText("Preset"), this->preset_);
        this->rewardRow_ = new QWidget(this->editor_);
        auto *rewardLayout = new QHBoxLayout(this->rewardRow_);
        rewardLayout->setContentsMargins(0, 0, 0, 0);
        this->reward_ = new QComboBox(this->rewardRow_);
        this->reward_->setObjectName("EventReplyReward");
        this->reward_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        this->reward_->setMinimumContentsLength(16);
        this->refreshRewards_ = new QPushButton(uiText("Refresh rewards"), this->rewardRow_);
        rewardLayout->addWidget(this->reward_, 1);
        rewardLayout->addWidget(this->refreshRewards_);
        this->form_->addRow(uiText("Reward"), this->rewardRow_);
        this->rewardStatus_ = new QLabel(this->editor_);
        this->rewardStatus_->setObjectName("MutedText");
        this->rewardStatus_->setWordWrap(true);
        this->form_->addRow(this->rewardStatus_);
        this->minimumGifts_ = new QSpinBox(this->editor_);
        this->minimumGifts_->setObjectName("EventReplyGiftMinimum");
        this->minimumGifts_->setRange(1, 10000);
        this->form_->addRow(uiText("Minimum gifts in one batch"), this->minimumGifts_);
        auto *senderLabel = new QLabel(sender, this->editor_);
        senderLabel->setTextFormat(Qt::PlainText);
        this->form_->addRow(uiText("Reply account"), senderLabel);
        this->repeats_ = new QSpinBox(this->editor_);
        this->repeats_->setObjectName("EventReplyRepeats");
        this->repeats_->setRange(1, repeatcommand::MaxMessages);
        this->form_->addRow(uiText("Number of sends"), this->repeats_);
        this->delay_ = new QSpinBox(this->editor_);
        this->delay_->setObjectName("EventReplyDelay");
        this->delay_->setRange(0, autoreply::MaxDelaySeconds);
        this->delay_->setSuffix(uiText(" sec"));
        this->delay_->setSpecialValueText(uiText("No delay"));
        this->delay_->setKeyboardTracking(false);
        this->form_->addRow(uiText("Delay before replying"), this->delay_);
        editorLayout->addLayout(this->form_);

        auto *messageLabel = new QLabel(uiText("Reply variants · one per line"), this->editor_);
        this->text_ = new QPlainTextEdit(this->editor_);
        this->text_->setObjectName("EventReplyText");
        this->text_->setTabChangesFocus(true);
        this->text_->setPlaceholderText(uiText("A reply is picked at random."));
        this->text_->setFixedHeight(this->text_->fontMetrics().lineSpacing() * 2 + 20);
        messageLabel->setBuddy(this->text_);
        editorLayout->addWidget(messageLabel);
        editorLayout->addWidget(this->text_);
        this->tokens_ = new QLabel(this->editor_);
        this->tokens_->setTextFormat(Qt::PlainText);
        this->tokens_->setWordWrap(true);
        this->tokens_->setObjectName("MutedText");
        editorLayout->addWidget(this->tokens_);
        this->preview_ = new QLabel(this->editor_);
        this->preview_->setObjectName("EventReplyPreview");
        this->preview_->setTextFormat(Qt::PlainText);
        this->preview_->setWordWrap(true);
        editorLayout->addWidget(this->preview_);
        this->enabled_ = new QCheckBox(uiText("Enable rule"), this->editor_);
        this->enabled_->setObjectName("EventReplyEnabled");
        editorLayout->addWidget(this->enabled_);
        editorLayout->addStretch();
        split->setChildrenCollapsible(false);
        split->setSizes({235, 510});
        layout->addWidget(split, 1);

        this->footer_ = new QWidget(this);
        this->footer_->setObjectName("EventReplyFooter");
        auto *footerLayout = new QVBoxLayout(this->footer_);
        footerLayout->setContentsMargins(0, 0, 0, 0);
        auto *buttons = new QHBoxLayout;
        this->add_ = new QPushButton(uiText("Add rule"), this->footer_);
        this->add_->setObjectName("EventReplyAdd");
        this->remove_ = new QPushButton(uiText("Remove selected"), this->footer_);
        this->remove_->setObjectName("EventReplyRemove");
        this->save_ = new QPushButton(uiText("Save rules"), this->footer_);
        this->save_->setObjectName("EventReplySave");
        buttons->addWidget(this->add_);
        buttons->addWidget(this->remove_);
        buttons->addStretch();
        buttons->addWidget(this->save_);
        footerLayout->addLayout(buttons);
        this->status_ = new QLabel(this->footer_);
        this->status_->setObjectName("EventReplyStatus");
        this->status_->setTextFormat(Qt::PlainText);
        this->status_->setWordWrap(true);
        this->status_->hide();
        footerLayout->addWidget(this->status_);
        layout->addWidget(this->footer_);

        connect(this->channel_, &QComboBox::currentIndexChanged, this, [this] {
            this->loadRoom(0);
            this->showStatus({});
        });
        connect(this->rulesList_, &QListWidget::currentRowChanged, this, [this](int row) {
            this->active_ = row >= 0 ? this->rows_[row] : -1;
            this->loadSelection();
            this->showStatus({});
        });
        connect(this->kind_, &QComboBox::currentIndexChanged, this, [this] {
            this->changeKind();
        });
        connect(this->preset_, &QComboBox::activated, this, [this] {
            this->changePreset();
        });
        connect(this->reward_, &QComboBox::currentIndexChanged, this, [this] {
            this->edit([this](Rule &rule) { rule.rewardId = this->reward_->currentData().toString(); });
        });
        connect(this->minimumGifts_, &QSpinBox::valueChanged, this, [this](int value) {
            this->edit([value](Rule &rule) { rule.minimumGifts = value; });
        });
        connect(this->repeats_, &QSpinBox::valueChanged, this, [this](int value) {
            this->edit([value](Rule &rule) { rule.repeats = value; });
        });
        connect(this->delay_, &QSpinBox::valueChanged, this, [this](int value) {
            this->edit([value](Rule &rule) { rule.delaySeconds = value; });
        });
        connect(this->text_, &QPlainTextEdit::textChanged, this, [this] {
            this->edit([this](Rule &rule) {
                replyvariants::readEditor(this->text_->toPlainText(), rule.text, rule.replyVariants);
            });
        });
        connect(this->enabled_, &QCheckBox::toggled, this, [this](bool checked) {
            this->edit([checked](Rule &rule) { rule.enabled = checked; });
        });
        connect(this->refreshRewards_, &QPushButton::clicked, this, [this] {
            this->requestRewards(true);
        });
        connect(this->add_, &QPushButton::clicked, this, [this] {
            const auto room = this->room();
            if (room.isEmpty() || !this->verifyRoom_(this->channel_->currentText(), room))
            {
                return;
            }
            this->dirtyRooms_.insert(room);
            this->rules_.append(Rule{.roomId = room, .kind = Kind::Reward});
            this->loadRoom(this->rows_.size());
            this->showStatus({});
            this->kind_->setFocus();
        });
        connect(this->remove_, &QPushButton::clicked, this, [this] {
            if (this->active_ < 0)
            {
                return;
            }
            this->dirtyRooms_.insert(this->room());
            this->rules_.removeAt(this->active_);
            this->loadRoom(this->rulesList_->currentRow());
            this->showStatus({});
        });
        connect(this->save_, &QPushButton::clicked, this, [this] {
            if (!this->verifyRoom_(this->channel_->currentText(), this->room()))
            {
                this->showStatus(uiText("Event reply rules could not be saved."));
                return;
            }
            for (const auto &room : this->dirtyRooms_)
            {
                const auto channel = this->rooms_.key(room);
                if (channel.isEmpty() || !this->verifyRoom_(channel, room))
                {
                    this->showStatus(uiText("Event reply rules could not be saved."));
                    return;
                }
            }
            const auto error = saveRules(this->accountId_, this->rules_);
            if (error.isEmpty())
            {
                this->dirtyRooms_.clear();
                this->rules_ = loadRules(this->accountId_);
                this->loadSelection();
            }
            this->showStatus(error.isEmpty() ? uiText("Auto-reply rules saved.") : error);
        });
        this->loadRoom(0);
    }

    QWidget *footer() const
    {
        return this->footer_;
    }

    void setRooms(const QHash<QString, QString> &rooms)
    {
        if (this->rooms_ == rooms)
        {
            return;
        }
        const auto previousRoom = this->room();
        const auto previousRow = this->rulesList_->currentRow();
        this->rooms_ = rooms;
        auto names = rooms.keys();
        names.sort(Qt::CaseInsensitive);
        {
            const QSignalBlocker guard(this->channel_);
            this->channel_->clear();
            for (const auto &name : names)
            {
                this->channel_->addItem(name, rooms.value(name));
            }
            const int index = this->channel_->findData(previousRoom);
            if (index >= 0)
            {
                this->channel_->setCurrentIndex(index);
            }
        }
        this->loadRoom(this->room() == previousRoom ? previousRow : 0);
    }

    void setOpen(bool open)
    {
        this->open_ = open;
        this->requestRewards(false);
    }

private:
    static QString kindText(Kind kind)
    {
        switch (kind)
        {
            case Kind::Reward: return uiText("Reward redemption");
            case Kind::PaidSubscription: return uiText("Paid subscription");
            case Kind::GiftBatch: return uiText("Community gift");
            case Kind::Raid: return uiText("Incoming raid");
        }
        return {};
    }

    QString room() const { return this->channel_->currentData().toString(); }

    void showStatus(const QString &message)
    {
        this->status_->setText(message);
        this->status_->setVisible(!message.isEmpty());
    }

    void setRowVisible(QWidget *field, bool visible)
    {
        this->form_->labelForField(field)->setVisible(visible);
        field->setVisible(visible);
    }

    void changeKind()
    {
        this->edit([this](Rule &rule) {
            const auto kind = Kind(this->kind_->currentData().toInt());
            if (kind == rule.kind)
            {
                return;
            }
            rule.kind = kind;
            rule.rewardId.clear();
        });
        if (!this->loading_)
        {
            this->loadSelection();
        }
    }

    void changePreset()
    {
        if (this->active_ < 0)
        {
            return;
        }
        auto &rule = this->rules_[this->active_];
        const auto id = this->preset_->currentData().toString();
        if (id.isEmpty())
        {
            rule = resolve(rule).value_or(rule);
            rule.presetId.clear();
        }
        else
        {
            for (const auto &preset : presets(rule.roomId))
            {
                if (preset.id == id)
                {
                    const bool enabled = rule.enabled;
                    rule = preset.rule;
                    rule.presetId = id;
                    rule.enabled = enabled;
                    break;
                }
            }
        }
        this->dirtyRooms_.insert(rule.roomId);
        this->showStatus({});
        this->refreshRowTitles();
        this->loadSelection();
    }

    template <typename Edit>
    void edit(Edit update)
    {
        if (this->loading_ || this->active_ < 0)
        {
            return;
        }
        auto &rule = this->rules_[this->active_];
        update(rule);
        this->dirtyRooms_.insert(rule.roomId);
        this->showStatus({});
        this->refreshRowTitles();
        this->showPreview();
    }

    void loadRoom(qsizetype preferred)
    {
        const QSignalBlocker guard(this->rulesList_);
        this->rows_.clear();
        const auto room = this->room();
        for (qsizetype index = 0; index < this->rules_.size(); ++index)
        {
            if (this->rules_[index].roomId == room)
            {
                this->rows_.append(index);
            }
        }
        this->rulesList_->clear();
        for (qsizetype i = 0; i < this->rows_.size(); ++i)
        {
            this->rulesList_->addItem(QString{});
        }
        const auto row = this->rows_.isEmpty() ? -1
            : int(std::clamp(preferred, qsizetype(0), this->rows_.size() - 1));
        this->rulesList_->setCurrentRow(row);
        this->active_ = row >= 0 ? this->rows_[row] : -1;
        this->refreshRowTitles();
        this->loadSelection();
        this->add_->setEnabled(!room.isEmpty());
        this->save_->setEnabled(!room.isEmpty());
    }

    void refreshRowTitles()
    {
        const auto catalog = this->catalogs_.constFind(this->room());
        for (qsizetype row = 0; row < this->rows_.size(); ++row)
        {
            const auto &rule = this->rules_[this->rows_[row]];
            QString title = kindText(rule.kind);
            if (rule.kind == Kind::Reward && catalog != this->catalogs_.cend())
            {
                for (const auto &reward : catalog->choices)
                {
                    if (reward.first == rule.rewardId)
                    {
                        title = reward.second;
                        break;
                    }
                }
            }
            this->rulesList_->item(int(row))->setText(
                title + u'\n' + uiText(rule.enabled ? "Enabled" : "Disabled"));
        }
    }

    void loadSelection()
    {
        const bool valid = this->active_ >= 0;
        this->editor_->setEnabled(valid);
        this->remove_->setEnabled(valid);
        const auto rule = valid ? this->rules_[this->active_] : Rule{};
        const auto effective = valid ? resolve(rule) : std::nullopt;
        const auto shown = effective.value_or(rule);
        const bool linked = !rule.presetId.isEmpty();
        this->loading_ = true;
        this->kind_->setCurrentIndex(this->kind_->findData(int(shown.kind)));
        this->repeats_->setValue(shown.repeats);
        this->delay_->setValue(shown.delaySeconds);
        this->minimumGifts_->setValue(shown.minimumGifts);
        this->text_->setPlainText(replyvariants::editorText(shown.text, shown.replyVariants));
        this->enabled_->setChecked(rule.enabled);
        this->preset_->clear();
        this->preset_->addItem(uiText("Manual settings"), QString{});
        for (const auto &preset : presets(this->room()))
        {
            this->preset_->addItem(preset.title, preset.id);
        }
        if (linked && this->preset_->findData(rule.presetId) < 0)
        {
            this->preset_->addItem(uiText("Preset unavailable"), rule.presetId);
        }
        this->preset_->setCurrentIndex(this->preset_->findData(rule.presetId));
        this->setRowVisible(this->preset_, linked || this->preset_->count() > 1);
        this->kind_->setEnabled(!linked);
        this->minimumGifts_->setEnabled(!linked);
        this->repeats_->setEnabled(!linked);
        this->delay_->setEnabled(!linked);
        this->reward_->setEnabled(!linked);
        this->text_->setReadOnly(linked);
        this->setRowVisible(this->rewardRow_, shown.kind == Kind::Reward);
        this->setRowVisible(this->minimumGifts_, shown.kind == Kind::GiftBatch);
        this->fillRewardPicker(shown.rewardId);
        this->loading_ = false;
        this->showPreview();
        this->requestRewards(false);
    }

    void fillRewardPicker(const QString &chosen)
    {
        const QSignalBlocker guard(this->reward_);
        this->reward_->clear();
        this->reward_->addItem(uiText("Choose a reward"), QString{});
        const auto catalog = this->catalogs_.value(this->room());
        for (const auto &reward : catalog.choices)
        {
            this->reward_->addItem(reward.second, reward.first);
        }
        if (!chosen.isEmpty() && this->reward_->findData(chosen) < 0)
        {
            this->reward_->addItem(uiText("Saved reward"), chosen);
        }
        this->reward_->setCurrentIndex(this->reward_->findData(chosen));
        this->refreshRewards_->setEnabled(this->fetchRewards_ && !catalog.pending);
        QString status;
        if (catalog.pending)
        {
            status = uiText("Loading rewards...");
        }
        else if (catalog.failed)
        {
            status = uiText("Unable to load rewards.");
        }
        else if (catalog.loaded && catalog.choices.isEmpty())
        {
            status = uiText("No custom rewards found.");
        }
        this->rewardStatus_->setText(status);
        this->rewardStatus_->setVisible(!status.isEmpty() && this->active_ >= 0 &&
            this->kind_->currentData().toInt() == int(Kind::Reward));
    }

    void requestRewards(bool force)
    {
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
        if ((!this->open_ && !force) || !this->fetchRewards_ || this->active_ < 0 ||
            this->kind_->currentData().toInt() != int(Kind::Reward))
        {
            return;
        }
        const auto name = this->channel_->currentText();
        const auto room = this->room();
        if (!this->verifyRoom_(name, room))
        {
            return;
        }
        auto &catalog = this->catalogs_[room];
        if (catalog.pending || (!force && (catalog.loaded || catalog.failed)))
        {
            return;
        }
        catalog.pending = true;
        this->fillRewardPicker(this->reward_->currentData().toString());
        const QPointer<EventReplyPage> guard(this);
        this->fetchRewards_(name,
            [guard, name, room](GqlChannelPointRewards result) {
                if (!guard)
                {
                    return;
                }
                auto &catalog = guard->catalogs_[room];
                catalog.pending = false;
                catalog.failed = result.channelId != room || !guard->verifyRoom_(name, room);
                if (!catalog.failed)
                {
                    catalog.loaded = true;
                    catalog.choices.clear();
                    for (const auto &reward : result.rewards)
                    {
                        if (!reward.isAutomatic && automoderation::rewardId(reward.id))
                        {
                            catalog.choices.append({reward.id, reward.title});
                        }
                    }
                }
                guard->rewardUpdate(room);
            },
            [guard, room](const QString &) {
                if (guard)
                {
                    auto &catalog = guard->catalogs_[room];
                    catalog.pending = false;
                    catalog.failed = true;
                    guard->rewardUpdate(room);
                }
            });
#else
        Q_UNUSED(force);
#endif
    }

    void rewardUpdate(const QString &room)
    {
        if (this->room() == room)
        {
            this->fillRewardPicker(this->reward_->currentData().toString());
            this->refreshRowTitles();
        }
    }

    void showPreview()
    {
        const bool selected = this->active_ >= 0;
        this->tokens_->setVisible(selected);
        this->preview_->setVisible(selected);
        if (!selected)
        {
            return;
        }
        const auto kind = Kind(this->kind_->currentData().toInt());
        QString user = QStringLiteral("viewer");
        int count = 0;
        QString variables = QStringLiteral("{user}");
        if (kind == Kind::GiftBatch)
        {
            user = QStringLiteral("gifter");
            count = 7;
            variables += QStringLiteral(", {count}");
        }
        else if (kind == Kind::Raid)
        {
            user = QStringLiteral("raidchannel");
            count = 42;
            variables = QStringLiteral("{raider}, {viewers}");
        }
        this->tokens_->setText(uiText("Available variables · %1").arg(variables));
        const auto &rule = this->rules_[this->active_];
        if (!rule.presetId.isEmpty() && !resolve(rule))
        {
            this->preview_->setText(uiText("Preset unavailable"));
            return;
        }
        QString first;
        QStringList variants;
        replyvariants::readEditor(this->text_->toPlainText(), first, variants);
        const auto sample = eventreply::render(first,
            Event{.kind = kind, .roomId = rule.roomId, .user = user, .count = count,
                  .rewardId = this->reward_->currentData().toString()});
        if (sample.isEmpty())
        {
            this->preview_->setText(uiText("Write a message to preview the reply."));
            return;
        }
        const auto previewTitle = kind == Kind::GiftBatch && count < this->minimumGifts_->value()
            ? uiText("Preview · %1 test gifts are below the threshold").arg(count)
            : uiText("Preview · %1 messages").arg(this->repeats_->value());
        this->preview_->setText(previewTitle + u'\n' + sample);
    }

    struct RewardCatalog {
        bool pending = false;
        bool loaded = false;
        bool failed = false;
        QList<QPair<QString, QString>> choices;
    };

    QString accountId_;
    VerifyRoom verifyRoom_;
    AutoModerationRewardsFetcher fetchRewards_;
    QHash<QString, QString> rooms_;
    QHash<QString, RewardCatalog> catalogs_;
    QSet<QString> dirtyRooms_;
    Rules rules_;
    QList<qsizetype> rows_;
    qsizetype active_ = -1;
    bool loading_ = false;
    bool open_ = false;
    QWidget *editor_;
    QWidget *footer_;
    QWidget *rewardRow_;
    QFormLayout *form_;
    QComboBox *channel_;
    QComboBox *kind_;
    QComboBox *preset_;
    QComboBox *reward_;
    QListWidget *rulesList_;
    QLabel *rewardStatus_;
    QLabel *tokens_;
    QLabel *preview_;
    QLabel *status_;
    QSpinBox *minimumGifts_;
    QSpinBox *repeats_;
    QSpinBox *delay_;
    QPlainTextEdit *text_;
    QCheckBox *enabled_;
    QPushButton *refreshRewards_;
    QPushButton *add_;
    QPushButton *remove_;
    QPushButton *save_;
};

}  // namespace chatterino::eventreply
