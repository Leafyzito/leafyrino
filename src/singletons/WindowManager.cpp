// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "singletons/WindowManager.hpp"

#include "Application.hpp"
#include "common/Args.hpp"
#include "common/Channel.hpp"
#include "common/QLogging.hpp"
#ifndef Q_OS_MACOS
#    include "controllers/tray/TrayController.hpp"
#endif
#include "debug/AssertInGuiThread.hpp"
#include "messages/MessageElement.hpp"
#include "providers/kick/KickChannel.hpp"
#include "providers/kick/KickChatServer.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "util/Backup.hpp"
#include "util/CombinePath.hpp"
#include "util/DebugCount.hpp"
#include "util/FilesystemHelpers.hpp"
#include "util/MultiChannel.hpp"
#include "util/SignalListener.hpp"
#include "util/Variant.hpp"
#include "widgets/AccountSwitchPopup.hpp"
#include "widgets/dialogs/SettingsDialog.hpp"
#include "widgets/FramelessEmbedWindow.hpp"
#include "widgets/helper/NotebookTab.hpp"
#include "widgets/Notebook.hpp"
#include "widgets/OverlayWindow.hpp"
#include "widgets/splits/Split.hpp"
#include "widgets/splits/SplitContainer.hpp"
#include "widgets/Window.hpp"

#include <pajlada/settings/backup.hpp>
#include <QApplication>
#include <QColor>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QSaveFile>
#include <QScreen>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <optional>

using namespace Qt::Literals;

namespace {

std::optional<bool> &shouldMoveOutOfBoundsWindow()
{
    static std::optional<bool> x;
    return x;
}

void closeWindowsRecursive(QWidget *window)
{
    if (window->isWindow() && window->isVisible())
    {
        window->close();
    }

    for (auto *child : window->children())
    {
        if (child->isWidgetType())
        {
            // We check if it's a widget above
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
            closeWindowsRecursive(static_cast<QWidget *>(child));
        }
    }
}

bool isManagedWindow(QWidget *widget,
                     const std::vector<chatterino::Window *> &windows)
{
    return std::ranges::any_of(windows, [widget](chatterino::Window *window) {
        return window == widget;
    });
}

void closeTransientTopLevelWidgets(
    const std::vector<chatterino::Window *> &windows)
{
    std::vector<QPointer<QWidget>> widgetsToClose;

    for (auto *widget : QApplication::topLevelWidgets())
    {
        if (widget == nullptr || !widget->isVisible() ||
            isManagedWindow(widget, windows))
        {
            continue;
        }

        widgetsToClose.emplace_back(widget);
    }

    for (const auto &widget : widgetsToClose)
    {
        if (widget != nullptr)
        {
            widget->close();
        }
    }
}

}  // namespace

namespace chatterino {

const QString WindowManager::WINDOW_LAYOUT_FILENAME(
    QStringLiteral("window-layout.json"));

void WindowManager::showSettingsDialog(QWidget *parent,
                                       SettingsDialogPreference preference)
{
    using namespace std::chrono_literals;

    if (this->appArgs.dontSaveSettings)
    {
        QMessageBox::critical(parent, "Leafyrino - Editing Settings Forbidden",
                              "Settings cannot be edited when running with\n"
                              "commandline arguments such as '-c'.");
    }
    else
    {
        auto *mainWindow = &this->getMainWindow();
        QTimer::singleShot(80ms, mainWindow, [mainWindow, preference] {
            SettingsDialog::showDialog(mainWindow, preference);
        });
    }
}

void WindowManager::showAccountSelectPopup(QPoint point)
{
    static auto *w = new AccountSwitchPopup;

    if (w->hasFocus())
    {
        w->hide();
        return;
    }

    w->refresh();

    w->moveTo(point - QPoint(30, 0), widgets::BoundsChecking::CursorPosition);
    w->show();
    w->setFocus();
}

WindowManager::WindowManager(const Args &appArgs_, const Paths &paths,
                             Settings &settings, Theme &themes_, Fonts &fonts)
    : themes(themes_)
    , appArgs(appArgs_)
    , windowLayoutFilePath(combinePath(paths.settingsDirectory,
                                       WindowManager::WINDOW_LAYOUT_FILENAME))
    , updateWordTypeMaskListener([this] {
        this->updateWordTypeMask();
    })
    , forceLayoutChannelViewsListener([this] {
        this->forceLayoutChannelViews();
    })
    , layoutChannelViewsListener([this] {
        this->layoutChannelViews();
    })
    , invalidateChannelViewBuffersListener([this] {
        this->invalidateChannelViewBuffers();
    })
    , repaintVisibleChatWidgetsListener([this] {
        this->repaintVisibleChatWidgets();
    })
{
    qCDebug(chatterinoWindowmanager) << "init WindowManager";

    this->updateWordTypeMaskListener.add(settings.showTimestamps);
    this->updateWordTypeMaskListener.add(settings.showHeaderTimestamps);
    this->updateWordTypeMaskListener.add(settings.showAnnouncementHeader);
    this->updateWordTypeMaskListener.add(settings.showSubscriptionHeader);
    this->updateWordTypeMaskListener.add(settings.showWatchStreakHeader);
    this->updateWordTypeMaskListener.add(settings.showBadgesGlobalAuthority);
    this->updateWordTypeMaskListener.add(settings.showBadgesPredictions);
    this->updateWordTypeMaskListener.add(settings.showBadgesChannelAuthority);
    this->updateWordTypeMaskListener.add(settings.showBadgesSubscription);
    this->updateWordTypeMaskListener.add(settings.showBadgesVanity);
    this->updateWordTypeMaskListener.add(settings.showBadgesChatterino);
    this->updateWordTypeMaskListener.add(settings.showBadgesFfz);
    this->updateWordTypeMaskListener.add(settings.showBadgesBttv);
    this->updateWordTypeMaskListener.add(settings.showBadgesSevenTV);
    this->updateWordTypeMaskListener.add(settings.showBadgesHomiesSupporter);
    this->updateWordTypeMaskListener.add(settings.showBadgesHomiesCustom);
    this->updateWordTypeMaskListener.add(settings.showBadgesMoltorino);
    this->updateWordTypeMaskListener.add(settings.showBadgesFolhinha);
    this->updateWordTypeMaskListener.add(settings.showBadgesFfzAp);
    this->updateWordTypeMaskListener.add(settings.showBadgesDankChat);
    this->updateWordTypeMaskListener.add(settings.showBadgesChatsen);
    this->updateWordTypeMaskListener.add(settings.showBadgesBluzyrino);
    this->updateWordTypeMaskListener.add(settings.showBadgesJilChat);
    this->updateWordTypeMaskListener.add(settings.showBadgesBadgeHQ);
    this->updateWordTypeMaskListener.add(settings.showBadgesLimerino);
    this->updateWordTypeMaskListener.add(settings.enableEmoteImages);
    this->updateWordTypeMaskListener.add(settings.lowercaseDomains);
    this->updateWordTypeMaskListener.add(settings.showReplyButton);

    this->forceLayoutChannelViewsListener.add(
        settings.moderationActions.delayedItemsChanged);
    this->forceLayoutChannelViewsListener.add(
        settings.sharedHighlights.delayedItemsChanged);
    this->forceLayoutChannelViewsListener.add(
        settings.removeSpacesBetweenEmotes);
    this->forceLayoutChannelViewsListener.add(settings.emoteScale);
    this->forceLayoutChannelViewsListener.add(settings.gigantifiedEmoteScale);
    this->forceLayoutChannelViewsListener.add(settings.twitchGifScale);
    this->forceLayoutChannelViewsListener.add(settings.enableEmoteModifiers);
    this->forceLayoutChannelViewsListener.add(settings.disabledEmoteModifiers);
    this->forceLayoutChannelViewsListener.add(
        settings.hideMessageTimestampsWhenLive);
    this->forceLayoutChannelViewsListener.add(settings.timestampFormat);
    this->forceLayoutChannelViewsListener.add(
        settings.showTimestampDateTooltip);
    this->forceLayoutChannelViewsListener.add(settings.collpseMessagesMinLines);
    this->forceLayoutChannelViewsListener.add(settings.enableGigantifyEmotes);
    this->forceLayoutChannelViewsListener.add(settings.enableFfzGiantEmotes);
    this->forceLayoutChannelViewsListener.add(
        settings.showPinButtonOnModeratorsMode);
    this->forceLayoutChannelViewsListener.add(settings.showSelfDeleteButton);
    this->forceLayoutChannelViewsListener.add(
        settings.enableRepeatedMessageDetector);
    this->forceLayoutChannelViewsListener.add(
        settings.repeatedMessagesShowOnlyModerationMode);
    this->forceLayoutChannelViewsListener.add(
        settings.repeatedMessagesShowInUsercards);
    this->forceLayoutChannelViewsListener.add(settings.colorUsernames);
    this->forceLayoutChannelViewsListener.add(settings.boldUsernames);
    this->forceLayoutChannelViewsListener.add(settings.readableUsernameColors);
    this->forceLayoutChannelViewsListener.add(
        settings.showBlockedTermAutomodMessages);
    this->forceLayoutChannelViewsListener.add(
        settings.automodMatchHighlightColor);
    this->forceLayoutChannelViewsListener.add(
        settings.automodMatchHighlightStyle);
    this->forceLayoutChannelViewsListener.add(settings.hideModerated);
    this->forceLayoutChannelViewsListener.add(
        settings.streamerModeHideModActions);
    this->forceLayoutChannelViewsListener.add(
        settings.streamerModeHideRestrictedUsers);
    this->forceLayoutChannelViewsListener.add(this->themes.updated);
    this->forceLayoutChannelViewsListener.add(fonts.fontChanged);

    this->layoutChannelViewsListener.add(settings.timestampFormat);

    this->invalidateChannelViewBuffersListener.add(settings.alternateMessages);
    this->invalidateChannelViewBuffersListener.add(settings.separateMessages);
    this->invalidateChannelViewBuffersListener.add(settings.fadeMessageHistory);
    this->invalidateChannelViewBuffersListener.add(
        settings.normalNonceDetection);
    this->invalidateChannelViewBuffersListener.add(settings.webchatColor);
    this->invalidateChannelViewBuffersListener.add(settings.androidColor);
    this->invalidateChannelViewBuffersListener.add(settings.iosColor);
    this->invalidateChannelViewBuffersListener.add(settings.mobileNewColor);
    this->invalidateChannelViewBuffersListener.add(
        settings.clientDetectionIcon);

    this->repaintVisibleChatWidgetsListener.add(
        this->themes.repaintVisibleChatWidgets_);

    this->saveTimer = new QTimer;

    this->saveTimer->setSingleShot(true);

    QObject::connect(this->saveTimer, &QTimer::timeout, [] {
        getApp()->getWindows()->save();
    });

#ifndef Q_OS_MACOS
    this->trayController_ = std::make_unique<TrayController>(*this);
#endif

    this->updateWordTypeMask();
}

WindowManager::~WindowManager() = default;

MessageElementFlags WindowManager::getWordFlags()
{
    return this->wordFlags_;
}

void WindowManager::updateWordTypeMask()
{
    using MEF = MessageElementFlag;
    auto *settings = getSettings();

    // text
    auto flags = MessageElementFlags(MEF::Text);

    // timestamp
    if (settings->showTimestamps)
    {
        flags.set(MEF::Timestamp);
    }
    if (settings->showHeaderTimestamps)
    {
        flags.set(MEF::HeaderTimestamp);
    }
    if (settings->showAnnouncementHeader)
    {
        flags.set(MEF::AnnouncementHeader);
    }
    if (settings->showSubscriptionHeader)
    {
        flags.set(MEF::SubscriptionHeader);
    }
    if (settings->showWatchStreakHeader)
    {
        flags.set(MEF::WatchStreakHeader);
    }
    flags.set(MEF::Mention);

    // emotes
    if (settings->enableEmoteImages)
    {
        flags.set(MEF::EmoteImage);
    }
    flags.set(MEF::EmoteText);
    flags.set(MEF::EmojiText);

    // bits
    flags.set(MEF::BitsAmount);
    flags.set(settings->animateEmotes ? MEF::BitsAnimated : MEF::BitsStatic);

    // badges
    flags.set(MEF::BadgeSharedChannel);
    flags.set(settings->showBadgesGlobalAuthority ? MEF::BadgeGlobalAuthority
                                                  : MEF::None);
    flags.set(settings->showBadgesPredictions ? MEF::BadgePredictions
                                              : MEF::None);
    flags.set(settings->showBadgesChannelAuthority ? MEF::BadgeChannelAuthority
                                                   : MEF::None);
    flags.set(settings->showBadgesSubscription ? MEF::BadgeSubscription
                                               : MEF::None);
    flags.set(settings->showBadgesVanity ? MEF::BadgeVanity : MEF::None);
    flags.set(settings->showBadgesChatterino ? MEF::BadgeChatterino
                                             : MEF::None);
    flags.set(settings->showBadgesFfz ? MEF::BadgeFfz : MEF::None);
    flags.set(settings->showBadgesBttv ? MEF::BadgeBttv : MEF::None);
    flags.set(settings->showBadgesSevenTV ? MEF::BadgeSevenTV : MEF::None);
    flags.set(settings->showBadgesHomiesSupporter.getValue()
                  ? MEF::BadgeHomiesSupporter
                  : MEF::None);
    flags.set(settings->showBadgesHomiesCustom.getValue()
                  ? MEF::BadgeHomiesCustom
                  : MEF::None);
    flags.set(settings->showBadgesMoltorino ? MEF::BadgeMoltorino : MEF::None);
    flags.set(settings->showBadgesFolhinha ? MEF::BadgeFolhinha : MEF::None);
    flags.set(settings->showBadgesFfzAp ? MEF::BadgeFfzAp : MEF::None);
    flags.set(settings->showBadgesDankChat ? MEF::BadgeDankChat : MEF::None);
    flags.set(settings->showBadgesChatsen ? MEF::BadgeChatsen : MEF::None);
    flags.set(settings->showBadgesBluzyrino ? MEF::BadgeBluzyrino : MEF::None);
    flags.set(settings->showBadgesJilChat ? MEF::BadgeJilChat : MEF::None);
    flags.set(settings->showBadgesBadgeHQ ? MEF::BadgeBadgeHQ : MEF::None);
    flags.set(settings->showBadgesLimerino ? MEF::BadgeLimerino : MEF::None);

    // username
    flags.set(MEF::Username);

    // replies
    flags.set(MEF::RepliedMessage);
    flags.set(settings->showReplyButton ? MEF::ReplyButton : MEF::None);

    // misc
    flags.set(MEF::AlwaysShow);
    flags.set(MEF::Collapsed);
    flags.set(MEF::LowercaseLinks, settings->lowercaseDomains);
    flags.set(MEF::ChannelPointReward);
    flags.set(MEF::TwitchGif);

    // update flags
    MessageElementFlags newFlags = static_cast<MessageElementFlags>(flags);

    if (newFlags != this->wordFlags_)
    {
        this->wordFlags_ = newFlags;

        this->wordFlagsChanged.invoke();
    }
}

void WindowManager::layoutChannelViews(Channel *channel)
{
    this->layoutRequested.invoke(channel);
}

void WindowManager::forceLayoutChannelViews()
{
    this->incGeneration();
    this->layoutChannelViews(nullptr);
}

void WindowManager::invalidateChannelViewBuffers(Channel *channel)
{
    this->invalidateBuffersRequested.invoke(channel);
}

void WindowManager::repaintVisibleChatWidgets(Channel *channel)
{
    this->layoutRequested.invoke(channel);
}

void WindowManager::repaintGifEmotes()
{
    this->gifRepaintRequested.invoke();
}

// void WindowManager::updateAll()
//{
//    if (this->mainWindow != nullptr) {
//        this->mainWindow->update();
//    }
//}

Window &WindowManager::getMainWindow()
{
    assertInGuiThread();

    return *this->mainWindow_;
}

Window *WindowManager::getLastSelectedWindow() const
{
    assertInGuiThread();
    if (this->selectedWindow_ == nullptr)
    {
        return this->mainWindow_;
    }

    return this->selectedWindow_;
}

std::span<Window *const> WindowManager::windows() const
{
    return this->windows_;
}

Window &WindowManager::createWindow(WindowType type,
                                    const CreateWindowArgs &args)
{
    assertInGuiThread();

    auto *const realParent = [&]() -> QWidget * {
        if (args.parent)
        {
            // If a parent is explicitly specified, we use that immediately.
            return args.parent;
        }

        // FIXME: On Windows, parenting popup windows causes unwanted behavior (see
        //        https://github.com/Chatterino/chatterino2/issues/4179 for discussion). Ideally, we
        //        would use a different solution rather than relying on OS-specific code but this is
        //        the low-effort fix for now.
#ifndef Q_OS_WIN
        if (type == WindowType::Popup)
        {
            // On some window managers, popup windows require a parent to behave correctly. See
            // https://github.com/Chatterino/chatterino2/pull/1843 for additional context.
            return &(this->getMainWindow());
        }
#endif

        // If no parent is set and something other than a popup window is being created, we fall
        // back to the default behavior of no parent.
        return nullptr;
    }();

    auto *window = new Window(type, realParent);
    assert(!window->testAttribute(Qt::WA_WState_Created));
    switch (type)
    {
        case WindowType::Main: {
            window->setWindowRole(u"chatterino.main"_s);
        }
        break;
        case WindowType::Popup: {
            size_t popupID = this->takePopupID(args.popupID);
            window->setWindowRole(u"chatterino.popup." %
                                  QString::number(popupID));
            window->setPopupID(popupID);
            qCDebug(chatterinoWindowmanager)
                << "Creating popup with ID" << popupID;
        }
        break;
        case WindowType::Attached:
            break;  // No window role for you.
    }

    this->windows_.push_back(window);
    if (args.show)
    {
        window->show();
    }

    if (type != WindowType::Main)
    {
        window->setAttribute(Qt::WA_DeleteOnClose);

        auto popupID = window->popupID();
        QObject::connect(window, &QWidget::destroyed, this,
                         [this, window, popupID] {
                             std::erase(this->windows_, window);
                             if (popupID)
                             {
                                 this->closePopup(*popupID);
                             }
                         });
    }

    return *window;
}

Window &WindowManager::openInPopup(ChannelPtr channel)
{
    auto &popup = this->createWindow(WindowType::Popup, {
                                                            .show = true,
                                                        });
    auto *split =
        popup.getNotebook().getOrAddSelectedPage()->appendNewSplit(false);
    split->setChannel(channel);

    return popup;
}

void WindowManager::select(Split *split)
{
    this->selectSplit.invoke(split);
}

void WindowManager::select(SplitContainer *container)
{
    this->selectSplitContainer.invoke(container);
}

void WindowManager::scrollToMessage(const MessagePtr &message)
{
    this->scrollToMessageSignal.invoke(message);
}

void WindowManager::openChannelOrMessageFromTray(const QString &channelName,
                                                 const QString &messageId)
{
    assertInGuiThread();

    auto normalizedChannel = channelName.trimmed();
    if (normalizedChannel.startsWith('#'))
    {
        normalizedChannel.remove(0, 1);
    }
    if (normalizedChannel.isEmpty())
    {
        this->showMainWindow();
        return;
    }

    this->showMainWindow();

    MessagePtr targetMessage;
    auto channel = getApp()->getTwitch()->getChannelOrEmpty(normalizedChannel);
    if (!messageId.isEmpty() && channel != nullptr && !channel->isEmpty())
    {
        targetMessage = channel->findMessageByID(messageId);
    }

    auto scrollToTargetMessage = [this, targetMessage] {
        if (targetMessage != nullptr)
        {
            QTimer::singleShot(0, this, [this, targetMessage] {
                this->scrollToMessage(targetMessage);
            });
        }
    };

    for (auto *window : this->windows_)
    {
        if (window == nullptr)
        {
            continue;
        }

        auto &notebook = window->getNotebook();
        for (int i = 0; i < notebook.getPageCount(); ++i)
        {
            auto *page = dynamic_cast<SplitContainer *>(notebook.getPageAt(i));
            if (page == nullptr)
            {
                continue;
            }

            for (auto *split : page->getSplits())
            {
                if (split == nullptr || split->getChannel() == nullptr)
                {
                    continue;
                }

                if (split->getChannel()->getName().compare(
                        normalizedChannel, Qt::CaseInsensitive) == 0)
                {
                    if (window->isMinimized())
                    {
                        window->showNormal();
                    }
                    else
                    {
                        window->show();
                    }
                    window->raise();
                    window->activateWindow();
                    this->selectedWindow_ = window;
                    notebook.select(page);
                    page->setSelected(split);
                    split->setFocus();
                    scrollToTargetMessage();
                    return;
                }
            }
        }
    }

    auto &mainWindow = this->getMainWindow();
    auto *page = mainWindow.getNotebook().getOrAddSelectedPage();
    if (page == nullptr)
    {
        scrollToTargetMessage();
        return;
    }

    auto *split = page->appendNewSplit(false);
    if (split == nullptr)
    {
        scrollToTargetMessage();
        return;
    }

    split->setChannel(
        getApp()->getTwitch()->getOrAddChannel(normalizedChannel));
    mainWindow.getNotebook().select(page);
    page->setSelected(split);
    split->setFocus();
    scrollToTargetMessage();
}

void WindowManager::showMainWindow()
{
    assertInGuiThread();

    if (this->mainWindow_ == nullptr)
    {
        return;
    }

    auto windowsToRestore = this->trayHiddenWindows_;
    this->trayHiddenWindows_.clear();
    for (auto *window : windowsToRestore)
    {
        if (window == nullptr)
        {
            continue;
        }

        if (window->isMinimized())
        {
            window->showNormal();
        }
        else
        {
            window->show();
        }
    }

    if (this->mainWindow_->isMinimized())
    {
        this->mainWindow_->showNormal();
    }
    else
    {
        this->mainWindow_->show();
    }

    this->mainWindow_->raise();
    this->mainWindow_->activateWindow();
    this->selectedWindow_ = this->mainWindow_;

#ifndef Q_OS_MACOS
    if (this->trayController_ != nullptr)
    {
        this->trayController_->markWindowShown();
    }
#endif
}

bool WindowManager::hideMainWindowToTray()
{
#ifdef Q_OS_MACOS
    return false;
#else
    assertInGuiThread();

    if (this->shuttingDown_ || isAppAboutToQuit())
    {
        return false;
    }

#    ifndef QT_NO_SESSIONMANAGER
    if (qApp != nullptr && qApp->isSavingSession())
    {
        qCDebug(chatterinoWindowmanager)
            << "Skipping tray hide during session shutdown";
        return false;
    }
#    endif

    if (this->trayController_ == nullptr ||
        !this->trayController_->canHideToTray())
    {
        return false;
    }

    this->save();
    closeTransientTopLevelWidgets(this->windows_);
    this->trayController_->hideToTray();

    this->trayHiddenWindows_.clear();
    for (auto *window : this->windows_)
    {
        if (window != nullptr && window->isVisible())
        {
            this->trayHiddenWindows_.push_back(window);
            window->hide();
        }
    }

    this->selectedWindow_ = nullptr;
    return true;
#endif
}

void WindowManager::notifyTrayHighlight(const Channel *channel,
                                        const MessagePtr &message,
                                        bool playSound)
{
#ifdef Q_OS_MACOS
    (void)channel;
    (void)message;
    (void)playSound;
#else
    if (this->trayController_ != nullptr)
    {
        this->trayController_->notifyHighlight(channel, message, playSound);
    }
#endif
}

QRect WindowManager::emotePopupBounds() const
{
    return this->emotePopupBounds_;
}

void WindowManager::setEmotePopupBounds(QRect bounds)
{
    if (this->emotePopupBounds_ != bounds)
    {
        this->emotePopupBounds_ = bounds;
        this->queueSave();
    }
}

void WindowManager::initialize()
{
    assertInGuiThread();

    {
        WindowLayout windowLayout;

        if (std::optional<WindowLayout> layout =
                this->appArgs.makeCustomChannelLayout(
                    this->windowLayoutFilePath))
        {
            windowLayout = layout.value();
        }
        else
        {
            backup::loadWithBackups(
                backup::FileData{
                    .fileName = WindowManager::WINDOW_LAYOUT_FILENAME,
                    .directory = getApp()->getPaths().settingsDirectory,
                    .fileKind = u"Window layout"_s,
                    .fileDescription =
                        u"This file contains the positions of open windows, their tabs and splits."_s,
                },
                [&]() -> ExpectedStr<void> {
                    auto res = this->loadWindowLayoutFromFile();
                    if (!res)
                    {
                        return makeUnexpected(std::move(res).error());
                    }
                    windowLayout = *std::move(res);
                    return {};
                });
        }

        auto desired = this->appArgs.activateChannel;
        if (desired)
        {
            windowLayout.activateOrAddChannel(desired->provider, desired->name);
        }

        this->emotePopupBounds_ = windowLayout.emotePopupBounds_;

        this->applyWindowLayout(windowLayout);
    }

    if (this->appArgs.isFramelessEmbed)
    {
        this->framelessEmbedWindow_.reset(new FramelessEmbedWindow);
        this->framelessEmbedWindow_->show();
    }

    // No main window has been created from loading, create an empty one
    if (this->mainWindow_ == nullptr)
    {
        this->mainWindow_ = &this->createWindow(WindowType::Main, {});
        this->mainWindow_->getNotebook().addPage(true);

        // TODO: don't create main window if it's a frameless embed
        if (this->appArgs.isAnyEmbed())
        {
            this->mainWindow_->hide();
        }
    }
}

void WindowManager::save()
{
    if (this->appArgs.dontSaveSettings)
    {
        return;
    }

    if (this->shuttingDown_)
    {
        qCDebug(chatterinoWindowmanager) << "Skipping save (shutting down)";
        return;
    }

    qCDebug(chatterinoWindowmanager) << "Saving";
    assertInGuiThread();

    if (this->windows_.empty())
    {
        qCWarning(chatterinoWindowmanager)
            << "Skipping window layout save because no windows are managed";
        return;
    }

    QJsonDocument document;

    // "serialize"
    QJsonArray windowArr;
    for (Window *window : this->windows_)
    {
        QJsonObject windowObj;

        // window type
        switch (window->getType())
        {
            case WindowType::Main:
                windowObj.insert("type", "main");
                break;

            case WindowType::Popup:
                windowObj.insert("type", "popup");
                break;

            case WindowType::Attached:;
        }

        if (window->isMaximized())
        {
            windowObj.insert("state", "maximized");
        }
        else if (window->isMinimized())
        {
            windowObj.insert("state", "minimized");
        }

        // window geometry
        auto rect = window->getBounds();

        windowObj.insert("x", rect.x());
        windowObj.insert("y", rect.y());
        windowObj.insert("width", rect.width());
        windowObj.insert("height", rect.height());

        auto popupID = window->popupID();
        if (popupID)
        {
            windowObj.insert("popupID", static_cast<qsizetype>(*popupID));
        }

        windowObj["emotePopup"] = QJsonObject{
            {"x", this->emotePopupBounds_.x()},
            {"y", this->emotePopupBounds_.y()},
            {"width", this->emotePopupBounds_.width()},
            {"height", this->emotePopupBounds_.height()},
        };

        // window tabs
        QJsonArray tabsArr;

        for (int tabIndex = 0; tabIndex < window->getNotebook().getPageCount();
             tabIndex++)
        {
            QJsonObject tabObj;
            SplitContainer *tab = dynamic_cast<SplitContainer *>(
                window->getNotebook().getPageAt(tabIndex));
            assert(tab != nullptr);

            bool isSelected = window->getNotebook().getSelectedPage() == tab;
            WindowManager::encodeTab(tab, isSelected, tabObj);
            tabsArr.append(tabObj);
        }

        windowObj.insert("tabs", tabsArr);
        windowArr.append(windowObj);
    }

    QJsonObject obj;
    obj.insert("windows", windowArr);
    document.setObject(obj);

    // save file
    std::error_code ec;
    pajlada::Settings::Backup::saveWithBackup(
        qStringToStdPath(this->windowLayoutFilePath),
        {.enabled = true, .numSlots = 9},
        [&](const auto &path, auto &ec) {
            QSaveFile file(stdPathToQString(path));
            if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            {
                ec = std::make_error_code(std::errc::io_error);
                DebugCount::increase(DebugObject::WindowLayoutSaveError);
                return;
            }

            file.write(document.toJson(QJsonDocument::Indented));
            if (!file.commit() || file.error() != QFile::NoError)
            {
                ec = std::make_error_code(std::errc::io_error);
                DebugCount::increase(DebugObject::WindowLayoutSaveError);
                return;
            }
            DebugCount::increase(DebugObject::WindowLayoutSave);
        },
        ec);

    if (ec)
    {
        // TODO(Qt 6.5): drop fromStdString
        qCWarning(chatterinoWindowmanager)
            << "Failed to save windowlayout"
            << QString::fromStdString(ec.message());
    }
}

void WindowManager::sendAlert()
{
    int flashDuration = 2500;
    if (getSettings()->longAlerts)
    {
        flashDuration = 0;
    }
    QApplication::alert(this->getMainWindow().window(), flashDuration);
}

void WindowManager::queueSave()
{
    using namespace std::chrono_literals;

    DebugCount::increase(DebugObject::WindowLayoutSaveQueued);

    this->saveTimer->start(10s);
}

void WindowManager::toggleAllOverlayInertia()
{
    // check if any window is not inert
    bool anyNonInert = false;
    for (auto *window : this->windows_)
    {
        if (anyNonInert)
        {
            break;
        }
        window->getNotebook().forEachSplit([&](auto *split) {
            auto *overlay = split->overlayWindow();
            if (overlay)
            {
                anyNonInert = anyNonInert || !overlay->isInert();
            }
        });
    }

    for (auto *window : this->windows_)
    {
        window->getNotebook().forEachSplit([&](auto *split) {
            auto *overlay = split->overlayWindow();
            if (overlay)
            {
                overlay->setInert(anyNonInert);
            }
        });
    }
}

std::set<QString> WindowManager::getVisibleChannelNames() const
{
    std::set<QString> visible;
    for (auto *window : this->windows_)
    {
        auto *page = window->getNotebook().getSelectedPage();
        if (!page)
        {
            continue;
        }

        for (auto *split : page->getSplits())
        {
            visible.emplace(split->getChannel()->getName());
        }
    }

    return visible;
}

QJsonArray WindowManager::getOpenTabSnapshot() const
{
    QJsonArray windowsArray;

    for (auto *window : this->windows_)
    {
        QJsonObject windowObj;
        windowObj["windowType"] = static_cast<int>(window->getType());
        windowObj["activeWindow"] = window->isActiveWindow();

        QJsonArray tabsArray;
        auto &notebook = window->getNotebook();
        auto *selectedPage = notebook.getSelectedPage();

        for (int tabIndex = 0; tabIndex < notebook.getPageCount(); ++tabIndex)
        {
            auto *page =
                dynamic_cast<SplitContainer *>(notebook.getPageAt(tabIndex));
            if (page == nullptr)
            {
                continue;
            }

            QJsonObject tabObj;
            tabObj["index"] = tabIndex;
            tabObj["selected"] = selectedPage == page;
            if (auto *tab = page->getTab();
                tab != nullptr && tab->hasCustomTitle())
            {
                tabObj["customTitle"] = tab->getCustomTitle();
            }

            QJsonArray channelsArray;
            for (auto *split : page->getSplits())
            {
                if (auto channel = split->getChannel())
                {
                    channelsArray.append(channel->getName());
                }
            }
            tabObj["channels"] = channelsArray;

            if (auto *selectedSplit = page->getSelectedSplit())
            {
                if (auto selectedChannel = selectedSplit->getChannel())
                {
                    tabObj["selectedChannel"] = selectedChannel->getName();
                }
            }

            tabsArray.append(tabObj);
        }

        windowObj["tabs"] = tabsArray;
        windowsArray.append(windowObj);
    }

    return windowsArray;
}

void WindowManager::encodeTab(SplitContainer *tab, bool isSelected,
                              QJsonObject &obj)
{
    // custom tab title
    if (tab->getTab()->hasCustomTitle())
    {
        obj.insert("title", tab->getTab()->getCustomTitle());
    }

    // custom tab color
    if (tab->getTab()->hasCustomTabColor())
    {
        obj.insert("tabColor",
                   tab->getTab()->getCustomTabColor().name(QColor::HexArgb));
    }

    // selected
    if (isSelected)
    {
        obj.insert("selected", true);
    }

    // highlighting on new messages
    obj.insert("highlightsEnabled", tab->getTab()->hasHighlightsEnabled());

    obj.insert("alwaysShow", tab->getTab()->alwaysShow());

    // splits
    obj.insert("splits2", std::visit(
                              [](auto &&it) {
                                  return it.toJson();
                              },
                              tab->buildDescriptor()));
}

void WindowManager::closeAll()
{
    assertInGuiThread();

    qCDebug(chatterinoWindowmanager) << "Shutting down (closing windows)";
    this->shuttingDown_ = true;

    for (Window *window : this->windows_)
    {
        closeWindowsRecursive(window);
    }
}

int WindowManager::getGeneration() const
{
    return this->generation_;
}

void WindowManager::incGeneration()
{
    this->generation_++;
}

ExpectedStr<WindowLayout> WindowManager::loadWindowLayoutFromFile() const
{
    return WindowLayout::loadFromFile(this->windowLayoutFilePath);
}

void WindowManager::applyWindowLayout(const WindowLayout &layout)
{
    if (this->appArgs.dontLoadMainWindow)
    {
        return;
    }

    // Set emote popup position
    this->emotePopupBounds_ = layout.emotePopupBounds_;

    for (const auto &windowData : layout.windows_)
    {
        auto type = windowData.type_;

        Window &window = this->createWindow(type, {
                                                      .show = false,
                                                  });

        if (type == WindowType::Main)
        {
            assert(this->mainWindow_ == nullptr);

            this->mainWindow_ = &window;
        }

        // get geometry
        {
            // out of bounds windows
            auto screens = QApplication::screens();
            bool outOfBounds =
                !qEnvironmentVariableIsSet("I3SOCK") &&
                std::none_of(screens.begin(), screens.end(),
                             [&](QScreen *screen) {
                                 return screen->availableGeometry().intersects(
                                     windowData.geometry_);
                             });

            // ask if move into bounds
            auto &&should = shouldMoveOutOfBoundsWindow();
            if (outOfBounds && !should)
            {
                should =
                    QMessageBox(QMessageBox::Icon::Warning,
                                "Windows out of bounds",
                                "Some windows were detected out of bounds. "
                                "Should they be moved into bounds?",
                                QMessageBox::Yes | QMessageBox::No)
                        .exec() == QMessageBox::Yes;
            }

            if ((!outOfBounds || !should.value()) &&
                windowData.geometry_.x() != -1 &&
                windowData.geometry_.y() != -1 &&
                windowData.geometry_.width() != -1 &&
                windowData.geometry_.height() != -1)
            {
                // Have to offset x by one because qt moves the window 1px too
                // far to the left:w

                window.setInitialBounds(
                    {
                        windowData.geometry_.x(),
                        windowData.geometry_.y(),
                        windowData.geometry_.width(),
                        windowData.geometry_.height(),
                    },
                    widgets::BoundsChecking::Off);
            }
        }

        // open tabs
        for (const auto &tab : windowData.tabs_)
        {
            SplitContainer *page = window.getNotebook().addPage(false);

            // set custom title
            if (!tab.customTitle_.isEmpty())
            {
                page->getTab()->setCustomTitle(tab.customTitle_);
            }

            // set custom tab color
            if (!tab.customTabColor_.isEmpty())
            {
                QColor color(tab.customTabColor_);
                if (color.isValid())
                {
                    page->getTab()->setCustomTabColor(color);
                }
            }

            // selected
            if (tab.selected_)
            {
                window.getNotebook().select(page);
            }

            // highlighting on new messages
            page->getTab()->setHighlightsEnabled(tab.highlightsEnabled_);

            page->getTab()->setAlwaysShow(tab.alwaysShow_);

            if (tab.rootNode_)
            {
                page->applyFromDescriptor(*tab.rootNode_);
            }
        }
        window.show();

        // Set window state
        switch (windowData.state_)
        {
            case WindowDescriptor::State::Minimized: {
                window.setWindowState(Qt::WindowMinimized);
            }
            break;

            case WindowDescriptor::State::Maximized: {
                window.setWindowState(Qt::WindowMaximized);
            }
            break;

            case WindowDescriptor::State::None:
                break;
        }
    }

    // We might've opened a few popups, so make sure the next ID is unused.
    this->refreshNextPopupID();
}

size_t WindowManager::takePopupID(std::optional<size_t> preferred)
{
    size_t id = this->nextPopupID;
    if (preferred && !this->usedPopupIDs.contains(*preferred))
    {
        id = *preferred;
    }
    assert(!this->usedPopupIDs.contains(id));
    this->usedPopupIDs.insert(id);
    this->refreshNextPopupID();
    return id;
}

void WindowManager::closePopup(size_t id)
{
    // The user closed a popup. Remember this ID, so the popup will get this ID.
    this->nextPopupID = id;
    this->usedPopupIDs.remove(id);
}

void WindowManager::refreshNextPopupID()
{
    size_t selected = 1;
    while (this->usedPopupIDs.contains(selected))
    {
        selected += 1;
    }
    this->nextPopupID = selected;
}

}  // namespace chatterino
