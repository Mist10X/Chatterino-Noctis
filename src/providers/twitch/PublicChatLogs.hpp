// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

class QObject;
namespace chatterino { struct Message; }

namespace chatterino::publiclogs {

/// A person's older messages in one channel, read straight from the public
/// rustlog mirrors (logs.zonian.dev, logs.twitchmetrics.xyz, logs.spanix.team)
/// by Twitch user ID.
///
/// One request at a time per service and 1.5 s
/// between two of them; a 429/503 holds that service back; a person or channel
/// that opted out of logging (HTTP 403) is not asked again this session, on any
/// mirror.
///
/// The usercard receives: {identity:{user_id,user}, channel, source:"public_logs",
/// status: found|empty|refused|error, rows:[{id,user,user_id,channel,time_utc,
/// text,display_name,color,badges,first_msg}], more, next_cursor, error}.
using PageCallback = std::function<void(const QJsonObject &page)>;

/// Original Twitch tags for recently seen messages only. No chat text or disk I/O.
void rememberChatBadges(const Message &message, const QString &channel);
QJsonObject cachedChatBadges(const QString &uid, const QString &channel,
                             const QString &id);

/// One page (newest first). `before` is the previous page's next_cursor
/// ({time_utc,id}) or empty for the newest page. The callback is dropped when
/// `caller` is gone. Count subscribers to the newest prefetch can also
/// receive ID-only updates from late mirrors. History is delivered once.
void requestPage(const QString &userId, const QString &login,
                 const QString &channel, const QJsonObject &before,
                 const QObject *caller, PageCallback callback,
                 bool sampleCount = false, bool fresh = false);

/// Starts on the newest page in the background (the usercard calls it when
/// it opens). A requestPage for that page shortly after gets it at once, or
/// joins the request still running.
void prefetch(const QString &userId, const QString &login,
              const QString &channel);

/// Deliver exact cached rows first, then a bounded page for missing IDs.
/// Each batch can arrive separately. Validate the current card on every callback.
void requestDecorations(const QString &uid, const QString &login, const QString &room,
                        const QJsonObject &before, const QSet<QString> &ids,
                        const QObject *caller, PageCallback callback);

/// Messages a page returns at most.
constexpr int PAGE_SIZE = 100;
/// Display saturates at 999 confirmed distinct messages, independently of
/// the upstream raw-line limits (which may include duplicates).
constexpr int COUNT_LIMIT = 999;
constexpr int COUNT_FETCH_LIMIT = 1100;
QString countDisplay(int count);

/// A card can obtain the same message from several pages and Twitch
/// moderation history. Keep IDs, not page totals, and
/// never shrink the count when the scrollback discards older visible rows.
/// Public data is kept separately so a source refusal can revoke it.
class MessageCount
{
public:
    enum class Source { Public, Other, Twitch };
    void observePage(const QJsonObject &page, const QString &userId,
                     const QString &channel, Source source);
    void observeMessage(const QString &id, Source source);
    bool observeChatMessage(const Message &message, const QString &userId,
                            const QString &channel);
    void markAvailable(Source source);
    void setTwitchCount(std::optional<int> count);
    void clearTwitch();
    int total() const;
    QString display() const { return countDisplay(this->total()); }
    QJsonArray publicIds() const;

private:
    struct Observed {
        QSet<QString> ids;
        bool available = false;
    };
    Observed &bucket(Source source);
    Observed public_;
    Observed other_;
    Observed twitch_;
    std::optional<int> twitchCount_;
};

/// One raw IRC line of a mirror's answer as a history row, or nothing when it
/// is not this person's chat message in this channel.
std::optional<QJsonObject> parseLine(const QByteArray &line,
                                     const QString &userId,
                                     const QString &channel);

/// What a 403 body refuses: "user", "channel" or "" (not an opt-out).
QString refusalKind(const QByteArray &body);

/// Tests only: other mirror base URLs and spacing; forgets opt-outs.
void setMirrorsForTesting(const QStringList &mirrors, int spacingMs);

}  // namespace chatterino::publiclogs
