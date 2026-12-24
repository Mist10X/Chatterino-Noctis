// SPDX-License-Identifier: MIT
#pragma once

#include "messages/Message.hpp"
#include "providers/twitch/TwitchBadge.hpp"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <optional>

namespace chatterino::bulkmoderation {

enum class Action { Timeout, Remove, Ban };
struct Match {
    QString user, login, message, body;
    QDateTime sent;
    int start, length;
};

inline bool protectedRole(const Message &m)
{
    return std::ranges::any_of(m.twitchBadges, [](const TwitchBadge &badge) {
        const auto &key = badge.key_;
        return key == u"broadcaster" || key == u"moderator" || key == u"lead_moderator" ||
               key == u"vip" || key == u"staff" || key == u"admin" || key == u"global_mod";
    });
}

inline bool eligible(const Message &m, const QString &name, const QString &room, const QString &actor)
{
    return !room.isEmpty() && !actor.isEmpty() && !name.isEmpty() && !m.userID.isEmpty() &&
        m.userID != actor && m.userID != room && !m.loginName.isEmpty() &&
        m.loginName.compare(name, Qt::CaseInsensitive) != 0 &&
        m.channelName.compare(name, Qt::CaseInsensitive) == 0 &&
        m.platform == MessagePlatform::AnyOrTwitch && !m.messageText.isEmpty() &&
        !m.id.isEmpty() && !m.id.startsWith(u"automod_") && !m.translatedFrom &&
        m.serverReceivedTime.isValid() && !m.giftNotice && m.channelNotice == Message::ChannelNotice::None &&
        !m.flags.hasAny(MessageFlag::Disabled, MessageFlag::RecentMessage, MessageFlag::System,
                        MessageFlag::SharedMessage, MessageFlag::Whisper, MessageFlag::Subscription,
                        MessageFlag::AutoMod, MessageFlag::AutoModBlockedTerm, MessageFlag::AutoModOffendingMessage,
                        MessageFlag::AutoModOffendingMessageHeader, MessageFlag::ModerationAction,
                        MessageFlag::Timeout, MessageFlag::Untimeout, MessageFlag::RestrictedMessage,
                        MessageFlag::Deletion, MessageFlag::ChatWarning, MessageFlag::UncategorizedNotification) &&
        !protectedRole(m);
}

inline bool unchanged(const Match &item, const MessagePtr &m, const QString &name,
                      const QString &room, const QString &actor)
{
    return m && m->id == item.message && m->userID == item.user && m->messageText == item.body &&
        m->serverReceivedTime == item.sent && eligible(*m, name, room, actor);
}

// Only literal text from live Twitch messages. The display line includes badges,
// names and reply previews which must never become evidence.
inline QVector<Match> select(const std::vector<MessagePtr> &source, const QString &name,
    const QString &room, const QString &actor, QString term, bool whole, int minutes, int limit,
    const QDateTime &now)
{
    term = term.trimmed();
    if (term.isEmpty() || term.size() > 100 || minutes < 1 || minutes > 60 ||
        limit < 1 || limit > 50 || !now.isValid())
        return {};
    const auto quoted = QRegularExpression::escape(term);
    const QRegularExpression pattern(whole ? QStringLiteral(
        R"((?<![\p{L}\p{N}\p{M}_])%1(?![\p{L}\p{N}\p{M}_]))").arg(quoted) : quoted,
        QRegularExpression::UseUnicodePropertiesOption | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression mention(QStringLiteral(R"(@[a-zA-Z0-9_]+)"));
    QSet<QString> protectedUsers, seen, authors;
    QVector<Match> matches;
    const auto cutoff = now.addSecs(-60 * minutes);
    for (auto it = source.rbegin(); it != source.rend(); ++it)
    {
        const auto &m = *it;
        if (!m || m->serverReceivedTime < cutoff || m->serverReceivedTime > now.addSecs(5) ||
            m->channelName.compare(name, Qt::CaseInsensitive) != 0 ||
            m->flags.hasAny(MessageFlag::SharedMessage, MessageFlag::RecentMessage))
            continue;
        if (protectedRole(*m)) protectedUsers.insert(m->userID);
        if (!eligible(*m, name, room, actor) || seen.contains(m->id)) continue;
        seen.insert(m->id);
        auto body = m->messageText;
        auto tags = mention.globalMatch(m->messageText);
        while (tags.hasNext())
        {
            const auto tag = tags.next();
            body.replace(tag.capturedStart(), tag.capturedLength(), QString(tag.capturedLength(), QChar(0)));
        }
        const auto hit = pattern.match(body);
        if (hit.hasMatch())
            matches.append(Match{m->userID, m->loginName, m->id, m->messageText, m->serverReceivedTime,
                                 int(hit.capturedStart()), int(hit.capturedLength())});
    }
    std::stable_sort(matches.begin(), matches.end(), [](const Match &a, const Match &b) { return a.sent > b.sent; });
    QVector<Match> result;
    for (const auto &item : matches)
    {
        if (protectedUsers.contains(item.user) || authors.contains(item.user)) continue;
        authors.insert(item.user);
        result.append(item);
        if (result.size() >= limit) break;
    }
    return result;
}

inline std::optional<int> seconds(int value, int unit)
{
    if (value <= 0 || (unit != 1 && unit != 60 && unit != 3600 && unit != 86400) ||
        value > 1209600 / unit)
        return std::nullopt;
    return value * unit;
}
} // namespace chatterino::bulkmoderation
