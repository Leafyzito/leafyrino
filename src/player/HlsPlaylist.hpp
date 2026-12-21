// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QString>
#include <QStringView>
#include <QUrl>

#include <cstdint>
#include <optional>
#include <vector>

namespace chatterino {

/// One quality of a stream
struct HlsVariant {
    /// Unique in the playlist, e.g. "1080p60" or "audio_only"
    QString name;
    QUrl url;
    int width = 0;
    int height = 0;
    double frameRate = 0;
    int64_t bandwidth = 0;

    bool isAudioOnly() const
    {
        return this->height == 0;
    }

    bool operator==(const HlsVariant &) const = default;
};

struct HlsSegment {
    int64_t sequence = 0;
    QUrl url;
    /// The header (EXT-X-MAP) that's needed to decode this segment. This is
    /// empty for MPEG-TS, where segments can be decoded on their own.
    QUrl header;
    /// In seconds. This is only a guess if the segment is still being created.
    double duration = 0;
    /// The timestamps or the encoding changed compared to the last segment
    bool discontinuity = false;
    bool isAd = false;

    bool operator==(const HlsSegment &) const = default;
};

struct HlsMediaPlaylist {
    std::vector<HlsSegment> segments;
    /// Number of segments at the end that are still being created
    size_t nPrefetch = 0;
    bool ended = false;
};

/// Parses the list of qualities. They're sorted from best to worst.
///
/// Only qualities every system can decode are included (H.264 and AAC).
std::vector<HlsVariant> parseHlsVariants(QStringView text, const QUrl &baseUrl);

/// Parses the segments of a single quality
std::optional<HlsMediaPlaylist> parseHlsMediaPlaylist(QStringView text,
                                                      const QUrl &baseUrl);

/// Picks the quality to play.
///
/// @param variants Sorted from best to worst
/// @param preferred Name of the preferred quality, or empty for automatic
/// @param visibleHeight Height of the player in pixels, 0 if it's hidden.
///                      Automatic picks the smallest quality that fills it.
/// @param maxBandwidth Automatic doesn't pick anything above this if it's set
/// @returns nullptr if there are no variants
const HlsVariant *pickHlsVariant(const std::vector<HlsVariant> &variants,
                                 QStringView preferred, int visibleHeight,
                                 std::optional<int64_t> maxBandwidth);

}  // namespace chatterino
