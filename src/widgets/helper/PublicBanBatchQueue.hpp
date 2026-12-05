#pragma once

#include <QSet>
#include <QStringList>

#include <algorithm>

namespace chatterino {

class PublicBanBatchQueue
{
public:
    QStringList take(const QStringList &visible, qint64 now, qsizetype limit)
    {
        // Match the server's target budget, including absent/zero-count IDs.
        this->credit_ = std::min(BURST_MS, this->credit_ + now - this->updatedAt_);
        this->updatedAt_ = now;

        QSet<QString> remaining{visible.begin(), visible.end()};
        this->pending_.removeIf([&](const QString &id) { return !remaining.remove(id); });
        for (const auto &id : visible)
            if (remaining.remove(id))
                this->pending_.append(id);

        const auto size = std::min({limit, this->pending_.size(),
                                    qsizetype(this->credit_ / INTERVAL_PER_ID_MS)});
        if (size == 0)
            return {};
        auto batch = this->pending_.mid(0, size);
        this->pending_.remove(0, size);
        this->credit_ -= size * INTERVAL_PER_ID_MS;
        batch.sort(Qt::CaseSensitive);
        return batch;
    }

    void clear()
    {
        this->pending_.clear();
    }

private:
    static constexpr qint64 INTERVAL_PER_ID_MS = 2500;
    static constexpr qint64 BURST_MS = 32 * INTERVAL_PER_ID_MS;
    QStringList pending_;
    qint64 updatedAt_ = 0;
    qint64 credit_ = BURST_MS;
};

}  // namespace chatterino
