// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <memory>
#include <optional>

namespace chatterino {

class TwitchChannel;
struct GqlBadge;
enum class ChatBadgeCycleMode : std::uint8_t;

/// How a badge is saved in the badges picked for cycling ("setID/version")
QString chatBadgeCycleID(const GqlBadge &badge);

/// Picks the badge that comes after `currentID`.
///
/// Goes through all available badges if none of them are picked. Empty if
/// there's nothing to change to.
std::optional<GqlBadge> nextChatBadge(const QVector<GqlBadge> &available,
                                      const QStringList &pickedIDs,
                                      const QString &currentID,
                                      ChatBadgeCycleMode mode);

/// Changes the user's global badge after each message they send, when
/// "Change my badge after every message" is on.
class ChatBadgeCycler
{
public:
    ChatBadgeCycler();

    void onMessageSent(const std::shared_ptr<TwitchChannel> &channel);

private:
    struct State;
    // shared so pending badge requests can tell if we're gone
    std::shared_ptr<State> state_;
};

}  // namespace chatterino
