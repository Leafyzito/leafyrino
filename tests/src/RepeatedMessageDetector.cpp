// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/repetitions/RepeatedMessageDetector.hpp"

#include "mocks/BaseApplication.hpp"
#include "singletons/Settings.hpp"
#include "Test.hpp"

using namespace chatterino;

namespace {

class RepeatedMessageDetectorTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        auto *settings = getSettings();
        settings->enableRepeatedMessageDetector.resetToDefaultValue();
        settings->repeatedMessagesRepetitionThreshold.resetToDefaultValue();
        settings->repeatedMessagesSensitivity.resetToDefaultValue();
        settings->repeatedMessagesIgnoreVips.resetToDefaultValue();
        settings->repeatedMessagesOnlyModChannels.resetToDefaultValue();
    }

    RepeatedMessageCheck make(const QString &message,
                              const QString &userID = "1")
    {
        return {
            .channelID = "11148817",
            .userID = userID,
            .messageID = QString::number(this->nextID_++),
            .message = message,
            .channelCanModerate = true,
        };
    }

    std::optional<int> send(const QString &message, const QString &userID = "1")
    {
        return this->detector.check(this->make(message, userID));
    }

    mock::BaseApplication app;
    RepeatedMessageDetector detector;

private:
    int nextID_ = 1;
};

}  // namespace

TEST_F(RepeatedMessageDetectorTest, CountsRepeats)
{
    EXPECT_EQ(this->send("buy followers now"), std::nullopt);
    EXPECT_EQ(this->send("buy followers now"), 2);
    EXPECT_EQ(this->send("buy followers now"), 3);

    // another user has their own count
    EXPECT_EQ(this->send("buy followers now", "2"), std::nullopt);
}

TEST_F(RepeatedMessageDetectorTest, IgnoresCaseSpacesAndBypassCharacters)
{
    EXPECT_EQ(this->send("Hello There"), std::nullopt);
    EXPECT_EQ(this->send("hello    there "), 2);
    EXPECT_EQ(this->send(QString("hello there ") + QChar(0x034F)), 3);
}

TEST_F(RepeatedMessageDetectorTest, StreakSurvivesTwoOtherMessages)
{
    this->send("buy followers now");
    EXPECT_EQ(this->send("buy followers now"), 2);

    EXPECT_EQ(this->send("xqcL"), std::nullopt);
    EXPECT_EQ(this->send("123456"), std::nullopt);
    EXPECT_EQ(this->send("buy followers now"), 3);

    EXPECT_EQ(this->send("xqcL"), std::nullopt);
    EXPECT_EQ(this->send("123456"), std::nullopt);
    EXPECT_EQ(this->send("something else"), std::nullopt);
    EXPECT_EQ(this->send("buy followers now"), std::nullopt);
}

TEST_F(RepeatedMessageDetectorTest, Sensitivity)
{
    // exact only
    getSettings()->repeatedMessagesSensitivity = 4;
    EXPECT_EQ(this->send("check out my channel"), std::nullopt);
    EXPECT_EQ(this->send("check out my channels"), std::nullopt);

    this->detector.clear();
    getSettings()->repeatedMessagesSensitivity = 2;
    EXPECT_EQ(this->send("check out my channel"), std::nullopt);
    EXPECT_EQ(this->send("check out my channels"), 2);
}

TEST_F(RepeatedMessageDetectorTest, Threshold)
{
    getSettings()->repeatedMessagesRepetitionThreshold = 3;
    EXPECT_EQ(this->send("a message"), std::nullopt);
    EXPECT_EQ(this->send("a message"), std::nullopt);
    EXPECT_EQ(this->send("a message"), 3);
}

TEST_F(RepeatedMessageDetectorTest, SameMessageOnlyCountsOnce)
{
    auto check = this->make("a message");
    EXPECT_EQ(this->detector.check(check), std::nullopt);
    EXPECT_EQ(this->detector.check(check), std::nullopt);
    EXPECT_EQ(this->send("a message"), 2);
}

TEST_F(RepeatedMessageDetectorTest, SkippedSenders)
{
    auto twice = [&](auto change) {
        this->detector.clear();
        auto first = this->make("a message");
        auto second = this->make("a message");
        change(first);
        change(second);
        this->detector.check(first);
        return this->detector.check(second);
    };

    EXPECT_EQ(twice([](auto &) {}), 2);
    EXPECT_EQ(twice([](auto &c) {
                  c.senderIsModerator = true;
              }),
              std::nullopt);
    EXPECT_EQ(twice([](auto &c) {
                  c.senderIsBroadcaster = true;
              }),
              std::nullopt);
    EXPECT_EQ(twice([](auto &c) {
                  c.historical = true;
              }),
              std::nullopt);

    auto vip = [](auto &c) {
        c.senderIsVip = true;
    };
    EXPECT_EQ(twice(vip), 2);
    getSettings()->repeatedMessagesIgnoreVips = true;
    EXPECT_EQ(twice(vip), std::nullopt);

    auto notModerated = [](auto &c) {
        c.channelCanModerate = false;
    };
    EXPECT_EQ(twice(notModerated), std::nullopt);
    getSettings()->repeatedMessagesOnlyModChannels = false;
    EXPECT_EQ(twice(notModerated), 2);

    getSettings()->enableRepeatedMessageDetector = false;
    EXPECT_EQ(twice([](auto &) {}), std::nullopt);
}
