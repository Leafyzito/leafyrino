// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "messages/search/ClientPredicate.hpp"

#include "messages/Message.hpp"
#include "Test.hpp"

using namespace chatterino;

using Status = Message::ClientDetectionStatus;

namespace {

bool matches(const QString &clients, Status status, bool negate = false)
{
    Message message;
    message.clientDetection = status;
    return ClientPredicate(clients, negate).appliesTo(message);
}

}  // namespace

TEST(ClientPredicate, Names)
{
    EXPECT_TRUE(matches("web", Status::Web));
    EXPECT_TRUE(matches("webchat", Status::Web));
    EXPECT_TRUE(matches("android", Status::Android));
    EXPECT_TRUE(matches("ios", Status::IOS));
    EXPECT_TRUE(matches("iPhone", Status::IOS));
    EXPECT_TRUE(matches("mobile", Status::MobileNew));
    EXPECT_TRUE(matches("abnormal", Status::Abnormal));
    EXPECT_TRUE(matches("unknown", Status::Unknown));

    EXPECT_FALSE(matches("web", Status::Android));
    EXPECT_FALSE(matches("toaster", Status::Web));
}

TEST(ClientPredicate, ListsAndNegation)
{
    EXPECT_TRUE(matches("web,android", Status::Android));
    EXPECT_FALSE(matches("web,android", Status::IOS));

    EXPECT_FALSE(matches("web", Status::Web, true));
    EXPECT_TRUE(matches("web", Status::IOS, true));
}
