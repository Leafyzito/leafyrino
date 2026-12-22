// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "player/FrameSink.hpp"
#include "player/HlsPlaylist.hpp"
#include "player/PlayerOptions.hpp"
#include "player/StreamFinder.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QSize>
#include <QTimer>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace chatterino {

class PlayerChannel;
class StreamPipeline;

/// Plays the live stream of a channel and keeps it running.
///
/// This doesn't know anything about widgets, see PlayerView for that.
class StreamPlayer final : public QObject
{
    Q_OBJECT

public:
    enum class State : std::uint8_t {
        /// Nothing was loaded yet
        Stopped,
        Loading,
        Playing,
        /// Waiting for the connection
        Buffering,
        Paused,
        /// Starts playing by itself once the channel is live
        Offline,
        /// See #errorMessage
        Failed,
    };

    StreamPlayer(std::shared_ptr<const PlayerChannel> channel,
                 PlayerOptions options, QObject *parent = nullptr);
    ~StreamPlayer() override;
    StreamPlayer(const StreamPlayer &) = delete;
    StreamPlayer(StreamPlayer &&) = delete;
    StreamPlayer &operator=(const StreamPlayer &) = delete;
    StreamPlayer &operator=(StreamPlayer &&) = delete;

    /// Starts at the live edge
    void play();
    void pause();
    void togglePaused();
    /// Starts over, even if it's playing
    void reload();

    State state() const;
    /// Playing or about to play
    bool isRunning() const;
    const QString &errorMessage() const;
    bool isAd() const;

    const PlayerOptions &options() const;
    /// Muted or at 0 volume
    bool isSilent() const;
    void setVolume(int volume);
    void setMuted(bool muted);
    /// @param quality Name of an HlsVariant or empty for automatic
    void setQuality(const QString &quality);

    /// Sorted from best to worst, empty if they're not known yet
    const std::vector<HlsVariant> &variants() const;
    /// What's playing right now
    const HlsVariant *currentVariant() const;

    const FrameSink &frames() const;

    /// The size of the video on the screen in pixels, empty if it's hidden.
    /// The automatic quality depends on this.
    void setVisibleSize(QSize size);

Q_SIGNALS:
    /// The state, the ad status or the current quality changed
    void changed();
    void optionsChanged();

private:
    void find();
    void handleStream(StreamResult result);
    void startPipeline(const HlsVariant &variant);
    void usePending();
    void updateQuality();
    void restart(const QString &reason);
    void stop();
    void setState(State state);
    void updateState();
    void applyVolume();

    std::shared_ptr<const PlayerChannel> channel_;
    PlayerOptions options_;
    std::shared_ptr<FrameSink> frames_;

    State state_ = State::Stopped;
    QString errorMessage_;
    std::vector<HlsVariant> variants_;

    std::unique_ptr<StreamPipeline> active_;
    /// Replaces the active one as soon as it's ready
    std::unique_ptr<StreamPipeline> pending_;

    /// Used to ignore responses to old requests
    int request_ = 0;
    int failures_ = 0;
    QTimer retryTimer_;
    QTimer stableTimer_;

    QSize visibleSize_;
    QTimer qualityTimer_;
    QElapsedTimer lastStall_;
    /// Automatic doesn't use anything better if the connection is too slow
    std::optional<int64_t> maxBandwidth_;
    QTimer maxBandwidthTimer_;
};

}  // namespace chatterino
