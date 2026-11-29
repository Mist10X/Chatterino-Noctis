#pragma once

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

// These notices are not part of Twitch's IRC history. Store only the two
// confirmed EventSub actions, scoped to the subscription account and room.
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
        if (!id.startsWith(QStringLiteral("eventsub-lift:")) || ids.contains(id) ||
            (kind != QStringLiteral("unban") && kind != QStringLiteral("untimeout")) ||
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

}  // namespace chatterino::eventsub::liftHistory
