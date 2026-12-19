// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <functional>

class QWidget;

namespace chatterino::equip7tv {

enum class Result { Success, Busy, Cancelled, WrongAccount, LoginFailed,
                    Unavailable, Changed, Denied, Unconfirmed };

struct Change {
    QString twitchID;
    QString profileID;
    QString itemID;
    bool badge;
    bool remove;

    QString field() const
    {
        return badge ? "activeBadgeId" : "activePaintId";
    }

    QJsonObject check() const
    {
        return {{"query", "query NoctisAccount { users { me { id connections { platform platformId } style { activeBadgeId activePaintId } } } }"}};
    }

    // Only the signed-in 7TV owner may make a change, never an editor.
    bool matches(const QJsonObject &me) const
    {
        if (profileID.isEmpty() || twitchID.isEmpty() || itemID.isEmpty() ||
            me.value("id").toString() != profileID)
            return false;
        for (const auto &connection : me.value("connections").toArray())
        {
            const auto row = connection.toObject();
            if (row.value("platform").toString() == u"TWITCH" &&
                row.value("platformId").toString() == twitchID)
                return true;
        }
        return false;
    }

    bool confirmed(const QJsonObject &profile) const
    {
        const auto value = profile.value("style").toObject().value(field());
        return profile.value("id").toString() == profileID &&
               (remove ? value.isNull() : value.toString() == itemID);
    }

    QJsonObject mutation() const
    {
        const auto action = badge ? "activeBadge(badgeId:$item)" : "activePaint(paintId:$item)";
        return {{"query", QStringLiteral("mutation NoctisEquip($id:Id!, $item:Id) { users { user(id:$id) { changed: %1 { id style { activePaintId activeBadgeId } } } } }").arg(action)},
                {"variables", QJsonObject{{"id", profileID},
                    {"item", remove ? QJsonValue(QJsonValue::Null) : QJsonValue(itemID)}}}};
    }
};

using Done = std::function<void(Result)>;
using Pin = std::function<void(bool)>;
QString currentID();
void apply(QWidget *parent, Change change, Pin pin, Done done);

}  // namespace chatterino::equip7tv
