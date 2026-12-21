// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QByteArray>
#include <QIODevice>

#include <condition_variable>
#include <deque>
#include <mutex>

namespace chatterino {

/// Hands the downloaded stream to the decoder.
///
/// Data is added from the GUI thread and read by the decoder on its own
/// threads. If there's nothing to read yet, reading blocks until there is, so
/// the decoder doesn't think that the stream is over.
class StreamBuffer final : public QIODevice
{
public:
    StreamBuffer();

    void append(QByteArray data);

    /// Nothing will be added anymore. The reader can still read what's left.
    void finish();

    /// Unblocks the reader and drops all data.
    ///
    /// This must be called before the reader is destroyed, because it would
    /// wait for the blocked read otherwise.
    void abort();

    bool isSequential() const override;
    bool atEnd() const override;
    qint64 bytesAvailable() const override;

protected:
    qint64 readData(char *data, qint64 maxSize) override;
    qint64 writeData(const char *data, qint64 size) override;

private:
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<QByteArray> chunks_;
    /// Position in the first chunk
    qsizetype offset_ = 0;
    bool finished_ = false;
    bool aborted_ = false;
};

}  // namespace chatterino
