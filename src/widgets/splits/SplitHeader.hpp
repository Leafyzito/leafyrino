#pragma once

#include "widgets/BaseWidget.hpp"
#include "widgets/TooltipWidget.hpp"

#include <boost/signals2.hpp>
#include <pajlada/settings/setting.hpp>
#include <pajlada/signals/connection.hpp>
#include <pajlada/signals/signalholder.hpp>
#include <QElapsedTimer>
#include <QHash>
#include <QMenu>
#include <QPoint>
#include <QSet>

#include <memory>
#include <vector>

namespace chatterino {

class SvgButton;
class DrawnButton;
class LabelButton;
class Label;
class AutoModReviewBar;
class Split;
struct Message;
struct TwitchUser;

class SplitHeader final : public BaseWidget
{
    Q_OBJECT

public:
    explicit SplitHeader(Split *split);

    void setAddButtonVisible(bool value);

    /// Shows the /automod channel filter in the header. Only called once, by
    /// the split that owns the bar.
    void setAutoModReviewBar(AutoModReviewBar *bar);

    void updateChannelText();
    void updateIcons();
    void updateSendTargetButton();
    void cycleSendTarget();
    // Invoked when SplitHeader should update anything refering to a TwitchChannel's mode
    // has changed (e.g. sub mode toggled)
    void updateRoomModes();

protected:
    void scaleChangedEvent(float scale) override;
    void themeChangedEvent() override;

    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    void enterEvent(QEnterEvent *event) override;
#else
    void enterEvent(QEvent *event) override;
#endif
    void leaveEvent(QEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    void initializeLayout();
    std::unique_ptr<QMenu> createMainMenu();
    std::unique_ptr<QMenu> createPlayerMenu();
    std::unique_ptr<QMenu> createChatModeMenu();

    void resetThumbnail();

    void handleChannelChanged();
    void toggleFollow();

    void resetSharedChatFilter();
    void recordSharedChatSource(const std::shared_ptr<const Message> &message);
    void updateSharedChatButton();
    void applySharedChatFilter();
    std::unique_ptr<QMenu> createSharedChatMenu();

    Split *const split_{};
    QString tooltipText_{};
    TooltipWidget *const tooltipWidget_{};
    bool isLive_{false};
    QString thumbnail_;
    QElapsedTimer lastThumbnail_;
    std::chrono::steady_clock::time_point lastReloadedChannelEmotes_;
    std::chrono::steady_clock::time_point lastReloadedSubEmotes_;

    DrawnButton *dropdownButton_{};
    Label *titleLabel_{};

    LabelButton *modeButton_{};
    QAction *modeActionSetEmote{};
    QAction *modeActionSetSub{};
    QAction *modeActionSetSlow{};
    QAction *modeActionSetR9k{};
    QAction *modeActionSetFollowers{};

    SvgButton *followButton_{};
    SvgButton *manageChannelButton_{};

    SvgButton *moderationButton_{};
    SvgButton *chattersButton_{};
    SvgButton *youtubeRefreshButton_{};
    LabelButton *sendTargetButton_{};
    LabelButton *sharedChatButton_{};
    DrawnButton *addButton_{};
    AutoModReviewBar *autoModReviewBar_{};

    QPoint dragStart_{};
    bool dragging_{false};
    bool doubleClicked_{false};
    bool menuVisible_{false};

    QHash<QString, std::shared_ptr<TwitchUser>> sharedChatSources_;
    QSet<QString> hiddenSharedChatSources_;
    bool sharedChatFilterActive_ = false;

    pajlada::Signals::SignalHolder managedConnections_;
    pajlada::Signals::SignalHolder channelConnections_;
    std::vector<boost::signals2::scoped_connection> bSignals_;

public Q_SLOTS:
    void reloadChannelEmotes();
    void reloadSubscriberEmotes();
    void reconnect();
};

}  // namespace chatterino
