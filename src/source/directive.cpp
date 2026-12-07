// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      directive splicing and the constant-condition evaluator
// not:       see source/directive.hpp
// pass:      source (before parse)
// concept:   conditional compilation

#include "source/directive.hpp"

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "config/builtin_layout.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace muc {
namespace {

struct Value {
  enum class Kind { Int, Bool, String, Enum, Float } kind = Kind::Int;
  std::int64_t integer = 0;
  bool boolean = false;
  std::string text;
  std::string enum_type;  // Enum only
  int bits = 64;          // Int only: declared width
  bool is_unsigned = false;  // Int only
  double floating = 0.0;     // Float only
};

std::int64_t wrap_integer(std::int64_t value, int bits, bool is_unsigned) {
  return int_ops::wrap_integer(value, bits, is_unsigned);
}

bool common_unsigned(const Value& lhs, const Value& rhs) {
  return int_ops::common_unsigned(lhs.is_unsigned, lhs.bits, rhs.is_unsigned, rhs.bits);
}

std::uint64_t as_unsigned_bits(std::int64_t value, int bits) {
  return int_ops::as_unsigned_bits(value, bits);
}

// C-style integer promotion: byte/char/short/ushort operands become int before use.
Value promoted(Value value) {
  if (value.kind != Value::Kind::Int) return value;
  const int_ops::Promoted promoted_value =
      int_ops::promote(value.integer, value.bits, value.is_unsigned);
  value.integer = promoted_value.value;
  value.bits = promoted_value.bits;
  value.is_unsigned = promoted_value.is_unsigned;
  return value;
}

enum class TypeKindish { Other, Int, Bool };

Value unit_const_value(const UnitConstValue& constant) {
  Value value;
  if (constant.is_bool) {
    value.kind = Value::Kind::Bool;
    value.boolean = constant.boolean;
  } else {
    value.kind = Value::Kind::Int;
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
            const std::map<std::string, Value>& user_consts,
            const UnitConstMap& unit_consts,
            const std::unordered_set<std::string>& active_units, bool comptime_visible,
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
        comptime_visible_(comptime_visible),
        end_(end),
        diag_(diag),
        begin_(begin),
        index_(begin),
        type_resolver_(type_resolver),
        prefix_source_(prefix_source),
        prefix_end_(prefix_end),
        quiet_(quiet) {}

  bool evaluate(Value& out) {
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

  Value parse_or() {
    Value lhs = parse_and();
    while (at_keyword("or")) {
      const Span span = advance().span;
      Value rhs = parse_and();
      if (lhs.kind != Value::Kind::Bool || rhs.kind != Value::Kind::Bool) {
        fail(span, "'or' requires bool operands");
        return Value{Value::Kind::Bool, 0, false, {}, {}};
      }
      lhs.boolean = lhs.boolean || rhs.boolean;
    }
    return lhs;
  }

  Value parse_and() {
    Value lhs = parse_not();
    while (at_keyword("and")) {
      const Span span = advance().span;
      Value rhs = parse_not();
      if (lhs.kind != Value::Kind::Bool || rhs.kind != Value::Kind::Bool) {
        fail(span, "'and' requires bool operands");
        return Value{Value::Kind::Bool, 0, false, {}, {}};
      }
      lhs.boolean = lhs.boolean && rhs.boolean;
    }
    return lhs;
  }

  Value parse_not() {
    if (at_keyword("not")) {
      const Span span = advance().span;
      if (!enter_nesting(span)) return Value{};
      Value operand = parse_not();
      leave_nesting();
      if (operand.kind != Value::Kind::Bool) {
        fail(span, "'not' requires a bool operand");
        return Value{Value::Kind::Bool, 0, false, {}, {}};
      }
      operand.boolean = !operand.boolean;
      return operand;
    }
    return parse_comparison();
  }

  Value parse_comparison() {
    Value lhs = parse_additive();
    while (!at_end()) {
      const TokenKind kind = peek().kind;
      if (kind != TokenKind::EqualEqual && kind != TokenKind::BangEqual &&
          kind != TokenKind::Less && kind != TokenKind::LessEqual &&
          kind != TokenKind::Greater && kind != TokenKind::GreaterEqual) {
        break;
      }
      const Span span = advance().span;
      Value rhs = parse_additive();
      if (lhs.kind != rhs.kind) {
        fail(span, "comparison operands have different types");
        return Value{Value::Kind::Bool, 0, false, {}, {}};
      }
      lhs = promoted(lhs);
      rhs = promoted(rhs);
      bool result = false;
      if (lhs.kind == Value::Kind::Int) {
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
      } else if (lhs.kind == Value::Kind::Float) {
        if (kind == TokenKind::EqualEqual) result = lhs.floating == rhs.floating;
        if (kind == TokenKind::BangEqual) result = lhs.floating != rhs.floating;
        if (kind == TokenKind::Less) result = lhs.floating < rhs.floating;
        if (kind == TokenKind::LessEqual) result = lhs.floating <= rhs.floating;
        if (kind == TokenKind::Greater) result = lhs.floating > rhs.floating;
        if (kind == TokenKind::GreaterEqual) result = lhs.floating >= rhs.floating;
      } else if (lhs.kind == Value::Kind::String) {
        if (kind == TokenKind::EqualEqual) result = lhs.text == rhs.text;
        if (kind == TokenKind::BangEqual) result = lhs.text != rhs.text;
        if (kind == TokenKind::Less) result = lhs.text < rhs.text;
        if (kind == TokenKind::LessEqual) result = lhs.text <= rhs.text;
        if (kind == TokenKind::Greater) result = lhs.text > rhs.text;
        if (kind == TokenKind::GreaterEqual) result = lhs.text >= rhs.text;
      } else if (lhs.kind == Value::Kind::Enum) {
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
      lhs = Value{Value::Kind::Bool, 0, result, {}, {}};
    }
    return lhs;
  }

  Value parse_additive() {
    Value lhs = parse_multiplicative();
    while (at(TokenKind::Plus) || at(TokenKind::Minus)) {
      const TokenKind kind = peek().kind;
      const Span span = advance().span;
      Value rhs = parse_multiplicative();
      if (lhs.kind != Value::Kind::Int || rhs.kind != Value::Kind::Int) {
        fail(span, "arithmetic requires integer operands");
        return Value{};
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

  Value parse_multiplicative() {
    Value lhs = parse_unary();
    while (at(TokenKind::Star) || at(TokenKind::Slash) || at(TokenKind::Percent)) {
      const TokenKind kind = peek().kind;
      const Span span = advance().span;
      Value rhs = parse_unary();
      if (lhs.kind != Value::Kind::Int || rhs.kind != Value::Kind::Int) {
        fail(span, "arithmetic requires integer operands");
        return Value{};
      }
      lhs = promoted(lhs);
      rhs = promoted(rhs);
      if ((kind == TokenKind::Slash || kind == TokenKind::Percent) && rhs.integer == 0) {
        fail(span, "division by zero in directive condition");
        return Value{};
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
          return Value{};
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

  Value parse_unary() {
    if (at(TokenKind::Minus) || at(TokenKind::Plus)) {
      const Token& op = advance();
      if (!enter_nesting(op.span)) return Value{};
      Value operand = parse_unary();
      leave_nesting();
      if (operand.kind != Value::Kind::Int && operand.kind != Value::Kind::Float) {
        fail(op.span, "unary sign requires a number");
        return Value{};
      }
      if (operand.kind == Value::Kind::Int) operand = promoted(operand);
      if (op.kind == TokenKind::Minus) {
        if (operand.kind == Value::Kind::Float) {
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

  Value parse_cast() {
    Value value = parse_primary();
    while (at(TokenKind::KwAs)) {
      const Span span = advance().span;
      const DirectiveTypeRef ref = parse_type_ref();
      if (!ok_) return Value{};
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

  DirectiveTypeRef parse_type_ref() {
    DirectiveTypeRef ref;
    while (!at_end()) {
      if (at(TokenKind::KwConst)) {
        ref.is_const = true;
        ++index_;
      } else if (at(TokenKind::KwWeak)) {
        ref.is_weak = true;
        ++index_;
      } else if (at(TokenKind::KwDynamic)) {
        ref.is_dynamic = true;
        ++index_;
      } else {
        break;
      }
    }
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
    while (at(TokenKind::Star)) {
      ++ref.pointer_depth;
      advance();
    }
    if (at(TokenKind::Less) || at(TokenKind::LBracket)) {
      fail(peek().span, "generic and array types are not supported in directive sizeof yet");
    }
    return ref;
  }

  std::optional<DirectiveTypeLayout> resolve_type_layout(const DirectiveTypeRef& ref,
                                                          Span span) {
    if (!ref.is_dynamic && !ref.is_weak && ref.pointer_depth == 0 &&
        (ref.name == "void" || ref.name == "null")) {
      fail(span, "'" + ref.name + "' has no size");
      return std::nullopt;
    }
    if (ref.is_dynamic || ref.is_weak || ref.pointer_depth > 0) {
      // Every pointer, weak reference, and dynamic interface uses the target pointer
      // representation; the pointee's layout does not affect its own width.
      return DirectiveTypeLayout{static_cast<std::uint64_t>(target_.pointer_bits),
                                 static_cast<std::uint32_t>(target_.pointer_align)};
    }
    if (const auto builtin = builtin_layout(ref.name, target_.pointer_bits,
                                            target_.pointer_align, target_.char_signed)) {
      return DirectiveTypeLayout{builtin->bits, builtin->align};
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

  Value parse_sizeof(const Token& name_token, bool is_alignof) {
    match(TokenKind::LParen);
    const DirectiveTypeRef ref = parse_type_ref();
    if (!ok_) return Value{};
    if (!match(TokenKind::RParen)) {
      fail(name_token.span, "expected ')' after the sizeof/alignof type");
      return Value{};
    }
    const auto layout = resolve_type_layout(ref, name_token.span);
    if (!layout.has_value()) return Value{};
    Value value;
    value.kind = Value::Kind::Int;
    value.bits = static_cast<int>(target_.pointer_bits);
    value.is_unsigned = false;
    value.integer = is_alignof ? static_cast<std::int64_t>(layout->align)
                               : static_cast<std::int64_t>((layout->bits + 7) / 8);
    return value;
  }

  Value cast_value(const Value& value, const DirectiveTypeRef& ref, Span span) {
    if (value.kind != Value::Kind::Int) {
      fail(span, "only integer casts are supported in directive conditions");
      return Value{};
    }
    if (ref.is_dynamic || ref.is_weak || ref.pointer_depth > 0) {
      fail(span, "casting to a pointer type is not supported in directive conditions");
      return Value{};
    }
    const auto target_layout = builtin_layout(ref.name, target_.pointer_bits,
                                              target_.pointer_align, target_.char_signed);
    if (!target_layout.has_value() || ref.name == "void" || ref.name == "bool" ||
        ref.name == "float" || ref.name == "double" || ref.name == "null") {
      fail(span, "cast target '" + ref.name + "' is not an integer type");
      return Value{};
    }
    const std::uint64_t source_bits =
        value.is_unsigned ? as_unsigned_bits(value.integer, value.bits)
                          : static_cast<std::uint64_t>(value.integer);
    const int bits = static_cast<int>(target_layout->bits);
    if (target_layout->is_unsigned) {
      if (!value.is_unsigned && value.integer < 0) {
        fail(span, "cast to '" + ref.name + "' overflows the target type");
        return Value{};
      }
      if (bits < 64 && (source_bits >> bits) != 0) {
        fail(span, "cast to '" + ref.name + "' overflows the target type");
        return Value{};
      }
    } else {
      if (value.is_unsigned && value.bits >= 64 &&
          source_bits > static_cast<std::uint64_t>(int_ops::max_value(64))) {
        fail(span, "cast to '" + ref.name + "' overflows the target type");
        return Value{};
      }
      const std::int64_t signed_value =
          value.is_unsigned ? static_cast<std::int64_t>(source_bits) : value.integer;
      if (!int_ops::fits_signed(signed_value, bits)) {
        fail(span, "cast to '" + ref.name + "' overflows the target type");
        return Value{};
      }
    }
    Value result;
    result.kind = Value::Kind::Int;
    result.bits = bits;
    result.is_unsigned = target_layout->is_unsigned;
    result.integer =
        wrap_integer(static_cast<std::int64_t>(source_bits), bits, target_layout->is_unsigned);
    return result;
  }

  Value parse_primary() {
    if (at_end()) {
      fail(tokens_.tokens[begin_].span, "expected a value in directive condition");
      return Value{};
    }
    const Token& token = advance();
    if (token.kind == TokenKind::IntegerLiteral) {
      Value value;
      value.kind = Value::Kind::Int;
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
      Value value;
      value.kind = Value::Kind::Float;
      value.floating = token.is_float32 ? static_cast<double>(static_cast<float>(token.float_value))
                                        : token.float_value;
      return value;
    }
    if (token.kind == TokenKind::KwTrue || token.kind == TokenKind::KwFalse) {
      Value value;
      value.kind = Value::Kind::Bool;
      value.boolean = token.kind == TokenKind::KwTrue;
      return value;
    }
    if (token.kind == TokenKind::Identifier) {
      const std::string_view first_name = sources_.text(token.span);
      if ((first_name == "sizeof" || first_name == "alignof") && at(TokenKind::LParen)) {
        return parse_sizeof(token, first_name == "alignof");
      }
      std::string qualified(first_name);
      std::size_t dot_count = 0;
      while (at(TokenKind::Dot) && index_ + 1 < end_ &&
             tokens_.tokens[index_ + 1].kind == TokenKind::Identifier) {
        advance();  // '.'
        qualified.push_back('.');
        qualified += sources_.text(advance().span);
        ++dot_count;
      }
      if (dot_count > 0) {
        // A unit-qualified constant: `unit.name.CONST` (unit names may contain dots).
        const std::size_t last = qualified.rfind('.');
        const std::string unit_name = qualified.substr(0, last);
        const std::string constant_name = qualified.substr(last + 1);
        if (active_units_.contains(unit_name)) {
          const auto unit = unit_consts_.find(unit_name);
          if (unit != unit_consts_.end()) {
            const auto constant = unit->second.find(constant_name);
            if (constant != unit->second.end()) {
              return unit_const_value(constant->second);
            }
          }
        }
        if (dot_count == 1) {
          Value value;
          value.kind = Value::Kind::Enum;
          value.enum_type = std::string(first_name);
          value.text = qualified.substr(qualified.find('.') + 1);
          if (!known_comptime_enum(value.enum_type, value.text)) {
            fail(token.span, "unknown comptime enum '" + qualified + "'");
          } else if (!comptime_visible_) {
            fail(token.span, "using std.comptime names requires 'use std.comptime;'");
          }
          return value;
        }
        fail(token.span, "unknown identifier '" + qualified + "' in directive condition");
        return Value{};
      }
      if (const auto found = user_consts_.find(std::string(first_name));
          found != user_consts_.end()) {
        return found->second;
      }
      // Constants exported by units made visible with `use`.
      std::optional<Value> imported;
      for (const std::string& unit_name : active_units_) {
        const auto unit = unit_consts_.find(unit_name);
        if (unit == unit_consts_.end()) continue;
        const auto constant = unit->second.find(std::string(first_name));
        if (constant == unit->second.end()) continue;
        if (imported.has_value()) {
          fail(token.span, "ambiguous compile-time constant '" + std::string(first_name) +
                               "' in directive condition; qualify it with a unit name");
          return Value{};
        }
        imported = unit_const_value(constant->second);
      }
      if (imported.has_value()) return *imported;
      Value builtin;
      if (builtin_constant(first_name, builtin)) return builtin;
      if (at(TokenKind::LParen) &&
          (first_name == "is_defined" || first_name == "get_define_int" ||
           first_name == "get_define_string")) {
        if (!comptime_visible_) {
          fail(token.span, "using std.comptime functions requires 'use std.comptime;'");
          return Value{};
        }
        advance();  // '('
        if (!at(TokenKind::StringLiteral)) {
          fail(token.span, "'" + std::string(first_name) + "' expects a string literal");
          return Value{};
        }
        std::string_view argument = sources_.text(advance().span);
        if (argument.size() >= 2 && argument.front() == '"' && argument.back() == '"') {
          argument = argument.substr(1, argument.size() - 2);
        }
        if (!match(TokenKind::RParen)) {
          fail(token.span, "expected ')' after the define name");
          return Value{};
        }
        const auto found = defines_.find(std::string(argument));
        if (first_name == "is_defined") {
          Value value;
          value.kind = Value::Kind::Bool;
          value.boolean = found != defines_.end();
          return value;
        }
        if (first_name == "get_define_string") {
          Value value;
          value.kind = Value::Kind::String;
          if (found != defines_.end()) value.text = found->second;
          return value;
        }
        Value value;
        value.kind = Value::Kind::Int;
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
      return Value{};
    }
    if (token.kind == TokenKind::StringLiteral) {
      std::string_view text = sources_.text(token.span);
      if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
        text = text.substr(1, text.size() - 2);
      }
      Value value;
      value.kind = Value::Kind::String;
      value.text = std::string(text);
      return value;
    }
    if (token.kind == TokenKind::LParen) {
      if (!enter_nesting(token.span)) return Value{};
      Value value = parse_or();
      leave_nesting();
      if (!match(TokenKind::RParen)) fail(token.span, "expected ')' in directive condition");
      return value;
    }
    fail(token.span, "expected a literal, 'true', 'false', or '(' in directive condition");
    return Value{};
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

  bool builtin_constant(std::string_view name, Value& out) {
    const bool is_comptime_constant =
        name == "target_os" || name == "target_arch" || name == "target_abi" ||
        name == "target_pointer_bits" || name == "target_endianness" ||
        name == "is_debug_build" || name == "is_single_threaded";
    if (is_comptime_constant && !comptime_visible_) {
      fail(previous_span(), "using std.comptime names requires 'use std.comptime;'");
      return true;
    }
    const auto enum_value = [&](std::string_view type, std::string_view member) {
      out.kind = Value::Kind::Enum;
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
      out.kind = Value::Kind::Int;
      out.integer = target_.pointer_bits;
      return true;
    }
    if (name == "is_debug_build") {
      out.kind = Value::Kind::Bool;
      out.boolean = build_.mode == BuildMode::Debug;
      return true;
    }
    if (name == "is_single_threaded") {
      out.kind = Value::Kind::Bool;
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
  const std::map<std::string, Value>& user_consts_;
  const UnitConstMap& unit_consts_;
  const std::unordered_set<std::string>& active_units_;
  bool comptime_visible_ = false;
  std::size_t end_ = 0;
  DiagnosticSink& diag_;
  std::size_t begin_ = 0;
  std::size_t index_ = 0;
  std::size_t nesting_depth_ = 0;
  const DirectiveTypeResolver& type_resolver_;
  const TokenStream& prefix_source_;
  std::size_t prefix_end_ = 0;
  bool ok_ = true;
  bool quiet_ = false;
};

struct Frame {
  Span opening;
  bool parent_active = true;
  bool active = true;
  bool taken = false;
  bool seen_else = false;
  int depth = 0;        // brace depth inside the open arm; 0 when no arm is open
  bool in_arm = false;  // an arm is currently open
};

bool all_active(const std::vector<Frame>& stack) {
  for (const Frame& frame : stack) {
    if (!frame.active) return false;
  }
  return true;
}

void report(DiagnosticSink& diag, DiagId id, Span span, std::string message) {
  Diagnostic diagnostic = make_diagnostic(id, std::move(message));
  diagnostic.primary = span;
  diag.report(std::move(diagnostic));
}

std::string directive_message(const TokenStream& tokens, const SourceManager& sources,
                              std::size_t begin, std::size_t end) {
  for (std::size_t i = begin; i < end; ++i) {
    if (tokens.tokens[i].kind == TokenKind::StringLiteral) {
      std::string_view text = sources.text(tokens.tokens[i].span);
      if (text.size() >= 2) text = text.substr(1, text.size() - 2);
      return std::string(text);
    }
  }
  return {};
}

}  // namespace

TokenStream splice_directives(const TokenStream& tokens, const SourceManager& sources,
                              const TargetInfo& target, const BuildConfig& build,
                              const std::map<std::string, std::string>& defines,
                              DiagnosticSink& diag, const DirectiveTypeResolver& type_resolver) {
  return splice_directives(tokens, sources, target, build, defines, UnitConstMap{}, diag, {},
                           type_resolver);
}

TokenStream splice_directives(const TokenStream& tokens, const SourceManager& sources,
                              const TargetInfo& target, const BuildConfig& build,
                              const std::map<std::string, std::string>& defines,
                              const UnitConstMap& unit_consts, DiagnosticSink& diag,
                              const std::function<void(std::string_view)>& on_use,
                              const DirectiveTypeResolver& type_resolver) {
  TokenStream out;
  out.file = tokens.file;
  out.trivia = tokens.trivia;

  std::vector<Frame> stack;
  bool comptime_visible = false;
  std::map<std::string, Value> user_consts;
  std::unordered_set<std::string> active_units;
  int content_depth = 0;
  std::size_t index = 0;
  std::size_t top_level_end = 0;

  // Builtins and pointer representations do not depend on the unit's declarations, so the
  // default resolver answers them without parsing the prefix. User aggregates need the load
  // layer's prefix parser.
  DirectiveTypeResolver resolver = type_resolver;
  if (!resolver) {
    resolver = [&target](const DirectiveTypeRef& type,
                         const TokenStream&) -> std::optional<DirectiveTypeLayout> {
      if (type.is_dynamic || type.is_weak || type.pointer_depth > 0) {
        return DirectiveTypeLayout{static_cast<std::uint64_t>(target.pointer_bits),
                                   static_cast<std::uint32_t>(target.pointer_align)};
      }
      const auto builtin = builtin_layout(type.name, target.pointer_bits, target.pointer_align,
                                          target.char_signed);
      if (!builtin.has_value()) return std::nullopt;
      return DirectiveTypeLayout{builtin->bits, builtin->align};
    };
  }

  const auto all_active_now = [&]() { return all_active(stack); };
  // Records a top-level `const T NAME = expr;` so later directives can read it (S18).
  const auto record_user_const = [&](std::size_t begin, std::size_t end) {
    std::size_t i = begin;
    while (i < end && (out.tokens[i].kind == TokenKind::KwPublic ||
                       out.tokens[i].kind == TokenKind::KwPrivate ||
                       out.tokens[i].kind == TokenKind::KwInternal ||
                       out.tokens[i].kind == TokenKind::KwExport)) {
      ++i;
    }
    if (i >= end || out.tokens[i].kind != TokenKind::KwConst) return;
    ++i;
    std::size_t equal = end;
    std::size_t semi = end;
    for (std::size_t j = i; j < end; ++j) {
      if (out.tokens[j].kind == TokenKind::Equal) equal = j;
      if (out.tokens[j].kind == TokenKind::Semicolon) {
        semi = j;
        break;
      }
    }
    if (equal == end || equal == i || out.tokens[equal - 1].kind != TokenKind::Identifier) {
      return;
    }
    const std::string name(sources.text(out.tokens[equal - 1].span));
    TypeKindish declared = TypeKindish::Other;
    int bits = 64;
    bool is_unsigned = false;
    switch (out.tokens[i].kind) {
      case TokenKind::KwInt: declared = TypeKindish::Int; bits = 32; break;
      case TokenKind::KwUInt: declared = TypeKindish::Int; bits = 32; is_unsigned = true; break;
      case TokenKind::KwLong: declared = TypeKindish::Int; bits = 64; break;
      case TokenKind::KwULong: declared = TypeKindish::Int; bits = 64; is_unsigned = true; break;
      case TokenKind::KwShort: declared = TypeKindish::Int; bits = 16; break;
      case TokenKind::KwUShort: declared = TypeKindish::Int; bits = 16; is_unsigned = true; break;
      case TokenKind::KwByte: declared = TypeKindish::Int; bits = 8; is_unsigned = true; break;
      case TokenKind::KwChar: declared = TypeKindish::Int; bits = 8; break;
      case TokenKind::KwIsize: declared = TypeKindish::Int; bits = 64; break;
      case TokenKind::KwUsize: declared = TypeKindish::Int; bits = 64; is_unsigned = true; break;
      case TokenKind::KwBool: declared = TypeKindish::Bool; break;
      default: return;
    }
    Evaluator evaluator(out, sources, target, build, defines, user_consts, unit_consts, active_units, comptime_visible,
                        equal + 1, semi, diag, resolver, out, top_level_end, /*quiet=*/true);
    Value value;
    if (!evaluator.evaluate(value)) return;
    if (declared == TypeKindish::Bool) {
      if (value.kind != Value::Kind::Bool) return;
    } else {
      if (value.kind != Value::Kind::Int) return;
      value.bits = bits;
      value.is_unsigned = is_unsigned;
      value.integer = wrap_integer(value.integer, bits, is_unsigned);
    }
    user_consts[name] = value;
  };
  // `use a.b, c;` makes the constants of those units visible to later conditions.
  const auto note_use_units = [&](std::size_t begin, std::size_t end) {
    if (begin < end && (out.tokens[begin].kind == TokenKind::KwPublic ||
                        out.tokens[begin].kind == TokenKind::KwPrivate ||
                        out.tokens[begin].kind == TokenKind::KwInternal)) {
      ++begin;
    }
    if (begin >= end || out.tokens[begin].kind != TokenKind::KwUse) return;
    std::size_t i = begin + 1;
    while (i < end) {
      if (out.tokens[i].kind == TokenKind::Dot) ++i;
      if (i >= end || out.tokens[i].kind != TokenKind::Identifier) break;
      std::string name(sources.text(out.tokens[i].span));
      ++i;
      while (i + 1 < end && out.tokens[i].kind == TokenKind::Dot &&
             out.tokens[i + 1].kind == TokenKind::Identifier) {
        name += ".";
        name += sources.text(out.tokens[i + 1].span);
        i += 2;
      }
      if (name == "std.comptime") comptime_visible = true;
      if (on_use) on_use(name);
      active_units.insert(std::move(name));
      while (i < end && out.tokens[i].kind != TokenKind::Comma &&
             out.tokens[i].kind != TokenKind::Semicolon) {
        ++i;
      }
      if (i < end && out.tokens[i].kind == TokenKind::Comma) {
        ++i;
        continue;
      }
      break;
    }
  };

  // Observe complete declarations in the selected token stream. Only ordinary braces
  // introduce a scope; arm boundary braces never reach this stream.
  std::size_t statement_begin = 0;
  const auto emit = [&](const Token& token) {
    out.tokens.push_back(token);
    if (token.kind == TokenKind::LBrace) {
      ++content_depth;
    } else if (token.kind == TokenKind::RBrace) {
      if (content_depth > 0 && --content_depth == 0) {
        statement_begin = out.tokens.size();
        top_level_end = out.tokens.size();
      }
    } else if (token.kind == TokenKind::Semicolon && content_depth == 0) {
      top_level_end = out.tokens.size();
      note_use_units(statement_begin, out.tokens.size());
      record_user_const(statement_begin, out.tokens.size());
      statement_begin = out.tokens.size();
    }
  };

  const auto splice_content = [&](std::size_t begin, std::size_t end) {
    for (std::size_t i = begin; i < end; ++i) {
      // Ordinary content after a finished arm belongs to its enclosing list, even
      // when both arm closers or a following declaration share a physical line.
      while (!stack.empty() && !stack.back().in_arm) stack.pop_back();
      const Token& content = tokens.tokens[i];
      if (!stack.empty()) {
        Frame& frame = stack.back();
        if (content.kind == TokenKind::LBrace) {
          ++frame.depth;
        } else if (content.kind == TokenKind::RBrace && --frame.depth == 0) {
          frame.in_arm = false;
          continue;
        }
        if (!frame.active) continue;
      }
      emit(content);
    }
  };

  while (index < tokens.tokens.size()) {
    const Token& token = tokens.tokens[index];
    if (token.kind == TokenKind::EndOfFile) {
      out.tokens.push_back(token);
      break;
    }
    const std::uint32_t line = sources.line_of(tokens.file, token.span.begin);
    std::size_t end = index + 1;
    while (end < tokens.tokens.size() && tokens.tokens[end].kind != TokenKind::EndOfFile &&
           sources.line_of(tokens.file, tokens.tokens[end].span.begin) == line) {
      ++end;
    }

    // A finished arm chain ends unless the next line continues it with `#elif`/`#else`.
    bool continues = false;
    if (token.kind == TokenKind::Hash && index + 1 < end) {
      const Token& next = tokens.tokens[index + 1];
      const std::string_view next_text =
          next.kind == TokenKind::Identifier || next.kind == TokenKind::KwElse
              ? sources.text(next.span)
              : std::string_view{};
      continues = next_text == "elif" || next.kind == TokenKind::KwElse;
    }
    if (!continues) {
      while (!stack.empty() && !stack.back().in_arm) stack.pop_back();
    }

    if (token.kind != TokenKind::Hash) {
      splice_content(index, end);
      index = end;
      continue;
    }

    if (index + 1 >= end) {
      report(diag, DiagId::DirectiveError, token.span, "empty directive");
      index = end;
      continue;
    }
    const Token& name = tokens.tokens[index + 1];
    const std::size_t body = index + 2;
    const Span name_span = name.span;
    const std::string_view text = name.kind == TokenKind::Identifier ||
                                          name.kind == TokenKind::KwIf ||
                                          name.kind == TokenKind::KwElse
                                      ? sources.text(name.span)
                                      : std::string_view{};

    const auto find_brace = [&]() -> std::size_t {
      for (std::size_t i = body; i < end; ++i) {
        if (tokens.tokens[i].kind == TokenKind::LBrace) return i;
      }
      return end;
    };
    // Consumes the arm-opening `{` (and any content after it on the same line). Arm boundary braces
    // are not emitted; nested braces are.
    const auto open_arm = [&](Frame& frame, std::size_t brace) {
      frame.in_arm = true;
      frame.depth = 1;
      splice_content(brace + 1, end);
      index = end;
    };

    if (name.kind == TokenKind::KwIf) {
      const bool parent = all_active_now();
      const std::size_t brace = find_brace();
      if (brace == end) {
        report(diag, DiagId::DirectiveError, name_span, "'#if' arm must start with '{'");
        index = end;
        continue;
      }
      bool condition = false;
      if (parent) {
        Evaluator evaluator(tokens, sources, target, build, defines, user_consts, unit_consts, active_units, comptime_visible, body, brace,
                            diag, resolver, out, top_level_end);
        Value value;
        if (evaluator.evaluate(value)) {
          if (value.kind != Value::Kind::Bool) {
            report(diag, DiagId::DirectiveError, name_span, "'#if' condition must be bool");
          } else {
            condition = value.boolean;
          }
        }
      }
      Frame frame;
      frame.opening = name_span;
      frame.parent_active = parent;
      frame.active = parent && condition;
      frame.taken = frame.active;
      stack.push_back(frame);
      open_arm(stack.back(), brace);
      continue;
    }

    if (text == "elif") {
      if (stack.empty() || stack.back().in_arm) {
        report(diag, DiagId::DirectiveError, name_span,
               "'#elif' without a finished '#if' arm");
        index = end;
        continue;
      }
      const std::size_t brace = find_brace();
      if (brace == end) {
        report(diag, DiagId::DirectiveError, name_span, "'#elif' arm must start with '{'");
        index = end;
        continue;
      }
      Frame& frame = stack.back();
      if (frame.seen_else) {
        report(diag, DiagId::DirectiveError, name_span, "'#elif' after '#else'");
      }
      bool condition = false;
      if (frame.parent_active && !frame.taken) {
        Evaluator evaluator(tokens, sources, target, build, defines, user_consts, unit_consts, active_units, comptime_visible, body, brace,
                            diag, resolver, out, top_level_end);
        Value value;
        if (evaluator.evaluate(value)) {
          if (value.kind != Value::Kind::Bool) {
            report(diag, DiagId::DirectiveError, name_span, "'#elif' condition must be bool");
          } else {
            condition = value.boolean;
          }
        }
      }
      frame.active = frame.parent_active && !frame.taken && condition;
      frame.taken = frame.taken || frame.active;
      open_arm(frame, brace);
      continue;
    }

    if (name.kind == TokenKind::KwElse) {
      if (stack.empty() || stack.back().in_arm) {
        report(diag, DiagId::DirectiveError, name_span,
               "'#else' without a finished '#if' arm");
        index = end;
        continue;
      }
      const std::size_t brace = find_brace();
      if (brace == end) {
        report(diag, DiagId::DirectiveError, name_span, "'#else' arm must start with '{'");
        index = end;
        continue;
      }
      if (brace != body) {
        report(diag, DiagId::DirectiveError, tokens.tokens[body].span,
               "unexpected tokens before '#else' arm");
      }
      Frame& frame = stack.back();
      if (frame.seen_else) {
        report(diag, DiagId::DirectiveError, name_span, "duplicate '#else'");
      }
      frame.seen_else = true;
      frame.active = frame.parent_active && !frame.taken;
      frame.taken = true;
      open_arm(frame, brace);
      continue;
    }

    if (text == "endif") {
      report(diag, DiagId::DirectiveError, name_span,
             "'#endif' is not part of the language; close the arm with '}'");
      index = end;
      continue;
    }

    if (text == "error" || text == "warning" || text == "hint") {
      if (all_active_now()) {
        std::string message = directive_message(tokens, sources, body, end);
        if (message.empty()) message = std::string("#") + std::string(text);
        if (text == "error") {
          report(diag, DiagId::DirectiveError, name_span, message);
        } else if (text == "warning") {
          report(diag, DiagId::WarningDirective, name_span, message);
        } else {
          report(diag, DiagId::HintDirective, name_span, message);
        }
      }
      index = end;
      continue;
    }

    if (text == "assert") {
      if (all_active_now()) {
        std::size_t colon = end;
        for (std::size_t i = body; i < end; ++i) {
          if (tokens.tokens[i].kind == TokenKind::Colon) {
            colon = i;
            break;
          }
        }
        Evaluator evaluator(tokens, sources, target, build, defines, user_consts, unit_consts, active_units, comptime_visible, body, colon,
                            diag, resolver, out, top_level_end);
        Value value;
        if (evaluator.evaluate(value)) {
          if (value.kind != Value::Kind::Bool) {
            report(diag, DiagId::DirectiveError, name_span, "'#assert' condition must be bool");
          } else if (!value.boolean) {
            std::string message = directive_message(tokens, sources, colon + 1, end);
            if (message.empty()) message = "#assert failed";
            report(diag, DiagId::AssertFailed, name_span, message);
          }
        }
      }
      index = end;
      continue;
    }

    report(diag, DiagId::DirectiveError, name_span,
           "unknown directive '#" + std::string(text) + "'");
    index = end;
  }

  for (const Frame& frame : stack) {
    if (frame.in_arm) {
      report(diag, DiagId::DirectiveError, frame.opening, "unterminated '#if' arm");
      break;
    }
  }
  if (out.tokens.empty() || out.tokens.back().kind != TokenKind::EndOfFile) {
    Token eof;
    eof.kind = TokenKind::EndOfFile;
    if (!tokens.tokens.empty()) eof.span = tokens.tokens.back().span;
    out.tokens.push_back(eof);
  }
  return out;
}

}  // namespace muc
