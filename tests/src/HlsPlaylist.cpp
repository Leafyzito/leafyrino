// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "player/HlsPlaylist.hpp"

#include "Test.hpp"

using namespace chatterino;
using namespace Qt::Literals;

namespace {

const QUrl BASE_URL(u"https://example.com/live/master.m3u8"_s);

HlsVariant makeVariant(const QString &name, int height, double frameRate,
                       int64_t bandwidth)
{
    return {
        .name = name,
        .url = {},
        .width = height * 16 / 9,
        .height = height,
        .frameRate = frameRate,
        .bandwidth = bandwidth,
    };
}

const std::vector<HlsVariant> VARIANTS{
    makeVariant(u"1080p60"_s, 1080, 60, 8'000'000),
    makeVariant(u"720p60"_s, 720, 60, 3'400'000),
    makeVariant(u"480p"_s, 480, 30, 1'400'000),
    makeVariant(u"160p"_s, 160, 30, 300'000),
    makeVariant(u"audio_only"_s, 0, 0, 160'000),
};

QString pick(QStringView preferred, int visibleHeight,
             std::optional<int64_t> maxBandwidth = std::nullopt)
{
    const auto *variant =
        pickHlsVariant(VARIANTS, preferred, visibleHeight, maxBandwidth);
    return variant ? variant->name : QString{};
}

}  // namespace

TEST(HlsPlaylist, ParseVariants)
{
    // The order is mixed up, "1080p60" is there twice and one can't be decoded
    const auto variants = parseHlsVariants(uR"m3u8(#EXTM3U
#EXT-X-TWITCH-INFO:NODE="abc",SUPPRESS="true"
#EXT-X-MEDIA:TYPE=VIDEO,GROUP-ID="chunked",NAME="1080p60 (source)",AUTOSELECT=YES,DEFAULT=YES
#EXT-X-STREAM-INF:BANDWIDTH=8534030,RESOLUTION=1920x1080,CODECS="avc1.64002A,mp4a.40.2",VIDEO="chunked",FRAME-RATE=60.000
https://video.example.com/chunked.m3u8
#EXT-X-STREAM-INF:BANDWIDTH=160000,CODECS="mp4a.40.2",VIDEO="audio_only"
https://video.example.com/audio.m3u8
#EXT-X-STREAM-INF:BANDWIDTH=6000000,RESOLUTION=1920x1080,CODECS="avc1.64002A,mp4a.40.2",FRAME-RATE=59.940
https://video.example.com/1080p60.m3u8
#EXT-X-STREAM-INF:BANDWIDTH=9000000,RESOLUTION=2560x1440,CODECS="hvc1.1.6.L150.90,mp4a.40.2",FRAME-RATE=60.000
https://video.example.com/1440p60.m3u8
#EXT-X-STREAM-INF:BANDWIDTH=1427999,RESOLUTION=852x480,CODECS="avc1.4D401F,mp4a.40.2",FRAME-RATE=30.000
480/index.m3u8
)m3u8",
                                           BASE_URL);

    ASSERT_EQ(variants.size(), 3);

    EXPECT_EQ(variants[0].name, u"1080p60");
    EXPECT_EQ(variants[0].url.toString(),
              u"https://video.example.com/chunked.m3u8");
    EXPECT_EQ(variants[0].width, 1920);
    EXPECT_EQ(variants[0].height, 1080);
    EXPECT_EQ(variants[0].bandwidth, 8534030);

    EXPECT_EQ(variants[1].name, u"480p");
    EXPECT_EQ(variants[1].url.toString(),
              u"https://example.com/live/480/index.m3u8");

    EXPECT_EQ(variants[2].name, u"audio_only");
    EXPECT_TRUE(variants[2].isAudioOnly());
}

TEST(HlsPlaylist, ParseVariantsInvalid)
{
    EXPECT_TRUE(parseHlsVariants(u"", BASE_URL).empty());
    EXPECT_TRUE(parseHlsVariants(u"<html></html>", BASE_URL).empty());
    EXPECT_TRUE(
        parseHlsVariants(u"#EXTM3U\n#EXT-X-STREAM-INF:", BASE_URL).empty());
    EXPECT_TRUE(
        parseHlsVariants(u"#EXTM3U\n#EXT-X-STREAM-INF:CODECS=\"a\n", BASE_URL)
            .empty());
}

TEST(HlsPlaylist, ParseTwitchMedia)
{
    const auto playlist = parseHlsMediaPlaylist(uR"(#EXTM3U
#EXT-X-VERSION:6
#EXT-X-TARGETDURATION:6
#EXT-X-MEDIA-SEQUENCE:9126
#EXT-X-MAP:URI="https://video.example.com/init.mp4"
#EXT-X-PROGRAM-DATE-TIME:2026-12-21T14:00:00.000Z
#EXTINF:2.000,live
https://video.example.com/9126.mp4
#EXTINF:2.002,live
https://video.example.com/9127.mp4
#EXT-X-TWITCH-PREFETCH:https://video.example.com/9128.mp4
#EXT-X-TWITCH-PREFETCH:https://video.example.com/9129.mp4
)",
                                                BASE_URL);

    ASSERT_TRUE(playlist.has_value());
    ASSERT_EQ(playlist->segments.size(), 4);
    EXPECT_EQ(playlist->nPrefetch, 2);
    EXPECT_FALSE(playlist->ended);

    for (size_t i = 0; i < playlist->segments.size(); i++)
    {
        const auto &segment = playlist->segments[i];
        EXPECT_EQ(segment.sequence, 9126 + int64_t(i));
        EXPECT_EQ(segment.url.toString(),
                  u"https://video.example.com/%1.mp4"_s.arg(9126 + i));
        EXPECT_EQ(segment.header.toString(),
                  u"https://video.example.com/init.mp4");
        EXPECT_FALSE(segment.discontinuity);
        EXPECT_FALSE(segment.isAd);
    }
    EXPECT_DOUBLE_EQ(playlist->segments[0].duration, 2);
    EXPECT_DOUBLE_EQ(playlist->segments[1].duration, 2.002);
    EXPECT_DOUBLE_EQ(playlist->segments[3].duration, 2.002);
}

TEST(HlsPlaylist, ParseTwitchAds)
{
    const auto playlist = parseHlsMediaPlaylist(uR"(#EXTM3U
#EXT-X-MEDIA-SEQUENCE:10
#EXT-X-DATERANGE:ID="stitched-ad-1",CLASS="twitch-stitched-ad",START-DATE="2026-12-21T14:00:02.000Z",DURATION=4.000,X-TV-TWITCH-AD-ROLL-TYPE="PREROLL"
#EXT-X-DATERANGE:ID="source-1",CLASS="twitch-stream-source",START-DATE="2026-12-21T14:00:00.000Z",END-ON-NEXT=YES
#EXT-X-MAP:URI="live.mp4"
#EXT-X-PROGRAM-DATE-TIME:2026-12-21T14:00:00.000Z
#EXTINF:2.000,live
10.mp4
#EXT-X-DISCONTINUITY
#EXT-X-MAP:URI="ad.mp4"
#EXT-X-PROGRAM-DATE-TIME:2026-12-21T14:00:02.000Z
#EXTINF:2.000,
11.mp4
#EXTINF:2.000,Amazon|123|456
12.mp4
#EXT-X-DISCONTINUITY
#EXT-X-MAP:URI="live.mp4"
#EXT-X-PROGRAM-DATE-TIME:2026-12-21T14:00:06.000Z
#EXTINF:2.000,live
13.mp4
)",
                                                BASE_URL);

    ASSERT_TRUE(playlist.has_value());
    const auto &segments = playlist->segments;
    ASSERT_EQ(segments.size(), 4);

    EXPECT_FALSE(segments[0].isAd);
    EXPECT_TRUE(segments[1].isAd);
    EXPECT_TRUE(segments[2].isAd);
    EXPECT_FALSE(segments[3].isAd);

    EXPECT_FALSE(segments[0].discontinuity);
    EXPECT_TRUE(segments[1].discontinuity);
    EXPECT_FALSE(segments[2].discontinuity);
    EXPECT_TRUE(segments[3].discontinuity);

    EXPECT_EQ(segments[1].header.toString(),
              u"https://example.com/live/ad.mp4");
    EXPECT_EQ(segments[3].header.toString(),
              u"https://example.com/live/live.mp4");
}

TEST(HlsPlaylist, ParsePrefetchAfterAd)
{
    const auto playlist = parseHlsMediaPlaylist(uR"(#EXTM3U
#EXT-X-MEDIA-SEQUENCE:0
#EXTINF:2.000,Amazon|123
0.ts
#EXTINF:0.235,Amazon|123
1.ts
#EXT-X-DISCONTINUITY
#EXT-X-TWITCH-PREFETCH:2.ts
#EXT-X-TWITCH-PREFETCH:3.ts
)",
                                                BASE_URL);

    ASSERT_TRUE(playlist.has_value());
    const auto &segments = playlist->segments;
    ASSERT_EQ(segments.size(), 4);
    EXPECT_EQ(playlist->nPrefetch, 2);

    EXPECT_DOUBLE_EQ(segments[1].duration, 0.235);
    EXPECT_TRUE(segments[1].isAd);

    EXPECT_TRUE(segments[2].discontinuity);
    EXPECT_FALSE(segments[2].isAd);
    EXPECT_DOUBLE_EQ(segments[2].duration, 2);
    EXPECT_FALSE(segments[3].isAd);
    EXPECT_DOUBLE_EQ(segments[3].duration, 2);
}

TEST(HlsPlaylist, ParseKickMedia)
{
    const auto playlist = parseHlsMediaPlaylist(uR"(#EXTM3U
#EXT-X-MEDIA-SEQUENCE:5
#EXTINF:2.000,
5.ts
#EXT-X-PREFETCH:6.ts
#EXT-X-ENDLIST
)",
                                                BASE_URL);

    ASSERT_TRUE(playlist.has_value());
    ASSERT_EQ(playlist->segments.size(), 2);
    EXPECT_EQ(playlist->nPrefetch, 1);
    EXPECT_TRUE(playlist->ended);
    EXPECT_TRUE(playlist->segments[0].header.isEmpty());
    EXPECT_EQ(playlist->segments[1].url.toString(),
              u"https://example.com/live/6.ts");
}

TEST(HlsPlaylist, ParseMediaInvalid)
{
    EXPECT_FALSE(parseHlsMediaPlaylist(u"", BASE_URL).has_value());
    EXPECT_FALSE(parseHlsMediaPlaylist(u"<html></html>", BASE_URL).has_value());

    const auto empty = parseHlsMediaPlaylist(u"#EXTM3U", BASE_URL);
    ASSERT_TRUE(empty.has_value());
    EXPECT_TRUE(empty->segments.empty());
}

TEST(HlsPlaylist, PickPreferred)
{
    EXPECT_EQ(pick(u"720p60", 100), u"720p60");
    EXPECT_EQ(pick(u"audio_only", 1080), u"audio_only");
    // it was chosen by the user, so the bandwidth doesn't matter
    EXPECT_EQ(pick(u"1080p60", 100, 1), u"1080p60");

    // not available
    EXPECT_EQ(pick(u"1440p60", 100), u"1080p60");
    EXPECT_EQ(pick(u"720p", 100), u"720p60");
    EXPECT_EQ(pick(u"360p", 1080), u"160p");
    EXPECT_EQ(pick(u"garbage", 480), u"480p");
}

TEST(HlsPlaylist, PickAutomatic)
{
    EXPECT_EQ(pick({}, 2160), u"1080p60");
    EXPECT_EQ(pick({}, 1080), u"1080p60");
    EXPECT_EQ(pick({}, 900), u"1080p60");
    EXPECT_EQ(pick({}, 720), u"720p60");
    // a bit too small is fine
    EXPECT_EQ(pick({}, 750), u"720p60");
    EXPECT_EQ(pick({}, 450), u"480p");
    EXPECT_EQ(pick({}, 50), u"160p");
}

TEST(HlsPlaylist, PickHidden)
{
    EXPECT_EQ(pick({}, 0), u"160p");
    EXPECT_EQ(pick({}, -1), u"160p");
    EXPECT_EQ(pick(u"1080p60", 0), u"160p");
    EXPECT_EQ(pick(u"audio_only", 0), u"audio_only");
}

TEST(HlsPlaylist, PickLimitedBandwidth)
{
    EXPECT_EQ(pick({}, 1080, 8'000'000), u"1080p60");
    EXPECT_EQ(pick({}, 1080, 5'000'000), u"720p60");
    EXPECT_EQ(pick({}, 1080, 3'000'000), u"480p");
    EXPECT_EQ(pick({}, 450, 5'000'000), u"480p");
    // there's nothing below that still has a video
    EXPECT_EQ(pick({}, 1080, 1), u"160p");
}

TEST(HlsPlaylist, PickEmpty)
{
    EXPECT_EQ(pickHlsVariant({}, u"720p60", 720, std::nullopt), nullptr);
    EXPECT_EQ(pickHlsVariant({}, {}, 720, std::nullopt), nullptr);

    const std::vector<HlsVariant> onlyAudio{VARIANTS.back()};
    const auto *picked = pickHlsVariant(onlyAudio, {}, 720, std::nullopt);
    ASSERT_NE(picked, nullptr);
    EXPECT_EQ(picked->name, u"audio_only");
}
