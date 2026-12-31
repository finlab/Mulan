// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      type expressions, constraints, parameters, and statement-boundary lookahead
// not:       expression and statement parsing
// pass:      syntax
// concept:   types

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

bool Parser::at_primitive_type() const { return is_primitive_kind(peek().kind); }

ast::ConstraintExpr* Parser::parse_constraint() {
  ast::ConstraintExpr* left = parse_constraint_term();
  std::size_t links = 0;
  while (left != nullptr && at(TokenKind::Pipe)) {
    if (++links >= max_nesting_) {
      error(peek(), DiagId::ParseNestingTooDeep,
            "constraint nesting exceeds the " + std::to_string(max_nesting_) +
                "-level limit");
      return nullptr;
    }
    advance();
    ast::ConstraintExpr* right = parse_constraint_term();
    if (right == nullptr) return nullptr;
    left = program_.make<ast::ConstraintExpr>(
        finish(left->span), ast::ConstraintExpr::Kind::Or, nullptr, left, right);
  }
  return left;
}

ast::ConstraintExpr* Parser::parse_constraint_term() {
  NestingGuard guard(*this);
  if (!guard.ok()) return nullptr;
  ast::ConstraintExpr* left = nullptr;
  if (match(TokenKind::LParen)) {
    left = parse_constraint();
    if (left == nullptr) return nullptr;
    if (!expect(TokenKind::RParen, "')'")) return nullptr;
  } else if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::LParen) {
    const Token& name = peek();
    const InternedString predicate = intern(advance());
    advance();  // '('
    ast::TypeExpr* argument = parse_type();
    if (argument == nullptr) return nullptr;
    if (!expect(TokenKind::RParen, "')'")) return nullptr;
    left = program_.make<ast::ConstraintExpr>(
        name.span, ast::ConstraintExpr::Kind::Atom, nullptr, nullptr, nullptr);
    left->predicate = predicate;
    left->predicate_arg = argument;
  } else {
    ast::TypeExpr* atom = parse_type();
    if (atom == nullptr) return nullptr;
    left = program_.make<ast::ConstraintExpr>(
        atom->span, ast::ConstraintExpr::Kind::Atom, atom, nullptr, nullptr);
  }
  while (left != nullptr && match(TokenKind::Ampersand)) {
    ast::ConstraintExpr* right = parse_constraint_term();
    if (right == nullptr) return nullptr;
    left = program_.make<ast::ConstraintExpr>(
        left->span, ast::ConstraintExpr::Kind::And, nullptr, left, right);
  }
  return left;
}

bool Parser::at_where_clause() const {
  return at(TokenKind::Identifier) && token_text(peek()) == "where";
}

void Parser::parse_where_clause(
    const std::vector<InternedString>& type_params,
    std::vector<ast::ConstraintExpr*>& type_constraints,
    std::vector<std::pair<InternedString, ast::ConstraintExpr*>>* outer_constraints) {
  if (!at_where_clause()) return;
  advance();  // 'where'
  do {
    if (!at(TokenKind::Identifier)) {
      error(peek(), DiagId::ParseExpectedToken,
            "expected a type parameter name after 'where'");
      return;
    }
    const Token name_token = peek();
    const std::string_view name_text = token_text(name_token);
    if (name_text == "where" || name_text == "typeof") {
      error(name_token, DiagId::SemaUnsupported,
            "`" + std::string(name_text) +
                "` is reserved for a future extension and cannot be used as an identifier");
      advance();
      return;
    }
    const InternedString name = interner_.intern(name_text);
    advance();
    if (!expect(TokenKind::Colon, "':' after a where-clause type parameter")) return;
    const Span constraint_start = peek().span;
    ast::ConstraintExpr* constraint = parse_constraint();
    if (constraint == nullptr) return;
    constraint->span = Span{constraint_start.file, constraint_start.begin,
                            previous_token().span.end};
    bool matched = false;
    for (std::size_t i = 0; i < type_params.size(); ++i) {
      if (type_params[i] != name) continue;
      matched = true;
      if (i < type_constraints.size() && type_constraints[i] != nullptr) {
        error(name_token.span, DiagId::SemaDuplicateName,
              "duplicate constraint for type parameter '" + std::string(name_text) + "'");
      } else if (i < type_constraints.size()) {
        type_constraints[i] = constraint;
      }
      break;
    }
    if (!matched) {
      if (outer_constraints != nullptr &&
          scoped_type_params_.contains(std::string(name_text))) {
        bool duplicate_outer = false;
        for (const auto& [outer_name, outer_constraint] : *outer_constraints) {
          (void)outer_constraint;
          if (outer_name == name) {
            duplicate_outer = true;
            break;
          }
        }
        if (duplicate_outer) {
          error(name_token.span, DiagId::SemaDuplicateName,
                "duplicate constraint for type parameter '" + std::string(name_text) +
                    "'");
        } else {
          outer_constraints->emplace_back(name, constraint);
        }
      } else {
        error(name_token.span, DiagId::SemaUnknownName,
              "where constraint refers to unknown type parameter '" +
                  std::string(name_text) + "'");
      }
    }
  } while (match(TokenKind::Comma));
}

ast::TypeExpr* Parser::parse_type() {
  NestingGuard guard(*this);
  if (!guard.ok()) return nullptr;
  DirectiveSplitGuard directive_guard(*this, pos_, "a type", 1);
  const Span start = peek().span;
  bool is_const = false;
  bool is_weak = false;
  bool is_dynamic = false;
  bool is_unsafe = false;
  bool is_delegate = false;
  const auto at_delegate = [&]() {
    return at(TokenKind::Identifier) && token_text(peek()) == "delegate" &&
           peek(1).kind == TokenKind::LParen;
  };
  if (at_delegate()) {
    advance();
    is_delegate = true;
  }
  while (true) {
    if (match(TokenKind::KwConst)) {
      is_const = true;
    } else if (match(TokenKind::KwWeak)) {
      is_weak = true;
    } else if (match(TokenKind::KwDynamic)) {
      is_dynamic = true;
    } else if (match(TokenKind::KwUnsafe)) {
      is_unsafe = true;
    } else {
      break;
    }
  }
  // `unsafe delegate (T) => R`: the delegate marker follows the `unsafe` prefix.
  if (!is_delegate && at_delegate()) {
    advance();
    is_delegate = true;
  }

  ast::TypeExpr* type = parse_type_core();
  if (type == nullptr) return nullptr;
  if (is_const) {
    // A leading `const` qualifies the pointee/element for pointer/array types
    // (`const T*` / `const T[]`), otherwise the type itself.
    ast::TypeExpr* target = type;
    while (true) {
      if (target->kind == ast::NodeKind::PointerType) {
        target = static_cast<ast::PointerType*>(target)->element;
      } else if (target->kind == ast::NodeKind::ArrayType) {
        target = static_cast<ast::ArrayType*>(target)->element;
      } else {
        break;
      }
    }
    if (target != nullptr) target->is_const = true;
  }
  type->is_weak = is_weak || type->is_weak;
  type->is_dynamic = is_dynamic || type->is_dynamic;
  if (is_unsafe) {
    if (type->kind != ast::NodeKind::FunctionType) {
      error(peek(), DiagId::SemaUnsupported,
            "'unsafe' applies only to function types");
    } else {
      static_cast<ast::FunctionType*>(type)->is_unsafe = true;
    }
  }
  if (is_delegate) {
    if (type->kind != ast::NodeKind::FunctionType) {
      error(peek(), DiagId::SemaUnsupported,
            "'delegate' applies only to function types");
    } else {
      static_cast<ast::FunctionType*>(type)->is_delegate = true;
    }
  }

  std::size_t suffix_depth = 0;
  // Array suffixes are collected per pointer segment and folded outermost-first, so
  // `T[2][4]` is two `T[4]` rows and `[]` may only be the first array suffix.
  std::vector<ast::Node*> pending_lengths;
  const auto flush_arrays = [&]() {
    if (pending_lengths.empty()) return;
    for (std::size_t i = 0; i < pending_lengths.size(); ++i) {
      if (pending_lengths[i] == nullptr && i != 0) {
        error(peek(), DiagId::ParseUnexpectedToken,
              "'[]' must be the first (outermost) array suffix");
      }
    }
    ast::TypeExpr* built = type;
    for (std::size_t i = pending_lengths.size(); i-- > 0;) {
      built = program_.make<ast::ArrayType>(finish(start), built, pending_lengths[i]);
    }
    type = built;
    pending_lengths.clear();
  };
  while (!at_end()) {
    if (match(TokenKind::Star)) {
      if (++suffix_depth > max_nesting_) {
        error(peek(), DiagId::ParseNestingTooDeep,
              "nesting exceeds the " + std::to_string(max_nesting_) + "-level limit");
        return nullptr;
      }
      flush_arrays();
      type = program_.make<ast::PointerType>(finish(start), type);
      continue;
    }
    if (match(TokenKind::LBracket)) {
      if (++suffix_depth > max_nesting_) {
        error(peek(), DiagId::ParseNestingTooDeep,
              "nesting exceeds the " + std::to_string(max_nesting_) + "-level limit");
        return nullptr;
      }
      if (at(TokenKind::RBracket)) {
        // `T[]`: one-dimensional RC array; only valid as the first array suffix.
        advance();
        pending_lengths.push_back(nullptr);
        continue;
      }
      if (at(TokenKind::Comma)) {
        error(peek(), DiagId::ParseUnexpectedToken,
              "dynamic arrays are one-dimensional; write 'T[][N]' for rows of static arrays");
        while (!at_end() && !at(TokenKind::RBracket)) advance();
        if (!expect(TokenKind::RBracket, "']'")) return type;
        pending_lengths.push_back(nullptr);
        continue;
      }
      ast::Expr* length = parse_expression();
      if (length == nullptr) return type;
      if (at(TokenKind::Comma)) {
        error(peek(), DiagId::ParseUnexpectedToken,
              "a static array type takes one length per bracket; write 'T[2][3]'");
        while (!at_end() && !at(TokenKind::RBracket)) advance();
      }
      if (!expect(TokenKind::RBracket, "']'")) return type;
      pending_lengths.push_back(length);
      continue;
    }
    if (match(TokenKind::KwConst)) {
      // Trailing const qualifies the pointer/array itself (`T* const`).
      flush_arrays();
      type->is_const = true;
      continue;
    }
    break;
  }
  flush_arrays();
  return type;
}

ast::TypeExpr* Parser::parse_type_core() {
  const Span start = peek().span;
  if (match(TokenKind::LParen)) {
    std::vector<ast::TypeExpr*> params;
    std::vector<ast::ParamMode> param_modes;
    if (!at(TokenKind::RParen)) {
      do {
        ast::ParamMode mode = ast::ParamMode::Value;
        if (match(TokenKind::KwRef)) {
          mode = ast::ParamMode::Ref;
        } else if (match(TokenKind::KwMove)) {
          error(peek(), DiagId::SemaUnsupported,
                "'move' parameters are not supported in function types");
        } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
          advance();
          advance();
          mode = ast::ParamMode::ConstRef;
        }
        ast::TypeExpr* param = parse_type();
        if (param == nullptr) break;
        params.push_back(param);
        param_modes.push_back(mode);
      } while (match(TokenKind::Comma));
    }
    if (!expect(TokenKind::RParen, "')'")) return nullptr;
    if (!expect(TokenKind::FatArrow, "'=>' in a function type")) return nullptr;
    ast::TypeExpr* return_type = parse_type();
    if (return_type == nullptr) return nullptr;
    const bool is_noexcept = match(TokenKind::KwNoexcept);
    return program_.make<ast::FunctionType>(finish(start), std::move(params),
                                            return_type, false, is_noexcept, false,
                                            std::move(param_modes));
  }
  if (at_primitive_type() || at(TokenKind::KwSelf)) {
    const Token& token = peek();
    const InternedString name = intern(token);
    advance();
    return program_.make<ast::NamedType>(token.span, name, true);
  }
  if (at(TokenKind::Identifier)) {
    const Token& token = peek();
    std::string dotted(token_text(token));
    InternedString name = intern(token);
    advance();
    // Unit-qualified type name (`a.b.T`, S15.3.R03): dots are part of the logical name.
    while (at(TokenKind::Dot) && peek(1).kind == TokenKind::Identifier) {
      advance();
      dotted += ".";
      dotted += std::string(token_text(peek()));
      advance();
    }
    if (dotted.find('.') != std::string::npos) {
      name = interner_.intern(dotted);
    }
    if (match(TokenKind::Less)) {
      std::vector<ast::TypeExpr*> args;
      std::vector<ast::Expr*> value_args;
      std::vector<bool> value_param_flags;
      if (!at_greater()) {
        do {
          // A value argument starts with a literal, a value-expression keyword, or an
          // identifier that is not a known/enclosing type name (S10.3.R10).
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
            args.push_back(nullptr);
            value_args.push_back(value);
            value_param_flags.push_back(false);
            continue;
          }
          ast::TypeExpr* argument = parse_type();
          if (argument == nullptr) {
            // After a nesting-limit error, "expected '>'" would repeat once per enclosing
            // generic level; stop unwinding silently instead.
            if (nesting_reported_) return nullptr;
            break;
          }
          bool is_value_param = false;
          if (extend_target_params_ && match(TokenKind::Colon)) {
            if (at(TokenKind::KwIsize)) {
              advance();
              is_value_param = true;
            } else {
              error(peek(), DiagId::SemaUnsupported,
                    "extend target value parameters must be declared '<N: isize>'");
            }
          }
          args.push_back(argument);
          value_args.push_back(nullptr);
          value_param_flags.push_back(is_value_param);
        } while (match(TokenKind::Comma));
      }
      if (!consume_greater()) {
        error_expected("'>'");
        return nullptr;
      }
      auto* generic = program_.make<ast::GenericType>(finish(token.span), name,
                                                      std::move(args));
      generic->value_args = std::move(value_args);
      generic->value_param_flags = std::move(value_param_flags);
      return generic;
    }
    return program_.make<ast::NamedType>(token.span, name, false);
  }
  error(peek(), DiagId::ParseExpectedToken,
        "expected a type, found " + std::string(token_kind_name(peek().kind)));
  return nullptr;
}

std::vector<ast::Param> Parser::parse_params(bool* variadic) {
  DirectiveSplitGuard directive_guard(*this, pos_ > 0 ? pos_ - 1 : pos_,
                                      "a parameter list", 1);
  std::vector<ast::Param> params;
  if (at(TokenKind::RParen)) return params;

  do {
    if (at(TokenKind::Ellipsis)) {
      advance();
      if (variadic != nullptr) *variadic = true;
      break;
    }
    ast::Param param;
    param.span = peek().span;
    if (match(TokenKind::KwRef)) {
      param.mode = ast::ParamMode::Ref;
    } else if (match(TokenKind::KwMove)) {
      if (at(TokenKind::KwRef)) {
        error(peek(), DiagId::SemaUnsupported,
              "'move ref' is not a parameter mode; declare 'move T' and pass "
              "'move x' at the call site");
        advance();
      }
      param.mode = ast::ParamMode::Move;
    } else if (at(TokenKind::KwConst) && peek(1).kind == TokenKind::KwRef) {
      advance();
      advance();
      param.mode = ast::ParamMode::ConstRef;
    }
    const bool leading_const =
        param.mode == ast::ParamMode::Value && at(TokenKind::KwConst);

    param.type = parse_type();
    // A leading top-level `const T` parameter is the readonly parameter mode (ignored in
    // the signature); `const T*` / `const T[]` keep the qualifier on the pointee/element,
    // and a trailing `const` qualifies the type itself.
    if (leading_const && param.type != nullptr &&
        param.mode == ast::ParamMode::Value && param.type->is_const) {
      param.mode = ast::ParamMode::Const;
      param.type->is_const = false;
    }
    if (param.type == nullptr) {
      // Skip to the end of the parameter list so parsing can continue.
      while (!at_end() && !at(TokenKind::RParen) && !at(TokenKind::Comma)) advance();
    } else if (at(TokenKind::Identifier)) {
      param.name = intern(advance());
      param.span = finish(param.span);
      if (match(TokenKind::Equal)) param.default_value = parse_expression();
    } else {
      error(peek(), DiagId::ParseExpectedToken,
            "expected a parameter name, found " + std::string(token_kind_name(peek().kind)));
      while (!at_end() && !at(TokenKind::RParen) && !at(TokenKind::Comma)) advance();
    }
    params.push_back(param);
  } while (match(TokenKind::Comma));

  return params;
}

ast::BlockStmt* Parser::parse_block(bool value_block) {
  const Span start = peek().span;
  if (!expect(TokenKind::LBrace, "'{'")) return nullptr;

  auto* block = program_.make<ast::BlockStmt>(start);
  const bool saved_elision = allow_trailing_semicolon_elision_;
  const bool saved_value_context = value_block_context_;
  value_block_context_ = value_block;
  while (!at(TokenKind::RBrace) && !at_end()) {
    const std::size_t before = pos_;
    allow_trailing_semicolon_elision_ = true;
    ast::Stmt* statement = parse_statement();
    allow_trailing_semicolon_elision_ = saved_elision;
    if (statement != nullptr) block->stmts.push_back(statement);
    if (pos_ == before) advance();
  }
  allow_trailing_semicolon_elision_ = saved_elision;
  value_block_context_ = saved_value_context;
  if (!expect(TokenKind::RBrace, "'}'")) {
    block->span = finish(start);
    return block;
  }
  block->span = finish(start);
  return block;
}

bool Parser::generic_decl_ahead(std::size_t less_pos) const {
  // `G<...> name` at statement start, where G may be a generic type from another unit.
  int depth = 0;
  std::size_t i = less_pos;
  while (true) {
    const TokenKind kind = peek(i).kind;
    if (kind == TokenKind::EndOfFile) return false;
    if (kind == TokenKind::Less) {
      ++depth;
    } else if (kind == TokenKind::Greater) {
      --depth;
      if (depth == 0) {
        ++i;
        break;
      }
    } else if (kind == TokenKind::ShiftRight) {
      depth -= 2;
      if (depth <= 0) {
        ++i;
        break;
      }
    }
    ++i;
  }
  // Skip declarator suffixes (`*`, `[N]`, `[]`, `const`) before the variable name.
  while (true) {
    const TokenKind kind = peek(i).kind;
    if (kind == TokenKind::Star || kind == TokenKind::KwConst) {
      ++i;
      continue;
    }
    if (kind == TokenKind::LBracket) {
      std::size_t depth = 1;
      ++i;
      while (depth != 0) {
        const TokenKind next = peek(i).kind;
        if (next == TokenKind::EndOfFile || next == TokenKind::Semicolon) return false;
        if (next == TokenKind::LBracket) ++depth;
        if (next == TokenKind::RBracket) --depth;
        ++i;
      }
      continue;
    }
    break;
  }
  if (peek(i).kind != TokenKind::Identifier) return false;
  const TokenKind after = peek(i + 1).kind;
  return after == TokenKind::Equal || after == TokenKind::Semicolon ||
         after == TokenKind::Comma || after == TokenKind::LBracket ||
         after == TokenKind::Star;
}

bool Parser::at_decl_statement() const {
  const TokenKind kind = peek().kind;
  if (kind == TokenKind::KwConst || kind == TokenKind::KwAuto ||
      kind == TokenKind::KwDynamic || kind == TokenKind::KwRef) {
    return true;
  }
  if (is_primitive_kind(kind) || kind == TokenKind::KwSelf) return true;
  if (kind != TokenKind::Identifier) return false;
  if (token_text(peek()) == "delegate" && peek(1).kind == TokenKind::LParen) {
    return true;
  }
  // In a dotted name the token after the last component distinguishes a qualified
  // declaration from a member call, even when the first component is a known type.
  if (peek(1).kind == TokenKind::Dot) {
    std::size_t look = 1;
    while (peek(look).kind == TokenKind::Dot && peek(look + 1).kind == TokenKind::Identifier) {
      look += 2;
    }
    if (peek(look).kind == TokenKind::Less) return generic_decl_ahead(look);
    if (declared_types_.contains(std::string(token_text(peek(look - 1))))) {
      // `obj.Item[i] = value` can still be a field access when Item is also a type.
      // Walk complete type suffixes, then look for the declaration's variable name.
      while (true) {
        if (peek(look).kind == TokenKind::Star || peek(look).kind == TokenKind::KwConst) {
          ++look;
        } else if (peek(look).kind == TokenKind::LBracket) {
          std::size_t depth = 1;
          while (depth != 0) {
            const TokenKind next = peek(++look).kind;
            if (next == TokenKind::EndOfFile || next == TokenKind::Semicolon) return false;
            if (next == TokenKind::LBracket) ++depth;
            if (next == TokenKind::RBracket) --depth;
          }
          ++look;
        } else {
          break;
        }
      }
    }
    return peek(look).kind == TokenKind::Identifier;
  }
  if (peek(1).kind == TokenKind::LParen || generic_type_access_ahead(1)) return false;
  // A known user type or a generic type parameter starts a declaration, including
  // pointer/array declarators (`P* q`, `T[] a`).
  const std::string type_name(token_text(peek()));
  if (declared_types_.contains(type_name) || scoped_type_params_.contains(type_name)) {
    return true;
  }
  // Builtin value/exception type names are not in `declared_types_` but still start a
  // declaration with pointer/array declarators (`String[] parts`).
  if (type_name == "String" || type_name == "Exception" ||
      type_name == "IndexException" || type_name == "KeyException" ||
      type_name == "NullReferenceException" ||
      type_name == "TypeCastException" ||
      type_name == "BorrowConflictException" || type_name == "InvalidOperationException" ||
      type_name == "ArithmeticException" || type_name == "OutOfMemoryException" ||
      type_name == "ThreadStartException" || type_name == "StackOverflowException") {
    return true;
  }
  // Generic type names (local or imported) start a declaration: `G<int> value = ...`.
  if (peek(1).kind == TokenKind::Less && generic_decl_ahead(1)) return true;
  return peek(1).kind == TokenKind::Identifier;
}
}  // namespace muc
