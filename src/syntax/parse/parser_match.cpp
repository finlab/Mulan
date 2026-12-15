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
    body = parse_para_for_body(&trailing_value);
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
  const Span start = peek().span;
  if (!expect(TokenKind::LBrace, "'{' after the para for header")) return nullptr;
  auto* block = program_.make<ast::BlockStmt>(start);
  while (!at(TokenKind::RBrace) && !at_end()) {
    const std::size_t before = pos_;
    bool statement_start = at(TokenKind::LBrace) || at_decl_statement();
    if (at(TokenKind::Identifier) && token_text(peek()) == "lock" &&
        peek(1).kind == TokenKind::LBrace) {
      statement_start = true;
    }
    switch (peek().kind) {
      case TokenKind::KwReturn:
      case TokenKind::KwIf:
      case TokenKind::KwWhile:
      case TokenKind::KwFor:
      case TokenKind::KwUnsafe:
      case TokenKind::KwMatch:
      case TokenKind::KwBreak:
      case TokenKind::KwContinue:
      case TokenKind::KwTry:
      case TokenKind::KwThrow:
      case TokenKind::KwPara:
      case TokenKind::KwStatic:
      case TokenKind::Hash:
        statement_start = true;
        break;
      default: break;
    }
    if (statement_start) {
      ast::Stmt* statement = parse_statement();
      if (statement != nullptr) block->stmts.push_back(statement);
      if (pos_ == before) advance();
      continue;
    }
    ast::Stmt* statement = parse_expr_statement(false);
    if (statement == nullptr) {
      if (pos_ == before) advance();
      continue;
    }
    if (match(TokenKind::Semicolon)) {
      block->stmts.push_back(statement);
      continue;
    }
    if (at(TokenKind::RBrace) && statement->kind == ast::NodeKind::ExprStmt) {
      if (para_value != nullptr) {
        *para_value = static_cast<ast::ExprStmt*>(statement)->expr;
      }
      break;
    }
    error(peek(), DiagId::ParseExpectedToken,
          "expected ';' after an expression in a 'para for' body");
    break;
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    block->span = finish(start);
    return block;
  }
  block->span = finish(start);
  return block;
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

  std::vector<ast::MatchArmAst> arms;
  while (!at(TokenKind::RBrace) && !at_end()) {
    ast::MatchArmAst arm;
    arm.span = peek().span;
    const bool wildcard =
        at(TokenKind::KwElse) ||
        (at(TokenKind::Identifier) &&
         (token_text(peek()) == "_" || token_text(peek()) == "else"));
    if (wildcard) {
      advance();
      arm.pattern = nullptr;
    } else {
      bool type_pattern = false;
      if (at_primitive_type() || at(TokenKind::Identifier)) {
        const std::size_t saved = pos_;
        ast::TypeExpr* pattern_type = parse_type();
        if (pattern_type != nullptr && at(TokenKind::Identifier) &&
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
          skip_statement();
          continue;
        }
      }
      if (at(TokenKind::DotDot) || at(TokenKind::DotDotEqual)) {
        const bool inclusive = at(TokenKind::DotDotEqual);
        advance();
        ast::Expr* end = parse_or();
        if (end == nullptr) {
          skip_statement();
          continue;
        }
        arm.pattern = program_.make<ast::RangePatternExpr>(
            arm.pattern->span, arm.pattern, end, inclusive);
      }
    }
    if (match(TokenKind::KwIf)) {
      arm.guard = parse_expression();
      if (arm.guard == nullptr) {
        skip_statement();
        continue;
      }
    }
    if (!expect(TokenKind::Colon, "':'")) {
      skip_statement();
      continue;
    }
    if (!at(TokenKind::LBrace)) {
      error_expected("'{' for a match arm");
      skip_statement();
      continue;
    }
    arm.body = parse_block();
    arms.push_back(arm);
  }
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

  std::vector<ast::MatchArmAst> arms;
  while (!at(TokenKind::RBrace) && !at_end()) {
    ast::MatchArmAst arm;
    arm.span = peek().span;
    const bool wildcard =
        at(TokenKind::KwElse) ||
        (at(TokenKind::Identifier) &&
         (token_text(peek()) == "_" || token_text(peek()) == "else"));
    if (wildcard) {
      advance();
      arm.pattern = nullptr;
    } else {
      bool type_pattern = false;
      if (at_primitive_type() || at(TokenKind::Identifier)) {
        const std::size_t saved = pos_;
        ast::TypeExpr* pattern_type = parse_type();
        if (pattern_type != nullptr && at(TokenKind::Identifier) &&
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
          skip_statement();
          continue;
        }
      }
      if (at(TokenKind::DotDot) || at(TokenKind::DotDotEqual)) {
        const bool inclusive = at(TokenKind::DotDotEqual);
        advance();
        ast::Expr* end = parse_or();
        if (end == nullptr) {
          skip_statement();
          continue;
        }
        arm.pattern = program_.make<ast::RangePatternExpr>(
            arm.pattern->span, arm.pattern, end, inclusive);
      }
    }
    if (match(TokenKind::KwIf)) {
      arm.guard = parse_expression();
      if (arm.guard == nullptr) {
        skip_statement();
        continue;
      }
    }
    if (!expect(TokenKind::Colon, "':'")) {
      skip_statement();
      continue;
    }
    arm.value = parse_expression();
    if (arm.value == nullptr) {
      skip_statement();
      continue;
    }
    if (!expect(TokenKind::Semicolon, "';'")) {
      skip_statement();
      continue;
    }
    arms.push_back(arm);
  }
  if (!expect(TokenKind::RBrace, "'}'")) return nullptr;
  return program_.make<ast::MatchExpr>(finish(start), scrutinee, std::move(arms));
}
}  // namespace muc
