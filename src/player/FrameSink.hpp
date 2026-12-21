// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QImage>
#include <QObject>
#include <QSize>

#include <mutex>

namespace chatterino {

/// Passes the decoded video from the decoder's thread to the GUI.
///
/// The decoder converts and scales the frames, so the GUI only needs to draw
/// them. All functions are thread-safe.
class FrameSink final : public QObject
{
    Q_OBJECT

public:
    /// The size of the visible player in pixels. If this is empty, then no
    /// frames are needed.
    void setTargetSize(QSize size);
    QSize targetSize() const;

    void publish(QImage frame);
    void clear();

    /// The latest frame
    QImage frame() const;

Q_SIGNALS:
    /// There's a new frame. This is emitted on the decoder's thread and isn't
    /// emitted again until #frame() was called.
    void frameChanged();

private:
    mutable std::mutex mutex_;
    QSize targetSize_;
    QImage frame_;
    mutable bool notified_ = false;
};

}  // namespace chatterino
