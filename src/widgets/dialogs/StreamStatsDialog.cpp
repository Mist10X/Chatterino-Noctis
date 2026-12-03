// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/dialogs/StreamStatsDialog.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "providers/twitch/ChannelStats.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "singletons/helper/GifTimer.hpp"
#include "util/WidgetHelpers.hpp"
#include "widgets/helper/NoctisTooltip.hpp"

#include <QDialog>
#include <QGridLayout>
#include <QHash>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace chatterino {

namespace {

class StatisticsScrollArea : public QScrollArea
{
public:
    explicit StatisticsScrollArea(const QScreen *screen)
        : openingSize_(640, 540)
    {
        if (screen)
        {
            const auto work = screen->availableGeometry().size();
            this->openingSize_ = this->openingSize_.boundedTo({work.width(), work.height() * 2 / 3});
        }
    }

    QSize sizeHint() const override
    {
        auto preferred = this->openingSize_;
        if (const auto *content = this->widget())
        {
            const auto measured = content->heightForWidth(preferred.width());
            const auto height = measured < 0 ? content->sizeHint().height() : measured;
            preferred.setHeight(std::min(preferred.height(), height));
        }
        return preferred;
    }

private:
    QSize openingSize_;
};

QColor blend(QColor base, QColor foreground, qreal weight)
{
    return QColor::fromRgbF(base.redF() * (1 - weight) + foreground.redF() * weight,
                            base.greenF() * (1 - weight) + foreground.greenF() * weight,
                            base.blueF() * (1 - weight) + foreground.blueF() * weight);
}
QColor background() { return getTheme()->messages.backgrounds.regular; }
QColor textColor() { return getTheme()->messages.textColors.regular; }
QColor cardColor() { return blend(background(), textColor(), 0.04); }
QColor muted() { return blend(background(), textColor(), 0.69); }
QColor faint() { return blend(background(), textColor(), 0.48); }

constexpr int ROWS = 10;
constexpr int EMOTE_SIZE = 26;

QColor accent()
{
    return getTheme()->accent;
}

/// "18:02", or "29.10 18:02" for another day
QString timeText(const QDateTime &utcOrLocal)
{
    const auto time = utcOrLocal.toLocalTime();
    const QLocale locale;
    if (time.date() == QDate::currentDate())
    {
        return locale.toString(time, QStringLiteral("HH:mm"));
    }
    return locale.toString(time, QStringLiteral("dd.MM HH:mm"));
}

QString durationText(qint64 seconds)
{
    const auto minutes = std::max<qint64>(0, seconds / 60);
    if (minutes < 60)
    {
        return uiText("%1 min").arg(minutes);
    }
    return uiText("%1 h %2 min").arg(minutes / 60).arg(minutes % 60);
}

/// a chatter's color, lightened enough to read on the dark background
QColor readable(QColor color)
{
    if (!color.isValid())
    {
        return muted();
    }
    auto hsl = color.toHsl();
    if (hsl.lightnessF() < 0.62F)
    {
        hsl.setHslF(hsl.hslHueF(), std::min(hsl.hslSaturationF(), 0.85F),
                    0.62F);
    }
    return hsl.toRgb();
}

QString number(qint64 value)
{
    return QLocale().toString(value);
}

QLabel *label(const QString &text, const QString &objectName)
{
    auto *widget = new QLabel(text);
    widget->setObjectName(objectName);
    const auto scale = getSettings()->getClampedUiScale();
    const auto style = objectName == "tileValue" ? FontStyle::ChatLarge
                       : objectName == "channel" || objectName == "section" ? FontStyle::ChatMediumBold
                       : objectName == "tileCaption" || objectName == "tileNote" || objectName == "live"
                           ? FontStyle::ChatMediumSmall : FontStyle::ChatMedium;
    widget->setFont(getApp()->getFonts()->getFont(style, scale));
    return widget;
}

QWidget *card()
{
    auto *widget = new QWidget;
    widget->setObjectName(QStringLiteral("card"));
    widget->setAttribute(Qt::WA_StyledBackground);
    return widget;
}

/// one number with what it counts
QWidget *tile(const QString &value, const QString &caption,
              const QString &note = {})
{
    auto *widget = card();
    auto *layout = new QVBoxLayout(widget);
    layout->setContentsMargins(12, 9, 12, 9);
    layout->setSpacing(4);
    layout->addWidget(label(value, QStringLiteral("tileValue")));
    auto *captionLabel = label(caption, QStringLiteral("tileCaption"));
    captionLabel->setWordWrap(true);
    layout->addWidget(captionLabel);
    if (!note.isEmpty())
    {
        auto *noteLabel = label(note, QStringLiteral("tileNote"));
        noteLabel->setWordWrap(true);
        layout->addWidget(noteLabel);
    }
    layout->addStretch(1);
    return widget;
}

/// A place in a ranking: a bar as long as its share of the first place, with
/// an optional picture, the name and the number.
class RankRow : public QWidget
{
public:
    RankRow(int place, QString name, QColor color, int count, double share,
            ImagePtr picture = {})
        : place_(place)
        , name_(std::move(name))
        , color_(std::move(color))
        , count_(count)
        , share_(share)
        , picture_(std::move(picture))
    {
        this->setObjectName(QStringLiteral("StreamStatsRankRow"));
        // Animated emotes play like in chat: the frame follows the shared
        // GIF clock, so rebuilding the list does not restart or jolt them.
        if (this->picture_ && this->picture_->animated())
        {
            this->gifConnection_ =
                getApp()->getEmotes()->getGIFTimer()->signal.connect([this] {
                    this->update();
                });
        }
        this->setFixedHeight(EMOTE_SIZE + 9);
        this->setAccessibleName(QStringLiteral("%1 — %2").arg(this->name_,
                                                               number(count)));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setFont(getApp()->getFonts()->getFont(FontStyle::ChatMedium,
                        getSettings()->getClampedUiScale()));
        const QRectF area = this->rect().adjusted(0, 1, 0, -1);

        QPainterPath background;
        background.addRoundedRect(area, 6, 6);
        painter.fillPath(background, cardColor());
        auto bar = accent();
        bar.setAlphaF(0.47);
        QPainterPath filled;
        filled.addRoundedRect(
            QRectF(area.left() + 9, area.bottom() - 3,
                   std::max(2.0, (area.width() - 18) * this->share_), 2),
            1, 1);
        painter.fillPath(filled, bar);

        int x = 10;
        painter.setPen(faint());
        painter.drawText(QRect(x, 0, 22, this->height()), Qt::AlignVCenter,
                         QString::number(this->place_));
        x += 22;
        if (this->hasPictureSlot())
        {
            const auto frame = this->picture_ ? this->picture_->pixmapOrLoad()
                                              : std::nullopt;
            if (frame && !frame->isNull())
            {
                auto scaled = frame->scaled(
                    EMOTE_SIZE * 2, EMOTE_SIZE, Qt::KeepAspectRatio,
                    Qt::SmoothTransformation);
                painter.drawPixmap(
                    x, (this->height() - scaled.height()) / 2, scaled);
                x += scaled.width() + 8;
            }
            else
            {
                painter.fillRect(QRect(x, (this->height() - EMOTE_SIZE) / 2,
                                       EMOTE_SIZE, EMOTE_SIZE),
                                 blend(cardColor(), textColor(), 0.06));
                x += EMOTE_SIZE + 8;
            }
        }

        const auto countText = number(this->count_);
        const auto countWidth =
            painter.fontMetrics().horizontalAdvance(countText);
        painter.setPen(muted());
        painter.drawText(QRect(this->width() - countWidth - 10, 0,
                               countWidth, this->height()),
                         Qt::AlignVCenter, countText);

        painter.setPen(this->color_.isValid() ? this->color_ : muted());
        const auto nameWidth = this->width() - x - countWidth - 22;
        // Only reveal information which is actually missing from the row.
        // The visible count needs no second copy in a floating hint.
        const auto hint = painter.fontMetrics().horizontalAdvance(this->name_) >
                                  nameWidth
                              ? this->name_
                              : QString{};
        if (hint != this->toolTip())
        {
            this->setToolTip(hint);
        }
        painter.drawText(
            QRect(x, 0, nameWidth, this->height()), Qt::AlignVCenter,
            painter.fontMetrics().elidedText(this->name_, Qt::ElideRight,
                                             nameWidth));
    }

private:
    bool hasPictureSlot() const
    {
        return this->picture_ || !this->color_.isValid();
    }

    int place_;
    QString name_;
    QColor color_;
    int count_;
    double share_;
    ImagePtr picture_;
    pajlada::Signals::ScopedConnection gifConnection_;
};

/// Messages over time, in bars of 1–60 minutes; pointing at a bar tells its
/// time and count.
class ActivityChart : public QWidget
{
public:
    ActivityChart(const QMap<qint64, int> &perMinute, const QSet<qint64> &incomplete, qint64 fromMinute,
                  qint64 toMinute)
    {
        this->setObjectName(QStringLiteral("StreamStatsActivityChart"));
        this->setMouseTracking(true);
        this->setMinimumHeight(140);
        const auto span = std::max<qint64>(1, toMinute - fromMinute + 1);
        for (int step : {1, 2, 5, 10, 15, 30, 60})
        {
            this->step_ = step;
            if (span / step <= 90)
            {
                break;
            }
        }
        this->from_ = fromMinute - fromMinute % this->step_;
        const auto count = (toMinute - this->from_) / this->step_ + 1;
        this->bars_.fill(0, qsizetype(std::max<qint64>(1, count)));
        this->missing_.fill(false, this->bars_.size());
        for (auto minute : incomplete)
        {
            const auto index = (minute - this->from_) / this->step_;
            if (minute >= this->from_ && index >= 0 && index < this->missing_.size())
                this->missing_[index] = true;
        }
        for (auto it = perMinute.cbegin(); it != perMinute.cend(); ++it)
        {
            const auto index = (it.key() - this->from_) / this->step_;
            if (index >= 0 && index < this->bars_.size())
            {
                this->bars_[index] += it.value();
            }
        }
        this->max_ = std::max(1, *std::max_element(this->bars_.cbegin(),
                                                    this->bars_.cend()));
    }

protected:
    QRectF plot() const
    {
        return QRectF(12, 22, this->width() - 24, this->height() - 46);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath background;
        background.addRoundedRect(this->rect(), 10, 10);
        painter.fillPath(background, cardColor());

        const auto area = this->plot();
        painter.setPen(faint());
        painter.drawText(QRectF(area.left(), 4, area.width(), 16),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         uiText("up to %1 messages per %2 min")
                             .arg(number(this->max_))
                             .arg(this->step_));

        const auto width = area.width() / double(this->bars_.size());
        const auto gap = width > 4 ? 1.5 : 0.5;
        painter.setPen(QPen(blend(cardColor(), textColor(), 0.08), 1));
        for (double fraction : {0.33, 0.66})
            painter.drawLine(QPointF(area.left(), area.bottom() - area.height() * fraction),
                             QPointF(area.right(), area.bottom() - area.height() * fraction));
        for (qsizetype i = 0; i < this->bars_.size(); ++i)
        {
            const auto value = this->bars_[i];
            if (this->missing_[i])
            {
                // Dashes distinguish unknown/unavailable minutes from a real zero.
                painter.setPen(Qt::NoPen);
                painter.setBrush(faint());
                painter.drawRoundedRect(QRectF(area.left() + i * width + gap / 2,
                    area.bottom() - 3, std::max(1.0, width - gap), 2), 1, 1);
            }
            if (value == 0)
            {
                continue;
            }
            const auto height =
                std::max(2.0, area.height() * value / double(this->max_));
            auto color = accent();
            if (i != this->hovered_)
            {
                color.setAlphaF(0.62);
            }
            QPainterPath bar;
            bar.addRoundedRect(QRectF(area.left() + i * width + gap / 2,
                                      area.bottom() - height,
                                      std::max(1.0, width - gap), height),
                               2, 2);
            painter.fillPath(bar, color);
        }
        painter.setPen(blend(cardColor(), textColor(), 0.12));
        painter.drawLine(area.bottomLeft(), area.bottomRight());

        // times under the bars: the start, the middle and the end
        painter.setPen(muted());
        const auto labelTop = area.bottom() + 4;
        const auto at = [this](qsizetype index) {
            return timeText(QDateTime::fromSecsSinceEpoch(
                (this->from_ + index * this->step_) * 60));
        };
        const auto last = this->bars_.size() - 1;
        painter.drawText(QRectF(area.left(), labelTop, 120, 16),
                         Qt::AlignLeft, at(0));
        if (last > 4)
        {
            painter.drawText(
                QRectF(area.center().x() - 60, labelTop, 120, 16),
                Qt::AlignHCenter, at(last / 2));
        }
        painter.drawText(QRectF(area.right() - 120, labelTop, 120, 16),
                         Qt::AlignRight, at(last));
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        const auto area = this->plot();
        const auto width = area.width() / double(this->bars_.size());
        const auto index = qsizetype(
            std::floor((event->position().x() - area.left()) / width));
        const auto hovered = area.contains(event->position()) &&
                                     index >= 0 && index < this->bars_.size()
                                 ? int(index)
                                 : -1;
        if (hovered != this->hovered_)
        {
            this->hovered_ = hovered;
            this->update();
        }
        if (hovered < 0)
        {
            noctistooltip::hideText();
            return;
        }
        const auto start =
            QDateTime::fromSecsSinceEpoch((this->from_ + hovered * this->step_) * 60);
        auto text =
            this->step_ == 1
                ? uiText("%1: %2 messages")
                      .arg(timeText(start), number(this->bars_[hovered]))
                : uiText("%1–%2: %3 messages")
                      .arg(timeText(start),
                           QLocale().toString(start.addSecs(this->step_ * 60),
                                              QStringLiteral("HH:mm")),
                           number(this->bars_[hovered]));
        if (this->missing_[hovered])
            text += QStringLiteral("\n") + uiText("Chat history may be incomplete here.");
        noctistooltip::showText(event->globalPosition().toPoint(), text, this);
    }

    void leaveEvent(QEvent *) override
    {
        noctistooltip::hideText();
        this->hovered_ = -1;
        this->update();
    }

private:
    QList<int> bars_;
    QList<bool> missing_;
    qint64 from_ = 0;
    int step_ = 1;
    int max_ = 1;
    int hovered_ = -1;
};

template <typename T, typename Count>
QList<std::pair<QString, T>> top(const QHash<QString, T> &all, Count count)
{
    QList<std::pair<QString, T>> list;
    list.reserve(all.size());
    for (auto it = all.cbegin(); it != all.cend(); ++it)
    {
        list.append({it.key(), it.value()});
    }
    std::partial_sort(list.begin(), list.begin() + std::min<qsizetype>(ROWS, list.size()), list.end(), [&](const auto &a, const auto &b) {
        const auto left = count(a.second);
        const auto right = count(b.second);
        return left != right ? left > right : a.first < b.first;
    });
    if (list.size() > ROWS)
    {
        list.resize(ROWS);
    }
    return list;
}

QWidget *section(const QString &title, QWidget *body)
{
    auto *widget = new QWidget;
    auto *layout = new QVBoxLayout(widget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    layout->addWidget(label(title, QStringLiteral("section")));
    layout->addWidget(body);
    return widget;
}

/// Everything the window shows; `waiting` is set when a picture still loads.
QWidget *build(const QString &channelName, bool anonymous, bool &waiting)
{
    ChannelStats::requestCategoryNames(channelName, anonymous);
    const auto data = ChannelStats::get(channelName, anonymous);
    auto *content = new QWidget;
    content->setObjectName(QStringLiteral("content"));
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(18, 14, 18, 18);
    layout->setSpacing(12);

    // the channel and the stream
    {
        auto *head = new QHBoxLayout;
        head->setSpacing(10);
        head->addWidget(label(channelName, QStringLiteral("channel")));
        if (data.live)
        {
            head->addWidget(label(QStringLiteral("●  ") + uiText("LIVE"), QStringLiteral("live")));
        }
        head->addStretch(1);
        layout->addLayout(head);

        QString line;
        const auto now = QDateTime::currentDateTime();
        if (!data.since.isValid())
        {
            line = uiText("This channel is not open, so nothing is counted.");
        }
        else if (data.live)
        {
            line = uiText("The stream started at %1 and has been going for %2")
                       .arg(timeText(data.streamStarted),
                            durationText(data.streamStarted.secsTo(now)));
        }
        else if (data.streamEnded.isValid())
        {
            const auto duration = durationText(data.streamStarted.secsTo(data.streamEnded));
            const auto start = timeText(data.streamStarted);
            const auto end = timeText(data.streamEnded);
            line = data.endWasObserved
                ? uiText("Started at %1 · End detected at %2 · About %3").arg(start, end, duration)
                : uiText("Started at %1 · Last seen live at %2 · At least %3").arg(start, end, duration);
        }
        else
        {
            line = uiText("The channel is offline: counting since %1, when the "
                          "chat was opened")
                       .arg(timeText(data.since));
        }
        if (data.streamStarted.isValid() && data.since > data.streamStarted)
            line += QStringLiteral("\n") + uiText("Statistics start at %1.").arg(timeText(data.since));
        if (data.countLimitReached)
            line += QStringLiteral("\n") + uiText("Counting stopped at the limit of 500,000 events.");
        auto *sub = label(line, QStringLiteral("subtitle"));
        sub->setWordWrap(true);
        layout->addWidget(sub);
        if (!data.since.isValid())
        {
            layout->addStretch(1);
            return content;
        }
    }

    if (data.streamStarted.isValid())
    {
        auto *box = card();
        auto *rows = new QVBoxLayout(box);
        rows->setContentsMargins(12, 8, 12, 8);
        rows->setSpacing(5);
        qint64 covered = 0;
        const auto addCategory = [rows](const QString &name, const QString &time) {
            auto *row = new QHBoxLayout;
            auto *title = label(name, QStringLiteral("subtitle"));
            title->setTextFormat(Qt::PlainText);
            title->setWordWrap(true);
            row->addWidget(title, 1);
            row->addWidget(label(time, QStringLiteral("subtitle")), 0, Qt::AlignTop);
            rows->addLayout(row);
        };
        for (const auto &category : data.categories)
        {
            const auto name = category.name.isEmpty()
                ? uiText("Twitch category %1").arg(category.id)
                : category.name;
            covered += category.seconds;
            addCategory(name, category.seconds < 60 ? uiText("< 1 min") : durationText(category.seconds));
        }
        const auto cutoff = data.live ? QDateTime::currentDateTime() : data.streamEnded;
        const auto missed = cutoff.isValid() ? data.streamStarted.secsTo(cutoff) - covered : 0;
        if (data.categories.isEmpty())
        {
            auto *note = label(uiText("Category history is unavailable."), QStringLiteral("note"));
            note->setWordWrap(true);
            rows->addWidget(note);
        }
        else if (missed >= 60)
        {
            addCategory(uiText("No category observations"), durationText(missed));
        }
        layout->addWidget(section(uiText("Stream categories"), box));
    }

    // the beginning of the stream, read from the public logs
    using History = ChannelStatsData::History;
    if (data.history != History::NotNeeded && data.history != History::Done)
    {
        auto *box = card();
        auto *boxLayout = new QVBoxLayout(box);
        boxLayout->setContentsMargins(14, 10, 14, 12);
        boxLayout->setSpacing(8);
        QString text;
        if (data.history == History::Available)
        {
            auto *load = new QPushButton(uiText("Load earlier statistics from public chat logs"), box);
            QObject::connect(load, &QPushButton::clicked, load, [load, channelName, anonymous] {
                load->setEnabled(false);
                ChannelStats::requestHistory(channelName, anonymous);
            });
            boxLayout->addWidget(load);
        }
        else if (data.history == History::Loading)
        {
            const auto total = std::max<qint64>(
                1, data.since.secsTo(data.historyUntil));
            const auto done = data.since.secsTo(data.historyRead);
            const int percent = int(std::clamp<qint64>(done * 100 / total, 0, 99));
            text = uiText("Checking public chat logs through %1… %2%")
                       .arg(timeText(data.historyUntil))
                       .arg(percent);
            auto *progress = new QProgressBar;
            progress->setRange(0, 100);
            progress->setValue(percent);
            progress->setTextVisible(false);
            progress->setFixedHeight(4);
            auto *note = label(text, QStringLiteral("note"));
            note->setWordWrap(true);
            boxLayout->addWidget(note);
            boxLayout->addWidget(progress);
        }
        else
        {
            text = data.history == History::Partial
                       ? uiText("Some of the stream before %1 is missing from "
                                "the public chat logs, so the numbers may be a "
                                "little low.")
                       : uiText("Public chat history before %1 is unavailable. Showing the messages that could be restored locally.");
            auto *note = label(text.arg(timeText(data.historyUntil)),
                               QStringLiteral("note"));
            note->setWordWrap(true);
            boxLayout->addWidget(note);
        }
        layout->addWidget(box);
    }

    // the numbers
    {
        const auto end = data.live || data.perMinute.isEmpty()
                             ? QDateTime::currentDateTime()
                             : QDateTime::fromSecsSinceEpoch(
                                   (data.perMinute.lastKey() + 1) * 60);
        const auto minutes = std::max<qint64>(1, data.since.secsTo(end) / 60);
        int peak = 0;
        qint64 peakMinute = 0;
        for (auto it = data.perMinute.cbegin(); it != data.perMinute.cend();
             ++it)
        {
            if (it.value() > peak)
            {
                peak = it.value();
                peakMinute = it.key();
            }
        }

        auto *grid = new QGridLayout;
        grid->setSpacing(10);
        grid->addWidget(tile(number(data.messages), uiText("messages")), 0, 0);
        grid->addWidget(tile(number(data.chatters.size()), uiText("chatters")),
                        0, 1);
        grid->addWidget(
            tile(number(data.firstMessages), uiText("new in the chat")), 0,
            2);
        grid->addWidget(
            tile(QLocale().toString(double(data.messages) / double(minutes), 'f',
                                    1),
                 uiText("messages per minute"),
                 peak > 0 ? uiText("peak %1 at %2")
                                .arg(number(peak),
                                     timeText(QDateTime::fromSecsSinceEpoch(
                                         peakMinute * 60)))
                          : QString()),
            1, 0);
        grid->addWidget(tile(number(data.subscriptions),
                             uiText("subscriptions and gifts")),
                        1, 1);
        grid->addWidget(tile(number(data.moderation),
                             uiText("bans, timeouts and deletions")),
                        1, 2);
        for (int column = 0; column < 3; ++column)
        {
            grid->setColumnStretch(column, 1);
        }
        layout->addLayout(grid);
    }

    // activity
    if (!data.perMinute.isEmpty())
    {
        const auto from = data.since.toSecsSinceEpoch() / 60;
        const auto to = data.live ? QDateTime::currentSecsSinceEpoch() / 60
                                  : data.perMinute.lastKey();
        layout->addWidget(section(
            uiText("Activity"),
            new ActivityChart(data.perMinute, data.incompleteMinutes, std::min(from, data.perMinute.firstKey()),
                              std::max(to, data.perMinute.lastKey()))));
    }
    auto *restartNote = label(
        uiText("Statistics may be incomplete after restarting Chatterino Noctis."),
        QStringLiteral("tileNote"));
    restartNote->setWordWrap(true);
    layout->addWidget(restartNote);

    // the most active chatters and the most used emotes
    {
        auto *columns = new QHBoxLayout;
        columns->setSpacing(14);

        auto *chatters = new QWidget;
        auto *chattersLayout = new QVBoxLayout(chatters);
        chattersLayout->setContentsMargins(0, 0, 0, 0);
        chattersLayout->setSpacing(4);
        const auto topChatters =
            top(data.chatters, [](const ChannelStatsData::Chatter &chatter) {
                return chatter.messages;
            });
        int place = 1;
        for (const auto &[login, chatter] : topChatters)
        {
            chattersLayout->addWidget(new RankRow(
                place++, chatter.name,
                readable(chatter.color), chatter.messages,
                double(chatter.messages) /
                    double(topChatters.front().second.messages)));
        }
        if (topChatters.isEmpty())
        {
            chattersLayout->addWidget(
                label(uiText("No messages yet."), QStringLiteral("note")));
        }
        chattersLayout->addStretch(1);

        auto *emotes = new QWidget;
        auto *emotesLayout = new QVBoxLayout(emotes);
        emotesLayout->setContentsMargins(0, 0, 0, 0);
        emotesLayout->setSpacing(4);
        const auto topEmotes =
            top(data.emotes, [](const ChannelStatsData::EmoteUse &use) {
                return use.uses;
            });
        place = 1;
        for (const auto &[name, use] : topEmotes)
        {
            ImagePtr picture;
            if (use.emote)
            {
                picture = use.emote->images.getImage(2.F);
                if (!picture->pixmapOrLoad())
                {
                    waiting = true;
                }
            }
            emotesLayout->addWidget(new RankRow(
                place++, name, QColor(), use.uses,
                double(use.uses) / double(topEmotes.front().second.uses),
                picture));
        }
        if (topEmotes.isEmpty())
        {
            emotesLayout->addWidget(
                label(uiText("No emotes yet."), QStringLiteral("note")));
        }
        emotesLayout->addStretch(1);

        columns->addWidget(section(uiText("Most active chatters"), chatters), 1);
        columns->addWidget(section(uiText("Most used emotes"), emotes), 1);
        layout->addLayout(columns);
    }

    layout->addStretch(1);
    return content;
}

QString styleSheet()
{
    return QStringLiteral(
               "QDialog, QScrollArea, QWidget#content { background: %1; }"
               "QLabel { color: %2; background: transparent; }"
               "QWidget#card { background: %3; border-radius: 8px; }"
               "QLabel#live { color: #db777e; background: transparent; "
               "padding: 1px 5px; }"
               "QLabel#subtitle, QLabel#tileCaption, QLabel#note { color: %4; }"
               "QLabel#tileNote { color: %5; }"
               "QLabel#section { color: %2; }"
               "QProgressBar { background: #2a2935; border: none; "
               "border-radius: 2px; }"
               "QProgressBar::chunk { background: %6; border-radius: 2px; }"
               "QScrollBar:vertical { background: transparent; width: 10px; }"
               "QScrollBar::handle:vertical { background: #34323f; "
               "border-radius: 4px; min-height: 30px; margin: 2px; }"
               "QScrollBar::add-line, QScrollBar::sub-line { height: 0; }"
               "QScrollBar::add-page, QScrollBar::sub-page { background: none; }")
        .arg(background().name(), textColor().name(), cardColor().name(), muted().name(),
             faint().name(), accent().name());
}

}  // namespace

void showStreamStatsDialog(QWidget *parent, const QString &channelName, bool anonymous)
{
    static QHash<QString, QPointer<QDialog>> open;
    const auto key = anonymous ? channelName.toLower() + u":anonymous" : channelName.toLower();
    if (auto existing = open.value(key))
    {
        existing->showNormal();
        existing->raise();
        existing->activateWindow();
        return;
    }

    auto *dialog = new QDialog(parent);
    dialog->setObjectName(QStringLiteral("NoctisStreamStats"));
    open.insert(key, dialog);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(uiText("Chat statistics") + QStringLiteral(" — ") +
                           channelName);
    dialog->setFont(getApp()->getFonts()->getFont(FontStyle::ChatMedium,
        getSettings()->getClampedUiScale()));
    dialog->setStyleSheet(styleSheet());

    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(0, 0, 0, 0);
    const auto *screen = parent ? parent->screen() : dialog->screen();
    auto *scroll = new StatisticsScrollArea(screen);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    layout->addWidget(scroll);

    auto *timer = new QTimer(dialog);
    const auto refresh = [scroll, channelName, anonymous, timer] {
        const auto position = scroll->verticalScrollBar()->value();
        bool waiting = false;
        scroll->setUpdatesEnabled(false);
        delete scroll->takeWidget();
        scroll->setWidget(build(channelName, anonymous, waiting));
        scroll->verticalScrollBar()->setValue(position);
        scroll->setUpdatesEnabled(true);
        // sooner while emote pictures load
        timer->start(waiting ? 1500 : 5000);
    };
    QObject::connect(timer, &QTimer::timeout, dialog, refresh);
    refresh();

    widgets::fitWindowToContent(dialog, screen, scroll->sizeHint());
    dialog->show();
    dialog->raise();
}

}  // namespace chatterino
