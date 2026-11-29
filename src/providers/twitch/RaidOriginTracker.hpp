#pragma once

#include <QList>
#include <QRegularExpression>
#include <QString>

#include <optional>

namespace chatterino {

// A raid notice supplies its source, not the identities of its viewers.
// Only explicitly marked viewers or the identified raid initiator may use it.
class RaidOriginTracker
{
public:
    struct Origin {
        QString login;
        QString displayName;
    };
    static constexpr qint64 WindowMs = 4LL * 60 * 60 * 1000;

    void remember(QString login, QString displayName, qint64 time,
                  QString sourceUserId = {})
    {
        static const QRegularExpression valid(QStringLiteral(R"(\A[A-Za-z0-9_]{2,25}\z)"));
        if (!valid.match(login).hasMatch() || time <= 0)
            return;
        login = login.toLower();
        if (displayName.isEmpty())
            displayName = login;
        for (auto &entry : entries_)
        {
            if (entry.time == time && entry.origin.login == login)
            {
                if (entry.sourceUserId.isEmpty())
                    entry.sourceUserId = sourceUserId;
                return;
            }
        }
        // Keep the bounded set of sources, including overlapping raids.
        while (entries_.size() >= 64)
        {
            omittedThrough_ = qMax(omittedThrough_, entries_.front().time);
            entries_.removeFirst();
        }
        entries_.append({{login, displayName}, time, sourceUserId});
    }

    std::optional<Origin> resolve(const QString &hyphenFlag,
                                  const QString &underscoreFlag, qint64 time,
                                  const QString &senderUserId = {}) const
    {
        const auto positive = [](const QString &flag) {
            return flag == QStringLiteral("1") ||
                   flag.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
        };
        if ((!hyphenFlag.isEmpty() && !positive(hyphenFlag)) ||
            (!underscoreFlag.isEmpty() && !positive(underscoreFlag)))
            return std::nullopt;

        // A raid notice identifies the initiating broadcaster, even if
        // subsequent IRC messages do not carry a viewer marker.
        if (time > 0 && !senderUserId.isEmpty())
        {
            const Entry *latest = nullptr;
            for (const auto &entry : entries_)
            {
                if (entry.sourceUserId == senderUserId && entry.time <= time &&
                    time - entry.time <= WindowMs &&
                    (!latest || entry.time > latest->time))
                    latest = &entry;
            }
            if (latest)
                return latest->origin;
        }
        if (hyphenFlag.isEmpty() && underscoreFlag.isEmpty())
            return std::nullopt;

        // A marked user may have arrived before our connection or through
        // another raid. Never pick one of multiple candidate sources.
        Origin source;
        if (time <= 0 || (omittedThrough_ > 0 && time - omittedThrough_ <= WindowMs))
            return source;
        for (const auto &entry : entries_)
        {
            if (entry.time > time || time - entry.time > WindowMs)
                continue;
            if (!source.login.isEmpty() && source.login != entry.origin.login)
                return Origin{};
            source = entry.origin;
        }
        return source;
    }

private:
    struct Entry { Origin origin; qint64 time; QString sourceUserId; };
    QList<Entry> entries_;
    qint64 omittedThrough_ = 0;
};
}  // namespace chatterino
