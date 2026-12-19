// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "common/FlagsEnum.hpp"
#include "messages/layouts/AnimationRegions.hpp"
#include "messages/Link.hpp"
#include "messages/MessageColor.hpp"

#include <pajlada/signals/signalholder.hpp>
#include <QPen>
#include <QPoint>
#include <QRect>
#include <QRegion>
#include <QString>

#include <climits>
#include <cstdint>
#include <optional>

class QPainter;

namespace chatterino {
struct ClipPreviewInfo;
class MessageElement;
class Image;
using ImagePtr = std::shared_ptr<Image>;
enum class FontStyle : uint8_t;
enum class MessageElementFlag : int64_t;
struct MessageColors;

class MessageLayoutElement
{
public:
    MessageLayoutElement(MessageElement &creator_, QSizeF size);
    virtual ~MessageLayoutElement();

    MessageLayoutElement(const MessageLayoutElement &) = delete;
    MessageLayoutElement &operator=(const MessageLayoutElement &) = delete;

    MessageLayoutElement(MessageLayoutElement &&) = delete;
    MessageLayoutElement &operator=(MessageLayoutElement &&) = delete;

    bool reversedNeutral = false;

    const QRectF &getRect() const;
    MessageElement &getCreator() const;
    void setPosition(QPointF point);
    bool hasTrailingSpace() const;
    size_t getLine() const;
    void setLine(size_t line);

    MessageLayoutElement *setTrailingSpace(bool value);

    MessageLayoutElement *setLink(const Link &link);

    MessageLayoutElement *setText(const QString &text_);

    void setElidedText(bool value)
    {
        this->elidedText_ = value;
    }

    bool isElidedText() const
    {
        return this->elidedText_;
    }

    virtual void addCopyTextToString(QString &str, uint32_t from = 0,
                                     uint32_t to = UINT32_MAX) const = 0;
    virtual size_t getSelectionIndexCount() const = 0;
    virtual void paint(QPainter &painter,
                       const MessageColors &messageColors) = 0;

    virtual PaintedAnimation paintAnimated(QPainter &painter, qreal yOffset) = 0;
    virtual int getMouseOverIndex(QPointF abs) const = 0;
    virtual qreal getXFromIndex(size_t index) = 0;

    Link getLink() const;
    const QString &getText() const;
    FlagsEnum<MessageElementFlag> getFlags() const;

    int getWordId() const;
    void setWordId(int wordId);

protected:
    bool trailingSpace = true;

private:
    QString text_;
    QRectF rect_;
    std::optional<Link> link_;
    MessageElement &creator_;

    size_t line_{};

    int wordId_ = -1;
    bool elidedText_ = false;
};

class ImageLayoutElement : public MessageLayoutElement
{
public:
    ImageLayoutElement(MessageElement &creator, ImagePtr image, QSizeF size);

protected:
    void addCopyTextToString(QString &str, uint32_t from = 0,
                             uint32_t to = UINT32_MAX) const override;
    size_t getSelectionIndexCount() const override;
    void paint(QPainter &painter, const MessageColors &messageColors) override;
    PaintedAnimation paintAnimated(QPainter &painter, qreal yOffset) override;
    int getMouseOverIndex(QPointF abs) const override;
    qreal getXFromIndex(size_t index) override;

    ImagePtr image_;
};

class LayeredImageLayoutElement : public MessageLayoutElement
{
public:
    LayeredImageLayoutElement(MessageElement &creator,
                              std::vector<ImagePtr> images,
                              std::vector<QSizeF> sizes, QSizeF largestSize,
                              uint32_t modifierFlags = 0, bool preview = false);

    bool removesPreviousSpace() const;
    QRegion paintModifierPreview(QPainter &painter, unsigned long time)
    {
        return this->paintModified(painter, 0, time);
    }

protected:
    void addCopyTextToString(QString &str, uint32_t from = 0,
                             uint32_t to = UINT32_MAX) const override;
    size_t getSelectionIndexCount() const override;
    void paint(QPainter &painter, const MessageColors &messageColors) override;
    PaintedAnimation paintAnimated(QPainter &painter, qreal yOffset) override;
    int getMouseOverIndex(QPointF abs) const override;
    qreal getXFromIndex(size_t index) override;

private:
    bool needsAnimatedPaint() const;
    QRegion paintModified(QPainter &painter, qreal yOffset,
                          std::optional<unsigned long> previewTime = std::nullopt);

    std::vector<ImagePtr> images_;
    std::vector<QSizeF> sizes_;
    QSizeF contentSize_;
    uint32_t modifierFlags_ = 0;
    bool preview_ = false;
};

class ImageWithBackgroundLayoutElement : public ImageLayoutElement
{
public:
    ImageWithBackgroundLayoutElement(MessageElement &creator, ImagePtr image,
                                     QSizeF size, QColor color);

protected:
    void paint(QPainter &painter, const MessageColors &messageColors) override;

private:
    QColor color_;
};

class ImageWithCircleBackgroundLayoutElement : public ImageLayoutElement
{
public:
    ImageWithCircleBackgroundLayoutElement(MessageElement &creator,
                                           ImagePtr image,
                                           const QSize &imageSize, QColor color,
                                           int padding);

protected:
    void paint(QPainter &painter, const MessageColors &messageColors) override;

private:
    const QColor color_;
    const QSize imageSize_;
    const int padding_;
};

class TextLayoutElement : public MessageLayoutElement
{
public:
    TextLayoutElement(MessageElement &creator_, QString &text, QSizeF size,
                      QColor color_, FontStyle style_,
                      MessageColor::Type messageColor, float scale_,
                      float dpr = 1.0F);

    /// While set, text is painted in this colour: dark text over an opaque
    /// selection, as in a text field.
    static std::optional<QColor> overrideColor;

protected:
    void addCopyTextToString(QString &str, uint32_t from = 0,
                             uint32_t to = UINT32_MAX) const override;
    size_t getSelectionIndexCount() const override;
    void paint(QPainter &painter, const MessageColors &messageColors) override;
    PaintedAnimation paintAnimated(QPainter &painter, qreal yOffset) override;
    int getMouseOverIndex(QPointF abs) const override;
    qreal getXFromIndex(size_t index) override;

    QColor color_;
    FontStyle style_;
    // 7tv: this is used to check for system messages - it doesn't take extra
    // space (fits in the padding of `style_`)
    MessageColor::Type messageColor_;
    float scale_;
    float dpr_ = 1.0F;  // for 7tv paints
};

class TextIconLayoutElement : public MessageLayoutElement
{
public:
    TextIconLayoutElement(MessageElement &creator_, const QString &line1,
                          const QString &line2, float scale, QSizeF size);

protected:
    void addCopyTextToString(QString &str, uint32_t from = 0,
                             uint32_t to = UINT32_MAX) const override;
    size_t getSelectionIndexCount() const override;
    void paint(QPainter &painter, const MessageColors &messageColors) override;
    PaintedAnimation paintAnimated(QPainter &painter, qreal yOffset) override;
    int getMouseOverIndex(QPointF abs) const override;
    qreal getXFromIndex(size_t index) override;

private:
    float scale;
    QString line1;
    QString line2;
};

class ClipCardLayoutElement : public MessageLayoutElement
{
public:
    ClipCardLayoutElement(MessageElement &creator,
                          std::shared_ptr<const ClipPreviewInfo> info,
                          QSizeF size, float scale);

protected:
    void paint(QPainter &painter, const MessageColors &messageColors) override;
    PaintedAnimation paintAnimated(QPainter &painter, qreal yOffset) override;
    int getMouseOverIndex(QPointF abs) const override;
    qreal getXFromIndex(size_t index) override;
    void addCopyTextToString(QString &str, uint32_t from = 0,
                             uint32_t to = UINT32_MAX) const override;
    size_t getSelectionIndexCount() const override;

private:
    std::shared_ptr<const ClipPreviewInfo> info_;
    float scale_;
};

/// Small line icon in front of a punishment or chat mode notice.
class NoticeIconLayoutElement : public MessageLayoutElement
{
public:
    enum class Icon : uint8_t {
        Ban,
        Timeout,
        Unban,
        Untimeout,
        Deletion,
        Subscribers,
        Slow,
        Followers,
        EmoteOnly,
        UniqueChat,
        Mail,
        Gift,
        Subscription,
        Prediction,
        Poll,
        ConnectionReady,
        ConnectionInterrupted,
        Raid,
        Pinned,
        Unpinned,
        StreamLive,
        StreamOffline,
        PredictionWon,
        PredictionLost,
        PredictionRefund,
        WatchStreak,
        AutoModHeld,
        ModeratorAnniversary,
        EmoteAdded,
        EmoteRemoved,
        SevenTVEmoteAdded,
        SevenTVEmoteRemoved,
    };

    NoticeIconLayoutElement(MessageElement &creator, Icon icon, QColor color,
                            QSizeF size, float scale);

    /// The icon in @a rect, as the chat draws it (also used outside the chat).
    static void paintIcon(QPainter &painter, Icon icon, QColor color,
                          const QRectF &rect);

protected:
    void paint(QPainter &painter, const MessageColors &messageColors) override;
    PaintedAnimation paintAnimated(QPainter &painter, qreal yOffset) override;
    int getMouseOverIndex(QPointF abs) const override;
    qreal getXFromIndex(size_t index) override;
    void addCopyTextToString(QString &str, uint32_t from = 0,
                             uint32_t to = UINT32_MAX) const override;
    size_t getSelectionIndexCount() const override;

private:
    Icon icon_;
    QColor color_;
    float scale_;
};

/// The «Reply» button of a whisper card, drawn at the right end of its box.
class WhisperReplyLayoutElement : public MessageLayoutElement
{
public:
    WhisperReplyLayoutElement(MessageElement &creator, QString text,
                              QSizeF size, qreal buttonWidth, float scale);

protected:
    void paint(QPainter &painter, const MessageColors &messageColors) override;
    PaintedAnimation paintAnimated(QPainter &painter, qreal yOffset) override;
    int getMouseOverIndex(QPointF abs) const override;
    qreal getXFromIndex(size_t index) override;
    void addCopyTextToString(QString &str, uint32_t from = 0,
                             uint32_t to = UINT32_MAX) const override;
    size_t getSelectionIndexCount() const override;

private:
    QString text_;
    qreal buttonWidth_;
    float scale_;
};

/// The picture of ImagePreviewElement, with rounded corners.
class ImagePreviewLayoutElement : public MessageLayoutElement
{
public:
    ImagePreviewLayoutElement(MessageElement &creator, ImagePtr image,
                              QSizeF size, float scale);

    const ImagePtr &image() const
    {
        return this->image_;
    }

protected:
    void paint(QPainter &painter, const MessageColors &messageColors) override;
    PaintedAnimation paintAnimated(QPainter &painter, qreal yOffset) override;
    int getMouseOverIndex(QPointF abs) const override;
    qreal getXFromIndex(size_t index) override;
    void addCopyTextToString(QString &str, uint32_t from = 0,
                             uint32_t to = UINT32_MAX) const override;
    size_t getSelectionIndexCount() const override;

private:
    ImagePtr image_;
    float scale_;
};

class ReplyCurveLayoutElement : public MessageLayoutElement
{
public:
    ReplyCurveLayoutElement(MessageElement &creator, qreal width,
                            float thickness, float radius, float neededMargin);

protected:
    void paint(QPainter &painter, const MessageColors &messageColors) override;
    PaintedAnimation paintAnimated(QPainter &painter, qreal yOffset) override;
    int getMouseOverIndex(QPointF abs) const override;
    qreal getXFromIndex(size_t index) override;
    void addCopyTextToString(QString &str, uint32_t from = 0,
                             uint32_t to = UINT32_MAX) const override;
    size_t getSelectionIndexCount() const override;

private:
    const QPen pen_;
    const float radius_;
    const float neededMargin_;
};

}  // namespace chatterino
