#pragma once

#include "common/network/PublicServerEndpoints.hpp"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>
#include <optional>

class QObject;

namespace chatterino::noctis {

struct PublicServerCredential {
    QByteArray id;
    QByteArray key;
    QByteArray twitchId;
    quint64 generation = 0;
};

struct PublicServerNotice {
    QString id;
    QString type;
    QString text;
    qint64 expiresAtMs;

    bool operator==(const PublicServerNotice &) const = default;
};

struct PublicBanSummary {
    QString userId;
    qint64 banCount;
    qint64 unresolvedChannelCount;
    QStringList channels;
    qint64 snapshotAtMs;
};

using PublicBanSummaryCallback =
    std::function<void(std::optional<PublicBanSummary>)>;

inline constexpr int PUBLIC_BAN_COUNTS_LIMIT = 16;

struct PublicBanCounts {
    QHash<QString, qint64> counts;
    QHash<QString, qint64> unresolvedChannelCounts;
    qint64 snapshotAtMs;
};

using PublicBanCountsCallback =
    std::function<void(std::optional<PublicBanCounts>)>;

enum class PublicBanHistoryStatus { Unresolved, Unbanned, Returned, Superseded };

struct PublicBanHistoryRow {
    qint64 atMs;
    QString channel;
    PublicBanHistoryStatus status;
    std::optional<qint64> liftedAtMs;
    QString lastMessage;
    bool automod;
    std::optional<qint64> banCount;
};

struct PublicBanHistoryPage {
    QString userId;
    QList<PublicBanHistoryRow> rows;
    QString nextCursor;
    std::optional<qint64> totalBans;
};

using PublicBanHistoryCallback =
    std::function<void(std::optional<PublicBanHistoryPage>)>;

enum class PublicServerAction {
    SignIn,
    EnableParticipation,
    Apply,
    Resume,
    CheckStatus,
    Sending,
    Connected,
    Unavailable,
};

void startPublicServerAccess();
void requestPublicServerAccess();
PublicServerAction publicServerAction();
bool canCancelPublicServerApplication();
// Stops local retries only. A request accepted by the server is not revoked.
void cancelPublicServerApplication();
// GUI thread, once per transition from no valid lease to an active lease.
void watchPublicServerConnected(QObject *lifetime, std::function<void()> changed);
bool hasPublicServerRequest();
bool shouldShowPublicServerPrompt();
QString publicServerStatus();
std::optional<PublicServerCredential> publicServerCredential();
// For the signed Mods decision only. A blocked connection has no relay lease.
std::optional<PublicServerCredential> publicServerPolicyCredential();
bool publicServerLeasePending();
void rejectPublicServerLease(quint64 generation);

// GUI thread only. Watchers are disconnected when their context is destroyed.
std::optional<PublicServerNotice> publicServerNotice();
void watchPublicServerNotice(QObject *lifetime, std::function<void()> changed);

// Requests one aggregate for display by a future consumer. Call on the GUI
// thread with a lifetime owner. Unavailable or denied requests produce no data.
void requestPublicBanSummary(const QString &userId, QObject *caller,
                             PublicBanSummaryCallback callback);
// IDs must be canonical, distinct and lexicographically sorted, with 1..16
// entries. Invalid inputs fail locally without contacting the service.
void requestPublicBanCounts(const QStringList &userIds, QObject *caller,
                            PublicBanCountsCallback callback);
void requestPublicBanHistory(const QString &userId, QString cursor, QObject *caller,
                             PublicBanHistoryCallback callback,
                             const QString &channel = {});

}  // namespace chatterino::noctis
