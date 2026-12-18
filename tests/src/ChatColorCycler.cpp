// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/ChatColorCycler.hpp"

#include "controllers/accounts/AccountController.hpp"
#include "messages/Message.hpp"
#include "mocks/BaseApplication.hpp"
#include "mocks/Helix.hpp"
#include "mocks/Logging.hpp"
#include "mocks/TwitchIrcServer.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "singletons/Settings.hpp"
#include "Test.hpp"

#include <QColor>
#include <QtCore/qtestsupport_core.h>

using namespace chatterino;

using ::testing::_;
using ::testing::NiceMock;

namespace {

const QString SETTINGS = R"!({
    "accounts": {
        "uid117166826": {
            "username": "testaccount_420",
            "userID": "117166826",
            "clientID": "abc",
            "oauthToken": "def"
        },
        "current": "testaccount_420"
    }
})!";

class MockApplication : public mock::BaseApplication
{
public:
    MockApplication()
        : mock::BaseApplication(SETTINGS)
    {
    }

    AccountController *getAccounts() override
    {
        return &this->accounts;
    }

    ITwitchIrcServer *getTwitch() override
    {
        return &this->twitch;
    }

    ILogging *getChatLogger() override
    {
        return &this->logging;
    }

    mock::EmptyLogging logging;
    AccountController accounts;
    mock::MockTwitchIrcServer twitch;
};

class ChatColorCyclerTest : public ::testing::Test
{
protected:
    enum class Reply { Success, InvalidColor, MissingScope, Never };

    void SetUp() override
    {
        initializeHelix(&this->helix);
        ON_CALL(this->helix, updateUserChatColor)
            .WillByDefault([this](const auto &userID, const auto &color,
                                  auto success, auto failure) {
                EXPECT_EQ(userID, "117166826");
                this->colors.append(color);
                switch (this->reply)
                {
                    case Reply::Success:
                        success();
                        break;
                    case Reply::InvalidColor:
                        failure(HelixUpdateUserChatColorError::InvalidColor,
                                "");
                        break;
                    case Reply::MissingScope:
                        failure(HelixUpdateUserChatColorError::UserMissingScope,
                                "");
                        break;
                    case Reply::Never:
                        break;
                }
            });

        this->app.accounts.load();
        this->channel = std::make_shared<TwitchChannel>("pajlada");

        getSettings()->cycleChatColor = true;
        getSettings()->chatColorCycleMode = QString("inorder");
        this->setColors({"red", "blue"});
    }

    void TearDown() override
    {
        this->channel.reset();
    }

    void setColors(const QStringList &colors)
    {
        getSettings()->chatColorCycleColors = colors;
    }

    void send()
    {
        this->cycler.onMessageSent(this->channel);
    }

    /// The color is changed at most once per second
    void sendAfterCooldown()
    {
        QTest::qWait(1010);
        this->send();
    }

    MockApplication app;
    NiceMock<mock::Helix> helix;
    std::shared_ptr<TwitchChannel> channel;
    ChatColorCycler cycler;
    QStringList colors;
    Reply reply = Reply::Success;
};

}  // namespace

TEST_F(ChatColorCyclerTest, Disabled)
{
    getSettings()->cycleChatColor = false;
    this->send();
    EXPECT_TRUE(this->colors.isEmpty());
}

TEST_F(ChatColorCyclerTest, InOrder)
{
    this->send();
    this->sendAfterCooldown();
    this->sendAfterCooldown();
    EXPECT_EQ(this->colors, (QStringList{"red", "blue", "red"}));
}

TEST_F(ChatColorCyclerTest, FastMessagesChangeTheColorOnce)
{
    this->send();
    this->send();
    this->send();
    EXPECT_EQ(this->colors, QStringList{"red"});
}

TEST_F(ChatColorCyclerTest, WaitsForTheLastChange)
{
    this->reply = Reply::Never;
    this->send();
    this->sendAfterCooldown();
    EXPECT_EQ(this->colors, QStringList{"red"});
}

TEST_F(ChatColorCyclerTest, RandomNeverRepeats)
{
    getSettings()->chatColorCycleMode = QString("random");
    this->send();
    this->sendAfterCooldown();
    ASSERT_EQ(this->colors.size(), 2);
    EXPECT_NE(this->colors[0], this->colors[1]);
}

TEST_F(ChatColorCyclerTest, Rainbow)
{
    getSettings()->chatColorCycleMode = QString("rainbow");
    this->send();
    this->sendAfterCooldown();
    EXPECT_EQ(this->colors, (QStringList{"#FF6600", "#FFCC00"}));
    EXPECT_EQ(this->app.accounts.twitch.getCurrent()->color(),
              QColor("#FFCC00"));
}

TEST_F(ChatColorCyclerTest, SkipsCustomColorsWithoutTurbo)
{
    this->setColors({"#123456", "blue"});
    this->reply = Reply::InvalidColor;
    this->send();
    ASSERT_EQ(this->channel->countMessages(), 1);
    EXPECT_TRUE(this->channel->getLastMessage()->messageText.contains(
        "Custom colors need Turbo or Prime"));

    this->reply = Reply::Success;
    this->sendAfterCooldown();
    EXPECT_EQ(this->colors, (QStringList{"#123456", "blue"}));
    EXPECT_EQ(this->channel->countMessages(), 1);
}

TEST_F(ChatColorCyclerTest, StopsWithoutTheScope)
{
    this->reply = Reply::MissingScope;
    this->send();
    this->sendAfterCooldown();
    EXPECT_EQ(this->colors, QStringList{"red"});
    ASSERT_EQ(this->channel->countMessages(), 1);
    EXPECT_TRUE(this->channel->getLastMessage()->messageText.contains(
        "Re-login with your account"));
}
