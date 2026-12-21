// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "player/FrameSink.hpp"

namespace chatterino {

void FrameSink::setTargetSize(QSize size)
{
    std::lock_guard lock(this->mutex_);
    this->targetSize_ = size;
}

QSize FrameSink::targetSize() const
{
    std::lock_guard lock(this->mutex_);
    return this->targetSize_;
}

void FrameSink::publish(QImage frame)
{
    {
        std::lock_guard lock(this->mutex_);
        this->frame_ = std::move(frame);
        if (this->notified_)
        {
            return;
        }
        this->notified_ = true;
    }
    Q_EMIT this->frameChanged();
}

void FrameSink::clear()
{
    this->publish({});
}

QImage FrameSink::frame() const
{
    std::lock_guard lock(this->mutex_);
    this->notified_ = false;
    return this->frame_;
}

}  // namespace chatterino
