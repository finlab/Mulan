// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      literal and string expression lowering
// not:       call/aggregate/operator expression lowering
// pass:      sema → hir
// concept:   literal expressions

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

HirExprId HirBuilder::build_literal_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::IntLiteral) {
        const auto& literal = static_cast<const ast::IntLiteral&>(expr);
        TypeId type = types_.error_type();
        switch (literal.suffix) {
          case IntSuffix::U:
            type = types_.uint_type();
            if (literal.value > std::numeric_limits<std::uint32_t>::max()) {
              error(expr.span, DiagId::SemaLiteralRange, "integer literal is out of range for uint");
            }
            break;
          case IntSuffix::L:
            type = types_.long_type();
            if (literal.value > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
              error(expr.span, DiagId::SemaLiteralRange, "integer literal is out of range for long");
            }
            break;
          case IntSuffix::UL: type = types_.ulong_type(); break;
          case IntSuffix::None: {
            // A bare inference variable resolves to its bound type (the first argument
            // fixed it); adapt to that binding like any other expected integer type.
            const TypeId literal_expected = resolve_target_expected(expected);
            if (literal_expected.valid() && types_.is_integer(literal_expected) &&
                types_.integer_fits(literal_expected, literal.value)) {
              type = literal_expected;
            } else if (literal.value <=
                       static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
              type = types_.int_type();
            } else if (literal.value <=
                       static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
              type = types_.long_type();
            } else {
              error(expr.span, DiagId::SemaLiteralRange,
                    "integer literal does not fit in any integer type");
            }
            break;
          }
        }
        return finish(add(type, hir::HirIntLiteral{literal.value,
                                                   literal.suffix == IntSuffix::None}));
  }
  if (expr.kind == ast::NodeKind::FloatLiteral) {
        const auto& literal = static_cast<const ast::FloatLiteral&>(expr);
        TypeId type = types_.double_type();
        if (literal.is_float32) {
          type = types_.float_type();
        } else if (expected == types_.float_type() || expected == types_.double_type()) {
          type = expected;
        }
        // An f32 literal is rounded once to f32, so constants and runtime agree.
        double value = literal.value;
        if (type == types_.float_type()) {
          value = static_cast<double>(static_cast<float>(value));
        }
        return finish(add(type, hir::HirFloatLiteral{value}));
  }
  if (expr.kind == ast::NodeKind::CharLiteral) {
        return finish(add(types_.char_type(),
                          hir::HirCharLiteral{static_cast<const ast::CharLiteral&>(expr).value}));
  }
  if (expr.kind == ast::NodeKind::BoolLiteral) {
        return finish(add(types_.bool_type(),
                          hir::HirBoolLiteral{static_cast<const ast::BoolLiteral&>(expr).value}));
  }
  if (expr.kind == ast::NodeKind::NullLiteral) {
        const TypeId null_expected = resolve_target_expected(expected);
        if (types_.is_infer(types_.unqualified(null_expected))) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "cannot determine the target type for 'null'");
          return make_error(expr.span);
        }
        const TypeId type = types_.valid(null_expected) &&
                                    (types_.is_pointer(null_expected) ||
                                     types_.is_function_pointer(null_expected) ||
                                     types_.is_delegate(null_expected) ||
                                     types_.is_dynamic_array(null_expected) ||
                                     types_.is_weak(null_expected) ||
                                     types_.is_interface_value(null_expected))
                                ? null_expected
                                : types_.null_type();
        return finish(add(type, hir::HirNullLiteral{}));
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_string_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::StringLiteral) {
        const auto& literal = static_cast<const ast::StringLiteral&>(expr);
        if (literal.prefix == StringPrefix::F) {
          error(expr.span, DiagId::SemaUnsupported,
                "this string prefix is not implemented yet");
          return make_error(expr.span);
        }
        const bool raw = literal.prefix == StringPrefix::Raw;
        const bool bytes_literal = literal.prefix == StringPrefix::B;
        std::string source(literal.text);
        std::size_t open = 0;
        std::size_t close = 0;
        const std::size_t quote = source.find('"');
        if (quote == std::string::npos) {
          error(expr.span, DiagId::SemaUnsupported, "malformed string literal");
          return make_error(expr.span);
        }
        if (source.compare(quote, 3, "\"\"\"") == 0) {
          open = quote + 3;
          close = 3;
        } else {
          open = quote + 1;
          close = 1;
        }
        if (open == 0 || source.size() < open + close) {
          error(expr.span, DiagId::SemaUnsupported, "malformed string literal");
          return make_error(expr.span);
        }
        std::string decoded;
        const auto hex_value = [](char c) -> int {
          if (c >= '0' && c <= '9') return c - '0';
          if (c >= 'a' && c <= 'f') return c - 'a' + 10;
          if (c >= 'A' && c <= 'F') return c - 'A' + 10;
          return -1;
        };
        for (std::size_t i = open; i + close < source.size(); ++i) {
          const char current = source[i];
          if (raw || current != '\\') {
            decoded += current;
            continue;
          }
          if (i + 1 >= source.size()) {
            error(expr.span, DiagId::SemaUnsupported, "unterminated escape");
            return make_error(expr.span);
          }
          const char escaped = source[++i];
          switch (escaped) {
            case 'n': decoded += '\n'; break;
            case 't': decoded += '\t'; break;
            case 'r': decoded += '\r'; break;
            case '0': decoded += '\0'; break;
            case '\\': decoded += '\\'; break;
            case '"': decoded += '"'; break;
            case '\'': decoded += '\''; break;
            case 'x': {
              if (i + 2 >= source.size()) {
                error(expr.span, DiagId::SemaUnsupported, "\\x needs two hex digits");
                return make_error(expr.span);
              }
              const int high = hex_value(source[i + 1]);
              const int low = hex_value(source[i + 2]);
              if (high < 0 || low < 0) {
                error(expr.span, DiagId::SemaUnsupported, "\\x needs two hex digits");
                return make_error(expr.span);
              }
              const int value = high * 16 + low;
              if (literal.prefix == StringPrefix::None && value > 0x7F) {
                error(expr.span, DiagId::SemaUnsupported,
                      "\\x above 0x7F is only allowed in byte/C strings");
                return make_error(expr.span);
              }
              decoded += static_cast<char>(value);
              i += 2;
              break;
            }
            case 'u': {
              if (i + 1 >= source.size() || source[i + 1] != '{') {
                error(expr.span, DiagId::SemaUnsupported, "\\u needs {hex}");
                return make_error(expr.span);
              }
              std::size_t j = i + 2;
              std::uint32_t scalar = 0;
              std::size_t digits = 0;
              while (j < source.size() && source[j] != '}') {
                const int digit = hex_value(source[j]);
                if (digit < 0 || digits == 6) {
                  error(expr.span, DiagId::SemaUnsupported, "invalid \\u escape");
                  return make_error(expr.span);
                }
                scalar = scalar * 16 + static_cast<std::uint32_t>(digit);
                ++digits;
                ++j;
              }
              if (j >= source.size() || digits == 0 || scalar > 0x10FFFF ||
                  (scalar >= 0xD800 && scalar <= 0xDFFF)) {
                error(expr.span, DiagId::SemaUnsupported, "invalid \\u escape");
                return make_error(expr.span);
              }
              if (scalar < 0x80) {
                decoded += static_cast<char>(scalar);
              } else if (scalar < 0x800) {
                decoded += static_cast<char>(0xC0 | (scalar >> 6));
                decoded += static_cast<char>(0x80 | (scalar & 0x3F));
              } else if (scalar < 0x10000) {
                decoded += static_cast<char>(0xE0 | (scalar >> 12));
                decoded += static_cast<char>(0x80 | ((scalar >> 6) & 0x3F));
                decoded += static_cast<char>(0x80 | (scalar & 0x3F));
              } else {
                decoded += static_cast<char>(0xF0 | (scalar >> 18));
                decoded += static_cast<char>(0x80 | ((scalar >> 12) & 0x3F));
                decoded += static_cast<char>(0x80 | ((scalar >> 6) & 0x3F));
                decoded += static_cast<char>(0x80 | (scalar & 0x3F));
              }
              i = j;
              break;
            }
            default:
              error(expr.span, DiagId::SemaUnsupported, "unknown string escape");
              return make_error(expr.span);
          }
        }
        if (literal.prefix == StringPrefix::C) {
          if (decoded.find('\0') != std::string::npos) {
            error(expr.span, DiagId::SemaUnsupported, "a C string cannot contain NUL");
            return make_error(expr.span);
          }
          const TypeId pointer =
              types_.pointer_to(types_.const_type(types_.char_type()));
          return finish(add(pointer,
                            hir::HirCStringLiteral{interner_.intern(decoded)}));
        }
        if (bytes_literal) {
          if (decoded.empty()) {
            error(expr.span, DiagId::SemaUnsupported, "a byte string cannot be empty");
            return make_error(expr.span);
          }
          const TypeId byte_array = types_.dynamic_array_of(types_.byte_type());
          const TypeId isize = types_.isize_type();
          const LocalId temp = add_local(
              interner_.intern("$bytes" + std::to_string(match_counter_++)), byte_array,
              false, false, expr.span, false);
          const HirExprId length = unit_.add_expr(
              isize, expr.span,
              hir::HirIntLiteral{static_cast<std::uint64_t>(decoded.size())});
          check_ref_params_before_throw(expr.span, true);
          const HirExprId allocation = unit_.add_expr(
              byte_array, expr.span,
              hir::HirNewArray{types_.byte_type(), length, types_.byte_type(), 1,
                               FuncId{}});
          pending_stmts_.push_back(
              unit_.add_stmt(expr.span, hir::HirLocalDecl{temp, allocation}));
          for (std::size_t i = 0; i < decoded.size(); ++i) {
            const HirExprId index = unit_.add_expr(
                isize, expr.span, hir::HirIntLiteral{i});
            const HirExprId value = unit_.add_expr(
                types_.byte_type(), expr.span,
                hir::HirIntLiteral{static_cast<unsigned char>(decoded[i])});
            pending_stmts_.push_back(unit_.add_stmt(
                expr.span,
                hir::HirAssign{
                    hir::HirPlace{temp, {hir::HirProjection{
                                            hir::HirProjection::Kind::Index, index, 0}}},
                    value}));
          }
          return finish(add(byte_array,
                            hir::HirPlaceRead{hir::HirPlace{temp, {}}}));
        }
        return finish(build_string_literal(decoded, expr.span));
  }
  if (expr.kind == ast::NodeKind::FString) {
        const auto& fstring = static_cast<const ast::FString&>(expr);
        resolve_string_contract();
        // Parses a decimal width/precision; rejects values above INT_MAX instead of letting
        // std::stoi throw an internal error.
        const auto parse_format_int = [&](std::size_t& pos, const std::string& spec,
                                          int& value, Span span) -> bool {
          const std::size_t begin = pos;
          std::uint64_t parsed = 0;
          bool overflow = false;
          while (pos < spec.size() && spec[pos] >= '0' && spec[pos] <= '9') {
            if (!overflow) {
              parsed = parsed * 10 + static_cast<unsigned>(spec[pos] - '0');
              if (parsed > 0x7FFFFFFFu) overflow = true;
            }
            ++pos;
          }
          if (pos == begin) return false;
          if (overflow) {
            error(span, DiagId::SemaUnsupported,
                  "f-string format width or precision is too large");
            value = 0;
            return true;
          }
          value = static_cast<int>(parsed);
          return true;
        };
        const auto pad_formatted = [&](HirExprId value, const std::string& spec,
                                       Span span) -> HirExprId {
          if (spec.empty()) return value;
          char fill = ' ';
          int align = 1;
          std::size_t pos = 0;
          if (spec.size() >= 2 &&
              (spec[1] == '<' || spec[1] == '>' || spec[1] == '^')) {
            fill = spec[0];
            align = spec[1] == '<' ? 0 : (spec[1] == '^' ? 2 : 1);
            pos = 2;
          } else if (spec[0] == '<' || spec[0] == '>' || spec[0] == '^') {
            align = spec[0] == '<' ? 0 : (spec[0] == '^' ? 2 : 1);
            pos = 1;
          }
          int width = 0;
          (void)parse_format_int(pos, spec, width, span);
          if (pos != spec.size()) {
            error(span, DiagId::SemaUnsupported,
                  "unsupported f-string format specifier '" + spec + "'");
            return make_error(span);
          }
          if (width <= 0) return value;
          return call_string_helper(
              string_pad_, span,
              {value,
               unit_.add_expr(types_.isize_type(), span,
                              hir::HirIntLiteral{static_cast<std::uint64_t>(width)}),
               unit_.add_expr(types_.char_type(), span,
                              hir::HirCharLiteral{static_cast<std::uint8_t>(fill)}),
               unit_.add_expr(types_.int_type(), span,
                              hir::HirIntLiteral{static_cast<std::uint64_t>(align)})});
        };
        HirExprId result{};
        bool first = true;
        for (const ast::FStringPart& part : fstring.parts) {
          HirExprId piece{};
          if (!part.is_expression) {
            piece = build_string_literal(part.text, expr.span);
          } else if (part.expression == nullptr) {
            piece = make_error(expr.span);
          } else {
            piece = build_expr(*part.expression, TypeId{});
            const TypeId raw_type = unit_.expr(piece).type;
            const TypeId type = types_.unqualified(raw_type);
            if (is_string_type(type)) {
              if (raw_type != string_type_) convert_to(piece, string_type_);
              piece = pad_formatted(piece, part.format, part.expression->span);
            } else if (types_.is_integer(type) || types_.is_enum(type)) {
              // An enum formats through its underlying integer type (03 S03.3.R02).
              const TypeId format_type =
                  types_.is_enum(type) ? types_.enum_underlying(type) : type;
              int base = 10;
              bool uppercase = false;
              int width = 0;
              bool zero_pad = false;
              bool left_align = false;
              bool center = false;
              char fill = ' ';
              bool custom_pad = false;
              const std::string& spec = part.format;
              if (!spec.empty()) {
                std::size_t pos = 0;
                if (spec.size() >= 2 &&
                    (spec[1] == '<' || spec[1] == '>' || spec[1] == '^')) {
                  fill = spec[0];
                  center = spec[1] == '^';
                  left_align = spec[1] == '<';
                  custom_pad = fill != ' ';
                  pos = 2;
                } else if (spec[0] == '<') {
                  left_align = true;
                  pos = 1;
                } else if (spec[0] == '>') {
                  pos = 1;
                } else if (spec[0] == '^') {
                  center = true;
                  pos = 1;
                }
                if (pos < spec.size() && spec[pos] == '0') {
                  zero_pad = true;
                  ++pos;
                }
                (void)parse_format_int(pos, spec, width, part.expression->span);
                if (pos < spec.size()) {
                  const char last = spec[pos];
                  if (pos + 1 == spec.size() && (last == 'x' || last == 'X')) {
                    base = 16;
                    uppercase = last == 'X';
                  } else if (pos + 1 == spec.size() && last == 'o') {
                    base = 8;
                  } else {
                    error(part.expression->span, DiagId::SemaUnsupported,
                          "unsupported f-string format specifier '" + spec + "'");
                  }
                }
              }
              const bool padded = center || custom_pad || (zero_pad && left_align);
              const char pad_fill = (zero_pad && left_align) ? '0' : fill;
              // Hex/octal print the two's-complement bits of the source width; widening a
              // signed value straight to `ulong` would sign-extend it and defeat `08x`.
              TypeId format_signed_type = format_type;
              if (base != 10 && types_.is_signed_integer(format_type)) {
                TypeId unsigned_type = format_type;
                switch (types_.kind(format_type)) {
                  case TypeKind::Char: unsigned_type = types_.byte_type(); break;
                  case TypeKind::Short: unsigned_type = types_.ushort_type(); break;
                  case TypeKind::Int: unsigned_type = types_.uint_type(); break;
                  case TypeKind::Long: unsigned_type = types_.ulong_type(); break;
                  case TypeKind::ISize: unsigned_type = types_.usize_type(); break;
                  default: break;
                }
                piece = unit_.add_expr(unsigned_type, part.expression->span,
                                       hir::HirCast{piece});
                format_signed_type = unsigned_type;
              }
              piece = call_string_helper(
                  types_.is_signed_integer(format_signed_type) ? string_format_int_
                                                               : string_format_uint_,
                  part.expression->span,
                  {piece,
                   unit_.add_expr(types_.int_type(), part.expression->span,
                                  hir::HirIntLiteral{static_cast<std::uint64_t>(base)}),
                   unit_.add_expr(types_.bool_type(), part.expression->span,
                                  hir::HirBoolLiteral{uppercase}),
                   unit_.add_expr(types_.isize_type(), part.expression->span,
                                  hir::HirIntLiteral{static_cast<std::uint64_t>(
                                      padded ? 0 : width)}),
                   unit_.add_expr(types_.bool_type(), part.expression->span,
                                  hir::HirBoolLiteral{zero_pad && !left_align}),
                   unit_.add_expr(types_.bool_type(), part.expression->span,
                                  hir::HirBoolLiteral{left_align})});
              if (padded) {
                piece = call_string_helper(
                    string_pad_, part.expression->span,
                    {piece,
                     unit_.add_expr(types_.isize_type(), part.expression->span,
                                    hir::HirIntLiteral{static_cast<std::uint64_t>(width)}),
                     unit_.add_expr(types_.char_type(), part.expression->span,
                                    hir::HirCharLiteral{static_cast<std::uint8_t>(pad_fill)}),
                     unit_.add_expr(types_.int_type(), part.expression->span,
                                    hir::HirIntLiteral{center ? 2u : (left_align ? 0u : 1u)})});
              }
            } else if (types_.is_float(type)) {
              char format = 0;
              int width = 0;
              int precision = -1;
              bool zero_pad = false;
              bool left_align = false;
              bool center = false;
              char fill = ' ';
              bool custom_pad = false;
              const std::string& spec = part.format;
              if (!spec.empty()) {
                std::size_t pos = 0;
                if (spec.size() >= 2 &&
                    (spec[1] == '<' || spec[1] == '>' || spec[1] == '^')) {
                  fill = spec[0];
                  center = spec[1] == '^';
                  left_align = spec[1] == '<';
                  custom_pad = fill != ' ';
                  pos = 2;
                } else if (spec[0] == '<') {
                  left_align = true;
                  pos = 1;
                } else if (spec[0] == '>') {
                  pos = 1;
                } else if (spec[0] == '^') {
                  center = true;
                  pos = 1;
                }
                if (pos < spec.size() && spec[pos] == '0') {
                  zero_pad = true;
                  ++pos;
                }
                (void)parse_format_int(pos, spec, width, part.expression->span);
                if (pos < spec.size() && spec[pos] == '.') {
                  ++pos;
                  if (!parse_format_int(pos, spec, precision, part.expression->span)) {
                    error(part.expression->span, DiagId::SemaUnsupported,
                          "missing precision after '.'");
                  }
                }
                if (pos < spec.size() && pos + 1 == spec.size() &&
                    (spec[pos] == 'f' || spec[pos] == 'e' || spec[pos] == 'g')) {
                  format = spec[pos];
                } else if (pos != spec.size()) {
                  error(part.expression->span, DiagId::SemaUnsupported,
                        "unsupported f-string format specifier '" + spec + "'");
                }
              }
              if (format == 0) format = 'g';
              const bool padded = center || custom_pad || (zero_pad && left_align);
              const char pad_fill = (zero_pad && left_align) ? '0' : fill;
              const bool single = types_.unqualified(type) == types_.float_type();
              piece = call_string_helper(
                  single ? string_format_float32_ : string_format_float_,
                  part.expression->span,
                  {piece,
                   unit_.add_expr(types_.char_type(), part.expression->span,
                                  hir::HirCharLiteral{static_cast<std::uint8_t>(format)}),
                   unit_.add_expr(types_.int_type(), part.expression->span,
                                  hir::HirIntLiteral{static_cast<std::uint64_t>(precision)}),
                   unit_.add_expr(types_.isize_type(), part.expression->span,
                                  hir::HirIntLiteral{static_cast<std::uint64_t>(
                                      padded ? 0 : width)}),
                   unit_.add_expr(types_.bool_type(), part.expression->span,
                                  hir::HirBoolLiteral{zero_pad && !left_align}),
                   unit_.add_expr(types_.bool_type(), part.expression->span,
                                  hir::HirBoolLiteral{left_align})});
              if (padded) {
                piece = call_string_helper(
                    string_pad_, part.expression->span,
                    {piece,
                     unit_.add_expr(types_.isize_type(), part.expression->span,
                                    hir::HirIntLiteral{static_cast<std::uint64_t>(width)}),
                     unit_.add_expr(types_.char_type(), part.expression->span,
                                    hir::HirCharLiteral{static_cast<std::uint8_t>(pad_fill)}),
                     unit_.add_expr(types_.int_type(), part.expression->span,
                                    hir::HirIntLiteral{center ? 2u : (left_align ? 0u : 1u)})});
              }
            } else if (types_.is_bool(type)) {
              const HirExprId yes = build_string_literal("true", part.expression->span);
              const HirExprId no = build_string_literal("false", part.expression->span);
              piece = unit_.add_expr(string_type_, part.expression->span,
                                     hir::HirConditional{piece, yes, no});
              piece = pad_formatted(piece, part.format, part.expression->span);
            } else {
              piece = build_formattable_to_string(piece, type, part.expression->span);
              if (piece.valid() && !types_.is_error(unit_.expr(piece).type)) {
                if (unit_.expr(piece).type != string_type_ &&
                    !convert_to(piece, string_type_)) {
                  error(part.expression->span, DiagId::SemaTypeMismatch,
                        "IFormattable.to_string() must return String");
                  piece = make_error(expr.span);
                }
                if (!types_.is_error(unit_.expr(piece).type)) {
                  piece = pad_formatted(piece, part.format, part.expression->span);
                }
              }
            }
          }
          if (first) {
            result = piece;
            first = false;
          } else {
            const auto combined = build_static_binary(std::nullopt, result, std::nullopt,
                                                      piece, BinaryOp::Add, expr.span);
            if (combined.has_value()) {
              result = *combined;
            } else {
              error(expr.span, DiagId::SemaTypeMismatch,
                    "f-string parts cannot be concatenated");
              result = make_error(expr.span);
            }
          }
        }
        if (first) {
          result = build_string_literal("", expr.span);
        }
        return finish(result);
  }
  return make_error(expr.span);
}
}  // namespace muc
