// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "player/HlsPlaylist.hpp"

#include <QByteArray>
#include <QObject>
#include <QTimer>
#include <QUrl>

#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>

namespace chatterino {

/// Downloads one quality of a live stream.
///
/// This starts close to the live edge and emits the segments in order.
class HlsSource final : public QObject
{
    Q_OBJECT

public:
    explicit HlsSource(QUrl playlistUrl, QObject *parent = nullptr);

    void start();

Q_SIGNALS:
    /// @param header Must be decoded before the segment (can be empty)
    void segmentLoaded(const chatterino::HlsSegment &segment,
                       const QByteArray &header, const QByteArray &data);
    /// The guessed duration of a segment that was already loaded was wrong
    void durationCorrected(int64_t sequence, double difference);
    /// The broadcaster stopped the stream. All segments were loaded.
    void ended();
    /// The stream can't be loaded anymore
    void failed(const QString &reason);

private:
    struct Download {
        HlsSegment segment;
        QByteArray data;
        int attempts = 0;
        bool started = false;
        bool done = false;
        bool skipped = false;
    };

    void loadPlaylist();
    void handlePlaylist(const HlsMediaPlaylist &playlist);
    void correctDurations(const HlsMediaPlaylist &playlist);
    void loadSegments();
    void loadSegment(int64_t sequence);
    void loadHeader(const QUrl &url);
    void segmentFailed(int64_t sequence);
    void emitLoaded();
    void fail(const QString &reason);

    Download *findDownload(int64_t sequence);

    QUrl playlistUrl_;
    QTimer pollTimer_;
    int playlistFailures_ = 0;

    /// Sequence number of the next segment we haven't seen yet
    std::optional<int64_t> nextSequence_;
    std::deque<Download> downloads_;
    /// Sequence numbers and durations of segments that were still being created
    std::map<int64_t, double> guessedDurations_;
    /// Segments are missing before the next one
    bool gap_ = false;

    QUrl headerUrl_;
    QByteArray header_;
    int headerAttempts_ = 0;
    bool loadingHeader_ = false;

    bool streamEnded_ = false;
    bool stopped_ = false;
};

}  // namespace chatterino
