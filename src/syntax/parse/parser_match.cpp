// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      for-in and match statement/expression parsing
// not:       ordinary statements and expressions
// pass:      syntax
// concept:   match statements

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

// Resynchronizes after a malformed match arm: rewind to the arm start and skip past the
// arm's header (its top-level ':') and body statement/block, or past a top-level ';'. Stops
// before the match's closing '}' so the arms loop can end normally instead of letting the
// remaining arm text leak into the enclosing function.
void Parser::recover_match_arm(std::size_t arm_begin) {
  pos_ = arm_begin;
  pending_greater_ = 0;
  int depth = 0;
  while (!at_end()) {
    const TokenKind kind = peek().kind;
    if (kind == TokenKind::LParen || kind == TokenKind::LBracket || kind == TokenKind::LBrace) {
      ++depth;
      advance();
      continue;
    }
    if (kind == TokenKind::RParen || kind == TokenKind::RBracket) {
      if (depth > 0) --depth;
      advance();
      continue;
    }
    if (kind == TokenKind::RBrace) {
      if (depth == 0) return;
      --depth;
      advance();
      continue;
    }
    if (depth == 0 && kind == TokenKind::Colon) {
      advance();
      break;  // header ended; skip the body below
    }
    if (depth == 0 && kind == TokenKind::Semicolon) {
      advance();
      return;
    }
    advance();
  }
  if (at_end()) return;
  if (at(TokenKind::LBrace)) {
    int body_depth = 1;
    advance();  // '{'
    while (!at_end() && body_depth > 0) {
      if (at(TokenKind::LBrace)) ++body_depth;
      else if (at(TokenKind::RBrace)) --body_depth;
      advance();
    }
    return;
  }
  skip_statement();
}

ast::Stmt* Parser::parse_for_in_statement(bool is_para, ast::Expr** para_value) {
  const Span start = peek().span;
  advance();  // 'for'

  bool by_move = false;
  bool by_reference = false;
  bool is_const_ref = false;
  if (match(TokenKind::KwMove)) {
    by_move = true;
    if (match(TokenKind::KwRef)) {
      error(peek(), DiagId::SemaUnsupported,
            "a for-in binding cannot be both move and ref");
    }
  } else if (match(TokenKind::KwRef)) {
    by_reference = true;
  } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
    advance();
    advance();
    by_reference = true;
    is_const_ref = true;
  }

  InternedString index_name;
  InternedString value_name;
  if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::Comma) {
    index_name = intern(advance());
    advance();  // ','
  }
  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken, "expected a for-in binding name");
    skip_statement();
    return nullptr;
  }
  value_name = intern(advance());

  if (!expect(TokenKind::KwIn, "'in'")) {
    skip_statement();
    return nullptr;
  }
  ast::Expr* iterable = parse_expression();
  if (iterable == nullptr) {
    skip_statement();
    return nullptr;
  }
  ast::Expr* range_end = nullptr;
  bool range_inclusive = false;
  if (match(TokenKind::DotDot)) {
    range_end = parse_expression();
  } else if (match(TokenKind::DotDotEqual)) {
    range_end = parse_expression();
    range_inclusive = true;
  }
  if (range_end == nullptr && (at(TokenKind::DotDot) || at(TokenKind::DotDotEqual))) {
    advance();
  }
  ast::Expr* step = nullptr;
  if (at(TokenKind::Identifier) && token_text(peek()) == "step") {
    advance();
    step = parse_expression();
  }
  ast::Expr* trailing_value = nullptr;
  ast::BlockStmt* body = nullptr;
  if (is_para) {
    body = parse_para_for_body(para_value != nullptr ? &trailing_value : nullptr);
  } else {
    if (!at(TokenKind::LBrace)) {
      error_expected("'{' after the for-in header");
      skip_statement();
      return nullptr;
    }
    body = parse_block();
  }
  if (body == nullptr) return nullptr;
  auto* lowered = program_.make<ast::ForInStmt>(
      finish(start), index_name, value_name, iterable, step, body, by_reference, is_const_ref);
  lowered->range_end = range_end;
  lowered->range_inclusive = range_inclusive;
  lowered->by_move = by_move;
  lowered->is_para = is_para;
  lowered->para_value = trailing_value;
  if (para_value != nullptr) *para_value = trailing_value;
  return lowered;
}

ast::BlockStmt* Parser::parse_para_for_body(ast::Expr** para_value) {
  if (!at(TokenKind::LBrace)) {
    error_expected("'{' after the para for header");
    skip_statement();
    return nullptr;
  }
  ast::BlockStmt* block = parse_block(para_value != nullptr);
  if (block == nullptr) return nullptr;
  if (para_value != nullptr && !block->stmts.empty() &&
      block->stmts.back()->kind == ast::NodeKind::ExprStmt) {
    *para_value = static_cast<ast::ExprStmt*>(block->stmts.back())->expr;
    block->stmts.pop_back();
  }
  return block;
}

bool Parser::parse_match_arm_body(ast::MatchArmAst& arm, bool expression_context) {
  if (at(TokenKind::LBrace)) {
    arm.body = parse_block(expression_context);
    return arm.body != nullptr;
  }
  if (expression_context && at(TokenKind::KwIf)) {
    const Span start = peek().span;
    ast::Expr* expr = parse_if_expression();
    if (expr == nullptr) return false;
    (void)match(TokenKind::Semicolon);
    arm.single = program_.make<ast::ExprStmt>(finish(start), expr);
    return true;
  }
  const bool saved_elision = allow_trailing_semicolon_elision_;
  allow_trailing_semicolon_elision_ = false;
  arm.single = parse_statement();
  allow_trailing_semicolon_elision_ = saved_elision;
  return arm.single != nullptr;
}

ast::Stmt* Parser::parse_match_statement() {
  const Span start = peek().span;
  advance();  // 'match'
  const bool moving = match(TokenKind::KwMove);
  ast::Expr* scrutinee = parse_expression();
  if (moving && scrutinee != nullptr) {
    scrutinee = make_unary(scrutinee->span, ast::UnaryOp::Move, scrutinee);
  }
  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_statement();
    return nullptr;
  }
  const std::size_t open_index = pos_ - 1;

  std::vector<ast::MatchArmAst> arms;
  while (!at(TokenKind::RBrace) && !at_end()) {
    ast::MatchArmAst arm;
    arm.span = peek().span;
    const std::size_t arm_begin = pos_;
    const std::uint32_t arm_id = peek().directive_arm;
    const bool else_spelling =
        at(TokenKind::KwElse) ||
        (at(TokenKind::Identifier) && token_text(peek()) == "else");
    const bool wildcard =
        else_spelling || (at(TokenKind::Identifier) && token_text(peek()) == "_");
    if (wildcard) {
      advance();
      arm.pattern = nullptr;
      arm.is_else = else_spelling;
    } else {
      bool type_pattern = false;
      if (at_primitive_type() || at(TokenKind::Identifier)) {
        const std::size_t saved = pos_;
        ast::TypeExpr* pattern_type = parse_type();
        const bool named_declared =
            pattern_type != nullptr &&
            pattern_type->kind == ast::NodeKind::NamedType &&
            declared_types_.contains(std::string(interner_.view(
                static_cast<const ast::NamedType&>(*pattern_type).name)));
        if (pattern_type != nullptr && named_declared &&
            (at(TokenKind::Colon) || at(TokenKind::KwIf))) {
          // Bare class/interface type pattern `B:` (no binding).
          arm.pattern = program_.make<ast::TypePatternExpr>(
              finish(pattern_type->span), pattern_type, InternedString{});
          type_pattern = true;
        } else if (pattern_type != nullptr && at(TokenKind::Identifier) &&
            (peek(1).kind == TokenKind::Colon || peek(1).kind == TokenKind::KwIf)) {
          const Token& binding_token = peek();
          InternedString binding;
          if (token_text(binding_token) != "_") binding = intern(advance());
          else advance();
          arm.pattern = program_.make<ast::TypePatternExpr>(
              finish(binding_token.span), pattern_type, binding);
          type_pattern = true;
        }
        if (!type_pattern) {
          pos_ = saved;
          pending_greater_ = 0;
        }
      }
      if (!type_pattern) {
        // Patterns stop below the conditional level so `pattern if guard:` stays unambiguous.
        arm.pattern = parse_or();
        if (arm.pattern == nullptr) {
          recover_match_arm(arm_begin);
          continue;
        }
      }
      if (at(TokenKind::DotDot) || at(TokenKind::DotDotEqual)) {
        const bool inclusive = at(TokenKind::DotDotEqual);
        advance();
        ast::Expr* end = parse_or();
        if (end == nullptr) {
          recover_match_arm(arm_begin);
          continue;
        }
        arm.pattern = program_.make<ast::RangePatternExpr>(
            arm.pattern->span, arm.pattern, end, inclusive);
      }
    }
    check_directive_split(arm_begin, pos_, "a match pattern");
    const std::uint32_t header_arm = tokens_.tokens[arm_begin].directive_arm;
    bool guard_split = false;
    if (match(TokenKind::KwIf)) {
      const std::uint32_t if_arm = tokens_.tokens[pos_ - 1].directive_arm;
      const std::size_t guard_begin = pos_;
      if (at(TokenKind::LBrace)) {
        error(peek(), DiagId::ParseUnexpectedToken,
              "a match guard must be an expression; a block is not allowed after 'if'");
        recover_match_arm(arm_begin);
        continue;
      }
      arm.guard = parse_expression();
      if (arm.guard == nullptr) {
        recover_match_arm(arm_begin);
        continue;
      }
      if (if_arm != header_arm ||
          (pos_ > guard_begin &&
           tokens_.tokens[guard_begin].directive_arm != if_arm)) {
        guard_split = true;
      }
    }
    const std::size_t colon_begin = pos_;
    if (!expect(TokenKind::Colon, "':'")) {
      recover_match_arm(arm_begin);
      continue;
    }
    const std::uint32_t colon_arm = tokens_.tokens[pos_ - 1].directive_arm;
    if (guard_split || colon_arm != header_arm ||
        (colon_begin > 0 && tokens_.tokens[colon_begin - 1].directive_arm != colon_arm)) {
      error(tokens_.tokens[colon_begin], DiagId::DirectiveError,
            "'#if' cannot split a match arm header (18 S18.4.R02)");
    }
    const std::size_t body_begin = pos_;
    if (!parse_match_arm_body(arm, false)) {
      recover_match_arm(arm_begin);
      continue;
    }
    if (body_begin < pos_ && tokens_.tokens[body_begin].directive_arm != arm_id) {
      error(tokens_.tokens[body_begin], DiagId::DirectiveError,
            "'#if' cannot split a match arm body (18 S18.4.R02)");
      skip_statement();
      continue;
    }
    arms.push_back(arm);
  }
  check_match_conditional_arms(open_index, pos_);
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_statement();
    return nullptr;
  }
  if (scrutinee == nullptr) return nullptr;
  return program_.make<ast::MatchStmt>(finish(start), scrutinee, std::move(arms));
}

ast::Expr* Parser::parse_match_expression() {
  const Span start = peek().span;
  advance();  // 'match'
  const bool moving = match(TokenKind::KwMove);
  ast::Expr* scrutinee = parse_expression();
  if (moving && scrutinee != nullptr) {
    scrutinee = make_unary(scrutinee->span, ast::UnaryOp::Move, scrutinee);
  }
  if (scrutinee == nullptr) return nullptr;
  if (!expect(TokenKind::LBrace, "'{'")) return nullptr;
  const std::size_t open_index = pos_ - 1;

  std::vector<ast::MatchArmAst> arms;
  while (!at(TokenKind::RBrace) && !at_end()) {
    ast::MatchArmAst arm;
    arm.span = peek().span;
    const std::size_t arm_begin = pos_;
    const std::uint32_t arm_id = peek().directive_arm;
    const bool else_spelling =
        at(TokenKind::KwElse) ||
        (at(TokenKind::Identifier) && token_text(peek()) == "else");
    const bool wildcard =
        else_spelling || (at(TokenKind::Identifier) && token_text(peek()) == "_");
    if (wildcard) {
      advance();
      arm.pattern = nullptr;
      arm.is_else = else_spelling;
    } else {
      bool type_pattern = false;
      if (at_primitive_type() || at(TokenKind::Identifier)) {
        const std::size_t saved = pos_;
        ast::TypeExpr* pattern_type = parse_type();
        const bool named_declared =
            pattern_type != nullptr &&
            pattern_type->kind == ast::NodeKind::NamedType &&
            declared_types_.contains(std::string(interner_.view(
                static_cast<const ast::NamedType&>(*pattern_type).name)));
        if (pattern_type != nullptr && named_declared &&
            (at(TokenKind::Colon) || at(TokenKind::KwIf))) {
          // Bare class/interface type pattern `B:` (no binding).
          arm.pattern = program_.make<ast::TypePatternExpr>(
              finish(pattern_type->span), pattern_type, InternedString{});
          type_pattern = true;
        } else if (pattern_type != nullptr && at(TokenKind::Identifier) &&
            (peek(1).kind == TokenKind::Colon || peek(1).kind == TokenKind::KwIf)) {
          const Token& binding_token = peek();
          InternedString binding;
          if (token_text(binding_token) != "_") binding = intern(advance());
          else advance();
          arm.pattern = program_.make<ast::TypePatternExpr>(
              finish(binding_token.span), pattern_type, binding);
          type_pattern = true;
        }
        if (!type_pattern) {
          pos_ = saved;
          pending_greater_ = 0;
        }
      }
      if (!type_pattern) {
        arm.pattern = parse_or();
        if (arm.pattern == nullptr) {
          recover_match_arm(arm_begin);
          continue;
        }
      }
      if (at(TokenKind::DotDot) || at(TokenKind::DotDotEqual)) {
        const bool inclusive = at(TokenKind::DotDotEqual);
        advance();
        ast::Expr* end = parse_or();
        if (end == nullptr) {
          recover_match_arm(arm_begin);
          continue;
        }
        arm.pattern = program_.make<ast::RangePatternExpr>(
            arm.pattern->span, arm.pattern, end, inclusive);
      }
    }
    check_directive_split(arm_begin, pos_, "a match pattern");
    const std::uint32_t header_arm = tokens_.tokens[arm_begin].directive_arm;
    bool guard_split = false;
    if (match(TokenKind::KwIf)) {
      const std::uint32_t if_arm = tokens_.tokens[pos_ - 1].directive_arm;
      const std::size_t guard_begin = pos_;
      if (at(TokenKind::LBrace)) {
        error(peek(), DiagId::ParseUnexpectedToken,
              "a match guard must be an expression; a block is not allowed after 'if'");
        recover_match_arm(arm_begin);
        continue;
      }
      arm.guard = parse_expression();
      if (arm.guard == nullptr) {
        recover_match_arm(arm_begin);
        continue;
      }
      if (if_arm != header_arm ||
          (pos_ > guard_begin &&
           tokens_.tokens[guard_begin].directive_arm != if_arm)) {
        guard_split = true;
      }
    }
    const std::size_t colon_begin = pos_;
    if (!expect(TokenKind::Colon, "':'")) {
      recover_match_arm(arm_begin);
      continue;
    }
    const std::uint32_t colon_arm = tokens_.tokens[pos_ - 1].directive_arm;
    if (guard_split || colon_arm != header_arm ||
        (colon_begin > 0 && tokens_.tokens[colon_begin - 1].directive_arm != colon_arm)) {
      error(tokens_.tokens[colon_begin], DiagId::DirectiveError,
            "'#if' cannot split a match arm header (18 S18.4.R02)");
    }
    const std::size_t body_begin = pos_;
    if (!parse_match_arm_body(arm, true)) {
      recover_match_arm(arm_begin);
      continue;
    }
    if (body_begin < pos_ && tokens_.tokens[body_begin].directive_arm != arm_id) {
      error(tokens_.tokens[body_begin], DiagId::DirectiveError,
            "'#if' cannot split a match arm body (18 S18.4.R02)");
      skip_statement();
      continue;
    }
    arms.push_back(arm);
  }
  check_match_conditional_arms(open_index, pos_);
  if (!expect(TokenKind::RBrace, "'}'")) return nullptr;
  return program_.make<ast::MatchExpr>(finish(start), scrutinee, std::move(arms));
}
}  // namespace muc
