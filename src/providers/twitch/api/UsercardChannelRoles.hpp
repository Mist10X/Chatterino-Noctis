// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <functional>
#include <optional>

class QObject;

namespace chatterino::cardroles {

enum class Access { None, Broadcaster, Lead };
enum class Role { None, Moderator, Vip };

struct Target {
    QString room;
    QString actor;
    QString user;
    QString login;
    Access access = Access::None;

    bool operator==(const Target &) const = default;
};

inline Access permission(bool mode, const QString &room, const QString &actor,
                         const QString &user, bool broadcaster, bool moderator,
                         bool confirmedLead, bool allowLead)
{
    if (!mode || room.isEmpty() || actor.isEmpty() || user.isEmpty() ||
        actor == user || room == user)
        return Access::None;
    if (room == actor)
        return broadcaster ? Access::Broadcaster : Access::None;
    return moderator && confirmedLead && allowLead ? Access::Lead : Access::None;
}

inline bool allowed(Role current, Role button)
{
    return button != Role::None && (current == Role::None || current == button);
}

// Both Helix endpoints accept a single target ID. An incomplete reply cannot
// establish absence and must never turn a removal into a grant.
inline std::optional<bool> membership(const QJsonObject &obj, const QString &user)
{
    if (!obj.value("data").isArray() || obj.contains("error"))
        return {};
    const auto rows = obj.value("data").toArray();
    if (rows.isEmpty()) return false;
    if (rows.size() == 1 && rows.first().toObject().value("user_id").toString() == user)
        return true;
    return {};
}

struct RolePage {
    Role role;
    QString next;
};

inline std::optional<RolePage> parseLeadPage(const QJsonObject &root, const Target &key)
{
    const auto data = root.value("data").toObject();
    const auto target = data.value("target").toObject();
    const auto owner = data.value("owner").toObject();
    const auto mods = target.value("isModerator");
    const auto vips = owner.value("vips").toObject();
    const auto more = vips.value("pageInfo").toObject().value("hasNextPage");
    if (key.access != Access::Lead || root.contains("errors") ||
        data.value("currentUser").toObject().value("id").toString() != key.actor ||
        owner.value("id").toString() != key.room ||
        target.value("id").toString() != key.user ||
        target.value("login").toString().compare(key.login, Qt::CaseInsensitive) != 0 ||
        !mods.isBool() || !more.isBool() || !vips.value("edges").isArray())
        return {};
    if (mods.toBool()) return RolePage{Role::Moderator, {}};
    QString cursor;
    for (const auto edge : vips.value("edges").toArray())
    {
        const auto row = edge.toObject();
        const auto id = row.value("node").toObject().value("id").toString();
        if (id.isEmpty()) return {};
        if (id == key.user) return RolePage{Role::Vip, {}};
        cursor = row.value("cursor").toString();
    }
    if (more.toBool() && cursor.isEmpty()) return {};
    return RolePage{Role::None, more.toBool() ? cursor : QString{}};
}

using Result = std::function<void(std::optional<Role>)>;
void readLeadRoles(const Target &key, const QString &token, const QObject *caller,
                   Result done, const QString &after = {}, int depth = 0);
}  // namespace chatterino::cardroles
