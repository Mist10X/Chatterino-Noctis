// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "widgets/dialogs/EmotePopup.hpp"

#include "Application.hpp"
#include "common/enums/MessageContext.hpp"
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "controllers/hotkeys/HotkeyController.hpp"
#include "debug/Benchmark.hpp"
#include "messages/Emote.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageElement.hpp"
#include "providers/bttv/BttvEmotes.hpp"
#include "providers/emoji/Emojis.hpp"
#include "providers/ffz/FfzEmotes.hpp"
#include "providers/kick/KickAccount.hpp"
#include "providers/kick/KickChatServer.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "providers/seventv/SeventvPersonalEmotes.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "util/Helpers.hpp"
#include "util/QStringHash.hpp"
#include "widgets/buttons/TitlebarButton.hpp"
#include "widgets/helper/ChannelView.hpp"
#include "widgets/helper/ChannelAvatarLabel.hpp"
#include "widgets/dialogs/GifPickerDialog.hpp"
#include "widgets/Notebook.hpp"
#include "widgets/Scrollbar.hpp"

#include <QAbstractButton>
#include <QHBoxLayout>
#include <QPushButton>
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include <QCursor>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScreen>
#include <QStringBuilder>
#include <QTabWidget>
#include <QTimer>

#include <algorithm>
#include <utility>

using namespace Qt::Literals;

namespace {

using namespace chatterino;
using namespace Qt::Literals;

QRect initialEmotePopupBounds(QRect saved, const QWidget *parent, float scale)
{
    const auto *savedScreen =
        saved.isValid() ? QGuiApplication::screenAt(saved.topLeft()) : nullptr;
    const auto *screen = savedScreen ? savedScreen
                                    : parent ? parent->screen() : QGuiApplication::primaryScreen();
    auto compact = QSize(440, 480) * scale;
    auto largestRestored = QSize(760, 700) * scale;
    if (screen)
    {
        const auto work = screen->availableGeometry().size();
        const QSize withinWorkArea(work.width() * 9 / 10, work.height() * 9 / 10);
        compact = compact.boundedTo(withinWorkArea);
        largestRestored = largestRestored.boundedTo(withinWorkArea);
    }

    // Keep a useful custom size, but reset legacy bounds saved from a large
    // picker or when the available screen space has changed.
    if (!saved.isValid() || saved.size() != saved.size().boundedTo(largestRestored))
    {
        saved.setSize(compact);
    }
    if (!savedScreen && screen)
    {
        saved.moveCenter(screen->availableGeometry().center());
    }
    return saved;
}

bool emojiHasShortCode(const EmojiPtr &emoji, const QString &shortCode)
{
    auto it = std::ranges::find(emoji->shortCodes, shortCode);
    return it != emoji->shortCodes.end();
}

std::optional<EmotePtr> findEmoteByName(const EmoteName &name,
                                        const EmoteMap &emoteMap)
{
    auto it = emoteMap.find(name);
    return it == emoteMap.cend() ? std::nullopt
                                 : std::optional<EmotePtr>(it->second);
}

QString toEmojiShortCode(const QString &shortCodeWithColons)
{
    if (shortCodeWithColons.length() > 2)
    {
        return shortCodeWithColons.mid(1, shortCodeWithColons.length() - 2);
    }

    return shortCodeWithColons;
}

bool isFavouriteEmoteOrEmoji(const QString &identifier, bool isEmoji)
{
    if (isEmoji)
    {
        const auto &shortCodes = getSettings()->favouriteEmojis.getValue();
        auto shortCode = toEmojiShortCode(identifier);

        auto it = std::ranges::find_if(
            shortCodes, [&shortCode](const auto &otherShortCode) {
                return shortCode == otherShortCode;
            });
        return it != shortCodes.end();
    }

    const auto &emoteNames = getSettings()->favouriteEmotes.getValue();
    auto it = std::ranges::find_if(emoteNames,
                                   [identifier](const auto &otherEmoteName) {
                                       return identifier == otherEmoteName;
                                   });
    return it != emoteNames.end();
}

auto saveFavouriteEmojis(const std::unordered_map<QString, EmojiPtr> &emojis)
{
    QStringList emojiNames;
    emojiNames.reserve(static_cast<qsizetype>(emojis.size()));

    std::ranges::transform(emojis, std::back_inserter(emojiNames),
                           [](const auto &it) {
                               return it.first;
                           });

    getSettings()->favouriteEmojis = emojiNames;
}

auto makeTitleMessage(const QString &title)
{
    MessageBuilder builder;
    builder.emplace<TextElement>(title, MessageElementFlag::Text);
    builder->flags.set(MessageFlag::Centered);
    return builder.release();
}

void showEmoteSelectionFeedback(QWidget *view)
{
    auto *feedback = new QWidget(view);
    feedback->setObjectName("EmotePickerSelectionFeedback");
    feedback->setAttribute(Qt::WA_TransparentForMouseEvents);
    feedback->setFocusPolicy(Qt::NoFocus);
    const auto center = view->mapFromGlobal(QCursor::pos());
    const int size = std::max(22, qRound(30 * getSettings()->getClampedUiScale()));
    feedback->setGeometry(QRect(center - QPoint(size / 2, size / 2), QSize(size, size)));
    feedback->setAttribute(Qt::WA_StyledBackground);
    feedback->setStyleSheet(QStringLiteral("background: transparent; border: 1px solid %1; border-radius: %2px;")
                                .arg(getTheme()->splits.header.focusedBorder.name())
                                .arg(size / 2));
    auto *opacity = new QGraphicsOpacityEffect(feedback);
    feedback->setGraphicsEffect(opacity);
    auto *animation = new QPropertyAnimation(opacity, "opacity", feedback);
    animation->setStartValue(0.8);
    animation->setEndValue(0.0);
    animation->setDuration(180);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(animation, &QPropertyAnimation::finished, feedback, &QWidget::deleteLater);
    feedback->show();
    feedback->raise();
    animation->start();
}

auto makeEmoteMessageSorted(const std::vector<EmotePtr> &emotes,
                            const QString &emptyText = {})
{
    MessageBuilder builder;
    builder->flags.set(MessageFlag::Centered);
    builder->flags.set(MessageFlag::DisableCompactEmotes);

    if (emotes.empty())
    {
        builder.emplace<TextElement>(emptyText, MessageElementFlag::Text,
                                     MessageColor::System);
        return builder.release();
    }

    for (const auto &emote : emotes)
    {
        builder
            .emplace<EmoteElement>(
                emote, MessageElementFlags{MessageElementFlag::AlwaysShow,
                                           MessageElementFlag::Emote})
            ->setLink(Link(Link::InsertText, emote->name.string));
    }

    return builder.release();
}

auto makeEmojiMessage(const std::vector<EmojiPtr> &emojiMap,
                      const QString &emptyText = {})
{
    MessageBuilder builder;
    builder->flags.set(MessageFlag::Centered);
    builder->flags.set(MessageFlag::DisableCompactEmotes);

    if (emojiMap.empty() && !emptyText.isEmpty())
    {
        builder.emplace<TextElement>(emptyText, MessageElementFlag::Text,
                                     MessageColor::System);
        return builder.release();
    }

    for (const auto &value : emojiMap)
    {
        builder
            .emplace<EmoteElement>(
                value->emote,
                MessageElementFlags{MessageElementFlag::AlwaysShow,
                                    MessageElementFlag::EmojiAll})
            ->setLink(
                Link(Link::Type::InsertText, ":" + value->shortCodes[0] + ":"));
    }

    return builder.release();
}

auto makeUnavailableEmoteMessage(const std::vector<QString> &emoteNames)
{
    MessageBuilder builder;
    builder->flags.set(MessageFlag::Centered);

    for (const auto &emoteName : emoteNames)
    {
        builder
            .emplace<TextElement>(
                emoteName, MessageElementFlags{MessageElementFlag::EmoteText,
                                               MessageElementFlag::AlwaysShow})
            ->setLink(Link(Link::Type::InsertText, emoteName));
    }

    return builder.release();
}

auto makeInfoTextMessage(const QString &text)
{
    MessageBuilder builder;
    builder->flags.set(MessageFlag::Centered);
    builder.emplace<TextElement>(
        text,
        MessageElementFlags{MessageElementFlag::Text,
                            MessageElementFlag::AlwaysShow},
        MessageColor::System);

    return builder.release();
}

void addEmotes(Channel &channel, const EmoteMap &emotes, const QString &title)
{
    channel.addMessage(makeTitleMessage(title), MessageContext::Original);
    std::vector<EmotePtr> sorted;
    sorted.reserve(emotes.size());
    for (const auto &[_name, emote] : emotes)
    {
        sorted.push_back(emote);
    }
    std::sort(sorted.begin(), sorted.end(), [](const auto &l, const auto &r) {
        return compareEmoteStrings(l->name.string, r->name.string);
    });
    if (sorted.empty())
    {
        channel.addMessage(makeEmoteMessageSorted({}, uiText("No emotes available")),
                           MessageContext::Original);
        return;
    }
    // A whole provider in one MessageLayout queued every image at once,
    // even when only the first few rows were visible. Keep the existing
    // ordering but let ChannelView lay out and load small batches on demand.
    constexpr size_t chunkSize = 48;
    for (size_t i = 0; i < sorted.size(); i += chunkSize)
    {
        const auto end = std::min(i + chunkSize, sorted.size());
        channel.addMessage(makeEmoteMessageSorted(
                               std::vector<EmotePtr>(sorted.begin() + i,
                                                     sorted.begin() + end)),
                           MessageContext::Original);
    }
}

void addTwitchEmoteSets(const std::shared_ptr<const EmoteMap> &local,
                        const std::shared_ptr<const TwitchEmoteSetMap> &sets,
                        Channel &globalChannel, Channel &subChannel,
                        const QString &currentChannelID,
                        const QString &channelName)
{
    if (!local->empty())
    {
        addEmotes(subChannel, *local, channelName % u" (Follower)");
    }

    std::vector<
        std::pair<QString, std::reference_wrapper<const TwitchEmoteSet>>>
        sortedSets;
    sortedSets.reserve(sets->size());
    for (const auto &[_id, set] : *sets)
    {
        if (set.owner->id == currentChannelID)
        {
            addEmotes(subChannel, set.emotes, set.title());
        }
        else
        {
            sortedSets.emplace_back(set.title(), std::cref(set));
        }
    }

    std::ranges::sort(sortedSets, [](const auto &a, const auto &b) {
        return a.first.compare(b.first, Qt::CaseInsensitive) < 0;
    });

    for (const auto &[title, set] : sortedSets)
    {
        addEmotes(set.get().isSubLike ? subChannel : globalChannel,
                  set.get().emotes, title);
    }
}

void loadEmojis(ChannelView &view, const std::vector<EmojiPtr> &emojiMap)
{
    static auto emoteCategoryMap = [&] {
        std::map<QString, std::vector<EmojiPtr>> emoteCatMap;

        for (const auto &emoji : emojiMap)
        {
            auto cat = emoteCatMap.find(emoji->category);
            if (cat != emoteCatMap.end())
            {
                auto &vec = cat->second;
                vec.push_back(emoji);
            }
            else
            {
                emoteCatMap.emplace(emoji->category,
                                    std::vector<EmojiPtr>{emoji});
            }
        }
        return emoteCatMap;
    }();

    ChannelPtr emojiChannel(new Channel("", Channel::Type::None));

    view.setChannel(emojiChannel);

    for (auto &it : emoteCategoryMap)
    {
        if (it.first == "Component")
        {
            continue;
        }

        emojiChannel->addMessage(makeTitleMessage(uiText(it.first)),
                                 MessageContext::Original);
        emojiChannel->addMessage(makeEmojiMessage(it.second),
                                 MessageContext::Original);
    }

    emojiChannel->addMessage(makeTitleMessage(uiText("Component")),
                             MessageContext::Original);
    emojiChannel->addMessage(makeEmojiMessage(emoteCategoryMap["Component"]),
                             MessageContext::Original);
}

void loadEmojis(Channel &channel, const std::vector<EmojiPtr> &emojiMap,
                const QString &title)
{
    channel.addMessage(makeTitleMessage(title), MessageContext::Original);
    channel.addMessage(makeEmojiMessage(emojiMap), MessageContext::Original);
}

bool emoteMatchesSearchAndTags(const EmotePtr &emote, const QString &queryText,
                               const QStringList &queryTags)
{
    bool tagsMatch =
        queryTags.empty() ||
        std::ranges::any_of(queryTags, [&](const QString &queryTag) {
            return std::ranges::any_of(
                emote->tags, [&](const QString &emoteTag) {
                    return emoteTag.contains(queryTag, Qt::CaseInsensitive);
                });
        });

    return tagsMatch &&
           (emote->name.string.contains(queryText, Qt::CaseInsensitive) ||
            (emote->baseName.has_value() &&
             emote->baseName.value().string.contains(queryText,
                                                     Qt::CaseInsensitive)));
}

EmoteMap filterEmoteMap(const QString &text, const QStringList &tags,
                        const EmoteMap &emotes)
{
    EmoteMap filteredMap;

    for (const auto &emote : emotes)
    {
        if (emoteMatchesSearchAndTags(emote.second, text, tags))
        {
            filteredMap.insert(emote);
        }
    }

    return filteredMap;
}

/// Extracts the search word and tags from the search input. If two search words
/// exist that don't have the `tag:` prefix, only the first one is considered.
/// Examples:
///  - "tag:foo bar tag:baz" returns ("bar", ["foo", "baz"])
///  - "asdf ta" returns ("asdf", [])
std::pair<QString, QStringList> getSearchWordAndTags(const QString &text)
{
    static const QRegularExpression regex(
        R"((?:tag:(\S+))|(\S+))", QRegularExpression::CaseInsensitiveOption);

    QStringList tags;
    QString searchWord;

    for (const auto &match : regex.globalMatch(text))
    {
        if (match.hasCaptured(1))
        {
            tags.append(match.captured(1));
        }
        else if (match.hasCaptured(2) && searchWord.isEmpty())
        {
            // it might happen that we match the second capture group twice
            // if we are in the middle of typing a tag after the emote name
            // e.g. "emote ta". We therefore only consider the first match of
            // the second capture group.
            searchWord = match.captured(2);
        }
    }

    return {searchWord, tags};
}

}  // namespace

namespace chatterino {

EmotePopup::EmotePopup(QWidget *parent)
    : BasePopup({BaseWindow::EnableCustomFrame, BaseWindow::DisableLayoutSave},
                parent)
    , search_(new QLineEdit())
    , notebook_(new Notebook(this))
{
    this->setWindowRole(u"chatterino.emote-popup"_s);
    this->setInitialBounds(
        initialEmotePopupBounds(getApp()->getWindows()->emotePopupBounds(),
                                parent, this->scale()),
        widgets::BoundsChecking::DesiredPosition);

    auto *layout = new QVBoxLayout();
    this->getLayoutContainer()->setLayout(layout);

    QRegularExpression searchRegex(R"((?:tag:\S+ )*\S+(?: tag:\S+)*)");
    searchRegex.setPatternOptions(QRegularExpression::CaseInsensitiveOption);

    layout->setContentsMargins(7, 2, 7, 5);
    layout->setSpacing(3);

    this->setObjectName("NoctisEmotePicker");
    this->titleRow_ = new QWidget(this);
    this->titleRow_->setObjectName("EmotePickerTitle");
    this->titleRow_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *titleLayout = new QHBoxLayout(this->titleRow_);
    titleLayout->setContentsMargins(8, 0, 0, 0);
    titleLayout->setSpacing(5);
    auto prefix = uiText("Emotes in #");
    if (prefix.endsWith('#'))
        prefix.chop(1);
    this->titlePrefix_ = new QLabel(prefix.trimmed(), this->titleRow_);
    this->titleChannel_ = new QLabel(this->titleRow_);
    this->titleChannel_->setObjectName("EmotePickerChannel");
    this->titleChannel_->setMinimumWidth(0);
    this->titleChannel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    this->titleAvatar_ = new ChannelAvatarLabel(this->titleChannel_, this->titleRow_);
    titleLayout->addWidget(this->titlePrefix_);
    titleLayout->addWidget(this->titleAvatar_);
    titleLayout->addWidget(this->titleChannel_, 1);
    if (!this->setCustomTitlebarContent(this->titleRow_))
    {
        this->setWindowFlag(Qt::WindowMinMaxButtonsHint, false);
        layout->addWidget(this->titleRow_);
    }
    else
    {
        // Keep the frame's hit testing and close button, without reserving
        // space for the main window's other two caption controls.
        for (auto *child : this->findChildren<QWidget *>(Qt::FindDirectChildrenOnly))
        {
            if (auto *caption = dynamic_cast<TitleBarButton *>(child))
            {
                const auto style = caption->getButtonStyle();
                if (style == TitleBarButtonStyle::Minimize ||
                    style == TitleBarButtonStyle::Maximize ||
                    style == TitleBarButtonStyle::Unmaximize)
                    caption->hide();
            }
        }
    }

    this->searchRow_ = new QWidget(this->getLayoutContainer());
    this->searchRow_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *layout2 = new QHBoxLayout(this->searchRow_);
    layout2->setContentsMargins(1, 2, 1, 4);
    layout2->setSpacing(5);

    this->search_->setObjectName("EmotePickerSearch");
    this->search_->setPlaceholderText(uiText("Search all emotes..."));
    this->search_->setValidator(new QRegularExpressionValidator(searchRegex));
    this->search_->setClearButtonEnabled(true);
    this->search_->findChild<QAbstractButton *>()->setIcon(
        QPixmap(":/buttons/clearSearch.png"));
    this->search_->installEventFilter(this);
    layout2->addWidget(this->search_);
    this->gifButton_ = new QPushButton("GIF", this->searchRow_);
    this->gifButton_->setCursor(Qt::PointingHandCursor);
    this->gifButton_->hide();
    layout2->addWidget(this->gifButton_);
    QObject::connect(this->gifButton_, &QPushButton::clicked, this, [this] {
        if (this->twitchChannel_)
        {
            GifPickerDialog::showDialog(this->twitchChannel_, {}, nullptr);
        }
    });

    layout->addWidget(this->searchRow_);

    QObject::connect(this->search_, &QLineEdit::textChanged, this,
                     &EmotePopup::filterEmotes);

    auto clicked = [this](const MessageLayoutElement *hoveredElement,
                          Qt::KeyboardModifiers modifiers) {
        if (!hoveredElement)
            return;
        if (modifiers.testFlag(Qt::KeyboardModifier::ControlModifier))
        {
            if (hoveredElement == nullptr)
            {
                return;
            }

            const auto *page = this->notebook_->getSelectedPage();

            auto identifier = hoveredElement->getLink().value;
            if (identifier.isEmpty())
            {
                return;
            }

            if (this->favouritesView_ == page)
            {
                auto isEmoji = hoveredElement->getCreator().getFlags().hasAny(
                    MessageElementFlag::EmojiAll);

                if (isEmoji)
                {
                    this->removeFavouriteEmoji(toEmojiShortCode(identifier));
                }
                else
                {
                    this->removeFavouriteEmote(EmoteName{identifier});
                }
            }
            else if (this->viewEmojis_ == page)
            {
                this->addFavouriteEmoji(toEmojiShortCode(identifier));
            }
            else
            {
                this->addFavouriteEmote(EmoteName{identifier});
            }

            if (!modifiers.testFlag(Qt::KeyboardModifier::ShiftModifier))
            {
                return;
            }
        }

        const auto &link = hoveredElement->getLink();
        if (link.type == Link::InsertText)
        {
            auto *view = this->searchView_->isVisible()
                ? this->searchView_ : this->notebook_->getSelectedPage();
            if (view)
                showEmoteSelectionFeedback(view);
        }
        this->linkClicked.invoke(link);
    };

    auto makeView = [&](QString tabTitle, bool addToNotebook = true) {
        auto *view = new ChannelView(nullptr);

        view->setOverrideFlags(MessageElementFlags{
            MessageElementFlag::Default, MessageElementFlag::AlwaysShow,
            MessageElementFlag::EmoteImage});
        view->setEnableScrollingToBottom(false);
        view->setOverrideSeparateMessages(false);
        // We can safely ignore this signal connection since the ChannelView is deleted
        // either when the notebook is deleted, or when our main layout is deleted.
        std::ignore = view->elementClicked.connect(clicked);

        if (addToNotebook)
        {
            this->notebook_->addPage(view, uiText(tabTitle));
        }

        std::ignore = view->messageMenuCreated.connect(
            [this](QMenu *menu, const MessageLayoutElement *hoveredElement) {
                if (hoveredElement == nullptr)
                {
                    return;
                }

                auto flags = hoveredElement->getCreator().getFlags();

                if (!flags.hasAny(MessageElementFlag::EmojiAll,
                                  MessageElementFlag::Emote))
                {
                    return;
                }

                QAction *favouriteAction;
                if (menu->actions().isEmpty())
                {
                    favouriteAction = menu->addAction(uiText("Favourite"));
                }
                else
                {
                    favouriteAction = new QAction(uiText("Favourite"));
                    menu->insertAction(menu->actions().constFirst(),
                                       favouriteAction);
                }

                auto isEmoji = flags.hasAny(MessageElementFlag::EmojiAll);
                const auto &identifier = hoveredElement->getLink().value;

                favouriteAction->setCheckable(true);
                favouriteAction->setChecked(
                    isFavouriteEmoteOrEmoji(identifier, isEmoji));

                QObject::connect(
                    favouriteAction, &QAction::triggered,
                    [this, identifier, isEmoji](bool checked) {
                        if (!checked)
                        {
                            if (isEmoji)
                            {
                                this->removeFavouriteEmoji(
                                    toEmojiShortCode(identifier));
                            }
                            else
                            {
                                this->removeFavouriteEmote(
                                    EmoteName{identifier});
                            }
                        }
                        else
                        {
                            if (isEmoji)
                            {
                                this->addFavouriteEmoji(
                                    toEmojiShortCode(identifier));
                            }
                            else
                            {
                                this->addFavouriteEmote(EmoteName{identifier});
                            }
                        }
                    });
            });

        return view;
    };

    this->searchView_ = makeView("", false);
    this->searchView_->hide();
    layout->addWidget(this->searchView_, 1);

    layout->addWidget(this->notebook_, 1);

    this->favouritesView_ = makeView("Favourite");
    this->subEmotesView_ = makeView("Subs");
    this->channelEmotesView_ = makeView("Channel");
    this->globalEmotesView_ = makeView("Global");
    this->viewEmojis_ = makeView("Emojis");

    this->notebook_->select(this->subEmotesView_);

    loadEmojis(*this->viewEmojis_,
               getApp()->getEmotes()->getEmojis()->getEmojis());
    this->addShortcuts();
    this->signalHolder_.managedConnect(getApp()->getHotkeys()->onItemsUpdated,
                                       [this]() {
                                           this->clearShortcuts();
                                           this->addShortcuts();
                                       });

    this->search_->setFocus();

    this->signalHolder_.managedConnect(
        getApp()->getAccounts()->twitch.emotesReloaded,
        [this](auto *, const auto &result) {
            if (!result)
            {
                return;
            }
            this->reloadEmotes();
        });

    // Provider catalogs can finish after opening the picker (especially when
    // a clean profile has no cache). Compare shared snapshots, rather than
    // polling the network or rebuilding an unchanged list.
    auto *catalogTimer = new QTimer(this);
    catalogTimer->setInterval(300);
    QObject::connect(catalogTimer, &QTimer::timeout, this,
                     [this, previous = std::vector<std::shared_ptr<const EmoteMap>>{}]() mutable {
        if (!this->isVisible() || !this->channel_)
        {
            previous.clear();
            return;
        }
        std::vector<std::shared_ptr<const EmoteMap>> current{
            getApp()->getBttvEmotes()->emotes(),
            getApp()->getFfzEmotes()->emotes(),
            getApp()->getSeventvEmotes()->globalEmotes()};
        if (this->twitchChannel_)
        {
            current.push_back(this->twitchChannel_->localTwitchEmotes());
            current.push_back(this->twitchChannel_->bttvEmotes());
            current.push_back(this->twitchChannel_->ffzEmotes());
            current.push_back(this->twitchChannel_->seventvEmotes());
        }
        if (this->kickChannel_)
        {
            current.push_back(this->kickChannel_->seventvEmotes());
        }
        if (current != previous)
        {
            previous = std::move(current);
            this->reloadEmotes();
            if (!this->search_->text().isEmpty())
            {
                this->filterEmotes(this->search_->text());
            }
        }
    });
    catalogTimer->start();

    this->themeChangedEvent();
}

void EmotePopup::addShortcuts()
{
    HotkeyController::HotkeyMap actions{
        {"openTab",
         [this](std::vector<QString> arguments) -> QString {
             if (arguments.empty())
             {
                 qCWarning(chatterinoHotkeys)
                     << "openTab shortcut called without arguments. Takes "
                        "only one argument: tab specifier";
                 return "openTab shortcut called without arguments. "
                        "Takes only one argument: tab specifier";
             }
             auto target = arguments.at(0);
             if (target == "last")
             {
                 this->notebook_->selectLastTab();
             }
             else if (target == "next")
             {
                 this->notebook_->selectNextTab();
             }
             else if (target == "previous")
             {
                 this->notebook_->selectPreviousTab();
             }
             else
             {
                 bool ok{false};
                 int result = target.toInt(&ok);
                 if (ok)
                 {
                     this->notebook_->selectVisibleIndex(result, false);
                 }
                 else
                 {
                     qCWarning(chatterinoHotkeys)
                         << "Invalid argument for openTab shortcut";
                     return QString("Invalid argument for openTab "
                                    "shortcut: \"%1\". Use \"last\", "
                                    "\"next\", \"previous\" or an integer.")
                         .arg(target);
                 }
             }
             return "";
         }},
        {"delete",
         [this](const std::vector<QString> &) -> QString {
             this->close();
             return "";
         }},
        {"scrollPage",
         [this](std::vector<QString> arguments) -> QString {
             if (arguments.empty())
             {
                 qCWarning(chatterinoHotkeys)
                     << "scrollPage hotkey called without arguments!";
                 return "scrollPage hotkey called without arguments!";
             }
             auto direction = arguments.at(0);
             auto *channelView = dynamic_cast<ChannelView *>(
                 this->notebook_->getSelectedPage());

             auto &scrollbar = channelView->getScrollBar();
             if (direction == "up")
             {
                 scrollbar.offset(-scrollbar.getPageSize());
             }
             else if (direction == "down")
             {
                 scrollbar.offset(scrollbar.getPageSize());
             }
             else
             {
                 qCWarning(chatterinoHotkeys) << "Unknown scroll direction";
             }
             return "";
         }},

        {"reject", nullptr},
        {"accept", nullptr},
        {"search",
         [this](const std::vector<QString> &) -> QString {
             this->search_->setFocus();
             this->search_->selectAll();
             return "";
         }},
    };

    this->shortcuts_ = getApp()->getHotkeys()->shortcutsForCategory(
        HotkeyCategory::PopupWindow, actions, this);
}

void EmotePopup::loadChannel(ChannelPtr channel)
{
    BenchmarkGuard guard("loadChannel");

    this->channel_ = std::move(channel);
    this->twitchChannel_ = dynamic_cast<TwitchChannel *>(this->channel_.get());
    this->gifButton_->setVisible(this->twitchChannel_ != nullptr);
    this->kickChannel_ = dynamic_cast<KickChannel *>(this->channel_.get());

    const auto displayChannel = this->channel_->getName();
    this->titleChannel_->setText(displayChannel);
    this->titleAvatar_->setChannel(displayChannel, this->channel_->isTwitchOrKickChannel(),
                                  this->kickChannel_ != nullptr);
    this->setWindowTitle(this->titlePrefix_->text() + ' ' + displayChannel);

    this->globalEmotesView_->setChannel(
        std::make_shared<Channel>("", Channel::Type::None));
    this->subEmotesView_->setChannel(
        std::make_shared<Channel>("", Channel::Type::None));
    this->channelEmotesView_->setChannel(
        std::make_shared<Channel>("", Channel::Type::None));
    this->searchView_->setChannel(
        std::make_shared<Channel>("", Channel::Type::None));
    this->favouritesView_->setChannel(
        std::make_shared<Channel>("", Channel::Type::None));

    this->reloadEmotes();
}

void EmotePopup::addFavouriteEmoji(const QString &shortCode)
{
    if (shortCode.isEmpty())
    {
        return;
    }
    if (this->favouriteEmojis_.contains(shortCode))
    {
        return;
    }

    for (const auto &emoji : getApp()->getEmotes()->getEmojis()->getEmojis())
    {
        if (emojiHasShortCode(emoji, shortCode))
        {
            this->favouriteEmojis_.emplace(shortCode, emoji);
            break;
        }
    }

    this->updateFavouriteEmotesAndEmojis();
    saveFavouriteEmojis(this->favouriteEmojis_);
}

void EmotePopup::addFavouriteEmote(const EmoteName &name)
{
    //
    // Note that we are checking the persistent list of favourite emote names
    // rather than the internal vector of favouriteEmotes_. We do this because
    // in order to populate the favouriteEmotes_ list, we first need to download
    // all Emotes we have access to from Twitch. This can take considerable
    // time during which the persistent list and the internal list are
    // effectively out of sync. If there is a connection issue, these two lists
    // may not sync up at all. Using the persistent list is the safe choice.
    //
    auto emoteNames = getSettings()->favouriteEmotes.getValue();
    for (const auto &emotePresentName : emoteNames)
    {
        if (emotePresentName == name.string)
        {
            return;
        }
    }
    auto emote = this->findEmote(name);
    if (!emote)
    {
        return;
    }

    this->favouriteEmotes_.push_back(std::move(*emote));

    emoteNames.push_back(name.string);
    getSettings()->favouriteEmotes = emoteNames;

    this->updateFavouriteEmotesAndEmojis();
}

void EmotePopup::removeFavouriteEmoji(const QString &shortCode)
{
    this->favouriteEmojis_.erase(shortCode);
    saveFavouriteEmojis(this->favouriteEmojis_);

    this->updateFavouriteEmotesAndEmojis();
}

void EmotePopup::removeFavouriteEmote(const EmoteName &name)
{
    std::erase_if(this->favouriteEmotes_, [name](const auto &emote) {
        return emote->name == name;
    });

    auto emoteNames = getSettings()->favouriteEmotes.getValue();
    emoteNames.removeIf([name](const auto &emoteName) {
        return emoteName == name.string;
    });
    getSettings()->favouriteEmotes = emoteNames;

    this->updateFavouriteEmotesAndEmojis();
}

void EmotePopup::updateFavouriteEmotesAndEmojis()
{
    auto chan = this->favouritesView_->underlyingChannel();
    chan->clearMessages();

    if (this->favouriteEmotes_.empty() && this->favouriteEmojis_.empty())
    {
        auto msg = makeInfoTextMessage(
            uiText("No favourites. You can add them by Ctrl+clicking on an Emote or "
                   "marking it as favourite in the context menu"));
        chan->addMessage(msg, MessageContext::Original);

        return;
    }

    // Add Emotes
    if (!this->favouriteEmotes_.empty())
    {
        chan->addMessage(makeEmoteMessageSorted(this->favouriteEmotes_),
                         MessageContext::Original);
    }

    // Add Emojis
    if (!this->favouriteEmojis_.empty())
    {
        std::vector<EmojiPtr> emojis;
        emojis.reserve(this->favouriteEmotes_.size());
        std::ranges::transform(this->favouriteEmojis_,
                               std::back_inserter(emojis), [](const auto &v) {
                                   return v.second;
                               });
        chan->addMessage(makeEmojiMessage(emojis), MessageContext::Original);
    }

    // Show favourited Emotes that are currently not available
    std::vector<QString> unavailableEmotes;
    for (const auto &emoteName : getSettings()->favouriteEmotes.getValue())
    {
        auto it = std::ranges::find_if(
            this->favouriteEmotes_, [emoteName](const auto &emote) {
                return emoteName == emote->name.string;
            });
        if (it == this->favouriteEmotes_.end())
        {
            unavailableEmotes.push_back(emoteName);
        }
    }
    if (!unavailableEmotes.empty())
    {
        static const auto explainUnavailability =
            uiText(u"Emotes can be unavailable because they are specific for a "
            u"particular channel, you are no longer subscribed to a channel "
            u"that provides the emotes or we were unable to verify that you "
            u"have access to an emote due to network issues."_s);

        auto msg =
            makeInfoTextMessage("Currently unavailable favourite emotes");
        chan->addMessage(msg, MessageContext::Original);

        msg = makeInfoTextMessage(explainUnavailability);
        chan->addMessage(msg, MessageContext::Original);

        chan->addMessage(makeUnavailableEmoteMessage(unavailableEmotes),
                         MessageContext::Original);
    }
}

void EmotePopup::reloadEmotes()
{
    auto subChannel = this->subEmotesView_->underlyingChannel();
    auto globalChannel = this->globalEmotesView_->underlyingChannel();
    auto channelChannel = this->channelEmotesView_->underlyingChannel();

    subChannel->clearMessages();
    globalChannel->clearMessages();
    channelChannel->clearMessages();

    if (this->twitchChannel_)
    {
        addTwitchEmoteSets(
            twitchChannel_->localTwitchEmotes(),
            *getApp()->getAccounts()->twitch.getCurrent()->accessEmoteSets(),
            *globalChannel, *subChannel, twitchChannel_->roomId(),
            twitchChannel_->getName());

        // channel
        if (getSettings()->enableBTTVChannelEmotes)
        {
            addEmotes(*channelChannel, *this->twitchChannel_->bttvEmotes(),
                      "BetterTTV");
        }
        if (getSettings()->enableFFZChannelEmotes)
        {
            addEmotes(*channelChannel, *this->twitchChannel_->ffzEmotes(),
                      "FrankerFaceZ");
        }
        if (getSettings()->enableSevenTVChannelEmotes)
        {
            addEmotes(*channelChannel, *this->twitchChannel_->seventvEmotes(),
                      "7TV");
        }

        for (const auto &map :
             getApp()->getSeventvPersonalEmotes()->getEmoteSetsForTwitchUser(
                 getApp()->getAccounts()->twitch.getCurrent()->getUserId()))
        {
            addEmotes(*subChannel, *map, uiText("7TV (Personal)"));
        }
    }
    if (this->kickChannel_)
    {
        addEmotes(*globalChannel,
                  *getApp()->getKickChatServer()->globalEmotes(), "Kick");

        if (Settings::instance().enableSevenTVChannelEmotes)
        {
            addEmotes(*channelChannel, *this->kickChannel_->seventvEmotes(),
                      "7TV");
        }

        const auto personalEmotes =
            getApp()->getSeventvPersonalEmotes()->getEmoteSetsForKickUser(
                getApp()->getAccounts()->kick.current()->userID());
        for (const auto &map : personalEmotes)
        {
            addEmotes(*subChannel, *map, uiText("7TV (Personal)"));
        }
    }
    // global
    if (getSettings()->enableBTTVGlobalEmotes)
    {
        addEmotes(*globalChannel, *getApp()->getBttvEmotes()->emotes(),
                  "BetterTTV");
    }
    if (getSettings()->enableFFZGlobalEmotes)
    {
        addEmotes(*globalChannel, *getApp()->getFfzEmotes()->emotes(),
                  "FrankerFaceZ");
    }
    if (getSettings()->enableSevenTVGlobalEmotes)
    {
        addEmotes(*globalChannel, *getApp()->getSeventvEmotes()->globalEmotes(),
                  "7TV");
    }

    this->favouriteEmotes_.clear();
    const auto &emoteNames = getSettings()->favouriteEmotes;
    for (const auto &emoteName : emoteNames.getValue())
    {
        auto emote = this->findEmote(EmoteName{emoteName});
        if (emote)
        {
            this->favouriteEmotes_.push_back(*emote);
        }
    }
    this->favouriteEmojis_.clear();
    const auto &emojiShortCodes = getSettings()->favouriteEmojis;
    for (const auto &shortCode : emojiShortCodes.getValue())
    {
        for (const auto &emoji :
             getApp()->getEmotes()->getEmojis()->getEmojis())
        {
            if (emojiHasShortCode(emoji, shortCode))
            {
                this->favouriteEmojis_.emplace(shortCode, emoji);
                break;
            }
        }
    }
    this->updateFavouriteEmotesAndEmojis();

    if (!subChannel->hasMessages())
    {
        MessageBuilder builder;
        builder->flags.set(MessageFlag::Centered);
        builder->flags.set(MessageFlag::DisableCompactEmotes);
        builder.emplace<TextElement>("no subscription emotes available",
                                     MessageElementFlag::Text,
                                     MessageColor::System);
        subChannel->addMessage(builder.release(), MessageContext::Original);
    }
}

bool EmotePopup::eventFilter(QObject *object, QEvent *event)
{
    if (object == this->search_ && event->type() == QEvent::KeyPress)
    {
        auto *keyEvent = dynamic_cast<QKeyEvent *>(event);
        if (keyEvent == QKeySequence::DeleteStartOfWord &&
            this->search_->selectionLength() > 0)
        {
            this->search_->backspace();
            return true;
        }
    }
    return false;
}

void EmotePopup::filterTwitchEmotes(std::shared_ptr<Channel> searchChannel,
                                    const QString &searchWord,
                                    const QStringList &tags)
{
    if (this->twitchChannel_)
    {
        auto local = filterEmoteMap(searchWord, tags,
                                    *this->twitchChannel_->localTwitchEmotes());
        if (!local.empty())
        {
            addEmotes(*searchChannel, local,
                      this->twitchChannel_->getName() % u" (Follower)");
        }

        for (const auto &[_id, set] :
             **getApp()->getAccounts()->twitch.getCurrent()->accessEmoteSets())
        {
            auto filtered = filterEmoteMap(searchWord, tags, set.emotes);
            if (!filtered.empty())
            {
                addEmotes(*searchChannel, std::move(filtered), set.title());
            }
        }
    }
    if (this->kickChannel_)
    {
        auto globalEmotes = filterEmoteMap(
            searchWord, tags, *getApp()->getKickChatServer()->globalEmotes());
        if (!globalEmotes.empty())
        {
            addEmotes(*searchChannel, std::move(globalEmotes), "Kick");
        }
    }

    auto bttvGlobalEmotes =
        filterEmoteMap(searchWord, tags, *getApp()->getBttvEmotes()->emotes());
    auto ffzGlobalEmotes =
        filterEmoteMap(searchWord, tags, *getApp()->getFfzEmotes()->emotes());
    auto seventvGlobalEmotes = filterEmoteMap(
        searchWord, tags, *getApp()->getSeventvEmotes()->globalEmotes());

    if (!bttvGlobalEmotes.empty())
    {
        addEmotes(*searchChannel, bttvGlobalEmotes, uiText("BetterTTV (Global)"));
    }
    if (!ffzGlobalEmotes.empty())
    {
        addEmotes(*searchChannel, ffzGlobalEmotes, uiText("FrankerFaceZ (Global)"));
    }
    if (!seventvGlobalEmotes.empty())
    {
        addEmotes(*searchChannel, seventvGlobalEmotes, uiText("7TV (Global)"));
    }

    if (this->kickChannel_)
    {
        auto seventvChannelEmotes = filterEmoteMap(
            searchWord, tags, *this->kickChannel_->seventvEmotes());

        if (!seventvChannelEmotes.empty())
        {
            addEmotes(*searchChannel, seventvChannelEmotes, uiText("7TV (Channel)"));
        }

        const auto personalEmotes =
            getApp()->getSeventvPersonalEmotes()->getEmoteSetsForKickUser(
                getApp()->getAccounts()->kick.current()->userID());
        for (const auto &map : personalEmotes)
        {
            auto seventvPersonalEmotes = filterEmoteMap(searchWord, tags, *map);
            if (!seventvPersonalEmotes.empty())
            {
                addEmotes(*searchChannel, seventvPersonalEmotes,
                          "SevenTV (Personal)");
            }
        }
    }

    if (this->twitchChannel_ == nullptr)
    {
        return;
    }

    auto bttvChannelEmotes =
        filterEmoteMap(searchWord, tags, *this->twitchChannel_->bttvEmotes());
    auto ffzChannelEmotes =
        filterEmoteMap(searchWord, tags, *this->twitchChannel_->ffzEmotes());
    auto seventvChannelEmotes = filterEmoteMap(
        searchWord, tags, *this->twitchChannel_->seventvEmotes());

    if (!bttvChannelEmotes.empty())
    {
        addEmotes(*searchChannel, bttvChannelEmotes, uiText("BetterTTV (Channel)"));
    }
    if (!ffzChannelEmotes.empty())
    {
        addEmotes(*searchChannel, ffzChannelEmotes, uiText("FrankerFaceZ (Channel)"));
    }
    if (!seventvChannelEmotes.empty())
    {
        addEmotes(*searchChannel, seventvChannelEmotes, uiText("7TV (Channel)"));
    }

    for (const auto &map :
         getApp()->getSeventvPersonalEmotes()->getEmoteSetsForTwitchUser(
             getApp()->getAccounts()->twitch.getCurrent()->getUserId()))
    {
        auto seventvPersonalEmotes = filterEmoteMap(searchWord, tags, *map);
        if (!seventvPersonalEmotes.empty())
        {
            addEmotes(*searchChannel, seventvPersonalEmotes,
                      "SevenTV (Personal)");
        }
    }
}

void EmotePopup::filterEmotes(const QString &searchText)
{
    if (searchText.length() == 0)
    {
        this->notebook_->show();
        this->searchView_->hide();

        return;
    }
    auto searchChannel = this->searchView_->underlyingChannel();
    searchChannel->clearMessages();

    auto [searchWord, tags] = getSearchWordAndTags(searchText);

    // true in special channels like /mentions
    if (this->channel_->isTwitchOrKickChannel())
    {
        this->filterTwitchEmotes(searchChannel, searchWord, tags);
    }

    std::vector<EmojiPtr> filteredEmojis{};
    int emojiCount = 0;

    if (tags.empty())
    {
        const auto &emojis = getApp()->getEmotes()->getEmojis()->getEmojis();
        for (const auto &emoji : emojis)
        {
            if (emoji->shortCodes[0].contains(searchWord, Qt::CaseInsensitive))
            {
                filteredEmojis.push_back(emoji);
                emojiCount++;
            }
        }
    }

    if (emojiCount > 0)
    {
        loadEmojis(*searchChannel, filteredEmojis, "Emojis");
    }

    this->notebook_->hide();
    this->searchView_->show();
}

std::optional<EmotePtr> EmotePopup::findEmote(const EmoteName &name)
{
    if (this->twitchChannel_)
    {
        auto emotesToTry = this->twitchChannel_->localTwitchEmotes();

        auto emote = findEmoteByName(name, *emotesToTry);
        if (emote)
        {
            return emote;
        }

        auto twitchEmotes =
            *getApp()->getAccounts()->twitch.getCurrent()->accessEmoteSets();
        //
        // Check the Emote set for the currently active channel first.
        // If multiple channels share an Emote name, it probably makes sense
        // to use the Emote for the channel that is active - the channel we
        // would send the Emote to. This gives the user a chance to see what
        // Emote would the other chatters see in their own chats.
        //
        auto currentChannelID = this->twitchChannel_->roomId();
        auto currentChannelIt = std::ranges::find_if(
            *twitchEmotes, [currentChannelID](const auto &it) {
                return it.second.owner->id == currentChannelID;
            });
        if (currentChannelIt != twitchEmotes->end())
        {
            const auto &emoteSet = currentChannelIt->second;
            auto emote = findEmoteByName(name, emoteSet.emotes);
            if (emote)
            {
                return emote;
            }
        }

        for (const auto &[setId, emoteSet] : *twitchEmotes)
        {
            auto emote = findEmoteByName(name, emoteSet.emotes);
            if (emote)
            {
                return emote;
            }
        }

        emote = this->twitchChannel_->ffzEmote(name);
        if (emote)
        {
            return emote;
        }

        emote = this->twitchChannel_->bttvEmote(name);
        if (emote)
        {
            return emote;
        }

        emote = this->twitchChannel_->seventvEmote(name);
        if (emote)
        {
            return emote;
        }
    }

    auto emote = getApp()->getFfzEmotes()->emote(name);
    if (emote)
    {
        return emote;
    }

    emote = getApp()->getBttvEmotes()->emote(name);
    if (emote)
    {
        return emote;
    }

    emote = getApp()->getSeventvEmotes()->globalEmote(name);
    if (emote)
    {
        return emote;
    }

    return std::nullopt;
}

void EmotePopup::saveBounds() const
{
    if (isAppAboutToQuit() || this->isMinimized() || this->isMaximized() ||
        this->isFullScreen())
    {
        return;
    }

    auto bounds = this->getBounds();
    if (!bounds.isNull())
    {
        getApp()->getWindows()->setEmotePopupBounds(bounds);
    }
}

void EmotePopup::resizeEvent(QResizeEvent *event)
{
    this->saveBounds();
    BasePopup::resizeEvent(event);
}

void EmotePopup::moveEvent(QMoveEvent *event)
{
    this->saveBounds();
    BasePopup::moveEvent(event);
}

void EmotePopup::themeChangedEvent()
{
    BasePopup::themeChangedEvent();

    this->setPalette(getTheme()->palette);
    this->refreshChrome();
}

void EmotePopup::scaleChangedEvent(float scale)
{
    BasePopup::scaleChangedEvent(scale);
    this->refreshChrome();
}

void EmotePopup::refreshChrome()
{
    if (!this->titleRow_ || !this->searchRow_)
        return;
    const auto *theme = getTheme();
    const auto scale = this->scale();
    auto *fonts = getApp()->getFonts();
    this->titlePrefix_->setFont(fonts->getFont(FontStyle::ChatMedium, scale));
    this->titleChannel_->setFont(fonts->getFont(FontStyle::ChatMediumBold, scale));
    this->titleAvatar_->setChannel(this->titleChannel_->text(), this->channel_ && this->channel_->isTwitchOrKickChannel(),
                                  this->kickChannel_ != nullptr);
    this->search_->setFont(fonts->getFont(FontStyle::ChatMedium, scale));
    const int radius = std::max(4, qRound(6 * scale));
    const int pad = std::max(5, qRound(6 * scale));
    this->search_->setMinimumHeight(this->search_->fontMetrics().height() + 2 * pad);
    this->gifButton_->setFont(fonts->getFont(FontStyle::ChatMediumBold, scale));
    this->gifButton_->setMinimumHeight(this->search_->minimumHeight());
    this->gifButton_->setStyleSheet(QStringLiteral(
        "QPushButton { background: %1; color: %2; border: 1px solid %3;"
        "border-radius: %4px; padding: 0 %5px; }"
        "QPushButton:hover { border-color: %6; }")
        .arg(theme->splits.input.background.name(), theme->window.text.name(),
             theme->splits.header.border.name(), QString::number(radius),
             QString::number(pad), theme->splits.header.focusedBorder.name()));
    this->titleRow_->setStyleSheet(QStringLiteral("QLabel { color: %1; background: transparent; }")
                                     .arg(theme->window.text.name()));
    this->search_->setStyleSheet(QStringLiteral(R"(
        QLineEdit {
            background: %1; color: %2; border: 1px solid %3;
            border-radius: %4px; padding: 0 %5px;
            selection-background-color: %6;
        }
        QLineEdit:focus { border-color: %6; }
    )").arg(theme->splits.input.background.name(), theme->window.text.name(),
            theme->splits.header.border.name(), QString::number(radius),
            QString::number(pad), theme->splits.header.focusedBorder.name()));
}

void EmotePopup::closeEvent(QCloseEvent *event)
{
    this->saveBounds();
    BasePopup::closeEvent(event);
}

}  // namespace chatterino
