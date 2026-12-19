// SPDX-License-Identifier: MIT
#include "widgets/dialogs/UsercardInventory.hpp"

#include "Application.hpp"
#include "widgets/dialogs/UsercardEquip.hpp"
#include "providers/seventv/SeventvPaints.hpp"

#include <QSet>
#include "common/network/DirectFirstPolicy.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/UiLanguage.hpp"
#include "messages/Image.hpp"
#include "providers/seventv/paints/LinearGradientPaint.hpp"
#include "providers/seventv/paints/RadialGradientPaint.hpp"
#include "providers/seventv/paints/UrlPaint.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "widgets/helper/NoctisTooltip.hpp"
#include "widgets/TooltipWidget.hpp"

#include <QAbstractButton>
#include <QCache>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <vector>

namespace chatterino {

namespace {
constexpr int columnFadeMs = 145;
}

InventoryColumnFade::InventoryColumnFade(QWidget *canvas)
{
    clock_.start();
    tick_.setTimerType(Qt::PreciseTimer);
    tick_.setInterval(12);
    QObject::connect(&tick_, &QTimer::timeout, canvas, [this, canvas] {
        now_ = clock_.elapsed();
        std::erase_if(bands_, [this](const Band &band) {
            return now_ - band.start >= columnFadeMs;
        });
        if (bands_.empty() || !canvas->isVisible())
        {
            tick_.stop();
            bands_.clear();
        }
        canvas->update(canvas->visibleRegion());
    });
}

void InventoryColumnFade::observe(int columns, int first, int end)
{
    if (columns < columns_)
    {
        tick_.stop();
        bands_.clear();
    }
    else if (columns > columns_ && columns_ > 0 && end_ > first_)
    {
        now_ = clock_.elapsed();
        if (first < first_)
            bands_.push_back({first, first_, now_});
        if (end > end_)
            bands_.push_back({end_, end, now_});
        if (!bands_.empty() && !tick_.isActive())
            tick_.start();
    }
    columns_ = columns;
    first_ = first;
    end_ = end;
}

qreal InventoryColumnFade::opacity(int index) const
{
    for (const auto &band : bands_)
    {
        if (index >= band.first && index < band.end)
        {
            const auto t = std::min(1.0, double(now_ - band.start) / columnFadeMs);
            return t * t * (3 - 2 * t);
        }
    }
    return 1;
}

InventoryScroll::InventoryScroll(QWidget *parent)
    : QScrollArea(parent)
{
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this](int value) {
                auto *bar = verticalScrollBar();
                if (value > 0 && value < bar->maximum())
                {
                    const int aligned = (value + row_ / 2) / row_ * row_;
                    if (aligned != value)
                        bar->setValue(aligned);
                }
            });
}

void InventoryScroll::setRowHeight(int row)
{
    row_ = std::max(1, row);
    verticalScrollBar()->setSingleStep(row_);
}

qreal InventoryScroll::rowExposure(const QWidget *grid, int top, int stride,
                                   int pinned)
{
    // At the end of the list a growing viewport exposes rows from the top.
    // Use the physical viewport, not the dirty rectangle of a paint event.
    const int y = top + grid->y();
    const int visible = std::min(y + stride, grid->parentWidget()->height()) -
                        std::max(y, pinned);
    const auto t = std::clamp(qreal(visible) / stride, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

void InventoryScroll::wheelEvent(QWheelEvent *event)
{
    if (!event->pixelDelta().y())
    {
        QScrollArea::wheelEvent(event);
        return;
    }
    // Preserve fractional trackpad movements while aligning the viewport.
    if (event->phase() == Qt::ScrollBegin)
        remainder_ = 0;
    remainder_ += event->pixelDelta().y();
    const int rows = remainder_ / row_;
    remainder_ %= row_;
    if (rows != 0)
    {
        auto *bar = verticalScrollBar();
        bar->setValue(bar->value() - rows * row_);
    }
    event->accept();
}

namespace {

enum Page { Twitch, Badges, Paints, Collapse };
enum class Status { Idle, Loading, Ready, NoProfile, Failed };
QString localized(const char *ru, const char *en)
{
    return QString::fromUtf8(activeUiLanguage() == u"ru" ? ru : en);
}

const auto inventoryQuery = QStringLiteral(R"gql(
query NoctisInventory($uid: String!) {
  users {
    userByConnection(platform: TWITCH, platformId: $uid) {
      id
      style { activePaintId activeBadgeId }
      inventory(includeInaccessible: true) {
        badges { accessible to { badgeId badge { name images { url width height } } } }
        paints {
          accessible
          to {
            paintId
            paint {
              name
              data {
                layers {
                  opacity
                  ty {
                    __typename
                    ... on PaintLayerTypeLinearGradient { angle repeating stops { at color { hex } } }
                    ... on PaintLayerTypeRadialGradient { repeating stops { at color { hex } } }
                    ... on PaintLayerTypeImage { images { url width height } }
                    ... on PaintLayerTypeSingleColor { color { hex } }
                  }
                }
                shadows { offsetX offsetY blur color { hex } }
              }
            }
          }
        }
      }
    }
  }
}
)gql");

struct Snapshot {
    QJsonObject profile;
    QElapsedTimer age;
};

// GUI thread only. Keep metadata briefly, never retain the entire set of
// images, rendered names or live animation objects after the card closes.
QCache<QString, Snapshot> snapshots(32);
QSet<UsercardInventory *> inventories;

QColor colorOf(const QJsonObject &obj)
{
    QString hex = obj.value("color").toObject().value("hex").toString();
    // 7TV sends RRGGBBAA, QColor expects AARRGGBB.
    if (hex.size() == 9)
        hex = "#" + hex.right(2) + hex.mid(1, 6);
    return QColor(hex);
}

struct Layer {
    std::shared_ptr<Paint> paint;
    ImagePtr texture;
    qreal opacity;
};

using ImageSource = std::function<ImagePtr(const QJsonArray &, bool)>;
std::pair<QString, QSize> bestImageFile(const QJsonArray &images, bool badge)
{
    QString selected;
    QSize size;
    int best = 0;
    for (const auto &value : images)
    {
        const auto info = value.toObject();
        const QUrl url(info.value("url").toString());
        if (url.scheme() != "https" || !url.userInfo().isEmpty() ||
            url.port(443) != 443 ||
            (url.host() != "cdn.7tv.app" && url.host() != "cdn.7tv.io"))
            continue;
        QSize candidate(info.value("width").toInt(),
                        info.value("height").toInt());
        if (candidate.isEmpty() || candidate.width() > 4096 ||
            candidate.height() > 4096)
            continue;
        // v4 usually lists the still thumbnail before the animated file
        // at the exact same size. Prefer the moving WebP/GIF regardless of
        // ordering. A smaller animation also avoids the frame memory limit.
        const auto file = url.fileName().toLower();
        const bool webp = file.endsWith(".webp");
        const bool gif = file.endsWith(".gif");
        if (!webp && !gif && !file.endsWith(".png"))
            continue;
        const bool still = file.contains("_static.") || file.endsWith(".png");
        const int target = badge ? 72 : 256;
        int score = (still ? 10000 : 40000) + (webp ? 10000 : 0) +
                    (candidate.width() >= target ? 8192 - candidate.width()
                                                 : candidate.width());
        if (score > best)
        {
            best = score;
            selected = url.toString();
            size = candidate;
        }
    }
    return {selected, size};
}

ImagePtr bestImage(const QJsonArray &images, bool badge)
{
    const auto [selected, size] = bestImageFile(images, badge);
    if (selected.isEmpty())
        return {};
    return Image::fromUrl(Url{selected}, badge ? 18.0 / size.width() : 1.,
                          size);
}

struct Item {
    QString id;
    QString name;
    bool active;
    bool locked;
    QJsonObject metadata;
    ImagePtr icon;
    std::vector<Layer> layers;
    bool prepared = false;

    void prepare(bool badge, const ImageSource &image)
    {
        if (this->prepared)
            return;
        this->prepared = true;
        if (badge)
        {
            this->icon = image(this->metadata.value("images").toArray(), true);
            return;
        }
        const auto data = this->metadata.value("data").toObject();
        std::vector<PaintDropShadow> shadows;
        for (const auto &value : data.value("shadows").toArray())
        {
            const auto o = value.toObject();
            const auto color = colorOf(o);
            if (color.isValid())
                shadows.emplace_back(
                    o.value("offsetX").toDouble(),
                    o.value("offsetY").toDouble(),
                    std::clamp(o.value("blur").toDouble(), 0., 32.), color);
        }
        for (const auto &value : data.value("layers").toArray())
        {
            const auto layer = value.toObject();
            const auto ty = layer.value("ty").toObject();
            const auto kind = ty.value("__typename").toString();
            const auto repeat = ty.value("repeating").toBool();
            Layer part{
                {}, {}, std::clamp(layer.value("opacity").toDouble(1), 0., 1.)};
            if (kind == "PaintLayerTypeImage")
            {
                part.texture = image(ty.value("images").toArray(), false);
                if (part.texture)
                    part.paint = std::make_shared<UrlPaint>(
                        name, id, part.texture, shadows);
            }
            else
            {
                QGradientStops stops;
                if (kind == "PaintLayerTypeSingleColor" &&
                    colorOf(ty).isValid())
                    stops = {{0., colorOf(ty)}, {1., colorOf(ty)}};
                for (const auto &v : ty.value("stops").toArray())
                {
                    const auto stop = v.toObject();
                    if (const auto color = colorOf(stop); color.isValid())
                        stops.append({stop.value("at").toDouble(), color});
                }
                if (stops.isEmpty())
                    continue;
                if (kind == "PaintLayerTypeRadialGradient")
                    part.paint = std::make_shared<RadialGradientPaint>(
                        name, id, stops, repeat, shadows);
                else
                    part.paint = std::make_shared<LinearGradientPaint>(
                        name, id, std::nullopt, stops, repeat,
                        ty.value("angle").toDouble(), shadows);
            }
            if (part.paint)
            {
                layers.push_back(std::move(part));
                shadows.clear();
            }
        }
    }
};

std::vector<Item> itemsFor(const QJsonObject &profile, bool badges)
{
    const auto active = profile.value("style")
                            .toObject()
                            .value(badges ? "activeBadgeId" : "activePaintId")
                            .toString();
    const auto entries = profile.value("inventory")
                             .toObject()
                             .value(badges ? "badges" : "paints")
                             .toArray();
    std::vector<Item> result;
    QHash<QString, size_t> byId;
    static const QRegularExpression safeId("^[a-zA-Z0-9_-]{1,64}$");
    for (const auto &entry : entries)
    {
        const auto row = entry.toObject();
        const auto to = row.value("to").toObject();
        const auto id = to.value(badges ? "badgeId" : "paintId").toString();
        if (!safeId.match(id).hasMatch())
            continue;
        const auto obj = to.value(badges ? "badge" : "paint").toObject();
        const auto locked = !row.value("accessible").toBool();
        if (const auto it = byId.constFind(id); it != byId.cend())
        {
            auto &item = result.at(*it);
            item.locked &= locked;
            if (item.metadata.isEmpty())
                item.metadata = obj;
            continue;
        }
        byId.insert(id, result.size());
        result.push_back({id, {}, id == active, locked, obj, {}, {}, false});
    }
    for (auto &item : result)
        item.name = item.metadata.value("name").toString(
            localized("Без названия", "Unnamed"));
    std::stable_sort(
        result.begin(), result.end(), [](const Item &a, const Item &b) {
            if (a.active != b.active)
                return a.active;
            if (a.locked != b.locked)
                return !a.locked;
            return QString::compare(a.name, b.name, Qt::CaseInsensitive) < 0;
        });
    return result;
}

QColor tone(const char *dark, const char *light)
{
    return QColor(getTheme()->isLightTheme() ? light : dark);
}
QFont labelFont(const QWidget *widget, int pixels, bool bold = false)
{
    auto font = widget->font();
    font.setPixelSize(std::max(1, pixels));
    font.setWeight(bold ? QFont::Bold : QFont::DemiBold);
    return font;
}

class Tab final : public QAbstractButton
{
public:
    Tab(QWidget *parent, int page)
        : QAbstractButton(parent)
        , page_(page)
    {
        setCursor(Qt::PointingHandCursor);
        setObjectName(QStringLiteral("InventoryTab%1").arg(page));
        setFocusPolicy(Qt::StrongFocus);
    }

    bool selected = false;
    QString count;
    QString notice;
    float scale = 1;

protected:
    void enterEvent(QEnterEvent *) override
    {
        update();
    }
    void leaveEvent(QEvent *) override
    {
        update();
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto area = QRectF(rect()).adjusted(1, 1, -1, -1);
        p.setPen(hasFocus() ? QPen(tone("#baa6ec", "#695095"))
                            : QPen(Qt::NoPen));
        if (selected || underMouse() || hasFocus())
        {
            p.setBrush(selected ? tone("#3a304f", "#e0d6f6")
                                : tone("#292733", "#ece9f4"));
            const auto background = area.adjusted(2 * scale, 0, -2 * scale, 0);
            p.drawRoundedRect(background, 5 * scale, 5 * scale);
        }
        const auto ink = selected || underMouse() ? tone("#f2eaff", "#342254")
                                                  : tone("#c0bccf", "#544d68");
        if (page_ == Collapse)
        {
            auto c = area.center();
            p.setPen(QPen(ink, 1.5 * scale, Qt::SolidLine, Qt::RoundCap,
                          Qt::RoundJoin));
            p.drawPolyline(QPolygonF{c + QPointF(-4, 2) * scale,
                                     c - QPointF(0, 2) * scale,
                                     c + QPointF(4, 2) * scale});
            return;
        }
        if (!notice.isEmpty())
        {
            const auto font = labelFont(this, qRound(12 * scale));
            p.setFont(font);
            p.setPen(ink);
            p.drawText(rect(), Qt::AlignCenter, QFontMetrics(font).elidedText(
                notice, Qt::ElideRight, std::max(0, width() - qRound(8 * scale))));
            return;
        }
        int size = qRound(12 * scale);
        QFont label;
        int labelWidth;
        int countWidth;
        int brandWidth;
        const int gap = qRound(4 * scale);
        do
        {
            label = labelFont(this, size);
            labelWidth = QFontMetrics(label).horizontalAdvance(text());
            countWidth = QFontMetrics(labelFont(this, size - 1))
                             .horizontalAdvance(count);
            brandWidth =
                page_ == Twitch
                    ? 0
                    : QFontMetrics(labelFont(this, size - 2, true))
                              .horizontalAdvance(QStringLiteral("7TV")) +
                          gap;
            if (brandWidth + labelWidth + countWidth + 2 * gap <= width() ||
                size <= qRound(10 * scale))
                break;
            --size;
        } while (true);
        labelWidth =
            std::min(labelWidth,
                     std::max(0, width() - brandWidth - countWidth - 2 * gap));
        const int x =
            (width() - labelWidth - countWidth - gap + brandWidth) / 2;
        if (brandWidth)
        {
            p.setFont(labelFont(this, size - 2, true));
            p.setPen(tone("#67dbca", "#137363"));
            p.drawText(QRect(x - brandWidth, 0, brandWidth - gap, height()),
                       Qt::AlignCenter, QStringLiteral("7TV"));
        }
        p.setFont(label);
        p.setPen(ink);
        p.drawText(
            QRect(x, 0, labelWidth, height()), Qt::AlignCenter,
            QFontMetrics(label).elidedText(text(), Qt::ElideRight, labelWidth));
        p.setPen(selected ? tone("#cbb1ff", "#6343a0")
                          : tone("#a29bb4", "#655b78"));
        p.setFont(labelFont(this, size - 1));
        p.drawText(QRect(x + labelWidth + gap, 0, countWidth, height()),
                   Qt::AlignCenter, count);
    }

private:
    int page_;
};

class Collection final : public QWidget
{
public:
    explicit Collection(QWidget *parent)
        : QWidget(parent)
    {
        setMouseTracking(true);
        setObjectName("SevenTVCollection");
        connections_.managedConnect(getApp()->getWindows()->layoutRequested,
                                    [this](Channel *) {
                                        if (isVisible() && awaitingImages_)
                                            update();
                                    });
        connections_.managedConnect(
            getApp()->getWindows()->gifRepaintRequested, [this] {
                if (isVisible() && !animated_.isEmpty() &&
                    (!lastFrame_.isValid() || lastFrame_.elapsed() >= 30))
                {
                    lastFrame_.start();
                    update(animated_);
                }
            });
    }
    ~Collection() override
    {
        delete preview_.data();
    }

    std::array<std::vector<Item>, 2> items;
    QString nick;
    int gridWidth = 0;
    int page = Twitch;
    float scale = 1;
    Status status = Status::Idle;
    ImageSource source = bestImage;
    std::function<void()> retry;
    std::function<void(int)> choose;
    std::function<bool()> editable;

    int px(int n) const
    {
        return qRound(n * scale);
    }
    int stride() const
    {
        return page == Badges ? px(47) : px(36);
    }
    int columns() const
    {
        return page == Badges ? std::max(1, gridWidth / stride()) : 1;
    }
    int count() const
    {
        return page == Twitch ? 0 : int(items[page - 1].size());
    }

    void resetHover()
    {
        if (preview_)
            preview_->hide();
        if (hovered_ >= 0)
        {
            noctistooltip::hideText();
            hovered_ = -1;
            update();
        }
        pressed_ = -1;
    }

    void fit()
    {
        const int rows = (count() + columns() - 1) / columns();
        setFixedHeight(rows ? rows * stride() : px(64));
        setCursor(status == Status::Failed ? Qt::PointingHandCursor
                                                      : Qt::ArrowCursor);
    }

protected:
    void resizeEvent(QResizeEvent *) override
    {
        fit();
    }
    void leaveEvent(QEvent *) override
    {
        resetHover();
    }
    void hideEvent(QHideEvent *) override
    {
        columnsFade_.observe(0, 0, 0);
        resetHover();
    }
    void moveEvent(QMoveEvent *) override
    {
        resetHover();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        const auto index = hit(event->pos());
        if (index < 0)
        {
            setCursor(status == Status::Failed ? Qt::PointingHandCursor : Qt::ArrowCursor);
            resetHover();
            return;
        }
        const bool changed = hovered_ != index;
        hovered_ = index;
        if (changed)
            update();
        auto &item = items[page - 1][index];
        if (changed)
            setCursor((item.active || !item.locked) && editable()
                          ? Qt::PointingHandCursor : Qt::ArrowCursor);
        const auto cursor = event->globalPosition().toPoint();
        const auto caption =
            item.name.toHtmlEscaped() +
            (item.locked   ? localized(" · Недоступно", " · Unavailable")
             : item.active ? localized(" · Выбрано", " · Equipped")
                           : QString());
        if (page == Badges && item.icon)
        {
            if (!preview_)
            {
                auto *owner = dynamic_cast<BaseWidget *>(window());
                if (!owner)
                    return;
                preview_ = new TooltipWidget(owner);
                preview_->setAttribute(
                    Qt::WA_DontShowOnScreen,
                    owner->testAttribute(Qt::WA_DontShowOnScreen));
                preview_->setObjectName("SevenTVBadgePreview");
            }
            if (changed || !preview_->isVisible())
                preview_->setOne(
                    TooltipEntry::scaled(item.icon, caption, 1.25F));
            preview_->showNearCursor(cursor);
            return;
        }
        if (preview_)
            preview_->hide();
        if (item.locked || item.active || page == Badges ||
            QFontMetrics(labelFont(this, px(13))).horizontalAdvance(item.name) >
                titleWidth())
            noctistooltip::showText(cursor, caption, this, cell(index));
        else if (changed)
            noctistooltip::hideText();
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton)
            pressed_ = hit(e->pos());
    }

    void mouseReleaseEvent(QMouseEvent *e) override
    {
        const int index = std::exchange(pressed_, -1);
        if (e->button() != Qt::LeftButton || !rect().contains(e->pos()))
            return;
        if (status == Status::Failed)
        {
            retry();
            return;
        }
        if (index >= 0 && hit(e->pos()) == index)
        {
            resetHover();
            choose(index);
        }
    }

    void mouseDoubleClickEvent(QMouseEvent *e) override
    {
        // The second release must never undo a fast successful first click.
        pressed_ = -1;
        e->accept();
    }

    void paintEvent(QPaintEvent *event) override
    {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing |
                         QPainter::SmoothPixmapTransform);
        animated_ = {};
        awaitingImages_ = false;
        if (!count())
        {
            QString msg;
            switch (status)
            {
                case Status::Failed:
                    msg = localized("7TV не отвечает. Повторить",
                                    "7TV unavailable. Retry");
                    break;
                case Status::NoProfile:
                    msg = localized("Профиль 7TV не найден", "No 7TV profile");
                    break;
                case Status::Ready:
                    msg = page == Badges
                              ? localized("Нет бейджей 7TV", "No 7TV badges")
                              : localized("Нет пейнтов 7TV", "No 7TV paints");
                    break;
                default:
                    msg =
                        localized("Загрузка коллекции…", "Loading collection…");
                    break;
            }
            p.setPen(status == Status::Failed ? tone("#cbb1ff", "#6343a0")
                                              : tone("#afacc4", "#666078"));
            p.setFont(labelFont(this, px(13)));
            p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, msg);
            return;
        }
        // Iterate just the viewport, including when a scroll only invalidated
        // a thin band. Never schedule a frame for an off-screen animation.
        const QRect view = visibleRegion().boundingRect();
        const int first = std::max(0, view.top() / stride()) * columns();
        const int last =
            std::min(count(), (view.bottom() / stride() + 1) * columns());
        columnsFade_.observe(page == Badges ? columns() : 0, first, last);
        for (int i = first; i < last; ++i)
        {
            auto &item = items[page - 1][i];
            const auto r = cell(i);
            item.prepare(page == Badges, source);
            auto track = [&](const ImagePtr &img) {
                if (!img)
                    return;
                if (img->animated())
                    animated_ += r;
                if (!img->loaded())
                    awaitingImages_ = true;
            };
            track(item.icon);
            for (const auto &layer : item.layers)
                track(layer.texture);
            if (!event->region().intersects(r))
                continue;
            const int rowTop = (i / columns()) * stride();
            p.setOpacity(InventoryScroll::rowExposure(this, rowTop, stride()) *
                         columnsFade_.opacity(i));
            const bool hot = i == hovered_;
            p.setPen(item.active ? QPen(tone("#9980d6", "#8061b7"))
                     : hot       ? QPen(tone("#6c607f", "#ac9ec4"))
                                 : QPen(Qt::NoPen));
            p.setBrush(item.active ? tone("#302843", "#ede7fa")
                       : hot       ? tone("#2b2939", "#e8e6f4")
                                   : tone("#21212d", "#f0eff7"));
            p.drawRoundedRect(r, px(6), px(6));
            if (page == Badges)
            {
                const auto pix =
                    item.icon ? item.icon->pixmapOrLoad() : std::nullopt;
                if (pix && !pix->isNull())
                {
                    auto side = px(28);
                    p.drawPixmap(QRect(r.center() - QPoint(side / 2, side / 2),
                                       QSize(side, side)),
                                 *pix);
                }
                else
                {
                    p.setPen(tone("#b9b4ce", "#6e6284"));
                    p.setFont(labelFont(this, px(14), true));
                    p.drawText(r, Qt::AlignCenter, item.name.left(1));
                }
            }
            else
                drawName(p, r, item);
            if (item.active || item.locked)
                drawState(p, r, item.active);
        }
    }

private:
    QRect cell(int index) const
    {
        int col = index % columns();
        const int x = col * width() / columns();
        const int w = (col + 1) * width() / columns() - x;
        return QRect(x, index / columns() * stride(), w, stride())
            .adjusted(2, 2, -3, -3);
    }
    int hit(QPoint point) const
    {
        if (!count() || !rect().contains(point))
            return -1;
        const int i =
            point.y() / stride() * columns() + point.x() * columns() / width();
        return i < count() && cell(i).contains(point) ? i : -1;
    }
    int titleWidth() const
    {
        return std::max(0, width() / 2 - px(31));
    }

    void drawName(QPainter &p, const QRect &r, const Item &item)
    {
        p.setPen(tone("#d3cfe4", "#453c58"));
        p.setFont(labelFont(this, px(13)));
        const auto title =
            p.fontMetrics().elidedText(item.name, Qt::ElideRight, titleWidth());
        p.drawText(QRect(width() / 2, r.top(), titleWidth(), r.height()),
                   Qt::AlignVCenter | Qt::AlignLeft, title);
        const auto font = labelFont(this, px(16), true);
        const QFontMetrics fm(font);
        const auto text =
            fm.elidedText(nick, Qt::ElideRight, width() / 2 - px(22));
        const QRectF bounds(r.x() + px(10), r.y(), fm.horizontalAdvance(text),
                            r.height());
        const auto clip = QRectF(r).translated(-bounds.topLeft());
        p.save();
        p.setClipRect(r);
        const auto rowOpacity = p.opacity();
        bool drawn = false;
        for (const auto &part : item.layers)
        {
            if (part.texture && !part.texture->pixmapOrLoad())
                continue;
            qreal margin = 0;
            const auto pixmap = part.paint->getPixmap(
                text, font, Qt::white, bounds.size(), scale,
                devicePixelRatioF(), true, &margin, &clip);
            p.setOpacity(rowOpacity * part.opacity);
            p.drawPixmap(bounds.topLeft() - QPointF(margin, margin), pixmap);
            drawn = true;
        }
        if (!drawn)
        {
            p.setPen(tone("#a39cb9", "#716787"));
            p.setFont(font);
            p.drawText(bounds, Qt::AlignVCenter | Qt::AlignLeft, text);
        }
        p.restore();
    }

    void drawState(QPainter &p, const QRect &r, bool active)
    {
        const QPointF c = page == Badges
                              ? QPointF(r.right() - px(8), r.bottom() - px(8))
                              : QPointF(r.right() - px(14), r.center().y());
        p.save();
        p.translate(c);
        p.scale(scale, scale);
        if (page == Badges)
        {
            p.setPen(Qt::NoPen);
            p.setBrush(tone("#282539", "#faf9ff"));
            p.drawEllipse(QPointF(), 7.5, 7.5);
        }
        const auto ink =
            active ? tone("#bfa6ff", "#7143bb") : tone("#aba5c3", "#726886");
        p.setPen(QPen(ink, active ? 1.8 : 1.25, Qt::SolidLine, Qt::RoundCap,
                      Qt::RoundJoin));
        if (active)
            p.drawPolyline(QPolygonF{{-4, 0}, {-1.3, 2.7}, {4.2, -3}});
        else
        {
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(-3.6, -0.5, 7.2, 5), 1.1, 1.1);
            p.drawArc(QRectF(-2.2, -4.8, 4.4, 8), 0, 180 * 16);
        }
        p.restore();
    }

    int hovered_ = -1;
    int pressed_ = -1;
    QPointer<TooltipWidget> preview_;
    InventoryColumnFade columnsFade_{this};
    QRegion animated_;
    QElapsedTimer lastFrame_;
    bool awaitingImages_ = false;
    pajlada::Signals::SignalHolder connections_;
};
}  // namespace

struct UsercardInventory::State {
    std::array<Tab *, 4> tabs{};
    InventoryScroll *scroll = nullptr;
    Collection *list = nullptr;
    std::array<int, 3> positions{};
    QString user;
    int twitchCount = 0;
    QString profile;
    bool picker = false;
    bool pending = false;
    QTimer messageTimer;
    bool offline = false;
    bool opened = false;
    quint64 generation = 0;
    QElapsedTimer age;
};

UsercardInventory::UsercardInventory(QWidget *parent)
    : QWidget(parent)
    , state_(std::make_unique<State>())
{
    auto &s = *state_;
    setObjectName("UsercardInventory");
    setAttribute(Qt::WA_StyledBackground);
    for (int i = 0; i < int(s.tabs.size()); ++i)
    {
        s.tabs[i] = new Tab(this, i);
        connect(s.tabs[i], &QAbstractButton::clicked, this, [this, i] {
            if (i == Collapse)
                collapse();
            else
                select(i);
        });
    }
    s.tabs[Twitch]->setText("Twitch");
    s.tabs[Badges]->setText(localized("Бейджи", "Badges"));
    s.tabs[Paints]->setText(localized("Пейнты", "Paints"));
    s.tabs[Collapse]->setAccessibleName(
        localized("Свернуть коллекцию", "Collapse collection"));
    s.scroll = new InventoryScroll(this);
    s.scroll->setObjectName("SevenTVScroll");
    s.scroll->setFrameShape(QFrame::NoFrame);
    s.scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    s.scroll->setWidgetResizable(true);
    s.scroll->viewport()->setAutoFillBackground(false);
    s.scroll->viewport()->setObjectName("SevenTVViewport");
    s.list = new Collection(s.scroll);
    s.list->retry = [this] {
        fetch();
    };
    s.list->choose = [this](int index) { choose(index); };
    s.scroll->setWidget(s.list);
    s.list->setAutoFillBackground(false);
    s.scroll->hide();
    s.list->editable = [this] {
        const auto &state = *state_;
        return !state.pending && !state.user.isEmpty() && !state.profile.isEmpty() &&
               state.user == equip7tv::currentID();
    };
    s.messageTimer.setSingleShot(true);
    connect(&s.messageTimer, &QTimer::timeout, this, [this] {
        status(false, {});
    });
    inventories.insert(this);
    hide();
}

UsercardInventory::~UsercardInventory()
{
    inventories.remove(this);
}

void UsercardInventory::setPickerMode()
{
    auto &s = *state_;
    s.picker = true;
    s.tabs[Twitch]->hide();
    s.tabs[Collapse]->hide();
}

void UsercardInventory::status(bool badge, const QString &message)
{
    auto &s = *state_;
    s.messageTimer.stop();
    for (const int page : {Badges, Paints})
    {
        auto *tab = s.tabs[page];
        tab->notice = page == (badge ? Badges : Paints) ? message : QString{};
        tab->update();
    }
    if (!message.isEmpty() && !s.pending)
        s.messageTimer.start(3500);
}

void UsercardInventory::choose(int index)
{
    using namespace equip7tv;
    auto &s = *state_;
    if (index < 0 || index >= s.list->count() || !s.list->editable())
        return;
    const auto &item = s.list->items[s.list->page - 1][index];
    if (item.locked && !item.active)
        return;
    const Change change{s.user, s.profile, item.id, s.list->page == Badges, item.active};
    if (s.offline)
    {
        // Only synthetic profiles. The preview has no credentials or network.
        if (getApp()->isTest() && s.user == currentID())
        {
            window()->setProperty("inventoryMutation", change.mutation());
            sync(change.profileID, change.badge, change.remove ? QString{} : change.itemID);
        }
        return;
    }
    s.pending = true;
    status(change.badge, localized("Применяем…", "Applying…"));
    equip7tv::apply(this, change, pinForLogin, [self = QPointer<UsercardInventory>(this), change](Result result) {
        if (self)
        {
            self->state_->pending = false;
            self->status(change.badge, {});
        }
        if (result == Result::Success)
        {
            snapshots.remove(change.twitchID);
            const auto active = change.remove ? QString{} : change.itemID;
            for (auto *panel : std::as_const(inventories))
            {
                auto &state = *panel->state_;
                if (state.offline || state.user != change.twitchID)
                    continue;
                if (state.list->status == Status::Loading)
                    panel->fetch();
                else
                    panel->sync(change.profileID, change.badge, active);
            }
            if (currentID() == change.twitchID)
                getApp()->getSeventvPaints()->refreshEquipped();
        }
        if (!self || self->state_->user != change.twitchID || self->state_->profile != change.profileID)
            return;
        switch (result)
        {
            case Result::Success:
            case Result::Cancelled:
                return;
            case Result::Busy:
                return self->status(change.badge, localized("7TV занят", "7TV busy"));
            case Result::WrongAccount:
                return self->status(change.badge, localized("Другой вход", "Wrong account"));
            case Result::LoginFailed:
                return self->status(change.badge, localized("Сбой входа", "Login failed"));
            case Result::Denied:
                return self->status(change.badge, localized("Отказ 7TV", "7TV denied"));
            case Result::Unavailable:
                return self->status(change.badge, localized("Нет связи", "Offline"));
            default:
                snapshots.remove(change.twitchID);
                self->state_->age.invalidate();
                return self->status(change.badge, localized("Проверь 7TV", "Check 7TV"));
        }
    });
}

void UsercardInventory::sync(const QString &profile, bool badge, const QString &active)
{
    auto &s = *state_;
    if (s.profile != profile)
        return;
    for (auto &item : s.list->items[badge ? 0 : 1])
        item.active = active == item.id;
    s.age.start();
    s.list->update();
    if (!s.offline && cosmeticsChanged)
    {
        for (int delay : {1000, 3500, 8500})
            QTimer::singleShot(delay, this, [this, profile] {
                if (isVisible() && state_->profile == profile && cosmeticsChanged)
                    cosmeticsChanged();
            });
    }
}

void UsercardInventory::setIdentity(QString id, QString nick, bool offline)
{
    auto &s = *state_;
    if (s.user != id || s.offline != offline)
    {
        closeCollection();
        ++s.generation;
        status(false, {});
        s.profile.clear();
        s.user = std::move(id);
        s.offline = offline;
        s.list->status = Status::Idle;
        s.list->items = {};
        s.positions = {};
        s.age.invalidate();
    }
    s.list->nick = std::move(nick);
    s.list->update();
}

void UsercardInventory::setMetrics(int twitchCount, float scale)
{
    auto &s = *state_;
    if (s.twitchCount == twitchCount && s.list->scale == scale)
        return;
    s.twitchCount = twitchCount;
    s.list->scale = scale;
    if (s.opened)
        refresh();
}

bool UsercardInventory::enabledForUser() const
{
    return !state_->user.isEmpty();
}

bool UsercardInventory::showsSevenTV() const
{
    return state_->list->page != Twitch;
}

int UsercardInventory::headerHeightFor(float scale)
{
    return qRound(27 * scale);
}

int UsercardInventory::headerHeight() const
{
    return headerHeightFor(state_->list->scale);
}

int UsercardInventory::pageHeight(int available, int width) const
{
    const auto &s = *state_;
    auto &list = *s.list;
    // Use the same column count before/after the scroll bar is shown.
    const int gridWidth =
        std::max(1, width - s.scroll->verticalScrollBar()->sizeHint().width());
    if (gridWidth != list.gridWidth)
    {
        list.gridWidth = gridWidth;
        list.fit();
    }
    if (!list.count())
        return std::min(std::max(0, available), list.px(64));
    const int row = list.stride();
    return std::min(list.height(), std::max(1, available / row) * row);
}

void UsercardInventory::open()
{
    auto &s = *state_;
    if (!enabledForUser())
        return;
    s.opened = true;
    if (s.twitchCount == 0 && s.list->page == Twitch)
        s.list->page = Badges;
    if (s.list->status != Status::Loading &&
        (!s.age.isValid() || s.age.elapsed() >= 90000))
        fetch();
    else
        refresh();
}

void UsercardInventory::closeCollection()
{
    auto &s = *state_;
    s.opened = false;
    s.list->resetHover();
    s.scroll->hide();
    s.list->page = Twitch;
    s.positions = {};
    hide();
}

void UsercardInventory::select(int page)
{
    auto &s = *state_;
    if (page == s.list->page)
        return;
    s.list->resetHover();
    s.positions[s.list->page] = s.scroll->verticalScrollBar()->value();
    s.list->page = page;
    refresh();
    s.scroll->verticalScrollBar()->setValue(s.positions[page]);
}

void UsercardInventory::resizeEvent(QResizeEvent *)
{
    layoutItems();
}

void UsercardInventory::setCollapseButtonVisible(bool visible)
{
    auto *button = state_->tabs[Collapse];
    if (button->isHidden() == visible)
    {
        button->setVisible(visible);
        layoutItems();
    }
}

void UsercardInventory::layoutItems()
{
    auto &s = *state_;
    const int h = headerHeight();
    const int close = s.tabs[Collapse]->isHidden() ? 0 : s.list->px(24);
    // Give the tabs the same width with either scrollbar visible or hidden.
    const int gutter = showsSevenTV() ? s.scroll->verticalScrollBar()->sizeHint().width() : 0;
    const int room = std::max(0, width() - close - gutter);
    // The stand-alone badge picker has no outer usercard to call
    // pageHeight(). Measure against its own viewport on every resize.
    if (s.picker && showsSevenTV())
        pageHeight(height() - h, width());
    const int first = s.picker ? 0 : room * 26 / 100;
    const int second = (room - first) / 2;
    s.tabs[Twitch]->setGeometry(0, 0, first, h - 3);
    s.tabs[Badges]->setGeometry(first, 0, second, h - 3);
    s.tabs[Paints]->setGeometry(first + second, 0, room - first - second,
                                h - 3);
    s.tabs[Collapse]->setGeometry(width() - close, 0, close, h - 3);
    if (showsSevenTV())
    {
        const QRect bounds(0, h, width(), std::max(0, height() - h));
        if (s.scroll->geometry() != bounds)
        {
            s.scroll->setGeometry(bounds);
            // The previous partial row also needs its new opacity.
            s.list->update(s.list->visibleRegion());
        }
    }
}

void UsercardInventory::refresh()
{
    auto &s = *state_;
    if (!s.opened)
        return;
    const bool ready = s.list->status == Status::Ready;
    for (int i = 0; i < int(s.tabs.size()); ++i)
    {
        auto *tab = s.tabs[i];
        tab->scale = s.list->scale;
        tab->selected = i == s.list->page;
        if (i != Collapse)
        {
            tab->count = i == Twitch ? QString::number(s.twitchCount)
                         : ready ? QString::number(s.list->items[i - 1].size())
                         : s.list->status == Status::Loading
                             ? QStringLiteral("…")
                             : QStringLiteral("–");
            tab->setAccessibleName(
                (i == Twitch ? QString() : QStringLiteral("7TV ")) +
                tab->text() + " " + tab->count);
        }
        tab->update();
    }
    s.scroll->setRowHeight(s.list->stride());
    s.list->fit();
    s.scroll->setVisible(showsSevenTV());
    layoutItems();
    s.list->update();
    if (changed)
        changed();
}

void UsercardInventory::fetch()
{
    auto &s = *state_;
    const auto version = ++s.generation;
    s.list->status = Status::Loading;
    s.list->items = {};
    s.age.invalidate();
    s.list->resetHover();
    refresh();
    auto apply = [this, version](const QJsonObject &response,
                                 const QElapsedTimer *cached = nullptr) {
        auto &s = *state_;
        if (version != s.generation)
            return;
        const auto users =
            response.value("data").toObject().value("users").toObject();
        const auto profile = users.value("userByConnection");
        const auto obj = profile.toObject();
        const auto inventory = obj.value("inventory").toObject();
        if (!response.value("errors").toArray().isEmpty())
            s.list->status = Status::Failed;
        else if (profile.isNull())
            s.list->status = Status::NoProfile;
        else if (inventory.value("badges").isArray() &&
                 inventory.value("paints").isArray())
        {
            s.profile = obj.value("id").toString();
            s.list->items[0] = itemsFor(obj, true);
            s.list->items[1] = itemsFor(obj, false);
            s.list->status = Status::Ready;
        }
        else
            s.list->status = Status::Failed;
        if (s.list->status != Status::Failed)
        {
            if (cached)
                s.age = *cached;
            else
            {
                s.age.start();
                if (!s.offline)
                    snapshots.insert(s.user, new Snapshot{response, s.age});
            }
        }
        refresh();
    };
    if (s.offline)
    {
        const auto pixmaps = window()->property("inventoryPixmaps").toMap();
        s.list->source = [pixmaps](const QJsonArray &images,
                                   bool badge) -> ImagePtr {
            if (images.isEmpty())
                return {};
            auto key = bestImageFile(images, badge).first;
            if (key.isEmpty())
                key = images.first().toObject().value("url").toString();
            const auto asset = pixmaps.value(key);
            if (asset.canConvert<ImagePtr>())
                return asset.value<ImagePtr>();
            const auto pixmap = asset.value<QPixmap>();
            return pixmap.isNull() ? ImagePtr{}
                                   : Image::fromPixmap(pixmap, 0.25);
        };
        apply(window()->property("inventoryFixture").toJsonObject());
        return;
    }
    s.list->source = bestImage;
    if (auto *snapshot = snapshots.object(s.user);
        snapshot && snapshot->age.elapsed() < 90000)
    {
        apply(snapshot->profile, &snapshot->age);
        return;
    }
    NetworkRequest(QUrl(QStringLiteral("https://7tv.io/v4/gql")),
                   NetworkRequestType::Post)
        .caller(this)
        .attribute(noctis::DirectReadAttribute, true)
        .attribute(QNetworkRequest::Http2AllowedAttribute, false)
        .timeout(15000)
        .json(QJsonObject{{"query", inventoryQuery},
                          {"variables", QJsonObject{{"uid", s.user}}}})
        .onSuccess([apply](const NetworkResult &result) {
            apply(result.parseJson());
        })
        .onError([apply](const NetworkResult &) {
            apply({});
        })
        .execute();
}

}  // namespace chatterino
