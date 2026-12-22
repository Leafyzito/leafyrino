// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <memory>

namespace chatterino {

class FrameSink;

/// Decodes and plays a continuous part of a stream.
///
/// Whenever the encoding or the timestamps change (e.g. at the start of an ad),
/// a new session is needed.
class PlaybackSession : public QObject
{
    Q_OBJECT

public:
    /// @returns nullptr if this build doesn't include the player
    static std::unique_ptr<PlaybackSession> create(
        std::shared_ptr<FrameSink> frames);

    /// @param duration In seconds
    virtual void append(const QByteArray &data, double duration) = 0;
    /// What was appended is longer (or shorter) than it said
    virtual void correctDuration(double difference) = 0;
    /// Nothing will be appended anymore, #ended is emitted after the rest was
    /// played.
    virtual void finish() = 0;

    virtual void play() = 0;
    virtual void pause() = 0;

    /// How many seconds can be played without appending more
    virtual double buffered() const = 0;
    virtual bool isFinished() const = 0;

    /// @param volume 0 to 100
    virtual void setVolume(int volume, bool muted) = 0;

Q_SIGNALS:
    /// The first data was decoded, playing starts right away now
    void ready();
    void ended();
    void failed(const QString &reason);
};

}  // namespace chatterino
