// SPDX-License-Identifier: MIT
#pragma once

#include <QString>
#include <QUrl>

#include <array>

namespace chatterino::noctis {

inline QUrl publicServerUrl(int route, const QString &path)
{
    static const std::array hosts{QStringLiteral("fast-yak-7698.a.tuna.free"),
                                  QStringLiteral("womanly-calm-fossa.cloudpub.ru")};
    QUrl url;
    url.setScheme(QStringLiteral("https"));
    url.setHost(hosts.at(route));
    url.setPath(path);
    return url;
}

}  // namespace chatterino::noctis
