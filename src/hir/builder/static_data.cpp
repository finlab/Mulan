// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      compile-time unit data: embed(...) and constant static-array evaluation
// not:       scalar manifest folding (comptime.cpp) or runtime unit objects (unit_init.cpp)
// pass:      sema → hir
// concept:   compile-time data constants

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/integer_ops.hpp"
#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

namespace {

void append_little_endian(std::vector<std::uint8_t>& out, std::uint64_t value,
                          std::size_t width) {
  for (std::size_t i = 0; i < width; ++i) {
    out.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFF));
  }
}

bool scalar_static_type(const TypeTable& types, TypeId type) {
  const TypeId base = types.unqualified(type);
  return types.is_integer(base) || types.is_float(base) || types.is_bool(base) ||
         types.is_enum(base);
}

}  // namespace

bool HirBuilder::is_embed_call(const ast::CallExpr& call) const {
  if (call.callee == nullptr || call.callee->kind != ast::NodeKind::Identifier) {
    return false;
  }
  const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
  return interner_.view(callee.name) == "embed";
}

std::optional<std::string> HirBuilder::embed_path_arg(const ast::CallExpr& call, Span span) {
  if (!call.arg_names.empty()) {
    for (InternedString name : call.arg_names) {
      if (name.valid()) {
        error(span, DiagId::SemaInvalidOperand, "'embed' takes no named arguments");
        return std::nullopt;
      }
    }
  }
  if (call.args.size() != 1 || call.args[0] == nullptr) {
    error(span, DiagId::SemaArgumentCount, "'embed' expects one path argument");
    return std::nullopt;
  }
  const ast::Expr* argument = call.args[0];
  while (argument->kind == ast::NodeKind::Paren) {
    argument = static_cast<const ast::ParenExpr&>(*argument).inner;
  }
  if (argument->kind != ast::NodeKind::StringLiteral) {
    error(argument->span, DiagId::SemaInvalidOperand,
          "'embed' requires a string literal path");
    return std::nullopt;
  }
  const auto& literal = static_cast<const ast::StringLiteral&>(*argument);
  if (literal.prefix != StringPrefix::None && literal.prefix != StringPrefix::Raw) {
    error(argument->span, DiagId::SemaInvalidOperand,
          "'embed' requires a plain or raw string literal path");
    return std::nullopt;
  }
  std::string source(literal.text);
  const std::size_t quote = source.find('"');
  if (quote == std::string::npos) {
    error(argument->span, DiagId::SemaInvalidOperand, "malformed embed path literal");
    return std::nullopt;
  }
  std::size_t open = quote + 1;
  std::size_t close = 1;
  if (source.compare(quote, 3, "\"\"\"") == 0) {
    open = quote + 3;
    close = 3;
  }
  if (source.size() < open + close) {
    error(argument->span, DiagId::SemaInvalidOperand, "malformed embed path literal");
    return std::nullopt;
  }
  std::string path =
      source.substr(open, source.size() - open - close);
  if (literal.prefix == StringPrefix::None) {
    std::string decoded;
    for (std::size_t i = 0; i < path.size(); ++i) {
      if (path[i] != '\\') {
        decoded.push_back(path[i]);
        continue;
      }
      if (i + 1 >= path.size()) {
        error(argument->span, DiagId::SemaInvalidOperand,
              "unterminated escape in embed path literal");
        return std::nullopt;
      }
      const char escaped = path[++i];
      if (escaped == '\\' || escaped == '"') {
        decoded.push_back(escaped);
      } else {
        error(argument->span, DiagId::SemaInvalidOperand,
              "only '\\\\' and '\\\"' escapes are allowed in an embed path; "
              "use '/' separators or a raw string literal");
        return std::nullopt;
      }
    }
    path = std::move(decoded);
  }
  if (path.empty()) {
    error(argument->span, DiagId::SemaInvalidOperand, "embed path cannot be empty");
    return std::nullopt;
  }
  return path;
}

std::optional<std::vector<std::uint8_t>> HirBuilder::read_embed_bytes(
    const ast::CallExpr& call, std::size_t& length) {
  const auto path = embed_path_arg(call, call.span);
  if (!path.has_value()) return std::nullopt;
  const std::string source_path = sources_.file(call.span.file).path;
  std::filesystem::path full(*path);
  if (full.is_relative()) {
    full = std::filesystem::path(source_path).parent_path() / full;
  }
  std::ifstream input(full, std::ios::binary);
  if (!input.is_open()) {
    error(call.span, DiagId::SemaInvalidOperand,
          "cannot open embedded file '" + *path + "' (resolved to '" +
              full.generic_string() + "')");
    return std::nullopt;
  }
  input.seekg(0, std::ios::end);
  const std::streamoff end = input.tellg();
  if (end < 0) {
    error(call.span, DiagId::SemaInvalidOperand,
          "cannot determine the size of embedded file '" + *path + "'");
    return std::nullopt;
  }
  const std::uint64_t size = static_cast<std::uint64_t>(end);
  if (size == 0) {
    error(call.span, DiagId::SemaInvalidOperand,
          "embedded file '" + *path + "' is empty; zero-length static arrays are invalid");
    return std::nullopt;
  }
  if (size > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()) ||
      size > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
    error(call.span, DiagId::SemaInvalidOperand,
          "embedded file '" + *path + "' is too large");
    return std::nullopt;
  }
  input.seekg(0, std::ios::beg);
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
  input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
  if (!input || static_cast<std::uint64_t>(input.gcount()) != size) {
    error(call.span, DiagId::SemaInvalidOperand,
          "failed to read embedded file '" + *path + "'");
    return std::nullopt;
  }
  length = static_cast<std::size_t>(size);
  return bytes;
}

bool HirBuilder::is_static_data_expr(const ast::Expr& expr) {
  switch (expr.kind) {
    case ast::NodeKind::IntLiteral:
    case ast::NodeKind::FloatLiteral:
    case ast::NodeKind::BoolLiteral:
    case ast::NodeKind::CharLiteral:
    case ast::NodeKind::NullLiteral:
    case ast::NodeKind::SizeofType:
    case ast::NodeKind::SizeofExpr:
    case ast::NodeKind::Offsetof: return true;
    case ast::NodeKind::Paren:
      return is_static_data_expr(*static_cast<const ast::ParenExpr&>(expr).inner);
    case ast::NodeKind::Unary: {
      const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
      if (unary.op != UnaryOp::Negate && unary.op != UnaryOp::Positive &&
          unary.op != UnaryOp::BitNot && unary.op != UnaryOp::LogicalNot) {
        return false;
      }
      return unary.operand != nullptr && is_static_data_expr(*unary.operand);
    }
    case ast::NodeKind::Binary: {
      const auto& binary = static_cast<const ast::BinaryExpr&>(expr);
      return binary.lhs != nullptr && binary.rhs != nullptr &&
             is_static_data_expr(*binary.lhs) && is_static_data_expr(*binary.rhs);
    }
    case ast::NodeKind::Cast: {
      const auto& cast = static_cast<const ast::CastExpr&>(expr);
      return cast.value != nullptr && is_static_data_expr(*cast.value);
    }
    case ast::NodeKind::Identifier: {
      const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
      if (find_local(identifier.name)) return false;
      if (value_bindings_.contains(identifier.name)) return true;
      if (active_enum_scopes_.empty()) {
        // Fall through to manifest lookup below; active enum scopes are only present
        // while lowering a type body.
      }
      if (find_manifest(identifier.name, expr.span, false).has_value()) return true;
      return false;
    }
    case ast::NodeKind::Field: {
      const auto& field = static_cast<const ast::FieldExpr&>(expr);
      if (field.base != nullptr && field.base->kind == ast::NodeKind::Identifier) {
        const auto& base = static_cast<const ast::IdentifierExpr&>(*field.base);
        const auto type = peek_type(interner_.view(base.name));
        if (type.has_value() && types_.is_enum(*type)) return true;
      }
      return split_qualified_name(field, field.span, false).has_value();
    }
    case ast::NodeKind::Call: {
      const auto& call = static_cast<const ast::CallExpr&>(expr);
      return is_embed_call(call);
    }
    case ast::NodeKind::ArrayLiteral: {
      const auto& literal = static_cast<const ast::ArrayLiteralExpr&>(expr);
      if (!literal.bracketed) return false;
      for (const ast::Expr* element : literal.elements) {
        if (element == nullptr) continue;
        if (!is_static_data_expr(*element)) return false;
      }
      return true;
    }
    case ast::NodeKind::RangePatternExpr: {
      const auto& range = static_cast<const ast::RangePatternExpr&>(expr);
      return range.begin != nullptr && range.end != nullptr &&
             is_static_data_expr(*range.begin) && is_static_data_expr(*range.end);
    }
    default: return false;
  }
}

std::optional<std::vector<std::uint8_t>> HirBuilder::eval_static_data(
    const ast::Expr& expr, TypeId type) {
  const TypeId base = types_.unqualified(type);
  const ast::Expr* value_expr = &expr;
  while (value_expr->kind == ast::NodeKind::Paren) {
    value_expr = static_cast<const ast::ParenExpr&>(*value_expr).inner;
  }
  if (types_.kind(base) == TypeKind::Array) {
    const TypeInfo& array = types_.info(base);
    const TypeId element_type = types_.unqualified(array.element);
    const std::uint64_t element_size = (types_.info(element_type).bits + 7) / 8;
    if (element_size == 0) return std::nullopt;
    std::vector<std::uint8_t> out;
    if (value_expr->kind == ast::NodeKind::Call &&
        is_embed_call(static_cast<const ast::CallExpr&>(*value_expr))) {
      if (element_type != types_.byte_type()) {
        error(value_expr->span, DiagId::SemaTypeMismatch,
              "'embed' produces bytes; use a 'byte[N]' array type");
        return std::nullopt;
      }
      std::size_t length = 0;
      auto bytes = read_embed_bytes(static_cast<const ast::CallExpr&>(*value_expr), length);
      if (!bytes.has_value()) return std::nullopt;
      if (static_cast<std::uint64_t>(length) != array.length) {
        error(value_expr->span, DiagId::SemaTypeMismatch,
              "embedded file has " + std::to_string(length) + " byte(s) but the array type has " +
                  std::to_string(array.length));
        return std::nullopt;
      }
      return bytes;
    }
    if (value_expr->kind != ast::NodeKind::ArrayLiteral) return std::nullopt;
    const auto& literal = static_cast<const ast::ArrayLiteralExpr&>(*value_expr);
    if (!literal.bracketed) return std::nullopt;
    std::uint64_t produced = 0;
    for (const ast::Expr* element : literal.elements) {
      if (element == nullptr) continue;
      if (element->kind == ast::NodeKind::RangePatternExpr) {
        const auto& range = static_cast<const ast::RangePatternExpr&>(*element);
        const auto first = eval_manifest(*range.begin);
        const auto last = eval_manifest(*range.end);
        if (!first.has_value() || !last.has_value() ||
            first->kind != ManifestConstant::Kind::Integer ||
            last->kind != ManifestConstant::Kind::Integer) {
          error(element->span, DiagId::SemaTypeMismatch,
                "range fill requires integer compile-time constants");
          return std::nullopt;
        }
        const std::int64_t begin = first->integer;
        const std::int64_t end = last->integer;
        std::uint64_t count = 0;
        bool count_overflow = false;
        if (begin <= end) {
          const std::uint64_t distance =
              static_cast<std::uint64_t>(end) - static_cast<std::uint64_t>(begin);
          if (range.inclusive && distance == std::numeric_limits<std::uint64_t>::max()) {
            count_overflow = true;
          } else {
            count = range.inclusive ? distance + 1 : distance;
          }
        }
        if (count_overflow || count > array.length ||
            produced > array.length - count) {
          error(element->span, DiagId::SemaTypeMismatch,
                "range fill exceeds the array literal length");
          return std::nullopt;
        }
        std::int64_t current = begin;
        for (std::uint64_t i = 0; i < count; ++i) {
          if (!types_.is_integer(element_type) && !types_.is_float(element_type) &&
              !types_.is_enum(element_type)) {
            error(element->span, DiagId::SemaTypeMismatch,
                  "range fill requires a numeric or enum element type");
            return std::nullopt;
          }
          if (types_.is_float(element_type)) {
            const double number = static_cast<double>(current);
            if (types_.info(element_type).bits == 32) {
              const float f = static_cast<float>(number);
              std::uint32_t raw = 0;
              std::memcpy(&raw, &f, sizeof(raw));
              append_little_endian(out, raw, 4);
            } else {
              std::uint64_t bits = 0;
              std::memcpy(&bits, &number, sizeof(bits));
              append_little_endian(out, bits, 8);
            }
          } else {
            const TypeId check = types_.is_enum(element_type)
                                     ? types_.enum_underlying(element_type)
                                     : element_type;
            if (!types_.integer_value_fits(check, current)) {
              error(element->span, DiagId::SemaTypeMismatch,
                    "range fill value does not fit in element type");
              return std::nullopt;
            }
            const std::size_t width =
                static_cast<std::size_t>((types_.info(check).bits + 7) / 8);
            append_little_endian(out, static_cast<std::uint64_t>(current), width);
          }
          ++produced;
          if (i + 1 < count) ++current;
        }
        continue;
      }
      if (produced >= array.length) {
        error(element->span, DiagId::SemaTypeMismatch,
              "array literal has too many elements for its static array type");
        return std::nullopt;
      }
      ++produced;
      if (types_.kind(element_type) == TypeKind::Array) {
        auto nested = eval_static_data(*element, element_type);
        if (!nested.has_value()) return std::nullopt;
        out.insert(out.end(), nested->begin(), nested->end());
        continue;
      }
      manifest_error_reported_ = false;
      auto evaluated = eval_manifest(*element);
      if (!evaluated.has_value()) {
        if (!manifest_error_reported_) {
          error(element->span, DiagId::SemaNotConstant,
                "static array initializer element must be a compile-time constant");
        }
        return std::nullopt;
      }
      const ManifestConstant* constant = &*evaluated;
      if (types_.is_bool(element_type)) {
        if (constant->kind != ManifestConstant::Kind::Bool) {
          error(element->span, DiagId::SemaTypeMismatch,
                "cannot initialize a bool array element from a non-bool constant");
          return std::nullopt;
        }
        out.push_back(constant->integer != 0 ? 1 : 0);
      } else if (types_.is_float(element_type)) {
        double number = 0.0;
        if (constant->kind == ManifestConstant::Kind::Float) {
          number = constant->floating;
        } else if (constant->kind == ManifestConstant::Kind::Integer) {
          number = static_cast<double>(constant->integer);
        } else {
          error(element->span, DiagId::SemaTypeMismatch,
                "cannot initialize a float array element from a non-numeric constant");
          return std::nullopt;
        }
        if (types_.info(element_type).bits == 32) {
          const float f = static_cast<float>(number);
          std::uint32_t raw = 0;
          std::memcpy(&raw, &f, sizeof(raw));
          append_little_endian(out, raw, 4);
        } else {
          std::uint64_t raw = 0;
          std::memcpy(&raw, &number, sizeof(raw));
          append_little_endian(out, raw, 8);
        }
      } else if (types_.is_integer(element_type) || types_.is_enum(element_type)) {
        if (constant->kind != ManifestConstant::Kind::Integer) {
          error(element->span, DiagId::SemaTypeMismatch,
                "cannot initialize an integer array element from a non-integer constant");
          return std::nullopt;
        }
        const TypeId check = types_.is_enum(element_type)
                                 ? types_.enum_underlying(element_type)
                                 : element_type;
        if (!types_.integer_value_fits(check, constant->integer)) {
          error(element->span, DiagId::SemaLiteralRange,
                "constant array element is out of range for its element type");
          return std::nullopt;
        }
        const std::size_t width =
            static_cast<std::size_t>((types_.info(check).bits + 7) / 8);
        append_little_endian(out, static_cast<std::uint64_t>(constant->integer), width);
      } else {
        error(element->span, DiagId::SemaUnsupported,
              "static array element type is not supported for compile-time data");
        return std::nullopt;
      }
    }
    while (produced < array.length) {
      if (types_.kind(element_type) == TypeKind::Array) {
        std::vector<std::uint8_t> nested(element_size, 0);
        out.insert(out.end(), nested.begin(), nested.end());
      } else {
        for (std::size_t i = 0; i < element_size; ++i) out.push_back(0);
      }
      ++produced;
    }
    return out;
  }
  if (!scalar_static_type(types_, base)) return std::nullopt;
  manifest_error_reported_ = false;
  auto evaluated = eval_manifest(*value_expr);
  if (!evaluated.has_value()) {
    if (!manifest_error_reported_) {
      error(value_expr->span, DiagId::SemaNotConstant,
            "initializer must be a compile-time constant");
    }
    return std::nullopt;
  }
  std::vector<std::uint8_t> out;
  if (types_.is_bool(base)) {
    if (evaluated->kind != ManifestConstant::Kind::Bool) {
      error(value_expr->span, DiagId::SemaTypeMismatch,
            "constant initializer type does not match its declared type");
      return std::nullopt;
    }
    out.push_back(evaluated->integer != 0 ? 1 : 0);
    return out;
  }
  if (types_.is_float(base)) {
    double number = 0.0;
    if (evaluated->kind == ManifestConstant::Kind::Float) {
      number = evaluated->floating;
    } else if (evaluated->kind == ManifestConstant::Kind::Integer) {
      number = static_cast<double>(evaluated->integer);
    } else {
      error(value_expr->span, DiagId::SemaTypeMismatch,
            "cannot initialize a float from a non-numeric constant");
      return std::nullopt;
    }
    if (types_.info(base).bits == 32) {
      const float f = static_cast<float>(number);
      std::uint32_t raw = 0;
      std::memcpy(&raw, &f, sizeof(raw));
      append_little_endian(out, raw, 4);
    } else {
      std::uint64_t raw = 0;
      std::memcpy(&raw, &number, sizeof(raw));
      append_little_endian(out, raw, 8);
    }
    return out;
  }
  if (evaluated->kind != ManifestConstant::Kind::Integer) {
    error(value_expr->span, DiagId::SemaTypeMismatch,
          "constant initializer type does not match its declared type");
    return std::nullopt;
  }
  const TypeId check = types_.is_enum(base) ? types_.enum_underlying(base) : base;
  if (!types_.integer_value_fits(check, evaluated->integer)) {
    error(value_expr->span, DiagId::SemaNotConstant,
          "integer constant is out of range for its declared type");
    return std::nullopt;
  }
  const std::size_t width =
      static_cast<std::size_t>((types_.info(check).bits + 7) / 8);
  append_little_endian(out, static_cast<std::uint64_t>(evaluated->integer), width);
  return out;
}

std::optional<HirBuilder::StaticDataInit> HirBuilder::infer_static_data(
    const ast::Expr& expr) {
  const ast::Expr* value_expr = &expr;
  while (value_expr->kind == ast::NodeKind::Paren) {
    value_expr = static_cast<const ast::ParenExpr&>(*value_expr).inner;
  }
  if (value_expr->kind == ast::NodeKind::Call &&
      is_embed_call(static_cast<const ast::CallExpr&>(*value_expr))) {
    std::size_t length = 0;
    auto bytes = read_embed_bytes(static_cast<const ast::CallExpr&>(*value_expr), length);
    if (!bytes.has_value()) return std::nullopt;
    StaticDataInit result;
    result.type = types_.array_of(types_.byte_type(), static_cast<std::uint64_t>(length));
    result.bytes = std::move(*bytes);
    return result;
  }
  if (value_expr->kind == ast::NodeKind::ArrayLiteral) {
    const auto& literal = static_cast<const ast::ArrayLiteralExpr&>(*value_expr);
    if (!literal.bracketed) return std::nullopt;
    std::function<std::optional<TypeId>(const ast::Expr&)> infer_element;
    infer_element = [&](const ast::Expr& element) -> std::optional<TypeId> {
      const ast::Expr* current = &element;
      while (current->kind == ast::NodeKind::Paren) {
        current = static_cast<const ast::ParenExpr&>(*current).inner;
      }
      if (current->kind == ast::NodeKind::ArrayLiteral) {
        const auto& nested = static_cast<const ast::ArrayLiteralExpr&>(*current);
        if (!nested.bracketed || nested.elements.empty()) return std::nullopt;
        std::optional<TypeId> inner;
        std::uint64_t nested_count = 0;
        for (const ast::Expr* item : nested.elements) {
          if (item == nullptr) continue;
          if (item->kind == ast::NodeKind::RangePatternExpr) {
            const auto& range = static_cast<const ast::RangePatternExpr&>(*item);
            const auto first = eval_manifest(*range.begin);
            const auto last = eval_manifest(*range.end);
            if (!first.has_value() || !last.has_value() ||
                first->kind != ManifestConstant::Kind::Integer ||
                last->kind != ManifestConstant::Kind::Integer) {
              return std::nullopt;
            }
            const std::int64_t low = std::min(first->integer, last->integer);
            const std::int64_t high = std::max(first->integer, last->integer);
            const TypeId range_type =
                low >= std::numeric_limits<std::int32_t>::min() &&
                        high <= std::numeric_limits<std::int32_t>::max()
                    ? types_.int_type()
                    : types_.long_type();
            if (!inner.has_value()) {
              inner = range_type;
            } else if (*inner != range_type) {
              if (types_.const_compatible(*inner, range_type)) {
                inner = types_.unqualified(*inner);
              } else if (types_.is_numeric(*inner) && types_.is_numeric(range_type)) {
                const TypeId join = types_.common_numeric_type(*inner, range_type);
                if (!join.valid()) return std::nullopt;
                inner = join;
              } else {
                return std::nullopt;
              }
            }
            if (first->integer <= last->integer) {
              const std::uint64_t distance =
                  static_cast<std::uint64_t>(last->integer) -
                  static_cast<std::uint64_t>(first->integer);
              nested_count += range.inclusive ? distance + 1 : distance;
            }
            continue;
          }
          auto item_type = infer_element(*item);
          if (!item_type.has_value()) return std::nullopt;
          if (!inner.has_value()) {
            inner = *item_type;
          } else if (*inner != *item_type) {
            if (types_.const_compatible(*inner, *item_type)) {
              inner = types_.unqualified(*inner);
            } else if (types_.is_numeric(*inner) && types_.is_numeric(*item_type)) {
              const TypeId join = types_.common_numeric_type(*inner, *item_type);
              if (!join.valid()) return std::nullopt;
              inner = join;
            } else {
              return std::nullopt;
            }
          }
          ++nested_count;
        }
        if (!inner.has_value() || nested_count > kMaxExpandedArrayElements) return std::nullopt;
        return types_.array_of(*inner, nested_count);
      }
      if (current->kind == ast::NodeKind::RangePatternExpr) return std::nullopt;
      auto type = guess_expr_type(*current);
      if (type.has_value()) return type;
      if (current->kind == ast::NodeKind::Identifier) {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(*current);
        const auto constant = find_manifest(identifier.name, current->span, false);
        if (constant.has_value() && types_.valid(constant->type)) return constant->type;
      }
      return std::nullopt;
    };
    std::optional<TypeId> element_type;
    for (const ast::Expr* element : literal.elements) {
      if (element == nullptr) continue;
      if (element->kind == ast::NodeKind::RangePatternExpr) {
        const auto& range = static_cast<const ast::RangePatternExpr&>(*element);
        const auto first = eval_manifest(*range.begin);
        const auto last = eval_manifest(*range.end);
        if (!first.has_value() || !last.has_value() ||
            first->kind != ManifestConstant::Kind::Integer ||
            last->kind != ManifestConstant::Kind::Integer) {
          return std::nullopt;
        }
        const std::int64_t low = std::min(first->integer, last->integer);
        const std::int64_t high = std::max(first->integer, last->integer);
        const TypeId range_type =
            low >= std::numeric_limits<std::int32_t>::min() &&
                    high <= std::numeric_limits<std::int32_t>::max()
                ? types_.int_type()
                : types_.long_type();
        if (!element_type.has_value()) {
          element_type = range_type;
        } else if (*element_type != range_type) {
          if (types_.const_compatible(*element_type, range_type)) {
            element_type = types_.unqualified(*element_type);
          } else if (types_.is_numeric(*element_type) && types_.is_numeric(range_type)) {
            const TypeId join = types_.common_numeric_type(*element_type, range_type);
            if (!join.valid()) return std::nullopt;
            element_type = join;
          } else {
            return std::nullopt;
          }
        }
        continue;
      }
      auto type = infer_element(*element);
      if (!type.has_value()) return std::nullopt;
      if (!element_type.has_value()) {
        element_type = *type;
      } else if (*element_type != *type) {
        if (types_.const_compatible(*element_type, *type)) {
          element_type = types_.unqualified(*element_type);
        } else if (types_.is_numeric(*element_type) && types_.is_numeric(*type)) {
          const TypeId join = types_.common_numeric_type(*element_type, *type);
          if (!join.valid()) return std::nullopt;
          element_type = join;
        } else {
          return std::nullopt;
        }
      }
    }
    if (!element_type.has_value()) return std::nullopt;
    StaticDataInit result;
    std::uint64_t count = 0;
    for (const ast::Expr* element : literal.elements) {
      if (element == nullptr) continue;
      if (element->kind == ast::NodeKind::RangePatternExpr) {
        const auto& range = static_cast<const ast::RangePatternExpr&>(*element);
        const auto first = eval_manifest(*range.begin);
        const auto last = eval_manifest(*range.end);
        if (!first.has_value() || !last.has_value()) return std::nullopt;
        if (first->integer <= last->integer) {
          const std::uint64_t distance =
              static_cast<std::uint64_t>(last->integer) -
              static_cast<std::uint64_t>(first->integer);
          count += range.inclusive ? distance + 1 : distance;
        }
      } else {
        ++count;
      }
    }
    if (count > kMaxExpandedArrayElements) {
      error(literal.span, DiagId::SemaTypeMismatch, "array literal is too large");
      return std::nullopt;
    }
    result.type = types_.array_of(*element_type, count);
    auto bytes = eval_static_data(*value_expr, result.type);
    if (!bytes.has_value()) return std::nullopt;
    result.bytes = std::move(*bytes);
    return result;
  }
  return std::nullopt;
}

HirExprId HirBuilder::build_embed_call(const ast::CallExpr& call, TypeId expected,
                                       Span span) {
  std::size_t length = 0;
  auto bytes = read_embed_bytes(call, length);
  if (!bytes.has_value()) return make_error(span);
  const TypeId array_type =
      types_.array_of(types_.byte_type(), static_cast<std::uint64_t>(length));
  const TypeId const_array = types_.const_type(array_type);
  if (types_.valid(expected) && !types_.is_error(expected)) {
    const TypeId expected_base = types_.unqualified(expected);
    if (types_.kind(expected_base) != TypeKind::Array ||
        types_.unqualified(types_.info(expected_base).element) != types_.byte_type() ||
        types_.info(expected_base).length != static_cast<std::uint64_t>(length)) {
      error(span, DiagId::SemaTypeMismatch,
            "embed(...) produces 'byte[" + std::to_string(length) +
                "]'; it does not match the expected type");
      return make_error(span);
    }
  }
  const InternedString symbol = interner_.intern(
      "__mug_embed_" + std::to_string(current_unit_) + "_" +
      std::to_string(match_counter_++));
  hir::DefinedGlobal global;
  global.name = symbol;
  global.type = array_type;
  global.initializer.kind = hir::GlobalInitializer::Kind::Bytes;
  global.initializer.bytes = std::move(*bytes);
  global.is_const = true;
  unit_.defined_globals.push_back(std::move(global));
  const HirExprId address = unit_.add_expr(
      types_.pointer_to(const_array), span,
      hir::HirGlobalAddress{symbol, const_array});
  if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
  const LocalId temp = add_local(
      interner_.intern("$embed" + std::to_string(match_counter_++)),
      types_.pointer_to(const_array), false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{temp, address}));
  hir::HirProjection deref;
  deref.kind = hir::HirProjection::Kind::Deref;
  return unit_.add_expr(const_array, span,
                        hir::HirPlaceRead{hir::HirPlace{temp, {deref}}});
}

}  // namespace muc
