// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "player/StreamFinder.hpp"

#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/QLogging.hpp"
#include "providers/kick/KickApi.hpp"
#include "providers/moltorino/MoltorinoAuth.hpp"
#include "providers/twitch/api/TwitchGql.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QRandomGenerator>
#include <QUrlQuery>

namespace {

using namespace chatterino;
using namespace Qt::Literals;

using Callback = std::function<void(StreamResult)>;

constexpr int TIMEOUT_MS = 10'000;

StreamError otherError(QString message)
{
    return {
        .kind = StreamError::Kind::Other,
        .message = std::move(message),
    };
}

StreamError offlineError()
{
    return {
        .kind = StreamError::Kind::Offline,
        .message = u"This channel is offline"_s,
    };
}

StreamError missingError()
{
    return {
        .kind = StreamError::Kind::Unavailable,
        .message = u"This channel doesn't exist"_s,
    };
}

void loadVariants(const QUrl &url, QObject *caller, Callback callback,
                  std::function<StreamError(const NetworkResult &)> parseError)
{
    NetworkRequest(url)
        .caller(caller)
        .timeout(TIMEOUT_MS)
        .followRedirects(true)
        .onSuccess([url, callback](const NetworkResult &result) {
            auto variants =
                parseHlsVariants(QString::fromUtf8(result.getData()), url);
            if (variants.empty())
            {
                callback(makeUnexpected(
                    otherError(u"This stream can't be played here"_s)));
                return;
            }
            callback(std::move(variants));
        })
        .onError([callback, parseError = std::move(parseError)](
                     const NetworkResult &result) {
            callback(makeUnexpected(parseError(result)));
        })
        .execute();
}

QUrl makeTwitchUrl(const QString &login, const QString &token,
                   const QString &signature)
{
    // the token is JSON, so it can contain characters like '+'
    auto encode = [](const QString &value) {
        return QString::fromLatin1(QUrl::toPercentEncoding(value));
    };

    QUrlQuery query;
    query.addQueryItem(u"allow_source"_s, u"true"_s);
    query.addQueryItem(u"allow_audio_only"_s, u"true"_s);
    // adds segments that are still being created, which lowers the delay
    query.addQueryItem(u"fast_bread"_s, u"true"_s);
    query.addQueryItem(u"player_backend"_s, u"mediaplayer"_s);
    query.addQueryItem(u"playlist_include_framerate"_s, u"true"_s);
    query.addQueryItem(u"supported_codecs"_s, u"h264"_s);
    query.addQueryItem(u"platform"_s, u"web"_s);
    query.addQueryItem(
        u"p"_s,
        QString::number(QRandomGenerator::global()->bounded(1'000'000)));
    query.addQueryItem(u"sig"_s, encode(signature));
    query.addQueryItem(u"token"_s, encode(token));

    QUrl url(u"https://usher.ttvnw.net/api/v2/channel/hls/"_s + login +
             u".m3u8"_s);
    url.setQuery(query);
    return url;
}

void findTwitchStream(const QString &login, const QString &oauthToken,
                      QObject *caller, const Callback &callback)
{
    const QPointer<QObject> guard(caller);

    TwitchGql::getPlaybackAccessToken(
        login, oauthToken,
        [login, guard,
         callback](const std::optional<GqlPlaybackAccessToken> &access) {
            if (guard.isNull())
            {
                return;
            }
            if (!access)
            {
                callback(makeUnexpected(missingError()));
                return;
            }
            loadVariants(makeTwitchUrl(login, access->value, access->signature),
                         guard.data(), callback,
                         [](const NetworkResult &result) {
                             return parseTwitchStreamError(
                                 result.status().value_or(0), result.getData());
                         });
        },
        [login, oauthToken, guard, callback](const QString &error) {
            if (guard.isNull())
            {
                return;
            }
            if (!oauthToken.isEmpty())
            {
                // The login might've expired. Most streams don't need it.
                qCDebug(chatterinoPlayer)
                    << "Can't watch as the user, trying without:" << error;
                findTwitchStream(login, {}, guard.data(), callback);
                return;
            }
            callback(makeUnexpected(otherError(error)));
        });
}

void findKickStream(const QString &name, QObject *caller,
                    const Callback &callback)
{
    const QPointer<QObject> guard(caller);

    KickApi::privateLivestream(
        name, [guard, callback](const ExpectedStr<KickPrivateLivestream> &res) {
            if (guard.isNull())
            {
                return;
            }
            if (!res)
            {
                callback(makeUnexpected(res.error() == u"404"
                                            ? missingError()
                                            : otherError(res.error())));
                return;
            }
            if (res->playbackUrl.isEmpty())
            {
                callback(makeUnexpected(offlineError()));
                return;
            }
            loadVariants(QUrl(res->playbackUrl), guard.data(), callback,
                         [](const NetworkResult &result) {
                             if (result.status() == 404)
                             {
                                 return offlineError();
                             }
                             return otherError(u"Can't reach Kick (%1)"_s.arg(
                                 result.formatError()));
                         });
        });
}

}  // namespace

namespace chatterino {

void findStream(const PlayerChannel &channel, QObject *caller,
                std::function<void(StreamResult)> callback)
{
    switch (channel.platform())
    {
        case PlayerChannel::Platform::Twitch:
            findTwitchStream(channel.getName(),
                             MoltorinoAuth::resolveCurrentUserToken().token,
                             caller, callback);
            break;
        case PlayerChannel::Platform::Kick:
            findKickStream(channel.getName(), caller, callback);
            break;
    }
}

StreamError parseTwitchStreamError(int status, const QByteArray &body)
{
    if (status == 404)
    {
        return offlineError();
    }

    // [{"error": "...", "error_code": "unauthorized_entitlements", ...}]
    const auto code = QJsonDocument::fromJson(body)
                          .array()
                          .first()
                          .toObject()[u"error_code"_s]
                          .toString();
    if (code == u"unauthorized_entitlements")
    {
        return {
            .kind = StreamError::Kind::Unavailable,
            .message = u"Only subscribers can watch this stream"_s,
        };
    }
    if (code.contains(u"geoblock"))
    {
        return {
            .kind = StreamError::Kind::Unavailable,
            .message = u"This stream isn't available in your country"_s,
        };
    }
    if (status == 403)
    {
        return {
            .kind = StreamError::Kind::Unavailable,
            .message = u"Twitch doesn't let you watch this stream"_s,
        };
    }

    return otherError(status == 0 ? u"Can't reach Twitch"_s
                                  : u"Twitch sent an error (%1)"_s.arg(status));
}

}  // namespace chatterino
