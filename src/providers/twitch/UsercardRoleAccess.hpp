// SPDX-License-Identifier: MIT
#pragma once
#include <pajlada/signals/signal.hpp>
#include <QJsonArray>
#include <memory>

namespace chatterino {
class TwitchAccount;
namespace cardroles {
inline std::weak_ptr<TwitchAccount> broadcasterAccess;
inline pajlada::Signals::NoArgSignal accessChanged;

inline bool canManageBoth(const QJsonArray &scopes)
{
    return scopes.contains("channel:manage:moderators") && scopes.contains("channel:manage:vips");
}

inline void setBroadcasterAccess(const std::shared_ptr<TwitchAccount> &account)
{
    if (broadcasterAccess.lock() != account)
    {
        broadcasterAccess = account;
        accessChanged.invoke();
    }
}
}  // namespace cardroles
}  // namespace chatterino
