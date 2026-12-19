// SPDX-License-Identifier: MIT
#pragma once

#include "common/UiLanguage.hpp"
#include "providers/twitch/AntiSpam.hpp"

#include <QBoxLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QWidget>

namespace chatterino::automoderation {

class AntiSpamPage final : public QWidget
{
public:
    explicit AntiSpamPage(QWidget *parent)
        : QWidget(parent)
    {
        this->setObjectName("AntiSpamPage");
        this->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);
        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(8, 8, 8, 8);
        root->setSpacing(8);

        this->period_ = new QBoxLayout(QBoxLayout::TopToBottom);
        auto *window = new QHBoxLayout;
        auto *interval = new QLabel(uiText("Count messages over"), this);
        this->windowSeconds_ = spin(this, "AntiSpamWindowSeconds", 1, 600);
        this->windowSeconds_->setSuffix(uiText(" sec"));
        interval->setBuddy(this->windowSeconds_);
        window->addWidget(interval);
        window->addWidget(this->windowSeconds_);
        window->addStretch();
        this->period_->addLayout(window);
        this->consecutive_ = check(this, "AntiSpamConsecutive",
                                   uiText("Only consecutive messages by the same user"));
        this->period_->addWidget(this->consecutive_);
        root->addLayout(this->period_);

        this->options_ = new QBoxLayout(QBoxLayout::TopToBottom);
        this->ignoreCase_ = check(this, "AntiSpamIgnoreCase", uiText("Ignore case"));
        this->ignoreSpaces_ = check(this, "AntiSpamIgnoreSpaces", uiText("Ignore extra spaces"));
        this->ignoreInvisible_ = check(this, "AntiSpamIgnoreInvisible", uiText("Ignore invisible characters"));
        this->options_->addWidget(this->ignoreCase_);
        this->options_->addWidget(this->ignoreSpaces_);
        this->options_->addWidget(this->ignoreInvisible_);
        root->addLayout(this->options_);
        this->ignoreSevenTVOnly_ = check(this, "AntiSpamIgnoreSevenTVOnly",
                                         uiText("Ignore messages containing only 7TV emotes"));
        root->addWidget(this->ignoreSevenTVOnly_);

        this->sections_ = new QBoxLayout(QBoxLayout::TopToBottom);
        auto *warning = new QFrame(this);
        warning->setObjectName("AntiSpamSection");
        auto *left = new QVBoxLayout(warning);
        this->warn_ = check(warning, "AntiSpamWarn", uiText("Send a warning to chat"));
        left->addWidget(this->warn_);
        auto *warnForm = form();
        this->warnAt_ = spin(warning, "AntiSpamWarnAt", 2, 100);
        warnForm->addRow(uiText("Identical messages"), this->warnAt_);
        left->addLayout(warnForm);
        this->warning_ = new QPlainTextEdit(warning);
        this->warning_->setObjectName("AntiSpamWarning");
        this->warning_->setAccessibleName(uiText("Spam warning"));
        this->warning_->setTabChangesFocus(true);
        this->warning_->setFixedHeight(this->fontMetrics().lineSpacing() * 3 + 20);
        this->warning_->setPlaceholderText(defaultWarning());
        left->addWidget(this->warning_);
        auto *hint = new QLabel(uiText("One variant per line, picked at random. {user} is the login, {count} the message count, {seconds} the time window."), warning);
        hint->setObjectName("MutedText");
        hint->setTextFormat(Qt::PlainText);
        hint->setWordWrap(true);
        left->addWidget(hint);
        left->addStretch();
        this->sections_->addWidget(warning, 1);

        auto *penalty = new QFrame(this);
        penalty->setObjectName("AntiSpamSection");
        auto *right = new QVBoxLayout(penalty);
        this->punish_ = check(penalty, "AntiSpamPunish", uiText("Apply a penalty"));
        right->addWidget(this->punish_);
        auto *penaltyForm = form();
        this->punishAt_ = spin(penalty, "AntiSpamPunishAt", 2, 100);
        penaltyForm->addRow(uiText("Identical messages"), this->punishAt_);
        this->action_ = new QComboBox(penalty);
        this->action_->setObjectName("AntiSpamAction");
        this->action_->addItem(uiText("Delete message"), int(SpamAction::Delete));
        this->action_->addItem(uiText("Timeout"), int(SpamAction::Timeout));
        this->action_->addItem(uiText("Ban"), int(SpamAction::Ban));
        penaltyForm->addRow(uiText("Action"), this->action_);
        this->timeoutSeconds_ = spin(penalty, "AntiSpamTimeoutSeconds", 1, 1209600);
        this->timeoutSeconds_->setSuffix(uiText(" sec"));
        penaltyForm->addRow(uiText("Timeout duration"), this->timeoutSeconds_);
        this->reason_ = new QLineEdit(penalty);
        this->reason_->setObjectName("AntiSpamReason");
        this->reason_->setMaxLength(300);
        penaltyForm->addRow(uiText("Reason"), this->reason_);
        right->addLayout(penaltyForm);
        right->addStretch();
        this->sections_->addWidget(penalty, 1);
        root->addLayout(this->sections_);

        this->orderHint_ = new QLabel(uiText("Set a higher message count for the penalty than for the warning."), this);
        this->orderHint_->setWordWrap(true);
        root->addWidget(this->orderHint_);
        root->addStretch();

        connect(this->warn_, &QCheckBox::toggled, this, [this](bool on) {
            if (on && this->warning_->toPlainText().isEmpty())
            {
                this->warning_->setPlainText(defaultWarning());
            }
            this->sync();
        });
        connect(this->punish_, &QCheckBox::toggled, this, &AntiSpamPage::sync);
        connect(this->action_, &QComboBox::currentIndexChanged, this, &AntiSpamPage::sync);
        connect(this->warnAt_, &QSpinBox::valueChanged, this, &AntiSpamPage::sync);
        connect(this->punishAt_, &QSpinBox::valueChanged, this, &AntiSpamPage::sync);
        this->load(AntiSpamConfig{});
    }

    void load(const AntiSpamConfig &c)
    {
        // Only a deliberate toggle may seed the editable warning.
        const QSignalBlocker block(this->warn_);
        this->warn_->setChecked(c.warn);
        this->punish_->setChecked(c.punish);
        this->consecutive_->setChecked(c.consecutive);
        this->ignoreCase_->setChecked(c.ignoreCase);
        this->ignoreSpaces_->setChecked(c.ignoreSpaces);
        this->ignoreInvisible_->setChecked(c.ignoreInvisible);
        this->ignoreSevenTVOnly_->setChecked(c.ignoreSevenTVOnly);
        this->windowSeconds_->setValue(c.windowSeconds);
        this->warnAt_->setValue(c.warnAt);
        this->punishAt_->setValue(c.punishAt);
        this->action_->setCurrentIndex(this->action_->findData(int(c.action)));
        this->timeoutSeconds_->setValue(c.timeoutSeconds);
        this->warning_->setPlainText(c.warning);
        this->reason_->setText(c.reason);
        this->sync();
    }

    AntiSpamConfig value() const
    {
        AntiSpamConfig c;
        c.warn = this->warn_->isChecked();
        c.punish = this->punish_->isChecked();
        c.consecutive = this->consecutive_->isChecked();
        c.ignoreCase = this->ignoreCase_->isChecked();
        c.ignoreSpaces = this->ignoreSpaces_->isChecked();
        c.ignoreInvisible = this->ignoreInvisible_->isChecked();
        c.ignoreSevenTVOnly = this->ignoreSevenTVOnly_->isChecked();
        c.windowSeconds = this->windowSeconds_->value();
        c.warnAt = this->warnAt_->value();
        c.punishAt = this->punishAt_->value();
        c.action = static_cast<SpamAction>(this->action_->currentData().toInt());
        c.timeoutSeconds = this->timeoutSeconds_->value();
        c.warning = this->warning_->toPlainText();
        c.reason = this->reason_->text();
        return c;
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        // Keep both sections in sight at normal widths. In a narrow window
        // stack them and let the enclosing scroll area handle the height.
        const auto available = event->size().width() - 16;
        for (auto *row : {this->period_, this->options_, this->sections_})
        {
            int required = row->spacing() * (row->count() - 1);
            for (int i = 0; i < row->count(); ++i)
            {
                required += row->itemAt(i)->minimumSize().width();
            }
            row->setDirection(available >= required ? QBoxLayout::LeftToRight
                                                    : QBoxLayout::TopToBottom);
        }
    }

private:
    static QString defaultWarning()
    {
        return uiText("@{user}, please stop repeating the same message.");
    }

    static QCheckBox *check(QWidget *parent, const char *name, const QString &text)
    {
        auto *box = new QCheckBox(text, parent);
        box->setObjectName(name);
        return box;
    }

    static QSpinBox *spin(QWidget *parent, const char *name, int min, int max)
    {
        auto *box = new QSpinBox(parent);
        box->setObjectName(name);
        box->setRange(min, max);
        box->setKeyboardTracking(false);
        return box;
    }

    static QFormLayout *form()
    {
        auto *layout = new QFormLayout;
        layout->setRowWrapPolicy(QFormLayout::WrapLongRows);
        layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        return layout;
    }

    void sync()
    {
        const auto warn = this->warn_->isChecked();
        const auto punish = this->punish_->isChecked();
        const auto action = static_cast<SpamAction>(this->action_->currentData().toInt());
        this->warnAt_->setEnabled(warn);
        this->warning_->setEnabled(warn);
        this->punishAt_->setEnabled(punish);
        this->action_->setEnabled(punish);
        this->timeoutSeconds_->setEnabled(punish && action == SpamAction::Timeout);
        this->reason_->setEnabled(punish && action != SpamAction::Delete);
        this->orderHint_->setVisible(warn && punish &&
                                     this->warnAt_->value() >= this->punishAt_->value());
    }

    QBoxLayout *period_, *options_, *sections_;
    QCheckBox *warn_, *punish_, *consecutive_, *ignoreCase_, *ignoreSpaces_, *ignoreInvisible_;
    QCheckBox *ignoreSevenTVOnly_;
    QSpinBox *windowSeconds_, *warnAt_, *punishAt_, *timeoutSeconds_;
    QComboBox *action_;
    QPlainTextEdit *warning_;
    QLineEdit *reason_;
    QLabel *orderHint_;
};

}  // namespace chatterino::automoderation
