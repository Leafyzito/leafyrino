// SPDX-FileCopyrightText: 2016 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "common/Common.hpp"
#include "widgets/buttons/Button.hpp"
#include "widgets/helper/ChannelView.hpp"
#include "widgets/Notebook.hpp"

#include <pajlada/settings/setting.hpp>
#include <pajlada/signals/signalholder.hpp>
#include <QColor>
#include <QMenu>
#include <QPropertyAnimation>

#include <cstdint>
#include <memory>
#include <unordered_map>

namespace chatterino {

inline constexpr int NOTEBOOK_TAB_HEIGHT = 28;

class SplitContainer;

class NotebookTab : public Button
{
    Q_OBJECT

public:
    /// Shown in front of the title while a player in the tab makes sound
    enum class Sound : std::uint8_t {
        None,
        Playing,
        Muted,
    };

    explicit NotebookTab(Notebook *notebook);

    void refreshAndCommitSize(bool notify);
    void commitSize(bool notify);
    void refreshSize();

    QSize minimumTabSize() const;
    int minimumTabWidth() const;

    void queueMove(QPoint to, bool animated);
    void commitMove();

    QWidget *page{};

    void setCustomTitle(const QString &title);
    void resetCustomTitle();
    bool hasCustomTitle() const;
    const QString &getCustomTitle() const;
    void setCustomTabColor(const QColor &color);
    void resetCustomTabColor();
    bool hasCustomTabColor() const;
    const QColor &getCustomTabColor() const;
    void setDefaultTitle(const QString &title);
    const QString &getDefaultTitle() const;
    const QString &getTitle() const;

    bool isSelected() const;
    void setSelected(bool value);

    void setInLastRow(bool value);
    void setTabLocation(NotebookTabLocation location);

    /**
     * @brief Sets the live status of this tab
     *
     * Returns true if the live status was changed, false if nothing changed.
     **/
    bool setLive(bool isLive);

    /**
     * @brief Sets the rerun status of this tab
     *
     * Returns true if the rerun status was changed, false if nothing changed.
     **/
    bool setRerun(bool isRerun);

    /**
     * @brief Returns true if any split in this tab is live
     **/
    bool isLive() const;

    void setSound(Sound sound);

    /**
     * @brief Sets the highlight state of this tab clearing highlight sources
     *
     * Obeys the HighlightsEnabled setting and highlight states hierarchy
     */
    void setHighlightState(HighlightState style);
    /**
     * @brief Updates the highlight state and highlight sources of this tab
     *
     * Obeys the HighlightsEnabled setting and the highlight state hierarchy and tracks the highlight state update sources
     */
    void updateHighlightState(const TabHighlight &highlight,
                              const ChannelView &channelViewSource);
    void copyHighlightStateAndSourcesFrom(const NotebookTab *sourceTab);
    void setHighlightsEnabled(const bool &newVal);
    void newHighlightSourceAdded(const ChannelView &channelViewSource);
    bool hasHighlightsEnabled() const;
    HighlightState highlightState() const;
    void setAlwaysShow(bool newVal);
    bool alwaysShow() const;

    void moveAnimated(QPoint targetPos, bool animated = true);

    QRect getDesiredRect() const;
    void tabSizeChanged();

    void growWidth(int width);

protected:
    bool event(QEvent *event) override;
    void themeChangedEvent() override;

    void paintEvent(QPaintEvent *) override;
    void paintContent(QPainter &painter) override
    {
    }

    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    void enterEvent(QEnterEvent *event) override;
#else
    void enterEvent(QEvent *event) override;
#endif
    void leaveEvent(QEvent *) override;

    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

    /// This exists as an alias to its base classes update, and is virtual
    /// to allow for mocking
    virtual void update();

private:
    void showRenameDialog();

    bool hasXButton() const;
    bool shouldDrawXButton() const;
    QRect getXRect() const;
    /// Where the title goes, with the sound icon in front of it
    QRect getContentRect() const;
    /// Empty if there's no sound icon
    QRect getSoundRect() const;
    void paintSoundIcon(QPainter &painter, QRect rect, QColor color);
    void titleUpdated();
    void tabColorUpdated();

    int normalTabWidthForHeight(int height) const;

    bool shouldMessageHighlight(const ChannelView &channelViewSource) const;

    struct HighlightSource {
        HighlightState state = HighlightState::None;
        std::shared_ptr<QColor> color;
        std::size_t sequence = 0;
    };

    using HighlightSources =
        std::unordered_map<ChannelView::ChannelViewID, HighlightSource>;
    HighlightSources highlightSources_;
    std::shared_ptr<QColor> highlightColor_;
    std::size_t lastHighlightSequence_ = 0;

    void removeHighlightStateChangeSources(const HighlightSources &toRemove);
    void removeHighlightSource(const ChannelView::ChannelViewID &source);
    void updateHighlightStateDueSourcesChange();

    void recreateCloseMultipleTabsMenu(NotebookTabLocation tabLocation);

    QPropertyAnimation positionChangedAnimation_;
    QPoint positionAnimationDesiredPoint_;

    Notebook *notebook_;

    QString customTitle_;
    QColor customTabColor_;
    QString defaultTitle_;

    bool selected_{};
    bool mouseOver_{};
    bool mouseDown_{};
    bool mouseOverX_{};
    bool mouseDownX_{};
    bool mouseOverSound_{};
    bool mouseDownSound_{};
    bool isInLastRow_{};
    NotebookTabLocation tabLocation_ = NotebookTabLocation::Top;

    HighlightState highlightState_ = HighlightState::None;
    bool highlightEnabled_ = true;
    QAction *highlightNewMessagesAction_;

    bool alwaysShow_ = false;
    QAction *alwaysShowAction_;

    bool isLive_{};
    bool isRerun_{};

    Sound sound_ = Sound::None;

    int growWidth_ = 0;
    QSize computedMinimumSize;

    QPoint queuedMove;
    bool queuedMoveAnimated = false;

    QMenu menu_;
    QMenu *closeMultipleTabsMenu_{};
    QAction *closeTabsBeforeSelectedAction_{};
    QAction *closeTabsAfterSelectedAction_{};

    pajlada::Signals::SignalHolder managedConnections_;
};

}  // namespace chatterino
