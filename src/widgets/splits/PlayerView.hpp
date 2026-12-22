// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "player/PlayerOptions.hpp"
#include "widgets/BaseWidget.hpp"

#include <QImage>
#include <QPointer>
#include <QTimer>

#include <memory>
#include <utility>

class QMenu;

namespace chatterino {

class PlayerChannel;
class PlayerControls;
class StreamPlayer;

/// Shows a stream and the controls for it.
///
/// This is used inside of a split and also as the window for fullscreen, where
/// both share the same player.
class PlayerView final : public BaseWidget
{
    Q_OBJECT

public:
    PlayerView(std::shared_ptr<const PlayerChannel> channel,
               PlayerOptions options, QWidget *parent = nullptr);
    ~PlayerView() override;
    PlayerView(const PlayerView &) = delete;
    PlayerView(PlayerView &&) = delete;
    PlayerView &operator=(const PlayerView &) = delete;
    PlayerView &operator=(PlayerView &&) = delete;

    const PlayerChannel &channel() const;
    StreamPlayer &player() const;

    void toggleFullscreen();

    /// Adds items like pause, mute and quality
    void addMenuItems(QMenu *menu);
    void addQualityItems(QMenu *menu);

Q_SIGNALS:
    void focused();
    void focusLost();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    PlayerView(std::shared_ptr<const PlayerChannel> channel,
               std::shared_ptr<StreamPlayer> player, QWidget *parent,
               Qt::WindowFlags flags);

    void updateVisibleSize();
    void updateState();
    void showControls();
    void hideControls();
    void changeVolume(int change);
    bool isFullscreen() const;
    /// Text in the middle of the player, empty if there's nothing to say
    std::pair<QString, QString> statusText() const;

    std::shared_ptr<const PlayerChannel> channel_;
    std::shared_ptr<StreamPlayer> player_;
    QImage frame_;

    PlayerControls *controls_;
    QTimer hideControlsTimer_;
    /// Shows that it's loading, but only if it takes a while
    QTimer spinnerTimer_;
    int spinnerAngle_ = 0;
    int wheelDelta_ = 0;

    /// Only set for the one inside of the split
    QPointer<PlayerView> fullscreenView_;
};

}  // namespace chatterino
