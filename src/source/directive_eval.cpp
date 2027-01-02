// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      directive/manifest constant-expression evaluator
// not:       token splicing (source/directive.cpp) or the public directive API
// pass:      source
// concept:   conditional compilation

#include "source/directive_eval.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "base/string_literal.hpp"
#include "config/builtin_layout.hpp"
#include "source/directive.hpp"
#include "source/source_manager.hpp"
#include "source/unit_name.hpp"
#include "syntax/lex/token.hpp"

namespace muc {
namespace {

std::int64_t wrap_integer(std::int64_t value, int bits, bool is_unsigned) {
  return int_ops::wrap_integer(value, bits, is_unsigned);
}

bool common_unsigned(const DirectiveValue& lhs, const DirectiveValue& rhs) {
  return int_ops::common_unsigned(lhs.is_unsigned, lhs.bits, rhs.is_unsigned, rhs.bits);
}

std::uint64_t as_unsigned_bits(std::int64_t value, int bits) {
  return int_ops::as_unsigned_bits(value, bits);
}

// S04.5.R01.1: Mulan has no C-style small-integer promotion; operands keep their width.
DirectiveValue promoted(DirectiveValue value) { return value; }

enum class TypeKindish { Other, Int, Bool };

DirectiveValue unit_const_value(const UnitConstValue& constant) {
  DirectiveValue value;
  if (constant.is_enum) {
    value.kind = DirectiveValue::Kind::Enum;
    value.enum_type = constant.enum_type;
    value.text = constant.enum_member;
    value.integer = constant.integer;
  } else if (constant.is_float) {
    value.kind = DirectiveValue::Kind::Float;
    value.floating = constant.floating;
    value.bits = constant.bits;
  } else if (constant.is_bool) {
    value.kind = DirectiveValue::Kind::Bool;
    value.boolean = constant.boolean;
  } else {
    value.kind = DirectiveValue::Kind::Int;
    value.integer = constant.integer;
    value.bits = constant.bits;
    value.is_unsigned = constant.is_unsigned;
  }
  return value;
}

class Evaluator {
 public:
  Evaluator(const TokenStream& tokens, const SourceManager& sources, const TargetInfo& target,
            const BuildConfig& build, const std::map<std::string, std::string>& defines,
            const std::map<std::string, DirectiveValue>& user_consts,
            const UnitConstMap& unit_consts,
            const std::unordered_set<std::string>& active_units,
            const UnitAliasMap& active_aliases, bool comptime_visible,
            std::size_t begin, std::size_t end, DiagnosticSink& diag,
            const DirectiveTypeResolver& type_resolver, const TokenStream& prefix_source,
            std::size_t prefix_end, bool quiet = false)
      : tokens_(tokens),
        sources_(sources),
        target_(target),
        build_(build),
        defines_(defines),
        user_consts_(user_consts),
        unit_consts_(unit_consts),
        active_units_(active_units),
        active_aliases_(active_aliases),
        alias_bindings_(active_aliases.begin(), active_aliases.end()),
        imported_unit_keys_(active_units.begin(), active_units.end()),
        comptime_visible_(comptime_visible),
        end_(end),
        diag_(diag),
        begin_(begin),
        index_(begin),
        type_resolver_(type_resolver),
        prefix_source_(prefix_source),
        prefix_end_(prefix_end),
        quiet_(quiet) {}

  bool evaluate(DirectiveValue& out) {
    ok_ = true;
    out = parse_or();
    if (index_ != end_ && peek().kind == TokenKind::Semicolon) ++index_;
    if (index_ != end_) {
      fail(peek().span, "unexpected token in directive condition");
    }
    return ok_;
  }

 private:
  [[nodiscard]] bool at_end() const { return index_ >= end_; }
  [[nodiscard]] const Token& peek() const {
    return index_ < end_ ? tokens_.tokens[index_] : tokens_.tokens[end_];
  }
  const Token& advance() { return tokens_.tokens[index_++]; }

  [[nodiscard]] bool at(TokenKind kind) const { return !at_end() && peek().kind == kind; }
  bool match(TokenKind kind) {
    if (!at(kind)) return false;
    ++index_;
    return true;
  }
  [[nodiscard]] bool at_keyword(std::string_view text) const {
    if (at_end()) return false;
    const Token& token = peek();
    return token.kind == TokenKind::KwAnd ? text == "and"
           : token.kind == TokenKind::KwOr ? text == "or"
           : token.kind == TokenKind::KwNot ? text == "not"
                                            : token.kind == TokenKind::KwTrue
                                                ? text == "true"
                                                : token.kind == TokenKind::KwFalse
                                                      ? text == "false"
                                                      : false;
  }

  void fail(Span span, std::string message) {
    if (ok_ && !quiet_) {
      Diagnostic diagnostic = make_diagnostic(DiagId::DirectiveError, std::move(message));
      diagnostic.primary = span;
      diag_.report(std::move(diagnostic));
    }
    ok_ = false;
  }

  bool enter_nesting(Span span) {
    constexpr std::size_t kMaxNesting = 256;
    if (nesting_depth_ >= kMaxNesting) {
      fail(span, "directive condition nesting exceeds the 256-level limit");
      return false;
    }
    ++nesting_depth_;
    return true;
  }

  void leave_nesting() {
    if (nesting_depth_ > 0) --nesting_depth_;
  }

  DirectiveValue parse_or() {
    DirectiveValue lhs = parse_and();
    while (at_keyword("or")) {
      const Span span = advance().span;
      DirectiveValue rhs = parse_and();
      if (lhs.kind != DirectiveValue::Kind::Bool || rhs.kind != DirectiveValue::Kind::Bool) {
        fail(span, "'or' requires bool operands");
        return DirectiveValue{DirectiveValue::Kind::Bool, 0, false, {}, {}};
      }
      lhs.boolean = lhs.boolean || rhs.boolean;
    }
    return lhs;
  }

  DirectiveValue parse_and() {
    DirectiveValue lhs = parse_not();
    while (at_keyword("and")) {
      const Span span = advance().span;
      DirectiveValue rhs = parse_not();
      if (lhs.kind != DirectiveValue::Kind::Bool || rhs.kind != DirectiveValue::Kind::Bool) {
        fail(span, "'and' requires bool operands");
        return DirectiveValue{DirectiveValue::Kind::Bool, 0, false, {}, {}};
      }
      lhs.boolean = lhs.boolean && rhs.boolean;
    }
    return lhs;
  }

  DirectiveValue parse_not() {
    if (at_keyword("not")) {
      const Span span = advance().span;
      if (!enter_nesting(span)) return DirectiveValue{};
      DirectiveValue operand = parse_not();
      leave_nesting();
      if (operand.kind != DirectiveValue::Kind::Bool) {
        fail(span, "'not' requires a bool operand");
        return DirectiveValue{DirectiveValue::Kind::Bool, 0, false, {}, {}};
      }
      operand.boolean = !operand.boolean;
      return operand;
    }
    return parse_comparison();
  }

  DirectiveValue parse_comparison() {
    DirectiveValue lhs = parse_bit_or();
    while (!at_end()) {
      const TokenKind kind = peek().kind;
      if (kind != TokenKind::EqualEqual && kind != TokenKind::BangEqual &&
          kind != TokenKind::Less && kind != TokenKind::LessEqual &&
          kind != TokenKind::Greater && kind != TokenKind::GreaterEqual) {
        break;
      }
      const Span span = advance().span;
      DirectiveValue rhs = parse_bit_or();
      if (lhs.kind != rhs.kind) {
        fail(span, "comparison operands have different types");
        return DirectiveValue{DirectiveValue::Kind::Bool, 0, false, {}, {}};
      }
      lhs = promoted(lhs);
      rhs = promoted(rhs);
      bool result = false;
      if (lhs.kind == DirectiveValue::Kind::Int) {
        if (common_unsigned(lhs, rhs)) {
          const int bits = std::max(lhs.bits, rhs.bits);
          const std::uint64_t l = as_unsigned_bits(lhs.integer, bits);
          const std::uint64_t r = as_unsigned_bits(rhs.integer, bits);
          if (kind == TokenKind::EqualEqual) result = l == r;
          if (kind == TokenKind::BangEqual) result = l != r;
          if (kind == TokenKind::Less) result = l < r;
          if (kind == TokenKind::LessEqual) result = l <= r;
          if (kind == TokenKind::Greater) result = l > r;
          if (kind == TokenKind::GreaterEqual) result = l >= r;
        } else {
          if (kind == TokenKind::EqualEqual) result = lhs.integer == rhs.integer;
          if (kind == TokenKind::BangEqual) result = lhs.integer != rhs.integer;
          if (kind == TokenKind::Less) result = lhs.integer < rhs.integer;
          if (kind == TokenKind::LessEqual) result = lhs.integer <= rhs.integer;
          if (kind == TokenKind::Greater) result = lhs.integer > rhs.integer;
          if (kind == TokenKind::GreaterEqual) result = lhs.integer >= rhs.integer;
        }
      } else if (lhs.kind == DirectiveValue::Kind::Float) {
        if (kind == TokenKind::EqualEqual) result = lhs.floating == rhs.floating;
        if (kind == TokenKind::BangEqual) result = lhs.floating != rhs.floating;
        if (kind == TokenKind::Less) result = lhs.floating < rhs.floating;
        if (kind == TokenKind::LessEqual) result = lhs.floating <= rhs.floating;
        if (kind == TokenKind::Greater) result = lhs.floating > rhs.floating;
        if (kind == TokenKind::GreaterEqual) result = lhs.floating >= rhs.floating;
      } else if (lhs.kind == DirectiveValue::Kind::String) {
        if (kind == TokenKind::EqualEqual) result = lhs.text == rhs.text;
        if (kind == TokenKind::BangEqual) result = lhs.text != rhs.text;
        if (kind == TokenKind::Less) result = lhs.text < rhs.text;
        if (kind == TokenKind::LessEqual) result = lhs.text <= rhs.text;
        if (kind == TokenKind::Greater) result = lhs.text > rhs.text;
        if (kind == TokenKind::GreaterEqual) result = lhs.text >= rhs.text;
      } else if (lhs.kind == DirectiveValue::Kind::Enum) {
        if (lhs.enum_type != rhs.enum_type) {
          fail(span, "comparison operands have different enum types");
        } else if (kind == TokenKind::EqualEqual) {
          result = lhs.text == rhs.text;
        } else if (kind == TokenKind::BangEqual) {
          result = lhs.text != rhs.text;
        } else {
          fail(span, "enum values are not ordered");
        }
      } else {
        if (kind == TokenKind::EqualEqual) result = lhs.boolean == rhs.boolean;
        if (kind == TokenKind::BangEqual) result = lhs.boolean != rhs.boolean;
        if (kind != TokenKind::EqualEqual && kind != TokenKind::BangEqual) {
          fail(span, "bool values are not ordered");
        }
      }
      lhs = DirectiveValue{DirectiveValue::Kind::Bool, 0, result, {}, {}};
    }
    return lhs;
  }

  // Bitwise operators share the language precedence: `|` binds looser than `^`, which binds
  // looser than `&`; all three bind looser than comparisons and tighter than arithmetic.
  DirectiveValue bitwise_binary(DirectiveValue lhs, DirectiveValue rhs, Span span,
                                TokenKind kind) {
    if (lhs.kind != DirectiveValue::Kind::Int || rhs.kind != DirectiveValue::Kind::Int) {
      fail(span, "bitwise operators require integer operands in directive conditions");
      return DirectiveValue{};
    }
    lhs = promoted(lhs);
    rhs = promoted(rhs);
    const int bits = std::max(lhs.bits, rhs.bits);
    const bool is_unsigned = common_unsigned(lhs, rhs);
    const std::uint64_t left = as_unsigned_bits(lhs.integer, bits);
    const std::uint64_t right = as_unsigned_bits(rhs.integer, bits);
    std::uint64_t raw = 0;
    if (kind == TokenKind::Pipe) raw = left | right;
    if (kind == TokenKind::Ampersand) raw = left & right;
    if (kind == TokenKind::Caret) raw = left ^ right;
    DirectiveValue result;
    result.kind = DirectiveValue::Kind::Int;
    result.integer = wrap_integer(static_cast<std::int64_t>(raw), bits, is_unsigned);
    result.bits = bits;
    result.is_unsigned = is_unsigned;
    return result;
  }

  DirectiveValue parse_bit_or() {
    DirectiveValue lhs = parse_bit_xor();
    while (at(TokenKind::Pipe)) {
      const Span span = advance().span;
      DirectiveValue rhs = parse_bit_xor();
      lhs = bitwise_binary(lhs, rhs, span, TokenKind::Pipe);
    }
    return lhs;
  }

  DirectiveValue parse_bit_xor() {
    DirectiveValue lhs = parse_bit_and();
    while (at(TokenKind::Caret)) {
      const Span span = advance().span;
      DirectiveValue rhs = parse_bit_and();
      lhs = bitwise_binary(lhs, rhs, span, TokenKind::Caret);
    }
    return lhs;
  }

  DirectiveValue parse_bit_and() {
    DirectiveValue lhs = parse_shift();
    while (at(TokenKind::Ampersand)) {
      const Span span = advance().span;
      DirectiveValue rhs = parse_shift();
      lhs = bitwise_binary(lhs, rhs, span, TokenKind::Ampersand);
    }
    return lhs;
  }

  DirectiveValue parse_shift() {
    DirectiveValue lhs = parse_additive();
    while (at(TokenKind::ShiftLeft) || at(TokenKind::ShiftRight)) {
      const TokenKind kind = peek().kind;
      const Span span = advance().span;
      DirectiveValue rhs = parse_additive();
      if (lhs.kind != DirectiveValue::Kind::Int || rhs.kind != DirectiveValue::Kind::Int) {
        fail(span, "shift operators require integer operands in directive conditions");
        return DirectiveValue{};
      }
      lhs = promoted(lhs);
      rhs = promoted(rhs);
      const std::int64_t count = rhs.integer;
      if (count < 0 || count >= lhs.bits) {
        fail(span, "shift count out of range in directive condition");
        return DirectiveValue{};
      }
      std::uint64_t raw = 0;
      if (kind == TokenKind::ShiftLeft) {
        raw = as_unsigned_bits(lhs.integer, lhs.bits) << static_cast<unsigned>(count);
      } else if (lhs.is_unsigned) {
        raw = as_unsigned_bits(lhs.integer, lhs.bits) >> static_cast<unsigned>(count);
      } else {
        raw = static_cast<std::uint64_t>(lhs.integer >> count);
      }
      lhs.integer = wrap_integer(static_cast<std::int64_t>(raw), lhs.bits, lhs.is_unsigned);
    }
    return lhs;
  }

  DirectiveValue parse_additive() {
    DirectiveValue lhs = parse_multiplicative();
    while (at(TokenKind::Plus) || at(TokenKind::Minus)) {
      const TokenKind kind = peek().kind;
      const Span span = advance().span;
      DirectiveValue rhs = parse_multiplicative();
      const bool lhs_numeric = lhs.kind == DirectiveValue::Kind::Int ||
                               lhs.kind == DirectiveValue::Kind::Float;
      const bool rhs_numeric = rhs.kind == DirectiveValue::Kind::Int ||
                               rhs.kind == DirectiveValue::Kind::Float;
      if (!lhs_numeric || !rhs_numeric) {
        fail(span, "arithmetic requires numeric operands");
        return DirectiveValue{};
      }
      if (lhs.kind == DirectiveValue::Kind::Float ||
          rhs.kind == DirectiveValue::Kind::Float) {
        const double l = lhs.kind == DirectiveValue::Kind::Float
                             ? lhs.floating
                             : static_cast<double>(lhs.integer);
        const double r = rhs.kind == DirectiveValue::Kind::Float
                             ? rhs.floating
                             : static_cast<double>(rhs.integer);
        DirectiveValue result;
        result.kind = DirectiveValue::Kind::Float;
        result.bits = std::max(lhs.bits, rhs.bits);
        const double raw = kind == TokenKind::Plus ? l + r : l - r;
        result.floating = result.bits == 32
                              ? static_cast<double>(static_cast<float>(raw))
                              : raw;
        lhs = result;
        continue;
      }
      lhs = promoted(lhs);
      rhs = promoted(rhs);
      const int bits = std::max(lhs.bits, rhs.bits);
      const bool is_unsigned = common_unsigned(lhs, rhs);
      const std::uint64_t left = as_unsigned_bits(lhs.integer, bits);
      const std::uint64_t right = as_unsigned_bits(rhs.integer, bits);
      const std::uint64_t raw = kind == TokenKind::Plus ? left + right : left - right;
      lhs.integer = wrap_integer(static_cast<std::int64_t>(raw), bits, is_unsigned);
      lhs.bits = bits;
      lhs.is_unsigned = is_unsigned;
    }
    return lhs;
  }

  DirectiveValue parse_multiplicative() {
    DirectiveValue lhs = parse_unary();
    while (at(TokenKind::Star) || at(TokenKind::Slash) || at(TokenKind::Percent)) {
      const TokenKind kind = peek().kind;
      const Span span = advance().span;
      DirectiveValue rhs = parse_unary();
      const bool lhs_numeric = lhs.kind == DirectiveValue::Kind::Int ||
                               lhs.kind == DirectiveValue::Kind::Float;
      const bool rhs_numeric = rhs.kind == DirectiveValue::Kind::Int ||
                               rhs.kind == DirectiveValue::Kind::Float;
      if (!lhs_numeric || !rhs_numeric) {
        fail(span, "arithmetic requires numeric operands");
        return DirectiveValue{};
      }
      if (lhs.kind == DirectiveValue::Kind::Float ||
          rhs.kind == DirectiveValue::Kind::Float) {
        if (kind == TokenKind::Percent) {
          fail(span, "remainder requires integer operands");
          return DirectiveValue{};
        }
        const double l = lhs.kind == DirectiveValue::Kind::Float
                             ? lhs.floating
                             : static_cast<double>(lhs.integer);
        const double r = rhs.kind == DirectiveValue::Kind::Float
                             ? rhs.floating
                             : static_cast<double>(rhs.integer);
        // IEEE-754 division by zero yields inf/NaN; only integer division is an error.
        DirectiveValue result;
        result.kind = DirectiveValue::Kind::Float;
        result.bits = std::max(lhs.bits, rhs.bits);
        const double raw = kind == TokenKind::Star ? l * r : l / r;
        result.floating = result.bits == 32
                              ? static_cast<double>(static_cast<float>(raw))
                              : raw;
        lhs = result;
        continue;
      }
      lhs = promoted(lhs);
      rhs = promoted(rhs);
      if ((kind == TokenKind::Slash || kind == TokenKind::Percent) && rhs.integer == 0) {
        fail(span, "division by zero in directive condition");
        return DirectiveValue{};
      }
      const int bits = std::max(lhs.bits, rhs.bits);
      const bool is_unsigned = common_unsigned(lhs, rhs);
      const std::uint64_t left = as_unsigned_bits(lhs.integer, bits);
      const std::uint64_t right = as_unsigned_bits(rhs.integer, bits);
      std::uint64_t raw = 0;
      if (kind == TokenKind::Star) {
        raw = left * right;
      } else if (is_unsigned) {
        raw = kind == TokenKind::Slash ? left / right : left % right;
      } else {
        const std::int64_t signed_left = lhs.integer;
        const std::int64_t signed_right = rhs.integer;
        const auto min_value = bits == 64 ? std::numeric_limits<std::int64_t>::min()
                                          : -(std::int64_t{1} << (bits - 1));
        if (signed_left == min_value && signed_right == -1) {
          fail(span, "signed division overflow in directive condition");
          return DirectiveValue{};
        }
        raw = static_cast<std::uint64_t>(kind == TokenKind::Slash ? signed_left / signed_right
                                                                  : signed_left % signed_right);
      }
      lhs.integer = wrap_integer(static_cast<std::int64_t>(raw), bits, is_unsigned);
      lhs.bits = bits;
      lhs.is_unsigned = is_unsigned;
    }
    return lhs;
  }

  DirectiveValue parse_unary() {
    if (at(TokenKind::Tilde)) {
      const Span span = advance().span;
      if (!enter_nesting(span)) return DirectiveValue{};
      DirectiveValue operand = parse_unary();
      leave_nesting();
      if (operand.kind != DirectiveValue::Kind::Int) {
        fail(span, "'~' requires an integer operand in directive conditions");
        return DirectiveValue{};
      }
      operand = promoted(operand);
      operand.integer =
          wrap_integer(~operand.integer, operand.bits, operand.is_unsigned);
      return operand;
    }
    if (at(TokenKind::Minus) || at(TokenKind::Plus)) {
      const Token& op = advance();
      if (!enter_nesting(op.span)) return DirectiveValue{};
      DirectiveValue operand = parse_unary();
      leave_nesting();
      if (operand.kind != DirectiveValue::Kind::Int && operand.kind != DirectiveValue::Kind::Float) {
        fail(op.span, "unary sign requires a number");
        return DirectiveValue{};
      }
      if (operand.kind == DirectiveValue::Kind::Int) operand = promoted(operand);
      if (op.kind == TokenKind::Minus) {
        if (operand.kind == DirectiveValue::Kind::Float) {
          operand.floating = -operand.floating;
        } else {
          operand.integer = wrap_integer(
              static_cast<std::int64_t>(std::uint64_t{0} -
                                        static_cast<std::uint64_t>(operand.integer)),
              operand.bits, operand.is_unsigned);
        }
      }
      return operand;
    }
    return parse_cast();
  }

  DirectiveValue parse_cast() {
    DirectiveValue value = parse_primary();
    while (at(TokenKind::KwAs)) {
      const Span span = advance().span;
      const DirectiveTypeRef ref = parse_type_ref();
      if (!ok_) return DirectiveValue{};
      if (pending_greater_ != 0) {
        fail(span, "unexpected '>>' in directive type");
        return DirectiveValue{};
      }
      value = cast_value(value, ref, span);
    }
    return value;
  }

  [[nodiscard]] bool at_type_name() const {
    if (at_end()) return false;
    switch (peek().kind) {
      case TokenKind::Identifier:
      case TokenKind::KwVoid:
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
      case TokenKind::KwIsize: return true;
      default: return false;
    }
  }

  // `>>` closes two nested generic argument lists: consume it once for this level and keep one
  // virtual '>' pending for the enclosing level.
  [[nodiscard]] bool at_greater() const {
    return pending_greater_ > 0 || at(TokenKind::Greater) || at(TokenKind::ShiftRight);
  }
  bool consume_greater() {
    if (pending_greater_ > 0) {
      --pending_greater_;
      return true;
    }
    if (at(TokenKind::Greater)) {
      advance();
      return true;
    }
    if (at(TokenKind::ShiftRight)) {
      advance();
      ++pending_greater_;
      return true;
    }
    return false;
  }

  DirectiveTypeRef parse_type_ref() {
    DirectiveTypeRef ref;
    while (!at_end()) {
      if (at(TokenKind::KwConst)) {
        ref.is_const = true;
        ++index_;
      } else if (at(TokenKind::KwWeak)) {
        ref.is_weak = true;
        ++index_;
      } else {
        break;
      }
    }
    // Function types: `delegate (T) => R`, `unsafe delegate (T) => R`, `(T) => R`.
    bool is_function = false;
    bool is_delegate = false;
    bool is_function_unsafe = false;
    if (at(TokenKind::KwUnsafe)) {
      is_function_unsafe = true;
      ++index_;
    }
    if (at(TokenKind::Identifier) && sources_.text(peek().span) == "delegate" &&
        index_ + 1 < end_ && tokens_.tokens[index_ + 1].kind == TokenKind::LParen) {
      is_delegate = true;
      ++index_;
    }
    if (is_delegate || at(TokenKind::LParen)) {
      is_function = true;
      if (!at(TokenKind::LParen)) {
        fail(peek().span, "expected '(' in a function type");
        return ref;
      }
      const Span open = advance().span;
      if (!enter_nesting(open)) return ref;
      std::vector<DirectiveTypeRef> signature;
      std::vector<int> modes;
      if (!at(TokenKind::RParen)) {
        do {
          int mode = 0;
          if (at(TokenKind::KwRef)) {
            mode = 1;
            ++index_;
          } else if (at(TokenKind::KwConst) && index_ + 1 < end_ &&
                     tokens_.tokens[index_ + 1].kind == TokenKind::KwRef) {
            mode = 2;
            index_ += 2;
          }
          DirectiveTypeRef param = parse_type_ref();
          if (!ok_) {
            leave_nesting();
            return ref;
          }
          signature.push_back(std::move(param));
          modes.push_back(mode);
        } while (match(TokenKind::Comma));
      }
      if (!match(TokenKind::RParen)) {
        fail(peek().span, "expected ')' after function type parameters");
        leave_nesting();
        return ref;
      }
      if (!match(TokenKind::FatArrow)) {
        fail(peek().span, "expected '=>' in a function type");
        leave_nesting();
        return ref;
      }
      DirectiveTypeRef return_type = parse_type_ref();
      if (!ok_) {
        leave_nesting();
        return ref;
      }
      signature.push_back(std::move(return_type));
      leave_nesting();
      bool is_noexcept = false;
      if (at(TokenKind::KwNoexcept)) {
        is_noexcept = true;
        ++index_;
      }
      ref.is_function_type = true;
      ref.is_delegate = is_delegate;
      ref.is_function_unsafe = is_function_unsafe;
      ref.is_function_noexcept = is_noexcept;
      ref.function_signature = std::move(signature);
      ref.function_param_modes = std::move(modes);
    }
    if (!is_function) {
      if (!at_type_name()) {
        fail(peek().span, "expected a type name");
        return ref;
      }
      ref.name = std::string(sources_.text(advance().span));
      while (at(TokenKind::Dot) && index_ + 1 < end_ &&
             tokens_.tokens[index_ + 1].kind == TokenKind::Identifier) {
        advance();
        ref.name.push_back('.');
        ref.name += sources_.text(advance().span);
      }
      if (at(TokenKind::Less)) {
        const Span open = advance().span;
        if (!enter_nesting(open)) return ref;
        if (!at_greater()) {
          do {
            const bool value_start =
                at(TokenKind::IntegerLiteral) ||
                ((at(TokenKind::Minus) || at(TokenKind::Plus)) &&
                 index_ + 1 < end_ &&
                 tokens_.tokens[index_ + 1].kind == TokenKind::IntegerLiteral);
            if (value_start) {
              bool negative = false;
              if (at(TokenKind::Minus) || at(TokenKind::Plus)) {
                negative = at(TokenKind::Minus);
                advance();
              }
              if (!at(TokenKind::IntegerLiteral)) {
                fail(peek().span, "expected an integer generic value argument");
                leave_nesting();
                return ref;
              }
              const Token& literal = peek();
              std::int64_t value =
                  static_cast<std::int64_t>(literal.int_value);
              if (negative) value = -value;
              advance();
              DirectiveTypeRef placeholder;
              ref.type_args.push_back(std::move(placeholder));
              ref.value_args.push_back(value);
              ref.is_value_arg.push_back(true);
              continue;
            }
            DirectiveTypeRef argument = parse_type_ref();
            if (!ok_) {
              leave_nesting();
              return ref;
            }
            ref.type_args.push_back(std::move(argument));
            ref.value_args.push_back(0);
            ref.is_value_arg.push_back(false);
          } while (match(TokenKind::Comma));
        }
        if (!consume_greater()) {
          fail(peek().span, "expected '>' after generic type arguments");
          leave_nesting();
          return ref;
        }
        leave_nesting();
      }
    }

    // Mirror Parser::parse_type: collect array suffixes per pointer segment, then fold them
    // outermost-first. `T[2][4]` is two `T[4]` rows, and `[]` is only the first suffix.
    struct PendingExtent {
      bool dynamic = false;
      std::uint64_t length = 0;
    };
    std::vector<PendingExtent> pending;
    std::size_t suffix_depth = 0;
    const auto flush_arrays = [&]() {
      for (std::size_t i = 0; i < pending.size(); ++i) {
        if (pending[i].dynamic && i != 0) {
          fail(peek().span, "'[]' must be the first (outermost) array suffix");
          return;
        }
      }
      for (std::size_t i = pending.size(); i-- > 0;) {
        DirectiveTypeOp op;
        op.kind = pending[i].dynamic ? DirectiveTypeOpKind::DynamicArray
                                     : DirectiveTypeOpKind::FixedArray;
        op.length = pending[i].length;
        ref.ops.push_back(op);
      }
      pending.clear();
    };
    while (!at_end()) {
      if (at(TokenKind::Star)) {
        if (++suffix_depth > 256) {
          fail(peek().span, "type suffix nesting exceeds the 256-level limit");
          return ref;
        }
        advance();
        flush_arrays();
        if (!ok_) return ref;
        DirectiveTypeOp op;
        op.kind = DirectiveTypeOpKind::Pointer;
        ref.ops.push_back(op);
        continue;
      }
      if (at(TokenKind::LBracket)) {
        const Span open = advance().span;
        if (++suffix_depth > 256) {
          fail(open, "type suffix nesting exceeds the 256-level limit");
          return ref;
        }
        if (at(TokenKind::RBracket)) {
          advance();
          pending.push_back(PendingExtent{/*dynamic=*/true, 0});
          continue;
        }
        if (at(TokenKind::Comma)) {
          fail(peek().span,
               "dynamic arrays are one-dimensional; write 'T[][N]' for rows of static arrays");
          return ref;
        }
        const Span extent_span = peek().span;
        DirectiveValue length = parse_or();
        if (!ok_) return ref;
        if (length.kind != DirectiveValue::Kind::Int) {
          fail(extent_span, "array length must be an integer");
          return ref;
        }
        std::uint64_t count = 0;
        if (length.is_unsigned) {
          count = as_unsigned_bits(length.integer, length.bits);
        } else if (length.integer > 0) {
          count = static_cast<std::uint64_t>(length.integer);
        }
        if (count == 0 || count > 0xFFFFFFFFULL) {
          fail(extent_span, "array length must be in 1..4294967295");
          return ref;
        }
        if (at(TokenKind::Comma)) {
          fail(peek().span, "a static array type takes one length per bracket; write 'T[2][3]'");
          return ref;
        }
        if (!match(TokenKind::RBracket)) {
          fail(extent_span, "expected ']' after the array length");
          return ref;
        }
        pending.push_back(PendingExtent{/*dynamic=*/false, count});
        continue;
      }
      if (at(TokenKind::KwConst)) {
        // Trailing const qualifies the pointer/array itself and does not change the layout.
        flush_arrays();
        if (!ok_) return ref;
        ref.is_const = true;
        advance();
        continue;
      }
      break;
    }
    flush_arrays();
    if (!ok_) return ref;
    if (at(TokenKind::Less)) {
      fail(peek().span, "unexpected '<' after a directive type");
    }
    return ref;
  }

  [[nodiscard]] static bool is_predicate_name(std::string_view name) {
    return name == "copyable" || name == "movable" || name == "nothrow_moveable" ||
           name == "nothrow_default" || name == "nothrow_assignable" ||
           name == "has_default" || name == "is_pod" || name == "packed_safe" ||
           name == "union_member_safe" || name == "is_value" || name == "is_reference" ||
           name == "is_class" || name == "is_const" || name == "sendable" ||
           name == "shareable" || name == "const_shareable" ||
           name == "atomic_scalar" || name == "atomic_integer";
  }

  DirectiveValue parse_predicate(const Token& name_token) {
    const std::string name(sources_.text(name_token.span));
    if (!match(TokenKind::LParen)) {
      fail(name_token.span, "expected '(' after predicate name");
      return DirectiveValue{};
    }
    DirectiveTypeRef ref = parse_type_ref();
    if (!ok_) return DirectiveValue{};
    if (pending_greater_ != 0) {
      fail(name_token.span, "unexpected '>>' in directive predicate type");
      return DirectiveValue{};
    }
    if (!match(TokenKind::RParen)) {
      fail(name_token.span, "expected ')' after predicate type");
      return DirectiveValue{};
    }
    ref.predicate = name;
    const auto result = resolve_type_layout(ref, name_token.span);
    if (!result.has_value() || !result->predicate.has_value()) return DirectiveValue{};
    DirectiveValue value;
    value.kind = DirectiveValue::Kind::Bool;
    value.boolean = *result->predicate;
    return value;
  }

  std::optional<DirectiveTypeLayout> resolve_type_layout(const DirectiveTypeRef& ref,
                                                          Span span) {
    if (ref.predicate.empty()) {
      const bool has_ops = !ref.ops.empty();
      const bool outer_is_pointer =
          has_ops && (ref.ops.back().kind == DirectiveTypeOpKind::Pointer ||
                      ref.ops.back().kind == DirectiveTypeOpKind::DynamicArray);
      if (ref.is_weak && has_ops &&
          ref.ops.back().kind == DirectiveTypeOpKind::FixedArray) {
        fail(span, "a qualifier cannot be applied to a fixed array");
        return std::nullopt;
      }
      if (ref.is_weak || outer_is_pointer) {
        // Every pointer, weak reference, and array handle uses the target pointer
        // representation; the pointee's layout does not affect its own width.
        return DirectiveTypeLayout{static_cast<std::uint64_t>(target_.pointer_bits),
                                   static_cast<std::uint32_t>(target_.pointer_align)};
      }
      if (!ref.is_weak && !has_ops &&
          (ref.name == "void" || ref.name == "null")) {
        fail(span, "'" + ref.name + "' has no size");
        return std::nullopt;
      }
      if (const auto builtin = builtin_layout(ref.name, target_.pointer_bits,
                                              target_.pointer_align, true);
          builtin.has_value() && !has_ops) {
        return DirectiveTypeLayout{builtin->bits, builtin->align};
      }
    }
    if (!type_resolver_) {
      fail(span, "type '" + ref.name + "' is not available at directive evaluation");
      return std::nullopt;
    }
    TokenStream prefix;
    prefix.file = prefix_source_.file;
    const std::size_t count = std::min(prefix_end_, prefix_source_.tokens.size());
    prefix.tokens.assign(prefix_source_.tokens.begin(),
                         prefix_source_.tokens.begin() + static_cast<std::ptrdiff_t>(count));
    Token eof;
    eof.kind = TokenKind::EndOfFile;
    if (!prefix.tokens.empty()) eof.span = prefix.tokens.back().span;
    prefix.tokens.push_back(eof);
    auto layout = type_resolver_(ref, prefix);
    if (!layout.has_value()) {
      fail(span, "type '" + ref.name + "' is not compile-time evaluable at this point");
    }
    return layout;
  }

  DirectiveValue parse_sizeof(const Token& name_token, bool is_alignof) {
    match(TokenKind::LParen);
    const DirectiveTypeRef ref = parse_type_ref();
    if (!ok_) return DirectiveValue{};
    if (pending_greater_ != 0) {
      fail(name_token.span, "unexpected '>>' in directive type");
      return DirectiveValue{};
    }
    if (!match(TokenKind::RParen)) {
      fail(name_token.span, "expected ')' after the sizeof/alignof type");
      return DirectiveValue{};
    }
    const auto layout = resolve_type_layout(ref, name_token.span);
    if (!layout.has_value()) return DirectiveValue{};
    DirectiveValue value;
    value.kind = DirectiveValue::Kind::Int;
    value.bits = static_cast<int>(target_.pointer_bits);
    value.is_unsigned = false;
    value.integer = is_alignof ? static_cast<std::int64_t>(layout->align)
                               : static_cast<std::int64_t>((layout->bits + 7) / 8);
    return value;
  }

  DirectiveValue parse_offsetof(const Token& name_token) {
    match(TokenKind::LParen);
    DirectiveTypeRef ref = parse_type_ref();
    if (!ok_) return DirectiveValue{};
    if (!match(TokenKind::Comma)) {
      fail(name_token.span, "expected ',' after the offsetof type");
      return DirectiveValue{};
    }
    if (!at(TokenKind::Identifier)) {
      fail(name_token.span, "expected a field name in offsetof");
      return DirectiveValue{};
    }
    ref.field = std::string(sources_.text(advance().span));
    if (!match(TokenKind::RParen)) {
      fail(name_token.span, "expected ')' after the offsetof field");
      return DirectiveValue{};
    }
    const auto layout = resolve_type_layout(ref, name_token.span);
    if (!layout.has_value() || !layout->field_offset.has_value()) return DirectiveValue{};
    DirectiveValue value;
    value.kind = DirectiveValue::Kind::Int;
    value.bits = static_cast<int>(target_.pointer_bits);
    value.is_unsigned = false;
    value.integer = static_cast<std::int64_t>(*layout->field_offset);
    return value;
  }

  DirectiveValue cast_value(const DirectiveValue& value, const DirectiveTypeRef& ref, Span span) {
    if (value.kind != DirectiveValue::Kind::Int && value.kind != DirectiveValue::Kind::Enum) {
      fail(span, "only integer casts are supported in directive conditions");
      return DirectiveValue{};
    }
    // An enum member cast to an integer uses its numeric value; the enum's own underlying
    // type is not tracked here, so treat the value as a signed 64-bit integer.
    DirectiveValue source = value;
    if (source.kind == DirectiveValue::Kind::Enum) {
      source.kind = DirectiveValue::Kind::Int;
      source.bits = 64;
      source.is_unsigned = false;
    }
    if (ref.is_weak || !ref.ops.empty() || !ref.type_args.empty()) {
      fail(span,
           "casting to a pointer, array, or generic type is not supported in directive "
           "conditions");
      return DirectiveValue{};
    }
    const auto target_layout = builtin_layout(ref.name, target_.pointer_bits,
                                              target_.pointer_align, true);
    if (!target_layout.has_value() || ref.name == "void" || ref.name == "bool" ||
        ref.name == "float" || ref.name == "double" || ref.name == "null") {
      fail(span, "cast target '" + ref.name + "' is not an integer type");
      return DirectiveValue{};
    }
    const std::uint64_t source_bits =
        source.is_unsigned ? as_unsigned_bits(source.integer, source.bits)
                           : static_cast<std::uint64_t>(source.integer);
    const int bits = static_cast<int>(target_layout->bits);
    if (target_layout->is_unsigned) {
      if (!source.is_unsigned && source.integer < 0) {
        fail(span, "cast to '" + ref.name + "' overflows the target type");
        return DirectiveValue{};
      }
      if (bits < 64 && (source_bits >> bits) != 0) {
        fail(span, "cast to '" + ref.name + "' overflows the target type");
        return DirectiveValue{};
      }
    } else {
      if (source.is_unsigned && source.bits >= 64 &&
          source_bits > static_cast<std::uint64_t>(int_ops::max_value(64))) {
        fail(span, "cast to '" + ref.name + "' overflows the target type");
        return DirectiveValue{};
      }
      const std::int64_t signed_value =
          source.is_unsigned ? static_cast<std::int64_t>(source_bits) : source.integer;
      if (!int_ops::fits_signed(signed_value, bits)) {
        fail(span, "cast to '" + ref.name + "' overflows the target type");
        return DirectiveValue{};
      }
    }
    DirectiveValue result;
    result.kind = DirectiveValue::Kind::Int;
    result.bits = bits;
    result.is_unsigned = target_layout->is_unsigned;
    result.integer =
        wrap_integer(static_cast<std::int64_t>(source_bits), bits, target_layout->is_unsigned);
    return result;
  }

  DirectiveValue parse_primary() {
    if (at_end()) {
      fail(tokens_.tokens[begin_].span, "expected a value in directive condition");
      return DirectiveValue{};
    }
    const Token& token = advance();
    if (token.kind == TokenKind::IntegerLiteral) {
      DirectiveValue value;
      value.kind = DirectiveValue::Kind::Int;
      switch (token.int_suffix) {
        case IntSuffix::U: value.bits = 32; value.is_unsigned = true; break;
        case IntSuffix::L: value.bits = 64; break;
        case IntSuffix::UL: value.bits = 64; value.is_unsigned = true; break;
        default:
          value.bits = token.int_value <= 0x7FFFFFFFULL ? 32 : 64;
          break;
      }
      value.integer = wrap_integer(static_cast<std::int64_t>(token.int_value), value.bits,
                                   value.is_unsigned);
      return value;
    }
    if (token.kind == TokenKind::FloatLiteral) {
      DirectiveValue value;
      value.kind = DirectiveValue::Kind::Float;
      value.floating = token.is_float32 ? static_cast<double>(static_cast<float>(token.float_value))
                                        : token.float_value;
      value.bits = token.is_float32 ? 32 : 64;
      return value;
    }
    if (token.kind == TokenKind::KwTrue || token.kind == TokenKind::KwFalse) {
      DirectiveValue value;
      value.kind = DirectiveValue::Kind::Bool;
      value.boolean = token.kind == TokenKind::KwTrue;
      return value;
    }
    if (token.kind == TokenKind::Identifier) {
      const std::string_view first_name = sources_.text(token.span);
      if ((first_name == "sizeof" || first_name == "alignof") && at(TokenKind::LParen)) {
        return parse_sizeof(token, first_name == "alignof");
      }
      if (first_name == "offsetof" && at(TokenKind::LParen)) {
        return parse_offsetof(token);
      }
      if (is_predicate_name(first_name) && at(TokenKind::LParen)) {
        return parse_predicate(token);
      }
      std::vector<std::string> segments;
      segments.emplace_back(first_name);
      std::string qualified(first_name);
      while (at(TokenKind::Dot) && index_ + 1 < end_ &&
             tokens_.tokens[index_ + 1].kind == TokenKind::Identifier) {
        advance();  // '.'
        qualified.push_back('.');
        const std::string_view segment = sources_.text(advance().span);
        qualified += segment;
        segments.emplace_back(segment);
      }
      if (segments.size() > 1) {
        // A unit-qualified constant (`unit.CONST` / `unit.Enum.Member`). The unit prefix
        // is resolved by the shared strict suffix/alias rule (S15.3.R03).
        for (std::size_t len = segments.size() - 1; len >= 1; --len) {
          std::string prefix = segments[0];
          for (std::size_t i = 1; i < len; ++i) {
            prefix += ".";
            prefix += segments[i];
          }
          const unit_name::QualifierResolution resolved =
              unit_name::resolve_qualifier(prefix, alias_bindings_, imported_unit_keys_);
          if (resolved.kind == unit_name::QualifierResolution::Kind::NotFound) continue;
          if (resolved.kind == unit_name::QualifierResolution::Kind::Ambiguous) {
            std::string message = "ambiguous unit qualifier '" + prefix +
                                  "' in directive condition; matches";
            for (const std::string& candidate : resolved.targets) {
              message += " '" + candidate + "'";
            }
            fail(token.span, message);
            return DirectiveValue{};
          }
          std::string trailing = segments[len];
          for (std::size_t i = len + 1; i < segments.size(); ++i) {
            trailing += ".";
            trailing += segments[i];
          }
          const auto unit = unit_consts_.find(resolved.targets.front());
          if (unit != unit_consts_.end()) {
            const auto constant = unit->second.find(trailing);
            if (constant != unit->second.end()) {
              return unit_const_value(constant->second);
            }
          }
          break;
        }
        if (const auto direct = user_consts_.find(qualified);
            direct != user_consts_.end()) {
          return direct->second;
        }
        if (segments.size() == 2) {
          DirectiveValue value;
          value.kind = DirectiveValue::Kind::Enum;
          value.enum_type = segments[0];
          value.text = segments[1];
          if (!known_comptime_enum(value.enum_type, value.text)) {
            fail(token.span, "unknown comptime enum '" + qualified + "'");
          } else if (!comptime_visible_) {
            fail(token.span, "using std.comptime names requires 'use std.comptime;'");
          }
          return value;
        }
        fail(token.span, "unknown identifier '" + qualified + "' in directive condition");
        return DirectiveValue{};
      }
      if (const auto found = user_consts_.find(std::string(first_name));
          found != user_consts_.end()) {
        return found->second;
      }
      // Constants exported by units made visible with `use`.
      std::optional<DirectiveValue> imported;
      for (const std::string& unit_name : active_units_) {
        const auto unit = unit_consts_.find(unit_name);
        if (unit == unit_consts_.end()) continue;
        const auto constant = unit->second.find(std::string(first_name));
        if (constant == unit->second.end()) continue;
        if (imported.has_value()) {
          fail(token.span, "ambiguous compile-time constant '" + std::string(first_name) +
                               "' in directive condition; qualify it with a unit name");
          return DirectiveValue{};
        }
        imported = unit_const_value(constant->second);
      }
      if (imported.has_value()) return *imported;
      DirectiveValue builtin;
      if (builtin_constant(first_name, builtin)) return builtin;
      if (at(TokenKind::LParen) &&
          (first_name == "is_defined" || first_name == "get_define_int" ||
           first_name == "get_define_string")) {
        if (!comptime_visible_) {
          fail(token.span, "using std.comptime functions requires 'use std.comptime;'");
          return DirectiveValue{};
        }
        advance();  // '('
        if (!at(TokenKind::StringLiteral)) {
          fail(token.span, "'" + std::string(first_name) + "' expects a string literal");
          return DirectiveValue{};
        }
        const Token argument_token = advance();
        const std::optional<std::string> decoded =
            decode_string_literal(sources_.text(argument_token.span));
        if (!decoded.has_value()) {
          fail(argument_token.span, "invalid string literal for the define name");
          return DirectiveValue{};
        }
        const std::string_view argument = *decoded;
        if (!match(TokenKind::RParen)) {
          fail(token.span, "expected ')' after the define name");
          return DirectiveValue{};
        }
        const auto found = defines_.find(std::string(argument));
        if (first_name == "is_defined") {
          DirectiveValue value;
          value.kind = DirectiveValue::Kind::Bool;
          value.boolean = found != defines_.end();
          return value;
        }
        if (first_name == "get_define_string") {
          DirectiveValue value;
          value.kind = DirectiveValue::Kind::String;
          if (found != defines_.end()) value.text = found->second;
          return value;
        }
        DirectiveValue value;
        value.kind = DirectiveValue::Kind::Int;
        if (found != defines_.end()) {
          const auto parsed = parse_define_long(found->second);
          if (!parsed.has_value()) {
            fail(token.span, "define '" + std::string(argument) +
                                 "' is not a valid 'long' literal");
          } else {
            value.integer = *parsed;
          }
        }
        return value;
      }
      fail(token.span, "unknown identifier '" + std::string(first_name) + "' in directive condition");
      return DirectiveValue{};
    }
    if (token.kind == TokenKind::StringLiteral) {
      const std::optional<std::string> decoded =
          decode_string_literal(sources_.text(token.span));
      if (!decoded.has_value()) {
        fail(token.span, "invalid string literal in directive condition");
        return DirectiveValue{};
      }
      DirectiveValue value;
      value.kind = DirectiveValue::Kind::String;
      value.text = *decoded;
      return value;
    }
    if (token.kind == TokenKind::LParen) {
      if (!enter_nesting(token.span)) return DirectiveValue{};
      DirectiveValue value = parse_or();
      leave_nesting();
      if (!match(TokenKind::RParen)) fail(token.span, "expected ')' in directive condition");
      return value;
    }
    fail(token.span, "expected a literal, 'true', 'false', or '(' in directive condition");
    return DirectiveValue{};
  }

  [[nodiscard]] static bool known_comptime_enum(std::string_view type,
                                                std::string_view member) {
    if (type == "TargetOS") {
      return member == "Windows" || member == "Linux" || member == "MacOS";
    }
    if (type == "TargetArch") return member == "X86_64" || member == "AArch64";
    if (type == "TargetABI") {
      return member == "MSVC" || member == "UCRT" || member == "GNU" || member == "Musl" ||
             member == "None";
    }
    if (type == "Endianness") return member == "Little" || member == "Big";
    return false;
  }

  [[nodiscard]] Span previous_span() const {
    return tokens_.tokens[index_ == begin_ ? begin_ : index_ - 1].span;
  }

  bool builtin_constant(std::string_view name, DirectiveValue& out) {
    const bool is_comptime_constant =
        name == "target_os" || name == "target_arch" || name == "target_abi" ||
        name == "target_pointer_bits" || name == "target_endianness" ||
        name == "is_debug_build" || name == "is_single_threaded";
    if (is_comptime_constant && !comptime_visible_) {
      fail(previous_span(), "using std.comptime names requires 'use std.comptime;'");
      return true;
    }
    const auto enum_value = [&](std::string_view type, std::string_view member) {
      out.kind = DirectiveValue::Kind::Enum;
      out.enum_type = std::string(type);
      out.text = std::string(member);
      return true;
    };
    if (name == "target_os") {
      switch (target_.os) {
        case Os::Windows: return enum_value("TargetOS", "Windows");
        case Os::Linux: return enum_value("TargetOS", "Linux");
        case Os::MacOS: return enum_value("TargetOS", "MacOS");
        case Os::Freestanding: break;
      }
      fail(tokens_.tokens[begin_].span, "target_os has no comptime member for freestanding");
      return false;
    }
    if (name == "target_arch") {
      return target_.arch == Arch::X86_64 ? enum_value("TargetArch", "X86_64")
                                          : enum_value("TargetArch", "AArch64");
    }
    if (name == "target_abi") {
      switch (target_.abi) {
        case Abi::Msvc: return enum_value("TargetABI", "MSVC");
        case Abi::Ucrt: return enum_value("TargetABI", "UCRT");
        case Abi::Gnu: return enum_value("TargetABI", "GNU");
        case Abi::Musl: return enum_value("TargetABI", "Musl");
        case Abi::Darwin:
        case Abi::None: return enum_value("TargetABI", "None");
      }
    }
    if (name == "target_endianness") {
      return target_.endianness == Endianness::Little ? enum_value("Endianness", "Little")
                                                      : enum_value("Endianness", "Big");
    }
    if (name == "target_pointer_bits") {
      out.kind = DirectiveValue::Kind::Int;
      out.integer = target_.pointer_bits;
      return true;
    }
    if (name == "is_debug_build") {
      out.kind = DirectiveValue::Kind::Bool;
      out.boolean = build_.mode == BuildMode::Debug;
      return true;
    }
    if (name == "is_single_threaded") {
      out.kind = DirectiveValue::Kind::Bool;
      out.boolean = build_.single_thread;
      return true;
    }
    return false;
  }

  const TokenStream& tokens_;
  const SourceManager& sources_;
  const TargetInfo& target_;
  const BuildConfig& build_;
  const std::map<std::string, std::string>& defines_;
  const std::map<std::string, DirectiveValue>& user_consts_;
  const UnitConstMap& unit_consts_;
  const std::unordered_set<std::string>& active_units_;
  const UnitAliasMap& active_aliases_;
  std::vector<std::pair<std::string, std::string>> alias_bindings_;
  std::vector<std::string> imported_unit_keys_;
  bool comptime_visible_ = false;
  std::size_t end_ = 0;
  DiagnosticSink& diag_;
  std::size_t begin_ = 0;
  std::size_t index_ = 0;
  std::size_t nesting_depth_ = 0;
  std::size_t pending_greater_ = 0;
  const DirectiveTypeResolver& type_resolver_;
  const TokenStream& prefix_source_;
  std::size_t prefix_end_ = 0;
  bool ok_ = true;
  bool quiet_ = false;
};

}  // namespace

bool evaluate_directive_expression(
    const TokenStream& tokens, const SourceManager& sources, const TargetInfo& target,
    const BuildConfig& build, const std::map<std::string, std::string>& defines,
    const std::map<std::string, DirectiveValue>& user_consts, const UnitConstMap& unit_consts,
    const std::unordered_set<std::string>& active_units,
    const UnitAliasMap& active_aliases, bool comptime_visible,
    std::size_t begin, std::size_t end, DiagnosticSink& diag,
    const DirectiveTypeResolver& type_resolver, const TokenStream& prefix_source,
    std::size_t prefix_end, bool quiet, DirectiveValue& out) {
  Evaluator evaluator(tokens, sources, target, build, defines, user_consts, unit_consts,
                      active_units, active_aliases, comptime_visible, begin, end, diag,
                      type_resolver, prefix_source, prefix_end, quiet);
  return evaluator.evaluate(out);
}

}  // namespace muc
