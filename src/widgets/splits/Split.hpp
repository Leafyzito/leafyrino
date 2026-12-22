// SPDX-FileCopyrightText: 2016 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "common/Aliases.hpp"
#include "common/Channel.hpp"
#include "player/PlayerOptions.hpp"
#include "widgets/BaseWidget.hpp"
#include "widgets/splits/SplitCommon.hpp"

#include <boost/signals2.hpp>
#include <pajlada/signals/signalholder.hpp>
#include <QDateTime>
#include <QFont>
#include <QPointer>
#include <QSet>
#include <QShortcut>
#include <QShowEvent>
#include <QString>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

namespace chatterino {

class AutoModReviewBar;
class ChannelView;
class MessageView;
class SplitHeader;
class PinnedMessageBanner;
class PlayerChannel;
class PlayerView;
class PollBanner;
class PredictionBanner;
class SplitInput;
class SplitContainer;
class SplitOverlay;
class SplitMpsOverlay;
class SelectChannelDialog;
class OverlayWindow;
class TwitchChannel;

struct SplitDescriptor;

// Each ChatWidget consists of three sub-elements that handle their own part of
// the chat widget: ChatWidgetHeader
//   - Responsible for rendering which channel the ChatWidget is in, and the
//   menu in the top-left of
//     the chat widget
// ChatWidgetView
//   - Responsible for rendering all chat messages, and the scrollbar
// ChatWidgetInput
//   - Responsible for rendering and handling user text input
//
// Each sub-element has a reference to the parent Chat Widget
class Split : public BaseWidget
{
    friend class SplitInput;

    Q_OBJECT

public:
    explicit Split(QWidget *parent);

    ~Split() override;

    pajlada::Signals::NoArgSignal channelChanged;
    pajlada::Signals::NoArgSignal focused;
    pajlada::Signals::NoArgSignal focusLost;
    /// The player was added, removed, started, stopped or muted
    pajlada::Signals::NoArgSignal playerChanged;

    ChannelView &getChannelView();
    SplitInput &getInput();

    /// Expanded pinned-message preview, or nullptr if unavailable.
    MessageView *pinnedExpandedMessageView() const;

    IndirectChannel getIndirectChannel() const;
    ChannelPtr getChannel() const;
    ChannelPtr getSelectedChannel() const;
    void setChannel(IndirectChannel newChannel);

    void setFilters(const QList<QUuid> ids);
    QList<QUuid> getFilters() const;

    void setModerationMode(bool value);
    bool getModerationMode() const;

    /// Channel login the /automod queue is filtered to, empty for all
    void setAutoModChannelFilter(QString channel);
    QString getAutoModChannelFilter() const;

    /// Only set while this split shows a player instead of a chat
    PlayerView *getPlayerView() const;
    /// Used for the next player, this doesn't change a current one
    void setPlayerOptions(PlayerOptions options);

    std::optional<bool> checkSpellingOverride() const;
    void setCheckSpellingOverride(std::optional<bool> override);

    bool perSplitHidePinnedMessage() const;
    void setPerSplitHidePinnedMessage(bool hide);
    bool perSplitHidePrediction() const;
    void setPerSplitHidePrediction(bool hide);
    bool perSplitHidePoll() const;
    void setPerSplitHidePoll(bool hide);
    void setPerSplitHideAllBanners(bool hide);
    void loadPerSplitBannerHides(bool hidePinned, bool hidePrediction,
                                 bool hidePoll);

    void insertTextToInput(const QString &text);

    void showChangeChannelPopup(const char *dialogTitle, bool empty,
                                std::function<void(bool)> callback);
    void updateGifEmotes();
    /// Clears dismiss state for the pinned-message, prediction, and poll banners,
    /// re-applies the channel's current data, then refreshes visibility.
    void recoverDismissedBanners();
    void updateLastReadMessage();
    void setIsTopRightSplit(bool value);
    void scheduleDeferredTwitchRefresh(bool interactive = false);

    void drag();

    bool isInContainer() const;

    void setContainer(SplitContainer *container);

    void setInputReply(const MessagePtr &reply, std::weak_ptr<Channel> channel);

    SplitDescriptor buildDescriptor() const;

    // This is called on window focus lost
    void unpause();

    OverlayWindow *overlayWindow();

    static pajlada::Signals::Signal<Qt::KeyboardModifiers>
        modifierStatusChanged;
    static Qt::KeyboardModifiers modifierStatus;

    enum class Action {
        RefreshTab,
        ResetMouseStatus,
        AppendNewSplit,
        Delete,

        SelectSplitLeft,
        SelectSplitRight,
        SelectSplitAbove,
        SelectSplitBelow,
    };

    pajlada::Signals::Signal<Action> actionRequested;
    pajlada::Signals::Signal<ChannelPtr> openSplitRequested;
    pajlada::Signals::Signal<std::shared_ptr<PlayerChannel>>
        openPlayerRequested;

    pajlada::Signals::Signal<SplitDirection, Split *> insertSplitRequested;

protected:
    void paintEvent(QPaintEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void enterEvent(QEnterEvent * /*event*/) override;
    void leaveEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void channelNameUpdated(const QString &newChannelName);
    void handleModifiers(Qt::KeyboardModifiers modifiers);
    void updateInputPlaceholder();
    void addShortcuts() override;
    void syncPerSplitBannerHidesToBanners();

    /**
     * @brief Opens a Twitch channel's stream in your default browser's player (opens a formatted link)
     */
    void openChannelInBrowserPlayer(ChannelPtr channel);
    /**
     * @brief Opens a Twitch channel's stream in streamlink (if the stream's live, and streamlink's installed)
     */
    void openChannelInStreamlink(const QString channelName);
    /**
     * @brief Opens a Twitch channel's stream in your custom player (if the stream's live, and the custom player protocol's set)
     */
    void openChannelInCustomPlayer(QString channelName);
    /**
     * @brief Opens a Twitch channel's chat in a new tab
     */
    void joinChannelInNewTab(const ChannelPtr &channel);

    /**
     * @brief Refresh moderation mode layouts/buttons
     *
     * Should be called after after the moderation mode is changed or
     * moderation actions have been changed
     **/
    void refreshModerationMode();

    void updateBannerVisibility();
    void updateMpsOverlayAnchor();
    void noteBannerStateChanged(TwitchChannel *channel, int bannerId);

    TwitchChannel *twitchOverlayChannel() const;
    void wireTwitchBanners(TwitchChannel *tc);
    void updateKickPredictionBanner();
    void clearBannerAttention();
    void runDeferredTwitchRefresh();
    void refreshInputState(const QString &inputText);

    void updateChannelConnections();

    /// Switches between the chat and the player
    void updatePlayer();

    IndirectChannel channel_;

    bool moderationMode_{};
    bool perSplitHidePinnedMessage_{};
    bool perSplitHidePrediction_{};
    bool perSplitHidePoll_{};
    bool isTopRightSplit_{};

    bool isMouseOver_{};
    bool isDragging_{};

    int bannerToggleOverride_{-1};
    int bannerAttentionOverride_{-1};
    QDateTime bannerAttentionUntil_;
    QString lastPinBannerKey_;
    QString lastPredictionBannerKey_;
    QString lastPollBannerKey_;
    bool primingBannerState_{false};

    // only created if this split shows a player (used by the header)
    PlayerView *playerView_{};

    QVBoxLayout *const vbox_;
    SplitHeader *const header_;
    PinnedMessageBanner *const pinnedBanner_;
    PredictionBanner *const predictionBanner_;
    PollBanner *const pollBanner_;
    PredictionBanner *const kickPredictionBanner_;
    ChannelView *const view_;
    SplitInput *const input_;
    // created the first time this split shows /automod
    AutoModReviewBar *autoModReviewBar_{};
    QString autoModChannelFilter_;
    SplitOverlay *const overlay_;
    SplitMpsOverlay *mpsOverlay_{};
    std::optional<PlayerOptions> playerOptions_;

    QPointer<OverlayWindow> overlayWindow_;

    QPointer<SelectChannelDialog> selectChannelDialog_;

    pajlada::Signals::Connection channelIDChangedConnection_;
    pajlada::Signals::Connection usermodeChangedConnection_;
    pajlada::Signals::Connection roomModeChangedConnection_;
    pajlada::Signals::ScopedConnection sendWaitConnection_;
    pajlada::Signals::ScopedConnection sharedChatConnection_;

    pajlada::Signals::Connection indirectChannelChangedConnection_;

    // This signal-holder is cleared whenever this split changes the underlying channel
    pajlada::Signals::SignalHolder channelSignalHolder_;
    pajlada::Signals::SignalHolder twitchBannerSignalHolder_;
    pajlada::Signals::SignalHolder kickBannerSignalHolder_;

    pajlada::Signals::SignalHolder signalHolder_;
    std::vector<boost::signals2::scoped_connection> bSignals_;
    QTimer *deferredTwitchRefreshTimer_{};
    int deferredTwitchRefreshRetries_{};
    bool deferredTwitchRefreshInteractive_{};
    bool deferredTwitchForcePersonalRefresh_{};
    bool deferredTwitchWarningStartupSeen_{};
    QSet<QString> editorAccessProbedChannels_;

public Q_SLOTS:
    void addSibling();
    void deleteFromContainer();
    void changeChannel();
    void explainMoving();
    void explainSplitting();
    void popup();
    void showOverlayWindow();
    void clear();
    void openInBrowser();
    void openModViewInBrowser();
    void openUnbanRequestsInBrowser();
    void openRewardQueue();
    void openWhispersInBrowser();
    void openBrowserPlayer();
    void openPlayer();
    void openChat();
    void openInStreamlink();
    void openWithCustomScheme();
    void setFiltersDialog();
    void showSearch(bool singleChannel);
    void openChatterList();
    void openSubPage();
    void reconnect();
};

}  // namespace chatterino

QDebug operator<<(QDebug dbg, const chatterino::Split &split);
QDebug operator<<(QDebug dbg, const chatterino::Split *split);
