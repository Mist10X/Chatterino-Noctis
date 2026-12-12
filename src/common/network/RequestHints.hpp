// SPDX-License-Identifier: MIT
#pragma once

#include <QNetworkRequest>

namespace chatterino::noctis {

// Internal Qt metadata. Never include these hints in direct HTTP headers.
constexpr auto BackgroundChatterAttribute =
    static_cast<QNetworkRequest::Attribute>(QNetworkRequest::User + 51);
constexpr auto ChatUploadAttribute =
    static_cast<QNetworkRequest::Attribute>(QNetworkRequest::User + 52);

}  // namespace chatterino::noctis
