// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "player/HlsSource.hpp"

#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/QLogging.hpp"

#include <QStringBuilder>

#include <algorithm>

namespace {

using namespace chatterino;

/// How many complete segments to start with. Fewer means less delay, but also
/// that short hiccups of the connection can be seen.
constexpr size_t START_SEGMENTS = 2;
/// Twitch only adds the stream when an ad is already over, so there has to be
/// more to not run out in between. New playlists have about this many.
constexpr size_t START_SEGMENTS_AD = 4;
constexpr int MAX_PARALLEL_DOWNLOADS = 3;
constexpr int MAX_ATTEMPTS = 3;
constexpr int MAX_PLAYLIST_FAILURES = 5;

constexpr int PLAYLIST_TIMEOUT_MS = 5'000;
/// Segments that are still being created only finish once they're complete
constexpr int SEGMENT_TIMEOUT_MS = 15'000;

/// If the numbers go back by more than this, it's a new broadcast
constexpr int64_t MAX_SEQUENCE_JUMP_BACK = 10;

int pollDelayMs(const HlsMediaPlaylist &playlist)
{
    const double duration =
        playlist.segments.empty() ? 2 : playlist.segments.back().duration;
    return static_cast<int>(std::clamp(duration * 750, 500.0, 4000.0));
}

}  // namespace

namespace chatterino {

HlsSource::HlsSource(QUrl playlistUrl, QObject *parent)
    : QObject(parent)
    , playlistUrl_(std::move(playlistUrl))
{
    this->pollTimer_.setSingleShot(true);
    QObject::connect(&this->pollTimer_, &QTimer::timeout, this,
                     &HlsSource::loadPlaylist);
}

void HlsSource::start()
{
    this->loadPlaylist();
}

void HlsSource::loadPlaylist()
{
    NetworkRequest(this->playlistUrl_)
        .caller(this)
        .timeout(PLAYLIST_TIMEOUT_MS)
        .onSuccess([this](const NetworkResult &result) {
            auto playlist = parseHlsMediaPlaylist(
                QString::fromUtf8(result.getData()), this->playlistUrl_);
            if (!playlist)
            {
                this->fail("The stream sent an invalid playlist");
                return;
            }
            this->playlistFailures_ = 0;
            this->handlePlaylist(*playlist);
        })
        .onError([this](const NetworkResult &result) {
            const auto status = result.status().value_or(0);
            this->playlistFailures_++;
            // 4xx means that the stream is over or that our access expired
            if ((status >= 400 && status < 500) ||
                this->playlistFailures_ >= MAX_PLAYLIST_FAILURES)
            {
                this->fail(u"The connection was lost (" % result.formatError() %
                           u")");
                return;
            }
            this->pollTimer_.start(500 * this->playlistFailures_);
        })
        .execute();
}

void HlsSource::handlePlaylist(const HlsMediaPlaylist &playlist)
{
    if (this->stopped_)
    {
        return;
    }

    const auto &segments = playlist.segments;
    if (!segments.empty())
    {
        const auto nComplete = segments.size() - playlist.nPrefetch;
        const auto nStart =
            segments.back().isAd ? START_SEGMENTS_AD : START_SEGMENTS;
        const auto liveSequence =
            segments[nComplete - std::min(nComplete, nStart)].sequence;

        if (!this->nextSequence_)
        {
            this->nextSequence_ = liveSequence;
        }
        else if (segments.front().sequence > *this->nextSequence_)
        {
            qCDebug(chatterinoPlayer) << "Fell behind, skipping to live";
            this->nextSequence_ = liveSequence;
            this->gap_ = true;
        }
        else if (segments.back().sequence <
                 *this->nextSequence_ - MAX_SEQUENCE_JUMP_BACK)
        {
            this->fail("The stream was restarted");
            return;
        }

        this->correctDurations(playlist);

        for (size_t i = 0; i < segments.size(); i++)
        {
            const auto &segment = segments[i];
            if (segment.sequence < *this->nextSequence_)
            {
                continue;
            }
            if (i >= nComplete)
            {
                this->guessedDurations_[segment.sequence] = segment.duration;
            }
            this->downloads_.emplace_back(Download{.segment = segment});
            if (this->gap_)
            {
                this->downloads_.back().segment.discontinuity = true;
                this->gap_ = false;
            }
            this->nextSequence_ = segment.sequence + 1;
        }
    }

    this->streamEnded_ = playlist.ended;
    if (!this->streamEnded_)
    {
        this->pollTimer_.start(pollDelayMs(playlist));
    }

    this->loadSegments();
    this->emitLoaded();
}

void HlsSource::correctDurations(const HlsMediaPlaylist &playlist)
{
    const auto &segments = playlist.segments;
    for (size_t i = 0; i < segments.size() - playlist.nPrefetch; i++)
    {
        const auto it = this->guessedDurations_.find(segments[i].sequence);
        if (it == this->guessedDurations_.end())
        {
            continue;
        }
        const auto difference = segments[i].duration - it->second;
        this->guessedDurations_.erase(it);

        if (auto *download = this->findDownload(segments[i].sequence))
        {
            download->segment.duration = segments[i].duration;
        }
        else if (difference != 0)
        {
            Q_EMIT this->durationCorrected(segments[i].sequence, difference);
        }
    }

    // these aren't in the playlist anymore
    this->guessedDurations_.erase(
        this->guessedDurations_.begin(),
        this->guessedDurations_.lower_bound(segments.front().sequence));
}

void HlsSource::loadSegments()
{
    auto running = std::ranges::count_if(this->downloads_, [](const auto &d) {
        return d.started && !d.done;
    });

    for (auto &download : this->downloads_)
    {
        if (running >= MAX_PARALLEL_DOWNLOADS)
        {
            break;
        }
        if (!download.started)
        {
            download.started = true;
            running++;
            this->loadSegment(download.segment.sequence);
        }
    }
}

void HlsSource::loadSegment(int64_t sequence)
{
    auto *download = this->findDownload(sequence);
    if (download == nullptr)
    {
        return;
    }
    download->attempts++;

    NetworkRequest(download->segment.url)
        .caller(this)
        .timeout(SEGMENT_TIMEOUT_MS)
        .onSuccess([this, sequence](const NetworkResult &result) {
            auto *download = this->findDownload(sequence);
            if (download == nullptr)
            {
                return;
            }
            download->data = result.getData();
            download->done = true;
            this->emitLoaded();
            this->loadSegments();
        })
        .onError([this, sequence](const NetworkResult &result) {
            qCDebug(chatterinoPlayer)
                << "Failed to load segment" << sequence << result.formatError();
            this->segmentFailed(sequence);
        })
        .execute();
}

void HlsSource::segmentFailed(int64_t sequence)
{
    auto *download = this->findDownload(sequence);
    if (download == nullptr)
    {
        return;
    }

    if (download->attempts < MAX_ATTEMPTS)
    {
        this->loadSegment(sequence);
        return;
    }

    // continue with the next segment, the playlist tells us if it's over
    download->done = true;
    download->skipped = true;
    this->emitLoaded();
    this->loadSegments();
}

void HlsSource::loadHeader(const QUrl &url)
{
    if (this->loadingHeader_)
    {
        return;
    }
    this->loadingHeader_ = true;
    this->headerAttempts_++;

    NetworkRequest(url)
        .caller(this)
        .timeout(PLAYLIST_TIMEOUT_MS)
        .onSuccess([this, url](const NetworkResult &result) {
            this->loadingHeader_ = false;
            this->headerAttempts_ = 0;
            this->headerUrl_ = url;
            this->header_ = result.getData();
            this->emitLoaded();
        })
        .onError([this](const NetworkResult &result) {
            this->loadingHeader_ = false;
            if (this->headerAttempts_ >= MAX_ATTEMPTS)
            {
                this->fail(u"The connection was lost (" % result.formatError() %
                           u")");
                return;
            }
            this->emitLoaded();
        })
        .execute();
}

void HlsSource::emitLoaded()
{
    while (!this->stopped_ && !this->downloads_.empty() &&
           this->downloads_.front().done)
    {
        auto &download = this->downloads_.front();
        if (download.skipped)
        {
            this->downloads_.pop_front();
            if (this->downloads_.empty())
            {
                this->gap_ = true;
            }
            else
            {
                this->downloads_.front().segment.discontinuity = true;
            }
            continue;
        }

        QByteArray header;
        if (!download.segment.header.isEmpty())
        {
            if (download.segment.header != this->headerUrl_)
            {
                this->loadHeader(download.segment.header);
                return;
            }
            header = this->header_;
        }

        const auto loaded = std::move(download);
        this->downloads_.pop_front();
        Q_EMIT this->segmentLoaded(loaded.segment, header, loaded.data);
    }

    if (this->streamEnded_ && this->downloads_.empty() && !this->stopped_)
    {
        this->stopped_ = true;
        Q_EMIT this->ended();
    }
}

void HlsSource::fail(const QString &reason)
{
    if (this->stopped_)
    {
        return;
    }
    this->stopped_ = true;
    this->pollTimer_.stop();
    qCDebug(chatterinoPlayer) << "Stream failed:" << reason;
    Q_EMIT this->failed(reason);
}

HlsSource::Download *HlsSource::findDownload(int64_t sequence)
{
    auto it = std::ranges::find_if(this->downloads_, [&](const auto &d) {
        return d.segment.sequence == sequence;
    });
    return it == this->downloads_.end() ? nullptr : &*it;
}

}  // namespace chatterino
