// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "player/StreamBuffer.hpp"

#include "Test.hpp"

#include <algorithm>
#include <chrono>
#include <future>

using namespace chatterino;
using namespace std::chrono_literals;

namespace {

struct ReadResult {
    /// -1 is an error, 0 is the end
    qint64 size = 0;
    QByteArray data;
};

std::future<ReadResult> readLater(StreamBuffer &buffer, qint64 maxSize)
{
    return std::async(std::launch::async, [&buffer, maxSize] {
        QByteArray data(maxSize, '\0');
        const auto size = buffer.read(data.data(), maxSize);
        data.truncate(std::max<qint64>(size, 0));
        return ReadResult{.size = size, .data = data};
    });
}

}  // namespace

TEST(StreamBuffer, ReadAcrossChunks)
{
    StreamBuffer buffer;
    buffer.append("abc");
    buffer.append("");
    buffer.append("defg");
    buffer.finish();

    EXPECT_TRUE(buffer.isSequential());
    EXPECT_EQ(buffer.bytesAvailable(), 7);
    EXPECT_FALSE(buffer.atEnd());

    EXPECT_EQ(buffer.read(2), "ab");
    EXPECT_EQ(buffer.bytesAvailable(), 5);

    QByteArray rest;
    while (!buffer.atEnd())
    {
        rest += buffer.read(100);
    }
    EXPECT_EQ(rest, "cdefg");
    EXPECT_EQ(buffer.read(1), "");
}

TEST(StreamBuffer, WaitForData)
{
    StreamBuffer buffer;
    auto result = readLater(buffer, 3);
    EXPECT_EQ(result.wait_for(50ms), std::future_status::timeout);

    buffer.append("abc");
    ASSERT_EQ(result.wait_for(5s), std::future_status::ready);
    EXPECT_EQ(result.get().data, "abc");
    EXPECT_FALSE(buffer.atEnd());
}

TEST(StreamBuffer, FinishWhileWaiting)
{
    StreamBuffer buffer;
    auto result = readLater(buffer, 3);
    EXPECT_EQ(result.wait_for(50ms), std::future_status::timeout);

    buffer.finish();
    ASSERT_EQ(result.wait_for(5s), std::future_status::ready);
    EXPECT_EQ(result.get().size, 0);
    EXPECT_TRUE(buffer.atEnd());

    // too late
    buffer.append("abc");
    EXPECT_TRUE(buffer.atEnd());
}

TEST(StreamBuffer, AbortWhileWaiting)
{
    StreamBuffer buffer;
    auto result = readLater(buffer, 3);
    EXPECT_EQ(result.wait_for(50ms), std::future_status::timeout);

    buffer.abort();
    ASSERT_EQ(result.wait_for(5s), std::future_status::ready);
    EXPECT_EQ(result.get().size, 0);
    EXPECT_TRUE(buffer.atEnd());
}

TEST(StreamBuffer, AbortDropsData)
{
    StreamBuffer buffer;
    buffer.append("abc");
    buffer.abort();
    EXPECT_TRUE(buffer.atEnd());
    EXPECT_EQ(buffer.bytesAvailable(), 0);
    EXPECT_EQ(buffer.read(3), "");
}
