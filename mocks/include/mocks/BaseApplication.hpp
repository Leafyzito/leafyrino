#pragma once

#include "common/Args.hpp"
#include "mocks/DisabledStreamerMode.hpp"
#include "mocks/EmptyApplication.hpp"
#include "mocks/TwitchUsers.hpp"
#include "providers/bttv/BttvLiveUpdates.hpp"
#include "providers/twitch/PubSubManager.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"

#include <QString>

namespace chatterino::mock {

/**
 * BaseApplication intends to be a mock application with a few more sane defaults, but with less configurability
 */
class BaseApplication : public EmptyApplication
{
public:
    BaseApplication(bool runMigrations = false)
        : settings(this->modes_, this->args_, this->settingsDir.path(),
                   {
                       .isTest = true,
                       .runMigrations = runMigrations,
                   })
        , updates(this->modes_, this->paths_)
        , theme(this->paths_)
        , fonts(this->settings)
    {
    }

    BaseApplication(const QString &settingsData, bool runMigrations = false)
        : EmptyApplication(settingsData)
        , settings(this->modes_, this->args_, this->settingsDir.path(),
                   {
                       .isTest = true,
                       .runMigrations = runMigrations,
                   })
        , updates(this->modes_, this->paths_)
        , theme(this->paths_)
        , fonts(this->settings)
    {
    }

    BaseApplication(const QString &settingsData, bool runMigrations,
                    bool runCleanup)
        : EmptyApplication(settingsData)
        , settings(this->modes_, this->args_, this->settingsDir.path(),
                   {
                       .isTest = true,
                       .runMigrations = runMigrations,
                       .runCleanup = runCleanup,
                   })
        , updates(this->modes_, this->paths_)
        , theme(this->paths_)
        , fonts(this->settings)
    {
    }

    Updates &getUpdates() override
    {
        return this->updates;
    }

    IStreamerMode *getStreamerMode() override
    {
        return &this->streamerMode;
    }

    Theme *getThemes() override
    {
        return &this->theme;
    }

    Fonts *getFonts() override
    {
        return &this->fonts;
    }

    ITwitchUsers *getTwitchUsers() override
    {
        return &this->twitchUsers;
    }

    BttvLiveUpdates *getBttvLiveUpdates() override
    {
        return nullptr;
    }

    SeventvEventAPI *getSeventvEventAPI() override
    {
        return nullptr;
    }

    // every TwitchChannel connects to the PubSub signals when it's created
    PubSub *getTwitchPubSub() override
    {
        return &this->pubSub;
    }

    Args args;
    Settings settings;
    Updates updates;
    DisabledStreamerMode streamerMode;
    Theme theme;
    Fonts fonts;
    TwitchUsers twitchUsers;
    PubSub pubSub{"wss://127.0.0.1:9050"};
};

}  // namespace chatterino::mock
