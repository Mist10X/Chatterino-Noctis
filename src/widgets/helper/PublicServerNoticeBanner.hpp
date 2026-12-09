// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
// SPDX-License-Identifier: MIT

#pragma once

#include "common/network/PublicServerAccess.hpp"
#include "widgets/BaseWidget.hpp"

#include <QColor>

#include <functional>

class QHBoxLayout;
class QLabel;
class QPushButton;

namespace chatterino {

class PublicServerNoticeBanner final : public BaseWidget
{
public:
    PublicServerNoticeBanner(QWidget *parent, QString dismissalPath,
                             std::function<void(bool)> layoutChanged);

    void setNotice(std::optional<noctis::PublicServerNotice> notice);
    void reopen();

protected:
    void scaleChangedEvent(float scale) override;
    void themeChangedEvent() override;
    void paintEvent(QPaintEvent *event) override;

private:
    void dismiss();
    void refresh();
    void updateAppearance();
    void saveDismissal();

    QString dismissalPath_;
    QString dismissedId_;
    std::function<void(bool)> layoutChanged_;
    std::optional<noctis::PublicServerNotice> notice_;
    QHBoxLayout *layout_;
    QLabel *title_;
    QLabel *body_;
    QPushButton *close_;
    QColor accent_;
    QColor surface_;
};

}  // namespace chatterino
