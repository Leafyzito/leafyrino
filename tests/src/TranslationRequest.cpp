// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/translation/TranslationRequest.hpp"

#include "common/network/NetworkResult.hpp"
#include "Test.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QUrlQuery>

using namespace chatterino;
using namespace chatterino::translation::detail;

using Provider = TranslationProvider;

namespace {

NetworkResult ok(const QByteArray &body)
{
    return {NetworkResult::NetworkError::NoError, 200, body};
}

QByteArray header(const ProviderRequest &request, const QByteArray &name)
{
    for (const auto &[key, value] : request.headers)
    {
        if (key == name)
        {
            return value;
        }
    }
    return {};
}

}  // namespace

TEST(TranslationRequest, ServerEndpoint)
{
    auto normalize = [](Provider provider, const QString &endpoint) {
        const auto url = normalizedServerEndpoint(provider, endpoint);
        return url ? url->toString() : QString("error");
    };

    EXPECT_EQ(normalize(Provider::LibreTranslate, ""),
              "https://libretranslate.com");
    EXPECT_EQ(normalize(Provider::LibreTranslate,
                        " https://example.com/api/translate/ "),
              "https://example.com/api");

    // plain http only works for a server on the same computer
    EXPECT_EQ(normalize(Provider::LibreTranslate, "http://localhost:5000/"),
              "http://localhost:5000");
    EXPECT_EQ(normalize(Provider::LibreTranslate, "http://example.com"),
              "error");
    EXPECT_EQ(normalize(Provider::MicrosoftAzure, "http://localhost:5000"),
              "error");

    EXPECT_EQ(normalize(Provider::LibreTranslate, "https://a:b@example.com"),
              "error");
    EXPECT_EQ(normalize(Provider::LibreTranslate, "https://example.com?a=b"),
              "error");
    EXPECT_EQ(normalize(Provider::LibreTranslate, "nonsense"), "error");
}

TEST(TranslationRequest, ApiKeys)
{
    for (const auto provider :
         {Provider::DeepL, Provider::GoogleCloud, Provider::MicrosoftAzure})
    {
        EXPECT_FALSE(makeProviderRequest(provider, "hi", "en", "").has_value());
        EXPECT_FALSE(
            makeProviderRequest(provider, "hi", "en", "a\nb").has_value());
        EXPECT_TRUE(
            makeProviderRequest(provider, "hi", "en", "key").has_value());
    }

    for (const auto provider :
         {Provider::GoogleBuiltIn, Provider::LibreTranslate,
          Provider::MicrosoftFree})
    {
        EXPECT_TRUE(makeProviderRequest(provider, "hi", "en", "").has_value());
    }
}

TEST(TranslationRequest, DeepL)
{
    const auto paid = makeProviderRequest(Provider::DeepL, "olá", "en", "key");
    ASSERT_TRUE(paid.has_value());
    EXPECT_EQ(paid->url.host(), "api.deepl.com");
    EXPECT_EQ(header(*paid, "Authorization"), "DeepL-Auth-Key key");
    EXPECT_EQ(paid->body.object()["target_lang"].toString(), "EN-US");
    EXPECT_EQ(paid->body.object()["text"].toArray().at(0).toString(), "olá");

    // free keys end with :fx and have their own server
    const auto free =
        makeProviderRequest(Provider::DeepL, "olá", "en", "key:fx");
    ASSERT_TRUE(free.has_value());
    EXPECT_EQ(free->url.host(), "api-free.deepl.com");
}

TEST(TranslationRequest, GoogleBuiltIn)
{
    const auto request =
        makeProviderRequest(Provider::GoogleBuiltIn, "a & b", "pt", "");
    ASSERT_TRUE(request.has_value());
    const QUrlQuery query(request->url);
    EXPECT_EQ(query.queryItemValue("tl"), "pt");
    EXPECT_EQ(query.queryItemValue("q", QUrl::FullyDecoded), "a & b");

    EXPECT_FALSE(
        makeProviderRequest(Provider::GoogleBuiltIn, "hi", "pt", "", {}, -1)
            .has_value());
    EXPECT_FALSE(
        makeProviderRequest(Provider::GoogleBuiltIn, "hi", "pt", "", {}, 1000)
            .has_value());
}

TEST(TranslationRequest, Azure)
{
    auto make = [](const ConnectionSettings &settings) {
        return makeProviderRequest(Provider::MicrosoftAzure, "hi", "pt", "key",
                                   settings);
    };

    const auto global = make({});
    ASSERT_TRUE(global.has_value());
    EXPECT_EQ(global->url.path(), "/translate");
    EXPECT_EQ(header(*global, "Ocp-Apim-Subscription-Region"), "");

    const auto regional = make({.azureRegion = " EastUS "});
    ASSERT_TRUE(regional.has_value());
    EXPECT_EQ(header(*regional, "Ocp-Apim-Subscription-Region"), "eastus");

    const auto resource =
        make({.azureEndpoint = "https://me.cognitiveservices.azure.com/"});
    ASSERT_TRUE(resource.has_value());
    EXPECT_EQ(resource->url.path(), "/translator/text/v3.0/translate");

    EXPECT_FALSE(make({.azureRegion = "East US"}).has_value());
}

TEST(TranslationRequest, ParseResponses)
{
    struct TestCase {
        Provider provider;
        QByteArray body;
        QString text;
        QString language;
    };

    const std::vector<TestCase> tests{
        {Provider::GoogleBuiltIn,
         R"([[["Hello ","Olá "],["world","mundo"]],null,"pt"])", "Hello world",
         "pt"},
        {Provider::DeepL,
         R"({"translations":[{"detected_source_language":"PT","text":"Hello"}]})",
         "Hello", "pt"},
        {Provider::LibreTranslate,
         R"({"detectedLanguage":{"language":"pt"},"translatedText":" Hello "})",
         "Hello", "pt"},
        {Provider::GoogleCloud,
         R"({"data":{"translations":[{"translatedText":"it&#39;s <3","detectedSourceLanguage":"pt"}]}})",
         "it's <3", "pt"},
        {Provider::MicrosoftAzure,
         R"([{"detectedLanguage":{"language":"pt"},"translations":[{"text":"a &amp; b"}]}])",
         "a &amp; b", "pt"},
        {Provider::MicrosoftFree,
         R"([{"detectedLanguage":{"language":"pt"},"translations":[{"text":"a &amp; b"}]}])",
         "a & b", "pt"},
    };

    for (const auto &[provider, body, text, language] : tests)
    {
        const auto result = parseProviderResponse(provider, ok(body));
        ASSERT_TRUE(result.has_value()) << body;
        EXPECT_EQ(result->translatedText, text);
        EXPECT_EQ(result->detectedLanguage, language);

        for (const auto *bad : {"", "{}", "[]", "not json"})
        {
            EXPECT_FALSE(parseProviderResponse(provider, ok(bad)).has_value())
                << bad;
        }
    }
}
