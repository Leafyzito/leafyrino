// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "player/StreamBuffer.hpp"

#include <algorithm>
#include <cstring>

namespace chatterino {

StreamBuffer::StreamBuffer()
{
    // unbuffered, because QIODevice's own buffer isn't thread-safe
    this->open(QIODevice::ReadOnly | QIODevice::Unbuffered);
}

void StreamBuffer::append(QByteArray data)
{
    if (data.isEmpty())
    {
        return;
    }

    {
        std::lock_guard lock(this->mutex_);
        if (this->finished_ || this->aborted_)
        {
            return;
        }
        this->chunks_.emplace_back(std::move(data));
    }
    this->changed_.notify_all();
}

void StreamBuffer::finish()
{
    {
        std::lock_guard lock(this->mutex_);
        this->finished_ = true;
    }
    this->changed_.notify_all();
}

void StreamBuffer::abort()
{
    {
        std::lock_guard lock(this->mutex_);
        this->aborted_ = true;
        this->chunks_.clear();
        this->offset_ = 0;
    }
    this->changed_.notify_all();
}

bool StreamBuffer::isSequential() const
{
    return true;
}

bool StreamBuffer::atEnd() const
{
    std::lock_guard lock(this->mutex_);
    return this->aborted_ || (this->finished_ && this->chunks_.empty());
}

qint64 StreamBuffer::bytesAvailable() const
{
    std::lock_guard lock(this->mutex_);
    qint64 total = -this->offset_;
    for (const auto &chunk : this->chunks_)
    {
        total += chunk.size();
    }
    return total;
}

qint64 StreamBuffer::readData(char *data, qint64 maxSize)
{
    std::unique_lock lock(this->mutex_);
    this->changed_.wait(lock, [this] {
        return !this->chunks_.empty() || this->finished_ || this->aborted_;
    });

    if (this->chunks_.empty())
    {
        // -1 would be an error, but this is the regular end
        return 0;
    }

    const auto &chunk = this->chunks_.front();
    const auto size = std::min<qint64>(maxSize, chunk.size() - this->offset_);
    std::memcpy(data, chunk.constData() + this->offset_,
                static_cast<size_t>(size));
    this->offset_ += size;
    if (this->offset_ == chunk.size())
    {
        this->chunks_.pop_front();
        this->offset_ = 0;
    }
    return size;
}

qint64 StreamBuffer::writeData(const char * /*data*/, qint64 /*size*/)
{
    return -1;
}

}  // namespace chatterino
