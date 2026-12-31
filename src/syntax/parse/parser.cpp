// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      token cursor, parser construction, program/fragment entry, and error recovery
// not:       declaration, type, statement, and expression parsing
// pass:      syntax
// concept:   parser core

#include "syntax/parse/parser.hpp"
#include "syntax/parse/parser_detail.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"
#include "syntax/lex/lexer.hpp"

namespace muc {

using namespace parser_detail;

Parser::Parser(const TokenStream& tokens, const SourceManager& sources, StringInterner& interner,
               DiagnosticSink& diag, std::uint32_t max_nesting,
               const std::vector<std::string>& imported_types)
    : max_nesting_(max_nesting == 0 ? 1 : max_nesting), tokens_(tokens), sources_(sources),
      interner_(interner), diag_(diag) {
  program_.file = tokens.file;
  // Imported type names disambiguate `T[] x` / `T* p` from expressions at statement start.
  declared_types_.insert(imported_types.begin(), imported_types.end());
  // Same-unit forward type names must disambiguate local pointer/array declarators before
  // the declaration itself is parsed (S10/S15 allow declaration-order-independent types).
  const auto& all = tokens_.tokens;
  for (std::size_t i = 0; i + 1 < all.size(); ++i) {
    const TokenKind kind = all[i].kind;
    if (kind == TokenKind::KwStruct || kind == TokenKind::KwClass ||
        kind == TokenKind::KwEnum || kind == TokenKind::KwVariant ||
        kind == TokenKind::KwUnion || kind == TokenKind::KwInterface) {
      if (all[i + 1].kind == TokenKind::Identifier) {
        declared_types_.insert(std::string(sources_.text(all[i + 1].span)));
      }
    } else if (kind == TokenKind::Identifier &&
               sources_.text(all[i].span) == "type" &&
               i + 2 < all.size() && all[i + 1].kind == TokenKind::Identifier &&
               all[i + 2].kind == TokenKind::Equal) {
      declared_types_.insert(std::string(sources_.text(all[i + 1].span)));
    }
  }
}

bool Parser::enter_nesting() {
  if (nesting_reported_) return false;
  if (++nesting_depth_ > max_nesting_) {
    error(peek(), DiagId::ParseNestingTooDeep,
          "nesting exceeds the " + std::to_string(max_nesting_) + "-level limit");
    nesting_reported_ = true;
    return false;
  }
  return true;
}

void Parser::leave_nesting() {
  if (nesting_depth_ > 0) --nesting_depth_;
}

const Token& Parser::peek(std::size_t ahead) const {
  const std::size_t index = pos_ + ahead;
  return index < tokens_.tokens.size() ? tokens_.tokens[index] : tokens_.tokens.back();
}

bool Parser::at(TokenKind kind) const { return peek().kind == kind; }

bool Parser::at_end() const { return at(TokenKind::EndOfFile); }

const Token& Parser::advance() {
  previous_ = pos_;
  if (pos_ + 1 < tokens_.tokens.size()) ++pos_;
  return tokens_.tokens[previous_];
}

bool Parser::match(TokenKind kind) {
  if (!at(kind)) return false;
  advance();
  return true;
}

const Token& Parser::previous_token() const { return tokens_.tokens[previous_]; }

bool Parser::expect(TokenKind kind, std::string_view what) {
  if (match(kind)) return true;
  error_expected(what);
  return false;
}

Span Parser::finish(Span start) const {
  return Span{start.file, start.begin, previous_token().span.end};
}

std::string_view Parser::token_text(const Token& token) const {
  return sources_.text(token.span);
}

Parser::ScopedTypeParams::ScopedTypeParams(
    Parser& parser, const std::vector<InternedString>& parameters,
    const StringInterner& interner)
    : parser_(parser) {
  parser_.saved_type_params_.push_back(parser_.scoped_type_params_);
  for (InternedString parameter : parameters) {
    parser_.scoped_type_params_.insert(std::string(interner.view(parameter)));
  }
}

Parser::ScopedTypeParams::~ScopedTypeParams() {
  parser_.scoped_type_params_ = std::move(parser_.saved_type_params_.back());
  parser_.saved_type_params_.pop_back();
}

InternedString Parser::intern(const Token& token) {
  const std::string_view text = token_text(token);
  if (text == "where" || text == "typeof") {
    error(token, DiagId::SemaUnsupported,
          "`" + std::string(text) +
              "` is reserved for a future extension and cannot be used as an identifier");
  }
  return interner_.intern(text);
}

void Parser::error(const Token& token, DiagId id, std::string message) {
  error(token.span, id, std::move(message));
}

void Parser::error(Span span, DiagId id, std::string message) {
  Diagnostic diagnostic = make_diagnostic(id, std::move(message));
  diagnostic.primary = span;
  diag_.report(std::move(diagnostic));
}

void Parser::check_directive_split(std::size_t begin, std::size_t end, const char* what) {
  if (begin >= tokens_.tokens.size()) return;
  if (end > tokens_.tokens.size()) end = tokens_.tokens.size();
  if (begin >= end) return;
  const std::uint32_t arm = tokens_.tokens[begin].directive_arm;
  for (std::size_t i = begin + 1; i < end; ++i) {
    if (tokens_.tokens[i].directive_arm != arm) {
      error(tokens_.tokens[i], DiagId::DirectiveError,
            std::string("'#if' cannot split ") + what + " (18 S18.4.R02)");
      return;
    }
  }
}

void Parser::check_directive_statement(std::size_t begin, std::size_t end,
                                       const char* what) {
  if (begin >= tokens_.tokens.size() || begin >= end) return;
  if (end > tokens_.tokens.size()) end = tokens_.tokens.size();
  std::size_t last = end;
  if (last > begin && tokens_.tokens[last - 1].kind == TokenKind::Semicolon) --last;
  if (last <= begin) return;
  const std::uint32_t arm = tokens_.tokens[begin].directive_arm;
  if (tokens_.tokens[last - 1].directive_arm != arm) {
    error(tokens_.tokens[last - 1], DiagId::DirectiveError,
          std::string("'#if' cannot split ") + what + " (18 S18.4.R02)");
  }
}

void Parser::check_match_conditional_arms(std::size_t open_index,
                                          std::size_t close_index) {
  if (open_index >= tokens_.tokens.size() || close_index >= tokens_.tokens.size() ||
      open_index >= close_index) {
    return;
  }
  const Span& open = tokens_.tokens[open_index].span;
  const Span& close = tokens_.tokens[close_index].span;
  for (const Span& empty : tokens_.empty_directive_arms) {
    if (empty.file != open.file || empty.begin <= open.end || empty.end >= close.begin) {
      continue;
    }
    int depth = 0;
    for (std::size_t i = open_index + 1; i < close_index; ++i) {
      const Token& token = tokens_.tokens[i];
      if (token.span.begin >= empty.begin) break;
      if (token.kind == TokenKind::LBrace) ++depth;
      else if (token.kind == TokenKind::RBrace) --depth;
    }
    if (depth == 0) {
      error(tokens_.tokens[close_index], DiagId::DirectiveError,
            "'#if' in a match arm list must contain at least one complete arm "
            "(18 S18.4.R02)");
      return;
    }
  }
}

void Parser::check_directive_boundary(const Token& left, const Token& right,
                                      const char* what) {
  if (left.directive_arm != right.directive_arm) {
    error(right, DiagId::DirectiveError,
          std::string("'#if' cannot split ") + what + " (18 S18.4.R02)");
  }
}

Parser::DirectiveSplitGuard::DirectiveSplitGuard(Parser& parser, std::size_t begin,
                                                 const char* what,
                                                 std::size_t extra_after)
    : parser(parser), begin(begin), what(what), extra_after(extra_after) {}

Parser::DirectiveSplitGuard::~DirectiveSplitGuard() {
  parser.check_directive_split(begin, parser.pos_ + extra_after, what);
}

Parser::DirectiveStatementGuard::DirectiveStatementGuard(Parser& parser, std::size_t begin,
                                                         const char* what)
    : parser(parser), begin(begin), what(what) {}

Parser::DirectiveStatementGuard::~DirectiveStatementGuard() {
  parser.check_directive_statement(begin, parser.pos_, what);
}

void Parser::error_expected(std::string_view what) {
  if (peek().kind == TokenKind::PlusPlus || peek().kind == TokenKind::MinusMinus) {
    // Postfix `++`/`--` is only a statement; reaching an expectation here means it was
    // used where a value is required (04).
    error(peek(), DiagId::ParseUnexpectedToken,
          "'++'/'--' has no value and cannot appear in an expression");
    return;
  }
  error(peek(), DiagId::ParseExpectedToken,
        "expected " + std::string(what) + ", found " + std::string(token_kind_name(peek().kind)));
}

ast::Program Parser::parse_program() {
  bool first_item = true;
  while (!at_end()) {
    unit_header_allowed_ = first_item;
    const std::size_t before = pos_;
    parse_top_item();
    if (pos_ == before) advance();
    first_item = false;
  }
  return std::move(program_);
}

ast::Expr* Parser::parse_fragment(Span range) {
  const TokenStream tokens = Lexer(sources_, range, diag_).tokenize();
  Parser sub(tokens, sources_, interner_, diag_, max_nesting_);
  sub.nesting_depth_ = nesting_depth_;
  ast::Expr* expression = sub.parse_expression();
  if (!sub.at_end()) sub.error_expected("the end of the interpolated expression");
  program_.embedded_programs.push_back(
      std::make_shared<ast::Program>(std::move(sub.program_)));
  return expression;
}

void Parser::skip_top_item() {
  int depth = 0;
  while (!at_end()) {
    const TokenKind kind = peek().kind;
    if (kind == TokenKind::LBrace) {
      ++depth;
      advance();
      continue;
    }
    if (kind == TokenKind::RBrace) {
      advance();
      if (depth > 0) --depth;
      if (depth == 0) return;
      continue;
    }
    if (kind == TokenKind::Semicolon && depth == 0) {
      advance();
      return;
    }
    advance();
  }
}

void Parser::skip_statement() {
  int depth = 0;
  while (!at_end()) {
    const TokenKind kind = peek().kind;
    if (kind == TokenKind::LBrace) {
      ++depth;
      advance();
      continue;
    }
    if (kind == TokenKind::RBrace) {
      if (depth == 0) return;  // leave the enclosing block's '}' for parse_block
      --depth;
      advance();
      if (depth == 0) return;
      continue;
    }
    if (kind == TokenKind::Semicolon && depth == 0) {
      advance();
      return;
    }
    advance();
  }
}
}  // namespace muc
