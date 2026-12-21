// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "player/PlayerChannel.hpp"

#include "common/WindowDescriptors.hpp"
#include "player/StreamFinder.hpp"
#include "Test.hpp"

#include <QJsonDocument>
#include <QJsonObject>

using namespace chatterino;
using namespace Qt::Literals;

TEST(PlayerChannel, Properties)
{
    const PlayerChannel twitch(u" Forsen "_s, PlayerChannel::Platform::Twitch);
    EXPECT_EQ(twitch.getType(), Channel::Type::Player);
    EXPECT_EQ(twitch.getName(), u"forsen");
    EXPECT_EQ(twitch.getDisplayName(), u"Forsen");
    EXPECT_EQ(twitch.getLocalizedName(), u"Forsen (player)");
    EXPECT_EQ(twitch.streamUrl(), u"https://www.twitch.tv/forsen");
    EXPECT_FALSE(twitch.isEmpty());
    EXPECT_FALSE(twitch.canSendMessage());
    EXPECT_FALSE(twitch.isTwitchChannel());
    EXPECT_FALSE(twitch.isKickChannel());

    const PlayerChannel kick(u"some_one"_s, PlayerChannel::Platform::Kick);
    EXPECT_EQ(kick.streamUrl(), u"https://kick.com/some-one");

    EXPECT_TRUE(twitch.isSameStream(
        PlayerChannel(u"FORSEN"_s, PlayerChannel::Platform::Twitch)));
    EXPECT_FALSE(twitch.isSameStream(
        PlayerChannel(u"forsen"_s, PlayerChannel::Platform::Kick)));
    EXPECT_FALSE(twitch.isSameStream(kick));
}

TEST(PlayerChannel, FromChat)
{
    const auto twitch =
        PlayerChannel::fromChat(Channel(u"forsen"_s, Channel::Type::Twitch));
    ASSERT_NE(twitch, nullptr);
    EXPECT_EQ(twitch->platform(), PlayerChannel::Platform::Twitch);
    EXPECT_EQ(twitch->getName(), u"forsen");

    const auto kick =
        PlayerChannel::fromChat(Channel(u"xqc"_s, Channel::Type::Kick));
    ASSERT_NE(kick, nullptr);
    EXPECT_EQ(kick->platform(), PlayerChannel::Platform::Kick);

    for (auto type : {
             Channel::Type::None,
             Channel::Type::TwitchWhispers,
             Channel::Type::TwitchMentions,
             Channel::Type::TwitchLive,
             Channel::Type::TwitchAutomod,
             Channel::Type::YouTube,
             Channel::Type::Multi,
             Channel::Type::Player,
         })
    {
        EXPECT_EQ(PlayerChannel::fromChat(Channel(u"name"_s, type)), nullptr)
            << int(type);
    }
    EXPECT_EQ(PlayerChannel::fromChat(Channel({}, Channel::Type::Twitch)),
              nullptr);
}

TEST(PlayerChannel, SaveInLayout)
{
    SplitDescriptor descriptor;
    descriptor.setChannel({std::make_shared<PlayerChannel>(
        u"xqc"_s, PlayerChannel::Platform::Kick)});
    descriptor.playerOptions = PlayerOptions{
        .quality = u"720p60"_s,
        .volume = 25,
        .muted = true,
    };

    const auto json = descriptor.toJson();
    const auto expected = QJsonObject{
        {"type", "player"},    {"name", "xqc"}, {"platform", "kick"},
        {"quality", "720p60"}, {"volume", 25},  {"muted", true},
    };
    EXPECT_EQ(json["data"].toObject(), expected);

    const auto loaded = SplitDescriptor::loadFromJSON(json);
    EXPECT_EQ(loaded.type_, u"player");
    EXPECT_EQ(loaded.channelName_, u"xqc");
    EXPECT_EQ(loaded.playerPlatform, PlayerChannel::Platform::Kick);
    EXPECT_EQ(loaded.playerOptions, descriptor.playerOptions);
}

TEST(PlayerChannel, LoadBrokenLayout)
{
    const auto loaded = SplitDescriptor::loadFromJSON({
        {"data",
         QJsonObject{
             {"type", "player"},
             {"name", "forsen"},
             {"platform", "unknown"},
             {"volume", 9000},
         }},
    });
    EXPECT_EQ(loaded.playerPlatform, PlayerChannel::Platform::Twitch);
    ASSERT_TRUE(loaded.playerOptions.has_value());
    EXPECT_EQ(loaded.playerOptions->volume, 100);
    EXPECT_EQ(loaded.playerOptions->quality, u"");
    EXPECT_FALSE(loaded.playerOptions->muted);

    // chats don't have any
    const auto chat = SplitDescriptor::loadFromJSON({
        {"data", QJsonObject{{"type", "twitch"}, {"name", "forsen"}}},
    });
    EXPECT_FALSE(chat.playerOptions.has_value());
    EXPECT_FALSE(chat.toJson()["data"].toObject().contains("volume"));
}

TEST(PlayerChannel, TwitchErrors)
{
    using Kind = StreamError::Kind;

    EXPECT_EQ(parseTwitchStreamError(404, "[]").kind, Kind::Offline);
    EXPECT_EQ(
        parseTwitchStreamError(
            403,
            R"([{"type":"error","error_code":"unauthorized_entitlements"}])")
            .kind,
        Kind::Unavailable);
    EXPECT_EQ(parseTwitchStreamError(403, "garbage").kind, Kind::Unavailable);
    EXPECT_EQ(parseTwitchStreamError(500, "").kind, Kind::Other);
    EXPECT_EQ(parseTwitchStreamError(0, "").kind, Kind::Other);
}
