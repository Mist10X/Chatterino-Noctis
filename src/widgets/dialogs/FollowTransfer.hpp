// SPDX-License-Identifier: MIT
#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QQueue>
#include <QSet>
#include <QUrlQuery>
#include <algorithm>
#include <utility>

namespace chatterino::snapshot {

inline constexpr int maxDurationSeconds = 3 * 60 * 60;
inline constexpr int minPageMs = 100;  // 600 calls/min at most
inline constexpr int minBatchMs = 240;

inline int pageDelayMs(int remaining, qint64 resetSeconds)
{
    if (remaining < 0 || resetSeconds <= 0 || resetSeconds > maxDurationSeconds)
        return minPageMs;
    // Leave some points for the rest of the client. Round up, never down.
    const auto budget = std::max(1, remaining - 20);
    return std::max(minPageMs, int(((resetSeconds + 1) * 1000 + budget - 1) / budget));
}

// No local copy of the followers database. The committed cursor is the
// authority on resume. The read cursor can be up to six pages ahead.
class Transfer
{
    struct Page {
        QString after;
        QJsonArray rows;
    };
    QQueue<Page> queue_;
    QString readCursor_;
    QString confirmed_;
    bool endOfScan_ = false;
    QSet<QString> cursors_;
    QStringList check_;
    QJsonArray fixes_;
    int removed_ = 0;
    bool finalRead_ = false;
    bool includeLatest_ = false;
    QJsonArray latest_;
    QJsonObject pending_;
    bool reading_ = false;
    QString phase_;
    int index_ = 0;
    int count_ = 0;
    int total_ = -1;

    static bool validId(const QString &id)
    {
        const auto n = id.toULongLong();
        return n && id.size() <= 19 && QString::number(n) == id;
    }

    bool acceptState(const QJsonObject &s, bool opening)
    {
        const auto step = s.value("phase").toString();
        const auto idx = s.value("index").toInt(-1);
        const auto n = s.value("count").toInt(-1);
        const auto after = s.value("cursor").toString();
        if (idx < 0 || n < 0 || !s.value("cursor").isString() || after.size() > 2048 ||
            (step != "scan" && step != "head" && step != "verify" && step != "done" && step != "review"))
            return false;
        if (step == "review" && (opening || phase_ != "verify" || !includeLatest_))
            return false;
        if (!opening)
        {
            if (pending_.isEmpty() || idx != index_ + 1) return false;
            if (phase_ == "verify")
            {
                if (step == "head")
                {
                    if (!after.isEmpty() || n != count_) return false;
                }
                else
                {
                    if ((step != "done" && step != "review") ||
                        s.value("observed").toInt(-1) != total_ || !after.isEmpty())
                        return false;
                    const int added = n - (count_ - removed_);
                    if (added < 0 || added > latest_.size() ||
                        (includeLatest_ && (step == "done") != (n == total_)))
                        return false;
                }
            }
            else
            {
                const auto next = pending_.value("after").toString();
                if (n < count_ || n > count_ + pending_.value("rows").toArray().size()) return false;
                if (step == phase_)
                {
                    if (next.isEmpty() || after != next) return false;
                }
                else if (!(phase_ == "scan" && step == "head" && next.isEmpty() && after.isEmpty()) &&
                         !(phase_ == "head" && step == "verify" && after.isEmpty()))
                    return false;
            }
        }
        if (step != phase_)
        {
            if (reading_ || !queue_.isEmpty()) return false;
            cursors_.clear();
            if (!after.isEmpty()) cursors_.insert(after);
            readCursor_ = after;
            endOfScan_ = false;
            finalRead_ = false;
            latest_ = {};
            includeLatest_ = false;
            removed_ = 0;
            check_.clear();
            fixes_ = QJsonArray{};
            if (step == "verify")
            {
                includeLatest_ = s.value("finalPage").toBool();
                if (!s.value("check").isArray() || s.value("check").toArray().size() > 100)
                    return false;
                for (const auto &item : s.value("check").toArray())
                {
                    const auto id = item.toString();
                    if (!validId(id) || check_.contains(id)) return false;
                    check_ << id;
                }
            }
        }
        if (step == "done" || step == "review")
        {
            total_ = s.value("observed").toInt(-1);
            if (total_ < 0) return false;
        }
        confirmed_ = after;
        phase_ = step;
        index_ = idx;
        count_ = n;
        pending_ = {};
        return true;
    }

public:
    bool open(const QJsonObject &s)
    {
        *this = Transfer{};
        return acceptState(s,true);
    }
    bool acknowledge(const QJsonObject &s) { return acceptState(s,false); }
    int count() const { return count_; }
    int total() const { return total_; }
    bool done() const { return phase_ == "done"; }
    bool review() const { return phase_ == "review"; }
    bool scanning() const { return phase_ == "scan"; }

    bool canRead() const
    {
        if (reading_) return false;
        if (phase_ == "scan") return !endOfScan_ && queue_.size() < 6;
        if (phase_ == "head") return pending_.isEmpty() && queue_.isEmpty();
        return phase_ == "verify" && !finalRead_;
    }

    QUrlQuery beginRead(const QString &room)
    {
        reading_ = true;
        QUrlQuery query;
        query.addQueryItem("broadcaster_id",room);
        query.addQueryItem("first","100");
        if (phase_ == "verify")
        {
            if (!check_.isEmpty()) query.addQueryItem("user_id",check_.front());
        }
        else if (!readCursor_.isEmpty())
            query.addQueryItem("after",QString::fromLatin1(QUrl::toPercentEncoding(readCursor_)));
        return query;
    }

    bool consume(const QJsonObject &s)
    {
        if (!reading_ || !s.value("data").isArray()) return false;
        const auto list = s.value("data").toArray();
        const bool correction = phase_ == "verify" && !check_.isEmpty();
        const auto total = s.value("total").toInt(-1);
        const auto after = s.value("pagination").toObject().value("cursor").toString();
        if (correction)
        {
            if (total < 0 || list.size() > 1 || !s.value("pagination").isObject() ||
                !s.value("pagination").toObject().isEmpty()) return false;
        }
        else if (total < 0 || list.size() > 100 || !s.value("pagination").isObject() ||
                 (!s.value("pagination").toObject().isEmpty() && after.isEmpty()) ||
                 (list.isEmpty() && (!after.isEmpty() || (total > 0 && readCursor_.isEmpty()))) ||
                 after.size() > 2048 || (!after.isEmpty() && cursors_.contains(after)))
            return false;

        QJsonArray rows;
        for (const auto &v : list)
        {
            const auto item = v.toObject();
            const auto id = item.value("user_id").toString();
            const auto date = QDateTime::fromString(item.value("followed_at").toString(),Qt::ISODate);
            if (!validId(id) || (correction && id != check_.front()) ||
                !date.isValid() || date.toSecsSinceEpoch() <= 0) return false;
            rows.append(QJsonArray{id,date.toSecsSinceEpoch()});
        }
        reading_ = false;
        if (correction)
        {
            const auto id = check_.takeFirst();
            if (list.isEmpty()) ++removed_;
            fixes_.append(list.isEmpty() ? QJsonValue(QJsonArray{id,0}) : rows.first());
            return true;
        }
        total_ = total;
        if (phase_ == "verify")
        {
            // Unfiltered read confirms moderator access even if the last
            // targeted lookup returned an empty list.
            if (includeLatest_)
            {
                QSet<QString> ids;
                for (const auto &row : std::as_const(rows))
                {
                    const auto id = row.toArray().first().toString();
                    if (ids.contains(id)) return false;
                    ids.insert(id);
                }
                latest_ = rows;
            }
            finalRead_ = true;
            return !list.isEmpty() || total == 0;
        }
        if (!after.isEmpty()) cursors_.insert(after);
        readCursor_ = after;
        endOfScan_ = after.isEmpty();
        queue_.enqueue(Page{after,rows});
        return true;
    }

    bool canSend() const
    {
        return pending_.isEmpty() &&
            (finalRead_ || queue_.size() >= 3 || (!queue_.isEmpty() && (endOfScan_ || phase_ == "head")));
    }

    QJsonObject beginPacket()
    {
        if (!canSend()) return {};
        if (finalRead_)
        {
            pending_ = QJsonObject{{"op","finish2"},{"index",index_},{"phase","verify"},
                {"fixes",fixes_},{"expected",count_-removed_},{"observed",total_}};
            if (includeLatest_)
            {
                pending_.insert("latest",latest_);
                pending_.insert("retain","retain-for-recheck-v1");
            }
        }
        else
        {
            QJsonArray rows;
            QString after;
            for (int i=0; i<3 && !queue_.isEmpty(); ++i)
            {
                auto p = queue_.dequeue();
                after = p.after;
                for (const auto &row : std::as_const(p.rows)) rows.append(row);
            }
            pending_ = QJsonObject{{"op","batch2"},{"index",index_},{"phase",phase_},
                {"before",confirmed_},{"after",after},{"rows",rows}};
        }
        return pending_;
    }
};
}  // namespace chatterino::snapshot
