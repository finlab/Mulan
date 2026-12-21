// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      top-level item dispatch, function declarations, type aliases, and extend blocks
// not:       aggregate type declarations
// pass:      syntax
// concept:   declarations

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

bool Parser::parse_layout_modifiers(ast::LayoutSpec& layout) {
  while (at(TokenKind::KwPacked) ||
         (at(TokenKind::Identifier) && token_text(peek()) == "align" &&
          peek(1).kind == TokenKind::LParen)) {
    if (match(TokenKind::KwPacked)) {
      if (layout.packed) {
        error(peek(), DiagId::LayoutDuplicate, "duplicate 'packed' layout modifier");
      }
      layout.packed = true;
    } else {
      const Token align_token = peek();
      advance();  // 'align'
      advance();  // '('
      if (layout.align_expr != nullptr) {
        error(align_token, DiagId::LayoutDuplicate,
              "duplicate 'align(N)' layout modifier");
      }
      ast::Expr* expr = parse_expression();
      if (expr == nullptr || !expect(TokenKind::RParen, "')'")) {
        error(align_token, DiagId::AlignConst,
              "'align' requires a positive integer constant");
        return false;
      }
      layout.align_expr = expr;
      // Fold what the parser can; HIR resolves value parameters and sizeof/alignof.
      if (const auto folded = eval_int_constant(*expr);
          folded.has_value() && *folded > 0 && *folded <= 0xFFFFFFFFll) {
        layout.align = static_cast<std::uint32_t>(*folded);
      }
    }
  }
  return true;
}

void Parser::parse_top_item() {
  ast::Visibility visibility = ast::Visibility::None;
  switch (peek().kind) {
    case TokenKind::KwPublic: visibility = ast::Visibility::Public; advance(); break;
    case TokenKind::KwPrivate: visibility = ast::Visibility::Private; advance(); break;
    case TokenKind::KwInternal: visibility = ast::Visibility::Internal; advance(); break;
    default: break;
  }
  if (visibility != ast::Visibility::None && !at_end()) {
    check_directive_boundary(previous_token(), peek(),
                             "a visibility modifier from its declaration");
  }
  // Contextual `builtin` marks a toolchain-provided function declaration (S18.5.R10).
  const bool is_builtin = match(TokenKind::KwBuiltin);
  // Contextual `type` introduces a unit-level type alias (S10.3.R06).
  if (type_alias_ahead()) {
    parse_type_alias(visibility);
    return;
  }
  // Legacy class modifiers (S08.2.R05.2) are migration errors; `sealed`/`open`
  // before `interface` remain interface modifiers.
  {
    const bool legacy_kw = at(TokenKind::KwFinal) || at(TokenKind::KwOverride) ||
                           at(TokenKind::KwVirtual);
    const bool legacy_word =
        at(TokenKind::Identifier) &&
        (token_text(peek()) == "abstract" || token_text(peek()) == "sealed" ||
         token_text(peek()) == "open") &&
        peek(1).kind == TokenKind::KwClass;
    if (legacy_kw && (peek(1).kind == TokenKind::KwClass ||
                      peek(1).kind == TokenKind::KwStruct)) {
      error(peek(), DiagId::ClassLegacyModifier,
            "legacy class modifiers are not supported in 0.1");
      advance();
      return;
    }
    if (legacy_word) {
      error(peek(), DiagId::ClassLegacyModifier,
            "legacy class modifiers are not supported in 0.1");
      advance();
      return;
    }
  }
  // Contextual `sealed` / `open` before `interface` (S09.3.R01.2); `open` is the default.
  if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::KwInterface) {
    const std::string_view modifier = token_text(peek());
    if (modifier == "sealed" || modifier == "open") {
      const bool is_sealed = modifier == "sealed";
      advance();
      parse_interface_decl(visibility, is_sealed);
      return;
    }
  }
  if (at(TokenKind::KwUnit) || at(TokenKind::KwUse)) {
    const bool is_use = at(TokenKind::KwUse);
    const Token use_start = peek();
    if (is_use) {
      std::uint32_t statement_end = use_start.span.end;
      for (std::size_t i = pos_; i < tokens_.tokens.size(); ++i) {
        const Token& candidate = tokens_.tokens[i];
        if (candidate.kind == TokenKind::EndOfFile) break;
        if (sources_.line_of(candidate.span.file, candidate.span.begin) !=
            sources_.line_of(use_start.span.file, use_start.span.begin)) {
          break;
        }
        if (candidate.kind == TokenKind::Semicolon) {
          statement_end = candidate.span.end;
          break;
        }
        statement_end = candidate.span.end;
      }
      const std::string_view use_text = sources_.text(
          Span{use_start.span.file, use_start.span.begin, statement_end});
      const bool path_syntax = use_text.find('/') != std::string_view::npos ||
                               use_text.find('\\') != std::string_view::npos ||
                               use_text.find(".mu") != std::string_view::npos;
      if (path_syntax) {
        error(use_start.span, DiagId::UseFilesystemPath,
              "use syntax must be a unit name, not a filesystem path");
        while (!at_end() && !at(TokenKind::Semicolon) &&
               sources_.line_of(peek().span.file, peek().span.begin) ==
                   sources_.line_of(use_start.span.file, use_start.span.begin)) {
          advance();
        }
        if (at(TokenKind::Semicolon)) advance();
        return;
      }
    }
    advance();
    const auto skip_relative_dots = [&]() {
      // Leading dots may lex as `.` / `..` / `...` tokens: `.x`, `..x`, `...x`.
      while (true) {
        if (match(TokenKind::Dot)) continue;
        if (match(TokenKind::DotDot)) continue;
        if (match(TokenKind::Ellipsis)) continue;
        break;
      }
    };
    if (is_use) {
      // `use a.b [as x], c.d, ...;` with an accepted trailing comma, plus grouped
      // `use std.{vector, map};` expanding to one import per item (S15.3.R02.1).
      const auto parse_use_item = [&]() -> bool {
        skip_relative_dots();
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken,
                "expected a unit name after 'use' or ','");
          return false;
        }
        const Span name_span = peek().span;
        std::string name(token_text(peek()));
        advance();
        while (at(TokenKind::Dot)) {
          if (peek(1).kind == TokenKind::LBrace) {
            advance();  // '.'
            advance();  // '{'
            if (at(TokenKind::RBrace)) {
              error(peek(), DiagId::ParseExpectedToken,
                    "expected a unit name inside grouped 'use'");
              return false;
            }
            std::unordered_set<std::string> grouped_seen;
            while (true) {
              if (!at(TokenKind::Identifier)) {
                error(peek(), DiagId::ParseExpectedToken,
                      "expected a unit name inside grouped 'use'");
                return false;
              }
              const Span segment_span = peek().span;
              std::string item = name + "." + std::string(token_text(peek()));
              advance();
              if (at(TokenKind::Dot)) {
                error(peek(), DiagId::ParseExpectedToken,
                      "grouped 'use' items must be single unit name segments");
                return false;
              }
              std::string item_alias;
              Span item_alias_span{};
              if (match(TokenKind::KwAs)) {
                if (!at(TokenKind::Identifier)) {
                  error(peek(), DiagId::ParseExpectedToken,
                        "expected an alias name after 'as'");
                  return false;
                }
                item_alias_span = peek().span;
                item_alias = std::string(token_text(peek()));
                advance();
              }
              if (!grouped_seen.insert(item).second) {
                error(segment_span, DiagId::SemaDuplicateName,
                      "duplicate unit '" + item + "' in grouped 'use'");
              }
              program_.uses.push_back(ast::UseDecl{std::move(item), std::move(item_alias),
                                                   segment_span, item_alias_span});
              if (match(TokenKind::Comma)) {
                if (at(TokenKind::RBrace)) break;
                continue;
              }
              break;
            }
            if (!expect(TokenKind::RBrace, "'}'")) return false;
            if (at(TokenKind::KwAs)) {
              error(peek(), DiagId::SemaUnsupported,
                    "a grouped 'use' cannot take an alias");
              return false;
            }
            return true;
          }
          advance();  // '.'
          if (!at(TokenKind::Identifier)) {
            error(peek(), DiagId::ParseExpectedToken,
                  "expected a unit name segment after '.'");
            return false;
          }
          name += ".";
          name += std::string(token_text(peek()));
          advance();
        }
        std::string alias;
        Span alias_span{};
        if (match(TokenKind::KwAs)) {
          if (!at(TokenKind::Identifier)) {
            error(peek(), DiagId::ParseExpectedToken,
                  "expected an alias name after 'as'");
            return false;
          }
          alias_span = peek().span;
          alias = std::string(token_text(peek()));
          advance();
        }
        program_.uses.push_back(ast::UseDecl{std::move(name), std::move(alias), name_span,
                                             alias_span});
        return true;
      };
      if (!parse_use_item()) {
        skip_top_item();
        return;
      }
      while (match(TokenKind::Comma)) {
        if (at(TokenKind::Semicolon)) break;
        if (!parse_use_item()) {
          skip_top_item();
          return;
        }
      }
      if (!expect(TokenKind::Semicolon, "';'")) {
        skip_top_item();
      } else {
        program_.last_use_end = finish(use_start.span).end;
      }
      return;
    }
    std::string name;
    Span name_span{};
    // `unit;` / `public unit;` omit the name (it defaults to the file stem, S15.3.R01.3).
    if (!at(TokenKind::Semicolon)) {
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken,
              "expected a unit name or ';' after 'unit'");
        skip_top_item();
        return;
      }
      name_span = peek().span;
      name = std::string(token_text(peek()));
      advance();
      while (match(TokenKind::Dot)) {
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken,
                "expected a unit name segment after '.'");
          skip_top_item();
          return;
        }
        name += ".";
        name += std::string(token_text(peek()));
        advance();
      }
    }
    if (!expect(TokenKind::Semicolon, "';'")) {
      skip_top_item();
      return;
    }
    if (!unit_header_allowed_) {
      error(use_start, DiagId::UnitHeaderPosition,
            unit_header_seen_
                ? "duplicate unit header; a unit may declare at most one header"
                : "unit header must be the first non-comment token of the file");
      return;
    }
    unit_header_seen_ = true;
    program_.unit_name = std::move(name);
    if (visibility == ast::Visibility::Public) {
      program_.unit_visibility = ast::Visibility::Public;
    } else if (visibility == ast::Visibility::Private) {
      program_.unit_visibility = ast::Visibility::Private;
    }
    return;
  }

  const Token unsafe_token = peek();
  const bool is_unsafe = match(TokenKind::KwUnsafe);
  if (at(TokenKind::KwConst) && peek(1).kind != TokenKind::KwRef &&
      peek(1).kind != TokenKind::KwClass && peek(1).kind != TokenKind::KwStruct) {
    if (peek(1).kind == TokenKind::KwAuto) {
      advance();  // const
      advance();  // auto
      if (!at(TokenKind::Identifier)) {
        error(peek(), DiagId::ParseExpectedToken, "expected a constant name");
        skip_top_item();
        return;
      }
      const Token& name_token = peek();
      const InternedString name = intern(advance());
      if (!match(TokenKind::Equal)) {
        error(peek(), DiagId::ParseExpectedToken,
              "a unit-level const requires an initializer");
        skip_top_item();
        return;
      }
      ast::Expr* init = parse_expression();
      if (!expect(TokenKind::Semicolon, "';'")) {
        skip_top_item();
        return;
      }
      if (init == nullptr) return;
      auto* declaration = program_.make<ast::GlobalConstDecl>(
          finish(name_token.span), visibility, name, nullptr, init);
      declaration->is_auto = true;
      declaration->declaration_order = program_.next_declaration_order++;
      program_.global_consts.push_back(declaration);
      return;
    }
    // Distinguish a unit-level const declaration from a function whose return type is
    // const-qualified (`const int X = 5;` vs `const S* f() { ... }`).
    const std::size_t saved = pos_;
    ast::TypeExpr* probe = parse_type();
    if (probe != nullptr && at(TokenKind::Identifier)) {
      const std::size_t after_name = pos_ + 1;
      const TokenKind after_kind =
          after_name < tokens_.tokens.size() ? tokens_.tokens[after_name].kind
                                             : TokenKind::EndOfFile;
      if (after_kind != TokenKind::LParen && after_kind != TokenKind::Less) {
        pos_ = saved;
        match(TokenKind::KwConst);  // manifest constants are immutable already
        ast::TypeExpr* type = parse_type();
        if (type == nullptr) {
          skip_top_item();
          return;
        }
        if (!at(TokenKind::Identifier)) {
          error(peek(), DiagId::ParseExpectedToken, "expected a constant name");
          skip_top_item();
          return;
        }
        const Token& name_token = peek();
        const InternedString name = intern(advance());
        if (!match(TokenKind::Equal)) {
          error(peek(), DiagId::ParseExpectedToken,
                "a unit-level const requires an initializer");
          skip_top_item();
          return;
        }
        ast::Expr* init = parse_expression();
        if (!expect(TokenKind::Semicolon, "';'")) {
          skip_top_item();
          return;
        }
        if (init == nullptr) return;
        auto* declaration = program_.make<ast::GlobalConstDecl>(
            finish(name_token.span), visibility, name, type, init);
        declaration->declaration_order = program_.next_declaration_order++;
        program_.global_consts.push_back(declaration);
        if (const auto constant = eval_int_constant(*init); constant.has_value()) {
          manifest_values_[std::string(interner_.view(name))] = *constant;
        }
        return;
      }
    }
    // A function declaration with a const-qualified return type.
    pos_ = saved;
    pending_greater_ = 0;
  }

  if (match(TokenKind::KwExtend)) {
    const bool saved_extend_params = extend_target_params_;
    extend_target_params_ = true;
    ast::TypeExpr* target = parse_type();
    extend_target_params_ = saved_extend_params;
    if (target == nullptr) {
      skip_top_item();
      return;
    }
    if (at(TokenKind::LBrace)) {
      std::vector<InternedString> target_type_params;
      if (target->kind == ast::NodeKind::GenericType) {
        const auto& generic = static_cast<const ast::GenericType&>(*target);
        for (const ast::TypeExpr* argument : generic.args) {
          if (argument != nullptr && argument->kind == ast::NodeKind::NamedType) {
            const auto& named = static_cast<const ast::NamedType&>(*argument);
            if (!named.builtin) target_type_params.push_back(named.name);
          }
        }
      }
      std::vector<ast::FuncDecl*> methods = parse_extend_methods(target_type_params);
      program_.extends.push_back(program_.make<ast::ExtendDecl>(
          finish(peek().span), target, std::vector<ast::TypeExpr*>{},
          std::move(methods), visibility));
      return;
    }
    if (!(at(TokenKind::Identifier) && token_text(peek()) == "with")) {
      error(peek(), DiagId::ParseExpectedToken,
            "expected '{' (extension methods) or 'with' after the extended type");
      skip_top_item();
      return;
    }
    advance();
    std::vector<ast::TypeExpr*> interfaces;
    do {
      ast::TypeExpr* interface = parse_type();
      if (interface == nullptr) {
        skip_top_item();
        return;
      }
      interfaces.push_back(interface);
    } while (match(TokenKind::Comma));
    if (!expect(TokenKind::Semicolon, "';'")) {
      skip_top_item();
      return;
    }
    program_.extends.push_back(
        program_.make<ast::ExtendDecl>(finish(peek().span), target,
                                       std::move(interfaces), std::vector<ast::FuncDecl*>{},
                                       visibility));
    return;
  }

  bool is_shared = false;
  if (match(TokenKind::KwShared)) {
    is_shared = true;
    if (!at(TokenKind::KwClass)) {
      error(peek(), DiagId::SemaUnsupported,
            "'shared' is only allowed on class declarations");
    }
  }

  bool is_nocopy = false;
  bool is_nomove = false;
  while (at(TokenKind::Identifier) &&
         (token_text(peek()) == "nocopy" || token_text(peek()) == "nomove")) {
    if (token_text(peek()) == "nocopy") {
      if (is_nocopy) error(peek(), DiagId::SemaDuplicateName, "duplicate 'nocopy' modifier");
      is_nocopy = true;
    } else {
      if (is_nomove) error(peek(), DiagId::SemaDuplicateName, "duplicate 'nomove' modifier");
      is_nomove = true;
    }
    advance();
  }

  ast::LayoutSpec layout;
  if (!parse_layout_modifiers(layout)) {
    skip_top_item();
    return;
  }

  bool is_const_decl = false;
  if (at(TokenKind::KwConst) &&
      (peek(1).kind == TokenKind::KwClass || peek(1).kind == TokenKind::KwStruct)) {
    advance();
    is_const_decl = true;
    if (is_shared) {
      error(peek(), DiagId::SemaUnsupported,
            "'const shared class' is not supported in 0.1");
    }
  }

  // Capability modifiers are a struct-only mechanism (00 decision 11): a POD union/variant,
  // an enum/interface, or a function/global cannot declare nocopy/nomove.
  if ((is_nocopy || is_nomove) && !at(TokenKind::KwStruct)) {
    error(peek(), DiagId::SemaUnsupported,
          "nocopy/nomove are only allowed on struct declarations");
  }
  if (is_shared && (is_nocopy || is_nomove)) {
    error(peek(), DiagId::SemaUnsupported,
          "nocopy/nomove are only allowed on struct declarations");
  }

  if (at(TokenKind::KwStruct)) {
    auto* declaration = parse_struct_decl(visibility, layout);
    if (declaration != nullptr) {
      declaration->is_nocopy = is_nocopy;
      declaration->is_nomove = is_nomove;
      declaration->is_const_decl = is_const_decl;
    }
    return;
  }
  if (at(TokenKind::KwClass)) {
    if (layout.packed || layout.align_expr != nullptr) {
      error(peek(), DiagId::LayoutTarget,
            "layout modifiers are not allowed on classes");
    }
    auto* declaration = parse_struct_decl(visibility, ast::LayoutSpec{}, true);
    if (declaration != nullptr) {
      declaration->is_shared = is_shared;
      declaration->is_const_decl = is_const_decl;
    }
    return;
  }
  if (at(TokenKind::KwEnum)) {
    if (layout.packed || layout.align_expr != nullptr) {
      error(peek(), DiagId::LayoutTarget,
            "layout modifiers are not allowed on enums");
    }
    parse_enum_decl(visibility);
    return;
  }
  if (at(TokenKind::KwUnion)) {
    parse_union_decl(visibility, layout, is_unsafe);
    return;
  }
  if (at(TokenKind::KwVariant)) {
    parse_variant_decl(visibility, layout);
    return;
  }
  if (at(TokenKind::KwInterface)) {
    if (layout.packed || layout.align_expr != nullptr) {
      error(peek(), DiagId::LayoutTarget,
            "layout modifiers are not allowed on interfaces");
    }
    parse_interface_decl(visibility);
    return;
  }
  if (layout.packed || layout.align_expr != nullptr) {
    error(peek(), DiagId::LayoutTarget,
          "layout modifiers apply only to struct or union declarations");
    skip_top_item();
    return;
  }

  if (match(TokenKind::KwExport)) {
    const std::size_t saved = pos_;
    ast::TypeExpr* type = parse_type();
    if (type != nullptr && at(TokenKind::Identifier)) {
      const Token& name_token = peek();
      const InternedString name = intern(advance());
      ast::Expr* initializer = nullptr;
      if (match(TokenKind::Equal)) {
        initializer = parse_expression();
      }
      if (match(TokenKind::Semicolon)) {
        auto* declaration = program_.make<ast::ExportVarDecl>(
            finish(name_token.span), visibility, name, type);
        declaration->initializer = initializer;
        program_.export_vars.push_back(declaration);
        return;
      }
    }
    pos_ = saved;
    pending_greater_ = 0;
    if (is_unsafe) check_unsafe_fn_safety_doc(unsafe_token);
    parse_function(visibility, is_unsafe, false, true);
    return;
  }
  if (match(TokenKind::KwExtern)) {
    const std::size_t saved = pos_;
    ast::TypeExpr* type = parse_type();
    if (type != nullptr && at(TokenKind::Identifier)) {
      const Token& name_token = peek();
      const InternedString name = intern(advance());
      if (match(TokenKind::Semicolon)) {
        auto* declaration = program_.make<ast::ExternVarDecl>(
            finish(name_token.span), visibility, name, type);
        program_.extern_vars.push_back(declaration);
        return;
      }
    }
    pos_ = saved;
    pending_greater_ = 0;
    if (is_unsafe) check_unsafe_fn_safety_doc(unsafe_token);
    parse_function(visibility, is_unsafe, true);
    return;
  }
  if (!at(TokenKind::KwRef) &&
      !(at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef)) {
    const std::size_t saved = pos_;
    ast::TypeExpr* type = parse_type();
    if (type != nullptr && at(TokenKind::Identifier)) {
      const Token& name_token = peek();
      const InternedString name = intern(advance());
      if (match(TokenKind::Semicolon)) {
        if (!is_unsafe) {
          error(name_token, DiagId::UnsafeUnitVarMissing,
                "unit-level variables must be declared unsafe");
        }
        auto* declaration = program_.make<ast::GlobalVarDecl>(
            finish(name_token.span), visibility, name, type, is_unsafe);
        declaration->declaration_order = program_.next_declaration_order++;
        program_.global_vars.push_back(declaration);
        return;
      }
      if (match(TokenKind::Equal)) {
        if (!is_unsafe) {
          error(name_token, DiagId::UnsafeUnitVarMissing,
                "unit-level variables must be declared unsafe");
        }
        ast::Expr* init = parse_expression();
        if (!expect(TokenKind::Semicolon, "';'")) {
          skip_top_item();
          return;
        }
        if (init == nullptr) return;
        auto* declaration = program_.make<ast::GlobalVarDecl>(
            finish(name_token.span), visibility, name, type, is_unsafe);
        declaration->init = init;
        declaration->declaration_order = program_.next_declaration_order++;
        program_.global_vars.push_back(declaration);
        return;
      }
    }
    pos_ = saved;
    pending_greater_ = 0;
  }
  if (at_function_start()) {
    if (is_unsafe) check_unsafe_fn_safety_doc(unsafe_token);
    parse_function(visibility, is_unsafe, false, false, is_builtin);
    return;
  }

  error(peek(), DiagId::ParseUnexpectedToken,
        "expected a function declaration, found " + std::string(token_kind_name(peek().kind)) +
            " (only functions are parsed at this stage)");
  skip_top_item();
}

void Parser::parse_function(ast::Visibility visibility, bool is_unsafe,
                            bool is_extern, bool is_export, bool is_builtin) {
  const Span start = peek().span;

  bool returns_ref = false;
  bool returns_const_ref = false;
  if (match(TokenKind::KwRef)) {
    returns_ref = true;
  } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
    advance();
    advance();
    returns_ref = true;
    returns_const_ref = true;
  }

  ast::TypeExpr* return_type = parse_type();
  if (return_type == nullptr) {
    skip_top_item();
    return;
  }
  if (!at(TokenKind::Identifier)) {
    error(peek(), DiagId::ParseExpectedToken,
          "expected a function name, found " + std::string(token_kind_name(peek().kind)));
    skip_top_item();
    return;
  }
  const Span name_span = peek().span;
  const InternedString name = intern(advance());
  if (!at_end()) {
    check_directive_boundary(previous_token(), peek(), "a function signature");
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
      return;
    }
  }

  ScopedTypeParams type_param_scope(*this, type_params, interner_);

  if (!expect(TokenKind::LParen, "'('")) {
    skip_top_item();
    return;
  }
  bool is_variadic = false;
  std::vector<ast::Param> params = parse_params(&is_variadic);
  if (!expect(TokenKind::RParen, "')'")) {
    skip_top_item();
    return;
  }
  const bool is_noexcept = match(TokenKind::KwNoexcept);
  parse_where_clause(type_params, type_constraints, nullptr);

  ast::BlockStmt* body = nullptr;
  if (match(TokenKind::Semicolon)) {
    body = nullptr;
  } else if (is_extern) {
    error(peek(), DiagId::SemaUnsupported,
          "an extern declaration cannot have a body");
    skip_top_item();
    return;
  } else if (at(TokenKind::LBrace)) {
    body = parse_block();
  } else {
    error_expected("'{' or ';'");
    skip_top_item();
    return;
  }
  if (body == nullptr && !is_extern && !is_export && !is_builtin) {
    error(name_span, DiagId::SemaUnsupported,
          "a function declaration must have a body; 0.1 has no forward declarations");
  }

  auto* function = program_.make<ast::FuncDecl>(finish(start), visibility, is_unsafe, returns_ref,
                                                return_type, name, std::move(params), body);
  function->is_extern = is_extern;
  function->is_export = is_export;
  function->is_builtin = is_builtin;
  if (is_builtin && body != nullptr) {
    error(peek(), DiagId::SemaUnsupported,
          "a builtin declaration cannot have a body");
    function->body = nullptr;
  }
  function->returns_const_ref = returns_const_ref;
  function->is_noexcept = is_noexcept;
  function->is_variadic = is_variadic;
  if (is_variadic && !is_extern) {
    error(peek(), DiagId::SemaUnsupported,
          "variadic parameters are only allowed on extern functions");
  }
  function->type_params = std::move(type_params);
  function->type_constraints = std::move(type_constraints);
  function->value_params = std::move(value_params);
  program_.functions.push_back(function);
}

bool Parser::type_alias_ahead() const {
  if (!at(TokenKind::Identifier) || token_text(peek()) != "type") return false;
  if (peek(1).kind != TokenKind::Identifier) return false;
  std::size_t i = 2;
  if (peek(i).kind == TokenKind::Less) {
    int depth = 0;
    bool done = false;
    while (!done) {
      const TokenKind kind = peek(i).kind;
      if (kind == TokenKind::EndOfFile) return false;
      if (kind == TokenKind::Less) {
        ++depth;
      } else if (kind == TokenKind::Greater) {
        --depth;
        if (depth == 0) done = true;
      } else if (kind == TokenKind::ShiftRight) {
        depth -= 2;
        if (depth <= 0) done = true;
      }
      ++i;
    }
  }
  if (peek(i).kind == TokenKind::Identifier && token_text(peek(i)) == "where") {
    while (peek(i).kind != TokenKind::Equal && peek(i).kind != TokenKind::EndOfFile &&
           peek(i).kind != TokenKind::Semicolon) {
      ++i;
    }
  }
  return peek(i).kind == TokenKind::Equal;
}

ast::TypeAliasDecl* Parser::parse_type_alias(ast::Visibility visibility) {
  const Span start = peek().span;
  advance();  // 'type'
  const InternedString name = intern(advance());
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
  parse_where_clause(type_params, type_constraints, nullptr);
  if (!expect(TokenKind::Equal, "'=' in a type alias")) {
    skip_top_item();
    return nullptr;
  }
  ast::TypeExpr* target = parse_type();
  if (target == nullptr) {
    skip_top_item();
    return nullptr;
  }
  if (!expect(TokenKind::Semicolon, "';'")) {
    skip_top_item();
    return nullptr;
  }
  auto* declaration = program_.make<ast::TypeAliasDecl>(
      finish(start), visibility, name, target);
  declaration->type_params = std::move(type_params);
  declaration->type_constraints = std::move(type_constraints);
  declaration->value_params = std::move(value_params);
  program_.type_aliases.push_back(declaration);
  declared_types_.insert(std::string(interner_.view(name)));
  return declaration;
}

std::vector<ast::FuncDecl*> Parser::parse_extend_methods(
    const std::vector<InternedString>& target_type_params) {
  std::vector<ast::FuncDecl*> methods;
  if (!expect(TokenKind::LBrace, "'{'")) return methods;
  ScopedTypeParams target_type_params_scope(*this, target_type_params, interner_);
  while (!at(TokenKind::RBrace) && !at_end()) {
    if (at(TokenKind::KwStatic)) {
      error(peek(), DiagId::SemaUnsupported,
            "an extension cannot declare a static method");
      skip_statement();
      continue;
    }
    const Span member_start = peek().span;
    const Token unsafe_token = peek();
    const bool method_unsafe = match(TokenKind::KwUnsafe);
    if (method_unsafe) check_unsafe_fn_safety_doc(unsafe_token);
    bool returns_ref = false;
    bool returns_const_ref = false;
    if (match(TokenKind::KwRef)) {
      returns_ref = true;
    } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
      advance();  // 'const'
      advance();  // 'ref'
      returns_ref = true;
      returns_const_ref = true;
    }
    ast::TypeExpr* type = parse_type();
    if (type == nullptr) {
      skip_statement();
      continue;
    }
    if (at(TokenKind::Identifier) && token_text(peek()) == "operator") {
      error(peek(), DiagId::SemaUnsupported,
            "operators cannot be declared in an extension");
      skip_statement();
      continue;
    }
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken, "expected an extension method name");
      skip_statement();
      continue;
    }
    if (peek(1).kind != TokenKind::LParen && peek(1).kind != TokenKind::Less) {
      error(peek(), DiagId::ParseExpectedToken,
            "expected '(' or '<' after the method name");
      skip_statement();
      continue;
    }
    const InternedString method_name = intern(advance());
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
    advance();  // '('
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
    parse_where_clause(method_type_params, method_type_constraints,
                       &method_outer_constraints);
    if (!at(TokenKind::LBrace)) {
      error_expected("'{' for an extension method body");
      skip_statement();
      continue;
    }
    ast::BlockStmt* body = parse_block();
    if (body == nullptr) continue;
    ast::FuncDecl* method = program_.make<ast::FuncDecl>(
        finish(member_start), ast::Visibility::None, method_unsafe, returns_ref, type,
        method_name, std::move(params), body);
    method->type_params = std::move(method_type_params);
    method->type_constraints = std::move(method_type_constraints);
    method->value_params = std::move(method_value_params);
    method->outer_constraints = std::move(method_outer_constraints);
    method->is_const_method = is_const_method;
    method->is_move_method = is_move_method;
    method->returns_ref = returns_ref;
    method->returns_const_ref = returns_const_ref;
    method->is_noexcept = method_noexcept;
    methods.push_back(method);
  }
  if (!expect(TokenKind::RBrace, "'}'")) {
    skip_top_item();
  }
  match(TokenKind::Semicolon);
  return methods;
}
}  // namespace muc
