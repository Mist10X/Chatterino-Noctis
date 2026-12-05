// SPDX-FileCopyrightText: 2025 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QToolButton>

namespace chatterino {

class LiveIndicator : public QToolButton
{
public:
    LiveIndicator(QWidget *parent = nullptr);

    void setViewers(int viewers, bool showViewerCount);
};

}  // namespace chatterino
