// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "player/PlayerChannel.hpp"

#include "Application.hpp"
#include "providers/kick/KickApi.hpp"
#include "providers/kick/KickChatServer.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"

#include <QStringBuilder>

namespace chatterino {

using namespace Qt::Literals;

PlayerChannel::PlayerChannel(const QString &name, Platform platform)
    : Channel(name.trimmed().toLower(), Type::Player)
    , platform_(platform)
    , displayName_(name.trimmed())
{
    if (!this->displayName_.isEmpty())
    {
        this->localizedName_ = this->displayName_ % u" (player)";
    }
}

std::shared_ptr<PlayerChannel> PlayerChannel::fromChat(const Channel &chat)
{
    if (chat.isEmpty())
    {
        return nullptr;
    }

    // not isTwitchChannel(), because that includes channels like /whispers
    if (chat.getType() == Type::Twitch)
    {
        return std::make_shared<PlayerChannel>(chat.getName(),
                                               Platform::Twitch);
    }
    if (chat.getType() == Type::Kick)
    {
        return std::make_shared<PlayerChannel>(chat.getName(), Platform::Kick);
    }

    return nullptr;
}

PlayerChannel::Platform PlayerChannel::platformFromString(QStringView name)
{
    if (name.compare(u"kick", Qt::CaseInsensitive) == 0)
    {
        return Platform::Kick;
    }
    return Platform::Twitch;
}

QString PlayerChannel::platformToString(Platform platform)
{
    switch (platform)
    {
        case Platform::Twitch:
            return u"twitch"_s;
        case Platform::Kick:
            return u"kick"_s;
    }
    return u"twitch"_s;
}

PlayerChannel::Platform PlayerChannel::platform() const
{
    return this->platform_;
}

ChannelPtr PlayerChannel::chat() const
{
    if (this->platform_ == Platform::Kick)
    {
        return getApp()->getKickChatServer()->getOrCreate(this->getName());
    }
    return getApp()->getTwitch()->getOrAddChannel(this->getName());
}

QString PlayerChannel::streamUrl() const
{
    if (this->platform_ == Platform::Kick)
    {
        return u"https://kick.com/" % KickApi::slugify(this->getName());
    }
    return u"https://www.twitch.tv/" % this->getName();
}

const QString &PlayerChannel::getDisplayName() const
{
    return this->displayName_;
}

const QString &PlayerChannel::getLocalizedName() const
{
    return this->localizedName_;
}

bool PlayerChannel::isEmpty() const
{
    return this->getName().isEmpty();
}

bool PlayerChannel::canSendMessage() const
{
    return false;
}

bool PlayerChannel::isWritable() const
{
    return false;
}

bool PlayerChannel::isSameStream(const PlayerChannel &other) const
{
    return this->platform_ == other.platform_ &&
           this->getName() == other.getName();
}

}  // namespace chatterino
