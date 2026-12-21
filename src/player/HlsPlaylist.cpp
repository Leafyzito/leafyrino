// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "player/HlsPlaylist.hpp"

#include <QDateTime>
#include <QHash>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace {

using namespace Qt::Literals;

/// Parses attributes like `BANDWIDTH=123,CODECS="avc1.4D402A,mp4a.40.2"`
QHash<QString, QString> parseAttributes(QStringView text)
{
    QHash<QString, QString> attributes;

    while (!text.isEmpty())
    {
        const auto equals = text.indexOf(u'=');
        if (equals < 0)
        {
            break;
        }
        const auto key = text.first(equals).trimmed();
        text = text.sliced(equals + 1);

        qsizetype end = -1;
        QStringView value;
        if (text.startsWith(u'"'))
        {
            const auto quote = text.indexOf(u'"', 1);
            if (quote < 0)
            {
                break;
            }
            value = text.sliced(1, quote - 1);
            end = text.indexOf(u',', quote);
        }
        else
        {
            end = text.indexOf(u',');
            value = end < 0 ? text : text.first(end);
        }

        attributes.insert(key.toString(), value.toString());
        text = end < 0 ? QStringView{} : text.sliced(end + 1);
    }

    return attributes;
}

/// If the line starts with `tag`, this returns the rest of it
std::optional<QStringView> tagValue(QStringView line, QStringView tag)
{
    if (!line.startsWith(tag))
    {
        return std::nullopt;
    }
    return line.sliced(tag.size());
}

bool canDecode(QStringView codecs)
{
    for (auto codec : codecs.split(u',', Qt::SkipEmptyParts))
    {
        codec = codec.trimmed();
        if (!codec.startsWith(u"avc1") && !codec.startsWith(u"avc3") &&
            !codec.startsWith(u"mp4a"))
        {
            return false;
        }
    }
    return true;
}

QString makeVariantName(const chatterino::HlsVariant &variant)
{
    if (variant.isAudioOnly())
    {
        return u"audio_only"_s;
    }

    auto name = QString::number(variant.height) + u'p';
    // 29.97 and 30 fps are what's expected, so they're not mentioned
    if (variant.frameRate > 31)
    {
        name += QString::number(std::lround(variant.frameRate));
    }
    return name;
}

struct AdBreak {
    QDateTime start;
    QDateTime end;
};

}  // namespace

namespace chatterino {

std::vector<HlsVariant> parseHlsVariants(QStringView text, const QUrl &baseUrl)
{
    std::vector<HlsVariant> variants;
    std::optional<HlsVariant> current;

    for (auto line : text.split(u'\n', Qt::SkipEmptyParts))
    {
        line = line.trimmed();
        if (auto value = tagValue(line, u"#EXT-X-STREAM-INF:"))
        {
            const auto attributes = parseAttributes(*value);
            if (!canDecode(attributes[u"CODECS"_s]))
            {
                current.reset();
                continue;
            }

            HlsVariant variant;
            variant.bandwidth = attributes[u"BANDWIDTH"_s].toLongLong();
            variant.frameRate = attributes[u"FRAME-RATE"_s].toDouble();
            const auto size = attributes[u"RESOLUTION"_s].split(u'x');
            if (size.size() == 2)
            {
                variant.width = size[0].toInt();
                variant.height = size[1].toInt();
            }
            current = std::move(variant);
        }
        else if (!line.isEmpty() && !line.startsWith(u'#') && current)
        {
            current->url = baseUrl.resolved(QUrl(line.toString()));
            current->name = makeVariantName(*current);
            variants.emplace_back(*std::move(current));
            current.reset();
        }
    }

    std::ranges::stable_sort(variants, [](const auto &a, const auto &b) {
        return std::tuple(a.height, a.frameRate, a.bandwidth) >
               std::tuple(b.height, b.frameRate, b.bandwidth);
    });

    // the source and a transcode can have the same size, keep the better one
    auto [first, last] = std::ranges::unique(variants, {}, &HlsVariant::name);
    variants.erase(first, last);

    return variants;
}

std::optional<HlsMediaPlaylist> parseHlsMediaPlaylist(QStringView text,
                                                      const QUrl &baseUrl)
{
    if (!text.trimmed().startsWith(u"#EXTM3U"))
    {
        return std::nullopt;
    }

    HlsMediaPlaylist playlist;
    std::vector<AdBreak> ads;

    int64_t sequence = 0;
    QUrl header;
    QDateTime time;
    double duration = 0;
    double lastDuration = 0;
    bool discontinuity = false;
    bool adTitle = false;

    auto addSegment = [&](QStringView url) {
        const bool inAdBreak = std::ranges::any_of(ads, [&](const auto &ad) {
            return time.isValid() && time >= ad.start && time < ad.end;
        });
        playlist.segments.emplace_back(HlsSegment{
            .sequence = sequence,
            .url = baseUrl.resolved(QUrl(url.toString())),
            .header = header,
            .duration = duration,
            .discontinuity = discontinuity,
            .isAd = adTitle || inAdBreak,
        });
        sequence++;
        if (time.isValid())
        {
            time = time.addMSecs(std::llround(duration * 1000));
        }
        // ads end with a very short segment, which isn't followed by others
        if (!adTitle && !inAdBreak)
        {
            lastDuration = duration;
        }
        else
        {
            lastDuration = std::max(lastDuration, duration);
        }
        discontinuity = false;
        adTitle = false;
    };

    for (auto line : text.split(u'\n', Qt::SkipEmptyParts))
    {
        line = line.trimmed();
        if (auto value = tagValue(line, u"#EXTINF:"))
        {
            const auto comma = value->indexOf(u',');
            duration = (comma < 0 ? *value : value->first(comma)).toDouble();
            // regular segments are called "live"
            adTitle = comma >= 0 && value->sliced(comma).contains(u"Amazon");
        }
        else if (auto value = tagValue(line, u"#EXT-X-MEDIA-SEQUENCE:"))
        {
            sequence = value->toLongLong();
        }
        else if (auto value = tagValue(line, u"#EXT-X-MAP:"))
        {
            header = baseUrl.resolved(QUrl(parseAttributes(*value)[u"URI"_s]));
        }
        else if (auto value = tagValue(line, u"#EXT-X-PROGRAM-DATE-TIME:"))
        {
            time = QDateTime::fromString(value->toString(), Qt::ISODateWithMs);
        }
        else if (auto value = tagValue(line, u"#EXT-X-DATERANGE:"))
        {
            const auto attributes = parseAttributes(*value);
            if (attributes[u"CLASS"_s] == u"twitch-stitched-ad")
            {
                auto start = QDateTime::fromString(attributes[u"START-DATE"_s],
                                                   Qt::ISODateWithMs);
                const auto seconds = attributes[u"DURATION"_s].toDouble();
                ads.emplace_back(AdBreak{
                    .start = start,
                    .end = start.addMSecs(std::llround(seconds * 1000)),
                });
            }
        }
        else if (line == u"#EXT-X-DISCONTINUITY")
        {
            discontinuity = true;
        }
        else if (line == u"#EXT-X-ENDLIST")
        {
            playlist.ended = true;
        }
        else if (auto twitch = tagValue(line, u"#EXT-X-TWITCH-PREFETCH:"),
                 kick = tagValue(line, u"#EXT-X-PREFETCH:");
                 twitch || kick)
        {
            // they have no duration yet but will be like the ones before
            duration = lastDuration;
            addSegment(twitch ? *twitch : *kick);
            playlist.nPrefetch++;
        }
        else if (!line.isEmpty() && !line.startsWith(u'#'))
        {
            addSegment(line);
        }
    }

    return playlist;
}

const HlsVariant *pickHlsVariant(const std::vector<HlsVariant> &variants,
                                 QStringView preferred, int visibleHeight,
                                 std::optional<int64_t> maxBandwidth)
{
    if (variants.empty())
    {
        return nullptr;
    }

    // A hidden player shows the smallest video instead of only playing the
    // audio, so there's a picture as soon as it's visible again.
    const bool hidden = visibleHeight <= 0 && preferred != u"audio_only";

    if (!preferred.isEmpty() && !hidden)
    {
        auto it = std::ranges::find(variants, preferred, &HlsVariant::name);
        if (it != variants.end())
        {
            return &*it;
        }

        // The stream doesn't have it (e.g. 1080p60 when it's only 1080p), so
        // take the best one that isn't bigger.
        const auto wanted =
            preferred.first(std::max<qsizetype>(preferred.indexOf(u'p'), 0))
                .toInt();
        for (const auto &variant : variants)
        {
            if (wanted > 0 && !variant.isAudioOnly() &&
                variant.height <= wanted)
            {
                return &variant;
            }
        }
    }

    // variants are sorted, so this ends up with the smallest that's big enough
    const HlsVariant *best = nullptr;
    for (const auto &variant : variants)
    {
        if (variant.isAudioOnly())
        {
            continue;
        }
        const bool tooMuch =
            best != nullptr && maxBandwidth && best->bandwidth > *maxBandwidth;
        // scaling a little bit up isn't visible, so it's not worth twice the
        // bandwidth
        if (best == nullptr || tooMuch ||
            variant.height * 10 >= visibleHeight * 9)
        {
            best = &variant;
        }
    }

    return best != nullptr ? best : &variants.front();
}

}  // namespace chatterino
