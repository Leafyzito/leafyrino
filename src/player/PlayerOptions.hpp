// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QString>

namespace chatterino {

/// Whether this build can play streams (see CHATTERINO_STREAM_PLAYER)
#ifdef CHATTERINO_WITH_STREAM_PLAYER
inline constexpr bool HAVE_STREAM_PLAYER = true;
#else
inline constexpr bool HAVE_STREAM_PLAYER = false;
#endif

/// What a player split remembers across restarts
struct PlayerOptions {
    /// Name of the preferred quality (e.g. "720p60"), empty for automatic
    QString quality;
    /// 0 to 100
    int volume = 50;
    bool muted = false;

    bool operator==(const PlayerOptions &) const = default;
};

}  // namespace chatterino
