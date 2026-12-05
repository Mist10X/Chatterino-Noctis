// SPDX-FileCopyrightText: 2023 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "common/Channel.hpp"
#include "messages/Message.hpp"

#include <IrcMessage>
#include <QJsonObject>
#include <QString>
#include <QUrl>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace chatterino::recentmessages::detail {

std::vector<Communi::IrcMessage *> parseRecentMessages(
    const QJsonObject &jsonRoot);

std::vector<MessagePtr> buildRecentMessages(
    std::vector<Communi::IrcMessage *> &messages, Channel *channel,
    bool includeDateMarkers = true);

// Owns all IRC rows. Reacquire the channel at each yield, then publish the
// complete page once so moderation actions see preceding rows across slices.
using HistoryChannel = std::function<ChannelPtr()>;
using HistoryRowsReady = std::function<void(const ChannelPtr &,
                                        std::vector<Communi::IrcMessage *>)>;
void parseRecentMessagesAsync(QJsonArray lines, HistoryChannel active,
                              std::function<bool(Communi::IrcMessage *)> keep,
                              HistoryRowsReady ready);
using HistoryPageReady =
    std::function<void(const ChannelPtr &, std::vector<MessagePtr>)>;
void buildRecentMessagesAsync(std::vector<Communi::IrcMessage *> rows,
                              bool includeDateMarkers, HistoryChannel active,
                              HistoryPageReady ready);

QString recentMessagesApiUrlTemplate();
QString fallbackRecentMessagesApiUrlTemplate();

QUrl constructRecentMessagesUrl(
    const QString &name, int limit,
    std::optional<std::chrono::time_point<std::chrono::system_clock>> after,
    std::optional<std::chrono::time_point<std::chrono::system_clock>> before,
    const QString &urlTemplate = {});

}  // namespace chatterino::recentmessages::detail
