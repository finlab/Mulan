// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      expression parsing (precedence climb, postfix, primary, literals)
// not:       statement parsing
// pass:      syntax
// concept:   expressions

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

namespace {

bool is_relational_op(ast::BinaryOp op) {
  return op == ast::BinaryOp::Less || op == ast::BinaryOp::LessEqual ||
         op == ast::BinaryOp::Greater || op == ast::BinaryOp::GreaterEqual;
}

bool is_equality_op(ast::BinaryOp op) {
  return op == ast::BinaryOp::Equal || op == ast::BinaryOp::NotEqual;
}

bool is_comparison_node(const ast::Expr* expr) {
  if (expr == nullptr) return false;
  if (expr->kind == ast::NodeKind::Is) return true;
  if (expr->kind != ast::NodeKind::Binary) return false;
  return is_relational_op(static_cast<const ast::BinaryExpr*>(expr)->op) ||
         is_equality_op(static_cast<const ast::BinaryExpr*>(expr)->op);
}

bool is_comparison_token(TokenKind kind) {
  switch (kind) {
    case TokenKind::Less:
    case TokenKind::LessEqual:
    case TokenKind::Greater:
    case TokenKind::GreaterEqual:
    case TokenKind::EqualEqual:
    case TokenKind::BangEqual:
    case TokenKind::KwIs: return true;
    default: return false;
  }
}

constexpr const char* kChainedComparisonError =
    "comparison operators cannot be chained; combine comparisons with 'and'";

}  // namespace

ast::Expr* Parser::parse_expression() {
  NestingGuard guard(*this);
  if (!guard.ok()) return nullptr;
  return parse_or();
}

ast::Expr* Parser::parse_or() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_and();
  while (match(TokenKind::KwOr)) {
    ast::Expr* rhs = parse_and();
    lhs = make_binary(finish(start), ast::BinaryOp::LogicalOr, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_and() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_not();
  while (match(TokenKind::KwAnd)) {
    ast::Expr* rhs = parse_not();
    lhs = make_binary(finish(start), ast::BinaryOp::LogicalAnd, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_not() {
  const Span start = peek().span;
  if (match(TokenKind::KwNot)) {
    NestingGuard guard(*this);
    if (!guard.ok()) return nullptr;
    ast::Expr* operand = parse_not();
    return make_unary(finish(start), ast::UnaryOp::LogicalNot, operand);
  }
  return parse_equality();
}

void Parser::consume_chained_comparison_tail() {
  while (!at_end()) {
    if (match(TokenKind::KwIs)) {
      if (parse_type() == nullptr) break;
      if (match(TokenKind::LParen)) {
        while (!at_end() && !at(TokenKind::RParen)) advance();
        match(TokenKind::RParen);
      } else if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::LBrace) {
        advance();
      }
      continue;
    }
    if (!is_comparison_token(peek().kind)) break;
    advance();
    if (parse_bit_or() == nullptr) break;
  }
}

ast::Expr* Parser::parse_equality() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_relational();
  if (lhs == nullptr) return nullptr;
  const auto equality = comparison_op(peek().kind);
  if (!equality.has_value() || !is_equality_op(*equality)) return lhs;
  const Token op_token = peek();
  const ast::BinaryOp op = *equality;
  if (is_comparison_node(lhs)) {
    error(op_token, DiagId::ParseUnexpectedToken, kChainedComparisonError);
    consume_chained_comparison_tail();
    return lhs;
  }
  advance();
  ast::Expr* rhs = parse_relational();
  if (rhs == nullptr) return lhs;
  if (is_comparison_node(rhs)) {
    error(rhs->span, DiagId::ParseUnexpectedToken, kChainedComparisonError);
  }
  lhs = make_binary(finish(start), op, lhs, rhs);
  if (is_comparison_token(peek().kind)) {
    error(peek(), DiagId::ParseUnexpectedToken, kChainedComparisonError);
    consume_chained_comparison_tail();
  }
  return lhs;
}

ast::Expr* Parser::parse_relational() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_bit_or();
  if (lhs == nullptr) return nullptr;
  if (match(TokenKind::KwIs)) {
    ast::TypeExpr* type = parse_type();
    if (type == nullptr) return lhs;
    auto* is_expr = program_.make<ast::IsExpr>(finish(start), lhs, type);
    // Binding forms: `v is Some(x)` / `v is Some(x, y)` and `o is C c` (S05.2).
    if (match(TokenKind::LParen)) {
      do {
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken, "expected a binding name");
          break;
        }
        is_expr->bindings.push_back(intern(advance()));
      } while (match(TokenKind::Comma));
      if (!expect(TokenKind::RParen, "')'")) return lhs;
    } else if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::LBrace) {
      is_expr->bindings.push_back(intern(advance()));
    }
    lhs = is_expr;
    if (is_comparison_token(peek().kind)) {
      error(peek(), DiagId::ParseUnexpectedToken, kChainedComparisonError);
      consume_chained_comparison_tail();
    }
    return lhs;
  }
  if (parsing_generic_value_arg_ && peek().kind == TokenKind::Greater) return lhs;
  const auto op = comparison_op(peek().kind);
  if (!op.has_value() || !is_relational_op(*op)) return lhs;
  advance();
  ast::Expr* rhs = parse_bit_or();
  lhs = make_binary(finish(start), *op, lhs, rhs);
  if (is_comparison_token(peek().kind)) {
    error(peek(), DiagId::ParseUnexpectedToken, kChainedComparisonError);
    consume_chained_comparison_tail();
  }
  return lhs;
}

ast::Expr* Parser::parse_bit_or() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_bit_xor();
  while (match(TokenKind::Pipe)) {
    ast::Expr* rhs = parse_bit_xor();
    lhs = make_binary(finish(start), ast::BinaryOp::BitOr, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_bit_xor() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_bit_and();
  while (match(TokenKind::Caret)) {
    ast::Expr* rhs = parse_bit_and();
    lhs = make_binary(finish(start), ast::BinaryOp::BitXor, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_bit_and() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_shift();
  while (match(TokenKind::Ampersand)) {
    ast::Expr* rhs = parse_shift();
    lhs = make_binary(finish(start), ast::BinaryOp::BitAnd, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_shift() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_additive();
  while (at(TokenKind::ShiftLeft) || at(TokenKind::ShiftRight)) {
    const ast::BinaryOp op =
        at(TokenKind::ShiftLeft) ? ast::BinaryOp::ShiftLeft : ast::BinaryOp::ShiftRight;
    advance();
    ast::Expr* rhs = parse_additive();
    lhs = make_binary(finish(start), op, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_additive() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_multiplicative();
  while (at(TokenKind::Plus) || at(TokenKind::Minus)) {
    const ast::BinaryOp op =
        at(TokenKind::Plus) ? ast::BinaryOp::Add : ast::BinaryOp::Subtract;
    advance();
    ast::Expr* rhs = parse_multiplicative();
    lhs = make_binary(finish(start), op, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_multiplicative() {
  const Span start = peek().span;
  ast::Expr* lhs = parse_unary();
  while (at(TokenKind::Star) || at(TokenKind::Slash) || at(TokenKind::Percent)) {
    ast::BinaryOp op = ast::BinaryOp::Multiply;
    if (at(TokenKind::Slash)) {
      op = ast::BinaryOp::Divide;
    } else if (at(TokenKind::Percent)) {
      op = ast::BinaryOp::Remainder;
    }
    advance();
    ast::Expr* rhs = parse_unary();
    lhs = make_binary(finish(start), op, lhs, rhs);
  }
  return lhs;
}

ast::Expr* Parser::parse_unary() {
  const Span start = peek().span;
  ast::UnaryOp op;
  bool has_op = true;
  switch (peek().kind) {
    case TokenKind::Minus: op = ast::UnaryOp::Negate; break;
    case TokenKind::Plus: op = ast::UnaryOp::Positive; break;
    case TokenKind::Tilde: op = ast::UnaryOp::BitNot; break;
    case TokenKind::Ampersand: op = ast::UnaryOp::AddressOf; break;
    case TokenKind::Star: op = ast::UnaryOp::Deref; break;
    case TokenKind::KwMove: op = ast::UnaryOp::Move; break;
    default: has_op = false; break;
  }
  if (!has_op) return parse_postfix();
  advance();
  NestingGuard guard(*this);
  if (!guard.ok()) return nullptr;
  ast::Expr* operand = parse_unary();
  return make_unary(finish(start), op, operand);
}

ast::Expr* Parser::parse_postfix() {
  const Span start = peek().span;
  const std::size_t expr_start = pos_;
  ast::Expr* expr = parse_primary();
  if (expr == nullptr) return nullptr;
  std::vector<ast::TypeExpr*> pending_type_args;
  std::vector<ast::Expr*> pending_value_args;
  bool reparsed_type_access = false;
  // Postfix chains build a left-deep tree in a loop with no parser recursion; the link
  // count bounds the depth every later AST traversal sees (the same limit as binary
  // chains, reported with the same diagnostic).
  std::size_t postfix_links = 0;
  const auto note_postfix_link = [&]() -> bool {
    if (++postfix_links >= max_nesting_) {
      Diagnostic diagnostic = make_diagnostic(
          DiagId::SemaUnsupported,
          "expression nesting exceeds the " + std::to_string(max_nesting_) + "-level limit");
      diagnostic.primary = finish(start);
      diag_.report(std::move(diagnostic));
      return false;
    }
    return true;
  };
  while (!at_end()) {
    if ((expr->kind == ast::NodeKind::Identifier ||
         expr->kind == ast::NodeKind::Field) &&
        !reparsed_type_access && generic_type_access_ahead()) {
      // `Type<Args>.method(...)`: reparse the base as a type, then let the normal
      // postfix loop attach the member access and call.
      pos_ = expr_start;
      pending_greater_ = 0;
      ast::TypeExpr* type = parse_type();
      if (type == nullptr) return nullptr;
      expr = program_.make<ast::TypeNameExpr>(finish(start), type);
      reparsed_type_access = true;
      continue;
    }
    if ((expr->kind == ast::NodeKind::Identifier ||
         expr->kind == ast::NodeKind::Field) &&
        generic_call_ahead()) {
      advance();  // '<'
        do {
          bool value_start = at(TokenKind::IntegerLiteral) ||
                             at(TokenKind::KwTrue) || at(TokenKind::KwFalse) ||
                             ((at(TokenKind::Minus) || at(TokenKind::Plus)) &&
                              (peek(1).kind == TokenKind::IntegerLiteral ||
                               peek(1).kind == TokenKind::Identifier));
          if (!value_start && at(TokenKind::Identifier)) {
            const std::string name(token_text(peek()));
            const bool value_call = peek(1).kind == TokenKind::LParen &&
                                    (name == "sizeof" || name == "alignof" ||
                                     name == "offsetof" || name == "get_define_int" ||
                                     name == "get_define_string");
            const TokenKind after = peek(1).kind;
            const bool value_operator =
                after == TokenKind::Plus || after == TokenKind::Minus ||
                after == TokenKind::Slash || after == TokenKind::Percent ||
                after == TokenKind::Pipe || after == TokenKind::Caret ||
                after == TokenKind::Ampersand;
            value_start = value_call || value_operator;
          }
          if (value_start) {
            const bool saved_value_arg = parsing_generic_value_arg_;
            parsing_generic_value_arg_ = true;
            ast::Expr* value = parse_expression();
            parsing_generic_value_arg_ = saved_value_arg;
            if (value == nullptr) break;
            pending_type_args.push_back(nullptr);
            pending_value_args.push_back(value);
            continue;
          }
        ast::TypeExpr* argument = parse_type();
        if (argument == nullptr) {
          if (nesting_reported_) return nullptr;
          break;
        }
        pending_type_args.push_back(argument);
        pending_value_args.push_back(nullptr);
      } while (match(TokenKind::Comma));
      if (!consume_greater()) {
        error_expected("'>'");
        return nullptr;
      }
      continue;
    }
    if (match(TokenKind::LParen)) {
      if (!note_postfix_link()) return nullptr;
      std::vector<ast::Expr*> args;
      std::vector<InternedString> arg_names;
      if (!at(TokenKind::RParen)) {
        do {
          InternedString name;
          if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::Equal) {
            name = intern(advance());
            advance();  // '='
          }
          ast::Expr* arg = parse_expression();
          if (arg == nullptr) break;
          args.push_back(arg);
          arg_names.push_back(name);
        } while (match(TokenKind::Comma));
      }
      if (!expect(TokenKind::RParen, "')'")) return nullptr;
      auto* call = program_.make<ast::CallExpr>(finish(start), expr, std::move(args));
      call->arg_names = std::move(arg_names);
      call->type_args = std::move(pending_type_args);
      pending_type_args.clear();
      call->value_args = std::move(pending_value_args);
      pending_value_args.clear();
      expr = call;
      continue;
    }
    if (match(TokenKind::LBracket)) {
      if (!note_postfix_link()) return nullptr;
      ast::Expr* index = parse_expression();
      if (index == nullptr) return nullptr;
      std::vector<ast::Expr*> extra_indices;
      while (match(TokenKind::Comma)) {
        ast::Expr* extra = parse_expression();
        if (extra == nullptr) return nullptr;
        extra_indices.push_back(extra);
      }
      if (!expect(TokenKind::RBracket, "']'")) return nullptr;
      auto* indexed = program_.make<ast::IndexExpr>(finish(start), expr, index);
      indexed->extra_indices = std::move(extra_indices);
      expr = indexed;
      continue;
    }
    if (at(TokenKind::Dot) || at(TokenKind::Arrow)) {
      if (!note_postfix_link()) return nullptr;
      const bool arrow = at(TokenKind::Arrow);
      const Span op_span = peek().span;
      advance();
      if (arrow && expr != nullptr && expr->kind == ast::NodeKind::This) {
        error(op_span, DiagId::SemaTypeMismatch,
              "'this' is a reference, not a pointer; use 'this.f'");
        return nullptr;
      }
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a field name after '.'");
        return nullptr;
      }
      const InternedString field = intern(advance());
      expr = program_.make<ast::FieldExpr>(finish(start), expr, field, arrow);
      continue;
    }
    if (match(TokenKind::KwAs)) {
      if (!note_postfix_link()) return nullptr;
      ast::TypeExpr* type = parse_type();
      if (type == nullptr) return nullptr;
      expr = program_.make<ast::CastExpr>(finish(start), expr, type);
      continue;
    }
    if (match(TokenKind::Question)) {
      if (!note_postfix_link()) return nullptr;
      expr = program_.make<ast::QuestionExpr>(finish(start), expr);
      continue;
    }
    break;
  }
  return expr;
}

bool Parser::sizeof_like_type_operand() const {
  // A builtin/qualified type spelling is a type operand; a value or a bare name is an
  // expression operand (the latter may still resolve to a type in sema).
  bool type_operand = false;
  switch (peek().kind) {
    case TokenKind::KwBool:
    case TokenKind::KwByte:
    case TokenKind::KwChar:
    case TokenKind::KwConst:
    case TokenKind::KwDouble:
    case TokenKind::KwFloat:
    case TokenKind::KwInt:
    case TokenKind::KwIsize:
    case TokenKind::KwLong:
    case TokenKind::KwSelf:
    case TokenKind::KwShort:
    case TokenKind::KwUInt:
    case TokenKind::KwULong:
    case TokenKind::KwUShort:
    case TokenKind::KwUsize:
    case TokenKind::KwVoid: type_operand = true; break;
    default: break;
  }
  // `sizeof(delegate (T) => R)`: a contextual delegate type operand.
  if (!type_operand && peek().kind == TokenKind::Identifier &&
      token_text(peek()) == "delegate" && peek(1).kind == TokenKind::LParen) {
    type_operand = true;
  }
  // `sizeof(Buf<3>)` / `sizeof(genx.slot.Buf<3>)`: a (unit-qualified) generic type
  // operand closes with `>` right before `)`. A `<` after a dotted name path is
  // otherwise an expression comparison, so the matching `>` must be scanned.
  if (!type_operand) {
    const auto& tokens = tokens_.tokens;
    std::size_t name = pos_;
    while (name + 2 < tokens.size() &&
           tokens[name].kind == TokenKind::Identifier &&
           tokens[name + 1].kind == TokenKind::Dot &&
           tokens[name + 2].kind == TokenKind::Identifier) {
      name += 2;
    }
    // `sizeof(S*)` / `sizeof(u.S*)`: a dotted name followed by a pointer suffix is a type
    // operand (an expression cannot continue with `*` and no operand before `)`).
    if (!type_operand && name + 1 < tokens.size() &&
        tokens[name].kind == TokenKind::Identifier &&
        tokens[name + 1].kind == TokenKind::Star) {
      type_operand = true;
    }
    if (name + 1 < tokens.size() &&
        tokens[name].kind == TokenKind::Identifier &&
        tokens[name + 1].kind == TokenKind::Less) {
      int angle_depth = 0;
      for (std::size_t i = name + 1; i < tokens.size(); ++i) {
        const TokenKind kind = tokens[i].kind;
        if (kind == TokenKind::Less) {
          ++angle_depth;
        } else if (kind == TokenKind::Greater) {
          --angle_depth;
        } else if (kind == TokenKind::ShiftRight) {
          angle_depth -= 2;
        }
        if (angle_depth <= 0) {
          type_operand = i + 1 < tokens.size() &&
                         tokens[i + 1].kind == TokenKind::RParen;
          break;
        }
        if (kind == TokenKind::RParen || kind == TokenKind::Semicolon) break;
      }
    }
  }
  return type_operand;
}

ast::Expr* Parser::parse_primary() {
  const Token& token = peek();
  switch (token.kind) {
    case TokenKind::IntegerLiteral:
      advance();
      return program_.make<ast::IntLiteral>(token.span, token.int_value, token_text(token),
                                            token.int_suffix);
    case TokenKind::FloatLiteral:
      advance();
      return program_.make<ast::FloatLiteral>(token.span, token.float_value, token_text(token),
                                              token.is_float32);
    case TokenKind::CharLiteral:
      advance();
      return program_.make<ast::CharLiteral>(token.span, token.char_value);
    case TokenKind::StringLiteral:
      advance();
      if (token.prefix == StringPrefix::F) {
        return parse_fstring(token, token_text(token));
      }
      return program_.make<ast::StringLiteral>(token.span, token_text(token), token.prefix,
                                               token.block_string, token.invalid_escape);
    case TokenKind::KwPara:
      return parse_para_expression();
    case TokenKind::KwIf: {
      error(token, DiagId::IfExprContext,
            "an if expression is only allowed as a local declaration initializer, "
            "a simple '=' assignment RHS, a return operand, or a final value statement");
      advance();
      return nullptr;
    }
    case TokenKind::KwUnsafe: {
      error(token, DiagId::UnsafeValueContext,
            "an unsafe value block is only allowed as a local declaration initializer, "
            "a simple '=' assignment RHS, or a return operand");
      advance();
      if (at(TokenKind::LBrace)) (void)parse_block();
      return nullptr;
    }
    case TokenKind::KwLambda:
      return parse_lambda_expression();
    case TokenKind::KwBool:
    case TokenKind::KwByte:
    case TokenKind::KwChar:
    case TokenKind::KwShort:
    case TokenKind::KwUShort:
    case TokenKind::KwInt:
    case TokenKind::KwUInt:
    case TokenKind::KwLong:
    case TokenKind::KwULong:
    case TokenKind::KwFloat:
    case TokenKind::KwDouble:
    case TokenKind::KwUsize:
    case TokenKind::KwIsize: {
      // `T()` default construction for builtin scalar type names. The type name is only
      // valid as the callee of a construction expression; reject bare uses like `int + 1`.
      if (peek(1).kind != TokenKind::LParen) {
        error(token, DiagId::ParseUnexpectedToken,
              "expected an expression, found " + std::string(token_kind_name(token.kind)));
        return nullptr;
      }
      const Span start = token.span;
      ast::TypeExpr* type = parse_type();
      if (type == nullptr) return nullptr;
      return program_.make<ast::TypeNameExpr>(finish(start), type);
    }
    case TokenKind::KwNew: {
      const Span start = peek().span;
      advance();
      ast::TypeExpr* type = parse_type();
      if (type == nullptr) return nullptr;
      std::vector<ast::Expr*> array_lengths;
      if (type->kind == ast::NodeKind::ArrayType) {
        // Unwrap `T[m,n,...]` into its dimension expressions; the bare element type stays.
        ast::TypeExpr* base = type;
        while (base->kind == ast::NodeKind::ArrayType) {
          auto* array_type = static_cast<ast::ArrayType*>(base);
          if (array_type->length == nullptr) {
            error(peek(), DiagId::ParseExpectedToken,
                  "'new T[]' needs explicit lengths, e.g. 'new T[n]' or 'new T[m,n]'");
            return nullptr;
          }
          array_lengths.push_back(static_cast<ast::Expr*>(array_type->length));
          base = array_type->element;
        }
        type = base;
      }
      std::vector<ast::Expr*> args;
      std::vector<InternedString> arg_names;
      if (match(TokenKind::LParen)) {
        if (!at(TokenKind::RParen)) {
          do {
            InternedString name;
            if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::Equal) {
              name = intern(advance());
              advance();
            }
            ast::Expr* arg = parse_expression();
            if (arg == nullptr) break;
            args.push_back(arg);
            arg_names.push_back(name);
          } while (match(TokenKind::Comma));
        }
        if (!expect(TokenKind::RParen, "')'")) return nullptr;
      }
      auto* expression =
          program_.make<ast::NewExpr>(finish(start), type, std::move(args),
                                      std::move(arg_names));
      expression->array_lengths = std::move(array_lengths);
      return expression;
    }
    case TokenKind::KwMatch: return parse_match_expression();
    case TokenKind::KwTrue:
    case TokenKind::KwFalse: {
      const bool value = token.kind == TokenKind::KwTrue;
      advance();
      return program_.make<ast::BoolLiteral>(token.span, value);
    }
    case TokenKind::KwNull:
      advance();
      return program_.make<ast::NullLiteral>(token.span);
    case TokenKind::KwThis:
      advance();
      return program_.make<ast::ThisExpr>(token.span);
    case TokenKind::KwSelf: {
      const Span start = token.span;
      ast::TypeExpr* type = parse_type();
      if (type == nullptr) return nullptr;
      return program_.make<ast::TypeNameExpr>(finish(start), type);
    }
    case TokenKind::KwRef: {
      const Span start = token.span;
      advance();
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a binding name after 'ref'");
        return nullptr;
      }
      const InternedString name = intern(advance());
      return program_.make<ast::BindingRefExpr>(finish(start), name, false);
    }
    case TokenKind::KwConst:
      if (peek(1).kind == TokenKind::KwRef && peek(2).kind == TokenKind::Identifier) {
        const Span start = token.span;
        advance();
        advance();
        const InternedString name = intern(advance());
        return program_.make<ast::BindingRefExpr>(finish(start), name, true);
      }
      break;
    case TokenKind::Identifier: {
      const std::string_view text = token_text(token);
      if (text == "offsetof" && peek(1).kind == TokenKind::LParen) {
        const Span start = token.span;
        advance();  // offsetof
        advance();  // '('
        ast::TypeExpr* type = parse_type();
        if (type == nullptr) return nullptr;
        if (!expect(TokenKind::Comma, "','")) return nullptr;
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken, "expected a field name in 'offsetof'");
          return nullptr;
        }
        const InternedString field = intern(advance());
        if (!expect(TokenKind::RParen, "')'")) return nullptr;
        return program_.make<ast::OffsetofExpr>(finish(start), type, field);
      }
      if (text == "typeof" && peek(1).kind == TokenKind::LParen) {
        const Span start = token.span;
        advance();  // typeof
        advance();  // '('
        if (sizeof_like_type_operand()) {
          ast::TypeExpr* type = parse_type();
          if (type == nullptr) return nullptr;
          if (!expect(TokenKind::RParen, "')'")) return nullptr;
          return program_.make<ast::TypeofTypeExpr>(finish(start), type);
        }
        ast::Expr* operand = parse_expression();
        if (operand == nullptr) return nullptr;
        if (!expect(TokenKind::RParen, "')'")) return nullptr;
        return program_.make<ast::TypeofExpr>(finish(start), operand);
      }
      if (text == "sizeof" || text == "alignof") {
        const Span start = token.span;
        const bool is_alignof = text == "alignof";
        advance();  // sizeof / alignof
        if (match(TokenKind::LParen)) {
          if (sizeof_like_type_operand()) {
            ast::TypeExpr* type = parse_type();
            if (type == nullptr) return nullptr;
            if (!expect(TokenKind::RParen, "')'")) return nullptr;
            return program_.make<ast::SizeofTypeExpr>(finish(start), is_alignof, type);
          }
          ast::Expr* operand = parse_expression();
          if (operand == nullptr) return nullptr;
          if (!expect(TokenKind::RParen, "')'")) return nullptr;
          return program_.make<ast::SizeofExpr>(finish(start), is_alignof, operand);
        }
        ast::Expr* operand = parse_unary();
        if (operand == nullptr) return nullptr;
        return program_.make<ast::SizeofExpr>(finish(start), is_alignof, operand);
      }
      const InternedString name = intern(token);
      advance();
      return program_.make<ast::IdentifierExpr>(token.span, name);
    }
    case TokenKind::LParen: {
      const Span start = token.span;
      advance();
      ast::Expr* inner = parse_expression();
      if (inner == nullptr) {
        // After a nesting-limit error, one "expected ')'" per enclosing parenthesis would
        // repeat the same violation hundreds of times; stop unwinding silently instead.
        if (nesting_reported_) return nullptr;
        (void)expect(TokenKind::RParen, "')'");
        return nullptr;
      }
      if (!expect(TokenKind::RParen, "')'")) return nullptr;
      return program_.make<ast::ParenExpr>(finish(start), inner);
    }
    case TokenKind::LBracket: {
      const Span start = token.span;
      advance();
      std::vector<ast::Expr*> elements;
      if (!at(TokenKind::RBracket)) {
        do {
          ast::Expr* element = nullptr;
          if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::Equal) {
            error(peek(), DiagId::SemaTypeMismatch,
                  "named initializers are only allowed in struct/union '{...}' initializers");
            element = parse_expression();
            if (element == nullptr) break;
          } else {
            element = parse_expression();
          }
          if (element == nullptr) break;
          if (at(TokenKind::DotDot) || at(TokenKind::DotDotEqual)) {
            const bool inclusive = at(TokenKind::DotDotEqual);
            advance();
            ast::Expr* range_end = parse_or();
            if (range_end == nullptr) break;
            element = program_.make<ast::RangePatternExpr>(
                element->span, element, range_end, inclusive);
          }
          elements.push_back(element);
        } while (match(TokenKind::Comma) && !at(TokenKind::RBracket));
      }
      if (!expect(TokenKind::RBracket, "']'")) return nullptr;
      return program_.make<ast::ArrayLiteralExpr>(finish(start), std::move(elements), true);
    }
    case TokenKind::LBrace: {
      const Span start = token.span;
      advance();
      std::vector<ast::Expr*> elements;
      if (!at(TokenKind::RBrace)) {
        do {
          ast::Expr* element = nullptr;
          if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::Equal) {
            const Token& name_token = peek();
            advance();  // member name
            advance();  // '='
            ast::Expr* value = parse_expression();
            if (value == nullptr) break;
            element = program_.make<ast::NamedInitExpr>(
                finish(name_token.span), intern(name_token), value);
          } else {
            element = parse_expression();
          }
          if (element == nullptr) break;
          if (at(TokenKind::DotDot) || at(TokenKind::DotDotEqual)) {
            error(peek(), DiagId::SemaTypeMismatch,
                  "range fill ('..') is only allowed in '[...]' array literals");
            break;
          }
          elements.push_back(element);
        } while (match(TokenKind::Comma) && !at(TokenKind::RBrace));
      }
      if (!expect(TokenKind::RBrace, "'}'")) return nullptr;
      return program_.make<ast::ArrayLiteralExpr>(finish(start), std::move(elements), false);
    }
    case TokenKind::PlusPlus:
    case TokenKind::MinusMinus:
      // `++`/`--` is a statement form; it has no value in an expression (04).
      error(token, DiagId::ParseUnexpectedToken,
            "'++'/'--' has no value and cannot appear in an expression");
      advance();
      return nullptr;
    default:
      error(token, DiagId::ParseUnexpectedToken,
            "expected an expression, found " + std::string(token_kind_name(token.kind)));
      return nullptr;
  }
  return nullptr;
}

ast::Expr* Parser::make_unary(Span span, ast::UnaryOp op, ast::Expr* operand) {
  if (operand == nullptr) return nullptr;
  return program_.make<ast::UnaryExpr>(span, op, operand);
}

ast::Expr* Parser::make_binary(Span span, ast::BinaryOp op, ast::Expr* lhs, ast::Expr* rhs) {
  if (lhs == nullptr || rhs == nullptr) return nullptr;
  const auto depth = [](const ast::Expr* operand) -> std::uint32_t {
    return operand->kind == ast::NodeKind::Binary
               ? static_cast<const ast::BinaryExpr*>(operand)->chain_depth
               : 0;
  };
  const std::uint32_t levels = 1 + std::max(depth(lhs), depth(rhs));
  // Each chain also has a leaf. Reject it before any recursive AST consumers run,
  // using the same semantic depth and diagnostic as HirBuilder::build_expr.
  if (levels >= max_nesting_) {
    Diagnostic diagnostic = make_diagnostic(
        DiagId::SemaUnsupported,
        "expression nesting exceeds the " + std::to_string(max_nesting_) + "-level limit");
    diagnostic.primary = span;
    diag_.report(std::move(diagnostic));
    return nullptr;
  }
  auto* binary = program_.make<ast::BinaryExpr>(span, op, lhs, rhs);
  binary->chain_depth = levels;
  return binary;
}
}  // namespace muc
