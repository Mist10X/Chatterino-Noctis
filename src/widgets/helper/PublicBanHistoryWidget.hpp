// SPDX-License-Identifier: MIT
#pragma once

#include "common/network/PublicServerAccess.hpp"

#include <QWidget>

class QLabel;
class QToolButton;
class QVBoxLayout;

namespace chatterino {

class PublicBanHistoryWidget final : public QWidget
{
public:
    explicit PublicBanHistoryWidget(QWidget *parent);

    QToolButton *moreButton() const;
    void updateTheme(bool light, float scale);
    void clear();
    void clearRows();
    void setAccessStatus(const QString &text);
    void setPageStatus(const QString &text);
    void setMore(const QString &text, bool enabled);
    void appendRows(const QList<noctis::PublicBanHistoryRow> &rows,
                    bool loadAvatars = true);

private:
    QLabel *accessStatus_;
    QLabel *pageStatus_;
    QVBoxLayout *rows_;
    QToolButton *moreButton_;
    bool light_ = false;
    float scale_ = 1.0F;
};

}  // namespace chatterino
