// SPDX-License-Identifier: MIT
#pragma once

#include "common/ChannelChatters.hpp"
#include "providers/twitch/TwitchMention.hpp"

#include <QRandomGenerator>
#include <QRegularExpression>
#include <QString>

#include <QDeadlineTimer>
#include <QJsonObject>
#include <algorithm>
#include <functional>
#include <utility>

namespace chatterino {
class TwitchChannel;
}

namespace chatterino::autoreply {

// Shares the participant panel's sources. An empty snapshot never falls back
// to the chat completion list (which includes stale and recent speakers).
using ParticipantCallback = std::function<void(const QStringList &)>;
void requestParticipants(TwitchChannel &channel, ParticipantCallback ready);

template <typename Rule>
bool needsParticipants(const Rule &rule, const QString &addressed)
{
    const auto needs = [&](const QString &text) {
        return text.contains("{random_user}") ||
               (addressed.isEmpty() && text.contains("{target}"));
    };
    return needs(rule.reply) || std::ranges::any_of(rule.replyVariants, needs);
}

inline bool validMentionLogin(const QString &login)
{
    static const QRegularExpression loginPattern(
        QStringLiteral("\\A[a-zA-Z0-9_]{1,25}\\z"));
    return loginPattern.match(login).hasMatch();
}

inline constexpr int MaxFunCooldown = 86400;

// Keep only recent uses. Keys include the receiving room, rule and stable
// Twitch user ID. No per-user data is written to the rules file.
class UserCooldowns
{
public:
    bool active(const QString &key) const
    {
        if (key.isEmpty())
            return false;
        const auto it = deadlines_.constFind(key);
        return it != deadlines_.cend() && !it->hasExpired();
    }

    void start(const QString &key, int seconds)
    {
        if (key.isEmpty() || seconds <= 0)
            return;
        if (cleanup_.hasExpired())
        {
            deadlines_.removeIf([](auto it) { return it.value().hasExpired(); });
            cleanup_ = QDeadlineTimer(60000);
        }
        deadlines_.insert(key, QDeadlineTimer(seconds * 1000, Qt::PreciseTimer));
    }

private:
    QHash<QString, QDeadlineTimer> deadlines_;
    QDeadlineTimer cleanup_;
};

inline bool validFunTrigger(const QString &input)
{
    static const QRegularExpression pattern(
        QStringLiteral(R"(^![^\s@<>]+(?: <user>)?$)"));
    return pattern.match(input.simplified()).hasMatch();
}

// Old presets are user-owned rules. Upgrade just the saved command,
// without adding any aliases or enabling new channels.
template <typename Rule>
void loadFunSettings(Rule &rule, const QJsonObject &data, int defaultPause)
{
    if (data.contains("funCooldown"))
    {
        rule.funCooldown = std::clamp(data.value("funCooldown").toInt(10),
                                      -1, MaxFunCooldown);
        rule.userCooldown = std::clamp(data.value("userCooldown").toInt(10),
                                       0, MaxFunCooldown);
        return;
    }
    if (rule.repeatCommand || rule.allWords || !rule.exact ||
        rule.triggers.size() != 1 || !rule.reply.contains("{random_user}") ||
        (!rule.triggers.contains("!snejok", Qt::CaseInsensitive) &&
         !rule.triggers.contains("!снежок", Qt::CaseInsensitive)))
        return;
    rule.funCooldown = defaultPause;
    rule.triggers.first() += QStringLiteral(" <user>");
    rule.reply.replace("{random_user}", "{target}");
    for (auto &variant : rule.replyVariants)
        variant.replace("{random_user}", "{target}");
}

template <typename Rule>
QString cooldownKey(const Rule &rule, const QString &channel)
{
    if (rule.funCooldown < 0)
        return channel;
    return channel + u'/' + rule.channel + u'/' +
           rule.triggers.front().simplified().toCaseFolded();
}

// A trailing <user> means an optional, complete @login. Try the exact
// no-argument command first. Never turn malformed input into a random hit.
template <typename Lookup>
auto matchFun(const QString &input, QString &addressed, Lookup lookup)
    -> decltype(lookup(input))
{
    if (!input.startsWith(u'!'))
        return {};
    auto command = input.simplified();
    const auto space = command.indexOf(u' ');
    if (space < 0)
    {
        if (auto match = lookup(command))
            return match;
    }
    else
    {
        if (command.at(space + 1) != u'@')
            return {};
        auto name = command.mid(space + 2);
        if (name.endsWith(u','))
            name.chop(1);
        if (!validMentionLogin(name))
            return {};
        addressed = name;
        command.truncate(space);
    }
    return lookup(command + QStringLiteral(" <user>"));
}

// The roster has one entry per normalized login. Rejection sampling for
// the two excluded users normally costs one draw. A bounded fallback handles
// tiny rooms without copying the entire roster on every command.
inline QString randomChatter(const QStringList &names, const QString &author,
                             const QString &sender)
{
    const auto eligible = [&](const QString &name) {
        return name.compare(author, Qt::CaseInsensitive) != 0 &&
               name.compare(sender, Qt::CaseInsensitive) != 0 &&
               validMentionLogin(name);
    };
    if (names.isEmpty())
        return {};
    auto &rng = *QRandomGenerator::global();
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        const auto &name = names.at(rng.bounded(static_cast<quint32>(names.size())));
        if (eligible(name))
            return name;
    }
    QString selected;
    quint32 count = 0;
    for (const auto &name : names)
        if (eligible(name) && rng.bounded(++count) == 0)
            selected = name;
    return selected;
}

inline QString expandParticipants(QString text, const ChannelChatters &channel,
                                  const QString &author, const QString &sender,
                                  const QString &addressed, const QStringList &participants)
{
    if (!text.contains(u'{'))
        return text;
    if (text.contains("{user}"))
    {
        if (!validMentionLogin(author))
            return {};
        text.replace("{user}", author);
    }
    if (text.contains("{target}"))
    {
        if (addressed.isEmpty())
            text.replace("{target}", "{random_user}");
        else
        {
            const auto target = addressed.compare(author, Qt::CaseInsensitive) == 0
                                    ? author : twitchmention::resolve(addressed, &channel);
            text.replace("{target}", target);
        }
    }
    if (text.contains("{random_user}"))
    {
        if (!validMentionLogin(author) || sender.isEmpty())
            return {};
        const auto target = randomChatter(participants, author, sender);
        if (target.isEmpty())
            return {};
        text.replace("{random_user}", twitchmention::resolve(target, &channel));
    }
    return text;
}

inline QString withAuthorMention(const QString &login, const QString &text)
{
    if (text.isEmpty() || login.size() + 2 + text.size() > 500 ||
        !validMentionLogin(login))
    {
        return {};
    }
    return u'@' + login + u' ' + text;
}

inline QString replyTriggerText(const QString &parentLogin, const QString &text)
{
    if (!validMentionLogin(parentLogin))
        return {};
    const auto mention = u'@' + parentLogin;
    // Some Twitch clients already include the parent mention in the text.
    if (text.startsWith(mention, Qt::CaseInsensitive) &&
        (text.size() == mention.size() || text.at(mention.size()).isSpace()))
        return {};
    return mention + u' ' + text;
}

}  // namespace chatterino::autoreply
