// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/dialogs/ChatBadgeCycleDialog.hpp"

#include "providers/moltorino/MoltorinoAuth.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "providers/twitch/ChatBadgeCycler.hpp"
#include "singletons/Settings.hpp"
#include "util/LoadPixmap.hpp"
#include "util/PostToThread.hpp"

#include <QDialogButtonBox>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace chatterino {

namespace {

constexpr QSize BADGE_ICON_SIZE(24, 24);
constexpr int BADGE_ID_ROLE = Qt::UserRole;

}  // namespace

ChatBadgeCycleDialog::ChatBadgeCycleDialog(QWidget *parent)
    : QDialog(parent)
{
    this->setWindowTitle(QStringLiteral("Chat badges"));
    this->setModal(true);
    this->setMinimumSize(440, 460);

    auto *layout = new QVBoxLayout(this);

    auto *description = new QLabel(
        QStringLiteral(
            "After each message you send, your badge changes to one of these, "
            "in order or at random depending on \"Next badge\". With nothing "
            "checked, it goes through every badge you have."),
        this);
    description->setWordWrap(true);
    layout->addWidget(description);

    this->search_ = new QLineEdit(this);
    this->search_->setPlaceholderText(QStringLiteral("Search badges"));
    this->search_->setClearButtonEnabled(true);
    QObject::connect(this->search_, &QLineEdit::textChanged, this, [this] {
        this->applySearch();
    });
    layout->addWidget(this->search_);

    this->status_ = new QLabel(this);
    this->status_->setWordWrap(true);
    layout->addWidget(this->status_);

    this->badges_ = new QListWidget(this);
    this->badges_->setIconSize(BADGE_ICON_SIZE);
    QObject::connect(this->badges_, &QListWidget::itemChanged, this,
                     [this](QListWidgetItem *item) {
                         this->saveItem(item);
                     });
    layout->addWidget(this->badges_, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    this->uncheckAllButton_ = buttons->addButton(QStringLiteral("Uncheck all"),
                                                 QDialogButtonBox::ResetRole);
    this->uncheckAllButton_->setAutoDefault(false);
    QObject::connect(this->uncheckAllButton_, &QPushButton::clicked, this,
                     [this] {
                         this->uncheckAll();
                     });
    QObject::connect(buttons, &QDialogButtonBox::rejected, this,
                     &QDialog::reject);
    layout->addWidget(buttons);

    this->loadBadges();
}

void ChatBadgeCycleDialog::loadBadges()
{
    this->search_->setEnabled(false);
    this->badges_->setEnabled(false);
    this->uncheckAllButton_->setEnabled(false);

    QString authError;
    const auto auth = MoltorinoAuth::resolveSelectedUserToken(&authError);
    if (!auth.hasToken())
    {
        this->status_->setText(authError);
        return;
    }

    this->status_->setText(QStringLiteral("Loading your badges..."));

    // global badges are the same in every channel, so any channel works
    TwitchGql::getChatSettingsBadges(
        auth.login, auth.token,
        [self = QPointer(this)](const GqlChatSettingsBadges &badges) {
            if (self)
            {
                self->showBadges(badges.availableGlobal);
            }
        },
        [self = QPointer(this)](const QString &error) {
            if (self)
            {
                self->status_->setText(MoltorinoAuth::normalizeAuthError(
                    "loading your badges", error));
            }
        });
}

void ChatBadgeCycleDialog::showBadges(const QVector<GqlBadge> &badges)
{
    if (badges.isEmpty())
    {
        this->status_->setText(
            QStringLiteral("You don't have any badges to cycle through."));
        return;
    }

    {
        const QSignalBlocker blocker(this->badges_);
        const auto picked = getSettings()->chatBadgeCycleBadges.getValue();

        // keeps the titles from moving when the icons load
        QPixmap placeholder(BADGE_ICON_SIZE);
        placeholder.fill(Qt::transparent);

        for (const auto &badge : badges)
        {
            const auto id = chatBadgeCycleID(badge);
            auto *item = new QListWidgetItem(QIcon(placeholder), badge.title,
                                             this->badges_);
            item->setData(BADGE_ID_ROLE, id);
            item->setToolTip(badge.description);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable |
                           Qt::ItemIsUserCheckable);
            item->setCheckState(picked.contains(id) ? Qt::Checked
                                                    : Qt::Unchecked);
        }
    }

    this->status_->hide();
    this->search_->setEnabled(true);
    this->badges_->setEnabled(true);
    this->uncheckAllButton_->setEnabled(true);

    for (const auto &badge : badges)
    {
        this->loadIcon(badge);
    }
}

void ChatBadgeCycleDialog::loadIcon(const GqlBadge &badge)
{
    if (badge.image4x.isEmpty())
    {
        return;
    }

    loadPixmapFromUrl(Url{badge.image4x}, [self = QPointer(this),
                                           id = chatBadgeCycleID(badge)](
                                              const QPixmap &pixmap) {
        // the image is loaded in another thread
        runInGuiThread([self, id, pixmap] {
            if (!self)
            {
                return;
            }

            const QSignalBlocker blocker(self->badges_);
            for (int i = 0; i < self->badges_->count(); ++i)
            {
                auto *item = self->badges_->item(i);
                if (item->data(BADGE_ID_ROLE).toString() == id)
                {
                    item->setIcon(QIcon(pixmap));
                    break;
                }
            }
        });
    });
}

void ChatBadgeCycleDialog::applySearch()
{
    const auto needle = this->search_->text().trimmed();
    for (int i = 0; i < this->badges_->count(); ++i)
    {
        auto *item = this->badges_->item(i);
        item->setHidden(!item->text().contains(needle, Qt::CaseInsensitive));
    }
}

void ChatBadgeCycleDialog::saveItem(QListWidgetItem *item)
{
    // only touch this badge, other accounts might have picked ones that
    // aren't in the list
    const auto id = item->data(BADGE_ID_ROLE).toString();
    auto picked = getSettings()->chatBadgeCycleBadges.getValue();
    picked.removeAll(id);
    if (item->checkState() == Qt::Checked)
    {
        picked.append(id);
    }
    getSettings()->chatBadgeCycleBadges.setValue(picked);
}

void ChatBadgeCycleDialog::uncheckAll()
{
    const QSignalBlocker blocker(this->badges_);
    auto picked = getSettings()->chatBadgeCycleBadges.getValue();
    for (int i = 0; i < this->badges_->count(); ++i)
    {
        auto *item = this->badges_->item(i);
        item->setCheckState(Qt::Unchecked);
        picked.removeAll(item->data(BADGE_ID_ROLE).toString());
    }
    getSettings()->chatBadgeCycleBadges.setValue(picked);
}

}  // namespace chatterino
