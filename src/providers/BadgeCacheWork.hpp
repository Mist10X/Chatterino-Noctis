// SPDX-License-Identifier: MIT
#pragma once

#include <QByteArray>
#include <QFile>
#include <QFutureWatcher>
#include <QSaveFile>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>

#include <memory>
#include <optional>
#include <utility>

namespace chatterino {

// Single-flight per provider. The worker never dereferences the provider.
// Only the GUI accepts a result and advances the cache, in that order.
class BadgeCacheWork
{
public:
    BadgeCacheWork()
    {
        this->pool_.setMaxThreadCount(1);
    }

    template <class Data, class Parse, class Apply, class Done>
    void prepare(QObject *owner, QString path, qsizetype maxBytes,
                 std::optional<QByteArray> input, Parse parse, Apply apply,
                 Done done)
    {
        struct Result {
            QByteArray bytes;
            Data data;
            bool valid = false;
            bool unchanged = false;
        };
        using Future = QFutureWatcher<std::shared_ptr<Result>>;
        const bool fromCache = !input;
        auto *watcher = new Future(owner);
        QObject::connect(watcher, &Future::finished, owner,
            [this, watcher, path, fromCache, apply = std::move(apply),
             done = std::move(done)]() mutable {
                auto result = watcher->future().takeResult();
                watcher->deleteLater();
                const bool changed = result->valid && !result->unchanged &&
                                     apply(result->data);
                if (changed)
                {
                    this->accepted_ = result->bytes;
                }
                const bool success = changed || result->unchanged;
                // Destroy displaced assignment maps outside the GUI lock.
                this->pool_.start([result = std::move(result), path,
                                   write = changed && !fromCache] {
                    if (!write) return;
                    QSaveFile file(path);
                    if (!file.open(QIODevice::WriteOnly) ||
                        file.write(result->bytes) != result->bytes.size() ||
                        !file.commit())
                    {
                        qWarning("Cannot update the chat badge cache");
                    }
                });
                done(success, changed);
            });
        watcher->setFuture(QtConcurrent::run(&this->pool_,
            [path, maxBytes, input = std::move(input), previous = this->accepted_,
             parse = std::move(parse)] {
                auto result = std::make_shared<Result>();
                if (!input)
                {
                    QFile file(path);
                    if (!file.open(QIODevice::ReadOnly)) return result;
                    result->bytes = file.read(maxBytes + 1);
                    if (file.error() != QFileDevice::NoError) return result;
                }
                else
                {
                    result->bytes = *input;
                }
                if (result->bytes.isEmpty() || result->bytes.size() > maxBytes)
                    return result;
                result->unchanged = result->bytes == previous;
                result->valid = result->unchanged || parse(result->bytes, result->data);
                return result;
            }));
    }

private:
    QByteArray accepted_;
    QThreadPool pool_;
};

}  // namespace chatterino
