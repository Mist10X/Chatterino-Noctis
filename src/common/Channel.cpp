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

#include <algorithm>
#include <bitset>
#include <cassert>
#include <limits>
#include <unordered_set>

namespace {

constexpr uint8_t MAX_RECURSION = 64;

uint32_t lookupHash(QStringView value)
{
    return static_cast<uint32_t>(qHash(value));
}

constexpr size_t USER_TAG_COUNT = 1U << 15;

uint16_t lookupUserTag(QStringView id)
{
    return static_cast<uint16_t>(lookupHash(id) % USER_TAG_COUNT);
}

uint16_t lookupAuthorHash(QStringView value)
{
    return static_cast<uint16_t>(lookupHash(value));
}

// A short history page should not require indexing all the IDs in a long
// chat. The bit field is only a negative filter; hits require an exact ID.
struct PageIDs {
    explicit PageIDs(std::span<const chatterino::MessagePtr> page)
    {
        this->ids.reserve(page.size());
        for (const auto &msg : page)
        {
            if (!msg->id.isEmpty())
            {
                this->ids.insert(msg->id);
                this->candidates.set(lookupHash(msg->id) %
                                     this->candidates.size());
            }
        }
    }

    bool possible(uint32_t hash) const
    {
        return !this->ids.empty() &&
               this->candidates[hash % this->candidates.size()];
    }

    std::unordered_set<QString> ids;
    std::bitset<8192> candidates;
};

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

Channel::HistoryRow::HistoryRow(const MessagePtr &msg)
    : message(msg)
    , idHash(lookupHash(msg->id))
    , authorHash(lookupAuthorHash(msg->loginName))
    , userTag(lookupUserTag(msg->userID))
    , moderationCandidate(msg->flags.has(MessageFlag::ModerationAction) ||
                          !msg->timeoutUserID.isEmpty() ||
                          !msg->timeoutUser.isEmpty())
    , timeMs(msg->serverReceivedTime.isValid()
                 ? msg->serverReceivedTime.toMSecsSinceEpoch()
                 : std::numeric_limits<qint64>::min())
{
}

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

std::vector<Channel::IndexedMessage> Channel::userMessageCandidates(
    const QSet<QString> &users) const
{
    // One small filter per request. Keep the queue lock free of QString
    // comparisons, badge providers and callbacks into the channel.
    std::bitset<USER_TAG_COUNT> tags;
    for (const auto &user : users)
    {
        tags.set(lookupUserTag(user));
    }
    const bool all = users.isEmpty();
    std::vector<IndexedMessage> matches;
    if (all)
    {
        matches.reserve(this->countMessages());
    }
    size_t index = 0;
    this->messages_.visitRows([&](const HistoryRow &row) {
        if (all || tags[row.userTag])
        {
            matches.emplace_back(index, row.message);
        }
        ++index;
    });
    return matches;
}

std::vector<MessagePtr> Channel::getModerationSnapshot() const
{
    return this->messages_.matchingAndTail(0, [](const HistoryRow &row) {
        return row.moderationCandidate &&
               (row.message->flags.has(MessageFlag::ModerationAction) ||
                !row.message->timeoutUserID.isEmpty());
    });
}

std::vector<MessagePtr> Channel::getUserHistory(
    const QString &userId, HistorySelection selection) const
{
    if (userId.isEmpty())
    {
        return this->getMessageSnapshot();
    }
    const auto tag = lookupUserTag(userId);
    return this->messages_.matchingAndTail(0, [&](const HistoryRow &row) {
        if (row.userTag == tag && row.message->userID == userId)
        {
            return true;
        }
        // Older moderation notices may carry only the target login.
        return selection == HistorySelection::UserCard &&
               row.moderationCandidate && !row.message->timeoutUser.isEmpty() &&
               (row.message->timeoutUserID.isEmpty() ||
                row.message->timeoutUserID == userId);
    });
}

Channel::HistoryPage Channel::filterHistoryPage(
    std::span<const MessagePtr> messages) const
{
    HistoryPage page;
    if (messages.empty())
    {
        return page;
    }
    PageIDs pending(messages);
    this->messages_.visitRows([&](const HistoryRow &row) {
        if (!page.hasChat && !row.message->flags.has(MessageFlag::System))
        {
            page.hasChat = true;
        }
        if (pending.possible(row.idHash))
        {
            pending.ids.erase(row.message->id);
        }
    });
    page.unseen.reserve(pending.ids.size());
    for (const auto &message : messages)
    {
        if (pending.ids.erase(message->id))
        {
            page.unseen.push_back(message);
        }
    }
    return page;
}

std::vector<MessagePtrMut> Channel::getMessageSnapshotMut(size_t nItems) const
{
    return this->messages_.lastNBy<MessagePtrMut>(nItems, [](const MessagePtr &msg) {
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
    // Stacking examines the last 20 rows; disabling old messages needs
    // only the rows of this author. Keep the two sets in chronological order.
    const auto author = lookupAuthorHash(message->timeoutUser);
    auto snapshot =
        this->messages_.matchingAndTail(20, [&](const HistoryRow &row) {
            return row.authorHash == author &&
                   row.message->loginName == message->timeoutUser;
        });
    addOrReplaceChannelTimeout(
        snapshot, std::move(message), now,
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
    this->messages_.visitRows([](const HistoryRow &row) {
        if (!row.message->flags.hasAny({MessageFlag::System,
                                        MessageFlag::Timeout,
                                        MessageFlag::Whisper}))
        {
            row.message->flags.set(MessageFlag::Disabled);
        }
    });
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

    const auto persistedModeration = [](const MessagePtr &msg) {
        return msg->id.startsWith(QStringLiteral("eventsub-lift:")) ||
               msg->id.startsWith(QStringLiteral("eventsub-action:")) ||
               msg->id.startsWith(QStringLiteral("twitch-modlog:"));
    };
    const auto tracked = [&](const MessagePtr &msg) {
        return !msg->flags.has(MessageFlag::System) || persistedModeration(msg);
    };
    const auto anchor = [&](const MessagePtr &msg, bool moderation) {
        return tracked(msg) ||
               (moderation && (msg->channelNotice ==
                                   Message::ChannelNotice::ChatDateDivider ||
                               (msg->flags.has(MessageFlag::ModerationAction) &&
                                msg->flags.hasAny(MessageFlag::Timeout,
                                                  MessageFlag::Untimeout))));
    };

    PageIDs pending(messages);
    std::vector<MessagePtr> missing;
    missing.reserve(messages.size());
    const bool inserted = this->messages_.insertBatch([&](const auto &rows,
                                                          auto &added) {
        size_t tailOccurrences = 0;
        for (const auto &row : rows)
        {
            tailOccurrences += row.message == rows.back().message;
            if (pending.possible(row.idHash) && tracked(row.message))
            {
                pending.ids.erase(row.message->id);
            }
        }
        for (const auto &msg : messages)
        {
            if (msg->id.isEmpty() || pending.ids.erase(msg->id) != 0)
            {
                missing.push_back(msg);
            }
        }
        if (missing.empty())
        {
            return true;
        }
        if (rows.empty())
        {
            // The ring retains the end of a first page larger than its limit.
            for (const auto &message : missing)
            {
                added.emplace_back(0, message);
            }
            return true;
        }

        // The pointer-based fallback is needed only for ambiguous anchors.
        // A date separator or a fresh system row without a stable ID is
        // otherwise safe to merge in the same pass as the surrounding chat.
        if (tailOccurrences != 1)
        {
            return false;
        }
        std::unordered_set<const Message *> untracked;
        for (const auto &msg : missing)
        {
            if (!msg->serverReceivedTime.isValid())
            {
                return false;
            }
            if ((msg->id.isEmpty() || !tracked(msg)) &&
                !untracked.insert(msg.get()).second)
            {
                return false;
            }
        }
        if (!untracked.empty() &&
            std::ranges::any_of(rows, [&](const auto &row) {
                return untracked.contains(row.message.get());
            }))
        {
            return false;
        }

        // Each type of row has its own cursor. Replayed bans and unbans
        // must also stop at date dividers and local moderation notices.
        // Equal times retain arrival order even if old rows are unordered.
        // Find anchors in chronological order, but preserve page order
        // for all rows targeting the same anchor, including unsorted pages.
        std::vector<std::pair<qint64, size_t>> times;
        times.reserve(missing.size());
        for (size_t i = 0; i < missing.size(); ++i)
        {
            times.emplace_back(
                missing[i]->serverReceivedTime.toMSecsSinceEpoch(), i);
        }
        if (!std::is_sorted(times.begin(), times.end()))
        {
            std::sort(times.begin(), times.end());
        }
        added.resize(missing.size());
        size_t chat = 0;
        size_t moderation = 0;
        for (const auto &[time, index] : times)
        {
            const auto &msg = missing[index];
            const bool notice = persistedModeration(msg);
            auto &pos = notice ? moderation : chat;
            while (pos < rows.size() && (rows[pos].timeMs <= time ||
                                         !anchor(rows[pos].message, notice)))
            {
                ++pos;
            }
            added[index] = {pos, msg};
        }
        const auto earlier = [](const auto &a, const auto &b) {
            return a.first < b.first;
        };
        if (!std::is_sorted(added.begin(), added.end(), earlier))
        {
            std::stable_sort(added.begin(), added.end(), earlier);
        }
        return true;
    });

    if (inserted)
    {
        if (!missing.empty())
        {
            this->filledInMessages.invoke(missing);
        }
        return;
    }
    auto snapshot = this->getMessageSnapshot();
    if (snapshot.empty())
    {
        this->messages_.pushFront(missing);
        this->filledInMessages.invoke(missing);
        return;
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
            if (!anchor(snapshotMsg, persistedModeration(msg)))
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

    const auto hash = lookupHash(messageID);
    return this->messages_
        .rfind([&](const HistoryRow &row) {
            return row.idHash == hash && row.message->id == messageID;
        })
        .value_or(nullptr);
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
