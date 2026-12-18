// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "controllers/commands/builtin/twitch/Pin.hpp"
#include "Test.hpp"

using namespace chatterino::commands;

TEST(PinCommand, ParseDuration)
{
    struct TestCase {
        QString input;
        int seconds;
    };

    // 0 means the message is pinned until it's unpinned
    const std::vector<TestCase> tests{
        {"60", 60},
        {"60s", 60},
        {"5m", 300},
        {"5 minutes", 300},
        {"30M", 1800},
        {" 10 min ", 600},
        {"0", 0},
        {"forever", 0},
        {"indefinite", 0},
        {"permanent", 0},

        // twitch only allows timed pins up to 30 minutes
        {"31m", 0},
        {"1h", 0},
        {"99999999999999999999", 0},
    };

    for (const auto &[input, seconds] : tests)
    {
        const auto result = parsePinDuration(input);
        EXPECT_TRUE(result.matched) << input;
        EXPECT_TRUE(result.error.isEmpty()) << input;
        EXPECT_EQ(result.durationSeconds, seconds) << input;
    }

    for (const auto *input : {"", "  ", "hello", "5 apples", "-5", "5m hi"})
    {
        EXPECT_FALSE(parsePinDuration(input).matched) << input;
    }
}

TEST(PinCommand, NormalizeDuration)
{
    EXPECT_EQ(normalizePinDuration(-1), 0);
    EXPECT_EQ(normalizePinDuration(0), 0);
    EXPECT_EQ(normalizePinDuration(60), 60);
    EXPECT_EQ(normalizePinDuration(1800), 1800);
    EXPECT_EQ(normalizePinDuration(1801), 0);
}
