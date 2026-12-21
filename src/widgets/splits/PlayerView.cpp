// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/splits/PlayerView.hpp"

#include "Application.hpp"
#include "player/PlayerChannel.hpp"
#include "player/StreamPlayer.hpp"
#include "singletons/Fonts.hpp"
#include "widgets/buttons/SvgButton.hpp"

#include <QActionGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QStringBuilder>
#include <QWindow>

#include <algorithm>
#include <chrono>
#include <utility>

namespace {

using namespace chatterino;
using namespace Qt::Literals;
using namespace std::chrono_literals;

using State = StreamPlayer::State;

constexpr auto HIDE_CONTROLS_AFTER = 2500ms;
constexpr auto SPINNER_DELAY = 400ms;
constexpr auto SPINNER_INTERVAL = 33ms;
constexpr int VOLUME_STEP = 5;
constexpr int WHEEL_STEP = 120;

constexpr int CONTROLS_HEIGHT = 32;
constexpr int VOLUME_BAR_WIDTH = 64;
/// Hide some controls if the player is narrower than this
constexpr int NARROW_WIDTH = 220;

QString qualityName(const HlsVariant &variant)
{
    return variant.isAudioOnly() ? u"Audio only"_s : variant.name;
}

SvgButton *makeButton(const QString &icon, const QString &name,
                      BaseWidget *parent)
{
    // the controls are always on a dark background
    const auto path = u":/buttons/player-" % icon % u".svg";
    auto *button = new SvgButton({.dark = path, .light = path}, parent, {7, 7});
    button->setMouseEffectColor(Qt::white);
    button->setScaleIndependentSize(CONTROLS_HEIGHT, CONTROLS_HEIGHT);
    button->setToolTip(name);
    button->setAccessibleName(name);
    return button;
}

void updateButton(SvgButton *button, const QString &icon, const QString &name)
{
    const auto path = u":/buttons/player-" % icon % u".svg";
    if (button->source().dark == path)
    {
        return;
    }
    button->setSource({.dark = path, .light = path});
    button->setToolTip(name);
    button->setAccessibleName(name);
}

}  // namespace

namespace chatterino {

/// Can be clicked and dragged anywhere, unlike a QSlider
class VolumeBar final : public BaseWidget
{
public:
    VolumeBar(StreamPlayer &player, QWidget *parent)
        : BaseWidget(parent)
        , player_(player)
    {
        this->setScaleIndependentSize(VOLUME_BAR_WIDTH, CONTROLS_HEIGHT);
        this->setAccessibleName(u"Volume"_s);
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);

        const auto &options = this->player_.options();
        const auto knob = this->knobRadius();
        const auto height = 3.0 * this->scale();
        QRectF bar(knob, (this->height() - height) / 2,
                   this->width() - (2 * knob), height);
        painter.setBrush(QColor(255, 255, 255, 80));
        painter.drawRoundedRect(bar, height / 2, height / 2);

        const auto volume = options.muted ? 0 : options.volume;
        const auto x = bar.left() + (bar.width() * volume / 100.0);
        bar.setRight(x);
        painter.setBrush(Qt::white);
        painter.drawRoundedRect(bar, height / 2, height / 2);
        painter.drawEllipse(QPointF(x, bar.center().y()), knob, knob);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton)
        {
            this->setFromMouse(event->position().x());
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (event->buttons().testFlag(Qt::LeftButton))
        {
            this->setFromMouse(event->position().x());
        }
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        // don't let the player go fullscreen
        this->mousePressEvent(event);
    }

private:
    qreal knobRadius() const
    {
        return 5.0 * this->scale();
    }

    void setFromMouse(qreal x)
    {
        const auto knob = this->knobRadius();
        const auto width = std::max(this->width() - (2 * knob), 1.0);
        this->player_.setVolume(qRound((x - knob) / width * 100));
        this->player_.setMuted(this->player_.options().volume == 0);
    }

    StreamPlayer &player_;
};

/// The bar at the bottom
class PlayerControls final : public BaseWidget
{
public:
    explicit PlayerControls(PlayerView *view)
        : BaseWidget(view)
        , view_(view)
        , playButton_(makeButton(u"pause"_s, u"Pause"_s, this))
        , muteButton_(makeButton(u"volume"_s, u"Mute"_s, this))
        , volumeBar_(new VolumeBar(view->player(), this))
        , statusLabel_(new QLabel(this))
        , qualityButton_(makeButton(u"quality"_s, u"Quality"_s, this))
        , fullscreenButton_(makeButton(u"fullscreen"_s, u"Fullscreen"_s, this))
    {
        this->statusLabel_->setStyleSheet(u"color: white"_s);
        this->setMouseTracking(true);

        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->addWidget(this->playButton_);
        layout->addWidget(this->muteButton_);
        layout->addWidget(this->volumeBar_);
        layout->addStretch(1);
        layout->addWidget(this->statusLabel_);
        layout->addWidget(this->qualityButton_);
        layout->addWidget(this->fullscreenButton_);

        auto &player = view->player();
        QObject::connect(this->playButton_, &Button::leftClicked, &player,
                         &StreamPlayer::togglePaused);
        QObject::connect(this->muteButton_, &Button::leftClicked, this, [this] {
            auto &player = this->view_->player();
            player.setMuted(!player.options().muted);
        });
        QObject::connect(this->fullscreenButton_, &Button::leftClicked, view,
                         &PlayerView::toggleFullscreen);
        QObject::connect(this->qualityButton_, &Button::leftMousePress, this,
                         [this] {
                             auto menu = std::make_unique<QMenu>();
                             this->view_->addQualityItems(menu.get());
                             this->qualityButton_->setMenu(std::move(menu));
                         });
    }

    bool isInUse() const
    {
        return this->underMouse() || this->qualityButton_->menuVisible();
    }

    void updateState()
    {
        const auto &player = this->view_->player();
        const auto state = player.state();
        const bool running = state == State::Playing ||
                             state == State::Loading ||
                             state == State::Buffering;
        updateButton(this->playButton_, running ? u"pause"_s : u"play"_s,
                     running ? u"Pause"_s : u"Play"_s);

        const auto &options = player.options();
        const bool silent = options.muted || options.volume == 0;
        updateButton(this->muteButton_, silent ? u"muted"_s : u"volume"_s,
                     silent ? u"Unmute"_s : u"Mute"_s);
        this->volumeBar_->setToolTip(u"Volume: %1%"_s.arg(options.volume));
        this->volumeBar_->update();

        QString status;
        if (player.isAd())
        {
            status = u"Ad"_s;
        }
        else if (const auto *variant = player.currentVariant())
        {
            status = qualityName(*variant);
        }
        this->statusLabel_->setText(status);
        this->qualityButton_->setVisible(!player.variants().empty());

        const bool fullscreen = this->view_->isWindow();
        updateButton(this->fullscreenButton_,
                     fullscreen ? u"exitFullscreen"_s : u"fullscreen"_s,
                     fullscreen ? u"Exit fullscreen"_s : u"Fullscreen"_s);
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override
    {
        QPainter painter(this);
        QLinearGradient gradient(0, 0, 0, this->height());
        gradient.setColorAt(0, QColor(0, 0, 0, 120));
        gradient.setColorAt(1, QColor(0, 0, 0, 200));
        painter.fillRect(this->rect(), gradient);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        BaseWidget::resizeEvent(event);
        const bool narrow = this->width() < NARROW_WIDTH * this->scale();
        this->volumeBar_->setVisible(!narrow);
        this->statusLabel_->setVisible(!narrow);
    }

    void scaleChangedEvent(float newScale) override
    {
        BaseWidget::scaleChangedEvent(newScale);
        this->statusLabel_->setFont(
            getApp()->getFonts()->getFont(FontStyle::UiMedium, newScale));
        this->statusLabel_->setContentsMargins(0, 0, int(6 * newScale), 0);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        // clicking next to a button isn't a click on the video
        event->accept();
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        event->accept();
    }

private:
    PlayerView *view_;
    SvgButton *playButton_;
    SvgButton *muteButton_;
    VolumeBar *volumeBar_;
    QLabel *statusLabel_;
    SvgButton *qualityButton_;
    SvgButton *fullscreenButton_;
};

PlayerView::PlayerView(std::shared_ptr<const PlayerChannel> channel,
                       PlayerOptions options, QWidget *parent)
    : PlayerView(channel,
                 std::make_shared<StreamPlayer>(channel, std::move(options)),
                 parent, {})
{
}

PlayerView::PlayerView(std::shared_ptr<const PlayerChannel> channel,
                       std::shared_ptr<StreamPlayer> player, QWidget *parent,
                       Qt::WindowFlags flags)
    : BaseWidget(parent, flags)
    , channel_(std::move(channel))
    , player_(std::move(player))
    , frame_(this->player_->frames().frame())
    , controls_(new PlayerControls(this))
{
    this->setAttribute(Qt::WA_OpaquePaintEvent);
    this->setMouseTracking(true);
    // Using the controls shouldn't take the focus away from the chat. Clicking
    // the video does, see mousePressEvent().
    this->setFocusPolicy(Qt::NoFocus);
    this->setMinimumSize(1, 1);
    this->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    this->controls_->hide();

    // the signal comes from the decoder's thread
    QObject::connect(
        &this->player_->frames(), &FrameSink::frameChanged, this,
        [this] {
            if (this->fullscreenView_)
            {
                return;
            }
            this->frame_ = this->player_->frames().frame();
            this->update();
        },
        Qt::QueuedConnection);
    QObject::connect(this->player_.get(), &StreamPlayer::changed, this,
                     &PlayerView::updateState);
    QObject::connect(this->player_.get(), &StreamPlayer::optionsChanged, this,
                     [this] {
                         this->controls_->updateState();
                     });

    this->hideControlsTimer_.setSingleShot(true);
    this->hideControlsTimer_.setInterval(HIDE_CONTROLS_AFTER);
    QObject::connect(&this->hideControlsTimer_, &QTimer::timeout, this,
                     &PlayerView::hideControls);

    QObject::connect(&this->spinnerTimer_, &QTimer::timeout, this, [this] {
        this->spinnerTimer_.setInterval(SPINNER_INTERVAL);
        this->spinnerAngle_ = (this->spinnerAngle_ + 10) % 360;
        this->update();
    });

    this->updateState();
}

PlayerView::~PlayerView()
{
    if (this->fullscreenView_)
    {
        this->fullscreenView_->disconnect(this);
        this->fullscreenView_->close();
    }
}

const PlayerChannel &PlayerView::channel() const
{
    return *this->channel_;
}

StreamPlayer &PlayerView::player() const
{
    return *this->player_;
}

void PlayerView::toggleFullscreen()
{
    if (this->isFullscreen())
    {
        this->close();
        return;
    }
    if (this->fullscreenView_)
    {
        this->fullscreenView_->close();
        return;
    }

    auto *view =
        new PlayerView(this->channel_, this->player_, nullptr, Qt::Window);
    view->setAttribute(Qt::WA_DeleteOnClose);
    view->setWindowTitle(this->channel_->getDisplayName() % u" - Leafyrino");
    view->setOverrideScale(this->scale());
    this->fullscreenView_ = view;
    QObject::connect(view, &QObject::destroyed, this, [this] {
        this->fullscreenView_.clear();
        this->frame_ = this->player_->frames().frame();
        this->updateVisibleSize();
        this->updateState();
    });

    // open it on the same screen as this
    if (auto *screen = this->screen())
    {
        view->setGeometry(screen->geometry());
    }
    view->showFullScreen();
    view->setFocus();
    this->update();
}

void PlayerView::addMenuItems(QMenu *menu)
{
    const auto state = this->player_->state();
    const bool running = state == State::Playing || state == State::Loading ||
                         state == State::Buffering;
    menu->addAction(running ? u"Pause"_s : u"Play"_s, this->player_.get(),
                    &StreamPlayer::togglePaused);

    auto *mute = menu->addAction(u"Mute"_s, this->player_.get(),
                                 &StreamPlayer::setMuted);
    mute->setCheckable(true);
    mute->setChecked(this->player_->options().muted);

    if (!this->player_->variants().empty())
    {
        this->addQualityItems(menu->addMenu(u"Quality"_s));
    }

    menu->addAction(this->isFullscreen() || this->fullscreenView_
                        ? u"Exit fullscreen"_s
                        : u"Fullscreen"_s,
                    this, &PlayerView::toggleFullscreen);
    menu->addAction(u"Reload stream"_s, this->player_.get(),
                    &StreamPlayer::reload);
}

void PlayerView::addQualityItems(QMenu *menu)
{
    auto *group = new QActionGroup(menu);
    const auto selected = this->player_->options().quality;

    auto add = [&](const QString &text, const QString &quality) {
        auto *action = menu->addAction(text);
        action->setCheckable(true);
        action->setChecked(quality == selected);
        group->addAction(action);
        QObject::connect(action, &QAction::triggered, this->player_.get(),
                         [player = this->player_.get(), quality] {
                             player->setQuality(quality);
                         });
    };

    add(u"Automatic"_s, {});
    menu->addSeparator();
    for (const auto &variant : this->player_->variants())
    {
        add(qualityName(variant), variant.name);
    }
}

void PlayerView::paintEvent(QPaintEvent * /*event*/)
{
    QPainter painter(this);
    painter.fillRect(this->rect(), Qt::black);

    if (!this->frame_.isNull() && !this->fullscreenView_)
    {
        // The frame was already scaled to fit. While resizing, it's off a bit
        // until the next frame.
        const auto ratio = this->devicePixelRatioF();
        const auto available = QSizeF(this->size()) * ratio;
        auto size = QSizeF(this->frame_.size());
        if (size.width() > available.width() ||
            size.height() > available.height() ||
            (size.width() < available.width() - 1 &&
             size.height() < available.height() - 1))
        {
            size.scale(available, Qt::KeepAspectRatio);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
        }
        const QPointF topLeft(
            qRound((available.width() - size.width()) / 2) / ratio,
            qRound((available.height() - size.height()) / 2) / ratio);
        painter.drawImage(QRectF(topLeft, size / ratio), this->frame_);
    }

    const auto [title, detail] = this->statusText();
    const auto state = this->player_->state();
    const bool dimmed = !title.isEmpty() || state == State::Paused;
    if (dimmed)
    {
        painter.fillRect(this->rect(), QColor(0, 0, 0, 140));
    }

    painter.setRenderHint(QPainter::Antialiasing);
    const QPointF center = QRectF(this->rect()).center();

    if (!title.isEmpty())
    {
        auto *fonts = getApp()->getFonts();
        const auto margin = int(8 * this->scale());
        const auto area = this->rect().adjusted(margin, 0, -margin, 0);
        const int flags = Qt::AlignHCenter | Qt::TextWordWrap;

        const auto titleFont =
            fonts->getFont(FontStyle::UiMediumBold, this->scale());
        const auto detailFont =
            fonts->getFont(FontStyle::UiMedium, this->scale());
        const auto titleHeight = QFontMetrics(titleFont, this)
                                     .boundingRect(area, flags, title)
                                     .height();
        const auto detailHeight = detail.isEmpty()
                                      ? 0
                                      : QFontMetrics(detailFont, this)
                                            .boundingRect(area, flags, detail)
                                            .height();
        auto y = (this->height() - titleHeight - detailHeight) / 2;

        painter.setFont(titleFont);
        painter.setPen(Qt::white);
        painter.drawText(QRect(area.left(), y, area.width(), titleHeight),
                         flags, title);
        y += titleHeight;
        painter.setFont(detailFont);
        painter.setPen(QColor(255, 255, 255, 170));
        painter.drawText(QRect(area.left(), y, area.width(), detailHeight),
                         flags, detail);
    }
    else if (state == State::Paused)
    {
        const auto size = 14.0 * this->scale();
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 255, 255, 220));
        painter.drawPolygon(QPolygonF{
            center + QPointF(-size * 0.7, -size),
            center + QPointF(-size * 0.7, size),
            center + QPointF(size, 0),
        });
    }
    else if (this->spinnerTimer_.isActive() && this->spinnerAngle_ != 0)
    {
        const auto radius = 13.0 * this->scale();
        // so it's visible on a bright picture, too
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 140));
        painter.drawEllipse(center, radius * 1.8, radius * 1.8);
        painter.setPen(QPen(QColor(255, 255, 255, 220), 3 * this->scale(),
                            Qt::SolidLine, Qt::RoundCap));
        painter.setBrush(Qt::NoBrush);
        painter.drawArc(QRectF(center - QPointF(radius, radius),
                               QSizeF(radius * 2, radius * 2)),
                        -this->spinnerAngle_ * 16, 270 * 16);
    }
}

void PlayerView::resizeEvent(QResizeEvent *event)
{
    BaseWidget::resizeEvent(event);

    const auto height =
        std::min(int(CONTROLS_HEIGHT * this->scale()), this->height());
    this->controls_->setGeometry(0, this->height() - height, this->width(),
                                 height);
    this->updateVisibleSize();
}

void PlayerView::showEvent(QShowEvent *event)
{
    BaseWidget::showEvent(event);

    this->updateVisibleSize();
    // Tabs that weren't opened yet don't load their stream. This avoids that
    // all of them start at once when opening Leafyrino.
    if (this->player_->state() == State::Stopped)
    {
        this->player_->play();
    }
}

void PlayerView::hideEvent(QHideEvent *event)
{
    BaseWidget::hideEvent(event);

    // this keeps playing in the background, but without the video
    this->updateVisibleSize();
}

void PlayerView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
    {
        // the notebook would show its own menu
        event->accept();
        return;
    }

    this->setFocus(Qt::MouseFocusReason);
    switch (this->player_->state())
    {
        case State::Paused:
        case State::Offline:
        case State::Failed:
            this->player_->togglePaused();
            break;
        default:
            this->showControls();
            break;
    }
}

void PlayerView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
    {
        this->toggleFullscreen();
    }
}

void PlayerView::mouseMoveEvent(QMouseEvent *event)
{
    this->showControls();
    // the split checks for modifiers to show where it can be moved
    BaseWidget::mouseMoveEvent(event);
}

void PlayerView::leaveEvent(QEvent *event)
{
    BaseWidget::leaveEvent(event);
    this->hideControls();
}

void PlayerView::wheelEvent(QWheelEvent *event)
{
    this->wheelDelta_ += event->angleDelta().y();
    const auto steps = this->wheelDelta_ / WHEEL_STEP;
    this->wheelDelta_ -= steps * WHEEL_STEP;
    if (steps != 0)
    {
        this->changeVolume(steps * VOLUME_STEP);
    }
    event->accept();
}

void PlayerView::contextMenuEvent(QContextMenuEvent *event)
{
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    this->addMenuItems(menu);
    menu->popup(event->globalPos());
}

void PlayerView::keyPressEvent(QKeyEvent *event)
{
    if (event->modifiers() == Qt::NoModifier)
    {
        switch (event->key())
        {
            case Qt::Key_Space:
            case Qt::Key_K:
                this->player_->togglePaused();
                return;
            case Qt::Key_M:
                this->player_->setMuted(!this->player_->options().muted);
                this->showControls();
                return;
            case Qt::Key_F:
                this->toggleFullscreen();
                return;
            case Qt::Key_Up:
                this->changeVolume(VOLUME_STEP);
                return;
            case Qt::Key_Down:
                this->changeVolume(-VOLUME_STEP);
                return;
            case Qt::Key_Escape:
                if (this->isFullscreen())
                {
                    this->close();
                    return;
                }
                break;
            default:
                break;
        }
    }
    BaseWidget::keyPressEvent(event);
}

void PlayerView::focusInEvent(QFocusEvent *event)
{
    BaseWidget::focusInEvent(event);
    Q_EMIT this->focused();
}

void PlayerView::focusOutEvent(QFocusEvent *event)
{
    BaseWidget::focusOutEvent(event);
    Q_EMIT this->focusLost();
}

void PlayerView::updateVisibleSize()
{
    if (this->fullscreenView_)
    {
        return;
    }

    // the controls are on top of the video, so they don't matter
    this->player_->setVisibleSize(
        this->isVisible() ? this->size() * this->devicePixelRatioF() : QSize{});
}

void PlayerView::updateState()
{
    const auto state = this->player_->state();
    const bool loading = state == State::Loading || state == State::Buffering;
    if (loading && !this->spinnerTimer_.isActive())
    {
        this->spinnerAngle_ = 0;
        this->spinnerTimer_.start(SPINNER_DELAY);
    }
    else if (!loading)
    {
        this->spinnerTimer_.stop();
    }

    this->controls_->updateState();
    this->update();
}

void PlayerView::showControls()
{
    this->unsetCursor();
    this->controls_->show();
    this->controls_->raise();
    this->hideControlsTimer_.start();
}

void PlayerView::hideControls()
{
    if (this->controls_->isVisible() && this->controls_->isInUse())
    {
        this->hideControlsTimer_.start();
        return;
    }

    this->controls_->hide();
    if (this->isFullscreen())
    {
        this->setCursor(Qt::BlankCursor);
    }
}

void PlayerView::changeVolume(int change)
{
    this->player_->setVolume(this->player_->options().volume + change);
    if (change > 0)
    {
        this->player_->setMuted(false);
    }
    this->showControls();
}

bool PlayerView::isFullscreen() const
{
    return this->isWindow();
}

std::pair<QString, QString> PlayerView::statusText() const
{
    if (this->fullscreenView_)
    {
        return {u"Playing in fullscreen"_s, {}};
    }

    switch (this->player_->state())
    {
        case State::Offline:
            return {this->channel_->getDisplayName() % u" is offline",
                    u"The stream starts by itself when they go live"_s};
        case State::Failed:
            if (!HAVE_STREAM_PLAYER)
            {
                return {this->player_->errorMessage(), {}};
            }
            return {u"Can't play the stream"_s,
                    this->player_->errorMessage() % u"\nClick to try again"};
        case State::Playing: {
            const auto *variant = this->player_->currentVariant();
            if (variant != nullptr && variant->isAudioOnly())
            {
                return {qualityName(*variant), {}};
            }
            return {};
        }
        default:
            return {};
    }
}

}  // namespace chatterino
