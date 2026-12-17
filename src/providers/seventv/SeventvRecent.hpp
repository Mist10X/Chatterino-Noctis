// SPDX-License-Identifier: MIT
#pragma once

#include "messages/Emote.hpp"
#include "messages/Message.hpp"
#include "messages/MessageElement.hpp"

namespace chatterino::seventv::detail {

// Only repair recent stand-alone codes. No second IRC parse, logging,
// bot dispatch, link lookup, notification or mutation of a frozen message.
inline MessagePtr resolveLateEmote(const Message &message, const EmotePtr &emote,
                                   const QDateTime &now)
{
    if (!emote || emote->zeroWidth || message.messageText != emote->name.string ||
        message.userID.isEmpty() || !message.serverReceivedTime.isValid() ||
        message.flags.hasAny(MessageFlag::RecentMessage, MessageFlag::System,
                             MessageFlag::Whisper, MessageFlag::Disabled,
                             MessageFlag::Subscription, MessageFlag::AutoMod,
                             MessageFlag::SharedMessage))
        return {};
    const auto age = message.serverReceivedTime.msecsTo(now);
    if (age < 0 || age > 20000) return {};

    for (size_t i = 0; i < message.elements.size(); ++i)
    {
        const auto &element = message.elements[i];
        if (element->type() != TextElement::TYPE ||
            element->getFlags() != MessageElementFlag::Text ||
            element->getLink().isValid()) continue;
        const auto *text = dynamic_cast<const TextElement *>(element.get());
        if (!text || text->words() != QStringList{message.messageText}) continue;

        auto updated = message.clone();
        auto image = std::make_unique<EmoteElement>(emote, MessageElementFlag::Emote, text->color());
        image->setTrailingSpace(text->hasTrailingSpace());
        updated->elements[i] = std::move(image);
        return updated;
    }
    return {};
}

}  // namespace chatterino::seventv::detail
