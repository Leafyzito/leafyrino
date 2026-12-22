// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "common/Channel.hpp"
#include "player/PlayerOptions.hpp"

#include <cstdint>
#include <memory>

namespace chatterino {

/// The channel of a split that plays a stream instead of showing a chat.
///
/// It never has any messages. The playback itself is owned by the split (see
/// PlayerView), so the same channel can be open more than once.
class PlayerChannel final : public Channel
{
public:
    enum class Platform : std::uint8_t {
        Twitch,
        Kick,
    };

    PlayerChannel(const QString &name, Platform platform);

    /// Returns the player for a Twitch or Kick chat, or nullptr if the channel
    /// has no stream that can be played.
    static std::shared_ptr<PlayerChannel> fromChat(const Channel &chat);

    /// Defaults to Twitch if the name is unknown
    static Platform platformFromString(QStringView name);
    static QString platformToString(Platform platform);

    Platform platform() const;

    /// The chat that belongs to this stream
    ChannelPtr chat() const;

    /// The page of the stream on Twitch or Kick
    QString streamUrl() const;

    const QString &getDisplayName() const override;
    const QString &getLocalizedName() const override;
    bool isEmpty() const override;
    bool canSendMessage() const override;
    bool isWritable() const override;
    bool isSameStream(const PlayerChannel &other) const;

private:
    Platform platform_;
    QString displayName_;
    QString localizedName_;
};

}  // namespace chatterino

Q_DECLARE_METATYPE(chatterino::PlayerChannel::Platform)
