// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for syntax/lex (token kinds, literals, trivia, diagnostics)
// not:       parsing
// pass:      tests
// concept:   lexing

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "diag/diagnostic_sink.hpp"
#include "source/source_manager.hpp"
#include "syntax/lex/lexer.hpp"
#include "test_framework.hpp"

namespace {

struct Lexed {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::FileId file;
  muc::TokenStream tokens;

  explicit Lexed(std::string text) {
    file = sources.add_file("test.mu", std::move(text));
    tokens = muc::Lexer(sources, file, diag).tokenize();
  }

  [[nodiscard]] std::vector<muc::TokenKind> kinds() const {
    std::vector<muc::TokenKind> result;
    for (const muc::Token& token : tokens.tokens) result.push_back(token.kind);
    return result;
  }

  [[nodiscard]] std::string_view text_of(std::size_t index) const {
    return sources.text(tokens.tokens[index].span);
  }

  [[nodiscard]] bool reports(muc::DiagId id) const {
    for (const muc::Diagnostic& diagnostic : diag.diagnostics()) {
      if (diagnostic.id == id) return true;
    }
    return false;
  }
};

}  // namespace

MU_TEST(lexer, minimal_main_has_the_expected_token_sequence) {
  Lexed lexed("int main() { return 0; }\n");
  CHECK(!lexed.diag.has_errors());
  const std::vector<muc::TokenKind> expected{
      muc::TokenKind::KwInt,     muc::TokenKind::Identifier,     muc::TokenKind::LParen,
      muc::TokenKind::RParen,    muc::TokenKind::LBrace,         muc::TokenKind::KwReturn,
      muc::TokenKind::IntegerLiteral, muc::TokenKind::Semicolon, muc::TokenKind::RBrace,
      muc::TokenKind::EndOfFile};
  CHECK(lexed.kinds() == expected);
  CHECK_EQ(lexed.tokens.tokens[6].int_value, 0u);
  CHECK_EQ(lexed.text_of(1), std::string_view("main"));
}

MU_TEST(lexer, distinguishes_keywords_from_identifiers) {
  Lexed lexed("int integer struct structx Self self true truex\n");
  const std::vector<muc::TokenKind> expected{
      muc::TokenKind::KwInt,    muc::TokenKind::Identifier, muc::TokenKind::KwStruct,
      muc::TokenKind::Identifier, muc::TokenKind::KwSelf,   muc::TokenKind::Identifier,
      muc::TokenKind::KwTrue,   muc::TokenKind::Identifier, muc::TokenKind::EndOfFile};
  CHECK(lexed.kinds() == expected);
}

MU_TEST(lexer, integer_and_float_literals) {
  Lexed lexed("0 42 1_000 0xFF 0b1010_0111 42u 42L 1.5 1e9 2.0f\n");
  CHECK(!lexed.diag.has_errors());
  const std::vector<muc::TokenKind> expected{
      muc::TokenKind::IntegerLiteral, muc::TokenKind::IntegerLiteral,
      muc::TokenKind::IntegerLiteral, muc::TokenKind::IntegerLiteral,
      muc::TokenKind::IntegerLiteral, muc::TokenKind::IntegerLiteral,
      muc::TokenKind::IntegerLiteral, muc::TokenKind::FloatLiteral,
      muc::TokenKind::FloatLiteral,   muc::TokenKind::FloatLiteral,
      muc::TokenKind::EndOfFile};
  CHECK(lexed.kinds() == expected);
  CHECK_EQ(lexed.tokens.tokens[0].int_value, 0u);
  CHECK_EQ(lexed.tokens.tokens[1].int_value, 42u);
  CHECK_EQ(lexed.tokens.tokens[2].int_value, 1000u);
  CHECK_EQ(lexed.tokens.tokens[3].int_value, 255u);
  CHECK_EQ(lexed.tokens.tokens[4].int_value, 167u);
  CHECK_EQ(lexed.tokens.tokens[7].float_value, 1.5);
  CHECK_EQ(lexed.tokens.tokens[8].float_value, 1e9);
  CHECK_EQ(lexed.tokens.tokens[9].float_value, 2.0);
}

MU_TEST(lexer, rejects_invalid_numbers) {
  CHECK(Lexed("012").reports(muc::DiagId::LexInvalidNumber));
  CHECK(Lexed("1_").reports(muc::DiagId::LexInvalidNumber));
  CHECK(Lexed("1__0").reports(muc::DiagId::LexInvalidNumber));
  CHECK(Lexed("0x").reports(muc::DiagId::LexInvalidNumber));
  CHECK(Lexed("42ll").reports(muc::DiagId::LexInvalidNumber));
  CHECK(Lexed("1.5d").reports(muc::DiagId::LexInvalidNumber));
  CHECK(Lexed("1.5e").reports(muc::DiagId::LexInvalidNumber));
}

MU_TEST(lexer, comments_become_trivia_and_track_safety) {
  Lexed lexed("// SAFETY: checked by the caller\n/* outer /* nested */ outer */\nint x;\n");
  CHECK(!lexed.diag.has_errors());
  CHECK_EQ(lexed.tokens.trivia.size(), 2u);
  CHECK(lexed.tokens.trivia[0].kind == muc::TriviaKind::LineComment);
  CHECK(lexed.tokens.trivia[0].safety);
  CHECK(lexed.tokens.trivia[1].kind == muc::TriviaKind::BlockComment);
  CHECK(!lexed.tokens.trivia[1].safety);
  CHECK_EQ(lexed.kinds().size(), 4u);
}

MU_TEST(lexer, unterminated_block_comment_is_reported) {
  Lexed lexed("/* never closed\nint x;\n");
  CHECK(lexed.reports(muc::DiagId::LexUnterminatedComment));
}

MU_TEST(lexer, character_literals) {
  Lexed lexed("'a' '\\n' '\\x41' '\\''\n");
  CHECK(!lexed.diag.has_errors());
  const std::vector<muc::TokenKind> expected{
      muc::TokenKind::CharLiteral, muc::TokenKind::CharLiteral, muc::TokenKind::CharLiteral,
      muc::TokenKind::CharLiteral, muc::TokenKind::EndOfFile};
  CHECK(lexed.kinds() == expected);
  CHECK_EQ(lexed.tokens.tokens[0].char_value, static_cast<std::uint8_t>('a'));
  CHECK_EQ(lexed.tokens.tokens[1].char_value, static_cast<std::uint8_t>('\n'));
  CHECK_EQ(lexed.tokens.tokens[2].char_value, static_cast<std::uint8_t>(0x41));
  CHECK_EQ(lexed.tokens.tokens[3].char_value, static_cast<std::uint8_t>('\''));
}

MU_TEST(lexer, rejects_invalid_character_literals) {
  CHECK(Lexed("''").reports(muc::DiagId::LexInvalidLiteral));
  CHECK(Lexed("'ab'").reports(muc::DiagId::LexInvalidLiteral));
  CHECK(Lexed("'\\u{4E2D}'").reports(muc::DiagId::LexInvalidLiteral));
  CHECK(Lexed("'\xE4\xB8\xAD'").reports(muc::DiagId::LexInvalidLiteral));
  CHECK(Lexed("'a").reports(muc::DiagId::LexUnterminatedLiteral));
}

MU_TEST(lexer, string_prefixes_and_block_strings) {
  Lexed lexed("\"a\" c\"b\" r\"c\" f\"d\" b\"e\" \"\"\"x\ny\"\"\"\n");
  CHECK(!lexed.diag.has_errors());
  const auto& tokens = lexed.tokens.tokens;
  CHECK_EQ(tokens.size(), 7u);
  CHECK(tokens[0].kind == muc::TokenKind::StringLiteral);
  CHECK(tokens[0].prefix == muc::StringPrefix::None);
  CHECK(tokens[1].prefix == muc::StringPrefix::C);
  CHECK(tokens[2].prefix == muc::StringPrefix::Raw);
  CHECK(tokens[3].prefix == muc::StringPrefix::F);
  CHECK(tokens[4].prefix == muc::StringPrefix::B);
  CHECK(tokens[5].block_string);
  CHECK_EQ(lexed.text_of(1), std::string_view("c\"b\""));
}

MU_TEST(lexer, raw_strings_do_not_process_escapes) {
  Lexed lexed("r\"a\\nb\"\n");
  CHECK(!lexed.diag.has_errors());
  CHECK_EQ(lexed.text_of(0), std::string_view("r\"a\\nb\""));
}

MU_TEST(lexer, rejects_invalid_strings_and_escapes) {
  CHECK(Lexed("\"abc").reports(muc::DiagId::LexUnterminatedLiteral));
  CHECK(Lexed("\"a\nb\"").reports(muc::DiagId::LexUnterminatedLiteral));
  CHECK(Lexed("\"\\q\"").reports(muc::DiagId::LexInvalidEscape));
  CHECK(Lexed("\"\\x4\"").reports(muc::DiagId::LexInvalidEscape));
  CHECK(Lexed("\"\\xE4\"").reports(muc::DiagId::LexInvalidLiteral));  // String needs UTF-8
  CHECK(Lexed("c\"\\0\"").reports(muc::DiagId::LexInvalidLiteral));   // c strings forbid NUL
}

MU_TEST(lexer, invalid_characters_and_directives) {
  CHECK(Lexed("@").reports(muc::DiagId::LexInvalidCharacter));

  Lexed directive("#if 1 {\n}\n");
  CHECK(!directive.diag.has_errors());
  const std::vector<muc::TokenKind> expected{
      muc::TokenKind::Hash, muc::TokenKind::KwIf, muc::TokenKind::IntegerLiteral,
      muc::TokenKind::LBrace, muc::TokenKind::RBrace, muc::TokenKind::EndOfFile};
  CHECK(directive.kinds() == expected);

  CHECK(Lexed("x # y\n").reports(muc::DiagId::LexInvalidCharacter));
}

MU_TEST(lexer, skips_a_leading_bom_and_normalizes_crlf) {
  Lexed bom("\xEF\xBB\xBFint x;\n");
  CHECK(!bom.diag.has_errors());
  CHECK(bom.tokens.tokens[0].kind == muc::TokenKind::KwInt);

  Lexed crlf("int\r\nmain\r\n");
  CHECK(!crlf.diag.has_errors());
  CHECK_EQ(crlf.tokens.tokens[1].kind, muc::TokenKind::Identifier);
  const muc::LineColumn position = crlf.sources.line_column(crlf.tokens.tokens[1].span);
  CHECK_EQ(position.line, 2u);
  CHECK_EQ(position.column, 1u);
}

MU_TEST(lexer, reports_invalid_utf8) {
  CHECK(Lexed("int \xFF;").reports(muc::DiagId::LexInvalidEncoding));
}

MU_TEST(lexer, binary_literal_rejects_nonbinary_digits_in_the_same_token) {
  Lexed lexed("0b102u + 1");
  CHECK(lexed.reports(muc::DiagId::LexInvalidNumber));
  CHECK_EQ(lexed.text_of(0), std::string_view("0b102u"));
  CHECK_EQ(lexed.tokens.tokens[1].kind, muc::TokenKind::Plus);
}

MU_TEST(lexer, c_string_rejects_an_unescaped_nul_byte) {
  Lexed lexed(std::string("c\"a\0b\"", 6));
  CHECK(lexed.reports(muc::DiagId::LexInvalidLiteral));
  CHECK(!Lexed(std::string("b\"a\0b\"", 6)).diag.has_errors());
}

MU_TEST(lexer, block_comments_preserve_directive_line_start) {
  Lexed multiline("/* comment\n   continued\n*/#if true {\n}\n");
  CHECK(!multiline.diag.has_errors());
  CHECK_EQ(multiline.tokens.tokens[0].kind, muc::TokenKind::Hash);
  CHECK_EQ(multiline.tokens.tokens[1].kind, muc::TokenKind::KwIf);

  Lexed single_line("/* comment */ #if true {\n}\n");
  CHECK(!single_line.diag.has_errors());
  CHECK_EQ(single_line.tokens.tokens[0].kind, muc::TokenKind::Hash);

  Lexed after_code("int x; /* comment\n*/ #if true {\n}\n");
  CHECK(!after_code.diag.has_errors());
  CHECK_EQ(after_code.tokens.tokens[3].kind, muc::TokenKind::Hash);
}

MU_TEST(lexer, fstrings_accept_backslash_escaped_interpolation_braces) {
  Lexed lexed(R"(f"\{value\}")");
  CHECK(!lexed.diag.has_errors());
  CHECK_EQ(lexed.tokens.tokens[0].kind, muc::TokenKind::StringLiteral);
}

MU_TEST(lexer, fstring_expression_can_contain_a_string_literal_with_braces) {
  Lexed lexed(R"(f"{ "}" }")");
  CHECK(!lexed.diag.has_errors());
  CHECK_EQ(lexed.tokens.tokens.size(), 2u);
  CHECK_EQ(lexed.tokens.tokens[0].kind, muc::TokenKind::StringLiteral);
  CHECK_EQ(lexed.text_of(0), std::string_view(R"(f"{ "}" }")"));
}

MU_TEST(lexer, fstring_expression_can_contain_a_triple_quoted_literal) {
  Lexed lexed(R"(f"{ """x""" }")");
  CHECK(!lexed.diag.has_errors());
  CHECK_EQ(lexed.tokens.tokens[0].kind, muc::TokenKind::StringLiteral);
}

MU_TEST(lexer, rejects_files_over_the_token_limit) {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  const muc::FileId file = sources.add_file("test.mu", "a b c d e f\n");
  muc::TokenStream tokens = muc::Lexer(sources, file, diag, 4).tokenize();
  bool reported = false;
  for (const muc::Diagnostic& diagnostic : diag.diagnostics()) {
    if (diagnostic.id == muc::DiagId::LexTooManyTokens) reported = true;
  }
  CHECK(reported);
  CHECK_EQ(tokens.tokens.size(), 5u);  // four tokens plus EOF
  CHECK_EQ(tokens.tokens.back().kind, muc::TokenKind::EndOfFile);
}
