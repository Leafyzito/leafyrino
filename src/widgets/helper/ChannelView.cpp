// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/helper/ChannelView.hpp"

#include "Application.hpp"
#include "common/Common.hpp"
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/automod/AutoModReviewController.hpp"
#include "controllers/commands/builtin/twitch/Pin.hpp"
#include "controllers/commands/Command.hpp"
#include "controllers/commands/CommandController.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "controllers/filters/FilterSet.hpp"
#include "debug/Benchmark.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "messages/layouts/MessageLayout.hpp"
#include "messages/layouts/MessageLayoutContext.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageElement.hpp"
#include "messages/MessageThread.hpp"
#include "providers/colors/ColorProvider.hpp"
#include "providers/emoji/Emojis.hpp"
#include "providers/kick/KickApi.hpp"
#include "providers/kick/KickChannel.hpp"
#include "providers/kick/KickChatServer.hpp"
#include "providers/links/LinkInfo.hpp"
#include "providers/links/LinkResolver.hpp"
#include "providers/translation/Translator.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/youtube/YouTubeChannel.hpp"
#include "providers/youtube/YouTubeChatServer.hpp"
#include "singletons/Resources.hpp"
#include "singletons/Settings.hpp"
#include "singletons/StreamerMode.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "util/Clipboard.hpp"
#include "util/DistanceBetweenPoints.hpp"
#include "util/Helpers.hpp"
#include "util/IncognitoBrowser.hpp"
#include "util/MultiChannel.hpp"
#include "util/QMagicEnum.hpp"
#include "util/Twitch.hpp"
#include "util/Variant.hpp"
#include "widgets/buttons/LabelButton.hpp"
#include "widgets/dialogs/ReplyThreadPopup.hpp"
#include "widgets/dialogs/SettingsDialog.hpp"
#include "widgets/dialogs/UserInfoPopup.hpp"
#include "widgets/helper/ScrollbarHighlight.hpp"
#include "widgets/helper/SearchPopup.hpp"
#include "widgets/Notebook.hpp"
#include "widgets/Scrollbar.hpp"
#include "widgets/splits/Split.hpp"
#include "widgets/splits/SplitInput.hpp"
#include "widgets/TooltipWidget.hpp"
#include "widgets/Window.hpp"

#include <magic_enum/magic_enum_flags.hpp>
#include <QClipboard>
#include <QColor>
#include <QDate>
#include <QDebug>
#include <QDesktopServices>
#include <QEasingCurve>
#include <QGestureEvent>
#include <QGraphicsBlurEffect>
#include <QHash>
#include <QInputDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QSet>
#include <QStringBuilder>
#include <QUrl>
#include <QVariantAnimation>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <variant>

namespace {

constexpr size_t TOOLTIP_EMOTE_ENTRIES_LIMIT = 7;

using namespace chatterino;

constexpr int SCROLLBAR_PADDING = 8;
constexpr int MAX_AUTO_TRANSLATIONS_IN_FLIGHT_PER_CHANNEL = 5;

QString messageTextForTranslation(const MessagePtr &message)
{
    if (message == nullptr)
    {
        return {};
    }

    return trimTextForTranslation(message->messageText);
}

void addTranslationFailedMessage(const ChannelPtr &channel)
{
    if (channel != nullptr)
    {
        channel->addSystemMessage(
            "Translation failed. Try switching providers in Settings.");
    }
}

struct TranslationRequestText {
    QString text;
    QHash<QString, EmotePtr> placeholderEmotes;
};

MessagePtr originalMessageForTranslation(const MessagePtr &message)
{
    if (message == nullptr)
    {
        return nullptr;
    }

    return message->translatedFrom != nullptr ? message->translatedFrom
                                              : message;
}

QString translationTooltip(const TranslationResult &translation,
                           const QString &targetLanguage,
                           const QString &targetLanguageName)
{
    const auto detectedLanguage =
        normalizedLanguageCode(translation.detectedLanguage);
    const auto detectedLanguageName =
        translation.detectedLanguage.isEmpty()
            ? QString{}
            : translationLanguageName(translation.detectedLanguage);

    if (detectedLanguageName.isEmpty() || detectedLanguage == targetLanguage)
    {
        return QStringLiteral("Translated to %1").arg(targetLanguageName);
    }

    return QStringLiteral("Translated from %1 to %2")
        .arg(detectedLanguageName, targetLanguageName);
}

bool isTranslatableContentElement(const MessageElement &element,
                                  const Message &message)
{
    const auto flags = element.getFlags();
    if (flags.hasAny({MessageElementFlag::RepliedMessage,
                      MessageElementFlag::RepeatedMessageCounter,
                      MessageElementFlag::ReplyButton,
                      MessageElementFlag::ModeratorTools,
                      MessageElementFlag::Timestamp, MessageElementFlag::Badges,
                      MessageElementFlag::Username,
                      MessageElementFlag::KickUsername,
                      MessageElementFlag::ChannelName}))
    {
        return false;
    }
    if (message.flags.has(MessageFlag::AutoModOffendingMessage) &&
        flags.has(MessageElementFlag::Mention))
    {
        return false;
    }

    return flags.hasAny(
        {MessageElementFlag::Text, MessageElementFlag::Emote,
         MessageElementFlag::EmojiAll, MessageElementFlag::BitsStatic,
         MessageElementFlag::BitsAnimated, MessageElementFlag::BitsAmount,
         MessageElementFlag::Mention});
}

bool shouldPreserveAfterTranslatedContent(const MessageElement &element)
{
    return element.getFlags().has(MessageElementFlag::ReplyButton);
}

QHash<QString, EmotePtr> emotesFromOriginalMessage(const MessagePtr &message)
{
    QHash<QString, EmotePtr> emotes;
    if (message == nullptr)
    {
        return emotes;
    }

    for (const auto &element : message->elements)
    {
        const auto flags = element->getFlags();
        if (flags.has(MessageElementFlag::EmojiImage))
        {
            continue;
        }

        if (const auto *emoteElement =
                dynamic_cast<const EmoteElement *>(element.get()))
        {
            if (const auto emote = emoteElement->getEmote(); emote != nullptr)
            {
                emotes.insert(emote->getCopyString(), emote);
            }
            continue;
        }

        if (const auto *layeredElement =
                dynamic_cast<const LayeredEmoteElement *>(element.get()))
        {
            for (const auto &emoteLayer : layeredElement->getUniqueEmotes())
            {
                if (emoteLayer.ptr != nullptr &&
                    !emoteLayer.flags.has(MessageElementFlag::EmojiImage))
                {
                    emotes.insert(emoteLayer.ptr->getCopyString(),
                                  emoteLayer.ptr);
                }
            }
        }
    }

    return emotes;
}

bool shouldProtectEmoteForTranslation(const QString &name)
{
    return !name.trimmed().isEmpty();
}

TranslationRequestText prepareTranslationRequestText(
    const MessagePtr &message, const QHash<QString, EmotePtr> &originalEmotes)
{
    auto text = messageTextForTranslation(message);
    if (text.isEmpty())
    {
        return {};
    }

    auto words = text.split(' ');
    QHash<QString, EmotePtr> placeholderEmotes;
    int placeholderIndex = 0;

    for (auto &word : words)
    {
        const auto emoteIt = originalEmotes.constFind(word);
        if (emoteIt == originalEmotes.cend() ||
            !shouldProtectEmoteForTranslation(word))
        {
            continue;
        }

        const auto placeholder =
            QStringLiteral("MOLTOEMOTE%1")
                .arg(placeholderIndex++, 4, 10, QLatin1Char('0'));
        placeholderEmotes.insert(placeholder, *emoteIt);
        word = placeholder;
    }

    return {
        .text = words.join(' '),
        .placeholderEmotes = placeholderEmotes,
    };
}

QString expandTranslationPlaceholders(
    QString text, const QHash<QString, EmotePtr> &placeholderEmotes)
{
    auto placeholders = placeholderEmotes.keys();
    std::sort(placeholders.begin(), placeholders.end(),
              [](const QString &a, const QString &b) {
                  return a.size() > b.size();
              });

    for (const auto &placeholder : placeholders)
    {
        if (const auto it = placeholderEmotes.constFind(placeholder);
            it != placeholderEmotes.cend() && *it != nullptr)
        {
            text.replace(placeholder, (*it)->getCopyString());
        }
    }

    return text;
}

void appendTranslatedTextPart(MessageBuilder &builder, QStringView text,
                              TwitchChannel *channel,
                              const QHash<QString, EmotePtr> &placeholderEmotes,
                              const QHash<QString, EmotePtr> &originalEmotes)
{
    const auto textString = text.toString();
    if (const auto it = placeholderEmotes.constFind(textString);
        it != placeholderEmotes.cend())
    {
        builder.appendEmote(*it);
        return;
    }

    if (const auto it = originalEmotes.constFind(textString);
        it != originalEmotes.cend())
    {
        builder.appendEmote(*it);
        return;
    }

    builder.addWordFromUserMessage(text, channel);
}

void appendTranslatedContent(std::vector<std::unique_ptr<MessageElement>> &out,
                             const QString &translatedText,
                             const QString &tooltip, TwitchChannel *channel,
                             const QHash<QString, EmotePtr> &placeholderEmotes,
                             const QHash<QString, EmotePtr> &originalEmotes)
{
    MessageBuilder builder;

    for (const auto &word : translatedText.split(' '))
    {
        if (word.isEmpty())
        {
            continue;
        }

        for (const auto &variant :
             getApp()->getEmotes()->getEmojis()->parse(word))
        {
            std::visit(variant::Overloaded{
                           [&](const EmotePtr &emote) {
                               builder.emplace<EmoteElement>(
                                   emote, MessageElementFlag::EmojiAll);
                           },
                           [&](QStringView text) {
                               appendTranslatedTextPart(builder, text, channel,
                                                        placeholderEmotes,
                                                        originalEmotes);
                           },
                       },
                       variant);
        }
    }

    if (getSettings()->showTranslatedMessageIndicator)
    {
        builder
            .emplace<TextElement>(QStringLiteral("(translated)"),
                                  MessageElementFlag::Text,
                                  MessageColor::System)
            ->setTooltip(tooltip);
    }

    auto content = builder.release();
    for (auto &element : content->elements)
    {
        out.push_back(std::move(element));
    }
}

MessagePtrMut makeTranslatedMessage(
    const MessagePtr &message, const TranslationResult &translation,
    const QString &targetLanguage, const QString &targetLanguageName,
    Channel *channel, const QHash<QString, EmotePtr> &placeholderEmotes)
{
    auto sourceMessage = originalMessageForTranslation(message);
    if (sourceMessage == nullptr)
    {
        return nullptr;
    }

    auto translated = sourceMessage->clone();
    const auto translatedText = expandTranslationPlaceholders(
        translation.translatedText, placeholderEmotes);
    translated->translatedFrom = sourceMessage;
    translated->messageText = translatedText;
    translated->searchText =
        sourceMessage->searchText + QStringLiteral(" ") + translatedText;

    const auto contentStart =
        std::ranges::find_if(sourceMessage->elements, [&](const auto &element) {
            return isTranslatableContentElement(*element, *sourceMessage);
        });
    if (contentStart == sourceMessage->elements.end())
    {
        return nullptr;
    }

    std::vector<std::unique_ptr<MessageElement>> elements;
    elements.reserve(sourceMessage->elements.size() + 2);

    const auto tooltip =
        translationTooltip(translation, targetLanguage, targetLanguageName);
    auto *twitchChannel = dynamic_cast<TwitchChannel *>(channel);
    const auto originalEmotes = emotesFromOriginalMessage(sourceMessage);

    for (auto it = sourceMessage->elements.begin();
         it != sourceMessage->elements.end(); ++it)
    {
        if (it < contentStart)
        {
            elements.push_back((*it)->clone());
            continue;
        }

        if (it == contentStart)
        {
            appendTranslatedContent(elements, translation.translatedText,
                                    tooltip, twitchChannel, placeholderEmotes,
                                    originalEmotes);
            continue;
        }

        if (shouldPreserveAfterTranslatedContent(**it))
        {
            elements.push_back((*it)->clone());
        }
    }

    translated->elements = std::move(elements);
    return translated;
}

bool isAutoTranslatableChannel(const ChannelPtr &channel)
{
    if (channel == nullptr)
    {
        return false;
    }

    const auto type = channel->getType();
    return type == Channel::Type::Twitch || type == Channel::Type::Kick;
}

bool isAutoTranslatableMessage(const MessagePtr &message)
{
    if (message == nullptr || message->translatedFrom != nullptr ||
        messageTextForTranslation(message).isEmpty())
    {
        return false;
    }

    if (message->loginName.compare(
            getApp()->getAccounts()->twitch.getCurrent()->getUserName(),
            Qt::CaseInsensitive) == 0)
    {
        return false;
    }

    return !message->flags.hasAny({
        MessageFlag::System,
        MessageFlag::Timeout,
        MessageFlag::PubSub,
        MessageFlag::Whisper,
        MessageFlag::Debug,
        MessageFlag::AutoMod,
        MessageFlag::ModerationAction,
        MessageFlag::ConnectedMessage,
        MessageFlag::DisconnectedMessage,
        MessageFlag::ClearChat,
    });
}

QString autoTranslationChannelKey(const ChannelPtr &channel)
{
    return channel == nullptr ? QString{} : channel->getName().toLower();
}

QString autoTranslationRequestKey(const ChannelPtr &channel,
                                  const MessagePtr &message)
{
    const auto messageKey =
        message == nullptr || message->id.isEmpty()
            ? QString::number(reinterpret_cast<quintptr>(message.get()), 16)
            : message->id;

    return autoTranslationChannelKey(channel) % u':' % messageKey;
}

QSet<QString> &autoTranslationInFlightRequests()
{
    static QSet<QString> requests;
    return requests;
}

QHash<QString, int> &autoTranslationInFlightByChannel()
{
    static QHash<QString, int> requests;
    return requests;
}

bool shouldApplyAutomaticTranslation(
    const MessagePtr &message, const TranslationResult &translation,
    const QString &targetLanguage,
    const QHash<QString, EmotePtr> &placeholderEmotes)
{
    const auto detectedLanguage =
        normalizedLanguageCode(translation.detectedLanguage);
    if (!detectedLanguage.isEmpty() && detectedLanguage == targetLanguage)
    {
        return false;
    }

    const auto translatedText =
        expandTranslationPlaceholders(translation.translatedText,
                                      placeholderEmotes)
            .trimmed();
    return translatedText != messageTextForTranslation(message);
}

void translateMessageForChannel(const ChannelPtr &channel,
                                const MessagePtr &message, QObject *caller,
                                bool showErrors, bool skipSameLanguage,
                                std::function<void()> onFinished = {})
{
    if (channel == nullptr)
    {
        if (onFinished)
        {
            onFinished();
        }
        return;
    }

    const auto sourceMessage = originalMessageForTranslation(message);
    const auto originalEmotes = emotesFromOriginalMessage(sourceMessage);
    const auto requestText =
        prepareTranslationRequestText(sourceMessage, originalEmotes);
    if (requestText.text.isEmpty())
    {
        if (showErrors)
        {
            channel->addSystemMessage("There is no message text to translate.");
        }
        if (onFinished)
        {
            onFinished();
        }
        return;
    }

    const auto targetLanguage = normalizedTranslationTargetLanguage(
        getSettings()->messageTranslationTargetLanguage.getValue());
    const auto targetLanguageName = translationLanguageName(targetLanguage);

    requestTextTranslation(
        requestText.text, targetLanguage, caller,
        [channel, message, targetLanguage, targetLanguageName, showErrors,
         skipSameLanguage, placeholderEmotes = requestText.placeholderEmotes](
            const TranslationResult &translation) {
            if (skipSameLanguage &&
                !shouldApplyAutomaticTranslation(
                    message, translation, targetLanguage, placeholderEmotes))
            {
                return;
            }

            auto translated = makeTranslatedMessage(
                message, translation, targetLanguage, targetLanguageName,
                channel.get(), placeholderEmotes);
            if (translated == nullptr)
            {
                if (showErrors)
                {
                    addTranslationFailedMessage(channel);
                }
                return;
            }

            channel->replaceMessage(message, translated);
        },
        [channel, showErrors](const QString &) {
            if (showErrors)
            {
                addTranslationFailedMessage(channel);
            }
        },
        std::move(onFinished));
}

std::shared_ptr<QColor> nukePreviewScrollbarColor()
{
    static const auto color = std::make_shared<QColor>(255, 70, 70);
    return color;
}

bool hostMatches(const QString &host, QStringView domain)
{
    const auto lowerHost = host.toLower();
    const auto domainString = domain.toString();
    return lowerHost == domainString ||
           lowerHost.endsWith(QStringLiteral(".") + domainString);
}

struct ExternalEmoteRef {
    QString provider;
    QString id;
};

std::optional<QString> externalEmotePageUrl(QStringView pattern,
                                            const ExternalEmoteRef &ref)
{
    const auto trimmedID = ref.id.trimmed();
    if (trimmedID.isEmpty())
    {
        return std::nullopt;
    }

    return pattern.toString().arg(
        ref.provider, QString::fromLatin1(QUrl::toPercentEncoding(trimmedID)));
}

std::optional<QString> chatVaultEmoteUrl(const ExternalEmoteRef &ref)
{
    return externalEmotePageUrl(u"https://chatvau.lt/emote/%1/%2", ref);
}

std::optional<QString> lurkologyEmoteUrl(const ExternalEmoteRef &ref)
{
    return externalEmotePageUrl(u"https://lurkology.com/emotes/%1/%2", ref);
}

std::optional<ExternalEmoteRef> externalEmoteRefFromKnownUrl(
    const QString &urlString)
{
    const QUrl url(urlString);
    if (!url.isValid())
    {
        return std::nullopt;
    }

    const auto host = url.host();
    const auto path = url.path().split('/', Qt::SkipEmptyParts);
    if (path.isEmpty())
    {
        return std::nullopt;
    }

    const auto ref = [](QStringView provider,
                        const QString &id) -> std::optional<ExternalEmoteRef> {
        if (id.trimmed().isEmpty())
        {
            return std::nullopt;
        }
        return ExternalEmoteRef{provider.toString(), id};
    };

    if (hostMatches(host, u"7tv.app") && path.size() >= 2 &&
        (path[0] == QStringLiteral("emotes") ||
         path[0] == QStringLiteral("emote")))
    {
        return ref(u"7tv", path[1]);
    }

    if (hostMatches(host, u"betterttv.com") && path.size() >= 2 &&
        path[0] == QStringLiteral("emotes"))
    {
        return ref(u"bttv", path[1]);
    }

    if (hostMatches(host, u"betterttv.net") && path.size() >= 2 &&
        path[0] == QStringLiteral("emote"))
    {
        return ref(u"bttv", path[1]);
    }

    if (hostMatches(host, u"frankerfacez.com") && path.size() >= 2 &&
        (path[0] == QStringLiteral("emoticon") ||
         path[0] == QStringLiteral("emote")))
    {
        return ref(u"ffz", path[1].section('-', 0, 0));
    }

    if (host.compare(QStringLiteral("static-cdn.jtvnw.net"),
                     Qt::CaseInsensitive) == 0 &&
        path.size() >= 3 && path[0] == QStringLiteral("emoticons") &&
        (path[1] == QStringLiteral("v2") || path[1] == QStringLiteral("v1")))
    {
        return ref(u"twitch", path[2]);
    }

    return std::nullopt;
}

std::optional<ExternalEmoteRef> externalEmoteRef(const Emote &emote)
{
    if (auto ref = externalEmoteRefFromKnownUrl(emote.homePage.string))
    {
        return ref;
    }

    const auto tryImage =
        [](const ImagePtr &image) -> std::optional<ExternalEmoteRef> {
        if (image == nullptr || image->isEmpty())
        {
            return std::nullopt;
        }
        return externalEmoteRefFromKnownUrl(image->url().string);
    };

    if (auto ref = tryImage(emote.images.getImage1()))
    {
        return ref;
    }
    if (auto ref = tryImage(emote.images.getImage2()))
    {
        return ref;
    }
    if (auto ref = tryImage(emote.images.getImage3()))
    {
        return ref;
    }

    return std::nullopt;
}

ScrollbarHighlight scrollbarHighlightForMessage(
    const MessagePtr &message, const QSet<QString> &nukePreviewMessageIds)
{
    if (message == nullptr)
    {
        return {};
    }

    if (!message->id.isEmpty() && nukePreviewMessageIds.contains(message->id))
    {
        return {nukePreviewScrollbarColor()};
    }

    return message->getScrollBarHighlight();
}

QMenu *addEmoteContextMenuItems(QMenu *menu, const Emote &emote,
                                QStringView kind)
{
    auto *openAction = menu->addAction("&Open");
    auto *openMenu = new QMenu(menu);
    openAction->setMenu(openMenu);

    auto *copyAction = menu->addAction("&Copy");
    auto *copyMenu = new QMenu(menu);
    copyAction->setMenu(copyMenu);

    // Scale of the smallest image
    std::optional<qreal> baseScale;
    QSet<QString> linkedImageUrls;
    const auto isMoltorinoBadge =
        kind == u"badge" &&
        emote.name.string.startsWith(QStringLiteral("moltorino:"));
    // Add copy and open links for images
    auto addImageLink = [&](const ImagePtr &image, const QString &label = {}) {
        if (!image->isEmpty())
        {
            const auto urlString = image->url().string;
            if (linkedImageUrls.contains(urlString))
            {
                return;
            }
            linkedImageUrls.insert(urlString);

            auto factor = label;
            if (factor.isEmpty())
            {
                if (!baseScale)
                {
                    baseScale = image->scale();
                }

                factor = QString::number(
                    static_cast<int>(*baseScale / image->scale()));
            }

            copyMenu->addAction("&" + factor + "x link", [url = image->url()] {
                crossPlatformCopy(url.string);
            });
            openMenu->addAction("&" + factor + "x link", [url = image->url()] {
                QDesktopServices::openUrl(QUrl(url.string));
            });
        }
    };

    addImageLink(emote.images.getImage1(),
                 isMoltorinoBadge ? QStringLiteral("1") : QString{});
    addImageLink(emote.images.getImage2(),
                 isMoltorinoBadge ? QStringLiteral("2") : QString{});
    addImageLink(emote.images.getImage3(),
                 isMoltorinoBadge ? QStringLiteral("3") : QString{});

    bool openPageSection = false;
    auto ensureOpenPageSection = [&] {
        if (!openPageSection)
        {
            openMenu->addSeparator();
            openPageSection = true;
        }
    };

    // Copy and open emote page link
    if (!emote.homePage.string.isEmpty())
    {
        copyMenu->addSeparator();
        ensureOpenPageSection();

        copyMenu->addAction(u"Copy &" % kind % u" link",
                            [url = emote.homePage] {
                                crossPlatformCopy(url.string);
                            });
        openMenu->addAction(u"Open &" % kind % u" link",
                            [url = emote.homePage] {
                                QDesktopServices::openUrl(QUrl(url.string));
                            });
    }

    if (auto ref = externalEmoteRef(emote))
    {
        ensureOpenPageSection();
        if (auto url = chatVaultEmoteUrl(*ref))
        {
            openMenu->addAction("Open in &ChatVault", [url = *url] {
                QDesktopServices::openUrl(QUrl(url));
            });
        }
        if (auto url = lurkologyEmoteUrl(*ref))
        {
            openMenu->addAction("Open in Lur&kology", [url = *url] {
                QDesktopServices::openUrl(QUrl(url));
            });
        }
    }

    return openMenu;
}

void addImageContextMenuItems(QMenu *menu,
                              const MessageLayoutElement *hoveredElement,
                              const TwitchChannel *twitchChannel)
{
    if (hoveredElement == nullptr)
    {
        return;
    }

    const auto &creator = hoveredElement->getCreator();
    auto creatorFlags = creator.getFlags();

    // Badge actions
    if (creatorFlags.hasAny({MessageElementFlag::Badges}))
    {
        if (const auto *badgeElement =
                dynamic_cast<const BadgeElement *>(&creator))
        {
            auto *openMenu = addEmoteContextMenuItems(
                menu, *badgeElement->getEmote(), u"badge");
            if (openMenu && badgeElement->twitchBadgeSlug().has_value())
            {
                const auto slug = *badgeElement->twitchBadgeSlug();
                const auto version =
                    badgeElement->twitchBadgeVersion().value_or(QString());
                if (auto url = chatVaultBadgeUrl(slug, version, twitchChannel))
                {
                    openMenu->addSeparator();
                    openMenu->addAction("Open in &Chat Vault", [url = *url] {
                        QDesktopServices::openUrl(QUrl(url));
                    });
                }
            }
        }
    }

    // Emote actions
    if (creatorFlags.hasAny(
            {MessageElementFlag::EmoteImage, MessageElementFlag::EmojiImage}))
    {
        if (const auto *emoteElement =
                dynamic_cast<const EmoteElement *>(&creator))
        {
            addEmoteContextMenuItems(menu, *emoteElement->getEmote(), u"emote");
        }
        else if (const auto *layeredElement =
                     dynamic_cast<const LayeredEmoteElement *>(&creator))
        {
            // Give each emote its own submenu
            for (auto &emote : layeredElement->getUniqueEmotes())
            {
                auto *emoteAction = menu->addAction(emote.ptr->name.string);
                auto *emoteMenu = new QMenu(menu);
                emoteAction->setMenu(emoteMenu);
                addEmoteContextMenuItems(emoteMenu, *emote.ptr, u"emote");
            }
        }
    }

    // add seperator
    if (!menu->actions().empty())
    {
        menu->addSeparator();
    }
}

void addLinkContextMenuItems(QMenu *menu,
                             const MessageLayoutElement *hoveredElement)
{
    if (hoveredElement == nullptr)
    {
        return;
    }

    const auto &link = hoveredElement->getLink();

    if (link.type != Link::Url)
    {
        return;
    }

    // Link copy
    QString url = link.value;

    // open link
    menu->addAction("&Open link", [url] {
        QDesktopServices::openUrl(QUrl(url));
    });
    // open link default
    if (supportsIncognitoLinks())
    {
        menu->addAction("Open link &incognito", [url] {
            openLinkIncognito(url);
        });
    }
    menu->addAction("&Copy link", [url] {
        crossPlatformCopy(url);
    });

    menu->addSeparator();
}

void addHiddenContextMenuItems(QMenu *menu,
                               const MessageLayoutElement * /*hoveredElement*/,
                               const MessageLayoutPtr &layout,
                               QMouseEvent *event)
{
    if (!layout)
    {
        return;
    }

    if (event->modifiers() != Qt::ShiftModifier)
    {
        // NOTE: We currently require the modifier to be ONLY shift - we might want to check if shift is among the modifiers instead
        return;
    }

    if (!layout->getMessage()->id.isEmpty())
    {
        menu->addAction("Copy message &ID",
                        [messageID = layout->getMessage()->id] {
                            crossPlatformCopy(messageID);
                        });
    }

    auto message = layout->getMessagePtr();

    if (message)
    {
        menu->addAction("Copy message &JSON", [message] {
            auto jsonString = QJsonDocument{message->toJson()}.toJson(
                QJsonDocument::Indented);
            crossPlatformCopy(QString::fromUtf8(jsonString));
        });
    }
}

// Current function: https://www.desmos.com/calculator/vdyamchjwh
qreal highlightEasingFunction(qreal progress)
{
    if (progress <= 0.1)
    {
        return 1.0 - pow(10.0 * progress, 3.0);
    }
    return 1.0 + pow((20.0 / 9.0) * (0.5 * progress - 0.5), 3.0);
}

float getTooltipScale(EmoteTooltipScale emoteTooltipScale)
{
    switch (emoteTooltipScale)
    {
        case EmoteTooltipScale::Small:
            return 0.5F;
        case EmoteTooltipScale::Medium:
            return 1.0F;
        case EmoteTooltipScale::Large:
            return 1.5F;
        case EmoteTooltipScale::Huge:
            return 2.0F;

        default:
            return 1.0F;
    }
}

struct AutoModTimeoutLink {
    QString key;
    int seconds = 0;
};

/// Parses "<review key>\n<seconds>" from an AutoModReviewTimeout link
std::optional<AutoModTimeoutLink> parseAutoModTimeoutLink(QStringView value)
{
    const auto separator = value.lastIndexOf(u'\n');
    if (separator <= 0)
    {
        return std::nullopt;
    }
    bool ok = false;
    const auto seconds = value.sliced(separator + 1).toInt(&ok);
    if (!ok || seconds <= 0)
    {
        return std::nullopt;
    }
    return AutoModTimeoutLink{
        .key = value.first(separator).toString(),
        .seconds = seconds,
    };
}

bool isAutoModReviewActionLink(Link::Type type)
{
    switch (type)
    {
        case Link::AutoModReviewApprove:
        case Link::AutoModReviewDeny:
        case Link::AutoModReviewTimeout:
        case Link::AutoModReviewBan:
        case Link::AutoModReviewRetry:
            return true;
        default:
            return false;
    }
}

const QString AUTOMOD_REVIEW_REASON = QStringLiteral("AutoMod review");

MessagePtr findReplyTargetInDirection(
    const std::vector<MessageLayoutPtr> &messages, const MessagePtr &current,
    ReplyTargetDirection direction)
{
    const auto isReplyable = [](const MessageLayoutPtr &layout) {
        const auto status = layout->getMessagePtr()->isReplyable();
        return status == Message::ReplyStatus::Replyable ||
               status == Message::ReplyStatus::ReplyableWithThread;
    };

    if (current == nullptr)
    {
        if (direction == ReplyTargetDirection::Newer)
        {
            return nullptr;
        }
        const auto target = std::ranges::find_if(messages.rbegin(),
                                                 messages.rend(), isReplyable);
        return target == messages.rend() ? nullptr : (*target)->getMessagePtr();
    }

    const auto currentIt =
        std::ranges::find_if(messages.rbegin(), messages.rend(),
                             [&current](const MessageLayoutPtr &layout) {
                                 return layout->getMessagePtr() == current;
                             });
    if (direction == ReplyTargetDirection::Older)
    {
        const auto begin = currentIt == messages.rend() ? messages.rbegin()
                                                        : std::next(currentIt);
        const auto target =
            std::ranges::find_if(begin, messages.rend(), isReplyable);
        return target == messages.rend() ? nullptr : (*target)->getMessagePtr();
    }

    if (currentIt == messages.rend())
    {
        return nullptr;
    }
    const auto target =
        std::ranges::find_if(currentIt.base(), messages.end(), isReplyable);
    return target == messages.end() ? nullptr : (*target)->getMessagePtr();
}

}  // namespace

namespace chatterino {

ChannelView::ChannelView(QWidget *parent, Context context, size_t messagesLimit)
    : ChannelView(InternalCtor{}, parent, nullptr, context, messagesLimit)
{
}

ChannelView::ChannelView(QWidget *parent, Split *split, Context context,
                         size_t messagesLimit)
    : ChannelView(InternalCtor{}, parent, split, context, messagesLimit)
{
    assert(parent != nullptr && split != nullptr &&
           "This constructor should only be used with non-null values (see "
           "documentation)");
}

ChannelView::ChannelView(InternalCtor /*tag*/, QWidget *parent, Split *split,
                         Context context, size_t messagesLimit)
    : BaseWidget(parent)
    , channel_(Channel::getEmpty())
    , split_(split)
    , scrollBar_(new Scrollbar(messagesLimit, this))
    , highlightAnimation_(this)
    , context_(context)
    , messages_(messagesLimit)
    , tooltipWidget_(new TooltipWidget(this))
{
    this->setMouseTracking(true);

    this->initializeLayout();
    this->initializeScrollbar();
    this->initializeSignals();

    this->cursors_.neutral = QCursor(getResources().scrolling.neutralScroll);
    this->cursors_.up = QCursor(getResources().scrolling.upScroll);
    this->cursors_.down = QCursor(getResources().scrolling.downScroll);

    this->pauseTimer_.setSingleShot(true);
    QObject::connect(&this->pauseTimer_, &QTimer::timeout, this, [this] {
        // remove elements that are finite
        std::erase_if(this->pauses_, [](const auto &p) {
            return p.second.has_value();
        });

        this->updatePauses();
    });

    // This shortcut is not used in splits, it's used in views that
    // don't have a SplitInput like the SearchPopup or EmotePopup.
    // See SplitInput::installKeyPressedEvent for the copy event
    // from views with a SplitInput.
    auto *shortcut = new QShortcut(QKeySequence::StandardKey::Copy, this);
    QObject::connect(shortcut, &QShortcut::activated, [this] {
        this->copySelectedText();
    });

    this->clickTimer_.setSingleShot(true);
    this->clickTimer_.setInterval(500);

    this->scrollTimer_.setInterval(20);
    QObject::connect(&this->scrollTimer_, &QTimer::timeout, this, [this] {
        this->scrollUpdateRequested();
    });

    this->grabGesture(Qt::PanGesture);

    // TODO: Figure out if we need this, and if so, why
    // StrongFocus means we can focus this event through clicking it
    // and tabbing to it from another widget. I don't currently know
    // of any place where you can, or where it would make sense,
    // to tab to a ChannelVieChannelView
    this->setFocusPolicy(Qt::FocusPolicy::ClickFocus);

    this->setupHighlightAnimationColors();
    this->highlightAnimation_.setDuration(1500);
    auto curve = QEasingCurve();
    curve.setCustomType(highlightEasingFunction);
    this->highlightAnimation_.setEasingCurve(curve);
    QObject::connect(&this->highlightAnimation_,
                     &QVariantAnimation::valueChanged, this, [this] {
                         this->queueUpdate();
                     });

    this->messageColors_.applyTheme(getTheme(), this->isOverlay_,
                                    getSettings()->overlayBackgroundOpacity);
    this->messagePreferences_.connectSettings(getSettings(),
                                              this->signalHolder_);

    if (auto *review = getApp()->getAutoModReview())
    {
        getSettings()->autoModReviewShowContext.connect(
            [this](bool enabled, auto) {
                if (!this->isAutoModReviewChannel())
                {
                    return;
                }
                if (enabled && !this->autoModReviewSelectedKey_.isEmpty())
                {
                    if (auto *review = getApp()->getAutoModReview())
                    {
                        review->ensureContext(this->autoModReviewSelectedKey_);
                    }
                }
                this->queueLayout();
            },
            this->signalHolder_, false);

        this->signalHolder_.managedConnect(
            review->itemAdded, [this](const QString &) {
                if (this->isAutoModReviewChannel() && this->isVisible() &&
                    this->autoModReviewSelectedKey_.isEmpty())
                {
                    this->selectAutoModReview(1, true);
                }
            });
        this->signalHolder_.managedConnect(
            review->itemChanged, [this, review](const QString &key) {
                if (!this->isAutoModReviewChannel())
                {
                    return;
                }
                if (!this->isVisible())
                {
                    this->autoModReviewDirty_ = true;
                    return;
                }
                const auto *item = review->find(key);
                if (item == nullptr)
                {
                    return;
                }

                // resolved reviews leave the queue
                const auto current = this->underlyingChannel_->findMessageByID(
                    QStringLiteral("automod_") + item->messageID);
                const bool shouldBeVisible =
                    current && this->shouldIncludeMessage(current);
                if (this->isAutoModReviewVisible(key) != shouldBeVisible)
                {
                    this->refilterAutoModQueue();
                }

                if (this->autoModReviewSelectedKey_ == key &&
                    item->state != automod::ReviewState::Approving &&
                    item->state != automod::ReviewState::Denying &&
                    !item->secondaryInProgress && !automod::isActionable(*item))
                {
                    if (!this->selectAutoModReview(1, true))
                    {
                        this->setAutoModReviewSelectedKey({});
                    }
                }
            });
        this->signalHolder_.managedConnect(
            review->itemRemoved, [this](const QString &key) {
                if (this->autoModReviewSelectedKey_ == key)
                {
                    this->autoModReviewSelectedKey_.clear();
                }
                if (!this->isAutoModReviewChannel())
                {
                    return;
                }
                if (!this->isVisible())
                {
                    this->autoModReviewDirty_ = true;
                    return;
                }
                this->refilterAutoModQueue();
                if (this->autoModReviewSelectedKey_.isEmpty())
                {
                    this->selectAutoModReview(1, true);
                }
            });
    }
}

void ChannelView::initializeLayout()
{
    this->goToBottom_ = new LabelButton("More messages below", this);
    this->goToBottom_->setStyleSheet(
        "background-color: rgba(0,0,0,0.66); color: #FFF;");
    this->goToBottom_->setVisible(false);

    QObject::connect(this->goToBottom_, &Button::leftClicked, this, [this] {
        QTimer::singleShot(180, this, [this] {
            this->scrollBar_->scrollToBottom(
                getSettings()->enableSmoothScrollingNewMessages.getValue());
        });
    });
}

void ChannelView::initializeScrollbar()
{
    // We can safely ignore the scroll bar's signal connection since the scroll bar will
    // always be destroyed before the ChannelView
    std::ignore = this->scrollBar_->getCurrentValueChanged().connect([this] {
        if (this->isVisible())
        {
            this->performLayout(true);
            this->queueUpdate();
        }
        else
        {
            this->layoutQueued_ = true;
        }
    });

    std::ignore = this->scrollBar_->getDesiredValueChanged().connect([this] {
        this->updateReplyNavigationScrollState();
    });
}

void ChannelView::initializeSignals()
{
    this->signalHolder_.managedConnect(getApp()->getWindows()->wordFlagsChanged,
                                       [this] {
                                           this->queueLayout();
                                           this->update();
                                       });

    getSettings()->showLastMessageIndicator.connect(
        [this](auto, auto) {
            this->updateScrollbarLastMessageMarker(this->getMessagesSnapshot());
            this->update();
        },
        this->signalHolder_);

    this->signalHolder_.managedConnect(
        getApp()->getWindows()->gifRepaintRequested, [&] {
            if (!this->isVisible() || this->animationRegion_.isEmpty())
            {
                return;
            }

            this->update(this->animationRegion_);
        });

    this->signalHolder_.managedConnect(
        getApp()->getWindows()->layoutRequested, [&](Channel *channel) {
            if (this->isVisible() &&
                (channel == nullptr ||
                 this->underlyingChannel_.get() == channel))
            {
                this->queueLayout();
            }
        });

    this->signalHolder_.managedConnect(
        getApp()->getWindows()->invalidateBuffersRequested,
        [this](Channel *channel) {
            if (this->isVisible() &&
                (channel == nullptr ||
                 this->underlyingChannel_.get() == channel))
            {
                this->invalidateBuffers();
            }
        });

    this->signalHolder_.managedConnect(getApp()->getFonts()->fontChanged,
                                       [this] {
                                           this->queueLayout();
                                       });
}

Scrollbar *ChannelView::scrollbar()
{
    return this->scrollBar_;
}

Split *ChannelView::findParentSplit() const
{
    auto *split = dynamic_cast<Split *>(this->parentWidget());

    if (split)
    {
        return split;
    }

    auto *searchPopup = dynamic_cast<SearchPopup *>(this->parentWidget());
    if (searchPopup)
    {
        return dynamic_cast<Split *>(searchPopup->parentWidget());
    }

    if (this->parentWidget() != nullptr)
    {
        if (this->parentWidget()->parentWidget() != nullptr)
        {
            auto *userInfoPopup = dynamic_cast<UserInfoPopup *>(
                this->parentWidget()->parentWidget()->parentWidget());
            if (userInfoPopup != nullptr)
            {
                split = userInfoPopup->getSplit();
            }
        }
    }

    return split;
}

bool ChannelView::pausable() const
{
    return this->pausable_;
}

void ChannelView::setPausable(bool value)
{
    this->pausable_ = value;
}

bool ChannelView::paused() const
{
    /// No elements in the map -> not paused
    return this->pausable() && !this->pauses_.empty();
}

void ChannelView::pause(PauseReason reason, std::optional<uint> msecs)
{
    bool wasUnpaused = !this->paused();

    if (msecs)
    {
        /// Msecs has a value
        auto timePoint = SteadyClock::now() + std::chrono::milliseconds(*msecs);
        auto it = this->pauses_.find(reason);

        if (it == this->pauses_.end())
        {
            /// No value found so we insert a new one.
            this->pauses_[reason] = timePoint;
        }
        else
        {
            /// If the new time point is newer then we override.
            auto &previousTimePoint = it->second;
            if (previousTimePoint.has_value() &&
                previousTimePoint.value() < timePoint)
            {
                previousTimePoint = timePoint;
            }
        }
    }
    else
    {
        /// Msecs is none -> pause is infinite.
        /// We just override the value.
        this->pauses_[reason] = std::nullopt;
    }

    this->updatePauses();

    if (wasUnpaused)
    {
        this->update();
    }
}

void ChannelView::unpause(PauseReason reason)
{
    if (this->pauses_.erase(reason) > 0)
    {
        this->updatePauses();
    }
}

void ChannelView::updatePauses()
{
    using namespace std::chrono;

    if (this->pauses_.empty())
    {
        this->unpaused();

        /// No pauses so we can stop the timer
        this->pauseEnd_ = std::nullopt;
        this->pauseTimer_.stop();

        this->scrollBar_->offsetMaximum(this->pauseScrollMaximumOffset_);
        this->scrollBar_->offsetMinimum(this->pauseScrollMinimumOffset_);
        this->pauseScrollMinimumOffset_ = 0;
        this->pauseScrollMaximumOffset_ = 0;

        this->queueLayout();
        // make sure we re-render
        this->update();
    }
    else if (std::any_of(this->pauses_.begin(), this->pauses_.end(),
                         [](auto &&value) {
                             return !value.second;
                         }))
    {
        /// Some of the pauses are infinite
        this->pauseEnd_ = std::nullopt;
        this->pauseTimer_.stop();
    }
    else
    {
        /// Get the maximum pause
        auto pauseEnd =
            std::max_element(this->pauses_.begin(), this->pauses_.end(),
                             [](auto &&a, auto &&b) {
                                 return a.second > b.second;
                             })
                ->second.value();

        if (pauseEnd != this->pauseEnd_)
        {
            /// Start the timer
            this->pauseEnd_ = pauseEnd;
            auto duration =
                duration_cast<milliseconds>(pauseEnd - SteadyClock::now());
            this->pauseTimer_.start(std::max(duration, 0ms));
        }
    }
}

void ChannelView::unpaused()
{
    /// Move selection
    this->selection_.shiftMessageIndex(this->pauseSelectionOffset_);
    this->doubleClickSelection_.shiftMessageIndex(this->pauseSelectionOffset_);

    this->pauseSelectionOffset_ = 0;
}

void ChannelView::themeChangedEvent()
{
    BaseWidget::themeChangedEvent();

    this->setupHighlightAnimationColors();
    this->messageColors_.applyTheme(getTheme(), this->isOverlay_,
                                    getSettings()->overlayBackgroundOpacity);
    this->invalidateBuffers();
}

void ChannelView::updateColorTheme()
{
    this->themeChangedEvent();
}

void ChannelView::setIsOverlay(bool isOverlay)
{
    this->isOverlay_ = isOverlay;
    this->themeChangedEvent();
}

void ChannelView::setTransparentBackground(bool transparent)
{
    this->transparentBackground_ = transparent;
    if (transparent)
    {
        this->messageColors_.regularBg = Qt::transparent;
        this->messageColors_.alternateBg = Qt::transparent;
        this->messageColors_.channelBackground = Qt::transparent;
        this->messageColors_.hasTransparency = true;
    }
    this->update();
}

bool ChannelView::getTransparentBackground() const
{
    return this->transparentBackground_;
}

void ChannelView::setOverrideImageScale(std::optional<float> value)
{
    this->overrideImageScale_ = value;
    this->queueLayout();
}

std::optional<float> ChannelView::getOverrideImageScale() const
{
    return this->overrideImageScale_;
}

void ChannelView::setOverrideEmoteScale(std::optional<float> value)
{
    this->overrideEmoteScale_ = value;
    this->queueLayout();
}

std::optional<float> ChannelView::getOverrideEmoteScale() const
{
    return this->overrideEmoteScale_;
}

void ChannelView::setOverrideBadgeScale(std::optional<float> value)
{
    this->overrideBadgeScale_ = value;
    this->queueLayout();
}

std::optional<float> ChannelView::getOverrideBadgeScale() const
{
    return this->overrideBadgeScale_;
}

void ChannelView::setCenterBadges(bool value)
{
    this->centerBadges_ = value;
    this->queueLayout();
}

void ChannelView::setupHighlightAnimationColors()
{
    this->highlightAnimation_.setStartValue(
        this->theme->messages.highlightAnimationStart);
    this->highlightAnimation_.setEndValue(
        this->theme->messages.highlightAnimationEnd);
}

void ChannelView::scaleChangedEvent(float scale)
{
    BaseWidget::scaleChangedEvent(scale);

    if (this->goToBottom_)
    {
        auto factor = this->scale();
#ifdef Q_OS_MACOS
        factor = scale * 80.F /
                 std::max<float>(
                     0.01, this->logicalDpiX() * this->devicePixelRatioF());
#endif
        this->goToBottom_->setFont(
            getApp()->getFonts()->getFont(FontStyle::UiMedium, factor));
    }

    this->updateScrollWidgetGeometries();

    this->queueLayout();
}

void ChannelView::updateScrollWidgetGeometries()
{
    if (this->scrollBar_)
    {
        const auto scrollbarWidth = int(16 * this->scale());
        this->scrollBar_->setGeometry(this->width() - scrollbarWidth, 0,
                                      scrollbarWidth, this->height());
    }

    if (this->goToBottom_)
    {
        const auto goToBottomHeight = int(this->scale() * 26);
        this->goToBottom_->setGeometry(0, this->height() - goToBottomHeight,
                                       this->width(), goToBottomHeight);
    }
}

void ChannelView::queueUpdate()
{
    this->update();
}

void ChannelView::queueUpdate(const QRect &area)
{
    this->update(area);
}

void ChannelView::invalidateBuffers()
{
    this->bufferInvalidationQueued_ = true;
    this->queueLayout();
    this->update();
}

void ChannelView::queueLayout(bool disableAnimation)
{
    if (this->isVisible())
    {
        this->performLayout(/*causedByScrollbar=*/false, disableAnimation);
    }
    else
    {
        this->layoutQueued_ = true;
    }
}

void ChannelView::showEvent(QShowEvent * /*event*/)
{
    const bool isAutoMod = this->isAutoModReviewChannel();
    if (isAutoMod && this->autoModReviewDirty_)
    {
        this->autoModReviewDirty_ = false;
        this->refilterAutoModQueue();
    }

    if (this->layoutQueued_)
    {
        this->performLayout(/*causedByScrollbar=*/false,
                            /*disableAnimation=*/true);
    }

    if (isAutoMod && this->autoModReviewSelectedKey_.isEmpty())
    {
        this->selectAutoModReview(1, true);
    }
}

void ChannelView::performLayout(bool causedByScrollbar, bool disableAnimation)
{
    // BenchmarkGuard benchmark("layout");

    this->layoutQueued_ = false;

    /// Get messages and check if there are at least 1
    const auto &messages = this->getMessagesSnapshot();

    this->showingLatestMessages_ =
        this->scrollBar_->isAtBottom() ||
        (!this->scrollBar_->isVisible() && !causedByScrollbar);

    // Do not follow new messages while navigating reply targets
    if (this->replyNavigationTarget_ != nullptr)
    {
        this->showingLatestMessages_ = false;
    }

    /// Layout visible messages
    this->layoutVisibleMessages(messages);

    /// Update scrollbar
    this->updateScrollbar(messages, causedByScrollbar, disableAnimation);
    this->updateScrollbarLastMessageMarker(messages);

    this->goToBottom_->setVisible(this->enableScrollingToBottom_ &&
                                  this->scrollBar_->isVisible() &&
                                  !this->scrollBar_->isAtBottom());
}

void ChannelView::layoutVisibleMessages(
    const std::vector<MessageLayoutPtr> &messages)
{
    const auto start = size_t(this->scrollBar_->getRelativeCurrentValue());
    const auto layoutWidth = this->getLayoutWidth();
    const auto flags = this->getFlags();
    auto redrawRequired = false;

    if (messages.size() > start)
    {
        auto y = this->verticalOffset_ -
                 (messages[start]->getHeight() *
                  (fmod(this->scrollBar_->getRelativeCurrentValue(), 1)));

        auto [selectedChannel, mcFlags] = this->getMultiChannelInfo();
        auto layoutFlags = flags | mcFlags;

        for (auto i = start; i < messages.size() && y <= this->height(); i++)
        {
            const auto &message = messages[i];

            redrawRequired |= message->layout(
                this->makeLayoutContext(*message->getMessage(), layoutFlags,
                                        selectedChannel, layoutWidth),
                this->bufferInvalidationQueued_);

            y += message->getHeight();

            if (y > this->height())
            {
                break;
            }
        }
        this->bufferInvalidationQueued_ = false;
    }

    if (redrawRequired)
    {
        this->queueUpdate();
    }
}

void ChannelView::updateScrollbar(const std::vector<MessageLayoutPtr> &messages,
                                  bool causedByScrollbar, bool disableAnimation)
{
    if (messages.size() == 0)
    {
        this->scrollBar_->setVisible(false);
        return;
    }

    /// Layout the messages at the bottom
    qreal h = this->height() - 8;
    auto flags = this->getFlags();
    auto layoutWidth = this->getLayoutWidth();
    auto showScrollbar = false;
    auto [selectedChannel, mcFlags] = this->getMultiChannelInfo();
    flags = flags | mcFlags;

    // convert i to int since it checks >= 0
    for (auto i = int(messages.size()) - 1; i >= 0; i--)
    {
        auto *message = messages[i].get();

        message->layoutForMeasurement(this->makeLayoutContext(
            *message->getMessage(), flags, selectedChannel, layoutWidth));

        h -= message->getHeight();

        if (h < 0)  // break condition
        {
            this->scrollBar_->setPageSize(
                static_cast<qreal>(messages.size() - i) +
                (h / std::max(1, message->getHeight())));

            showScrollbar = true;
            break;
        }
    }

    /// Update scrollbar values
    this->scrollBar_->setVisible(showScrollbar);

    if (!showScrollbar && !causedByScrollbar)
    {
        this->scrollBar_->scrollToTop();
    }
    this->showScrollBar_ = showScrollbar;

    // If we were showing the latest messages and the scrollbar now wants to be
    // rendered, scroll to bottom
    if (this->enableScrollingToBottom_ && this->showingLatestMessages_ &&
        showScrollbar && !causedByScrollbar)
    {
        this->scrollBar_->scrollToBottom(
            !disableAnimation &&
            getSettings()->enableSmoothScrollingNewMessages.getValue());
    }
}

void ChannelView::setVerticalOffset(int offset)
{
    if (this->verticalOffset_ != offset)
    {
        this->verticalOffset_ = offset;
        this->queueLayout();
    }
}

void ChannelView::updateScrollbarLastMessageMarker(
    const std::vector<MessageLayoutPtr> &messages)
{
    std::optional<qreal> markerPosition = std::nullopt;

    if (getSettings()->showLastMessageIndicator &&
        this->scrollBar_->isVisible() && this->lastReadMessage_)
    {
        const auto it = std::ranges::find(messages, this->lastReadMessage_);

        if (it != messages.end())
        {
            // Draw the marker on the bottom edge of the message
            markerPosition.emplace(
                static_cast<qreal>(std::distance(messages.begin(), it) + 1));
        }
    }

    this->scrollBar_->setLastMessageMarker(markerPosition);
}

void ChannelView::clearMessages()
{
    // Clear all stored messages in this chat widget
    this->messages_.clear();
    this->nukePreviewMessageIds_.clear();
    this->lastReadMessage_.reset();
    this->scrollBar_->clearHighlights();
    this->scrollBar_->setLastMessageMarker(std::nullopt);
    this->scrollBar_->resetBounds();
    this->scrollBar_->setMaximum(0);
    this->scrollBar_->setMinimum(0);
    this->queueLayout();
    this->update();

    this->lastMessageHasAlternateBackground_ = false;
    this->lastMessageHasAlternateBackgroundReverse_ = true;
}

Scrollbar &ChannelView::getScrollBar()
{
    return *this->scrollBar_;
}

QString ChannelView::getSelectedText()
{
    QString result = "";

    std::vector<MessageLayoutPtr> &messagesSnapshot =
        this->getMessagesSnapshot();

    Selection selection = this->selection_;

    if (selection.isEmpty())
    {
        return result;
    }

    const auto numMessages = messagesSnapshot.size();
    const auto indexStart = selection.selectionMin.messageIndex;
    const auto indexEnd = selection.selectionMax.messageIndex;

    if (indexEnd >= numMessages || indexStart >= numMessages)
    {
        // One of our messages is out of bounds
        return result;
    }

    for (auto msg = indexStart; msg <= indexEnd; msg++)
    {
        MessageLayoutPtr layout = messagesSnapshot[msg];
        // messages that left the screen don't keep their elements around
        const bool hadCache = layout->hasCache();
        if (!hadCache)
        {
            this->relayoutMessage(*layout);
        }

        auto from = msg == selection.selectionMin.messageIndex
                        ? selection.selectionMin.charIndex
                        : 0;
        auto to = msg == selection.selectionMax.messageIndex
                      ? selection.selectionMax.charIndex
                      : layout->getLastCharacterIndex() + 1;

        layout->addSelectionText(result, from, to);

        if (!hadCache)
        {
            layout->deleteCache();
        }

        if (msg != indexEnd)
        {
            result += '\n';
        }
    }

    return result;
}

bool ChannelView::hasSelection()
{
    return !this->selection_.isEmpty();
}

void ChannelView::clearSelection()
{
    this->selection_ = Selection();
    this->queueLayout();
}

void ChannelView::copySelectedText()
{
    crossPlatformCopy(this->getSelectedText());
}

void ChannelView::setEnableScrollingToBottom(bool value)
{
    this->enableScrollingToBottom_ = value;
}

bool ChannelView::getEnableScrollingToBottom() const
{
    return this->enableScrollingToBottom_;
}

void ChannelView::setOverrideFlags(std::optional<MessageElementFlags> value)
{
    this->overrideFlags_ = value;
    this->queueUpdate();
}

void ChannelView::setCollapseMessages(bool value)
{
    if (this->collapseMessages_ == value)
    {
        return;
    }

    this->collapseMessages_ = value;
    this->invalidateBuffers();
}

void ChannelView::setOverrideSeparateMessages(std::optional<bool> value)
{
    this->overrideSeparateMessages_ = value;
    this->queueUpdate();
}

const std::optional<MessageElementFlags> &ChannelView::getOverrideFlags() const
{
    return this->overrideFlags_;
}

std::vector<MessageLayoutPtr> &ChannelView::getMessagesSnapshot()
{
    this->snapshotGuard_.guard();
    if (!this->paused() /*|| this->scrollBar_->isVisible()*/)
    {
        this->snapshot_ = this->messages_.getSnapshot();
    }

    return this->snapshot_;
}

ChannelPtr ChannelView::channel() const
{
    assert(this->channel_ != nullptr);

    return this->channel_;
}

ChannelPtr ChannelView::underlyingChannel() const
{
    return this->underlyingChannel_;
}

ChannelPtr ChannelView::selectedChannel() const
{
    if (auto *mc = dynamic_cast<MultiChannel *>(this->underlyingChannel_.get()))
    {
        const auto *active = mc->activeChannel();
        if (active)
        {
            return active->channel;
        }
    }
    return this->underlyingChannel_;
}

ChannelPtr ChannelView::inferChannel(const Message &msg,
                                     InferChannel mode) const
{
    ChannelPtr base = this->underlyingChannel_;
    switch (mode)
    {
        case InferChannel::UnderlyingOnly:
            break;
        case InferChannel::SourceChannelIfAvailable: {
            if (this->hasSourceChannel())
            {
                base = this->sourceChannel_;
            }
        }
        break;
        case InferChannel::SearchParentIfAvailable: {
            auto *searchPopup =
                dynamic_cast<SearchPopup *>(this->parentWidget());
            if (searchPopup != nullptr)
            {
                auto *split =
                    dynamic_cast<Split *>(searchPopup->parentWidget());
                if (split != nullptr)
                {
                    base = split->getChannel();
                }
            }
        }
        break;
    }

    auto *mc = dynamic_cast<MultiChannel *>(base.get());
    if (!mc)
    {
        return base;
    }

    QStringView nameView = msg.channelName;
    bool kc = nameView.startsWith(u":kick:");
    if (kc)
    {
        nameView = nameView.sliced(sizeof(":kick:") - 1);
    }
    if (nameView.startsWith(u'#'))
    {
        nameView = nameView.sliced(1);
    }

    const auto *active = mc->activeChannel();
    auto matches = [&](const MultiChannel::ChildChannel &chan) {
        if (!platformMatches(msg.platform, chan.platform))
        {
            return false;
        }

        return nameView.compare(chan.channel->getName(), Qt::CaseInsensitive) ==
               0;
    };

    if (active && matches(*active))
    {
        return active->channel;
    }

    for (const auto &chan : mc->channels())
    {
        if (matches(chan))
        {
            return chan.channel;
        }
    }

    // This shouldn't happen, we should always find a channel.
    if (active)
    {
        return active->channel;
    }
    return this->underlyingChannel_;
}

std::pair<Channel *, MessageElementFlags> ChannelView::getMultiChannelInfo()
    const
{
    Channel *selectedChannel = this->underlyingChannel_.get();
    MessageElementFlags flags{};
    auto *mc = dynamic_cast<MultiChannel *>(selectedChannel);
    if (!mc)
    {
        // Views like the search popup show copies of a multi-channel's messages
        mc = dynamic_cast<MultiChannel *>(this->sourceChannel_.get());
    }
    if (mc)
    {
        const auto *active = mc->activeChannel();
        if (active)
        {
            selectedChannel = active->channel.get();
        }
        switch (mc->indicatorMode())
        {
            case MultiChannelIndicatorMode::None:
                break;
            case MultiChannelIndicatorMode::PlatformBadgeIfUnselected:
                flags.set(MessageElementFlag::PlatformBadgeIfUnselected);
                break;
            case MultiChannelIndicatorMode::PlatformBadgeAlways:
                flags.set(MessageElementFlag::PlatformBadgeAlways);
                break;
            case MultiChannelIndicatorMode::ChannelName:
                flags.set(MessageElementFlag::ChannelName);
                break;
        }
    }
    return {selectedChannel, flags};
}

bool ChannelView::showScrollbarHighlights() const
{
    return this->channel_->getType() != Channel::Type::TwitchMentions;
}

void ChannelView::refreshScrollbarHighlights()
{
    this->scrollBar_->clearHighlights();
    if (!this->showScrollbarHighlights())
    {
        this->scrollBar_->update();
        return;
    }

    const auto snapshot = this->messages_.getSnapshot();
    for (const auto &layout : snapshot)
    {
        this->scrollBar_->addHighlight(scrollbarHighlightForMessage(
            layout != nullptr ? layout->getMessagePtr() : nullptr,
            this->nukePreviewMessageIds_));
    }

    this->scrollBar_->update();
}

void ChannelView::setChannel(const ChannelPtr &underlyingChannel)
{
    /// Clear connections from the last channel
    this->channelConnections_.clear();

    this->clearMessages();
    this->scrollBar_->clearHighlights();

    /// make copy of channel and expose
    this->channel_ = std::make_unique<Channel>(underlyingChannel->getName(),
                                               underlyingChannel->getType());

    //
    // Proxy channel connections
    // Use a proxy channel to keep filtered messages past the time they are removed from their origin channel
    //

    this->channelConnections_.managedConnect(
        underlyingChannel->messageAppended,
        [this](MessagePtr &message,
               std::optional<MessageFlags> overridingFlags) {
            if (this->shouldIncludeMessage(message))
            {
                if (this->channel_->lastDate_ != QDate::currentDate())
                {
                    // Day change message
                    this->channel_->lastDate_ = QDate::currentDate();
                    auto msg = makeSystemMessage(
                        QLocale().toString(QDate::currentDate(),
                                           QLocale::LongFormat),
                        QTime(0, 0));
                    msg->flags.set(MessageFlag::DoNotLog);
                    this->channel_->addMessage(msg, MessageContext::Original);
                }
                this->channel_->addMessage(message, MessageContext::Repost,
                                           overridingFlags);
                this->messageAddedToChannel(message);
                this->maybeAutoTranslateMessage(message);
            }
        });

    this->channelConnections_.managedConnect(
        underlyingChannel->messagesAddedAtStart,
        [this](std::vector<MessagePtr> &messages) {
            std::vector<MessagePtr> filtered;
            std::copy_if(messages.begin(), messages.end(),
                         std::back_inserter(filtered), [this](const auto &msg) {
                             return this->shouldIncludeMessage(msg);
                         });

            if (!filtered.empty())
            {
                this->channel_->addMessagesAtStart(filtered);
            }
        });

    this->channelConnections_.managedConnect(
        underlyingChannel->messageReplaced,
        [this](auto index, const auto &prev, const auto &replacement) {
            if (this->shouldIncludeMessage(replacement))
            {
                this->channel_->replaceMessage(index, prev, replacement);
            }
        });

    this->channelConnections_.managedConnect(
        underlyingChannel->filledInMessages, [this](const auto &messages) {
            std::vector<MessagePtr> filtered;
            filtered.reserve(messages.size());
            std::copy_if(messages.begin(), messages.end(),
                         std::back_inserter(filtered), [this](const auto &msg) {
                             return this->shouldIncludeMessage(msg);
                         });
            this->channel_->fillInMissingMessages(filtered);
        });

    this->channelConnections_.managedConnect(underlyingChannel->messagesCleared,
                                             [this]() {
                                                 this->clearMessages();
                                             });

    // Copy over messages from the backing channel to the filtered one
    // and the ui.
    auto snapshot = underlyingChannel->getMessageSnapshot();

    size_t nMessagesAdded = 0;
    for (const auto &msg : snapshot)
    {
        if (!this->shouldIncludeMessage(msg))
        {
            continue;
        }

        auto messageLayout = std::make_shared<MessageLayout>(msg);

        if (this->lastMessageHasAlternateBackground_)
        {
            messageLayout->flags.set(MessageLayoutFlag::AlternateBackground);
        }
        this->lastMessageHasAlternateBackground_ =
            !this->lastMessageHasAlternateBackground_;

        if (underlyingChannel->shouldIgnoreHighlights())
        {
            messageLayout->flags.set(MessageLayoutFlag::IgnoreHighlights);
        }

        this->messages_.pushBack(messageLayout);

        this->channel_->addMessage(msg, MessageContext::Repost);

        nMessagesAdded++;
        if (this->showScrollbarHighlights())
        {
            this->scrollBar_->addHighlight(scrollbarHighlightForMessage(
                msg, this->nukePreviewMessageIds_));
        }
    }

    this->scrollBar_->setMaximum(
        static_cast<qreal>(std::min(nMessagesAdded, this->messages_.limit())));

    //
    // Standard channel connections
    //

    // on new message
    this->channelConnections_.managedConnect(
        this->channel_->messageAppended,
        [this](MessagePtr &message,
               std::optional<MessageFlags> overridingFlags) {
            this->messageAppended(message, overridingFlags);
        });

    this->channelConnections_.managedConnect(
        this->channel_->messagesAddedAtStart,
        [this](std::vector<MessagePtr> &messages) {
            this->messageAddedAtStart(messages);
        });

    // on message replaced
    this->channelConnections_.managedConnect(
        this->channel_->messageReplaced,
        [this](size_t index, const MessagePtr &prev,
               const MessagePtr &replacement) {
            this->messageReplaced(index, prev, replacement);
        });

    // on messages filled in
    this->channelConnections_.managedConnect(this->channel_->filledInMessages,
                                             [this](const auto &) {
                                                 this->messagesUpdated();
                                             });

    this->underlyingChannel_ = underlyingChannel;

    this->updateID();

    this->queueLayout();
    if (!this->isVisible() && !this->scrollBar_->isVisible())
    {
        // If we're not visible and the scrollbar is not (yet) visible,
        // we need to make sure that it's at the bottom when this view is laid
        // out later.
        this->scrollBar_->scrollToBottom();
    }
    this->queueUpdate();

    // Notifications
    auto *mc = dynamic_cast<MultiChannel *>(underlyingChannel.get());
    auto handleChan = [this](Channel *chan) {
        auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan);
        if (twitchChannel != nullptr)
        {
            this->channelConnections_.managedConnect(
                twitchChannel->streamStatusChanged, [this]() {
                    this->liveStatusChanged.invoke();
                });
        }
        else if (auto *kickChannel = dynamic_cast<KickChannel *>(chan))
        {
            this->channelConnections_.managedConnect(
                kickChannel->liveStatusChanged, [this] {
                    this->liveStatusChanged.invoke();
                });
        }
        else if (auto *youtubeChannel = dynamic_cast<YouTubeChannel *>(chan))
        {
            this->channelConnections_.managedConnect(
                youtubeChannel->liveStatusChanged, [this] {
                    this->liveStatusChanged.invoke();
                });
        }
    };

    if (mc)
    {
        for (const auto &child : mc->channels())
        {
            handleChan(child.channel.get());
        }
        this->channelConnections_.managedConnect(
            mc->activeChannelChanged, [this] {
                this->liveStatusChanged.invoke();
            });
    }
    else
    {
        handleChan(underlyingChannel.get());
    }
}

void ChannelView::setFilters(const QList<QUuid> &ids)
{
    this->channelFilters_ = std::make_shared<FilterSet>(ids);

    this->updateID();
}

void ChannelView::setMessagePredicate(
    std::function<bool(const MessagePtr &)> predicate)
{
    this->messagePredicate_ = std::move(predicate);

    // replay the underlying channel so already shown messages get refiltered
    if (auto underlying = this->underlyingChannel_)
    {
        this->setChannel(underlying);
    }
}

QList<QUuid> ChannelView::getFilterIds() const
{
    if (!this->channelFilters_)
    {
        return {};
    }

    return this->channelFilters_->filterIds();
}

FilterSetPtr ChannelView::getFilterSet() const
{
    return this->channelFilters_;
}

bool ChannelView::shouldIncludeMessage(const MessagePtr &m) const
{
    if (this->messagePredicate_ && !this->messagePredicate_(m))
    {
        return false;
    }
    if (this->channelFilters_)
    {
        if (getSettings()->excludeUserMessagesFromFilter &&
            getApp()->getAccounts()->twitch.getCurrent()->getUserName().compare(
                m->loginName, Qt::CaseInsensitive) == 0)
        {
            return true;
        }

        return this->channelFilters_->filter(m, this->underlyingChannel_);
    }

    return true;
}

ChannelPtr ChannelView::sourceChannel() const
{
    return this->sourceChannel_;
}

void ChannelView::setSourceChannel(ChannelPtr sourceChannel)
{
    this->sourceChannel_ = std::move(sourceChannel);
}

bool ChannelView::hasSourceChannel() const
{
    return this->sourceChannel_ != nullptr;
}

ChannelPtr ChannelView::effectiveSourceChannel() const
{
    ChannelPtr base = this->underlyingChannel_;
    if (this->sourceChannel_)
    {
        base = this->sourceChannel_;
    }
    auto *mc = dynamic_cast<MultiChannel *>(base.get());
    if (mc && mc->activeChannel())
    {
        base = mc->activeChannel()->channel;
    }
    return base;
}

void ChannelView::messageAppended(MessagePtr &message,
                                  std::optional<MessageFlags> overridingFlags)
{
    auto *messageFlags = &message->flags;
    if (overridingFlags)
    {
        messageFlags = &*overridingFlags;
    }

    auto messageRef = std::make_shared<MessageLayout>(message);

    if (this->lastMessageHasAlternateBackground_)
    {
        messageRef->flags.set(MessageLayoutFlag::AlternateBackground);
    }
    if (this->channel_->shouldIgnoreHighlights())
    {
        messageRef->flags.set(MessageLayoutFlag::IgnoreHighlights);
    }
    this->lastMessageHasAlternateBackground_ =
        !this->lastMessageHasAlternateBackground_;

    if (this->paused())
    {
        this->pauseScrollMaximumOffset_++;
    }
    else
    {
        this->scrollBar_->offsetMaximum(1);
    }

    if (this->messages_.pushBack(messageRef))
    {
        if (this->paused())
        {
            this->pauseScrollMinimumOffset_++;
            this->pauseSelectionOffset_++;
        }
        else
        {
            this->scrollBar_->offsetMinimum(1);
            if (this->showingLatestMessages_ && !this->isVisible())
            {
                this->scrollBar_->scrollToBottom(false);
            }
            this->selection_.shiftMessageIndex(1);
            this->doubleClickSelection_.shiftMessageIndex(1);
        }
    }

    if (!messageFlags->has(MessageFlag::DoNotTriggerNotification))
    {
        if ((messageFlags->has(MessageFlag::Highlighted) &&
             messageFlags->has(MessageFlag::ShowInMentions) &&
             !messageFlags->has(MessageFlag::Subscription) &&
             (getSettings()->highlightMentions ||
              this->channel_->getType() != Channel::Type::TwitchMentions)))
        {
            this->tabHighlightRequested.invoke(
                {.state = HighlightState::Highlighted,
                 .color = message->highlightColor});
        }
        else
        {
            this->tabHighlightRequested.invoke(
                {.state = HighlightState::NewMessage});
        }
    }

    if (this->showScrollbarHighlights())
    {
        this->scrollBar_->addHighlight(scrollbarHighlightForMessage(
            message, this->nukePreviewMessageIds_));
    }

    this->queueLayout();
}

void ChannelView::messageAddedAtStart(std::vector<MessagePtr> &messages)
{
    std::vector<MessageLayoutPtr> messageRefs;
    messageRefs.resize(messages.size());

    /// Create message layouts
    for (size_t i = 0; i < messages.size(); i++)
    {
        auto message = messages.at(i);
        auto layout = std::make_shared<MessageLayout>(message);

        // alternate color
        if (!this->lastMessageHasAlternateBackgroundReverse_)
        {
            layout->flags.set(MessageLayoutFlag::AlternateBackground);
        }
        this->lastMessageHasAlternateBackgroundReverse_ =
            !this->lastMessageHasAlternateBackgroundReverse_;

        messageRefs.at(i) = std::move(layout);
    }

    /// Add the messages at the start
    auto addedMessages = this->messages_.pushFront(messageRefs);
    if (!addedMessages.empty())
    {
        if (this->scrollBar_->isAtBottom())
        {
            this->scrollBar_->scrollToBottom();
        }
        else
        {
            this->scrollBar_->offset(qreal(addedMessages.size()));
        }
        this->scrollBar_->offsetMaximum(qreal(addedMessages.size()));
    }

    if (this->showScrollbarHighlights())
    {
        std::vector<ScrollbarHighlight> highlights;
        highlights.reserve(messages.size());
        for (const auto &message : messages)
        {
            highlights.push_back(scrollbarHighlightForMessage(
                message, this->nukePreviewMessageIds_));
        }

        this->scrollBar_->addHighlightsAtStart(highlights);
    }

    this->queueLayout();
}

void ChannelView::messageReplaced(size_t hint, const MessagePtr &prev,
                                  const MessagePtr &replacement)
{
    auto optItem = this->messages_.find(hint, [&](const auto &it) {
        return it->getMessagePtr() == prev;
    });
    if (!optItem)
    {
        return;
    }
    const auto &[index, oldItem] = *optItem;

    auto newItem = std::make_shared<MessageLayout>(replacement);

    if (oldItem->flags.has(MessageLayoutFlag::AlternateBackground))
    {
        newItem->flags.set(MessageLayoutFlag::AlternateBackground);
    }

    this->scrollBar_->replaceHighlight(
        index, scrollbarHighlightForMessage(replacement,
                                            this->nukePreviewMessageIds_));

    this->messages_.replaceItem(index, newItem);
    this->queueLayout();
}

void ChannelView::messagesUpdated()
{
    auto snapshot = this->channel_->getMessageSnapshot();

    this->messages_.clear();
    this->scrollBar_->clearHighlights();
    this->scrollBar_->resetBounds();
    this->scrollBar_->setMaximum(qreal(snapshot.size()));
    this->scrollBar_->setMinimum(0);
    this->lastMessageHasAlternateBackground_ = false;
    this->lastMessageHasAlternateBackgroundReverse_ = true;

    for (const auto &msg : snapshot)
    {
        auto messageLayout = std::make_shared<MessageLayout>(msg);

        if (this->lastMessageHasAlternateBackground_)
        {
            messageLayout->flags.set(MessageLayoutFlag::AlternateBackground);
        }
        this->lastMessageHasAlternateBackground_ =
            !this->lastMessageHasAlternateBackground_;

        if (this->channel_->shouldIgnoreHighlights())
        {
            messageLayout->flags.set(MessageLayoutFlag::IgnoreHighlights);
        }

        this->messages_.pushBack(messageLayout);
        if (this->showScrollbarHighlights())
        {
            this->scrollBar_->addHighlight(scrollbarHighlightForMessage(
                msg, this->nukePreviewMessageIds_));
        }
    }

    this->queueLayout();
}

void ChannelView::updateLastReadMessage()
{
    if (auto lastMessage = this->messages_.last())
    {
        this->lastReadMessage_ = *lastMessage;
    }

    this->updateScrollbarLastMessageMarker(this->getMessagesSnapshot());
    this->update();
}

void ChannelView::resizeEvent(QResizeEvent * /*event*/)
{
    this->updateScrollWidgetGeometries();

    this->scrollBar_->raise();

    this->queueLayout(/*disableAnimation=*/true);

    this->update();
}

void ChannelView::setSelection(const Selection &newSelection)
{
    if (this->selection_ != newSelection)
    {
        this->selection_ = newSelection;
        this->selectionChanged.invoke();
        this->update();
    }
}

void ChannelView::setSelection(const SelectionItem &start,
                               const SelectionItem &end)
{
    this->setSelection({start, end});
}

MessageElementFlags ChannelView::getFlags() const
{
    auto *app = getApp();

    if (this->overrideFlags_)
    {
        return *this->overrideFlags_;
    }

    MessageElementFlags flags = app->getWindows()->getWordFlags();

    auto *split = this->findParentSplit();

    if (split != nullptr)
    {
        if (split->getModerationMode())
        {
            flags.set(MessageElementFlag::ModeratorTools);
        }
        if (getSettings()->enableRepeatedMessageDetector &&
            (!getSettings()->repeatedMessagesShowOnlyModerationMode ||
             split->getModerationMode()))
        {
            flags.set(MessageElementFlag::RepeatedMessageCounter);
        }
        if (this->underlyingChannel_ ==
                getApp()->getTwitch()->getMentionsChannel() ||
            this->underlyingChannel_ ==
                getApp()->getTwitch()->getLiveChannel() ||
            this->underlyingChannel_ ==
                getApp()->getTwitch()->getAutomodChannel())
        {
            flags.set(MessageElementFlag::ChannelName);
            flags.unset(MessageElementFlag::ChannelPointReward);
        }
    }

    if (this->context_ == Context::UserCard &&
        getSettings()->enableRepeatedMessageDetector &&
        getSettings()->repeatedMessagesShowInUsercards)
    {
        flags.set(MessageElementFlag::RepeatedMessageCounter);
    }

    if (this->sourceChannel_ == getApp()->getTwitch()->getMentionsChannel() ||
        this->sourceChannel_ == getApp()->getTwitch()->getAutomodChannel())
    {
        flags.set(MessageElementFlag::ChannelName);
    }

    if (this->context_ == Context::ReplyThread ||
        getSettings()->hideReplyContext)
    {
        // Don't show inline replies within the ReplyThreadPopup
        // or if they're hidden
        flags.unset(MessageElementFlag::RepliedMessage);
    }

    if (!this->canReplyToMessages())
    {
        flags.unset(MessageElementFlag::ReplyButton);
    }

    return flags;
}

bool ChannelView::scrollToMessage(const MessagePtr &message)
{
    if (!this->mayContainMessage(message))
    {
        return false;
    }

    auto &messagesSnapshot = this->getMessagesSnapshot();
    if (messagesSnapshot.size() == 0)
    {
        return false;
    }

    // TODO: Figure out if we can somehow binary-search here.
    //       Currently, a message only sometimes stores a QDateTime,
    //       but always a QTime (inaccurate on midnight).
    //
    // We're searching from the bottom since it's more likely for a user
    // wanting to go to a message that recently scrolled out of view.
    size_t messageIdx = messagesSnapshot.size() - 1;
    for (; messageIdx < SIZE_MAX; messageIdx--)
    {
        if (messagesSnapshot[messageIdx]->getMessagePtr() == message)
        {
            break;
        }
    }

    if (messageIdx == SIZE_MAX)
    {
        return false;
    }

    this->scrollToMessageLayout(messagesSnapshot[messageIdx].get(), messageIdx);
    if (this->split_)
    {
        getApp()->getWindows()->select(this->split_);
    }
    return true;
}

bool ChannelView::scrollToMessageId(const QString &messageId)
{
    auto &messagesSnapshot = this->getMessagesSnapshot();
    if (messagesSnapshot.size() == 0)
    {
        return false;
    }

    // We're searching from the bottom since it's more likely for a user
    // wanting to go to a message that recently scrolled out of view.
    size_t messageIdx = messagesSnapshot.size() - 1;
    for (; messageIdx < SIZE_MAX; messageIdx--)
    {
        if (messagesSnapshot[messageIdx]->getMessagePtr()->id == messageId)
        {
            break;
        }
    }

    if (messageIdx == SIZE_MAX)
    {
        return false;
    }

    this->scrollToMessageLayout(messagesSnapshot[messageIdx].get(), messageIdx);
    if (this->split_)
    {
        getApp()->getWindows()->select(this->split_);
    }
    return true;
}

void ChannelView::setNukePreviewMessageIds(QSet<QString> messageIds)
{
    if (this->nukePreviewMessageIds_ == messageIds)
    {
        return;
    }

    this->nukePreviewMessageIds_ = std::move(messageIds);
    this->refreshScrollbarHighlights();
    this->queueUpdate();
}

void ChannelView::clearNukePreview()
{
    if (this->nukePreviewMessageIds_.isEmpty())
    {
        return;
    }

    this->nukePreviewMessageIds_.clear();
    this->refreshScrollbarHighlights();
    this->queueUpdate();
}

void ChannelView::scrollToMessageLayout(MessageLayout *layout,
                                        size_t messageIdx)
{
    this->highlightedMessage_ = layout;
    this->highlightAnimation_.setCurrentTime(0);
    this->highlightAnimation_.start(QAbstractAnimation::KeepWhenStopped);

    if (this->showScrollBar_)
    {
        this->getScrollBar().setDesiredValue(this->scrollBar_->getMinimum() +
                                             qreal(messageIdx));
    }
}

void ChannelView::setReplyNavigationTarget(const MessagePtr &target)
{
    if (this->replyNavigationTarget_ == target)
    {
        return;
    }

    const bool returnToLatestMessages =
        target == nullptr && this->replyNavigationTarget_ != nullptr &&
        this->returnToLatestMessagesAfterReplyNavigation_;
    ++this->replyNavigationRevealGeneration_;
    this->replyNavigationTarget_ = target;
    this->revealReplyNavigationTarget_ = target != nullptr;
    this->queueUpdate();

    if (target == nullptr)
    {
        this->returnToLatestMessagesAfterReplyNavigation_ = false;
        if (returnToLatestMessages)
        {
            QTimer::singleShot(0, this, [this] {
                if (this->replyNavigationTarget_ == nullptr)
                {
                    this->scrollBar_->scrollToBottom(
                        getSettings()
                            ->enableSmoothScrollingNewMessages.getValue());
                }
            });
        }
        return;
    }
}

void ChannelView::clearReplyNavigationTarget()
{
    this->setReplyNavigationTarget(nullptr);
}

void ChannelView::updateReplyNavigationScrollState()
{
    if (this->replyNavigationTarget_ == nullptr ||
        this->scrollingToReplyNavigationTarget_)
    {
        return;
    }

    ++this->replyNavigationRevealGeneration_;
    this->revealReplyNavigationTarget_ = false;
    this->returnToLatestMessagesAfterReplyNavigation_ =
        this->scrollBar_->getDesiredValue() >= this->scrollBar_->getBottom();
}

qreal ChannelView::scrollPositionForReplyTarget(
    const std::vector<MessageLayoutPtr> &messages, size_t targetIndex,
    int visibleHeight)
{
    auto remainingHeight = visibleHeight;
    while (targetIndex > 0)
    {
        const auto height = std::max(1, messages[targetIndex]->getHeight());
        if (remainingHeight < height)
        {
            break;
        }
        remainingHeight -= height;
        --targetIndex;
    }

    const auto height = std::max(1, messages[targetIndex]->getHeight());
    const auto fraction = std::clamp(
        1.0 - (static_cast<qreal>(remainingHeight) / height), 0.0, 1.0);
    return this->scrollBar_->getMinimum() + static_cast<qreal>(targetIndex) +
           fraction;
}

void ChannelView::queueReplyNavigationTargetScroll(qreal position)
{
    this->revealReplyNavigationTarget_ = false;
    const auto generation = ++this->replyNavigationRevealGeneration_;
    QTimer::singleShot(0, this, [this, generation, position] {
        if (this->replyNavigationTarget_ == nullptr ||
            generation != this->replyNavigationRevealGeneration_)
        {
            return;
        }
        this->scrollingToReplyNavigationTarget_ = true;
        this->scrollBar_->setDesiredValue(position);
        this->scrollingToReplyNavigationTarget_ = false;
    });
}

void ChannelView::paintEvent(QPaintEvent *event)
{
    //    BenchmarkGuard benchmark("paint");

    QPainter painter(this);

    if (!this->transparentBackground_)
    {
        painter.fillRect(this->rect(), this->messageColors_.channelBackground);
    }

    // Clip painting strictly to the widget's bounds to hide wrapped text when collapsed
    painter.setClipRect(this->rect());

    // draw messages
    this->drawMessages(painter, event->region());

    // draw paused sign
    if (this->paused())
    {
        auto baseSize = 20;
        auto scale = this->scale();
        auto indicatorSize = baseSize * scale;
        auto color = QColor(180, 180, 180, 255);
        auto brush = QBrush(color);

        const auto pausedY = indicatorSize / 4;
        const auto pausedX = 5 * scale;

        QFont font = painter.font();
        font.setPixelSize(indicatorSize);
        painter.setFont(font);

        const QString text = "Paused";
        const QFontMetrics metrics(font);
        const auto textWidth = metrics.horizontalAdvance(text);
        const auto textX = pausedX * 3 + 10 * scale;

        painter.fillRect(QRectF(0, 0, pausedX + textX + textWidth,
                                indicatorSize / 2 + indicatorSize),
                         QBrush(QColor(0, 0, 0, 200), Qt::SolidPattern));

        painter.fillRect(
            QRectF(pausedX, pausedY, indicatorSize / 4, indicatorSize), brush);
        painter.fillRect(
            QRectF(pausedX * 3, pausedY, indicatorSize / 4, indicatorSize),
            brush);

        painter.setPen(color);
        painter.drawText(QRectF(textX, pausedY, textWidth, indicatorSize),
                         Qt::AlignLeft | Qt::AlignVCenter, text);
    }
}

// if overlays is false then it draws the message, if true then it draws things
// such as the grey overlay when a message is disabled
void ChannelView::drawMessages(QPainter &painter, const QRegion &area)
{
    auto &messagesSnapshot = this->getMessagesSnapshot();

    const auto start = size_t(this->scrollBar_->getRelativeCurrentValue());

    if (start >= messagesSnapshot.size())
    {
        this->animationRegion_ = {};
        this->clearMessageCaches();
        return;
    }

    MessageLayout *end = nullptr;

    auto messagePreferences = this->messagePreferences_;
    if (this->overrideSeparateMessages_.has_value())
    {
        messagePreferences.separateMessages = *this->overrideSeparateMessages_;
    }

    bool tintByPlatform = false;
    if (auto *mc = dynamic_cast<MultiChannel *>(this->underlyingChannel_.get()))
    {
        tintByPlatform = mc->tintByPlatform();
    }

    MessagePaintContext ctx = {
        .painter = painter,
        .selection = this->selection_,
        .colorProvider = ColorProvider::instance(),
        .messageColors = this->messageColors_,
        .preferences = messagePreferences,

        .canvasWidth = this->width(),
        .isMentions = this->underlyingChannel_ ==
                      getApp()->getTwitch()->getMentionsChannel(),

        .y = this->verticalOffset_ -
             static_cast<int>(std::round(
                 messagesSnapshot[start]->getHeight() *
                 (fmod(this->scrollBar_->getRelativeCurrentValue(), 1)))),
        .messageIndex = start,
        .isLastReadMessage = false,
        .isCollapsed = this->collapseMessages_,
        .tintByPlatform = tintByPlatform,
    };
    bool showLastMessageIndicator = getSettings()->showLastMessageIndicator;
    bool replyNavigationTargetFound = false;
    std::optional<qreal> replyNavigationTargetScrollPosition;

    QRegion animationRegion;

    for (; ctx.messageIndex < messagesSnapshot.size(); ++ctx.messageIndex)
    {
        MessageLayout *layout = messagesSnapshot[ctx.messageIndex].get();

        // If we have selected a new reply target with reply navigation hotkeys,
        // check whether it needs to be revealed
        if (this->revealReplyNavigationTarget_ &&
            layout->getMessagePtr() == this->replyNavigationTarget_)
        {
            replyNavigationTargetFound = true;
            const auto visibleBottom = this->goToBottom_->isVisible()
                                           ? this->goToBottom_->geometry().top()
                                           : this->height();
            const auto targetHeight = layout->getHeight();

            // Align targets above the view and oversized targets to the top.
            if (ctx.y < 0 || (targetHeight > visibleBottom && ctx.y != 0))
            {
                replyNavigationTargetScrollPosition =
                    this->scrollBar_->getMinimum() +
                    static_cast<qreal>(ctx.messageIndex);
            }
            else if (targetHeight <= visibleBottom &&
                     ctx.y + targetHeight > visibleBottom)
            {
                replyNavigationTargetScrollPosition =
                    this->scrollPositionForReplyTarget(
                        messagesSnapshot, ctx.messageIndex, visibleBottom);
            }
        }

        if (showLastMessageIndicator)
        {
            ctx.isLastReadMessage = this->lastReadMessage_.get() == layout;
        }
        else
        {
            ctx.isLastReadMessage = false;
        }

        if (!layout->hasCache())
        {
            // visible messages are laid out before painting, this only
            // catches paths that paint a freed message without doing so
            this->relayoutMessage(*layout);
        }

        const QRect messageRect{0, ctx.y, layout->getWidth(),
                                layout->getHeight()};
        if (area.intersects(messageRect))
        {
            auto paintResult = layout->paint(ctx);
            const auto &message = layout->getMessagePtr();
            if (message != nullptr &&
                this->nukePreviewMessageIds_.contains(message->id))
            {
                const QRect previewRect{
                    0,
                    ctx.y,
                    layout->getWidth(),
                    layout->getHeight(),
                };
                painter.fillRect(previewRect, QColor(255, 70, 70, 38));
                painter.fillRect(
                    QRect{0, ctx.y, std::max(2, int(3 * this->scale())),
                          layout->getHeight()},
                    QColor(255, 70, 70, 145));
            }
            animationRegion += paintResult.animatedRegion;

            if (this->highlightedMessage_ == layout)
            {
                painter.fillRect(
                    QRect{
                        0,
                        ctx.y,
                        layout->getWidth(),
                        layout->getHeight(),
                    },
                    this->highlightAnimation_.currentValue().value<QColor>());
                if (this->highlightAnimation_.state() ==
                    QVariantAnimation::Stopped)
                {
                    this->highlightedMessage_ = nullptr;
                }
            }

            // Outline the target selected through reply hotkey navigation
            if (layout->getMessagePtr() == this->replyNavigationTarget_)
            {
                const auto penWidth = std::max(1.0, 2.0 * this->scale());
                painter.save();
                painter.setPen(QPen(this->theme->accent, penWidth));
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(QRectF{
                    penWidth / 2,
                    ctx.y + (penWidth / 2),
                    layout->getWidth() - penWidth,
                    layout->getHeight() - penWidth,
                });
                painter.restore();
            }
        }

        ctx.y += layout->getHeight();

        end = layout;
        if (ctx.y > this->height())
        {
            break;
        }
    }

    // Keep animated rectangles outside this paint so a partial update does
    // not freeze emotes that were not redrawn.
    this->animationRegion_ =
        (this->animationRegion_.subtracted(area) + animationRegion)
            .intersected(this->rect());
#ifdef FOURTF
    if (!QRegion(this->rect()).subtracted(area).isEmpty())
    {
        // shows the updated area on partial repaints
        painter.setPen(Qt::red);
        const auto bounds = area.boundingRect();
        painter.drawRect(bounds.x(), bounds.y(), bounds.width() - 1,
                         bounds.height() - 1);
    }
#endif

    if (end == nullptr)
    {
        return;
    }

    // remove messages that are on screen
    // the messages that are left at the end get their caches freed
    for (size_t i = start; i < messagesSnapshot.size(); ++i)
    {
        auto it = this->messagesOnScreen_.find(messagesSnapshot[i]);
        if (it != this->messagesOnScreen_.end())
        {
            this->messagesOnScreen_.erase(it);
        }

        // stop at the last visible message, so messages that scrolled out
        // at the bottom are freed too
        if (messagesSnapshot[i].get() == end)
        {
            break;
        }
    }

    this->clearMessageCaches();

    // add all messages on screen to the map
    for (size_t i = start; i < messagesSnapshot.size(); ++i)
    {
        const std::shared_ptr<MessageLayout> &layout = messagesSnapshot[i];

        this->messagesOnScreen_.insert(layout);

        if (layout.get() == end)
        {
            break;
        }
    }

    // If we have a reply navigation target to reveal, do it after drawing so
    // the scrollbar is not changed while iterating over message layouts
    if (!this->revealReplyNavigationTarget_)
    {
        return;
    }

    this->revealReplyNavigationTarget_ = false;
    if (replyNavigationTargetScrollPosition)
    {
        this->queueReplyNavigationTargetScroll(
            *replyNavigationTargetScrollPosition);
    }
    else if (this->replyNavigationTarget_ != nullptr &&
             !replyNavigationTargetFound)
    {
        // The target is outside the drawn range, so align it to the top
        const auto target = std::ranges::find_if(
            messagesSnapshot, [this](const MessageLayoutPtr &layout) {
                return layout->getMessagePtr() == this->replyNavigationTarget_;
            });
        if (target != messagesSnapshot.end())
        {
            const auto targetIndex = static_cast<qreal>(
                std::distance(messagesSnapshot.begin(), target));
            this->queueReplyNavigationTargetScroll(
                this->scrollBar_->getMinimum() + targetIndex);
        }
    }
}

void ChannelView::wheelEvent(QWheelEvent *event)
{
    if (event->angleDelta().y() == 0)
    {
        // Ignore any scrolls where no vertical scrolling has taken place
        return;
    }

    if (event->modifiers().testFlag(Qt::ControlModifier))
    {
        // Ignore any scrolls where ctrl is held down - it is used for zoom
        event->ignore();
        return;
    }

    if (this->scrollBar_->isVisible())
    {
        float mouseMultiplier = getSettings()->mouseScrollMultiplier;

        // This ensures snapshot won't be indexed out of bounds when scrolling really fast
        qreal desired = std::max<qreal>(0, this->scrollBar_->getDesiredValue());
        qreal delta = event->angleDelta().y() * qreal(1.5) * mouseMultiplier;

        auto &snapshot = this->getMessagesSnapshot();
        int snapshotLength = int(snapshot.size());
        int i = std::min<int>(int(desired - this->scrollBar_->getMinimum()),
                              snapshotLength - 1);

        auto flags = this->getFlags();
        auto [selectedChannel, mcFlags] = this->getMultiChannelInfo();
        flags = flags | mcFlags;

        if (delta > 0)
        {
            qreal scrollFactor = fmod(desired, 1);
            qreal currentScrollLeft = std::max<qreal>(
                0.01, int(scrollFactor * snapshot[i]->getHeight()));

            for (; i >= 0; i--)
            {
                if (delta < currentScrollLeft)
                {
                    desired -= scrollFactor * (delta / currentScrollLeft);
                    break;
                }
                else
                {
                    delta -= currentScrollLeft;
                    desired -= scrollFactor;
                }

                if (i == 0)
                {
                    desired = 0;
                }
                else
                {
                    snapshot[i - 1]->layoutForMeasurement(
                        this->makeLayoutContext(*snapshot[i - 1]->getMessage(),
                                                flags, selectedChannel,
                                                this->getLayoutWidth()));
                    scrollFactor = 1;
                    currentScrollLeft = snapshot[i - 1]->getHeight();
                }
            }
        }
        else
        {
            delta = -delta;
            qreal scrollFactor = 1 - fmod(desired, 1);
            qreal currentScrollLeft = std::max<qreal>(
                0.01, int(scrollFactor * snapshot[i]->getHeight()));

            for (; i < snapshotLength; i++)
            {
                if (delta < currentScrollLeft)
                {
                    desired +=
                        scrollFactor * (qreal(delta) / currentScrollLeft);
                    break;
                }
                else
                {
                    delta -= currentScrollLeft;
                    desired += scrollFactor;
                }

                if (i == snapshotLength - 1)
                {
                    desired = snapshot.size();
                }
                else
                {
                    snapshot[i + 1]->layoutForMeasurement(
                        this->makeLayoutContext(*snapshot[i + 1]->getMessage(),
                                                flags, selectedChannel,
                                                this->getLayoutWidth()));

                    scrollFactor = 1;
                    currentScrollLeft = snapshot[i + 1]->getHeight();
                }
            }
        }

        this->scrollBar_->setDesiredValue(desired, true);
    }
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
void ChannelView::enterEvent(QEnterEvent * /*event*/)
#else
void ChannelView::enterEvent(QEvent * /*event*/)
#endif
{
}

void ChannelView::leaveEvent(QEvent * /*event*/)
{
    this->tooltipWidget_->hide();

    this->unpause(PauseReason::Mouse);
}

void ChannelView::keyPressEvent(QKeyEvent *event)
{
    if (this->handleAutoModReviewKey(event))
    {
        event->accept();
        return;
    }
    BaseWidget::keyPressEvent(event);
}

bool ChannelView::event(QEvent *event)
{
    if (event->type() == QEvent::ShortcutOverride &&
        this->handleAutoModReviewKey(static_cast<QKeyEvent *>(event)))
    {
        event->accept();
        return true;
    }

    if (event->type() == QEvent::Gesture)
    {
        if (const auto *gestureEvent = dynamic_cast<QGestureEvent *>(event))
        {
            return this->gestureEvent(gestureEvent);
        }
    }

    return BaseWidget::event(event);
}

bool ChannelView::gestureEvent(const QGestureEvent *event)
{
    if (QGesture *pan = event->gesture(Qt::PanGesture))
    {
        if (const auto *gesture = dynamic_cast<QPanGesture *>(pan))
        {
            switch (gesture->state())
            {
                case Qt::GestureStarted: {
                    this->isPanning_ = true;
                    // Remove any selections and hide tooltip while panning
                    this->clearSelection();
                    this->tooltipWidget_->hide();
                    if (this->isScrolling_)
                    {
                        this->disableScrolling();
                    }
                }
                break;

                case Qt::GestureUpdated: {
                    if (this->scrollBar_->isVisible())
                    {
                        this->scrollBar_->offset(-gesture->delta().y() * 0.1);
                    }
                }
                break;

                case Qt::GestureFinished:
                case Qt::GestureCanceled:
                default: {
                    this->clearSelection();
                    this->isPanning_ = false;
                }
                break;
            }

            return true;
        }
    }

    return false;
}

void ChannelView::mouseMoveEvent(QMouseEvent *event)
{
    if (this->isPanning_)
    {
        // Don't do any text selection, hovering, etc while panning
        return;
    }

    /// Pause on hover
    if (float pauseTime = getSettings()->pauseOnHoverDuration;
        pauseTime > 0.001F)
    {
        this->pause(PauseReason::Mouse,
                    static_cast<uint32_t>(pauseTime * 1000.F));
    }
    else if (pauseTime < -0.5F)
    {
        this->pause(PauseReason::Mouse);
    }

    std::shared_ptr<MessageLayout> layout;
    QPointF relativePos;
    int messageIndex;

    // no message under cursor
    if (!this->tryGetMessageAt(event->pos(), layout, relativePos, messageIndex))
    {
        this->setCursor(Qt::ArrowCursor);
        this->tooltipWidget_->hide();
        return;
    }

    if (this->isScrolling_)
    {
        this->currentMousePosition_ = event->globalPosition();
    }

    // check for word underneath cursor
    const MessageLayoutElement *hoverLayoutElement =
        layout->getElementAt(relativePos);

    // selecting single characters
    if (this->isLeftMouseDown_)
    {
        auto index = layout->getSelectionIndex(relativePos);
        this->setSelection(this->selection_.start,
                           SelectionItem(messageIndex, index));
    }

    // selecting whole words
    if (this->isDoubleClick_ && hoverLayoutElement)
    {
        auto [wordStart, wordEnd] =
            layout->getWordBounds(hoverLayoutElement, relativePos);
        auto hoveredWord = Selection{SelectionItem(messageIndex, wordStart),
                                     SelectionItem(messageIndex, wordEnd)};
        // combined selection spanning from initially selected word to hoveredWord
        auto selectUnion = this->doubleClickSelection_ | hoveredWord;

        this->setSelection(selectUnion);
    }

    // message under cursor is collapsed
    if (layout->flags.has(MessageLayoutFlag::Collapsed))
    {
        this->setCursor(Qt::PointingHandCursor);
        this->tooltipWidget_->hide();
        return;
    }

    if (hoverLayoutElement == nullptr)
    {
        this->setCursor(Qt::ArrowCursor);
        this->tooltipWidget_->hide();
        return;
    }

    auto *element = &hoverLayoutElement->getCreator();
    bool isLinkValid = hoverLayoutElement->getLink().isValid();
    const auto *emoteElement = dynamic_cast<const EmoteElement *>(element);
    const auto *emoteLinkElement =
        dynamic_cast<const EmoteLinkElement *>(element);
    const auto *layeredEmoteElement =
        dynamic_cast<const LayeredEmoteElement *>(element);
    const auto *scalingImageElement =
        dynamic_cast<const ScalingImageElement *>(element);
    bool isEmoteOrTwitchGif =
        emoteElement != nullptr || emoteLinkElement != nullptr ||
        layeredEmoteElement != nullptr ||
        (scalingImageElement != nullptr &&
         element->getFlags().has(MessageElementFlag::TwitchGif));

    // text flagged by AutoMod explains why it was flagged
    const auto fragmentTooltip =
        hoverLayoutElement->getFragmentTooltip(relativePos);
    if (!fragmentTooltip.isEmpty())
    {
        this->tooltipWidget_->setOne(TooltipEntry{
            .image = nullptr,
            .text = fragmentTooltip,
        });
        this->tooltipWidget_->moveTo(
            event->globalPosition().toPoint() + QPoint(16, 16),
            widgets::BoundsChecking::CursorPosition);
        this->tooltipWidget_->setWordWrap(true);
        this->tooltipWidget_->show();
    }
    else if (element->getTooltip().isEmpty() ||
             (isLinkValid && !isEmoteOrTwitchGif &&
              !getSettings()->linkInfoTooltip))
    {
        this->tooltipWidget_->hide();
    }
    else
    {
        const auto *badgeElement = dynamic_cast<const BadgeElement *>(element);

        if (badgeElement || emoteElement || emoteLinkElement ||
            layeredEmoteElement)
        {
            auto showThumbnailSetting =
                getSettings()->emotesTooltipPreview.getEnum();

            bool showThumbnail =
                showThumbnailSetting == ThumbnailPreviewMode::AlwaysShow ||
                (showThumbnailSetting == ThumbnailPreviewMode::ShowOnShift &&
                 event->modifiers() == Qt::ShiftModifier);

            if (emoteElement || emoteLinkElement)
            {
                const auto emote = emoteElement ? emoteElement->getEmote()
                                                : emoteLinkElement->getEmote();
                auto tooltip = element->getTooltip();
                if (emote->modifierPlacement != EmoteModifierPlacement::None &&
                    !getSettings()->isEmoteModifierEnabled(emote->name.string))
                {
                    tooltip += "<br>Effect disabled";
                }
                auto scale = getSettings()->emoteTooltipScale.getEnum();
                this->tooltipWidget_->setOne(TooltipEntry::scaled(
                    showThumbnail ? emote->images.getImage(3.0) : nullptr,
                    tooltip, getTooltipScale(scale)));
            }
            else if (layeredEmoteElement)
            {
                const auto &layeredEmotes = layeredEmoteElement->getEmotes();
                // Should never be empty but ensure it
                if (!layeredEmotes.empty())
                {
                    std::vector<TooltipEntry> entries;
                    entries.reserve(layeredEmotes.size());

                    const auto &emoteTooltips =
                        layeredEmoteElement->getEmoteTooltips();
                    QStringList modifiers;
                    for (const auto &modifier :
                         layeredEmoteElement->getModifiers())
                    {
                        if (getSettings()->isEmoteModifierEnabled(
                                modifier->name.string))
                        {
                            modifiers.append(
                                modifier->name.string.toHtmlEscaped());
                        }
                    }
                    const auto modifierTooltip =
                        modifiers.isEmpty()
                            ? QString{}
                            : "<br>Modifiers: " + modifiers.join(", ");

                    // Someone performing some tomfoolery could put an emote with tens,
                    // if not hundreds of zero-width emotes on a single emote. If the
                    // tooltip may take up more than three rows, truncate everything else.
                    bool truncating = false;
                    size_t upperLimit = layeredEmotes.size();
                    if (layeredEmotes.size() > TOOLTIP_EMOTE_ENTRIES_LIMIT)
                    {
                        upperLimit = TOOLTIP_EMOTE_ENTRIES_LIMIT - 1;
                        truncating = true;
                    }

                    for (size_t i = 0; i < upperLimit; ++i)
                    {
                        const auto &emote = layeredEmotes[i].ptr;
                        if (i == 0)
                        {
                            // First entry gets a large image and full description
                            auto scale =
                                getSettings()->emoteTooltipScale.getEnum();
                            entries.push_back(TooltipEntry::scaled(
                                showThumbnail ? emote->images.getImage(3.0)
                                              : nullptr,
                                emoteTooltips[i] + modifierTooltip,
                                getTooltipScale(scale)));
                        }
                        else
                        {
                            // Every other entry gets a small image and just the emote name
                            auto scale =
                                getSettings()->emoteTooltipScale.getEnum();
                            entries.push_back(TooltipEntry::scaled(
                                showThumbnail ? emote->images.getImage(1.0)
                                              : nullptr,
                                emote->name.string, getTooltipScale(scale)));
                        }
                    }

                    if (truncating)
                    {
                        entries.push_back({nullptr, "..."});
                    }

                    auto style = layeredEmotes.size() > 2
                                     ? TooltipStyle::Grid
                                     : TooltipStyle::Vertical;
                    this->tooltipWidget_->set(entries, style);
                }
            }
            else if (badgeElement)
            {
                auto scale = getSettings()->emoteTooltipScale.getEnum();
                this->tooltipWidget_->setOne(TooltipEntry::scaled(
                    showThumbnail
                        ? badgeElement->getEmote()->images.getImage(3.0)
                        : nullptr,
                    element->getTooltip(), getTooltipScale(scale)));
            }
        }
        else if (auto *linkElement = dynamic_cast<LinkElement *>(element))
        {
            auto thumbnailSize = getSettings()->thumbnailSize;
            if (linkElement)
            {
                if (linkElement->linkInfo()->isPending())
                {
                    getApp()->getLinkResolver()->resolve(
                        linkElement->linkInfo());
                }
                this->setLinkInfoTooltip(linkElement->linkInfo());
            }
        }
        else
        {
            this->tooltipWidget_->setOne(TooltipEntry{
                .image = nullptr,
                .text = element->getTooltip(),
            });
        }

        this->tooltipWidget_->moveTo(
            event->globalPosition().toPoint() + QPoint(16, 16),
            widgets::BoundsChecking::CursorPosition);
        this->tooltipWidget_->setWordWrap(isLinkValid);
        this->tooltipWidget_->show();
    }

    // check if word has a link
    if (isLinkValid)
    {
        this->setCursor(Qt::PointingHandCursor);
    }
    else
    {
        this->setCursor(Qt::ArrowCursor);
    }
}

void ChannelView::mousePressEvent(QMouseEvent *event)
{
    this->mouseDown.invoke(event);

    std::shared_ptr<MessageLayout> layout;
    QPointF relativePos;
    int messageIndex;

    if (!this->tryGetMessageAt(event->pos(), layout, relativePos, messageIndex))
    {
        this->setCursor(Qt::ArrowCursor);
        auto &messagesSnapshot = this->getMessagesSnapshot();
        if (messagesSnapshot.size() == 0)
        {
            return;
        }

        // Start selection at the last message at its last index
        if (event->button() == Qt::LeftButton)
        {
            auto lastMessageIndex = messagesSnapshot.size() - 1;
            auto lastMessage = messagesSnapshot[lastMessageIndex];
            auto lastCharacterIndex = lastMessage->getLastCharacterIndex();

            SelectionItem selectionItem(lastMessageIndex, lastCharacterIndex);
            this->setSelection(selectionItem, selectionItem);
        }
        return;
    }

    // clicking a review in /automod selects it. Pressing one of its action
    // links doesn't, selecting expands the review and would move the link
    // away before the click is released.
    if (event->button() == Qt::LeftButton && this->isAutoModReviewChannel() &&
        layout->getMessage()->autoModReview)
    {
        const auto *pressed = layout->getElementAt(relativePos);
        const bool pressedAction =
            pressed != nullptr &&
            isAutoModReviewActionLink(pressed->getLink().type) &&
            !getSettings()->linksDoubleClickOnly;
        if (!pressedAction)
        {
            this->setAutoModReviewSelectedKey(
                layout->getMessage()->autoModReview->key);
        }
    }

    // check if message is collapsed
    switch (event->button())
    {
        case Qt::LeftButton: {
            if (this->isScrolling_)
            {
                this->disableScrolling();
            }

            this->lastLeftPressPosition_ = event->globalPosition();
            this->isLeftMouseDown_ = true;

            if (layout->flags.has(MessageLayoutFlag::Collapsed))
            {
                return;
            }

            if (getSettings()->linksDoubleClickOnly.getValue())
            {
                this->pause(PauseReason::DoubleClick, 200);
            }

            int index = layout->getSelectionIndex(relativePos);
            auto selectionItem = SelectionItem(messageIndex, index);
            this->setSelection(selectionItem, selectionItem);
        }
        break;

        case Qt::RightButton: {
            if (this->isScrolling_)
            {
                this->disableScrolling();
            }

            this->lastRightPressPosition_ = event->globalPosition();
            this->isRightMouseDown_ = true;
        }
        break;

        case Qt::MiddleButton: {
            const MessageLayoutElement *hoverLayoutElement =
                layout->getElementAt(relativePos);

            if (hoverLayoutElement != nullptr &&
                hoverLayoutElement->getLink().isUrl() &&
                this->isScrolling_ == false)
            {
                break;
            }
            else
            {
                if (this->isScrolling_)
                {
                    this->disableScrolling();
                }
                else if (hoverLayoutElement != nullptr &&
                         hoverLayoutElement->getFlags().hasAny(
                             {MessageElementFlag::Username,
                              MessageElementFlag::Mention}))
                {
                    break;
                }
                else if (this->scrollBar_->isVisible())
                {
                    this->enableScrolling(event->globalPosition());
                }
            }
        }
        break;

        default:;
    }

    this->update();
}

void ChannelView::mouseReleaseEvent(QMouseEvent *event)
{
    // find message
    this->queueLayout();

    std::shared_ptr<MessageLayout> layout;
    QPointF relativePos;
    int messageIndex;

    bool foundElement =
        this->tryGetMessageAt(event->pos(), layout, relativePos, messageIndex);

    // check if mouse was pressed
    if (event->button() == Qt::LeftButton)
    {
        if (this->isDoubleClick_)
        {
            this->isDoubleClick_ = false;

            if (!this->selection_.isEmpty())
            {
                copyToSelection(this->getSelectedText());
            }

            // Was actually not a wanted triple-click
            if (std::abs(distanceBetweenPoints(this->lastDoubleClickPosition_,
                                               event->globalPosition())) > 10.F)
            {
                this->clickTimer_.stop();
                return;
            }
        }
        else if (this->isLeftMouseDown_)
        {
            this->isLeftMouseDown_ = false;

            if (!this->selection_.isEmpty())
            {
                copyToSelection(this->getSelectedText());
            }

            if (std::abs(distanceBetweenPoints(this->lastLeftPressPosition_,
                                               event->globalPosition())) > 15.F)
            {
                return;
            }

            // Triple-clicking a message selects the whole message
            if (foundElement && this->clickTimer_.isActive() &&
                (std::abs(distanceBetweenPoints(this->lastDoubleClickPosition_,
                                                event->globalPosition())) <
                 10.F))
            {
                this->selectWholeMessage(layout.get(), messageIndex);
                if (!this->selection_.isEmpty())
                {
                    copyToSelection(this->getSelectedText());
                }
                return;
            }
        }
        else
        {
            return;
        }
    }
    else if (event->button() == Qt::RightButton)
    {
        if (this->isRightMouseDown_)
        {
            this->isRightMouseDown_ = false;

            if (std::abs(distanceBetweenPoints(this->lastRightPressPosition_,
                                               event->globalPosition())) > 15.F)
            {
                return;
            }
        }
        else
        {
            return;
        }
    }
    else if (event->button() == Qt::MiddleButton)
    {
        if (this->isScrolling_ && this->scrollBar_->isVisible())
        {
            if (event->globalPosition() == this->lastMiddlePressPosition_)
            {
                this->enableScrolling(event->globalPosition());
            }
            else
            {
                this->disableScrolling();
            }

            return;
        }

        if (foundElement)
        {
            const MessageLayoutElement *hoverLayoutElement =
                layout->getElementAt(relativePos);

            if (hoverLayoutElement == nullptr)
            {
                return;
            }
            if (hoverLayoutElement->getFlags().hasAny(
                    {MessageElementFlag::Username,
                     MessageElementFlag::Mention}))
            {
                const auto userName = hoverLayoutElement->getLink().value;
                const auto type = this->effectiveSourceChannel()->getType();
                switch (type)
                {
                    case Channel::Type::TwitchWhispers:
                    case Channel::Type::TwitchLive:
                        QDesktopServices::openUrl(
                            QUrl(u"https://www.twitch.tv/" % userName));
                        break;
                    case Channel::Type::TwitchMentions:
                        openTwitchUsercard(layout->getMessage()->channelName,
                                           userName);
                        break;
                    default: {
                        auto source = this->inferChannel(*layout->getMessage());
                        MessagePlatform platform = MessagePlatform::AnyOrTwitch;
                        QString channelId;
                        if (dynamic_cast<YouTubeChannel *>(source.get()))
                        {
                            platform = MessagePlatform::YouTube;
                            channelId = YouTubeChannel::channelIdForDisplayName(
                                source, userName);
                        }
                        else if (dynamic_cast<KickChannel *>(source.get()))
                        {
                            platform = MessagePlatform::Kick;
                        }
                        UserInfoPopup::openUserChannelAction(
                            userName, platform, source->getName(), channelId);
                        break;
                    }
                }

                return;
            }
            if (hoverLayoutElement->getLink().isUrl() == false)
            {
                return;
            }
        }
    }
    else
    {
        // not left or right button
        return;
    }

    // no message found
    if (!foundElement)
    {
        // No message at clicked position
        return;
    }

    // message under cursor is collapsed
    if (layout->flags.has(MessageLayoutFlag::Collapsed))
    {
        layout->flags.set(MessageLayoutFlag::Expanded);
        layout->flags.set(MessageLayoutFlag::RequiresLayout);

        this->queueLayout();
        return;
    }

    const MessageLayoutElement *hoverLayoutElement =
        layout->getElementAt(relativePos);

    // handle the click
    this->handleMouseClick(event, hoverLayoutElement, layout);

    this->update();
}

void ChannelView::handleMouseClick(QMouseEvent *event,
                                   const MessageLayoutElement *hoveredElement,
                                   MessageLayoutPtr layout)
{
    switch (event->button())
    {
        case Qt::LeftButton: {
            if (hoveredElement == nullptr)
            {
                return;
            }

            this->elementClicked.invoke(hoveredElement, event->modifiers());

            const auto &link = hoveredElement->getLink();
            if (!getSettings()->linksDoubleClickOnly)
            {
                this->handleLinkClick(event, link, layout.get());
            }

            // Invoke to signal from EmotePopup.
            if (link.type == Link::InsertText)
            {
                this->linkClicked.invoke(link, event->modifiers());

                if (this->context_ == Context::None)
                {
                    auto *split = dynamic_cast<Split *>(this->parentWidget());
                    if (split)
                    {
                        split->insertTextToInput(link.value);
                    }
                }
            }
        }
        break;
        case Qt::RightButton: {
            // insert user mention to input, only in default context
            if ((this->context_ == Context::None) &&
                (hoveredElement != nullptr))
            {
                auto *split = dynamic_cast<Split *>(this->parentWidget());
                auto insertText = [=](QString text) {
                    if (split)
                    {
                        split->insertTextToInput(text);
                    }
                };
                const auto &link = hoveredElement->getLink();

                if (link.type == Link::UserInfo)
                {
                    // This is terrible because it FPs on messages where the
                    // user mentions themselves
                    bool canReply =
                        QString::compare(link.value,
                                         layout->getMessage()->loginName,
                                         Qt::CaseInsensitive) == 0;
                    UsernameRightClickBehavior action =
                        UsernameRightClickBehavior::Mention;
                    if (canReply)
                    {
                        Qt::KeyboardModifier userSpecifiedModifier =
                            getSettings()->usernameRightClickModifier;

                        if (userSpecifiedModifier ==
                            Qt::KeyboardModifier::NoModifier)
                        {
                            qCWarning(chatterinoCommon)
                                << "sanity check failed: "
                                   "invalid settings detected "
                                   "Settings::usernameRightClickModifier is "
                                   "NoModifier, which should never happen";
                            return;
                        }

                        Qt::KeyboardModifiers modifiers{userSpecifiedModifier};
                        auto isModifierHeld = event->modifiers() == modifiers;

                        if (isModifierHeld)
                        {
                            action = getSettings()
                                         ->usernameRightClickModifierBehavior;
                        }
                        else
                        {
                            action = getSettings()->usernameRightClickBehavior;
                        }
                    }
                    switch (action)
                    {
                        case UsernameRightClickBehavior::Mention: {
                            if (split == nullptr)
                            {
                                return;
                            }

                            if (link.value.startsWith("id:"))
                            {
                                return;
                            }

                            // Insert @username into split input
                            const bool commaMention =
                                getSettings()->mentionUsersWithComma;
                            const bool isFirstWord =
                                split->getInput().isEditFirstWord();
                            auto userMention = formatUserMention(
                                link.value, isFirstWord, commaMention);
                            insertText("@" + userMention + " ");
                        }
                        break;

                        case UsernameRightClickBehavior::Reply: {
                            // Start a new reply if matching user's settings
                            this->setInputReply(layout->getMessagePtr());
                        }
                        break;

                        case UsernameRightClickBehavior::Ignore:
                            break;

                        default: {
                            qCWarning(chatterinoCommon)
                                << "unhandled or corrupted "
                                   "UsernameRightClickBehavior value in "
                                   "ChannelView::handleMouseClick:"
                                << action;
                        }
                        break;  // unreachable
                    }

                    return;
                }

                if (link.type == Link::UserWhisper)
                {
                    insertText("/w " + link.value + " ");
                    return;
                }
            }

            this->addContextMenuItems(hoveredElement, layout, event);
        }
        break;
        case Qt::MiddleButton: {
            if (hoveredElement == nullptr)
            {
                return;
            }

            const auto &link = hoveredElement->getLink();
            if (!getSettings()->linksDoubleClickOnly)
            {
                this->handleLinkClick(event, link, layout.get());
            }
        }
        break;
        default:;
    }
}

void ChannelView::addContextMenuItems(
    const MessageLayoutElement *hoveredElement, MessageLayoutPtr layout,
    QMouseEvent *event)
{
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    // Add image options if the element clicked contains an image (e.g. a badge or an emote)
    const auto *twitchChannel =
        dynamic_cast<TwitchChannel *>(this->underlyingChannel().get());
    addImageContextMenuItems(menu, hoveredElement, twitchChannel);

    // Add link options if the element clicked contains a link
    addLinkContextMenuItems(menu, hoveredElement);

    // Add message options
    this->addMessageContextMenuItems(menu, layout);

    // Add Twitch-specific link options if the element clicked contains a link detected as a Twitch username
    this->addTwitchLinkContextMenuItems(menu, hoveredElement);

    // Add hidden options (e.g. copy message ID) if the user held down Shift
    addHiddenContextMenuItems(menu, hoveredElement, layout, event);

    // Add executable command options
    this->addCommandExecutionContextMenuItems(menu, hoveredElement, layout);

    this->messageMenuCreated.invoke(menu, hoveredElement);

    menu->addSeparator();

    getApp()->getWindows()->channelViewContextMenuRequested.invoke(
        *this, *layout, hoveredElement, *menu);

    menu->popup(QCursor::pos());
    menu->raise();
}

void ChannelView::addMessageContextMenuItems(QMenu *menu,
                                             const MessageLayoutPtr &layout)
{
    // Copy actions
    if (!this->selection_.isEmpty())
    {
        menu->addAction("&Copy selection", [this] {
            crossPlatformCopy(this->getSelectedText());
        });
    }

    // build the text now, the message may have left the screen and freed its
    // elements by the time an action is picked
    QString messageCopyString;
    layout->addSelectionText(messageCopyString, 0, INT_MAX,
                             CopyMode::OnlyTextAndEmotes);
    menu->addAction("Copy &message",
                    [copyString = std::move(messageCopyString)] {
                        crossPlatformCopy(copyString);
                    });

    QString fullMessageCopyString;
    layout->addSelectionText(fullMessageCopyString, 0, INT_MAX,
                             CopyMode::EverythingButReplies);
    menu->addAction("Copy &full message",
                    [copyString = std::move(fullMessageCopyString)] {
                        crossPlatformCopy(copyString);
                    });

    auto contextMessage = layout->getMessagePtr();
    if (contextMessage->translatedFrom != nullptr)
    {
        menu->addAction("Show &original", [this, contextMessage] {
            auto channel = this->underlyingChannel_;
            if (channel != nullptr)
            {
                channel->replaceMessage(contextMessage,
                                        contextMessage->translatedFrom);
            }
        });
    }
    else
    {
        if (getSettings()->showTranslateMessageContextAction)
        {
            auto *translateAction =
                menu->addAction("&Translate message", [this, contextMessage] {
                    this->translateMessage(contextMessage);
                });
            translateAction->setEnabled(
                !messageTextForTranslation(contextMessage).isEmpty());
        }
    }

    // Only display reply option where it makes sense
    if (this->canReplyToMessages())
    {
        const auto &messagePtr = layout->getMessagePtr();
        switch (messagePtr->isReplyable())
        {
            case Message::ReplyStatus::Replyable: {
                menu->addAction("&Reply to message", [this, &messagePtr] {
                    this->setInputReply(messagePtr);
                });
                break;
            }

            case Message::ReplyStatus::NotReplyable: {
                const auto &replyAction =
                    menu->addAction("&Reply to message", [this, &messagePtr] {
                        this->setInputReply(messagePtr);
                    });
                replyAction->setEnabled(false);
                break;
            }

            case Message::ReplyStatus::ReplyableWithThread: {
                menu->addAction("&Reply to message", [this, &messagePtr] {
                    this->setInputReply(messagePtr);
                });
                menu->addAction(
                    "Reply to &original thread", [this, &messagePtr] {
                        this->setInputReply(messagePtr->replyThread->root());
                    });
                break;
            }

            case Message::ReplyStatus::NotReplyableWithThread: {
                const auto &replyAction =
                    menu->addAction("&Reply to message", [this, &messagePtr] {
                        this->setInputReply(messagePtr);
                    });
                replyAction->setEnabled(false);

                menu->addAction(
                    "Reply to &original thread", [this, &messagePtr] {
                        this->setInputReply(messagePtr->replyThread->root());
                    });
                break;
            }

            case Message::ReplyStatus::NotReplyableDueToThread: {
                const auto &replyAction =
                    menu->addAction("&Reply to message", [this, &messagePtr] {
                        this->setInputReply(messagePtr);
                    });
                replyAction->setEnabled(false);

                const auto &replyThreadAction = menu->addAction(
                    "Reply to &original thread", [this, &messagePtr] {
                        this->setInputReply(messagePtr->replyThread->root());
                    });

                replyThreadAction->setEnabled(false);
                break;
            }
        }

        if (const auto threadMessagePtr = layout->getMessagePtr();
            threadMessagePtr->replyThread != nullptr)
        {
            menu->addAction("View &thread", [this, threadMessagePtr] {
                this->showReplyThreadPopup(threadMessagePtr);
            });
        }
    }

    auto chan = this->inferChannel(*layout->getMessage());

    // Pin / Unpin action (outside Moderate submenu)
    if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get()))
    {
        if (!layout->getMessage()->id.isEmpty() &&
            twitchChannel->hasModRights() &&
            !getSettings()->movePinToModerateMenu)
        {
            auto id = layout->getMessage()->id;
            auto pinnedMessage = twitchChannel->accessPinnedMessage();
            if (pinnedMessage->has_value() && (*pinnedMessage)->messageId == id)
            {
                menu->addAction("&Unpin message", [twitchChannel] {
                    twitchChannel->unpinMessage();
                });
            }
            else
            {
                menu->addAction("&Pin message", [twitchChannel, id] {
                    twitchChannel->pinMessage(
                        id, getSettings()->defaultPinDuration);
                });
            }
        }
    }

    // Add search action when text is selected and search feature is enabled
    if (!this->selection_.isEmpty() && getSettings()->searchEnabled.getValue())
    {
        QString searchURL = getSettings()->searchEngineUrl.getValue();
        QString searchName = getSettings()->searchEngineName.getValue();

        if (!searchURL.isEmpty())
        {
            QString actionText =
                searchName.isEmpty() ? "&Search" : "&Search with " + searchName;

            if (getSettings()->searchIncognito && supportsIncognitoLinks())
            {
                actionText += " in private mode";
            }

            menu->addAction(actionText, [this, searchURL] {
                QString query = this->getSelectedText().trimmed();
                QString encodedQuery = QUrl::toPercentEncoding(query);
                QString url = searchURL + encodedQuery;

                if (getSettings()->searchIncognito && supportsIncognitoLinks())
                {
                    openLinkIncognito(url);
                }
                else
                {
                    QDesktopServices::openUrl(QUrl(url));
                }
            });
        }
    }

    if (!layout->getMessage()->id.isEmpty() && chan->hasModRights())
    {
        menu->addSeparator();
        auto *moderateAction = menu->addAction("Mo&derate");
        auto *moderateMenu = new QMenu(menu);
        moderateAction->setMenu(moderateMenu);

        auto id = layout->getMessage()->id;

        if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get()))
        {
            if (twitchChannel->hasModRights() &&
                getSettings()->movePinToModerateMenu)
            {
                auto pinnedMessage = twitchChannel->accessPinnedMessage();
                if (pinnedMessage->has_value() &&
                    (*pinnedMessage)->messageId == id)
                {
                    moderateMenu->addAction("&Unpin message", [twitchChannel] {
                        twitchChannel->unpinMessage();
                    });
                }
                else
                {
                    moderateMenu->addAction(
                        "&Pin message", [twitchChannel, id] {
                            twitchChannel->pinMessage(
                                id, getSettings()->defaultPinDuration);
                        });
                }
            }
        }

        moderateMenu->addAction(
            "&Delete message", [chan, id = layout->getMessage()->id] {
                auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get());
                if (twitchChannel)
                {
                    twitchChannel->deleteMessagesAs(
                        id, getApp()->getAccounts()->twitch.getCurrent().get());
                }
                else if (auto *kc = dynamic_cast<KickChannel *>(chan.get()))
                {
                    kc->deleteMessage(id);
                }
            });
    }

    bool isSearch = this->context_ == Context::Search;
    bool isReplyOrUserCard = (this->context_ == Context::ReplyThread ||
                              this->context_ == Context::UserCard) &&
                             this->split_ != nullptr;
    bool isMentions =
        this->channel()->getType() == Channel::Type::TwitchMentions;
    bool isAutomod = this->channel()->getType() == Channel::Type::TwitchAutomod;
    if (isSearch || isMentions || isReplyOrUserCard || isAutomod)
    {
        const auto &messagePtr = layout->getMessagePtr();
        menu->addAction("&Go to message", [this, &messagePtr, isSearch,
                                           isMentions, isReplyOrUserCard,
                                           isAutomod] {
            if (isSearch)
            {
                if (const auto &search =
                        dynamic_cast<SearchPopup *>(this->parentWidget()))
                {
                    search->goToMessage(messagePtr);
                }
            }
            else if (isMentions || isAutomod)
            {
                getApp()->getWindows()->scrollToMessage(messagePtr);
            }
            else if (isReplyOrUserCard)
            {
                // If the thread is in the mentions or automod channel,
                // we need to find the original split.
                const auto type = this->split_->getChannel()->getType();
                if (type == Channel::Type::TwitchMentions ||
                    type == Channel::Type::TwitchAutomod)
                {
                    getApp()->getWindows()->scrollToMessage(messagePtr);
                }
                else
                {
                    this->split_->getChannelView().scrollToMessage(messagePtr);
                }
            }
        });
    }

    const auto msg = layout->getMessage();
    if (!msg->channelName.isEmpty())
    {
        menu->addAction("Open in &logs",
                        [messageID = msg->id, channelName = msg->channelName,
                         dateTime = QDateTime(msg->timestamp).toUTC()] {
                            QString logsDate = dateTime.toString("yyyy-MM-dd");
                            QString logsJumpHash =
                                messageID.isEmpty()
                                    ? dateTime.toString("yyyy-MM-ddTHH:mm:ssZ")
                                    : messageID;

                            QDesktopServices::openUrl(QUrl(
                                u"https://lurkology.com/logs?c=" % channelName %
                                u"&d=" % logsDate % u"#" % logsJumpHash));
                        });
    }
}

void ChannelView::translateMessage(const MessagePtr &message)
{
    translateMessageForChannel(this->underlyingChannel_, message, this, true,
                               false);
}

void ChannelView::maybeAutoTranslateMessage(const MessagePtr &message)
{
    if (this->context_ != Context::None || this->split_ == nullptr)
    {
        return;
    }

    auto channel = this->inferChannel(*message, InferChannel::UnderlyingOnly);
    if (!isAutoTranslatableChannel(channel) ||
        !getSettings()->isAutoTranslateChannel(channel->getName()) ||
        !isAutoTranslatableMessage(message))
    {
        return;
    }

    const auto channelKey = autoTranslationChannelKey(channel);
    auto &inFlightByChannel = autoTranslationInFlightByChannel();
    if (inFlightByChannel.value(channelKey) >=
        MAX_AUTO_TRANSLATIONS_IN_FLIGHT_PER_CHANNEL)
    {
        return;
    }

    const auto requestKey = autoTranslationRequestKey(channel, message);
    auto &inFlightRequests = autoTranslationInFlightRequests();
    if (inFlightRequests.contains(requestKey))
    {
        return;
    }

    inFlightRequests.insert(requestKey);
    inFlightByChannel.insert(channelKey,
                             inFlightByChannel.value(channelKey) + 1);

    translateMessageForChannel(
        channel, message, nullptr, false, true, [channelKey, requestKey] {
            auto &requests = autoTranslationInFlightRequests();
            requests.remove(requestKey);

            auto &counts = autoTranslationInFlightByChannel();
            const auto remaining = counts.value(channelKey) - 1;
            if (remaining <= 0)
            {
                counts.remove(channelKey);
                return;
            }

            counts.insert(channelKey, remaining);
        });
}

void ChannelView::addTwitchLinkContextMenuItems(
    QMenu *menu, const MessageLayoutElement *hoveredElement)
{
    if (hoveredElement == nullptr)
    {
        return;
    }

    const auto &link = hoveredElement->getLink();

    if (link.type != Link::Url)
    {
        return;
    }

    static QRegularExpression twitchChannelRegex(
        R"(^(?:https?:\/\/)?(?:www\.|go\.)?twitch\.tv\/(?:popout\/)?(?<username>[a-z0-9_]{3,}))",
        QRegularExpression::CaseInsensitiveOption);
    static QSet<QString> ignoredUsernames{
        "directory",      //
        "downloads",      //
        "drops",          //
        "friends",        //
        "inventory",      //
        "jobs",           //
        "login",          //
        "messages",       //
        "payments",       //
        "profile",        //
        "security",       //
        "settings",       //
        "signup",         //
        "subscriptions",  //
        "turbo",          //
        "videos",         //
        "wallet",         //
    };

    auto twitchMatch = twitchChannelRegex.match(link.value);
    auto twitchUsername = twitchMatch.captured("username");
    if (!twitchUsername.isEmpty() && !ignoredUsernames.contains(twitchUsername))
    {
        menu->addSeparator();
        menu->addAction("&Open in new split", [twitchUsername, this] {
            this->openChannelIn.invoke(twitchUsername,
                                       FromTwitchLinkOpenChannelIn::Split);
        });
        menu->addAction("Open in new &tab", [twitchUsername, this] {
            this->openChannelIn.invoke(twitchUsername,
                                       FromTwitchLinkOpenChannelIn::Tab);
        });

        menu->addSeparator();
        menu->addAction("Open player in &browser", [twitchUsername, this] {
            this->openChannelIn.invoke(
                twitchUsername, FromTwitchLinkOpenChannelIn::BrowserPlayer);
        });
        menu->addAction("Open in &streamlink", [twitchUsername, this] {
            this->openChannelIn.invoke(twitchUsername,
                                       FromTwitchLinkOpenChannelIn::Streamlink);
        });

        if (!getSettings()->customURIScheme.getValue().isEmpty())
        {
            menu->addAction("Open in custom &player", [twitchUsername, this] {
                this->openChannelIn.invoke(
                    twitchUsername, FromTwitchLinkOpenChannelIn::CustomPlayer);
            });
        }
    }
}

void ChannelView::addCommandExecutionContextMenuItems(
    QMenu *menu, const MessageLayoutElement *hoveredElement,
    const MessageLayoutPtr &layout)
{
    /* Get commands to be displayed in context menu;
     * only those that had the showInMsgContextMenu check box marked in the Commands page */
    std::vector<Command> cmds;
    for (const auto &cmd : getApp()->getCommands()->items)
    {
        if (cmd.showInMsgContextMenu)
        {
            cmds.push_back(cmd);
        }
    }

    if (cmds.empty())
    {
        return;
    }

    menu->addSeparator();
    auto *executeAction = menu->addAction("&Execute command");
    auto *cmdMenu = new QMenu(menu);
    executeAction->setMenu(cmdMenu);

    QString elementCopyText;
    if (hoveredElement != nullptr)
    {
        hoveredElement->addCopyTextToString(elementCopyText);
        elementCopyText = elementCopyText.trimmed();
    }

    for (auto &cmd : cmds)
    {
        QString inputText = this->selection_.isEmpty()
                                ? layout->getMessage()->messageText
                                : this->getSelectedText();

        inputText.push_front(cmd.name + " ");

        cmdMenu->addAction(cmd.name, [this, layout, cmd, inputText,
                                      elementCopyText] {
            /* Search popups and user message history's underlyingChannels aren't of type TwitchChannel, but
             * we would still like to execute commands from them. Use their source channel instead if applicable. */
            ChannelPtr channel = this->inferChannel(*layout->getMessage());
            auto *split = dynamic_cast<Split *>(this->parentWidget());
            QString userText;
            if (split)
            {
                userText = split->getInput().getInputText();
            }

            // Execute command through right-clicking a message -> Execute command
            QString value = getApp()->getCommands()->execCustomCommand(
                inputText.split(' '), cmd, true, channel, layout->getMessage(),
                {
                    {"input.text", userText},
                    {"element.copytext", elementCopyText},
                });

            value = getApp()->getCommands()->execCommand(value, channel, false);

            channel->sendMessage(value);
        });
    }
}

void ChannelView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
    {
        return;
    }

    std::shared_ptr<MessageLayout> layout;
    QPointF relativePos;
    int messageIndex;

    if (!this->tryGetMessageAt(event->pos(), layout, relativePos, messageIndex))
    {
        return;
    }

    this->isDoubleClick_ = true;
    this->lastDoubleClickPosition_ = event->globalPosition();
    this->clickTimer_.start();

    // message under cursor is collapsed
    if (layout->flags.has(MessageLayoutFlag::Collapsed))
    {
        return;
    }

    const MessageLayoutElement *hoverLayoutElement =
        layout->getElementAt(relativePos);

    if (hoverLayoutElement == nullptr)
    {
        // XXX: this is duplicate work
        auto idx = layout->getSelectionIndex(relativePos);
        SelectionItem item(messageIndex, idx);
        this->doubleClickSelection_ = {item, item};
        return;
    }

    auto [wordStart, wordEnd] =
        layout->getWordBounds(hoverLayoutElement, relativePos);

    this->doubleClickSelection_ = {SelectionItem(messageIndex, wordStart),
                                   SelectionItem(messageIndex, wordEnd)};
    this->setSelection(this->doubleClickSelection_);

    if (getSettings()->linksDoubleClickOnly)
    {
        const auto &link = hoverLayoutElement->getLink();
        this->handleLinkClick(event, link, layout.get());
    }
}

void ChannelView::hideEvent(QHideEvent * /*event*/)
{
    this->clearMessageCaches();
    // showEvent lays the visible messages out again
    this->layoutQueued_ = true;
}

void ChannelView::clearMessageCaches()
{
    for (const auto &layout : this->messagesOnScreen_)
    {
        layout->deleteCache();
    }

    this->messagesOnScreen_.clear();
}

void ChannelView::relayoutMessage(MessageLayout &layout)
{
    auto [selectedChannel, mcFlags] = this->getMultiChannelInfo();
    layout.layout(this->makeLayoutContext(
                      *layout.getMessage(), this->getFlags() | mcFlags,
                      selectedChannel, this->getLayoutWidth()),
                  false);
}

void ChannelView::showUserInfoPopup(const QString &userName,
                                    MessagePlatform platform,
                                    const QString &alternativePopoutChannel)
{
    if (!this->split_)
    {
        qCWarning(chatterinoCommon)
            << "Tried to show user info for" << userName
            << "but the channel view doesn't belong to a split.";
        return;
    }

    auto *userPopup =
        new UserInfoPopup(getSettings()->autoCloseUserPopup, this->split_);

    auto openingChannel = this->effectiveSourceChannel();
    ChannelPtr contextChannel;
    if (platform == MessagePlatform::YouTube)
    {
        userPopup->setYouTubeContext();
        contextChannel = getApp()->getYouTubeChatServer()->findByName(
            alternativePopoutChannel);
        if (!contextChannel)
        {
            contextChannel = Channel::getEmpty();
        }
    }
    else if (openingChannel && platform == MessagePlatform::Kick)
    {
        contextChannel =
            getApp()->getKickChatServer()->findBySlug(alternativePopoutChannel);
        if (!contextChannel)
        {
            contextChannel = Channel::getEmpty();
        }
    }
    else
    {
        contextChannel =
            getApp()->getTwitch()->getChannelOrEmpty(alternativePopoutChannel);
    }
    userPopup->setData(userName, contextChannel, openingChannel);

    QPoint offset(userPopup->width() / 3, userPopup->height() / 5);
    userPopup->moveTo(QCursor::pos() - offset,
                      widgets::BoundsChecking::CursorPosition);
    userPopup->show();
}

bool ChannelView::isAutoModReviewChannel() const
{
    return this->underlyingChannel_ != nullptr &&
           this->underlyingChannel_->getType() == Channel::Type::TwitchAutomod;
}

bool ChannelView::isSelectedAutoModReview(const Message &message) const
{
    return message.autoModReview != nullptr &&
           !this->autoModReviewSelectedKey_.isEmpty() &&
           message.autoModReview->key == this->autoModReviewSelectedKey_ &&
           this->isAutoModReviewChannel();
}

bool ChannelView::isAutoModReviewVisible(const QString &key)
{
    const auto &snapshot = this->getMessagesSnapshot();
    return std::ranges::any_of(snapshot, [&key](const auto &layout) {
        const auto *message = layout->getMessage();
        return message != nullptr && message->autoModReview &&
               message->autoModReview->key == key;
    });
}

void ChannelView::refilterAutoModQueue()
{
    if (this->underlyingChannel_ == nullptr)
    {
        return;
    }
    // replaying the channel runs every message through the predicate again
    auto underlying = this->underlyingChannel_;
    this->setChannel(underlying);
    if (!this->autoModReviewSelectedKey_.isEmpty() &&
        !this->isAutoModReviewVisible(this->autoModReviewSelectedKey_))
    {
        this->setAutoModReviewSelectedKey({});
    }
}

const QString &ChannelView::autoModReviewSelectedKey() const
{
    return this->autoModReviewSelectedKey_;
}

void ChannelView::setAutoModReviewSelectedKey(QString key)
{
    if (this->autoModReviewSelectedKey_ == key)
    {
        return;
    }
    this->autoModReviewSelectedKey_ = std::move(key);
    this->queueLayout();
    this->update();

    if (this->autoModReviewSelectedKey_.isEmpty())
    {
        return;
    }

    // earlier messages are only looked up once a review is looked at
    const auto selectedKey = this->autoModReviewSelectedKey_;
    QTimer::singleShot(0, this, [this, selectedKey] {
        if (this->autoModReviewSelectedKey_ != selectedKey ||
            !getSettings()->autoModReviewShowContext)
        {
            return;
        }
        if (auto *review = getApp()->getAutoModReview())
        {
            review->ensureContext(selectedKey);
        }
    });

    if (!this->scrollBar_->isVisible())
    {
        return;
    }

    // keep the selection on screen without jumping when it already is
    const auto &snapshot = this->getMessagesSnapshot();
    for (size_t index = 0; index < snapshot.size(); ++index)
    {
        const auto *message = snapshot[index]->getMessage();
        if (message == nullptr || !message->autoModReview ||
            message->autoModReview->key != selectedKey)
        {
            continue;
        }

        const auto minimum = this->scrollBar_->getMinimum();
        const auto top = this->scrollBar_->getDesiredValue() - minimum;
        const auto page = this->scrollBar_->getPageSize();
        const auto position = static_cast<qreal>(index);
        if (position < top)
        {
            this->scrollBar_->setDesiredValue(minimum + position);
        }
        else if (position + 1 > top + page)
        {
            this->scrollBar_->setDesiredValue(minimum + position + 1 - page);
        }
        break;
    }
}

bool ChannelView::selectAutoModReview(int direction, bool actionableOnly)
{
    if (!this->isAutoModReviewChannel())
    {
        return false;
    }

    auto *review = getApp()->getAutoModReview();
    const auto &snapshot = this->getMessagesSnapshot();
    QVector<QString> keys;
    QSet<QString> seenKeys;
    for (const auto &layout : snapshot)
    {
        const auto *message = layout->getMessage();
        if (message == nullptr || !message->autoModReview ||
            seenKeys.contains(message->autoModReview->key))
        {
            continue;
        }
        const auto *item = review != nullptr
                               ? review->find(message->autoModReview->key)
                               : nullptr;
        if (actionableOnly &&
            (item == nullptr || !automod::isActionable(*item)))
        {
            continue;
        }
        seenKeys.insert(message->autoModReview->key);
        keys.push_back(message->autoModReview->key);
    }
    if (keys.isEmpty())
    {
        return false;
    }

    auto index = keys.indexOf(this->autoModReviewSelectedKey_);
    if (index < 0 && actionableOnly)
    {
        // the newest review sits next to where the view follows chat
        this->setAutoModReviewSelectedKey(keys.back());
        return true;
    }
    if (index < 0)
    {
        index = direction < 0 ? 0 : -1;
    }
    const auto count = keys.size();
    index = (index + (direction < 0 ? -1 : 1) + count) % count;
    this->setAutoModReviewSelectedKey(keys.at(index));
    return true;
}

bool ChannelView::handleAutoModReviewKey(QKeyEvent *event)
{
    if (event == nullptr || !this->isAutoModReviewChannel())
    {
        return false;
    }
    const auto modifiers = event->modifiers() & ~Qt::KeypadModifier;
    if (modifiers != Qt::NoModifier)
    {
        return false;
    }

    // ShortcutOverride only claims the key, the action runs on the KeyPress
    const bool shortcutOverride = event->type() == QEvent::ShortcutOverride;
    switch (event->key())
    {
        case Qt::Key_Up:
            return shortcutOverride || this->selectAutoModReview(-1, false);
        case Qt::Key_Down:
            return shortcutOverride || this->selectAutoModReview(1, false);
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (this->autoModReviewSelectedKey_.isEmpty())
            {
                return false;
            }
            return shortcutOverride || this->openSelectedAutoModUsercard();
        case Qt::Key_A:
            return shortcutOverride || this->approveSelectedAutoMod();
        case Qt::Key_D:
            return shortcutOverride || this->denySelectedAutoMod();
        case Qt::Key_T:
            return shortcutOverride || this->timeoutSelectedAutoMod();
        case Qt::Key_B:
            return shortcutOverride || this->banSelectedAutoMod();
        case Qt::Key_Escape:
            if (this->autoModReviewSelectedKey_.isEmpty())
            {
                return false;
            }
            if (!shortcutOverride)
            {
                this->setAutoModReviewSelectedKey({});
            }
            return true;
        default:
            return false;
    }
}

bool ChannelView::approveSelectedAutoMod()
{
    auto *review = getApp()->getAutoModReview();
    const auto *item = review != nullptr
                           ? review->find(this->autoModReviewSelectedKey_)
                           : nullptr;
    if (item == nullptr || !item->actionsAllowed ||
        item->state != automod::ReviewState::Open)
    {
        return false;
    }
    review->approve(this->autoModReviewSelectedKey_);
    return true;
}

bool ChannelView::denySelectedAutoMod()
{
    auto *review = getApp()->getAutoModReview();
    const auto *item = review != nullptr
                           ? review->find(this->autoModReviewSelectedKey_)
                           : nullptr;
    if (item == nullptr || !item->actionsAllowed ||
        item->state != automod::ReviewState::Open)
    {
        return false;
    }
    review->deny(this->autoModReviewSelectedKey_);
    return true;
}

bool ChannelView::retrySelectedAutoMod()
{
    auto *review = getApp()->getAutoModReview();
    const auto *item = review != nullptr
                           ? review->find(this->autoModReviewSelectedKey_)
                           : nullptr;
    if (item == nullptr || (item->failedAction == automod::ReviewAction::None &&
                            !item->secondaryFailed))
    {
        return false;
    }
    review->retry(item->key);
    return true;
}

bool ChannelView::openSelectedAutoModUsercard()
{
    auto *review = getApp()->getAutoModReview();
    const auto *item = review != nullptr
                           ? review->find(this->autoModReviewSelectedKey_)
                           : nullptr;
    if (item == nullptr)
    {
        return false;
    }
    this->showUserInfoPopup(item->userLogin, MessagePlatform::AnyOrTwitch,
                            item->broadcasterLogin);
    return true;
}

QString ChannelView::autoModReviewDetails(const QString &key) const
{
    auto *review = getApp()->getAutoModReview();
    const auto *item = review != nullptr ? review->find(key) : nullptr;
    if (item == nullptr)
    {
        return {};
    }
    QString details = QStringLiteral("AutoMod Review\nChannel: #") %
                      item->broadcasterLogin % u"\nUser: " % item->userLogin %
                      u"\nState: " % automod::reviewStateLabel(*item) %
                      u"\nWhy held: " % item->reasonSummary;
    if (!item->matchedFragments.isEmpty())
    {
        details += u"\nMatched by Twitch: " %
                   item->matchedFragments.join(QStringLiteral(", "));
    }
    if (!item->statusDetail.isEmpty())
    {
        details += u"\nResult: " % item->statusDetail;
    }
    details += u"\n\n" % item->messageText;
    return details;
}

bool ChannelView::copySelectedAutoModDetails()
{
    const auto details =
        this->autoModReviewDetails(this->autoModReviewSelectedKey_);
    if (details.isEmpty())
    {
        return false;
    }
    crossPlatformCopy(details);
    return true;
}

bool ChannelView::timeoutSelectedAutoMod()
{
    auto *review = getApp()->getAutoModReview();
    const auto *item = review != nullptr
                           ? review->find(this->autoModReviewSelectedKey_)
                           : nullptr;
    if (item == nullptr || !item->actionsAllowed ||
        item->state != automod::ReviewState::Open)
    {
        return false;
    }
    auto menuPosition = QCursor::pos();
    if (!this->rect().contains(this->mapFromGlobal(menuPosition)))
    {
        menuPosition = this->mapToGlobal(this->rect().center());
    }
    this->showAutoModTimeoutMenu(this->autoModReviewSelectedKey_, menuPosition);
    return true;
}

bool ChannelView::banSelectedAutoMod()
{
    return this->confirmAutoModBan(this->autoModReviewSelectedKey_);
}

void ChannelView::showAutoModTimeoutMenu(const QString &key,
                                         const QPoint &globalPos)
{
    auto *review = getApp()->getAutoModReview();
    const auto *item = review != nullptr ? review->find(key) : nullptr;
    if (item == nullptr || !item->actionsAllowed ||
        item->state != automod::ReviewState::Open)
    {
        return;
    }

    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto addTimeout = [&](const QString &label, int seconds) {
        menu->addAction(label, [key, seconds] {
            if (auto *review = getApp()->getAutoModReview())
            {
                review->denyAndTimeout(key, seconds, AUTOMOD_REVIEW_REASON);
            }
        });
    };
    addTimeout(QStringLiteral("30 seconds"), 30);
    addTimeout(QStringLiteral("1 minute"), 60);
    addTimeout(QStringLiteral("5 minutes"), 5 * 60);
    addTimeout(QStringLiteral("10 minutes"), 10 * 60);
    addTimeout(QStringLiteral("1 hour"), 60 * 60);
    addTimeout(QStringLiteral("1 day"), 24 * 60 * 60);
    menu->addSeparator();
    const QPointer<ChannelView> self(this);
    menu->addAction(QStringLiteral("Custom duration…"), [self, key] {
        if (!self)
        {
            return;
        }
        bool ok = false;
        const auto minutes =
            QInputDialog::getInt(self, QStringLiteral("Deny and timeout"),
                                 QStringLiteral("Timeout length in minutes:"),
                                 10, 1, 14 * 24 * 60, 1, &ok);
        if (!ok)
        {
            return;
        }
        if (auto *review = getApp()->getAutoModReview())
        {
            review->denyAndTimeout(key, minutes * 60, AUTOMOD_REVIEW_REASON);
        }
    });

    menu->popup(globalPos);
}

bool ChannelView::confirmAutoModBan(const QString &key)
{
    auto *review = getApp()->getAutoModReview();
    const auto *item = review != nullptr ? review->find(key) : nullptr;
    if (item == nullptr || !item->actionsAllowed ||
        item->state != automod::ReviewState::Open)
    {
        return false;
    }

    const auto answer = QMessageBox::question(
        this, QStringLiteral("Deny and ban"),
        QStringLiteral("Deny this message and permanently ban %1 from #%2?")
            .arg(item->userLogin, item->broadcasterLogin),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    // the review can change while the dialog is open
    if (answer == QMessageBox::Yes)
    {
        review->denyAndBan(key, AUTOMOD_REVIEW_REASON);
    }
    return true;
}

bool ChannelView::mayContainMessage(const MessagePtr &message)
{
    switch (this->channel()->getType())
    {
        case Channel::Type::Direct:
        case Channel::Type::Twitch:
        case Channel::Type::TwitchWatching:
            // XXX: system messages may not have the channel set
            return message->flags.has(MessageFlag::System) ||
                   this->channel()->getName() == message->channelName;
        case Channel::Type::TwitchWhispers:
            return message->flags.has(MessageFlag::Whisper);
        case Channel::Type::TwitchMentions:
            return message->flags.has(MessageFlag::Highlighted);
        case Channel::Type::TwitchLive:
            return message->flags.has(MessageFlag::System);
        case Channel::Type::TwitchAutomod:
            return message->flags.has(MessageFlag::AutoMod);
        case Channel::Type::TwitchEnd:  // TODO: not used?
        case Channel::Type::None:       // Unspecific
        case Channel::Type::Misc:       // Unspecific
            return true;
        default:
            return true;  // unreachable
    }
}

void ChannelView::handleLinkClick(QMouseEvent *event, const Link &link,
                                  MessageLayout *layout)
{
    if (event->button() != Qt::LeftButton &&
        event->button() != Qt::MiddleButton)
    {
        return;
    }

    switch (link.type)
    {
        case Link::UserWhisper:
        case Link::UserInfo: {
            auto user = link.value;
            const auto *message = layout->getMessage();
            this->showUserInfoPopup(user, message->platform,
                                    message->channelName);
        }
        break;

        case Link::Url: {
            if (getSettings()->openLinksIncognito && supportsIncognitoLinks())
            {
                openLinkIncognito(link.value);
            }
            else
            {
                QDesktopServices::openUrl(QUrl(link.value));
            }
        }
        break;

        case Link::UserAction: {
            QString value = link.value;

            ChannelPtr channel = this->effectiveSourceChannel();

            if (value.startsWith("/pin") &&
                (value == "/pin" || value.startsWith("/pin ")))
            {
                auto *tc = dynamic_cast<TwitchChannel *>(channel.get());
                if (tc)
                {
                    QString id = layout->getMessage()->id;
                    if (id.isEmpty())
                    {
                        return;
                    }

                    QString durationStr = value.mid(4).trimmed();
                    auto duration = commands::normalizePinDuration(
                        getSettings()->defaultPinDuration);

                    if (durationStr.isEmpty())
                    {
                        tc->pinMessage(id, duration);
                        return;
                    }

                    const auto parsedDuration =
                        commands::parsePinDuration(durationStr);
                    if (parsedDuration.matched)
                    {
                        if (!parsedDuration.error.isEmpty())
                        {
                            tc->addSystemMessage(parsedDuration.error);
                            return;
                        }

                        tc->pinMessage(id, parsedDuration.durationSeconds);
                        return;
                    }
                }
            }

            // Execute command clicking a moderator button
            value = getApp()->getCommands()->execCustomCommand(
                QStringList(), Command{"(modaction)", value}, true, channel,
                layout->getMessage());

            value = getApp()->getCommands()->execCommand(value, channel, false);

            channel->sendMessage(value);
        }
        break;

        case Link::AutoModAllow: {
            getApp()->getAccounts()->twitch.getCurrent()->autoModAllow(
                link.value, this->channel());
        }
        break;

        case Link::AutoModDeny: {
            getApp()->getAccounts()->twitch.getCurrent()->autoModDeny(
                link.value, this->channel());
        }
        break;

        case Link::AutoModReviewApprove: {
            if (this->isAutoModReviewChannel())
            {
                this->setAutoModReviewSelectedKey(link.value);
            }
            if (auto *review = getApp()->getAutoModReview())
            {
                review->approve(link.value);
            }
        }
        break;

        case Link::AutoModReviewDeny: {
            if (this->isAutoModReviewChannel())
            {
                this->setAutoModReviewSelectedKey(link.value);
            }
            if (auto *review = getApp()->getAutoModReview())
            {
                review->deny(link.value);
            }
        }
        break;

        case Link::AutoModReviewRetry: {
            if (this->isAutoModReviewChannel())
            {
                this->setAutoModReviewSelectedKey(link.value);
            }
            if (auto *review = getApp()->getAutoModReview())
            {
                review->retry(link.value);
            }
        }
        break;

        case Link::AutoModReviewTimeout: {
            const auto direct = parseAutoModTimeoutLink(link.value);
            const auto key = direct ? direct->key : link.value;
            if (this->isAutoModReviewChannel())
            {
                this->setAutoModReviewSelectedKey(key);
            }
            if (!direct)
            {
                this->showAutoModTimeoutMenu(key,
                                             event->globalPosition().toPoint());
            }
            else if (auto *review = getApp()->getAutoModReview())
            {
                review->denyAndTimeout(key, direct->seconds,
                                       AUTOMOD_REVIEW_REASON);
            }
        }
        break;

        case Link::AutoModReviewBan: {
            if (this->isAutoModReviewChannel())
            {
                this->setAutoModReviewSelectedKey(link.value);
            }
            this->confirmAutoModBan(link.value);
        }
        break;

        case Link::AcknowledgeChatWarning: {
            auto channel = std::dynamic_pointer_cast<TwitchChannel>(
                getApp()->getTwitch()->getChannelOrEmptyByID(link.value));

            if (channel == nullptr)
            {
                auto fallback = std::dynamic_pointer_cast<TwitchChannel>(
                    this->underlyingChannel_);
                if (fallback != nullptr &&
                    (link.value.isEmpty() || fallback->roomId() == link.value))
                {
                    channel = std::move(fallback);
                }
            }

            if (channel != nullptr)
            {
                channel->acknowledgeChatWarning();
            }
        }
        break;

        case Link::OpenAccountsPage: {
            SettingsDialog::showDialog(this,
                                       SettingsDialogPreference::Accounts);
        }
        break;
        case Link::JumpToOrCreateChannel:
        case Link::JumpToChannel: {
            // Get all currently open pages
            QList<SplitContainer *> openPages;
            bool found = false;

            auto &nb = getApp()->getWindows()->getMainWindow().getNotebook();
            for (int i = 0; i < nb.getPageCount(); ++i)
            {
                openPages.push_back(
                    static_cast<SplitContainer *>(nb.getPageAt(i)));
            }
            QStringView searchName = link.value;
            bool searchKickChannel = link.value.startsWith(u":kick:");
            if (searchKickChannel)
            {
                searchName = searchName.sliced(sizeof(":kick:") - 1);
            }

            for (auto *page : openPages)
            {
                auto splits = page->getSplits();

                // Search for channel matching link in page/split container
                // TODO(zneix): Consider opening a channel if it's closed (?)
                auto it = std::ranges::find_if(
                    splits, [searchName, searchKickChannel](Split *split) {
                        return split->getChannel()->getName() == searchName &&
                               split->getChannel()->isKickChannel() ==
                                   searchKickChannel;
                    });

                if (it != splits.end())
                {
                    // Select SplitContainer and Split itself where mention message was sent
                    // TODO(zneix): Try exploring ways of scrolling to a certain message as well
                    nb.select(page);

                    Split *split = *it;
                    page->setSelected(split);
                    found = true;
                    break;
                }
            }

            if (!found && link.type == Link::JumpToOrCreateChannel)
            {
                ChannelPtr channel =
                    getApp()->getTwitch()->getOrAddChannel(link.value);
                auto &nb =
                    getApp()->getWindows()->getMainWindow().getNotebook();
                SplitContainer *container = nb.addPage(true);
                auto *split = new Split(container);
                split->setChannel(channel);
                container->insertSplit(split);
            }
        }
        break;
        case Link::CopyToClipboard: {
            crossPlatformCopy(link.value);
        }
        break;
        case Link::Reconnect: {
            this->underlyingChannel_.get()->reconnect();
        }
        break;
        case Link::ReplyToMessage: {
            if (layout->getMessagePtr()->isReplyable() !=
                Message::ReplyStatus::NotReplyable)
            {
                this->setInputReply(layout->getMessagePtr());
            }
        }
        break;
        case Link::ViewThread: {
            this->showReplyThreadPopup(layout->getMessagePtr());
        }
        break;
        case Link::JumpToMessage: {
            if (this->context_ == Context::Search)
            {
                auto *search =
                    dynamic_cast<SearchPopup *>(this->parentWidget());
                if (search != nullptr)
                {
                    search->goToMessageId(link.value);
                }
                return;
            }

            this->scrollToMessageId(link.value);
        }
        break;

        default:;
    }
}

bool ChannelView::tryGetMessageAt(QPointF p,
                                  std::shared_ptr<MessageLayout> &_message,
                                  QPointF &relativePos, int &index)
{
    auto &messagesSnapshot = this->getMessagesSnapshot();

    const auto start = size_t(this->scrollBar_->getRelativeCurrentValue());

    if (start >= messagesSnapshot.size())
    {
        return false;
    }

    qreal y = -(messagesSnapshot[start]->getHeight() *
                (fmod(this->scrollBar_->getRelativeCurrentValue(), 1)));

    for (size_t i = start; i < messagesSnapshot.size(); ++i)
    {
        auto message = messagesSnapshot[i];

        if (p.y() < y + message->getHeight())
        {
            relativePos = QPointF(p.x(), p.y() - y);
            _message = message;
            index = i;
            return true;
        }

        y += message->getHeight();
    }

    return false;
}

int ChannelView::getLayoutWidth() const
{
    if (this->scrollBar_->isVisible())
    {
        return int(this->width() - SCROLLBAR_PADDING * this->scale());
    }

    return this->width();
}

MessageLayoutContext ChannelView::makeLayoutContext(const Message &message,
                                                    MessageElementFlags flags,
                                                    Channel *selectedChannel,
                                                    int width) const
{
    return {
        .messageColors = this->messageColors_,
        .flags = flags,
        .width = width,
        .scale = this->scale(),
        .imageScale = this->overrideImageScale_.value_or(
            this->scale() * static_cast<float>(this->devicePixelRatio())),
        .emoteScale = this->overrideEmoteScale_.value_or(this->scale()),
        .badgeScale = this->overrideBadgeScale_.value_or(this->scale()),
        .centerBadges = this->centerBadges_,
        .selectedChannel = selectedChannel,
        .message = message,
        .autoModReviewExpanded = this->isSelectedAutoModReview(message),
        .autoModReviewChannel = this->isAutoModReviewChannel(),
    };
}

void ChannelView::selectWholeMessage(MessageLayout *layout, int &messageIndex)
{
    SelectionItem msgStart(messageIndex,
                           layout->getFirstMessageCharacterIndex());
    SelectionItem msgEnd(messageIndex, layout->getLastCharacterIndex());
    this->setSelection(msgStart, msgEnd);
}

void ChannelView::enableScrolling(const QPointF &scrollStart)
{
    this->isScrolling_ = true;
    this->lastMiddlePressPosition_ = scrollStart;
    // The line below prevents a sudden jerk at the beginning
    this->currentMousePosition_ = scrollStart;

    this->scrollTimer_.start();

    if (!QGuiApplication::overrideCursor())
    {
        QGuiApplication::setOverrideCursor(this->cursors_.neutral);
    }
}

void ChannelView::disableScrolling()
{
    this->isScrolling_ = false;
    this->scrollTimer_.stop();
    QGuiApplication::restoreOverrideCursor();
}

void ChannelView::scrollUpdateRequested()
{
    const qreal dpi = this->devicePixelRatioF();
    const qreal delta = dpi * (this->currentMousePosition_.y() -
                               this->lastMiddlePressPosition_.y());
    const int cursorHeight = this->cursors_.neutral.pixmap().height();

    if (fabs(delta) <= cursorHeight * dpi)
    {
        /*
         * If within an area close to the initial position, don't do any
         * scrolling at all.
         */
        QGuiApplication::changeOverrideCursor(this->cursors_.neutral);
        return;
    }

    qreal offset;
    if (delta > 0)
    {
        QGuiApplication::changeOverrideCursor(this->cursors_.down);
        offset = delta - cursorHeight;
    }
    else
    {
        QGuiApplication::changeOverrideCursor(this->cursors_.up);
        offset = delta + cursorHeight;
    }

    // "Good" feeling multiplier found by trial-and-error
    const qreal multiplier(0.02);
    this->scrollBar_->offset(multiplier * offset);
}

void ChannelView::setInputReply(const MessagePtr &message)
{
    assertInGuiThread();

    // Replies selected without the navigation hotkeys do not keep the
    // keyboard-selected target active.
    ++this->replyNavigationRevealGeneration_;
    this->replyNavigationTarget_.reset();
    this->revealReplyNavigationTarget_ = false;
    this->returnToLatestMessagesAfterReplyNavigation_ = false;
    this->queueUpdate();

    if (message == nullptr || this->split_ == nullptr)
    {
        return;
    }

    auto chan = this->inferChannel(*message);
    if (!message->replyThread)
    {
        // Message did not already have a thread attached, try to find or create one
        auto *tc = dynamic_cast<TwitchChannel *>(chan.get());
        auto *kc = dynamic_cast<KickChannel *>(chan.get());

        if (tc)
        {
            tc->getOrCreateThread(message);
        }
        else if (kc)
        {
            kc->getOrCreateThread(message->id);
        }
        else
        {
            qCWarning(chatterinoCommon) << "Failed to create new reply thread";
            // Unable to create new reply thread.
            // TODO(dnsge): Should probably notify user?
            return;
        }
    }

    this->split_->setInputReply(message, chan);
}

void ChannelView::navigateReplyTarget(const MessagePtr &current,
                                      ReplyTargetDirection direction)
{
    if (!this->canReplyToMessages() || this->split_ == nullptr)
    {
        return;
    }

    const auto target = findReplyTargetInDirection(this->getMessagesSnapshot(),
                                                   current, direction);
    if (target != nullptr)
    {
        const bool returnToLatestMessages =
            this->replyNavigationTarget_ != nullptr
                ? this->returnToLatestMessagesAfterReplyNavigation_
                : this->scrollBar_->getDesiredValue() >=
                          this->scrollBar_->getBottom() ||
                      !this->scrollBar_->isVisible();

        this->setInputReply(target);
        this->setReplyNavigationTarget(target);
        this->returnToLatestMessagesAfterReplyNavigation_ =
            returnToLatestMessages;
        return;
    }

    if (direction == ReplyTargetDirection::Newer && current != nullptr)
    {
        this->split_->setInputReply(nullptr, {});
        this->clearReplyNavigationTarget();
    }
}

void ChannelView::showReplyThreadPopup(const MessagePtr &message)
{
    if (message == nullptr || message->replyThread == nullptr)
    {
        return;
    }

    if (!this->split_)
    {
        qCWarning(chatterinoCommon)
            << "Tried to show reply thread popup but the "
               "channel view doesn't belong to a split.";
        return;
    }

    auto *popup =
        new ReplyThreadPopup(getSettings()->autoCloseThreadPopup, this->split_);

    popup->setThread(message->replyThread, this->inferChannel(*message));

    QPoint offset(int(150 * this->scale()), int(70 * this->scale()));
    popup->showAndMoveTo(QCursor::pos() - offset,
                         widgets::BoundsChecking::CursorPosition);
    popup->giveFocus(Qt::MouseFocusReason);
}

ChannelView::Context ChannelView::getContext() const
{
    return this->context_;
}

bool ChannelView::canReplyToMessages() const
{
    if (this->context_ == ChannelView::Context::ReplyThread ||
        this->context_ == ChannelView::Context::Search)
    {
        return false;
    }

    assert(this->channel_ != nullptr);

    auto chan = this->selectedChannel();
    if (!chan)
    {
        return false;
    }

    if (!chan->isTwitchOrKickChannel())
    {
        return false;
    }

    if (chan->getType() == Channel::Type::TwitchWhispers ||
        chan->getType() == Channel::Type::TwitchLive)
    {
        return false;
    }

    return true;
}

void ChannelView::setLinkInfoTooltip(LinkInfo *info)
{
    assert(info);

    auto thumbnailSize = getSettings()->thumbnailSize;

    ImagePtr thumbnail;
    if (info->hasThumbnail() && thumbnailSize > 0)
    {
        if (getApp()->getStreamerMode()->isEnabled() &&
            getSettings()->streamerModeHideLinkThumbnails)
        {
            thumbnail = Image::fromResourcePixmap(getResources().streamerMode);
        }
        else
        {
            thumbnail = info->thumbnail();
        }
    }

    this->tooltipWidget_->setOne({
        .image = thumbnail,
        .text = info->tooltip(),
        .customWidth = thumbnailSize,
        .customHeight = thumbnailSize,
    });

    if (info->isLoaded())
    {
        this->pendingLinkInfo_.clear();
        return;  // Either resolved or errored (can't change anymore)
    }

    // listen to changes

    if (this->pendingLinkInfo_.data() == info)
    {
        return;  // same info - already registered
    }

    if (this->pendingLinkInfo_)
    {
        QObject::disconnect(this->pendingLinkInfo_.data(),
                            &LinkInfo::stateChanged, this, nullptr);
    }
    QObject::connect(info, &LinkInfo::stateChanged, this,
                     &ChannelView::pendingLinkInfoStateChanged);
    this->pendingLinkInfo_ = info;
}

void ChannelView::pendingLinkInfoStateChanged()
{
    if (!this->pendingLinkInfo_)
    {
        return;
    }
    this->setLinkInfoTooltip(this->pendingLinkInfo_.data());
    this->tooltipWidget_->applyLastBoundsCheck();
}

void ChannelView::updateID()
{
    if (!this->underlyingChannel_)
    {
        // cannot update
        return;
    }

    std::size_t seed = 0;
    auto first = qHash(this->underlyingChannel_->getName());
    auto second = qHash(this->getFilterIds());

    boost::hash_combine(seed, first);
    boost::hash_combine(seed, second);
    boost::hash_combine(seed, this->underlyingChannel_->getType());

    this->id_ = seed;
}

ChannelView::ChannelViewID ChannelView::getID() const
{
    return this->id_;
}

}  // namespace chatterino
