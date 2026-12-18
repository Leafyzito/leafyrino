// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "messages/ast/Lexer.hpp"
#include "messages/ast/Parser.hpp"
#include "Test.hpp"
#include "util/Variant.hpp"

#include <optional>

using namespace chatterino;

namespace {

/// Turns nodes into a compact form, e.g. "a b(bold) l(text|url)"
QString render(const QVector<ast::ASTNode> &nodes)
{
    QString out;
    for (const auto &node : nodes)
    {
        out += std::visit(
            variant::Overloaded{
                [](const ast::BoldASTNode &n) -> QString {
                    return "b(" + render(n.data) + ")";
                },
                [](const ast::ItalicASTNode &n) -> QString {
                    return "i(" + render(n.data) + ")";
                },
                [](const ast::StrikethroughASTNode &n) -> QString {
                    return "s(" + render(n.data) + ")";
                },
                [](const ast::CodeASTNode &n) -> QString {
                    return "c(" + render(n.data) + ")";
                },
                [](const ast::LinkASTNode &n) -> QString {
                    return "l(" + render(n.text) + "|" + render(n.url) + ")";
                },
                [](const ast::TextASTNode &n) -> QString {
                    return n.data;
                },
            },
            node);
    }
    return out;
}

std::optional<QString> parse(const QString &input)
{
    auto tokens = ast::lex(input);
    auto response = ast::matchMarkdown(0, &tokens);
    if (!response.accepted)
    {
        return std::nullopt;
    }
    return render(ast::normalizeTextNodes(response.nodes));
}

}  // namespace

TEST(Markdown, Styles)
{
    EXPECT_EQ(parse("just text"), "just text");
    EXPECT_EQ(parse("**bold**"), "b(bold)");
    EXPECT_EQ(parse("*italic*"), "i(italic)");
    EXPECT_EQ(parse("~gone~"), "s(gone)");
    EXPECT_EQ(parse("`code`"), "c(code)");
    EXPECT_EQ(parse("a **b** c *d* e"), "a b(b) c i(d) e");
}

TEST(Markdown, Links)
{
    EXPECT_EQ(parse("[text](https://example.com)"),
              "l(text|https://example.com)");
    EXPECT_EQ(parse("see [text](https://example.com) ok"),
              "see l(text|https://example.com) ok");
}

TEST(Markdown, UnclosedStylesStayText)
{
    EXPECT_EQ(parse("2 * 3"), "2 * 3");
    EXPECT_EQ(parse("*open"), "*open");
    EXPECT_EQ(parse("[text] (no link)"), "[text] (no link)");
}

TEST(Markdown, UnderscoresAreNotStyles)
{
    EXPECT_EQ(parse("some_user_name"), "some_user_name");
    EXPECT_EQ(parse("__text__"), "__text__");
}

TEST(Markdown, EscapedCharactersAreText)
{
    EXPECT_EQ(parse(R"(\*not italic\*)"), "*not italic*");
    EXPECT_EQ(parse(R"(\`not code\`)"), "`not code`");
    EXPECT_EQ(parse(R"(a\\b)"), R"(a\b)");
    EXPECT_EQ(parse(R"(\[text](https://example.com))"),
              "[text](https://example.com)");
}

TEST(Markdown, OtherBackslashesAreKept)
{
    EXPECT_EQ(parse(R"(C:\Users)"), R"(C:\Users)");
    EXPECT_EQ(parse(R"(¯\_(ツ)_/¯)"), R"(¯\_(ツ)_/¯)");
    EXPECT_EQ(parse(R"(\o/)"), R"(\o/)");
    EXPECT_EQ(parse(R"(trailing\)"), R"(trailing\)");
}
