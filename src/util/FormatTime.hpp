// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QDateTime>
#include <QString>

#include <chrono>

namespace chatterino {

QString formatTime(int totalSeconds, int components = 4);
QString formatTime(const QString &totalSecondsString, int components = 4);
QString formatTime(std::chrono::seconds totalSeconds, int components = 4);

QString formatDurationExact(std::chrono::seconds seconds);

QString formatLongFriendlyDuration(const QDateTime &from, const QDateTime &to);

/// Format the remaining time of a countdown, rounded up to the next second.
///
/// **Examples**:
/// - `5s` formats as `00:05`
/// - `4.2s` formats as `00:05`
/// - `10min 3s` formats as `10:03`
/// - `1h 2min 3s` formats as `1:02:03`
///
/// Hours are only included if the remaining time is at least one hour.
QString formatCountdown(std::chrono::milliseconds remaining);

}  // namespace chatterino
