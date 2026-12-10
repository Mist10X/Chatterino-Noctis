// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonDocument>
#include <functional>

namespace chatterino {

// A valid document is delivered on the GUI thread. A cache miss leaves the
// current provider state untouched while the network request runs.
void readProviderEmotesCacheAsync(const QString &id, const QString &provider,
                                 std::function<void(QJsonDocument)> callback);

}  // namespace chatterino
