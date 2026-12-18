// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/ChatBadgeCycler.hpp"

#include "Application.hpp"
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/moltorino/MoltorinoAuth.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "singletons/Settings.hpp"

#include <QRandomGenerator>

#include <chrono>
#include <utility>

namespace chatterino {

namespace {

// keeps fast senders (e.g. /spam) from flooding the badge endpoint
constexpr auto MIN_CHANGE_INTERVAL = std::chrono::seconds(1);

// a request that hasn't answered by then shouldn't block cycling forever
constexpr auto IN_FLIGHT_TIMEOUT = std::chrono::seconds(10);

// how long until we look for newly earned badges
constexpr auto BADGES_MAX_AGE = std::chrono::hours(1);

// failures in a row before we stop trying
constexpr int MAX_FAILURES = 3;

}  // namespace

QString chatBadgeCycleID(const GqlBadge &badge)
{
    return badge.setID + '/' + badge.version;
}

std::optional<GqlBadge> nextChatBadge(const QVector<GqlBadge> &available,
                                      const QStringList &pickedIDs,
                                      const QString &currentID,
                                      ChatBadgeCycleMode mode)
{
    QVector<GqlBadge> badges;
    for (const auto &badge : available)
    {
        if (pickedIDs.contains(chatBadgeCycleID(badge)))
        {
            badges.append(badge);
        }
    }
    if (badges.isEmpty())
    {
        badges = available;
    }

    qsizetype currentIndex = -1;
    for (qsizetype i = 0; i < badges.size(); ++i)
    {
        if (chatBadgeCycleID(badges.at(i)) == currentID)
        {
            currentIndex = i;
            break;
        }
    }

    if (mode == ChatBadgeCycleMode::Random)
    {
        if (currentIndex != -1)
        {
            badges.removeAt(currentIndex);
        }
        if (badges.isEmpty())
        {
            return std::nullopt;
        }
        return badges.at(QRandomGenerator::global()->bounded(
            static_cast<int>(badges.size())));
    }

    if (badges.isEmpty() || (badges.size() == 1 && currentIndex == 0))
    {
        return std::nullopt;
    }
    return badges.at((currentIndex + 1) % badges.size());
}

struct ChatBadgeCycler::State {
    bool inFlight = false;
    std::chrono::steady_clock::time_point lastRequest;

    QVector<GqlBadge> available;
    QString availableFor;
    std::chrono::steady_clock::time_point availableSince;

    // the last badge we tried, so one that fails gets skipped next time
    QString currentID;

    int failures = 0;

    // token that kept failing, so we stop asking until a restart or re-login
    QString rejectedToken;
    // user ID we already told about the missing login
    QString missingLoginFor;

    static void changeBadge(const std::shared_ptr<State> &state,
                            const std::weak_ptr<TwitchChannel> &weakChannel,
                            const QString &token)
    {
        auto *settings = getSettings();
        const auto badge = nextChatBadge(
            state->available, settings->chatBadgeCycleBadges.getValue(),
            state->currentID, settings->chatBadgeCycleMode.getEnum());
        if (!badge)
        {
            state->inFlight = false;
            return;
        }

        state->inFlight = true;
        state->lastRequest = std::chrono::steady_clock::now();
        state->currentID = chatBadgeCycleID(*badge);

        TwitchGql::selectGlobalBadge(
            badge->setID, badge->version, token,
            [weak = std::weak_ptr(state)] {
                auto state = weak.lock();
                if (!state)
                {
                    return;
                }
                state->inFlight = false;
                state->failures = 0;
            },
            [weak = std::weak_ptr(state), weakChannel,
             token](const QString &error) {
                if (auto state = weak.lock())
                {
                    state->onFailure(weakChannel, token, error);
                }
            });
    }

    void onFailure(const std::weak_ptr<TwitchChannel> &weakChannel,
                   const QString &token, const QString &error)
    {
        this->inFlight = false;
        qCWarning(chatterinoTwitch) << "Failed to change chat badge" << error;

        if (++this->failures < MAX_FAILURES)
        {
            return;
        }

        this->failures = 0;
        this->rejectedToken = token;
        if (auto channel = weakChannel.lock())
        {
            channel->addSystemMessage(
                QString("Couldn't change your badge, so it'll stay the same "
                        "until you restart Leafyrino or log in again. %1")
                    .arg(MoltorinoAuth::normalizeAuthError(
                        "changing your badge", error)));
        }
    }
};

ChatBadgeCycler::ChatBadgeCycler()
    : state_(std::make_shared<State>())
{
}

void ChatBadgeCycler::onMessageSent(
    const std::shared_ptr<TwitchChannel> &channel)
{
    if (!getSettings()->cycleChatBadge)
    {
        return;
    }

    auto user = getApp()->getAccounts()->twitch.getCurrent();
    if (user->isAnon())
    {
        return;
    }
    const auto userID = user->getUserId();

    auto &state = *this->state_;
    const auto now = std::chrono::steady_clock::now();
    const auto sinceLastRequest = now - state.lastRequest;
    if ((state.inFlight && sinceLastRequest < IN_FLIGHT_TIMEOUT) ||
        sinceLastRequest < MIN_CHANGE_INTERVAL)
    {
        return;
    }

    QString authError;
    const auto auth = MoltorinoAuth::resolveSelectedUserToken(&authError);
    if (!auth.hasToken())
    {
        if (state.missingLoginFor != userID)
        {
            state.missingLoginFor = userID;
            channel->addSystemMessage("Couldn't change your badge - " +
                                      authError);
        }
        return;
    }
    state.missingLoginFor.clear();

    if (state.rejectedToken == auth.token)
    {
        return;
    }

    if (state.availableFor == userID &&
        now - state.availableSince < BADGES_MAX_AGE)
    {
        State::changeBadge(this->state_, channel, auth.token);
        return;
    }

    state.inFlight = true;
    state.lastRequest = now;

    // global badges are the same in every channel, so any channel works
    TwitchGql::getChatSettingsBadges(
        user->getUserName(), auth.token,
        [weak = std::weak_ptr(this->state_),
         weakChannel = std::weak_ptr(channel), userID,
         token = auth.token](GqlChatSettingsBadges badges) {
            auto state = weak.lock();
            if (!state)
            {
                return;
            }
            state->available = std::move(badges.availableGlobal);
            state->availableFor = userID;
            state->availableSince = std::chrono::steady_clock::now();
            state->currentID = chatBadgeCycleID(badges.selectedGlobalBadge);

            State::changeBadge(state, weakChannel, token);
        },
        [weak = std::weak_ptr(this->state_),
         weakChannel = std::weak_ptr(channel),
         token = auth.token](const QString &error) {
            if (auto state = weak.lock())
            {
                state->onFailure(weakChannel, token, error);
            }
        });
}

}  // namespace chatterino
