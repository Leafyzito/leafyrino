// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "controllers/channelpoints/ChannelPointsChartStore.hpp"

#include "mocks/BaseApplication.hpp"
#include "Test.hpp"

#include <QFile>

using namespace chatterino;

namespace {

class ChannelPointsChartStoreTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        this->app.paths_.miscDirectory = this->app.settingsDir.path();
    }

    QList<qint64> balances(const QString &channelId)
    {
        QList<qint64> result;
        for (const auto &sample :
             ChannelPointsChartStore::samplesForChannel(channelId))
        {
            result.append(sample.balance);
        }
        return result;
    }

    void writeFile(const QByteArray &data)
    {
        QFile file(this->app.settingsDir.filePath("channel-points-chart.json"));
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(data);
    }

    mock::BaseApplication app;
};

}  // namespace

TEST_F(ChannelPointsChartStoreTest, RecordsChanges)
{
    ChannelPointsChartStore::recordSample("record-1", 100);
    ChannelPointsChartStore::recordSample("record-1", 100);
    ChannelPointsChartStore::recordSample("record-1", 150);
    ChannelPointsChartStore::recordSample("record-2", 7);
    ChannelPointsChartStore::recordSample("record-1", 100);

    EXPECT_EQ(this->balances("record-1"), (QList<qint64>{100, 150, 100}));
    EXPECT_EQ(this->balances("record-2"), QList<qint64>{7});
    EXPECT_TRUE(this->balances("record-3").isEmpty());
}

TEST_F(ChannelPointsChartStoreTest, IgnoresInvalidSamples)
{
    ChannelPointsChartStore::recordSample("", 100);
    ChannelPointsChartStore::recordSample("invalid", -1);

    EXPECT_TRUE(this->balances("").isEmpty());
    EXPECT_TRUE(this->balances("invalid").isEmpty());
}

TEST_F(ChannelPointsChartStoreTest, LoadsSortedAndSkipsBrokenEntries)
{
    this->writeFile(R"({"load": [
        {"t": "2026-06-02T00:00:00.000Z", "balance": 2},
        {"t": "2026-06-01T00:00:00.000Z", "balance": 1},
        {"t": "yesterday", "balance": 3},
        {"t": "2026-06-03T00:00:00.000Z"},
        "nonsense"
    ]})");

    EXPECT_EQ(this->balances("load"), (QList<qint64>{1, 2}));
}
