#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

#include <optional>

namespace chatterino::noctis {

struct PublicServerCredential {
    QByteArray id;
    QByteArray key;
    QByteArray twitchId;
    quint64 generation = 0;
};

void startPublicServerAccess();
void requestPublicServerAccess();
bool hasPublicServerRequest();
bool shouldShowPublicServerPrompt();
QString publicServerStatus();
std::optional<PublicServerCredential> publicServerCredential();
bool publicServerLeasePending();
void rejectPublicServerLease(quint64 generation);
QUrl publicServerUrl(int route, const QString &path);

}  // namespace chatterino::noctis
