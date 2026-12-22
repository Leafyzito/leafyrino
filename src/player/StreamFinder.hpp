// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "player/HlsPlaylist.hpp"
#include "player/PlayerChannel.hpp"
#include "util/Expected.hpp"

#include <QString>

#include <cstdint>
#include <functional>
#include <vector>

class QObject;

namespace chatterino {

struct StreamError {
    enum class Kind : std::uint8_t {
        /// Not live at the moment
        Offline,
        /// Trying again won't help (e.g. it's only for subscribers)
        Unavailable,
        /// Something went wrong, trying again might help
        Other,
    };

    Kind kind = Kind::Other;
    /// Shown to the user
    QString message;
};

using StreamResult = Expected<std::vector<HlsVariant>, StreamError>;

/// Finds the qualities of a live stream.
///
/// Twitch streams are requested as the user if they saved their login. This is
/// needed to watch streams that are only for subscribers, and subscribers don't
/// get ads that way.
///
/// @param caller The callback isn't called if this is destroyed
void findStream(const PlayerChannel &channel, QObject *caller,
                std::function<void(StreamResult)> callback);

/// Turns Twitch's error response into something to show to the user
StreamError parseTwitchStreamError(int status, const QByteArray &body);

}  // namespace chatterino
