// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      variant, union, and enum declarations
// not:       struct/class and interface declarations
// pass:      syntax
// concept:   enum/union declarations

#include "syntax/parse/parser.hpp"
#include "syntax/parse/parser_detail.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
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

ast::VariantDecl* Parser::parse_variant_decl(ast::Visibility visibility,
                                             ast::LayoutSpec layout) {
  const Span start = peek().span;
  advance();  // 'variant'
  if (layout.packed || layout.align_expr != nullptr) {
    error(peek(), DiagId::LayoutTarget,
          "layout modifiers are not allowed on variants");
  }
  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken, "expected a variant name");
    skip_top_item();
    return nullptr;
  }
  const InternedString name = intern(advance());
  if (!at_end()) {
    check_directive_boundary(previous_token(), peek(), "a type declaration");
  }
  std::vector<InternedString> type_params;
  std::vector<ast::ConstraintExpr*> type_constraints;
  if (match(TokenKind::Less)) {
    DirectiveSplitGuard directive_guard(*this, pos_ - 1, "a generic parameter list", 1);
    do {
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a type parameter name");
        break;
      }
      type_params.push_back(intern(advance()));
      if (match(TokenKind::Colon)) {
        error(peek(), DiagId::SemaUnsupported,
              "inline type parameter constraints are not supported; use a 'where' clause");
        type_constraints.push_back(parse_constraint());
      } else {
        type_constraints.push_back(nullptr);
      }
    } while (match(TokenKind::Comma));
    if (!consume_greater()) {
      error_expected("'>'");
      skip_top_item();
      return nullptr;
    }
  }
  parse_where_clause(type_params, type_constraints, nullptr);
  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_top_item();
    return nullptr;
  }

  std::vector<ast::VariantAltDecl> alternatives;
  while (!at(TokenKind::RBrace) && !at_end()) {
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected an alternative name");
      skip_statement();
      continue;
    }
    ast::VariantAltDecl alternative;
    alternative.span = peek().span;
    alternative.name = intern(advance());
    if (!at(TokenKind::Semicolon)) {
      do {
        ast::TypeExpr* type = parse_type();
        if (type == nullptr) break;
        alternative.payload.push_back(type);
      } while (match(TokenKind::Comma));
    }
    if (!expect(TokenKind::Semicolon, "';'")) skip_statement();
    alternatives.push_back(alternative);
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_top_item();
    return nullptr;
  }
  match(TokenKind::Semicolon);
  if (alternatives.size() < 2) {
    error(start, DiagId::SemaTypeMismatch, "a variant needs at least two alternatives");
  }

  auto* declaration = program_.make<ast::VariantDecl>(finish(start), visibility, name,
                                                     std::move(alternatives));
  declaration->type_params = std::move(type_params);
  declaration->type_constraints = std::move(type_constraints);
  program_.variants.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}

ast::UnionDecl* Parser::parse_union_decl(ast::Visibility visibility,
                                         ast::LayoutSpec layout, bool is_unsafe) {
  const Span start = peek().span;
  advance();  // 'union'

  if (at(TokenKind::LBrace)) {
    error(peek(), DiagId::SemaUnsupported,
          "an anonymous union is only allowed as a struct or union member; declare a named union");
    skip_top_item();
    return nullptr;
  }
  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken, "expected a union name");
    skip_top_item();
    return nullptr;
  }
  const InternedString name = intern(advance());
  if (!at_end()) {
    check_directive_boundary(previous_token(), peek(), "a type declaration");
  }
  std::vector<InternedString> type_params;
  std::vector<ast::ConstraintExpr*> type_constraints;
  std::vector<bool> value_params;
  if (match(TokenKind::Less)) {
    DirectiveSplitGuard directive_guard(*this, pos_ - 1, "a generic parameter list", 1);
    do {
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a type parameter name");
        break;
      }
      type_params.push_back(intern(advance()));
      bool is_value_param = false;
      if (match(TokenKind::Colon)) {
        // `<N: isize>` declares a compile-time value parameter (S10.3.R10).
        if (at(TokenKind::KwIsize) &&
            (peek(1).kind == TokenKind::Comma || peek(1).kind == TokenKind::Greater)) {
          advance();
          is_value_param = true;
          type_constraints.push_back(nullptr);
        } else {
          error(peek(), DiagId::SemaUnsupported,
                "inline type parameter constraints are not supported; use a 'where' clause");
          type_constraints.push_back(parse_constraint());
        }
      } else {
        type_constraints.push_back(nullptr);
      }
      value_params.push_back(is_value_param);
    } while (match(TokenKind::Comma));
    if (!consume_greater()) {
      error_expected("'>'");
      skip_top_item();
      return nullptr;
    }
  }

  ScopedTypeParams type_param_scope(*this, type_params, interner_);
  parse_where_clause(type_params, type_constraints, nullptr);

  if (at(TokenKind::Colon)) {
    // A union has no inheritance, conformance, or member functions (03 S03.4.R02.4).
    error(peek(), DiagId::SemaUnsupported,
          "a union cannot inherit or implement interfaces");
    while (!at(TokenKind::LBrace) && !at(TokenKind::Semicolon) && !at_end()) advance();
  }

  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_top_item();
    return nullptr;
  }

  std::vector<ast::FieldDecl> fields;
  if (!parse_union_member_list(fields, false)) {
    skip_top_item();
    return nullptr;
  }
  if (fields.empty()) {
    error(previous_token(), DiagId::SemaTypeMismatch,
          "union '" + std::string(interner_.view(name)) + "' must have at least one member");
  }
  match(TokenKind::Semicolon);

  auto* declaration = program_.make<ast::UnionDecl>(finish(start), visibility, name,
                                                    std::move(fields), layout);
  declaration->is_unsafe = is_unsafe;
  declaration->type_params = std::move(type_params);
  declaration->type_constraints = std::move(type_constraints);
  declaration->value_params = std::move(value_params);
  program_.unions.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}

bool Parser::parse_union_member_list(std::vector<ast::FieldDecl>& fields, bool is_private) {
  NestingGuard guard(*this);
  if (!guard.ok()) return false;
  while (!at(TokenKind::RBrace) && !at_end()) {
    ast::LayoutSpec member_layout;
    bool anonymous_union_unsafe = false;
    if (at(TokenKind::KwUnsafe) && peek(1).kind == TokenKind::KwUnion) {
      anonymous_union_unsafe = true;
      advance();
    }
    if (at(TokenKind::KwPacked) ||
        (at(TokenKind::Identifier) && token_text(peek()) == "align" &&
         peek(1).kind == TokenKind::LParen)) {
      if (!parse_layout_modifiers(member_layout)) {
        skip_statement();
        continue;
      }
      if (at(TokenKind::KwUnsafe) && peek(1).kind == TokenKind::KwUnion) {
        anonymous_union_unsafe = true;
        advance();
      }
      if (!at(TokenKind::KwUnion)) {
        error(peek(), DiagId::LayoutTarget,
              "layout modifiers on a member apply only to an anonymous union");
        continue;
      }
    }
    if (at(TokenKind::KwUnion)) {
      if (peek(1).kind != TokenKind::LBrace) {
        error(peek(), DiagId::SemaUnsupported,
              "a member cannot declare a nested named union type; declare it at unit scope");
        skip_statement();
        continue;
      }
      ast::FieldDecl anonymous;
      anonymous.span = peek().span;
      anonymous.is_anonymous_union = true;
      anonymous.is_unsafe_union = anonymous_union_unsafe;
      anonymous.is_private = is_private;
      anonymous.layout = member_layout;
      advance();  // 'union'
      advance();  // '{'
      if (!parse_union_member_list(anonymous.anonymous_members, is_private)) return false;
      if (anonymous.anonymous_members.empty()) {
        error(previous_token(), DiagId::SemaTypeMismatch,
              "an anonymous union must have at least one member");
      }
      fields.push_back(std::move(anonymous));
      if (!expect(TokenKind::Semicolon, "';'")) skip_statement();
      continue;
    }
    if ((at(TokenKind::KwPublic) || at(TokenKind::KwPrivate)) &&
        peek(1).kind == TokenKind::Colon) {
      // A union has no methods, so a type-private member would be unreachable. Keep every
      // member public (03 S03.4.R02.5); continue parsing as public so one diagnostic is enough.
      error(peek(), DiagId::SemaUnsupported,
            "union members are always public; visibility sections are not allowed in a union");
      advance();
      advance();
      continue;
    }
    if ((at(TokenKind::KwPublic) || at(TokenKind::KwPrivate)) &&
        peek(1).kind != TokenKind::Colon) {
      // Member-level visibility exists for struct/class members only; drop the modifier and
      // keep parsing the member as public.
      error(peek(), DiagId::SemaUnsupported,
            "union members are always public; member-level visibility is not allowed");
      advance();
    }
    if (at(TokenKind::Tilde)) {
      error(peek(), DiagId::SemaUnsupported, "a union cannot declare a destructor");
      skip_statement();
      continue;
    }
    if (at(TokenKind::KwStatic) || at(TokenKind::KwUnsafe)) {
      error(peek(), DiagId::SemaUnsupported, "a union cannot declare methods");
      skip_statement();
      continue;
    }
    if (at(TokenKind::KwRef) ||
        (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef)) {
      error(peek(), DiagId::SemaUnsupported,
            "reference fields are not supported in 0.1 (S06.7.R02.11)");
      skip_statement();
      continue;
    }
    const Token member_start = peek();
    ast::TypeExpr* type = parse_type();
    if (type == nullptr) {
      skip_statement();
      continue;
    }
    if (at(TokenKind::LParen)) {
      error(member_start, DiagId::SemaUnsupported,
            "a union cannot declare a constructor; use a brace initializer");
      skip_statement();
      continue;
    }
    if (at(TokenKind::Identifier) && token_text(peek()) == "operator") {
      error(peek(), DiagId::SemaUnsupported, "a union cannot declare operators");
      skip_statement();
      continue;
    }
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected a union member name");
      skip_statement();
      continue;
    }
    if (peek(1).kind == TokenKind::LParen) {
      error(member_start, DiagId::SemaUnsupported, "a union cannot declare methods");
      skip_statement();
      continue;
    }
    do {
      const Token& field_name = advance();
      ast::FieldDecl field;
      field.span = field_name.span;
      field.type = type;
      field.name = intern(field_name);
      field.is_private = is_private;
      fields.push_back(field);
    } while (match(TokenKind::Comma));
    if (at(TokenKind::Equal)) {
      // A union has no constructors, so a default member initializer has no place to run
      // (03 S03.4.R02.4, 11 S11.2.R04). Initialize at the use site instead.
      error(peek(), DiagId::SemaUnsupported,
            "a union member cannot have a default member initializer; initialize the "
            "member at the use site");
      skip_statement();
      continue;
    }
    if (!expect(TokenKind::Semicolon, "';'")) skip_statement();
  }
  return expect(TokenKind::RBrace, "'}'");
}

ast::EnumDecl* Parser::parse_enum_decl(ast::Visibility visibility) {
  const Span start = peek().span;
  advance();  // 'enum'

  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken, "expected an enum name");
    skip_top_item();
    return nullptr;
  }
  const InternedString name = intern(advance());
  if (!at_end()) {
    check_directive_boundary(previous_token(), peek(), "a type declaration");
  }
  ast::TypeExpr* underlying = nullptr;
  if (match(TokenKind::Colon)) {
    underlying = parse_type();
    if (underlying == nullptr) {
      skip_top_item();
      return nullptr;
    }
  }
  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_top_item();
    return nullptr;
  }

  std::vector<ast::EnumVariantDecl> variants;
  while (!at(TokenKind::RBrace) && !at_end()) {
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected an enum variant name");
      skip_statement();
      continue;
    }
    const Token& variant_token = advance();
    ast::EnumVariantDecl variant;
    variant.span = variant_token.span;
    variant.name = intern(variant_token);
    if (match(TokenKind::Equal)) {
      ast::Expr* init = parse_expression();
      if (init == nullptr) {
        skip_statement();
        continue;
      }
      variant.value_expr = init;
      // Keep a folded value for AST-only consumers (directive layout); the HIR manifest
      // evaluator evaluates `value_expr` with the full type table.
      std::optional<std::int64_t> constant = eval_int_constant(*init);
      // `-9223372036854775808` (the int64 minimum magnitude) is only valid directly under
      // a unary minus; the generic folder rejects it to avoid overflow.
      if (!constant.has_value() && init->kind == ast::NodeKind::Unary) {
        const auto& unary = static_cast<const ast::UnaryExpr&>(*init);
        if (unary.op == ast::UnaryOp::Negate && unary.operand != nullptr &&
            unary.operand->kind == ast::NodeKind::IntLiteral) {
          const auto& literal = static_cast<const ast::IntLiteral&>(*unary.operand);
          constexpr std::uint64_t kInt64MinMagnitude = 0x8000000000000000ULL;
          if ((literal.suffix == IntSuffix::None ||
               literal.suffix == IntSuffix::L) &&
              literal.value == kInt64MinMagnitude) {
            constant = std::numeric_limits<std::int64_t>::min();
          }
        }
      }
      if (constant.has_value()) {
        variant.has_value = true;
        variant.value = *constant;
      }
    }
    variants.push_back(variant);
    if (!match(TokenKind::Comma)) break;
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_top_item();
    return nullptr;
  }
  match(TokenKind::Semicolon);

  auto* declaration = program_.make<ast::EnumDecl>(finish(start), visibility, name,
                                                  std::move(variants), underlying);
  program_.enums.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}
}  // namespace muc
