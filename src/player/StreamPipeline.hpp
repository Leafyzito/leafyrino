// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "player/HlsPlaylist.hpp"
#include "player/HlsSource.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <deque>
#include <memory>

namespace chatterino {

class FrameSink;
class PlaybackSession;

/// Plays one quality of a stream, starting at the live edge.
///
/// It loads silently in the background until #activate is called, which allows
/// switching between two of these without an interruption.
class StreamPipeline final : public QObject
{
    Q_OBJECT

public:
    StreamPipeline(HlsVariant variant, std::shared_ptr<FrameSink> frames,
                   QObject *parent = nullptr);
    ~StreamPipeline() override;
    StreamPipeline(const StreamPipeline &) = delete;
    StreamPipeline(StreamPipeline &&) = delete;
    StreamPipeline &operator=(const StreamPipeline &) = delete;
    StreamPipeline &operator=(StreamPipeline &&) = delete;

    void start();
    void activate();
    void setVolume(int volume, bool muted);

    const HlsVariant &variant() const;
    bool isStalled() const;
    /// Whether it's stalled because the connection is too slow. Around ads,
    /// it's normal that there's nothing to play for a moment.
    bool isTooSlow() const;
    bool isAd() const;

    /// How many seconds are loaded but weren't played yet
    double buffered() const;

Q_SIGNALS:
    /// Activating this starts playing right away
    void ready();
    /// #isStalled or #isAd changed
    void changed();
    /// Playing takes so far behind live that it's better to start again
    void tooFarBehind();
    /// The broadcaster stopped the stream and everything was played
    void ended();
    void failed(const QString &reason);

private:
    struct Part {
        std::unique_ptr<PlaybackSession> session;
        /// The first segment
        int64_t sequence = 0;
        bool ready = false;
        bool isAd = false;
    };

    void handleSegment(const HlsSegment &segment, const QByteArray &header,
                       const QByteArray &data);
    void correctDuration(int64_t sequence, double difference);
    bool addPart(const HlsSegment &segment);
    void playNextPart();
    void playFirstPart();
    void check();
    void setStalled(bool stalled);
    void fail(const QString &reason);

    HlsVariant variant_;
    std::shared_ptr<FrameSink> frames_;
    HlsSource source_;
    /// The first one is being played, the others come after it
    std::deque<Part> parts_;
    QByteArray header_;

    QTimer checkTimer_;
    QElapsedTimer sinceProgress_;
    double lastBuffered_ = 0;

    int volume_ = 0;
    bool muted_ = true;
    bool active_ = false;
    bool ready_ = false;
    bool stalled_ = false;
    bool sourceEnded_ = false;
    bool failed_ = false;
};

}  // namespace chatterino
