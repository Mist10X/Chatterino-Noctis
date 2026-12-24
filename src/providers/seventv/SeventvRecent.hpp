// SPDX-License-Identifier: MIT
#pragma once

#include "messages/Emote.hpp"
#include "messages/Message.hpp"
#include "messages/MessageElement.hpp"

#include <QSet>
#include <iterator>

namespace chatterino::seventv::detail {

// Update the visible elements only. Never feed an old message back into
// the IRC handler, mention detection, automation or logging.
inline MessagePtr resolveLateEmotes(const Message &message, const EmoteMap &map,
                                    const QDateTime &now, qint64 maxAgeMs = 90000)
{
    if (map.empty() || message.userID.isEmpty() || message.messageText.isEmpty() ||
        !message.serverReceivedTime.isValid() ||
        message.flags.hasAny(MessageFlag::RecentMessage, MessageFlag::System,
                             MessageFlag::Whisper, MessageFlag::Disabled,
                             MessageFlag::Subscription, MessageFlag::AutoMod,
                             MessageFlag::SharedMessage))
        return {};
    const auto age = message.serverReceivedTime.msecsTo(now);
    if (age < 0 || age > maxAgeMs) return {};

    std::shared_ptr<Message> updated;
    QSet<QStringView> tokens;
    // Work backwards so splitting a run of plain words cannot shift an
    // element that still needs to be examined.
    for (size_t i = message.elements.size(); i-- > 0;)
    {
        const auto &element = message.elements[i];
        if (element->type() != TextElement::TYPE ||
            element->getFlags() != MessageElementFlag::Text ||
            element->getLink().isValid()) continue;
        const auto *text = dynamic_cast<const TextElement *>(element.get());
        if (!text) continue;
        const auto words = text->words();
        qsizetype start = 0;
        std::vector<std::unique_ptr<MessageElement>> parts;
        const auto appendText = [&](qsizetype end, bool trailing) {
            if (start == end) return;
            auto run = std::make_unique<TextElement>(words.mid(start, end - start).join(u' '),
                MessageElementFlag::Text, text->color(), text->fontStyle());
            run->setTrailingSpace(trailing);
            parts.emplace_back(std::move(run));
        };
        for (qsizetype j = 0; j < words.size(); ++j)
        {
            const auto &word = words[j];
            if (word.isEmpty()) continue;
            const auto it = map.find(EmoteName{word});
            if (it == map.end() || !it->second || it->second->zeroWidth ||
                it->second->modifierPlacement != EmoteModifierPlacement::None)
                continue;
            // Do not turn a suffix split off from a mention into an emote.
            if (message.messageText != word)
            {
                if (tokens.isEmpty())
                    for (auto part : QStringView{message.messageText}.tokenize(u' '))
                        tokens.insert(part);
                if (!tokens.contains(QStringView{word})) continue;
            }
            appendText(j, true);
            auto image = std::make_unique<EmoteElement>(it->second, MessageElementFlag::Emote,
                                                        text->color());
            image->setTrailingSpace(j + 1 < words.size() || text->hasTrailingSpace());
            parts.emplace_back(std::move(image));
            start = j + 1;
        }
        if (parts.empty()) continue;
        appendText(words.size(), text->hasTrailingSpace());
        if (!updated) updated = message.clone();
        auto &elements = updated->elements;
        auto at = elements.erase(elements.begin() + i);
        elements.insert(at, std::make_move_iterator(parts.begin()), std::make_move_iterator(parts.end()));
    }
    return updated;
}

}  // namespace chatterino::seventv::detail
