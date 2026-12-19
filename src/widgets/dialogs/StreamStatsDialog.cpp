// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/dialogs/StreamStatsDialog.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "messages/AnimationDeadline.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "providers/twitch/ChannelStats.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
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
    explicit RankRow(int place)
        : place_(place)
    {
        this->setObjectName(QStringLiteral("StreamStatsRankRow"));
        this->setFixedHeight(EMOTE_SIZE + 9);
    }

    void setData(const QString &name, const QColor &color, int count,
                 double share, const ImagePtr &picture)
    {
        const bool ready = picture && picture->loaded();
        const bool changed = name != name_ || count != count_ || color != color_ ||
                             share != share_ || picture != picture_ || ready != ready_;
        if (!changed)
            return;
        if (picture_ != picture || ready != ready_)
        {
            gifConnection_ = pajlada::Signals::ScopedConnection{};
            picture_ = picture;
            ready_ = ready;
            if (ready && picture_->animated())
                gifConnection_ = getApp()->getWindows()->gifRepaintRequested.connect([this] {
                    if (isVisible() && !window()->isMinimized() &&
                        this->nextFrame_.advance())
                        update();
                });
        }
        name_ = name;
        color_ = color;
        count_ = count;
        share_ = share;
        setAccessibleName(QStringLiteral("%1 — %2").arg(name, number(count)));
        update();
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
                this->nextFrame_.reset();
                if (this->picture_->animated())
                {
                    this->nextFrame_.include(
                        this->picture_->ticksUntilFrameChange());
                }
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
    int count_ = -1;
    double share_ = 0.;
    bool ready_ = false;
    ImagePtr picture_;
    AnimationDeadline nextFrame_;
    pajlada::Signals::ScopedConnection gifConnection_;
};

/// Messages over time, in bars of 1–60 minutes; pointing at a bar tells its
/// time and count.
class ActivityChart : public QWidget
{
public:
    ActivityChart()
    {
        this->setObjectName(QStringLiteral("StreamStatsActivityChart"));
        this->setMouseTracking(true);
        this->setMinimumHeight(140);
    }

    void setData(const QMap<qint64, int> &perMinute, const QSet<qint64> &incomplete,
                 qint64 fromMinute, qint64 toMinute)
    {
        int stepSize = 1;
        const auto span = std::max<qint64>(1, toMinute - fromMinute + 1);
        for (int step : {1, 2, 5, 10, 15, 30, 60})
        {
            stepSize = step;
            if (span / step <= 90)
            {
                break;
            }
        }
        const auto first = fromMinute - fromMinute % stepSize;
        const auto count = (toMinute - first) / stepSize + 1;
        QList<int> totals(std::max<qint64>(1, count), 0);
        QList<bool> missing(totals.size(), false);
        for (auto minute : incomplete)
        {
            const auto index = (minute - first) / stepSize;
            if (minute >= first && index < missing.size())
                missing[index] = true;
        }
        for (auto it = perMinute.cbegin(); it != perMinute.cend(); ++it)
        {
            const auto index = (it.key() - first) / stepSize;
            if (it.key() >= first && index < totals.size())
                totals[index] += it.value();
        }
        if (first == from_ && stepSize == step_ && totals == bars_ && missing == missing_)
            return;
        this->from_ = first;
        this->step_ = stepSize;
        this->bars_ = std::move(totals);
        this->missing_ = std::move(missing);
        this->max_ = std::max(1, *std::max_element(bars_.cbegin(), bars_.cend()));
        if (this->hovered_ >= 0)
            this->updateHover(this->mapToGlobal(this->hoverPoint_));
        this->update();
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
        this->hoverPoint_ = event->position().toPoint();
        this->updateHover(event->globalPosition().toPoint());
    }

    void updateHover(const QPoint &global)
    {
        const auto area = this->plot();
        const auto width = area.width() / double(this->bars_.size());
        const auto index = qsizetype(
            std::floor((this->hoverPoint_.x() - area.left()) / width));
        const auto hovered = area.contains(this->hoverPoint_) &&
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
        noctistooltip::showText(global, text, this);
    }

    void leaveEvent(QEvent *) override
    {
        noctistooltip::hideText();
        this->hovered_ = -1;
        this->update();
    }

private:
    QList<int> bars_{0};
    QList<bool> missing_{false};
    qint64 from_ = 0;
    int step_ = 1;
    int max_ = 1;
    int hovered_ = -1;
    QPoint hoverPoint_;
};

template <typename T, typename Count>
QStringList top(const QHash<QString, T> &all, Count count)
{
    using Entry = std::pair<int, QString>;
    const auto better = [](const Entry &a, const Entry &b) {
        return a.first != b.first ? a.first > b.first : a.second < b.second;
    };
    std::vector<Entry> leaders;
    leaders.reserve(ROWS);
    for (auto it = all.cbegin(); it != all.cend(); ++it)
    {
        Entry row{count(it.value()), it.key()};
        if (leaders.size() == ROWS)
        {
            if (!better(row, leaders.front()))
                continue;
            std::pop_heap(leaders.begin(), leaders.end(), better);
            leaders.pop_back();
        }
        leaders.push_back(std::move(row));
        std::push_heap(leaders.begin(), leaders.end(), better);
    }
    std::sort_heap(leaders.begin(), leaders.end(), better);
    QStringList names;
    for (auto &row : leaders)
        names.append(std::move(row.second));
    return names;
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

class Ranking final : public QWidget
{
public:
    explicit Ranking(const QString &emptyText)
        : rows_(new QVBoxLayout(this))
        , empty_(label(emptyText, QStringLiteral("note")))
    {
        rows_->setContentsMargins(0, 0, 0, 0);
        rows_->setSpacing(4);
        rows_->addWidget(empty_);
        rows_->addStretch(1);
    }

    RankRow *row(int i)
    {
        if (i == entries_.size())
        {
            auto *entry = new RankRow(i + 1);
            entries_.append(entry);
            rows_->insertWidget(i, entry);
        }
        return entries_.at(i);
    }

    void setCount(int count)
    {
        empty_->setVisible(count == 0);
        for (int i = 0; i < entries_.size(); ++i)
            entries_[i]->setVisible(i < count);
    }

private:
    QVBoxLayout *rows_;
    QLabel *empty_;
    QList<RankRow *> entries_;
};

class StreamStatsContent final : public QWidget
{
public:
    StreamStatsContent(const QString &channel, bool anonymous)
        : channel_(channel)
        , anonymous_(anonymous)
    {
        setObjectName(QStringLiteral("content"));
        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(18, 14, 18, 18);
        root->setSpacing(12);
        auto *head = new QHBoxLayout;
        head->setSpacing(10);
        head->addWidget(label(channel, "channel"));
        live_ = label(QStringLiteral("●  ") + uiText("LIVE"), "live");
        head->addWidget(live_);
        head->addStretch();
        root->addLayout(head);
        subtitle_ = label({}, "subtitle");
        subtitle_->setWordWrap(true);
        root->addWidget(subtitle_);

        body_ = new QWidget;
        auto *layout = new QVBoxLayout(body_);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(12);
        root->addWidget(body_);
        root->addStretch();

        auto *categories = card();
        categoryRows_ = new QGridLayout(categories);
        categoryRows_->setContentsMargins(12, 8, 12, 8);
        categoryRows_->setVerticalSpacing(5);
        categoryRows_->setColumnStretch(0, 1);
        categoryEmpty_ = label(uiText("Category history is unavailable."), "note");
        categoryEmpty_->setWordWrap(true);
        categoryRows_->addWidget(categoryEmpty_, 0, 0, 1, 2);
        categorySection_ = section(uiText("Stream categories"), categories);
        layout->addWidget(categorySection_);

        history_ = card();
        auto *historyLayout = new QVBoxLayout(history_);
        historyLayout->setContentsMargins(14, 10, 14, 12);
        historyLayout->setSpacing(8);
        load_ = new QPushButton(uiText("Load earlier statistics from public chat logs"));
        connect(load_, &QPushButton::clicked, this, [this] {
            load_->setEnabled(false);
            ChannelStats::requestHistory(channel_, anonymous_);
        });
        historyNote_ = label({}, "note");
        historyNote_->setWordWrap(true);
        progress_ = new QProgressBar;
        progress_->setRange(0, 100);
        progress_->setTextVisible(false);
        progress_->setFixedHeight(4);
        historyLayout->addWidget(load_);
        historyLayout->addWidget(historyNote_);
        historyLayout->addWidget(progress_);
        layout->addWidget(history_);

        auto *grid = new QGridLayout;
        grid->setSpacing(10);
        const QStringList captions{uiText("messages"), uiText("chatters"), uiText("new in the chat"),
            uiText("messages per minute"), uiText("subscriptions and gifts"), uiText("bans, timeouts and deletions")};
        for (int i = 0; i < captions.size(); ++i)
        {
            auto *box = tile({}, captions[i], i == 3 ? QStringLiteral(" ") : QString{});
            values_.push_back(box->findChild<QLabel *>("tileValue"));
            if (i == 3)
                peak_ = box->findChild<QLabel *>("tileNote");
            grid->addWidget(box, i / 3, i % 3);
            grid->setColumnStretch(i % 3, 1);
        }
        layout->addLayout(grid);
        chart_ = new ActivityChart;
        chartSection_ = section(uiText("Activity"), chart_);
        layout->addWidget(chartSection_);
        auto *note = label(uiText("Statistics may be incomplete after restarting Chatterino Noctis."), "tileNote");
        note->setWordWrap(true);
        layout->addWidget(note);

        auto *columns = new QHBoxLayout;
        columns->setSpacing(14);
        chatters_ = new Ranking(uiText("No messages yet."));
        emotes_ = new Ranking(uiText("No emotes yet."));
        columns->addWidget(section(uiText("Most active chatters"), chatters_), 1);
        columns->addWidget(section(uiText("Most used emotes"), emotes_), 1);
        layout->addLayout(columns);
    }

    bool refresh()
    {
        ChannelStats::requestCategoryNames(channel_, anonymous_);
        const auto data = ChannelStats::get(channel_, anonymous_);
        const auto now = QDateTime::currentDateTime();
        live_->setVisible(data.live);
        setSubtitle(data, now);
        body_->setVisible(data.since.isValid());
        if (!data.since.isValid())
        {
            rankedMessages_ = -1;
            return false;
        }
        setCategories(data);
        setHistory(data);
        const auto end = data.live || data.perMinute.isEmpty() ? now :
            QDateTime::fromSecsSinceEpoch((data.perMinute.lastKey() + 1) * 60);
        const auto minutes = std::max<qint64>(1, data.since.secsTo(end) / 60);
        const QStringList values{number(data.messages), number(data.chatters.size()), number(data.firstMessages),
            QLocale().toString(double(data.messages) / double(minutes), 'f', 1),
            number(data.subscriptions), number(data.moderation)};
        for (int i = 0; i < values.size(); ++i)
            values_[i]->setText(values[i]);

        chartSection_->setVisible(!data.perMinute.isEmpty());
        if (!data.perMinute.isEmpty())
        {
            int peak = 0;
            qint64 peakMinute = 0;
            for (auto it = data.perMinute.cbegin(); it != data.perMinute.cend(); ++it)
            {
                if (it.value() > peak)
                {
                    peak = it.value();
                    peakMinute = it.key();
                }
            }
            peak_->setText(uiText("peak %1 at %2").arg(number(peak),
                timeText(QDateTime::fromSecsSinceEpoch(peakMinute * 60))));
            const auto from = std::min(data.since.toSecsSinceEpoch() / 60, data.perMinute.firstKey());
            const auto to = data.live ? now.toSecsSinceEpoch() / 60 : data.perMinute.lastKey();
            chart_->setData(data.perMinute, data.incompleteMinutes, from, std::max(to, data.perMinute.lastKey()));
        }
        peak_->setVisible(!data.perMinute.isEmpty());
        return setRankings(data);
    }

private:
    void setSubtitle(const ChannelStatsData &data, const QDateTime &now)
    {
        QString line;
        if (!data.since.isValid())
            line = uiText("This channel is not open, so nothing is counted.");
        else if (data.live)
            line = uiText("The stream started at %1 and has been going for %2")
                .arg(timeText(data.streamStarted), durationText(data.streamStarted.secsTo(now)));
        else if (data.streamEnded.isValid())
        {
            const auto format = data.endWasObserved
                ? uiText("Started at %1 · End detected at %2 · About %3")
                : uiText("Started at %1 · Last seen live at %2 · At least %3");
            line = format.arg(timeText(data.streamStarted), timeText(data.streamEnded),
                              durationText(data.streamStarted.secsTo(data.streamEnded)));
        }
        else
            line = uiText("The channel is offline: counting since %1, when the chat was opened").arg(timeText(data.since));
        if (data.streamStarted.isValid() && data.since > data.streamStarted)
            line += QStringLiteral("\n") + uiText("Statistics start at %1.").arg(timeText(data.since));
        if (data.countLimitReached)
            line += QStringLiteral("\n") + uiText("Counting stopped at the limit of 500,000 events.");
        subtitle_->setText(line);
    }

    void setCategories(const ChannelStatsData &data)
    {
        categorySection_->setVisible(data.streamStarted.isValid());
        if (!data.streamStarted.isValid())
            return;
        categoryEmpty_->setVisible(data.categories.isEmpty());
        for (int i = 0; i < data.categories.size(); ++i)
        {
            if (i == categoryLabels_.size())
            {
                auto *name = label({}, "subtitle");
                name->setTextFormat(Qt::PlainText);
                name->setWordWrap(true);
                auto *time = label({}, "subtitle");
                categoryRows_->addWidget(name, i + 1, 0);
                categoryRows_->addWidget(time, i + 1, 1, Qt::AlignTop);
                categoryLabels_.emplaceBack(name, time);
            }
            const auto &c = data.categories[i];
            categoryLabels_[i].first->setText(c.name.isEmpty() ? uiText("Twitch category %1").arg(c.id) : c.name);
            categoryLabels_[i].second->setText(c.seconds < 60 ? uiText("< 1 min") : durationText(c.seconds));
        }
        for (int i = 0; i < categoryLabels_.size(); ++i)
        {
            categoryLabels_[i].first->setVisible(i < data.categories.size());
            categoryLabels_[i].second->setVisible(i < data.categories.size());
        }
    }

    void setHistory(const ChannelStatsData &data)
    {
        using History = ChannelStatsData::History;
        history_->setVisible(data.history != History::NotNeeded && data.history != History::Done);
        load_->setVisible(data.history == History::Available);
        load_->setEnabled(data.history == History::Available);
        progress_->setVisible(data.history == History::Loading);
        historyNote_->setVisible(data.history != History::Available);
        if (data.history == History::Loading)
        {
            const auto total = std::max<qint64>(1, data.since.secsTo(data.historyUntil));
            const int percent = int(std::clamp<qint64>(data.since.secsTo(data.historyRead) * 100 / total, 0, 99));
            historyNote_->setText(uiText("Checking public chat logs through %1… %2%").arg(timeText(data.historyUntil)).arg(percent));
            progress_->setValue(percent);
        }
        else if (data.history == History::Partial || data.history == History::Unavailable)
        {
            const auto text = data.history == History::Partial
                ? uiText("Some of the stream before %1 is missing from the public chat logs, so the numbers may be a little low.")
                : uiText("Public chat history before %1 is unavailable. Showing the messages that could be restored locally.");
            historyNote_->setText(text.arg(timeText(data.historyUntil)));
        }
    }

    bool setRankings(const ChannelStatsData &data)
    {
        if (rankedMessages_ != data.messages || rankedStream_ != data.streamId || rankedStart_ != data.since)
        {
            rankedMessages_ = data.messages;
            rankedStream_ = data.streamId;
            rankedStart_ = data.since;
            chatterKeys_ = top(data.chatters, [](const auto &chatter) { return chatter.messages; });
            emoteKeys_ = top(data.emotes, [](const auto &emote) { return emote.uses; });
        }
        chatters_->setCount(chatterKeys_.size());
        for (int i = 0; i < chatterKeys_.size(); ++i)
        {
            const auto chatter = data.chatters.value(chatterKeys_[i]);
            chatters_->row(i)->setData(chatter.name, readable(chatter.color), chatter.messages,
                double(chatter.messages) / std::max(1, data.chatters.value(chatterKeys_.front()).messages), {});
        }
        emotes_->setCount(emoteKeys_.size());
        bool waiting = false;
        for (int i = 0; i < emoteKeys_.size(); ++i)
        {
            const auto use = data.emotes.value(emoteKeys_[i]);
            const auto image = use.emote ? use.emote->images.getImage(2.F) : ImagePtr{};
            if (image && !image->pixmapOrLoad() && !image->isEmpty())
                waiting = true;
            emotes_->row(i)->setData(emoteKeys_[i], {}, use.uses,
                double(use.uses) / std::max(1, data.emotes.value(emoteKeys_.front()).uses), image);
        }
        return waiting;
    }

    QString channel_;
    bool anonymous_;
    QWidget *body_;
    QLabel *subtitle_;
    QLabel *live_;
    QWidget *categorySection_;
    QGridLayout *categoryRows_;
    QList<std::pair<QLabel *, QLabel *>> categoryLabels_;
    QLabel *categoryEmpty_;
    QWidget *history_;
    QLabel *historyNote_;
    QProgressBar *progress_;
    QPushButton *load_;
    QList<QLabel *> values_;
    QLabel *peak_;
    ActivityChart *chart_;
    QWidget *chartSection_;
    Ranking *chatters_;
    Ranking *emotes_;
    int rankedMessages_ = -1;
    QString rankedStream_;
    QDateTime rankedStart_;
    QStringList chatterKeys_;
    QStringList emoteKeys_;
};

class StreamStatsWindow final : public QDialog
{
public:
    explicit StreamStatsWindow(QWidget *parent)
        : QDialog(parent)
        , timer(this)
    {
        timer.setInterval(5000);
    }

    QTimer timer;

protected:
    void showEvent(QShowEvent *event) override
    {
        QDialog::showEvent(event);
        if (!isMinimized())
            resume();
    }

    void hideEvent(QHideEvent *event) override
    {
        timer.stop();
        QDialog::hideEvent(event);
    }

    void changeEvent(QEvent *event) override
    {
        QDialog::changeEvent(event);
        if (event->type() != QEvent::WindowStateChange)
            return;
        if (isMinimized())
            timer.stop();
        else if (isVisible())
            resume();
    }

private:
    void resume()
    {
        if (timer.isActive())
            return;
        timer.start();
        // The first snapshot is needed before fitting the opening geometry.
        // On later shows, catch up immediately after the window becomes visible.
        if (std::exchange(shown_, true))
            QTimer::singleShot(0, this, [this] {
                if (isVisible() && !isMinimized())
                    QMetaObject::invokeMethod(&timer, "timeout", Qt::DirectConnection);
            });
    }
    bool shown_ = false;
};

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

    auto *dialog = new StreamStatsWindow(parent);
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

    auto *content = new StreamStatsContent(channelName, anonymous);
    scroll->setWidget(content);
    const auto refresh = [dialog, content] {
        dialog->timer.setInterval(content->refresh() ? 1500 : 5000);
    };
    QObject::connect(&dialog->timer, &QTimer::timeout, dialog, refresh);
    refresh();

    widgets::fitWindowToContent(dialog, screen, scroll->sizeHint());
    dialog->show();
    dialog->raise();
}

}  // namespace chatterino
