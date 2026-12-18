// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QDialog>
#include <QString>
#include <QVector>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;

namespace chatterino {

struct GqlBadge;

/// Picks the badges "Change my badge after every message" goes through.
class ChatBadgeCycleDialog final : public QDialog
{
public:
    explicit ChatBadgeCycleDialog(QWidget *parent = nullptr);

private:
    void loadBadges();
    void showBadges(const QVector<GqlBadge> &badges);
    void loadIcon(const GqlBadge &badge);
    void applySearch();
    void saveItem(QListWidgetItem *item);
    void uncheckAll();

    QLineEdit *search_{};
    QLabel *status_{};
    QListWidget *badges_{};
    QPushButton *uncheckAllButton_{};
};

}  // namespace chatterino
