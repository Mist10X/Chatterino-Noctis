#pragma once

#include "providers/liveupdates/RelayRouting.hpp"

#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/Mist1XVersion.hpp"
#    include "common/network/PublicServerAccess.hpp"
#endif

namespace chatterino::noctis {

enum class EventProvider { SevenTV, BetterTTV };

inline LiveUpdateRelayFactory eventRelayFactory(EventProvider provider)
{
#ifdef NOCTIS_PUBLIC_RELAY
    return [provider](int route) -> std::optional<LiveUpdateRelayDestination> {
        auto credential = publicServerCredential();
        if (!credential)
        {
            return std::nullopt;
        }
        const auto path = provider == EventProvider::SevenTV
                              ? QStringLiteral("/public/7tv/events")
                              : QStringLiteral("/public/bttv/events");
        auto target = publicServerUrl(route, path);
        target.setScheme(QStringLiteral("wss"));
        return LiveUpdateRelayDestination{
            {.url = std::move(target),
             .headers = {
                 {"X-Noctis-Client", credential->id.toStdString()},
                 {"X-Noctis-Key", credential->key.toStdString()},
                 {"X-Noctis-Version", MIST1X_VERSION},
                 {"X-Noctis-Route", route == 0 ? "tuna" : "cloudpub"},
             },
             .requireHostnameVerification = true},
            credential->generation,
        };
    };
#else
    (void)provider;
    return {};
#endif
}

}  // namespace chatterino::noctis
