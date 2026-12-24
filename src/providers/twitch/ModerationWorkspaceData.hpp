#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

namespace chatterino::moderationWorkspace {

inline QString specificJournalActionLabel(const QString &icon,
                                          const QString &category,
                                          const QString &description,
                                          const QStringList &actors,
                                          const QStringList &targets)
{
    static const QHash<QString, QString> actionLabels{
        {"ADD_VIP", "VIP granted"}, {"VIP_ADD", "VIP granted"},
        {"VIP_ADDED", "VIP granted"}, {"VIP_GRANTED", "VIP granted"},
        {"UNVIP", "VIP removed"}, {"REMOVE_VIP", "VIP removed"},
        {"VIP_REMOVE", "VIP removed"}, {"VIP_REMOVED", "VIP removed"},
        {"ADD_MOD", "Moderator granted"}, {"ADD_MODERATOR", "Moderator granted"},
        {"MOD_ADD", "Moderator granted"}, {"MODERATOR_ADDED", "Moderator granted"},
        {"UNMOD", "Moderator removed"}, {"REMOVE_MOD", "Moderator removed"},
        {"REMOVE_MODERATOR", "Moderator removed"}, {"MOD_REMOVE", "Moderator removed"},
        {"MODERATOR_REMOVED", "Moderator removed"},
        {"WARN", "Warning issued"}, {"WARNING", "Warning issued"},
        {"CLEAR_CHAT", "Chat cleared"}, {"CLEARCHAT", "Chat cleared"},
        {"RAID", "Raid started"}, {"UNRAID", "Raid cancelled"},
        {"SHIELD_MODE_ON", "Shield Mode enabled"},
        {"SHIELD_MODE_OFF", "Shield Mode disabled"},
    };
    const auto normalizeCode = [](const QString &code) {
        return code.trimmed().toUpper().replace(u'-', u'_');
    };
    const auto iconCode = normalizeCode(icon);
    const auto categoryCode = normalizeCode(category);
    if (const auto label = actionLabels.value(iconCode); !label.isEmpty())
        return label;
    if (const auto label = actionLabels.value(categoryCode); !label.isEmpty())
        return label;

    // Twitch's log icon may only identify the role, including for removals.
    // Interpret complete action phrases, not isolated words in a reason,
    // a user's login, or an arbitrary fragment of a chat message.
    auto phrase = description.simplified().toCaseFolded();
    if (phrase.endsWith(u'.'))
        phrase.chop(1);
    for (const auto &actor : actors)
    {
        const auto name = actor.simplified().toCaseFolded();
        if (name.isEmpty())
            continue;
        if (phrase.startsWith(name + u' '))
        {
            phrase.remove(0, name.size() + 1);
            break;
        }
        const auto suffix = QStringLiteral(" by ") + name;
        if (phrase.endsWith(suffix))
        {
            phrase.chop(suffix.size());
            break;
        }
    }
    if (phrase.startsWith(u"has "))
        phrase.remove(0, 4);
    constexpr QStringView channelSuffix = u" of this channel";
    if (phrase.endsWith(channelSuffix))
        phrase.chop(channelSuffix.size());
    for (const auto &target : targets)
    {
        const auto name = target.simplified().toCaseFolded();
        if (name.isEmpty())
            continue;
        if (phrase == QStringLiteral("added %1 as a vip").arg(name) ||
            phrase == QStringLiteral("made %1 a vip").arg(name) ||
            phrase == QStringLiteral("granted vip to %1").arg(name))
            return QStringLiteral("VIP granted");
        if (phrase == QStringLiteral("removed %1 as a vip").arg(name) ||
            phrase == QStringLiteral("removed vip from %1").arg(name))
            return QStringLiteral("VIP removed");
        if (phrase == QStringLiteral("added %1 as a moderator").arg(name) ||
            phrase == QStringLiteral("made %1 a moderator").arg(name))
            return QStringLiteral("Moderator granted");
        if (phrase == QStringLiteral("removed %1 as a moderator").arg(name))
            return QStringLiteral("Moderator removed");
    }
    static const QHash<QString, QString> actionPhrases{
        {"added as a vip", "VIP granted"}, {"added vip", "VIP granted"},
        {"vip added", "VIP granted"},
        {"vip granted", "VIP granted"}, {"granted vip status", "VIP granted"},
        {"removed as a vip", "VIP removed"}, {"removed vip", "VIP removed"},
        {"vip removed", "VIP removed"},
        {"vip revoked", "VIP removed"}, {"revoked vip status", "VIP removed"},
        {"added as a moderator", "Moderator granted"},
        {"moderator added", "Moderator granted"},
        {"removed as a moderator", "Moderator removed"},
        {"moderator removed", "Moderator removed"},
    };
    if (const auto label = actionPhrases.value(phrase); !label.isEmpty())
        return label;
    if (iconCode == u"VIP" || categoryCode == u"VIP" || categoryCode == u"VIPS_AND_UNVIPS")
        return QStringLiteral("VIP role changed");
    if (iconCode == u"MOD" || iconCode == u"MODERATOR" ||
        categoryCode == u"MOD" || categoryCode == u"MODERATOR")
        return QStringLiteral("Moderator role changed");
    return {};
}

struct Appeal {
    QString id, userId, login, name, text, status;
    QDateTime created;
    QString moderator, resolution;
    QDateTime resolved;

    bool operator==(const Appeal &) const = default;
};

struct AppealPage {
    QVector<Appeal> items;
    QString cursor;
};

inline std::optional<AppealPage> parseAppeals(const QJsonObject &root,
                                              const QString &room,
                                              const QString &status,
                                              const QString &previousCursor = {})
{
    if (room.isEmpty() || !root.value("data").isArray() ||
        !root.value("pagination").isObject())
        return std::nullopt;
    AppealPage page;
    const auto cursor = root.value("pagination").toObject().value("cursor");
    if (!cursor.isUndefined() && !cursor.isString())
        return std::nullopt;
    page.cursor = cursor.toString();
    if (!page.cursor.isEmpty() && page.cursor == previousCursor)
        return std::nullopt;
    QSet<QString> seen;
    for (const auto &value : root.value("data").toArray())
    {
        const auto row = value.toObject();
        Appeal a{row.value("id").toString(), row.value("user_id").toString(),
                 row.value("user_login").toString(), row.value("user_name").toString(),
                 row.value("text").toString(), row.value("status").toString(),
                 QDateTime::fromString(row.value("created_at").toString(), Qt::ISODateWithMs)};
        if (row.value("broadcaster_id").toString() != room || a.id.isEmpty() ||
            a.userId.isEmpty() || a.login.isEmpty() || !a.created.isValid() ||
            a.status != status || !row.value("text").isString() || seen.contains(a.id))
            return std::nullopt;
        seen.insert(a.id);
        a.moderator = row.value("moderator_login").toString();
        a.resolution = row.value("resolution_text").toString();
        a.resolved = QDateTime::fromString(row.value("resolved_at").toString(), Qt::ISODateWithMs);
        if (status == "pending" && !row.value("resolved_at").isNull() &&
            !row.value("resolved_at").isUndefined())
            return std::nullopt;
        page.items.push_back(std::move(a));
    }
    return page;
}

// A fresh GET by user_id can return a different request for the same
// viewer. Only the exact request that the moderator read can be resolved.
inline bool matchesPendingRequest(const QJsonObject &root, const QString &room,
                                  const Appeal &expected)
{
    const auto page = parseAppeals(root, room, "pending");
    return page && page->cursor.isEmpty() && page->items.size() == 1 &&
           page->items.front() == expected;
}

inline QString appealDraftKey(const Appeal &appeal)
{
    return appeal.userId + u'/' + appeal.id;
}

inline bool confirmedAppealResolution(const QJsonObject &root, const QString &room,
                                      const QString &id, const QString &actor,
                                      const QString &status, const QString &userId)
{
    const auto data = root.value("data").toArray();
    if (data.size() != 1)
        return false;
    const auto row = data.at(0).toObject();
    return row.value("id").toString() == id &&
           row.value("broadcaster_id").toString() == room &&
           row.value("moderator_id").toString() == actor &&
           row.value("user_id").toString() == userId &&
           row.value("status").toString() == status &&
           QDateTime::fromString(row.value("resolved_at").toString(), Qt::ISODateWithMs).isValid();
}

} // namespace chatterino::moderationWorkspace
