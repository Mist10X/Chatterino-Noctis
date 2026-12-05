// SPDX-FileCopyrightText: 2024 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "messages/MessageSimilarity.hpp"

#include "Application.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "singletons/Settings.hpp"

#include <algorithm>
#include <vector>

namespace {

using namespace chatterino;

float relativeSimilarity(QStringView str1, QStringView str2)
{
    using SizeType = QStringView::size_type;
    if (str1.isEmpty() || str2.isEmpty())
    {
        return 0.F;
    }
    if (str1 == str2)
    {
        return 1.F;
    }
    if (str1.size() < str2.size())
    {
        std::swap(str1, str2);
    }

    // Extending a match needs only the previous row's diagonal cell.
    std::vector<SizeType> lengths(str2.size());
    SizeType longest = 0;
    for (SizeType i = 0; i < str1.size(); ++i)
    {
        SizeType diagonal = 0;
        for (SizeType j = 0; j < str2.size(); ++j)
        {
            auto &length = lengths[j];
            const auto previousRow = length;
            length = str1[i] == str2[j] ? diagonal + 1 : 0;
            longest = std::max(longest, length);
            diagonal = previousRow;
        }
    }
    return float(longest) / float(str1.size());
}

template <std::ranges::bidirectional_range T>
float inMessages(const MessagePtr &msg, const T &messages)
{
    float similarityPercent = 0.0F;
    const int limit = getSettings()->hideSimilarMaxMessagesToCheck;

    for (const auto &prevMsg :
         messages | std::views::reverse |
             std::views::take(std::max(0, limit)))
    {
        if (prevMsg->serverReceivedTime.secsTo(msg->serverReceivedTime) >=
            getSettings()->hideSimilarMaxDelay)
        {
            break;
        }
        if (getSettings()->hideSimilarBySameUser &&
            msg->loginName != prevMsg->loginName)
        {
            continue;
        }
        similarityPercent = std::max(
            similarityPercent,
            relativeSimilarity(msg->messageText, prevMsg->messageText));
    }

    return similarityPercent;
}

}  // namespace

namespace chatterino {

template <std::ranges::bidirectional_range T>
void setSimilarityFlags(const MessagePtr &message, const T &messages)
{
    if (getSettings()->similarityEnabled)
    {
        bool isMyself =
            message->loginName ==
            getApp()->getAccounts()->twitch.getCurrent()->getUserName();
        bool hideMyself = getSettings()->hideSimilarMyself;

        if (isMyself && !hideMyself)
        {
            return;
        }

        if (inMessages(message, messages) > getSettings()->similarityPercentage)
        {
            message->flags.set(MessageFlag::Similar);
            // Similarity is metadata, not a moderation action. In particular,
            // never assign Disabled: hideModerated would hide valid chat.
        }
    }
}

template void setSimilarityFlags<std::vector<MessagePtr>>(
    const MessagePtr &msg, const std::vector<MessagePtr> &messages);

}  // namespace chatterino
