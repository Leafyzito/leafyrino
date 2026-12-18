// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/ChatBadgeCycler.hpp"

#include "providers/twitch/api/TwitchGql.hpp"
#include "singletons/Settings.hpp"
#include "Test.hpp"

#include <QSet>

using namespace chatterino;

namespace {

const QVector<GqlBadge> BADGES{
    {.setID = "premium", .version = "1"},
    {.setID = "turbo", .version = "1"},
    {.setID = "clips-leader", .version = "1"},
    {.setID = "clips-leader", .version = "2"},
};

QString next(const QVector<GqlBadge> &available, const QStringList &picked,
             const QString &current,
             ChatBadgeCycleMode mode = ChatBadgeCycleMode::InOrder)
{
    const auto badge = nextChatBadge(available, picked, current, mode);
    return badge ? chatBadgeCycleID(*badge) : QString();
}

}  // namespace

TEST(ChatBadgeCycler, InOrder)
{
    // all badges
    EXPECT_EQ(next(BADGES, {}, "premium/1"), "turbo/1");
    EXPECT_EQ(next(BADGES, {}, "clips-leader/1"), "clips-leader/2");
    EXPECT_EQ(next(BADGES, {}, "clips-leader/2"), "premium/1");

    // no badge, or one that isn't available
    EXPECT_EQ(next(BADGES, {}, "/"), "premium/1");
    EXPECT_EQ(next(BADGES, {}, "gone/1"), "premium/1");

    // only picked badges, in twitch's order
    const QStringList picked{"clips-leader/2", "turbo/1"};
    EXPECT_EQ(next(BADGES, picked, "premium/1"), "turbo/1");
    EXPECT_EQ(next(BADGES, picked, "turbo/1"), "clips-leader/2");
    EXPECT_EQ(next(BADGES, picked, "clips-leader/2"), "turbo/1");
}

TEST(ChatBadgeCycler, Random)
{
    QSet<QString> seen;
    for (int i = 0; i < 500; ++i)
    {
        seen.insert(next(BADGES, {}, "turbo/1", ChatBadgeCycleMode::Random));
    }
    EXPECT_EQ(seen,
              (QSet<QString>{"premium/1", "clips-leader/1", "clips-leader/2"}));

    const QStringList picked{"turbo/1", "premium/1"};
    for (int i = 0; i < 50; ++i)
    {
        EXPECT_EQ(next(BADGES, picked, "turbo/1", ChatBadgeCycleMode::Random),
                  "premium/1");
    }
}

TEST(ChatBadgeCycler, NothingToChangeTo)
{
    for (const auto mode :
         {ChatBadgeCycleMode::InOrder, ChatBadgeCycleMode::Random})
    {
        EXPECT_EQ(next({}, {}, "/", mode), "");
        EXPECT_EQ(next(BADGES, {"turbo/1"}, "turbo/1", mode), "");
        EXPECT_EQ(next(BADGES, {"turbo/1"}, "premium/1", mode), "turbo/1");
    }
}

TEST(ChatBadgeCycler, PickedByAnotherAccount)
{
    // none of these are ours, so it's the same as picking nothing
    EXPECT_EQ(next(BADGES, {"staff/1"}, "premium/1"), "turbo/1");
}
