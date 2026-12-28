// SPDX-FileCopyrightText: 2024 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "messages/layouts/MessageLayout.hpp"
#include "providers/twitch/NoctisBadgeCatalog.hpp"
#include <QBuffer>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/highlights/HighlightController.hpp"
#include "controllers/moderationactions/ModerationAction.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "messages/layouts/AnimationRegions.hpp"
#include "messages/layouts/PendingLayoutImages.hpp"
#include "messages/layouts/MessageLayoutContext.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageElement.hpp"
#include "messages/Selection.hpp"
#include "mocks/BaseApplication.hpp"
#include "mocks/EmoteController.hpp"
#include "mocks/TwitchIrcServer.hpp"
#include "providers/colors/ColorProvider.hpp"
#include "providers/seventv/paints/LinearGradientPaint.hpp"
#include "providers/seventv/paints/UrlPaint.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/eventsub/MessageBuilder.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/helper/GifTimer.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "Test.hpp"
#include "util/ChannelHelpers.hpp"
#include "widgets/dialogs/UsercardAutoMod.hpp"
#include "widgets/helper/CornerBanners.hpp"

#include <QDebug>
#include <QFontDatabase>
#include <QImage>
#include <QJsonObject>
#include <QCoreApplication>
#include <QPainter>
#include <QScopeGuard>
#include <QSvgRenderer>
#include <QString>

#include <array>
#include <cmath>
#include <limits>
#include <memory>

using namespace chatterino;

namespace {

class MockApplication : public mock::BaseApplication
{
public:
    MockApplication()
        : windowManager(this->args, this->paths_, this->settings, this->theme,
                        this->fonts)
    {
    }

    WindowManager *getWindows() override
    {
        return &this->windowManager;
    }

    AccountController *getAccounts() override
    {
        return &this->accounts;
    }

    EmoteController *getEmotes() override
    {
        return &this->emotes;
    }

    ITwitchIrcServer *getTwitch() override
    {
        return &this->twitch;
    }

    AccountController accounts;
    mock::EmoteController emotes;
    mock::MockTwitchIrcServer twitch;
    WindowManager windowManager;
};

constexpr int WIDTH = 300;

class MessageLayoutTest
{
public:
    // "aaaaaaaa bbbbbbbb cccccccc"
    MessageLayoutTest(const QString &text)
    {
        MessageBuilder builder;
        builder.append(
            std::make_unique<TextElement>(text, MessageElementFlag::Text));
        this->layout = std::make_unique<MessageLayout>(builder.release());
        MessageColors colors;
        this->layout->layout(
            {
                .messageColors = colors,
                .flags = MessageElementFlag::Text,
                .width = WIDTH,
                .scale = 1,
                .imageScale = 1,
                .selectedChannel = nullptr,
                .message = *this->layout->getMessage(),
            },
            false);
    }

    MockApplication mockApplication;
    std::unique_ptr<MessageLayout> layout;
};

}  // namespace

TEST(CornerBanner, GiftNamePrefersTwitchLoginOverLocalizedName)
{
    MockApplication app;
    QWidget host;
    const auto bannerName = [&](QString login, QString displayName) {
        CornerBanner banner({.kind = CornerBannerData::Kind::GiftSubs,
                             .login = std::move(login),
                             .displayName = std::move(displayName),
                             .amount = 5}, &host);
        return banner.accessibleName();
    };
    EXPECT_TRUE(bannerName("digitalzvonko", QStringLiteral("寝に眠たい"))
                    .contains("digitalzvonko"));
    EXPECT_TRUE(bannerName("nickcase", "NickCase").contains("NickCase"));
    EXPECT_TRUE(bannerName("nickcase", {}).contains("nickcase"));
    EXPECT_FALSE(bannerName("ananonymousgifter", "Anonymous")
                     .contains("ananonymousgifter"));
}

TEST(MessageLayout, LiveEmoteNoticeFitsInOneTextLine)
{
    MockApplication app;
    app.settings.emoteScale = 2.F;
    MessageColors colors;
    for (const auto dimensions : {QSize(120, 240), QSize(240, 120), QSize(240, 30)})
    {
        QPixmap pixmap(dimensions);
        pixmap.fill(Qt::green);
        const auto emote = std::make_shared<Emote>(Emote{
            .name = EmoteName{"fixture"},
            .images = ImageSet{Image::fromResourcePixmap(pixmap)}});
        const std::vector<LiveUpdateEmote> emotes{LiveUpdateEmote{emote}};
        for (const auto scale : {.75F, 1.F, 1.25F, 1.5F, 2.F, 3.F})
        {
            const auto time = QDateTime::currentDateTime();
            const auto height = app.fonts.getFontMetrics(FontStyle::ChatMedium, scale).height();
            for (const auto message : {
                     MessageBuilder(liveUpdatesAddEmoteMessage, "7TV", "mod", emotes, time).release(),
                     MessageBuilder(liveUpdatesRemoveEmoteMessage, "7TV", "mod", emotes, time).release()})
            {
                MessageLayout layout(message);
                layout.layout({.messageColors = colors,
                               .flags = {MessageElementFlag::Timestamp, MessageElementFlag::Username,
                                         MessageElementFlag::Text, MessageElementFlag::EmoteImage},
                               .width = int(900 * scale),
                               .scale = scale,
                               .imageScale = scale,
                               .emoteScale = scale,
                               .message = *message}, false);
                ASSERT_EQ(layout.getLineCount(), 1U);
                EXPECT_LE(layout.getHeight(), std::ceil(height + 8 * scale));
                const ImageLayoutElement *image = nullptr;
                for (int y = 0; y < layout.getHeight() && !image; ++y)
                {
                    for (int x = 0; x < int(900 * scale) && !image; ++x)
                    {
                        image = dynamic_cast<const ImageLayoutElement *>(
                            layout.getElementAt(QPointF(x, y)));
                    }
                }
                ASSERT_NE(image, nullptr);
                const auto rect = image->getRect();
                EXPECT_LE(rect.height(), height + .001);
                EXPECT_LE(rect.width(), 3 * height + .001);
                EXPECT_GE(rect.top(), int(4 * scale) - .001);
                EXPECT_LE(rect.bottom(), layout.getHeight() - int(4 * scale) + 1.);
                EXPECT_NEAR(rect.width() / rect.height(),
                            double(dimensions.width()) / dimensions.height(), .001);
            }
        }
    }
}

TEST(TextElement, BasicCase)
{
    auto test = MessageLayoutTest("abc");

    // Simulate we are clicking on the first word
    auto point = QPoint(WIDTH / 20, test.layout->getHeight() / 2);

    const auto *hoveredElement = test.layout->getElementAt(point);
    ASSERT_NE(hoveredElement, nullptr);

    const auto [wordStart, wordEnd] =
        test.layout->getWordBounds(hoveredElement, point);

    EXPECT_EQ(wordStart, 0);
    EXPECT_EQ(wordEnd, 3);
}

TEST(AnimationRegions, PartialPaintKeepsTheUnpaintedDeadlines)
{
    AnimationRegions pending;
    const QRect view(0, 0, 100, 100);
    const QRect fast(0, 12, 21, 21);
    const QRect slow(62, 12, 52, 21);
    pending.beginPaint(view, view);
    pending.add({fast, 1});
    pending.add({slow, 3});
    EXPECT_EQ(pending.advance(), QRegion(fast));

    pending.beginPaint(fast, view);
    pending.add({fast, 4});
    // The painter also visited the slow element on this row. It was clipped.
    pending.add({slow, 1});
    EXPECT_TRUE(pending.advance().isEmpty());
    EXPECT_EQ(pending.advance(), QRegion(slow.intersected(view)));
    // Qt can delay an update. A coalesced paint must still include slow.
    EXPECT_EQ(pending.advance(), QRegion(slow.intersected(view)));
    EXPECT_EQ(pending.advance(), QRegion(slow.intersected(view)) + fast);
    pending.beginPaint(view, view);
    EXPECT_TRUE(pending.advance().isEmpty());
}

TEST(MessageLayout, PendingImagesInvalidateOnlyTheirConsumer)
{
    MockApplication app;
    using Pending = PendingLayoutImages;
    Pending::Slot sameSize;
    Pending::Slot changedSize;
    Pending::Slot untouched;
    const auto first = Image::fromUrl(Url{"fixture:/first"}, 1, {16, 16});
    const auto second = Image::fromUrl(Url{"fixture:/second"}, 1, {16, 16});
    {
        const auto collecting = Pending::collect(sameSize);
        EXPECT_EQ(first->size(), QSizeF(16, 16));
    }
    {
        const auto collecting = Pending::collect(changedSize);
        EXPECT_EQ(second->size(), QSizeF(16, 16));
    }
    const auto generation = app.getWindows()->getGeneration();
    QPixmap frame(16, 16);
    frame.fill(Qt::red);
    detail::assignFrames(first, {{frame, 40}});
    QCoreApplication::processEvents();
    Pending::advance();
    EXPECT_EQ(Pending::take(sameSize), Pending::Change::Pixels);
    EXPECT_EQ(Pending::take(changedSize), Pending::Change::None);
    EXPECT_EQ(Pending::take(untouched), Pending::Change::None);
    EXPECT_FALSE(sameSize);
    detail::assignFrames(second, {{frame.scaled(32, 32), 40}});
    QCoreApplication::processEvents();
    Pending::advance();
    EXPECT_EQ(Pending::take(changedSize), Pending::Change::Layout);
    EXPECT_FALSE(changedSize);
    EXPECT_EQ(app.getWindows()->getGeneration(), generation);
}

TEST(AnimationRegions, OverlapAndResizeDoNotLoseOrRetainPixels)
{
    AnimationRegions pending;
    const QRect view(0, 0, 140, 50);
    const QRect effect(0, 0, 45, 50);
    const QRect image(20, 0, 94, 50);
    pending.beginPaint(view, view);
    pending.add({effect});
    pending.add({image, 2});
    EXPECT_EQ(pending.advance(), QRegion(effect));
    const QRect smaller(0, 0, 90, 50);
    pending.beginPaint(effect, smaller);
    pending.add({image, 1});
    EXPECT_EQ(pending.advance(), QRegion(image.intersected(smaller)));
    pending.beginPaint(QRect(50, 0, 40, 50), smaller);
    EXPECT_EQ(pending.advance(), QRegion(QRect(20, 0, 30, 50)));
}

TEST(NoctisBadge, LiveCatalogUpdatesAndReusesVerifiedArtwork)
{
    MockApplication app;
    namespace badges = personal_badges;
    app.settings.mist1xShowBadge = true;
    app.settings.showBadgesChatterino = true;
    // The test checks the 1x image first. Another fixture may have selected 2x.
    app.settings.emoteScale = 1.F;
    app.settings.animateEmotes = false;
    auto *timer = app.emotes.getGIFTimer();
    timer->initialize();
    QTemporaryDir cache;
    ASSERT_TRUE(cache.isValid());
    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));
    const auto url = QUrl(QStringLiteral("http://127.0.0.1:%1/v1/badges/noctis").arg(server.serverPort()));
    const auto digest = [](const QByteArray &v) {
        return QCryptographicHash::hash(v, QCryptographicHash::Sha256).toHex();
    };
    const auto waitFor = [](auto predicate) {
        QElapsedTimer timeout;
        timeout.start();
        while (!predicate() && timeout.elapsed() < 8000)
        {
            QEventLoop loop;
            QTimer::singleShot(5, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return predicate();
    };
    const auto user = QStringLiteral("502307468");
    const auto manifest = [&](const QByteArray &art) {
        return QByteArray("{\"v\":1,\"badges\":{\"") + digest(user.toLatin1()) +
               "\":\"" + digest(art) + "\"}}";
    };
    const auto webp = [](QColor color) -> QByteArray {
        QImage canvas(72, 72, QImage::Format_RGB32);
        canvas.fill(color);
        QBuffer b;
        b.open(QIODevice::WriteOnly);
        EXPECT_TRUE(canvas.save(&b, "WEBP", 100));
        return b.data();
    };
    const QByteArray stillArt = webp(Qt::green);
    const auto chunk = [](QByteArray name, QByteArray body) {
        const auto n = static_cast<quint32>(body.size());
        for (int i = 0; i < 4; ++i)
            name.append(char(n >> (8 * i)));
        name += body;
        if (n % 2)
            name.append(char(0));
        return name;
    };
    auto movie = chunk("RIFF", "WEBP" + chunk("VP8X", QByteArray::fromHex("02000000470000470000"))
                       + chunk("ANIM", QByteArray(6, '\0'))
                       + chunk("ANMF", QByteArray::fromHex("00000000000047000047000014000002") + webp(Qt::blue).mid(12))
                       + chunk("ANMF", QByteArray::fromHex("00000000000047000047000014000002") + webp(Qt::red).mid(12)));
    const auto preview = qEnvironmentVariable("NOCTIS_SKY_PREVIEW");
    if (!preview.isEmpty())
    {
        QFile sky(preview + ".webp");
        ASSERT_TRUE(sky.open(QFile::ReadOnly));
        movie = sky.readAll();
    }
    const QByteArray empty = "{\"v\":1,\"badges\":{}}";
    QByteArray index = empty;
    QByteArray art = movie;
    int images = 0;
    int hit = 0;
    int errors = 0;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *s = server.nextPendingConnection();
        QObject::connect(s, &QTcpSocket::readyRead, s, [&, s] {
            auto req = s->peek(8192);
            if (!req.contains("\r\n\r\n"))
                return;
            s->readAll();
            EXPECT_FALSE(req.contains(user.toLatin1()));
            EXPECT_FALSE(req.toLower().contains("x-noctis-key"));
            bool picture = req.startsWith("GET /v1/badges/noctis/");
            bool alternate = req.startsWith("GET /bad-route");
            QByteArray data = picture ? art : index;
            QByteArray status = "200 OK";
            if (alternate)
            {
                ++errors;
                status = "502 Bad Gateway";
                data.clear();
            }
            else if (picture)
            {
                ++images;
                EXPECT_TRUE(req.contains(digest(art) + ".webp"));
            }
            else if (req.toLower().contains("if-none-match: \"" + digest(index) + "\""))
            {
                status = "304 Not Modified";
                ++hit;
                data.clear();
            }
            s->write("HTTP/1.1 " + status + "\r\nConnection: close\r\nContent-Length: " +
                     QByteArray::number(data.size()) + "\r\n\r\n" + data);
            s->disconnectFromHost();
        });
    });
    const auto guard = qScopeGuard([] { badges::testing::end(); });
    badges::testing::begin({url.resolved(QUrl("/bad-route")), url}, cache.path());
    auto settled = [] { return !badges::testing::busy(); };
    ASSERT_TRUE(waitFor(settled));
    ASSERT_EQ(errors, 1);
    EXPECT_FALSE(badges::find(user));
    MessageBuilder builder;
    builder->userID = user;
    builder->loginName = "Mist1X_X";
    builder.emplace<TextElement>("Mist1X_X: ", MessageElementFlag::Username)
        ->setLink({Link::UserInfo, builder->loginName});
    builder.emplace<TextElement>("Noctis", MessageElementFlag::Text);
    const auto message = builder.release();
    MessageLayout layout(message);
    MessageColors colors;
    colors.regularBg = QColor("#111116");
    colors.alternateBg = colors.regularBg;
    colors.regularText = QColor("#e8e7ee");
    const auto draw = [&](MessageLayout &layout, const MessagePtr &msg) {
        layout.layout({.messageColors = colors,
                       .flags = {MessageElementFlag::BadgeChatterino, MessageElementFlag::Username, MessageElementFlag::Text},
                       .width = 320, .scale = 1.F, .imageScale = 1.F,
                       .message = *msg}, true);
        QImage canvas(320, layout.getHeight(), QImage::Format_ARGB32_Premultiplied);
        canvas.fill(colors.regularBg);
        QPainter painter(&canvas);
        layout.paint({.painter = painter, .selection = Selection{},
                      .colorProvider = ColorProvider::instance(),
                      .messageColors = colors, .preferences = MessagePreferences{},
                      .canvasWidth = 320});
        painter.end();
        return canvas;
    };
    const auto paint = [&] { return draw(layout, message); };
    const auto original = paint();
    index = manifest(art);
    ASSERT_TRUE(badges::testing::refresh());
    ASSERT_TRUE(waitFor(settled));
    EXPECT_EQ(images, 0);
    const auto first = badges::find(user);
    ASSERT_TRUE(first);
    EXPECT_FALSE(badges::find("502307469"));
    app.windowManager.incGeneration();
    paint();
    auto image = first->images.getImage1();
    ASSERT_TRUE(waitFor([&] { return image->loaded(); }));
    ASSERT_TRUE(image->animated());
    EXPECT_EQ(image->size(), QSizeF(18,18));
    EXPECT_EQ(images, 1);
    PendingLayoutImages::advance();
    const auto still = paint();
    EXPECT_NE(still, original);
    EXPECT_EQ(still, paint());
    // Existing ordinary badge must be replaced, not stacked next to the new one.
    MessageBuilder old;
    old->userID = user;
    old->loginName = "Mist1X_X";
    auto standard = std::make_shared<const Emote>(Emote{
        .name = {QStringLiteral("Chatterino Noctis")}, .images = first->images});
    old.emplace<BadgeElement>(standard, MessageElementFlag::BadgeChatterino);
    old.emplace<TextElement>("Mist1X_X: ", MessageElementFlag::Username)
        ->setLink({Link::UserInfo, old->loginName});
    old.emplace<TextElement>("Noctis", MessageElementFlag::Text);
    const auto previous = old.release();
    MessageLayout oldLayout(previous);
    EXPECT_EQ(still, draw(oldLayout, previous));
    app.settings.animateEmotes = true;
    // Frame boundaries belong to the preceding frame. At tick 3 the
    // two-frame fixture already loops back to the first frame.
    for (int i = 0; i < (preview.isEmpty() ? 2 : 12); ++i)
        timer->advance();
    const auto moving = paint();
    EXPECT_NE(moving, still);
    EXPECT_EQ(moving.copy(40, 0, 280, moving.height()), still.copy(40, 0, 280, still.height()));
    if (!preview.isEmpty())
    {
        EXPECT_TRUE(still.save(preview + "-still.png"));
        EXPECT_TRUE(moving.save(preview + "-moving.png"));
    }
    app.settings.animateEmotes = false;
    for (const auto &large : {first->images.getImage2(), first->images.getImage3()})
    {
        large->load();
        ASSERT_TRUE(waitFor([&] { return large->loaded(); }));
        EXPECT_EQ(large->size(), QSizeF(18, 18));
        EXPECT_TRUE(large->animated());
    }
    EXPECT_EQ(images, 1);
    ASSERT_TRUE(badges::testing::refresh());
    ASSERT_TRUE(waitFor(settled));
    EXPECT_EQ(hit, 1);
    EXPECT_EQ(errors, 1);
    index = "{\"v\":1,\"badges\":{\"wrong\":\"bad\"}}";
    ASSERT_TRUE(badges::testing::refresh());
    ASSERT_TRUE(waitFor(settled));
    EXPECT_EQ(first, badges::find(user));
    EXPECT_EQ(first->tooltip.string, QStringLiteral("Chatterino Noctis"));
    const auto other = QStringLiteral("502307469");
    const auto named = [&](const QByteArray &title) {
        const auto a = digest(user.toLatin1());
        const auto b = digest(other.toLatin1());
        const auto shared = digest(art);
        return QByteArray("{\"v\":1,\"badges\":{\"") + a + "\":\"" + shared +
            "\",\"" + b + "\":\"" + shared + "\"},\"titles\":{\"" + a + "\":\"" +
            title + "\",\"" + b + "\":\"Second\"}}";
    };
    const auto ownerTitle = QStringLiteral("Noctis · Owner");
    index = named(ownerTitle.toUtf8());
    ASSERT_TRUE(badges::testing::refresh());
    ASSERT_TRUE(waitFor(settled));
    auto owner = badges::find(user);
    auto shared = badges::find(other);
    ASSERT_TRUE(owner && shared);
    const auto hoveredTitle = [](MessageLayout &line) -> QString {
        for (int y = 0; y < line.getHeight(); ++y)
            for (int x = 0; x < 40; ++x)
                if (auto *element = line.getElementAt(QPointF(x, y));
                    element && element->getCreator().getFlags().has(MessageElementFlag::BadgeChatterino))
                    return element->getCreator().getTooltip();
        return {};
    };
    app.windowManager.incGeneration();
    paint();
    draw(oldLayout, previous);
    EXPECT_EQ(hoveredTitle(layout), ownerTitle);
    EXPECT_EQ(hoveredTitle(oldLayout), ownerTitle);
    EXPECT_EQ(shared->tooltip.string, QStringLiteral("Second"));
    EXPECT_EQ(owner->images.getImage1(), image);
    EXPECT_EQ(shared->images.getImage1(), image);
    EXPECT_EQ(owner->name.string, first->name.string);
    index = named("<img src='http://invalid'>");
    ASSERT_TRUE(badges::testing::refresh());
    ASSERT_TRUE(waitFor(settled));
    ASSERT_TRUE(badges::find(user));
    EXPECT_EQ(badges::find(user)->tooltip.string, first->tooltip.string);
    app.windowManager.incGeneration();
    paint();
    EXPECT_EQ(hoveredTitle(layout), first->tooltip.string);
    EXPECT_EQ(badges::find(other), shared);
    EXPECT_EQ(images, 1);
    art = stillArt;
    index = manifest(art);
    ASSERT_TRUE(badges::testing::refresh());
    ASSERT_TRUE(waitFor(settled));
    auto second = badges::find(user);
    ASSERT_TRUE(second);
    EXPECT_NE(second, first);
    auto flat = second->images.getImage1();
    flat->load();
    ASSERT_TRUE(waitFor([&] { return flat->loaded(); }));
    EXPECT_FALSE(flat->animated());
    app.windowManager.incGeneration();
    EXPECT_NE(paint(), original);
    app.settings.mist1xShowBadge = false;
    EXPECT_FALSE(badges::find(user));
    EXPECT_FALSE(badges::testing::refresh());
    app.windowManager.incGeneration();
    EXPECT_EQ(paint(), original);
    app.settings.mist1xShowBadge = true;
    index = empty;
    ASSERT_TRUE(badges::testing::refresh());
    ASSERT_TRUE(waitFor(settled));
    EXPECT_FALSE(badges::find(user));
    app.windowManager.incGeneration();
    EXPECT_EQ(paint(), original);
    EXPECT_EQ(images, 2);
}

TEST(PaintedNames, AnimatedTextureReusesOnlyMatchingComposites)
{
    MockApplication app;
    app.settings.displaySevenTVPaintShadows = true;
    QFont font(QStringLiteral("Arial"), 16);
    QPixmap first(32, 32);
    QPixmap second(32, 32);
    first.fill(Qt::red);
    second.fill(Qt::blue);
    auto image = Image::fromPixmap(first);
    detail::assignFrames(image, {{first, 40}, {second, 20}});
    QCoreApplication::processEvents();
    ASSERT_TRUE(image->animated());
    UrlPaint paint("fixture", "id", image, {{2, 1, 2, Qt::cyan}});
    UrlPaint other("fixture", "id", image, {{2, 1, 2, Qt::magenta}});
    auto render = [&](const Paint &source, float dpr = 1.0F) {
        qreal margin = 0;
        return source.getPixmap("Tester:", font, Qt::white, {150, 36}, 1.F, dpr,
                                false, &margin);
    };
    const auto a = render(paint);
    ASSERT_FALSE(a.isNull());
    EXPECT_EQ(a.cacheKey(), render(paint).cacheKey());
    EXPECT_NE(a.toImage(), render(other).toImage());
    EXPECT_NE(a.size(), render(paint, 1.5F).size());
    const auto colon = app.theme.messages.textColors.regular;
    app.theme.messages.textColors.regular = QColor("#00ff00");
    EXPECT_NE(a.toImage(), render(paint).toImage());
    app.theme.messages.textColors.regular = colon;
    app.settings.displaySevenTVPaintShadows = false;
    EXPECT_NE(a.size(), render(paint).size());
    app.settings.displaySevenTVPaintShadows = true;
    auto *timer = app.emotes.getGIFTimer();
    const auto ticks = paint.ticksUntilFrameChange();
    ASSERT_EQ(ticks, 3U);
    for (auto i = 0U; i < ticks; ++i)
    {
        timer->advance();
    }
    const auto b = render(paint);
    EXPECT_NE(a.toImage(), b.toImage());
    EXPECT_EQ(b.cacheKey(), render(paint).cacheKey());
    timer->advance();
    EXPECT_EQ(a.toImage(), render(paint).toImage());
}

TEST(PaintedNames, GrayscaleMaskAddsEdgeContrastWithoutNewBackgroundPixels)
{
    MockApplication app;
    LinearGradientPaint paint("Fixture", "fixture", {}, {{0,Qt::white},{1,Qt::white}}, false, 0, {});
    ASSERT_GE(QFontDatabase::addApplicationFont(":/fonts/NoctisMontserrat-Regular.ttf"), 0);
    QFont font(QStringLiteral("Noctis Montserrat"), 14);
    font.setStyleStrategy(QFont::NoSubpixelAntialias);
    const QString name = QStringLiteral("Painted_Name");
    for (qreal dpr : {1.0, 1.5})
    {
        const QSizeF size(180, 30);
        const auto actual = paint.getPixmap(name, font, Qt::white, size, 1, float(dpr),
                                            false, nullptr, nullptr).toImage();
        QImage plain(actual.size(), QImage::Format_ARGB32_Premultiplied);
        plain.setDevicePixelRatio(dpr);
        plain.fill(Qt::transparent);
        QPainter painter(&plain);
        painter.setRenderHint(QPainter::TextAntialiasing);
        painter.setFont(font);
        painter.setPen(Qt::white);
        painter.drawText(QPointF(0, size.height() - QFontMetricsF(font).descent()), name);
        painter.end();
        int boosted = 0, newPixels = 0;
        for (int y = 0; y < plain.height(); ++y)
            for (int x = 0; x < plain.width(); ++x)
            {
                const auto a = qAlpha(plain.pixel(x, y)), b = qAlpha(actual.pixel(x, y));
                boosted += b > a;
                newPixels += a == 0 && b > 0;
            }
        EXPECT_GT(boosted, 0);
        EXPECT_EQ(newPixels, 0);
    }
}

TEST(PaintedNames, DarkThemeLiftsValueWithoutWhiteningOrClipping)
{
    MockApplication app;
    ASSERT_FALSE(app.theme.isLightTheme());
    ASSERT_GE(QFontDatabase::addApplicationFont(":/fonts/NoctisMontserrat-Regular.ttf"), 0);
    QFont font(QStringLiteral("Noctis Montserrat"), 16, QFont::DemiBold);
    const auto sample = [&](QColor color, float dpr, bool card) {
        LinearGradientPaint paint("fixture", "id", {}, {{0, color}, {1, color}}, false, 0, {});
        return paint.getPixmap("Mist1X_X", font, Qt::white, {148, 34}, 1, dpr, card).toImage();
    };
    for (float dpr : {1.F, 1.25F, 1.5F})
    {
        for (bool card : {false, true})
        {
            const auto dark = sample(QColor(48, 0, 96), dpr, card);
            const auto gold = sample(QColor(255, 215, 20), dpr, card);
            int solid = 0, clear = 0;
            for (int y = 0; y < dark.height(); ++y)
            {
                for (int x = 0; x < dark.width(); ++x)
                {
                    const auto a = dark.pixel(x, y), b = gold.pixel(x, y);
                    ASSERT_EQ(qAlpha(a), qAlpha(b));
                    if (!qAlpha(a))
                    {
                        ++clear;
                        ASSERT_EQ(a, 0u);
                    }
                    if (qAlpha(a) != 255) continue;
                    ++solid;
                    ASSERT_EQ(b, qRgb(255, 215, 20));
                    ASSERT_GT(qBlue(a), 96);
                    ASSERT_LT(qBlue(a), 135);
                    ASSERT_EQ(qGreen(a), 0);
                    ASSERT_NEAR(qRed(a) * 2, qBlue(a), 1);
                }
            }
            EXPECT_GT(solid, 12);
            EXPECT_GT(clear, solid);
        }
    }
}

TEST(PaintedNames, OffsetShadowDoesNotRequireBlur)
{
    const QColor purple(35, 0, 74);
    EXPECT_TRUE(PaintDropShadow(1, 1, 0, purple).isValid());
    EXPECT_TRUE(PaintDropShadow(0, 0, 3, purple).isValid());
    EXPECT_FALSE(PaintDropShadow(0, 0, 0, purple).isValid());
    EXPECT_FALSE(PaintDropShadow(1, 1, -1, purple).isValid());
}

TEST(PaintedNames, OffsetShadowStaysBehindTheOriginalGlyphs)
{
    MockApplication app;
    app.settings.displaySevenTVPaintShadows = true;
    const QFont font(QStringLiteral("Noctis Montserrat"), 16, QFont::DemiBold);
    const auto sample = [&](QColor shadow) {
        LinearGradientPaint paint("fixture", "id", {}, {{0, Qt::red}, {1, Qt::red}},
                                  false, 0, {{4, 0, 0, shadow}});
        qreal margin = 0;
        return paint.getPixmap("Mist1X_X", font, Qt::white, {148, 34}, 1, 1, true,
                               &margin).toImage();
    };
    const auto plain = sample(Qt::transparent);
    const auto shaded = sample(Qt::blue);
    int peakShadow = 0;
    for (int y = 0; y < plain.height(); ++y)
    {
        for (int x = 0; x < plain.width(); ++x)
        {
            const auto fg = plain.pixel(x, y);
            const auto pixel = shaded.pixel(x, y);
            if (qAlpha(fg) == 255)
            {
                ASSERT_EQ(pixel, fg);
            }
            if (!qAlpha(fg))
            {
                peakShadow = std::max(peakShadow, qAlpha(pixel));
            }
        }
    }
    EXPECT_GT(peakShadow, 0);
    EXPECT_LT(peakShadow, 100);
}

TEST(PaintedNames, ImagePaintCoversAndCentersWithoutStretching)
{
    MockApplication app;
    QPixmap frame(200, 40);
    frame.fill(Qt::white);
    {
        QPainter painter(&frame);
        painter.fillRect(50, 0, 100, 40, QColor(151, 0, 225));
    }
    UrlPaint paint("fixture", "id", Image::fromPixmap(frame), {});
    for (const auto rect : {QRectF(0, 0, 60, 30), QRectF(0, 0, 190, 20)})
    {
        const auto brush = paint.asBrush(Qt::red, rect);
        const auto mapped = brush.transform().mapRect(QRectF(frame.rect()));
        EXPECT_EQ(mapped.center(), rect.center());
        EXPECT_EQ(mapped.width(), 5 * mapped.height());
        EXPECT_TRUE(mapped.contains(rect));
        EXPECT_TRUE(mapped.width() == rect.width() || mapped.height() == rect.height());
    }
    QImage out(60, 30, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter painter(&out);
    painter.fillRect(out.rect(), paint.asBrush(Qt::red, out.rect()));
    painter.end();
    EXPECT_EQ(out.pixel(1, 15), qRgb(151, 0, 225));
    EXPECT_EQ(out.pixel(58, 15), qRgb(151, 0, 225));
}

TEST(TextElement, ReplyPreviewFitsAvailableWidthAtEveryScale)
{
    MockApplication app;
    app.settings.chatFontSize = 10;
    const auto small = app.getFonts()->getFont(FontStyle::ChatMediumSmall, 1.F);
    const auto reply = app.getFonts()->getFont(FontStyle::ChatReply, 1.F);
    const auto normal = app.getFonts()->getFont(FontStyle::ChatMedium, 1.F);
    EXPECT_GT(reply.pointSizeF(), small.pointSizeF());
    EXPECT_LT(reply.pointSizeF(), normal.pointSizeF());
    const QString body = QStringLiteral("БЕН РАДУЕТСЬЯ ЧТО ЕГО 1050ti начала тянуть игру после настроек графики — теперь всё работает.");
    SingleLineTextElement preview(body, {MessageElementFlag::RepliedMessage, MessageElementFlag::Text},
                                  MessageColor::Text, FontStyle::ChatReply);
    EXPECT_EQ(preview.getTooltip(), body);
    EXPECT_EQ(preview.words().join(' '), body);
    Message message;
    MessageColors colors;
    for(float scale : {1.F, 1.5F})
    {
        for (const auto width : {3000, 360})
        {
            MessageLayoutContainer container;
            container.beginLayout(width, scale, 1, 1, 1, false, {});
            preview.addToContainer(container, {.messageColors=colors,
                .flags={MessageElementFlag::RepliedMessage, MessageElementFlag::Text},
                .width=width, .scale=scale, .message=message});
            container.endLayout();
            const auto *first = container.getElementAt(
                QPointF(12 * scale, container.getHeight()/2));
            ASSERT_NE(first, nullptr);
            if (width == 3000)
            {
                EXPECT_EQ(first->getText(), body);
                EXPECT_FALSE(first->isElidedText());
            }
            else
            {
                EXPECT_TRUE(first->getText().endsWith(u'…'));
                EXPECT_LT(first->getText().size(), body.size());
                EXPECT_TRUE(first->isElidedText());
                EXPECT_LE(first->getRect().right(), width);
            }
            EXPECT_EQ(container.getLineCount(), 1);
        }
    }
}

TEST(ModerationChrome, InlineActionsKeepCommandsAndFitSingleLine)
{
    MockApplication app;
    const QStringList commands{
        "/timeout {user.name} 52", "/timeout {user.name} 10m",
        "/timeout {user.name} 1d", "/ban {user.name}", "/pin {msg.id}",
    };
    for (const auto &command : commands)
        app.settings.moderationActions.append(ModerationAction(command));
    app.settings.chatFontFamily.setValue("Noctis Montserrat");
    MessageBuilder builder;
    builder.emplace<TwitchModerationElement>(true, false, false);
    builder.emplace<TextElement>("viewer: Пример сообщения", MessageElementFlag::Text);
    auto message = builder.release();
    MessageLayout layout(message);
    MessageColors colors;
    colors.regularBg = QColor("#15151b");
    colors.alternateBg = colors.regularBg;
    colors.regularText = QColor("#e8e7ee");
    for (float scale : {1.F, 1.3F, 1.5F})
    {
        layout.layout({.messageColors = colors,
                       .flags = {MessageElementFlag::ModeratorTools, MessageElementFlag::Text},
                       .width = 500,
                       .scale = scale,
                       .imageScale = 1,
                       .selectedChannel = nullptr,
                       .message = *message}, false);
        QHash<QString, QRectF> hitBoxes;
        for (int y = 0; y < layout.getHeight(); ++y)
        {
            for (int x = 0; x < 500; ++x)
            {
                const auto *element = layout.getElementAt(QPointF(x, y));
                if (element && element->getLink().type == Link::UserAction)
                    hitBoxes.insert(element->getLink().value, element->getRect());
            }
        }
        EXPECT_EQ(hitBoxes.size(), commands.size());
        for (const auto &command : commands)
        {
            ASSERT_TRUE(hitBoxes.contains(command));
            EXPECT_NEAR(hitBoxes[command].height(), 16 * scale, 1.0);
            EXPECT_NEAR(hitBoxes[command].top(), hitBoxes[commands.front()].top(), 1.0);
        }
        EXPECT_GT(hitBoxes[commands.front()].width(), 16 * scale);
        if (scale == 1.3F)
        {
            QString copied;
            layout.addSelectionText(copied, 0, UINT32_MAX, CopyMode::OnlyTextAndEmotes);
            EXPECT_FALSE(copied.contains("/timeout"));
            EXPECT_TRUE(copied.contains("viewer:"));
            const auto screenshot = qEnvironmentVariable("NOCTIS_INLINE_MODERATION_PREVIEW");
            if (!screenshot.isEmpty())
            {
                QImage image(500, layout.getHeight(), QImage::Format_ARGB32_Premultiplied);
                image.fill(colors.regularBg);
                QPainter painter(&image);
                layout.paint({.painter = painter,
                              .selection = Selection{},
                              .colorProvider = ColorProvider::instance(),
                              .messageColors = colors,
                              .preferences = MessagePreferences{},
                              .canvasWidth = 500});
                painter.end();
                EXPECT_TRUE(image.save(screenshot));
            }
        }
    }
}

class AutoModApplication : public MockApplication
{
public:
    HighlightController *getHighlights() override
    {
        return &this->highlights;
    }

    IStreamerMode *getStreamerMode() override
    {
        return &this->streamer;
    }

    struct TestStreamerMode : DisabledStreamerMode {
        bool isEnabled() const override
        {
            return this->enabled;
        }

        bool enabled = false;
    } streamer;

private:
    HighlightController highlights{this->settings, &this->accounts};
};

TEST(ModerationChrome, AutoModUserCardHistoryUsesTargetIdAndCoalescesApproval)
{
    AutoModApplication app;
    TwitchChannel source("fixture");
    const eventsub::lib::payload::automod_message_hold::v2::Event event{
        .broadcasterUserLogin = {"fixture"},
        .userID = {"24"},
        .userLogin = {"viewer"},
        .userName = {"Viewer"},
        .messageID = {"held-42"},
        .message = {.text = {"held text"}},
        .reason = std::string("automod"),
    };
    const auto held = eventsub::makeAutomodHoldMessage(
        &source, QDateTime::currentDateTime(), event).first;
    class Room final : public Channel
    {
    public:
        explicit Room(const QString &name)
            : Channel(name, Type::Twitch)
        {
        }
        bool hasModRights() const override { return authorized; }
        bool authorized = true;
    } room("fixture");
    room.addMessage(held, MessageContext::Repost);
    using Selection = Channel::HistorySelection;
    auto rows = room.getUserHistory("24", Selection::UserCard);
    ASSERT_EQ(rows.size(), 1U);
    EXPECT_TRUE(room.getUserHistory("24", Selection::Author).empty());
    EXPECT_TRUE(room.getUserHistory("25", Selection::UserCard).empty());
    EXPECT_TRUE(usercardautomod::visibleTo(*held, "24", room));
    EXPECT_FALSE(usercardautomod::visibleTo(*held, "25", room));
    EXPECT_FALSE(usercardautomod::visibleTo(*held, "", room));
    EXPECT_FALSE(usercardautomod::visibleTo(*held, "24", Room("elsewhere")));
    room.authorized = false;
    EXPECT_FALSE(usercardautomod::visibleTo(*held, "24", room));

    const auto isAction = [](const auto &element) {
        return element->getLink().type == Link::AutoModAllow ||
               element->getLink().type == Link::AutoModDeny;
    };
    rows.push_back(held);
    usercardautomod::prepare(rows);
    ASSERT_EQ(rows.size(), 1U);
    EXPECT_TRUE(rows.front()->messageText.contains("held text"));
    EXPECT_FALSE(rows.front()->flags.has(MessageFlag::Highlighted));
    EXPECT_TRUE(std::ranges::none_of(rows.front()->elements, isAction));
    EXPECT_TRUE(std::ranges::any_of(held->elements, isAction));
    EXPECT_TRUE(std::ranges::any_of(rows.front()->elements, [](const auto &el) {
        const auto *text = dynamic_cast<const TextElement *>(el.get());
        return text && text->words().join(' ').contains("held text");
    }));

    MessageBuilder approved;
    approved->id = "held-42";
    approved->userID = "24";
    const auto chat = approved.release();
    rows = {held, chat};
    usercardautomod::prepare(rows);
    ASSERT_EQ(rows, std::vector<MessagePtr>{chat});
    rows = {chat, held};
    usercardautomod::prepare(rows);
    ASSERT_EQ(rows, std::vector<MessagePtr>{chat});
    Channel card("fixture", Channel::Type::None);
    const auto live = usercardautomod::forAppend(card, held);
    ASSERT_TRUE(live);
    card.addMessage(live, MessageContext::Repost);
    EXPECT_FALSE(usercardautomod::forAppend(card, held));
    EXPECT_FALSE(usercardautomod::forAppend(card, chat));
    EXPECT_FALSE(usercardautomod::forAppend(card, held));
    EXPECT_EQ(card.getMessageSnapshot(), std::vector<MessagePtr>{chat});
}

TEST(ModerationChrome, AutoModActionsShareTheLastLineWhenTheyFit)
{
    AutoModApplication app;
    app.settings.displaySevenTVPaints = false;
    app.settings.hideModerationActions = false;
    app.settings.clientDetectionIcon = false;
    app.settings.chatFontFamily.setValue("Noctis Montserrat");
    app.settings.automodHighlightColor.setValue("#ff404040");
    TwitchChannel channel("fixture");
    const eventsub::lib::payload::automod_message_hold::v2::Event event{
        .broadcasterUserLogin = {"fixture"},
        .userID = {"24"},
        .userLogin = {"fixtureviewer"},
        .userName = {"FixtureViewer"},
        .messageID = {"fixture-held-42"},
        .message = {.text = {"This held message wraps in a narrow chat split. END42"}},
        .reason = std::string("automod"),
    };
    const auto previousLanguage = activeUiLanguage();
    const auto resetLanguage = qScopeGuard([&] {
        initializeUiLanguage(previousLanguage);
    });
    MessageColors colors;
    colors.regularBg = QColor("#15151b");
    colors.alternateBg = colors.regularBg;
    colors.regularText = QColor("#e8e7ee");
    for (const auto language : {"ru", "en"})
    {
        initializeUiLanguage(QString::fromLatin1(language));
        const auto message = eventsub::makeAutomodHoldMessage(
            &channel, QDateTime::currentDateTime(), event).first;
        MessageLayout layout(message);
        for (const auto scale : {1.F, 1.5F})
        {
            for (const int width : {1280, 560, 165, 112})
            {
                SCOPED_TRACE(::testing::Message() << language << ' ' << width << ' ' << scale);
                layout.layout({.messageColors = colors,
                               .flags = MessageElementFlag::Default,
                               .width = width,
                               .scale = scale,
                               .imageScale = scale,
                               .selectedChannel = nullptr,
                               .message = *message}, false);
                const MessageLayoutElement *allow = nullptr;
                const MessageLayoutElement *deny = nullptr;
                const MessageLayoutElement *bodyEnd = nullptr;
                for (int y = 0; y < layout.getHeight(); ++y)
                {
                    for (int x = 0; x < width; ++x)
                    {
                        const auto *element = layout.getElementAt(QPointF(x, y));
                        if (!element)
                        {
                            continue;
                        }
                        if (element->getLink().type == Link::AutoModAllow)
                        {
                            allow = element;
                        }
                        else if (element->getLink().type == Link::AutoModDeny)
                        {
                            deny = element;
                        }
                        else if (element->getText() == u"END42")
                        {
                            bodyEnd = element;
                        }
                    }
                }
                ASSERT_NE(bodyEnd, nullptr);
                ASSERT_NE(allow, nullptr);
                ASSERT_NE(deny, nullptr);
                EXPECT_EQ(allow->getText(), uiText("Allow"));
                EXPECT_EQ(deny->getText(), uiText("Deny"));
                EXPECT_FALSE(allow->getRect().intersects(deny->getRect()));
                EXPECT_LE(deny->getRect().right(), width - 13 * scale);
                EXPECT_GE(deny->getRect().right(), width - 32 * scale);
                for (const auto *button : {allow, deny})
                {
                    EXPECT_EQ(button->getLink().value, QStringLiteral("fixture-held-42"));
                    EXPECT_GE(button->getLine(), bodyEnd->getLine());
                    if (button->getLine() == bodyEnd->getLine())
                    {
                        EXPECT_LT(bodyEnd->getRect().right(), button->getRect().left());
                    }
                    else
                    {
                        EXPECT_GE(button->getRect().top(), bodyEnd->getRect().bottom());
                    }
                    EXPECT_GE(button->getRect().height(), 24 * scale);
                    EXPECT_EQ(layout.getElementAt(button->getRect().topLeft() + QPointF(3, 3)), button);
                    if (width >= 165)
                    {
                        EXPECT_FALSE(button->isElidedText());
                    }
                }
                if (width >= 560)
                {
                    EXPECT_LT(allow->getRect().right(), deny->getRect().left());
                    EXPECT_EQ(allow->getLine(), deny->getLine());
                }
                if (width == 1280)
                {
                    EXPECT_EQ(allow->getLine(), bodyEnd->getLine());
                }
                if (width == 112 && scale == 1.5F && activeUiLanguage() == u"ru")
                {
                    EXPECT_LE(allow->getRect().bottom(), deny->getRect().top());
                }
                const auto screenshot = qEnvironmentVariable("NOCTIS_AUTOMOD_ACTION_PREVIEW");
                if (!screenshot.isEmpty() && activeUiLanguage() == u"ru" && scale == 1.5F)
                {
                    QImage image(width, layout.getHeight(), QImage::Format_ARGB32_Premultiplied);
                    image.fill(colors.regularBg);
                    QPainter painter(&image);
                    layout.paint({.painter = painter,
                                  .selection = Selection{},
                                  .colorProvider = ColorProvider::instance(),
                                  .messageColors = colors,
                                  .preferences = {.enableAutomodHighlight = true},
                                  .canvasWidth = width});
                    painter.end();
                    EXPECT_TRUE(image.save(screenshot + QString::number(width) + ".png"));
                }
            }
        }

        app.settings.hideModerationActions = true;
        layout.layout({.messageColors = colors,
                       .flags = MessageElementFlag::Default,
                       .width = 560,
                       .scale = 1,
                       .imageScale = 1,
                       .selectedChannel = nullptr,
                       .message = *message}, false);
        EXPECT_EQ(layout.getLineCount(), 0);
        app.settings.hideModerationActions = false;
    }
}

TEST(ModerationChrome, AutoModHighlightsReportedRangesAndRepeatedWords)
{
    namespace automod = eventsub::lib::automod;
    AutoModApplication app;
    app.settings.displaySevenTVPaints = false;
    app.settings.hideModerationActions = false;
    app.settings.clientDetectionIcon = false;
    const auto previousLanguage = activeUiLanguage();
    const auto resetLanguage = qScopeGuard([&] {
        initializeUiLanguage(previousLanguage);
    });
    initializeUiLanguage(QStringLiteral("ru"));

    TwitchChannel channel("fixture");
    constexpr auto body = "😀 раз два три четыре ТРИ! трио";
    eventsub::lib::payload::automod_message_hold::v2::Event event{
        .broadcasterUserLogin = {"fixture"},
        .userID = {"24"},
        .userLogin = {"fixtureviewer"},
        .userName = {"FixtureViewer"},
        .messageID = {"fixture-held-42"},
        .message = {.text = {body}},
    };
    MessageColors colors;
    colors.regularBg = QColor("#15151b");
    colors.alternateBg = colors.regularBg;
    colors.regularText = QColor("#e8e7ee");
    const auto check = [&](const QStringList &expectedMatches) {
        const auto message = eventsub::makeAutomodHoldMessage(
            &channel, QDateTime::currentDateTime(), event).first;
        QStringList actualMatches;
        bool bodyStarted = false;
        for (const auto &element : message->elements)
        {
            if (bodyStarted)
            {
                const auto *text = dynamic_cast<const TextElement *>(element.get());
                ASSERT_NE(text, nullptr);
                if (text->color().type() == MessageColor::Custom)
                {
                    EXPECT_EQ(text->color().getColor(colors), QColor("#ff646e"));
                    actualMatches.append(text->words().join(u' '));
                }
            }
            bodyStarted |= dynamic_cast<const MentionElement *>(element.get()) != nullptr;
        }
        EXPECT_EQ(actualMatches, expectedMatches);

        for (const int width : {850, 200})
        {
            MessageLayout layout(message);
            layout.layout({.messageColors = colors,
                           .flags = MessageElementFlag::Default,
                           .width = width,
                           .scale = 1.5F,
                           .imageScale = 1.5F,
                           .message = *message}, false);
            QString copied;
            layout.addSelectionText(copied, 0);
            EXPECT_TRUE(copied.contains(QString::fromUtf8(body)))
                << copied.toStdString();
            const auto screenshot = qEnvironmentVariable("NOCTIS_AUTOMOD_MATCH_PREVIEW");
            if (!screenshot.isEmpty() && width == 850 && !expectedMatches.isEmpty())
            {
                QImage image(width, layout.getHeight(), QImage::Format_ARGB32_Premultiplied);
                image.fill(colors.regularBg);
                QPainter painter(&image);
                layout.paint({.painter = painter,
                              .selection = Selection{},
                              .colorProvider = ColorProvider::instance(),
                              .messageColors = colors,
                              .preferences = {.enableAutomodHighlight = true},
                              .canvasWidth = width});
                painter.end();
                EXPECT_TRUE(image.save(screenshot + QString::number(expectedMatches.size()) + ".png"));
            }
        }
    };

    event.reason = automod::BlockedTermReason{
        .termsFound = {{.boundary = {21, 23}}, {.boundary = {10, 12}}},
    };
    check({QStringLiteral("три"), QStringLiteral("ТРИ")});
    app.settings.streamerModeHideBlockedTermText = true;
    app.streamer.enabled = true;
    check({});
    app.streamer.enabled = false;
    event.reason = automod::AutomodReason{
        .category = {"swearing"}, .level = 1,
        .boundaries = {{-1, 2}, {10, 12}, {11, 12}, {25, 40}},
    };
    check({QStringLiteral("три"), QStringLiteral("ТРИ")});
    event.reason = std::string("automod");
    check({});
}

TEST(ModerationChrome, HeaderIconsRenderAtSmallSizes)
{
    const QStringList paths{
        ":/buttons/moderationDisabled-darkMode.svg",
        ":/buttons/moderationEnabled-darkMode.svg",
        ":/buttons/moderationDisabled-lightMode.svg",
        ":/buttons/moderationEnabled-lightMode.svg",
    };
    QImage preview(160, 80, QImage::Format_ARGB32_Premultiplied);
    preview.fill(QColor("#15151b"));
    QPainter previewPainter(&preview);
    previewPainter.fillRect(QRect(80, 0, 80, 80), QColor("#eeeeef"));
    for (int i = 0; i < paths.size(); ++i)
    {
        QSvgRenderer renderer(paths[i]);
        ASSERT_TRUE(renderer.isValid());
        for (const int size : {18, 27, 36})
        {
            QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            renderer.render(&painter);
            painter.end();
            int visible = 0;
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x)
                    visible += qAlpha(image.pixel(x, y)) > 0;
            EXPECT_GT(visible, size * size / 5);
            EXPECT_LT(visible, size * size * 4 / 5);
        }
        renderer.render(&previewPainter, QRectF((i / 2) * 80 + 23, (i % 2) * 40 + 3, 34, 34));
    }
    previewPainter.end();
    const auto path = qEnvironmentVariable("NOCTIS_MODERATION_ICON_PREVIEW");
    if (!path.isEmpty())
        EXPECT_TRUE(preview.save(path));
}

TEST(ModerationChrome, InlinePinRequiresConfiguredActionAndModerationMode)
{
    MockApplication app;
    auto countPins = [&](bool canModerate, bool targetModerator, bool modMode) {
        MessageBuilder builder;
        builder.emplace<TwitchModerationElement>(canModerate, targetModerator, false);
        builder.emplace<TextElement>("viewer: text", MessageElementFlag::Text);
        const auto msg = builder.release();
        MessageLayout layout(msg);
        MessageColors colors;
        MessageElementFlags flags{MessageElementFlag::Text};
        if (modMode)
            flags.set(MessageElementFlag::ModeratorTools);
        layout.layout({.messageColors = colors, .flags = flags, .width = 500,
                       .scale = 1.F, .message = *msg}, false);
        QSet<const MessageLayoutElement *> pins;
        for (int y = 0; y < layout.getHeight(); ++y)
            for (int x = 0; x < 500; ++x)
                if (const auto *el = layout.getElementAt(QPointF(x, y));
                    el && el->getLink().type == Link::UserAction &&
                    el->getLink().value.startsWith("/pin"))
                    pins.insert(el);
        return pins.size();
    };
    EXPECT_EQ(countPins(true, false, true), 0);
    EXPECT_EQ(countPins(true, false, false), 0);
    EXPECT_EQ(countPins(false, false, true), 0);
    EXPECT_EQ(countPins(false, true, true), 0);
    EXPECT_EQ(countPins(false, true, false), 0);
    app.settings.moderationActions.append(ModerationAction("/pin {msg.id}"));
    EXPECT_EQ(countPins(true, false, true), 1);
    EXPECT_EQ(countPins(false, true, true), 1);
    EXPECT_EQ(countPins(true, false, false), 0);
    EXPECT_EQ(countPins(false, true, false), 0);
    EXPECT_EQ(countPins(false, false, true), 0);
    app.settings.moderationActions.removeAt(0);
    EXPECT_EQ(countPins(true, false, true), 0);
    EXPECT_EQ(countPins(false, true, true), 0);
}

namespace {

MessagePtrMut indicatorMessage(MessageFlags flags)
{
    MessageBuilder builder;
    builder->flags = flags;
    builder.emplace<TimestampElement>(QTime(12, 34, 56));
    builder.emplace<TextElement>(
        "Saved context has been banned. This is ordinary message text, not a "
        "type discriminator.",
        MessageElementFlag::Text);
    return builder.release();
}

struct PaintedIndicator {
    QImage image;
    int height;
    size_t lines;
    QString copyText;
};

class PunishmentIndicatorTest : public ::testing::Test
{
protected:
    MockApplication app;

    void SetUp() override
    {
        this->app.settings.clientDetectionIcon = false;
        // Keep animated username paints out of these moderation marker images.
        this->app.settings.displaySevenTVPaints = false;
        this->app.settings.hideModerated = false;
        this->app.settings.hideModerationActions = false;
    }

    PaintedIndicator paint(MessagePtr message, float scale = 1.F,
                           qreal dpr = 1., bool overlays = false,
                           bool automodHighlight = false)
    {
        MessageColors colors;
        colors.regularBg = QColor(24, 25, 32);
        colors.alternateBg = colors.regularBg;
        colors.regularText = Qt::white;
        colors.systemText = Qt::white;
        colors.linkText = Qt::white;
        colors.disabled = QColor(0, 0, 0, 180);
        colors.selection = QColor(30, 60, 150);
        colors.messageSeperator = QColor(80, 80, 90);
        MessagePreferences preferences;
        preferences.fadeMessageHistory = overlays;
        preferences.separateMessages = overlays;
        preferences.enableAutomodHighlight = automodHighlight;

        MessageLayout layout(message);
        layout.layout(
            {.messageColors = colors,
             .flags = {MessageElementFlag::Timestamp, MessageElementFlag::Text},
             .width = WIDTH,
             .scale = scale,
             .message = *message},
            false);
        constexpr int OFFSET = 7;
        QImage image(
            int(std::ceil(WIDTH * dpr)),
            int(std::ceil((layout.getHeight() + 2 * OFFSET + 1) * dpr)),
            QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(dpr);
        image.fill(colors.regularBg);
        QPainter painter(&image);
        Selection selection;
        if (overlays)
        {
            selection = {{0, 0}, {0, layout.getLastCharacterIndex()}};
        }
        layout.paint({.painter = painter,
                      .selection = selection,
                      .colorProvider = ColorProvider::instance(),
                      .messageColors = colors,
                      .preferences = preferences,
                      .canvasWidth = WIDTH,
                      .y = OFFSET});
        painter.end();
        QString copied;
        layout.addSelectionText(copied, 0);
        return {std::move(image), layout.getHeight(), layout.getLineCount(),
                std::move(copied)};
    }

    static QRect indicatorBounds(const QImage &image, float scale = 1.F)
    {
        // The box starts inside the eight-unit text margin. Compare with the
        // same row outside it so whole-row moderation and selection overlays
        // cannot masquerade as an indicator, including on high-DPI displays.
        const int margin = int(8 * scale * image.devicePixelRatio());
        QRect bounds;
        for (int y = 0; y < image.height(); ++y)
        {
            const QColor bg = image.pixelColor(0, y);
            for (int x = 1; x < std::min(margin, image.width()); ++x)
            {
                const auto color = image.pixelColor(x, y);
                if (std::abs(color.red() - bg.red()) +
                        std::abs(color.green() - bg.green()) +
                        std::abs(color.blue() - bg.blue()) >
                    4)
                {
                    const QRect pixel(x, y, 1, 1);
                    bounds = bounds.isNull() ? pixel : bounds.united(pixel);
                }
            }
        }
        return bounds;
    }
};

TEST_F(PunishmentIndicatorTest, SevenTVNoticeRendersProviderLogo)
{
    LiveUpdateEmote emote;
    emote.name = "fixture";
    const auto now = QDateTime::currentDateTime();
    const auto cyanPixels = [](const QImage &image) {
        int count = 0;
        for (int y = 0; y < image.height(); ++y)
        {
            for (int x = 0; x < image.width(); ++x)
            {
                const auto color = image.pixelColor(x, y);
                count += color.red() < 95 && color.green() > 125 &&
                         color.blue() > color.green() + 15;
            }
        }
        return count;
    };
    for (const auto scale : {1.F, 1.5F, 2.F})
    {
        const auto add = MessageBuilder(liveUpdatesAddEmoteMessage, "7TV", {},
                                        {emote}, now).release();
        const auto remove = MessageBuilder(liveUpdatesRemoveEmoteMessage, "7TV", {},
                                           {emote}, now).release();
        EXPECT_TRUE(add->messageText.endsWith(emote.name));
        EXPECT_TRUE(remove->messageText.endsWith(emote.name));
        const auto bttv = MessageBuilder(liveUpdatesAddEmoteMessage, "BTTV", {},
                                         {emote}, now).release();
        EXPECT_GT(cyanPixels(this->paint(add, scale, 1.5).image), 10);
        EXPECT_GT(cyanPixels(this->paint(remove, scale, 1.5).image), 10);
        EXPECT_EQ(cyanPixels(this->paint(bttv, scale, 1.5).image), 0);
    }
}

TEST_F(PunishmentIndicatorTest, UsesTypedFlagsRatherThanSystemOrMessageText)
{
    struct Case {
        const char *name;
        MessageFlags flags;
        bool stripe;
    };
    const std::array cases{
        Case{"ordinary chat mentioning a ban", {}, false},
        Case{"ordinary system", {MessageFlag::System}, false},
        Case{"generic moderation action",
             {MessageFlag::System, MessageFlag::ModerationAction},
             false},
        Case{"IRC ban or timeout",
             {MessageFlag::System, MessageFlag::Timeout},
             true},
        Case{"EventSub timeout",
             {MessageFlag::EventSub, MessageFlag::PubSub, MessageFlag::Timeout,
              MessageFlag::ModerationAction},
             true},
        Case{"deletion notice",
             {MessageFlag::System, MessageFlag::ModerationAction,
              MessageFlag::Deletion},
             true},
        Case{"disabled original",
             {MessageFlag::Disabled, MessageFlag::InvalidReplyTarget},
             false},
        Case{"AutoMod status",
             {MessageFlag::AutoMod, MessageFlag::ModerationAction},
             false},
        Case{"AutoMod header only",
             {MessageFlag::AutoModOffendingMessageHeader},
             false},
        Case{"held AutoMod text",
             {MessageFlag::AutoMod, MessageFlag::AutoModOffendingMessage},
             false},
        Case{"blocked-term hold",
             {MessageFlag::AutoMod, MessageFlag::AutoModBlockedTerm,
              MessageFlag::AutoModOffendingMessage},
             false},
        Case{"unban or untimeout",
             {MessageFlag::ModerationAction, MessageFlag::Untimeout},
             false},
        Case{"defensive untimeout wins",
             {MessageFlag::Timeout, MessageFlag::Untimeout},
             false},
        Case{"channel-wide clear",
             {MessageFlag::System, MessageFlag::ClearChat,
              MessageFlag::ModerationAction},
             false},
    };
    for (const auto &test : cases)
    {
        SCOPED_TRACE(test.name);
        EXPECT_EQ(!indicatorBounds(this->paint(indicatorMessage(test.flags)).image)
                       .isNull(),
                  test.stripe);
    }
}

TEST_F(PunishmentIndicatorTest, AutoModHoldUsesOnlyATintedBackground)
{
    const auto highlight =
        ColorProvider::instance().color(ColorType::AutomodHighlight);
    const QColor previousColor = *highlight;
    const auto restoreColor = qScopeGuard([&] {
        *highlight = previousColor;
    });
    const auto held = indicatorMessage(
        {MessageFlag::AutoMod, MessageFlag::AutoModOffendingMessage,
         MessageFlag::AutoModOffendingMessageHeader});
    const auto notice = makeAutoModHeldNotice(QDateTime::currentDateTime());
    for (const auto &message : {MessagePtr(held), notice})
    {
        for (const auto scale : {1.F, 1.5F})
        {
            *highlight = QColor("#404040");
            const auto painted = this->paint(message, scale, 1.5, false, true);
            const int y = painted.image.height() / 2;
            const auto color = painted.image.pixelColor(0, y);
            EXPECT_GE(color.red() - color.blue(), 20);
            EXPECT_GE(color.green() - color.blue(), 10);
            EXPECT_EQ(painted.image.pixelColor(painted.image.width() - 1, y), color);
            if (message == held)
            {
                EXPECT_TRUE(indicatorBounds(painted.image, scale).isNull());
            }
            EXPECT_EQ(this->paint(message, scale, 1.5).image.pixelColor(0, y),
                      color);
            *highlight = QColor("#392451");
            EXPECT_EQ(this->paint(message, scale, 1.5, false, true)
                          .image.pixelColor(0, y),
                      *highlight);
        }
    }
}

TEST_F(PunishmentIndicatorTest, BoxDoesNotChangeLayoutOrCopyText)
{
    for (const auto scale : {1.F, 1.5F})
    {
        for (const auto dpr : {1., 1.5})
        {
            SCOPED_TRACE(::testing::Message()
                         << "scale=" << scale << " dpr=" << dpr);
            const auto plain = this->paint(indicatorMessage({}), scale, dpr);
            const auto marked = this->paint(
                indicatorMessage({MessageFlag::Timeout}), scale, dpr);
            ASSERT_EQ(marked.height, plain.height);
            ASSERT_EQ(marked.lines, plain.lines);
            ASSERT_EQ(marked.copyText, plain.copyText);
            EXPECT_FALSE(indicatorBounds(marked.image, scale).isNull());
        }
    }
}

TEST_F(PunishmentIndicatorTest, SurvivesSelectionHistoryFadeAndDisabledOverlay)
{
    const auto marked = this->paint(
        indicatorMessage({MessageFlag::Timeout, MessageFlag::Disabled,
                          MessageFlag::RecentMessage}),
        1.F, 1., true);
    EXPECT_FALSE(indicatorBounds(marked.image).isNull());
}

TEST_F(PunishmentIndicatorTest, HiddenActionsDoNotLeaveAnIndicator)
{
    this->app.settings.hideModerationActions = true;
    const auto hidden =
        this->paint(indicatorMessage({MessageFlag::System, MessageFlag::Timeout,
                                      MessageFlag::ModerationAction}));
    EXPECT_EQ(hidden.lines, 0);
    EXPECT_TRUE(indicatorBounds(hidden.image).isNull());
}

TEST_F(PunishmentIndicatorTest,
       ActualIrcBuildersAndStackedReplacementRemainMarked)
{
    const auto time =
        QDateTime::fromString("2026-10-20T12:00:00Z", Qt::ISODate);
    this->app.settings.timeoutStackStyle =
        static_cast<int>(TimeoutStackStyle::StackHard);
    std::vector<MessagePtr> messages;
    for (const auto duration : {QStringLiteral("60"), QString{}})
    {
        SCOPED_TRACE(duration.isEmpty() ? "permanent ban" : "timeout");
        auto message = [&] {
            SCOPED_TRACE("build IRC punishment");
            MessageBuilder builder(timeoutMessage, "user", duration, false,
                                   time);
            return builder.release();
        }();
        ASSERT_TRUE(message->flags.has(MessageFlag::Timeout));
        [&] {
            SCOPED_TRACE("render IRC punishment");
            EXPECT_FALSE(indicatorBounds(this->paint(message).image).isNull());
        }();
        addOrReplaceChannelTimeout(
            messages, message, time,
            [&](auto index, const auto &, const auto &replacement) {
                messages.at(index) = replacement;
            },
            [&](const auto &added) {
                messages.push_back(added);
            },
            false);
    }
    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages.front()->count, 2U);
    EXPECT_TRUE(messages.front()->flags.has(MessageFlag::Timeout));
    EXPECT_FALSE(indicatorBounds(this->paint(messages.front()).image).isNull());

    auto original = indicatorMessage({});
    original->loginName = "user";
    original->displayName = "User";
    original->messageText = "Original saved message";
    original->id = "original-message-id";
    auto deletion = MessageBuilder::makeDeletionMessageFromIRC(original);
    EXPECT_TRUE(deletion->flags.has(MessageFlag::Deletion));
    EXPECT_FALSE(original->flags.has(MessageFlag::Deletion));
    EXPECT_FALSE(indicatorBounds(this->paint(deletion).image).isNull());
}

TEST_F(PunishmentIndicatorTest,
       EventSubDeletionIsTypedAndSerializesWithoutTruncation)
{
    static_assert(sizeof(MessageFlags::Int) == sizeof(std::int64_t));
    static_assert(std::numeric_limits<MessageFlags::Int>::digits > 51);
    static_assert(static_cast<std::int64_t>(MessageFlag::GigantifiedEmote) ==
                  (1LL << 50));
    static_assert(static_cast<std::int64_t>(MessageFlag::Deletion) ==
                  (1LL << 51));

    eventsub::EventSubMessageBuilder builder(nullptr,
                                             QDateTime::currentDateTimeUtc());
    eventsub::lib::payload::channel_moderate::v2::Event event{};
    eventsub::lib::payload::channel_moderate::v2::Delete action{
        .userID = {"42"},
        .userLogin = {"user"},
        .userName = {"User"},
        .messageID = {"saved-id"},
        .messageBody = {"saved deleted text"}};
    eventsub::makeModerateMessage(builder, event, action);
    auto deletion = builder.release();
    ASSERT_TRUE(deletion->flags.has(MessageFlag::Deletion));
    EXPECT_TRUE(deletion->toJson()["flags"].toString().endsWith("|Deletion"));
    EXPECT_FALSE(indicatorBounds(this->paint(deletion).image).isNull());
}

TEST_F(PunishmentIndicatorTest, TwitchPunishmentLiftsRenderPositiveNotice)
{
    namespace moderate = eventsub::lib::payload::channel_moderate::v2;
    const auto now = QDateTime::currentDateTimeUtc();
    const auto channel = std::make_shared<TwitchChannel>("lift_fixture");
    moderate::Event event{};
    event.moderatorUserLogin = {"fixturemod"};
    event.moderatorUserName = {"FixtureMod"};
    const auto checkLift = [&](const auto &action, Message::ChannelNotice type) {
        eventsub::EventSubMessageBuilder builder(channel.get(), now);
        eventsub::makeModerateMessage(builder, event, action);
        const auto lift = builder.release();
        EXPECT_EQ(lift->channelNotice, type);
        EXPECT_TRUE(lift->flags.has(MessageFlag::Untimeout));
        EXPECT_EQ(lift->timeoutUserID, "42");
        const auto pixels = this->paint(lift).image;
        EXPECT_FALSE(indicatorBounds(pixels).isNull());

        auto restored = lift->clone();
        restored->flags.set(MessageFlag::RecentMessage);
        EXPECT_FALSE(indicatorBounds(this->paint(restored).image).isNull());
    };
    checkLift(moderate::Unban{{"42"}, {"user"}, {"User"}},
              Message::ChannelNotice::ModerationUnban);
    checkLift(moderate::Untimeout{{"42"}, {"user"}, {"User"}},
              Message::ChannelNotice::ModerationUntimeout);
}

TEST_F(PunishmentIndicatorTest, RussianPunishmentsAndStackingKeepTheirMeaning)
{
    const auto language = activeUiLanguage();
    const auto restoreLanguage = qScopeGuard([language] {
        initializeUiLanguage(language);
    });
    initializeUiLanguage("ru");
    const auto time = QDateTime::currentDateTimeUtc();
    this->app.settings.timeoutStackStyle =
        static_cast<int>(TimeoutStackStyle::StackHard);

    auto timeout = MessageBuilder(timeoutMessage, "NickCase", "606", false,
                                  time).release();
    EXPECT_EQ(timeout->channelNotice, Message::ChannelNotice::ModerationTimeout);
    EXPECT_EQ(timeout->messageText.trimmed(),
              QStringLiteral("NickCase получил(а) мут на 10 мин 6 с"));
    EXPECT_FALSE(indicatorBounds(this->paint(timeout).image).isNull());

    auto ban = MessageBuilder(timeoutMessage, "NickCase", {}, false,
                              time).release();
    EXPECT_EQ(ban->channelNotice, Message::ChannelNotice::ModerationBan);
    EXPECT_EQ(ban->messageText.trimmed(),
              QStringLiteral("NickCase забанен(а) навсегда"));
    std::vector<MessagePtr> messages{timeout};
    addOrReplaceChannelTimeout(messages, ban, time,
        [&](auto index, const auto &, const auto &replacement) {
            messages.at(index) = replacement;
        },
        [&](const auto &added) {
            messages.push_back(added);
        }, false);
    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages.front()->channelNotice, Message::ChannelNotice::ModerationBan);
    EXPECT_EQ(messages.front()->count, 2U);
    EXPECT_TRUE(messages.front()->messageText.contains(QStringLiteral("(×2)")));
    EXPECT_FALSE(indicatorBounds(this->paint(messages.front()).image).isNull());

    auto original = indicatorMessage({});
    original->loginName = "nickcase";
    original->displayName = "NickCase";
    original->messageText = "Do not translate this";
    auto deletion = MessageBuilder::makeDeletionMessageFromIRC(original);
    EXPECT_TRUE(deletion->flags.has(MessageFlag::Deletion));
    EXPECT_EQ(deletion->messageText, QStringLiteral("Сообщение от nickcase удалено: Do not translate this"));
    auto clearChat = MessageBuilder::makeClearChatMessage(time, "ModCase", "channel", 2);
    EXPECT_EQ(clearChat->messageText.trimmed(), QStringLiteral("ModCase очистил(а) чат (×2)"));
}

}  // namespace
