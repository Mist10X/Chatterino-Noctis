#pragma once

#include "common/UiLanguage.hpp"
#include "messages/Message.hpp"
#include "messages/MessageElement.hpp"
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QString>

#include <algorithm>
#include <vector>

namespace chatterino::eventsub::liftHistory {

// IRC history has no actor on a CLEARCHAT notice. Keep confirmed EventSub
// actions in the same account/room-scoped file as the existing lifts.
inline QString fileName(const QString &account, const QString &room)
{
    const auto valid = [](const QString &id) {
        return !id.isEmpty() && std::all_of(id.cbegin(), id.cend(),
            [](QChar c) { return c >= u'0' && c <= u'9'; });
    };
    return valid(account) && valid(room)
        ? QStringLiteral("moderation-lifts-%1-%2.json").arg(account, room)
        : QString{};
}

inline QDateTime time(const QJsonObject &row)
{
    return QDateTime::fromString(row.value("time").toString(), Qt::ISODateWithMs);
}

inline std::vector<QJsonObject> read(const QString &path, const QDateTime &now)
{
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly) || file.size() > 8 * 1024 * 1024)
        return {};
    const auto cutoff = now.addDays(-30);
    std::vector<QJsonObject> rows;
    QSet<QString> ids;
    const auto array = QJsonDocument::fromJson(file.readAll()).array();
    for (const auto &value : array)
    {
        const auto row = value.toObject();
        const auto id = row.value("id").toString();
        const auto kind = row.value("kind").toString();
        const auto stamp = time(row);
        const bool lift = id.startsWith(QStringLiteral("eventsub-lift:")) &&
            (kind == QStringLiteral("unban") || kind == QStringLiteral("untimeout"));
        const bool punishment = (id.startsWith(QStringLiteral("eventsub-action:")) ||
                                 id.startsWith(QStringLiteral("twitch-modlog:"))) &&
            (kind == QStringLiteral("ban") || kind == QStringLiteral("timeout"));
        if ((!lift && !punishment) || ids.contains(id) ||
            !stamp.isValid() || stamp < cutoff || stamp > now.addSecs(300) ||
            row.value("targetId").toString().isEmpty() || row.value("target").toString().isEmpty())
            continue;
        ids.insert(id);
        rows.push_back(row);
    }
    std::stable_sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) {
        return time(a) < time(b);
    });
    if (rows.size() > 5000)
        rows.erase(rows.begin(), rows.end() - 5000);
    return rows;
}

inline bool append(const QString &path, const QJsonObject &row, const QDateTime &now)
{
    if (path.isEmpty())
        return false;
    auto rows = read(path, now);
    if (std::any_of(rows.begin(), rows.end(), [&](const auto &existing) {
            return existing.value("id") == row.value("id");
        }))
        return true;
    rows.push_back(row);
    std::stable_sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) {
        return time(a) < time(b);
    });
    if (rows.size() > 5000)
        rows.erase(rows.begin(), rows.end() - 5000);
    QJsonArray array;
    for (const auto &entry : rows)
        array.append(entry);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const auto bytes = QJsonDocument(array).toJson(QJsonDocument::Compact);
    return file.write(bytes) == bytes.size() && file.commit();
}

inline QString missingKind(const Message &message)
{
    if (!message.flags.has(MessageFlag::Timeout) || !message.loginName.isEmpty() ||
        message.timeoutUserID.isEmpty() || message.count > 1 ||
        !message.serverReceivedTime.isValid() ||
        message.flags.has(MessageFlag::SharedMessage))
        return {};
    if (message.channelNotice == Message::ChannelNotice::ModerationBan)
        return QStringLiteral("ban");
    if (message.channelNotice == Message::ChannelNotice::ModerationTimeout)
        return QStringLiteral("timeout");
    return {};
}

inline bool matches(const Message &message, const QJsonObject &row)
{
    const auto kind = missingKind(message);
    return !kind.isEmpty() && kind == row.value("kind").toString() &&
        message.timeoutUserID == row.value("targetId").toString() &&
        row.value("source").toString().isEmpty() &&
        !row.value("actor").toString().isEmpty() && time(row).isValid() &&
        std::abs(time(row).msecsTo(message.serverReceivedTime)) <= 2500;
}

// No guesses from adjacent chat text or reused nicknames. If two actions
// match, leave the actor unknown rather than attribute the wrong moderator.
inline const QJsonObject *uniqueMatch(const Message &message,
                                      const std::vector<QJsonObject> &rows)
{
    const QJsonObject *match = nullptr;
    for (const auto &row : rows)
    {
        if (!matches(message, row))
            continue;
        if (match)
            return nullptr;
        match = &row;
    }
    return match;
}

inline MessagePtr withActor(const Message &message, const QJsonObject &row)
{
    if (!matches(message, row))
        return {};
    auto result = message.clone();
    const auto login = row.value("actor").toString();
    const auto name = row.value("actorName").toString();
    const auto label = QStringLiteral("· ") + uiText("Moderator") + u':';
    const auto display = name.isEmpty() ? login : name;
    result->elements.emplace_back(std::make_unique<TextElement>(
        label, MessageElementFlag::Text, MessageColor::System));
    auto actor = std::make_unique<TextElement>(display, MessageElementFlag::Text,
                                               MessageColor::System, FontStyle::ChatMediumBold);
    actor->setLink({Link::UserInfo, login});
    result->elements.emplace_back(std::move(actor));
    result->loginName = login;
    result->messageText += u' ' + label + u' ' + display;
    result->searchText += u' ' + login + u' ' + label + u' ' + display;
    return result;
}

}  // namespace chatterino::eventsub::liftHistory
