// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QTimer>

#include <cassert>
#include <memory>

namespace chatterino {

constexpr long unsigned GIF_FRAME_LENGTH = 20;

class GIFTimer
{
public:
    void initialize();

    void advance()
    {
        *this->clock_ += GIF_FRAME_LENGTH;
    }

    long unsigned position() const
    {
        return static_cast<long unsigned>(*this->clock_);
    }

    // Images can outlive the controller at shutdown. They retain only the
    // clock value, never the timer or a callback into a destroyed object.
    std::shared_ptr<const quint64> clock() const
    {
        return this->clock_;
    }

    void registerOpenOverlayWindow()
    {
        this->openOverlayWindows_++;
    }

    void unregisterOpenOverlayWindow()
    {
        assert(this->openOverlayWindows_ >= 1);
        this->openOverlayWindows_--;
    }

private:
    QTimer timer;
    std::shared_ptr<quint64> clock_ = std::make_shared<quint64>(0);
    size_t openOverlayWindows_ = 0;
};

}  // namespace chatterino
