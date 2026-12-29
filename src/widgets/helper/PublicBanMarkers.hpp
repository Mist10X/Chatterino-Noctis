#pragma once

#include "widgets/helper/PublicBanBatchQueue.hpp"

#include <QCache>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QSet>

#include <optional>

class QWidget;

namespace chatterino {

class PublicBanMarkers final : public QObject
{
public:
    explicit PublicBanMarkers(QObject *parent);

    // Refresh the scope once before evaluating a viewport of authors.
    bool updateSession();
    void observeChange(const QString &uid);
    void receiveChanges(const QByteArray &tokens);
    std::optional<qint64> cachedCount(const QString &uid) const;
    qint64 markerCount(const QString &uid) const;
    std::optional<qint64> requestCount(const QString &uid);
    void reconcileHistory(const QString &uid, std::optional<qint64> total,
                          bool complete, bool unresolved);
    void setVisibleAuthors(QWidget *view, QList<VisibleBanAuthor> authors);
    bool reviewed(const QString &uid) const;
    void markReviewed(const QString &uid);

private:
    friend struct PublicBanMarkersTestAccess;

    struct Result {
        qint64 count;
        qint64 unresolvedChannelCount;
        qint64 expires;
        QByteArray token;
    };

    struct Refresh {
        qint64 due;
        bool retry;
    };

    struct Viewport {
        QPointer<QWidget> view;
        QList<VisibleBanAuthor> authors;
    };

    void pump();
    void expireMarkers();
    void pumpOnDemand();
    void pumpVisible();
    void saveCount(const QString &uid, qint64 count, qint64 unresolvedChannelCount);
    void queueRelayout();
    QString reviewsPath() const;

    QString account_;
    QByteArray installation_;
    std::optional<quint64> generation_;
    quint64 scope_ = 0;
    QStringList reviewed_;
    QCache<QString, Result> results_{4096};
    QCache<QString, Refresh> refresh_{1024};
    QCache<QString, qint64> manualRetry_{128};
    QString manualInFlight_;
    QStringList batchInFlight_;
    QSet<QString> superseded_;
    qint64 nextExpiry_ = 0;
    QHash<QWidget *, Viewport> viewports_;
    PublicBanBatchQueue visibleQueue_;
    QList<QString> onDemand_;
    QElapsedTimer clock_;
    QTimer timer_;
    QTimer dispatch_;
    QTimer relayout_;
};

PublicBanMarkers &publicBanMarkers();

}  // namespace chatterino
