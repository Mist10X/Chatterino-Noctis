// SPDX-License-Identifier: MIT
#pragma once

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

namespace chatterino {

// Short-lived queue hints only. These are never a moderation status or a
// reason to drop a JOIN, and an explicitly visible tab always wins.
class RecentJoinRefusals
{
public:
    static constexpr qint64 ttl = 12 * 60 * 60;

    void load(const QString &data, qint64 now)
    {
        entries_ = {};
        if (data.size() > 16384)
            return;
        const auto obj = QJsonDocument::fromJson(data.toUtf8()).object();
        for (auto it = obj.begin(); it != obj.end() && entries_.size() < 96; ++it)
        {
            const auto time = it.value().toInteger();
            if (it.key().size() == 64 && valid(time, now))
                entries_.insert(it.key(), time);
        }
    }

    QString save() const
    {
        return QString::fromUtf8(QJsonDocument(entries_).toJson(QJsonDocument::Compact));
    }

    bool record(const QString &identity, const QString &name, qint64 now)
    {
        if (!identity.startsWith(u"uid:") || identity.size() < 5 || name.isEmpty())
            return false;
        const auto id = key(identity, name);
        if (!entries_.contains(id) && entries_.size() >= 96)
        {
            auto oldest = entries_.begin();
            for (auto i = entries_.begin(); i != entries_.end(); ++i)
                if (i.value().toInteger() < oldest.value().toInteger())
                    oldest = i;
            entries_.erase(oldest);
        }
        entries_.insert(id, now);
        return true;
    }

    bool clear(const QString &identity, const QString &name)
    {
        return !entries_.isEmpty() && !entries_.take(key(identity, name)).isUndefined();
    }

    int priority(const QString &identity, const QString &name, bool visible, qint64 now) const
    {
        if (visible)
            return 0;
        if (!entries_.isEmpty() && valid(entries_.value(key(identity, name)).toInteger(), now))
            return 2;
        return 1;
    }

private:
    static bool valid(qint64 stamp, qint64 now)
    {
        return stamp > 0 && stamp <= now && now - stamp < ttl;
    }

    static QString key(const QString &identity, const QString &name)
    {
        return QString::fromLatin1(QCryptographicHash::hash(
            (identity + u'/' + name.toLower()).toUtf8(), QCryptographicHash::Sha256).toHex());
    }

    QJsonObject entries_;
};

}  // namespace chatterino
