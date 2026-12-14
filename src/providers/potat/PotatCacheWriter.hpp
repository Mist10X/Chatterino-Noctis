// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QThreadPool>

namespace chatterino::potat {

// Commit complete snapshots in submission order. Only values captured by
// this job cross threads. No calls into the application during shutdown.
class CacheWriter
{
public:
    CacheWriter()
    {
        this->pool_.setMaxThreadCount(1);
        this->pool_.setObjectName(QStringLiteral("Potat cache writer"));
    }

    static CacheWriter &instance()
    {
        static CacheWriter writer;
        return writer;
    }

    void save(const QString &path, const QString &meta, const QByteArray &data,
              const QString &etag, const QString &login = {})
    {
        this->pool_.start([path, meta, data, etag, login] {
            if (!commit(path, data))
                return;
            QJsonObject metadata{{QStringLiteral("etag"), etag}};
            if (!login.isEmpty())
                metadata.insert(QStringLiteral("login"), login);
            commit(meta, QJsonDocument(metadata).toJson(QJsonDocument::Compact));
        });
    }

private:
    static bool commit(const QString &path, const QByteArray &bytes)
    {
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) &&
               file.write(bytes) == bytes.size() && file.commit();
    }

    QThreadPool pool_;  // Destructor drains submitted work.
};

}  // namespace chatterino::potat
