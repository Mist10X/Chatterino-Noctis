#pragma once

#include <QCache>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace chatterino {

struct VisibleBanAuthor {
    QString id;
    qint64 messageTimeMs;

    bool operator==(const VisibleBanAuthor &) const = default;
};

class PublicBanBatchQueue
{
public:
    void defer(const QString &id, qint64 now)
    {
        const auto *old = this->backoff_.object(id);
        const auto delay = old ? std::min<qint64>(old->delay * 2, 120000) : 4000;
        this->backoff_.insert(id, new Retry{now + delay, delay});
    }

    void resolved(const QString &id)
    {
        this->backoff_.remove(id);
    }

    void resetRetries()
    {
        // Preserve the installation's quota across account changes.
        this->backoff_.clear();
    }

    QStringList take(QList<VisibleBanAuthor> visible, qint64 now, qsizetype limit)
    {
        // Match the server's target budget, including absent/zero-count IDs.
        this->credit_ = std::min(BURST_MS, this->credit_ + now - this->updatedAt_);
        this->updatedAt_ = now;

        const auto size = std::min({limit, visible.size(),
                                    qsizetype(this->credit_ / INTERVAL_PER_ID_MS)});
        if (size == 0)
            return {};

        // Re-evaluate the viewport each time. The newest message from a repeated
        // author takes priority, and a row that scrolled away costs nothing.
        std::stable_sort(visible.begin(), visible.end(), [](const auto &a, const auto &b) {
            return a.messageTimeMs > b.messageTimeMs;
        });
        QSet<QString> added;
        QStringList batch;
        batch.reserve(size);
        for (const auto &author : visible)
        {
            if (added.contains(author.id))
                continue;
            added.insert(author.id);
            if (const auto *retry = this->backoff_.object(author.id);
                retry && now < retry->until)
                continue;
            batch.append(author.id);
            if (batch.size() == size)
                break;
        }

        this->credit_ -= batch.size() * INTERVAL_PER_ID_MS;
        // The signed wire format requires canonical ID order.
        batch.sort(Qt::CaseSensitive);
        return batch;
    }

private:
    // Round up the interval to stay below the server's 36 IDs/minute.
    static constexpr qint64 INTERVAL_PER_ID_MS = 1670;
    static constexpr qint64 BURST_MS = 32 * INTERVAL_PER_ID_MS;
    struct Retry {
        qint64 until;
        qint64 delay;
    };
    QCache<QString, Retry> backoff_{4096};
    qint64 updatedAt_ = 0;
    qint64 credit_ = BURST_MS;
};

}  // namespace chatterino
