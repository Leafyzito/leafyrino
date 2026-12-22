// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "player/PlaybackSession.hpp"

#ifdef CHATTERINO_WITH_STREAM_PLAYER

#    include "common/QLogging.hpp"
#    include "player/FrameSink.hpp"
#    include "player/StreamBuffer.hpp"

#    include <QAudioDevice>
#    include <QAudioOutput>
#    include <QImage>
#    include <QMediaDevices>
#    include <QMediaPlayer>
#    include <QPainter>
#    if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
#        include <QPlaybackOptions>
#    endif
#    include <QVideoFrame>
#    include <QVideoSink>

#    include <algorithm>
#    include <atomic>

namespace {

using namespace chatterino;

/// Runs on the decoder's thread
void showFrame(const QVideoFrame &frame, FrameSink &sink)
{
    const auto target = sink.targetSize();
    if (target.isEmpty() || !frame.isValid())
    {
        return;
    }

    auto image = frame.toImage();
    if (image.isNull())
    {
        return;
    }

    const auto size = image.size().scaled(target, Qt::KeepAspectRatio);
    if (size.isEmpty() || size == image.size())
    {
        sink.publish(std::move(image));
        return;
    }

    // This is faster than QImage::scaled(). The quality is picked to be close
    // to the size of the player, so it looks the same.
    QImage scaled(size, QImage::Format_RGB32);
    QPainter painter(&scaled);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(scaled.rect(), image);
    painter.end();
    sink.publish(std::move(scaled));
}

class MediaPlayerSession final : public PlaybackSession
{
public:
    explicit MediaPlayerSession(std::shared_ptr<FrameSink> frames)
    {
        this->player_.setAudioOutput(&this->audio_);
        this->player_.setVideoOutput(&this->video_);

        // Only what's being played can be seen. The next session already
        // decodes its first frame before that.
        QObject::connect(
            &this->video_, &QVideoSink::videoFrameChanged, &this->video_,
            [this, frames = std::move(frames)](const QVideoFrame &frame) {
                if (this->playing_)
                {
                    showFrame(frame, *frames);
                }
            },
            Qt::DirectConnection);

        QObject::connect(&this->player_, &QMediaPlayer::mediaStatusChanged,
                         this, &MediaPlayerSession::handleStatus);
        QObject::connect(
            &this->player_, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error /*error*/, const QString &message) {
                qCWarning(chatterinoPlayer) << "Playback failed:" << message;
                Q_EMIT this->failed(message);
            });

        // the output doesn't switch by itself when headphones are plugged in
        QObject::connect(
            &this->devices_, &QMediaDevices::audioOutputsChanged, this, [this] {
                this->audio_.setDevice(QMediaDevices::defaultAudioOutput());
            });
    }

    ~MediaPlayerSession() override
    {
        this->playing_ = false;
        this->player_.disconnect(this);
        // the player waits for its threads, which could be waiting for data
        this->buffer_.abort();
        this->player_.stop();
        this->player_.setSourceDevice(nullptr);
    }
    MediaPlayerSession(const MediaPlayerSession &) = delete;
    MediaPlayerSession(MediaPlayerSession &&) = delete;
    MediaPlayerSession &operator=(const MediaPlayerSession &) = delete;
    MediaPlayerSession &operator=(MediaPlayerSession &&) = delete;

    void append(const QByteArray &data, double duration) override
    {
        this->buffer_.append(data);
        this->duration_ += duration;

        if (!this->loaded_ && duration > 0)
        {
            this->loaded_ = true;
#    if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
            // By default, it waits for several seconds of video before it
            // starts, but everything it needs is in the first segment.
            QPlaybackOptions options;
            options.setProbeSize(data.size() / 4 * 3);
            this->player_.setPlaybackOptions(options);
#    endif
            this->player_.setSourceDevice(&this->buffer_);
        }
    }

    void correctDuration(double difference) override
    {
        this->duration_ += difference;
    }

    void finish() override
    {
        this->finished_ = true;
        this->buffer_.finish();
    }

    void play() override
    {
        this->playing_ = true;
        this->player_.play();
    }

    void pause() override
    {
        this->player_.pause();
    }

    double buffered() const override
    {
        return this->duration_ -
               static_cast<double>(this->player_.position()) / 1000.0;
    }

    bool isFinished() const override
    {
        return this->finished_;
    }

    void setVolume(int volume, bool muted) override
    {
        // people hear volume logarithmically, so the middle of the slider
        // should also sound like half
        this->audio_.setVolume(static_cast<float>(QAudio::convertVolume(
            static_cast<qreal>(std::clamp(volume, 0, 100)) / 100.0,
            QAudio::LogarithmicVolumeScale, QAudio::LinearVolumeScale)));
        this->audio_.setMuted(muted);
    }

private:
    void handleStatus(QMediaPlayer::MediaStatus status)
    {
        switch (status)
        {
            case QMediaPlayer::LoadedMedia:
                if (!this->ready_)
                {
                    this->ready_ = true;
                    Q_EMIT this->ready();
                }
                break;
            case QMediaPlayer::EndOfMedia:
                Q_EMIT this->ended();
                break;
            case QMediaPlayer::InvalidMedia:
                Q_EMIT this->failed(QStringLiteral("Can't decode the stream"));
                break;
            default:
                break;
        }
    }

    // destroyed in reverse, so the player has to come after what it uses
    StreamBuffer buffer_;
    QMediaDevices devices_;
    QAudioOutput audio_;
    QVideoSink video_;
    QMediaPlayer player_;

    double duration_ = 0;
    bool loaded_ = false;
    bool ready_ = false;
    bool finished_ = false;
    /// Read by the decoder
    std::atomic<bool> playing_ = false;
};

}  // namespace

#endif

namespace chatterino {

std::unique_ptr<PlaybackSession> PlaybackSession::create(
    [[maybe_unused]] std::shared_ptr<FrameSink> frames)
{
#ifdef CHATTERINO_WITH_STREAM_PLAYER
    return std::make_unique<MediaPlayerSession>(std::move(frames));
#else
    return nullptr;
#endif
}

}  // namespace chatterino
