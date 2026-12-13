// SPDX-License-Identifier: MIT
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace chatterino {

class TwitchChannel;

namespace eventreply {

enum class Kind { Reward, PaidSubscription, GiftBatch, Raid };

struct Event {
    Kind kind;
    QString id;
    QString roomId;
    QString user;
    int count = 0;
    QString rewardId;
};

struct Rule {
    QString roomId;
    Kind kind = Kind::Reward;
    QString rewardId;
    QString text;
    int repeats = 1;
    int minimumGifts = 5;
    bool enabled = false;
    QString presetId;
    QStringList replyVariants;
    int delaySeconds = 0;

    bool operator==(const Rule &) const = default;
};

struct Preset {
    QString id;
    QString title;
    Rule rule;
};

using Rules = QList<Rule>;

Rules loadRules(const QString &accountId);
QString saveRules(const QString &accountId, const Rules &rules);
QList<Preset> presets(const QString &roomId);
std::optional<Rule> resolve(const Rule &rule);
std::optional<Rule> match(const Rules &rules, const Event &event);
QString render(const QString &text, const Event &event);
QString renderReply(const Rule &rule, const Event &event);
void observe(TwitchChannel &channel, const Event &event);

}  // namespace eventreply
}  // namespace chatterino
