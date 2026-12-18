// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "controllers/completion/CommandUsage.hpp"

#include "Test.hpp"

using namespace chatterino::completion;

namespace {

QString remaining(const QString &usage, const QString &arguments,
                  bool alternatives = false)
{
    return remainingCommandUsage(compileCommandUsage(usage, alternatives),
                                 arguments);
}

}  // namespace

TEST(CommandUsage, Split)
{
    EXPECT_EQ(splitCommandUsageFields("<user> [reason with spaces]"),
              (QStringList{"<user>", "[reason with spaces]"}));
    EXPECT_EQ(splitCommandUsageForms("<a|b> | <c>"),
              (QStringList{"<a|b>", "<c>"}));
}

TEST(CommandUsage, Positional)
{
    EXPECT_EQ(remaining("<user> [reason]", ""), "<user> [reason]");
    EXPECT_EQ(remaining("<user> [reason]", "forsen"), "[reason]");
    EXPECT_EQ(remaining("<user> [reason]", "forsen bad"), "");
    EXPECT_EQ(remaining("<user> [reason]", "\"still typing"), "");
}

TEST(CommandUsage, Pipes)
{
    const QString usage = "<title> | <choice 1> | <choice 2>";
    EXPECT_EQ(remaining(usage, ""), usage);
    EXPECT_EQ(remaining(usage, "Who wins?"), "| <choice 1> | <choice 2>");
    EXPECT_EQ(remaining(usage, "Who wins? |"), "<choice 1> | <choice 2>");
    EXPECT_EQ(remaining(usage, "Who wins? | me | you"), "");
}

TEST(CommandUsage, Named)
{
    const QString usage = "title:<text> [duration:<time>]";
    EXPECT_EQ(remaining(usage, ""), usage);
    EXPECT_EQ(remaining(usage, R"(title:"Who wins?")"), "[duration:<time>]");
    EXPECT_EQ(remaining(usage, "duration:5m"), "title:<text>");

    bool appendDirectly = false;
    EXPECT_EQ(remainingCommandUsage(compileCommandUsage(usage),
                                    "title:a duration:", &appendDirectly),
              "<time>");
    EXPECT_TRUE(appendDirectly);
}

TEST(CommandUsage, Alternatives)
{
    const QString usage = "add <name> | remove <name>";
    EXPECT_EQ(remaining(usage, "", true), usage);
    EXPECT_EQ(remaining(usage, "ADD ", true), "<name>");
    EXPECT_EQ(remaining(usage, "remove forsen", true), "");
    EXPECT_EQ(remaining(usage, "other", true), usage);
}
