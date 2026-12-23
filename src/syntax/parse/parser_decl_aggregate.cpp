// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      struct/class and interface declarations
// not:       enum/union/variant declarations
// pass:      syntax
// concept:   aggregate declarations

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

ast::StructDecl* Parser::parse_struct_decl(ast::Visibility visibility,
                                           ast::LayoutSpec layout, bool is_class) {
  const Span start = peek().span;
  const Token keyword_token = peek();
  advance();  // 'struct' or 'class'
  if (at(TokenKind::Identifier)) {
    check_directive_boundary(keyword_token, peek(), "a type declaration");
  }

  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken,
          "expected a struct name, found " + std::string(token_kind_name(peek().kind)));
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

  std::vector<ast::TypeExpr*> interfaces;
  const std::size_t conformance_begin = pos_;
  if (match(TokenKind::Colon)) {
    DirectiveSplitGuard directive_guard(*this, conformance_begin, "a conformance list", 1);
    do {
      ast::TypeExpr* interface = parse_type();
      if (interface == nullptr) break;
      interfaces.push_back(interface);
    } while (match(TokenKind::Comma));
  }
  parse_where_clause(type_params, type_constraints, nullptr);

  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_top_item();
    return nullptr;
  }

  std::vector<ast::FieldDecl> fields;
  std::vector<ast::FuncDecl*> methods;
  std::vector<ast::PromoteDecl> promotes;
  bool section_private = false;
  while (!at(TokenKind::RBrace) && !at_end()) {
    if ((at(TokenKind::KwPublic) || at(TokenKind::KwPrivate)) &&
        peek(1).kind == TokenKind::Colon) {
      section_private = at(TokenKind::KwPrivate);
      const Token vis_token = peek();
      advance();
      const Token colon_token = peek();
      advance();
      check_directive_boundary(vis_token, colon_token, "a visibility section");
      if (!at(TokenKind::RBrace) && !at_end()) {
        check_directive_boundary(colon_token, peek(),
                                 "a visibility section from its members");
      }
      continue;
    }
    if (at(TokenKind::KwInternal)) {
      error(peek(), DiagId::MemberInternal,
            "member-level 'internal' is not supported; use 'private' or an internal type");
      skip_statement();
      continue;
    }
    // Member-level visibility prefix (`private int x;`, `public int f() {}`, S06/07).
    bool member_private = section_private;
    if ((at(TokenKind::KwPublic) || at(TokenKind::KwPrivate)) &&
        peek(1).kind != TokenKind::Colon) {
      member_private = at(TokenKind::KwPrivate);
      const Token vis_token = peek();
      advance();
      check_directive_boundary(vis_token, peek(),
                               "a visibility modifier from its declaration");
    }
    // `promote` / `unsafe promote` at member position (03 S03.2.R03). `promote` is a
    // contextual keyword; a method named `promote` is not reachable at this position.
    {
      bool promote_is_unsafe = false;
      Span promote_start = peek().span;
      if (at(TokenKind::KwUnsafe) && peek(1).kind == TokenKind::Identifier &&
          token_text(peek(1)) == "promote" &&
          peek(2).kind != TokenKind::LParen && peek(2).kind != TokenKind::Less) {
        promote_is_unsafe = true;
        promote_start = peek().span;
        const Token unsafe_token = peek();
        advance();  // 'unsafe'
        const bool has_doc = has_safety_doc_before(unsafe_token);
        const bool has_block_safety =
            safety_comment_before(unsafe_token) == SafetyComment::Present;
        if (!has_doc && !has_block_safety) {
          error(unsafe_token, DiagId::SemaPromoteSafetyDocMissing,
                "'unsafe promote' requires a '/// # Safety' doc comment or a "
                "'// SAFETY:' comment");
        }
      }
      if (at(TokenKind::Identifier) && token_text(peek()) == "promote") {
        if (!parse_promote_decl(promotes, member_private, promote_is_unsafe,
                                promote_start)) {
          skip_statement();
        }
        continue;
      }
    }
    // `type T = ...` is a unit-scope declaration, not an aggregate member.
    if (at(TokenKind::Identifier) && token_text(peek()) == "type" &&
        peek(1).kind == TokenKind::Identifier && peek(2).kind == TokenKind::Equal) {
      error(peek(), DiagId::SemaUnsupported,
            "type aliases must be declared at unit scope");
      skip_statement();
      continue;
    }
    bool member_is_static = false;
    Span member_static_start;
    if (match(TokenKind::KwStatic)) {
      member_is_static = true;
      member_static_start = tokens_.tokens[pos_ - 1].span;
      if (at(TokenKind::Tilde)) {
        error(peek(), DiagId::SemaUnsupported,
              "a destructor cannot be static");
        skip_statement();
        continue;
      }
      if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::LParen &&
          token_text(peek()) == interner_.view(name)) {
        error(peek(), DiagId::SemaUnsupported,
              "a constructor cannot be static");
        skip_statement();
        continue;
      }
    }
    ast::LayoutSpec member_layout;
    bool member_is_implicit = false;
    if (match(TokenKind::KwImplicit)) {
      member_is_implicit = true;
      if (member_is_static) {
        error(peek(), DiagId::SemaUnsupported,
              "a constructor cannot be static");
        skip_statement();
        continue;
      }
      if (!at(TokenKind::Identifier) || peek(1).kind != TokenKind::LParen ||
          token_text(peek()) != interner_.view(name)) {
        error(peek(), DiagId::SemaTypeMismatch,
              "'implicit' applies only to a single-parameter constructor");
        skip_statement();
        continue;
      }
    }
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
    }
    if (at(TokenKind::KwUnion)) {
      if (member_is_static) {
        error(peek(), DiagId::SemaUnsupported, "an anonymous union cannot be static");
        skip_statement();
        continue;
      }
      if (is_class) {
        // A class is a managed type and uses variants for sum types (03 S03.4.R05).
        error(peek(), DiagId::SemaUnsupported,
              "a class cannot contain an anonymous union; use a named field or a variant");
        advance();  // 'union'
        if (match(TokenKind::LBrace)) {
          std::vector<ast::FieldDecl> ignored;
          parse_union_member_list(ignored, false);
        }
        match(TokenKind::Semicolon);
        continue;
      }
      if (peek(1).kind != TokenKind::LBrace) {
        error(peek(), DiagId::SemaUnsupported,
              "a struct member cannot declare a nested named union type; declare it at unit scope");
        skip_statement();
        continue;
      }
      ast::FieldDecl anonymous;
      anonymous.span = peek().span;
      anonymous.is_anonymous_union = true;
      anonymous.is_unsafe_union = anonymous_union_unsafe;
      anonymous.is_private = member_private;
      anonymous.layout = member_layout;
      advance();  // 'union'
      advance();  // '{'
      if (!parse_union_member_list(anonymous.anonymous_members, member_private)) {
        skip_top_item();
        return nullptr;
      }
      if (anonymous.anonymous_members.empty()) {
        error(previous_token(), DiagId::SemaTypeMismatch,
              "an anonymous union must have at least one member");
      }
      fields.push_back(std::move(anonymous));
      if (!expect(TokenKind::Semicolon, "';'")) skip_statement();
      continue;
    }
    if (at(TokenKind::KwStruct)) break;
    if (at(TokenKind::Tilde)) {
      const Span dtor_start = peek().span;
      advance();  // '~'
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected the type name after '~'");
        skip_statement();
        continue;
      }
      const Token& dtor_name = advance();
      if (interner_.view(intern(dtor_name)) != interner_.view(name)) {
        error(dtor_name, DiagId::SemaTypeMismatch,
              "a destructor must use the enclosing type name");
      }
      if (!expect(TokenKind::LParen, "'('")) {
        skip_statement();
        continue;
      }
      if (!at(TokenKind::RParen)) {
        error(peek(), DiagId::SemaArgumentCount, "a destructor takes no parameters");
        while (!at(TokenKind::RParen) && !at_end()) advance();
      }
      advance();  // ')'
      const bool dtor_noexcept = match(TokenKind::KwNoexcept);
      if (!at(TokenKind::LBrace)) {
        error_expected("'{' for a destructor body");
        skip_statement();
        continue;
      }
      ast::BlockStmt* body = parse_block();
      if (body == nullptr) continue;
      ast::FuncDecl* dtor = program_.make<ast::FuncDecl>(
          finish(dtor_start), ast::Visibility::None, false, false, nullptr, name,
          std::vector<ast::Param>{}, body);
      dtor->is_destructor = true;
      dtor->is_noexcept = dtor_noexcept;
      dtor->is_private = member_private;
      methods.push_back(dtor);
      continue;
    }
    // `Name(...)` at member position is a constructor.
    if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::LParen &&
        token_text(peek()) == interner_.view(name)) {
      const Span ctor_start = peek().span;
      advance();  // the type name
      if (!expect(TokenKind::LParen, "'('")) {
        skip_statement();
        continue;
      }
      std::vector<ast::Param> params = parse_params();
      if (!expect(TokenKind::RParen, "')'")) {
        skip_statement();
        continue;
      }
      const bool ctor_noexcept = match(TokenKind::KwNoexcept);
      // A constructor cannot declare type parameters of its own (S10.3.R01.8), so a `where`
      // clause here constrains the enclosing type's parameters (same rule as methods).
      std::vector<InternedString> ctor_type_params;
      std::vector<ast::ConstraintExpr*> ctor_type_constraints;
      std::vector<std::pair<InternedString, ast::ConstraintExpr*>> ctor_outer_constraints;
      parse_where_clause(ctor_type_params, ctor_type_constraints, &ctor_outer_constraints);
      std::vector<ast::MemberInit> member_inits;
      if (match(TokenKind::Colon)) {
        do {
          if (!at(TokenKind::Identifier)) {
            error(peek(), DiagId::ParseExpectedToken,
                  "expected a field name in the initializer list");
            break;
          }
          ast::MemberInit init;
          init.span = peek().span;
          init.name = intern(advance());
          if (!expect(TokenKind::LParen, "'('")) break;
          const bool delegation = interner_.view(init.name) == interner_.view(name);
          if (delegation) {
            if (!at(TokenKind::RParen)) {
              do {
                ast::Expr* argument = parse_expression();
                if (argument == nullptr) break;
                init.args.push_back(argument);
              } while (match(TokenKind::Comma));
            }
          } else if (!at(TokenKind::RParen)) {
            // `field()` is the C++ zero-argument in-place construction spelling.
            init.value = parse_expression();
            if (init.value == nullptr) break;
          }
          if (!expect(TokenKind::RParen, "')'")) break;
          member_inits.push_back(init);
        } while (match(TokenKind::Comma));
      }
      if (!at(TokenKind::LBrace)) {
        error_expected("'{' for a constructor body");
        skip_statement();
        continue;
      }
      ast::BlockStmt* body = parse_block();
      if (body == nullptr) continue;
      ast::FuncDecl* ctor = program_.make<ast::FuncDecl>(
          finish(ctor_start), ast::Visibility::None, false, false, nullptr, name,
          std::move(params), body);
      ctor->is_constructor = true;
      ctor->is_implicit = member_is_implicit;
      if (ctor->params.size() == 1 && ctor->params[0].type != nullptr) {
        const ast::TypeExpr* parameter_type = ctor->params[0].type;
        bool names_owner = false;
        if (parameter_type->kind == ast::NodeKind::NamedType) {
          names_owner =
              static_cast<const ast::NamedType*>(parameter_type)->name == name;
        } else if (parameter_type->kind == ast::NodeKind::GenericType) {
          names_owner =
              static_cast<const ast::GenericType*>(parameter_type)->name == name;
        }
        if (names_owner) {
          if (ctor->params[0].mode == ast::ParamMode::ConstRef ||
              ctor->params[0].mode == ast::ParamMode::Ref) {
            ctor->is_copy_constructor = true;
          } else if (ctor->params[0].mode == ast::ParamMode::Move) {
            ctor->is_move_constructor = true;
          }
        }
      }
      ctor->is_noexcept = ctor_noexcept;
      ctor->outer_constraints = std::move(ctor_outer_constraints);
      ctor->member_inits = std::move(member_inits);
      ctor->is_private = member_private;
      methods.push_back(ctor);
      continue;
    }

    const Span member_start = member_is_static ? member_static_start : peek().span;
    const Token unsafe_token = peek();
    const bool member_is_unsafe = match(TokenKind::KwUnsafe);
    if (member_is_unsafe) check_unsafe_fn_safety_doc(unsafe_token);
    bool member_returns_ref = false;
    bool member_returns_const_ref = false;
    if (match(TokenKind::KwRef)) {
      member_returns_ref = true;
    } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
      advance();
      advance();
      member_returns_ref = true;
      member_returns_const_ref = true;
    }
    // `const T field;` marks the field itself const; const return types are unsupported.
    const bool member_is_const =
        at(TokenKind::KwConst) && peek(1).kind != TokenKind::KwRef;
    if (member_is_const) advance();
    ast::TypeExpr* type = parse_type();
    if (type == nullptr) {
      skip_statement();
      continue;
    }
    if (member_is_static && at(TokenKind::Identifier) &&
        token_text(peek()) != "operator" && peek(1).kind != TokenKind::Less &&
        peek(1).kind != TokenKind::LParen) {
      error(peek(), DiagId::SemaUnsupported, "static fields are not supported");
      skip_statement();
      continue;
    }
    if (at(TokenKind::Identifier) && token_text(peek()) == "operator") {
      if (member_is_unsafe) {
        error(unsafe_token, DiagId::SemaUnsupported,
              "operators cannot be declared unsafe");
        skip_statement();
        continue;
      }
      if (member_is_const) {
        error(peek(), DiagId::SemaUnsupported,
              "const return types are not implemented yet");
        skip_statement();
        continue;
      }
      std::string symbol;
      std::size_t symbol_tokens = 0;
      if (peek(1).kind == TokenKind::LBracket && peek(2).kind == TokenKind::RBracket) {
        symbol = "[]";
        symbol_tokens = 3;
      } else if (const char* text = operator_symbol_text(peek(1).kind);
                 text != nullptr) {
        symbol = text;
        symbol_tokens = 2;
      }
      if (!symbol.empty()) {
        advance();  // 'operator'
        for (std::size_t i = 1; i < symbol_tokens; ++i) advance();
        if (!expect(TokenKind::LParen, "'('")) {
          skip_statement();
          continue;
        }
        std::vector<ast::Param> params = parse_params();
        if (!expect(TokenKind::RParen, "')'")) {
          skip_statement();
          continue;
        }
        const bool op_const = match(TokenKind::KwConst);
        const bool op_noexcept = match(TokenKind::KwNoexcept);
        if (!at(TokenKind::LBrace)) {
          error_expected("'{' for an operator body");
          skip_statement();
          continue;
        }
        ast::BlockStmt* body = parse_block();
        if (body == nullptr) continue;
        if (member_is_static) {
          if (!binary_operator_symbol(symbol)) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static operator must be a binary arithmetic, bit, shift, or comparison operator");
            continue;
          }
          if (params.size() != 2) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static binary operator must take exactly two parameters");
            continue;
          }
          if (op_const) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static operator cannot be const");
            continue;
          }
        } else {
          const bool unary_sign =
              params.empty() && (symbol == "+" || symbol == "-");
          if (binary_operator_symbol(symbol) && !unary_sign) {
            error(peek(), DiagId::SemaUnsupported,
                  "binary operators must be static; declare a two-parameter static operator instead");
            continue;
          }
        }
        ast::FuncDecl* op = program_.make<ast::FuncDecl>(
            finish(member_start), ast::Visibility::None, false, false, type,
            interner_.intern("operator" + symbol), std::move(params), body);
        op->is_operator = true;
        op->operator_symbol = interner_.intern(symbol);
        op->is_static_method = member_is_static;
        if (symbol == "=" && !op->params.empty()) {
          if (op->params[0].mode == ast::ParamMode::ConstRef ||
              op->params[0].mode == ast::ParamMode::Ref) {
            op->is_copy_assignment = true;
          } else if (op->params[0].mode == ast::ParamMode::Move) {
            op->is_move_assignment = true;
          }
        }
        op->is_const_method = op_const;
        op->returns_ref = member_returns_ref;
        op->returns_const_ref = member_returns_const_ref;
        op->is_noexcept = op_noexcept;
        op->is_private = member_private;
        methods.push_back(op);
        continue;
      }
    }
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected a field or method name");
      skip_statement();
      continue;
    }
    if (peek(1).kind == TokenKind::LParen || peek(1).kind == TokenKind::Less) {
      if (member_is_const) {
        error(peek(), DiagId::SemaUnsupported,
              "const return types are not implemented yet");
        skip_statement();
        continue;
      }
      const InternedString method_name = intern(advance());
      if (!at_end()) {
        check_directive_boundary(previous_token(), peek(), "a method signature");
      }
      std::vector<InternedString> method_type_params;
      std::vector<ast::ConstraintExpr*> method_type_constraints;
      std::vector<bool> method_value_params;
      std::vector<std::pair<InternedString, ast::ConstraintExpr*>> method_outer_constraints;
      if (match(TokenKind::Less)) {
    DirectiveSplitGuard directive_guard(*this, pos_ - 1, "a generic parameter list", 1);
        do {
          if (!at(TokenKind::Identifier)) {
            error(peek(), DiagId::ParseExpectedToken,
                  "expected a method type parameter name");
            break;
          }
          method_type_params.push_back(intern(advance()));
          bool is_value_param = false;
          if (match(TokenKind::Colon)) {
            if (at(TokenKind::KwIsize) &&
                (peek(1).kind == TokenKind::Comma ||
                 peek(1).kind == TokenKind::Greater)) {
              advance();
              is_value_param = true;
              method_type_constraints.push_back(nullptr);
            } else {
              error(peek(), DiagId::SemaUnsupported,
                    "inline type parameter constraints are not supported; use a 'where' clause");
              method_type_constraints.push_back(parse_constraint());
            }
          } else {
            method_type_constraints.push_back(nullptr);
          }
          method_value_params.push_back(is_value_param);
        } while (match(TokenKind::Comma));
        if (!consume_greater()) {
          error_expected("'>'");
          skip_statement();
          continue;
        }
      }
      ScopedTypeParams method_type_params_scope(*this, method_type_params, interner_);
      if (!expect(TokenKind::LParen, "'('")) {
        skip_statement();
        continue;
      }
      std::vector<ast::Param> params = parse_params();
      if (!expect(TokenKind::RParen, "')'")) {
        skip_statement();
        continue;
      }
      const bool is_const_method = match(TokenKind::KwConst);
      const bool method_noexcept = match(TokenKind::KwNoexcept);
      const bool is_move_method = match(TokenKind::KwMove);
      if (is_move_method && is_const_method) {
        error(peek(), DiagId::SemaUnsupported,
              "a method cannot be both const and move");
      }
      if (is_move_method && member_is_static) {
        error(peek(), DiagId::SemaUnsupported,
              "a static method cannot have a move receiver");
      }
      parse_where_clause(method_type_params, method_type_constraints,
                         &method_outer_constraints);
      if (!at(TokenKind::LBrace)) {
        error(peek(), DiagId::StructBodyless, "class/struct methods must have a body");
        skip_statement();
        continue;
      }
      ast::BlockStmt* body = parse_block();
      if (body == nullptr) continue;
      if (member_is_static && is_const_method) {
        error(peek(), DiagId::SemaUnsupported, "a static method cannot be const");
        continue;
      }
      ast::FuncDecl* method = program_.make<ast::FuncDecl>(
          finish(member_start), ast::Visibility::None, member_is_unsafe, false, type,
          method_name, std::move(params), body);
      method->type_params = std::move(method_type_params);
      method->type_constraints = std::move(method_type_constraints);
      method->value_params = std::move(method_value_params);
      method->outer_constraints = std::move(method_outer_constraints);
      method->is_const_method = is_const_method;
      method->is_move_method = is_move_method;
      method->is_static_method = member_is_static;
      method->returns_ref = member_returns_ref;
      method->returns_const_ref = member_returns_const_ref;
      method->is_noexcept = method_noexcept;
      method->is_private = member_private;
      methods.push_back(method);
      continue;
    }

    if (member_is_static) {
      error(peek(), DiagId::SemaUnsupported, "static fields are not supported");
      skip_statement();
      continue;
    }

    if (member_returns_ref) {
      error(member_start, DiagId::SemaUnsupported,
            "reference fields are not supported in 0.1 (S06.7.R02.11)");
    }

    do {
      const Token& field_name = advance();
      ast::FieldDecl field;
      field.span = field_name.span;
      field.type = type;
      field.name = intern(field_name);
      field.is_private = member_private;
      field.is_const = member_is_const;
      if (match(TokenKind::Equal)) {
        field.default_init = parse_expression();
        if (field.default_init == nullptr) break;
      }
      fields.push_back(field);
    } while (match(TokenKind::Comma));
    if (!expect(TokenKind::Semicolon, "';'")) {
      skip_statement();
    }
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_top_item();
    return nullptr;
  }
  match(TokenKind::Semicolon);  // tolerate an optional trailing semicolon

  auto* declaration = program_.make<ast::StructDecl>(
      finish(start), visibility, name, std::move(fields), std::move(methods),
      std::move(promotes), layout, is_class, std::move(interfaces),
      std::move(type_params));
  declaration->type_constraints = std::move(type_constraints);
  declaration->value_params = std::move(value_params);
  program_.structs.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}

ast::InterfaceDecl* Parser::parse_interface_decl(ast::Visibility visibility,
                                                    bool is_sealed) {
  const Span start = peek().span;
  advance();  // 'interface'
  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken, "expected an interface name");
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

  std::vector<ast::TypeExpr*> supers;
  const std::size_t conformance_begin = pos_;
  if (match(TokenKind::Colon)) {
    DirectiveSplitGuard directive_guard(*this, conformance_begin,
                                        "an interface inheritance list", 1);
    do {
      ast::TypeExpr* super = parse_type();
      if (super == nullptr) break;
      supers.push_back(super);
    } while (match(TokenKind::Comma));
  }
  parse_where_clause(type_params, type_constraints, nullptr);
  if (!expect(TokenKind::LBrace, "'{'")) {
    skip_top_item();
    return nullptr;
  }

  std::vector<ast::InterfaceMethodDecl> methods;
  while (!at(TokenKind::RBrace) && !at_end()) {
    bool modifier_static = false;
    if (match(TokenKind::KwStatic)) modifier_static = true;
    bool modifier_virtual = false;
    bool modifier_override = false;
    bool modifier_final = false;
    while (at(TokenKind::KwVirtual) || at(TokenKind::KwOverride) ||
           at(TokenKind::KwFinal)) {
      if (at(TokenKind::KwVirtual)) modifier_virtual = true;
      if (at(TokenKind::KwOverride)) modifier_override = true;
      if (at(TokenKind::KwFinal)) modifier_final = true;
      advance();
    }
    if (modifier_static && (modifier_virtual || modifier_override || modifier_final)) {
      error(peek(), DiagId::SemaUnsupported,
            "a static interface member cannot be virtual, override, or final");
      skip_statement();
      continue;
    }
    ast::InterfaceMethodDecl method;
    method.span = peek().span;
    method.is_static = modifier_static;
    method.is_virtual = modifier_virtual;
    method.is_override = modifier_override;
    method.is_final = modifier_final;
    const Token unsafe_token = peek();
    method.is_unsafe = match(TokenKind::KwUnsafe);
    if (method.is_unsafe) check_unsafe_fn_safety_doc(unsafe_token);
    if (match(TokenKind::KwRef)) {
      method.returns_ref = true;
    } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
      advance();
      advance();
      method.returns_ref = true;
      method.returns_const_ref = true;
    }
    method.return_type = parse_type();
    if (method.return_type == nullptr) {
      skip_statement();
      continue;
    }
    if (at(TokenKind::Identifier) && token_text(peek()) == "operator") {
      std::string symbol;
      std::size_t symbol_tokens = 0;
      if (peek(1).kind == TokenKind::LBracket && peek(2).kind == TokenKind::RBracket) {
        symbol = "[]";
        symbol_tokens = 3;
      } else if (const char* text = operator_symbol_text(peek(1).kind);
                 text != nullptr) {
        symbol = text;
        symbol_tokens = 2;
      }
      if (!symbol.empty()) {
        if (method.is_unsafe) {
          error(unsafe_token, DiagId::SemaUnsupported,
                "operators cannot be declared unsafe");
          skip_statement();
          continue;
        }
        advance();  // 'operator'
        for (std::size_t i = 1; i < symbol_tokens; ++i) advance();
        if (!expect(TokenKind::LParen, "'('")) {
          skip_statement();
          continue;
        }
        method.params = parse_params();
        if (!expect(TokenKind::RParen, "')'")) {
          skip_statement();
          continue;
        }
        const bool method_const = match(TokenKind::KwConst);
        method.is_const = method_const;
        if (modifier_static) {
          if (!binary_operator_symbol(symbol)) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static interface operator must be a binary arithmetic, bit, shift, or comparison operator");
            skip_statement();
            continue;
          }
          if (method.params.size() != 2) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static interface binary operator must take exactly two parameters");
            skip_statement();
            continue;
          }
          if (method_const) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static interface operator cannot be const");
            skip_statement();
            continue;
          }
          if (at(TokenKind::LBrace)) {
            error(peek(), DiagId::SemaUnsupported,
                  "a static interface member cannot have a default body");
            (void)parse_block();
            continue;
          }
          if (!expect(TokenKind::Semicolon, "';'")) {
            skip_statement();
            continue;
          }
        } else {
          const bool unary_sign =
              method.params.empty() && (symbol == "+" || symbol == "-");
          if (binary_operator_symbol(symbol) && !unary_sign) {
            error(peek(), DiagId::SemaUnsupported,
                  "binary interface operators must be static");
            skip_statement();
            continue;
          }
          if (at(TokenKind::LBrace)) {
            method.body = parse_block();
          } else if (!expect(TokenKind::Semicolon, "';'")) {
            skip_statement();
          }
        }
        method.name = interner_.intern("operator" + symbol);
        method.is_operator = true;
        method.operator_symbol = interner_.intern(symbol);
        methods.push_back(method);
        continue;
      }
    }
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected an interface method name");
      skip_statement();
      continue;
    }
    method.name = intern(advance());
    std::vector<InternedString> method_type_params;
    std::vector<ast::ConstraintExpr*> method_type_constraints;
    std::vector<bool> method_value_params;
    if (at(TokenKind::Less)) {
      if (!modifier_static) {
        error(peek(), DiagId::SemaUnsupported,
              "interface method-level type parameters are only supported on static methods");
        skip_statement();
        continue;
      }
      advance();  // '<'
      do {
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken,
                "expected a method type parameter name");
          break;
        }
        method_type_params.push_back(intern(advance()));
        bool is_value_param = false;
        if (match(TokenKind::Colon)) {
          if (at(TokenKind::KwIsize) &&
              (peek(1).kind == TokenKind::Comma ||
               peek(1).kind == TokenKind::Greater)) {
            advance();
            is_value_param = true;
            method_type_constraints.push_back(nullptr);
          } else {
            error(peek(), DiagId::SemaUnsupported,
                  "inline type parameter constraints are not supported; use a 'where' clause");
            method_type_constraints.push_back(parse_constraint());
          }
        } else {
          method_type_constraints.push_back(nullptr);
        }
        method_value_params.push_back(is_value_param);
      } while (match(TokenKind::Comma));
      if (!consume_greater()) {
        error_expected("'>'");
        skip_statement();
        continue;
      }
    }
    ScopedTypeParams method_type_params_scope(*this, method_type_params, interner_);
    if (!expect(TokenKind::LParen, "'('")) {
      skip_statement();
      continue;
    }
    method.params = parse_params();
    if (!expect(TokenKind::RParen, "')'")) {
      skip_statement();
      continue;
    }
    const bool method_const = match(TokenKind::KwConst);
    method.is_const = method_const;
    method.is_noexcept = match(TokenKind::KwNoexcept);
    std::vector<std::pair<InternedString, ast::ConstraintExpr*>> method_outer_constraints;
    parse_where_clause(method_type_params, method_type_constraints,
                       &method_outer_constraints);
    method.outer_constraints = std::move(method_outer_constraints);
    if (modifier_static) {
      if (method_const) {
        error(peek(), DiagId::SemaUnsupported,
              "a static interface method cannot be const");
        skip_statement();
        continue;
      }
      if (at(TokenKind::LBrace)) {
        method.body = parse_block();
      } else if (!expect(TokenKind::Semicolon, "';'")) {
        skip_statement();
      }
    } else if (at(TokenKind::LBrace)) {
      method.body = parse_block();
    } else if (!expect(TokenKind::Semicolon, "';'")) {
      skip_statement();
    }
    method.type_params = std::move(method_type_params);
    method.type_constraints = std::move(method_type_constraints);
    method.value_params = std::move(method_value_params);
    methods.push_back(method);
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_top_item();
    return nullptr;
  }
  match(TokenKind::Semicolon);

  auto* declaration = program_.make<ast::InterfaceDecl>(
      finish(start), visibility, name, std::move(methods), std::move(supers),
      std::move(type_params));
  declaration->type_constraints = std::move(type_constraints);
  declaration->value_params = std::move(value_params);
  declaration->is_sealed = is_sealed;
  program_.interfaces.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}
}  // namespace muc
