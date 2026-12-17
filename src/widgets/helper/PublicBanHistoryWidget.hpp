// SPDX-License-Identifier: MIT
#pragma once

#include "common/network/PublicServerAccess.hpp"
#include "widgets/helper/ChannelBanTimeline.hpp"

#include <QWidget>

class QLabel;
class QToolButton;
class QScrollArea;
class QVBoxLayout;

namespace chatterino {

class PublicBanHistoryWidget final : public QWidget
{
public:
    explicit PublicBanHistoryWidget(QWidget *parent);

    QToolButton *moreButton() const;
    void updateTheme(bool light, float scale);
    void setCompact(bool compact);
    void setTotalText(const QString &text);
    void updateCompactHeight();
    void clear();
    void clearRows();
    void setAccessStatus(const QString &text);
    void setPageStatus(const QString &text);
    void setMore(const QString &text, bool enabled);
    using ChannelLoader = std::function<void(const QString &, QJsonValue, QObject *, ChannelBanTimelineReply)>;
    void setChannelLoader(ChannelLoader loader);
    void appendRows(const QList<noctis::PublicBanHistoryRow> &rows,
                    bool loadAvatars = true);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void setCollapsed(bool collapsed);
    struct Drag {
        int globalY;
        int height;
        int previous;
    };
    std::optional<Drag> drag_;
    bool compact_ = false;
    bool collapsed_ = false;
    int preferredHeight_ = 0;
    QScrollArea *scroll_;
    QToolButton *total_;
    QWidget *divider_;
    QWidget *footer_;
    QLabel *accessStatus_;
    QLabel *pageStatus_;
    QLabel *progress_;
    QVBoxLayout *rows_;
    QToolButton *moreButton_;
    ChannelLoader channelLoader_;
    bool light_ = false;
    float scale_ = 1.0F;
};

}  // namespace chatterino
