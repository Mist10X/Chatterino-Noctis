// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/Channel.hpp"

#include "Application.hpp"
#include "messages/AutoModHeldDeduper.hpp"
#include "messages/Emote.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageElement.hpp"
#include "messages/MessageSimilarity.hpp"
#include "providers/seventv/SeventvPaints.hpp"
#include "singletons/Logging.hpp"
#include "singletons/Settings.hpp"
#include "util/ChannelHelpers.hpp"

#include <QRegularExpression>

#include <cassert>

namespace {

constexpr uint8_t MAX_RECURSION = 64;

struct RecursionGuard {
    constexpr RecursionGuard(uint8_t *count) noexcept
        : count(count)
    {
        assert(*count < MAX_RECURSION);
        *this->count += 1;
    }
    RecursionGuard(const RecursionGuard &) = delete;
    RecursionGuard(RecursionGuard &&) = delete;
    RecursionGuard &operator=(const RecursionGuard &) = delete;
    RecursionGuard &operator=(RecursionGuard &&) = delete;
    constexpr ~RecursionGuard()
    {
        *this->count -= 1;
    }

    uint8_t *count;
};

}  // namespace

namespace chatterino {

//
// Channel
//
Channel::Channel(const QString &name, Type type, bool watching)
    : completionModel(new TabCompletionModel(*this, nullptr))
    , lastDate_(QDate::currentDate())
    , name_(name)
    , messages_(getSettings()->scrollbackSplitLimit)
    , type_(type)
    , watching_(watching)
{
    if (this->isTwitchChannel())
    {
        this->platform_ = "twitch";
    }

    if (this->isKickChannel())
    {
        this->platform_ = "kick";
        this->messagePlatform_ = MessagePlatform::Kick;
    }
    else if (this->isYouTubeChannel())
    {
        this->platform_ = "youtube";
        this->messagePlatform_ = MessagePlatform::YouTube;
    }
    else
    {
        this->messagePlatform_ = MessagePlatform::AnyOrTwitch;
    }
}

Channel::~Channel()
{
    auto *app = tryGetApp();
    if (app && this->anythingLogged_)
    {
        app->getChatLogger()->closeChannel(this->name_, this->platform_);
    }
}

Channel::Type Channel::getType() const
{
    return this->type_;
}

const QString &Channel::getName() const
{
    return this->name_;
}

const QString &Channel::getDisplayName() const
{
    return this->getName();
}

const QString &Channel::getLocalizedName() const
{
    return this->getName();
}

bool Channel::isTwitchChannel() const
{
    return this->type_ >= Type::Twitch && this->type_ < Type::TwitchEnd;
}

bool Channel::isWatching() const
{
    return this->watching_;
}

bool Channel::isKickChannel() const
{
    return this->type_ == Type::Kick;
}

bool Channel::isYouTubeChannel() const
{
    return this->type_ == Type::YouTube;
}

bool Channel::isTwitchOrKickChannel() const
{
    return this->isTwitchChannel() || this->isKickChannel();
}

bool Channel::isEmpty() const
{
    return this->name_.isEmpty();
}

bool Channel::hasMessages() const
{
    return !this->messages_.empty();
}

size_t Channel::countMessages() const
{
    return this->messages_.size();
}

std::vector<MessagePtr> Channel::getMessageSnapshot() const
{
    return this->messages_.getSnapshot();
}

std::vector<MessagePtr> Channel::getMessageSnapshot(size_t nItems) const
{
    return this->messages_.lastN(nItems);
}

std::vector<MessagePtrMut> Channel::getMessageSnapshotMut(size_t nItems) const
{
    return this->messages_.lastNBy<MessagePtrMut>(nItems, [](const auto &msg) {
        return std::const_pointer_cast<Message>(msg);
    });
}

MessagePtr Channel::getLastMessage() const
{
    auto last = this->messages_.last();
    if (last)
    {
        return *std::move(last);
    }
    return nullptr;
}

void Channel::addMessage(MessagePtr message, MessageContext context,
                         std::optional<MessageFlags> overridingFlags)
{
    if (context == MessageContext::Original &&
        message->channelNotice == Message::ChannelNotice::AutoModHeld)
    {
        if (!this->autoModHeldNotices_)
            this->autoModHeldNotices_ = std::make_unique<AutoModHeldDeduper>();
        if (!this->autoModHeldNotices_->shouldDisplay(message->id))
            return;
    }
    message->freeze();

    MessagePtr deleted;

    if (context == MessageContext::Original && this->getType() != Type::None)
    {
        // Only log original messages
        auto isDoNotLogSet =
            (overridingFlags && overridingFlags->has(MessageFlag::DoNotLog)) ||
            message->flags.has(MessageFlag::DoNotLog);

        if (!isDoNotLogSet)
        {
            // Only log messages where the `DoNotLog` flag is not set
            getApp()->getChatLogger()->addMessage(this->name_, message,
                                                  this->platform_,
                                                  this->getCurrentStreamID());
            this->anythingLogged_ = true;
        }
    }

    if (this->messages_.pushBack(message, deleted))
    {
        this->messageRemovedFromStart(deleted);
    }

    this->noteChatter(*message);
    this->messageAppended.invoke(message, overridingFlags);
}

void Channel::resetAutoModHeldNotices()
{
    this->autoModHeldNotices_.reset();
}

void Channel::noteChatter(const Message &message)
{
    if (this->getType() == Type::Twitch && !message.userID.isEmpty() &&
        !message.flags.has(MessageFlag::System))
    {
        getApp()->getSeventvPaints()->noteTwitchChatter(message.loginName,
                                                       message.userID,
                                                       !message.flags.has(MessageFlag::RecentMessage));
    }
}

void Channel::addSystemMessage(const QString &contents)
{
    auto msg = makeSystemMessage(contents);
    this->addMessage(msg, MessageContext::Original);
}

void Channel::addOrReplaceTimeout(MessagePtr message, const QDateTime &now)
{
    addOrReplaceChannelTimeout(
        this->getMessageSnapshot(), std::move(message), now,
        [this](auto /*idx*/, auto msg, auto replacement) {
            this->replaceMessage(msg, replacement);
        },
        [this](auto msg) {
            this->addMessage(msg, MessageContext::Original);
        },
        true);
}

void Channel::addOrReplaceClearChat(MessagePtr message, const QDateTime &now)
{
    addOrReplaceChannelClear(
        this->getMessageSnapshot(20), std::move(message), now,
        [this](auto /*idx*/, auto msg, auto replacement) {
            this->replaceMessage(msg, replacement);
        },
        [this](auto msg) {
            this->addMessage(msg, MessageContext::Original);
        });
}

void Channel::disableAllMessages()
{
    for (const auto &message : this->getMessageSnapshot())
    {
        if (message->flags.hasAny({MessageFlag::System, MessageFlag::Timeout,
                                   MessageFlag::Whisper}))
        {
            continue;
        }

        message->flags.set(MessageFlag::Disabled);
    }
}

void Channel::addMessagesAtStart(const std::vector<MessagePtr> &_messages)
{
    for (const auto &msg : _messages)
    {
        msg->freeze();
    }

    std::vector<MessagePtr> addedMessages =
        this->messages_.pushFront(_messages);

    for (const auto &msg : addedMessages)
    {
        this->noteChatter(*msg);
    }

    if (addedMessages.size() != 0)
    {
        this->messagesAddedAtStart.invoke(addedMessages);
    }
}

void Channel::fillInMissingMessages(const std::vector<MessagePtr> &messages)
{
    if (messages.empty())
    {
        return;
    }
    for (const auto &msg : messages)
    {
        msg->freeze();
    }

    auto snapshot = this->getMessageSnapshot();
    if (snapshot.size() == 0)
    {
        // There are no messages in this channel yet so we can just insert them
        // at the front in order
        std::unordered_set<QString> seen;
        std::vector<MessagePtr> unique;
        unique.reserve(messages.size());
        for (const auto &message : messages)
            if (message->id.isEmpty() || seen.insert(message->id).second)
                unique.push_back(message);
        this->messages_.pushFront(unique);
        this->filledInMessages.invoke(unique);
        return;
    }

    const auto persistedModeration = [](const MessagePtr &msg) {
        return msg->id.startsWith(QStringLiteral("eventsub-lift:")) ||
               msg->id.startsWith(QStringLiteral("eventsub-action:")) ||
               msg->id.startsWith(QStringLiteral("twitch-modlog:"));
    };
    // Pages are usually much smaller than the channel. Only index their IDs.
    std::unordered_set<QString> missingIds;
    missingIds.reserve(messages.size());
    for (const auto &msg : messages)
    {
        if (!msg->id.isEmpty())
        {
            missingIds.insert(msg->id);
        }
    }
    const QDateTime *newestTime = nullptr;
    size_t tailOccurrences = 0;
    for (const auto &msg : snapshot)
    {
        tailOccurrences += msg == snapshot.back();
        const auto &time = msg->serverReceivedTime;
        if (time.isValid() && (!newestTime || time > *newestTime))
        {
            newestTime = &time;
        }
        // Persisted EventSub moderation notices have real, stable IDs even
        // though they are presented as system messages.
        if (!missingIds.empty() && !msg->id.isEmpty() &&
            (!msg->flags.has(MessageFlag::System) || persistedModeration(msg)))
        {
            missingIds.erase(msg->id);
        }
    }

    std::vector<MessagePtr> missing;
    missing.reserve(messages.size());
    bool appendAtEnd = tailOccurrences == 1;
    for (const auto &msg : messages)
    {
        if (!msg->id.isEmpty() && missingIds.erase(msg->id) == 0)
        {
            continue;
        }
        missing.push_back(msg);
        // An ID-less or untracked system row can share an existing pointer.
        // Keep the original anchor-by-anchor semantics for those rows.
        appendAtEnd = appendAtEnd && !msg->id.isEmpty() &&
                      (!msg->flags.has(MessageFlag::System) || persistedModeration(msg)) &&
                      msg->serverReceivedTime.isValid() &&
                      (!newestTime || msg->serverReceivedTime >= *newestTime);
    }
    if (missing.empty())
    {
        return;
    }
    if (appendAtEnd && this->messages_.pushBackIfLast(snapshot.back(), missing))
    {
        this->filledInMessages.invoke(missing);
        return;
    }

    // Common replay pages contain chronological ordinary messages. Consume
    // the existing rows once, keeping system notices in their original slots
    // and preserving the order of equal timestamps. A changed queue or a
    // page with special anchors uses the per-anchor insertion path below.
    const bool orderedPage =
        tailOccurrences == 1 &&
        std::ranges::all_of(missing, [&](const auto &msg) {
            return !msg->id.isEmpty() && msg->serverReceivedTime.isValid() &&
                   !msg->flags.has(MessageFlag::System) && !persistedModeration(msg);
        }) &&
        std::ranges::is_sorted(missing, {}, [](const auto &msg) {
            return msg->serverReceivedTime;
        });
    if (orderedPage)
    {
        std::vector<MessagePtr> merged;
        merged.reserve(snapshot.size() + missing.size());
        auto incoming = missing.begin();
        for (const auto &existing : snapshot)
        {
            if (existing->serverReceivedTime.isValid() &&
                (!existing->flags.has(MessageFlag::System) ||
                 persistedModeration(existing)))
            {
                while (incoming != missing.end() &&
                       (*incoming)->serverReceivedTime < existing->serverReceivedTime)
                {
                    merged.push_back(*incoming++);
                }
            }
            merged.push_back(existing);
        }
        merged.insert(merged.end(), incoming, missing.end());
        if (this->messages_.replaceIfUnchanged(snapshot, merged))
        {
            this->filledInMessages.invoke(missing);
            return;
        }
    }

    // Keep track of the last message in the channel. We need this value
    // to allow concurrent appends to the end of the channel while still
    // being able to insert just-loaded historical messages at the end
    // in the correct place.
    auto lastMsg = snapshot[snapshot.size() - 1];
    for (const auto &msg : missing)
    {
        bool insertedFlag = false;
        for (const auto &snapshotMsg : snapshot)
        {
            const auto notice = snapshotMsg->channelNotice;
            const bool chronologicalNotice =
                notice == Message::ChannelNotice::ChatDateDivider ||
                (snapshotMsg->flags.has(MessageFlag::ModerationAction) &&
                 snapshotMsg->flags.hasAny(MessageFlag::Timeout, MessageFlag::Untimeout));
            if (snapshotMsg->flags.has(MessageFlag::System) &&
                !persistedModeration(snapshotMsg) &&
                !(persistedModeration(msg) && chronologicalNotice))
            {
                continue;
            }

            if (snapshotMsg->serverReceivedTime.isValid() &&
                msg->serverReceivedTime < snapshotMsg->serverReceivedTime)
            {
                // We found the first message that comes after the current message.
                // Therefore, we can put the current message directly before. We
                // assume that the messages we are filling in are in ascending
                // order by serverReceivedTime.
                this->messages_.insertBefore(snapshotMsg, msg);
                insertedFlag = true;
                break;
            }
        }

        if (!insertedFlag)
        {
            // We never found a message already in the channel that came after
            // the current message. Put it at the end and make sure to update
            // which message is considered "the end".
            this->messages_.insertAfter(lastMsg, msg);
            lastMsg = msg;
        }
    }

    this->filledInMessages.invoke(missing);
}

void Channel::replaceMessage(const MessagePtr &message,
                             const MessagePtr &replacement)
{
    replacement->freeze();
    int index = this->messages_.replaceItem(message, replacement);

    if (index >= 0)
    {
        this->messageReplaced.invoke((size_t)index, message, replacement);
    }
}

void Channel::replaceMessage(size_t index, const MessagePtr &replacement)
{
    replacement->freeze();

    MessagePtr prev;
    if (this->messages_.replaceItem(index, replacement, &prev))
    {
        this->messageReplaced.invoke(index, prev, replacement);
    }
}

bool Channel::replaceMessage(size_t hint, const MessagePtr &message,
                             const MessagePtr &replacement)
{
    replacement->freeze();

    auto index = this->messages_.replaceItem(hint, message, replacement);
    if (index >= 0)
    {
        this->messageReplaced.invoke(static_cast<size_t>(index), message, replacement);
        return true;
    }
    return false;
}

void Channel::disableMessage(const QString &messageID)
{
    auto msg = this->findMessageByID(messageID);
    if (msg != nullptr)
    {
        msg->flags.set(MessageFlag::Disabled);
    }
}

void Channel::mergeFrom(const std::span<std::span<const MessagePtr>> sources)
{
    assert(this->messages_.empty());
    this->messages_.pushFrontWhile([&] {
        MessagePtr max;
        QDateTime dt;
        size_t curI = 0;
        for (size_t i = 0; i < sources.size(); i++)
        {
            auto src = sources[i];
            if (!src.empty())
            {
                QDateTime cur = src.back()->serverReceivedTime;
                if (!dt.isValid() || cur > dt)
                {
                    max = src.back();
                    dt = cur;
                    curI = i;
                }
            }
        }
        if (max)
        {
            sources[curI] = sources[curI].subspan(0, sources[curI].size() - 1);
        }
        return max;
    });
}

void Channel::setMessageLimit(size_t limit)
{
    if (this->messageLimit() == limit) return;
    auto removed = this->messages_.firstN(limit != 0 && this->countMessages() > limit ? this->countMessages() - limit : 0);
    this->messages_.setLimit(limit);
    for (const auto &message : removed) this->messageRemovedFromStart(message);
    this->messageLimitChanged.invoke();
}

size_t Channel::messageLimit() const
{
    return this->messages_.limit() == std::numeric_limits<size_t>::max() ? 0 : this->messages_.limit();
}

void Channel::clearMessages()
{
    this->messages_.clear();
    this->messagesCleared.invoke();
}

MessagePtr Channel::findMessageByID(QStringView messageID)
{
    if (messageID.isEmpty())
    {
        return nullptr;
    }

    MessagePtr res;

    if (auto msg = this->messages_.rfind([messageID](const MessagePtr &msg) {
            return msg->id == messageID;
        });
        msg)
    {
        res = *msg;
    }

    return res;
}

void Channel::applySimilarityFilters(const MessagePtr &message) const
{
    if (!getSettings()->similarityEnabled)
    {
        return;
    }

    const int limit = getSettings()->hideSimilarMaxMessagesToCheck;
    setSimilarityFlags(message, this->messages_.lastN(std::max(0, limit)));
}

MessageSinkTraits Channel::sinkTraits() const
{
    return {
        MessageSinkTrait::AddMentionsToGlobalChannel,
        MessageSinkTrait::RequiresKnownChannelPointReward,
        MessageSinkTrait::UpdateCurrentUserState,
    };
}

bool Channel::canSendMessage() const
{
    return false;
}

bool Channel::isWritable() const
{
    using Type = Channel::Type;
    auto type = this->getType();
    return type != Type::TwitchMentions && type != Type::TwitchLive &&
           type != Type::TwitchAutomod;
}

void Channel::sendMessage(const QString &message)
{
}

bool Channel::isMod() const
{
    return false;
}

bool Channel::isBroadcaster() const
{
    return false;
}

bool Channel::hasModRights() const
{
    return this->isMod() || this->isBroadcaster();
}

bool Channel::hasHighRateLimit() const
{
    return this->isMod() || this->isBroadcaster();
}

bool Channel::isLive() const
{
    return false;
}

bool Channel::isRerun() const
{
    return false;
}

bool Channel::shouldIgnoreHighlights() const
{
    return this->type_ == Type::TwitchAutomod ||
           this->type_ == Type::TwitchMentions ||
           this->type_ == Type::TwitchWhispers;
}

bool Channel::canReconnect() const
{
    return false;
}

void Channel::reconnect()
{
}

QString Channel::getCurrentStreamID() const
{
    return {};
}

std::shared_ptr<Channel> Channel::getEmpty()
{
    static std::shared_ptr<Channel> channel(new Channel("", Type::None));
    return channel;
}

bool Channel::isValidChannelName(QString channelName)
{
    QRegularExpression re("^[0-9a-z][0-9a-z_]{0,24}$",
                          QRegularExpression::CaseInsensitiveOption);
    return re.match(channelName).hasMatch();
}

void Channel::onConnected()
{
}

void Channel::messageRemovedFromStart(const MessagePtr &msg)
{
}

bool Channel::canRecurse() const noexcept
{
    return this->recursionCount_ < MAX_RECURSION;
}

void Channel::upsertPersonalSeventvEmotes(
    const QString &userLogin, const std::shared_ptr<const EmoteMap> &emoteMap)
{
    // This is attempting a (kind-of) surgical replacement of the users' last
    // sent message. The the last message is essentially re-parsed and newly
    // added emotes are inserted where appropriate.

    assertInGuiThread();
    auto snapshot = this->getMessageSnapshot(30);
    if (snapshot.empty())
    {
        return;
    }

    /// Finds the last message of the user (searches the last 30 messages: a
    /// looked-up set comes a moment later, in a busy chat).
    /// If no message is found, `std::nullopt` is returned.
    const auto findMessage = [&]() -> std::optional<MessagePtr> {
        auto size = static_cast<qsizetype>(snapshot.size());
        auto end = std::max<qsizetype>(0, size - 30);

        // explicitly using signed integers here to represent '-1'
        for (qsizetype i = size - 1; i >= end; i--)
        {
            const auto &message = snapshot[i];
            if (message->loginName == userLogin)
            {
                return message;
            }
        }

        return std::nullopt;
    };

    const auto message = findMessage();
    if (!message)
    {
        return;
    }

    using MessageElementVec = std::vector<std::unique_ptr<MessageElement>>;

    /// Tries to find words in the @a textElement that are emotes in the @a emoteMap
    /// (i.e. newly added emotes) and converts these to an emote element
    /// or, if they're zero-width, to a layered emote element.
    const auto upsertWords = [&](MessageElementVec &elements,
                                 TextElement *textElement) {
        QStringList words;
        bool anyChange = false;

        /// Appends a text element with the pending @a words
        /// and clears the vector.
        ///
        /// @pre @a words must not be empty
        const auto flush = [&]() {
            elements.emplace_back(std::make_unique<TextElement>(
                TextElement::CLONE, std::move(words), textElement->getFlags(),
                textElement->color(), textElement->fontStyle()));
            words.clear();
        };

        /// Attempts to insert the emote as a zero-width emote.
        /// If there are pending words to be inserted (i.e. @a words is not empty
        /// and thus there's no previous emote to merge the @a emote with),
        /// or there are no elements in the message yet, the insertion fails.
        ///
        /// @returns `true` iff the insertion succeeded.
        const auto tryInsertZeroWidth = [&](const EmotePtr &emote) -> bool {
            if (!words.empty() || elements.empty())
            {
                // either the last element will be a TextElement _or_
                // there are no elements.
                return false;
            }
            // [THIS IS LARGELY THE SAME AS IN TwitchMessageBuilder::tryAppendEmote]
            // Attempt to merge current zero-width emote into any previous emotes
            auto *asEmote = dynamic_cast<EmoteElement *>(elements.back().get());
            if (asEmote)
            {
                // Make sure to access asEmote before taking ownership when releasing
                auto baseEmote = asEmote->getEmote();
                // Need to remove EmoteElement and replace with LayeredEmoteElement
                auto baseEmoteElement = std::move(elements.back());
                elements.pop_back();

                std::vector<LayeredEmoteElement::Emote> layers{
                    {.ptr = baseEmote, .flags = baseEmoteElement->getFlags()},
                    {.ptr = emote, .flags = MessageElementFlag::Emote},
                };
                elements.emplace_back(std::make_unique<LayeredEmoteElement>(
                    std::move(layers),
                    baseEmoteElement->getFlags() | MessageElementFlag::Emote,
                    textElement->color()));
                return true;
            }

            auto *asLayered =
                dynamic_cast<LayeredEmoteElement *>(elements.back().get());
            if (asLayered)
            {
                asLayered->addEmoteLayer(
                    {.ptr = emote, .flags = MessageElementFlag::Emote});
                asLayered->addFlags(MessageElementFlag::Emote);
                return true;
            }
            return false;
        };

        // Find all words that match a personal emote and replace them with emotes
        const auto prevWords = textElement->words();
        for (const auto &word : prevWords)
        {
            auto emoteIt = emoteMap->find(EmoteName{word});
            if (emoteIt == emoteMap->end())
            {
                words.emplace_back(word);
                continue;
            }
            anyChange = true;

            if (emoteIt->second->zeroWidth)
            {
                if (tryInsertZeroWidth(emoteIt->second))
                {
                    continue;
                }
            }

            flush();

            elements.emplace_back(std::make_unique<EmoteElement>(
                emoteIt->second, MessageElementFlag::Emote));
        }

        if (anyChange)
        {
            flush();
        }
        else
        {
            elements.emplace_back(textElement->clone());
        }
    };

    auto cloned = message.value()->clone();
    // We create a new vector of elements,
    // if we encounter a `TextElement` that contains any emote,
    // we insert an `EmoteElement` (or `LayeredEmoteElement`) at the position.
    MessageElementVec elements;
    elements.reserve(cloned->elements.size());

    std::for_each(
        std::make_move_iterator(cloned->elements.begin()),
        std::make_move_iterator(cloned->elements.end()), [&](auto &&element) {
            MessageElement *elementPtr = element.get();
            auto *textElement = dynamic_cast<TextElement *>(elementPtr);
            auto *linkElement = dynamic_cast<LinkElement *>(elementPtr);
            auto *mentionElement = dynamic_cast<MentionElement *>(elementPtr);

            // Check if this contains the message text
            if (textElement && !linkElement && !mentionElement &&
                textElement->getFlags().has(MessageElementFlag::Text))
            {
                upsertWords(elements, textElement);
            }
            else
            {
                elements.emplace_back(std::forward<decltype(element)>(element));
            }
        });

    cloned->elements = std::move(elements);

    this->replaceMessage(message.value(), cloned);
}

MessagePlatform Channel::messagePlatform() const
{
    return this->messagePlatform_;
}

//
// Indirect channel
//
IndirectChannel::Data::Data(ChannelPtr _channel, Channel::Type _type)
    : channel(std::move(_channel))
    , type(_type)
{
}

IndirectChannel::IndirectChannel(ChannelPtr channel, Channel::Type type)
    : data_(std::make_unique<Data>(std::move(channel), type))
{
}

ChannelPtr IndirectChannel::get() const
{
    return this->data_->channel;
}

void IndirectChannel::reset(ChannelPtr channel)
{
    assert(this->data_->type != Channel::Type::Direct);

    this->data_->channel = std::move(channel);
    this->data_->changed.invoke();
}

pajlada::Signals::NoArgSignal &IndirectChannel::getChannelChanged()
{
    return this->data_->changed;
}

Channel::Type IndirectChannel::getType() const
{
    if (this->data_->type == Channel::Type::Direct)
    {
        return this->get()->getType();
    }

    return this->data_->type;
}

}  // namespace chatterino
