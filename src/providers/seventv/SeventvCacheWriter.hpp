// SPDX-License-Identifier: MIT
#pragma once

#include "common/QLogging.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QThreadPool>

#include <utility>

namespace chatterino::seventv {

// Serialize complete snapshots in submission order, including the final save.
// Workers own only values. They never refer back to a provider or the GUI.
class CacheWriter
{
public:
    static CacheWriter &instance()
    {
        static CacheWriter writer;
        return writer;
    }

    template <typename Build>
    void save(QString path, Build build)
    {
        this->pool_.start([path = std::move(path), build = std::move(build)] {
            const auto bytes = QJsonDocument(build()).toJson(QJsonDocument::Compact);
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly) ||
                file.write(bytes) != bytes.size() || !file.commit())
            {
                qCWarning(chatterinoSeventv) << "Cannot save 7TV cache" << path
                                             << file.errorString();
            }
        });
    }

    void drain()
    {
        this->pool_.waitForDone();
    }

private:
    CacheWriter()
    {
        this->pool_.setMaxThreadCount(1);
        this->pool_.setObjectName(QStringLiteral("7TV cache writer"));
    }

    QThreadPool pool_;
};

}  // namespace chatterino::seventv
