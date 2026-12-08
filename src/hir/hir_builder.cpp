// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      HirBuilder implementation
// not:       see hir/hir_builder.hpp
// pass:      sema → hir
// concept:   HIR building

#include "hir/hir_builder.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cmath>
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
namespace {

bool param_is_const(ast::ParamMode mode) {
  return mode == ast::ParamMode::Const || mode == ast::ParamMode::ConstRef;
}

// Returns the `move` expression at the root of `expr` (through parentheses), or null.
const ast::Expr* unwrap_move_expr(const ast::Expr* expr) {
  while (expr != nullptr && expr->kind == ast::NodeKind::Paren) {
    expr = static_cast<const ast::ParenExpr*>(expr)->inner;
  }
  if (expr != nullptr && expr->kind == ast::NodeKind::Unary &&
      static_cast<const ast::UnaryExpr*>(expr)->op == ast::UnaryOp::Move) {
    return expr;
  }
  return nullptr;
}

// Counts nested generic type expansions so a non-terminating expansion (`Deep<Box<T>>`)
// reports a diagnostic instead of overflowing the C++ stack (S10.5.R03.4).
class InstantiationDepthGuard {
 public:
  explicit InstantiationDepthGuard(std::size_t& depth) : depth_(depth) { ++depth_; }
  ~InstantiationDepthGuard() { --depth_; }
  InstantiationDepthGuard(const InstantiationDepthGuard&) = delete;
  InstantiationDepthGuard& operator=(const InstantiationDepthGuard&) = delete;

 private:
  std::size_t& depth_;
};

const char* binary_symbol(BinaryOp op) {
  switch (op) {
    case BinaryOp::Add: return "+";
    case BinaryOp::Subtract: return "-";
    case BinaryOp::Multiply: return "*";
    case BinaryOp::Divide: return "/";
    case BinaryOp::Remainder: return "%";
    case BinaryOp::BitAnd: return "&";
    case BinaryOp::BitOr: return "|";
    case BinaryOp::BitXor: return "^";
    case BinaryOp::ShiftLeft: return "<<";
    case BinaryOp::ShiftRight: return ">>";
    case BinaryOp::Equal: return "==";
    case BinaryOp::NotEqual: return "!=";
    case BinaryOp::Less: return "<";
    case BinaryOp::LessEqual: return "<=";
    case BinaryOp::Greater: return ">";
    case BinaryOp::GreaterEqual: return ">=";
    case BinaryOp::LogicalOr:
    case BinaryOp::LogicalAnd: return nullptr;
  }
  return nullptr;
}

const char* assign_symbol(ast::AssignOp op) {
  switch (op) {
    case ast::AssignOp::Add: return "+=";
    case ast::AssignOp::Subtract: return "-=";
    case ast::AssignOp::Multiply: return "*=";
    case ast::AssignOp::Divide: return "/=";
    case ast::AssignOp::Remainder: return "%=";
    case ast::AssignOp::ShiftLeft: return "<<=";
    case ast::AssignOp::ShiftRight: return ">>=";
    case ast::AssignOp::BitAnd: return "&=";
    case ast::AssignOp::BitOr: return "|=";
    case ast::AssignOp::BitXor: return "^=";
    case ast::AssignOp::Assign: return nullptr;
  }
  return nullptr;
}

std::optional<BinaryOp> assign_binary(ast::AssignOp op) {
  switch (op) {
    case ast::AssignOp::Add: return BinaryOp::Add;
    case ast::AssignOp::Subtract: return BinaryOp::Subtract;
    case ast::AssignOp::Multiply: return BinaryOp::Multiply;
    case ast::AssignOp::Divide: return BinaryOp::Divide;
    case ast::AssignOp::Remainder: return BinaryOp::Remainder;
    case ast::AssignOp::ShiftLeft: return BinaryOp::ShiftLeft;
    case ast::AssignOp::ShiftRight: return BinaryOp::ShiftRight;
    case ast::AssignOp::BitAnd: return BinaryOp::BitAnd;
    case ast::AssignOp::BitOr: return BinaryOp::BitOr;
    case ast::AssignOp::BitXor: return BinaryOp::BitXor;
    case ast::AssignOp::Assign: return std::nullopt;
  }
  return std::nullopt;
}

bool place_capable_expr(const ast::Expr& expr) {
  switch (expr.kind) {
    case ast::NodeKind::Identifier:
    case ast::NodeKind::This:
    case ast::NodeKind::Index:
    case ast::NodeKind::Field: return true;
    case ast::NodeKind::Paren:
      return place_capable_expr(*static_cast<const ast::ParenExpr&>(expr).inner);
    case ast::NodeKind::Unary:
      return static_cast<const ast::UnaryExpr&>(expr).op == UnaryOp::Deref;
    default: return false;
  }
}

bool same_place(const hir::HirPlace& left, const hir::HirPlace& right) {
  if (left.local != right.local) return false;
  if (left.projections.size() != right.projections.size()) return false;
  for (std::size_t i = 0; i < left.projections.size(); ++i) {
    const hir::HirProjection& a = left.projections[i];
    const hir::HirProjection& b = right.projections[i];
    if (a.kind != b.kind) return false;
    switch (a.kind) {
      case hir::HirProjection::Kind::Field:
        if (a.field != b.field) return false;
        break;
      case hir::HirProjection::Kind::VariantPayload:
        if (a.field != b.field || a.payload_index != b.payload_index) return false;
        break;
      case hir::HirProjection::Kind::Index:
      case hir::HirProjection::Kind::PtrIndex:
        if (a.index != b.index) return false;
        break;
      case hir::HirProjection::Kind::Deref:
      case hir::HirProjection::Kind::VariantTag: break;
    }
  }
  return true;
}

std::string operator_tag(std::string_view symbol) {
  if (symbol == "+") return "add";
  if (symbol == "-") return "sub";
  if (symbol == "*") return "mul";
  if (symbol == "/") return "div";
  if (symbol == "%") return "rem";
  if (symbol == "&") return "band";
  if (symbol == "|") return "bor";
  if (symbol == "^") return "bxor";
  if (symbol == "<<") return "shl";
  if (symbol == ">>") return "shr";
  if (symbol == "==") return "eq";
  if (symbol == "!=") return "ne";
  if (symbol == "<") return "lt";
  if (symbol == "<=") return "le";
  if (symbol == ">") return "gt";
  if (symbol == ">=") return "ge";
  if (symbol == "+=") return "add_assign";
  if (symbol == "-=") return "sub_assign";
  if (symbol == "*=") return "mul_assign";
  if (symbol == "/=") return "div_assign";
  if (symbol == "%=") return "rem_assign";
  if (symbol == "&=") return "band_assign";
  if (symbol == "|=") return "bor_assign";
  if (symbol == "^=") return "bxor_assign";
  if (symbol == "<<=") return "shl_assign";
  if (symbol == ">>=") return "shr_assign";
  if (symbol == "[]") return "index";
  if (symbol == "=") return "assign";
  return "op";
}

struct ConstValue {
  enum class Kind { Integer, Float, Bool, Null } kind = Kind::Integer;
  std::int64_t integer = 0;
  double floating = 0.0;
  int bits = 32;             // Integer only: effective width after promotion
  bool is_unsigned = false;  // Integer only
};

std::optional<ConstValue> eval_const_expression(
    const ast::Expr& expr,
    const std::function<std::optional<ConstValue>(InternedString)>& resolve = {},
    const std::function<void(const ast::Expr&, std::string_view)>& report = {},
    const std::function<std::optional<ConstValue>(const ast::CastExpr&, const ConstValue&)>&
        cast = {},
    const std::function<std::optional<ConstValue>(const ast::Expr&)>& sizeof_like = {}) {
  const auto promote = [](ConstValue value) {
    if (value.kind != ConstValue::Kind::Integer) return value;
    const int_ops::Promoted promoted =
        int_ops::promote(value.integer, value.bits, value.is_unsigned);
    value.integer = promoted.value;
    value.bits = promoted.bits;
    value.is_unsigned = promoted.is_unsigned;
    return value;
  };
  const auto integer = [](std::int64_t value, int bits, bool is_unsigned) {
    return ConstValue{ConstValue::Kind::Integer, value, 0.0, bits, is_unsigned};
  };
  const auto overflow = [&]() -> std::optional<ConstValue> {
    if (report) report(expr, "integer overflow in constant expression");
    return std::nullopt;
  };

  if (expr.kind == ast::NodeKind::Identifier && resolve) {
    return resolve(static_cast<const ast::IdentifierExpr&>(expr).name);
  }
  // sizeof/alignof/offsetof need the type table, which the free evaluator does not have; the
  // manifest evaluator supplies them so they can appear inside casts and arithmetic too.
  if ((expr.kind == ast::NodeKind::SizeofType || expr.kind == ast::NodeKind::SizeofExpr ||
       expr.kind == ast::NodeKind::Offsetof) &&
      sizeof_like) {
    return sizeof_like(expr);
  }
  if (expr.kind == ast::NodeKind::IntLiteral) {
    const auto& literal = static_cast<const ast::IntLiteral&>(expr);
    int bits = 32;
    bool is_unsigned = false;
    switch (literal.suffix) {
      case IntSuffix::U: is_unsigned = true; break;
      case IntSuffix::L: bits = 64; break;
      case IntSuffix::UL:
        bits = 64;
        is_unsigned = true;
        break;
      case IntSuffix::None:
        bits = literal.value <= 0x7FFFFFFFULL ? 32 : 64;
        break;
    }
    return integer(static_cast<std::int64_t>(literal.value), bits, is_unsigned);
  }
  if (expr.kind == ast::NodeKind::FloatLiteral) {
    const auto& literal = static_cast<const ast::FloatLiteral&>(expr);
    double value = literal.value;
    if (literal.is_float32) {
      value = static_cast<double>(static_cast<float>(value));
    }
    return ConstValue{ConstValue::Kind::Float, 0, value};
  }
  if (expr.kind == ast::NodeKind::BoolLiteral) {
    return ConstValue{ConstValue::Kind::Bool,
                      static_cast<const ast::BoolLiteral&>(expr).value ? 1 : 0, 0.0};
  }
  if (expr.kind == ast::NodeKind::CharLiteral) {
    // `char` is signed 8-bit; keep the literal's mathematical value.
    const auto value = static_cast<std::uint8_t>(
        static_cast<const ast::CharLiteral&>(expr).value);
    return integer(int_ops::wrap_integer(value, 8, false), 8, false);
  }
  if (expr.kind == ast::NodeKind::NullLiteral) {
    return ConstValue{ConstValue::Kind::Null, 0, 0.0};
  }
  if (expr.kind == ast::NodeKind::Cast) {
    if (!cast) return std::nullopt;
    const auto& cast_expr = static_cast<const ast::CastExpr&>(expr);
    const auto operand =
        eval_const_expression(*cast_expr.value, resolve, report, cast, sizeof_like);
    if (!operand) return std::nullopt;
    return cast(cast_expr, *operand);
  }
  if (expr.kind == ast::NodeKind::Unary) {
    const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
    const auto value =
        eval_const_expression(*unary.operand, resolve, report, cast, sizeof_like);
    if (!value) return std::nullopt;
    switch (unary.op) {
      case UnaryOp::Negate: {
        ConstValue operand = promote(*value);
        if (operand.kind == ConstValue::Kind::Float) {
          return ConstValue{ConstValue::Kind::Float, 0, -operand.floating};
        }
        if (operand.kind != ConstValue::Kind::Integer) return std::nullopt;
        if (operand.is_unsigned) {
          const auto raw = static_cast<std::uint64_t>(0) -
                           static_cast<std::uint64_t>(operand.integer);
          return integer(int_ops::wrap_integer(static_cast<std::int64_t>(raw), operand.bits,
                                               true),
                         operand.bits, true);
        }
        // S02.5.R07.5: a constant expression cannot overflow at its operand width.
        if (operand.integer == int_ops::min_value(operand.bits)) return overflow();
        return integer(-operand.integer, operand.bits, false);
      }
      case UnaryOp::Positive: return promote(*value);
      case UnaryOp::BitNot: {
        const ConstValue operand = promote(*value);
        if (operand.kind != ConstValue::Kind::Integer) return std::nullopt;
        return integer(int_ops::wrap_integer(~operand.integer, operand.bits,
                                             operand.is_unsigned),
                       operand.bits, operand.is_unsigned);
      }
      case UnaryOp::LogicalNot:
        return ConstValue{ConstValue::Kind::Bool, value->integer == 0 ? 1 : 0, 0.0};
      default: return std::nullopt;
    }
  }
  if (expr.kind == ast::NodeKind::Binary) {
    const auto& binary = static_cast<const ast::BinaryExpr&>(expr);
    const auto lhs_value =
        eval_const_expression(*binary.lhs, resolve, report, cast, sizeof_like);
    const auto rhs_value =
        eval_const_expression(*binary.rhs, resolve, report, cast, sizeof_like);
    if (!lhs_value || !rhs_value) return std::nullopt;
    const bool floating = lhs_value->kind == ConstValue::Kind::Float ||
                          rhs_value->kind == ConstValue::Kind::Float;
    const auto as_double = [](const ConstValue& value) {
      return value.kind == ConstValue::Kind::Float ? value.floating
                                                   : static_cast<double>(value.integer);
    };
    if (floating) {
      const double left = as_double(*lhs_value);
      const double right = as_double(*rhs_value);
      switch (binary.op) {
        case BinaryOp::Add: return ConstValue{ConstValue::Kind::Float, 0, left + right};
        case BinaryOp::Subtract: return ConstValue{ConstValue::Kind::Float, 0, left - right};
        case BinaryOp::Multiply: return ConstValue{ConstValue::Kind::Float, 0, left * right};
        case BinaryOp::Divide:
          if (right == 0.0) {
            if (report) report(expr, "division by zero in constant expression");
            return std::nullopt;
          }
          return ConstValue{ConstValue::Kind::Float, 0, left / right};
        case BinaryOp::Remainder:
          if (right == 0.0) {
            if (report) report(expr, "remainder by zero in constant expression");
            return std::nullopt;
          }
          return ConstValue{ConstValue::Kind::Float, 0,
                            std::fmod(left, right)};
        case BinaryOp::Less: return ConstValue{ConstValue::Kind::Bool, left < right ? 1 : 0, 0.0};
        case BinaryOp::LessEqual:
          return ConstValue{ConstValue::Kind::Bool, left <= right ? 1 : 0, 0.0};
        case BinaryOp::Greater:
          return ConstValue{ConstValue::Kind::Bool, left > right ? 1 : 0, 0.0};
        case BinaryOp::GreaterEqual:
          return ConstValue{ConstValue::Kind::Bool, left >= right ? 1 : 0, 0.0};
        case BinaryOp::Equal: return ConstValue{ConstValue::Kind::Bool, left == right ? 1 : 0, 0.0};
        case BinaryOp::NotEqual:
          return ConstValue{ConstValue::Kind::Bool, left != right ? 1 : 0, 0.0};
        default: return std::nullopt;
      }
    }
    ConstValue lhs = promote(*lhs_value);
    ConstValue rhs = promote(*rhs_value);
    if (lhs.kind == ConstValue::Kind::Bool || rhs.kind == ConstValue::Kind::Bool) {
      if (lhs.kind != rhs.kind) return std::nullopt;
      switch (binary.op) {
        case BinaryOp::Equal:
          return ConstValue{ConstValue::Kind::Bool, lhs.integer == rhs.integer ? 1 : 0, 0.0};
        case BinaryOp::NotEqual:
          return ConstValue{ConstValue::Kind::Bool, lhs.integer != rhs.integer ? 1 : 0, 0.0};
        default: return std::nullopt;
      }
    }
    if (lhs.kind != ConstValue::Kind::Integer || rhs.kind != ConstValue::Kind::Integer) {
      return std::nullopt;
    }
    const int bits = std::max(lhs.bits, rhs.bits);
    const bool is_unsigned =
        int_ops::common_unsigned(lhs.is_unsigned, lhs.bits, rhs.is_unsigned, rhs.bits);
    const std::uint64_t left = int_ops::as_unsigned_bits(lhs.integer, bits);
    const std::uint64_t right = int_ops::as_unsigned_bits(rhs.integer, bits);
    switch (binary.op) {
      case BinaryOp::Add:
      case BinaryOp::Subtract:
      case BinaryOp::Multiply: {
        if (is_unsigned) {
          std::uint64_t raw = 0;
          if (binary.op == BinaryOp::Add) raw = left + right;
          if (binary.op == BinaryOp::Subtract) raw = left - right;
          if (binary.op == BinaryOp::Multiply) raw = left * right;
          return integer(int_ops::wrap_integer(static_cast<std::int64_t>(raw), bits, true),
                         bits, true);
        }
        std::int64_t result = 0;
        bool bad = false;
        if (binary.op == BinaryOp::Add) {
          bad = __builtin_add_overflow(lhs.integer, rhs.integer, &result);
        } else if (binary.op == BinaryOp::Subtract) {
          bad = __builtin_sub_overflow(lhs.integer, rhs.integer, &result);
        } else {
          bad = __builtin_mul_overflow(lhs.integer, rhs.integer, &result);
        }
        if (bad || !int_ops::fits_signed(result, bits)) return overflow();
        return integer(result, bits, false);
      }
      case BinaryOp::Divide:
      case BinaryOp::Remainder: {
        if (right == 0) {
          if (report) report(expr, "division by zero in constant expression");
          return std::nullopt;
        }
        if (is_unsigned) {
          const std::uint64_t raw = binary.op == BinaryOp::Divide ? left / right : left % right;
          return integer(int_ops::wrap_integer(static_cast<std::int64_t>(raw), bits, true),
                         bits, true);
        }
        if (lhs.integer == int_ops::min_value(bits) && rhs.integer == -1) return overflow();
        return integer(binary.op == BinaryOp::Divide ? lhs.integer / rhs.integer
                                                     : lhs.integer % rhs.integer,
                       bits, false);
      }
      case BinaryOp::ShiftLeft: {
        const std::int64_t count = rhs.integer;
        if (count < 0 || count >= lhs.bits) {
          if (report) report(expr, "shift count out of range in constant expression");
          return std::nullopt;
        }
        if (lhs.is_unsigned) {
          const std::uint64_t raw = static_cast<std::uint64_t>(lhs.integer)
                                    << static_cast<unsigned>(count);
          return integer(int_ops::wrap_integer(static_cast<std::int64_t>(raw), lhs.bits, true),
                         lhs.bits, true);
        }
        if (lhs.integer < 0) return overflow();
        const std::uint64_t raw = static_cast<std::uint64_t>(lhs.integer)
                                  << static_cast<unsigned>(count);
        if (raw > static_cast<std::uint64_t>(int_ops::max_value(lhs.bits))) return overflow();
        return integer(static_cast<std::int64_t>(raw), lhs.bits, false);
      }
      case BinaryOp::ShiftRight: {
        const std::int64_t count = rhs.integer;
        if (count < 0 || count >= lhs.bits) {
          if (report) report(expr, "shift count out of range in constant expression");
          return std::nullopt;
        }
        if (lhs.is_unsigned) {
          const std::uint64_t raw = static_cast<std::uint64_t>(lhs.integer) >>
                                    static_cast<unsigned>(count);
          return integer(int_ops::wrap_integer(static_cast<std::int64_t>(raw), lhs.bits, true),
                         lhs.bits, true);
        }
        return integer(lhs.integer >> count, lhs.bits, false);
      }
      case BinaryOp::BitAnd:
      case BinaryOp::BitOr:
      case BinaryOp::BitXor: {
        std::int64_t raw = 0;
        if (binary.op == BinaryOp::BitAnd) raw = lhs.integer & rhs.integer;
        if (binary.op == BinaryOp::BitOr) raw = lhs.integer | rhs.integer;
        if (binary.op == BinaryOp::BitXor) raw = lhs.integer ^ rhs.integer;
        return integer(int_ops::wrap_integer(raw, bits, is_unsigned), bits, is_unsigned);
      }
      case BinaryOp::Less:
      case BinaryOp::LessEqual:
      case BinaryOp::Greater:
      case BinaryOp::GreaterEqual:
      case BinaryOp::Equal:
      case BinaryOp::NotEqual: {
        bool result = false;
        if (is_unsigned) {
          switch (binary.op) {
            case BinaryOp::Less: result = left < right; break;
            case BinaryOp::LessEqual: result = left <= right; break;
            case BinaryOp::Greater: result = left > right; break;
            case BinaryOp::GreaterEqual: result = left >= right; break;
            case BinaryOp::Equal: result = left == right; break;
            case BinaryOp::NotEqual: result = left != right; break;
            default: break;
          }
        } else {
          switch (binary.op) {
            case BinaryOp::Less: result = lhs.integer < rhs.integer; break;
            case BinaryOp::LessEqual: result = lhs.integer <= rhs.integer; break;
            case BinaryOp::Greater: result = lhs.integer > rhs.integer; break;
            case BinaryOp::GreaterEqual: result = lhs.integer >= rhs.integer; break;
            case BinaryOp::Equal: result = lhs.integer == rhs.integer; break;
            case BinaryOp::NotEqual: result = lhs.integer != rhs.integer; break;
            default: break;
          }
        }
        return ConstValue{ConstValue::Kind::Bool, result ? 1 : 0, 0.0};
      }
      default: return std::nullopt;
    }
  }
  if (expr.kind == ast::NodeKind::Paren) {
    return eval_const_expression(*static_cast<const ast::ParenExpr&>(expr).inner, resolve,
                                 report, cast, sizeof_like);
  }
  return std::nullopt;
}

bool is_arithmetic(BinaryOp op) {
  switch (op) {
    case BinaryOp::Add:
    case BinaryOp::Subtract:
    case BinaryOp::Multiply:
    case BinaryOp::Divide:
    case BinaryOp::Remainder: return true;
    default: return false;
  }
}

bool is_bitwise_or_shift(BinaryOp op) {
  switch (op) {
    case BinaryOp::BitOr:
    case BinaryOp::BitXor:
    case BinaryOp::BitAnd:
    case BinaryOp::ShiftLeft:
    case BinaryOp::ShiftRight: return true;
    default: return false;
  }
}

std::optional<BinaryOp> compound_op(ast::AssignOp op) {
  switch (op) {
    case ast::AssignOp::Add: return BinaryOp::Add;
    case ast::AssignOp::Subtract: return BinaryOp::Subtract;
    case ast::AssignOp::Multiply: return BinaryOp::Multiply;
    case ast::AssignOp::Divide: return BinaryOp::Divide;
    case ast::AssignOp::Remainder: return BinaryOp::Remainder;
    case ast::AssignOp::ShiftLeft: return BinaryOp::ShiftLeft;
    case ast::AssignOp::ShiftRight: return BinaryOp::ShiftRight;
    case ast::AssignOp::BitAnd: return BinaryOp::BitAnd;
    case ast::AssignOp::BitOr: return BinaryOp::BitOr;
    case ast::AssignOp::BitXor: return BinaryOp::BitXor;
    case ast::AssignOp::Assign: return std::nullopt;
  }
  return std::nullopt;
}

bool is_comparison(BinaryOp op) {
  switch (op) {
    case BinaryOp::Less:
    case BinaryOp::LessEqual:
    case BinaryOp::Greater:
    case BinaryOp::GreaterEqual:
    case BinaryOp::Equal:
    case BinaryOp::NotEqual: return true;
    default: return false;
  }
}

}  // namespace

HirBuilder::HirBuilder(const ast::Program& program, const SourceManager& sources,
                       StringInterner& interner, TypeTable& types, DiagnosticSink& diag,
                       std::uint32_t max_nesting)
    : HirBuilder(std::vector<const ast::Program*>{&program}, {}, sources, interner, types,
                 diag, false, max_nesting) {}

HirBuilder::HirBuilder(std::vector<const ast::Program*> programs,
                       std::vector<std::vector<std::size_t>> uses, const SourceManager& sources,
                       StringInterner& interner, TypeTable& types, DiagnosticSink& diag,
                       bool single_threaded, std::uint32_t max_nesting,
                       std::optional<std::uint32_t> lazy_bodies_unit)
    : max_nesting_(max_nesting == 0 ? 1 : max_nesting),
      programs_(std::move(programs)),
      uses_(std::move(uses)),
      single_threaded_(single_threaded),
      sources_(sources),
      interner_(interner),
      types_(types),
      diag_(diag),
      lazy_bodies_unit_(lazy_bodies_unit) {
  uses_.resize(programs_.size());
  for (std::size_t i = 0; i < programs_.size(); ++i) {
    if (!programs_[i]->unit_name.empty()) {
      unit_by_name_.emplace(programs_[i]->unit_name, static_cast<std::uint32_t>(i));
    }
  }
}

hir::HirUnit HirBuilder::build() {
  // Bodies (and generic instantiations discovered while building them) append functions; reserve
  // up front so `current_` and other element references stay valid while building.
  unit_.functions.reserve(static_cast<std::size_t>(programs_.size()) * 512 + 1024);
  record_builtin_extensions();
  declare_aliases();
  declare_enums();
  declare_union_names();
  declare_struct_names();
  complete_prelude_string_body();
  declare_variants();
  declare_interfaces();
  collect_signature_closure();
  check_type_name_conflicts();
  declare_struct_bodies();

  declare_extensions();
  declare_extern_vars();
  declare_export_vars();
  declare_global_vars();
  declare_global_consts();
  declare_functions();
  synthesize_default_constructors();
  validate_manual_lifecycle();
  check_conformance();
  build_bodies();
  validate_generic_manual_lifecycle();
  resolve_param_escapes();
  for (const auto& [type, dtor] : dtor_ids_) {
    unit_.destructors.emplace(type, dtor);
  }
  const auto publish = [&](const auto& from, auto& to) {
    for (const auto& [type, function] : from) to.emplace(type, function);
  };
  publish(copy_ctor_ids_, unit_.copy_constructors);
  publish(move_ctor_ids_, unit_.move_constructors);
  publish(copy_assign_ids_, unit_.copy_assignments);
  publish(move_assign_ids_, unit_.move_assignments);
  for (const auto& [key, functions] : operator_ids_) {
    unit_.operators.emplace(key, functions);
  }
  return std::move(unit_);
}

void HirBuilder::error(Span span, DiagId id, std::string message,
                       std::vector<std::string> notes) {
  Diagnostic diagnostic = make_diagnostic(id, std::move(message));
  diagnostic.primary = span;
  for (std::string& note : notes) diagnostic.notes.push_back(std::move(note));
  constexpr std::size_t kMaxInstanceNotes = 8;
  std::size_t appended = 0;
  for (auto it = current_instance_notes_.rbegin(); it != current_instance_notes_.rend();
       ++it) {
    if (appended == kMaxInstanceNotes) {
      diagnostic.notes.push_back("... (further instantiation frames omitted)");
      break;
    }
    diagnostic.notes.push_back(*it);
    ++appended;
  }
  diag_.report(std::move(diagnostic));
}

hir::ParamMode HirBuilder::param_mode(ast::ParamMode mode) const {
  switch (mode) {
    case ast::ParamMode::Const: return hir::ParamMode::Const;
    case ast::ParamMode::Ref: return hir::ParamMode::Ref;
    case ast::ParamMode::ConstRef: return hir::ParamMode::ConstRef;
    case ast::ParamMode::MoveRef: return hir::ParamMode::MoveRef;
    case ast::ParamMode::Move: return hir::ParamMode::Move;
    case ast::ParamMode::Value: break;
  }
  return hir::ParamMode::Value;
}

std::optional<FuncId> HirBuilder::hook_for(TypeId type, bool is_move, bool assignment) const {
  const auto& hooks = assignment ? (is_move ? move_assign_ids_ : copy_assign_ids_)
                                 : (is_move ? move_ctor_ids_ : copy_ctor_ids_);
  const auto found = hooks.find(type.value());
  if (found == hooks.end()) return std::nullopt;
  return found->second;
}

std::vector<FuncId> HirBuilder::matching_operators(TypeId owner, InternedString symbol,
                                                   TypeId operand,
                                                   bool has_operand) const {
  const auto found = operator_ids_.find(method_key(owner, symbol));
  if (found == operator_ids_.end()) return {};
  std::vector<FuncId> matches;
  for (FuncId id : found->second) {
    const hir::HirFunction& function = unit_.function(id);
    if (function.params.size() != (has_operand ? 2u : 1u)) continue;
    if (has_operand) {
      const hir::HirLocal& parameter = function.locals[function.params[1].value()];
      const TypeId param = parameter.is_ref && types_.is_pointer(parameter.type)
                               ? types_.info(parameter.type).element
                               : parameter.type;
      if (!types_.implicitly_convertible(operand, param)) continue;
    }
    matches.push_back(id);
  }
  return matches;
}


std::vector<FuncId> HirBuilder::matching_static_operators(TypeId owner,
                                                         InternedString symbol,
                                                         TypeId left,
                                                         TypeId right) const {
  const auto found = static_operator_ids_.find(method_key(owner, symbol));
  if (found == static_operator_ids_.end()) return {};
  std::vector<FuncId> matches;
  for (FuncId id : found->second) {
    const hir::HirFunction& function = unit_.function(id);
    if (function.params.size() != 2) continue;
    const hir::HirLocal& p0 = function.locals[function.params[0].value()];
    const hir::HirLocal& p1 = function.locals[function.params[1].value()];
    const TypeId t0 = p0.is_ref && types_.is_pointer(p0.type)
                          ? types_.info(p0.type).element
                          : p0.type;
    const TypeId t1 = p1.is_ref && types_.is_pointer(p1.type)
                          ? types_.info(p1.type).element
                          : p1.type;
    if (types_.implicitly_convertible(left, t0) &&
        types_.implicitly_convertible(right, t1)) {
      matches.push_back(id);
    }
  }
  return matches;
}


std::vector<FuncId> HirBuilder::matching_operators_multi(
    TypeId owner, InternedString symbol,
    const std::vector<TypeId>& operands) const {
  const auto found = operator_ids_.find(method_key(owner, symbol));
  if (found == operator_ids_.end()) return {};
  std::vector<FuncId> matches;
  for (FuncId id : found->second) {
    const hir::HirFunction& function = unit_.function(id);
    if (function.params.size() != operands.size() + 1) continue;
    bool compatible = true;
    for (std::size_t i = 0; i < operands.size() && compatible; ++i) {
      const hir::HirLocal& parameter = function.locals[function.params[i + 1].value()];
      const TypeId param = parameter.is_ref && types_.is_pointer(parameter.type)
                               ? types_.info(parameter.type).element
                               : parameter.type;
      compatible = types_.implicitly_convertible(operands[i], param);
    }
    if (compatible) matches.push_back(id);
  }
  return matches;
}

std::optional<FuncId> HirBuilder::select_operator(TypeId owner, std::string_view symbol,
                                                  TypeId operand, bool has_operand,
                                                  Span span) {
  const InternedString id = interner_.intern(symbol);
  std::vector<FuncId> matches = matching_operators(owner, id, operand, has_operand);
  if (matches.size() == 1) return matches.front();
  if (matches.empty()) {
    error(span, DiagId::SemaTypeMismatch,
          "no matching operator '" + std::string(symbol) + "' for '" +
              std::string(types_.name(owner)) + "'");
  } else {
    error(span, DiagId::SemaTypeMismatch,
          "call to operator '" + std::string(symbol) + "' is ambiguous");
  }
  return std::nullopt;
}

hir::HirPlace HirBuilder::materialize_operator_receiver(
    const std::optional<hir::HirPlace>& place, HirExprId value, Span span) {
  if (place.has_value()) return *place;
  if (const auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data);
      read != nullptr) {
    return read->place;
  }
  const TypeId type = unit_.expr(value).type;
  const LocalId temp = add_local(interner_.intern("$op"), type, false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
  return hir::HirPlace{temp, {}};
}

HirExprId HirBuilder::build_operator_call(
    FuncId callee, const std::optional<hir::HirPlace>& receiver_place,
    HirExprId receiver_value, HirExprId operand, bool has_operand, Span span) {
  const TypeId receiver_type = receiver_place.has_value()
                                   ? place_type(*receiver_place)
                                   : unit_.expr(receiver_value).type;
  std::vector<HirExprId> args;
  if (types_.is_class(receiver_type)) {
    args.push_back(receiver_value.valid()
                       ? receiver_value
                       : unit_.add_expr(receiver_type, span,
                                        hir::HirPlaceRead{*receiver_place}));
  } else {
    const hir::HirPlace place =
        materialize_operator_receiver(receiver_place, receiver_value, span);
    args.push_back(unit_.add_expr(types_.pointer_to(receiver_type), span,
                                  hir::HirAddressOf{place}));
  }
  if (has_operand) args.push_back(ref_argument(operand, callee, span));
  note_call_arguments(callee, 0, args, span);
  return unit_.add_expr(unit_.function(callee).return_type, span,
                        hir::HirCall{callee, std::move(args)});
}


HirExprId HirBuilder::build_operator_call_multi(
    FuncId callee, const std::optional<hir::HirPlace>& receiver_place,
    HirExprId receiver_value, const std::vector<HirExprId>& operands, Span span) {
  const TypeId receiver_type = receiver_place.has_value()
                                   ? place_type(*receiver_place)
                                   : unit_.expr(receiver_value).type;
  std::vector<HirExprId> args;
  if (types_.is_class(receiver_type)) {
    args.push_back(receiver_value.valid()
                       ? receiver_value
                       : unit_.add_expr(receiver_type, span,
                                        hir::HirPlaceRead{*receiver_place}));
  } else {
    const hir::HirPlace place =
        materialize_operator_receiver(receiver_place, receiver_value, span);
    args.push_back(unit_.add_expr(types_.pointer_to(receiver_type), span,
                                  hir::HirAddressOf{place}));
  }
  for (HirExprId operand : operands) args.push_back(ref_argument(operand, callee, span));
  note_call_arguments(callee, 0, args, span);
  return unit_.add_expr(unit_.function(callee).return_type, span,
                        hir::HirCall{callee, std::move(args)});
}

std::optional<HirExprId> HirBuilder::build_user_binary(
    const std::optional<hir::HirPlace>& lhs_place, HirExprId lhs_value,
    const std::optional<hir::HirPlace>& rhs_place, HirExprId rhs_value, BinaryOp op,
    Span span) {
  const TypeId left = lhs_place.has_value() ? place_type(*lhs_place)
                                            : unit_.expr(lhs_value).type;
  if (!types_.is_struct(left) && !types_.is_class(left)) return std::nullopt;
  if (lhs_place.has_value()) check_moved_place(*lhs_place, span);
  if (rhs_place.has_value()) check_moved_place(*rhs_place, span);
  const char* symbol = binary_symbol(op);
  if (symbol == nullptr) return std::nullopt;
  const InternedString sym = interner_.intern(symbol);
  const TypeId right = rhs_place.has_value() ? place_type(*rhs_place)
                                             : unit_.expr(rhs_value).type;
  const auto value_of = [&](const std::optional<hir::HirPlace>& place,
                            HirExprId value) -> HirExprId {
    if (value.valid()) return value;
    return unit_.add_expr(place_type(*place), span, hir::HirPlaceRead{*place});
  };
  std::vector<FuncId> matches = matching_operators(left, sym, right, true);
  if (matches.size() == 1) {
    return build_operator_call(matches.front(), lhs_place, lhs_value,
                               value_of(rhs_place, rhs_value), true, span);
  }
  if (matches.size() > 1) {
    error(span, DiagId::SemaTypeMismatch,
          "call to operator '" + std::string(symbol) + "' is ambiguous");
    return std::nullopt;
  }

  const bool comparison = op == BinaryOp::Equal || op == BinaryOp::NotEqual ||
                          op == BinaryOp::Less || op == BinaryOp::LessEqual ||
                          op == BinaryOp::Greater || op == BinaryOp::GreaterEqual;
  if (comparison && left == right) {
    const InternedString eq = interner_.intern("==");
    const InternedString lt = interner_.intern("<");
    const auto direct = [&](InternedString tag,
                            const std::optional<hir::HirPlace>& receiver_place,
                            HirExprId receiver_value,
                            const std::optional<hir::HirPlace>& operand_place,
                            HirExprId operand_value) -> std::optional<HirExprId> {
      std::vector<FuncId> found = matching_operators(left, tag, right, true);
      if (found.size() != 1) return std::nullopt;
      return build_operator_call(found.front(), receiver_place, receiver_value,
                                 value_of(operand_place, operand_value), true, span);
    };
    const auto logical_not = [&](HirExprId value) {
      return unit_.add_expr(types_.bool_type(), span,
                            hir::HirUnary{UnaryOp::LogicalNot, value});
    };
    const HirExprId lhs_read = lhs_value;
    const HirExprId rhs_read = rhs_value;
    if (op == BinaryOp::NotEqual) {
      if (auto equal = direct(eq, lhs_place, lhs_read, rhs_place, rhs_read)) {
        return logical_not(*equal);
      }
      if (auto less_ab = direct(lt, lhs_place, lhs_read, rhs_place, rhs_read)) {
        if (auto less_ba = direct(lt, rhs_place, rhs_read, lhs_place, lhs_read)) {
          return unit_.add_expr(types_.bool_type(), span,
                                hir::HirBinary{BinaryOp::LogicalOr, *less_ab, *less_ba});
        }
      }
    } else if (op == BinaryOp::Equal) {
      if (auto less_ab = direct(lt, lhs_place, lhs_read, rhs_place, rhs_read)) {
        if (auto less_ba = direct(lt, rhs_place, rhs_read, lhs_place, lhs_read)) {
          const HirExprId either = unit_.add_expr(
              types_.bool_type(), span,
              hir::HirBinary{BinaryOp::LogicalOr, *less_ab, *less_ba});
          return logical_not(either);
        }
      }
    } else if (op == BinaryOp::Greater) {
      if (auto less = direct(lt, rhs_place, rhs_read, lhs_place, lhs_read)) {
        return *less;
      }
    } else if (op == BinaryOp::LessEqual) {
      if (auto less = direct(lt, rhs_place, rhs_read, lhs_place, lhs_read)) {
        return logical_not(*less);
      }
    } else if (op == BinaryOp::GreaterEqual) {
      if (auto less = direct(lt, lhs_place, lhs_read, rhs_place, rhs_read)) {
        return logical_not(*less);
      }
    }
  }

  if (auto static_call = build_static_binary(lhs_place, lhs_value, rhs_place, rhs_value,
                                             op, span)) {
    return static_call;
  }
  if (types_.is_class(left) && (op == BinaryOp::Equal || op == BinaryOp::NotEqual)) {
    return std::nullopt;  // class handles keep their built-in identity comparison
  }
  if (is_string_type(left) && is_string_type(right)) {
    error(span, DiagId::SemaInvalidOperand,
          "operator '" + std::string(symbol) + "' is not defined for 'String'");
  } else {
    error(span, DiagId::SemaTypeMismatch,
          "no matching operator '" + std::string(symbol) + "' for '" +
              std::string(types_.name(left)) + "'");
  }
  return std::nullopt;
}

std::optional<HirExprId> HirBuilder::build_static_binary(
    const std::optional<hir::HirPlace>& lhs_place, HirExprId lhs_value,
    const std::optional<hir::HirPlace>& rhs_place, HirExprId rhs_value, BinaryOp op,
    Span span) {
  const char* symbol = binary_symbol(op);
  if (symbol == nullptr) return std::nullopt;
  if ((!lhs_place.has_value() && !lhs_value.valid()) ||
      (!rhs_place.has_value() && !rhs_value.valid())) {
    return std::nullopt;
  }
  const TypeId left = lhs_place.has_value() ? place_type(*lhs_place)
                                            : unit_.expr(lhs_value).type;
  const TypeId right = rhs_place.has_value() ? place_type(*rhs_place)
                                             : unit_.expr(rhs_value).type;
  if (!types_.valid(left) || !types_.valid(right)) return std::nullopt;
  const InternedString sym = interner_.intern(symbol);
  std::vector<FuncId> matches;
  const auto collect = [&](TypeId owner) {
    for (FuncId id : matching_static_operators(owner, sym, left, right)) {
      if (std::find(matches.begin(), matches.end(), id) == matches.end()) {
        matches.push_back(id);
      }
    }
  };
  if (types_.is_struct(left) || types_.is_class(left)) collect(left);
  if (right != left && (types_.is_struct(right) || types_.is_class(right))) {
    collect(right);
  }
  if (matches.empty()) {
    const auto has_direct = [&](BinaryOp derived_op, TypeId derived_left,
                                TypeId derived_right) {
      const char* derived_symbol = binary_symbol(derived_op);
      if (derived_symbol == nullptr) return false;
      const InternedString derived_id = interner_.intern(derived_symbol);
      if ((types_.is_struct(derived_left) || types_.is_class(derived_left)) &&
          !matching_static_operators(derived_left, derived_id, derived_left,
                                     derived_right).empty()) {
        return true;
      }
      if (derived_right != derived_left &&
          (types_.is_struct(derived_right) || types_.is_class(derived_right)) &&
          !matching_static_operators(derived_right, derived_id, derived_left,
                                     derived_right).empty()) {
        return true;
      }
      return false;
    };
    bool can_derive = false;
    if (op == BinaryOp::NotEqual) {
      can_derive = has_direct(BinaryOp::Equal, left, right) ||
                   has_direct(BinaryOp::Less, left, right) ||
                   has_direct(BinaryOp::Less, right, left);
    } else if (op == BinaryOp::Equal) {
      can_derive = has_direct(BinaryOp::Less, left, right) &&
                   has_direct(BinaryOp::Less, right, left);
    } else if (op == BinaryOp::Greater || op == BinaryOp::LessEqual) {
      can_derive = has_direct(BinaryOp::Less, right, left);
    } else if (op == BinaryOp::GreaterEqual) {
      can_derive = has_direct(BinaryOp::Less, left, right);
    }
    if (!can_derive) return std::nullopt;
    auto derive_left_place = lhs_place;
    auto derive_right_place = rhs_place;
    HirExprId derive_left_value = lhs_value;
    HirExprId derive_right_value = rhs_value;
    const auto stabilize = [&](std::optional<hir::HirPlace>& place,
                               HirExprId& value) {
      if (place.has_value() || !value.valid()) return;
      const TypeId type = unit_.expr(value).type;
      const LocalId temp =
          add_local(interner_.intern("$sop"), type, false, false, span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
      place = hir::HirPlace{temp, {}};
      value = HirExprId{};
    };
    stabilize(derive_left_place, derive_left_value);
    stabilize(derive_right_place, derive_right_value);
    const auto logical_not = [&](HirExprId value) {
      return unit_.add_expr(types_.bool_type(), span,
                            hir::HirUnary{UnaryOp::LogicalNot, value});
    };
    const auto derive = [&](BinaryOp derived_op,
                            std::optional<hir::HirPlace>& derived_left_place,
                            HirExprId derived_left,
                            std::optional<hir::HirPlace>& derived_right_place,
                            HirExprId derived_right)
        -> std::optional<HirExprId> {
      return build_static_binary(derived_left_place, derived_left,
                                 derived_right_place, derived_right, derived_op, span);
    };
    if (op == BinaryOp::NotEqual) {
      if (auto equal = derive(BinaryOp::Equal, derive_left_place, derive_left_value,
                              derive_right_place, derive_right_value)) {
        return logical_not(*equal);
      }
    } else if (op == BinaryOp::Equal) {
      auto less_ab = derive(BinaryOp::Less, derive_left_place, derive_left_value,
                            derive_right_place, derive_right_value);
      auto less_ba = derive(BinaryOp::Less, derive_right_place, derive_right_value,
                            derive_left_place, derive_left_value);
      if (less_ab.has_value() && less_ba.has_value()) {
        const HirExprId either = unit_.add_expr(
            types_.bool_type(), span,
            hir::HirBinary{BinaryOp::LogicalOr, *less_ab, *less_ba});
        return logical_not(either);
      }
    } else if (op == BinaryOp::Greater) {
      return derive(BinaryOp::Less, derive_right_place, derive_right_value,
                    derive_left_place, derive_left_value);
    } else if (op == BinaryOp::LessEqual) {
      if (auto less = derive(BinaryOp::Less, derive_right_place, derive_right_value,
                             derive_left_place, derive_left_value)) {
        return logical_not(*less);
      }
    } else if (op == BinaryOp::GreaterEqual) {
      if (auto less = derive(BinaryOp::Less, derive_left_place, derive_left_value,
                             derive_right_place, derive_right_value)) {
        return logical_not(*less);
      }
    }
    return std::nullopt;
  }
  if (matches.size() > 1) {
    error(span, DiagId::SemaTypeMismatch,
          "call to static operator '" + std::string(symbol) + "' is ambiguous");
    return make_error(span);
  }
  const FuncId callee = matches.front();
  const auto owner_it = static_operator_owner_by_id_.find(callee.value());
  if (owner_it != static_operator_owner_by_id_.end() &&
      static_operator_private_by_id_.contains(callee.value()) &&
      static_operator_private_by_id_.at(callee.value()) &&
      current_method_owner_ != owner_it->second) {
    error(span, DiagId::SemaPrivateAccess,
          "static operator '" + std::string(symbol) + "' of '" +
              std::string(types_.name(owner_it->second)) + "' is private");
    return make_error(span);
  }
  const hir::HirFunction& function = unit_.function(callee);
  std::vector<hir::HirLocal> params;
  params.reserve(function.params.size());
  for (LocalId param : function.params) {
    params.push_back(function.locals[param.value()]);
  }
  const TypeId return_type = function.return_type;
  const bool returns_ref = function.returns_ref;
  const auto value_of = [&](const std::optional<hir::HirPlace>& place,
                            HirExprId value) -> HirExprId {
    if (value.valid()) return value;
    return unit_.add_expr(place_type(*place), span, hir::HirPlaceRead{*place});
  };
  std::vector<HirExprId> args;
  args.reserve(2);
  args.push_back(ref_argument_for(value_of(lhs_place, lhs_value), params[0], span));
  args.push_back(ref_argument_for(value_of(rhs_place, rhs_value), params[1], span));
  note_call_arguments(callee, 0, args, span);
  HirExprId call = unit_.add_expr(return_type, span, hir::HirCall{callee, std::move(args)});
  if (returns_ref) call = read_ref_result(call, span);
  return call;
}

void HirBuilder::lower_static_operator(
    const ast::FuncDecl* method, TypeId owner, std::uint32_t unit,
    const std::vector<std::pair<InternedString, TypeId>>& bindings) {
  const std::string symbol(interner_.view(method->operator_symbol));
  const bool binary_operator =
      symbol == "+" || symbol == "-" || symbol == "*" || symbol == "/" ||
      symbol == "%" || symbol == "&" || symbol == "|" || symbol == "^" ||
      symbol == "<<" || symbol == ">>" || symbol == "==" || symbol == "!=" ||
      symbol == "<" || symbol == "<=" || symbol == ">" || symbol == ">=";
  if (!binary_operator) {
    error(method->span, DiagId::SemaUnsupported,
          "a static operator must be a binary arithmetic, bit, shift, or comparison operator");
    return;
  }
  if (!method->type_params.empty()) {
    error(method->span, DiagId::SemaUnsupported,
          "a static operator cannot declare its own type parameters");
    return;
  }
  if (method->is_const_method) {
    error(method->span, DiagId::SemaUnsupported, "a static operator cannot be const");
    return;
  }
  if (method->params.size() != 2) {
    error(method->span, DiagId::SemaArgumentCount,
          "a static binary operator must take exactly two parameters");
    return;
  }
  const bool comparison = symbol == "==" || symbol == "!=" || symbol == "<" ||
                          symbol == "<=" || symbol == ">" || symbol == ">=";
  hir::HirFunction lowered;
  lowered.is_static_method = true;
  lowered.is_operator = true;
  lowered.operator_symbol = method->operator_symbol;
  lowered.is_noexcept = method->is_noexcept;
  lowered.returns_ref = method->returns_ref;
  lowered.returns_const_ref = method->returns_const_ref;
  lowered.return_type = method->return_type != nullptr
                            ? lower_type(*method->return_type)
                            : types_.error_type();
  check_ref_return_type(lowered, method->span);
  if (comparison && !types_.is_error(lowered.return_type) &&
      !types_.is_bool(lowered.return_type)) {
    error(method->span, DiagId::SemaTypeMismatch,
          "a comparison operator must return bool");
  }
  if (!comparison && !types_.is_error(lowered.return_type) &&
      types_.is_void(lowered.return_type)) {
    error(method->span, DiagId::SemaTypeMismatch,
          "a binary operator must return a value");
  }
  std::vector<TypeId> param_types;
  param_types.reserve(2);
  bool owner_operand = false;
  for (const ast::Param& param : method->params) {
    const TypeId type = param.type != nullptr ? lower_type(*param.type)
                                              : types_.error_type();
    if (types_.is_void(type)) {
      error(param.span, DiagId::SemaVoidValue, "parameter cannot have type 'void'");
    }
    if (param.mode == ast::ParamMode::Ref || param.mode == ast::ParamMode::MoveRef ||
        param.mode == ast::ParamMode::Move) {
      error(param.span, DiagId::SemaUnsupported,
            "operator parameters must be by value or const ref");
    }
    const bool by_ref = param.mode == ast::ParamMode::ConstRef;
    const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
    lowered.locals.push_back(
        {param.name, by_ref ? types_.pointer_to(type) : type, true,
         param_is_const(param.mode), param.span, by_ref,
         by_ref ? param_mode(param.mode) : hir::ParamMode::Value});
    lowered.params.push_back(local);
    param_types.push_back(type);
    owner_operand = owner_operand || type == owner;
  }
  if (!owner_operand) {
    error(method->span, DiagId::SemaTypeMismatch,
          "a static operator must take at least one operand of '" +
              std::string(types_.name(owner)) + "'");
    return;
  }
  if (types_.is_class(owner) && (symbol == "==" || symbol == "!=") &&
      param_types[0] == owner && param_types[1] == owner) {
    error(method->span, DiagId::SemaTypeMismatch,
          "class equality is identity and cannot be overloaded by a static operator");
    return;
  }
  (void)validate_default_arguments(method->params, false, method->span);
  const std::uint64_t key = method_key(owner, method->operator_symbol);
  for (FuncId existing : static_operator_ids_[key]) {
    const hir::HirFunction& other = unit_.function(existing);
    if (other.params.size() != lowered.params.size()) continue;
    bool same = true;
    for (std::size_t i = 0; i < lowered.params.size(); ++i) {
      const hir::HirLocal& mine = lowered.locals[lowered.params[i].value()];
      const hir::HirLocal& theirs = other.locals[other.params[i].value()];
      if (mine.type != theirs.type || mine.mode != theirs.mode) {
        same = false;
        break;
      }
    }
    if (same) {
      error(method->span, DiagId::SemaDuplicateName,
            "duplicate static operator '" + symbol + "' for '" +
                std::string(types_.name(owner)) + "'");
      return;
    }
  }
  const std::string owner_name(types_.name(owner));
  const std::uint32_t ordinal = operator_counts_[key]++;
  lowered.name = interner_.intern(owner_name + ".__sop_" + operator_tag(symbol) + "_" +
                                  std::to_string(ordinal));
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
  static_operator_ids_[key].push_back(id);
  static_operator_private_by_id_[id.value()] = method->is_private;
  static_operator_owner_by_id_[id.value()] = owner;
  if (method->body != nullptr) {
    bodies_.push_back({id, method, nullptr, owner, LocalId{}, false, unit, bindings, {}, true, {}});
  }
}

std::optional<HirExprId> HirBuilder::build_user_unary(
    const std::optional<hir::HirPlace>& operand_place, HirExprId operand_value,
    UnaryOp op, Span span) {
  const TypeId type = operand_place.has_value() ? place_type(*operand_place)
                                                : unit_.expr(operand_value).type;
  if (!types_.is_struct(type) && !types_.is_class(type)) return std::nullopt;
  const char* symbol = op == UnaryOp::Negate    ? "-"
                       : op == UnaryOp::Positive ? "+"
                       : op == UnaryOp::BitNot   ? "~"
                                                 : nullptr;
  if (symbol == nullptr) return std::nullopt;
  const auto found = matching_operators(type, interner_.intern(symbol), TypeId{}, false);
  if (found.size() == 1) {
    return build_operator_call(found.front(), operand_place, operand_value,
                               HirExprId{}, false, span);
  }
  if (found.size() > 1) {
    error(span, DiagId::SemaTypeMismatch,
          "call to operator '" + std::string(symbol) + "' is ambiguous");
  } else {
    error(span, DiagId::SemaTypeMismatch,
          "no matching operator '" + std::string(symbol) + "' for '" +
              std::string(types_.name(type)) + "'");
  }
  return std::nullopt;
}

std::string HirBuilder::type_name(TypeId type) const {
  return types_.valid(type) ? std::string(types_.name(type)) : std::string("<invalid>");
}

bool HirBuilder::can_see(std::uint32_t unit, ast::Visibility visibility) const {
  return can_see_from(current_unit_, unit, visibility);
}

bool HirBuilder::can_see_from(std::uint32_t consumer, std::uint32_t unit,
                              ast::Visibility visibility) const {
  if (unit == consumer) return true;
  if (visibility == ast::Visibility::Private) return false;
  // Unit gate (S15.3.R01.4): private units gate everything; internal units gate other
  // libraries; effective visibility = min(declaration, unit gate, library).
  const ast::Program& target = *programs_[unit];
  if (target.unit_visibility == ast::Visibility::Private) return false;
  if (target.unit_visibility == ast::Visibility::Internal &&
      unit_library(target.unit_name) !=
          unit_library(programs_[consumer]->unit_name)) {
    return false;
  }
  for (std::size_t used : uses_[consumer]) {
    if (used == unit) return true;
  }
  return false;
}

bool HirBuilder::closure_visible(std::uint32_t consumer, std::uint32_t provider,
                                 std::string_view name) const {
  const std::string key = type_key(provider, name, ast::Visibility::Public);
  for (std::size_t used : uses_[consumer]) {
    const auto found = signature_exports_.find(static_cast<std::uint32_t>(used));
    if (found != signature_exports_.end() && found->second.contains(key)) return true;
  }
  return false;
}

void HirBuilder::collect_signature_closure() {
  const auto collect_type = [&](const ast::TypeExpr* type, std::vector<std::string>& out,
                                const auto& self) -> void {
    if (type == nullptr) return;
    switch (type->kind) {
      case ast::NodeKind::NamedType: {
        const auto& named = static_cast<const ast::NamedType&>(*type);
        if (!named.builtin) out.emplace_back(interner_.view(named.name));
        return;
      }
      case ast::NodeKind::GenericType: {
        const auto& generic = static_cast<const ast::GenericType&>(*type);
        out.emplace_back(interner_.view(generic.name));
        for (const ast::TypeExpr* argument : generic.args) self(argument, out, self);
        return;
      }
      case ast::NodeKind::FunctionType: {
        const auto& function = static_cast<const ast::FunctionType&>(*type);
        for (const ast::TypeExpr* param : function.params) self(param, out, self);
        self(function.return_type, out, self);
        return;
      }
      case ast::NodeKind::PointerType:
        self(static_cast<const ast::PointerType&>(*type).element, out, self);
        return;
      case ast::NodeKind::ArrayType:
        self(static_cast<const ast::ArrayType&>(*type).element, out, self);
        return;
      default: return;
    }
  };

  for (std::uint32_t unit = 0; unit < programs_.size(); ++unit) {
    const ast::Program& program = *programs_[unit];
    std::vector<std::string> names;
    const auto add_function = [&](const ast::FuncDecl& function) {
      if (function.is_private ||
          effective_visibility(function.visibility) == ast::Visibility::Private) {
        return;
      }
      collect_type(function.return_type, names, collect_type);
      for (const ast::Param& param : function.params) {
        collect_type(param.type, names, collect_type);
      }
    };

    for (const ast::FuncDecl* function : program.functions) add_function(*function);
    for (const ast::StructDecl* declaration : program.structs) {
      if (effective_visibility(declaration->visibility) == ast::Visibility::Private) {
        continue;
      }
      for (const ast::FieldDecl& field : declaration->fields) {
        if (!field.is_private) collect_type(field.type, names, collect_type);
      }
      for (const ast::FuncDecl* method : declaration->methods) add_function(*method);
    }
    for (const ast::InterfaceDecl* declaration : program.interfaces) {
      if (effective_visibility(declaration->visibility) == ast::Visibility::Private) {
        continue;
      }
      for (const ast::InterfaceMethodDecl& method : declaration->methods) {
        collect_type(method.return_type, names, collect_type);
        for (const ast::Param& param : method.params) {
          collect_type(param.type, names, collect_type);
        }
      }
    }
    for (const ast::TypeAliasDecl* declaration : program.type_aliases) {
      if (effective_visibility(declaration->visibility) != ast::Visibility::Private) {
        collect_type(declaration->target, names, collect_type);
      }
    }
    for (const ast::ExternVarDecl* declaration : program.extern_vars) {
      if (effective_visibility(declaration->visibility) != ast::Visibility::Private) {
        collect_type(declaration->type, names, collect_type);
      }
    }
    for (const ast::ExportVarDecl* declaration : program.export_vars) {
      if (effective_visibility(declaration->visibility) != ast::Visibility::Private) {
        collect_type(declaration->type, names, collect_type);
      }
    }
    for (const ast::GlobalVarDecl* declaration : program.global_vars) {
      if (effective_visibility(declaration->visibility) != ast::Visibility::Private) {
        collect_type(declaration->type, names, collect_type);
      }
    }
    for (const ast::GlobalConstDecl* declaration : program.global_consts) {
      if (effective_visibility(declaration->visibility) != ast::Visibility::Private) {
        collect_type(declaration->type, names, collect_type);
      }
    }

    for (const std::string& name : names) {
      if (name.empty() || name.find('.') != std::string::npos ||
          named_builtin_type(name).has_value()) {
        continue;
      }
      const auto record = [&](std::uint32_t provider, ast::Visibility visibility) {
        if (provider == unit || visibility == ast::Visibility::Private) return;
        if (!can_see_from(unit, provider, visibility)) return;
        signature_exports_[unit].insert(type_key(provider, name, ast::Visibility::Public));
      };
      if (const auto found = aliases_.find(name); found != aliases_.end()) {
        for (const AliasSymbol& symbol : found->second) record(symbol.unit, symbol.visibility);
      }
      if (const auto found = type_symbols_.find(interner_.intern(name));
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) record(symbol.unit, symbol.visibility);
      }
      if (const auto found = generic_decls_.find(name); found != generic_decls_.end()) {
        record(found->second.unit,
               effective_visibility(found->second.declaration->visibility));
      }
      if (const auto found = generic_interfaces_.find(name); found != generic_interfaces_.end()) {
        record(found->second.second,
               effective_visibility(found->second.first->visibility));
      }
      if (const auto found = generic_variant_decls_.find(name);
          found != generic_variant_decls_.end()) {
        record(found->second.unit,
               effective_visibility(found->second.declaration->visibility));
      }
    }
  }
}

std::string HirBuilder::type_key(std::uint32_t unit, std::string_view name,
                                 ast::Visibility /*visibility*/) const {
  // Type identity is per declaring unit: public same-name types in different units are
  // distinct types (unqualified lookup prefers the current unit, otherwise it is ambiguous).
  return "$u" + std::to_string(unit) + "$" + std::string(name);
}

void HirBuilder::set_comptime_environment(const TargetInfo& target, const BuildConfig& build,
                                          const std::map<std::string, std::string>& defines) {
  comptime_target_ = &target;
  comptime_build_ = &build;
  comptime_defines_ = &defines;
  debug_assertions_ = build.debug_assertions;
}

bool HirBuilder::unit_uses_comptime() const {
  if (current_unit_ >= programs_.size() || programs_[current_unit_] == nullptr) return false;
  for (const std::string& use : programs_[current_unit_]->uses) {
    if (use == "std.comptime") return true;
  }
  return false;
}

std::optional<TypeId> HirBuilder::comptime_enum_type(std::string_view name) {
  if (comptime_target_ == nullptr || !unit_uses_comptime()) return std::nullopt;
  std::vector<std::pair<std::string, std::int64_t>> variants;
  if (name == "TargetOS") {
    variants = {{"Windows", 0}, {"Linux", 1}, {"MacOS", 2}};
  } else if (name == "TargetArch") {
    variants = {{"X86_64", 0}, {"AArch64", 1}};
  } else if (name == "TargetABI") {
    variants = {{"MSVC", 0}, {"UCRT", 1}, {"GNU", 2}, {"Musl", 3}, {"None", 4}};
  } else if (name == "Endianness") {
    variants = {{"Little", 0}, {"Big", 1}};
  } else {
    return std::nullopt;
  }
  const std::string key = "std.comptime." + std::string(name);
  if (const auto found = comptime_enum_types_.find(key); found != comptime_enum_types_.end()) {
    return found->second;
  }
  const TypeId type = types_.enum_type(key, std::string(name), variants);
  comptime_enum_types_.emplace(key, type);
  return type;
}

std::optional<HirBuilder::ManifestConstant> HirBuilder::comptime_constant(InternedString name) {
  if (comptime_target_ == nullptr || comptime_build_ == nullptr || !unit_uses_comptime()) {
    return std::nullopt;
  }
  const std::string_view text = interner_.view(name);
  const auto make_value = [&](TypeId type, ManifestConstant::Kind kind,
                              std::int64_t value) -> ManifestConstant {
    ManifestConstant constant;
    constant.type = type;
    constant.kind = kind;
    constant.integer = value;
    return constant;
  };
  if (text == "target_os") {
    const auto type = comptime_enum_type("TargetOS");
    if (!type) return std::nullopt;
    const int value = comptime_target_->os == Os::Windows ? 0
                      : comptime_target_->os == Os::Linux ? 1
                                                          : 2;
    return make_value(*type, ManifestConstant::Kind::Integer, value);
  }
  if (text == "target_arch") {
    const auto type = comptime_enum_type("TargetArch");
    if (!type) return std::nullopt;
    const int value = comptime_target_->arch == Arch::X86_64 ? 0 : 1;
    return make_value(*type, ManifestConstant::Kind::Integer, value);
  }
  if (text == "target_abi") {
    const auto type = comptime_enum_type("TargetABI");
    if (!type) return std::nullopt;
    int value = 4;  // None
    switch (comptime_target_->abi) {
      case Abi::Msvc: value = 0; break;
      case Abi::Ucrt: value = 1; break;
      case Abi::Gnu: value = 2; break;
      case Abi::Musl: value = 3; break;
      case Abi::None: value = 4; break;
      // Mulan's `TargetABI` has no Darwin spelling; macOS reports None.
      case Abi::Darwin: value = 4; break;
    }
    return make_value(*type, ManifestConstant::Kind::Integer, value);
  }
  if (text == "target_pointer_bits") {
    return make_value(types_.isize_type(), ManifestConstant::Kind::Integer,
                      static_cast<std::int64_t>(comptime_target_->pointer_bits));
  }
  if (text == "target_endianness") {
    const auto type = comptime_enum_type("Endianness");
    if (!type) return std::nullopt;
    const int value = comptime_target_->endianness == Endianness::Little ? 0 : 1;
    return make_value(*type, ManifestConstant::Kind::Integer, value);
  }
  if (text == "is_debug_build") {
    return make_value(types_.bool_type(), ManifestConstant::Kind::Bool,
                      comptime_build_->mode == BuildMode::Debug ? 1 : 0);
  }
  if (text == "is_single_threaded") {
    return make_value(types_.bool_type(), ManifestConstant::Kind::Bool,
                      comptime_build_->single_thread ? 1 : 0);
  }
  return std::nullopt;
}

std::optional<std::string> HirBuilder::define_name_arg(const ast::Expr& expr) {
  const ast::Expr* argument = &expr;
  while (argument->kind == ast::NodeKind::Paren) {
    argument = static_cast<const ast::ParenExpr&>(*argument).inner;
  }
  if (argument->kind != ast::NodeKind::StringLiteral) {
    error(argument->span, DiagId::SemaInvalidOperand,
          "the define name must be a string literal");
    return std::nullopt;
  }
  const auto& literal = static_cast<const ast::StringLiteral&>(*argument);
  if (literal.prefix != StringPrefix::None && literal.prefix != StringPrefix::Raw) {
    error(argument->span, DiagId::SemaInvalidOperand,
          "the define name must be a plain or raw string literal");
    return std::nullopt;
  }
  std::string source(literal.text);
  const std::size_t quote = source.find('"');
  if (quote == std::string::npos) {
    error(argument->span, DiagId::SemaInvalidOperand, "malformed define name literal");
    return std::nullopt;
  }
  std::size_t open = quote + 1;
  std::size_t close = 1;
  if (source.compare(quote, 3, "\"\"\"") == 0) {
    open = quote + 3;
    close = 3;
  }
  if (source.size() < open + close) {
    error(argument->span, DiagId::SemaInvalidOperand, "malformed define name literal");
    return std::nullopt;
  }
  std::string name = source.substr(open, source.size() - open - close);
  if (name.find('\\') != std::string::npos) {
    error(argument->span, DiagId::SemaInvalidOperand,
          "the define name must not contain string escapes");
    return std::nullopt;
  }
  return name;
}

std::optional<HirExprId> HirBuilder::build_define_call(const ast::CallExpr& call) {
  if (call.callee == nullptr || call.callee->kind != ast::NodeKind::Identifier) {
    return std::nullopt;
  }
  const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
  const std::string_view name = interner_.view(callee.name);
  if (name != "is_defined" && name != "get_define_int" && name != "get_define_string") {
    return std::nullopt;
  }
  if (!unit_uses_comptime()) return std::nullopt;
  if (call.args.size() != 1) {
    error(call.span, DiagId::SemaArgumentCount,
          "'" + std::string(name) + "' expects one define-name argument");
    return make_error(call.span);
  }
  const auto define_name = define_name_arg(*call.args[0]);
  if (!define_name.has_value()) return make_error(call.span);

  bool defined = false;
  std::string value;
  if (comptime_defines_ != nullptr) {
    const auto found = comptime_defines_->find(*define_name);
    if (found != comptime_defines_->end()) {
      defined = true;
      value = found->second;
    }
  }
  if (name == "is_defined") {
    return unit_.add_expr(types_.bool_type(), call.span, hir::HirBoolLiteral{defined});
  }
  if (name == "get_define_string") {
    return build_string_literal(value, call.span);
  }
  std::int64_t number = 0;
  if (defined) {
    const auto parsed = parse_define_long(value);
    if (!parsed.has_value()) {
      error(call.span, DiagId::SemaInvalidOperand,
            "define '" + *define_name + "' is not a valid 'long' literal");
      return make_error(call.span);
    }
    number = *parsed;
  }
  return unit_.add_expr(types_.long_type(), call.span,
                        hir::HirIntLiteral{static_cast<std::uint64_t>(number)});
}

std::optional<HirBuilder::ManifestConstant> HirBuilder::eval_define_call(
    const ast::CallExpr& call) {
  if (call.callee == nullptr || call.callee->kind != ast::NodeKind::Identifier) {
    return std::nullopt;
  }
  const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
  const std::string_view name = interner_.view(callee.name);
  if (name != "is_defined" && name != "get_define_int" && name != "get_define_string") {
    return std::nullopt;
  }
  if (!unit_uses_comptime()) return std::nullopt;
  if (call.args.size() != 1) {
    manifest_error_reported_ = true;
    error(call.span, DiagId::SemaArgumentCount,
          "'" + std::string(name) + "' expects one define-name argument");
    return std::nullopt;
  }
  const auto define_name = define_name_arg(*call.args[0]);
  if (!define_name.has_value()) {
    manifest_error_reported_ = true;
    return std::nullopt;
  }
  bool defined = false;
  std::string value;
  if (comptime_defines_ != nullptr) {
    const auto found = comptime_defines_->find(*define_name);
    if (found != comptime_defines_->end()) {
      defined = true;
      value = found->second;
    }
  }
  ManifestConstant constant;
  if (name == "is_defined") {
    constant.type = types_.bool_type();
    constant.kind = ManifestConstant::Kind::Bool;
    constant.integer = defined ? 1 : 0;
    return constant;
  }
  if (name == "get_define_string") {
    constant.type = string_type_;
    constant.kind = ManifestConstant::Kind::String;
    constant.literal = &call;
    return constant;
  }
  constant.type = types_.long_type();
  constant.kind = ManifestConstant::Kind::Integer;
  if (defined) {
    const auto parsed = parse_define_long(value);
    if (!parsed.has_value()) {
      manifest_error_reported_ = true;
      error(call.span, DiagId::SemaInvalidOperand,
            "define '" + *define_name + "' is not a valid 'long' literal");
      return std::nullopt;
    }
    constant.integer = *parsed;
  }
  return constant;
}

std::optional<TypeId> HirBuilder::sizeof_operand_type(const ast::Expr& expr) {
  if (expr.kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
    // A generic type parameter stands for its instantiated type (`sizeof(T)`).
    if (const auto bound = type_bindings_.find(identifier.name);
        bound != type_bindings_.end()) {
      return bound->second;
    }
    if (const auto type = peek_type(interner_.view(identifier.name)); type.has_value()) {
      return type;
    }
    if (const auto alias = find_alias(interner_.view(identifier.name), expr.span);
        alias.has_value()) {
      return expand_alias(*alias, {}, {}, expr.span);
    }
  }
  return guess_expr_type(expr);
}

std::optional<TypeId> HirBuilder::named_builtin_type(std::string_view name) {
  if (name == "IndexError") return types_.index_error_type();
  if (name == "NullReferenceError") return types_.null_reference_error_type();
  if (name == "TypeCastError") return types_.type_cast_error_type();
  if (name == "WeakExpiredError") return types_.weak_error_type();
  if (name == "BorrowConflictError") return types_.borrow_conflict_error_type();
  if (name == "InvalidOperationError") return types_.invalid_operation_error_type();
  if (name == "ArithmeticError") return types_.arithmetic_error_type();
  if (name == "OutOfMemoryError") return types_.out_of_memory_error_type();
  if (name == "ThreadStartError") return types_.thread_start_error_type();
  if (name == "Error") return types_.error_interface_type();
  if (name == "Exception") return types_.exception_interface_type();
  return types_.builtin_from(name);
}

std::optional<TypeId> HirBuilder::peek_type(std::string_view name) {
  if (const auto type = comptime_enum_type(name); type.has_value()) return type;
  // `String` is the prelude type; a user declaration may not shadow it.
  if (name == "String" && string_type_.valid()) return string_type_;
  if (const auto builtin = named_builtin_type(name); builtin.has_value()) return builtin;
  const auto found = type_symbols_.find(interner_.intern(name));
  if (found == type_symbols_.end()) return std::nullopt;
  std::optional<TypeId> result;
  for (const TypeSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    if (symbol.unit == current_unit_) return symbol.type;
    if (result.has_value()) return std::nullopt;  // ambiguous
    result = symbol.type;
  }
  return result;
}

std::optional<TypeId> HirBuilder::find_type(std::string_view name, Span span) {
  if (const auto type = comptime_enum_type(name); type.has_value()) return type;
  if (name == "String" && string_type_.valid()) return string_type_;
  const auto found = type_symbols_.find(interner_.intern(name));
  if (found != type_symbols_.end()) {
    std::optional<TypeId> result;
    for (const TypeSymbol& symbol : found->second) {
      if (!can_see(symbol.unit, symbol.visibility) &&
          !closure_visible(current_unit_, symbol.unit, name)) {
        continue;
      }
      if (symbol.unit == current_unit_) return symbol.type;
      if (result.has_value()) {
        error(span, DiagId::SemaDuplicateName, "ambiguous type name '" + std::string(name) + "'");
        return std::nullopt;
      }
      result = symbol.type;
    }
    if (result.has_value()) return result;
  }
  error(span, DiagId::SemaUnknownType, "unknown type '" + std::string(name) + "'");
  return std::nullopt;
}

std::optional<FuncId> HirBuilder::string_static_method(std::string_view name) {
  if (!string_type_.valid()) return std::nullopt;
  const auto found =
      static_method_ids_.find(method_key(string_type_, interner_.intern(name)));
  if (found == static_method_ids_.end()) return std::nullopt;
  return found->second;
}

void HirBuilder::resolve_string_contract() {
  if (string_contract_resolved_) return;
  string_contract_resolved_ = true;
  if (!string_type_.valid()) return;
  string_factory_ = string_static_method("__from_static").value_or(FuncId{});
  string_format_int_ = string_static_method("__format_int").value_or(FuncId{});
  string_format_uint_ = string_static_method("__format_uint").value_or(FuncId{});
  string_format_float_ = string_static_method("__format_float").value_or(FuncId{});
  string_pad_ = string_static_method("__pad").value_or(FuncId{});
  const auto check = [&](FuncId id, std::string_view name,
                         const std::vector<TypeId>& expected) {
    if (!id.valid()) {
      error(string_decl_span_, DiagId::SemaUnknownName,
            "the prelude 'String' must declare '" + std::string(name) + "'");
      return;
    }
    const hir::HirFunction& function = unit_.function(id);
    bool matches = function.params.size() == expected.size() &&
                   types_.unqualified(function.return_type) == string_type_;
    for (std::size_t i = 0; matches && i < expected.size(); ++i) {
      matches = types_.const_compatible(
          function.locals[function.params[i].value()].type, expected[i]);
    }
    if (!matches) {
      error(string_decl_span_, DiagId::SemaTypeMismatch,
            "the prelude 'String." + std::string(name) +
                "' has an incompatible signature");
    }
  };
  const TypeId character = types_.char_type();
  const TypeId byte_pointer = types_.pointer_to(character);
  const TypeId isize = types_.isize_type();
  const TypeId integer = types_.int_type();
  const TypeId boolean = types_.bool_type();
  check(string_factory_, "__from_static", {byte_pointer, isize});
  check(string_format_int_, "__format_int",
        {types_.long_type(), integer, boolean, isize, boolean, boolean});
  check(string_format_uint_, "__format_uint",
        {types_.ulong_type(), integer, boolean, isize, boolean, boolean});
  check(string_format_float_, "__format_float",
        {types_.double_type(), character, integer, isize, boolean});
  check(string_pad_, "__pad", {string_type_, isize, character, integer});
}

HirExprId HirBuilder::build_string_literal(std::string_view bytes, Span span) {
  if (!string_type_.valid()) {
    error(span, DiagId::SemaUnknownType,
          "a string literal requires the prelude type 'String'");
    return make_error(span);
  }
  resolve_string_contract();
  if (!string_factory_.valid() || string_factory_.value() >= unit_.function_count()) {
    return make_error(span);
  }
  return unit_.add_expr(
      string_type_, span,
      hir::HirStringLiteral{interner_.intern(bytes), string_factory_});
}

void HirBuilder::declare_enums() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::EnumDecl* declaration : programs_[unit]->enums) {
    const std::string name(interner_.view(declaration->name));
    const ast::Visibility visibility = effective_visibility(declaration->visibility);
    bool duplicate = false;
    if (const auto found = type_symbols_.find(declaration->name);
        found != type_symbols_.end()) {
      for (const TypeSymbol& symbol : found->second) {
        if (symbol.unit == current_unit_) duplicate = true;
      }
    }
    if (duplicate) {
      error(declaration->span, DiagId::SemaDuplicateName, "duplicate type '" + name + "'");
      continue;
    }
    std::vector<std::pair<std::string, std::int64_t>> variants;
    std::unordered_map<std::string, bool> seen;
    std::int64_t next = 0;
    for (const ast::EnumVariantDecl& variant : declaration->variants) {
      const std::string variant_name(interner_.view(variant.name));
      if (!seen.emplace(variant_name, true).second) {
        error(variant.span, DiagId::SemaDuplicateName,
              "duplicate enum variant '" + variant_name + "' in '" + name + "'");
        continue;
      }
      const std::int64_t value = variant.has_value ? variant.value : next;
      if (value < std::numeric_limits<std::int32_t>::min() ||
          value > std::numeric_limits<std::int32_t>::max()) {
        error(variant.span, DiagId::SemaLiteralRange,
              "enum value is outside the 'int' range");
      }
      variants.emplace_back(variant_name, value);
      // Keep an out-of-range enumerator diagnosable without overflowing the
      // compiler's signed next-value counter at INT64_MAX.
      next = value == std::numeric_limits<std::int64_t>::max() ? value : value + 1;
    }
    const TypeId type = types_.enum_type(type_key(current_unit_, name, visibility), name,
                                         variants);
    type_symbols_[declaration->name].push_back({type, current_unit_, visibility});
    }
  }
}

bool HirBuilder::storage_type_complete(TypeId type) const {
  if (types_.is_const(type)) return storage_type_complete(types_.unqualified(type));
  switch (types_.kind(type)) {
    case TypeKind::Array: return storage_type_complete(types_.info(type).element);
    case TypeKind::Struct:
    case TypeKind::Union: return types_.is_complete(type);
    default: return true;
  }
}

bool HirBuilder::validate_layout(const std::vector<StructFieldSpec>& fields,
                                 ast::LayoutSpec layout, Span span) {  if (layout.align == 0) return true;
  const std::uint32_t value = layout.align;
  if (value == 0 || (value & (value - 1)) != 0 || value > 65536) {
    error(span, DiagId::SemaTypeMismatch, "'align(N)' requires a power of two up to 65536");
    return false;
  }
  if (!layout.packed) {
    std::uint32_t natural = 1;
    for (const StructFieldSpec& field : fields) {
      natural = std::max(natural, types_.info(field.type).align);
    }
    if (value < natural) {
      error(span, DiagId::SemaTypeMismatch,
            "'align(N)' must not be smaller than the natural alignment");
      return false;
    }
  }
  return true;
}

bool HirBuilder::packed_safe(TypeId type) const {
  if (!types_.valid(type)) return false;
  type = types_.unqualified(type);
  switch (types_.kind(type)) {
    case TypeKind::Error:
    case TypeKind::Void:
    case TypeKind::Null:
    case TypeKind::Bool:
    case TypeKind::Byte:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::UShort:
    case TypeKind::Int:
    case TypeKind::UInt:
    case TypeKind::Long:
    case TypeKind::ULong:
    case TypeKind::Float:
    case TypeKind::Double:
    case TypeKind::USize:
    case TypeKind::ISize:
    case TypeKind::Enum:
    case TypeKind::Pointer:
    case TypeKind::FunctionPointer: return true;
    case TypeKind::Array: return packed_safe(types_.info(type).element);
    case TypeKind::Struct:
    case TypeKind::Union: {
      if (!types_.is_complete(type)) return false;
      const TypeInfo& info = types_.info(type);
      if (info.explicit_align && info.align > 1) return false;
      // Managed fields (RC/class/interface/delegate/weak) or user lifecycle hooks make the
      // aggregate unsafe to pack.
      if (types_.needs_lifecycle(type)) return false;
      if (dtor_ids_.contains(type.value()) || copy_ctor_ids_.contains(type.value()) ||
          move_ctor_ids_.contains(type.value()) ||
          copy_assign_ids_.contains(type.value()) ||
          move_assign_ids_.contains(type.value())) {
        return false;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!packed_safe(field.type)) return false;
      }
      return true;
    }
    default: return false;
  }
}

void HirBuilder::validate_packed_fields(const std::vector<StructFieldSpec>& fields,
                                        bool packed, bool is_union, Span span) {
  if (!packed && !is_union) return;
  for (const StructFieldSpec& field : fields) {
    if (packed_safe(field.type)) continue;
    const std::string type_name(types_.name(types_.unqualified(field.type)));
    if (is_union) {
      error(span, DiagId::SemaTypeMismatch,
            "union member '" + field.name + "' has a non-packed-safe type '" + type_name +
                "'");
    } else {
      error(span, DiagId::SemaTypeMismatch,
            "packed field '" + field.name + "' has a non-packed-safe type '" + type_name +
                "'");
    }
  }
}

bool HirBuilder::class_conforms(TypeId concrete, TypeId interface_type) const {
  const auto found = class_interfaces_.find(concrete.value());
  return found != class_interfaces_.end() &&
         std::find(found->second.begin(), found->second.end(), interface_type) !=
             found->second.end();
}

std::optional<std::uint32_t> HirBuilder::variant_alt(TypeId type,
                                                    std::string_view name) const {
  if (!types_.is_variant(type)) return std::nullopt;
  const TypeInfo& info = types_.info(type);
  for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
    if (info.alternatives[i].name == name) {
      return static_cast<std::uint32_t>(i);
    }
  }
  return std::nullopt;
}

bool HirBuilder::is_throwable(TypeId type) const {
  if (!types_.is_class(type)) return false;
  return class_conforms(type, types_.error_interface_type()) ||
         class_conforms(type, types_.exception_interface_type());
}

bool HirBuilder::requires_unsafe_read(TypeId type) const {
  switch (types_.kind(type)) {
    case TypeKind::Bool:
    case TypeKind::Enum:
    case TypeKind::Pointer:
    case TypeKind::Null: return true;
    case TypeKind::Array: return requires_unsafe_read(types_.info(type).element);
    case TypeKind::Struct:
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (requires_unsafe_read(field.type)) return true;
      }
      return false;
    default: return false;
  }
}

void HirBuilder::check_union_field_read(const hir::HirPlace& place, Span span) {
  TypeId type = current_->locals[place.local.value()].type;
  for (const hir::HirProjection& projection : place.projections) {
    if (projection.kind == hir::HirProjection::Kind::Index ||
        projection.kind == hir::HirProjection::Kind::PtrIndex) {
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::Deref) {
      if (!types_.is_class(type)) type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::VariantTag) {
      type = types_.int_type();
    } else if (projection.kind == hir::HirProjection::Kind::VariantPayload) {
      const TypeInfo& info = types_.info(type);
      type = projection.field < info.alternatives.size() &&
                     projection.payload_index <
                         info.alternatives[projection.field].payload.size()
                 ? info.alternatives[projection.field].payload[projection.payload_index]
                 : types_.error_type();
    } else {
      if (types_.kind(type) == TypeKind::Union) {
        const TypeInfo& info = types_.info(type);
        if (projection.field < info.fields.size() &&
            requires_unsafe_read(info.fields[projection.field].type) && unsafe_depth_ == 0) {
          error(span, DiagId::SemaUnsafeRequired,
                "reading this union member requires an 'unsafe' block");
        }
      }
      const TypeInfo& info = types_.info(type);
      type = projection.field < info.fields.size() ? info.fields[projection.field].type
                                                    : types_.error_type();
    }
  }
}

void HirBuilder::declare_union_names() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::UnionDecl* declaration : programs_[unit]->unions) {
      const std::string name(interner_.view(declaration->name));
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      bool duplicate = false;
      if (const auto found = type_symbols_.find(declaration->name);
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_) duplicate = true;
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName, "duplicate type '" + name + "'");
        continue;
      }
      const TypeId type =
          types_.declare_union(type_key(current_unit_, name, visibility), name);
      type_symbols_[declaration->name].push_back({type, current_unit_, visibility});
      pending_unions_.push_back({declaration, current_unit_, type});
    }
  }
}

void HirBuilder::complete_union_body(const PendingUnion& entry) {
  const ast::UnionDecl* declaration = entry.declaration;
  current_unit_ = entry.unit;
  const std::string name(interner_.view(declaration->name));
  std::vector<StructFieldSpec> fields;
  std::unordered_map<std::string, bool> seen;
  for (const ast::FieldDecl& field : declaration->fields) {
    if (!field.name.valid()) continue;
    const std::string field_name(interner_.view(field.name));
    if (!seen.emplace(field_name, true).second) {
      error(field.span, DiagId::SemaDuplicateName,
            "duplicate union member '" + field_name + "' in '" + name + "'");
      continue;
    }
    TypeId type = field.type != nullptr ? lower_type(*field.type) : types_.error_type();
    if (types_.is_void(type)) {
      error(field.span, DiagId::SemaVoidValue, "union member cannot have type 'void'");
      type = types_.error_type();
    }
    if (!storage_type_complete(type)) {
      error(field.span, DiagId::SemaTypeMismatch,
            "union member '" + field_name + "' has incomplete type '" +
                std::string(types_.name(types_.unqualified(type))) + "'");
      type = types_.error_type();
    }
    fields.push_back({field_name, type, field.is_private, false, field.is_const});
  }
  validate_layout(fields, declaration->layout, declaration->span);
  validate_packed_fields(fields, declaration->layout.packed, /*is_union=*/true,
                         declaration->span);
  types_.complete_union(entry.type, fields, declaration->layout.packed,
                        declaration->layout.align);
  if (!types_.layout_valid(entry.type)) {
    error(declaration->span, DiagId::SemaTypeMismatch,
          "union layout exceeds the supported size representation");
  }
}

void HirBuilder::declare_variants() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::VariantDecl* declaration : programs_[unit]->variants) {
    const std::string name(interner_.view(declaration->name));
    const ast::Visibility visibility = effective_visibility(declaration->visibility);
    if (!declaration->type_params.empty()) {
      if (generic_decls_.contains(name) || generic_variant_decls_.contains(name)) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate generic type '" + name + "'");
        continue;
      }
      generic_variant_decls_.emplace(name, GenericVariantDecl{declaration, current_unit_});
      continue;
    }
    bool duplicate = false;
    if (const auto found = type_symbols_.find(declaration->name);
        found != type_symbols_.end()) {
      for (const TypeSymbol& symbol : found->second) {
        if (symbol.unit == current_unit_) duplicate = true;
      }
    }
    if (duplicate) {
      error(declaration->span, DiagId::SemaDuplicateName, "duplicate type '" + name + "'");
      continue;
    }
    std::vector<VariantAlt> alternatives;
    std::unordered_map<std::string, bool> seen;
    for (const ast::VariantAltDecl& alt : declaration->alternatives) {
      const std::string alt_name(interner_.view(alt.name));
      if (!seen.emplace(alt_name, true).second) {
        error(alt.span, DiagId::SemaDuplicateName,
              "duplicate alternative '" + alt_name + "' in '" + name + "'");
        continue;
      }
      VariantAlt lowered;
      lowered.name = alt_name;
      for (const ast::TypeExpr* payload : alt.payload) {
        TypeId type = payload != nullptr ? lower_type(*payload) : types_.error_type();
        if (types_.is_void(type)) {
          error(alt.span, DiagId::SemaVoidValue, "variant payload cannot have type 'void'");
          type = types_.error_type();
        }
        if (!storage_type_complete(type)) {
          error(alt.span, DiagId::SemaTypeMismatch,
                "variant payload has incomplete type '" +
                    std::string(types_.name(types_.unqualified(type))) + "'");
          type = types_.error_type();
        }
        lowered.payload.push_back(type);
      }
      alternatives.push_back(std::move(lowered));
    }
    if (alternatives.size() < 2) {
      error(declaration->span, DiagId::SemaTypeMismatch,
            "a variant needs at least two alternatives");
    }
    const TypeId type =
        types_.variant_type(type_key(current_unit_, name, visibility), name, alternatives);
    if (!types_.layout_valid(type)) {
      error(declaration->span, DiagId::SemaTypeMismatch,
            "variant payload layout exceeds the supported offset or size representation");
    }
    type_symbols_[declaration->name].push_back({type, current_unit_, visibility});
    }
  }
}

void HirBuilder::declare_interfaces() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::InterfaceDecl* declaration : programs_[unit]->interfaces) {
    const std::string name(interner_.view(declaration->name));
    const ast::Visibility visibility = effective_visibility(declaration->visibility);
    for (const ast::InterfaceMethodDecl& method : declaration->methods) {
      (void)validate_default_arguments(method.params, false, method.span);
      if (!declaration->type_params.empty() && method.is_static && method.is_operator) {
        bool has_self = false;
        for (const ast::Param& param : method.params) {
          if (param.type != nullptr && param.type->kind == ast::NodeKind::NamedType &&
              interner_.view(static_cast<const ast::NamedType&>(*param.type).name) ==
                  "Self") {
            has_self = true;
          }
        }
        if (!has_self) {
          error(method.span, DiagId::SemaTypeMismatch,
                "a static interface operator must take at least one Self operand");
        }
      }
    }
    if (!declaration->type_params.empty()) {
      if (generic_interfaces_.contains(name)) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate generic interface '" + name + "'");
        continue;
      }
      generic_interfaces_.emplace(name, std::pair<const ast::InterfaceDecl*, std::uint32_t>{
                                             declaration, current_unit_});
      continue;
    }
    bool duplicate = false;
    if (const auto found = type_symbols_.find(declaration->name);
        found != type_symbols_.end()) {
      for (const TypeSymbol& symbol : found->second) {
        if (symbol.unit == current_unit_) duplicate = true;
      }
    }
    if (duplicate) {
      error(declaration->span, DiagId::SemaDuplicateName, "duplicate type '" + name + "'");
      continue;
    }
    const TypeId type =
        types_.interface_type(type_key(current_unit_, name, visibility), name);
    type_symbols_[declaration->name].push_back({type, current_unit_, visibility});
    interface_decls_.emplace(name, std::pair<const ast::InterfaceDecl*, std::uint32_t>{
                                       declaration, current_unit_});
    all_interfaces_.emplace_back(type, declaration);
    if (declaration->is_sealed) sealed_interfaces_.insert(type.value());
    }
  }

  for (const auto& [interface_type, declaration] : all_interfaces_) {
    const std::uint32_t saved_unit = current_unit_;
    const auto owner = interface_decls_.find(std::string(interner_.view(declaration->name)));
    if (owner == interface_decls_.end()) {
      current_unit_ = saved_unit;
      continue;
    }
    current_unit_ = owner->second.second;
    std::vector<TypeId> supers;
    for (const ast::TypeExpr* super : declaration->supers) {
      const TypeId lowered = super != nullptr ? lower_type(*super) : types_.error_type();
      if (types_.is_error(lowered)) continue;
      if (!types_.is_interface(lowered)) {
        error(super->span, DiagId::SemaTypeMismatch,
              "an interface can only inherit from interfaces");
        continue;
      }
      supers.push_back(lowered);
    }
    // A sealed interface's direct sub-interfaces must be sealed (S09.3.R01.6).
    for (TypeId super : supers) {
      if (sealed_interfaces_.contains(super.value()) && !declaration->is_sealed) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a sub-interface of a sealed interface must be sealed");
      }
    }
    interface_supers_[interface_type.value()] = std::move(supers);
    current_unit_ = saved_unit;
  }
  validate_interface_hierarchy();
}

void HirBuilder::validate_interface_hierarchy() {
  const bool saved_allow_self = allow_self_in_types_;
  allow_self_in_types_ = true;
  for (const auto& [interface_type, declaration] : all_interfaces_) {
    std::vector<TypeId> supers;
    collect_supers(interface_type, supers);
    std::unordered_set<InternedString> seen;
    for (const ast::InterfaceMethodDecl& method : declaration->methods) {
      if (!method.is_operator && !seen.insert(method.name).second) {
        error(method.span, DiagId::SemaDuplicateName,
              "duplicate interface method '" +
                  std::string(interner_.view(method.name)) + "'");
      }
      if (method.is_static) {
        if (method.is_virtual || method.is_override || method.is_final) {
          error(method.span, DiagId::SemaUnsupported,
                "a static interface member cannot be virtual, override, or final");
        }
        if (method.is_operator && method.body != nullptr) {
          error(method.span, DiagId::SemaUnsupported,
                "a static interface operator cannot have a default body");
        }
        if (method.is_operator) {
          bool has_self = false;
          for (const ast::Param& param : method.params) {
            if (param.type != nullptr &&
                param.type->kind == ast::NodeKind::NamedType &&
                interner_.view(static_cast<const ast::NamedType&>(*param.type).name) ==
                    "Self") {
              has_self = true;
            }
          }
          if (!has_self) {
            error(method.span, DiagId::SemaTypeMismatch,
                  "a static interface operator must take at least one Self operand");
          }
        }
      }
      if (method.is_final && !method.is_override) {
        error(method.span, DiagId::SemaUnsupported,
              "'final' requires 'override' on an interface method");
      }
      if (method.is_final && method.body == nullptr) {
        error(method.span, DiagId::SemaUnsupported,
              "'final override' requires a default method body");
      }
      const InterfaceSig* inherited = nullptr;
      for (TypeId super : supers) {
        const std::vector<InterfaceSig>* signatures = interface_signatures(super);
        if (signatures == nullptr) continue;
        for (const InterfaceSig& signature : *signatures) {
          if (signature.name == method.name) {
            inherited = &signature;
            break;
          }
        }
        if (inherited != nullptr) break;
      }
      if (method.is_override) {
        if (inherited == nullptr) {
          error(method.span, DiagId::SemaUnknownName,
                "'override' has no matching inherited interface method");
        } else if (inherited->is_final) {
          error(method.span, DiagId::SemaUnsupported,
                "cannot override a 'final' interface method");
        }
      } else if (inherited != nullptr) {
        if (inherited->is_virtual) {
          error(method.span, DiagId::SemaUnsupported,
                "redeclaring an inherited interface method requires 'override'");
        } else if (!method.is_static && !inherited->is_static) {
          error(method.span, DiagId::SemaDuplicateName,
                "new interface method conflicts with an inherited non-virtual method");
        }
        // A static member may be redeclared by a child interface as an explicit
        // default resolution (decision 86).
      }
    }
  }
  allow_self_in_types_ = saved_allow_self;
}

void HirBuilder::collect_supers(TypeId interface_type, std::vector<TypeId>& out) const {
  const auto found = interface_supers_.find(interface_type.value());
  if (found == interface_supers_.end()) return;
  for (TypeId super : found->second) {
    if (std::find(out.begin(), out.end(), super) != out.end()) continue;
    out.push_back(super);
    collect_supers(super, out);
  }
}

const std::vector<HirBuilder::InterfaceSig>* HirBuilder::interface_signatures(
    TypeId interface_type) {
  const auto cached = interface_sigs_.find(interface_type.value());
  if (cached != interface_sigs_.end()) return &cached->second;
  if (interface_type == types_.error_interface_type() ||
      interface_type == types_.exception_interface_type()) {
    auto& empty = interface_sigs_[interface_type.value()];
    return &empty;
  }
  const auto found = interface_decls_.find(std::string(types_.name(interface_type)));
  if (found == interface_decls_.end()) return nullptr;

  const std::uint32_t saved_unit = current_unit_;
  current_unit_ = found->second.second;
  std::vector<InterfaceSig> signatures;
  const auto same_signature = [](const InterfaceSig& left, const InterfaceSig& right) {
    if (left.name != right.name) return false;
    if (left.is_static != right.is_static) return false;
    if (!left.is_operator) return true;
    return left.params == right.params && left.return_type == right.return_type &&
           left.is_const == right.is_const;
  };
  std::vector<TypeId> supers;
  collect_supers(interface_type, supers);
  for (TypeId super : supers) {
    if (super == interface_type) continue;
    if (const std::vector<InterfaceSig>* inherited = interface_signatures(super);
        inherited != nullptr) {
      for (const InterfaceSig& signature : *inherited) {
        if (std::none_of(signatures.begin(), signatures.end(),
                         [&](const InterfaceSig& existing) {
                           return same_signature(existing, signature);
                         })) {
          signatures.push_back(signature);
        }
      }
    }
  }
  const bool saved_allow_self = allow_self_in_types_;
  allow_self_in_types_ = true;
  for (const ast::InterfaceMethodDecl& method : found->second.first->methods) {
    (void)validate_default_arguments(method.params, false, method.span);
    const auto saved_method_bindings = type_bindings_;
    const auto saved_method_values = value_bindings_;
    for (std::size_t i = 0; i < method.type_params.size(); ++i) {
      if (i < method.value_params.size() && method.value_params[i]) {
        value_bindings_[method.type_params[i]] = 0;
      } else {
        type_bindings_[method.type_params[i]] = types_.error_type();
      }
    }
    InterfaceSig signature;
    signature.name = method.name;
    signature.return_type = method.return_type != nullptr ? lower_type(*method.return_type)
                                                          : types_.void_type();
    for (const ast::Param& param : method.params) {
      signature.params.push_back(param.type != nullptr ? lower_type(*param.type)
                                                       : types_.error_type());
    }
    for (const ast::Param& param : method.params) {
      if (param.mode == ast::ParamMode::Move) {
        error(param.span, DiagId::SemaUnsupported,
              "move parameters are not supported on interface members yet");
      }
      signature.param_names.push_back(param.name);
      signature.param_modes.push_back(param_mode(param.mode));
    }
    signature.type_params = method.type_params;
    signature.type_constraints = method.type_constraints;
    signature.value_params = method.value_params;
    signature.is_const = method.is_const;
    signature.is_static = method.is_static;
    signature.is_virtual = !method.is_static && (method.is_virtual || method.body == nullptr);
    signature.is_final = method.is_final;
    signature.returns_ref = method.returns_ref;
    signature.returns_const_ref = method.returns_const_ref;
    if (!method.is_static && signature.is_const && signature.returns_ref &&
        !signature.returns_const_ref) {
      error(method.span, DiagId::SemaConstAssignment,
            "a const interface method must return a const ref, not a mutable ref");
    }
    signature.is_operator = method.is_operator;
    signature.operator_symbol = method.operator_symbol;
    signature.declaration = &method;
    if (method.is_static) {
      if (method.is_operator && method.body != nullptr) {
        error(method.span, DiagId::SemaUnsupported,
              "a static interface operator cannot have a default body");
      }
      if (method.is_const) {
        error(method.span, DiagId::SemaUnsupported,
              "a static interface member cannot be const");
      }
      if (method.is_operator) {
        if (method.params.size() != 2) {
          error(method.span, DiagId::SemaArgumentCount,
                "a static interface binary operator must take exactly two parameters");
        }
        bool has_self = false;
        for (TypeId param : signature.params) {
          has_self = has_self || param == types_.self_type();
        }
        if (!has_self) {
          error(method.span, DiagId::SemaTypeMismatch,
                "a static interface operator must take at least one Self operand");
        }
        for (const ast::Param& param : method.params) {
          if (param.mode == ast::ParamMode::Ref ||
              param.mode == ast::ParamMode::MoveRef ||
              param.mode == ast::ParamMode::Move) {
            error(param.span, DiagId::SemaUnsupported,
                  "operator parameters must be by value or const ref");
          }
        }
        const std::string_view symbol = interner_.view(signature.operator_symbol);
        const bool comparison = symbol == "==" || symbol == "!=" || symbol == "<" ||
                                symbol == "<=" || symbol == ">" || symbol == ">=";
        if (comparison && !types_.is_error(signature.return_type) &&
            !types_.is_bool(signature.return_type)) {
          error(method.span, DiagId::SemaTypeMismatch,
                "a comparison operator must return bool");
        }
        if (!comparison && !types_.is_error(signature.return_type) &&
            types_.is_void(signature.return_type)) {
          error(method.span, DiagId::SemaTypeMismatch,
                "a binary operator must return a value");
        }
      }
    }
    for (const InterfaceSig& existing : signatures) {
      if (existing.name == signature.name && existing.is_static != signature.is_static) {
        error(method.span, DiagId::SemaDuplicateName,
              "interface member '" + std::string(interner_.view(signature.name)) +
                  "' cannot be both static and instance");
        break;
      }
    }
    const auto existing = std::find_if(
        signatures.begin(), signatures.end(),
        [&](const InterfaceSig& candidate) {
          return same_signature(candidate, signature);
        });
    if (existing != signatures.end()) {
      *existing = std::move(signature);
    } else {
      signatures.push_back(std::move(signature));
    }
    type_bindings_ = saved_method_bindings;
    value_bindings_ = saved_method_values;
  }
  allow_self_in_types_ = saved_allow_self;
  current_unit_ = saved_unit;
  auto& entry = interface_sigs_[interface_type.value()];
  entry = std::move(signatures);
  return &entry;
}

const std::vector<HirBuilder::InterfaceSig>* HirBuilder::dispatchable_signatures(
    TypeId interface_type) {
  if (const auto cached = dispatchable_sigs_.find(interface_type.value());
      cached != dispatchable_sigs_.end()) {
    return &cached->second;
  }
  const std::vector<InterfaceSig>* all = interface_signatures(interface_type);
  if (all == nullptr) return nullptr;
  const auto mentions_self = [&](const auto& self, TypeId type,
                                 int depth) -> bool {
    if (!types_.valid(type) || depth > 8) return false;
    if (type == types_.self_type()) return true;
    switch (types_.kind(type)) {
      case TypeKind::Pointer:
      case TypeKind::Array: return self(self, types_.info(type).element, depth + 1);
      case TypeKind::Variant:
        for (const VariantAlt& alt : types_.info(type).alternatives) {
          for (TypeId payload : alt.payload) {
            if (self(self, payload, depth + 1)) return true;
          }
        }
        return false;
      case TypeKind::FunctionPointer:
      case TypeKind::Delegate:
        if (self(self, types_.info(type).element, depth + 1)) return true;
        for (const StructField& field : types_.info(type).fields) {
          if (self(self, field.type, depth + 1)) return true;
        }
        return false;
      case TypeKind::Struct:
      case TypeKind::Union:
      case TypeKind::Class:
        for (const StructField& field : types_.info(type).fields) {
          if (self(self, field.type, depth + 1)) return true;
        }
        return false;
      default: return false;
    }
  };
  std::vector<InterfaceSig> filtered;
  for (const InterfaceSig& signature : *all) {
    if (signature.is_static) continue;
    bool mentions = mentions_self(mentions_self, signature.return_type, 0);
    for (TypeId param : signature.params) {
      mentions = mentions || mentions_self(mentions_self, param, 0);
    }
    if (!mentions) filtered.push_back(signature);
  }
  auto& entry = dispatchable_sigs_[interface_type.value()];
  entry = std::move(filtered);
  return &entry;
}

void HirBuilder::check_conformance() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::StructDecl* declaration : programs_[unit]->structs) {
      if (!declaration->type_params.empty()) continue;  // conformance is per instance
      std::unordered_set<std::uint32_t> seen;
      std::vector<TypeId> conformed;
      TypeId owner_type = types_.error_type();
      if (const auto symbols = type_symbols_.find(declaration->name);
          symbols != type_symbols_.end()) {
        for (const TypeSymbol& symbol : symbols->second) {
          if (symbol.unit == current_unit_) owner_type = symbol.type;
        }
      }
      std::vector<const ast::TypeExpr*> interface_exprs;
      interface_exprs.insert(interface_exprs.end(), declaration->interfaces.begin(),
                             declaration->interfaces.end());
      if (const auto extended = extensions_.find(owner_type.value());
          extended != extensions_.end()) {
        interface_exprs.insert(interface_exprs.end(), extended->second.begin(),
                               extended->second.end());
      }
      if (interface_exprs.empty()) continue;
      for (const ast::TypeExpr* interface_expr : interface_exprs) {
        if (interface_expr == nullptr) continue;
        const TypeId interface_type = lower_type(*interface_expr);
        if (types_.is_error(interface_type)) continue;
        if (!types_.is_interface(interface_type)) {
          error(interface_expr->span, DiagId::SemaTypeMismatch,
                "'" + type_name(interface_type) + "' is not an interface");
          continue;
        }
        if (!seen.insert(interface_type.value()).second) {
          error(interface_expr->span, DiagId::SemaDuplicateName,
                "duplicate conformance to '" + type_name(interface_type) + "'");
          continue;
        }
        conformed.push_back(interface_type);
        std::vector<TypeId> inherited;
        collect_supers(interface_type, inherited);
        for (TypeId super : inherited) {
          if (std::find(conformed.begin(), conformed.end(), super) == conformed.end()) {
            conformed.push_back(super);
          }
        }
        const bool builtin_root = interface_type == types_.error_interface_type() ||
                                  interface_type == types_.exception_interface_type();
        if (builtin_root) continue;
        const ast::InterfaceDecl* interface_decl = nullptr;
        std::pair<const ast::InterfaceDecl*, std::uint32_t> found_decl;
        bool has_decl = false;
        if (const auto found =
                interface_decls_.find(std::string(types_.name(interface_type)));
            found != interface_decls_.end()) {
          found_decl = found->second;
          has_decl = true;
        } else if (const auto found =
                       interface_instance_decls_.find(interface_type.value());
                   found != interface_instance_decls_.end()) {
          found_decl = found->second;
          has_decl = true;
        }
        if (has_decl) {
          interface_decl = found_decl.first;
          if (!can_see(found_decl.second,
                       effective_visibility(interface_decl->visibility))) {
            error(interface_expr->span, DiagId::SemaPrivateAccess,
                  "interface '" + type_name(interface_type) + "' is not visible here");
            interface_decl = nullptr;
          }
        }
        if (interface_decl == nullptr) {
          error(interface_expr->span, DiagId::SemaUnknownName,
                "missing interface declaration for '" +
                    type_name(interface_type) + "'");
          continue;
        }
        const std::vector<InterfaceSig>* required_sigs =
            interface_signatures(interface_type);
        if (required_sigs == nullptr) continue;
        for (const InterfaceSig& required : *required_sigs) {
          const auto matches_type = [&](TypeId required_type, TypeId actual) {
            return required_type == actual ||
                   (required_type == types_.self_type() && actual == owner_type);
          };
          const auto type_param_index =
              [](const std::vector<InternedString>& params,
                 const ast::TypeExpr* type) -> std::optional<std::size_t> {
            if (type == nullptr || type->kind != ast::NodeKind::NamedType) {
              return std::nullopt;
            }
            const auto& named = static_cast<const ast::NamedType&>(*type);
            for (std::size_t i = 0; i < params.size(); ++i) {
              if (params[i] == named.name) return i;
            }
            return std::nullopt;
          };
          const auto ast_type_matches = [&](const auto& self,
                                            const ast::TypeExpr* required_type,
                                            const std::vector<InternedString>& required_params,
                                            const ast::TypeExpr* actual_type,
                                            const std::vector<InternedString>& actual_params)
              -> bool {
            if (required_type == nullptr || actual_type == nullptr) {
              return required_type == actual_type;
            }
            if (const auto required_index =
                    type_param_index(required_params, required_type);
                required_index.has_value()) {
              const auto actual_index = type_param_index(actual_params, actual_type);
              return actual_index.has_value() && *actual_index == *required_index;
            }
            if (required_type->kind == ast::NodeKind::NamedType) {
              if (actual_type->kind != ast::NodeKind::NamedType) return false;
              const auto& required_named =
                  static_cast<const ast::NamedType&>(*required_type);
              const auto& actual_named = static_cast<const ast::NamedType&>(*actual_type);
              const std::string_view required_name = interner_.view(required_named.name);
              const std::string_view actual_name = interner_.view(actual_named.name);
              if (required_name == "Self") return actual_name == types_.name(owner_type);
              return required_name == actual_name;
            }
            if (required_type->kind == ast::NodeKind::GenericType) {
              if (actual_type->kind != ast::NodeKind::GenericType) return false;
              const auto& required_generic =
                  static_cast<const ast::GenericType&>(*required_type);
              const auto& actual_generic =
                  static_cast<const ast::GenericType&>(*actual_type);
              if (required_generic.name != actual_generic.name ||
                  required_generic.args.size() != actual_generic.args.size()) {
                return false;
              }
              for (std::size_t i = 0; i < required_generic.args.size(); ++i) {
                if (!self(self, required_generic.args[i], required_params,
                          actual_generic.args[i], actual_params)) {
                  return false;
                }
              }
              return true;
            }
            if (required_type->kind == ast::NodeKind::PointerType) {
              if (actual_type->kind != ast::NodeKind::PointerType) return false;
              return self(self,
                          static_cast<const ast::PointerType&>(*required_type).element,
                          required_params,
                          static_cast<const ast::PointerType&>(*actual_type).element,
                          actual_params);
            }
            if (required_type->kind == ast::NodeKind::ArrayType) {
              if (actual_type->kind != ast::NodeKind::ArrayType) return false;
              const auto& required_array =
                  static_cast<const ast::ArrayType&>(*required_type);
              const auto& actual_array = static_cast<const ast::ArrayType&>(*actual_type);
              return required_array.rank == actual_array.rank &&
                     self(self, required_array.element, required_params,
                          actual_array.element, actual_params);
            }
            if (required_type->kind == ast::NodeKind::FunctionType) {
              if (actual_type->kind != ast::NodeKind::FunctionType) return false;
              const auto& required_function =
                  static_cast<const ast::FunctionType&>(*required_type);
              const auto& actual_function =
                  static_cast<const ast::FunctionType&>(*actual_type);
              if (required_function.params.size() != actual_function.params.size()) {
                return false;
              }
              for (std::size_t i = 0; i < required_function.params.size(); ++i) {
                if (!self(self, required_function.params[i], required_params,
                          actual_function.params[i], actual_params)) {
                  return false;
                }
              }
              return self(self, required_function.return_type, required_params,
                          actual_function.return_type, actual_params);
            }
            return false;
          };
          if (required.is_static) {
            std::string required_signature =
                std::string(interner_.view(required.name)) + "(";
            for (std::size_t i = 0; i < required.params.size(); ++i) {
              if (i != 0) required_signature += ", ";
              required_signature += type_name(required.params[i]);
            }
            required_signature += ")";
            if (!types_.is_void(required.return_type)) {
              required_signature += " -> " + type_name(required.return_type);
            }
            const ast::FuncDecl* candidate = nullptr;
            bool matched = false;
            for (const ast::FuncDecl* method : declaration->methods) {
              if (!method->is_static_method || method->is_constructor ||
                  method->is_destructor || method->is_move_method || method->is_unsafe) {
                continue;
              }
              if (required.is_operator) {
                if (!method->is_operator ||
                    method->operator_symbol != required.operator_symbol) {
                  continue;
                }
              } else if (method->is_operator || method->name != required.name) {
                continue;
              }
              const bool generic_signature =
                  !required.type_params.empty() || !method->type_params.empty();
              if (generic_signature) {
                if (required.declaration == nullptr ||
                    required.type_params.size() != method->type_params.size() ||
                    required.value_params.size() != method->value_params.size() ||
                    required.declaration->params.size() != method->params.size()) {
                  continue;
                }
                bool same = ast_type_matches(
                    ast_type_matches, required.declaration->return_type,
                    required.type_params, method->return_type, method->type_params);
                same = same && method->returns_ref == required.returns_ref &&
                       method->returns_const_ref == required.returns_const_ref;
                for (std::size_t i = 0; same && i < method->params.size(); ++i) {
                  same = ast_type_matches(
                      ast_type_matches, required.declaration->params[i].type,
                      required.type_params, method->params[i].type,
                      method->type_params);
                  if (same && !required.is_operator) {
                    same = param_mode(method->params[i].mode) ==
                           required.param_modes[i];
                  }
                }
                if (same) {
                  if (method->is_private) {
                    error(method->span, DiagId::SemaPrivateAccess,
                          "static interface member '" +
                              std::string(interner_.view(required.name)) +
                              "' must be public");
                  }
                  candidate = method;
                  matched = true;
                  break;
                }
                continue;
              }
              if (candidate == nullptr) candidate = method;
              const TypeId actual_return =
                  method->return_type != nullptr ? lower_type(*method->return_type)
                                                 : types_.void_type();
              bool same = matches_type(required.return_type, actual_return) &&
                          method->returns_ref == required.returns_ref &&
                          method->returns_const_ref == required.returns_const_ref &&
                          method->params.size() == required.params.size() &&
                          method->params.size() == required.param_modes.size();
              for (std::size_t i = 0; same && i < required.params.size(); ++i) {
                const TypeId actual =
                    method->params[i].type != nullptr
                        ? lower_type(*method->params[i].type)
                        : types_.error_type();
                same = matches_type(required.params[i], actual);
                if (same && !required.is_operator) {
                  same = param_mode(method->params[i].mode) == required.param_modes[i];
                }
              }
              if (same) {
                if (method->is_private) {
                  error(method->span, DiagId::SemaPrivateAccess,
                        "static interface member '" +
                            std::string(interner_.view(required.name)) +
                            "' must be public");
                }
                candidate = method;
                matched = true;
                break;
              }
            }
            if (!matched) {
              if (required.declaration != nullptr &&
                  required.declaration->body != nullptr) {
                // The interface default is synthesized by
                // synthesize_interface_defaults after declaration conformance.
              } else if (candidate != nullptr) {
                error(candidate->span, DiagId::SemaTypeMismatch,
                      "missing static interface member overload '" +
                          required_signature + "'");
              } else {
                error(declaration->span, DiagId::SemaTypeMismatch,
                      "type '" + std::string(interner_.view(declaration->name)) +
                          "' does not implement static interface member '" +
                          required_signature + "'");
              }
            }
            continue;
          }
          const ast::FuncDecl* implementation = nullptr;
          for (const ast::FuncDecl* method : declaration->methods) {
            if (method->is_constructor || method->is_destructor ||
                method->is_move_method || method->is_unsafe ||
                method->name != required.name) {
              continue;
            }
            if (!required.is_operator) {
              implementation = method;
              break;
            }
            const TypeId actual_return =
                method->return_type != nullptr ? lower_type(*method->return_type)
                                               : types_.void_type();
            // A member `operator[]` has an implicit receiver; the contract may spell it as an
            // explicit leading `Self` parameter (S09.5).
            const bool implicit_receiver =
                required.is_operator && interner_.view(required.operator_symbol) == "[]" &&
                !required.params.empty() &&
                required.params[0] == types_.self_type();
            const std::size_t receiver_offset = implicit_receiver ? 1 : 0;
            bool operator_matches =
                matches_type(required.return_type, actual_return) &&
                method->is_const_method == required.is_const &&
                method->params.size() + receiver_offset == required.params.size();
            for (std::size_t i = receiver_offset; operator_matches && i < required.params.size();
                 ++i) {
              const TypeId actual =
                  method->params[i - receiver_offset].type != nullptr
                      ? lower_type(*method->params[i - receiver_offset].type)
                      : types_.error_type();
              operator_matches = matches_type(required.params[i], actual);
            }
            if (operator_matches) {
              implementation = method;
              break;
            }
          }
          if (implementation == nullptr) {
            const bool has_default = required.declaration != nullptr &&
                                     required.declaration->body != nullptr;
            const std::uint64_t key =
                required.is_operator ? method_key(owner_type, required.operator_symbol)
                                     : method_key(owner_type, required.name);
            bool already_synthesized = false;
            if (required.is_operator) {
              for (FuncId existing : operator_ids_[key]) {
                const hir::HirFunction& function = unit_.function(existing);
                if (function.params.size() != required.params.size() + 1) continue;
                bool same = function.is_const_method == required.is_const;
                for (std::size_t i = 0; same && i < required.params.size(); ++i) {
                  const TypeId required_type =
                      required.params[i] == types_.self_type() ? owner_type
                                                               : required.params[i];
                  same = function.locals[function.params[i + 1].value()].type ==
                         required_type;
                }
                if (same) {
                  already_synthesized = true;
                  break;
                }
              }
            } else {
              already_synthesized =
                  method_ids_.contains(key) && !is_extension_method(key);
            }
            if (has_default) {
              if (types_.is_error(owner_type)) continue;
              if (already_synthesized) {
                // A shared ancestor's default was already materialized through another path.
                continue;
              }
              {
                hir::HirFunction synthesized;
                if (required.is_operator) {
                  const std::uint32_t ordinal = operator_counts_[key]++;
                  synthesized.name = interner_.intern(
                      std::string(interner_.view(declaration->name)) + ".__op_" +
                      operator_tag(interner_.view(required.operator_symbol)) + "_" +
                      std::to_string(ordinal));
                } else {
                  synthesized.name = interner_.intern(
                      std::string(interner_.view(declaration->name)) + "." +
                      std::string(interner_.view(required.name)));
                }
                synthesized.return_type =
                    required.return_type == types_.self_type() ? owner_type
                                                               : required.return_type;
                synthesized.is_const_method = required.is_const;
                synthesized.returns_ref = required.returns_ref;
                synthesized.returns_const_ref = required.returns_const_ref;
                synthesized.is_operator = required.is_operator;
                synthesized.operator_symbol = required.operator_symbol;
                const LocalId this_local{0};
                const TypeId this_base = required.is_const
                                             ? types_.const_type(owner_type)
                                             : owner_type;
                const TypeId this_type = types_.is_class(owner_type)
                                             ? this_base
                                             : types_.pointer_to(this_base);
                synthesized.locals.push_back({interner_.intern("this"), this_type,
                                              true, false, required.declaration->span,
                                              false});
                synthesized.params.push_back(this_local);
                for (std::size_t i = 0; i < required.params.size(); ++i) {
                  InternedString param_name =
                      i < required.param_names.size() ? required.param_names[i]
                                                      : InternedString{};
                  if (!param_name.valid()) {
                    param_name = interner_.intern("$p" + std::to_string(i));
                  }
                  const LocalId local{
                      static_cast<std::uint32_t>(synthesized.locals.size())};
                  const TypeId param_type =
                      required.params[i] == types_.self_type() ? owner_type
                                                               : required.params[i];
                  const hir::ParamMode mode =
                      i < required.param_modes.size() ? required.param_modes[i]
                                                      : hir::ParamMode::Value;
                  const bool by_ref = mode == hir::ParamMode::Ref ||
                                      mode == hir::ParamMode::ConstRef ||
                                      mode == hir::ParamMode::MoveRef;
                  synthesized.locals.push_back(
                      {param_name, by_ref ? types_.pointer_to(param_type) : param_type,
                       true, mode == hir::ParamMode::ConstRef,
                       required.declaration->span, by_ref, mode});
                  synthesized.params.push_back(local);
                }
                const FuncId id =
                    unit_.add_function(std::move(apply_returns_ref(synthesized)));
                if (required.is_operator) {
                  operator_ids_[key].push_back(id);
                  operator_types_.insert(owner_type.value());
                } else {
                  method_ids_.emplace(key, id);
                  method_private_.emplace(key, false);
                }
                bodies_.push_back({id, nullptr, required.declaration->body, owner_type,
                                   this_local, required.is_const, current_unit_, {}, {}, false, {}});
              }
              continue;
            }
            error(declaration->span, DiagId::SemaTypeMismatch,
                  "type '" + std::string(interner_.view(declaration->name)) +
                      "' does not implement interface method '" +
                      std::string(interner_.view(required.name)) + "'");
            continue;
          }
          const TypeId actual_return =
              implementation->return_type != nullptr
                  ? lower_type(*implementation->return_type)
                  : types_.void_type();
          const bool implicit_receiver =
              required.is_operator && interner_.view(required.operator_symbol) == "[]" &&
              !required.params.empty() &&
              required.params[0] == types_.self_type();
          const std::size_t receiver_offset = implicit_receiver ? 1 : 0;
          bool matches = matches_type(required.return_type, actual_return) &&
                         implementation->is_const_method == required.is_const &&
                         implementation->returns_ref == required.returns_ref &&
                         implementation->returns_const_ref == required.returns_const_ref &&
                         implementation->params.size() + receiver_offset ==
                             required.params.size() &&
                         implementation->params.size() + receiver_offset ==
                             required.param_modes.size();
          if (matches) {
            for (std::size_t i = receiver_offset; i < required.params.size(); ++i) {
              const TypeId actual =
                  implementation->params[i - receiver_offset].type != nullptr
                      ? lower_type(*implementation->params[i - receiver_offset].type)
                      : types_.error_type();
              if (!matches_type(required.params[i], actual) ||
                  param_mode(implementation->params[i - receiver_offset].mode) !=
                      required.param_modes[i]) {
                matches = false;
              }
            }
          }
          if (!matches) {
            error(implementation->span, DiagId::SemaTypeMismatch,
                  "implementation of interface method '" +
                      std::string(interner_.view(required.name)) +
                      "' has a mismatched signature");
          }
        }
      }
      if (!conformed.empty()) {
        // Sealed interfaces require implementers in the same library (S09.3.R01.6).
        for (TypeId iface : conformed) {
          if (!sealed_interfaces_.contains(iface.value())) continue;
          const auto owner =
              interface_decls_.find(std::string(types_.name(iface)));
          if (owner == interface_decls_.end()) continue;
          const std::string interface_library =
              unit_library(programs_[owner->second.second]->unit_name);
          const std::string implementer_library =
              unit_library(programs_[current_unit_]->unit_name);
          if (interface_library != implementer_library) {
            error(declaration->span, DiagId::SemaUnsupported,
                  "implementers of the sealed interface '" +
                      std::string(types_.name(iface)) +
                      "' must be in the same library");
          }
        }
        if (const auto symbols = type_symbols_.find(declaration->name);
            symbols != type_symbols_.end()) {
          for (const TypeSymbol& symbol : symbols->second) {
            if (symbol.unit == current_unit_) {
              class_interfaces_[symbol.type.value()] = conformed;
              synthesize_static_interface_defaults(symbol.type, conformed);
            }
          }
        }
      }
    }
  }

  // Builtin safety errors conform to Error.
  class_interfaces_[types_.index_error_type().value()] = {types_.error_interface_type()};
  class_interfaces_[types_.null_reference_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.type_cast_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.weak_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.borrow_conflict_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.invalid_operation_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.arithmetic_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.out_of_memory_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.thread_start_error_type().value()] = {
      types_.error_interface_type()};

  for (const auto& [concrete, interfaces] : class_interfaces_) {
    for (TypeId interface_type : interfaces) {
      append_conformance(TypeId{concrete}, interface_type);
    }
  }
}

void HirBuilder::append_conformance(TypeId concrete, TypeId interface_type) {
  hir::HirUnit::Conformance conformance;
  conformance.concrete = concrete;
  conformance.interface_type = interface_type;
  if (const std::vector<InterfaceSig>* signatures =
          interface_signatures(interface_type);
      signatures != nullptr) {
    for (const InterfaceSig& signature : *signatures) {
      if (signature.is_static) continue;
      if (signature.is_operator) {
        const auto found = operator_ids_.find(
            method_key(concrete, signature.operator_symbol));
        if (found == operator_ids_.end()) continue;
        for (FuncId candidate : found->second) {
          const hir::HirFunction& function = unit_.function(candidate);
          if (function.params.size() != signature.params.size() + 1) continue;
          bool matches = function.is_const_method == signature.is_const;
          for (std::size_t i = 0; matches && i < signature.params.size(); ++i) {
            const TypeId required = signature.params[i] == types_.self_type()
                                        ? concrete
                                        : signature.params[i];
            matches = function.locals[function.params[i + 1].value()].type == required;
          }
          const TypeId required_return =
              signature.return_type == types_.self_type() ? concrete
                                                          : signature.return_type;
          if (matches && function.return_type == required_return) {
            conformance.methods.push_back(candidate);
            break;
          }
        }
      } else {
        // Extension methods are not members and cannot satisfy an interface (S12.4.R04).
        const std::uint64_t concrete_key = method_key(concrete, signature.name);
        if (!is_extension_method(concrete_key)) {
          if (const auto method = method_ids_.find(concrete_key);
              method != method_ids_.end()) {
            conformance.methods.push_back(method->second);
          }
        }
      }
    }
  }
  unit_.conformances.push_back(std::move(conformance));
}

void HirBuilder::declare_extern_vars() {
  
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::ExternVarDecl* declaration : programs_[unit]->extern_vars) {
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      bool duplicate = false;
      if (const auto found = extern_vars_.find(declaration->name);
          found != extern_vars_.end()) {
        for (const ExternVarSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_ ||
              (symbol.visibility != ast::Visibility::Private &&
               visibility != ast::Visibility::Private)) {
            duplicate = true;
          }
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate extern variable '" +
                  std::string(interner_.view(declaration->name)) + "'");
        continue;
      }
      const TypeId type = declaration->type != nullptr ? lower_type(*declaration->type)
              : types_.error_type();
      if (!types_.is_error(type) && !c_abi_compatible(type)) {
        error(declaration->span, DiagId::SemaTypeMismatch,
              "extern variable type is not C-compatible");
      }
      extern_vars_[declaration->name].push_back(
          {type, current_unit_, visibility, declaration->name});
    }
  }
}

void HirBuilder::declare_export_vars() {
  
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::ExportVarDecl* declaration : programs_[unit]->export_vars) {
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      bool duplicate = false;
      if (const auto found = extern_vars_.find(declaration->name);
          found != extern_vars_.end()) {
        for (const ExternVarSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_ ||
              (symbol.visibility != ast::Visibility::Private &&
               visibility != ast::Visibility::Private)) {
            duplicate = true;
          }
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate global variable '" +
                  std::string(interner_.view(declaration->name)) + "'");
        continue;
      }
      const TypeId type = declaration->type != nullptr ? lower_type(*declaration->type)
              : types_.error_type();
      if (!types_.is_error(type) && !c_abi_compatible(type)) {
        error(declaration->span, DiagId::SemaTypeMismatch,
              "export variable type is not C-compatible");
      }
      extern_vars_[declaration->name].push_back(
          {type, current_unit_, visibility, declaration->name});
      hir::DefinedGlobal global;
      global.name = declaration->name;
      global.type = type;
      if (declaration->initializer != nullptr) {
        const ast::Expr& init = *declaration->initializer;
        const auto value = eval_const_expression(init);
        if (!value.has_value()) {
          error(init.span, DiagId::SemaUnsupported,
                "export variable initializer must be a constant expression");
        } else {
          switch (value->kind) {
            case ConstValue::Kind::Integer:
              global.initializer.kind = hir::GlobalInitializer::Kind::Integer;
              global.initializer.bits = static_cast<std::uint64_t>(value->integer);
              break;
            case ConstValue::Kind::Float: {
              std::uint64_t bits = 0;
              std::memcpy(&bits, &value->floating, sizeof(bits));
              global.initializer.kind = hir::GlobalInitializer::Kind::Float;
              global.initializer.bits = bits;
              break;
            }
            case ConstValue::Kind::Bool:
              global.initializer.kind = hir::GlobalInitializer::Kind::Bool;
              global.initializer.bits = value->integer != 0 ? 1 : 0;
              break;
            case ConstValue::Kind::Null:
              global.initializer.kind = hir::GlobalInitializer::Kind::Null;
              break;
          }
        }
      }
      unit_.defined_globals.push_back(global);
    }
  }
}

InternedString HirBuilder::unit_global_symbol(std::uint32_t unit, InternedString name) {
  return interner_.intern("__mug_u" + std::to_string(unit) + "_" +
                          std::string(interner_.view(name)));
}

std::optional<HirBuilder::ExternVarRef> HirBuilder::find_extern_var(InternedString name,
                                                                  Span span,
                                                                  bool report_ambiguous) {
  const auto found = extern_vars_.find(name);
  if (found == extern_vars_.end()) return std::nullopt;
  std::optional<ExternVarRef> result;
  for (const ExternVarSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    if (result.has_value()) {
      if (result->symbol != symbol.symbol) {
        if (report_ambiguous) {
          error(span, DiagId::SemaDuplicateName,
                "ambiguous global variable '" + std::string(interner_.view(name)) + "'");
        }
        return std::nullopt;
      }
      continue;
    }
    result = ExternVarRef{symbol.type, symbol.symbol};
  }
  return result;
}

std::optional<HirBuilder::ExternVarRef> HirBuilder::find_extern_var_in_unit(
    std::uint32_t unit, InternedString name) const {
  const auto found = extern_vars_.find(name);
  if (found == extern_vars_.end()) return std::nullopt;
  for (const ExternVarSymbol& symbol : found->second) {
    if (symbol.unit != unit) continue;
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    return ExternVarRef{symbol.type, symbol.symbol};
  }
  return std::nullopt;
}

bool HirBuilder::unit_imported(std::uint32_t unit) const {
  if (unit == current_unit_) return true;
  for (std::size_t used : uses_[current_unit_]) {
    if (used == unit) return true;
  }
  return false;
}

bool HirBuilder::method_visible(std::uint64_t key) const {
  const auto found = extension_method_units_.find(key);
  if (found == extension_method_units_.end()) return true;
  // Extension methods follow their declaring unit's gate and `use` edge.
  return can_see(found->second, ast::Visibility::Internal);
}

HirBuilder::MethodResolution HirBuilder::resolve_method(TypeId owner, InternedString name) {
  const TypeId base_owner = types_.unqualified(owner);
  const std::uint64_t key = method_key(base_owner, name);
  // A move method on a copyable value can be called through a const view: the receiver is
  // copied and the const source is not modified. A move-only value cannot be consumed.
  const auto callable_on_const = [&](FuncId id) {
    const hir::HirFunction& function = unit_.function(id);
    if (function.is_const_method) return true;
    if (!function.is_move_method) return false;
    std::unordered_set<std::uint32_t> seen;
    return type_copyable(base_owner, seen);
  };
  MethodResolution resolution;
  const auto primary = method_ids_.find(key);
  if (primary != method_ids_.end() && !is_extension_method(key)) {
    // Declared member methods are unique and always visible with their type.
    resolution.id = primary->second;
    resolution.found = true;
    if (types_.is_const(owner) && !callable_on_const(resolution.id)) {
      resolution.found = false;
      resolution.const_violation = true;
    }
    return resolution;
  }
  std::vector<FuncId> visible;
  if (primary != method_ids_.end()) {
    const std::uint32_t unit = extension_method_units_.at(key);
    if (can_see(unit, ast::Visibility::Internal)) {
      visible.push_back(primary->second);
    } else {
      resolution.has_invisible = true;
      resolution.invisible_unit = unit;
    }
  }
  if (const auto extras = extra_extension_methods_.find(key);
      extras != extra_extension_methods_.end()) {
    for (const ExtensionMethodInstance& candidate : extras->second) {
      if (can_see(candidate.unit, ast::Visibility::Internal)) {
        visible.push_back(candidate.id);
      } else if (!resolution.has_invisible) {
        resolution.has_invisible = true;
        resolution.invisible_unit = candidate.unit;
      }
    }
  }
  if (visible.size() == 1) {
    resolution.id = visible.front();
    resolution.found = true;
  } else if (visible.size() > 1) {
    resolution.ambiguous = true;
  }
  if (resolution.found && types_.is_const(owner) &&
      !callable_on_const(resolution.id)) {
    resolution.found = false;
    resolution.const_violation = true;
  }
  if (resolution.found) activate_extension_method(resolution.id);
  return resolution;
}

std::optional<FuncId> HirBuilder::find_method(TypeId owner, InternedString name) {
  const MethodResolution resolution = resolve_method(owner, name);
  if (resolution.found) return resolution.id;
  return std::nullopt;
}

void HirBuilder::activate_extension_method(FuncId id) {
  if (!id.valid()) return;
  const auto found = lazy_extension_bodies_.find(id.value());
  if (found == lazy_extension_bodies_.end()) return;
  bodies_.push_back(std::move(found->second));
  lazy_extension_bodies_.erase(found);
}

std::optional<FuncId> HirBuilder::find_static_method(TypeId owner, InternedString name) {
  const auto found = static_method_ids_.find(method_key(owner, name));
  if (found == static_method_ids_.end()) return std::nullopt;
  return found->second;
}

std::optional<TypeId> HirBuilder::static_call_owner(const ast::Expr& base) {
  if (base.kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(base);
    if (const auto bound = type_bindings_.find(identifier.name);
        bound != type_bindings_.end()) {
      if (types_.is_struct(bound->second) || types_.is_class(bound->second) ||
          types_.is_interface(bound->second)) {
        return bound->second;
      }
      return std::nullopt;
    }
    const auto type = peek_type(interner_.view(identifier.name));
    if (type.has_value() &&
        (types_.is_struct(*type) || types_.is_class(*type) ||
         types_.is_interface(*type))) {
      return type;
    }
    return std::nullopt;
  }
  if (base.kind == ast::NodeKind::TypeName) {
    const auto& type_name = static_cast<const ast::TypeNameExpr&>(base);
    if (type_name.type == nullptr) return std::nullopt;
    const TypeId type = lower_type(*type_name.type);
    if (types_.is_struct(type) || types_.is_class(type) || types_.is_interface(type)) {
      return type;
    }
  }
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::variant_type_of_base(const ast::Expr& base) {
  if (base.kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(base);
    const auto type = peek_type(interner_.view(identifier.name));
    if (type.has_value() && types_.is_variant(*type)) return type;
    return std::nullopt;
  }
  if (base.kind == ast::NodeKind::TypeName) {
    const auto& type_name = static_cast<const ast::TypeNameExpr&>(base);
    if (type_name.type == nullptr) return std::nullopt;
    const TypeId type = lower_type(*type_name.type);
    if (types_.is_variant(type)) return type;
  }
  return std::nullopt;
}

HirBuilder::GenericMethodResolution HirBuilder::resolve_generic_method_decl(
    TypeId owner, InternedString name) {
  const std::uint64_t key = method_key(types_.unqualified(owner), name);
  GenericMethodResolution resolution;
  std::vector<const GenericMethodDecl*> visible;
  const auto consider = [&](const GenericMethodDecl& candidate) {
    if (can_see(candidate.unit, ast::Visibility::Internal)) {
      visible.push_back(&candidate);
    } else if (!resolution.has_invisible) {
      resolution.has_invisible = true;
      resolution.invisible_unit = candidate.unit;
    }
  };
  if (const auto primary = generic_methods_.find(key);
      primary != generic_methods_.end()) {
    if (!primary->second.is_extension) {
      resolution.declaration = primary->second;
      return resolution;
    }
    consider(primary->second);
  }
  if (const auto extras = extra_generic_extension_methods_.find(key);
      extras != extra_generic_extension_methods_.end()) {
    for (const GenericMethodDecl& candidate : extras->second) consider(candidate);
  }
  if (visible.size() == 1) {
    resolution.declaration = *visible.front();
  } else if (visible.size() > 1) {
    resolution.ambiguous = true;
  }
  return resolution;
}

void HirBuilder::declare_struct_names() {
  pending_aggregates_.clear();
  // Register every named aggregate as an incomplete placeholder so fields/payloads can
  // reference the enclosing type (or a later sibling) through pointers/weak/dynamic arrays.
  // Bodies are laid out in declare_struct_bodies() after variants are declared.
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::StructDecl* declaration : programs_[unit]->structs) {
      const std::string name(interner_.view(declaration->name));
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      if (!declaration->type_params.empty()) {
        if (generic_decls_.contains(name)) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "duplicate generic type '" + name + "'");
          continue;
        }
        generic_decls_.emplace(name, GenericDecl{declaration, current_unit_});
        continue;
      }
      bool duplicate = false;
      if (const auto found = type_symbols_.find(declaration->name);
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_) duplicate = true;
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName, "duplicate type '" + name + "'");
        continue;
      }
      const TypeId type = types_.declare_aggregate_type(
          type_key(current_unit_, name, visibility), name, declaration->is_class);
      if (name == "String") {
        if (string_type_.valid()) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "'String' is provided by the prelude and cannot be redeclared");
          continue;
        }
        string_type_ = type;
        string_decl_span_ = declaration->span;
      }
      type_symbols_[declaration->name].push_back({type, current_unit_, visibility});
      pending_aggregates_.push_back({declaration, current_unit_, type});
    }
  }
}

void HirBuilder::complete_struct_body(const PendingAggregate& entry) {
  const ast::StructDecl* declaration = entry.declaration;
  current_unit_ = entry.unit;
  const std::string name(interner_.view(declaration->name));
  std::vector<StructFieldSpec> fields;
  std::unordered_map<std::string, bool> seen;
  for (const ast::FieldDecl& field : declaration->fields) {
    if (!field.name.valid()) continue;
    const std::string field_name(interner_.view(field.name));
    if (!seen.emplace(field_name, true).second) {
      error(field.span, DiagId::SemaDuplicateName,
            "duplicate field '" + field_name + "' in '" + name + "'");
      continue;
    }
    TypeId type = field.type != nullptr ? lower_type(*field.type) : types_.error_type();
    if (types_.is_void(type)) {
      error(field.span, DiagId::SemaVoidValue, "struct field cannot have type 'void'");
      type = types_.error_type();
    }
    if (types_.is_weak(type) && !declaration->is_class) {
      error(field.span, DiagId::SemaTypeMismatch,
            "weak fields are only allowed on classes");
    }
    if (!storage_type_complete(type)) {
      error(field.span, DiagId::SemaTypeMismatch,
            "field '" + field_name + "' has incomplete type '" +
                std::string(types_.name(types_.unqualified(type))) + "'");
      type = types_.error_type();
    }
    fields.push_back({field_name, type, field.is_private, false, field.is_const});
  }
  validate_layout(fields, declaration->layout, declaration->span);
  if (!declaration->is_class) {
    validate_packed_fields(fields, declaration->layout.packed, /*is_union=*/false,
                           declaration->span);
  }
  if (declaration->is_class) {
    types_.complete_class(entry.type, fields);
  } else {
    types_.complete_struct(entry.type, fields, declaration->layout.packed,
                           declaration->layout.align, declaration->is_nocopy,
                           declaration->is_nomove);
  }
  if (!types_.layout_valid(entry.type)) {
    error(declaration->span, DiagId::SemaTypeMismatch,
          "class or struct layout exceeds the supported offset or size representation");
  }
  declared_structs_.emplace_back(entry.type, declaration);
}

void HirBuilder::declare_struct_bodies() {
  // Structs, classes, and unions are completed in source order so a field can name an
  // aggregate declared earlier in the same unit, regardless of the declaration kind.
  struct Work {
    std::uint32_t unit = 0;
    std::uint32_t begin = 0;
    bool is_union = false;
    std::size_t index = 0;
  };
  std::vector<Work> work;
  work.reserve(pending_aggregates_.size() + pending_unions_.size());
  for (std::size_t i = 0; i < pending_aggregates_.size(); ++i) {
    if (pending_aggregates_[i].declaration == nullptr) continue;
    work.push_back({pending_aggregates_[i].unit,
                    pending_aggregates_[i].declaration->span.begin, false, i});
  }
  for (std::size_t i = 0; i < pending_unions_.size(); ++i) {
    work.push_back({pending_unions_[i].unit,
                    pending_unions_[i].declaration->span.begin, true, i});
  }
  std::sort(work.begin(), work.end(), [](const Work& lhs, const Work& rhs) {
    if (lhs.unit != rhs.unit) return lhs.unit < rhs.unit;
    return lhs.begin < rhs.begin;
  });
  for (const Work& item : work) {
    if (item.is_union) {
      complete_union_body(pending_unions_[item.index]);
    } else if (pending_aggregates_[item.index].declaration != nullptr) {
      complete_struct_body(pending_aggregates_[item.index]);
    }
  }
  pending_aggregates_.clear();
  pending_unions_.clear();
}

void HirBuilder::complete_prelude_string_body() {
  if (!string_type_.valid()) return;
  for (PendingAggregate& entry : pending_aggregates_) {
    if (entry.type != string_type_ || entry.declaration == nullptr) continue;
    complete_struct_body(entry);
    entry.declaration = nullptr;
    return;
  }
}

void HirBuilder::record_builtin_extensions() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::ExtendDecl* declaration : programs_[unit]->extends) {
      if (declaration->methods.empty() || declaration->target == nullptr) continue;
      if (declaration->target->kind != ast::NodeKind::GenericType) continue;
      const auto& generic = static_cast<const ast::GenericType&>(*declaration->target);
      std::string target_name(interner_.view(generic.name));
      bool has_target_unit = false;
      std::uint32_t target_unit = 0;
      if (target_name.find('.') != std::string::npos) {
        const std::size_t dot = target_name.rfind('.');
        const std::string unit_name = target_name.substr(0, dot);
        const std::string plain = target_name.substr(dot + 1);
        const auto named = unit_by_name_.find(unit_name);
        if (named == unit_by_name_.end()) {
          error(declaration->target->span, DiagId::SemaUnknownName,
                "unknown unit '" + unit_name + "'");
          continue;
        }
        if (programs_[named->second]->unit_visibility == ast::Visibility::Private) {
          error(declaration->target->span, DiagId::SemaUnknownName,
                "private unit '" + unit_name + "' is not accessible");
          continue;
        }
        if (!unit_imported(named->second)) {
          error(declaration->target->span, DiagId::SemaUnknownName,
                "unit '" + unit_name + "' is not imported; add 'use " + unit_name +
                    ";'");
          continue;
        }
        target_name = plain;
        has_target_unit = true;
        target_unit = named->second;
      }
      std::vector<InternedString> params;
      bool ok = true;
      for (const ast::TypeExpr* argument : generic.args) {
        if (argument == nullptr || argument->kind != ast::NodeKind::NamedType) {
          ok = false;
          break;
        }
        params.push_back(static_cast<const ast::NamedType&>(*argument).name);
      }
      if (!ok) {
        error(declaration->target->span, DiagId::SemaTypeMismatch,
              "a generic extension target must use plain type parameter names");
        continue;
      }
      auto& list = builtin_extensions_[target_name];
      for (const ast::FuncDecl* method : declaration->methods) {
        list.push_back({method, static_cast<std::uint32_t>(unit), params,
                        declaration->target->span, has_target_unit, target_unit});
      }
    }
  }
}

std::optional<TypeId> HirBuilder::builtin_error_class(std::string_view name) const {
  if (name == "IndexError") return types_.index_error_type();
  if (name == "NullReferenceError") return types_.null_reference_error_type();
  if (name == "TypeCastError") return types_.type_cast_error_type();
  if (name == "WeakExpiredError") return types_.weak_error_type();
  if (name == "BorrowConflictError") return types_.borrow_conflict_error_type();
  if (name == "InvalidOperationError") return types_.invalid_operation_error_type();
  if (name == "ArithmeticError") return types_.arithmetic_error_type();
  if (name == "OutOfMemoryError") return types_.out_of_memory_error_type();
  if (name == "ThreadStartError") return types_.thread_start_error_type();
  return std::nullopt;
}

FuncId HirBuilder::ensure_default_constructor(TypeId class_type, Span span,
                                               bool implicit) {
  if (implicit) {
    if (const auto found = implicit_default_ctors_.find(class_type.value());
        found != implicit_default_ctors_.end()) {
      return found->second;
    }
  } else if (const auto found = ctor_lists_.find(class_type.value());
             found != ctor_lists_.end() && !found->second.empty()) {
    return found->second.front();
  }
  hir::HirFunction lowered;
  lowered.name =
      interner_.intern(std::string(types_.name(class_type)) + ".__ctor");
  lowered.return_type = types_.void_type();
  lowered.is_class_method = !types_.is_struct(class_type);
  const LocalId this_local{0};
  const TypeId this_type = types_.is_class(class_type)
                               ? class_type
                               : types_.pointer_to(class_type);
  lowered.locals.push_back(
      {interner_.intern("this"), this_type, true, false, span, false});
  lowered.params.push_back(this_local);
  const FuncId id = unit_.add_function(std::move(lowered));
  if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
  if (implicit) {
    implicit_default_ctors_[class_type.value()] = id;
    implicit_ctor_ids_.insert(id.value());
  } else {
    ctor_lists_[class_type.value()].push_back(id);
    ctor_ids_.emplace(class_type.value(), id);
    ctor_private_.emplace(class_type.value(), false);
  }
  constructor_functions_.insert(id.value());
  ctor_private_by_id_[id.value()] = false;

  // Build the body in the declaring unit so default member initializers resolve there
  // (S11.2.R01.8). The object storage is already zeroed before the constructor runs.
  const ast::StructDecl* declaration = nullptr;
  std::uint32_t declaration_unit = current_unit_;
  for (const auto& [type, decl] : declared_structs_) {
    if (type == class_type) {
      declaration = decl;
      break;
    }
  }
  if (declaration == nullptr) {
    if (const auto found = generic_instance_decls_.find(class_type.value());
        found != generic_instance_decls_.end()) {
      declaration = found->second;
    }
  }
  if (declaration != nullptr) {
    for (std::size_t unit_index = 0; unit_index < programs_.size(); ++unit_index) {
      for (const ast::StructDecl* candidate : programs_[unit_index]->structs) {
        if (candidate == declaration) {
          declaration_unit = static_cast<std::uint32_t>(unit_index);
        }
      }
    }
  }
  const std::uint32_t saved_unit = current_unit_;
  const FuncId saved_function = current_func_id_;
  const LocalId saved_this = current_this_;
  const TypeId saved_owner = current_method_owner_;
  const bool saved_const = current_method_is_const_;
  const bool saved_static = current_method_is_static_;
  const auto saved_scope = scope_;
  const auto saved_initialized = initialized_locals_;

  current_unit_ = declaration_unit;
  current_func_id_ = id;
  current_ = &unit_.function(id);
  current_this_ = this_local;
  current_method_owner_ = class_type;
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  scope_.clear();
  scope_[interner_.intern("this")] = this_local;
  initialized_locals_.clear();
  initialized_locals_.insert(this_local.value());
  std::vector<HirStmtId> inits = build_member_initializers(nullptr, class_type, true);
  hir::HirBlock body;
  body.stmts = std::move(inits);
  const HirStmtId body_id = unit_.add_stmt(span, std::move(body));
  unit_.function(id).body = body_id;

  current_unit_ = saved_unit;
  current_func_id_ = saved_function;
  current_ = saved_function.valid() ? &unit_.function(saved_function) : nullptr;
  current_this_ = saved_this;
  current_method_owner_ = saved_owner;
  current_method_is_const_ = saved_const;
  current_method_is_static_ = saved_static;
  scope_ = saved_scope;
  initialized_locals_ = saved_initialized;
  return id;
}

bool HirBuilder::type_needs_default_construction(
    TypeId type, std::unordered_set<std::uint32_t>& seen) {
  if (!types_.valid(type) || types_.is_error(type) || !types_.is_struct(type)) {
    return false;
  }
  if (!seen.insert(type.value()).second) return false;
  if (implicit_default_ctors_.contains(type.value())) return true;
  if (const auto found = ctor_lists_.find(type.value()); found != ctor_lists_.end()) {
    bool any_user = false;
    for (FuncId id : found->second) {
      if (implicit_ctor_ids_.contains(id.value())) continue;
      any_user = true;
      if (unit_.function(id).params.size() == 1) return true;
    }
    // A user-provided constructor suppresses the C++ implicit default constructor.
    if (any_user) return false;
  }
  for (const StructField& field : types_.info(type).fields) {
    if (type_needs_default_construction(field.type, seen)) return true;
  }
  return false;
}

std::optional<FuncId> HirBuilder::default_constructor_for(TypeId type, Span span) {
  if (!types_.valid(type) || types_.is_error(type) || !types_.is_struct(type)) {
    return std::nullopt;
  }
  // A user zero-argument constructor (or the constructor synthesized from default member
  // initializers) wins over an implicit one.
  if (const auto found = ctor_lists_.find(type.value()); found != ctor_lists_.end()) {
    bool any_user = false;
    for (FuncId id : found->second) {
      if (implicit_ctor_ids_.contains(id.value())) continue;
      any_user = true;
      if (unit_.function(id).params.size() == 1) return id;
    }
    // User constructors that all require arguments suppress the implicit default constructor.
    if (any_user) return std::nullopt;
  }
  if (const auto found = implicit_default_ctors_.find(type.value());
      found != implicit_default_ctors_.end()) {
    return found->second;
  }
  std::unordered_set<std::uint32_t> seen;
  if (!type_needs_default_construction(type, seen)) return std::nullopt;
  // A by-value cycle cannot be completed anyway; stop if a synthesis is already in flight.
  if (!synthesizing_default_ctors_.insert(type.value()).second) return std::nullopt;
  const FuncId id = ensure_default_constructor(type, span, /*implicit=*/true);
  synthesizing_default_ctors_.erase(type.value());
  return id;
}

void HirBuilder::declare_aliases() {
  static const std::unordered_set<std::string> reserved = {
      "Option", "Result", "Weak", "String", "Error", "Exception", "Self",
      "IndexError", "NullReferenceError", "TypeCastError", "BorrowConflictError",
      "WeakExpiredError", "InvalidOperationError", "ArithmeticError",
      "OutOfMemoryError", "ThreadStartError"};
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::TypeAliasDecl* declaration : programs_[unit]->type_aliases) {
      const std::string name(interner_.view(declaration->name));
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      if (reserved.contains(name)) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "'" + name + "' is a builtin type name and cannot be aliased");
        continue;
      }
      std::unordered_set<InternedString> seen_params;
      bool bad_params = false;
      for (const InternedString param : declaration->type_params) {
        if (!seen_params.insert(param).second) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "duplicate type parameter '" + std::string(interner_.view(param)) +
                    "' in alias '" + name + "'");
          bad_params = true;
        }
      }
      if (bad_params) continue;
      bool duplicate = false;
      if (const auto found = type_symbols_.find(declaration->name);
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_ ||
              (symbol.visibility != ast::Visibility::Private &&
               visibility != ast::Visibility::Private)) {
            duplicate = true;
          }
        }
      }
      if (const auto found = aliases_.find(name); found != aliases_.end()) {
        for (const AliasSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_ ||
              (symbol.visibility != ast::Visibility::Private &&
               visibility != ast::Visibility::Private)) {
            duplicate = true;
          }
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate type alias '" + name + "'");
        continue;
      }
      aliases_[name].push_back({declaration, current_unit_, visibility});
    }
  }
}

void HirBuilder::check_type_name_conflicts() {
  for (const auto& [name, symbols] : aliases_) {
    const auto found = type_symbols_.find(interner_.intern(name));
    if (found == type_symbols_.end()) continue;
    for (const AliasSymbol& alias : symbols) {
      for (const TypeSymbol& type : found->second) {
        if (type.unit != alias.unit) continue;
        error(alias.declaration->span, DiagId::SemaDuplicateName,
              "type '" + name + "' is declared more than once in the same unit");
        break;
      }
    }
  }
}

std::optional<HirBuilder::AliasSymbol> HirBuilder::find_alias(std::string_view name,
                                                             Span span) {
  const auto found = aliases_.find(std::string(name));
  if (found == aliases_.end()) return std::nullopt;
  std::optional<AliasSymbol> result;
  for (const AliasSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility) &&
        !closure_visible(current_unit_, symbol.unit, name)) {
      continue;
    }
    if (result.has_value()) {
      error(span, DiagId::SemaDuplicateName,
            "ambiguous type alias '" + std::string(name) + "'");
      return std::nullopt;
    }
    result = symbol;
  }
  return result;
}

TypeId HirBuilder::expand_alias(const AliasSymbol& alias,
                                const std::vector<TypeId>& arguments,
                                const std::vector<std::int64_t>& value_arguments,
                                Span span) {
  const ast::TypeAliasDecl* declaration = alias.declaration;
  std::size_t type_param_count = 0;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    if (i >= declaration->value_params.size() || !declaration->value_params[i]) {
      ++type_param_count;
    }
  }
  if (arguments.size() != type_param_count ||
      value_arguments.size() + type_param_count != declaration->type_params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "type alias '" + std::string(interner_.view(declaration->name)) +
              "' expects " + std::to_string(declaration->type_params.size()) +
              " argument(s)");
    return types_.error_type();
  }
  if (alias_depth_ >= 256) {
    error(span, DiagId::SemaUnsupported,
          "type alias expansion exceeds 256 levels (recursive alias?)");
    return types_.error_type();
  }
  if (!alias_visiting_.insert(declaration).second) {
    error(span, DiagId::SemaUnsupported,
          "recursive type alias '" +
              std::string(interner_.view(declaration->name)) + "'");
    return types_.error_type();
  }
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  current_unit_ = alias.unit;
  std::vector<InternedString> param_names;
  std::vector<ast::ConstraintExpr*> constraints;
  std::size_t type_index = 0;
  std::size_t value_index = 0;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    const bool is_value =
        i < declaration->value_params.size() && declaration->value_params[i];
    if (is_value) {
      value_bindings_[declaration->type_params[i]] = value_arguments[value_index++];
      continue;
    }
    type_bindings_[declaration->type_params[i]] = arguments[type_index];
    param_names.push_back(declaration->type_params[i]);
    constraints.push_back(i < declaration->type_constraints.size()
                              ? declaration->type_constraints[i]
                              : nullptr);
    ++type_index;
  }
  check_type_constraints(param_names, constraints, arguments, span);
  ++alias_depth_;
  const TypeId result =
      declaration->target != nullptr ? lower_type(*declaration->target)
                                     : types_.error_type();
  --alias_depth_;
  alias_visiting_.erase(declaration);
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  current_unit_ = saved_unit;
  return result;
}

void HirBuilder::declare_extensions() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::ExtendDecl* declaration : programs_[unit]->extends) {
      if (declaration->target == nullptr) continue;
      if (!declaration->methods.empty() &&
          declaration->target->kind == ast::NodeKind::GenericType) {
        continue;  // recorded by record_builtin_extensions
      }
      const TypeId target = lower_type(*declaration->target);
      if (types_.is_error(target)) continue;
      if (!declaration->methods.empty()) {
        if (!types_.is_struct(target) && !types_.is_class(target) &&
            !types_.is_variant(target)) {
          error(declaration->target->span, DiagId::SemaTypeMismatch,
                "'extend' target must be a struct, class, or variant");
          continue;
        }
        auto& methods = extension_methods_[target.value()];
        for (const ast::FuncDecl* method : declaration->methods) {
          methods.push_back({method, static_cast<std::uint32_t>(unit)});
        }
        continue;
      }
      if (!types_.is_struct(target) && !types_.is_class(target)) {
        error(declaration->target->span, DiagId::SemaTypeMismatch,
              "'extend' target must be a struct or class");
        continue;
      }
      auto& interfaces = extensions_[target.value()];
      interfaces.insert(interfaces.end(), declaration->interfaces.begin(),
                        declaration->interfaces.end());
    }
  }
  // Generic extension targets must name a generic struct/class with matching arity
  // (S12.4.R06).
  for (const auto& [name, extensions] : builtin_extensions_) {
    const bool builtin = name == "Option" || name == "Result";
    const auto generic = generic_decls_.find(name);
    for (const BuiltinExtension& extension : extensions) {
      if (builtin) {
        if (extension.has_target_unit) {
          error(extension.span, DiagId::SemaTypeMismatch,
                "generic extension target '" + name +
                    "' is not a generic struct or class");
        } else {
          const std::size_t expected = name == "Option" ? 1u : 2u;
          if (extension.type_params.size() != expected) {
            error(extension.span, DiagId::SemaArgumentCount,
                  "generic extension target '" + name + "' expects " +
                      std::to_string(expected) + " argument(s)");
          }
        }
        continue;
      }
      if (generic == generic_decls_.end()) {
        error(extension.span, DiagId::SemaTypeMismatch,
              "generic extension target '" + name +
                  "' is not a generic struct or class");
        continue;
      }
      if (extension.has_target_unit &&
          generic->second.unit != extension.target_unit) {
        error(extension.span, DiagId::SemaUnknownName,
              "unit '" +
                  std::string(programs_[extension.target_unit]->unit_name) +
                  "' has no generic type '" + name + "'");
        continue;
      }
      const ast::StructDecl* declaration = generic->second.declaration;
      std::size_t type_param_count = 0;
      bool has_value_params = false;
      for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
        if (i < declaration->value_params.size() && declaration->value_params[i]) {
          has_value_params = true;
        } else {
          ++type_param_count;
        }
      }
      if (has_value_params) {
        error(extension.span, DiagId::SemaUnsupported,
              "generic extension targets with value parameters are not implemented yet");
      } else if (extension.type_params.size() != type_param_count) {
        error(extension.span, DiagId::SemaArgumentCount,
              "generic extension target '" + name + "' expects " +
                  std::to_string(type_param_count) + " argument(s)");
      }
    }
  }
}

void HirBuilder::declare_builtin_extension_methods(std::string_view base_name,
                                                   const std::vector<TypeId>& arguments,
                                                   TypeId instance) {
  if (!builtin_extensions_ready_.insert(instance.value()).second) return;
  const auto found = builtin_extensions_.find(std::string(base_name));
  if (found == builtin_extensions_.end()) return;
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  const std::string display(types_.name(instance));
  for (const BuiltinExtension& extension : found->second) {
    const ast::FuncDecl* method = extension.declaration;
    if (extension.type_params.size() != arguments.size()) continue;  // arity diagnosed above
    current_unit_ = extension.unit;
    for (std::size_t i = 0; i < extension.type_params.size(); ++i) {
      type_bindings_[extension.type_params[i]] = arguments[i];
    }
    if (method->is_move_method &&
        (method->is_const_method || method->is_static_method ||
         method->returns_ref)) {
      error(method->span, DiagId::SemaUnsupported,
            "a move receiver is only allowed on a non-static, non-const value method");
      continue;
    }
    if (method->is_move_method && types_.is_class(instance)) {
      error(method->span, DiagId::SemaUnsupported,
            "a move receiver is only allowed on a struct or variant");
      continue;
    }
    const std::uint64_t key = method_key(instance, method->name);
    if (method_ids_.contains(key)) {
      if (!is_extension_method(key) ||
          extension_method_units_.at(key) == extension.unit) {
        error(method->span, DiagId::SemaDuplicateName,
              "duplicate method '" + display + "." +
                  std::string(interner_.view(method->name)) + "'");
        continue;
      }
      // A same-named extension from another unit coexists; resolution picks by use.
    }
    if (!method->type_params.empty()) {
      GenericMethodDecl generic;
      generic.declaration = method;
      generic.unit = extension.unit;
      generic.owner = instance;
      generic.is_extension = true;
      for (std::size_t i = 0; i < extension.type_params.size(); ++i) {
        generic.owner_bindings.emplace_back(extension.type_params[i], arguments[i]);
      }
      if (const auto existing = generic_methods_.find(key);
          existing != generic_methods_.end()) {
        if (!existing->second.is_extension ||
            existing->second.unit == extension.unit) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate method '" + display + "." +
                    std::string(interner_.view(method->name)) + "'");
          continue;
        }
        extra_generic_extension_methods_[key].push_back(std::move(generic));
        continue;
      }
      generic_methods_.emplace(key, std::move(generic));
      continue;
    }
    hir::HirFunction lowered;
    lowered.name =
        interner_.intern(display + "." + std::string(interner_.view(method->name)));
    lowered.return_type =
        method->return_type ? lower_type(*method->return_type) : types_.error_type();
    lowered.returns_ref = method->returns_ref;
    lowered.returns_const_ref = method->returns_const_ref;
    check_ref_return_type(lowered, method->span);
    lowered.is_noexcept = method->is_noexcept;
    lowered.is_const_method = method->is_const_method;
    lowered.is_move_method = method->is_move_method;
    lowered.is_class_method = types_.is_class(instance);
    const LocalId this_local{0};
    const TypeId this_base =
        method->is_const_method ? types_.const_type(instance) : instance;
    const TypeId this_type =
        types_.is_class(instance) ? this_base : types_.pointer_to(this_base);
    lowered.locals.push_back({interner_.intern("this"), this_type, true,
                              false, method->span, false});
    lowered.params.push_back(this_local);
    std::unordered_map<InternedString, bool> seen_params;
    for (const ast::Param& param : method->params) {
      TypeId type = param.type ? lower_type(*param.type) : types_.error_type();
      if (types_.is_void(type)) {
        error(param.span, DiagId::SemaVoidValue, "parameter cannot have type 'void'");
        type = types_.error_type();
      }
      if (!param.name.valid()) continue;
      if (!seen_params.emplace(param.name, true).second) {
        error(param.span, DiagId::SemaDuplicateName,
              "duplicate parameter '" + std::string(interner_.view(param.name)) + "'");
        continue;
      }
      if (param.mode != ast::ParamMode::Ref && param.mode != ast::ParamMode::ConstRef &&
          param.mode != ast::ParamMode::MoveRef &&
          types_.kind(type) == TypeKind::Array) {
        error(param.span, DiagId::SemaUnsupported,
              "a static array cannot be passed by value; declare the parameter "
              "'const ref' or as a pointer");
      }
      const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
      const bool by_ref = param.mode == ast::ParamMode::Ref ||
                          param.mode == ast::ParamMode::ConstRef ||
                          param.mode == ast::ParamMode::MoveRef;
      const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
      const hir::ParamMode stored_mode =
          by_ref || param.mode == ast::ParamMode::Move ? param_mode(param.mode)
                                                       : hir::ParamMode::Value;
      lowered.locals.push_back({param.name, local_type, true,
                                param_is_const(param.mode), param.span, by_ref,
                                stored_mode});
      lowered.params.push_back(local);
    }
    if (lowered.is_const_method && lowered.returns_ref && !lowered.returns_const_ref) {
      error(method->span, DiagId::SemaConstAssignment,
            "a const method must return a const ref, not a mutable ref");
    }
    const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
    if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
    if (method_ids_.contains(key)) {
      extra_extension_methods_[key].push_back({id, extension.unit});
    } else {
      method_ids_.emplace(key, id);
      method_private_.emplace(key, false);
      extension_method_units_.emplace(key, extension.unit);
    }
    std::vector<std::pair<InternedString, TypeId>> bindings;
    for (std::size_t i = 0; i < extension.type_params.size(); ++i) {
      bindings.emplace_back(extension.type_params[i], arguments[i]);
    }
    // Extension methods on a generic type are checked on first call: an unused method must
    // not reject an instantiation whose type argument cannot support it (`Option<T>` with a
    // move-only T and an unused copying `unwrap`).
    lazy_extension_bodies_.emplace(
        id.value(), BodyEntry{id, method, nullptr, instance, this_local,
                              method->is_const_method, extension.unit,
                              std::move(bindings), {}, false, {}});
  }
  type_bindings_ = saved_bindings;
  current_unit_ = saved_unit;
}

void HirBuilder::validate_manual_lifecycle_for(TypeId type,
                                               const ast::StructDecl* declaration) {
  {
    if (declaration->is_class) return;
    const bool has_hooks =
        dtor_ids_.contains(type.value()) || copy_ctor_ids_.contains(type.value()) ||
        move_ctor_ids_.contains(type.value()) || copy_assign_ids_.contains(type.value()) ||
        move_assign_ids_.contains(type.value());
    if (!has_hooks) return;
    if (!dtor_ids_.contains(type.value())) {
      error(declaration->span, DiagId::SemaUnsupported,
            "a manual-lifecycle struct requires a destructor");
    }
    if (declaration->is_nocopy) {
      if (copy_ctor_ids_.contains(type.value()) ||
          copy_assign_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a nocopy struct cannot declare copy hooks");
      }
    } else {
      if (!copy_ctor_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a manual-lifecycle struct requires a copy constructor (or declare nocopy)");
      }
      if (!copy_assign_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a manual-lifecycle struct requires a copy assignment (or declare nocopy)");
      }
    }
    if (declaration->is_nomove) {
      if (move_ctor_ids_.contains(type.value()) ||
          move_assign_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a nomove struct cannot declare move hooks");
      }
    } else {
      if (!move_ctor_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a manual-lifecycle struct requires a move constructor (or declare nomove)");
      }
      if (!move_assign_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a manual-lifecycle struct requires a move assignment (or declare nomove)");
      }
    }
  }
}

void HirBuilder::validate_manual_lifecycle() {
  for (const auto& [type, declaration] : declared_structs_) {
    validate_manual_lifecycle_for(TypeId{type}, declaration);
  }
}

void HirBuilder::validate_generic_manual_lifecycle() {
  for (const auto& [type, declaration] : generic_instance_decls_) {
    validate_manual_lifecycle_for(TypeId{type}, declaration);
  }
}

HirExprId HirBuilder::materialize_copy(HirExprId value, Span span) {
  if (!value.valid()) return value;
  const TypeId type = unit_.expr(value).type;
  if (!types_.is_struct(type) ||
      !std::holds_alternative<hir::HirPlaceRead>(unit_.expr(value).data)) {
    return value;
  }
  const bool is_move = move_exprs_.contains(value.value());
  const auto hook = hook_for(type, is_move, false);
  if (!hook) return value;
  const LocalId temp = add_local(
      interner_.intern(is_move ? "$mhook" : "$hook"), type, false, false, span, false);
  const hir::HirPlace place{temp, {}};
  const HirExprId slot =
      unit_.add_expr(types_.pointer_to(type), span, hir::HirAddressOf{place});
  const HirExprId argument = ref_argument(value, *hook, span);
  const HirExprId call =
      unit_.add_expr(types_.void_type(), span, hir::HirCall{*hook, {slot, argument}});
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{temp, zero_expr(type, span)}));
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
  if (is_move) {
    // The hook consumed the source; leave it as a zeroed shell.
    if (const auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
      pending_stmts_.push_back(unit_.add_stmt(
          span, hir::HirAssign{read->place, zero_expr(type, span)}));
    }
  }
  return unit_.add_expr(type, span, hir::HirPlaceRead{place});
}

void HirBuilder::declare_global_vars() {
  for (std::size_t unit_index = 0; unit_index < programs_.size(); ++unit_index) {
    current_unit_ = static_cast<std::uint32_t>(unit_index);
    for (const ast::GlobalVarDecl* declaration : programs_[unit_index]->global_vars) {
      if (declaration->type == nullptr) continue;
      const TypeId type = lower_type(*declaration->type);
      if (types_.is_error(type)) continue;
      if (!declaration->is_unsafe) {
        error(declaration->span, DiagId::SemaUnsupported,
              "unit-level variables must be declared unsafe");
        continue;
      }
      std::unordered_set<std::uint32_t> seen;
      if (!type_is_pod(type, seen)) {
        error(declaration->span, DiagId::SemaTypeMismatch,
              "an unsafe unit variable must have a POD type");
        continue;
      }
      bool duplicate = false;
      if (const auto found = extern_vars_.find(declaration->name);
          found != extern_vars_.end()) {
        for (const ExternVarSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_) duplicate = true;
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate global variable '" +
                  std::string(interner_.view(declaration->name)) + "'");
        continue;
      }
      const InternedString linker_name = unit_global_symbol(
          current_unit_, declaration->name);
      extern_vars_[declaration->name].push_back(
          {type, current_unit_, effective_visibility(declaration->visibility),
           linker_name});
      hir::DefinedGlobal global;
      global.name = linker_name;
      global.type = type;
      unit_.defined_globals.push_back(global);
    }
  }
}

std::optional<HirBuilder::ManifestConstant> HirBuilder::find_manifest(InternedString name,
                                                                     Span span,
                                                                     bool report_ambiguous) {
  const auto found = manifest_symbols_.find(name);
  if (found == manifest_symbols_.end()) return comptime_constant(name);
  std::optional<ManifestConstant> result;
  for (const ManifestSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    if (result.has_value()) {
      if (report_ambiguous) {
        error(span, DiagId::SemaDuplicateName,
              "ambiguous unit-level constant '" + std::string(interner_.view(name)) + "'");
      }
      return std::nullopt;
    }
    result = symbol.constant;
  }
  if (result.has_value()) return result;
  return comptime_constant(name);
}

std::optional<HirBuilder::ManifestConstant> HirBuilder::find_manifest_in_unit(
    std::uint32_t unit, InternedString name) {
  const auto found = manifest_symbols_.find(name);
  if (found == manifest_symbols_.end()) return std::nullopt;
  for (const ManifestSymbol& symbol : found->second) {
    if (symbol.unit != unit) continue;
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    return symbol.constant;
  }
  return std::nullopt;
}

std::optional<HirBuilder::ManifestConstant> HirBuilder::eval_manifest(
    const ast::Expr& expr) {
  if (expr.kind == ast::NodeKind::Call) {
    if (auto define = eval_define_call(static_cast<const ast::CallExpr&>(expr));
        define.has_value()) {
      return define;
    }
  }
  if (expr.kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
    if (const auto bound = value_bindings_.find(identifier.name);
        bound != value_bindings_.end()) {
      ManifestConstant constant;
      constant.kind = ManifestConstant::Kind::Integer;
      constant.integer = bound->second;
      return constant;
    }
    if (const auto found = find_manifest(identifier.name, expr.span);
        found.has_value()) {
      return found;
    }
    // Function declarations are lowered after unit constants, so record the initializer and
    // resolve the function value at use time.
    for (const ast::Program* program : programs_) {
      for (const ast::FuncDecl* function : program->functions) {
        if (function->name != identifier.name) continue;
        ManifestConstant constant;
        constant.kind = ManifestConstant::Kind::Function;
        constant.literal = &expr;
        return constant;
      }
    }
    return std::nullopt;
  }
  if (expr.kind == ast::NodeKind::SizeofType) {
    const auto& size = static_cast<const ast::SizeofTypeExpr&>(expr);
    if (size.type == nullptr) return std::nullopt;
    const TypeId type = lower_type(*size.type);
    if (types_.is_error(type) || types_.is_void(type)) return std::nullopt;
    ManifestConstant constant;
    constant.kind = ManifestConstant::Kind::Integer;
    constant.integer = size.is_alignof
                           ? types_.info(type).align
                           : static_cast<std::int64_t>((types_.info(type).bits + 7) / 8);
    return constant;
  }
  if (expr.kind == ast::NodeKind::SizeofExpr) {
    const auto& size = static_cast<const ast::SizeofExpr&>(expr);
    if (size.operand == nullptr) return std::nullopt;
    const auto type = sizeof_operand_type(*size.operand);
    if (!type.has_value() || types_.is_error(*type) || types_.is_void(*type)) {
      return std::nullopt;
    }
    ManifestConstant constant;
    constant.type = types_.isize_type();
    constant.kind = ManifestConstant::Kind::Integer;
    constant.integer = size.is_alignof
                           ? types_.info(*type).align
                           : static_cast<std::int64_t>((types_.info(*type).bits + 7) / 8);
    return constant;
  }
  if (expr.kind == ast::NodeKind::Offsetof) {
    const auto& offset = static_cast<const ast::OffsetofExpr&>(expr);
    if (offset.type == nullptr) return std::nullopt;
    const TypeId type = lower_type(*offset.type);
    if (types_.is_error(type)) return std::nullopt;
    for (const StructField& field : types_.info(type).fields) {
      if (field.name != interner_.view(offset.field)) continue;
      ManifestConstant constant;
      constant.kind = ManifestConstant::Kind::Integer;
      constant.integer = field.offset;
      return constant;
    }
    return std::nullopt;
  }
  if (expr.kind == ast::NodeKind::Field) {
    const auto& field = static_cast<const ast::FieldExpr&>(expr);
    if (field.base != nullptr && field.base->kind == ast::NodeKind::Identifier) {
      const auto& base = static_cast<const ast::IdentifierExpr&>(*field.base);
      const auto type = peek_type(interner_.view(base.name));
      if (type.has_value() && types_.is_enum(*type)) {
        for (const EnumVariant& variant : types_.info(*type).variants) {
          if (variant.name != interner_.view(field.field)) continue;
          ManifestConstant constant;
          constant.type = *type;
          constant.kind = ManifestConstant::Kind::Integer;
          constant.integer = static_cast<std::int64_t>(variant.value);
          return constant;
        }
      }
    }
    if (const auto qualified = split_qualified_name(expr, expr.span);
        qualified.has_value() && qualified->trailing.size() == 1) {
      return find_manifest_in_unit(qualified->unit, qualified->trailing[0]);
    }
    return std::nullopt;
  }
  if (expr.kind == ast::NodeKind::NullLiteral) {
    ManifestConstant constant;
    constant.kind = ManifestConstant::Kind::Null;
    return constant;
  }
  if (expr.kind == ast::NodeKind::StringLiteral) {
    ManifestConstant constant;
    constant.kind = ManifestConstant::Kind::String;
    constant.literal = &expr;
    return constant;
  }
  const auto value = eval_const_expression(
      expr, [&](InternedString name) -> std::optional<ConstValue> {
        if (const auto bound = value_bindings_.find(name); bound != value_bindings_.end()) {
          // Generic value parameters are `isize` constants.
          return ConstValue{ConstValue::Kind::Integer, bound->second, 0.0,
                            static_cast<int>(types_.info(types_.isize_type()).bits), false};
        }
        const auto found = find_manifest(name, expr.span);
        if (!found.has_value()) return std::nullopt;
        const ManifestConstant& constant = *found;
        if (constant.kind == ManifestConstant::Kind::Float) {
          return ConstValue{ConstValue::Kind::Float, 0, constant.floating};
        }
        if (constant.kind == ManifestConstant::Kind::Bool) {
          return ConstValue{ConstValue::Kind::Bool, constant.integer, 0.0};
        }
        int bits = 32;
        bool is_unsigned = false;
        if (constant.type.valid() &&
            (types_.is_integer(constant.type) || types_.is_enum(constant.type))) {
          bits = static_cast<int>(types_.info(constant.type).bits);
          is_unsigned = types_.is_integer(constant.type) &&
                        !types_.is_signed_integer(constant.type);
        }
        return ConstValue{ConstValue::Kind::Integer, constant.integer, 0.0, bits,
                          is_unsigned};
      },
      [&](const ast::Expr& at, std::string_view message) {
        if (manifest_error_reported_) return;
        manifest_error_reported_ = true;
        error(at.span, DiagId::SemaInvalidOperand, std::string(message));
      },
      [&](const ast::CastExpr& cast_expr,
          const ConstValue& input) -> std::optional<ConstValue> {
        if (cast_expr.type == nullptr) return std::nullopt;
        const TypeId target = lower_type(*cast_expr.type);
        if (types_.is_error(target)) return std::nullopt;
        const auto fail = [&](const char* message) -> std::optional<ConstValue> {
          if (!manifest_error_reported_) {
            manifest_error_reported_ = true;
            error(cast_expr.span, DiagId::SemaLiteralRange, message);
          }
          return std::nullopt;
        };
        if (types_.is_integer(target) || types_.is_enum(target)) {
          std::int64_t result = 0;
          if (input.kind == ConstValue::Kind::Integer) {
            result = input.integer;
          } else if (input.kind == ConstValue::Kind::Float) {
            if (!std::isfinite(input.floating)) {
              return fail("constant conversion requires a finite value");
            }
            const double truncated = std::trunc(input.floating);
            // The exact half-open bound: INT64_MAX rounds to 2^63 as a double, so
            // testing `> 2^63` would let 2^63 through to an undefined cast.
            const double upper = 9223372036854775808.0;  // 2^63
            if (truncated < -upper || truncated >= upper) {
              return fail("constant does not fit the target type");
            }
            result = static_cast<std::int64_t>(truncated);
          } else {
            return fail("constant conversion requires a numeric value");
          }
          const TypeId check_type = types_.is_enum(target) ? types_.int_type() : target;
          const std::uint64_t bits = types_.info(check_type).bits;
          const bool signed_type = types_.is_signed_integer(check_type);
          bool fits = true;
          if (bits < 64) {
            if (signed_type) {
              const std::int64_t low = -(std::int64_t{1} << (bits - 1));
              const std::int64_t high = (std::int64_t{1} << (bits - 1)) - 1;
              fits = result >= low && result <= high;
            } else {
              const std::uint64_t high = (std::uint64_t{1} << bits) - 1;
              fits = result >= 0 &&
                     static_cast<std::uint64_t>(result) <= high;
            }
          } else if (!signed_type) {
            fits = result >= 0;
          }
          if (!fits) return fail("constant does not fit the target type");
          return ConstValue{ConstValue::Kind::Integer, result, 0.0,
                            static_cast<int>(bits), !signed_type};
        }
        if (types_.is_float(target)) {
          if (input.kind == ConstValue::Kind::Float) {
            double result = input.floating;
            if (types_.info(target).bits == 32) {
              result = static_cast<double>(static_cast<float>(result));
            }
            return ConstValue{ConstValue::Kind::Float, 0, result};
          }
          if (input.kind == ConstValue::Kind::Integer) {
            return ConstValue{ConstValue::Kind::Float, 0,
                              static_cast<double>(input.integer)};
          }
          return fail("constant conversion requires a numeric value");
        }
        return std::nullopt;
      },
      [&](const ast::Expr& at) -> std::optional<ConstValue> {
        const auto constant = eval_manifest(at);
        if (!constant.has_value() || constant->kind != ManifestConstant::Kind::Integer) {
          return std::nullopt;
        }
        return ConstValue{ConstValue::Kind::Integer, constant->integer, 0.0,
                          static_cast<int>(types_.info(types_.isize_type()).bits), false};
      });
  if (!value.has_value()) return std::nullopt;
  ManifestConstant constant;
  switch (value->kind) {
    case ConstValue::Kind::Integer:
      constant.kind = ManifestConstant::Kind::Integer;
      constant.integer = value->integer;
      break;
    case ConstValue::Kind::Float:
      constant.kind = ManifestConstant::Kind::Float;
      constant.floating = value->floating;
      break;
    case ConstValue::Kind::Bool:
      constant.kind = ManifestConstant::Kind::Bool;
      constant.integer = value->integer;
      break;
    default: return std::nullopt;
  }
  return constant;
}

HirExprId HirBuilder::build_manifest_value(const ManifestConstant& value, Span span) {
  if (value.kind == ManifestConstant::Kind::Function) {
    return build_expr(*value.literal, value.type);
  }
  if (value.kind == ManifestConstant::Kind::String && value.literal != nullptr) {
    return build_expr(*value.literal, value.type);
  }
  if (value.kind == ManifestConstant::Kind::Null) {
    return unit_.add_expr(value.type, span, hir::HirNullLiteral{});
  }
  // Integer literals carry the two's-complement bit pattern of their expression type.
  // Manifest values are stored as signed 64-bit mathematical values, so a negative
  // `int` must be masked to 32 bits before comparison/folding (otherwise -1 becomes
  // 0xFFFFFFFFFFFFFFFF and `EOF == -1` is false).
  const auto literal_bits = [&](TypeId type) -> std::uint64_t {
    const std::uint64_t bits = types_.info(type).bits;
    if (bits == 0 || bits > 64) return static_cast<std::uint64_t>(value.integer);
    const bool is_unsigned =
        types_.is_integer(type) && !types_.is_signed_integer(type);
    return static_cast<std::uint64_t>(
        int_ops::wrap_integer(value.integer, static_cast<int>(bits), is_unsigned));
  };
  if (types_.is_enum(value.type)) {
    return unit_.add_expr(value.type, span,
                          hir::HirIntLiteral{literal_bits(value.type)});
  }
  if (types_.is_bool(value.type)) {
    return unit_.add_expr(value.type, span,
                          hir::HirBoolLiteral{value.integer != 0});
  }
  if (types_.is_integer(value.type)) {
    return unit_.add_expr(value.type, span,
                          hir::HirIntLiteral{literal_bits(value.type)});
  }
  return unit_.add_expr(value.type, span, hir::HirFloatLiteral{value.floating});
}

void HirBuilder::declare_global_consts() {
  for (std::size_t unit_index = 0; unit_index < programs_.size(); ++unit_index) {
    current_unit_ = static_cast<std::uint32_t>(unit_index);
    // Detect circular unit constants before evaluating in declaration order (A = B; B = A).
    std::unordered_map<InternedString, const ast::GlobalConstDecl*> by_name;
    for (const ast::GlobalConstDecl* declaration : programs_[unit_index]->global_consts) {
      if (declaration->init != nullptr) by_name.emplace(declaration->name, declaration);
    }
    std::unordered_map<std::uint32_t, int> color;
    std::vector<InternedString> stack;
    std::unordered_set<std::uint32_t> cyclic;
    std::function<void(const ast::Expr&, std::vector<InternedString>&)> collect_refs =
        [&](const ast::Expr& expr, std::vector<InternedString>& out) {
          switch (expr.kind) {
            case ast::NodeKind::Identifier: {
              const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
              if (by_name.contains(identifier.name)) out.push_back(identifier.name);
              break;
            }
            case ast::NodeKind::Paren:
              collect_refs(*static_cast<const ast::ParenExpr&>(expr).inner, out);
              break;
            case ast::NodeKind::Unary:
              collect_refs(*static_cast<const ast::UnaryExpr&>(expr).operand, out);
              break;
            case ast::NodeKind::Binary: {
              const auto& binary = static_cast<const ast::BinaryExpr&>(expr);
              collect_refs(*binary.lhs, out);
              collect_refs(*binary.rhs, out);
              break;
            }
            case ast::NodeKind::Cast:
              collect_refs(*static_cast<const ast::CastExpr&>(expr).value, out);
              break;
            default: break;
          }
        };
    std::function<void(InternedString)> visit = [&](InternedString name) {
      int& state = color[name.value()];
      if (state == 1) {
        const auto found = std::find(stack.begin(), stack.end(), name);
        for (auto it = found; it != stack.end(); ++it) cyclic.insert(it->value());
        error(by_name.at(name)->span, DiagId::SemaNotConstant,
              "circular constant definition involving `" +
                  std::string(interner_.view(name)) + "`");
        return;
      }
      if (state == 2) return;
      state = 1;
      stack.push_back(name);
      std::vector<InternedString> refs;
      collect_refs(*by_name.at(name)->init, refs);
      for (InternedString reference : refs) visit(reference);
      stack.pop_back();
      state = 2;
    };
    for (const auto& entry : by_name) visit(entry.first);
    for (const ast::GlobalConstDecl* declaration : programs_[unit_index]->global_consts) {
      if (cyclic.contains(declaration->name.value())) continue;
      if (manifest_symbols_.contains(declaration->name)) {
        bool duplicate = false;
        for (const ManifestSymbol& symbol : manifest_symbols_[declaration->name]) {
          if (symbol.unit == current_unit_) duplicate = true;
        }
        if (duplicate) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "duplicate unit-level constant '" +
                    std::string(interner_.view(declaration->name)) + "'");
          continue;
        }
      }
      if (declaration->type == nullptr) continue;
      const TypeId type = lower_type(*declaration->type);
      if (types_.is_error(type)) continue;
      const bool integer = types_.is_integer(type);
      const bool floating = types_.is_float(type);
      const bool boolean = types_.is_bool(type);
      const bool string = is_string_type(type);
      const bool pointer = types_.is_pointer(type) ||
                           types_.is_function_pointer(type) ||
                           types_.is_delegate(type);
      const bool enum_type = types_.is_enum(type);
      if (!integer && !floating && !boolean && !string && !pointer && !enum_type) {
        error(declaration->span, DiagId::SemaTypeMismatch,
              "a unit-level const must be a scalar, pointer, delegate, or String value");
        continue;
      }
      if (declaration->init == nullptr) continue;
      manifest_error_reported_ = false;
      auto value = eval_manifest(*declaration->init);
      if (!value.has_value()) {
        if (!manifest_error_reported_) {
          error(declaration->init->span, DiagId::SemaNotConstant,
                "a unit-level const initializer must be a compile-time constant");
        }
        continue;
      }
      if (enum_type) {
        if (value->kind != ManifestConstant::Kind::Integer) {
          error(declaration->init->span, DiagId::SemaTypeMismatch,
                "an enum constant requires an enum variant initializer");
          continue;
        }
        value->type = type;
        manifest_symbols_[declaration->name].push_back(
          {*value, current_unit_, effective_visibility(declaration->visibility)});
        continue;
      }
      if (pointer) {
        if (value->kind == ManifestConstant::Kind::Function &&
            types_.is_function_pointer(type)) {
          value->type = type;
          manifest_symbols_[declaration->name].push_back(
              {*value, current_unit_, effective_visibility(declaration->visibility)});
          continue;
        }
        if (value->kind != ManifestConstant::Kind::Null) {
          error(declaration->init->span, DiagId::SemaTypeMismatch,
                "a pointer unit const requires a null initializer");
          continue;
        }
        value->type = type;
        manifest_symbols_[declaration->name].push_back(
          {*value, current_unit_, effective_visibility(declaration->visibility)});
        continue;
      }
      if (string) {
        if (value->kind != ManifestConstant::Kind::String) {
          error(declaration->init->span, DiagId::SemaTypeMismatch,
                "a String constant requires a string literal initializer");
          continue;
        }
        value->type = type;
        manifest_symbols_[declaration->name].push_back(
          {*value, current_unit_, effective_visibility(declaration->visibility)});
        continue;
      }
      if (floating) {
        if (value->kind == ManifestConstant::Kind::Bool) {
          error(declaration->init->span, DiagId::SemaTypeMismatch,
                "cannot initialize a float constant from bool");
          continue;
        }
        if (value->kind == ManifestConstant::Kind::Integer) {
          value->floating = static_cast<double>(value->integer);
          value->kind = ManifestConstant::Kind::Float;
        }
      } else if (value->kind == ManifestConstant::Kind::Float) {
        error(declaration->init->span, DiagId::SemaTypeMismatch,
              "cannot initialize an integer constant from float");
        continue;
      } else if (boolean != (value->kind == ManifestConstant::Kind::Bool)) {
        error(declaration->init->span, DiagId::SemaTypeMismatch,
              "constant initializer type does not match its declared type");
        continue;
      }
      if (integer && value->kind == ManifestConstant::Kind::Integer) {
        // S02.5.R07.5: the constant must fit its declared type.
        const std::uint64_t bits = types_.info(type).bits;
        const bool signed_integer = types_.is_signed_integer(type);
        bool fits = true;
        if (bits < 64) {
          if (signed_integer) {
            const std::int64_t min = -(std::int64_t{1} << (bits - 1));
            const std::int64_t max = (std::int64_t{1} << (bits - 1)) - 1;
            fits = value->integer >= min && value->integer <= max;
          } else {
            fits = value->integer >= 0 &&
                   static_cast<std::uint64_t>(value->integer) <
                       (std::uint64_t{1} << bits);
          }
        } else if (!signed_integer) {
          // A 64-bit unsigned type can hold any 64-bit pattern.
          fits = true;
        }
        if (!fits) {
          error(declaration->init->span, DiagId::SemaNotConstant,
                "integer constant is out of range for its declared type");
          continue;
        }
      }
      value->type = type;
      manifest_symbols_[declaration->name].push_back(
          {*value, current_unit_, effective_visibility(declaration->visibility)});
    }
  }
}

bool HirBuilder::validate_default_arguments(
    const std::vector<ast::Param>& params, bool allowed, Span span) {
  bool ok = true;
  bool saw_default = false;
  for (const ast::Param& param : params) {
    if (param.default_value == nullptr) {
      if (saw_default) {
        error(param.span, DiagId::SemaTypeMismatch,
              "default arguments must be trailing parameters");
        ok = false;
      }
      continue;
    }
    saw_default = true;
    if (!allowed) {
      error(param.span, DiagId::SemaUnsupported,
            "default arguments are not allowed here");
      ok = false;
    }
    if (param.mode != ast::ParamMode::Value && param.mode != ast::ParamMode::Const) {
      error(param.span, DiagId::SemaTypeMismatch,
            "only by-value parameters may have default arguments");
      ok = false;
    }
    if (!eval_manifest(*param.default_value).has_value()) {
      error(param.default_value->span, DiagId::SemaNotConstant,
            "a default argument must be a compile-time constant");
      ok = false;
    }
  }
  (void)span;
  return ok;
}

void HirBuilder::store_default_arguments(FuncId function,
                                         const std::vector<ast::Param>& params,
                                         std::size_t offset) {
  std::vector<const ast::Expr*> defaults(offset + params.size(), nullptr);
  bool any = false;
  for (std::size_t i = 0; i < params.size(); ++i) {
    defaults[offset + i] = params[i].default_value;
    any = any || params[i].default_value != nullptr;
  }
  if (any) parameter_defaults_[function.value()] = std::move(defaults);
}

void HirBuilder::fill_default_arguments(FuncId function, std::vector<HirExprId>& args,
                                        Span span) {
  const hir::HirFunction& callee = unit_.function(function);
  const auto found = parameter_defaults_.find(function.value());
  if (args.size() >= callee.params.size()) return;
  if (found == parameter_defaults_.end()) {
    error(span, DiagId::SemaArgumentCount,
          "function '" + std::string(interner_.view(callee.name)) + "' expects " +
              std::to_string(callee.params.size()) + " argument(s), got " +
              std::to_string(args.size()));
    return;
  }
  const std::vector<const ast::Expr*>& defaults = found->second;
  for (std::size_t i = args.size(); i < callee.params.size(); ++i) {
    if (i >= defaults.size() || defaults[i] == nullptr) {
      error(span, DiagId::SemaArgumentCount,
            "function '" + std::string(interner_.view(callee.name)) +
                "' is missing argument " + std::to_string(i + 1));
      return;
    }
    const hir::HirLocal& parameter = callee.locals[callee.params[i].value()];
    HirExprId value = build_expr(*defaults[i], parameter.type);
    args.push_back(materialize_copy(value, span));
  }
}

bool HirBuilder::extern_signature_matches(const ast::FuncDecl& declaration,
                                          const hir::HirFunction& existing) {
  if (!existing.is_extern || existing.is_variadic != declaration.is_variadic) {
    return false;
  }
  const TypeId return_type = declaration.return_type != nullptr
                                 ? lower_type(*declaration.return_type)
                                 : types_.void_type();
  if (!types_.const_compatible(existing.return_type, return_type) ||
      existing.params.size() != declaration.params.size()) {
    return false;
  }
  for (std::size_t i = 0; i < declaration.params.size(); ++i) {
    const ast::Param& param = declaration.params[i];
    const TypeId type = param.type != nullptr ? lower_type(*param.type)
                                              : types_.error_type();
    if (!types_.const_compatible(existing.locals[existing.params[i].value()].type,
                                 type)) {
      return false;
    }
  }
  return true;
}

bool HirBuilder::same_extern_signature(const hir::HirFunction& left,
                                       const hir::HirFunction& right) const {
  if (!left.is_extern || !right.is_extern ||
      left.is_variadic != right.is_variadic ||
      !types_.const_compatible(left.return_type, right.return_type) ||
      left.params.size() != right.params.size()) {
    return false;
  }
  for (std::size_t i = 0; i < left.params.size(); ++i) {
    if (!types_.const_compatible(left.locals[left.params[i].value()].type,
                                 right.locals[right.params[i].value()].type)) {
      return false;
    }
  }
  return true;
}

void HirBuilder::declare_functions() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::FuncDecl* function : programs_[unit]->functions) {
    const std::string name(interner_.view(function->name));
    const ast::Visibility visibility = effective_visibility(function->visibility);
    if (!function->type_params.empty()) {
      if (function->is_export) {
        error(function->span, DiagId::SemaUnsupported,
              "a generic declaration cannot be 'export'ed");
        continue;
      }
      (void)validate_default_arguments(function->params, false, function->span);
      std::vector<GenericFuncDecl>& symbols = generic_funcs_[name];
      bool duplicate_in_unit = false;
      for (const GenericFuncDecl& symbol : symbols) {
        if (symbol.unit == current_unit_) {
          error(function->span, DiagId::SemaDuplicateName,
                "duplicate generic function '" + name + "'");
          duplicate_in_unit = true;
        }
      }
      if (!duplicate_in_unit) {
        symbols.push_back(GenericFuncDecl{function, current_unit_, visibility});
      }
      continue;
    }
    bool duplicate = false;
    if (const auto found = function_symbols_.find(function->name);
        found != function_symbols_.end()) {
      for (const FunctionSymbol& symbol : found->second) {
        const bool same_unit = symbol.unit == current_unit_;
        const bool visible = symbol.visibility != ast::Visibility::Private &&
                             visibility != ast::Visibility::Private;
        if (!same_unit && !visible) continue;
        if (same_unit) {
          duplicate = true;
          break;
        }
        // C headers are commonly bound by several units; identical `extern`
        // declarations of the same symbol are one declaration, not a conflict.
        if (!function->is_extern || !symbol.id.valid() ||
            symbol.id.value() >= unit_.functions.size() ||
            !unit_.function(symbol.id).is_extern ||
            !extern_signature_matches(*function, unit_.function(symbol.id))) {
          duplicate = true;
          break;
        }
      }
    }
    if (duplicate) {
      if (name == "main") {
        error(function->span, DiagId::SemaDuplicateName,
              "`main` cannot be overloaded (at most one `main` per unit)");
      } else {
        bool extern_mismatch = false;
        for (const FunctionSymbol& symbol : function_symbols_[function->name]) {
          if (symbol.unit != current_unit_ &&
              (symbol.visibility == ast::Visibility::Private ||
               visibility == ast::Visibility::Private)) {
            continue;
          }
          if (symbol.id.valid() && symbol.id.value() < unit_.functions.size() &&
              unit_.function(symbol.id).is_extern != function->is_extern) {
            extern_mismatch = true;
          }
        }
        if (extern_mismatch) {
          error(function->span, DiagId::SemaDuplicateName,
                "function `" + name + "` cannot be declared both `extern` and normal");
        } else {
          error(function->span, DiagId::SemaDuplicateName,
                "duplicate function '" + name + "'");
        }
      }
    }

    hir::HirFunction lowered;
    lowered.name = function->name;
    lowered.return_type =
        function->return_type ? lower_type(*function->return_type) : types_.error_type();
    if (types_.kind(lowered.return_type) == TypeKind::Array) {
      error(function->span, DiagId::SemaUnsupported,
            "a static array cannot be returned by value; return a pointer or use an "
            "out-parameter");
    }
    lowered.returns_ref = function->returns_ref;
    lowered.returns_const_ref = function->returns_const_ref;
    check_ref_return_type(lowered, function->span);
    lowered.is_extern = function->is_extern;
    lowered.is_export = function->is_export;
    lowered.is_unsafe = function->is_unsafe;
    lowered.is_noexcept = function->is_noexcept;
    lowered.is_variadic = function->is_variadic;

    std::unordered_map<InternedString, bool> seen_params;
    for (const ast::Param& param : function->params) {
      TypeId type = param.type ? lower_type(*param.type) : types_.error_type();
      if (types_.is_void(type)) {
        error(param.span, DiagId::SemaVoidValue, "parameter cannot have type 'void'");
        type = types_.error_type();
      }
      if (!param.name.valid()) continue;
      if (!seen_params.emplace(param.name, true).second) {
        error(param.span, DiagId::SemaDuplicateName,
              "duplicate parameter '" + std::string(interner_.view(param.name)) + "'");
        continue;
      }
      if (param.mode != ast::ParamMode::Ref && param.mode != ast::ParamMode::ConstRef &&
          param.mode != ast::ParamMode::MoveRef &&
          types_.kind(type) == TypeKind::Array) {
        error(param.span, DiagId::SemaUnsupported,
              "a static array cannot be passed by value; declare the parameter "
              "'const ref' or as a pointer");
      }
      if ((function->is_extern || function->is_export) &&
          param.mode == ast::ParamMode::Move) {
        error(param.span, DiagId::SemaUnsupported,
              "'move' parameters are not part of the C ABI");
      }
      const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
      const bool by_ref = param.mode == ast::ParamMode::Ref ||
                          param.mode == ast::ParamMode::ConstRef ||
                          param.mode == ast::ParamMode::MoveRef;
      const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
      const hir::ParamMode stored_mode =
          by_ref || param.mode == ast::ParamMode::Move ? param_mode(param.mode)
                                                       : hir::ParamMode::Value;
      lowered.locals.push_back({param.name, local_type, true,
                                param_is_const(param.mode), param.span, by_ref,
                                stored_mode});
      lowered.params.push_back(local);
    }

    if (name == "main" && !function->is_extern && !function->is_export) {
      // S06.6.R01: `int main()` or `int main(int argc, char** argv)`.
      if (lowered.return_type != types_.int_type()) {
        error(function->span, DiagId::SemaTypeMismatch, "`main` must return `int`");
      }
      if (!function->params.empty() && function->params.size() != 2) {
        error(function->span, DiagId::SemaArgumentCount,
              "`main` must have either no parameters or exactly 2");
      } else if (function->params.size() == 2) {
        const TypeId first = function->params[0].type != nullptr
                                 ? lower_type(*function->params[0].type)
                                 : types_.error_type();
        const TypeId second = function->params[1].type != nullptr
                                  ? lower_type(*function->params[1].type)
                                  : types_.error_type();
        if (first != types_.int_type()) {
          error(function->params[0].span, DiagId::SemaTypeMismatch,
                "`main`'s first parameter must be `int`");
        }
        const bool argv_ok =
            types_.is_pointer(second) && types_.is_pointer(types_.info(second).element) &&
            types_.info(types_.info(second).element).element == types_.char_type();
        if (!argv_ok) {
          error(function->params[1].span, DiagId::SemaTypeMismatch,
                "`main`'s second parameter must be `char**`");
        }
      }
    }

    if (function->is_extern || function->is_export) {
      
      if (!c_abi_compatible(lowered.return_type)) {
        error(function->span, DiagId::SemaTypeMismatch,
              "extern return type is not C-compatible");
      }
      for (LocalId param : lowered.params) {
        if (!c_abi_compatible(lowered.locals[param.value()].type)) {
          error(function->span, DiagId::SemaTypeMismatch,
                "extern parameter type is not C-compatible");
        }
      }
      if (function->is_export) {
        if (function->body == nullptr) {
          error(function->span, DiagId::SemaUnsupported,
                "an export function requires a body");
        }
        if (!function->is_noexcept) {
          error(function->span, DiagId::SemaUnsupported,
                "export functions must be noexcept until catch-all boundaries exist");
        }
      }
    }

    const bool defaults_ok = validate_default_arguments(
        function->params, !function->is_extern && !function->is_export, function->span);
    const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
    if (function->is_builtin) {
      (void)validate_builtin_function(*function, unit_.function(id), current_unit_, visibility,
                                      id);
    }
    if (defaults_ok) store_default_arguments(id, function->params, 0);
    if (!duplicate) {
      function_symbols_[function->name].push_back({id, current_unit_, visibility});
    }
    if (function->body != nullptr) {
      bodies_.push_back(
          {id, function, nullptr, TypeId{}, LocalId{}, false, current_unit_, {}, {}, false, {}});
    }
    }

    // Methods become ordinary unit functions whose first parameter is `this: T*` (or the
    // class handle). Declared methods and `extend T { ... }` methods share this one path.
    struct MethodEntry {
      TypeId owner;
      const ast::FuncDecl* method;
      std::uint32_t unit;
      bool is_extension;
    };
    std::vector<MethodEntry> method_entries;
    for (const ast::StructDecl* declaration : programs_[unit]->structs) {
      std::optional<TypeId> owner;
      if (const auto found = type_symbols_.find(declaration->name);
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_) owner = symbol.type;
        }
      }
      if (!owner.has_value()) continue;
      for (const ast::FuncDecl* method : declaration->methods) {
        method_entries.push_back({*owner, method, current_unit_, false});
      }
    }
    for (const auto& [owner_value, methods] : extension_methods_) {
      for (const ExtensionMethod& method : methods) {
        if (method.unit != static_cast<std::uint32_t>(unit)) continue;
        method_entries.push_back(
            {TypeId{owner_value}, method.declaration, method.unit, true});
      }
    }

    for (const MethodEntry& entry : method_entries) {
      current_unit_ = entry.unit;
      const TypeId owner_type = entry.owner;
      const ast::FuncDecl* method = entry.method;
      const std::string owner_name(types_.name(owner_type));
      // S03.2.R? : a method and a field of the same type cannot share a name.
      if (!method->is_constructor && !method->is_destructor && !method->is_operator) {
        const std::string_view method_name = interner_.view(method->name);
        for (const StructField& field : types_.info(owner_type).fields) {
          if (field.name == method_name) {
            error(method->span, DiagId::SemaDuplicateName,
                  "method '" + std::string(method_name) + "' in '" + owner_name +
                      "' has the same name as a field");
            break;
          }
        }
      }
      const TypeId this_base =
          method->is_const_method ? types_.const_type(owner_type) : owner_type;
      const TypeId this_type =
          types_.is_class(owner_type) ? this_base : types_.pointer_to(this_base);
      const bool copy_ctor = method->is_copy_constructor;
      const bool move_ctor = method->is_move_constructor;
      const bool copy_assign = method->is_copy_assignment;
      const bool move_assign = method->is_move_assignment;
      const bool lifecycle_hook = copy_ctor || move_ctor || copy_assign || move_assign;
      const bool is_operator = method->is_operator;
      const bool is_static = method->is_static_method;
      if (method->is_move_method) {
        if (is_static || method->is_const_method || method->returns_ref ||
            lifecycle_hook || method->is_constructor || method->is_destructor ||
            is_operator) {
          error(method->span, DiagId::SemaUnsupported,
                "a move receiver is only allowed on a non-static, non-const value method");
          continue;
        }
        if (types_.is_class(owner_type)) {
          error(method->span, DiagId::SemaUnsupported,
                "a move receiver is only allowed on a struct or variant");
          continue;
        }
      }
      if (is_static && is_operator) {
        lower_static_operator(method, owner_type, entry.unit, {});
        continue;
      }
      if (is_static &&
          (lifecycle_hook || method->is_constructor || method->is_destructor)) {
        error(method->span, DiagId::SemaUnsupported,
              "constructors, destructors, and lifecycle hooks cannot be static");
        continue;
      }
      const std::string op_symbol =
          is_operator ? std::string(interner_.view(method->operator_symbol)) : std::string();
      const std::uint64_t key =
          method_key(owner_type, is_operator ? method->operator_symbol : method->name);
      std::string display;
      if (copy_ctor) {
        display = owner_name + ".__copy_ctor";
      } else if (move_ctor) {
        display = owner_name + ".__move_ctor";
      } else if (copy_assign) {
        display = owner_name + ".__copy_assign";
      } else if (move_assign) {
        display = owner_name + ".__move_assign";
      } else if (is_operator) {
        const std::uint32_t ordinal = operator_counts_[key]++;
        display = owner_name + ".__op_" + operator_tag(op_symbol) + "_" +
                  std::to_string(ordinal);
      } else if (method->is_constructor) {
        display = owner_name + ".__ctor";
      } else if (method->is_destructor) {
        display = owner_name + ".__dtor";
      } else {
        display = owner_name + "." + std::string(interner_.view(method->name));
      }

      if (!method->type_params.empty()) {
        if (lifecycle_hook || is_operator) {
          error(method->span, DiagId::SemaUnsupported,
                "lifecycle hooks and operators cannot be generic");
          continue;
        }
        if (method->is_constructor || method->is_destructor) {
          error(method->span, DiagId::SemaUnsupported,
                "constructors and destructors cannot be generic");
          continue;
        }
        if (const auto existing = generic_methods_.find(key);
            existing != generic_methods_.end()) {
          if (!entry.is_extension || !existing->second.is_extension ||
              existing->second.unit == entry.unit) {
            error(method->span, DiagId::SemaDuplicateName,
                  "duplicate generic method '" + display + "'");
            continue;
          }
          extra_generic_extension_methods_[key].push_back(
              GenericMethodDecl{method, entry.unit, owner_type, true, {}});
          continue;
        }
        generic_methods_.emplace(
            key, GenericMethodDecl{method, current_unit_, owner_type,
                                   entry.is_extension, {}});
        continue;
      }

      hir::HirFunction lowered;
      lowered.name = interner_.intern(display);
      if (method->is_destructor) {
        if (dtor_ids_.contains(owner_type.value())) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate destructor for '" + owner_name + "'");
          continue;
        }
        lowered.return_type = types_.void_type();
      } else if (method->is_constructor) {
        lowered.return_type = types_.void_type();
      } else if (copy_assign || move_assign) {
        lowered.return_type = types_.void_type();
      } else if (is_operator) {
        lowered.return_type =
            method->return_type ? lower_type(*method->return_type) : types_.error_type();
        lowered.returns_ref = method->returns_ref;
        lowered.returns_const_ref = method->returns_const_ref;
        check_ref_return_type(lowered, method->span);
        lowered.is_noexcept = method->is_noexcept;
        lowered.is_const_method = method->is_const_method;
        lowered.is_operator = true;
        lowered.operator_symbol = method->operator_symbol;
      } else {
        if (is_static) {
          if (method_ids_.contains(key) || static_method_ids_.contains(key)) {
            error(method->span, DiagId::SemaDuplicateName,
                  "duplicate method '" + display + "'");
            continue;
          }
        } else if ((method_ids_.contains(key) || static_method_ids_.contains(key)) &&
                   (!entry.is_extension || !is_extension_method(key) ||
                    extension_method_units_.at(key) == entry.unit)) {
          error(method->span, DiagId::SemaDuplicateName, "duplicate method '" + display + "'");
          continue;
        }
        lowered.return_type =
            method->return_type ? lower_type(*method->return_type) : types_.error_type();
        lowered.returns_ref = method->returns_ref;
        lowered.returns_const_ref = method->returns_const_ref;
        check_ref_return_type(lowered, method->span);
        lowered.is_noexcept = method->is_noexcept;
        lowered.is_unsafe = method->is_unsafe;
        lowered.is_const_method = method->is_const_method;
        lowered.is_move_method = method->is_move_method;
        lowered.is_static_method = is_static;
      }

      const LocalId this_local = is_static ? LocalId{} : LocalId{0};
      if (!is_static) {
        lowered.locals.push_back(
            {interner_.intern("this"), this_type, true, false, method->span, false});
        lowered.params.push_back(this_local);
      }

      std::unordered_map<InternedString, bool> seen_params;
      for (const ast::Param& param : method->params) {
        TypeId type = param.type ? lower_type(*param.type) : types_.error_type();
        if (types_.is_void(type)) {
          error(param.span, DiagId::SemaVoidValue, "parameter cannot have type 'void'");
          type = types_.error_type();
        }
        if (!param.name.valid()) continue;
        if (!seen_params.emplace(param.name, true).second) {
          error(param.span, DiagId::SemaDuplicateName,
                "duplicate parameter '" + std::string(interner_.view(param.name)) + "'");
          continue;
        }
        const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
        const bool allow_ref = true;
        const bool by_ref = allow_ref &&
                            (param.mode == ast::ParamMode::Ref ||
                             param.mode == ast::ParamMode::ConstRef ||
                             param.mode == ast::ParamMode::MoveRef);
        const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
        const hir::ParamMode stored_mode =
            by_ref || lifecycle_hook || param.mode == ast::ParamMode::Move
                ? param_mode(param.mode)
                : hir::ParamMode::Value;
        lowered.locals.push_back({param.name, local_type, true,
                                  param_is_const(param.mode), param.span,
                                  by_ref, stored_mode});
        lowered.params.push_back(local);
      }

      if (lifecycle_hook) {
        if (types_.is_class(owner_type)) {
          error(method->span, DiagId::SemaUnsupported,
                "lifecycle hooks are only supported on structs");
        }
        const bool is_ctor = copy_ctor || move_ctor;
        const hir::ParamMode expected_mode =
            (copy_ctor || copy_assign) ? hir::ParamMode::ConstRef : hir::ParamMode::Move;
        const hir::ParamMode actual_mode =
            lowered.params.size() > 1
                ? lowered.locals[lowered.params[1].value()].mode
                : hir::ParamMode::Value;
        const TypeId parameter_type = lowered.params.size() > 1
                                       ? lowered.locals[lowered.params[1].value()].type
                                       : types_.error_type();
        const bool parameter_by_ref =
            lowered.params.size() > 1 &&
            lowered.locals[lowered.params[1].value()].is_ref;
        const TypeId actual_type =
            parameter_by_ref && types_.is_pointer(parameter_type)
                ? types_.info(parameter_type).element
                : parameter_type;
        if (method->params.size() != 1 || actual_type != owner_type ||
            actual_mode != expected_mode) {
          error(method->span, DiagId::SemaTypeMismatch,
                std::string(is_ctor ? "a copy/move constructor" : "an assignment operator") +
                    " must take a single '" + owner_name +
                    "' parameter by " + (expected_mode == hir::ParamMode::Move ? "move" : "const ref"));
        }
        if (!is_ctor && method->return_type != nullptr &&
            !types_.is_void(lower_type(*method->return_type))) {
          error(method->span, DiagId::SemaTypeMismatch,
                "an assignment operator must return void");
        }
        auto& hooks = copy_ctor   ? copy_ctor_ids_
                      : move_ctor ? move_ctor_ids_
                      : copy_assign ? copy_assign_ids_
                                    : move_assign_ids_;
        if (hooks.contains(owner_type.value())) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate lifecycle hook for '" + owner_name + "'");
        }
      }

      if (is_operator && !lifecycle_hook) {
        const std::size_t operand_count = lowered.params.size() - 1;
        const auto operand = [&](std::size_t i) -> const hir::HirLocal& {
          return lowered.locals[lowered.params[i + 1].value()];
        };
        const auto value_or_const_ref = [&](std::size_t i) {
          const hir::ParamMode mode = operand(i).mode;
          return mode == hir::ParamMode::Value || mode == hir::ParamMode::Const ||
                 mode == hir::ParamMode::ConstRef;
        };
        const bool unary =
            op_symbol == "~" ||
            ((op_symbol == "+" || op_symbol == "-") && operand_count == 0);
        const bool compare = op_symbol == "==" || op_symbol == "!=" ||
                             op_symbol == "<" || op_symbol == "<=" ||
                             op_symbol == ">" || op_symbol == ">=";
        const bool compound = op_symbol == "+=" || op_symbol == "-=" ||
                              op_symbol == "*=" || op_symbol == "/=" ||
                              op_symbol == "%=" || op_symbol == "&=" ||
                              op_symbol == "|=" || op_symbol == "^=" ||
                              op_symbol == "<<=" || op_symbol == ">>=";
        const bool binary = op_symbol == "+" || op_symbol == "-" ||
                            op_symbol == "*" || op_symbol == "/" ||
                            op_symbol == "%" || op_symbol == "&" ||
                            op_symbol == "|" || op_symbol == "^" ||
                            op_symbol == "<<" || op_symbol == ">>";
        const bool index = op_symbol == "[]";
        if (op_symbol == "=") {
          error(method->span, DiagId::SemaUnsupported,
                "operator= is reserved for copy/move lifecycle hooks");
        } else if (index) {
          if (operand_count < 1 || operand_count > 3) {
            error(method->span, DiagId::SemaArgumentCount,
                  "operator[] takes one to three isize indices");
          }
          for (std::size_t i = 0; i < operand_count; ++i) {
            if (operand(i).type != types_.isize_type()) {
              error(method->span, DiagId::SemaTypeMismatch,
                    "operator[] indices must be isize");
            }
          }
          if (types_.is_void(lowered.return_type)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "operator[] must return a value");
          }
        } else if (unary) {
          if (operand_count != 0) {
            error(method->span, DiagId::SemaArgumentCount,
                  "unary operator '" + op_symbol + "' takes no operand");
          }
          if (!lowered.is_const_method) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "unary operator '" + op_symbol + "' must be const");
          }
          if (types_.is_void(lowered.return_type)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "unary operator '" + op_symbol + "' must return a value");
          }
        } else if (binary || compare) {
          if (operand_count != 1) {
            error(method->span, DiagId::SemaArgumentCount,
                  "binary operator '" + op_symbol + "' takes one operand");
          } else if (!value_or_const_ref(0)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "operator operands must be by value or const ref");
          }
          if (!lowered.is_const_method) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "binary operator '" + op_symbol + "' must be const");
          }
          if (compare && !types_.is_bool(lowered.return_type)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "comparison operator '" + op_symbol + "' must return bool");
          } else if (!compare && types_.is_void(lowered.return_type)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "binary operator '" + op_symbol + "' must return a value");
          }
        } else if (compound) {
          if (operand_count != 1) {
            error(method->span, DiagId::SemaArgumentCount,
                  "compound assignment '" + op_symbol + "' takes one operand");
          } else if (!value_or_const_ref(0)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "operator operands must be by value or const ref");
          }
          if (lowered.is_const_method) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "compound assignment '" + op_symbol + "' must not be const");
          }
          if (!types_.is_void(lowered.return_type)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "compound assignment '" + op_symbol + "' must return void");
          }
        } else {
          error(method->span, DiagId::SemaUnsupported,
                "operator '" + op_symbol + "' is not supported");
        }

        for (FuncId existing : operator_ids_[key]) {
          const hir::HirFunction& other = unit_.function(existing);
          if (other.params.size() != lowered.params.size()) continue;
          bool same = true;
          for (std::size_t p = 1; p < lowered.params.size(); ++p) {
            const hir::HirLocal& mine = lowered.locals[lowered.params[p].value()];
            const hir::HirLocal& theirs = other.locals[other.params[p].value()];
            if (mine.type != theirs.type || mine.mode != theirs.mode) {
              same = false;
              break;
            }
          }
          if (same) {
            error(method->span, DiagId::SemaDuplicateName,
                  "duplicate operator '" + op_symbol + "' for '" + owner_name + "'");
            break;
          }
        }
      }

      bool duplicate_constructor = false;
      if (method->is_constructor && !(copy_ctor || move_ctor)) {
        for (FuncId existing : ctor_lists_[owner_type.value()]) {
          const hir::HirFunction& other = unit_.function(existing);
          if (other.params.size() != lowered.params.size()) continue;
          bool same = true;
          for (std::size_t p = 0; p < lowered.params.size(); ++p) {
            if (other.locals[other.params[p].value()].type !=
                lowered.locals[lowered.params[p].value()].type) {
              same = false;
              break;
            }
          }
          if (same) duplicate_constructor = true;
        }
        if (duplicate_constructor) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate constructor for '" + owner_name + "'");
          continue;
        }
      }

      lowered.is_noexcept = method->is_noexcept || method->is_destructor;
      lowered.is_class_method = !is_static && types_.is_class(owner_type);
      lowered.is_constructor = method->is_constructor;
      if (method->is_constructor) lowered.constructor_owner = owner_type;
      if (lowered.is_const_method && lowered.returns_ref &&
          !lowered.returns_const_ref) {
        error(method->span, DiagId::SemaConstAssignment,
              "a const method must return a const ref, not a mutable ref");
      }
      const bool defaults_allowed = !method->is_constructor &&
                                    !method->is_destructor && !lifecycle_hook &&
                                    !is_operator;
      const bool defaults_ok = validate_default_arguments(
          method->params, defaults_allowed, method->span);
      const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
      if (defaults_ok && defaults_allowed) {
        store_default_arguments(id, method->params, is_static ? 0 : 1);
      }
      if (method->is_destructor) {
        dtor_ids_.emplace(owner_type.value(), id);
      } else if (copy_ctor || move_ctor) {
        (copy_ctor ? copy_ctor_ids_ : move_ctor_ids_).emplace(owner_type.value(), id);
        constructor_functions_.insert(id.value());
        ctor_private_by_id_[id.value()] = method->is_private;
      } else if (copy_assign || move_assign) {
        (copy_assign ? copy_assign_ids_ : move_assign_ids_).emplace(owner_type.value(), id);
      } else if (is_operator) {
        operator_ids_[key].push_back(id);
        operator_types_.insert(owner_type.value());
      } else if (method->is_constructor) {
        ctor_lists_[owner_type.value()].push_back(id);
        constructor_functions_.insert(id.value());
        ctor_private_by_id_[id.value()] = method->is_private;
        ctor_ids_.emplace(owner_type.value(), id);
        ctor_private_.emplace(owner_type.value(), method->is_private);
      } else {
        if (is_static) {
          static_method_ids_.emplace(key, id);
          static_method_private_.emplace(key, method->is_private);
        } else if (method_ids_.contains(key)) {
          extra_extension_methods_[key].push_back({id, entry.unit});
        } else {
          method_ids_.emplace(key, id);
          method_private_.emplace(key, method->is_private);
          if (entry.is_extension) extension_method_units_.emplace(key, entry.unit);
        }
      }
      if (method->body != nullptr) {
        bodies_.push_back(
            {id, method, nullptr, owner_type, this_local, method->is_const_method,
             current_unit_, {}, {}, is_static, {}});
      }
    }
  }
}

std::vector<HirStmtId> HirBuilder::build_member_initializers(const ast::FuncDecl* function,
                                                                 TypeId owner,
                                                                 bool synthesized) {
  std::vector<HirStmtId> result;
  // A synthesized zero-argument constructor has no AST function; body-only entries (such
  // as materialized interface defaults) pass a null function too, so the flag is explicit.
  if (!synthesized &&
      (function == nullptr || !function->is_constructor ||
       function->is_copy_constructor || function->is_move_constructor)) {
    return result;
  }
  if (!owner.valid() || (!types_.is_struct(owner) && !types_.is_class(owner))) {
    return result;
  }
  if (!current_this_.valid()) return result;
  const std::vector<StructField> fields = types_.info(owner).fields;
  const ast::StructDecl* declaration = nullptr;
  for (const auto& [type, decl] : declared_structs_) {
    if (type == owner) {
      declaration = decl;
      break;
    }
  }
  if (declaration == nullptr) {
    if (const auto found = generic_instance_decls_.find(owner.value());
        found != generic_instance_decls_.end()) {
      declaration = found->second;
    }
  }
  std::unordered_map<std::string_view, const ast::FieldDecl*> field_decls;
  if (declaration != nullptr) {
    for (const ast::FieldDecl& field : declaration->fields) {
      if (field.name.valid()) field_decls.emplace(interner_.view(field.name), &field);
    }
  }
  std::unordered_map<std::string_view, const ast::Expr*> explicit_inits;
  if (!synthesized) {
    for (const ast::MemberInit& init : function->member_inits) {
      explicit_inits[interner_.view(init.name)] = init.value;
    }
    // S07.2.R03.4: every entry names a field (or the type for delegation).
    const std::string_view owner_name =
        declaration != nullptr ? interner_.view(declaration->name)
                               : types_.name(owner);
    bool has_delegation = false;
    for (const ast::MemberInit& init : function->member_inits) {
      const std::string_view name = interner_.view(init.name);
      if (name == owner_name || name == types_.name(owner)) {
        has_delegation = true;
        continue;
      }
      bool is_field = false;
      for (const StructField& field : fields) {
        if (field.name == std::string(name)) {
          is_field = true;
          break;
        }
      }
      if (!is_field) {
        error(init.span, DiagId::SemaUnknownName,
              "constructor initializer names an unknown field '" +
                  std::string(name) + "'");
      }
    }
    if (has_delegation && function->member_inits.size() > 1) {
      error(function->member_inits.front().span, DiagId::SemaUnsupported,
            "a delegating constructor cannot initialize fields");
    }
  }
  // `T(...) : T(args)` delegates to another constructor: run it instead of field initializers.
  if (!synthesized && declaration != nullptr) {
    const std::string_view owner_name = interner_.view(declaration->name);
    for (const ast::MemberInit& init : function->member_inits) {
      if (interner_.view(init.name) != owner_name) continue;
      std::vector<ast::Expr*> args;
      if (init.value != nullptr) args.push_back(init.value);
      const std::optional<FuncId> target =
          select_constructor(owner, args, {}, false, init.span);
      if (!target.has_value()) return result;
      const hir::HirFunction& function_target = unit_.function(*target);
      std::vector<HirExprId> call_args;
      const TypeId this_type = current_->locals[current_this_.value()].type;
      call_args.push_back(unit_.add_expr(
          this_type, init.span, hir::HirPlaceRead{hir::HirPlace{current_this_, {}}}));
      for (std::size_t i = 0; i < args.size(); ++i) {
        const TypeId expected_arg =
            i + 1 < function_target.params.size()
                ? function_target.locals[function_target.params[i + 1].value()].type
                : types_.error_type();
        call_args.push_back(build_expr(*args[i], expected_arg));
      }
      note_call_arguments(*target, 1, call_args, init.span);
      const HirExprId call = unit_.add_expr(
          types_.void_type(), init.span, hir::HirCall{*target, std::move(call_args)});
      const HirStmtId delegated =
          unit_.add_stmt(init.span, hir::HirExprStmt{call});
      // After a completed delegation every field is constructed (by the target).
      unit_.constructed_field_marks[unit_.stmt(delegated).id.value()] =
          hir::kAllFieldsConstructed;
      result.push_back(delegated);
      return result;
    }
  }
  for (std::size_t i = 0; i < fields.size(); ++i) {
    const StructField& field = fields[i];
    const std::string_view name = field.name;
    const ast::Expr* value_expr = nullptr;
    bool explicit_empty = false;
    if (const auto it = explicit_inits.find(name); it != explicit_inits.end()) {
      value_expr = it->second;
      explicit_empty = value_expr == nullptr;
    } else if (const auto it = field_decls.find(name); it != field_decls.end()) {
      value_expr = it->second->default_init;
    }
    HirExprId value;
    Span value_span = function != nullptr
                          ? function->span
                          : declaration != nullptr ? declaration->span : Span{};
    const hir::HirPlace field_place{
        current_this_,
        {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0},
         hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{},
                            static_cast<std::uint32_t>(i)}}};
    bool constructed = false;
    if (explicit_empty) {
      // C++ spelling `field()`: zero-argument in-place construction.
      if (const auto ctor = default_constructor_for(field.type, value_span);
          ctor.has_value()) {
        const HirExprId slot = unit_.add_expr(types_.pointer_to(field.type), value_span,
                                              hir::HirAddressOf{field_place});
        const HirExprId call = unit_.add_expr(
            types_.void_type(), value_span, hir::HirCall{*ctor, {slot}});
        note_call_arguments(*ctor, 0, {slot}, value_span);
        const HirStmtId statement =
            unit_.add_stmt(value_span, hir::HirExprStmt{call});
        unit_.constructed_field_marks[unit_.stmt(statement).id.value()] =
            static_cast<std::uint32_t>(i);
        result.push_back(statement);
        continue;
      }
      error(value_span, DiagId::SemaArgumentCount,
            "field '" + field.name + "' has no zero-argument constructor");
      continue;
    }
    if (value_expr != nullptr) {
      value_span = value_expr->span;
      // S07.2.R04: an initializer-list entry directly initializes the field; for a struct
      // field with a constructor this is an in-place constructor call, not an assignment.
      if (types_.is_struct(field.type)) {
        const auto argument_type = guess_expr_type(*value_expr);
        if (argument_type.has_value() && *argument_type != field.type &&
            !types_.implicitly_convertible(*argument_type, field.type)) {
          if (const auto found = ctor_lists_.find(field.type.value());
              found != ctor_lists_.end()) {
            for (FuncId candidate : found->second) {
              const hir::HirFunction& constructor = unit_.function(candidate);
              if (constructor.params.size() != 2) continue;
              const hir::HirLocal& parameter =
                  constructor.locals[constructor.params[1].value()];
              const TypeId parameter_type =
                  parameter.is_ref && types_.is_pointer(parameter.type)
                      ? types_.info(parameter.type).element
                      : parameter.type;
              if (!types_.implicitly_convertible(*argument_type, parameter_type)) {
                continue;
              }
              const HirExprId slot = unit_.add_expr(types_.pointer_to(field.type),
                                                    value_span,
                                                    hir::HirAddressOf{field_place});
              const HirExprId argument = materialize_copy(
                  build_expr(*value_expr, parameter_type), value_span);
              const HirExprId call = unit_.add_expr(
                  types_.void_type(), value_span,
                  hir::HirCall{candidate, {slot, argument}});
              note_call_arguments(candidate, 0, {slot, argument}, value_span);
              const HirStmtId statement =
                  unit_.add_stmt(value_span, hir::HirExprStmt{call});
              unit_.constructed_field_marks[unit_.stmt(statement).id.value()] =
                  static_cast<std::uint32_t>(i);
              result.push_back(statement);
              constructed = true;
              break;
            }
          }
        }
      }
      if (!constructed) {
        value = build_expr(*value_expr, field.type);
        if (!value.valid()) continue;
      }
    } else {
      if (field.is_const) {
        error(value_span, DiagId::SemaMissingInitializer,
              "const field '" + field.name + "' must be initialized");
        continue;
      }
      // C++ default member construction: a field whose type has a zero-argument constructor
      // is constructed in place instead of being zeroed.
      if (const auto field_ctor = default_constructor_for(field.type, value_span);
          field_ctor.has_value()) {
        const HirExprId slot = unit_.add_expr(types_.pointer_to(field.type), value_span,
                                              hir::HirAddressOf{field_place});
        const HirExprId call = unit_.add_expr(
            types_.void_type(), value_span, hir::HirCall{*field_ctor, {slot}});
        note_call_arguments(*field_ctor, 0, {slot}, value_span);
        const HirStmtId statement =
            unit_.add_stmt(value_span, hir::HirExprStmt{call});
        unit_.constructed_field_marks[unit_.stmt(statement).id.value()] =
            static_cast<std::uint32_t>(i);
        result.push_back(statement);
        continue;
      }
      value = zero_expr(field.type, value_span);
      if (!value.valid()) continue;
    }
    if (constructed) continue;
    result.push_back(unit_.add_stmt(value_span, hir::HirAssign{field_place, value}));
  }
  return result;
}

bool HirBuilder::validate_builtin_function(const ast::FuncDecl& declaration,
                                           const hir::HirFunction& lowered,
                                           std::uint32_t unit, ast::Visibility visibility,
                                           FuncId id) {
  bool ok = true;
  const auto fail = [&](std::string message) {
    error(declaration.span, DiagId::AssertBuiltinSignature, std::move(message));
    ok = false;
  };
  const std::string name(interner_.view(declaration.name));
  bool in_std_debug = unit < programs_.size() && programs_[unit] != nullptr &&
                      programs_[unit]->unit_name == "std.debug";
  if (!in_std_debug && unit < programs_.size() && programs_[unit] != nullptr &&
      programs_[unit]->file.valid()) {
    // A direct `muc --check libs/std/debug.mu` names the entry unit after its file stem; the
    // file path still identifies the toolchain unit.
    std::string path(sources_.file(programs_[unit]->file).path);
    for (char& character : path) {
      if (character == '\\') character = '/';
    }
    in_std_debug = path.size() >= 14 && path.ends_with("std/debug.mu");
  }
  if (!in_std_debug) fail("builtin declarations are only allowed in std.debug");
  if (name != "assert" && name != "debug_assert") {
    fail("unknown builtin function '" + name + "'");
    return false;
  }
  if (declaration.is_extern || declaration.is_export || declaration.is_unsafe ||
      declaration.is_variadic || declaration.is_noexcept) {
    fail("a builtin declaration has no extern/export/unsafe/variadic/noexcept modifiers");
  }
  if (!types_.is_void(lowered.return_type)) fail("'" + name + "' must return void");
  if (lowered.params.size() != 2) {
    fail("'" + name + "' must take (bool condition, String message)");
  } else {
    const TypeId condition = lowered.locals[lowered.params[0].value()].type;
    const TypeId message = lowered.locals[lowered.params[1].value()].type;
    if (condition != types_.bool_type()) fail("the condition parameter must be 'bool'");
    if (!string_type_.valid() || message != string_type_) {
      fail("the message parameter must be 'String'");
    }
  }
  if (declaration.params.size() == 2) {
    const ast::Expr* default_value = declaration.params[1].default_value;
    bool empty_literal = false;
    if (default_value != nullptr && default_value->kind == ast::NodeKind::StringLiteral) {
      empty_literal = static_cast<const ast::StringLiteral&>(*default_value).text == "\"\"";
    }
    if (!empty_literal) fail("the message parameter must default to \"\"");
  }
  if (visibility != ast::Visibility::Public) fail("builtin declarations must be public");
  if (!ok) return false;
  const BuiltinSymbol symbol{id, unit, visibility};
  if (name == "assert") {
    if (assert_builtin_.has_value()) {
      fail("duplicate builtin 'assert'");
      return false;
    }
    assert_builtin_ = symbol;
  } else {
    if (debug_assert_builtin_.has_value()) {
      fail("duplicate builtin 'debug_assert'");
      return false;
    }
    debug_assert_builtin_ = symbol;
  }
  return true;
}

std::optional<FuncId> HirBuilder::find_unit_function(std::uint32_t unit,
                                                     std::string_view name) {
  const auto found = function_symbols_.find(interner_.intern(name));
  if (found == function_symbols_.end()) return std::nullopt;
  for (const FunctionSymbol& symbol : found->second) {
    if (symbol.unit == unit && symbol.id.valid()) return symbol.id;
  }
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::find_unit_type(std::uint32_t unit, std::string_view name) {
  const auto found = type_symbols_.find(interner_.intern(name));
  if (found == type_symbols_.end()) return std::nullopt;
  for (const TypeSymbol& symbol : found->second) {
    if (symbol.unit == unit) return symbol.type;
  }
  return std::nullopt;
}

std::optional<HirBuilder::BuiltinKind> HirBuilder::builtin_call_kind(
    const ast::CallExpr& call) {
  if (call.callee == nullptr) return std::nullopt;
  std::string name;
  std::optional<std::uint32_t> qualified_unit;
  if (call.callee->kind == ast::NodeKind::Identifier) {
    name = std::string(
        interner_.view(static_cast<const ast::IdentifierExpr&>(*call.callee).name));
  } else {
    const auto qualified = split_qualified_name(*call.callee, call.span);
    if (!qualified.has_value() || qualified->trailing.size() != 1) return std::nullopt;
    name = std::string(interner_.view(qualified->trailing[0]));
    qualified_unit = qualified->unit;
  }
  const std::optional<BuiltinSymbol>* symbol = nullptr;
  BuiltinKind kind = BuiltinKind::Assert;
  if (name == "assert") {
    symbol = &assert_builtin_;
  } else if (name == "debug_assert") {
    symbol = &debug_assert_builtin_;
    kind = BuiltinKind::DebugAssert;
  } else {
    return std::nullopt;
  }
  if (!symbol->has_value()) return std::nullopt;
  if (!can_see((*symbol)->unit, (*symbol)->visibility)) return std::nullopt;
  if (qualified_unit.has_value() && *qualified_unit != (*symbol)->unit) return std::nullopt;
  return kind;
}

HirStmtId HirBuilder::build_builtin_assert(const ast::CallExpr& call, BuiltinKind kind,
                                           Span span) {
  if (kind == BuiltinKind::DebugAssert && !debug_assertions_) {
    // S18.5.R12.3: the call, every argument, and the default message are not evaluated. The
    // arguments are still lowered for name/type checking inside a never-taken branch, so the
    // verifier sees them but they have no runtime effect.
    auto saved_pending = std::move(pending_stmts_);
    pending_stmts_.clear();
    HirExprId condition_arg;
    HirExprId message_arg;
    if (!call.args.empty()) condition_arg = build_expr(*call.args[0], types_.bool_type());
    if (call.args.size() > 1) message_arg = build_expr(*call.args[1], string_type_);
    hir::HirBlock dead;
    dead.stmts = std::move(pending_stmts_);
    pending_stmts_ = std::move(saved_pending);
    if (condition_arg.valid()) {
      dead.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{condition_arg}));
    }
    if (message_arg.valid()) {
      dead.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{message_arg}));
    }
    const HirStmtId dead_id = unit_.add_stmt(span, std::move(dead));
    const HirExprId never =
        unit_.add_expr(types_.bool_type(), span, hir::HirBoolLiteral{false});
    return unit_.add_stmt(span, hir::HirIf{never, dead_id, HirStmtId{}});
  }
  if (call.args.empty() || call.args.size() > 2) {
    error(span, DiagId::SemaArgumentCount, "'assert' expects (bool[, String])");
    return unit_.add_stmt(span, hir::HirBlock{});
  }
  const BuiltinSymbol& symbol =
      kind == BuiltinKind::Assert ? *assert_builtin_ : *debug_assert_builtin_;
  const std::optional<FuncId> message_helper =
      find_unit_function(symbol.unit, "__assert_message");
  const std::optional<TypeId> source_type = find_unit_type(symbol.unit, "SourceLocation");
  const std::optional<TypeId> error_type = find_unit_type(symbol.unit, "AssertionError");
  const auto ctor = error_type.has_value() ? ctor_ids_.find(error_type->value())
                                           : ctor_ids_.end();
  if (!message_helper.has_value() || !source_type.has_value() || !error_type.has_value() ||
      ctor == ctor_ids_.end()) {
    error(span, DiagId::AssertBuiltinSignature,
          "std.debug is missing '__assert_message', 'SourceLocation', or 'AssertionError'");
    return unit_.add_stmt(span, hir::HirBlock{});
  }

  const HirExprId condition = build_expr(*call.args[0], types_.bool_type());
  if (!types_.is_bool(unit_.expr(condition).type) &&
      !types_.is_error(unit_.expr(condition).type)) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch, "'assert' condition must be bool");
  }

  // Condition materialization belongs before the branch. The message is lowered inside the
  // failure branch, so its argument is evaluated only when the assertion fires.
  auto condition_pending = std::move(pending_stmts_);
  pending_stmts_.clear();

  const HirExprId user_message =
      call.args.size() == 2 ? build_expr(*call.args[1], string_type_)
                            : build_string_literal("", span);
  if (call.args.size() == 2 && !types_.is_error(unit_.expr(user_message).type) &&
      unit_.expr(user_message).type != string_type_) {
    error(call.args[1]->span, DiagId::SemaTypeMismatch, "'assert' message must be String");
  }

  const LineColumn location = sources_.line_column(span);
  std::string file;
  if (current_unit_ < programs_.size() && programs_[current_unit_] != nullptr &&
      !programs_[current_unit_]->unit_name.empty()) {
    file = programs_[current_unit_]->unit_name;
    for (char& character : file) {
      if (character == '.') character = '/';
    }
    file += ".mu";
  } else {
    file = std::string(sources_.file(span.file).path);
  }
  std::string prefix(kind == BuiltinKind::Assert ? "assertion failed at "
                                                 : "debug assertion failed at ");
  prefix += file;
  prefix += ":" + std::to_string(location.line) + ":" + std::to_string(location.column);

  const HirExprId prefix_value = build_string_literal(prefix, span);
  const HirExprId full_message =
      unit_.add_expr(string_type_, span,
                     hir::HirCall{*message_helper, {prefix_value, user_message}});

  const TypeInfo& source_info = types_.info(*source_type);
  std::vector<HirExprId> source_fields(source_info.fields.size());
  for (std::size_t index = 0; index < source_info.fields.size(); ++index) {
    const std::string& field = source_info.fields[index].name;
    if (field == "file") {
      source_fields[index] = build_string_literal(file, span);
    } else if (field == "line") {
      source_fields[index] = unit_.add_expr(
          types_.isize_type(), span,
          hir::HirIntLiteral{static_cast<std::uint64_t>(location.line)});
    } else if (field == "column") {
      source_fields[index] = unit_.add_expr(
          types_.isize_type(), span,
          hir::HirIntLiteral{static_cast<std::uint64_t>(location.column)});
    } else {
      error(span, DiagId::AssertBuiltinSignature,
            "std.debug.SourceLocation has an unexpected field '" + field + "'");
      source_fields[index] = make_error(span);
    }
  }
  const HirExprId source_value = unit_.add_expr(
      *source_type, span, hir::HirStructLiteral{std::move(source_fields)});
  const HirExprId error_value = unit_.add_expr(
      *error_type, span, hir::HirConstruct{ctor->second, {full_message, source_value}});

  hir::HirBlock failure;
  failure.stmts = std::move(pending_stmts_);
  pending_stmts_ = std::move(condition_pending);
  failure.stmts.push_back(
      unit_.add_stmt(span, hir::HirThrow{error_value, false, LocalId{}, LocalId{}}));
  const HirStmtId failure_id = unit_.add_stmt(span, std::move(failure));
  const HirExprId negated = unit_.add_expr(
      types_.bool_type(), span, hir::HirUnary{UnaryOp::LogicalNot, condition});
  return unit_.add_stmt(span, hir::HirIf{negated, failure_id, HirStmtId{}});
}

void HirBuilder::synthesize_default_constructors() {
  for (const auto& [type, declaration] : declared_structs_) {
    if (ctor_lists_.contains(type.value())) continue;
    bool has_default = false;
    bool missing_const = false;
    for (const ast::FieldDecl& field : declaration->fields) {
      if (!field.name.valid()) continue;
      if (field.default_init != nullptr) {
        has_default = true;
      } else if (field.is_const) {
        missing_const = true;
      }
    }
    // A const field without a default has no zero-argument constructor; the error is
    // reported at the construction site.
    if (missing_const) continue;
    if (types_.is_struct(type) && !has_default) continue;
    (void)ensure_default_constructor(type, declaration->span);
  }
}

void HirBuilder::build_bodies() {
  // Hooks, destructors, and conformance slots are reached through HirUnit tables during MIR
  // lowering, not through HIR expression references, so a body scan cannot discover them.
  // They stay eager; the prelude defines none today.
  std::unordered_set<std::uint32_t> forced_eager;
  if (lazy_bodies_unit_.has_value()) {
    for (const auto& entry : dtor_ids_) forced_eager.insert(entry.second.value());
    for (const auto& entry : copy_ctor_ids_) forced_eager.insert(entry.second.value());
    for (const auto& entry : move_ctor_ids_) forced_eager.insert(entry.second.value());
    for (const auto& entry : copy_assign_ids_) forced_eager.insert(entry.second.value());
    for (const auto& entry : move_assign_ids_) forced_eager.insert(entry.second.value());
    for (const hir::HirUnit::Conformance& conformance : unit_.conformances) {
      for (FuncId id : conformance.methods) forced_eager.insert(id.value());
    }
  }
  const auto is_lazy = [&](const BodyEntry& entry) {
    return lazy_bodies_unit_.has_value() && entry.unit == *lazy_bodies_unit_ &&
           !forced_eager.contains(entry.id.value()) &&
           !unit_.function(entry.id).is_export;
  };

  std::unordered_set<std::uint32_t> built;
  std::unordered_set<std::uint32_t> referenced;
  std::unordered_set<std::uint32_t> scanned;
  const auto scan_function = [&](FuncId id) {
    if (!id.valid()) return;
    const hir::HirFunction& function = unit_.function(id);
    if (!function.body.valid()) return;
    if (!scanned.insert(id.value()).second) return;
    collect_function_references(unit_, function, referenced);
  };
  // Bodies are appended while building (generic instantiations), so the entry is copied
  // before `build_function_body` can reallocate `bodies_`.
  const auto build_and_scan = [&](const BodyEntry& entry) {
    build_function_body(entry);
    built.insert(entry.id.value());
    scan_function(entry.id);
  };

  for (std::size_t i = 0; i < bodies_.size(); ++i) {
    const BodyEntry entry = bodies_[i];
    if (!is_lazy(entry)) build_and_scan(entry);
  }
  // Synthesized bodies (default constructors) are built inline and never queued.
  for (std::size_t i = 0; i < unit_.function_count(); ++i) {
    scan_function(FuncId{static_cast<std::uint32_t>(i)});
  }
  // Build lazy bodies to a fixpoint: one lazy body may reference another.
  bool progress = true;
  while (progress) {
    progress = false;
    for (std::size_t i = 0; i < bodies_.size(); ++i) {
      const BodyEntry entry = bodies_[i];
      if (!is_lazy(entry) || built.contains(entry.id.value())) continue;
      if (!referenced.contains(entry.id.value())) continue;
      build_and_scan(entry);
      progress = true;
    }
    for (std::size_t i = 0; i < unit_.function_count(); ++i) {
      scan_function(FuncId{static_cast<std::uint32_t>(i)});
    }
  }
}

void HirBuilder::build_function_body(const BodyEntry& entry) {
  // Building the body may append generic instantiations and reallocate both the function
  // table and the body queue, so snapshot everything needed first.
  const FuncId entry_id = entry.id;
  const ast::BlockStmt* entry_body =
      entry.body != nullptr ? entry.body
                            : (entry.function != nullptr ? entry.function->body : nullptr);
  const std::uint32_t entry_unit = entry.unit;
  const TypeId entry_owner = entry.owner;
  const LocalId entry_this = entry.this_local;
  const bool entry_const = entry.is_const_method;
  const auto entry_bindings = entry.bindings;
  const auto entry_value_bindings = entry.value_bindings;

  current_func_id_ = entry_id;
  current_ = &unit_.function(entry_id);
  current_unit_ = entry_unit;
  current_receiver_by_value_ = current_->is_move_method;
  current_instance_notes_ = entry.instance_notes;
  current_method_owner_ = entry_owner;
  current_this_ = entry_this;
  current_method_is_const_ = entry_const;
  current_method_is_static_ = entry.is_static_method;
  // Local ids are per function, so origins must not survive into the next body.
  origins_.clear();
  moved_places_.clear();
  initialized_locals_.clear();
  flow_terminated_ = false;
  for (LocalId param : current_->params) initialized_locals_.insert(param.value());
  if (current_this_.valid()) initialized_locals_.insert(current_this_.value());
  local_control_depth_.clear();
  control_depth_ = 0;
  move_barrier_depth_ = 0;
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  for (const auto& [param, argument] : entry_bindings) {
    type_bindings_[param] = argument;
  }
  for (const auto& [param, value] : entry_value_bindings) {
    value_bindings_[param] = value;
  }
  scope_.clear();
  for (LocalId local_id : current_->params) {
    const hir::HirLocal& local = current_->locals[local_id.value()];
    scope_.emplace(local.name, local_id);
  }
  seed_parameter_origins();
  std::vector<HirStmtId> member_inits =
      build_member_initializers(entry.function, entry.owner);
  HirStmtId body = entry_body != nullptr ? build_block(*entry_body) : HirStmtId{};
  if (!member_inits.empty()) {
    hir::HirBlock wrapper;
    wrapper.stmts = std::move(member_inits);
    if (body.valid()) wrapper.stmts.push_back(body);
    const Span wrapper_span =
        entry.function != nullptr ? entry.function->span : entry_body->span;
    body = unit_.add_stmt(wrapper_span, std::move(wrapper));
  }
  // Generic instantiation may have appended functions and reallocated the vector.
  current_ = &unit_.function(entry_id);
  current_->body = body;
  if (body.valid() && !always_returns(body)) {
    // The fall-through path also has to satisfy the `ref` reinitialization contract.
    check_ref_params_reinitialized(unit_.stmt(body).span);
  }
  if (!types_.is_void(current_->return_type) && !types_.is_error(current_->return_type) &&
      !always_returns(current_->body)) {
    error(unit_.stmt(current_->body).span, DiagId::SemaReturnType,
          "not all paths return a value");
  }
  current_ = nullptr;
  current_func_id_ = FuncId{};
  current_method_owner_ = TypeId{};
  current_this_ = LocalId{};
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  current_receiver_by_value_ = false;
  current_instance_notes_.clear();
}

bool HirBuilder::always_returns(HirStmtId id) const {
  if (!id.valid()) return false;
  const hir::HirStmt& statement = unit_.stmt(id);
  return std::visit(
      [&](const auto& data) -> bool {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, hir::HirBlock> ||
                      std::is_same_v<T, hir::HirStmtGroup>) {
          for (HirStmtId child : data.stmts) {
            if (always_returns(child)) return true;
          }
          return false;
        } else if constexpr (std::is_same_v<T, hir::HirReturn>) {
          return true;
        } else if constexpr (std::is_same_v<T, hir::HirIf>) {
          return data.else_branch.valid() && always_returns(data.then_branch) &&
                 always_returns(data.else_branch);
        } else if constexpr (std::is_same_v<T, hir::HirFor>) {
          // `for (;;)` never falls through unless a break at this level can exit it.
          return !data.condition.valid() && !loop_has_break(data.body);
        } else if constexpr (std::is_same_v<T, hir::HirUnsafeBlock>) {
          return always_returns(data.body);
        } else if constexpr (std::is_same_v<T, hir::HirUnreachable>) {
          return true;
        } else if constexpr (std::is_same_v<T, hir::HirThrow>) {
          return true;
        } else if constexpr (std::is_same_v<T, hir::HirTry>) {
          if (!always_returns(data.body)) return false;
          for (const hir::HirCatch& clause : data.catches) {
            if (!always_returns(clause.body)) return false;
          }
          return !data.catches.empty();
        } else {
          return false;
        }
      },
      statement.data);
}

bool HirBuilder::loop_has_break(HirStmtId id) const {
  if (!id.valid()) return false;
  const hir::HirStmt& statement = unit_.stmt(id);
  return std::visit(
      [&](const auto& data) -> bool {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, hir::HirBlock> ||
                      std::is_same_v<T, hir::HirStmtGroup>) {
          for (HirStmtId child : data.stmts) {
            if (loop_has_break(child)) return true;
          }
          return false;
        } else if constexpr (std::is_same_v<T, hir::HirPara>) {
          for (HirStmtId section : data.sections) {
            if (loop_has_break(section)) return true;
          }
          return false;
        } else if constexpr (std::is_same_v<T, hir::HirBreak>) {
          return true;
        } else if constexpr (std::is_same_v<T, hir::HirIf>) {
          return loop_has_break(data.then_branch) || loop_has_break(data.else_branch);
        } else if constexpr (std::is_same_v<T, hir::HirUnsafeBlock>) {
          return loop_has_break(data.body);
        } else if constexpr (std::is_same_v<T, hir::HirTry>) {
          if (loop_has_break(data.body)) return true;
          for (const hir::HirCatch& clause : data.catches) {
            if (loop_has_break(clause.body)) return true;
          }
          return false;
        } else if constexpr (std::is_same_v<T, hir::HirWhile> ||
                             std::is_same_v<T, hir::HirFor>) {
          // A break inside a nested loop binds to that loop.
          return false;
        } else {
          return false;
        }
      },
      statement.data);
}

LocalId HirBuilder::add_local(InternedString name, TypeId type, bool is_param, bool is_const,
                              Span span, bool is_ref) {
  const LocalId id{static_cast<std::uint32_t>(current_->locals.size())};
  current_->locals.push_back({name, type, is_param, is_const, span, is_ref});
  scope_[name] = id;
  if (!scope_declared_.empty()) scope_declared_.back().insert(name);
  local_control_depth_[id.value()] = control_depth_;
  initialized_locals_.insert(id.value());
  return id;
}

bool HirBuilder::constant_index_value(HirExprId id, std::uint64_t& out) const {
  const hir::HirExpr& expr = unit_.expr(id);
  if (const auto* literal = std::get_if<hir::HirIntLiteral>(&expr.data)) {
    out = literal->value;
    return true;
  }
  if (const auto* cast = std::get_if<hir::HirCast>(&expr.data)) {
    return constant_index_value(cast->value, out);
  }
  if (const auto* convert = std::get_if<hir::HirConvert>(&expr.data)) {
    return constant_index_value(convert->value, out);
  }
  return false;
}

bool HirBuilder::place_has_dynamic_projection(const hir::HirPlace& place) const {
  // A `ref` parameter's leading Deref is fixed to the caller's object (S07.4.R02.7);
  // moving out of it is checked by the reinitialization rule instead.
  std::size_t begin = 0;
  if (current_ != nullptr && place.local.value() < current_->locals.size() &&
      current_->locals[place.local.value()].is_ref && !place.projections.empty() &&
      place.projections.front().kind == hir::HirProjection::Kind::Deref) {
    begin = 1;
  }
  for (std::size_t i = begin; i < place.projections.size(); ++i) {
    const hir::HirProjection& projection = place.projections[i];
    if (projection.kind == hir::HirProjection::Kind::Field) continue;
    if (projection.kind == hir::HirProjection::Kind::Index ||
        projection.kind == hir::HirProjection::Kind::PtrIndex) {
      std::uint64_t index = 0;
      if (!constant_index_value(projection.index, index)) return true;
      continue;
    }
    return true;  // Deref / variant projections are never statically addressable.
  }
  return false;
}

std::string HirBuilder::place_key(const hir::HirPlace& place) const {
  std::string key = std::to_string(place.local.value());
  for (const hir::HirProjection& projection : place.projections) {
    if (projection.kind == hir::HirProjection::Kind::Field) {
      key += "." + std::to_string(projection.field);
      continue;
    }
    if (projection.kind == hir::HirProjection::Kind::Index ||
        projection.kind == hir::HirProjection::Kind::PtrIndex) {
      std::uint64_t index = 0;
      if (!constant_index_value(projection.index, index)) {
        return std::to_string(place.local.value());
      }
      key += ".i" + std::to_string(index);
      continue;
    }
    return std::to_string(place.local.value());
  }
  return key;
}

bool HirBuilder::place_is_moved(const std::string& key) const {
  for (const std::string& moved : moved_places_) {
    if (moved == key) return true;
    if (key.size() > moved.size() && key.compare(0, moved.size(), moved) == 0 &&
        key[moved.size()] == '.') {
      return true;
    }
    if (moved.size() > key.size() && moved.compare(0, key.size(), key) == 0 &&
        moved[key.size()] == '.') {
      return true;
    }
  }
  return false;
}

void HirBuilder::mark_place_moved(const std::string& key) {
  for (auto it = moved_places_.begin(); it != moved_places_.end();) {
    if (it->size() > key.size() && it->compare(0, key.size(), key) == 0 &&
        (*it)[key.size()] == '.') {
      it = moved_places_.erase(it);
    } else {
      ++it;
    }
  }
  moved_places_.insert(key);
}

void HirBuilder::clear_moved_place(const std::string& key) {
  for (auto it = moved_places_.begin(); it != moved_places_.end();) {
    if (*it == key ||
        (it->size() > key.size() && it->compare(0, key.size(), key) == 0 &&
         (*it)[key.size()] == '.')) {
      it = moved_places_.erase(it);
    } else {
      ++it;
    }
  }
}

void HirBuilder::check_moved_place(const hir::HirPlace& place, Span span) {
  if (allow_moved_place_) return;
  if (!place_is_moved(place_key(place))) return;
  const hir::HirLocal& local = current_->locals[place.local.value()];
  error(span, DiagId::SemaUnsupported,
        "use of moved value '" + std::string(interner_.view(local.name)) + "'");
}

void HirBuilder::check_ref_params_reinitialized(Span span) {
  if (current_ == nullptr) return;
  for (LocalId param : current_->params) {
    const hir::HirLocal& local = current_->locals[param.value()];
    if (!local.is_ref || local.mode != hir::ParamMode::Ref) continue;
    const std::string key = std::to_string(param.value());
    if (!place_is_moved(key)) continue;
    error(span, DiagId::SemaUnsupported,
          "'ref' parameter '" + std::string(interner_.view(local.name)) +
              "' must be reinitialized before returning");
  }
}

bool HirBuilder::function_may_throw(FuncId callee) const {
  // Constructors allocate the object, which can fail with OutOfMemoryError even when the
  // constructor itself is noexcept.
  if (constructor_functions_.contains(callee.value())) return true;
  const hir::HirFunction& function = unit_.function(callee);
  return !(function.is_noexcept || function.is_extern || function.is_export);
}

void HirBuilder::check_ref_params_before_throw(Span span, bool may_throw) {
  if (!may_throw || unsafe_depth_ > 0 || current_ == nullptr) return;
  // Exceptions raised inside a try whose catches cover Error and Exception cannot escape
  // this function through that call.
  if (exhaustive_try_depth_ > 0) return;
  for (LocalId param : current_->params) {
    const hir::HirLocal& local = current_->locals[param.value()];
    if (!local.is_ref || local.mode != hir::ParamMode::Ref) continue;
    const std::string key = std::to_string(param.value());
    if (!place_is_moved(key)) continue;
    error(span, DiagId::SemaUnsupported,
          "potentially throwing operation while 'ref' parameter '" +
              std::string(interner_.view(local.name)) +
              "' is moved; reinitialize it first or use 'unsafe'");
    return;
  }
}

std::optional<LocalId> HirBuilder::find_local(InternedString name) const {
  const auto found = scope_.find(name);
  if (found == scope_.end()) return std::nullopt;
  if (active_captures_ != nullptr && found->second.value() < capture_boundary_) {
    active_captures_->insert(found->second.value());
  }
  return found->second;
}

std::optional<FuncId> HirBuilder::find_qualified_function(const std::string& unit_name,
                                                         InternedString name) {
  const auto unit = unit_by_name_.find(unit_name);
  if (unit == unit_by_name_.end()) return std::nullopt;
  const ast::Program* target = programs_[unit->second];
  if (target->unit_visibility == ast::Visibility::Private) return std::nullopt;
  const auto found = function_symbols_.find(name);
  if (found == function_symbols_.end()) return std::nullopt;
  const std::string current_library = unit_library(programs_[current_unit_]->unit_name);
  const std::string target_library = unit_library(unit_name);
  for (const FunctionSymbol& symbol : found->second) {
    if (symbol.unit != unit->second) continue;
    if (symbol.visibility == ast::Visibility::Private) continue;
    if (symbol.visibility == ast::Visibility::Internal &&
        current_library != target_library) {
      continue;
    }
    return symbol.id;
  }
  return std::nullopt;
}

std::vector<const HirBuilder::GenericFuncDecl*> HirBuilder::find_generic_functions(
    const std::string& name) const {
  std::vector<const GenericFuncDecl*> result;
  const auto found = generic_funcs_.find(name);
  if (found == generic_funcs_.end()) return result;
  for (const GenericFuncDecl& symbol : found->second) {
    if (symbol.unit == current_unit_) result.push_back(&symbol);
  }
  for (const GenericFuncDecl& symbol : found->second) {
    if (symbol.unit != current_unit_ && can_see(symbol.unit, symbol.visibility)) {
      result.push_back(&symbol);
    }
  }
  return result;
}

const HirBuilder::GenericFuncDecl* HirBuilder::pick_generic_function(
    const std::vector<const GenericFuncDecl*>& candidates,
    const ast::CallExpr& call, bool* ambiguous) {
  if (ambiguous != nullptr) *ambiguous = false;
  if (candidates.empty()) return nullptr;
  if (candidates.size() == 1) return candidates.front();
  if (call.args.empty()) {
    if (ambiguous != nullptr) *ambiguous = true;
    return candidates.front();
  }
  // Same-name helpers in different units (`unwrap_or` for Option and Result): prefer the
  // candidate whose first variant-shaped parameter matches the argument's alternatives.
  const ast::Expr* first_arg = call.args.front();
  TypeId argument_type = types_.error_type();
  if (first_arg->kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(*first_arg);
    if (const auto local = find_local(identifier.name); local.has_value()) {
      argument_type = current_->locals[local->value()].type;
    }
  }
  if (!types_.is_variant(argument_type)) {
    if (ambiguous != nullptr) *ambiguous = true;
    return candidates.front();
  }
  const TypeInfo& info = types_.info(argument_type);
  const auto has_alternative = [&](std::string_view name) {
    for (const VariantAlt& alternative : info.alternatives) {
      if (alternative.name == name) return true;
    }
    return false;
  };
  const bool option_like = has_alternative("Some") && has_alternative("None");
  const bool result_like = has_alternative("Ok") && has_alternative("Err");
  const GenericFuncDecl* matched = nullptr;
  std::size_t match_count = 0;
  for (const GenericFuncDecl* candidate : candidates) {
    const ast::FuncDecl* declaration = candidate->declaration;
    if (declaration == nullptr || declaration->params.empty() ||
        declaration->params.front().type == nullptr) {
      continue;
    }
    const ast::TypeExpr* param = declaration->params.front().type;
    if (param->kind != ast::NodeKind::GenericType) continue;
    const std::string_view param_name =
        interner_.view(static_cast<const ast::GenericType&>(*param).name);
    if ((param_name == "Option" && option_like) ||
        (param_name == "Result" && result_like)) {
      matched = candidate;
      ++match_count;
    }
  }
  if (match_count == 1) return matched;
  if (ambiguous != nullptr) *ambiguous = true;
  return candidates.front();
}

std::optional<FuncId> HirBuilder::find_function(InternedString name, Span span) {
  const auto found = function_symbols_.find(name);
  if (found == function_symbols_.end()) return std::nullopt;
  std::optional<FuncId> result;
  for (const FunctionSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    if (result.has_value()) {
      if (same_extern_signature(unit_.function(*result),
                                unit_.function(symbol.id))) {
        continue;
      }
      error(span, DiagId::SemaDuplicateName,
            "ambiguous function name '" + std::string(interner_.view(name)) + "'");
      return std::nullopt;
    }
    result = symbol.id;
  }
  return result;
}

std::optional<FuncId> HirBuilder::resolve_generic_method(
    TypeId owner, const GenericMethodDecl& generic, const ast::FieldExpr& member,
    const hir::HirPlace& receiver, bool via_pointer, const ast::CallExpr& call, Span span,
    std::vector<HirExprId>& args, const std::vector<TypeId>* explicit_types,
    bool is_static) {
  const ast::FuncDecl* declaration = generic.declaration;
  if (!is_static && declaration->is_move_method &&
      (declaration->returns_ref || types_.is_class(owner))) {
    error(span, DiagId::SemaUnsupported,
          "a move receiver is only allowed on a struct or variant");
    return std::nullopt;
  }
  if (call.args.size() != declaration->params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "method '" + std::string(interner_.view(member.field)) + "' expects " +
              std::to_string(declaration->params.size()) + " argument(s), got " +
              std::to_string(call.args.size()));
  }
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  for (const auto& [parameter, argument] : generic.owner_bindings) {
    type_bindings_[parameter] = argument;
  }
  if (explicit_types != nullptr) {
    if (explicit_types->size() > declaration->type_params.size()) {
      error(span, DiagId::SemaArgumentCount,
            "method '" + std::string(interner_.view(member.field)) +
                "' expects at most " +
                std::to_string(declaration->type_params.size()) +
                " type argument(s), got " + std::to_string(explicit_types->size()));
    } else {
      for (std::size_t i = 0; i < explicit_types->size(); ++i) {
        const bool is_value =
            i < declaration->value_params.size() && declaration->value_params[i];
        if (is_value) {
          if (i < call.value_args.size() && call.value_args[i] != nullptr) {
            const auto constant = eval_manifest(*call.value_args[i]);
            if (!constant.has_value() ||
                constant->kind != ManifestConstant::Kind::Integer) {
              error(span, DiagId::SemaTypeMismatch,
                    "generic value argument must be an integer constant");
            } else {
              value_bindings_[declaration->type_params[i]] = constant->integer;
            }
          } else {
            error(span, DiagId::SemaArgumentCount,
                  "method expects a value argument for '" +
                      std::string(interner_.view(declaration->type_params[i])) + "'");
          }
          continue;
        }
        type_bindings_[declaration->type_params[i]] = (*explicit_types)[i];
      }
    }
  }
  args.clear();
  const auto is_type_param = [&](const ast::TypeExpr* type) -> std::optional<InternedString> {
    if (type == nullptr || type->kind != ast::NodeKind::NamedType) return std::nullopt;
    const auto& named = static_cast<const ast::NamedType&>(*type);
    if (std::find(declaration->type_params.begin(), declaration->type_params.end(),
                  named.name) != declaration->type_params.end()) {
      return named.name;
    }
    return std::nullopt;
  };
  // Whether a parameter type mentions a type parameter anywhere (e.g. `Option<T>`,
  // `(T) => U`).
  const auto mentions_type_param = [&](const auto& self,
                                       const ast::TypeExpr* type) -> bool {
    if (type == nullptr) return false;
    if (is_type_param(type).has_value()) return true;
    if (type->kind == ast::NodeKind::GenericType) {
      for (const ast::TypeExpr* argument :
           static_cast<const ast::GenericType&>(*type).args) {
        if (self(self, argument)) return true;
      }
      return false;
    }
    if (type->kind == ast::NodeKind::PointerType) {
      return self(self, static_cast<const ast::PointerType&>(*type).element);
    }
    if (type->kind == ast::NodeKind::ArrayType) {
      return self(self, static_cast<const ast::ArrayType&>(*type).element);
    }
    if (type->kind == ast::NodeKind::FunctionType) {
      const auto& function = static_cast<const ast::FunctionType&>(*type);
      for (const ast::TypeExpr* param : function.params) {
        if (self(self, param)) return true;
      }
      return self(self, function.return_type);
    }
    return false;
  };
  // Structural inference: binds type parameters inside `Option<T>` / `Result<T, E>`,
  // pointers, arrays, and function/delegate types from the argument's type.
  const auto infer_bindings = [&](const auto& self, const ast::TypeExpr* pattern,
                                  TypeId actual) -> void {
    if (pattern == nullptr || types_.is_error(actual)) return;
    // A const-qualified target still names the same instantiated type for inference.
    if (types_.is_const(actual)) actual = types_.unqualified(actual);
    if (const auto param = is_type_param(pattern); param.has_value()) {
      if (!type_bindings_.contains(*param)) type_bindings_[*param] = actual;
      return;
    }
    if (pattern->kind == ast::NodeKind::FunctionType) {
      if (!types_.is_function_pointer(actual) && !types_.is_delegate(actual)) return;
      const auto& function = static_cast<const ast::FunctionType&>(*pattern);
      const TypeInfo& info = types_.info(actual);
      for (std::size_t i = 0; i < function.params.size() && i < info.fields.size(); ++i) {
        self(self, function.params[i], info.fields[i].type);
      }
      self(self, function.return_type, info.element);
      return;
    }
    if (pattern->kind == ast::NodeKind::PointerType) {
      if (types_.is_pointer(actual)) {
        self(self, static_cast<const ast::PointerType&>(*pattern).element,
             types_.info(actual).element);
      }
      return;
    }
    if (pattern->kind == ast::NodeKind::ArrayType) {
      if (types_.kind(actual) == TypeKind::Array || types_.is_dynamic_array(actual)) {
        self(self, static_cast<const ast::ArrayType&>(*pattern).element,
             types_.info(actual).element);
      }
      return;
    }
    if (pattern->kind == ast::NodeKind::GenericType) {
      const auto& generic = static_cast<const ast::GenericType&>(*pattern);
      if (const auto found = generic_instance_args_.find(actual.value());
          found != generic_instance_args_.end()) {
        std::string_view pattern_name = interner_.view(generic.name);
        if (const std::size_t dot = pattern_name.rfind('.');
            dot != std::string_view::npos) {
          pattern_name = pattern_name.substr(dot + 1);
        }
        if (found->second.name == pattern_name) {
          std::size_t type_index = 0;
          for (const ast::TypeExpr* argument : generic.args) {
            if (argument == nullptr) continue;  // value argument position
            if (type_index >= found->second.type_arguments.size()) break;
            self(self, argument, found->second.type_arguments[type_index++]);
          }
          return;
        }
      }
    }
    if (pattern->kind != ast::NodeKind::GenericType || !types_.is_variant(actual)) {
      return;
    }
    const auto& generic = static_cast<const ast::GenericType&>(*pattern);
    const std::string_view name = interner_.view(generic.name);
    const TypeInfo& info = types_.info(actual);
    const auto payload_of = [&](std::string_view alternative_name,
                                std::size_t index) -> std::optional<TypeId> {
      for (const VariantAlt& alternative : info.alternatives) {
        if (alternative.name == alternative_name && index < alternative.payload.size()) {
          return alternative.payload[index];
        }
      }
      return std::nullopt;
    };
    if (name == "Option" && generic.args.size() == 1) {
      if (const auto some = payload_of("Some", 0); some.has_value()) {
        self(self, generic.args[0], *some);
      }
    } else if (name == "Result" && generic.args.size() == 2) {
      if (const auto ok = payload_of("Ok", 0); ok.has_value()) {
        self(self, generic.args[0], *ok);
      }
      if (const auto err = payload_of("Err", 0); err.has_value()) {
        self(self, generic.args[1], *err);
      }
    }
  };
  const auto value_param_at = [&](InternedString candidate) -> bool {
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      if (declaration->type_params[i] == candidate &&
          i < declaration->value_params.size() && declaration->value_params[i]) {
        return true;
      }
    }
    return false;
  };
  const auto mentions_value_param = [&](const auto& self,
                                        const ast::TypeExpr* type) -> bool {
    if (type == nullptr) return false;
    if (type->kind == ast::NodeKind::NamedType &&
        value_param_at(static_cast<const ast::NamedType&>(*type).name)) {
      return true;
    }
    if (type->kind == ast::NodeKind::GenericType) {
      for (const ast::TypeExpr* argument :
           static_cast<const ast::GenericType&>(*type).args) {
        if (self(self, argument)) return true;
      }
      return false;
    }
    if (type->kind == ast::NodeKind::PointerType) {
      return self(self, static_cast<const ast::PointerType&>(*type).element);
    }
    if (type->kind == ast::NodeKind::ArrayType) {
      const auto& array = static_cast<const ast::ArrayType&>(*type);
      if (array.length != nullptr &&
          array.length->kind == ast::NodeKind::Identifier &&
          value_param_at(
              static_cast<const ast::IdentifierExpr&>(*array.length).name)) {
        return true;
      }
      return self(self, array.element);
    }
    return false;
  };
  // Binds `T[N]` value parameters from the argument's static array length (S10.4.R03.4).
  const auto bind_array_values = [&](const auto& self, const ast::TypeExpr* pattern,
                                     TypeId actual) -> void {
    if (pattern == nullptr || types_.is_error(actual)) return;
    if (pattern->kind == ast::NodeKind::ArrayType) {
      const auto& array = static_cast<const ast::ArrayType&>(*pattern);
      if (array.length != nullptr && array.length->kind == ast::NodeKind::Identifier) {
        const InternedString length_name =
            static_cast<const ast::IdentifierExpr&>(*array.length).name;
        if (value_param_at(length_name) && !value_bindings_.contains(length_name) &&
            types_.kind(actual) == TypeKind::Array) {
          value_bindings_[length_name] =
              static_cast<std::int64_t>(types_.info(actual).length);
        }
      }
      if (types_.kind(actual) == TypeKind::Array || types_.is_dynamic_array(actual)) {
        self(self, array.element, types_.info(actual).element);
      }
      return;
    }
    if (pattern->kind == ast::NodeKind::PointerType && types_.is_pointer(actual)) {
      self(self, static_cast<const ast::PointerType&>(*pattern).element,
           types_.info(actual).element);
    }
  };
  for (std::size_t i = 0; i < call.args.size(); ++i) {
    const ast::Param& param = declaration->params[i];
    const std::optional<InternedString> parameter = is_type_param(param.type);
    if (param.mode == ast::ParamMode::Ref ||
        param.mode == ast::ParamMode::ConstRef ||
        param.mode == ast::ParamMode::MoveRef) {
      // A structured ref parameter (`ref T[N]`) binds its type/value parameters from the
      // argument's place type before the signature is lowered. The guess is side-effect
      // free, so the real argument build resolves the place exactly once.
      if (!parameter.has_value() && param.type != nullptr &&
          (mentions_type_param(mentions_type_param, param.type) ||
           mentions_value_param(mentions_value_param, param.type))) {
        if (const auto actual = guess_expr_type(*call.args[i]); actual.has_value()) {
          infer_bindings(infer_bindings, param.type, *actual);
          bind_array_values(bind_array_values, param.type, *actual);
        }
      }
      args.push_back(build_generic_ref_argument(*call.args[i], param, parameter, span));
      continue;
    }
    if (parameter.has_value()) {
      if (const auto bound = type_bindings_.find(*parameter);
          bound != type_bindings_.end()) {
        args.push_back(build_expr(*call.args[i], bound->second));
        continue;
      }
      const HirExprId argument = build_expr(*call.args[i], TypeId{});
      const TypeId actual = unit_.expr(argument).type;
      if (!types_.is_error(actual)) type_bindings_[*parameter] = actual;
      args.push_back(argument);
      continue;
    }
    if (mentions_type_param(mentions_type_param, param.type) ||
        mentions_value_param(mentions_value_param, param.type)) {
      // Build untyped first, then bind the type/value parameters from the argument's type
      // (`Option<T>` / `Result<T, E>` / `T[N]`, S10).
      const HirExprId argument = build_expr(*call.args[i], TypeId{});
      const TypeId actual = unit_.expr(argument).type;
      infer_bindings(infer_bindings, param.type, actual);
      bind_array_values(bind_array_values, param.type, actual);
      args.push_back(argument);
      continue;
    }
    const TypeId expected = param.type != nullptr ? lower_type(*param.type)
            : types_.error_type();
    args.push_back(build_expr(*call.args[i], expected));
  }

  const TypeId this_type = types_.is_class(owner) ? owner : types_.pointer_to(owner);
  std::vector<HirExprId> call_args;
  call_args.reserve(args.size() + 1);
  if (!is_static) {
    if (types_.is_class(owner)) {
      call_args.push_back(
          unit_.add_expr(owner, member.base->span, hir::HirPlaceRead{receiver}));
    } else if (via_pointer) {
      call_args.push_back(unit_.add_expr(types_.pointer_to(owner), member.base->span,
                                         hir::HirPlaceRead{receiver}));
    } else {
      call_args.push_back(
          unit_.add_expr(types_.pointer_to(owner), member.base->span,
                         hir::HirAddressOf{receiver}));
    }
  }
  for (HirExprId argument : args) call_args.push_back(argument);

  const TypeId return_type =
      declaration->return_type != nullptr ? lower_type(*declaration->return_type)
                                          : types_.void_type();
  std::string instance_key = std::string(interner_.view(member.field)) + "$";
  std::vector<std::pair<InternedString, TypeId>> bindings = generic.owner_bindings;
  std::vector<std::pair<InternedString, std::int64_t>> body_values;
  std::vector<InternedString> check_params;
  std::vector<ast::ConstraintExpr*> check_constraints;
  std::vector<TypeId> actual_arguments;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    const InternedString parameter = declaration->type_params[i];
    const bool is_value =
        i < declaration->value_params.size() && declaration->value_params[i];
    if (is_value) {
      const auto bound = value_bindings_.find(parameter);
      const std::int64_t value = bound != value_bindings_.end() ? bound->second : 0;
      body_values.emplace_back(parameter, value);
      instance_key += "v" + std::to_string(value) + "_";
      continue;
    }
    const auto bound = type_bindings_.find(parameter);
    const TypeId argument = bound != type_bindings_.end() ? bound->second
            : types_.error_type();
    bindings.emplace_back(parameter, argument);
    check_params.push_back(parameter);
    check_constraints.push_back(i < declaration->type_constraints.size()
                                    ? declaration->type_constraints[i]
                                    : nullptr);
    actual_arguments.push_back(argument);
    instance_key += std::to_string(argument.value()) + "_";
  }
  check_type_constraints(check_params, check_constraints, actual_arguments, span);
  // Include the declaring unit so same-named generic extensions from different units
  // never share an instance.
  instance_key = std::string(types_.name(owner)) + "." +
                 std::to_string(generic.unit) + "." + instance_key;
  if (const auto cached = generic_method_instances_.find(instance_key);
      cached != generic_method_instances_.end()) {
    type_bindings_ = saved_bindings;
    value_bindings_ = saved_values;
    args = std::move(call_args);
    return cached->second;
  }

  hir::HirFunction lowered;
  lowered.name = interner_.intern(instance_key);
  lowered.return_type = return_type;
  lowered.is_noexcept = declaration->is_noexcept;
  lowered.is_unsafe = declaration->is_unsafe;
  lowered.is_const_method = !is_static && declaration->is_const_method;
  lowered.is_move_method = !is_static && declaration->is_move_method;
  lowered.is_static_method = is_static;
  const LocalId this_local = is_static ? LocalId{} : LocalId{0};
  if (!is_static) {
    lowered.locals.push_back(
        {interner_.intern("this"), this_type, true, false, declaration->span, false});
    lowered.params.push_back(this_local);
  }
  for (const ast::Param& param : declaration->params) {
    TypeId type = param.type != nullptr ? lower_type(*param.type) : types_.error_type();
    if (!param.name.valid()) continue;
    const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
    const bool by_ref = param.mode == ast::ParamMode::Ref ||
                        param.mode == ast::ParamMode::ConstRef ||
                        param.mode == ast::ParamMode::MoveRef;
    const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
    const hir::ParamMode stored_mode =
        by_ref || param.mode == ast::ParamMode::Move ? param_mode(param.mode)
                                                     : hir::ParamMode::Value;
    lowered.locals.push_back({param.name, local_type, true,
                              param_is_const(param.mode), param.span, by_ref,
                              stored_mode});
    lowered.params.push_back(local);
  }
  (void)validate_default_arguments(declaration->params, false, declaration->span);
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
  if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
  generic_method_instances_.emplace(instance_key, id);
  std::string instance_display =
      std::string(types_.name(owner)) + "." + std::string(interner_.view(member.field)) + "<";
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    if (i != 0) instance_display += ", ";
    const InternedString parameter = declaration->type_params[i];
    const bool is_value =
        i < declaration->value_params.size() && declaration->value_params[i];
    if (is_value) {
      std::int64_t value = 0;
      for (const auto& entry : body_values) {
        if (entry.first == parameter) value = entry.second;
      }
      instance_display += std::to_string(value);
    } else {
      TypeId argument = types_.error_type();
      for (const auto& entry : bindings) {
        if (entry.first == parameter) argument = entry.second;
      }
      instance_display += type_name(argument);
    }
  }
  instance_display += ">";
  std::vector<std::string> instance_notes = current_instance_notes_;
  std::string request_note = "while instantiating `" + instance_display + "`";
  if (span.file.valid()) {
    const LineColumn location = sources_.line_column(span);
    request_note += " (requested at " + sources_.file(span.file).path + ":" +
                    std::to_string(location.line) + ")";
  }
  instance_notes.push_back(std::move(request_note));
  if (current_instance_notes_.size() >= 256) {
    error(span, DiagId::SemaUnsupported,
          "generic instantiation does not terminate (more than 256 nested instances)");
  } else {
    bodies_.push_back({id, declaration, nullptr, owner, this_local,
                       lowered.is_const_method, generic.unit, std::move(bindings),
                       std::move(body_values), is_static, std::move(instance_notes)});
  }
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  args = std::move(call_args);
  return id;
}

std::optional<FuncId> HirBuilder::resolve_generic_call(
    const GenericFuncDecl& generic, InternedString name, const ast::CallExpr& call, Span span,
    std::vector<HirExprId>& args, const std::vector<TypeId>* explicit_types,
    TypeId expected) {
  const ast::FuncDecl* declaration = generic.declaration;
  if (call.args.size() != declaration->params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "function '" + std::string(interner_.view(name)) + "' expects " +
              std::to_string(declaration->params.size()) + " argument(s), got " +
              std::to_string(call.args.size()));
  }
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  args.clear();
  if (explicit_types != nullptr) {
    if (explicit_types->size() > declaration->type_params.size()) {
      error(span, DiagId::SemaArgumentCount,
            "generic function expects at most " +
                std::to_string(declaration->type_params.size()) +
                " type argument(s), got " + std::to_string(explicit_types->size()));
    } else {
      // Partial explicit lists are completed by inference from arguments and the target type.
      std::size_t type_index = 0;
      for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
        const bool is_value =
            i < declaration->value_params.size() && declaration->value_params[i];
        if (is_value) {
          if (i < call.value_args.size() && call.value_args[i] != nullptr) {
            const auto constant = eval_manifest(*call.value_args[i]);
            if (!constant.has_value() ||
                constant->kind != ManifestConstant::Kind::Integer) {
              error(span, DiagId::SemaTypeMismatch,
                    "generic value argument must be an integer constant");
            } else {
              value_bindings_[declaration->type_params[i]] = constant->integer;
            }
          } else {
            error(span, DiagId::SemaArgumentCount,
                  "generic function expects a value argument for '" +
                      std::string(interner_.view(declaration->type_params[i])) + "'");
          }
          continue;
        }
        if (type_index < explicit_types->size()) {
          type_bindings_[declaration->type_params[i]] = (*explicit_types)[type_index++];
        }
      }
    }
  }
  const auto is_type_param = [&](const ast::TypeExpr* type) -> std::optional<InternedString> {
    if (type == nullptr || type->kind != ast::NodeKind::NamedType) return std::nullopt;
    const auto& named = static_cast<const ast::NamedType&>(*type);
    if (std::find(declaration->type_params.begin(), declaration->type_params.end(),
                  named.name) != declaration->type_params.end()) {
      return named.name;
    }
    return std::nullopt;
  };
  // Whether a parameter type mentions a type parameter anywhere (e.g. `Option<T>`,
  // `(T) => U`).
  const auto mentions_type_param = [&](const auto& self,
                                       const ast::TypeExpr* type) -> bool {
    if (type == nullptr) return false;
    if (is_type_param(type).has_value()) return true;
    if (type->kind == ast::NodeKind::GenericType) {
      for (const ast::TypeExpr* argument :
           static_cast<const ast::GenericType&>(*type).args) {
        if (self(self, argument)) return true;
      }
      return false;
    }
    if (type->kind == ast::NodeKind::PointerType) {
      return self(self, static_cast<const ast::PointerType&>(*type).element);
    }
    if (type->kind == ast::NodeKind::ArrayType) {
      return self(self, static_cast<const ast::ArrayType&>(*type).element);
    }
    if (type->kind == ast::NodeKind::FunctionType) {
      const auto& function = static_cast<const ast::FunctionType&>(*type);
      for (const ast::TypeExpr* param : function.params) {
        if (self(self, param)) return true;
      }
      return self(self, function.return_type);
    }
    return false;
  };
  struct InferenceConflict {
    InternedString param;
    TypeId first = TypeId{};
    TypeId second = TypeId{};
    std::size_t first_arg = 0;
    std::size_t second_arg = 0;
    bool target = false;
  };
  struct ShapeFailure {
    std::size_t argument = 0;
    const ast::TypeExpr* pattern = nullptr;
    TypeId actual = TypeId{};
    std::vector<InternedString> unbound;
  };
  std::vector<ShapeFailure> shape_failures;
  std::optional<InferenceConflict> inference_conflict;
  // `infer_argument` is the current argument index; `infer_target` marks target-type inference.
  std::size_t infer_argument = std::string::npos;
  bool infer_target = false;
  std::unordered_set<InternedString> inferred_params;
  std::unordered_map<InternedString, std::size_t> inferred_at;
  std::unordered_set<InternedString> target_bound;
  const auto collect_pattern_params = [&](const auto& self, const ast::TypeExpr* type,
                                          std::vector<InternedString>& out) -> void {
    if (type == nullptr) return;
    if (const auto param = is_type_param(type); param.has_value()) {
      if (std::find(out.begin(), out.end(), *param) == out.end()) out.push_back(*param);
      return;
    }
    if (type->kind == ast::NodeKind::GenericType) {
      for (const ast::TypeExpr* argument :
           static_cast<const ast::GenericType&>(*type).args) {
        self(self, argument, out);
      }
      return;
    }
    if (type->kind == ast::NodeKind::PointerType) {
      self(self, static_cast<const ast::PointerType&>(*type).element, out);
      return;
    }
    if (type->kind == ast::NodeKind::ArrayType) {
      self(self, static_cast<const ast::ArrayType&>(*type).element, out);
      return;
    }
    if (type->kind == ast::NodeKind::FunctionType) {
      const auto& function = static_cast<const ast::FunctionType&>(*type);
      for (const ast::TypeExpr* parameter : function.params) self(self, parameter, out);
      self(self, function.return_type, out);
    }
  };
  const auto record_shape_failure = [&](const ast::TypeExpr* pattern, TypeId actual) {
    if (infer_target || infer_argument == std::string::npos) return;
    if (types_.is_error(actual) || types_.is_void(actual) || types_.is_null(actual)) return;
    std::vector<InternedString> parameters;
    collect_pattern_params(collect_pattern_params, pattern, parameters);
    std::vector<InternedString> unbound;
    for (InternedString parameter : parameters) {
      // A parameter the target type bound still names the expected argument shape.
      if (!type_bindings_.contains(parameter) || target_bound.contains(parameter)) {
        unbound.push_back(parameter);
      }
    }
    if (unbound.empty()) return;  // all parameters are fixed by arguments: a plain mismatch
    for (const ShapeFailure& existing : shape_failures) {
      if (existing.argument == infer_argument) return;
    }
    shape_failures.push_back({infer_argument, pattern, actual, std::move(unbound)});
  };
  // Structural inference: binds type parameters inside `Option<T>` / `Result<T, E>`,
  // pointers, arrays, and function/delegate types from the argument's type.
  const auto infer_bindings = [&](const auto& self, const ast::TypeExpr* pattern,
                                  TypeId actual) -> void {
    if (pattern == nullptr || types_.is_error(actual)) return;
    // A const-qualified target still names the same instantiated type for inference.
    if (types_.is_const(actual)) actual = types_.unqualified(actual);
    if (const auto param = is_type_param(pattern); param.has_value()) {
      if (types_.is_void(actual) || types_.is_null(actual)) return;
      if (!type_bindings_.contains(*param)) {
        type_bindings_[*param] = actual;
        if (infer_target) {
          target_bound.insert(*param);
        } else if (infer_argument != std::string::npos) {
          inferred_params.insert(*param);
          inferred_at.emplace(*param, infer_argument);
        }
      } else if (!inference_conflict) {
        const TypeId bound = type_bindings_[*param];
        if (bound != actual) {
          if (infer_target) {
            // Two parts of the target disagree. (A later argument does not override an earlier
            // target binding; see the TODO on target inference.)
            if (target_bound.contains(*param)) {
              inference_conflict = InferenceConflict{*param, bound, actual, 0, 0, true};
            }
          } else if (infer_argument != std::string::npos &&
                     inferred_params.contains(*param)) {
            inference_conflict = InferenceConflict{*param, bound, actual,
                                                   inferred_at[*param], infer_argument, false};
          }
        }
      }
      return;
    }
    if (pattern->kind == ast::NodeKind::FunctionType) {
      const auto& function = static_cast<const ast::FunctionType&>(*pattern);
      if (!types_.is_function_pointer(actual) && !types_.is_delegate(actual)) {
        record_shape_failure(pattern, actual);
        return;
      }
      const TypeInfo& info = types_.info(actual);
      for (std::size_t i = 0; i < function.params.size() && i < info.fields.size(); ++i) {
        self(self, function.params[i], info.fields[i].type);
      }
      self(self, function.return_type, info.element);
      return;
    }
    if (pattern->kind == ast::NodeKind::PointerType) {
      if (types_.is_pointer(actual)) {
        self(self, static_cast<const ast::PointerType&>(*pattern).element,
             types_.info(actual).element);
        return;
      }
      // A static array decays to a pointer; inference uses the element type (S10.4.R03.2).
      if (types_.kind(actual) == TypeKind::Array) {
        self(self, static_cast<const ast::PointerType&>(*pattern).element,
             types_.info(actual).element);
        return;
      }
      record_shape_failure(pattern, actual);
      return;
    }
    if (pattern->kind == ast::NodeKind::ArrayType) {
      if (types_.kind(actual) == TypeKind::Array || types_.is_dynamic_array(actual)) {
        self(self, static_cast<const ast::ArrayType&>(*pattern).element,
             types_.info(actual).element);
      } else {
        record_shape_failure(pattern, actual);
      }
      return;
    }
    if (pattern->kind == ast::NodeKind::GenericType) {
      const auto& generic = static_cast<const ast::GenericType&>(*pattern);
      if (const auto found = generic_instance_args_.find(actual.value());
          found != generic_instance_args_.end()) {
        std::string_view pattern_name = interner_.view(generic.name);
        if (const std::size_t dot = pattern_name.rfind('.');
            dot != std::string_view::npos) {
          pattern_name = pattern_name.substr(dot + 1);
        }
        if (found->second.name == pattern_name) {
          std::size_t type_index = 0;
          for (const ast::TypeExpr* argument : generic.args) {
            if (argument == nullptr) continue;  // value argument position
            if (type_index >= found->second.type_arguments.size()) break;
            self(self, argument, found->second.type_arguments[type_index++]);
          }
          return;
        }
      }
    }
    if (pattern->kind != ast::NodeKind::GenericType || !types_.is_variant(actual)) {
      record_shape_failure(pattern, actual);
      return;
    }
    const auto& generic = static_cast<const ast::GenericType&>(*pattern);
    const std::string_view name = interner_.view(generic.name);
    const TypeInfo& info = types_.info(actual);
    const auto payload_of = [&](std::string_view alternative_name,
                                std::size_t index) -> std::optional<TypeId> {
      for (const VariantAlt& alternative : info.alternatives) {
        if (alternative.name == alternative_name && index < alternative.payload.size()) {
          return alternative.payload[index];
        }
      }
      return std::nullopt;
    };
    if (name == "Option" && generic.args.size() == 1) {
      if (const auto some = payload_of("Some", 0); some.has_value()) {
        self(self, generic.args[0], *some);
        return;
      }
    } else if (name == "Result" && generic.args.size() == 2) {
      bool matched = false;
      if (const auto ok = payload_of("Ok", 0); ok.has_value()) {
        self(self, generic.args[0], *ok);
        matched = true;
      }
      if (const auto err = payload_of("Err", 0); err.has_value()) {
        self(self, generic.args[1], *err);
        matched = true;
      }
      if (matched) return;
    }
    record_shape_failure(pattern, actual);
  };
  const auto value_param_at = [&](InternedString candidate) -> bool {
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      if (declaration->type_params[i] == candidate &&
          i < declaration->value_params.size() && declaration->value_params[i]) {
        return true;
      }
    }
    return false;
  };
  const auto mentions_value_param = [&](const auto& self,
                                        const ast::TypeExpr* type) -> bool {
    if (type == nullptr) return false;
    if (type->kind == ast::NodeKind::NamedType &&
        value_param_at(static_cast<const ast::NamedType&>(*type).name)) {
      return true;
    }
    if (type->kind == ast::NodeKind::GenericType) {
      for (const ast::TypeExpr* argument :
           static_cast<const ast::GenericType&>(*type).args) {
        if (self(self, argument)) return true;
      }
      return false;
    }
    if (type->kind == ast::NodeKind::PointerType) {
      return self(self, static_cast<const ast::PointerType&>(*type).element);
    }
    if (type->kind == ast::NodeKind::ArrayType) {
      const auto& array = static_cast<const ast::ArrayType&>(*type);
      if (array.length != nullptr &&
          array.length->kind == ast::NodeKind::Identifier &&
          value_param_at(
              static_cast<const ast::IdentifierExpr&>(*array.length).name)) {
        return true;
      }
      return self(self, array.element);
    }
    return false;
  };
  // Binds `T[N]` value parameters from the argument's static array length (S10.4.R03.4).
  const auto bind_array_values = [&](const auto& self, const ast::TypeExpr* pattern,
                                     TypeId actual) -> void {
    if (pattern == nullptr || types_.is_error(actual)) return;
    if (pattern->kind == ast::NodeKind::ArrayType) {
      const auto& array = static_cast<const ast::ArrayType&>(*pattern);
      if (array.length != nullptr && array.length->kind == ast::NodeKind::Identifier) {
        const InternedString length_name =
            static_cast<const ast::IdentifierExpr&>(*array.length).name;
        if (value_param_at(length_name) && !value_bindings_.contains(length_name) &&
            types_.kind(actual) == TypeKind::Array) {
          value_bindings_[length_name] =
              static_cast<std::int64_t>(types_.info(actual).length);
        }
      }
      if (types_.kind(actual) == TypeKind::Array || types_.is_dynamic_array(actual)) {
        self(self, array.element, types_.info(actual).element);
      }
      return;
    }
    if (pattern->kind == ast::NodeKind::PointerType && types_.is_pointer(actual)) {
      self(self, static_cast<const ast::PointerType&>(*pattern).element,
           types_.info(actual).element);
    }
  };
  // Target inference runs first so arguments that need a parameter type (`Some(3)`, `null`) can
  // be built against a known type instead of a separate deferral pass. Argument inference below
  // only fills parameters the target left open.
  // TODO: S10.4.R01.2 gives arguments priority over the target; that needs deferred-argument
  //       typing so this pre-pass can go away.
  if (declaration->return_type != nullptr && expected.valid() &&
      !types_.is_error(expected) && !types_.is_void(expected)) {
    infer_target = true;
    infer_argument = std::string::npos;
    infer_bindings(infer_bindings, declaration->return_type, expected);
    infer_target = false;
  }
  // Whether a parameter type still mentions an unbound type/value parameter; only then is it
  // necessary to build the argument untyped.
  const auto has_unbound_param = [&](const auto& self,
                                     const ast::TypeExpr* type) -> bool {
    if (type == nullptr) return false;
    if (const auto param = is_type_param(type); param.has_value()) {
      return !type_bindings_.contains(*param);
    }
    if (type->kind == ast::NodeKind::NamedType) {
      const auto& named = static_cast<const ast::NamedType&>(*type);
      return value_param_at(named.name) && !value_bindings_.contains(named.name);
    }
    if (type->kind == ast::NodeKind::GenericType) {
      for (const ast::TypeExpr* argument :
           static_cast<const ast::GenericType&>(*type).args) {
        if (self(self, argument)) return true;
      }
      return false;
    }
    if (type->kind == ast::NodeKind::PointerType) {
      return self(self, static_cast<const ast::PointerType&>(*type).element);
    }
    if (type->kind == ast::NodeKind::ArrayType) {
      const auto& array = static_cast<const ast::ArrayType&>(*type);
      if (array.length != nullptr && array.length->kind == ast::NodeKind::Identifier) {
        const auto& length = static_cast<const ast::IdentifierExpr&>(*array.length);
        if (value_param_at(length.name) && !value_bindings_.contains(length.name)) {
          return true;
        }
      }
      return self(self, array.element);
    }
    if (type->kind == ast::NodeKind::FunctionType) {
      const auto& function = static_cast<const ast::FunctionType&>(*type);
      for (const ast::TypeExpr* parameter : function.params) {
        if (self(self, parameter)) return true;
      }
      return self(self, function.return_type);
    }
    return false;
  };
  for (std::size_t i = 0; i < call.args.size(); ++i) {
    if (i >= declaration->params.size()) {
      args.push_back(build_expr(*call.args[i], TypeId{}));
      continue;
    }
    infer_argument = i;
    const ast::Param& param = declaration->params[i];
    const std::optional<InternedString> parameter = is_type_param(param.type);
    if (param.mode == ast::ParamMode::Ref ||
        param.mode == ast::ParamMode::ConstRef ||
        param.mode == ast::ParamMode::MoveRef) {
      // A structured ref parameter (`ref T[N]`) binds its type/value parameters from the
      // argument's place type before the signature is lowered. The guess is side-effect
      // free, so the real argument build resolves the place exactly once.
      if (!parameter.has_value() && param.type != nullptr &&
          (mentions_type_param(mentions_type_param, param.type) ||
           mentions_value_param(mentions_value_param, param.type))) {
        if (const auto actual = guess_expr_type(*call.args[i]); actual.has_value()) {
          infer_bindings(infer_bindings, param.type, *actual);
          bind_array_values(bind_array_values, param.type, *actual);
        }
      }
      args.push_back(build_generic_ref_argument(*call.args[i], param, parameter, span));
      continue;
    }
    if (parameter.has_value()) {
      if (const auto bound = type_bindings_.find(*parameter);
          bound != type_bindings_.end()) {
        // The parameter is already fixed; still detect a conflicting argument type so the
        // diagnostic explains that inference stopped (the build below reports the conversion).
        if (const auto actual = guess_expr_type(*call.args[i]); actual.has_value()) {
          infer_bindings(infer_bindings, param.type, *actual);
        }
        args.push_back(build_expr(*call.args[i], bound->second));
        continue;
      }
      const HirExprId argument = build_expr(*call.args[i], TypeId{});
      const TypeId actual = unit_.expr(argument).type;
      if (!types_.is_error(actual) && !types_.is_void(actual) &&
          !types_.is_null(actual)) {
        type_bindings_[*parameter] = actual;
        inferred_params.insert(*parameter);
        inferred_at.emplace(*parameter, i);
      }
      args.push_back(argument);
      continue;
    }
    if (mentions_type_param(mentions_type_param, param.type) ||
        mentions_value_param(mentions_value_param, param.type)) {
      if (!has_unbound_param(has_unbound_param, param.type)) {
        // All parameters are fixed, but the target may have fixed them: still check the
        // argument's shape so a mismatch names the inference step instead of only the
        // conversion (the guess is side-effect free; the real build below resolves it once).
        if (const auto actual = guess_expr_type(*call.args[i]); actual.has_value()) {
          infer_bindings(infer_bindings, param.type, *actual);
          bind_array_values(bind_array_values, param.type, *actual);
        }
        const TypeId expected_arg =
            param.type != nullptr ? lower_type(*param.type) : types_.error_type();
        args.push_back(build_expr(*call.args[i], expected_arg));
        continue;
      }
      // Build untyped first, then bind the type/value parameters from the argument's type
      // (`Option<T>` / `Result<T, E>` / `T[N]`, S10).
      const HirExprId argument = build_expr(*call.args[i], TypeId{});
      const TypeId actual = unit_.expr(argument).type;
      infer_bindings(infer_bindings, param.type, actual);
      bind_array_values(bind_array_values, param.type, actual);
      args.push_back(argument);
      continue;
    }
    const TypeId expected = param.type != nullptr ? lower_type(*param.type)
            : types_.error_type();
    args.push_back(build_expr(*call.args[i], expected));
  }

  infer_argument = std::string::npos;
  const bool exact_arity = call.args.size() == declaration->params.size();
  bool inference_failed = !exact_arity;
  if (inference_conflict.has_value()) {
    inference_failed = true;
    const InferenceConflict& conflict = *inference_conflict;
    const std::string parameter = std::string(interner_.view(conflict.param));
    if (conflict.target) {
      error(span, DiagId::SemaTypeMismatch,
            "the target type requires the type argument `" + parameter +
                "` to be both `" + type_name(conflict.first) + "` and `" +
                type_name(conflict.second) +
                "`; write the type argument explicitly (`" +
                std::string(interner_.view(name)) + "<...>(...)`)");
    } else {
      error(call.args[conflict.second_arg]->span, DiagId::SemaTypeMismatch,
            "the type argument `" + parameter + "` inferred from argument " +
                std::to_string(conflict.first_arg + 1) + " is `" +
                type_name(conflict.first) + "`, but argument " +
                std::to_string(conflict.second_arg + 1) + " gives `" +
                type_name(conflict.second) + "`; write the type argument explicitly (`" +
                std::string(interner_.view(name)) + "<...>(...)`)");
    }
  }
  if (exact_arity) {
    const auto parameter_list = [&](const std::vector<InternedString>& parameters) {
      std::string list;
      for (std::size_t i = 0; i < parameters.size(); ++i) {
        if (i != 0) list += ", ";
        list += "`" + std::string(interner_.view(parameters[i])) + "`";
      }
      return list;
    };
    std::vector<std::string> template_note;
    if (declaration->span.file.valid()) {
      const LineColumn location = sources_.line_column(declaration->span);
      template_note.push_back("the template is declared at " +
                              sources_.file(declaration->span.file).path + ":" +
                              std::to_string(location.line));
    }
    std::unordered_set<InternedString> reported;
    for (const ShapeFailure& failure : shape_failures) {
      inference_failed = true;
      bool already = false;
      for (InternedString parameter : failure.unbound) {
        if (reported.contains(parameter)) already = true;
      }
      if (already) continue;
      for (InternedString parameter : failure.unbound) reported.insert(parameter);
      error(call.args[failure.argument]->span, DiagId::SemaTypeMismatch,
            "cannot infer the type argument" +
                std::string(failure.unbound.size() == 1 ? "" : "s") + " " +
                parameter_list(failure.unbound) + " from argument " +
                std::to_string(failure.argument + 1) + ": `" +
                type_name(failure.actual) + "` does not match the parameter type `" +
                std::string(sources_.text(failure.pattern->span)) + "`",
            template_note);
    }
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      const InternedString parameter = declaration->type_params[i];
      const bool is_value =
          i < declaration->value_params.size() && declaration->value_params[i];
      if (is_value) {
        if (!value_bindings_.contains(parameter) && !reported.contains(parameter)) {
          inference_failed = true;
          error(span, DiagId::SemaTypeMismatch,
                "cannot infer the value argument `" +
                    std::string(interner_.view(parameter)) +
                    "`; write it explicitly (`" + std::string(interner_.view(name)) +
                    "<...>(...)`)");
        }
        continue;
      }
      if (type_bindings_.contains(parameter) || reported.contains(parameter)) continue;
      inference_failed = true;
      error(span, DiagId::SemaTypeMismatch,
            "cannot infer the type argument `" + std::string(interner_.view(parameter)) +
                "`; write the type argument explicitly (`" +
                std::string(interner_.view(name)) + "<...>(...)`)",
            template_note);
    }
  }
  // A failed call still instantiates so the rest of the HIR stays well-formed; bind the
  // missing parameters to the error type so lowering does not report a second, derived error.
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    const InternedString parameter = declaration->type_params[i];
    if (i < declaration->value_params.size() && declaration->value_params[i]) {
      if (!value_bindings_.contains(parameter)) value_bindings_[parameter] = 0;
    } else if (!type_bindings_.contains(parameter)) {
      type_bindings_[parameter] = types_.error_type();
    }
  }

  const TypeId return_type =
      declaration->return_type != nullptr ? lower_type(*declaration->return_type)
                                          : types_.void_type();
  std::string instance_key = "g" + std::to_string(generic.unit) + "$" +
                             std::string(interner_.view(name)) + "$";
  std::vector<std::pair<InternedString, TypeId>> bindings;
  std::vector<std::pair<InternedString, std::int64_t>> body_values;
  std::vector<InternedString> check_params;
  std::vector<ast::ConstraintExpr*> check_constraints;
  std::vector<TypeId> actual_arguments;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    const InternedString parameter = declaration->type_params[i];
    const bool is_value =
        i < declaration->value_params.size() && declaration->value_params[i];
    if (is_value) {
      const auto bound = value_bindings_.find(parameter);
      const std::int64_t value = bound != value_bindings_.end() ? bound->second : 0;
      body_values.emplace_back(parameter, value);
      instance_key += "v" + std::to_string(value) + "_";
      continue;
    }
    const auto bound = type_bindings_.find(parameter);
    const TypeId argument = bound != type_bindings_.end() ? bound->second
            : types_.error_type();
    bindings.emplace_back(parameter, argument);
    check_params.push_back(parameter);
    check_constraints.push_back(i < declaration->type_constraints.size()
                                    ? declaration->type_constraints[i]
                                    : nullptr);
    actual_arguments.push_back(argument);
    instance_key += std::to_string(argument.value()) + "_";
  }
  // The bound is resolved where the template is declared, not at the call site.
  {
    const std::uint32_t saved_constraint_unit = current_unit_;
    current_unit_ = generic.unit;
    check_type_constraints(check_params, check_constraints, actual_arguments, span);
    current_unit_ = saved_constraint_unit;
  }
  if (const auto cached = generic_func_instances_.find(instance_key);
      cached != generic_func_instances_.end()) {
    type_bindings_ = saved_bindings;
    value_bindings_ = saved_values;
    return cached->second;
  }

  hir::HirFunction lowered;
  lowered.name = interner_.intern(instance_key);
  lowered.return_type = return_type;
  lowered.is_noexcept = declaration->is_noexcept;
  for (const ast::Param& param : declaration->params) {
    TypeId type = param.type != nullptr ? lower_type(*param.type) : types_.error_type();
    if (!param.name.valid()) continue;
    const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
    const bool by_ref = param.mode == ast::ParamMode::Ref ||
                        param.mode == ast::ParamMode::ConstRef ||
                        param.mode == ast::ParamMode::MoveRef;
    const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
    const hir::ParamMode stored_mode =
        by_ref || param.mode == ast::ParamMode::Move ? param_mode(param.mode)
                                                     : hir::ParamMode::Value;
    lowered.locals.push_back({param.name, local_type, true,
                              param_is_const(param.mode), param.span, by_ref,
                              stored_mode});
    lowered.params.push_back(local);
  }
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
  if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
  generic_func_instances_.emplace(instance_key, id);
  std::string instance_display = std::string(interner_.view(name)) + "<";
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    if (i != 0) instance_display += ", ";
    const InternedString parameter = declaration->type_params[i];
    const bool is_value =
        i < declaration->value_params.size() && declaration->value_params[i];
    if (is_value) {
      std::int64_t value = 0;
      for (const auto& entry : body_values) {
        if (entry.first == parameter) value = entry.second;
      }
      instance_display += std::to_string(value);
    } else {
      TypeId argument = types_.error_type();
      for (const auto& entry : bindings) {
        if (entry.first == parameter) argument = entry.second;
      }
      instance_display += type_name(argument);
    }
  }
  instance_display += ">";
  std::vector<std::string> instance_notes = current_instance_notes_;
  std::string request_note = "while instantiating `" + instance_display + "`";
  if (span.file.valid()) {
    const LineColumn location = sources_.line_column(span);
    request_note += " (requested at " + sources_.file(span.file).path + ":" +
                    std::to_string(location.line) + ")";
  }
  instance_notes.push_back(std::move(request_note));
  if (!inference_failed) {
    if (current_instance_notes_.size() >= 256) {
      error(span, DiagId::SemaUnsupported,
            "generic instantiation does not terminate (more than 256 nested instances)");
    } else {
      bodies_.push_back({id, declaration, nullptr, TypeId{}, LocalId{}, false,
                         generic.unit, std::move(bindings), std::move(body_values), false,
                         std::move(instance_notes)});
    }
  }
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  return id;
}


bool HirBuilder::type_copyable(TypeId type,
                               std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_void(type)) return false;
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      if (types_.info(type).is_nocopy) return false;
      if (dtor_ids_.contains(type.value()) || copy_ctor_ids_.contains(type.value()) ||
          move_ctor_ids_.contains(type.value()) ||
          copy_assign_ids_.contains(type.value()) ||
          move_assign_ids_.contains(type.value())) {
        return copy_ctor_ids_.contains(type.value());
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_copyable(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (!type_copyable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!type_copyable(payload, seen)) return false;
        }
      }
      return true;
    case TypeKind::Array: return false;  // C semantics: a static array is never copyable
    default: return true;
  }
}

bool HirBuilder::type_movable(TypeId type,
                              std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_void(type)) return false;
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      if (types_.info(type).is_nomove) return false;
      if (dtor_ids_.contains(type.value()) || copy_ctor_ids_.contains(type.value()) ||
          move_ctor_ids_.contains(type.value()) ||
          copy_assign_ids_.contains(type.value()) ||
          move_assign_ids_.contains(type.value())) {
        return move_ctor_ids_.contains(type.value());
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_movable(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (!type_movable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!type_movable(payload, seen)) return false;
        }
      }
      return true;
    case TypeKind::Array: return type_movable(types_.info(type).element, seen);
    default: return true;
  }
}

bool HirBuilder::type_has_default(TypeId type,
                                  std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_void(type)) return false;
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      const bool manual = dtor_ids_.contains(type.value()) ||
                          copy_ctor_ids_.contains(type.value()) ||
                          move_ctor_ids_.contains(type.value()) ||
                          copy_assign_ids_.contains(type.value()) ||
                          move_assign_ids_.contains(type.value());
      if (manual) {
        const auto ctors = ctor_lists_.find(type.value());
        if (ctors != ctor_lists_.end()) {
          for (FuncId ctor : ctors->second) {
            if (unit_.function(ctor).params.size() == 1) return true;
          }
        }
        return false;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_has_default(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Class: {
      const auto ctors = ctor_lists_.find(type.value());
      if (ctors == ctor_lists_.end()) return false;
      for (FuncId ctor : ctors->second) {
        if (unit_.function(ctor).params.size() == 1) return true;
      }
      return false;
    }
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::Weak: return false;
    case TypeKind::Union: return true;
    case TypeKind::Variant: {
      const auto& alternatives = types_.info(type).alternatives;
      if (alternatives.empty()) return true;
      for (TypeId payload : alternatives.front().payload) {
        if (!type_has_default(payload, seen)) return false;
      }
      return true;
    }
    case TypeKind::Array: return type_has_default(types_.info(type).element, seen);
    default: return true;
  }
}


bool HirBuilder::type_is_pod(TypeId type,
                             std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_void(type)) return false;
  if (is_string_type(type)) return false;
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      if (types_.info(type).is_nocopy || types_.info(type).is_nomove) return false;
      if (dtor_ids_.contains(type.value()) || copy_ctor_ids_.contains(type.value()) ||
          move_ctor_ids_.contains(type.value()) ||
          copy_assign_ids_.contains(type.value()) ||
          move_assign_ids_.contains(type.value())) {
        return false;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_is_pod(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (!type_is_pod(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Array: return type_is_pod(types_.info(type).element, seen);
    case TypeKind::Enum:
    case TypeKind::Bool:
    case TypeKind::Byte:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::UShort:
    case TypeKind::Int:
    case TypeKind::UInt:
    case TypeKind::Long:
    case TypeKind::ULong:
    case TypeKind::Float:
    case TypeKind::Double:
    case TypeKind::USize:
    case TypeKind::ISize:
    case TypeKind::Pointer:
    case TypeKind::FunctionPointer: return true;
    default: return false;
  }
}


bool HirBuilder::type_nothrow_moveable(
    TypeId type, std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  {
    std::unordered_set<std::uint32_t> movable_seen;
    if (!type_movable(type, movable_seen)) return false;
  }
  {
    std::unordered_set<std::uint32_t> pod_seen;
    if (type_is_pod(type, pod_seen)) return true;
  }
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      const bool manual = dtor_ids_.contains(type.value()) ||
                          copy_ctor_ids_.contains(type.value()) ||
                          move_ctor_ids_.contains(type.value()) ||
                          copy_assign_ids_.contains(type.value()) ||
                          move_assign_ids_.contains(type.value());
      if (manual) {
        const auto move = move_ctor_ids_.find(type.value());
        const auto assign = move_assign_ids_.find(type.value());
        return move != move_ctor_ids_.end() && assign != move_assign_ids_.end() &&
               unit_.function(move->second).is_noexcept &&
               unit_.function(assign->second).is_noexcept;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_nothrow_moveable(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (!type_nothrow_moveable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!type_nothrow_moveable(payload, seen)) return false;
        }
      }
      return true;
    case TypeKind::Array: return type_nothrow_moveable(types_.info(type).element, seen);
    default: return true;
  }
}

bool HirBuilder::type_nothrow_default(
    TypeId type, std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  {
    std::unordered_set<std::uint32_t> default_seen;
    if (!type_has_default(type, default_seen)) return false;
  }
  {
    std::unordered_set<std::uint32_t> pod_seen;
    if (type_is_pod(type, pod_seen)) return true;
  }
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      const bool manual = dtor_ids_.contains(type.value()) ||
                          copy_ctor_ids_.contains(type.value()) ||
                          move_ctor_ids_.contains(type.value()) ||
                          copy_assign_ids_.contains(type.value()) ||
                          move_assign_ids_.contains(type.value());
      if (manual) {
        const auto ctors = ctor_lists_.find(type.value());
        if (ctors == ctor_lists_.end()) return false;
        for (FuncId ctor : ctors->second) {
          if (unit_.function(ctor).params.size() == 1) {
            return unit_.function(ctor).is_noexcept;
          }
        }
        return false;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_nothrow_default(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Class: return false;
    case TypeKind::Variant: {
      const auto& alternatives = types_.info(type).alternatives;
      if (alternatives.empty()) return true;
      for (TypeId payload : alternatives.front().payload) {
        if (!type_nothrow_default(payload, seen)) return false;
      }
      return true;
    }
    case TypeKind::Array: return type_nothrow_default(types_.info(type).element, seen);
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::Weak: return false;
    default: return true;
  }
}

bool HirBuilder::type_nothrow_assignable(
    TypeId type, std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  {
    std::unordered_set<std::uint32_t> pod_seen;
    if (type_is_pod(type, pod_seen)) return true;
  }
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      const bool manual = dtor_ids_.contains(type.value()) ||
                          copy_ctor_ids_.contains(type.value()) ||
                          move_ctor_ids_.contains(type.value()) ||
                          copy_assign_ids_.contains(type.value()) ||
                          move_assign_ids_.contains(type.value());
      if (manual) {
        const auto copy = copy_assign_ids_.find(type.value());
        const auto move = move_assign_ids_.find(type.value());
        if (copy == copy_assign_ids_.end() || move == move_assign_ids_.end()) {
          return false;
        }
        return unit_.function(copy->second).is_noexcept &&
               unit_.function(move->second).is_noexcept;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_nothrow_assignable(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (!type_nothrow_assignable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!type_nothrow_assignable(payload, seen)) return false;
        }
      }
      return true;
    case TypeKind::Array: return type_nothrow_assignable(types_.info(type).element, seen);
    default: return true;
  }
}


void HirBuilder::check_para_captures(Span span) {
  if (active_captures_ != nullptr) {
    for (std::uint32_t value : *active_captures_) {
      const hir::HirLocal& local = current_->locals[value];
      std::unordered_set<std::uint32_t> sendable_seen;
      if (!type_sendable(local.type, sendable_seen)) {
        error(span, DiagId::SemaUnsupported,
              "'para' capture '" + std::string(interner_.view(local.name)) +
                  "' must be sendable");
      }
      std::unordered_set<std::uint32_t> seen;
      if (!type_copyable(local.type, seen)) {
        error(span, DiagId::SemaUnsupported,
              "'para' capture '" + std::string(interner_.view(local.name)) +
                  "' must be copyable");
      }
    }
  }
  if (captured_this_) {
    error(span, DiagId::SemaUnsupported, "'para' cannot capture 'this'");
  }
  active_captures_ = nullptr;
  captured_this_ = false;
}

bool HirBuilder::c_abi_compatible(TypeId type) const {
  if (is_string_type(type)) return false;  // S13.4.R02.7 / S17
  switch (types_.kind(type)) {
    case TypeKind::Bool:
    case TypeKind::Byte:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::UShort:
    case TypeKind::Int:
    case TypeKind::UInt:
    case TypeKind::Long:
    case TypeKind::ULong:
    case TypeKind::Float:
    case TypeKind::Double:
    case TypeKind::USize:
    case TypeKind::ISize:
    case TypeKind::Pointer:
    case TypeKind::FunctionPointer:
    case TypeKind::Enum: return true;
    // `void` returns are C-compatible; void parameters are rejected by the parameter checks.
    case TypeKind::Void: return true;
    case TypeKind::Array: return c_abi_compatible(types_.info(type).element);
    case TypeKind::Struct: {
      // C ABI structs are POD: no managed fields, no manual lifecycle hooks
      // (S17.2.R01.1); constructors/methods do not change the layout.
      if (unit_.destructors.contains(type.value())) return false;
      if (hook_for(type, false, false).has_value() ||
          hook_for(type, true, false).has_value() ||
          hook_for(type, false, true).has_value() ||
          hook_for(type, true, true).has_value()) {
        return false;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!c_abi_compatible(field.type)) return false;
      }
      return true;
    }
    case TypeKind::Union: {
      for (const StructField& field : types_.info(type).fields) {
        if (!c_abi_compatible(field.type)) return false;
      }
      return true;
    }
    default: return false;
  }
}

bool HirBuilder::type_sendable(TypeId type,
                               std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_void(type)) return false;
  // S13.4.R02.5: the parallel-build owner is an atomic ARC; the single-thread build may
  // use a non-atomic owner, so String is not Send there.
  if (is_string_type(type)) return !single_threaded_;
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct:
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (!type_sendable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!type_sendable(payload, seen)) return false;
        }
      }
      return true;
    case TypeKind::Array: return type_sendable(types_.info(type).element, seen);
    case TypeKind::Class:
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::DynamicArray:
    case TypeKind::Weak:
    case TypeKind::Delegate: return false;
    default: return true;
  }
}

bool HirBuilder::type_shareable(TypeId type,
                                std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_void(type)) return false;
  // S13.4.R02.5: the parallel-build owner is an atomic ARC; the single-thread build may
  // use a non-atomic owner, so String is not Send there.
  if (is_string_type(type)) return !single_threaded_;
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct:
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (!type_shareable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!type_shareable(payload, seen)) return false;
        }
      }
      return true;
    case TypeKind::Array: return type_shareable(types_.info(type).element, seen);
    case TypeKind::Class:
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::DynamicArray:
    case TypeKind::Weak:
    case TypeKind::Delegate: return false;
    default: return true;
  }
}

void HirBuilder::check_type_constraints(const std::vector<InternedString>& params,
                                         const std::vector<ast::ConstraintExpr*>& constraints,
                                         const std::vector<TypeId>& arguments, Span span) {
  const auto satisfies = [&](const auto& self, TypeId argument,
                             const ast::ConstraintExpr& constraint) -> bool {
    switch (constraint.kind) {
      case ast::ConstraintExpr::Kind::And:
        return constraint.lhs != nullptr && constraint.rhs != nullptr &&
               self(self, argument, *constraint.lhs) &&
               self(self, argument, *constraint.rhs);
      case ast::ConstraintExpr::Kind::Or:
        return (constraint.lhs != nullptr && self(self, argument, *constraint.lhs)) ||
               (constraint.rhs != nullptr && self(self, argument, *constraint.rhs));
      case ast::ConstraintExpr::Kind::Atom: break;
    }
    if (constraint.predicate.valid()) {
      const TypeId raw =
          constraint.predicate_arg != nullptr ? lower_type(*constraint.predicate_arg)
                                              : argument;
      const TypeId subject = types_.is_error(raw) ? argument : raw;
      const std::string_view name = interner_.view(constraint.predicate);
      if (name == "is_class") return types_.is_class(subject);
      if (name == "is_value") {
        return !types_.is_class(subject) && !types_.is_interface_value(subject) &&
               !types_.is_dynamic_array(subject) && !types_.is_void(subject);
      }
      if (name == "is_reference") {
        return types_.is_class(subject) || types_.is_interface_value(subject) ||
               types_.is_dynamic_array(subject);
      }
      if (name == "is_pod") {
        std::unordered_set<std::uint32_t> seen;
        return type_is_pod(subject, seen);
      }
      if (name == "copyable") {
        std::unordered_set<std::uint32_t> seen;
        return type_copyable(subject, seen);
      }
      if (name == "movable") {
        std::unordered_set<std::uint32_t> seen;
        return type_movable(subject, seen);
      }
      if (name == "has_default") {
        std::unordered_set<std::uint32_t> seen;
        return type_has_default(subject, seen);
      }
      if (name == "nothrow_moveable") {
        std::unordered_set<std::uint32_t> seen;
        return type_nothrow_moveable(subject, seen);
      }
      if (name == "nothrow_default") {
        std::unordered_set<std::uint32_t> seen;
        return type_nothrow_default(subject, seen);
      }
      if (name == "nothrow_assignable") {
        std::unordered_set<std::uint32_t> seen;
        return type_nothrow_assignable(subject, seen);
      }
      if (name == "sendable") {
        std::unordered_set<std::uint32_t> seen;
        return type_sendable(subject, seen);
      }
      if (name == "shareable") {
        std::unordered_set<std::uint32_t> seen;
        return type_shareable(subject, seen);
      }
      error(span, DiagId::SemaUnsupported,
            "unknown compile-time predicate '" + std::string(name) + "'");
      return false;
    }
    if (constraint.atom == nullptr) return true;
    const TypeId target = lower_type(*constraint.atom);
    if (types_.is_error(target) || types_.is_error(argument)) return true;
    if (types_.is_interface(target)) {
      if (argument == target) return true;
      if (!types_.is_class(argument) && !types_.is_struct(argument)) return false;
      return class_conforms(argument, target);
    }
    return argument == target;
  };
  for (std::size_t i = 0; i < params.size() && i < arguments.size(); ++i) {
    if (i >= constraints.size() || constraints[i] == nullptr) continue;
    if (!satisfies(satisfies, arguments[i], *constraints[i])) {
      error(span, DiagId::SemaTypeMismatch,
            "type argument '" + type_name(arguments[i]) + "' for '" +
                std::string(interner_.view(params[i])) + "' does not satisfy its constraint");
    }
  }
}

TypeId HirBuilder::instantiate_interface(const ast::InterfaceDecl* declaration,
                                         std::uint32_t unit,
                                         const std::vector<TypeId>& arguments,
                                         Span span) {
  if (arguments.size() != declaration->type_params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "generic interface expects " +
              std::to_string(declaration->type_params.size()) + " argument(s), got " +
              std::to_string(arguments.size()));
    return types_.error_type();
  }
  std::string instance_key = "gi" + std::to_string(unit) + "$" +
                             std::string(interner_.view(declaration->name)) + "<";
  for (TypeId argument : arguments) {
    instance_key += std::to_string(argument.value()) + ",";
  }
  instance_key += ">";
  if (const auto cached = interface_instances_.find(instance_key);
      cached != interface_instances_.end()) {
    return cached->second;
  }
  if (!interface_instances_in_progress_.insert(instance_key).second) {
    error(span, DiagId::SemaUnsupported,
          "recursive generic interface instantiation is not allowed");
    return types_.error_type();
  }

  InstantiationDepthGuard depth_guard(generic_depth_);
  if (generic_depth_ > 256) {
    error(span, DiagId::SemaUnsupported,
          "generic instantiation does not terminate (more than 256 nested instances)");
    return types_.error_type();
  }
  std::string display = std::string(interner_.view(declaration->name)) + "<";
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    if (i != 0) display += ", ";
    display += type_name(arguments[i]);
  }
  display += ">";

  const std::uint32_t saved_unit = current_unit_;
  current_unit_ = unit;
  const auto saved_bindings = type_bindings_;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    type_bindings_[declaration->type_params[i]] = arguments[i];
  }
  const TypeId interface_type = types_.interface_type(instance_key, display);
  interface_instances_[instance_key] = interface_type;

  std::vector<InterfaceSig> signatures;
  std::vector<TypeId> supers;
  const auto same_signature = [](const InterfaceSig& left, const InterfaceSig& right) {
    if (left.name != right.name) return false;
    if (left.is_static != right.is_static) return false;
    if (!left.is_operator) return true;
    return left.params == right.params && left.return_type == right.return_type &&
           left.is_const == right.is_const;
  };
  for (const ast::TypeExpr* super : declaration->supers) {
    const TypeId lowered = super != nullptr ? lower_type(*super) : types_.error_type();
    if (types_.is_interface(lowered)) {
      supers.push_back(lowered);
      if (const std::vector<InterfaceSig>* inherited = interface_signatures(lowered);
          inherited != nullptr) {
        for (const InterfaceSig& signature : *inherited) {
          if (std::none_of(signatures.begin(), signatures.end(),
                           [&](const InterfaceSig& existing) {
                             return same_signature(existing, signature);
                           })) {
            signatures.push_back(signature);
          }
        }
      }
    }
  }
  interface_supers_[interface_type.value()] = supers;

  const bool saved_allow_self = allow_self_in_types_;
  allow_self_in_types_ = true;
  for (const ast::InterfaceMethodDecl& method : declaration->methods) {
    (void)validate_default_arguments(method.params, false, method.span);
    const auto saved_method_bindings = type_bindings_;
    const auto saved_method_values = value_bindings_;
    for (std::size_t i = 0; i < method.type_params.size(); ++i) {
      if (i < method.value_params.size() && method.value_params[i]) {
        value_bindings_[method.type_params[i]] = 0;
      } else {
        type_bindings_[method.type_params[i]] = types_.error_type();
      }
    }
    InterfaceSig signature;
    signature.name = method.name;
    signature.return_type = method.return_type != nullptr ? lower_type(*method.return_type)
                                                          : types_.void_type();
    for (const ast::Param& param : method.params) {
      if (param.mode == ast::ParamMode::Move) {
        error(param.span, DiagId::SemaUnsupported,
              "move parameters are not supported on interface members yet");
      }
      signature.params.push_back(param.type != nullptr ? lower_type(*param.type)
                                                       : types_.error_type());
      signature.param_names.push_back(param.name);
      signature.param_modes.push_back(param_mode(param.mode));
    }
    signature.type_params = method.type_params;
    signature.type_constraints = method.type_constraints;
    signature.value_params = method.value_params;
    signature.is_const = method.is_const;
    signature.is_static = method.is_static;
    signature.is_virtual = !method.is_static && (method.is_virtual || method.body == nullptr);
    signature.is_final = method.is_final;
    signature.returns_ref = method.returns_ref;
    signature.returns_const_ref = method.returns_const_ref;
    if (!method.is_static && signature.is_const && signature.returns_ref &&
        !signature.returns_const_ref) {
      error(method.span, DiagId::SemaConstAssignment,
            "a const interface method must return a const ref, not a mutable ref");
    }
    signature.declaration = &method;
    signature.is_operator = method.is_operator;
    signature.operator_symbol = method.operator_symbol;
    if (const auto existing = std::find_if(
            signatures.begin(), signatures.end(),
            [&](const InterfaceSig& candidate) {
              return same_signature(candidate, signature);
            });
        existing != signatures.end()) {
      *existing = std::move(signature);
    } else {
      signatures.push_back(std::move(signature));
    }
    type_bindings_ = saved_method_bindings;
    value_bindings_ = saved_method_values;
  }
  allow_self_in_types_ = saved_allow_self;
  interface_sigs_[interface_type.value()] = std::move(signatures);
  interface_instance_decls_[interface_type.value()] = {declaration, unit};
  {
    std::vector<std::pair<InternedString, TypeId>> bindings;
    bindings.reserve(declaration->type_params.size());
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      bindings.emplace_back(declaration->type_params[i], arguments[i]);
    }
    interface_instance_bindings_[interface_type.value()] = std::move(bindings);
  }
  type_bindings_ = saved_bindings;
  current_unit_ = saved_unit;
  interface_instances_in_progress_.erase(instance_key);
  return interface_type;
}

const ast::FuncDecl* HirBuilder::synthetic_interface_func(
    const ast::InterfaceMethodDecl& method) {
  if (const auto found = synthetic_interface_funcs_.find(&method);
      found != synthetic_interface_funcs_.end()) {
    return found->second;
  }
  synthetic_func_decls_.emplace_back(
      method.span, ast::Visibility::Public, false, method.returns_ref,
      method.return_type, method.name, method.params, method.body);
  ast::FuncDecl& function = synthetic_func_decls_.back();
  function.type_params = method.type_params;
  function.type_constraints = method.type_constraints;
  function.value_params = method.value_params;
  function.is_static_method = true;
  function.returns_const_ref = method.returns_const_ref;
  synthetic_interface_funcs_[&method] = &function;
  return &function;
}

std::optional<FuncId> HirBuilder::synthesize_static_interface_default(
    TypeId interface_type, const InterfaceSig& signature) {
  if (signature.declaration == nullptr || signature.declaration->body == nullptr) {
    return std::nullopt;
  }
  if (!signature.type_params.empty()) {
    error(signature.declaration->span, DiagId::SemaUnsupported,
          "generic static interface defaults are not implemented yet");
    return std::nullopt;
  }
  const std::uint64_t key = method_key(interface_type, signature.name);
  if (const auto cached = static_method_ids_.find(key);
      cached != static_method_ids_.end()) {
    return cached->second;
  }
  const auto mentions_self = [&](const auto& self, TypeId type) -> bool {
    if (type == types_.self_type()) return true;
    if (!types_.valid(type)) return false;
    if (types_.is_pointer(type) || types_.is_dynamic_array(type) ||
        types_.kind(type) == TypeKind::Array) {
      return self(self, types_.info(type).element);
    }
    if (types_.kind(type) == TypeKind::Variant) {
      for (const VariantAlt& alternative : types_.info(type).alternatives) {
        for (TypeId payload : alternative.payload) {
          if (self(self, payload)) return true;
        }
      }
    }
    if (types_.is_struct(type) || types_.is_class(type)) {
      for (const StructField& field : types_.info(type).fields) {
        if (self(self, field.type)) return true;
      }
    }
    return false;
  };
  if (mentions_self(mentions_self, signature.return_type)) {
    error(signature.declaration->span, DiagId::SemaTypeMismatch,
          "interface static default '" +
              std::string(interner_.view(signature.name)) +
              "' uses Self; call it through a concrete type");
    return std::nullopt;
  }
  for (TypeId param : signature.params) {
    if (mentions_self(mentions_self, param)) {
      error(signature.declaration->span, DiagId::SemaTypeMismatch,
            "interface static default '" +
                std::string(interner_.view(signature.name)) +
                "' uses Self; call it through a concrete type");
      return std::nullopt;
    }
  }
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  std::uint32_t interface_unit = current_unit_;
  if (const auto found = interface_instance_decls_.find(interface_type.value());
      found != interface_instance_decls_.end()) {
    interface_unit = found->second.second;
  }
  std::vector<std::pair<InternedString, TypeId>> bindings;
  if (const auto found = interface_instance_bindings_.find(interface_type.value());
      found != interface_instance_bindings_.end()) {
    bindings = found->second;
    for (const auto& [parameter, argument] : bindings) {
      type_bindings_[parameter] = argument;
    }
  }
  current_unit_ = interface_unit;
  hir::HirFunction lowered;
  lowered.name = interner_.intern(
      type_name(interface_type) + "." + std::string(interner_.view(signature.name)));
  lowered.return_type = signature.return_type;
  lowered.returns_ref = signature.returns_ref;
  lowered.returns_const_ref = signature.returns_const_ref;
  lowered.is_static_method = true;
  for (std::size_t i = 0; i < signature.params.size(); ++i) {
    InternedString param_name = i < signature.param_names.size()
                                    ? signature.param_names[i]
                                    : InternedString{};
    if (!param_name.valid()) {
      param_name = interner_.intern("$p" + std::to_string(i));
    }
    const hir::ParamMode mode = i < signature.param_modes.size()
                                    ? signature.param_modes[i]
                                    : hir::ParamMode::Value;
    const bool by_ref = mode == hir::ParamMode::Ref ||
                        mode == hir::ParamMode::ConstRef ||
                        mode == hir::ParamMode::MoveRef;
    const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
    lowered.locals.push_back(
        {param_name, by_ref ? types_.pointer_to(signature.params[i])
                            : signature.params[i],
         true, mode == hir::ParamMode::ConstRef, signature.declaration->span, by_ref,
         mode});
    lowered.params.push_back(local);
  }
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
  static_method_ids_.emplace(key, id);
  static_method_private_.emplace(key, false);
  bodies_.push_back({id, nullptr, signature.declaration->body, interface_type,
                     LocalId{}, false, interface_unit, std::move(bindings), {}, true, {}});
  current_unit_ = saved_unit;
  type_bindings_ = saved_bindings;
  return id;
}

void HirBuilder::synthesize_static_interface_defaults(
    TypeId instance, const std::vector<TypeId>& interfaces) {
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  std::vector<TypeId> ordered = interfaces;
  std::stable_sort(ordered.begin(), ordered.end(), [&](TypeId left, TypeId right) {
    std::vector<TypeId> supers;
    collect_supers(left, supers);
    return std::find(supers.begin(), supers.end(), right) != supers.end();
  });
  for (TypeId interface_type : ordered) {
    const std::vector<InterfaceSig>* signatures = interface_signatures(interface_type);
    if (signatures == nullptr) continue;
    std::uint32_t interface_unit = current_unit_;
    if (const auto found = interface_instance_decls_.find(interface_type.value());
        found != interface_instance_decls_.end()) {
      interface_unit = found->second.second;
    } else if (const auto found = interface_decls_.find(
                   type_name(interface_type));
               found != interface_decls_.end()) {
      interface_unit = found->second.second;
    }
    std::vector<std::pair<InternedString, TypeId>> bindings;
    if (const auto found = interface_instance_bindings_.find(interface_type.value());
        found != interface_instance_bindings_.end()) {
      bindings = found->second;
    }
    for (const InterfaceSig& signature : *signatures) {
      if (!signature.is_static || signature.is_operator) continue;
      if (!signature.type_params.empty()) continue;
      const std::uint64_t key = method_key(instance, signature.name);
      if (static_method_ids_.contains(key)) {
        const auto existing = synthesized_static_defaults_.find(key);
        if (existing != synthesized_static_defaults_.end() &&
            existing->second.first != interface_type &&
            existing->second.second != signature.declaration) {
          std::vector<TypeId> existing_supers;
          collect_supers(existing->second.first, existing_supers);
          const bool existing_derived =
              std::find(existing_supers.begin(), existing_supers.end(),
                        interface_type) != existing_supers.end();
          if (!existing_derived) {
            error(signature.declaration != nullptr ? signature.declaration->span
                                                   : Span{},
                  DiagId::SemaDuplicateName,
                  "ambiguous static interface default '" +
                      std::string(interner_.view(signature.name)) + "' for '" +
                      type_name(instance) + "' from '" + type_name(interface_type) +
                      "' and '" + type_name(existing->second.first) +
                      "'; provide a matching static member");
          }
        }
        continue;
      }
      if (signature.declaration == nullptr || signature.declaration->body == nullptr) {
        continue;
      }
      const auto required_type = [&](TypeId type) {
        return type == types_.self_type() ? instance : type;
      };
      current_unit_ = interface_unit;
      hir::HirFunction synthesized;
      synthesized.name = interner_.intern(
          type_name(instance) + "." + std::string(interner_.view(signature.name)));
      synthesized.return_type = required_type(signature.return_type);
      synthesized.is_static_method = true;
      synthesized.returns_ref = signature.returns_ref;
      synthesized.returns_const_ref = signature.returns_const_ref;
      for (std::size_t i = 0; i < signature.params.size(); ++i) {
        InternedString param_name = i < signature.param_names.size()
                                        ? signature.param_names[i]
                                        : InternedString{};
        if (!param_name.valid()) {
          param_name = interner_.intern("$p" + std::to_string(i));
        }
        const hir::ParamMode mode = i < signature.param_modes.size()
                                        ? signature.param_modes[i]
                                        : hir::ParamMode::Value;
        const bool by_ref = mode == hir::ParamMode::Ref ||
                            mode == hir::ParamMode::ConstRef ||
                            mode == hir::ParamMode::MoveRef;
        const LocalId local{static_cast<std::uint32_t>(synthesized.locals.size())};
        synthesized.locals.push_back(
            {param_name, by_ref ? types_.pointer_to(required_type(signature.params[i]))
                                : required_type(signature.params[i]),
             true, mode == hir::ParamMode::ConstRef, signature.declaration->span, by_ref,
             mode});
        synthesized.params.push_back(local);
      }
      const FuncId id = unit_.add_function(std::move(apply_returns_ref(synthesized)));
      static_method_ids_.emplace(key, id);
      static_method_private_.emplace(key, false);
      synthesized_static_defaults_[key] = {interface_type, signature.declaration};
      bodies_.push_back({id, nullptr, signature.declaration->body, instance,
                         LocalId{}, false, interface_unit, bindings, {}, true, {}});
      current_unit_ = saved_unit;
    }
  }
  current_unit_ = saved_unit;
  type_bindings_ = saved_bindings;
}

void HirBuilder::synthesize_interface_defaults(
    TypeId instance, const std::vector<TypeId>& interfaces) {
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  for (TypeId interface_type : interfaces) {
    const std::vector<InterfaceSig>* signatures = interface_signatures(interface_type);
    if (signatures == nullptr) continue;
    std::uint32_t interface_unit = current_unit_;
    if (const auto found = interface_instance_decls_.find(interface_type.value());
        found != interface_instance_decls_.end()) {
      interface_unit = found->second.second;
    }
    std::vector<std::pair<InternedString, TypeId>> bindings;
    if (const auto found = interface_instance_bindings_.find(interface_type.value());
        found != interface_instance_bindings_.end()) {
      bindings = found->second;
    }
    for (const InterfaceSig& signature : *signatures) {
      const bool has_default =
          signature.declaration != nullptr && signature.declaration->body != nullptr;
      const auto required_type = [&](TypeId type) {
        return type == types_.self_type() ? instance : type;
      };
      // Builds the parameters after `this` (or the full list for static members).
      const auto build_parameters = [&](hir::HirFunction& function) {
        for (std::size_t i = 0; i < signature.params.size(); ++i) {
          InternedString param_name =
              i < signature.param_names.size() ? signature.param_names[i]
                                               : InternedString{};
          if (!param_name.valid()) {
            param_name = interner_.intern("$p" + std::to_string(i));
          }
          const TypeId param_type = required_type(signature.params[i]);
          const hir::ParamMode mode = i < signature.param_modes.size()
                                          ? signature.param_modes[i]
                                          : hir::ParamMode::Value;
          const bool by_ref = mode == hir::ParamMode::Ref ||
                              mode == hir::ParamMode::ConstRef ||
                              mode == hir::ParamMode::MoveRef;
          const LocalId local{static_cast<std::uint32_t>(function.locals.size())};
          function.locals.push_back(
              {param_name, by_ref ? types_.pointer_to(param_type) : param_type, true,
               mode == hir::ParamMode::ConstRef, signature.declaration->span, by_ref,
               mode});
          function.params.push_back(local);
        }
      };
      const auto missing = [&](std::string_view what) {
        error(signature.declaration != nullptr ? signature.declaration->span : Span{},
              DiagId::SemaTypeMismatch,
              "type '" + type_name(instance) + "' does not implement interface " +
                  std::string(what) + " '" +
                  std::string(interner_.view(signature.is_operator
                                                 ? signature.operator_symbol
                                                 : signature.name)) +
                  "'");
      };

      if (signature.is_operator) {
        const std::uint64_t key =
            method_key(instance, signature.operator_symbol);
        const bool implicit_receiver =
            interner_.view(signature.operator_symbol) == "[]" &&
            !signature.params.empty() &&
            (signature.params[0] == types_.self_type() ||
             signature.params[0] == instance);
        const std::size_t receiver_offset = implicit_receiver ? 1 : 0;
        bool already = false;
        for (FuncId candidate : operator_ids_[key]) {
          const hir::HirFunction& function = unit_.function(candidate);
          if (function.params.size() != signature.params.size()) continue;
          bool same = function.is_const_method == signature.is_const;
          for (std::size_t i = receiver_offset; same && i < signature.params.size(); ++i) {
            same = function.locals[function.params[i].value()].type ==
                   required_type(signature.params[i]);
          }
          if (same) {
            already = true;
            break;
          }
        }
        if (already) continue;
        if (!has_default) {
          missing("operator");
          continue;
        }
        current_unit_ = interface_unit;
        hir::HirFunction synthesized;
        const std::uint32_t ordinal = operator_counts_[key]++;
        synthesized.name = interner_.intern(
            type_name(instance) + ".__sop_default_" +
            operator_tag(interner_.view(signature.operator_symbol)) + "_" +
            std::to_string(ordinal));
        synthesized.return_type = required_type(signature.return_type);
        synthesized.is_static_method = true;
        synthesized.is_const_method = signature.is_const;
        synthesized.is_operator = true;
        synthesized.operator_symbol = signature.operator_symbol;
        synthesized.returns_ref = signature.returns_ref;
        synthesized.returns_const_ref = signature.returns_const_ref;
        build_parameters(synthesized);
        const FuncId id = unit_.add_function(std::move(apply_returns_ref(synthesized)));
        operator_ids_[key].push_back(id);
        operator_types_.insert(instance.value());
        bodies_.push_back({id, nullptr, signature.declaration->body, instance,
                           LocalId{}, signature.is_const, interface_unit,
                           bindings, {}, true, {}});
        current_unit_ = saved_unit;
        continue;
      }

      if (signature.is_static) {
        if (!signature.type_params.empty()) continue;
        const std::uint64_t key = method_key(instance, signature.name);
        if (static_method_ids_.contains(key)) {
          const auto existing = synthesized_static_defaults_.find(key);
          if (existing != synthesized_static_defaults_.end() &&
              existing->second.first != interface_type &&
              existing->second.second != signature.declaration) {
            error(signature.declaration != nullptr ? signature.declaration->span : Span{},
                  DiagId::SemaDuplicateName,
                  "ambiguous static interface default '" +
                      std::string(interner_.view(signature.name)) + "' for '" +
                      type_name(instance) + "' from '" + type_name(interface_type) +
                      "' and '" + type_name(existing->second.first) +
                      "'; provide a matching static member");
          }
          continue;
        }
        if (!has_default) {
          missing("method");
          continue;
        }
        current_unit_ = interface_unit;
        hir::HirFunction synthesized;
        synthesized.name = interner_.intern(
            type_name(instance) + "." + std::string(interner_.view(signature.name)));
        synthesized.return_type = required_type(signature.return_type);
        synthesized.is_static_method = true;
        synthesized.returns_ref = signature.returns_ref;
        synthesized.returns_const_ref = signature.returns_const_ref;
        build_parameters(synthesized);
        const FuncId id = unit_.add_function(std::move(apply_returns_ref(synthesized)));
        static_method_ids_.emplace(key, id);
        synthesized_static_defaults_[key] = {interface_type, signature.declaration};
        static_method_private_.emplace(key, false);
        bodies_.push_back({id, nullptr, signature.declaration->body, instance,
                           LocalId{}, false, interface_unit, bindings, {}, true, {}});
        current_unit_ = saved_unit;
        continue;
      }

      const std::uint64_t key = method_key(instance, signature.name);
      if (method_ids_.contains(key) && !is_extension_method(key)) continue;
      if (!has_default) {
        missing("method");
        continue;
      }
      current_unit_ = interface_unit;
      hir::HirFunction synthesized;
      synthesized.name = interner_.intern(
          type_name(instance) + "." + std::string(interner_.view(signature.name)));
      synthesized.return_type = required_type(signature.return_type);
      synthesized.is_const_method = signature.is_const;
      synthesized.returns_ref = signature.returns_ref;
      synthesized.returns_const_ref = signature.returns_const_ref;
      const LocalId this_local{0};
      const TypeId this_base =
          signature.is_const ? types_.const_type(instance) : instance;
      const TypeId this_type =
          types_.is_class(instance) ? this_base : types_.pointer_to(this_base);
      synthesized.locals.push_back({interner_.intern("this"), this_type, true, false,
                                    signature.declaration->span, false});
      synthesized.params.push_back(this_local);
      build_parameters(synthesized);
      const FuncId id = unit_.add_function(std::move(apply_returns_ref(synthesized)));
      method_ids_.emplace(key, id);
      method_private_.emplace(key, false);
      bodies_.push_back({id, nullptr, signature.declaration->body, instance,
                         this_local, signature.is_const, interface_unit,
                         bindings, {}, false, {}});
      current_unit_ = saved_unit;
    }
  }
  type_bindings_ = saved_bindings;
  current_unit_ = saved_unit;
}

TypeId HirBuilder::instantiate_generic_class(
    const GenericDecl& generic, const std::vector<TypeId>& arguments,
    const std::vector<std::int64_t>& value_arguments, Span span) {
  const ast::StructDecl* declaration = generic.declaration;
  std::size_t type_param_count = 0;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    if (i >= declaration->value_params.size() || !declaration->value_params[i]) {
      ++type_param_count;
    }
  }
  if (arguments.size() != type_param_count ||
      value_arguments.size() + type_param_count != declaration->type_params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "generic type expects " + std::to_string(declaration->type_params.size()) +
              " argument(s)");
    return types_.error_type();
  }
  std::string instance_key = "g" + std::to_string(generic.unit) + "$" +
                             std::string(interner_.view(declaration->name)) + "<";
  for (TypeId argument : arguments) {
    instance_key += std::to_string(argument.value()) + ",";
  }
  for (std::int64_t value : value_arguments) {
    instance_key += "v" + std::to_string(value) + ",";
  }
  instance_key += ">";
  if (const auto cached = generic_instances_.find(instance_key);
      cached != generic_instances_.end()) {
    return cached->second;
  }
  if (!generic_in_progress_.insert(instance_key).second) {
    error(span, DiagId::SemaUnsupported,
          "recursive generic instantiation by value is not allowed");
    return types_.error_type();
  }

  InstantiationDepthGuard depth_guard(generic_depth_);
  if (generic_depth_ > 256) {
    error(span, DiagId::SemaUnsupported,
          "generic instantiation does not terminate (more than 256 nested instances)");
    return types_.error_type();
  }
  std::string display = std::string(interner_.view(declaration->name)) + "<";
  {
    std::size_t type_index = 0;
    std::size_t value_index = 0;
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      if (i != 0) display += ", ";
      const bool is_value =
          i < declaration->value_params.size() && declaration->value_params[i];
      if (is_value) {
        display += std::to_string(value_arguments[value_index++]);
      } else {
        display += type_name(arguments[type_index++]);
      }
    }
  }
  display += ">";

  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  std::vector<std::pair<InternedString, TypeId>> bindings;
  std::vector<InternedString> type_param_names;
  std::vector<ast::ConstraintExpr*> type_constraints;
  {
    std::size_t type_index = 0;
    std::size_t value_index = 0;
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      const bool is_value =
          i < declaration->value_params.size() && declaration->value_params[i];
      if (is_value) {
        value_bindings_[declaration->type_params[i]] =
            value_arguments[value_index++];
        continue;
      }
      type_bindings_[declaration->type_params[i]] = arguments[type_index];
      bindings.emplace_back(declaration->type_params[i], arguments[type_index]);
      type_param_names.push_back(declaration->type_params[i]);
      type_constraints.push_back(i < declaration->type_constraints.size()
                                     ? declaration->type_constraints[i]
                                     : nullptr);
      ++type_index;
    }
  }
  check_type_constraints(type_param_names, type_constraints, arguments, span);
  // Register an incomplete instance before lowering fields so a pointer, class handle, or
  // dynamic array element can refer to the instance being defined.
  const TypeId instance =
      types_.declare_aggregate_type(instance_key, display, declaration->is_class);
  generic_instances_[instance_key] = instance;
  generic_instance_args_[instance.value()] = {
      std::string(interner_.view(declaration->name)), arguments};
  generic_instance_decls_[instance.value()] = declaration;
  std::vector<StructFieldSpec> fields;
  for (const ast::FieldDecl& field : declaration->fields) {
    if (!field.name.valid()) continue;
    TypeId field_type = field.type != nullptr ? lower_type(*field.type)
                                              : types_.error_type();
    if (types_.is_void(field_type)) {
      error(field.span, DiagId::SemaVoidValue, "struct field cannot have type 'void'");
      field_type = types_.error_type();
    }
    if (!storage_type_complete(field_type)) {
      error(field.span, DiagId::SemaTypeMismatch,
            "field '" + std::string(interner_.view(field.name)) +
                "' has incomplete type '" +
                std::string(types_.name(types_.unqualified(field_type))) + "'");
      field_type = types_.error_type();
    }
    fields.push_back({std::string(interner_.view(field.name)), field_type,
                      field.is_private, false, field.is_const});
  }
  if (declaration->is_class) {
    types_.complete_class(instance, fields);
  } else {
    validate_layout(fields, declaration->layout, declaration->span);
    validate_packed_fields(fields, declaration->layout.packed, /*is_union=*/false,
                           declaration->span);
    types_.complete_struct(instance, fields, declaration->layout.packed,
                           declaration->layout.align, declaration->is_nocopy,
                           declaration->is_nomove);
  }
  if (!types_.layout_valid(instance)) {
    error(declaration->span, DiagId::SemaTypeMismatch,
          "generic class or struct layout exceeds the supported offset or size representation");
  }
  for (const ast::FuncDecl* method : declaration->methods) {
    const bool is_static = method->is_static_method;
    if (method->is_move_method &&
        (is_static || method->is_const_method || method->returns_ref ||
         types_.is_class(instance))) {
      error(method->span, DiagId::SemaUnsupported,
            "a move receiver is only allowed on a non-static, non-const struct or "
            "variant method");
      continue;
    }
    if (!method->type_params.empty()) {
      if (is_static) {
        const std::uint64_t key = method_key(instance, method->name);
        if (generic_methods_.contains(key)) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate generic static method '" +
                    std::string(interner_.view(method->name)) + "'");
          continue;
        }
        generic_methods_.emplace(
            key, GenericMethodDecl{method, generic.unit, instance, false, bindings});
        continue;
      }
      error(method->span, DiagId::SemaUnsupported,
            "methods of a generic type cannot declare their own type parameters yet");
      continue;
    }
    if (is_static && method->is_operator) {
      const std::uint32_t saved_unit = current_unit_;
      current_unit_ = generic.unit;
      lower_static_operator(method, instance, generic.unit, bindings);
      current_unit_ = saved_unit;
      continue;
    }
    if (is_static && (method->is_constructor || method->is_destructor)) {
      error(method->span, DiagId::SemaUnsupported,
            "constructors and destructors cannot be static");
      continue;
    }
    std::string method_display;
    if (method->is_constructor) {
      method_display = display + ".__ctor";
    } else if (method->is_destructor) {
      method_display = display + ".__dtor";
    } else {
      method_display = display + "." + std::string(interner_.view(method->name));
    }
    hir::HirFunction lowered;
    lowered.name = interner_.intern(method_display);
    lowered.is_noexcept = method->is_noexcept;
    lowered.is_unsafe = method->is_unsafe;
    lowered.is_const_method = method->is_const_method;
    lowered.is_move_method = method->is_move_method;
    lowered.is_static_method = is_static;
    if (method->is_constructor || method->is_destructor) {
      lowered.return_type = types_.void_type();
    } else {
      lowered.return_type = method->return_type != nullptr
                                ? lower_type(*method->return_type)
                                : types_.error_type();
      lowered.returns_ref = method->returns_ref;
        lowered.returns_const_ref = method->returns_const_ref;
      check_ref_return_type(lowered, method->span);
    }
    const LocalId this_local = is_static ? LocalId{} : LocalId{0};
    const TypeId this_base =
        method->is_const_method ? types_.const_type(instance) : instance;
    const TypeId this_type =
        declaration->is_class ? this_base : types_.pointer_to(this_base);
    if (!is_static) {
      lowered.locals.push_back(
          {interner_.intern("this"), this_type, true, false, method->span, false});
      lowered.params.push_back(this_local);
    }
    for (const ast::Param& param : method->params) {
      TypeId type = param.type != nullptr ? lower_type(*param.type) : types_.error_type();
      if (!param.name.valid()) continue;
      const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
      const bool by_ref = param.mode == ast::ParamMode::Ref ||
                          param.mode == ast::ParamMode::ConstRef ||
                          param.mode == ast::ParamMode::MoveRef;
      const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
      const hir::ParamMode stored_mode =
          by_ref || param.mode == ast::ParamMode::Move ? param_mode(param.mode)
                                                       : hir::ParamMode::Value;
      lowered.locals.push_back({param.name, local_type, true,
                                param_is_const(param.mode), param.span, by_ref,
                                stored_mode});
      lowered.params.push_back(local);
    }
    const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
    if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
    if (method->is_constructor) {
      ctor_lists_[instance.value()].push_back(id);
      constructor_functions_.insert(id.value());
      ctor_private_by_id_[id.value()] = method->is_private;
      ctor_ids_.emplace(instance.value(), id);
      ctor_private_.emplace(instance.value(), method->is_private);
      if (method->is_copy_constructor) {
        copy_ctor_ids_.emplace(instance.value(), id);
      } else if (method->is_move_constructor) {
        move_ctor_ids_.emplace(instance.value(), id);
      }
    } else if (method->is_destructor) {
      dtor_ids_.emplace(instance.value(), id);
    } else if (method->is_copy_assignment) {
      copy_assign_ids_.emplace(instance.value(), id);
    } else if (method->is_move_assignment) {
      move_assign_ids_.emplace(instance.value(), id);
    } else {
      const std::uint64_t key = method_key(instance, method->name);
      if (is_static) {
        if (method_ids_.contains(key) || static_method_ids_.contains(key)) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate method '" + method_display + "'");
          continue;
        }
        static_method_ids_.emplace(key, id);
        static_method_private_.emplace(key, method->is_private);
      } else if (static_method_ids_.contains(key)) {
        error(method->span, DiagId::SemaDuplicateName,
              "duplicate method '" + method_display + "'");
        continue;
      } else if (method->is_operator) {
        const std::uint64_t operator_key =
            method_key(instance, method->operator_symbol);
        operator_ids_[operator_key].push_back(id);
        operator_types_.insert(instance.value());
      } else {
        method_ids_.emplace(key, id);
        method_private_.emplace(key, method->is_private);
      }
    }
    bodies_.push_back({id, method, nullptr, instance, this_local,
                       method->is_const_method, generic.unit, bindings, {}, is_static, {}});
  }
  if (!ctor_lists_.contains(instance.value())) {
    bool has_default = false;
    bool missing_const = false;
    for (const ast::FieldDecl& field : declaration->fields) {
      if (!field.name.valid()) continue;
      if (field.default_init != nullptr) {
        has_default = true;
      } else if (field.is_const) {
        missing_const = true;
      }
    }
    if (!missing_const && (declaration->is_class || has_default)) {
      (void)ensure_default_constructor(instance, declaration->span);
    }
  }
  if (!declaration->interfaces.empty()) {
    const std::uint32_t saved_unit = current_unit_;
    current_unit_ = generic.unit;
    std::unordered_set<std::uint32_t> seen;
    std::vector<TypeId> conformed;
    for (const ast::TypeExpr* interface_expr : declaration->interfaces) {
      if (interface_expr == nullptr) continue;
      const TypeId interface_type = lower_type(*interface_expr);
      if (types_.is_error(interface_type)) continue;
      if (!types_.is_interface(interface_type)) {
        error(interface_expr->span, DiagId::SemaTypeMismatch,
              "'" + type_name(interface_type) + "' is not an interface");
        continue;
      }
      if (!seen.insert(interface_type.value()).second) {
        error(interface_expr->span, DiagId::SemaDuplicateName,
              "duplicate conformance to '" + type_name(interface_type) + "'");
        continue;
      }
      conformed.push_back(interface_type);
      std::vector<TypeId> inherited;
      collect_supers(interface_type, inherited);
      for (TypeId super : inherited) {
        if (std::find(conformed.begin(), conformed.end(), super) == conformed.end()) {
          conformed.push_back(super);
        }
      }
    }
    current_unit_ = saved_unit;
    synthesize_interface_defaults(instance, conformed);
    class_interfaces_[instance.value()] = conformed;
    for (TypeId interface_type : conformed) {
      if (interface_type == types_.error_interface_type() ||
          interface_type == types_.exception_interface_type()) {
        continue;
      }
      append_conformance(instance, interface_type);
    }
  }
  declare_builtin_extension_methods(interner_.view(declaration->name), arguments,
                                    instance);
  generic_in_progress_.erase(instance_key);
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  return instance;
}

TypeId HirBuilder::instantiate_generic_variant(
    const GenericVariantDecl& generic, const std::vector<TypeId>& arguments, Span span) {
  const ast::VariantDecl* declaration = generic.declaration;
  if (arguments.size() != declaration->type_params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "generic variant expects " + std::to_string(declaration->type_params.size()) +
              " argument(s)");
    return types_.error_type();
  }
  std::string instance_key = "gv" + std::to_string(generic.unit) + "$" +
                             std::string(interner_.view(declaration->name)) + "<";
  for (TypeId argument : arguments) {
    instance_key += std::to_string(argument.value()) + ",";
  }
  instance_key += ">";
  if (const auto cached = generic_instances_.find(instance_key);
      cached != generic_instances_.end()) {
    return cached->second;
  }
  if (!generic_in_progress_.insert(instance_key).second) {
    error(span, DiagId::SemaUnsupported,
          "recursive generic instantiation by value is not allowed");
    return types_.error_type();
  }

  InstantiationDepthGuard depth_guard(generic_depth_);
  if (generic_depth_ > 256) {
    error(span, DiagId::SemaUnsupported,
          "generic instantiation does not terminate (more than 256 nested instances)");
    return types_.error_type();
  }
  std::string display = std::string(interner_.view(declaration->name)) + "<";
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    if (i != 0) display += ", ";
    display += type_name(arguments[i]);
  }
  display += ">";
  const auto saved_bindings = type_bindings_;
  std::vector<InternedString> param_names;
  std::vector<ast::ConstraintExpr*> constraints;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    type_bindings_[declaration->type_params[i]] = arguments[i];
    param_names.push_back(declaration->type_params[i]);
    constraints.push_back(i < declaration->type_constraints.size()
                              ? declaration->type_constraints[i]
                              : nullptr);
  }
  check_type_constraints(param_names, constraints, arguments, span);
  // Register an empty instance first so a payload can point at the variant being defined
  // (`Node Tree<T>*`).
  const TypeId instance = types_.declare_variant(instance_key, display);
  generic_instances_[instance_key] = instance;
  generic_instance_args_[instance.value()] = {
      std::string(interner_.view(declaration->name)), arguments};
  std::vector<VariantAlt> alternatives;
  std::unordered_map<std::string, bool> seen;
  for (const ast::VariantAltDecl& alt : declaration->alternatives) {
    const std::string alt_name(interner_.view(alt.name));
    if (!seen.emplace(alt_name, true).second) {
      error(alt.span, DiagId::SemaDuplicateName,
            "duplicate alternative '" + alt_name + "' in '" +
                std::string(interner_.view(declaration->name)) + "'");
      continue;
    }
    VariantAlt lowered;
    lowered.name = alt_name;
    for (const ast::TypeExpr* payload : alt.payload) {
      TypeId type = payload != nullptr ? lower_type(*payload) : types_.error_type();
      if (types_.is_void(type)) {
        error(alt.span, DiagId::SemaVoidValue, "variant payload cannot have type 'void'");
        type = types_.error_type();
      }
      lowered.payload.push_back(type);
    }
    alternatives.push_back(std::move(lowered));
  }
  if (alternatives.size() < 2) {
    error(declaration->span, DiagId::SemaTypeMismatch,
          "a variant needs at least two alternatives");
  }
  types_.complete_variant(instance, alternatives);
  if (!types_.layout_valid(instance)) {
    error(span, DiagId::SemaTypeMismatch,
          "variant payload layout exceeds the supported offset or size representation");
  }
  generic_in_progress_.erase(instance_key);
  type_bindings_ = saved_bindings;
  return instance;
}

TypeId HirBuilder::lower_type(const ast::TypeExpr& type) {
  TypeId base = lower_type_impl(type);
  if (type.is_const && !types_.is_error(base)) base = types_.const_type(base);
  if (!type.is_weak) return base;
  if (types_.is_error(base)) return base;
  if (!types_.is_class(base)) {
    error(type.span, DiagId::SemaTypeMismatch, "'weak' requires a class type");
    return types_.error_type();
  }
  return types_.weak_to(base);
}

TypeId HirBuilder::lower_type_impl(const ast::TypeExpr& type) {
  switch (type.kind) {
    case ast::NodeKind::NamedType: {
      const auto& named = static_cast<const ast::NamedType&>(type);
      const std::string_view name = interner_.view(named.name);
      if (const auto binding = type_bindings_.find(named.name);
          binding != type_bindings_.end()) {
        return binding->second;
      }
      if (name.find('.') != std::string_view::npos) {
        // Qualified type `a.b.T` (S15.3.R03): the dotted prefix names a loaded unit.
        const std::size_t dot = name.rfind('.');
        const std::string unit_name(name.substr(0, dot));
        const std::string type_name(name.substr(dot + 1));
        const auto unit = unit_by_name_.find(unit_name);
        if (unit == unit_by_name_.end()) {
          error(type.span, DiagId::SemaUnknownName,
                "unknown unit '" + unit_name + "'");
          return types_.error_type();
        }
        if (programs_[unit->second]->unit_visibility == ast::Visibility::Private) {
          error(type.span, DiagId::SemaUnknownName,
                "private unit '" + unit_name + "' is not accessible");
          return types_.error_type();
        }
        if (!unit_imported(unit->second)) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + unit_name + "' is not imported; add 'use " + unit_name + ";'");
          return types_.error_type();
        }
        const auto found = type_symbols_.find(interner_.intern(type_name));
        if (found != type_symbols_.end()) {
          for (const TypeSymbol& symbol : found->second) {
            if (symbol.unit != unit->second) continue;
            if (symbol.visibility == ast::Visibility::Private) continue;
            return symbol.type;
          }
        }
        if (const auto alias = aliases_.find(type_name); alias != aliases_.end()) {
          for (const AliasSymbol& symbol : alias->second) {
            if (symbol.unit != unit->second) continue;
            if (symbol.visibility == ast::Visibility::Private) continue;
            return expand_alias(symbol, {}, {}, type.span);
          }
        }
        error(type.span, DiagId::SemaUnknownName,
              "unit '" + unit_name + "' has no type '" + type_name + "'");
        return types_.error_type();
      }
      TypeId base = types_.error_type();
      if (name == "Self") {
        if (!allow_self_in_types_) {
          error(type.span, DiagId::SemaUnsupported,
                "'Self' is only valid inside an interface");
          return types_.error_type();
        }
        base = types_.self_type();
      } else if (const auto builtin = named_builtin_type(name)) {
        base = *builtin;
      } else if (aliases_.contains(std::string(name))) {
        const auto alias = find_alias(name, type.span);
        if (!alias.has_value()) {
          // find_alias already reports ambiguity. If no alias is visible at all, produce a
          // user-facing diagnostic instead of letting an error type reach MIR (which would
          // surface as an internal verifier error).
          bool any_visible = false;
          std::string owner;
          for (const AliasSymbol& symbol : aliases_[std::string(name)]) {
            if (can_see(symbol.unit, symbol.visibility)) {
              any_visible = true;
              break;
            }
            if (owner.empty()) owner = programs_[symbol.unit]->unit_name;
          }
          if (!any_visible) {
            error(type.span, DiagId::SemaUnknownType,
                  "type alias '" + std::string(name) + "' is not visible; add 'use " +
                      owner + ";'");
          }
          return types_.error_type();
        }
        base = expand_alias(*alias, {}, {}, type.span);
        if (types_.is_error(base)) return base;
      } else if (const auto user = find_type(name, type.span)) {
        base = *user;
      } else {
        return types_.error_type();
      }
      if (!type.is_dynamic) return base;
      if (!types_.is_interface(base)) {
        error(type.span, DiagId::SemaTypeMismatch,
              "'dynamic' applies only to interface types");
        return types_.error_type();
      }
      return types_.dynamic_interface_type(base);
    }
    case ast::NodeKind::GenericType: {
      const auto& generic = static_cast<const ast::GenericType&>(type);
      std::string_view name = interner_.view(generic.name);
      // Unit-qualified generic instance (`a.b.G<int>`); the unit must be imported.
      std::optional<std::uint32_t> qualified_unit;
      std::string qualified_unit_name;
      if (name.find('.') != std::string_view::npos) {
        const std::size_t dot = name.rfind('.');
        qualified_unit_name = std::string(name.substr(0, dot));
        const std::string plain(name.substr(dot + 1));
        const auto unit = unit_by_name_.find(qualified_unit_name);
        if (unit == unit_by_name_.end()) {
          error(type.span, DiagId::SemaUnknownName,
                "unknown unit '" + qualified_unit_name + "'");
          return types_.error_type();
        }
        if (programs_[unit->second]->unit_visibility == ast::Visibility::Private) {
          error(type.span, DiagId::SemaUnknownName,
                "private unit '" + qualified_unit_name + "' is not accessible");
          return types_.error_type();
        }
        if (!unit_imported(unit->second)) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' is not imported; add 'use " +
                    qualified_unit_name + ";'");
          return types_.error_type();
        }
        qualified_unit = unit->second;
        name = interner_.view(interner_.intern(plain));
      }
      std::vector<TypeId> arguments;
      for (const ast::TypeExpr* argument : generic.args) {
        if (argument == nullptr) continue;  // a value-argument position (`Buf<3>`)
        TypeId lowered_arg = lower_type(*argument);
        if (types_.is_void(lowered_arg)) {
          error(type.span, DiagId::SemaVoidValue,
                "generic argument cannot be 'void'");
          lowered_arg = types_.error_type();
        }
        arguments.push_back(lowered_arg);
      }
      std::vector<VariantAlt> alternatives;
      std::string key;
      std::string display;
      if (!qualified_unit.has_value() &&
          generic_variant_decls_.contains(std::string(name))) {
        return instantiate_generic_variant(
            generic_variant_decls_.at(std::string(name)), arguments, type.span);
      }
      if (!qualified_unit.has_value() && name == "Option" && arguments.size() == 1) {
        alternatives.push_back({"Some", {arguments[0]}, {}});
        alternatives.push_back({"None", {}, {}});
        key = "Option<" + std::to_string(arguments[0].value()) + ">";
        display = "Option<" + type_name(arguments[0]) + ">";
      } else if (!qualified_unit.has_value() && name == "Result" && arguments.size() == 2) {
        alternatives.push_back({"Ok", {arguments[0]}, {}});
        alternatives.push_back({"Err", {arguments[1]}, {}});
        key = "Result<" + std::to_string(arguments[0].value()) + "," +
              std::to_string(arguments[1].value()) + ">";
        display = "Result<" + type_name(arguments[0]) + ", " +
                  type_name(arguments[1]) + ">";
      } else if (!qualified_unit.has_value() && name == "Weak" && arguments.size() == 1) {
        if (!types_.is_class(arguments[0])) {
          error(type.span, DiagId::SemaTypeMismatch,
                "Weak<T> requires a class type argument");
          return types_.error_type();
        }
        return types_.weak_to(arguments[0]);
      } else if (aliases_.contains(std::string(name))) {
        const auto alias = find_alias(name, type.span);
        if (!alias.has_value()) return types_.error_type();
        if (qualified_unit.has_value() && alias->unit != *qualified_unit) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
          return types_.error_type();
        }
        const ast::TypeAliasDecl* declaration = alias->declaration;
        std::vector<TypeId> type_arguments;
        std::vector<std::int64_t> value_arguments;
        for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
          const bool is_value =
              i < declaration->value_params.size() && declaration->value_params[i];
          if (is_value) {
            std::int64_t value = 0;
            if (i < generic.value_args.size() && generic.value_args[i] != nullptr) {
              const auto constant = eval_manifest(*generic.value_args[i]);
              if (!constant.has_value() ||
                  constant->kind != ManifestConstant::Kind::Integer) {
                error(type.span, DiagId::SemaTypeMismatch,
                      "generic value argument must be an integer constant");
              } else {
                value = constant->integer;
              }
            } else {
              error(type.span, DiagId::SemaArgumentCount,
                    "type alias '" + std::string(name) +
                        "' expects a value argument for '" +
                        std::string(interner_.view(declaration->type_params[i])) + "'");
            }
            value_arguments.push_back(value);
          } else {
            if (i < generic.args.size() && generic.args[i] != nullptr) {
              type_arguments.push_back(lower_type(*generic.args[i]));
            } else {
              error(type.span, DiagId::SemaArgumentCount,
                    "type alias '" + std::string(name) + "' expects a type argument for '" +
                        std::string(interner_.view(declaration->type_params[i])) + "'");
              type_arguments.push_back(types_.error_type());
            }
          }
        }
        if (generic.args.size() != declaration->type_params.size() ||
            generic.value_args.size() != declaration->type_params.size()) {
          error(type.span, DiagId::SemaArgumentCount,
                "type alias '" + std::string(name) + "' expects " +
                    std::to_string(declaration->type_params.size()) +
                    " argument(s), got " +
                    std::to_string(std::max(generic.args.size(),
                                            generic.value_args.size())));
        }
        const TypeId base =
            expand_alias(*alias, type_arguments, value_arguments, type.span);
        if (!type.is_dynamic) return base;
        if (types_.is_error(base)) return base;
        if (!types_.is_interface(base)) {
          error(type.span, DiagId::SemaTypeMismatch,
                "'dynamic' applies only to interface types");
          return types_.error_type();
        }
        return types_.dynamic_interface_type(base);
      } else if (const auto generic_interface =
                     generic_interfaces_.find(std::string(name));
                 generic_interface != generic_interfaces_.end()) {
        if (qualified_unit.has_value() &&
            generic_interface->second.second != *qualified_unit) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
          return types_.error_type();
        }
        {
          const ast::InterfaceDecl* declaration = generic_interface->second.first;
          if (!can_see(generic_interface->second.second,
                       effective_visibility(declaration->visibility))) {
            error(type.span, DiagId::SemaUnknownName,
                  "generic type '" + std::string(name) +
                      "' is not visible; add 'use " +
                      std::string(programs_[generic_interface->second.second]->unit_name) +
                      ";'");
            return types_.error_type();
          }
        }
        const TypeId base = instantiate_interface(generic_interface->second.first,
                                                  generic_interface->second.second,
                                                  arguments, type.span);
        if (!type.is_dynamic) return base;
        if (types_.is_error(base)) return base;
        if (!types_.is_interface(base)) {
          error(type.span, DiagId::SemaTypeMismatch,
                "'dynamic' applies only to interface types");
          return types_.error_type();
        }
        return types_.dynamic_interface_type(base);
      } else if (const auto generic_decl = generic_decls_.find(std::string(name));
                 generic_decl != generic_decls_.end()) {
        if (qualified_unit.has_value() && generic_decl->second.unit != *qualified_unit) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
          return types_.error_type();
        }
        {
          const ast::StructDecl* declaration = generic_decl->second.declaration;
          if (!can_see(generic_decl->second.unit,
                       effective_visibility(declaration->visibility))) {
            error(type.span, DiagId::SemaUnknownName,
                  "generic type '" + std::string(name) +
                      "' is not visible; add 'use " +
                      std::string(programs_[generic_decl->second.unit]->unit_name) + ";'");
            return types_.error_type();
          }
        }
        // Map arguments to the declared kinds (type vs `<N: isize>` value, S10.3.R10).
        const ast::StructDecl* declaration = generic_decl->second.declaration;
        std::vector<TypeId> type_arguments;
        std::vector<std::int64_t> value_arguments;
        for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
          const bool is_value =
              i < declaration->value_params.size() && declaration->value_params[i];
          if (is_value) {
            std::int64_t value = 0;
            if (i < generic.value_args.size() && generic.value_args[i] != nullptr) {
              const auto constant = eval_manifest(*generic.value_args[i]);
              if (!constant.has_value() ||
                  constant->kind != ManifestConstant::Kind::Integer) {
                error(type.span, DiagId::SemaTypeMismatch,
                      "generic value argument must be an integer constant");
              } else {
                value = constant->integer;
              }
            } else {
              error(type.span, DiagId::SemaArgumentCount,
                    "generic type '" + std::string(name) +
                        "' expects a value argument for '" +
                        std::string(interner_.view(declaration->type_params[i])) + "'");
            }
            value_arguments.push_back(value);
          } else {
            if (i < generic.args.size() && generic.args[i] != nullptr) {
              type_arguments.push_back(lower_type(*generic.args[i]));
            } else {
              error(type.span, DiagId::SemaArgumentCount,
                    "generic type '" + std::string(name) +
                        "' expects a type argument for '" +
                        std::string(interner_.view(declaration->type_params[i])) + "'");
              type_arguments.push_back(types_.error_type());
            }
          }
        }
        if (generic.args.size() != declaration->type_params.size() ||
            generic.value_args.size() != declaration->type_params.size()) {
          error(type.span, DiagId::SemaArgumentCount,
                "generic type '" + std::string(name) + "' expects " +
                    std::to_string(declaration->type_params.size()) +
                    " argument(s), got " +
                    std::to_string(std::max(generic.args.size(),
                                            generic.value_args.size())));
        }
        return instantiate_generic_class(generic_decl->second, type_arguments,
                                         value_arguments, type.span);
      } else {
        if (qualified_unit.has_value()) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
        } else {
          error(type.span, DiagId::SemaUnsupported,
                "only Option<T>, Result<T, E>, and generic structs are implemented yet");
        }
        return types_.error_type();
      }
      const TypeId instance =
          types_.variant_type(std::move(key), std::move(display), alternatives);
      if (name == "Option" || name == "Result") {
        declare_builtin_extension_methods(name, arguments, instance);
      }
      return instance;
    }
    case ast::NodeKind::FunctionType: {
      const auto& function = static_cast<const ast::FunctionType&>(type);
      std::vector<TypeId> params;
      for (const ast::TypeExpr* param : function.params) {
        TypeId lowered_param = param != nullptr ? lower_type(*param) : types_.error_type();
        if (types_.is_void(lowered_param)) {
          error(type.span, DiagId::SemaVoidValue,
                "function pointer parameter cannot be 'void'");
          lowered_param = types_.error_type();
        }
        params.push_back(lowered_param);
      }
      const TypeId return_type = function.return_type != nullptr
                                     ? lower_type(*function.return_type)
                                     : types_.error_type();
      if (function.is_delegate) {
        return types_.delegate_type(params, return_type, function.is_unsafe,
                                    function.is_noexcept);
      }
      return types_.function_pointer_type(params, return_type, function.is_unsafe,
                                          function.is_noexcept);
    }
    case ast::NodeKind::PointerType: {
      const auto& pointer = static_cast<const ast::PointerType&>(type);
      const TypeId element = lower_type(*pointer.element);
      if (types_.is_error(element)) return element;
      return types_.pointer_to(element);
    }
    case ast::NodeKind::ArrayType: {
      const auto& array = static_cast<const ast::ArrayType&>(type);
      const TypeId element = lower_type(*array.element);
      if (types_.is_error(element)) return element;
      if (types_.is_void(element)) {
        error(type.span, DiagId::SemaVoidValue, "array element cannot have type 'void'");
        return types_.error_type();
      }
      if (array.length == nullptr) {
        return types_.dynamic_array_of(element);
      }
      std::uint64_t length_value = 0;
      if (array.length->kind == ast::NodeKind::IntLiteral) {
        length_value = static_cast<const ast::IntLiteral&>(*array.length).value;
      } else {
        const auto constant =
            eval_manifest(static_cast<const ast::Expr&>(*array.length));
        if (!constant.has_value() ||
            constant->kind != ManifestConstant::Kind::Integer) {
          error(type.span, DiagId::SemaNotConstant,
                "array length must be an integer constant");
          return types_.error_type();
        }
        length_value = static_cast<std::uint64_t>(constant->integer);
      }
      if (length_value == 0 || length_value > 0xFFFFFFFFu) {
        error(type.span, DiagId::SemaLiteralRange,
              "array length must be a positive constant that fits in 32 bits");
        return types_.error_type();
      }
      const std::uint64_t element_bits = types_.info(element).bits;
      if (element_bits != 0 &&
          element_bits > std::numeric_limits<std::uint64_t>::max() / length_value) {
        error(type.span, DiagId::SemaLiteralRange,
              "array size exceeds the maximum representable type layout");
        return types_.error_type();
      }
      return types_.array_of(element, length_value);
    }
    default:
      error(type.span, DiagId::SemaUnsupported, "this kind of type is not implemented yet");
      return types_.error_type();
  }
}

HirExprId HirBuilder::make_error(Span span) {
  return unit_.add_expr(types_.error_type(), span, hir::HirError{});
}

HirExprId HirBuilder::default_field_value(TypeId type, Span span) {
  if (const auto ctor = default_constructor_for(type, span); ctor.has_value()) {
    return unit_.add_expr(type, span, hir::HirConstruct{*ctor, {}});
  }
  if (types_.valid(type) && types_.kind(type) == TypeKind::Array) {
    // Array elements receive the same default initialization as a struct field.
    const auto& array = types_.info(type);
    std::vector<HirExprId> elements;
    elements.reserve(static_cast<std::size_t>(array.length));
    for (std::uint64_t i = 0; i < array.length; ++i) {
      elements.push_back(default_field_value(array.element, span));
    }
    return unit_.add_expr(type, span, hir::HirArrayLiteral{std::move(elements)});
  }
  return zero_expr(type, span);
}

HirExprId HirBuilder::zero_expr(TypeId type, Span span) {
  if (types_.valid(type) && types_.kind(type) == TypeKind::Struct) {
    if (dtor_ids_.contains(type.value())) {
      // A manually managed struct's fields are the destructor's responsibility; zeroing the
      // whole value avoids field-wise releases running on an uninitialized temporary.
      return unit_.add_expr(type, span, hir::HirZero{});
    }
    const TypeInfo& info = types_.info(type);
    std::vector<HirExprId> fields;
    fields.reserve(info.fields.size());
    for (const StructField& field : info.fields) {
      fields.push_back(zero_expr(field.type, span));
    }
    return unit_.add_expr(type, span, hir::HirStructLiteral{std::move(fields)});
  }
  return unit_.add_expr(type, span, hir::HirZero{});
}

bool HirBuilder::convert_to(HirExprId& value, TypeId expected) {
  if (!value.valid() || !expected.valid()) return true;
  const TypeId actual = unit_.expr(value).type;
  if (actual == expected || types_.is_error(actual) || types_.is_error(expected)) return true;
  // A string literal initializes a `char[N]`: copy the bytes, append NUL, zero the rest.
  if (actual == string_type_ && types_.kind(expected) == TypeKind::Array &&
      types_.info(expected).element == types_.char_type()) {
    if (std::get_if<hir::HirStringLiteral>(&unit_.expr(value).data) == nullptr) return false;
    std::string bytes(interner_.view(
        std::get<hir::HirStringLiteral>(unit_.expr(value).data).value));
    const std::uint32_t length = types_.info(expected).length;
    std::vector<HirExprId> elements;
    elements.reserve(length);
    const Span span = unit_.expr(value).span;
    for (std::uint32_t i = 0; i < length; ++i) {
      const std::uint8_t byte =
          i < bytes.size() ? static_cast<std::uint8_t>(bytes[i]) : std::uint8_t{0};
      elements.push_back(unit_.add_expr(types_.char_type(), span,
                                        hir::HirCharLiteral{byte}));
    }
    hir::HirExpr& node = unit_.expr(value);
    node.type = expected;
    node.data = hir::HirArrayLiteral{std::move(elements)};
    return true;
  }
  if ((types_.is_dynamic_interface(expected) || types_.is_interface(expected)) &&
      (types_.is_dynamic_interface(actual) || types_.is_interface(actual))) {
    const TypeId target_base = types_.unqualified(expected);
    const TypeId source_base = types_.unqualified(actual);
    const TypeId target = types_.is_dynamic_interface(target_base)
                              ? types_.info(target_base).element
                              : target_base;
    const TypeId source = types_.is_dynamic_interface(source_base)
                              ? types_.info(source_base).element
                              : source_base;
    if (actual == expected) return true;
    std::vector<TypeId> supers;
    collect_supers(source, supers);
    if (source != target &&
        std::find(supers.begin(), supers.end(), target) == supers.end()) {
      return false;
    }
    const Span span = unit_.expr(value).span;
    value = unit_.add_expr(expected, span, hir::HirDynamicUpcast{value, target});
    return true;
  }
  if (types_.is_dynamic_interface(expected) || types_.is_interface(expected)) {
    const TypeId expected_base = types_.unqualified(expected);
    const TypeId interface_type = types_.is_dynamic_interface(expected_base)
                                      ? types_.info(expected_base).element
                                      : expected_base;
    const auto found = class_interfaces_.find(actual.value());
    if (!types_.is_class(actual) || found == class_interfaces_.end() ||
        std::find(found->second.begin(), found->second.end(), interface_type) ==
            found->second.end()) {
      return false;
    }
    const std::vector<InterfaceSig>* signatures =
        dispatchable_signatures(interface_type);
    if (signatures == nullptr) return false;
    const Span span = unit_.expr(value).span;
    std::vector<FuncId> methods;
    for (const InterfaceSig& signature : *signatures) {
      if (signature.is_operator) {
        const auto operators =
            operator_ids_.find(method_key(actual, signature.operator_symbol));
        if (operators == operator_ids_.end()) return false;
        bool found_match = false;
        for (FuncId candidate : operators->second) {
          const hir::HirFunction& function = unit_.function(candidate);
          if (function.params.size() != signature.params.size() + 1) continue;
          bool matches = function.is_const_method == signature.is_const &&
                         function.returns_ref == signature.returns_ref;
          for (std::size_t i = 0; matches && i < signature.params.size(); ++i) {
            const TypeId required = signature.params[i] == types_.self_type()
                                        ? actual
                                        : signature.params[i];
            const hir::HirLocal& parameter =
                function.locals[function.params[i + 1].value()];
            const TypeId value_type =
                parameter.is_ref && types_.is_pointer(parameter.type)
                    ? types_.info(parameter.type).element
                    : parameter.type;
            matches = value_type == required;
          }
          if (matches) {
            methods.push_back(candidate);
            found_match = true;
            break;
          }
        }
        if (!found_match) return false;
        continue;
      }
      const std::uint64_t method_key_value = method_key(actual, signature.name);
      if (is_extension_method(method_key_value)) return false;
      const auto method = method_ids_.find(method_key_value);
      if (method == method_ids_.end()) return false;
      methods.push_back(method->second);
    }
    value = unit_.add_expr(expected, span,
                           hir::HirMakeDynamic{value, std::move(methods)});
    return true;
  }
  if (types_.is_delegate(expected) && types_.is_function_pointer(actual)) {
    const TypeInfo& source = types_.info(actual);
    const TypeInfo& target = types_.info(expected);
    bool same = source.element == target.element &&
                source.fields.size() == target.fields.size();
    for (std::size_t i = 0; same && i < source.fields.size(); ++i) {
      same = source.fields[i].type == target.fields[i].type;
    }
    if (!same) return false;
    const auto* function_value =
        std::get_if<hir::HirFunctionValue>(&unit_.expr(value).data);
    if (function_value == nullptr) {
      error(unit_.expr(value).span, DiagId::SemaUnsupported,
            "converting a function pointer to delegate needs a named function");
      return false;
    }
    const Span span = unit_.expr(value).span;
    value = unit_.add_expr(
        expected, span, hir::HirMakeDelegate{value, function_value->function});
    return true;
  }
  if (!types_.implicitly_convertible(actual, expected)) return false;
  const Span span = unit_.expr(value).span;
  value = unit_.add_expr(expected, span, hir::HirConvert{value});
  return true;
}

HirExprId HirBuilder::build_argument(const ast::Expr& argument,
                                     const hir::HirLocal& parameter, Span span) {
  const bool by_ref = parameter.mode == hir::ParamMode::Ref ||
                      parameter.mode == hir::ParamMode::ConstRef ||
                      parameter.mode == hir::ParamMode::MoveRef;
  if (!by_ref) {
    if (types_.kind(parameter.type) == TypeKind::Array) {
      error(span, DiagId::SemaUnsupported,
            "a static array cannot be passed by value; take a 'const ref' or a pointer");
      return make_error(span);
    }
    if (parameter.mode == hir::ParamMode::Move) {
      const bool explicit_move = unwrap_move_expr(&argument) != nullptr;
      const bool temporary = !place_capable_expr(argument);
      if (!explicit_move && !temporary) {
        error(span, DiagId::SemaUnsupported,
              "a 'move' parameter requires a temporary or an explicit 'move' argument");
      }
    }
    HirExprId value = build_expr(argument, parameter.type);
    if (types_.is_struct(parameter.type) && types_.info(parameter.type).is_nocopy &&
        std::holds_alternative<hir::HirPlaceRead>(unit_.expr(value).data) &&
        !move_exprs_.contains(value.value())) {
      error(span, DiagId::SemaUnsupported,
            "cannot copy a value of a nocopy type as an argument");
    }
    if (value.valid() && std::holds_alternative<hir::HirMove>(unit_.expr(value).data) &&
        (types_.is_class(unit_.expr(value).type) ||
         types_.is_interface_value(unit_.expr(value).type) ||
         types_.is_delegate(unit_.expr(value).type) ||
         types_.is_dynamic_array(unit_.expr(value).type) ||
         types_.is_weak(unit_.expr(value).type))) {
      // A `move` parameter takes the reference directly; MIR transfers it to the callee.
      if (parameter.mode == hir::ParamMode::Move) return value;
      const TypeId type = unit_.expr(value).type;
      const LocalId temp = add_local(interner_.intern("$move_arg"), type, false,
                                     false, span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
      return unit_.add_expr(type, span, hir::HirPlaceRead{hir::HirPlace{temp, {}}});
    }
    return value;
  }
  std::optional<hir::HirPlace> place;
  if (place_capable_expr(argument)) {
    place = resolve_place(argument);
  } else if (argument.kind == ast::NodeKind::Call) {
    // A ref-returning call is a place; bind the parameter to the returned storage.
    bool handled = false;
    place = resolve_ref_assignment_place(argument, span, &handled,
                                         parameter.mode != hir::ParamMode::ConstRef);
    if (!handled) place.reset();
  }
  if (!place) {
    error(span, DiagId::SemaTypeMismatch,
          "a ref argument must be an addressable lvalue");
    return make_error(span);
  }
  check_moved_place(*place, span);
  if ((parameter.mode == hir::ParamMode::Ref ||
       parameter.mode == hir::ParamMode::MoveRef) &&
      place->projections.empty()) {
    // The callee may write through a mutable ref parameter.
    initialized_locals_.insert(place->local.value());
  }
  const bool readonly_place =
      types_.is_const(place_type(*place)) ||
      current_->locals[place->local.value()].is_const;
  if (parameter.mode != hir::ParamMode::ConstRef && readonly_place) {
    error(span, DiagId::SemaConstAssignment,
          "a mutable ref argument cannot bind a const value");
  }
  // A `ref` parameter is a pointer to a borrowed place: the callee may read or write it
  // without an `unsafe` block, so the referent must be naturally aligned. Packed fields and
  // other unaligned subobjects require an explicit `unsafe` binding.
  require_aligned_place(*place, place_type(*place), span, "ref argument");
  if (parameter.mode == hir::ParamMode::MoveRef) {    // `move ref` transfers ownership at the call site, including exceptional exits
    // (S07.4.R02.7).
    const LocalId base = place->local;
    const auto depth = local_control_depth_.find(base.value());
    const std::uint32_t declared_depth = depth == local_control_depth_.end()
                                             ? 0
                                             : depth->second;
    if (move_barrier_depth_ > 0 && control_depth_ > declared_depth) {
      error(span, DiagId::SemaUnsupported,
            "cannot move a variable declared outside a branch or loop");
    } else {
      mark_place_moved(place_key(*place));
    }
  }
  return unit_.add_expr(parameter.type, span, hir::HirAddressOf{*place});
}

std::optional<std::uint32_t> HirBuilder::place_alignment(
    const hir::HirPlace& place) const {
  if (current_ == nullptr || !place.local.valid() ||
      place.local.value() >= current_->locals.size()) {
    return std::nullopt;
  }
  TypeId type = current_->locals[place.local.value()].type;
  if (!types_.valid(type)) return std::nullopt;
  std::uint64_t alignment = types_.info(type).align;
  for (const hir::HirProjection& projection : place.projections) {
    switch (projection.kind) {
      case hir::HirProjection::Kind::Field: {
        const TypeKind kind = types_.kind(type);
        if (kind != TypeKind::Struct && kind != TypeKind::Union) return std::nullopt;
        if (projection.field >= types_.info(type).fields.size()) return std::nullopt;
        const StructField& field = types_.info(type).fields[projection.field];
        alignment = std::gcd(alignment, static_cast<std::uint64_t>(field.offset));
        type = field.type;
        break;
      }
      case hir::HirProjection::Kind::Index: {
        if (types_.kind(type) != TypeKind::Array) return std::nullopt;
        const TypeId element = types_.info(type).element;
        alignment = std::gcd(alignment, static_cast<std::uint64_t>(
                                            types_.info(element).align));
        type = element;
        break;
      }
      case hir::HirProjection::Kind::VariantTag:
        type = types_.int_type();
        break;
      case hir::HirProjection::Kind::VariantPayload: {
        if (types_.kind(type) != TypeKind::Variant) return std::nullopt;
        const TypeInfo& info = types_.info(type);
        if (projection.field >= info.alternatives.size() ||
            projection.payload_index >=
                info.alternatives[projection.field].payload.size()) {
          return std::nullopt;
        }
        alignment =
            std::gcd(alignment, static_cast<std::uint64_t>(info.payload_offset));
        type = info.alternatives[projection.field].payload[projection.payload_index];
        break;
      }
      case hir::HirProjection::Kind::Deref:
      case hir::HirProjection::Kind::PtrIndex:
        return std::nullopt;
    }
  }
  return static_cast<std::uint32_t>(alignment);
}

void HirBuilder::require_aligned_place(const hir::HirPlace& place, TypeId referent,
                                       Span span, const char* what) {
  if (unsafe_depth_ > 0) return;
  const TypeId type = types_.unqualified(referent);
  if (!types_.valid(type)) return;
  const std::optional<std::uint32_t> alignment = place_alignment(place);
  if (!alignment.has_value() || *alignment >= types_.info(type).align) return;
  error(span, DiagId::SemaUnsafeRequired,
        std::string("a ") + what +
            " is not aligned for its type; bind it inside an 'unsafe' block");
}

void HirBuilder::check_ref_return_type(const hir::HirFunction& function, Span span) {
  if (function.returns_ref && types_.is_void(function.return_type)) {
    error(span, DiagId::SemaTypeMismatch, "a ref return type cannot be 'void'");
  }
}

hir::HirFunction& HirBuilder::apply_returns_ref(hir::HirFunction& function) {  if (function.returns_ref && !types_.is_void(function.return_type) &&
      !types_.is_error(function.return_type)) {
    function.return_type = types_.pointer_to(function.return_type);
  }
  return function;
}

HirExprId HirBuilder::read_ref_result(HirExprId call, Span span) {
  const TypeId type = unit_.expr(call).type;
  if (!types_.is_pointer(type)) return call;
  return unit_.add_expr(types_.info(type).element, span, hir::HirDeref{call});
}

HirExprId HirBuilder::ref_argument_for(HirExprId value,
                                       const hir::HirLocal& parameter, Span span) {
  if (!parameter.is_ref) return materialize_copy(value, span);
  const TypeId pointer_type =
      types_.is_pointer(parameter.type) ? parameter.type
                                        : types_.pointer_to(parameter.type);
  if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
    require_aligned_place(read->place, types_.info(pointer_type).element, span,
                          "ref argument");
    bool indexed = false;
    for (const hir::HirProjection& projection : read->place.projections) {
      if ((projection.kind == hir::HirProjection::Kind::Index ||
           projection.kind == hir::HirProjection::Kind::PtrIndex) &&
          projection.index.valid()) {
        indexed = true;
        break;
      }
    }
    hir::HirPlace address_place = read->place;
    if (indexed) {
      address_place = compound_write_place(&read->place, span);
    }
    return unit_.add_expr(pointer_type, span,
                          hir::HirAddressOfRead{value, std::move(address_place)});
  }
  const LocalId temp = add_local(interner_.intern("$refarg"), unit_.expr(value).type,
                                 false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
  const hir::HirPlace place{temp, {}};
  const HirExprId read =
      unit_.add_expr(unit_.expr(value).type, span, hir::HirPlaceRead{place});
  return unit_.add_expr(pointer_type, span, hir::HirAddressOfRead{read, place});
}

std::optional<hir::HirPlace> HirBuilder::prepare_move_receiver(
    const ast::Expr& receiver_expr, TypeId receiver_type, Span span, bool via_pointer,
    const std::optional<hir::HirPlace>& receiver_place) {
  if (via_pointer) {
    error(span, DiagId::SemaUnsupported,
          "a move method cannot be called through '->'");
    return std::nullopt;
  }
  const TypeId base = types_.unqualified(receiver_type);
  if (types_.is_error(base) || types_.is_void(base)) return std::nullopt;
  const bool explicit_move = unwrap_move_expr(&receiver_expr) != nullptr;
  const bool temporary_receiver = !place_capable_expr(receiver_expr);
  std::unordered_set<std::uint32_t> seen;
  const bool copyable = type_copyable(base, seen);
  if (!explicit_move && !temporary_receiver && !copyable) {
    error(span, DiagId::SemaUnsupported,
          "a move method receiver is move-only; write '(move value).method(...)'");
    return std::nullopt;
  }
  // An explicit move or a temporary already produced an owned place; use it directly.
  if ((explicit_move || temporary_receiver) && receiver_place.has_value()) {
    return *receiver_place;
  }
  HirExprId value;
  if (receiver_place.has_value()) {
    const TypeId place_type_value = place_type(*receiver_place);
    value = unit_.add_expr(place_type_value, span,
                           hir::HirPlaceRead{*receiver_place});
    if (place_type_value != base) {
      value = unit_.add_expr(base, span, hir::HirConvert{value});
    }
  } else {
    value = build_expr(receiver_expr, base);
  }
  if (!value.valid() || types_.is_error(unit_.expr(value).type)) {
    return std::nullopt;
  }
  const LocalId temp = add_local(
      interner_.intern("$move_receiver" + std::to_string(match_counter_++)), base,
      false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
  return hir::HirPlace{temp, {}};
}

HirExprId HirBuilder::ref_argument(HirExprId value, FuncId callee, Span span) {
  const hir::HirFunction& function = unit_.function(callee);
  if (function.params.size() < 2) return value;
  const hir::HirLocal& parameter = function.locals[function.params[1].value()];
  if (!parameter.is_ref) return value;
  const TypeId pointer_type =
      types_.is_pointer(parameter.type) ? parameter.type
                                        : types_.pointer_to(parameter.type);
  if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
    require_aligned_place(read->place, types_.info(pointer_type).element, span,
                          "ref argument");
    bool indexed = false;
    for (const hir::HirProjection& projection : read->place.projections) {
      if ((projection.kind == hir::HirProjection::Kind::Index ||
           projection.kind == hir::HirProjection::Kind::PtrIndex) &&
          projection.index.valid()) {
        indexed = true;
        break;
      }
    }
    hir::HirPlace address_place = read->place;
    if (indexed) {
      address_place = compound_write_place(&read->place, span);
    }
    return unit_.add_expr(pointer_type, span,
                          hir::HirAddressOfRead{value, std::move(address_place)});
  }
  const LocalId temp = add_local(interner_.intern("$refarg"), unit_.expr(value).type,
                                 false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
  const hir::HirPlace place{temp, {}};
  const HirExprId read =
      unit_.add_expr(unit_.expr(value).type, span, hir::HirPlaceRead{place});
  return unit_.add_expr(pointer_type, span, hir::HirAddressOfRead{read, place});
}

HirExprId HirBuilder::build_generic_ref_argument(
    const ast::Expr& argument, const ast::Param& parameter,
    std::optional<InternedString> type_parameter, Span span) {
  TypeId referent = types_.error_type();
  if (type_parameter.has_value()) {
    if (const auto bound = type_bindings_.find(*type_parameter);
        bound != type_bindings_.end()) {
      referent = bound->second;
    } else if (place_capable_expr(argument)) {
      if (std::optional<hir::HirPlace> place = resolve_place(argument)) {
        referent = place_type(*place);
        if (!types_.is_error(referent)) type_bindings_[*type_parameter] = referent;
      }
    }
  } else if (parameter.type != nullptr) {
    referent = lower_type(*parameter.type);
  }
  if (types_.is_error(referent)) {
    error(span, DiagId::SemaTypeMismatch,
          "cannot determine the referent type of a ref argument");
    return make_error(span);
  }
  const hir::HirLocal synthetic{InternedString{}, types_.pointer_to(referent), true,
                                param_is_const(parameter.mode), span, true,
                                param_mode(parameter.mode)};
  return build_argument(argument, synthetic, span);
}


std::optional<hir::HirPlace> HirBuilder::resolve_ref_assignment_place(
    const ast::Expr& target, Span span, bool* handled, bool for_write) {
  *handled = false;
  if (target.kind == ast::NodeKind::Paren) {
    return resolve_ref_assignment_place(
        *static_cast<const ast::ParenExpr&>(target).inner, span, handled, for_write);
  }

  if (target.kind == ast::NodeKind::Field) {
    const auto& field_expr = static_cast<const ast::FieldExpr&>(target);
    if (field_expr.arrow) return std::nullopt;
    bool base_handled = false;
    std::optional<hir::HirPlace> base =
        resolve_ref_assignment_place(*field_expr.base, span, &base_handled, for_write);
    if (!base_handled) return std::nullopt;
    *handled = true;
    if (!base.has_value()) return std::nullopt;
    const TypeId base_type = place_type(*base);
    if (!types_.is_struct(base_type) && !types_.is_union(base_type)) {
      error(span, DiagId::SemaTypeMismatch,
            "field assignment through a ref return requires a struct base");
      return std::nullopt;
    }
    const TypeInfo& info = types_.info(base_type);
    for (std::size_t i = 0; i < info.fields.size(); ++i) {
      if (info.fields[i].name != interner_.view(field_expr.field)) continue;
      base->projections.push_back(hir::HirProjection{
          hir::HirProjection::Kind::Field, HirExprId{}, static_cast<std::uint32_t>(i)});
      return base;
    }
    error(span, DiagId::SemaUnknownName,
          "struct '" + std::string(info.name) + "' has no field '" +
              std::string(interner_.view(field_expr.field)) + "'");
    return std::nullopt;
  }
  if (target.kind == ast::NodeKind::Call) {
    const auto callee = direct_callee(static_cast<const ast::CallExpr&>(target));
    if (!callee.has_value() || !unit_.function(*callee).returns_ref) return std::nullopt;
    *handled = true;
    if (for_write &&
        (unit_.function(*callee).returns_const_ref || current_method_is_const_)) {
      error(span, DiagId::SemaConstAssignment,
            "cannot assign through a const ref return");
      return std::nullopt;
    }
    const HirExprId pointer = build_expr(target, TypeId{}, true);
    const TypeId pointer_type = unit_.expr(pointer).type;
    if (!types_.is_pointer(pointer_type)) {
      error(span, DiagId::SemaTypeMismatch,
            "a ref-returning call did not produce a reference");
      return std::nullopt;
    }
    const LocalId temp = add_local(interner_.intern("$ref"), pointer_type, false, false,
                                   span, false);
    pending_stmts_.push_back(
        unit_.add_stmt(span, hir::HirLocalDecl{temp, pointer}));
    return hir::HirPlace{temp, {hir::HirProjection{
                                   hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
  }
  if (target.kind == ast::NodeKind::Index) {
    const auto& index_target = static_cast<const ast::IndexExpr&>(target);
    const auto base_guess = guess_expr_type(*index_target.base);
    if (base_guess.has_value() && types_.is_interface_value(*base_guess)) {
      *handled = true;
      std::optional<hir::HirPlace> receiver = materialize_place(*index_target.base);
      if (!receiver.has_value()) return std::nullopt;
      const TypeId interface_type =
          types_.is_dynamic_interface(*base_guess) ? types_.info(*base_guess).element
                                                   : *base_guess;
      const std::size_t index_count = 1 + index_target.extra_indices.size();
      const std::vector<InterfaceSig>* signatures =
          dispatchable_signatures(interface_type);
      const InterfaceSig* signature = nullptr;
      std::optional<std::uint32_t> slot;
      if (signatures != nullptr) {
        for (std::size_t i = 0; i < signatures->size(); ++i) {
          const InterfaceSig& candidate = (*signatures)[i];
          if (candidate.name != interner_.intern("operator[]")) continue;
          if (candidate.params.size() != index_count) continue;
          bool isize_params = true;
          for (TypeId param : candidate.params) {
            isize_params = isize_params && param == types_.isize_type();
          }
          if (!isize_params) continue;
          slot = static_cast<std::uint32_t>(i);
          signature = &candidate;
          break;
        }
      }
      if (!slot.has_value() || signature == nullptr) {
        error(span, DiagId::SemaTypeMismatch,
              "interface '" + std::string(types_.name(interface_type)) + "' has no " +
                  std::to_string(index_count) + "-index operator[]");
        return std::nullopt;
      }
      if (!signature->returns_ref) {
        error(span, DiagId::SemaTypeMismatch,
              "interface operator[] must return ref to support assignment");
        return std::nullopt;
      }
      if (signature->returns_const_ref) {
        error(span, DiagId::SemaConstAssignment,
              "cannot assign through a const ref interface operator[]");
        return std::nullopt;
      }
      if (unsafe_depth_ == 0) {
        error(span, DiagId::SemaUnsafeRequired,
              "dynamic ref-returning subscript requires an 'unsafe' block");
        return std::nullopt;
      }
      std::vector<HirExprId> index_values{build_index(*index_target.index, span)};
      for (const ast::Expr* extra : index_target.extra_indices) {
        index_values.push_back(build_index(*extra, span));
      }
      const HirExprId receiver_value =
          unit_.add_expr(*base_guess, span, hir::HirPlaceRead{*receiver});
      const TypeId pointer_type = types_.pointer_to(signature->return_type);
      const HirExprId pointer = unit_.add_expr(
          pointer_type, span,
          hir::HirDynamicCall{receiver_value, interface_type, *slot,
                              std::move(index_values)});
      const LocalId temp = add_local(interner_.intern("$ref"), pointer_type, false,
                                     false, span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{temp, pointer}));
      return hir::HirPlace{temp, {hir::HirProjection{
                                     hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
    }
    if (!base_guess.has_value() ||
        (!types_.is_struct(*base_guess) && !types_.is_class(*base_guess)) ||
        !operator_types_.contains(base_guess->value())) {
      return std::nullopt;
    }
    *handled = true;
    std::optional<hir::HirPlace> receiver;
    HirExprId base_value;
    if (place_capable_expr(*index_target.base)) {
      receiver = resolve_place(*index_target.base);
    }
    if (!receiver.has_value()) base_value = build_expr(*index_target.base, TypeId{});
    const TypeId owner =
        types_.unqualified(receiver.has_value() ? place_type(*receiver)
                                                : unit_.expr(base_value).type);
    std::vector<HirExprId> index_values{build_index(*index_target.index, span)};
    for (const ast::Expr* extra : index_target.extra_indices) {
      index_values.push_back(build_index(*extra, span));
    }
    const std::vector<TypeId> index_types(index_values.size(), types_.isize_type());
    const std::vector<FuncId> found =
        matching_operators_multi(owner, interner_.intern("[]"), index_types);
    if (found.size() != 1) {
      error(span, DiagId::SemaTypeMismatch,
            found.empty() ? "no matching operator '[]' for assignment"
                          : "call to operator '[]' is ambiguous");
      return std::nullopt;
    }
    const hir::HirFunction& function = unit_.function(found.front());
    if (!function.returns_ref) {
      if (is_string_type(owner)) {
        error(span, DiagId::SemaConstAssignment,
              "String is immutable; its bytes cannot be assigned");
      } else {
        error(span, DiagId::SemaTypeMismatch,
              "operator[] must return ref to support assignment");
      }
      return std::nullopt;
    }
    if (for_write && function.returns_const_ref) {
      error(span, DiagId::SemaConstAssignment,
            "cannot assign through a const ref operator[]");
      return std::nullopt;
    }
    const HirExprId pointer = build_operator_call_multi(found.front(), receiver, base_value,
                                                        index_values, span);
    const TypeId pointer_type = unit_.expr(pointer).type;
    if (!types_.is_pointer(pointer_type)) {
      error(span, DiagId::SemaTypeMismatch,
            "ref-returning operator[] did not produce a reference");
      return std::nullopt;
    }
    const LocalId temp = add_local(interner_.intern("$ref"), pointer_type, false, false,
                                   span, false);
    pending_stmts_.push_back(
        unit_.add_stmt(span, hir::HirLocalDecl{temp, pointer}));
    return hir::HirPlace{temp, {hir::HirProjection{
                                   hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
  }
  return std::nullopt;
}

std::optional<FuncId> HirBuilder::direct_callee(const ast::CallExpr& call) {
  if (call.callee == nullptr) return std::nullopt;
  if (call.callee->kind == ast::NodeKind::Identifier) {
    const auto& name = static_cast<const ast::IdentifierExpr&>(*call.callee).name;
    if (const auto found = function_symbols_.find(name);
        found != function_symbols_.end()) {
      for (const FunctionSymbol& symbol : found->second) {
        if (symbol.unit == current_unit_) return symbol.id;
      }
      if (!found->second.empty()) return found->second.front().id;
    }
    if (current_this_.valid()) {
      if (const auto method = find_method(current_method_owner_, name);
          method.has_value()) {
        return *method;
      }
    }
    return std::nullopt;
  }
  if (call.callee->kind == ast::NodeKind::Field) {
    const auto& member = static_cast<const ast::FieldExpr&>(*call.callee);
    if (member.arrow) return std::nullopt;
    if (const auto owner = static_call_owner(*member.base); owner.has_value()) {
      if (const auto method = find_static_method(*owner, member.field);
          method.has_value()) {
        return *method;
      }
    }
    const auto receiver = guess_expr_type(*member.base);
    if (!receiver.has_value()) return std::nullopt;
    if (const auto method = find_method(*receiver, member.field);
        method.has_value()) {
      return *method;
    }
  }
  return std::nullopt;
}

HirExprId HirBuilder::coerce(HirExprId value, TypeId expected, Span span) {
  if (!value.valid() || !expected.valid()) return value;
  const TypeId actual = unit_.expr(value).type;
  HirExprId converted = value;
  if (convert_to(converted, expected)) return converted;
  error(span, DiagId::SemaTypeMismatch,
        "cannot convert '" + type_name(actual) + "' to '" + type_name(expected) + "'");
  return value;
}

HirStmtId HirBuilder::build_block(const ast::BlockStmt& block) {
  auto saved_scope = scope_;
  scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
  scope_declared_.push_back({});
  hir::HirBlock lowered;
  for (const ast::Stmt* statement : block.stmts) {
    const HirStmtId id = build_stmt(*statement);
    if (id.valid()) lowered.stmts.push_back(id);
  }
  scope_marks_.pop_back();
  scope_declared_.pop_back();
  scope_ = std::move(saved_scope);
  return unit_.add_stmt(block.span, std::move(lowered));
}

HirStmtId HirBuilder::build_stmt(const ast::Stmt& statement) {
  // Generic instantiation may have reallocated the function table since the previous statement.
  if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
  auto saved = std::move(pending_stmts_);
  pending_stmts_.clear();
  const HirStmtId id = build_stmt_impl(statement);
  auto local = std::move(pending_stmts_);
  pending_stmts_ = std::move(saved);
  if (local.empty()) return id;
  // Pending materialization plus the statement is sequencing, not a scope: as a group its
  // temporaries belong to the enclosing scope and drop at the enclosing scope's end.
  hir::HirStmtGroup group;
  group.stmts = std::move(local);
  if (id.valid()) group.stmts.push_back(id);
  return unit_.add_stmt(statement.span, std::move(group));
}

void HirBuilder::check_local_initialized(LocalId local, Span span) {
  if (initialized_locals_.contains(local.value())) return;
  const hir::HirFunction& function = unit_.function(current_func_id_);
  if (local.value() >= function.locals.size()) return;
  error(span, DiagId::SemaMissingInitializer,
        "local variable '" + std::string(interner_.view(function.locals[local.value()].name)) +
            "' is used before it is initialized");
}

void HirBuilder::check_const_field_write(const hir::HirPlace& place, Span span) {
  if (place.projections.empty()) return;
  const hir::HirFunction& function = unit_.function(current_func_id_);
  if (!place.local.valid() || place.local.value() >= function.locals.size()) return;
  TypeId current = function.locals[place.local.value()].type;
  for (const hir::HirProjection& projection : place.projections) {
    if (projection.kind == hir::HirProjection::Kind::Deref) {
      if (types_.is_pointer(current)) current = types_.info(current).element;
      continue;
    }
    if (projection.kind == hir::HirProjection::Kind::Field) {
      if (types_.is_const(current)) {
        error(span, DiagId::SemaConstAssignment,
              "cannot write through a const view");
        return;
      }
      const TypeKind kind = types_.kind(current);
      if (kind != TypeKind::Struct && kind != TypeKind::Class && kind != TypeKind::Union) {
        return;
      }
      const TypeInfo& info = types_.info(current);
      if (projection.field >= info.fields.size()) return;
      const StructField& field = info.fields[projection.field];
      if (field.is_const) {
        error(span, DiagId::SemaConstAssignment,
              "cannot assign to const field '" + field.name + "'");
        return;
      }
      current = field.type;
      continue;
    }
    if (projection.kind == hir::HirProjection::Kind::Index ||
        projection.kind == hir::HirProjection::Kind::PtrIndex) {
      if (types_.is_const(current)) {
        error(span, DiagId::SemaConstAssignment,
              "cannot write through a const view");
        return;
      }
      if (types_.is_pointer(current) || types_.kind(current) == TypeKind::Array ||
          types_.kind(current) == TypeKind::DynamicArray) {
        current = types_.info(current).element;
        continue;
      }
      return;
    }
    return;
  }
}

HirStmtId HirBuilder::build_local_declaration(TypeId type, bool is_const,
                                            InternedString name,
                                            const ast::Expr* init_expr, Span span,
                                            HirExprId prebuilt_init) {
  const std::string name_text(interner_.view(name));
  if (const auto existing = find_local(name); existing.has_value()) {
    // Shadowing an outer binding is legal; reusing a name in the same scope is not.
    if (scope_declared_.empty() || scope_declared_.back().contains(name)) {
      error(span, DiagId::SemaDuplicateName,
            "duplicate local variable '" + name_text + "'");
    }
  }
  HirExprId init = prebuilt_init;
  bool has_initializer = init.valid() || init_expr != nullptr;
  if (!init.valid()) {
    if (init_expr != nullptr) {
      init = build_expr(*init_expr, type);
    } else if (types_.is_struct(type)) {
      // S07.3.R01.4: a zero-argument constructor constructs the declaration itself
      // (`S s;`); otherwise C++ implicit default construction applies when every field
      // can be default-constructed.
      std::optional<FuncId> ctor;
      if (ctor_lists_.contains(type.value())) {
        ctor = select_constructor(type, {}, {}, false, span);
      }
      if (!ctor.has_value()) ctor = default_constructor_for(type, span);
      if (ctor.has_value()) {
        init = unit_.add_expr(type, span, hir::HirConstruct{*ctor, {}});
        has_initializer = true;
      }
    }
    if (!init.valid()) {
      // S07.3.R01: a local must be initialized at its declaration (or by a zero-argument
      // constructor, handled above).
      error(span, DiagId::SemaMissingInitializer,
            "local variable '" + name_text + "' must be initialized");
      init = zero_expr(type, span);
    }
  }
  if (types_.is_void(type)) {
    error(span, DiagId::SemaVoidValue, "local variable cannot have type 'void'");
    type = types_.error_type();
  }
  const LocalId local = add_local(name, type, false, is_const, span);
  if (!has_initializer) initialized_locals_.erase(local.value());
  merge_origins(local, expr_origins(init));
  const bool from_lvalue = init.valid() &&
                           std::holds_alternative<hir::HirPlaceRead>(unit_.expr(init).data);
  if (types_.kind(type) == TypeKind::Array && init.valid() &&
      !std::holds_alternative<hir::HirArrayLiteral>(unit_.expr(init).data)) {
    // C array semantics: only an initializer list initializes a static array.
    error(span, DiagId::SemaUnsupported,
          "a static array cannot be copied; initialize it with an initializer list, "
          "copy with 'std.mem.copy', or assign elements");
  }
  if (types_.is_struct(type) && types_.info(type).is_nocopy && from_lvalue &&
      !move_exprs_.contains(init.value())) {
    error(span, DiagId::SemaUnsupported, "cannot copy a value of a nocopy type");
  }
  if (types_.is_struct(type) && from_lvalue && unit_.expr(init).type == type) {
    if (const auto hook = hook_for(type, move_exprs_.contains(init.value()), false)) {
      const hir::HirPlace destination{local, {}};
      const HirExprId slot = unit_.add_expr(types_.pointer_to(type), span,
                                            hir::HirAddressOf{destination});
      const HirExprId argument = ref_argument(init, *hook, span);
      const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                            hir::HirCall{*hook, {slot, argument}});
      note_call_arguments(*hook, 0, {slot, argument}, span);
      hir::HirStmtGroup init_block;
      init_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{local, zero_expr(type, span)}));
      init_block.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      if (move_exprs_.contains(init.value())) {
        // The move constructor consumed the source; leave it as a zeroed shell.
        if (const auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(init).data)) {
          init_block.stmts.push_back(unit_.add_stmt(
              span, hir::HirAssign{read->place, zero_expr(type, span)}));
        }
      }
      return unit_.add_stmt(span, std::move(init_block));
    }
  }
  return unit_.add_stmt(span, hir::HirLocalDecl{local, init});
}

HirStmtId HirBuilder::build_stmt_impl(const ast::Stmt& statement) {
  switch (statement.kind) {
    case ast::NodeKind::Block: {
      return build_block(static_cast<const ast::BlockStmt&>(statement));
    }
    case ast::NodeKind::EmptyStmt: return {};
    case ast::NodeKind::Return: {
      const auto& ret = static_cast<const ast::ReturnStmt&>(statement);
      if (current_is_destructor()) {
        error(ret.span, DiagId::SemaUnsupported,
              "`return` is not allowed in a destructor");
        return {};
      }
      flow_terminated_ = true;
      if (current_->returns_ref) {
        HirExprId address;
        if (ret.value == nullptr) {
          error(ret.span, DiagId::SemaReturnType,
                "a ref-returning function must return a place");
        } else if (!place_capable_expr(*ret.value)) {
          error(ret.span, DiagId::SemaTypeMismatch,
                "a ref return must name an addressable place");
        } else if (ret.value->kind == ast::NodeKind::Identifier &&
                   !find_local(static_cast<const ast::IdentifierExpr&>(*ret.value).name) &&
                   find_extern_var(
                       static_cast<const ast::IdentifierExpr&>(*ret.value).name,
                       ret.span)
                       .has_value()) {
          error(ret.span, DiagId::SemaUnsupported,
                "a ref return cannot borrow a global variable");
        } else if (build_global_place(*ret.value, ret.span).has_value()) {
          error(ret.span, DiagId::SemaUnsupported,
                "a ref return cannot borrow a global variable");
        } else if (std::optional<hir::HirPlace> place = resolve_place(*ret.value)) {
          check_moved_place(*place, ret.span);
          bool rooted = false;
          bool readonly_root = false;
          if (current_this_.valid()) {
            rooted = place->local == current_this_;
            readonly_root = current_method_is_const_;
          } else {
            LocalId ref_param{};
            int ref_params = 0;
            for (LocalId param : current_->params) {
              const hir::ParamMode mode = current_->locals[param.value()].mode;
              if (mode == hir::ParamMode::Ref || mode == hir::ParamMode::ConstRef) {
                ++ref_params;
                ref_param = param;
                readonly_root = mode == hir::ParamMode::ConstRef;
              }
            }
            rooted = ref_params == 1 && place->local == ref_param;
          }
          if (!rooted) {
            error(ret.span, DiagId::SemaUnsupported,
                  "a ref return must borrow 'this' (method) or the unique ref parameter");
          } else if (readonly_root && !current_->returns_const_ref) {
            // S11.2.R? / S06.7: a readonly root cannot yield a mutable borrow.
            error(ret.span, DiagId::SemaConstAssignment,
                  "cannot return a mutable ref to a readonly (const) location");
          } else if (!types_.is_pointer(current_->return_type) ||
                     place_type(*place) != types_.info(current_->return_type).element) {
            error(ret.span, DiagId::SemaTypeMismatch,
                  "ref return type does not match the returned place");
          } else {
            address = unit_.add_expr(current_->return_type, ret.span,
                                     hir::HirAddressOf{*place});
          }
        }
        return unit_.add_stmt(ret.span, hir::HirReturn{address});
      }
      const TypeId expected = current_->return_type;
      HirExprId value;
      if (ret.value != nullptr) {
        if (types_.is_void(expected)) {
          (void)build_expr(*ret.value, TypeId{});
          error(ret.span, DiagId::SemaReturnType, "void function cannot return a value");
        } else {
          // A bare local or by-value parameter of a move-only type is move-eligible on
          // return (S06.1.R03.3): no explicit `move` is required, but `(x)` suppresses it.
          HirExprId raw;
          bool implicit_move = false;
          if (ret.value->kind == ast::NodeKind::Identifier) {
            const auto& identifier = static_cast<const ast::IdentifierExpr&>(*ret.value);
            if (const auto local = find_local(identifier.name); local.has_value() &&
                local->value() < current_->locals.size()) {
              const hir::HirLocal& source = current_->locals[local->value()];
              const TypeId source_type = types_.unqualified(source.type);
              std::unordered_set<std::uint32_t> copy_seen;
              std::unordered_set<std::uint32_t> move_seen;
              const bool source_const = source.is_const || types_.is_const(source.type);
              if (source_const && source_type == types_.unqualified(expected) &&
                  types_.is_struct(source_type) && !type_copyable(source_type, copy_seen)) {
                // A const source cannot be moved; report the copy error here so the
                // const-place read does not reach the verifier.
                error(ret.span, DiagId::SemaUnsupported,
                      "cannot copy a value of a nocopy type by return (source is const)");
                raw = make_error(ret.span);
                implicit_move = true;
              } else if (!source.is_ref && !source_const &&
                         source_type == types_.unqualified(expected) &&
                         types_.is_struct(source_type) &&
                         !type_copyable(source_type, copy_seen) &&
                         type_movable(source_type, move_seen)) {
                if (const auto place = resolve_place(*ret.value);
                    place.has_value() && place->projections.empty()) {
                  mark_place_moved(place_key(*place));
                  raw = unit_.add_expr(source_type, ret.value->span,
                                       hir::HirPlaceRead{*place});
                  move_exprs_.insert(raw.value());
                  implicit_move = true;
                }
              }
            }
          }
          if (!implicit_move) raw = build_expr(*ret.value, expected);
          if (types_.is_struct(expected) && types_.info(expected).is_nocopy &&
              std::holds_alternative<hir::HirPlaceRead>(unit_.expr(raw).data) &&
              !move_exprs_.contains(raw.value())) {
            std::unordered_set<std::uint32_t> seen;
            if (!type_movable(expected, seen)) {
              error(ret.span, DiagId::SemaUnsupported,
                    "cannot copy or move a value of a nocopy nomove type by return");
            } else {
              error(ret.span, DiagId::SemaUnsupported,
                    "cannot copy a value of a nocopy type by return");
            }
          }
          value = materialize_copy(raw, ret.span);
        }
      } else if (!types_.is_void(expected) && !types_.is_error(expected)) {
        error(ret.span, DiagId::SemaReturnType, "non-void function must return a value");
      }
      if (value.valid() &&
          (types_.is_class(unit_.expr(value).type) ||
           types_.is_interface_value(unit_.expr(value).type) ||
           types_.is_delegate(unit_.expr(value).type) ||
           types_.is_dynamic_array(unit_.expr(value).type) ||
           types_.is_weak(unit_.expr(value).type)) &&
          std::holds_alternative<hir::HirMove>(unit_.expr(value).data)) {
        const TypeId type = unit_.expr(value).type;
        const LocalId temp = add_local(interner_.intern("$move_ret"), type, false,
                                       false, ret.span, false);
        pending_stmts_.push_back(unit_.add_stmt(
            ret.span, hir::HirLocalDecl{temp, value}));
        value = unit_.add_expr(type, ret.span,
                               hir::HirPlaceRead{hir::HirPlace{temp, {}}});
      }
      const EscapeOrigins returned = expr_origins(value);
      if (returned.frame) {
        error(ret.span, DiagId::SemaUnsupported,
              "a ref capture of a function-local cannot escape by return");
      }
      note_escape(returned);
      return unit_.add_stmt(ret.span, hir::HirReturn{value});
    }
    case ast::NodeKind::ExprStmt: {
      const auto& expr_stmt = static_cast<const ast::ExprStmt&>(statement);
      if (expr_stmt.expr != nullptr && expr_stmt.expr->kind == ast::NodeKind::Call) {
        const auto& call = static_cast<const ast::CallExpr&>(*expr_stmt.expr);
        if (const auto kind = builtin_call_kind(call); kind.has_value()) {
          return build_builtin_assert(call, *kind, expr_stmt.span);
        }
      }
      const HirExprId expr = build_expr(*expr_stmt.expr, TypeId{});
      return unit_.add_stmt(expr_stmt.span, hir::HirExprStmt{expr});
    }
    case ast::NodeKind::IfStmt: {
      const auto& if_statement = static_cast<const ast::IfStmt&>(statement);
      if (if_statement.condition != nullptr &&
          if_statement.condition->kind == ast::NodeKind::Is &&
          !static_cast<const ast::IsExpr&>(*if_statement.condition).bindings.empty()) {
        return build_is_pattern_if(if_statement);
      }
      const HirExprId condition = build_expr(*if_statement.condition, types_.bool_type());
      if (!types_.is_bool(unit_.expr(condition).type) &&
          !types_.is_error(unit_.expr(condition).type)) {
        error(if_statement.condition->span, DiagId::SemaTypeMismatch,
              "'if' condition must be bool");
      }
      const auto initial_moved = moved_places_;
      const auto initial_init = initialized_locals_;
      ++control_depth_;
      flow_terminated_ = false;
      initialized_locals_ = initial_init;
      const HirStmtId then_branch =
          if_statement.then_branch ? build_block(*if_statement.then_branch) : HirStmtId{};
      --control_depth_;
      auto then_moved = std::move(moved_places_);
      const bool then_terminated = flow_terminated_;
      auto then_init = std::move(initialized_locals_);
      moved_places_ = initial_moved;
      HirStmtId else_branch;
      std::unordered_set<std::string> else_moved = initial_moved;
      initialized_locals_ = initial_init;
      flow_terminated_ = false;
      if (if_statement.else_branch != nullptr) {
        ++control_depth_;
        else_branch = build_stmt(*if_statement.else_branch);
        --control_depth_;
        else_moved = std::move(moved_places_);
      }
      const bool else_terminated = flow_terminated_;
      auto else_init = std::move(initialized_locals_);
      if (then_terminated && else_terminated) {
        flow_terminated_ = true;
        initialized_locals_ = std::move(then_init);
      } else if (then_terminated) {
        flow_terminated_ = false;
        initialized_locals_ = std::move(else_init);
      } else if (else_terminated) {
        flow_terminated_ = false;
        initialized_locals_ = std::move(then_init);
      } else {
        flow_terminated_ = false;
        initialized_locals_.clear();
        for (const std::uint32_t id : then_init) {
          if (else_init.contains(id)) initialized_locals_.insert(id);
        }
      }
      // Strict (Rust-like): a value moved on any path counts as moved (S07.4.R02.4).
      moved_places_ = std::move(then_moved);
      moved_places_.insert(else_moved.begin(), else_moved.end());
      return unit_.add_stmt(if_statement.span, hir::HirIf{condition, then_branch, else_branch});
    }
    case ast::NodeKind::WhileStmt: {
      const auto& while_statement = static_cast<const ast::WhileStmt&>(statement);
      const HirExprId condition = build_expr(*while_statement.condition, types_.bool_type());
      if (!types_.is_bool(unit_.expr(condition).type) &&
          !types_.is_error(unit_.expr(condition).type)) {
        error(while_statement.condition->span, DiagId::SemaTypeMismatch,
              "'while' condition must be bool");
      }
      auto initial_init = initialized_locals_;
      const bool initial_term = flow_terminated_;
      HirStmtId body;
      ++loop_depth_;
      ++control_depth_;
      ++move_barrier_depth_;
      flow_terminated_ = false;
      if (while_statement.body) body = build_block(*while_statement.body);
      --move_barrier_depth_;
      --control_depth_;
      --loop_depth_;
      initialized_locals_ = std::move(initial_init);
      flow_terminated_ = initial_term;
      return unit_.add_stmt(while_statement.span, hir::HirWhile{condition, body});
    }
    case ast::NodeKind::ForStmt: {
      const auto& for_statement = static_cast<const ast::ForStmt&>(statement);
      auto saved_scope = scope_;
      scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
      scope_declared_.push_back({});
      const bool initial_term = flow_terminated_;
      HirStmtId init;
      if (for_statement.init != nullptr) init = build_stmt(*for_statement.init);
      auto after_init = initialized_locals_;
      flow_terminated_ = false;
      HirExprId condition;
      if (for_statement.condition != nullptr) {
        condition = build_expr(*for_statement.condition, types_.bool_type());
        if (!types_.is_bool(unit_.expr(condition).type) &&
            !types_.is_error(unit_.expr(condition).type)) {
          error(for_statement.condition->span, DiagId::SemaTypeMismatch,
                "'for' condition must be bool");
        }
      }
      HirStmtId step;
      HirStmtId body;
      ++loop_depth_;
      ++control_depth_;
      ++move_barrier_depth_;
      if (for_statement.step != nullptr) step = build_stmt(*for_statement.step);
      if (for_statement.body != nullptr) body = build_block(*for_statement.body);
      --move_barrier_depth_;
      --control_depth_;
      --loop_depth_;
      scope_marks_.pop_back();
  scope_declared_.pop_back();
  scope_ = std::move(saved_scope);
      initialized_locals_ = std::move(after_init);
      flow_terminated_ = initial_term;
      return unit_.add_stmt(for_statement.span,
                            hir::HirFor{init, condition, step, body});
    }
    case ast::NodeKind::BreakStmt: {
      flow_terminated_ = true;
      if (loop_depth_ == 0) {
        error(statement.span, DiagId::SemaLoopControl, "'break' outside a loop");
      }
      return unit_.add_stmt(statement.span, hir::HirBreak{});
    }
    case ast::NodeKind::ContinueStmt: {
      flow_terminated_ = true;
      if (loop_depth_ == 0) {
        error(statement.span, DiagId::SemaLoopControl, "'continue' outside a loop");
      }
      return unit_.add_stmt(statement.span, hir::HirContinue{});
    }
    case ast::NodeKind::MatchStmt: {
      auto saved_init = initialized_locals_;
      const bool saved_term = flow_terminated_;
      const auto& match_statement = static_cast<const ast::MatchStmt&>(statement);
      const HirStmtId result =
          build_match(match_statement.scrutinee, match_statement.arms, match_statement.span);
      initialized_locals_ = std::move(saved_init);
      flow_terminated_ = saved_term;
      return result;
    }
    case ast::NodeKind::ForInStmt: {
      return build_for_in(static_cast<const ast::ForInStmt&>(statement));
    }
    case ast::NodeKind::ThrowStmt: {
      const auto& thrown = static_cast<const ast::ThrowStmt&>(statement);
      flow_terminated_ = true;
      if (current_->is_noexcept) {
        error(thrown.span, DiagId::SemaUnsupported,
              "cannot throw from a noexcept function");
      }
      if (thrown.rethrow) {
        if (catch_depth_ == 0) {
          error(thrown.span, DiagId::SemaUnsupported,
                "'throw;' is only valid inside a catch block");
        }
        hir::HirThrow result{HirExprId{}, true, LocalId{}, LocalId{}};
        if (!catch_scopes_.empty()) {
          // Rethrow the exact captured handle and tag; this stays correct even if a nested
          // catch overwrites the runtime globals. Interface catches work because the raw
          // handle is captured alongside the dynamic binding.
          const CatchScope& scope = catch_scopes_.back();
          result.value_binding = scope.value;
          result.tag_binding = scope.tag;
        }
        return unit_.add_stmt(thrown.span, result);
      }
      const HirExprId value = build_expr(*thrown.value, TypeId{});
      const TypeId type = unit_.expr(value).type;
      if (!types_.is_class(type) && !types_.is_error(type)) {
        error(thrown.span, DiagId::SemaTypeMismatch,
              "thrown values must be class handles");
      } else if (types_.is_class(type) && !is_throwable(type)) {
        error(thrown.span, DiagId::SemaTypeMismatch,
              "thrown class must implement Error or Exception");
      }
      return unit_.add_stmt(thrown.span, hir::HirThrow{value, false, LocalId{}, LocalId{}});
    }
    case ast::NodeKind::ParaStmt: {
      const auto& para = static_cast<const ast::ParaStmt&>(statement);
      if (single_threaded_) {
        error(statement.span, DiagId::SemaUnsupported,
              "'para' is not available in single-threaded builds");
      }
      hir::HirPara lowered;
      for (const ast::BlockStmt* section : para.sections) {
        std::unordered_set<std::uint32_t> captures;
        active_captures_ = &captures;
        capture_boundary_ = current_->locals.size();
        captured_this_ = false;
        lowered.sections.push_back(section != nullptr ? build_block(*section)
                                                      : HirStmtId{});
        check_para_captures(statement.span);
      }
      return unit_.add_stmt(statement.span, std::move(lowered));
    }
    case ast::NodeKind::TryStmt: {

      auto initial_init = initialized_locals_;

      const bool initial_term = flow_terminated_;

      const auto& try_stmt = static_cast<const ast::TryStmt&>(statement);

      hir::HirTry lowered;

      std::vector<TypeId> caught_types;

      // Lower catch types first: exhaustiveness decides whether exceptions can leave the

      // try, which the moved-ref guard needs before building the body.

      for (const ast::CatchClause& clause : try_stmt.catches) {

        const TypeId type =

            clause.type != nullptr ? lower_type(*clause.type) : types_.error_type();

        if (!types_.is_class(type) && !types_.is_interface(type) &&

            !types_.is_error(type)) {

          error(clause.span, DiagId::SemaTypeMismatch,

                "catch requires a class or interface type");

        } else if (types_.is_class(type) && !is_throwable(type)) {

          error(clause.span, DiagId::SemaTypeMismatch,

                "catch class must implement Error or Exception");

        }

        for (TypeId previous : caught_types) {

          if (previous == type) {

            error(clause.span, DiagId::SemaDuplicateName,

                  "duplicate catch type");

          } else if (types_.is_class(type) && types_.is_interface(previous) &&

                     class_conforms(type, previous)) {

            error(clause.span, DiagId::SemaUnsupported,

                  "catch is unreachable: the class conforms to an earlier interface catch");

          }

        }

        caught_types.push_back(type);

      }

      bool exhaustive = false;

      {

        bool has_error = false;

        bool has_exception = false;

        for (TypeId type : caught_types) {

          if (type == types_.error_interface_type()) has_error = true;

          if (type == types_.exception_interface_type()) has_exception = true;

        }

        exhaustive = has_error && has_exception;

      }

      ++control_depth_;

      ++move_barrier_depth_;

      if (exhaustive) ++exhaustive_try_depth_;

      lowered.body = try_stmt.body != nullptr ? build_block(*try_stmt.body) : HirStmtId{};

      if (exhaustive) --exhaustive_try_depth_;

      --move_barrier_depth_;

      --control_depth_;

      const auto body_moved = moved_places_;

      std::vector<std::unordered_set<std::string>> catch_moved;

      for (std::size_t i = 0; i < try_stmt.catches.size(); ++i) {

        const ast::CatchClause& clause = try_stmt.catches[i];

        const TypeId type = i < caught_types.size() ? caught_types[i]

                                                    : types_.error_type();

        initialized_locals_ = initial_init;

        const bool dynamic_binding = types_.is_interface(type);

        const TypeId binding_type =

            dynamic_binding ? types_.dynamic_interface_type(type) : type;

        const LocalId binding =

            add_local(clause.name, binding_type, false, false, clause.span);

        const LocalId exception_value = add_local(
            interner_.intern("$exc_value" + std::to_string(match_counter_++)),
            types_.pointer_to(types_.byte_type()), false, false, clause.span);

        const LocalId exception_tag = add_local(
            interner_.intern("$exc_tag" + std::to_string(match_counter_++)),
            types_.ulong_type(), false, false, clause.span);

        const auto saved_scope = scope_;

        scope_[clause.name] = binding;

        moved_places_ = body_moved;

        ++catch_depth_;

        ++control_depth_;

        ++move_barrier_depth_;

        catch_scopes_.push_back({type, binding, exception_value, exception_tag,
                                 dynamic_binding});

        const HirStmtId body =

            clause.body != nullptr ? build_block(*clause.body) : HirStmtId{};

        catch_scopes_.pop_back();

        --move_barrier_depth_;

        --control_depth_;

        --catch_depth_;

        scope_ = saved_scope;

        catch_moved.push_back(std::move(moved_places_));

        lowered.catches.push_back(
            {type, binding, body, dynamic_binding, exception_value, exception_tag});

      }

      // Strict: both the normal body exit and every catch exit may leave values moved.

      moved_places_ = body_moved;

      for (const auto& state : catch_moved) {

        moved_places_.insert(state.begin(), state.end());

      }

      initialized_locals_ = std::move(initial_init);

      flow_terminated_ = initial_term;

      return unit_.add_stmt(try_stmt.span, std::move(lowered));

    }
    case ast::NodeKind::UnsafeStmt: {
      const auto& unsafe_statement = static_cast<const ast::UnsafeStmt&>(statement);
      if (!unsafe_statement.has_safety_comment) {
        error(statement.span, DiagId::UnsafeSafetyCommentMissing,
              "unsafe block requires a non-empty '// SAFETY:' comment");
      } else if (unsafe_statement.safety_comment_empty) {
        error(statement.span, DiagId::UnsafeSafetyCommentEmpty,
              "unsafe block's '// SAFETY:' comment must state why the preconditions hold");
      }
      HirStmtId body;
      ++unsafe_depth_;
      if (unsafe_statement.body != nullptr) body = build_block(*unsafe_statement.body);
      --unsafe_depth_;
      return unit_.add_stmt(statement.span, hir::HirUnsafeBlock{body});
    }
    case ast::NodeKind::AssignStmt: {
      return build_assignment(static_cast<const ast::AssignStmt&>(statement));
    }
    case ast::NodeKind::DeclStmt: {
      const auto& decl = static_cast<const ast::DeclStmt&>(statement);
      if (decl.is_auto) {
        if (decl.init == nullptr) {
          error(decl.span, DiagId::SemaMissingInitializer,
                "'auto' requires an initializer");
          return {};
        }
        const HirExprId init = build_expr(*decl.init, TypeId{});
        const TypeId type = unit_.expr(init).type;
        if (types_.is_error(type)) return {};
        // `auto` needs one concrete type: `null` is a literal, not a type (S02.3.R08).
        if (types_.is_null(type)) {
          error(decl.span, DiagId::SemaUnknownType, "cannot infer a type from 'null'");
          return {};
        }
        if (types_.is_void(type)) {
          error(decl.span, DiagId::SemaUnknownType, "cannot infer a type from a void value");
          return {};
        }
        return build_local_declaration(type, decl.is_const, decl.name, nullptr,
                                       decl.span, init);
      }
      const TypeId type =
          decl.type != nullptr ? lower_type(*decl.type) : types_.error_type();
      std::vector<HirStmtId> declarations;
      const HirStmtId first = build_local_declaration(
          type, decl.is_const, decl.name, decl.init, decl.span);
      if (first.valid()) declarations.push_back(first);
      for (const auto& [extra_name, extra_init] : decl.extra_declarators) {
        const HirStmtId extra = build_local_declaration(
            type, decl.is_const, extra_name, extra_init, decl.span);
        if (extra.valid()) declarations.push_back(extra);
      }
      if (declarations.size() == 1) return declarations.front();
      return unit_.add_stmt(decl.span, hir::HirStmtGroup{std::move(declarations)});
    }
    default:
      error(statement.span, DiagId::SemaUnsupported, "this statement is not implemented yet");
      return {};
  }
}

TypeId HirBuilder::place_type(const hir::HirPlace& place) {
  if (!place.local.valid() || place.local.value() >= current_->locals.size()) {
    return types_.error_type();
  }
  TypeId type = current_->locals[place.local.value()].type;
  for (const hir::HirProjection& projection : place.projections) {
    if (projection.kind == hir::HirProjection::Kind::Index) {
      if (types_.kind(type) != TypeKind::Array &&
          !types_.is_dynamic_array(type)) {
        return types_.error_type();
      }
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::Deref ||
               projection.kind == hir::HirProjection::Kind::PtrIndex) {
      if (types_.is_class(type) && projection.kind == hir::HirProjection::Kind::Deref) {
        continue;
      }
      if (!types_.is_pointer(type)) return types_.error_type();
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::VariantTag) {
      if (types_.kind(type) != TypeKind::Variant) return types_.error_type();
      type = types_.int_type();
    } else if (projection.kind == hir::HirProjection::Kind::VariantPayload) {
      if (types_.kind(type) != TypeKind::Variant) return types_.error_type();
      const TypeInfo& info = types_.info(type);
      if (projection.field >= info.alternatives.size() ||
          projection.payload_index >= info.alternatives[projection.field].payload.size()) {
        return types_.error_type();
      }
      type = info.alternatives[projection.field].payload[projection.payload_index];
    } else {
      const TypeKind kind = types_.kind(type);
      if (kind != TypeKind::Struct && kind != TypeKind::Union && kind != TypeKind::Class) {
        return types_.error_type();
      }
      const TypeInfo& info = types_.info(type);
      if (projection.field >= info.fields.size()) return types_.error_type();
      type = info.fields[projection.field].type;
    }
  }
  return type;
}

HirExprId HirBuilder::build_index(const ast::Expr& index, Span span) {
  HirExprId value = build_expr(index, TypeId{});
  const TypeId raw = unit_.expr(value).type;
  const TypeId type = types_.unqualified(raw);
  const TypeId isize = types_.isize_type();
  if (type == isize || types_.is_error(type)) {
    // A const view of a signed scalar carries the same value; index positions need the
    // plain type for the HIR verifier.
    return raw == type ? value
                       : unit_.add_expr(isize, unit_.expr(value).span,
                                        hir::HirCast{value});
  }
  // S02.2.R04.2: a signed integer narrower than isize may be used as an index. HIR records
  // it as an explicit cast so the verifier does not have to special-case index contexts.
  if (types_.is_signed_integer(type) && types_.info(type).bits < types_.info(isize).bits) {
    return unit_.add_expr(isize, unit_.expr(value).span, hir::HirCast{value});
  }
  error(span, DiagId::SemaTypeMismatch,
        "array index must be isize or a narrower signed integer; use 'as isize'");
  return value;
}

std::optional<hir::HirPlace> HirBuilder::materialize_place(const ast::Expr& target) {
  if (place_capable_expr(target)) {
    if (auto place = resolve_place(target); place.has_value()) return place;
  }
  HirExprId value = build_expr(target, TypeId{});
  const TypeId type = unit_.expr(value).type;
  if (types_.is_error(type) || types_.is_void(type)) return std::nullopt;
  const LocalId temp =
      add_local(interner_.intern("$tmp"), type, false, false, target.span, false);
  merge_origins(temp, expr_origins(value));
  pending_stmts_.push_back(
      unit_.add_stmt(target.span, hir::HirAssign{hir::HirPlace{temp, {}}, value}));
  return hir::HirPlace{temp, {}};
}

bool HirBuilder::flatten_field_chain(const ast::Expr& expr,
                                     std::vector<InternedString>& names) {
  std::vector<InternedString> reversed;
  const ast::Expr* cursor = &expr;
  while (cursor->kind == ast::NodeKind::Field) {
    const auto& field = static_cast<const ast::FieldExpr&>(*cursor);
    if (field.arrow || field.base == nullptr) return false;
    reversed.push_back(field.field);
    cursor = field.base;
  }
  if (cursor->kind != ast::NodeKind::Identifier) return false;
  names.push_back(static_cast<const ast::IdentifierExpr&>(*cursor).name);
  for (auto it = reversed.rbegin(); it != reversed.rend(); ++it) names.push_back(*it);
  return names.size() >= 2;
}

std::optional<HirBuilder::QualifiedName> HirBuilder::split_qualified_name(
    const ast::Expr& expr, Span span) {
  std::vector<InternedString> names;
  if (!flatten_field_chain(expr, names)) return std::nullopt;
  if (find_local(names[0]) ||
      find_extern_var(names[0], span, false).has_value()) {
    return std::nullopt;
  }
  std::string missing_unit_name;
  for (std::size_t len = names.size() - 1; len >= 1; --len) {
    std::string unit_name(interner_.view(names[0]));
    for (std::size_t i = 1; i < len; ++i) {
      unit_name += ".";
      unit_name += interner_.view(names[i]);
    }
    const auto unit = unit_by_name_.find(unit_name);
    if (unit == unit_by_name_.end()) continue;
    if (!unit_imported(unit->second)) {
      if (missing_unit_name.empty()) missing_unit_name = unit_name;
      continue;
    }
    if (programs_[unit->second]->unit_visibility == ast::Visibility::Private) {
      error(span, DiagId::SemaUnknownName,
            "private unit '" + unit_name + "' is not accessible");
      return std::nullopt;
    }
    QualifiedName result;
    result.unit = unit->second;
    result.unit_name = unit_name;
    result.trailing.assign(names.begin() + static_cast<std::ptrdiff_t>(len),
                           names.end());
    return result;
  }
  if (!missing_unit_name.empty()) {
    error(span, DiagId::SemaUnknownName,
          "unit '" + missing_unit_name + "' is not imported; add 'use " +
              missing_unit_name + ";'");
  }
  return std::nullopt;
}

std::optional<hir::HirPlace> HirBuilder::build_global_place(
    const ast::Expr& target, Span span) {
  std::vector<const ast::Expr*> path;
  const ast::Expr* cursor = &target;
  while (true) {
    if (cursor->kind == ast::NodeKind::Field) {
      const auto& field = static_cast<const ast::FieldExpr&>(*cursor);
      if (field.arrow || field.base == nullptr) return std::nullopt;
      path.push_back(cursor);
      cursor = field.base;
      continue;
    }
    if (cursor->kind == ast::NodeKind::Index) {
      const auto& index = static_cast<const ast::IndexExpr&>(*cursor);
      if (index.base == nullptr || !index.extra_indices.empty()) return std::nullopt;
      path.push_back(cursor);
      cursor = index.base;
      continue;
    }
    break;
  }
  if (cursor->kind != ast::NodeKind::Identifier || path.empty()) return std::nullopt;
  const auto& identifier = static_cast<const ast::IdentifierExpr&>(*cursor);
  if (find_local(identifier.name)) return std::nullopt;

  // A qualified global (`unit.var`, `a.b.var`) names its unit through the innermost field
  // nodes; the unit must be imported (S15.3.R03.3/S15.3.R04).
  std::vector<const ast::Expr*> inner_fields;
  for (auto it = path.rbegin(); it != path.rend() && (*it)->kind == ast::NodeKind::Field;
       ++it) {
    inner_fields.push_back(*it);
  }
  InternedString var_name = identifier.name;
  std::optional<TypeId> external;
  std::size_t consumed = 0;
  std::size_t missing_unit_len = 0;
  for (std::size_t len = inner_fields.size(); len >= 1; --len) {
    std::string unit_name(interner_.view(identifier.name));
    for (std::size_t i = 0; i + 1 < len; ++i) {
      unit_name += ".";
      unit_name +=
          interner_.view(static_cast<const ast::FieldExpr&>(*inner_fields[i]).field);
    }
    const auto unit = unit_by_name_.find(unit_name);
    if (unit == unit_by_name_.end()) continue;
    if (!unit_imported(unit->second)) {
      if (missing_unit_len == 0) missing_unit_len = len;
      continue;
    }
    const InternedString candidate =
        static_cast<const ast::FieldExpr&>(*inner_fields[len - 1]).field;
    const auto ref = find_extern_var_in_unit(unit->second, candidate);
    if (ref.has_value()) {
      var_name = ref->symbol;
      external = ref->type;
      consumed = len;
      break;
    }
  }
  if (!external.has_value() && missing_unit_len != 0) {
    std::string unit_name(interner_.view(identifier.name));
    for (std::size_t i = 0; i + 1 < missing_unit_len; ++i) {
      unit_name += ".";
      unit_name +=
          interner_.view(static_cast<const ast::FieldExpr&>(*inner_fields[i]).field);
    }
    error(span, DiagId::SemaUnknownName,
          "unit '" + unit_name + "' is not imported; add 'use " + unit_name + ";'");
    return std::nullopt;
  }
  if (!external.has_value()) {
    if (const auto ref = find_extern_var(identifier.name, span);
        ref.has_value()) {
      var_name = ref->symbol;
      external = ref->type;
    }
  }
  if (!external.has_value()) return std::nullopt;
  if (unsafe_depth_ == 0) {
    error(span, DiagId::SemaUnsafeRequired,
          "accessing a global variable's members requires an 'unsafe' block");
  }
  const TypeId base_type = *external;
  const TypeId pointer_type = types_.pointer_to(base_type);
  const HirExprId address = unit_.add_expr(
      pointer_type, span, hir::HirGlobalAddress{var_name, base_type});
  const LocalId temp = add_local(interner_.intern("$global$" + std::to_string(match_counter_++)),
                                 pointer_type, false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{temp, address}));
  hir::HirPlace place{
      temp, {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
  for (std::size_t i = path.size() - consumed; i > 0; --i) {
    const ast::Expr* node = path[i - 1];
    const TypeId current = place_type(place);
    if (node->kind == ast::NodeKind::Field) {
      const auto& field = static_cast<const ast::FieldExpr&>(*node);
      if (types_.kind(current) != TypeKind::Struct &&
          types_.kind(current) != TypeKind::Union &&
          types_.kind(current) != TypeKind::Class) {
        error(node->span, DiagId::SemaTypeMismatch,
              "field access requires a struct, union, or class");
        return std::nullopt;
      }
      const TypeInfo& info = types_.info(current);
      std::optional<std::uint32_t> field_index;
      for (std::size_t i = 0; i < info.fields.size(); ++i) {
        if (info.fields[i].name == interner_.view(field.field)) {
          field_index = static_cast<std::uint32_t>(i);
          break;
        }
      }
      if (!field_index.has_value()) {
        error(node->span, DiagId::SemaUnknownName,
              "type '" + type_name(current) + "' has no field '" +
                  std::string(interner_.view(field.field)) + "'");
        return std::nullopt;
      }
      place.projections.push_back(hir::HirProjection{
          hir::HirProjection::Kind::Field, HirExprId{}, *field_index});
      continue;
    }
    const auto& index = static_cast<const ast::IndexExpr&>(*node);
    const HirExprId index_value = build_index(*index.index, node->span);
    if (types_.is_pointer(current)) {
      place.projections.push_back(hir::HirProjection{
          hir::HirProjection::Kind::PtrIndex, index_value, 0});
    } else if (types_.kind(current) == TypeKind::Array ||
               types_.is_dynamic_array(current)) {
      place.projections.push_back(hir::HirProjection{
          hir::HirProjection::Kind::Index, index_value, 0});
    } else {
      error(node->span, DiagId::SemaTypeMismatch,
            "global subscript requires an array or pointer");
      return std::nullopt;
    }
  }
  return place;
}

std::optional<hir::HirPlace> HirBuilder::resolve_place(const ast::Expr& target) {
  if (target.kind == ast::NodeKind::Paren) {
    return resolve_place(*static_cast<const ast::ParenExpr&>(target).inner);
  }
  if (target.kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(target);
    const auto local = find_local(identifier.name);
    if (local) {
      if (const auto checked = checked_ref_bindings_.find(local->value());
          checked != checked_ref_bindings_.end()) {
        // Scoped payload refs re-check the active tag at every use (S03.5.R05/R06).
        pending_stmts_.push_back(unit_.add_stmt(
            target.span,
            hir::HirTagCheck{checked->second.first, checked->second.second}));
      }
      if (current_->locals[local->value()].is_ref) {
        return hir::HirPlace{
            *local, {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
      }
      return hir::HirPlace{*local, {}};
    }
    // Implicit `this.field` inside a struct or class method.
    if (current_this_.valid() && (types_.is_struct(current_method_owner_) ||
                                  types_.is_class(current_method_owner_))) {
      if (active_captures_ != nullptr) captured_this_ = true;
      const TypeInfo& info = types_.info(current_method_owner_);
      for (std::size_t i = 0; i < info.fields.size(); ++i) {
        if (info.fields[i].name == interner_.view(identifier.name)) {
          return hir::HirPlace{
              current_this_,
              {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0},
               hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{},
                                  static_cast<std::uint32_t>(i)}}};
        }
      }
    }
    bool visible_constant = false;
    if (const auto found = manifest_symbols_.find(identifier.name);
        found != manifest_symbols_.end()) {
      for (const ManifestSymbol& symbol : found->second) {
        if (can_see(symbol.unit, symbol.visibility)) visible_constant = true;
      }
    }
    if (visible_constant) {
      // The value path reports ambiguity; a failed quiet lookup means the name was already
      // diagnosed, so stop instead of recursing through `build_expr`.
      if (!find_manifest(identifier.name, target.span, false).has_value()) {
        return std::nullopt;
      }
      const HirExprId value = build_expr(target, TypeId{});
      const TypeId type = unit_.expr(value).type;
      const LocalId temp = add_local(
          interner_.intern("$const" + std::to_string(match_counter_++)), type, false,
          true, target.span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(target.span, hir::HirLocalDecl{temp, value}));
      return hir::HirPlace{temp, {}};
    }
    error(target.span, DiagId::SemaUnknownName,
          "unknown name '" + std::string(interner_.view(identifier.name)) + "'");
    return std::nullopt;
  }
  if (target.kind == ast::NodeKind::This) {
    if (!current_this_.valid()) {
      error(target.span, DiagId::SemaUnsupported,
            current_method_is_static_ ? "'this' is not available in a static method"
                                      : "'this' is only valid in methods");
      return std::nullopt;
    }
    if (active_captures_ != nullptr) captured_this_ = true;
    if (current_this_.value() < current_->locals.size() &&
        types_.is_class(current_->locals[current_this_.value()].type)) {
      return hir::HirPlace{current_this_, {}};
    }
    return hir::HirPlace{current_this_,
                         {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
  }
  if (target.kind == ast::NodeKind::Unary) {
    const auto& unary = static_cast<const ast::UnaryExpr&>(target);
    if (unary.op != UnaryOp::Deref) {
      error(target.span, DiagId::SemaUnsupported,
            "this unary expression is not a valid assignment target");
      return std::nullopt;
    }
    if (unsafe_depth_ == 0) {
      error(target.span, DiagId::SemaUnsafeRequired,
            "dereferencing a pointer requires an 'unsafe' block");
    }
    // `*this` is the receiver value: `this.field`/`this[i]` already dereference the
    // receiver pointer, so an explicit deref adds no projection.
    if (unary.operand->kind == ast::NodeKind::This && current_this_.valid() &&
        current_this_.value() < current_->locals.size() &&
        types_.is_pointer(current_->locals[current_this_.value()].type)) {
      return hir::HirPlace{current_this_,
                           {hir::HirProjection{hir::HirProjection::Kind::Deref,
                                               HirExprId{}, 0}}};
    }
    std::optional<hir::HirPlace> pointer;
    if (place_capable_expr(*unary.operand)) {
      pointer = resolve_place(*unary.operand);
    }
    if (!pointer) {
      // An rvalue pointer (`*(&p)`, `*f()`): materialize it into a temporary place.
      const HirExprId value = build_expr(*unary.operand, TypeId{});
      if (!value.valid()) return std::nullopt;
      const TypeId pointer_type = unit_.expr(value).type;
      if (!types_.is_pointer(pointer_type) &&
          types_.kind(pointer_type) != TypeKind::Array) {
        error(target.span, DiagId::SemaTypeMismatch, "'*' requires a pointer operand");
        return std::nullopt;
      }
      const LocalId temp = add_local(
          interner_.intern("$tmp_deref" + std::to_string(match_counter_++)),
          pointer_type, false, true, target.span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(target.span, hir::HirLocalDecl{temp, value}));
      pointer = hir::HirPlace{temp, {}};
    }
    const TypeId pointer_type = place_type(*pointer);
    if (!types_.is_pointer(pointer_type)) {
      error(target.span, DiagId::SemaTypeMismatch, "'*' requires a pointer operand");
      return std::nullopt;
    }
    pointer->projections.push_back(
        hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
    return pointer;
  }
  if (target.kind == ast::NodeKind::Index) {
    const auto& index = static_cast<const ast::IndexExpr&>(target);
    std::optional<hir::HirPlace> base;
    if (place_capable_expr(*index.base)) base = resolve_place(*index.base);
    if (!base) {
      // `(new T[n])[i]` and similar rvalue bases: materialize the value into a statement
      // temporary so the subscript has a place to project from.
      const HirExprId value = build_expr(*index.base, TypeId{});
      if (!value.valid()) return std::nullopt;
      const TypeId base_type = unit_.expr(value).type;
      if (types_.is_error(base_type) ||
          (!types_.is_dynamic_array(base_type) &&
           types_.kind(base_type) != TypeKind::Array &&
           !types_.is_pointer(base_type))) {
        error(target.span, DiagId::SemaTypeMismatch,
              "indexing a value that is neither an array nor a pointer");
        return std::nullopt;
      }
      const LocalId temp = add_local(
          interner_.intern("$tmp_index" + std::to_string(match_counter_++)), base_type,
          false, false, target.span, false);
      pending_stmts_.push_back(unit_.add_stmt(
          target.span,
          hir::HirLocalDecl{temp, materialize_copy(value, target.span)}));
      base = hir::HirPlace{temp, {}};
    }
    // Built-in arrays take exactly one subscript per bracket (`a[i][j]`); multiple
    // subscripts in one bracket are reserved for a user `operator[](isize, isize)`.
    if (!index.extra_indices.empty()) {
      error(target.span, DiagId::SemaUnsupported,
            "built-in arrays take one subscript per bracket; write 'a[i][j]'");
      return std::nullopt;
    }
    const auto append_index = [&](const ast::Expr& subscript,
                                  std::optional<hir::HirPlace>& place) -> bool {
      const TypeId current = place_type(*place);
      if (is_string_type(current)) {
        error(target.span, DiagId::SemaConstAssignment,
              "String is immutable; its bytes cannot be assigned");
        return false;
      }
      if (types_.kind(current) == TypeKind::Array ||
          types_.is_dynamic_array(current)) {
        place->projections.push_back(hir::HirProjection{
            hir::HirProjection::Kind::Index, build_index(subscript, target.span), 0});
        return true;
      }
      if (types_.is_pointer(current)) {
        if (unsafe_depth_ == 0) {
          error(target.span, DiagId::SemaUnsafeRequired,
                "indexing a pointer requires an 'unsafe' block");
        }
        place->projections.push_back(hir::HirProjection{
            hir::HirProjection::Kind::PtrIndex, build_index(subscript, target.span), 0});
        return true;
      }
      error(target.span, DiagId::SemaTypeMismatch,
            "indexing a value that is neither an array nor a pointer");
      return false;
    };
    if (!append_index(*index.index, base)) return std::nullopt;
    return base;
  }
  if (target.kind == ast::NodeKind::Field) {
    const auto& field = static_cast<const ast::FieldExpr&>(target);
    std::optional<hir::HirPlace> base;
    TypeId struct_type = types_.error_type();
    if (field.arrow) {
      hir::HirPlace pointer_place;
      TypeId pointer_type = types_.error_type();
      if (field.base->kind == ast::NodeKind::This) {
        if (!current_this_.valid()) {
          error(target.span, DiagId::SemaUnsupported,
                current_method_is_static_ ? "'this' is not available in a static method"
                                          : "'this' is only valid in methods");
          return std::nullopt;
        }
        pointer_place = hir::HirPlace{current_this_, {}};
        pointer_type = current_->locals[current_this_.value()].type;
      } else {
        std::optional<hir::HirPlace> resolved = materialize_place(*field.base);
        if (!resolved) return std::nullopt;
        pointer_place = *resolved;
        pointer_type = place_type(pointer_place);
      }
      if (!types_.is_pointer(pointer_type)) {
        error(target.span, DiagId::SemaTypeMismatch, "'->' requires a pointer on the left");
        return std::nullopt;
      }
      // `->` dereferences a raw pointer. The method receiver (`this->…`) is the one safe
      // pointer here; every other pointer dereference needs an `unsafe` block.
      if (field.base->kind != ast::NodeKind::This && unsafe_depth_ == 0) {
        error(target.span, DiagId::SemaUnsafeRequired,
              "dereferencing a pointer with '->' requires an 'unsafe' block");
      }
      struct_type = types_.info(pointer_type).element;
      if (!types_.is_struct(struct_type)) {
        error(target.span, DiagId::SemaTypeMismatch, "'->' requires a pointer to a struct");
        return std::nullopt;
      }
      pointer_place.projections.push_back(
          hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
      base = pointer_place;
    } else {
      if (field.base->kind == ast::NodeKind::Call ||
          field.base->kind == ast::NodeKind::Index) {
        bool ref_handled = false;
        base = resolve_ref_assignment_place(*field.base, target.span,
                                            &ref_handled, false);
        if (!base.has_value() && ref_handled) return std::nullopt;
      }
      if (!base.has_value()) base = materialize_place(*field.base);
      if (!base) return std::nullopt;
      struct_type = place_type(*base);
      const TypeKind base_kind = types_.kind(struct_type);
      if (base_kind == TypeKind::Class) {
        // Class handles access their heap object through an implicit, checked deref.
        base->projections.push_back(
            hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
      } else if (base_kind != TypeKind::Struct && base_kind != TypeKind::Union) {
        error(target.span, DiagId::SemaTypeMismatch,
              "field access on a value that is not a struct, union, or class");
        return std::nullopt;
      }
    }

    const TypeInfo& info = types_.info(struct_type);
    std::optional<std::uint32_t> index;
    for (std::size_t i = 0; i < info.fields.size(); ++i) {
      if (info.fields[i].name == interner_.view(field.field)) {
        index = static_cast<std::uint32_t>(i);
        break;
      }
    }
    if (!index) {
      error(target.span, DiagId::SemaUnknownName,
            "struct '" + std::string(types_.name(struct_type)) + "' has no field '" +
                std::string(interner_.view(field.field)) + "'");
      return std::nullopt;
    }
    if (info.fields[*index].is_private && current_method_owner_ != struct_type) {
      error(target.span, DiagId::SemaPrivateAccess,
            "field '" + std::string(interner_.view(field.field)) + "' of '" +
                std::string(types_.name(struct_type)) + "' is private");
    }
    base->projections.push_back(hir::HirProjection{hir::HirProjection::Kind::Field,
                                                   HirExprId{}, *index});
    return base;
  }
  error(target.span, DiagId::SemaUnsupported, "this place expression is not implemented yet");
  return std::nullopt;
}

hir::HirPlace HirBuilder::compound_write_place(hir::HirPlace* place, Span span) {
  hir::HirPlace write = *place;
  const auto materialize = [&](HirExprId& read_index, HirExprId& write_index) {
    if (!read_index.valid()) return;
    const TypeId index_type = unit_.expr(read_index).type;
    const LocalId temp =
        add_local(interner_.intern("$idx"), index_type, false, false, span, false);
    pending_stmts_.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{temp, {}}, read_index}));
    const auto read = [&]() {
      return unit_.add_expr(index_type, span,
                            hir::HirPlaceRead{hir::HirPlace{temp, {}}});
    };
    read_index = read();
    write_index = read();
  };
  for (std::size_t i = 0; i < place->projections.size(); ++i) {
    hir::HirProjection& projection = place->projections[i];
    if (projection.kind != hir::HirProjection::Kind::Index &&
        projection.kind != hir::HirProjection::Kind::PtrIndex) {
      continue;
    }
    materialize(projection.index, write.projections[i].index);
  }
  return write;
}

HirStmtId HirBuilder::build_assignment(const ast::AssignStmt& assign) {
  if (assign.target == nullptr) return {};
  // S06.2.R01.1: `this` is the implicit receiver and cannot be rebound.
  if (assign.target->kind == ast::NodeKind::This) {
    error(assign.span, DiagId::SemaUnsupported, "cannot assign to 'this'");
    return {};
  }
  if (!place_capable_expr(*assign.target) &&
      assign.target->kind != ast::NodeKind::Call) {
    error(assign.span, DiagId::SemaTypeMismatch,
          "left side of assignment is not an assignable place");
    return {};
  }
  if (assign.target->kind == ast::NodeKind::Identifier &&
      assign.op != ast::AssignOp::Assign) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(*assign.target);
    if (!find_local(identifier.name)) {
      if (const auto external = find_extern_var(identifier.name, assign.span);
          external.has_value()) {
        if (unsafe_depth_ == 0) {
          error(assign.span, DiagId::SemaUnsafeRequired,
                "writing a global variable requires an 'unsafe' block");
        }
        const TypeId type = external->type;
        const BinaryOp op = *compound_op(assign.op);
        HirExprId lhs = unit_.add_expr(type, assign.span,
                                       hir::HirExternRead{external->symbol});
        HirExprId rhs = build_expr(*assign.value, TypeId{});
        const TypeId rhs_type = unit_.expr(rhs).type;
        TypeId lhs_type = type;
        const bool pointer_arithmetic =
            types_.is_pointer(lhs_type) &&
            (op == BinaryOp::Add || op == BinaryOp::Subtract) &&
            types_.is_integer(rhs_type);
        if (!pointer_arithmetic && lhs_type != rhs_type) {
          if (convert_to(rhs, lhs_type)) {
          } else if (convert_to(lhs, rhs_type)) {
            lhs_type = unit_.expr(lhs).type;
          } else {
            error(assign.span, DiagId::SemaTypeMismatch,
                  "operand types do not match");
            return {};
          }
        }
        const HirExprId combined = unit_.add_expr(
            lhs_type, assign.span, hir::HirBinary{op, lhs, rhs});
        return unit_.add_stmt(
            assign.span,
            hir::HirExternStore{external->symbol, type, combined});
      }
    }
  }
  if (assign.target->kind == ast::NodeKind::Identifier &&
      assign.op == ast::AssignOp::Assign) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(*assign.target);
    if (!find_local(identifier.name)) {
      if (const auto external = find_extern_var(identifier.name, assign.span);
          external.has_value()) {
        if (unsafe_depth_ == 0) {
          error(assign.span, DiagId::SemaUnsafeRequired,
                "writing a global variable requires an 'unsafe' block");
        }
        const HirExprId value = build_expr(*assign.value, external->type);
        const EscapeOrigins origins = expr_origins(value);
        if (origins.frame) {
          error(assign.span, DiagId::SemaUnsupported,
                "a ref capture of a function-local cannot escape into a global");
        }
        note_escape(origins);
        return unit_.add_stmt(
            assign.span, hir::HirExternStore{external->symbol, external->type, value});
      }
    }
  }
  bool ref_target_handled = false;
  std::optional<hir::HirPlace> place =
      build_global_place(*assign.target, assign.span);
  if (!place.has_value()) {
    place = resolve_ref_assignment_place(*assign.target, assign.span,
                                         &ref_target_handled);
  }
  if (ref_target_handled && !place) return {};
  if (!ref_target_handled && assign.target->kind == ast::NodeKind::Call) {
    error(assign.span, DiagId::SemaTypeMismatch,
          "cannot assign to a call that does not return a ref");
    return {};
  }
  if (!place) {
    const bool simple_local_assign =
        assign.op == ast::AssignOp::Assign &&
        assign.target->kind == ast::NodeKind::Identifier;
    const bool saved_allow_moved = allow_moved_place_;
    allow_moved_place_ = simple_local_assign;
    place = resolve_place(*assign.target);
    allow_moved_place_ = saved_allow_moved;
    if (!place) return {};
  }
  if (place->projections.empty() && current_func_id_.valid() &&
      readonly_locals_[current_func_id_.value()].contains(place->local.value())) {
    error(assign.span, DiagId::SemaConstAssignment, "the for-in index is read-only");
    return {};
  }
  if (assign.op != ast::AssignOp::Assign) check_moved_place(*place, assign.span);
  if (current_method_is_const_ && place->local == current_this_) {
    error(assign.span, DiagId::SemaConstMethod,
          "cannot modify fields in a const method");
  }
  const TypeId target_type = place_type(*place);
  if (types_.is_const(target_type)) {
    error(assign.span, DiagId::SemaConstAssignment,
          "cannot assign to a const value");
    return {};
  }
  check_const_field_write(*place, assign.span);
  const hir::HirLocal& local_info = current_->locals[place->local.value()];
  if (local_info.is_const) {
    error(assign.span, DiagId::SemaConstAssignment,
          "cannot assign to const local '" +
              std::string(interner_.view(local_info.name)) + "'");
  }

  if (assign.op != ast::AssignOp::Assign &&
      (types_.is_struct(target_type) || types_.is_class(target_type))) {
    const char* symbol = assign_symbol(assign.op);
    const std::optional<BinaryOp> base = assign_binary(assign.op);
    if (symbol != nullptr && base.has_value()) {
      hir::HirPlace write_place = compound_write_place(&*place, assign.span);
      const HirExprId value = build_expr(*assign.value, TypeId{});
      const TypeId value_type = unit_.expr(value).type;
      const std::vector<FuncId> direct = matching_operators(
          target_type, interner_.intern(symbol), value_type, true);
      if (direct.size() > 1) {
        error(assign.span, DiagId::SemaTypeMismatch,
              "call to operator '" + std::string(symbol) + "' is ambiguous");
        return {};
      }
      if (direct.size() == 1) {
        const HirExprId call = build_operator_call(
            direct.front(), *place, HirExprId{}, value, true, assign.span);
        return unit_.add_stmt(assign.span, hir::HirExprStmt{call});
      }
      const char* base_symbol = binary_symbol(*base);
      const HirExprId lhs_value = unit_.add_expr(
          target_type, assign.target->span, hir::HirPlaceRead{*place});
      const auto derived = build_static_binary(*place, lhs_value, std::nullopt, value,
                                               *base, assign.span);
      if (derived.has_value()) {
        HirExprId combined = *derived;
        if (types_.is_error(unit_.expr(combined).type)) return {};
        if (!convert_to(combined, target_type)) {
          error(assign.span, DiagId::SemaTypeMismatch,
                "operator '" + std::string(base_symbol) +
                    "' result cannot be assigned back to '" +
                    std::string(types_.name(target_type)) + "'");
          return {};
        }
        if (const auto hook = hook_for(target_type, false, true)) {
          const HirExprId slot = unit_.add_expr(types_.pointer_to(target_type),
                                                assign.span, hir::HirAddressOf{write_place});
          const HirExprId argument = ref_argument(combined, *hook, assign.span);
          const HirExprId call = unit_.add_expr(
              types_.void_type(), assign.span, hir::HirCall{*hook, {slot, argument}});
          note_call_arguments(*hook, 0, {slot, argument}, assign.span);
          return unit_.add_stmt(assign.span, hir::HirExprStmt{call});
        }
        return unit_.add_stmt(assign.span, hir::HirAssign{write_place, combined});
      }
      error(assign.span, DiagId::SemaTypeMismatch,
            "no matching operator '" + std::string(symbol) + "' for '" +
                std::string(types_.name(target_type)) + "'");
      return {};
    }
  }

  if (assign.op == ast::AssignOp::Assign) {
    if (types_.kind(target_type) == TypeKind::Array) {
      // C array semantics: no whole-array assignment; copy with `std.mem.copy` or per element.
      error(assign.span, DiagId::SemaUnsupported,
            "a static array cannot be assigned as a whole; assign elements or use "
            "'std.mem.copy'");
      return {};
    }
    HirExprId value = build_expr(*assign.value, target_type);
    if (const auto* move = std::get_if<hir::HirMove>(&unit_.expr(value).data);
        move != nullptr && same_place(move->place, *place)) {
      error(assign.span, DiagId::SemaUnsupported, "cannot move a value into itself");
      return {};
    }
    if (types_.is_struct(target_type) && types_.info(target_type).is_nocopy &&
        std::holds_alternative<hir::HirPlaceRead>(unit_.expr(value).data) &&
        !move_exprs_.contains(value.value())) {
      error(assign.span, DiagId::SemaUnsupported,
            "cannot copy a value of a nocopy type");
      return {};
    }
    const EscapeOrigins origins = expr_origins(value);
    if (place->projections.empty()) {
      merge_origins(place->local, origins);
    } else if (!origins.empty()) {
      if (origins.frame && aliases_caller_storage(*place)) {
        error(assign.span, DiagId::SemaUnsupported,
              "a ref capture of a function-local cannot escape into caller-owned storage");
      }
      // Writing through a caller-owned handle/pointer stores into storage that outlives
      // the call; writing into a local aggregate keeps the borrow local to this frame.
      // A constructor's `this` is neither: the object is not reachable until it is returned,
      // and the constructed value inherits the arguments' origins at the call site.
      const bool constructing =
          current_is_constructor() && place->local == current_this_;
      if (!constructing && aliases_caller_storage(*place)) {
        note_escape(origins);
      } else {
        merge_origins(place->local, origins);
      }
    }
    const bool from_lvalue =
        std::holds_alternative<hir::HirPlaceRead>(unit_.expr(value).data);
    clear_moved_place(place_key(*place));
    if (place->projections.empty()) initialized_locals_.insert(place->local.value());
    bool value_from_place = from_lvalue;
    bool moving = from_lvalue && move_exprs_.contains(value.value());
    if (types_.is_struct(target_type) && !from_lvalue &&
        unit_.expr(value).type == target_type &&
        (hook_for(target_type, true, true).has_value() ||
         hook_for(target_type, false, true).has_value())) {
      // A prvalue of the destination type is a temporary: materialize it once and assign
      // from that place, preferring the move hook so the old value is released exactly once.
      const LocalId temp = add_local(interner_.intern("$tmp_assign_value"), target_type,
                                     false, false, assign.span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(assign.span, hir::HirLocalDecl{temp, value}));
      value = unit_.add_expr(target_type, assign.span,
                             hir::HirPlaceRead{hir::HirPlace{temp, {}}});
      value_from_place = true;
      moving = hook_for(target_type, true, true).has_value();
    }
    if (types_.is_struct(target_type) && value_from_place &&
        unit_.expr(value).type == target_type) {
      if (const auto hook = hook_for(target_type, moving, true)) {
        const HirExprId slot = unit_.add_expr(types_.pointer_to(target_type), assign.span,
                                              hir::HirAddressOf{*place});
        const HirExprId argument = ref_argument(value, *hook, assign.span);
        const HirExprId call = unit_.add_expr(types_.void_type(), assign.span,
                                              hir::HirCall{*hook, {slot, argument}});
        note_call_arguments(*hook, 0, {slot, argument}, assign.span);
        const HirStmtId call_stmt = unit_.add_stmt(assign.span, hir::HirExprStmt{call});
        if (moving) {
          // The move assignment consumed the source; leave it as a zeroed shell.
          if (const auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
            const HirStmtId clear = unit_.add_stmt(
                assign.span,
                hir::HirAssign{read->place, zero_expr(target_type, assign.span)});
            return unit_.add_stmt(assign.span,
                                  hir::HirStmtGroup{{call_stmt, clear}});
          }
        }
        return call_stmt;
      }
    }
    return unit_.add_stmt(assign.span, hir::HirAssign{*place, value});
  }

  // A compound assignment reads and writes the place, and HIR is a tree: index expressions
  // are materialized once, then referenced by two distinct read nodes.
  hir::HirPlace write_place = compound_write_place(&*place, assign.span);

  const BinaryOp op = *compound_op(assign.op);
  HirExprId lhs = unit_.add_expr(target_type, assign.target->span, hir::HirPlaceRead{*place});
  HirExprId rhs = build_expr(*assign.value, TypeId{});
  TypeId lhs_type = target_type;
  const TypeId rhs_type = unit_.expr(rhs).type;
  const bool pointer_arithmetic =
      types_.is_pointer(lhs_type) && (op == BinaryOp::Add || op == BinaryOp::Subtract);
  if (pointer_arithmetic) {
    if (!types_.is_integer(rhs_type)) {
      error(assign.span, DiagId::SemaInvalidOperand,
            "pointer arithmetic requires an integer operand");
    }
  } else if (lhs_type != rhs_type) {
    if (convert_to(rhs, lhs_type)) {
      // rhs now has the local's type
    } else if (convert_to(lhs, rhs_type)) {
      lhs_type = unit_.expr(lhs).type;
    } else {
      error(assign.span, DiagId::SemaTypeMismatch,
            "operand types do not match: '" + type_name(lhs_type) + "' and '" +
                type_name(rhs_type) + "'");
      lhs_type = types_.error_type();
    }
  }

  const bool allowed = pointer_arithmetic ||
                       (is_arithmetic(op) ? types_.is_numeric(lhs_type)
                                          : types_.is_integer(lhs_type)) ||
                       types_.is_error(lhs_type);
  if (!allowed) {
    error(assign.span, DiagId::SemaInvalidOperand,
          "compound assignment operand type is not allowed");
  }
  const HirExprId combined = unit_.add_expr(
      types_.is_error(lhs_type) ? types_.error_type() : lhs_type, assign.span,
      hir::HirBinary{op, lhs, rhs});
  const HirExprId value = coerce(combined, target_type, assign.span);
  return unit_.add_stmt(assign.span, hir::HirAssign{write_place, value});
}



HirStmtId HirBuilder::borrow_guard(TypeId owner, const hir::HirPlace& source,
                                   bool by_reference, Span span) {
  if (!by_reference) return {};
  if (!types_.is_class(owner) && !types_.is_dynamic_array(owner)) return {};
  const LocalId guard = add_local(
      interner_.intern("$borrow" + std::to_string(match_counter_++)), owner, false,
      false, span, false);
  // The declaration puts the guard in the loop's block scope so every exit path releases
  // it; the acquire statement itself performs the retain + count increment.
  const HirStmtId declare =
      unit_.add_stmt(span, hir::HirLocalDecl{guard, zero_expr(owner, span)});
  const HirStmtId acquire = unit_.add_stmt(span, hir::HirBorrowAcquire{guard, source});
  return unit_.add_stmt(span, hir::HirStmtGroup{{declare, acquire}});
}

HirStmtId HirBuilder::build_for_in_cursor(const ast::ForInStmt& for_in,
                                          const hir::HirPlace& iterable,
                                          TypeId owner) {
  const Span span = for_in.span;
  const auto receiver = [&](TypeId type, const hir::HirPlace& place) {
    return types_.is_class(type)
               ? unit_.add_expr(type, span, hir::HirPlaceRead{place})
               : unit_.add_expr(types_.pointer_to(type), span,
                                hir::HirAddressOf{place});
  };
  TypeId cursor_type = owner;
  hir::HirPlace cursor_place = iterable;
  HirStmtId cursor_init{};
  const auto iterator = find_method(owner, interner_.intern("iterator"));
  if (iterator.has_value()) {
    const hir::HirFunction& fn = unit_.function(*iterator);
    std::vector<HirExprId> args{receiver(owner, iterable)};
    note_call_arguments(*iterator, 0, args, span);
    const HirExprId call = unit_.add_expr(
        fn.return_type, span, hir::HirCall{*iterator, std::move(args)});
    cursor_type = fn.return_type;
    const LocalId temp = add_local(
        interner_.intern("$cursor" + std::to_string(match_counter_++)), cursor_type,
        false, false, span, false);
    cursor_init = unit_.add_stmt(span, hir::HirLocalDecl{temp, call});
    cursor_place = hir::HirPlace{temp, {}};
  }
  const auto next = find_method(cursor_type, interner_.intern("next"));
  const auto current = find_method(cursor_type, interner_.intern("current"));
  if (!next.has_value() || !current.has_value()) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for-in cursor requires next() and current()");
    return {};
  }
  if (for_in.index_name.valid()) {
    error(for_in.iterable->span, DiagId::SemaUnsupported,
          "a cursor for-in has no index binding");
  }
  const hir::HirFunction& next_fn = unit_.function(*next);
  const hir::HirFunction& current_fn = unit_.function(*current);
  if (next_fn.return_type != types_.bool_type()) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "cursor next() must return bool");
    return {};
  }
  const TypeId element = current_fn.returns_ref &&
                                 types_.is_pointer(current_fn.return_type)
                             ? types_.info(current_fn.return_type).element
                             : current_fn.return_type;
  if (types_.is_void(element) || types_.is_error(element)) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "cursor current() has no element type");
    return {};
  }
  if (for_in.by_reference && !current_fn.returns_ref) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for ref requires cursor current() to return ref");
    return {};
  }
  if (for_in.by_move && !current_fn.returns_ref) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for move requires cursor current() to return ref");
    return {};
  }
  const TypeId value_type =
      for_in.by_reference ? types_.pointer_to(element) : element;
  const std::optional<FuncId> hooked_move =
      for_in.by_move && types_.is_struct(element) ? hook_for(element, true, true)
                                                  : std::nullopt;
  if (for_in.by_move && types_.is_struct(element) && !hooked_move.has_value()) {
    error(span, DiagId::SemaUnsupported,
          "for move over a hook-bearing struct requires a move assignment");
  }
  const std::optional<LocalId> previous_value = find_local(for_in.value_name);
  const LocalId value_local = add_local(for_in.value_name, value_type, false,
                                        for_in.is_const_ref, span,
                                        for_in.by_reference);
  scope_[for_in.value_name] = value_local;

  hir::HirBlock body_block;
  std::vector<HirExprId> current_args{receiver(cursor_type, cursor_place)};
  note_call_arguments(*current, 0, current_args, span);
  HirExprId element_value = unit_.add_expr(
      current_fn.return_type, span,
      hir::HirCall{*current, std::move(current_args)});
  if (for_in.by_move) {
    const bool handle_move = types_.is_class(element) ||
                             types_.is_interface_value(element) ||
                             types_.is_delegate(element) ||
                             types_.is_dynamic_array(element) ||
                             types_.is_weak(element);
    const LocalId pointer_local = add_local(
        interner_.intern("$move_cur" + std::to_string(match_counter_++)),
        current_fn.return_type, false, false, span, false);
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{pointer_local, element_value}));
    const hir::HirPlace move_place{
        pointer_local,
        {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
    if (hooked_move.has_value()) {
      const HirExprId slot = unit_.add_expr(
          types_.pointer_to(element), span,
          hir::HirAddressOf{hir::HirPlace{value_local, {}}});
      const HirExprId source = unit_.add_expr(
          element, span, hir::HirPlaceRead{move_place});
      const HirExprId argument = ref_argument(source, *hooked_move, span);
      const HirExprId call = unit_.add_expr(
          types_.void_type(), span, hir::HirCall{*hooked_move, {slot, argument}});
      note_call_arguments(*hooked_move, 0, {slot, argument}, span);
      body_block.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      element_value = HirExprId{};
    } else {
      element_value =
          handle_move
              ? unit_.add_expr(element, span, hir::HirMove{move_place})
              : unit_.add_expr(element, span, hir::HirPlaceRead{move_place});
    }
  } else if (!for_in.by_reference) {
    element_value = read_ref_result(element_value, span);
  }
  if (element_value.valid()) {
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{value_local, {}}, element_value}));
  }
  ++loop_depth_;
  ++control_depth_;
  ++move_barrier_depth_;
  if (for_in.body != nullptr) {
    for (const ast::Stmt* statement : for_in.body->stmts) {
      const HirStmtId id = build_stmt(*statement);
      if (id.valid()) body_block.stmts.push_back(id);
    }
  }
  --move_barrier_depth_;
  --control_depth_;
  --loop_depth_;
  const HirStmtId body = unit_.add_stmt(span, std::move(body_block));
  if (previous_value.has_value()) {
    scope_[for_in.value_name] = *previous_value;
  } else {
    scope_.erase(for_in.value_name);
  }

  std::vector<HirExprId> next_args{receiver(cursor_type, cursor_place)};
  note_call_arguments(*next, 0, next_args, span);
  const HirExprId condition = unit_.add_expr(
      types_.bool_type(), span, hir::HirCall{*next, std::move(next_args)});
  hir::HirBlock outer;
  if (const HirStmtId guard = borrow_guard(owner, iterable, for_in.by_reference, span);
      guard.valid()) {
    outer.stmts.push_back(guard);
  }
  if (hooked_move.has_value()) {
    outer.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{value_local, zero_expr(element, span)}));
  } else {
    outer.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{value_local, zero_expr(value_type, span)}));
  }
  if (cursor_init.valid()) outer.stmts.push_back(cursor_init);
  if (outer.stmts.empty()) {
    return unit_.add_stmt(span,
                          hir::HirFor{HirStmtId{}, condition, HirStmtId{}, body});
  }
  outer.stmts.push_back(unit_.add_stmt(
      span, hir::HirFor{HirStmtId{}, condition, HirStmtId{}, body}));
  return unit_.add_stmt(span, std::move(outer));
}

HirStmtId HirBuilder::build_for_in_container(const ast::ForInStmt& for_in,
                                             const hir::HirPlace& iterable,
                                             TypeId owner) {
  const TypeId isize = types_.isize_type();
  const Span span = for_in.span;
  const auto integer = [&](std::uint64_t value, TypeId type) {
    return unit_.add_expr(type, span, hir::HirIntLiteral{value});
  };
  const auto read = [&](LocalId local, TypeId type) {
    return unit_.add_expr(type, span, hir::HirPlaceRead{hir::HirPlace{local, {}}});
  };
  const auto length_method = find_method(owner, interner_.intern("length"));
  if (!length_method.has_value()) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for-in container requires a length() method");
    return {};
  }
  const std::vector<FuncId> index_ops =
      matching_operators(owner, interner_.intern("[]"), isize, true);
  if (index_ops.size() != 1) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          index_ops.empty() ? "for-in container requires operator[](isize)"
                            : "container operator[](isize) is ambiguous");
    return {};
  }
  const hir::HirFunction& index_fn = unit_.function(index_ops.front());
  if (for_in.by_reference && !index_fn.returns_ref) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for ref requires a container operator[](isize) that returns ref");
    return {};
  }
  if (for_in.by_move && !index_fn.returns_ref) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for move requires a container operator[](isize) that returns ref");
    return {};
  }
  const TypeId index_return = index_fn.return_type;
  const TypeId element =
      index_fn.returns_ref && types_.is_pointer(index_return)
          ? types_.info(index_return).element
          : index_return;
  if (types_.is_void(element) || types_.is_error(element)) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "container operator[] has no element type");
    return {};
  }
  const TypeId value_type =
      for_in.by_reference ? types_.pointer_to(element) : element;

  const HirExprId stride =
      for_in.step != nullptr ? build_index(*for_in.step, span) : integer(1, isize);
  const std::optional<LocalId> previous_value = find_local(for_in.value_name);
  const std::optional<LocalId> previous_index =
      for_in.index_name.valid() ? find_local(for_in.index_name) : std::nullopt;

  const std::string hidden_name = "$citer" + std::to_string(match_counter_++);
  const LocalId hidden_index =
      add_local(interner_.intern(hidden_name), isize, false, false, span);
  const LocalId hidden_length =
      add_local(interner_.intern(hidden_name + "len"), isize, false, false, span);
  const LocalId value_local = add_local(for_in.value_name, value_type, false,
                                        for_in.is_const_ref, span,
                                        for_in.by_reference);
  scope_[for_in.value_name] = value_local;
  LocalId index_local;
  if (for_in.index_name.valid()) {
    index_local = add_local(for_in.index_name, isize, false, false, span);
    readonly_locals_[current_func_id_.value()].insert(index_local.value());
    scope_[for_in.index_name] = index_local;
  }

  const auto receiver = [&]() {
    return types_.is_class(owner)
               ? unit_.add_expr(owner, span, hir::HirPlaceRead{iterable})
               : unit_.add_expr(types_.pointer_to(owner), span,
                                hir::HirAddressOf{iterable});
  };
  const hir::HirFunction& length_fn = unit_.function(*length_method);
  const TypeId length_result = length_fn.return_type;
  std::vector<HirExprId> length_args{receiver()};
  note_call_arguments(*length_method, 0, length_args, span);
  HirExprId length_value = unit_.add_expr(
      length_result, span,
      hir::HirCall{*length_method, std::move(length_args)});
  if (length_result != isize) {
    if (types_.is_integer(length_result)) {
      length_value = unit_.add_expr(isize, span, hir::HirCast{length_value});
    } else {
      error(for_in.iterable->span, DiagId::SemaTypeMismatch,
            "container length() must return an integer");
      return {};
    }
  }
  const HirStmtId length_init =
      unit_.add_stmt(span, hir::HirAssign{hir::HirPlace{hidden_length, {}}, length_value});

  std::vector<HirExprId> index_args{receiver(), read(hidden_index, isize)};
  note_call_arguments(index_ops.front(), 0, index_args, span);
  HirExprId element_value = unit_.add_expr(
      index_return, span, hir::HirCall{index_ops.front(), std::move(index_args)});
  const std::optional<FuncId> hooked_move =
      for_in.by_move && types_.is_struct(element)
          ? hook_for(element, true, true)
          : std::nullopt;
  if (for_in.by_move && types_.is_struct(element) && !hooked_move.has_value()) {
    error(span, DiagId::SemaUnsupported,
          "for move over a hook-bearing struct requires a move assignment");
  }
  hir::HirBlock body_block;
  if (for_in.by_move) {
    const bool handle_move = types_.is_class(element) ||
                             types_.is_interface_value(element) ||
                             types_.is_delegate(element) ||
                             types_.is_dynamic_array(element) ||
                             types_.is_weak(element);
    const LocalId pointer_local = add_local(
        interner_.intern("$move_elem" + std::to_string(match_counter_++)),
        index_return, false, false, span, false);
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{pointer_local, element_value}));
    const hir::HirPlace move_place{
        pointer_local,
        {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
    if (hooked_move.has_value()) {
      const HirExprId slot = unit_.add_expr(
          types_.pointer_to(element), span,
          hir::HirAddressOf{hir::HirPlace{value_local, {}}});
      const HirExprId source = unit_.add_expr(
          element, span, hir::HirPlaceRead{move_place});
      const HirExprId argument = ref_argument(source, *hooked_move, span);
      const HirExprId call = unit_.add_expr(
          types_.void_type(), span, hir::HirCall{*hooked_move, {slot, argument}});
      note_call_arguments(*hooked_move, 0, {slot, argument}, span);
      body_block.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      element_value = HirExprId{};
    } else {
      element_value =
          handle_move
              ? unit_.add_expr(element, span, hir::HirMove{move_place})
              : unit_.add_expr(element, span, hir::HirPlaceRead{move_place});
    }
  } else if (!for_in.by_reference) {
    element_value = read_ref_result(element_value, span);
  }

  if (element_value.valid()) {
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{value_local, {}}, element_value}));
  }
  if (index_local.valid()) {
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{index_local, {}}, read(hidden_index, isize)}));
  }
  ++loop_depth_;
  ++control_depth_;
  ++move_barrier_depth_;
  if (for_in.body != nullptr) {
    for (const ast::Stmt* statement : for_in.body->stmts) {
      const HirStmtId id = build_stmt(*statement);
      if (id.valid()) body_block.stmts.push_back(id);
    }
  }
  --move_barrier_depth_;
  --control_depth_;
  --loop_depth_;
  const HirStmtId body = unit_.add_stmt(span, std::move(body_block));

  if (previous_value.has_value()) {
    scope_[for_in.value_name] = *previous_value;
  } else {
    scope_.erase(for_in.value_name);
  }
  if (for_in.index_name.valid()) {
    if (previous_index.has_value()) {
      scope_[for_in.index_name] = *previous_index;
    } else {
      scope_.erase(for_in.index_name);
    }
  }

  const HirExprId zero = integer(0, isize);
  const HirStmtId index_init = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden_index, {}}, zero});
  hir::HirStmtGroup init_block;
  init_block.stmts.push_back(length_init);
  init_block.stmts.push_back(index_init);
  const HirStmtId init = unit_.add_stmt(span, std::move(init_block));
  const HirExprId condition = unit_.add_expr(
      types_.bool_type(), span,
      hir::HirBinary{BinaryOp::Less, read(hidden_index, isize),
                     read(hidden_length, isize)});
  const HirExprId next_index = unit_.add_expr(
      isize, span,
      hir::HirBinary{BinaryOp::Add, read(hidden_index, isize), stride});
  const HirStmtId step = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden_index, {}}, next_index});
  hir::HirBlock outer;
  if (const HirStmtId guard = borrow_guard(owner, iterable, for_in.by_reference, span);
      guard.valid()) {
    outer.stmts.push_back(guard);
  }
  if (hooked_move.has_value()) {
    outer.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{value_local, zero_expr(element, span)}));
  } else {
    outer.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{value_local, zero_expr(value_type, span)}));
  }
  outer.stmts.push_back(unit_.add_stmt(
      span, hir::HirFor{init, condition, step, body}));
  return unit_.add_stmt(span, std::move(outer));
}

HirStmtId HirBuilder::build_for_in_range(const ast::ForInStmt& for_in) {
  const Span span = for_in.span;
  if (for_in.by_reference) {
    error(span, DiagId::SemaUnsupported, "a range for-in cannot bind by reference");
    return {};
  }
  HirExprId begin = build_expr(*for_in.iterable, TypeId{});
  HirExprId end = build_expr(*for_in.range_end, TypeId{});
  const TypeId value_type = unit_.expr(begin).type;
  if (!types_.is_integer(value_type)) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "a range for-in requires integer bounds");
    return {};
  }
  if (unit_.expr(end).type != value_type && !convert_to(end, value_type)) {
    error(for_in.range_end->span, DiagId::SemaTypeMismatch,
          "range bounds must have the same integer type");
    return {};
  }
  HirExprId stride =
      for_in.step != nullptr ? build_expr(*for_in.step, value_type)
                             : unit_.add_expr(value_type, span, hir::HirIntLiteral{1});
  if (unit_.expr(stride).type != value_type && !convert_to(stride, value_type)) {
    error(for_in.step->span, DiagId::SemaTypeMismatch,
          "range step must match the bound type");
    return {};
  }
  std::int64_t step_value = 1;
  if (for_in.step != nullptr) {
    const auto constant = eval_manifest(*for_in.step);
    if (!constant.has_value() || constant->kind != ManifestConstant::Kind::Integer) {
      error(for_in.step->span, DiagId::SemaTypeMismatch,
            "range step must be an integer constant");
      return {};
    }
    step_value = constant->integer;
    if (step_value == 0) {
      error(for_in.step->span, DiagId::SemaLiteralRange,
            "range step must be non-zero");
      return {};
    }
  }
  const Span step_span = for_in.step != nullptr ? for_in.step->span : span;
  const bool signed_range = types_.is_signed_integer(value_type);
  if (step_value < 0 && !signed_range) {
    error(step_span, DiagId::SemaTypeMismatch,
          "an unsigned range cannot use a negative step");
    return {};
  }
  const int step_bits = static_cast<int>(types_.info(value_type).bits);
  if (signed_range) {
    const std::int64_t minimum =
        step_bits >= 64 ? std::numeric_limits<std::int64_t>::min()
                        : -(std::int64_t{1} << (step_bits - 1));
    const std::int64_t maximum =
        step_bits >= 64 ? std::numeric_limits<std::int64_t>::max()
                        : (std::int64_t{1} << (step_bits - 1)) - 1;
    if (step_value < minimum || step_value > maximum) {
      error(step_span, DiagId::SemaLiteralRange,
            "range step is outside the range type's representable limits");
      return {};
    }
  } else {
    const std::uint64_t maximum =
        step_bits >= 64 ? std::numeric_limits<std::uint64_t>::max()
                        : (std::uint64_t{1} << step_bits) - 1;
    if (static_cast<std::uint64_t>(step_value) > maximum) {
      error(step_span, DiagId::SemaLiteralRange,
            "range step is outside the range type's representable limits");
      return {};
    }
  }
  const bool reverse = step_value < 0;
  const auto read = [&](LocalId local) {
    return unit_.add_expr(value_type, span, hir::HirPlaceRead{hir::HirPlace{local, {}}});
  };
  const std::optional<LocalId> previous_value = find_local(for_in.value_name);
  const std::optional<LocalId> previous_index =
      for_in.index_name.valid() ? find_local(for_in.index_name) : std::nullopt;
  const std::string hidden_name = "$range" + std::to_string(match_counter_++);
  const LocalId hidden = add_local(interner_.intern(hidden_name), value_type, false,
                                   false, span);
  const LocalId value_local =
      add_local(for_in.value_name, value_type, false, false, span);
  scope_[for_in.value_name] = value_local;
  LocalId index_local;
  LocalId counter_local;
  if (for_in.index_name.valid()) {
    index_local = add_local(for_in.index_name, types_.isize_type(), false, false, span);
    readonly_locals_[current_func_id_.value()].insert(index_local.value());
    counter_local = add_local(interner_.intern(hidden_name + "n"),
                               types_.isize_type(), false, false, span);
    scope_[for_in.index_name] = index_local;
  }
  hir::HirBlock body_block;
  body_block.stmts.push_back(unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{value_local, {}}, read(hidden)}));
  if (index_local.valid()) {
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{
                  hir::HirPlace{index_local, {}},
                  unit_.add_expr(types_.isize_type(), span,
                                 hir::HirPlaceRead{hir::HirPlace{counter_local, {}}})}));
  }
  ++loop_depth_;
  ++control_depth_;
  ++move_barrier_depth_;
  if (for_in.body != nullptr) {
    for (const ast::Stmt* statement : for_in.body->stmts) {
      const HirStmtId id = build_stmt(*statement);
      if (id.valid()) body_block.stmts.push_back(id);
    }
  }
  --move_barrier_depth_;
  --control_depth_;
  --loop_depth_;
  const HirStmtId body = unit_.add_stmt(span, std::move(body_block));
  if (previous_value.has_value()) {
    scope_[for_in.value_name] = *previous_value;
  } else {
    scope_.erase(for_in.value_name);
  }
  if (for_in.index_name.valid()) {
    if (previous_index.has_value()) {
      scope_[for_in.index_name] = *previous_index;
    } else {
      scope_.erase(for_in.index_name);
    }
  }
  HirStmtId init = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden, {}}, begin});
  if (index_local.valid()) {
    const HirStmtId counter_init = unit_.add_stmt(
        span,
        hir::HirAssign{hir::HirPlace{counter_local, {}},
                       unit_.add_expr(types_.isize_type(), span,
                                      hir::HirIntLiteral{0})});
    init = unit_.add_stmt(span, hir::HirStmtGroup{{init, counter_init}});
  }
  const HirExprId condition = unit_.add_expr(
      types_.bool_type(), span,
      hir::HirBinary{
          reverse ? (for_in.range_inclusive ? BinaryOp::GreaterEqual : BinaryOp::Greater)
                  : (for_in.range_inclusive ? BinaryOp::LessEqual : BinaryOp::Less),
          read(hidden), end});
  const HirExprId next = unit_.add_expr(
      value_type, span, hir::HirBinary{BinaryOp::Add, read(hidden), stride});
  HirStmtId step = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden, {}}, next});
  if (index_local.valid()) {
    const HirExprId counter = unit_.add_expr(
        types_.isize_type(), span,
        hir::HirPlaceRead{hir::HirPlace{counter_local, {}}});
    const HirExprId counter_next = unit_.add_expr(
        types_.isize_type(), span,
        hir::HirBinary{BinaryOp::Add, counter,
                       unit_.add_expr(types_.isize_type(), span,
                                      hir::HirIntLiteral{1})});
    const HirStmtId counter_step = unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{counter_local, {}}, counter_next});
    step = unit_.add_stmt(span, hir::HirStmtGroup{{step, counter_step}});
  }
  // The induction variable is updated by the loop's step block, which also runs after
  // a continue. Stop there before a signed or unsigned addition can wrap.
  const int integer_bits = static_cast<int>(types_.info(value_type).bits);
  HirExprId would_overflow;
  if (step_value > 0) {
    std::uint64_t threshold = 0;
    if (signed_range) {
      const std::int64_t maximum =
          integer_bits >= 64 ? std::numeric_limits<std::int64_t>::max()
                             : (std::int64_t{1} << (integer_bits - 1)) - 1;
      const std::int64_t minimum =
          integer_bits >= 64 ? std::numeric_limits<std::int64_t>::min()
                             : -(std::int64_t{1} << (integer_bits - 1));
      const std::uint64_t span =
          static_cast<std::uint64_t>(maximum) - static_cast<std::uint64_t>(minimum);
      threshold = static_cast<std::uint64_t>(step_value) > span
                      ? static_cast<std::uint64_t>(minimum - 1)
                      : static_cast<std::uint64_t>(maximum - step_value);
    } else {
      const std::uint64_t maximum =
          integer_bits >= 64 ? std::numeric_limits<std::uint64_t>::max()
                             : (std::uint64_t{1} << integer_bits) - 1;
      threshold = maximum - static_cast<std::uint64_t>(step_value);
    }
    would_overflow = unit_.add_expr(
        types_.bool_type(), span,
        hir::HirBinary{BinaryOp::Greater, read(hidden),
                       unit_.add_expr(value_type, span, hir::HirIntLiteral{threshold})});
  } else {
    const std::int64_t minimum =
        integer_bits >= 64 ? std::numeric_limits<std::int64_t>::min()
                           : -(std::int64_t{1} << (integer_bits - 1));
    const std::int64_t threshold = minimum - step_value;
    would_overflow = unit_.add_expr(
        types_.bool_type(), span,
        hir::HirBinary{BinaryOp::Less, read(hidden),
                       unit_.add_expr(value_type, span,
                                      hir::HirIntLiteral{static_cast<std::uint64_t>(
                                          threshold)})});
  }
  if (index_local.valid()) {
    const HirExprId counter = unit_.add_expr(
        types_.isize_type(), span,
        hir::HirPlaceRead{hir::HirPlace{counter_local, {}}});
    const HirExprId counter_at_max = unit_.add_expr(
        types_.bool_type(), span,
        hir::HirBinary{BinaryOp::Equal, counter,
                       unit_.add_expr(types_.isize_type(), span,
                                      hir::HirIntLiteral{static_cast<std::uint64_t>(
                                          std::numeric_limits<std::int64_t>::max())})});
    would_overflow = unit_.add_expr(
        types_.bool_type(), span,
        hir::HirBinary{BinaryOp::LogicalOr, would_overflow, counter_at_max});
  }
  const HirStmtId stop = unit_.add_stmt(span, hir::HirBreak{});
  step = unit_.add_stmt(span, hir::HirIf{would_overflow, stop, step});
  hir::HirBlock outer;
  outer.stmts.push_back(unit_.add_stmt(
      span, hir::HirFor{init, condition, step, body}));
  return unit_.add_stmt(span, std::move(outer));
}

HirStmtId HirBuilder::build_for_in(const ast::ForInStmt& for_in) {
  if (for_in.range_end != nullptr) return build_for_in_range(for_in);
  std::optional<hir::HirPlace> iterable =
      place_capable_expr(*for_in.iterable)
          ? resolve_place(*for_in.iterable)
          : materialize_place(*for_in.iterable);
  if (!iterable) return {};
  check_moved_place(*iterable, for_in.span);
  const TypeId array_type = place_type(*iterable);
  const bool dynamic = types_.is_dynamic_array(array_type);
  const bool const_sequence =
      types_.is_const(array_type) ||
      ((dynamic || types_.kind(array_type) == TypeKind::Array) &&
       types_.is_const(types_.info(array_type).element)) ||
      (iterable->projections.empty() && iterable->local.valid() &&
       current_->locals[iterable->local.value()].is_const);
  if (for_in.by_reference && !for_in.is_const_ref && const_sequence) {
    // A const sequence binds only through `for const ref` (05 S05.2.R04.4).
    error(for_in.iterable->span, DiagId::SemaConstAssignment,
          "'for ref' cannot bind a const sequence; use 'for const ref'");
  }
  if (types_.kind(array_type) != TypeKind::Array && !dynamic) {
    if (types_.is_struct(array_type) || types_.is_class(array_type)) {
      const bool has_next =
          find_method(array_type, interner_.intern("next")).has_value();
      const bool has_current =
          find_method(array_type, interner_.intern("current")).has_value();
      const bool has_iterator =
          find_method(array_type, interner_.intern("iterator")).has_value();
      if (has_iterator || (has_next && has_current)) {
        return build_for_in_cursor(for_in, *iterable, array_type);
      }
      return build_for_in_container(for_in, *iterable, array_type);
    }
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for-in requires an array, a dynamic array, or a container with length()/operator[] or next()/current()");
    return {};
  }
  const TypeInfo& array = types_.info(array_type);
  const TypeId element_type = array.element;
  if (types_.kind(element_type) == TypeKind::Array && !for_in.by_reference) {
    // Static arrays are not copyable (C semantics), so a row binds only by reference.
    error(for_in.iterable->span, DiagId::SemaUnsupported,
          "an array element of type '" + std::string(types_.name(element_type)) +
              "' cannot be copied; iterate with 'for ref " +
              std::string(interner_.view(for_in.value_name)) + " in ...'");
    return {};
  }
  const TypeId isize = types_.isize_type();
  const Span span = for_in.span;
  const auto integer = [&](std::uint64_t value, TypeId type) {
    return unit_.add_expr(type, span, hir::HirIntLiteral{value});
  };
  const auto read = [&](LocalId local, TypeId type) {
    return unit_.add_expr(type, span, hir::HirPlaceRead{hir::HirPlace{local, {}}});
  };

  // The step expression is evaluated in the enclosing scope, before the bindings.
  const HirExprId stride =
      for_in.step != nullptr ? build_index(*for_in.step, span) : integer(1, isize);

  const std::optional<LocalId> previous_value = find_local(for_in.value_name);
  const std::optional<LocalId> previous_index =
      for_in.index_name.valid() ? find_local(for_in.index_name) : std::nullopt;

  const std::string hidden_name = "$iter" + std::to_string(match_counter_++);
  const LocalId hidden_index =
      add_local(interner_.intern(hidden_name), isize, false, false, span);
  LocalId hidden_length;
  HirStmtId length_init{};
  if (dynamic) {
    hidden_length = add_local(interner_.intern(hidden_name + "len"), isize, false,
                              false, span);
    const HirExprId iterable_value = unit_.add_expr(
        array_type, span, hir::HirPlaceRead{*iterable});
    length_init = unit_.add_stmt(
        span, hir::HirAssign{
                  hir::HirPlace{hidden_length, {}},
                  unit_.add_expr(isize, span,
                                 hir::HirDynamicLength{iterable_value})});
  }
  const TypeId value_type =
      for_in.by_reference ? types_.pointer_to(element_type) : element_type;
  const std::optional<FuncId> hooked_move =
      for_in.by_move && types_.is_struct(element_type)
          ? hook_for(element_type, true, true)
          : std::nullopt;
  if (for_in.by_move && types_.kind(element_type) == TypeKind::Array) {
    error(span, DiagId::SemaUnsupported,
          "a static array element cannot be moved; iterate with 'for ref'");
  }
  if (for_in.by_move && types_.is_struct(element_type) &&
      !hooked_move.has_value()) {
    error(span, DiagId::SemaUnsupported,
          "for move over a hook-bearing struct requires a move assignment");
  }
  const LocalId value_local =
      add_local(for_in.value_name, value_type, false, for_in.is_const_ref, span,
                for_in.by_reference);
  if (type_carries_delegate(element_type)) {
    if (const auto found = origins_.find(iterable->local.value());
        found != origins_.end()) {
      merge_origins(value_local, found->second);
    }
  }
  scope_[for_in.value_name] = value_local;
  LocalId index_local;
  if (for_in.index_name.valid()) {
    index_local = add_local(for_in.index_name, isize, false, false, span);
    readonly_locals_[current_func_id_.value()].insert(index_local.value());
    scope_[for_in.index_name] = index_local;
  }

  hir::HirBlock body_block;
  hir::HirPlace element_place = *iterable;
  element_place.projections.push_back(hir::HirProjection{
      hir::HirProjection::Kind::Index, read(hidden_index, isize), 0});
  HirExprId element_value;
  if (for_in.by_reference) {
    element_value = unit_.add_expr(value_type, span, hir::HirAddressOf{element_place});
  } else if (hooked_move.has_value()) {
    const HirExprId slot = unit_.add_expr(
        types_.pointer_to(element_type), span,
        hir::HirAddressOf{hir::HirPlace{value_local, {}}});
    const HirExprId source = unit_.add_expr(
        element_type, span, hir::HirPlaceRead{element_place});
    const HirExprId argument = ref_argument(source, *hooked_move, span);
    const HirExprId call = unit_.add_expr(
        types_.void_type(), span, hir::HirCall{*hooked_move, {slot, argument}});
    note_call_arguments(*hooked_move, 0, {slot, argument}, span);
    body_block.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
    element_value = HirExprId{};
  } else if (for_in.by_move) {
    const bool handle_move = types_.is_class(element_type) ||
                             types_.is_interface_value(element_type) ||
                             types_.is_delegate(element_type) ||
                             types_.is_dynamic_array(element_type) ||
                             types_.is_weak(element_type);
    if (types_.is_struct(element_type) &&
        hook_for(element_type, true, false).has_value()) {
      error(span, DiagId::SemaUnsupported,
            "for move over hook-bearing structs is not supported yet");
    }
    element_value =
        handle_move
            ? unit_.add_expr(element_type, span, hir::HirMove{element_place})
            : unit_.add_expr(element_type, span,
                             hir::HirPlaceRead{element_place});
  } else {
    element_value = unit_.add_expr(element_type, span,
                                   hir::HirPlaceRead{element_place});
  }
  if (element_value.valid()) {
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{value_local, {}}, element_value}));
  }
  if (index_local.valid()) {
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{index_local, {}}, read(hidden_index, isize)}));
  }
  ++loop_depth_;
  ++control_depth_;
  ++move_barrier_depth_;
  if (for_in.body != nullptr) {
    for (const ast::Stmt* statement : for_in.body->stmts) {
      const HirStmtId id = build_stmt(*statement);
      if (id.valid()) body_block.stmts.push_back(id);
    }
  }
  --move_barrier_depth_;
  --control_depth_;
  --loop_depth_;
  const HirStmtId body = unit_.add_stmt(span, std::move(body_block));

  // Loop bindings are scoped to the loop body.
  if (previous_value.has_value()) {
    scope_[for_in.value_name] = *previous_value;
  } else {
    scope_.erase(for_in.value_name);
  }
  if (for_in.index_name.valid()) {
    if (previous_index.has_value()) {
      scope_[for_in.index_name] = *previous_index;
    } else {
      scope_.erase(for_in.index_name);
    }
  }

  const HirStmtId index_init = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden_index, {}}, integer(0, isize)});
  HirStmtId init = index_init;
  if (dynamic) {
    hir::HirStmtGroup init_block;
    init_block.stmts.push_back(length_init);
    init_block.stmts.push_back(index_init);
    init = unit_.add_stmt(span, std::move(init_block));
  }
  const HirExprId condition =
      unit_.add_expr(types_.bool_type(), span,
                     hir::HirBinary{BinaryOp::Less, read(hidden_index, isize),
                                    dynamic ? read(hidden_length, isize)
                                            : integer(array.length, isize)});
  const HirExprId sum = unit_.add_expr(
      isize, span, hir::HirBinary{BinaryOp::Add, read(hidden_index, isize), stride});
  const HirStmtId step = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden_index, {}}, sum});

  hir::HirBlock outer;
  if (const HirStmtId guard =
          borrow_guard(array_type, *iterable, dynamic && for_in.by_reference, span);
      guard.valid()) {
    outer.stmts.push_back(guard);
  }
  if (hooked_move.has_value()) {
    outer.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{value_local, zero_expr(element_type, span)}));
  } else {
    // The binding owns a value-copied element; declare it in the loop block so the
    // block-end drop releases it even when the loop never runs.
    outer.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{value_local, zero_expr(value_type, span)}));
  }
  outer.stmts.push_back(unit_.add_stmt(span, hir::HirFor{init, condition, step, body}));
  return unit_.add_stmt(span, std::move(outer));
}

HirStmtId HirBuilder::build_variant_guarded_match(
    const ast::Expr* scrutinee_expr, const std::vector<ast::MatchArmAst>& arms, Span span,
    HirExprId scrutinee, TypeId type, LocalId result_local, TypeId result_type) {
  const TypeInfo& info = types_.info(type);
  bool has_ref_payload = false;
  for (const ast::MatchArmAst& arm : arms) {
    if (arm.pattern == nullptr || arm.pattern->kind != ast::NodeKind::Call) continue;
    const auto& call = static_cast<const ast::CallExpr&>(*arm.pattern);
    for (const ast::Expr* argument : call.args) {
      if (argument->kind == ast::NodeKind::BindingRefExpr) has_ref_payload = true;
    }
  }
  std::optional<hir::HirPlace> ref_scrutinee;
  if (has_ref_payload) {
    if (place_capable_expr(*scrutinee_expr)) {
      ref_scrutinee = resolve_place(*scrutinee_expr);
    }
    if (!ref_scrutinee.has_value()) {
      const bool moved_scrutinee =
          scrutinee_expr->kind == ast::NodeKind::Unary &&
          static_cast<const ast::UnaryExpr&>(*scrutinee_expr).op == ast::UnaryOp::Move;
      error(span, DiagId::SemaUnsupported,
            moved_scrutinee
                ? "`match move` cannot use ref bindings"
                : "a guarded variant ref binding requires an addressable scrutinee");
    }
  }
  const LocalId temp = add_local(
      interner_.intern("$match_guard" + std::to_string(match_counter_++)), type,
      false, false, span);
  const HirStmtId init =
      unit_.add_stmt(span, hir::HirLocalDecl{temp, scrutinee});
  const LocalId done_local = add_local(
      interner_.intern("$match_done" + std::to_string(match_counter_++)),
      types_.bool_type(), false, false, span);
  const auto done_value = [&]() {
    return unit_.add_expr(types_.bool_type(), span,
                          hir::HirPlaceRead{hir::HirPlace{done_local, {}}});
  };
  const auto not_done = [&]() {
    return unit_.add_expr(types_.bool_type(), span,
                          hir::HirUnary{UnaryOp::LogicalNot, done_value()});
  };
  const auto mark_done = [&]() {
    const HirExprId truth = unit_.add_expr(types_.bool_type(), span,
                                           hir::HirBoolLiteral{true});
    return unit_.add_stmt(
        span,
        hir::HirAssign{hir::HirPlace{done_local, {}}, truth});
  };
  const auto with_and = [&](HirExprId left, HirExprId right) {
    return unit_.add_expr(types_.bool_type(), span,
                          hir::HirBinary{BinaryOp::LogicalAnd, left, right});
  };
  const auto payload_place = [&](std::uint32_t alternative, std::uint32_t position) {
    return hir::HirPlace{
        temp, {hir::HirProjection{hir::HirProjection::Kind::VariantPayload,
                                  HirExprId{}, alternative, position}}};
  };
  std::vector<HirStmtId> stmts{init};
  std::unordered_set<std::uint32_t> covered_alternatives;
  bool wildcard_unguarded = false;
  {
    const HirExprId false_value = unit_.add_expr(
        types_.bool_type(), span, hir::HirBoolLiteral{false});
    stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{done_local, {}}, false_value}));
  }
  for (const ast::MatchArmAst& arm : arms) {
    if (arm.pattern == nullptr) {
      if (arm.guard == nullptr) wildcard_unguarded = true;
      HirExprId condition = not_done();
      if (arm.guard != nullptr) condition = with_and(condition, build_expr(*arm.guard, types_.bool_type()));
      const HirStmtId body =
          build_match_arm_body(arm, result_local, result_type);
      hir::HirBlock wrapped;
      if (body.valid()) wrapped.stmts.push_back(body);
      wrapped.stmts.push_back(mark_done());
      stmts.push_back(unit_.add_stmt(
          arm.span, hir::HirIf{condition,
                               unit_.add_stmt(arm.span, std::move(wrapped)),
                               HirStmtId{}}));
      continue;
    }
    const ast::Expr* base = nullptr;
    const ast::FieldExpr* field_pattern = nullptr;
    const ast::CallExpr* call_pattern = nullptr;
    InternedString alternative_name{};
    bool have_name = false;
    if (arm.pattern->kind == ast::NodeKind::Field) {
      field_pattern = static_cast<const ast::FieldExpr*>(arm.pattern);
      base = field_pattern->base;
      alternative_name = field_pattern->field;
      have_name = true;
    } else if (arm.pattern->kind == ast::NodeKind::Identifier) {
      alternative_name = static_cast<const ast::IdentifierExpr&>(*arm.pattern).name;
      have_name = true;
    } else if (arm.pattern->kind == ast::NodeKind::Call) {
      call_pattern = static_cast<const ast::CallExpr*>(arm.pattern);
      if (call_pattern->callee->kind == ast::NodeKind::Field) {
        field_pattern = static_cast<const ast::FieldExpr*>(call_pattern->callee);
        base = field_pattern->base;
        alternative_name = field_pattern->field;
        have_name = true;
      } else if (call_pattern->callee->kind == ast::NodeKind::Identifier) {
        alternative_name =
            static_cast<const ast::IdentifierExpr&>(*call_pattern->callee).name;
        have_name = true;
      }
    }
    if (!have_name) {
      error(arm.span, DiagId::SemaUnsupported,
            "variant patterns must name an alternative");
      continue;
    }
    std::optional<std::uint32_t> alternative;
    for (std::size_t a = 0; a < info.alternatives.size(); ++a) {
      if (info.alternatives[a].name == interner_.view(alternative_name)) {
        alternative = static_cast<std::uint32_t>(a);
        break;
      }
    }
    if (!alternative.has_value()) {
      error(arm.span, DiagId::SemaUnknownName,
            "variant '" + info.name + "' has no alternative '" +
                std::string(interner_.view(alternative_name)) + "'");
      continue;
    }
    if (arm.guard == nullptr) covered_alternatives.insert(*alternative);
    if (base != nullptr &&
        (base->kind == ast::NodeKind::Identifier ||
         base->kind == ast::NodeKind::TypeName)) {
      const auto pattern_type = variant_type_of_base(*base);
      if (!pattern_type.has_value() || *pattern_type != type) {
        error(arm.span, DiagId::SemaTypeMismatch,
              "variant pattern names a different variant type");
      }
    }
    const VariantAlt& alt = info.alternatives[*alternative];
    const std::size_t binding_count =
        call_pattern != nullptr ? call_pattern->args.size() : 0;
    if (binding_count != alt.payload.size()) {
      error(arm.span, DiagId::SemaArgumentCount,
            "alternative '" + alt.name + "' expects " +
                std::to_string(alt.payload.size()) + " binding(s), got " +
                std::to_string(binding_count));
    }
    const HirExprId tag = unit_.add_expr(
        types_.int_type(), arm.span,
        hir::HirPlaceRead{hir::HirPlace{
            temp, {hir::HirProjection{hir::HirProjection::Kind::VariantTag,
                                      HirExprId{}, 0, 0}}}});
    const HirExprId tag_value = unit_.add_expr(
        types_.int_type(), arm.span, hir::HirIntLiteral{*alternative});
    const HirExprId tag_equal = unit_.add_expr(
        types_.bool_type(), arm.span,
        hir::HirBinary{BinaryOp::Equal, tag, tag_value});
    HirExprId condition = with_and(not_done(), tag_equal);
    const auto saved_scope = scope_;
    const auto saved_checked = checked_ref_bindings_;
    hir::HirBlock wrapped;
    bool skip_arm = false;
    for (std::size_t bindex = 0; bindex < binding_count && bindex < alt.payload.size();
         ++bindex) {
      const ast::Expr* argument = call_pattern->args[bindex];
      InternedString binding_name{};
      bool by_ref = false;
      bool const_ref = false;
      if (argument->kind == ast::NodeKind::BindingRefExpr) {
        const auto& ref = static_cast<const ast::BindingRefExpr&>(*argument);
        binding_name = ref.name;
        by_ref = true;
        const_ref = ref.is_const_ref;
        if (!ref_scrutinee.has_value()) {
          skip_arm = true;
          break;
        }
      } else if (argument->kind == ast::NodeKind::Identifier) {
        binding_name = static_cast<const ast::IdentifierExpr&>(*argument).name;
      } else {
        error(argument->span, DiagId::SemaUnsupported,
              "variant payload bindings must be identifiers or ref bindings");
        skip_arm = true;
        break;
      }
      hir::HirPlace source_place = payload_place(
          *alternative, static_cast<std::uint32_t>(bindex));
      if (by_ref && ref_scrutinee.has_value()) {
        source_place = *ref_scrutinee;
        source_place.projections.push_back(hir::HirProjection{
            hir::HirProjection::Kind::VariantPayload, HirExprId{}, *alternative,
            static_cast<std::uint32_t>(bindex)});
      }
      const TypeId binding_type = by_ref ? types_.pointer_to(alt.payload[bindex])
                                         : alt.payload[bindex];
      const LocalId local = add_local(binding_name, binding_type, false, const_ref,
                                      argument->span, by_ref);
      if (by_ref && ref_scrutinee.has_value()) {
        checked_ref_bindings_[local.value()] = {*ref_scrutinee, *alternative};
      }
      scope_[binding_name] = local;
      const HirExprId value =
          by_ref
              ? unit_.add_expr(binding_type, argument->span,
                               hir::HirAddressOf{source_place})
              : unit_.add_expr(binding_type, argument->span,
                               hir::HirPlaceRead{source_place});
      wrapped.stmts.push_back(
          unit_.add_stmt(argument->span, hir::HirLocalDecl{local, value}));
    }
    if (skip_arm) {
      scope_ = saved_scope;
      checked_ref_bindings_ = saved_checked;
      continue;
    }
    const HirStmtId body =
        build_match_arm_body(arm, result_local, result_type);
    if (arm.guard != nullptr) {
      const HirExprId guard = build_expr(*arm.guard, types_.bool_type());
      hir::HirBlock guarded;
      if (body.valid()) guarded.stmts.push_back(body);
      guarded.stmts.push_back(mark_done());
      wrapped.stmts.push_back(unit_.add_stmt(
          arm.span, hir::HirIf{guard,
                               unit_.add_stmt(arm.span, std::move(guarded)),
                               HirStmtId{}}));
    } else {
      if (body.valid()) wrapped.stmts.push_back(body);
      wrapped.stmts.push_back(mark_done());
    }
    scope_ = saved_scope;
    checked_ref_bindings_ = saved_checked;
    stmts.push_back(unit_.add_stmt(
        arm.span, hir::HirIf{condition,
                             unit_.add_stmt(arm.span, std::move(wrapped)),
                             HirStmtId{}}));
  }
  if (!wildcard_unguarded) {
    std::string missing;
    for (std::size_t a = 0; a < info.alternatives.size(); ++a) {
      if (covered_alternatives.contains(static_cast<std::uint32_t>(a))) continue;
      if (!missing.empty()) missing += ", ";
      missing += info.alternatives[a].name;
    }
    if (!missing.empty()) {
      error(span, DiagId::SemaNonExhaustive,
            "match on '" + info.name + "' is missing: " + missing);
    }
  }
  hir::HirBlock block;
  block.stmts = std::move(stmts);
  return unit_.add_stmt(span, std::move(block));
}

HirStmtId HirBuilder::build_is_pattern_if(const ast::IfStmt& statement) {
  const auto& is_expr = static_cast<const ast::IsExpr&>(*statement.condition);
  const HirExprId value = build_expr(*is_expr.value, TypeId{});
  const TypeId from = unit_.expr(value).type;

  // Variant alternative form: `v is Some(x)`.
  std::optional<std::uint32_t> alternative;
  if (types_.is_variant(from) && is_expr.type != nullptr &&
      is_expr.type->kind == ast::NodeKind::NamedType) {
    const auto& named = static_cast<const ast::NamedType&>(*is_expr.type);
    const std::string_view name = interner_.view(named.name);
    const TypeInfo& info = types_.info(from);
    for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
      if (info.alternatives[i].name == name) {
        alternative = static_cast<std::uint32_t>(i);
        break;
      }
    }
  }

  if (alternative.has_value()) {
    const VariantAlt& alt = types_.info(from).alternatives[*alternative];
    if (is_expr.bindings.size() != alt.payload.size()) {
      error(statement.condition->span, DiagId::SemaArgumentCount,
            "'is " + alt.name + "' binds " + std::to_string(alt.payload.size()) +
                " payload value(s), got " + std::to_string(is_expr.bindings.size()));
    }
    const LocalId temp = add_local(
        interner_.intern("$tmp_is" + std::to_string(match_counter_++)), from, false, false,
        statement.condition->span, false);
    pending_stmts_.push_back(unit_.add_stmt(statement.condition->span,
                                            hir::HirLocalDecl{temp, value}));
    const auto tag_place = hir::HirPlace{
        temp, {hir::HirProjection{hir::HirProjection::Kind::VariantTag, HirExprId{}, 0}}};
    const HirExprId tag = unit_.add_expr(types_.int_type(), statement.condition->span,
                                         hir::HirPlaceRead{tag_place});
    const HirExprId alt_value = unit_.add_expr(
        types_.int_type(), statement.condition->span,
        hir::HirIntLiteral{*alternative});
    const HirExprId condition = unit_.add_expr(
        types_.bool_type(), statement.condition->span,
        hir::HirBinary{BinaryOp::Equal, tag, alt_value});
    hir::HirBlock then_block;
    const auto saved_scope = scope_;
    std::vector<std::pair<LocalId, TypeId>> owned_bindings;
    for (std::size_t b = 0;
         b < is_expr.bindings.size() && b < alt.payload.size(); ++b) {
      if (!is_expr.bindings[b].valid()) continue;
      const TypeId payload_type = alt.payload[b];
      const LocalId local = add_local(is_expr.bindings[b], payload_type, false, false,
                                      statement.condition->span, false);
      scope_[is_expr.bindings[b]] = local;
      owned_bindings.emplace_back(local, payload_type);
      const auto payload_place = hir::HirPlace{
          temp, {hir::HirProjection{hir::HirProjection::Kind::VariantPayload,
                                    HirExprId{}, *alternative,
                                    static_cast<std::uint32_t>(b)}}};
      const HirExprId read = unit_.add_expr(payload_type, statement.condition->span,
                                            hir::HirPlaceRead{payload_place});
      then_block.stmts.push_back(unit_.add_stmt(
          statement.condition->span, hir::HirLocalDecl{local, read}));
    }
    ++control_depth_;
    if (statement.then_branch != nullptr) {
      for (const ast::Stmt* child : statement.then_branch->stmts) {
        const HirStmtId id = build_stmt(*child);
        if (id.valid()) then_block.stmts.push_back(id);
      }
    }
    --control_depth_;
    // The bound payload owns a reference for the duration of the branch.
    for (const auto& [local, type] : owned_bindings) {
      then_block.stmts.push_back(unit_.add_stmt(
          statement.condition->span,
          hir::HirAssign{hir::HirPlace{local, {}}, zero_expr(type, statement.condition->span)}));
    }
    scope_ = saved_scope;
    const HirStmtId then_id =
        unit_.add_stmt(statement.condition->span, std::move(then_block));
    HirStmtId else_id;
    if (statement.else_branch != nullptr) {
      ++control_depth_;
      else_id = build_stmt(*statement.else_branch);
      --control_depth_;
    }
    return unit_.add_stmt(statement.span, hir::HirIf{condition, then_id, else_id});
  }

  // Class/interface test-and-bind: `o is C c`.
  const TypeId target =
      is_expr.type != nullptr ? lower_type(*is_expr.type) : types_.error_type();
  if (types_.is_interface_value(from) &&
      (types_.is_class(target) || types_.is_interface(target))) {
    // The value feeds both the test and the binding: materialize it once.
    const LocalId temp = add_local(
        interner_.intern("$tmp_is" + std::to_string(match_counter_++)), from, false, false,
        statement.condition->span, false);
    pending_stmts_.push_back(unit_.add_stmt(statement.condition->span,
                                            hir::HirLocalDecl{temp, value}));
    const auto read_value = [&]() {
      return unit_.add_expr(from, statement.condition->span,
                            hir::HirPlaceRead{hir::HirPlace{temp, {}}});
    };
    const HirExprId condition =
        unit_.add_expr(types_.bool_type(), statement.condition->span,
                       hir::HirDynamicIs{read_value(), target});
    hir::HirBlock then_block;
    const auto saved_scope = scope_;
    LocalId bound_local{};
    if (!is_expr.bindings.empty() && is_expr.bindings.front().valid()) {
      const LocalId local = add_local(is_expr.bindings.front(), target, false, false,
                                      statement.condition->span, false);
      bound_local = local;
      scope_[is_expr.bindings.front()] = local;
      const HirExprId bound =
          types_.is_class(target)
              ? unit_.add_expr(target, statement.condition->span,
                               hir::HirDynamicCast{read_value(), target})
              : read_value();  // an interface view is the same value
      then_block.stmts.push_back(unit_.add_stmt(
          statement.condition->span, hir::HirLocalDecl{local, bound}));
    }
    ++control_depth_;
    if (statement.then_branch != nullptr) {
      for (const ast::Stmt* child : statement.then_branch->stmts) {
        const HirStmtId id = build_stmt(*child);
        if (id.valid()) then_block.stmts.push_back(id);
      }
    }
    --control_depth_;
    if (bound_local.valid()) {
      // The narrowed view owns a reference for the duration of the branch.
      then_block.stmts.push_back(unit_.add_stmt(
          statement.condition->span,
          hir::HirAssign{hir::HirPlace{bound_local, {}},
                         zero_expr(target, statement.condition->span)}));
    }
    scope_ = saved_scope;
    const HirStmtId then_id =
        unit_.add_stmt(statement.condition->span, std::move(then_block));
    HirStmtId else_id;
    if (statement.else_branch != nullptr) {
      ++control_depth_;
      else_id = build_stmt(*statement.else_branch);
      --control_depth_;
    }
    return unit_.add_stmt(statement.span, hir::HirIf{condition, then_id, else_id});
  }

  error(statement.condition->span, DiagId::SemaUnsupported,
        "'is' bindings require a variant alternative or a class/interface target");
  return {};
}

HirStmtId HirBuilder::build_match_arm_body(const ast::MatchArmAst& arm,
                                           LocalId result_local, TypeId result_type) {
  if (!result_local.valid()) {
    return arm.body != nullptr ? build_block(*arm.body) : HirStmtId{};
  }
  if (arm.value == nullptr) return HirStmtId{};
  std::vector<HirStmtId> saved_pending = std::move(pending_stmts_);
  pending_stmts_.clear();
  HirExprId value = build_expr(*arm.value, result_type);
  std::vector<HirStmtId> local_pending = std::move(pending_stmts_);
  pending_stmts_ = std::move(saved_pending);
  if (!value.valid()) return HirStmtId{};
  hir::HirBlock block;
  block.stmts = std::move(local_pending);
  block.stmts.push_back(unit_.add_stmt(
      arm.span, hir::HirAssign{hir::HirPlace{result_local, {}}, value}));
  return unit_.add_stmt(arm.span, std::move(block));
}

HirExprId HirBuilder::build_match_expression(const ast::MatchExpr& expr,
                                             TypeId expected) {
  TypeId result_type = expected;
  if (!result_type.valid() || types_.is_error(result_type) || types_.is_void(result_type)) {
    result_type = TypeId{};
    for (const ast::MatchArmAst& arm : expr.arms) {
      if (arm.value == nullptr) continue;
      if (const auto type = guess_expr_type(*arm.value); type.has_value()) {
        result_type = *type;
        break;
      }
    }
  }
  if (!result_type.valid() || types_.is_error(result_type) || types_.is_void(result_type)) {
    error(expr.span, DiagId::SemaTypeMismatch,
          "cannot infer the type of a match expression");
    return make_error(expr.span);
  }
  const LocalId result = add_local(
      interner_.intern("$match" + std::to_string(match_counter_++)), result_type,
      false, false, expr.span, false);
  pending_stmts_.push_back(unit_.add_stmt(
      expr.span, hir::HirLocalDecl{result, zero_expr(result_type, expr.span)}));
  const HirStmtId match_statement =
      build_match(expr.scrutinee, expr.arms, expr.span, result, result_type);
  if (!match_statement.valid()) return make_error(expr.span);
  pending_stmts_.push_back(match_statement);
  return unit_.add_expr(result_type, expr.span,
                        hir::HirPlaceRead{hir::HirPlace{result, {}}});
}

HirStmtId HirBuilder::build_match(const ast::Expr* scrutinee_expr,
                                  const std::vector<ast::MatchArmAst>& input_arms, Span span,
                                  LocalId result_local, TypeId result_type) {
  HirExprId scrutinee;
  if (scrutinee_expr->kind == ast::NodeKind::This && current_this_.valid()) {
    // `this` is a pointer for value-type methods; `match this` reads the pointed-to value
    // through the same implicit dereference as member access.
    const auto place = resolve_place(*scrutinee_expr);
    if (!place.has_value()) return HirStmtId{};
    scrutinee = unit_.add_expr(place_type(*place), scrutinee_expr->span,
                               hir::HirPlaceRead{*place});
  } else {
    scrutinee = build_expr(*scrutinee_expr, TypeId{});
  }
  const TypeId type = unit_.expr(scrutinee).type;
  if (type == string_type_ && !types_.is_error(type)) {
    // `String` is a value type, not a sum or handle: matching over it is meaningless
    // (05 S05.3).
    error(span, DiagId::SemaTypeMismatch,
          "'match' requires a variant, enum, bool, integer, class, interface, or null "
          "scrutinee; 'String' is a value type");
    return HirStmtId{};
  }
  const bool variant_match = types_.is_variant(type);
  struct OrAlternative {
    std::size_t index = 0;
    std::vector<InternedString> bindings;
    std::vector<int> modes;  // 0 value, 1 ref, 2 const ref
  };
  const auto describe_or_alternative = [&](const ast::Expr& pattern)
      -> std::optional<OrAlternative> {
    const ast::Expr* base = nullptr;
    const ast::CallExpr* call = nullptr;
    InternedString alternative_name{};
    if (pattern.kind == ast::NodeKind::Field) {
      const auto& field = static_cast<const ast::FieldExpr&>(pattern);
      base = field.base;
      alternative_name = field.field;
    } else if (pattern.kind == ast::NodeKind::Identifier) {
      alternative_name = static_cast<const ast::IdentifierExpr&>(pattern).name;
    } else if (pattern.kind == ast::NodeKind::Call) {
      call = static_cast<const ast::CallExpr*>(&pattern);
      if (call->callee->kind == ast::NodeKind::Field) {
        const auto& field = static_cast<const ast::FieldExpr&>(*call->callee);
        base = field.base;
        alternative_name = field.field;
      } else if (call->callee->kind == ast::NodeKind::Identifier) {
        alternative_name =
            static_cast<const ast::IdentifierExpr&>(*call->callee).name;
      } else {
        return std::nullopt;
      }
    } else {
      return std::nullopt;
    }
    if (!alternative_name.valid()) return std::nullopt;
    if (base != nullptr) {
      if (base->kind != ast::NodeKind::Identifier &&
          base->kind != ast::NodeKind::TypeName) {
        return std::nullopt;
      }
      const auto pattern_type = variant_type_of_base(*base);
      if (!pattern_type.has_value() || *pattern_type != type) return std::nullopt;
    }
    const TypeInfo& info = types_.info(type);
    for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
      if (info.alternatives[i].name != interner_.view(alternative_name)) continue;
      OrAlternative alternative;
      alternative.index = i;
      if (call != nullptr) {
        for (const ast::Expr* argument : call->args) {
          if (argument->kind == ast::NodeKind::BindingRefExpr) {
            const auto& ref = static_cast<const ast::BindingRefExpr&>(*argument);
            alternative.bindings.push_back(ref.name);
            alternative.modes.push_back(ref.is_const_ref ? 2 : 1);
          } else if (argument->kind == ast::NodeKind::Identifier) {
            alternative.bindings.push_back(
                static_cast<const ast::IdentifierExpr&>(*argument).name);
            alternative.modes.push_back(0);
          } else {
            return std::nullopt;
          }
        }
      }
      return alternative;
    }
    return std::nullopt;
  };
  std::vector<ast::MatchArmAst> expanded_arms;
  bool any_or_pattern = false;
  for (const ast::MatchArmAst& arm : input_arms) {
    if (arm.pattern == nullptr) {
      expanded_arms.push_back(arm);
      continue;
    }
    std::vector<const ast::Expr*> alternatives;
    std::function<void(const ast::Expr*)> flatten = [&](const ast::Expr* pattern) {
      if (pattern->kind == ast::NodeKind::Binary &&
          static_cast<const ast::BinaryExpr&>(*pattern).op == BinaryOp::BitOr) {
        flatten(static_cast<const ast::BinaryExpr&>(*pattern).lhs);
        flatten(static_cast<const ast::BinaryExpr&>(*pattern).rhs);
      } else {
        alternatives.push_back(pattern);
      }
    };
    flatten(arm.pattern);
    if (alternatives.size() > 1) {
      any_or_pattern = true;
      if (variant_match) {
        std::vector<OrAlternative> described;
        bool complete = true;
        for (const ast::Expr* alternative : alternatives) {
          const auto described_one = describe_or_alternative(*alternative);
          if (!described_one.has_value()) {
            complete = false;
            break;
          }
          described.push_back(*described_one);
        }
        if (complete && !described.empty()) {
          const TypeInfo& info = types_.info(type);
          bool reported = false;
          for (std::size_t i = 0; i < described.size() && !reported; ++i) {
            for (std::size_t j = i + 1; j < described.size() && !reported; ++j) {
              if (described[i].index != described[j].index) continue;
              error(arm.span, DiagId::SemaDuplicateName,
                    "alternative `" + info.alternatives[described[i].index].name +
                        "` appears twice in one or-pattern");
              reported = true;
            }
          }
          const OrAlternative& first = described.front();
          const VariantAlt& first_alt = info.alternatives[first.index];
          if (!reported && first.bindings.size() == first_alt.payload.size()) {
            for (std::size_t i = 1; i < described.size() && !reported; ++i) {
              const OrAlternative& current = described[i];
              const VariantAlt& current_alt = info.alternatives[current.index];
              if (current.bindings.size() != current_alt.payload.size()) continue;
              if (current.bindings != first.bindings || current.modes != first.modes) {
                error(arm.span, DiagId::SemaTypeMismatch,
                      "every alternative of an or-pattern must bind the same names "
                      "in the same order with the same binding modes");
                reported = true;
                break;
              }
              for (std::size_t k = 0; k < first_alt.payload.size(); ++k) {
                if (first_alt.payload[k] == current_alt.payload[k]) continue;
                error(arm.span, DiagId::SemaTypeMismatch,
                      "or-pattern alternatives bind `" +
                          std::string(interner_.view(first.bindings[k])) +
                          "` with different types (`" + first_alt.name + "` gives `" +
                          type_name(first_alt.payload[k]) + "`, `" + current_alt.name +
                          "` gives `" + type_name(current_alt.payload[k]) + "`)");
                reported = true;
                break;
              }
            }
          }
        }
      }
    }
    for (const ast::Expr* alternative : alternatives) {
      ast::MatchArmAst copy = arm;
      copy.pattern = const_cast<ast::Expr*>(alternative);
      expanded_arms.push_back(copy);
    }
  }
  const std::vector<ast::MatchArmAst>& arm_list =
      any_or_pattern ? expanded_arms : input_arms;
  // Sealed-family coverage for class/interface scrutinees (S05.3, S09.3.R01.6).
  std::vector<TypeId> covered_classes;
  bool family_covered = false;
  bool saw_unguarded_null = false;
  bool has_range_pattern = false;
  bool has_guard = false;
  for (const ast::MatchArmAst& arm : arm_list) {
    if (arm.pattern != nullptr &&
        arm.pattern->kind == ast::NodeKind::RangePatternExpr) {
      has_range_pattern = true;
    }
    if (arm.guard != nullptr) has_guard = true;
  }
  if (has_guard && variant_match) {
    return build_variant_guarded_match(scrutinee_expr, arm_list, span, scrutinee, type, result_local, result_type);
  }
  // Empty ranges and overlapping constant/range patterns are unreachable (05 S05.2.R04.7).
  if (has_range_pattern && types_.is_integer(type)) {
    struct CoveredRange {
      std::int64_t low = 0;
      std::int64_t high = 0;
    };
    std::vector<CoveredRange> covered;
    for (const ast::MatchArmAst& arm : arm_list) {
      if (arm.pattern == nullptr) continue;
      std::int64_t low = 0;
      std::int64_t high = 0;
      std::string text;
      if (arm.pattern->kind == ast::NodeKind::RangePatternExpr) {
        const auto& range = static_cast<const ast::RangePatternExpr&>(*arm.pattern);
        const auto begin = eval_manifest(*range.begin);
        const auto end = eval_manifest(*range.end);
        if (!begin.has_value() || !end.has_value() ||
            begin->kind != ManifestConstant::Kind::Integer ||
            end->kind != ManifestConstant::Kind::Integer) {
          continue;
        }
        low = begin->integer;
        high = end->integer;
        text = std::string(sources_.text(range.begin->span)) +
               (range.inclusive ? "..=" : "..") +
               std::string(sources_.text(range.end->span));
        if (!range.inclusive) {
          if (high == std::numeric_limits<std::int64_t>::min()) {
            error(arm.span, DiagId::SemaLiteralRange,
                  "match range `" + text + "` is empty");
            continue;
          }
          --high;
        }
        if (low > high) {
          error(arm.span, DiagId::SemaLiteralRange,
                "match range `" + text + "` is empty");
          continue;
        }
      } else {
        if (arm.guard != nullptr) continue;
        const auto value = eval_manifest(*arm.pattern);
        if (!value.has_value() ||
            value->kind != ManifestConstant::Kind::Integer) {
          continue;
        }
        low = value->integer;
        high = value->integer;
        text = std::to_string(low);
      }
      // A guarded range still names a reachable pattern when the guard fails, so only
      // unguarded arms cover values for overlap/unreachability.
      if (arm.guard != nullptr) continue;
      bool overlaps = false;
      for (const CoveredRange& previous : covered) {
        if (low <= previous.high && previous.low <= high) {
          overlaps = true;
          break;
        }
      }
      if (overlaps) {
        error(arm.span, DiagId::SemaDuplicateName,
              "overlapping match patterns");
        continue;
      }
      covered.push_back({low, high});
    }
  }
  const bool nullable_match = !types_.is_error(type) &&
                              (types_.is_class(type) || types_.is_interface_value(type));
  if (has_range_pattern || (has_guard && !nullable_match)) {
    if (!types_.is_error(type) && !types_.is_integer(type)) {
      error(span, DiagId::SemaTypeMismatch,
            "range patterns require an integer scrutinee");
    }
    const LocalId range_temp = add_local(
        interner_.intern("$range_match" + std::to_string(match_counter_++)), type,
        false, false, span);
    const HirStmtId range_init = unit_.add_stmt(
        span, hir::HirLocalDecl{range_temp, scrutinee});
    const auto range_value = [&]() {
      return unit_.add_expr(type, span,
                            hir::HirPlaceRead{hir::HirPlace{range_temp, {}}});
    };
    HirStmtId tail{};
    for (auto arm = arm_list.rbegin(); arm != arm_list.rend(); ++arm) {
      const bool type_pattern_arm =
          arm->pattern != nullptr &&
          arm->pattern->kind == ast::NodeKind::TypePatternExpr;
      const HirStmtId body =
          type_pattern_arm ? HirStmtId{}
                           : (build_match_arm_body(*arm, result_local, result_type));
      if (arm->pattern == nullptr) {
        tail = body;
        continue;
      }
      HirExprId condition;
      if (arm->pattern->kind == ast::NodeKind::RangePatternExpr) {
        const auto& range = static_cast<const ast::RangePatternExpr&>(*arm->pattern);
        const HirExprId begin = build_expr(*range.begin, type);
        const HirExprId end = build_expr(*range.end, type);
        const HirExprId lower = unit_.add_expr(
            types_.bool_type(), arm->span,
            hir::HirBinary{BinaryOp::GreaterEqual, range_value(), begin});
        const HirExprId upper = unit_.add_expr(
            types_.bool_type(), arm->span,
            hir::HirBinary{range.inclusive ? BinaryOp::LessEqual : BinaryOp::Less,
                           range_value(), end});
        condition = unit_.add_expr(
            types_.bool_type(), arm->span,
            hir::HirBinary{BinaryOp::LogicalAnd, lower, upper});
      } else {
        const HirExprId pattern = build_expr(*arm->pattern, type);
        condition = unit_.add_expr(
            types_.bool_type(), arm->span,
            hir::HirBinary{BinaryOp::Equal, range_value(), pattern});
      }
      if (arm->guard != nullptr) {
        const HirExprId guard = build_expr(*arm->guard, types_.bool_type());
        if (unit_.expr(guard).type != types_.bool_type()) {
          error(arm->guard->span, DiagId::SemaTypeMismatch,
                "a match guard must be bool");
        }
        condition = unit_.add_expr(
            types_.bool_type(), arm->span,
            hir::HirBinary{BinaryOp::LogicalAnd, condition, guard});
      }
      tail = unit_.add_stmt(arm->span, hir::HirIf{condition, body, tail});
    }
    return unit_.add_stmt(span, hir::HirStmtGroup{{range_init, tail}});
  }
  if (nullable_match) {
    const LocalId nullable_temp = add_local(
        interner_.intern("$nullable_match" + std::to_string(match_counter_++)), type,
        false, false, span);
    const HirStmtId nullable_init = unit_.add_stmt(
        span, hir::HirLocalDecl{nullable_temp, scrutinee});
    const LocalId done_local = add_local(
        interner_.intern("$match_done" + std::to_string(match_counter_++)),
        types_.bool_type(), false, false, span);
    const auto nullable_value = [&]() {
      return unit_.add_expr(type, span,
                            hir::HirPlaceRead{hir::HirPlace{nullable_temp, {}}});
    };
    const auto done_value = [&]() {
      return unit_.add_expr(types_.bool_type(), span,
                            hir::HirPlaceRead{hir::HirPlace{done_local, {}}});
    };
    const auto not_done = [&]() {
      return unit_.add_expr(types_.bool_type(), span,
                            hir::HirUnary{UnaryOp::LogicalNot, done_value()});
    };
    const auto mark_done = [&]() {
      const HirExprId truth = unit_.add_expr(types_.bool_type(), span,
                                             hir::HirBoolLiteral{true});
      return unit_.add_stmt(
          span,
          hir::HirAssign{hir::HirPlace{done_local, {}}, truth});
    };
    const auto with_guard = [&](const ast::Expr* guard_expr,
                                HirExprId condition) -> HirExprId {
      if (guard_expr == nullptr) return condition;
      const HirExprId guard = build_expr(*guard_expr, types_.bool_type());
      if (unit_.expr(guard).type != types_.bool_type()) {
        error(guard_expr->span, DiagId::SemaTypeMismatch,
              "a match guard must be bool");
      }
      return unit_.add_expr(
          types_.bool_type(), span,
          hir::HirBinary{BinaryOp::LogicalAnd, condition, guard});
    };
    const TypeId source_interface =
        types_.is_dynamic_interface(type) ? types_.info(type).element : type;
    std::vector<HirStmtId> nullable_stmts{nullable_init};
    {
      const HirExprId false_value = unit_.add_expr(
          types_.bool_type(), span, hir::HirBoolLiteral{false});
      nullable_stmts.push_back(unit_.add_stmt(
          span,
          hir::HirAssign{hir::HirPlace{done_local, {}}, false_value}));
    }
    bool saw_else = false;
    for (const ast::MatchArmAst& arm : arm_list) {
      if (arm.pattern == nullptr) {
        if (saw_else) {
          error(arm.span, DiagId::SemaDuplicateName, "duplicate match fallback arm");
        }
        saw_else = true;
        HirExprId condition = with_guard(arm.guard, not_done());
        const HirStmtId body =
            build_match_arm_body(arm, result_local, result_type);
        hir::HirBlock wrapped;
        if (body.valid()) wrapped.stmts.push_back(body);
        wrapped.stmts.push_back(mark_done());
        nullable_stmts.push_back(unit_.add_stmt(
            arm.span, hir::HirIf{condition,
                                 unit_.add_stmt(arm.span, std::move(wrapped)),
                                 HirStmtId{}}));
        continue;
      }
      if (arm.pattern->kind == ast::NodeKind::NullLiteral) {
        if (saw_unguarded_null && arm.guard == nullptr) {
          error(arm.span, DiagId::SemaDuplicateName, "duplicate null match arm");
        }
        if (arm.guard == nullptr) saw_unguarded_null = true;
        const HirExprId null_value =
            unit_.add_expr(type, arm.span, hir::HirNullLiteral{});
        HirExprId condition = unit_.add_expr(
            types_.bool_type(), arm.span,
            hir::HirBinary{BinaryOp::Equal, nullable_value(), null_value});
        condition = unit_.add_expr(
            types_.bool_type(), arm.span,
            hir::HirBinary{BinaryOp::LogicalAnd, not_done(), condition});
        condition = with_guard(arm.guard, condition);
        const HirStmtId body =
            build_match_arm_body(arm, result_local, result_type);
        hir::HirBlock wrapped;
        if (body.valid()) wrapped.stmts.push_back(body);
        wrapped.stmts.push_back(mark_done());
        nullable_stmts.push_back(unit_.add_stmt(
            arm.span, hir::HirIf{condition,
                                 unit_.add_stmt(arm.span, std::move(wrapped)),
                                 HirStmtId{}}));
        continue;
      }
      if (arm.pattern->kind != ast::NodeKind::TypePatternExpr) {
        error(arm.pattern->span, DiagId::SemaUnsupported,
              "class/interface match patterns only support null, type, and else");
        continue;
      }
      const auto& type_pattern =
          static_cast<const ast::TypePatternExpr&>(*arm.pattern);
      if (type_pattern.type == nullptr) continue;
      const TypeId target = lower_type(*type_pattern.type);
      if (types_.is_error(target)) continue;
      if (!types_.is_class(target) && !types_.is_interface(target)) {
        error(type_pattern.type->span, DiagId::SemaTypeMismatch,
              "a type pattern must name a class or interface");
        continue;
      }
      if (arm.guard == nullptr) {
        if (types_.is_class(target)) {
          covered_classes.push_back(target);
        } else {
          // An unguarded interface pattern covers the whole implementer family when the
          // scrutinee interface conforms to it.
          std::vector<TypeId> supers;
          collect_supers(source_interface, supers);
          if (target == source_interface ||
              std::find(supers.begin(), supers.end(), target) != supers.end()) {
            family_covered = true;
          }
        }
      }
      HirExprId type_condition;
      if (types_.is_class(type)) {
        const bool possible = types_.is_class(target)
                                  ? target == type
                                  : class_conforms(type, target);
        if (!possible) {
          type_condition = unit_.add_expr(types_.bool_type(), arm.span,
                                          hir::HirBoolLiteral{false});
        } else {
          const HirExprId null_value =
              unit_.add_expr(type, arm.span, hir::HirNullLiteral{});
          type_condition = unit_.add_expr(
              types_.bool_type(), arm.span,
              hir::HirBinary{BinaryOp::NotEqual, nullable_value(), null_value});
        }
      } else {
        if (types_.is_class(target) &&
            !class_conforms(target, source_interface)) {
          type_condition = unit_.add_expr(types_.bool_type(), arm.span,
                                          hir::HirBoolLiteral{false});
        } else {
          type_condition = unit_.add_expr(
              types_.bool_type(), arm.span,
              hir::HirDynamicIs{nullable_value(), target});
        }
      }
      HirExprId condition = unit_.add_expr(
          types_.bool_type(), arm.span,
          hir::HirBinary{BinaryOp::LogicalAnd, not_done(), type_condition});
      const auto saved_scope = scope_;
      hir::HirBlock wrapped;
      if (type_pattern.binding.valid()) {
        TypeId binding_type = target;
        HirExprId binding_value;
        if (types_.is_class(type)) {
          binding_value = nullable_value();
          if (types_.is_interface(target) && !convert_to(binding_value, target)) {
            scope_ = saved_scope;
            continue;
          }
        } else if (types_.is_class(target)) {
          binding_value = unit_.add_expr(
              target, arm.span, hir::HirDynamicCast{nullable_value(), target});
        } else {
          binding_type = types_.dynamic_interface_type(target);
          binding_value = unit_.add_expr(
              binding_type, arm.span,
              hir::HirDynamicCast{nullable_value(), target});
        }
        const LocalId binding =
            add_local(type_pattern.binding, binding_type, false, false, arm.span);
        scope_[type_pattern.binding] = binding;
        wrapped.stmts.push_back(
            unit_.add_stmt(arm.span, hir::HirLocalDecl{binding, binding_value}));
      }
      const HirStmtId body =
          build_match_arm_body(arm, result_local, result_type);
      if (arm.guard != nullptr) {
        const HirExprId guard = build_expr(*arm.guard, types_.bool_type());
        if (unit_.expr(guard).type != types_.bool_type()) {
          error(arm.guard->span, DiagId::SemaTypeMismatch,
                "a match guard must be bool");
        }
        hir::HirBlock guarded;
        if (body.valid()) guarded.stmts.push_back(body);
        guarded.stmts.push_back(mark_done());
        wrapped.stmts.push_back(unit_.add_stmt(
            arm.span, hir::HirIf{guard,
                                 unit_.add_stmt(arm.span, std::move(guarded)),
                                 HirStmtId{}}));
      } else {
        if (body.valid()) wrapped.stmts.push_back(body);
        wrapped.stmts.push_back(mark_done());
      }
      scope_ = saved_scope;
      nullable_stmts.push_back(unit_.add_stmt(
          arm.span, hir::HirIf{condition,
                               unit_.add_stmt(arm.span, std::move(wrapped)),
                               HirStmtId{}}));
    }
    // Sealed-family exhaustiveness (S05.3, S09.3.R01.6): every visible class implementer
    // plus an explicit `null` arm (or a `_` arm) must be covered. Struct implementers have
    // no dynamic values and stay out of the runtime family.
    if (types_.is_interface_value(type) && !saw_else) {
      const TypeId iface =
          types_.is_dynamic_interface(type) ? types_.info(type).element : type;
      if (!sealed_interfaces_.contains(iface.value())) {
        error(span, DiagId::SemaNonExhaustive,
              "'match' requires a '_' arm unless the scrutinee is an enum, variant, or "
              "sealed interface");
      } else {
        bool family_open = false;
        std::vector<TypeId> family;
        for (const auto& [class_value, conformed] : class_interfaces_) {
          const TypeId cls{class_value};
          if (!types_.is_class(cls)) continue;
          if (std::find(conformed.begin(), conformed.end(), iface) ==
              conformed.end()) {
            continue;
          }
          bool visible = false;
          for (const auto& [symbol_name, symbols] : type_symbols_) {
            for (const TypeSymbol& symbol : symbols) {
              if (symbol.type == cls && can_see(symbol.unit, symbol.visibility)) {
                visible = true;
              }
            }
          }
          if (!visible) {
            family_open = true;
            continue;
          }
          family.push_back(cls);
        }
        std::string missing;
        if (!family_covered) {
          for (TypeId cls : family) {
            if (std::find(covered_classes.begin(), covered_classes.end(), cls) ==
                covered_classes.end()) {
              if (!missing.empty()) missing += ", ";
              missing += std::string(types_.name(cls));
            }
          }
        }
        if (family_open) {
          error(span, DiagId::SemaNonExhaustive,
                "the sealed family of '" + std::string(types_.name(iface)) +
                    "' has non-public implementers; add a '_' arm");
        } else if (!missing.empty()) {
          error(span, DiagId::SemaNonExhaustive,
                "match on sealed '" + std::string(types_.name(iface)) +
                    "' is missing: " + missing);
        } else if (!saw_unguarded_null) {
          error(span, DiagId::SemaNonExhaustive,
                "match on sealed '" + std::string(types_.name(iface)) +
                    "' is missing 'null'");
        }
      }
    }
    hir::HirBlock nullable_block;
    nullable_block.stmts = std::move(nullable_stmts);
    return unit_.add_stmt(span, std::move(nullable_block));
  }
  if (!types_.is_error(type) && !types_.is_integer(type) && !types_.is_bool(type) &&
      !types_.is_enum(type) && !variant_match) {
    error(span, DiagId::SemaTypeMismatch,
          "'match' supports integer, bool, enum, and variant scrutinees");
  }

  const std::string temp_name = "$match" + std::to_string(match_counter_++);
  const LocalId temp =
      add_local(interner_.intern(temp_name), type, false, false, span);
  merge_origins(temp, expr_origins(scrutinee));
  bool has_ref_payload = false;
  if (variant_match) {
    for (const ast::MatchArmAst& arm : arm_list) {
      if (arm.pattern == nullptr || arm.pattern->kind != ast::NodeKind::Call) continue;
      const auto& call = static_cast<const ast::CallExpr&>(*arm.pattern);
      for (const ast::Expr* argument : call.args) {
        if (argument->kind == ast::NodeKind::BindingRefExpr) has_ref_payload = true;
      }
    }
  }
  std::optional<hir::HirPlace> ref_scrutinee;
  if (has_ref_payload) {
    if (place_capable_expr(*scrutinee_expr)) {
      ref_scrutinee = resolve_place(*scrutinee_expr);
    }
    if (!ref_scrutinee.has_value()) {
      const bool moved_scrutinee =
          scrutinee_expr->kind == ast::NodeKind::Unary &&
          static_cast<const ast::UnaryExpr&>(*scrutinee_expr).op == ast::UnaryOp::Move;
      error(span, DiagId::SemaUnsupported,
            moved_scrutinee
                ? "`match move` cannot use ref bindings"
                : "a variant ref payload binding requires an addressable scrutinee");
    }
  }

  std::vector<HirStmtId> bodies;
  std::vector<HirExprId> patterns;               // constant patterns
  std::vector<std::optional<std::uint64_t>> variant_keys;  // alternative index
  bodies.reserve(arm_list.size());
  patterns.reserve(arm_list.size());
  variant_keys.reserve(arm_list.size());
  std::optional<std::size_t> wildcard;
  std::unordered_set<std::uint64_t> seen;
  // A guarded arm does not cover its pattern for exhaustiveness (05 S05.2.R04.6).
  std::unordered_set<std::uint64_t> unguarded_seen;
  std::unordered_set<std::string> seen_enum_variants;
  const auto initial_moved = moved_places_;
  std::vector<std::unordered_set<std::string>> arm_moved;

  for (std::size_t i = 0; i < arm_list.size(); ++i) {
    const ast::MatchArmAst& arm = arm_list[i];
    if (arm.pattern == nullptr) {
      if (wildcard.has_value()) {
        error(arm.span, DiagId::SemaDuplicateName, "duplicate '_' match arm");
      } else {
        wildcard = i;
      }
      moved_places_ = initial_moved;
      ++control_depth_;
      bodies.push_back(build_match_arm_body(arm, result_local, result_type));
      --control_depth_;
      arm_moved.push_back(moved_places_);
      patterns.push_back(HirExprId{});
      variant_keys.push_back(std::nullopt);
      continue;
    }

    if (variant_match) {
      const TypeInfo& info = types_.info(type);
      std::optional<std::uint32_t> alternative;
      const ast::Expr* base = nullptr;
      const ast::FieldExpr* field_pattern = nullptr;
      const ast::CallExpr* call_pattern = nullptr;
      InternedString alternative_name{};
      bool have_name = false;
      if (arm.pattern->kind == ast::NodeKind::Field) {
        field_pattern = static_cast<const ast::FieldExpr*>(arm.pattern);
        base = field_pattern->base;
        alternative_name = field_pattern->field;
        have_name = true;
      } else if (arm.pattern->kind == ast::NodeKind::Identifier) {
        alternative_name = static_cast<const ast::IdentifierExpr&>(*arm.pattern).name;
        have_name = true;
      } else if (arm.pattern->kind == ast::NodeKind::Call) {
        call_pattern = static_cast<const ast::CallExpr*>(arm.pattern);
        if (call_pattern->callee->kind == ast::NodeKind::Field) {
          field_pattern = static_cast<const ast::FieldExpr*>(call_pattern->callee);
          base = field_pattern->base;
          alternative_name = field_pattern->field;
          have_name = true;
        } else if (call_pattern->callee->kind == ast::NodeKind::Identifier) {
          alternative_name =
              static_cast<const ast::IdentifierExpr&>(*call_pattern->callee).name;
          have_name = true;
        }
      }
      if (!have_name) {
        error(arm.span, DiagId::SemaUnsupported,
              "variant patterns must name an alternative, e.g. 'Some(x)' or 'V.Alt'");
      } else {
        bool type_ok = true;
        if (base != nullptr) {
          if (base->kind == ast::NodeKind::Identifier ||
              base->kind == ast::NodeKind::TypeName) {
            const auto pattern_type = variant_type_of_base(*base);
            if (!pattern_type.has_value() || *pattern_type != type) type_ok = false;
          }
          if (!type_ok) {
            error(arm.span, DiagId::SemaTypeMismatch,
                  "variant pattern names a different variant type");
          }
        }
        if (type_ok) {
          for (std::size_t a = 0; a < info.alternatives.size(); ++a) {
            if (info.alternatives[a].name == interner_.view(alternative_name)) {
              alternative = static_cast<std::uint32_t>(a);
              break;
            }
          }
        }
        if (type_ok && !alternative.has_value()) {
          error(arm.span, DiagId::SemaUnknownName,
                "variant '" + info.name + "' has no alternative '" +
                    std::string(interner_.view(alternative_name)) + "'");
        }
      }

      HirStmtId body{};
      if (alternative.has_value()) {
        const VariantAlt& alt = info.alternatives[*alternative];
        const std::size_t binding_count =
            call_pattern != nullptr ? call_pattern->args.size() : 0;
        if (binding_count != alt.payload.size()) {
          error(arm.span, DiagId::SemaArgumentCount,
                "alternative '" + alt.name + "' expects " +
                    std::to_string(alt.payload.size()) + " binding(s), got " +
                    std::to_string(binding_count));
        }
        std::vector<std::pair<InternedString, LocalId>> bindings;
        std::vector<HirStmtId> initializers;
        const bool scoped_bindings = binding_count > 0;
        // Capture the enclosing scope before `add_local` inserts the bindings into it.
        const auto saved_scope = scope_;
        const auto saved_checked = checked_ref_bindings_;
        if (scoped_bindings) scope_declared_.push_back({});
        for (std::size_t b = 0; b < binding_count && b < alt.payload.size(); ++b) {
          const ast::Expr* argument = call_pattern->args[b];
          InternedString binding_name{};
          bool by_ref = false;
          bool const_ref = false;
          if (argument->kind == ast::NodeKind::BindingRefExpr) {
            const auto& ref = static_cast<const ast::BindingRefExpr&>(*argument);
            binding_name = ref.name;
            by_ref = true;
            const_ref = ref.is_const_ref;
          } else if (argument->kind == ast::NodeKind::Identifier) {
            binding_name = static_cast<const ast::IdentifierExpr&>(*argument).name;
          } else {
            error(argument->span, DiagId::SemaUnsupported,
                  "variant payload bindings must be identifiers or ref bindings");
            continue;
          }
          hir::HirPlace payload_place =
              by_ref && ref_scrutinee.has_value() ? *ref_scrutinee
                                                  : hir::HirPlace{temp, {}};
          payload_place.projections.push_back(hir::HirProjection{
              hir::HirProjection::Kind::VariantPayload, HirExprId{}, *alternative,
              static_cast<std::uint32_t>(b)});
          const LocalId local = add_local(
              binding_name,
              by_ref ? types_.pointer_to(alt.payload[b]) : alt.payload[b], false,
              const_ref, argument->span, by_ref);
          if (by_ref && ref_scrutinee.has_value()) {
            checked_ref_bindings_[local.value()] = {*ref_scrutinee, *alternative};
          }
          bindings.emplace_back(binding_name, local);
          const HirExprId value =
              by_ref
                  ? unit_.add_expr(types_.pointer_to(alt.payload[b]), argument->span,
                                   hir::HirAddressOf{payload_place})
                  : unit_.add_expr(alt.payload[b], argument->span,
                                   hir::HirPlaceRead{payload_place});
          merge_origins(local, expr_origins(value));
          initializers.push_back(unit_.add_stmt(
              argument->span, hir::HirLocalDecl{local, value}));
        }

        const auto saved_scope_inner = scope_;
        const auto saved_checked_inner = checked_ref_bindings_;
        moved_places_ = initial_moved;
        const HirStmtId arm_body =
            build_match_arm_body(arm, result_local, result_type);
        scope_ = saved_scope_inner;
        checked_ref_bindings_ = saved_checked_inner;
        scope_ = saved_scope;
        checked_ref_bindings_ = saved_checked;
        arm_moved.push_back(moved_places_);

        hir::HirBlock wrapped;
        wrapped.stmts = std::move(initializers);
        if (arm_body.valid()) wrapped.stmts.push_back(arm_body);
        // A normally completed arm releases its bindings before the scope exit.
        for (const auto& [binding_name, binding_local] : bindings) {
          (void)binding_name;
          const TypeId binding_type = current_->locals[binding_local.value()].type;
          wrapped.stmts.push_back(unit_.add_stmt(
              arm.span,
              hir::HirAssign{hir::HirPlace{binding_local, {}},
                             zero_expr(binding_type, arm.span)}));
        }
        body = unit_.add_stmt(arm.span, std::move(wrapped));

        if (!seen.insert(*alternative).second) {
          error(arm.span, DiagId::SemaDuplicateName, "duplicate match alternative");
        }
        if (arm.guard == nullptr) unguarded_seen.insert(*alternative);
        if (scoped_bindings) scope_declared_.pop_back();
      } else {
        moved_places_ = initial_moved;
        body = build_match_arm_body(arm, result_local, result_type);
        arm_moved.push_back(moved_places_);
      }
      bodies.push_back(body);
      patterns.push_back(HirExprId{});
      variant_keys.push_back(alternative.has_value()
                                 ? std::optional<std::uint64_t>(*alternative)
                                 : std::nullopt);
      continue;
    }

    // Enum variants are distinct patterns by name even when their values alias (S03.3.R02).
    bool enum_variant_pattern = false;
    std::string enum_variant_name;
    if (arm.pattern->kind == ast::NodeKind::Field) {
      const auto& field = static_cast<const ast::FieldExpr&>(*arm.pattern);
      if (field.base != nullptr && field.base->kind == ast::NodeKind::Identifier) {
        const auto& base = static_cast<const ast::IdentifierExpr&>(*field.base);
        const auto enum_type = peek_type(interner_.view(base.name));
        if (enum_type.has_value() && types_.is_enum(*enum_type)) {
          enum_variant_pattern = true;
          enum_variant_name = std::string(interner_.view(base.name)) + "." +
                              std::string(interner_.view(field.field));
        }
      }
    }
    const HirExprId pattern = build_expr(*arm.pattern, type);
    const hir::HirExpr& pattern_expr = unit_.expr(pattern);
    std::optional<std::uint64_t> key;
    if (const auto* literal = std::get_if<hir::HirIntLiteral>(&pattern_expr.data)) {
      key = literal->value;
    } else if (const auto* literal = std::get_if<hir::HirBoolLiteral>(&pattern_expr.data)) {
      key = literal->value ? 1 : 0;
    } else if (const auto* literal = std::get_if<hir::HirCharLiteral>(&pattern_expr.data)) {
      key = literal->value;
    }
    if (!key.has_value()) {
      error(arm.span, DiagId::SemaNotConstant, "match patterns must be constants");
    } else if (enum_variant_pattern) {
      if (!seen_enum_variants.insert(enum_variant_name).second) {
        error(arm.span, DiagId::SemaDuplicateName, "duplicate match pattern");
      }
      seen.insert(*key);
      if (arm.guard == nullptr) unguarded_seen.insert(*key);
    } else if (!seen.insert(*key).second) {
      error(arm.span, DiagId::SemaDuplicateName, "duplicate match pattern");
    } else if (arm.guard == nullptr) {
      unguarded_seen.insert(*key);
    }
    patterns.push_back(pattern);
    variant_keys.push_back(std::nullopt);
    ++control_depth_;
      moved_places_ = initial_moved;
      bodies.push_back(build_match_arm_body(arm, result_local, result_type));
      arm_moved.push_back(moved_places_);
      --control_depth_;
  }

  // Strict: a value moved in any arm is possibly moved after the match.
  moved_places_ = initial_moved;
  for (const auto& arm : arm_moved) {
    moved_places_.insert(arm.begin(), arm.end());
  }

  if (wildcard.has_value() && *wildcard + 1 != arm_list.size()) {
    error(arm_list[*wildcard].span, DiagId::SemaUnsupported,
          "the '_' match arm must be last");
  }

  if (!wildcard.has_value()) {
    if (types_.is_enum(type)) {
      const TypeInfo& info = types_.info(type);
      std::string missing;
      for (const EnumVariant& variant : info.variants) {
        const auto key = static_cast<std::uint64_t>(variant.value);
        if (unguarded_seen.contains(key)) continue;
        if (!missing.empty()) missing += ", ";
        missing += variant.name;
      }
      if (!missing.empty()) {
        error(span, DiagId::SemaNonExhaustive,
              "match on '" + info.name + "' is missing: " + missing);
      }
    } else if (variant_match) {
      const TypeInfo& info = types_.info(type);
      std::string missing;
      for (std::size_t a = 0; a < info.alternatives.size(); ++a) {
        if (unguarded_seen.contains(a)) continue;
        if (!missing.empty()) missing += ", ";
        missing += info.alternatives[a].name;
      }
      if (!missing.empty()) {
        error(span, DiagId::SemaNonExhaustive,
              "match on '" + info.name + "' is missing: " + missing);
      }
    } else if (types_.is_bool(type)) {
      // Unguarded `true` and `false` arm_list cover the whole bool domain.
      bool has_true = false;
      bool has_false = false;
      for (const ast::MatchArmAst& arm : arm_list) {
        if (arm.guard != nullptr || arm.pattern == nullptr) continue;
        if (arm.pattern->kind != ast::NodeKind::BoolLiteral) continue;
        if (static_cast<const ast::BoolLiteral&>(*arm.pattern).value) {
          has_true = true;
        } else {
          has_false = true;
        }
      }
      if (!has_true || !has_false) {
        error(span, DiagId::SemaNonExhaustive,
              "'match' on bool is missing true or false");
      }
    } else if (!types_.is_error(type)) {
      error(span, DiagId::SemaNonExhaustive,
            "'match' requires a '_' arm unless the scrutinee is an enum or variant");
    }
  }

  HirStmtId chain = wildcard.has_value()
                        ? bodies[*wildcard]
                        : unit_.add_stmt(span, hir::HirUnreachable{});

  for (std::size_t i = arm_list.size(); i-- > 0;) {
    if (arm_list[i].pattern == nullptr) continue;
    HirExprId lhs;
    HirExprId rhs;
    if (variant_keys[i].has_value()) {
      lhs = unit_.add_expr(
          types_.int_type(), arm_list[i].span,
          hir::HirPlaceRead{hir::HirPlace{
              temp, {hir::HirProjection{hir::HirProjection::Kind::VariantTag,
                                        HirExprId{}, 0, 0}}}});
      rhs = unit_.add_expr(types_.int_type(), arm_list[i].span,
                           hir::HirIntLiteral{*variant_keys[i]});
    } else {
      lhs = unit_.add_expr(
          type, arm_list[i].span, hir::HirPlaceRead{hir::HirPlace{temp, {}}});
      rhs = patterns[i];
    }
    const HirExprId equal =
        unit_.add_expr(types_.bool_type(), arm_list[i].span,
                       hir::HirBinary{BinaryOp::Equal, lhs, rhs});
    chain = unit_.add_stmt(arm_list[i].span,
                           hir::HirIf{equal, bodies[i], chain});
  }

  const HirStmtId init = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{temp, {}}, scrutinee});
  hir::HirBlock block;
  // Declaring the scrutinee temporary in the match block lets every exit path
  // (including continue/break/return from an arm) release it through scope drops.
  block.stmts.push_back(unit_.add_stmt(
      span, hir::HirLocalDecl{temp, zero_expr(type, span)}));
  block.stmts.push_back(init);
  block.stmts.push_back(chain);
  return unit_.add_stmt(span, std::move(block));
}

std::optional<TypeId> HirBuilder::guess_expr_type(const ast::Expr& expr) {
  switch (expr.kind) {
    case ast::NodeKind::IntLiteral: {
      const auto& literal = static_cast<const ast::IntLiteral&>(expr);
      switch (literal.suffix) {
        case IntSuffix::U: return types_.uint_type();
        case IntSuffix::L: return types_.long_type();
        case IntSuffix::UL: return types_.ulong_type();
        default: return types_.int_type();
      }
    }
    case ast::NodeKind::FloatLiteral:
      return static_cast<const ast::FloatLiteral&>(expr).is_float32
                 ? types_.float_type()
                 : types_.double_type();
    case ast::NodeKind::BoolLiteral: return types_.bool_type();
    case ast::NodeKind::CharLiteral: return types_.char_type();
    case ast::NodeKind::StringLiteral: return string_type_;
    case ast::NodeKind::NullLiteral: return types_.null_type();
    case ast::NodeKind::Paren:
      return guess_expr_type(*static_cast<const ast::ParenExpr&>(expr).inner);
    case ast::NodeKind::Identifier: {
      const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
      if (const auto local = find_local(identifier.name); local.has_value()) {
        const hir::HirLocal& info = current_->locals[local->value()];
        // A `ref`/`const ref` parameter is a pointer internally, but an expression that
        // names it reads the referent (S06.4). `this` stays the receiver pointer.
        if (local != current_this_ && info.is_ref && types_.is_pointer(info.type)) {
          return types_.unqualified(types_.info(info.type).element);
        }
        return info.type;
      }
      if (const auto external = find_extern_var(identifier.name, expr.span);
          external.has_value()) {
        return external->type;
      }
      if (const auto builtin = comptime_constant(identifier.name); builtin.has_value()) {
        return builtin->type;
      }
      return std::nullopt;
    }
    case ast::NodeKind::Call: {
      const auto& call = static_cast<const ast::CallExpr&>(expr);
      if (call.callee->kind == ast::NodeKind::Field) {
        const auto& member = static_cast<const ast::FieldExpr&>(*call.callee);
        const auto base = guess_expr_type(*member.base);
        if (!base.has_value()) return std::nullopt;
        if (types_.is_variant(*base) &&
            variant_alt(*base, interner_.view(member.field)).has_value()) {
          return base;
        }
        const auto method = find_method(*base, member.field);
        if (!method.has_value()) return std::nullopt;
        return unit_.function(*method).return_type;
      }
      if (call.callee->kind != ast::NodeKind::Identifier) return std::nullopt;
      const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
      if (const auto type = peek_type(interner_.view(callee.name));
          type.has_value()) {
        return type;
      }
      if (const auto functions = function_symbols_.find(callee.name);
          functions != function_symbols_.end() && !functions->second.empty()) {
        return unit_.function(functions->second.front().id).return_type;
      }
      if (call.type_args.empty()) {
        const auto candidates =
            find_generic_functions(std::string(interner_.view(callee.name)));
        if (const auto* generic = pick_generic_function(candidates, call)) {
          const ast::FuncDecl* declaration = generic->declaration;
          if (declaration != nullptr &&
              declaration->params.size() == call.args.size() &&
              declaration->return_type != nullptr) {
            const auto saved = type_bindings_;
            bool ok = true;
            for (std::size_t i = 0; i < call.args.size() && ok; ++i) {
              const ast::TypeExpr* param = declaration->params[i].type;
              if (param == nullptr || param->kind != ast::NodeKind::NamedType) {
                continue;
              }
              const auto& named = static_cast<const ast::NamedType&>(*param);
              if (std::find(declaration->type_params.begin(),
                            declaration->type_params.end(),
                            named.name) == declaration->type_params.end()) {
                continue;
              }
              const auto argument = guess_expr_type(*call.args[i]);
              if (!argument.has_value()) {
                ok = false;
                break;
              }
              type_bindings_[named.name] = *argument;
            }
            if (ok && !type_bindings_.empty()) {
              const TypeId result = lower_type(*declaration->return_type);
              type_bindings_ = saved;
              return result;
            }
            type_bindings_ = saved;
          }
        }
      }
      if (!call.type_args.empty()) {
        const auto candidates =
            find_generic_functions(std::string(interner_.view(callee.name)));
        if (const auto* generic = pick_generic_function(candidates, call)) {
          const ast::FuncDecl* declaration = generic->declaration;
          if (declaration != nullptr &&
              declaration->type_params.size() == call.type_args.size() &&
              declaration->return_type != nullptr) {
            const auto saved = type_bindings_;
            for (std::size_t i = 0; i < call.type_args.size(); ++i) {
              if (call.type_args[i] != nullptr) {
                type_bindings_[declaration->type_params[i]] =
                    lower_type(*call.type_args[i]);
              }
            }
            const TypeId result = lower_type(*declaration->return_type);
            type_bindings_ = saved;
            return result;
          }
        }
      }
      return std::nullopt;
    }
    case ast::NodeKind::Field: {
      const auto& field = static_cast<const ast::FieldExpr&>(expr);
      const auto base = guess_expr_type(*field.base);
      if (!base.has_value()) return std::nullopt;
      if (types_.is_variant(*base) &&
          variant_alt(*base, interner_.view(field.field)).has_value()) {
        return base;
      }
      const TypeKind kind = types_.kind(*base);
      if (kind != TypeKind::Struct && kind != TypeKind::Class &&
          kind != TypeKind::Union) {
        return std::nullopt;
      }
      for (const StructField& candidate : types_.info(*base).fields) {
        if (candidate.name == interner_.view(field.field)) return candidate.type;
      }
      return std::nullopt;
    }
    case ast::NodeKind::Cast: {
      const auto& cast = static_cast<const ast::CastExpr&>(expr);
      return cast.type != nullptr ? std::optional<TypeId>(lower_type(*cast.type))
                                  : std::nullopt;
    }
    case ast::NodeKind::TypeName: {
      const auto& type_name = static_cast<const ast::TypeNameExpr&>(expr);
      if (type_name.type == nullptr) return std::nullopt;
      return lower_type(*type_name.type);
    }
    case ast::NodeKind::Unary: {
      const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
      const auto operand = guess_expr_type(*unary.operand);
      if (!operand.has_value()) return std::nullopt;
      if (unary.op == UnaryOp::Deref) {
        return (types_.is_pointer(*operand) ||
                types_.kind(*operand) == TypeKind::Array)
                   ? std::optional<TypeId>(types_.info(*operand).element)
                   : std::nullopt;
      }
      if (unary.op == UnaryOp::AddressOf) return types_.pointer_to(*operand);
      if (unary.op == UnaryOp::LogicalNot) return types_.bool_type();
      return operand;
    }
    case ast::NodeKind::Binary: {
      const auto& binary = static_cast<const ast::BinaryExpr&>(expr);
      switch (binary.op) {
        case BinaryOp::LogicalOr:
        case BinaryOp::LogicalAnd:
        case BinaryOp::Less:
        case BinaryOp::LessEqual:
        case BinaryOp::Greater:
        case BinaryOp::GreaterEqual:
        case BinaryOp::Equal:
        case BinaryOp::NotEqual: return types_.bool_type();
        default: break;
      }
      if (const auto lhs = guess_expr_type(*binary.lhs); lhs.has_value()) return lhs;
      return guess_expr_type(*binary.rhs);
    }
    case ast::NodeKind::Conditional: {
      const auto& conditional = static_cast<const ast::ConditionalExpr&>(expr);
      if (const auto then_type = guess_expr_type(*conditional.then_expr);
          then_type.has_value()) {
        return then_type;
      }
      return guess_expr_type(*conditional.else_expr);
    }
    case ast::NodeKind::Is: return types_.bool_type();
    case ast::NodeKind::MatchExpr: {
      const auto& match_expr = static_cast<const ast::MatchExpr&>(expr);
      for (const ast::MatchArmAst& arm : match_expr.arms) {
        if (arm.value == nullptr) continue;
        if (const auto type = guess_expr_type(*arm.value); type.has_value()) return type;
      }
      return std::nullopt;
    }
    case ast::NodeKind::SizeofType:
    case ast::NodeKind::SizeofExpr: return types_.isize_type();
    case ast::NodeKind::Index: {
      const auto& index = static_cast<const ast::IndexExpr&>(expr);
      auto base = guess_expr_type(*index.base);
      if (!base.has_value()) return std::nullopt;
      const std::size_t count = 1 + index.extra_indices.size();
      for (std::size_t i = 0; i < count; ++i) {
        if (!types_.is_pointer(*base) && !types_.is_dynamic_array(*base) &&
            types_.kind(*base) != TypeKind::Array) {
          return std::nullopt;
        }
        base = types_.info(*base).element;
      }
      return base;
    }
    default: return std::nullopt;
  }
}

std::optional<FuncId> HirBuilder::select_constructor(
    TypeId type, const std::vector<ast::Expr*>& args,
    const std::vector<InternedString>& names, bool any_named, Span span) {
  const std::size_t argc = args.size();
  const auto found = ctor_lists_.find(type.value());
  if (found == ctor_lists_.end()) return std::nullopt;
  std::vector<FuncId> matches;
  for (FuncId id : found->second) {
    const hir::HirFunction& function = unit_.function(id);
    const std::size_t param_count =
        function.params.size() > 0 ? function.params.size() - 1 : 0;
    if (!any_named) {
      if (param_count == argc) matches.push_back(id);
      continue;
    }
    if (argc != param_count || names.size() != argc) continue;
    std::vector<bool> seen(param_count, false);
    bool ok = true;
    for (InternedString name : names) {
      if (!name.valid()) {
        ok = false;
        break;
      }
      const std::string_view text = interner_.view(name);
      std::optional<std::size_t> slot;
      for (std::size_t p = 0; p < param_count; ++p) {
        if (interner_.view(function.locals[function.params[p + 1].value()].name) ==
            text) {
          slot = p;
          break;
        }
      }
      if (!slot.has_value() || seen[*slot]) {
        ok = false;
        break;
      }
      seen[*slot] = true;
    }
    if (ok) matches.push_back(id);
  }
  if (matches.size() > 1 && !any_named) {
    std::vector<FuncId> typed;
    for (FuncId id : matches) {
      const hir::HirFunction& function = unit_.function(id);
      bool ok = true;
      for (std::size_t i = 0; i < args.size() && ok; ++i) {
        const auto argument_type = guess_expr_type(*args[i]);
        if (!argument_type.has_value()) {
          ok = false;
          break;
        }
        const TypeId param = function.locals[function.params[i + 1].value()].type;
        ok = types_.implicitly_convertible(*argument_type, param);
      }
      if (ok) typed.push_back(id);
    }
    if (typed.size() == 1) return typed.front();
    if (!typed.empty()) matches = std::move(typed);
  }
  if (matches.size() == 1) return matches.front();
  if (matches.empty()) {
    error(span, DiagId::SemaArgumentCount,
          "no constructor of '" + std::string(types_.name(type)) + "' matches " +
              std::to_string(argc) + " argument(s)");
  } else {
    error(span, DiagId::SemaArgumentCount,
          "constructor call for '" + std::string(types_.name(type)) +
              "' is ambiguous");
  }
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::statement_return_type(HirStmtId statement) {
  if (!statement.valid()) return std::nullopt;
  const hir::HirStmt& stmt = unit_.stmt(statement);
  return std::visit(
      [&](const auto& data) -> std::optional<TypeId> {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, hir::HirReturn>) {
          if (!data.value.valid()) return types_.void_type();
          return unit_.expr(data.value).type;
        } else if constexpr (std::is_same_v<T, hir::HirBlock> ||
                             std::is_same_v<T, hir::HirStmtGroup>) {
          for (HirStmtId inner : data.stmts) {
            if (auto found = statement_return_type(inner); found.has_value()) return found;
          }
          return std::nullopt;
        } else if constexpr (std::is_same_v<T, hir::HirIf>) {
          if (auto found = statement_return_type(data.then_branch); found.has_value()) {
            return found;
          }
          return statement_return_type(data.else_branch);
        } else if constexpr (std::is_same_v<T, hir::HirWhile> ||
                             std::is_same_v<T, hir::HirFor>) {
          return statement_return_type(data.body);
        } else if constexpr (std::is_same_v<T, hir::HirTry>) {
          if (auto found = statement_return_type(data.body); found.has_value()) return found;
          for (const hir::HirCatch& clause : data.catches) {
            if (auto found = statement_return_type(clause.body); found.has_value()) {
              return found;
            }
          }
          return std::nullopt;
        } else if constexpr (std::is_same_v<T, hir::HirPara>) {
          for (HirStmtId section : data.sections) {
            if (auto found = statement_return_type(section); found.has_value()) return found;
          }
          return std::nullopt;
        } else {
          return std::nullopt;
        }
      },
      stmt.data);
}

HirBuilder::EscapeOrigins HirBuilder::expr_origins(HirExprId value) const {
  EscapeOrigins origins;
  if (!value.valid()) return origins;
  const auto merge = [&origins](const EscapeOrigins& other) {
    origins.frame = origins.frame || other.frame;
    origins.params.insert(other.params.begin(), other.params.end());
  };
  const auto merge_all = [&](const std::vector<HirExprId>& values) {
    for (HirExprId child : values) merge(expr_origins(child));
  };
  const hir::HirExpr& expression = unit_.expr(value);
  if (const auto* make =
          std::get_if<hir::HirMakeCapturingDelegate>(&expression.data)) {
    origins.frame = make->has_frame_ref;
    merge_all(make->captures);
  } else if (const auto* read = std::get_if<hir::HirPlaceRead>(&expression.data)) {
    // Only values that can hold a delegate carry the borrow onward; reading a plain
    // value through a captured address produces a copy that no longer refers to the frame.
    if (type_carries_delegate(expression.type)) {
      if (const auto found = origins_.find(read->place.local.value());
          found != origins_.end()) {
        origins = found->second;
      }
    }
  } else if (const auto* literal = std::get_if<hir::HirStructLiteral>(&expression.data)) {
    merge_all(literal->fields);
  } else if (const auto* literal = std::get_if<hir::HirArrayLiteral>(&expression.data)) {
    merge_all(literal->elements);
  } else if (const auto* literal = std::get_if<hir::HirUnionLiteral>(&expression.data)) {
    merge(expr_origins(literal->value));
  } else if (const auto* alternative =
                 std::get_if<hir::HirVariantConstruct>(&expression.data)) {
    merge_all(alternative->args);
  } else if (const auto* construct = std::get_if<hir::HirConstruct>(&expression.data)) {
    if (type_carries_delegate(expression.type)) merge_all(construct->args);
  } else if (const auto* call = std::get_if<hir::HirCall>(&expression.data)) {
    // The callee may return a value derived from any argument; assume the worst.
    if (type_carries_delegate(expression.type)) merge_all(call->args);
  } else if (const auto* call = std::get_if<hir::HirIndirectCall>(&expression.data)) {
    if (type_carries_delegate(expression.type)) merge_all(call->args);
  } else if (const auto* call = std::get_if<hir::HirDynamicCall>(&expression.data)) {
    if (type_carries_delegate(expression.type)) merge_all(call->args);
  } else if (const auto* converted = std::get_if<hir::HirConvert>(&expression.data)) {
    merge(expr_origins(converted->value));
  } else if (const auto* cast = std::get_if<hir::HirCast>(&expression.data)) {
    merge(expr_origins(cast->value));
  } else if (const auto* question = std::get_if<hir::HirQuestion>(&expression.data)) {
    merge(expr_origins(question->value));
  } else if (const auto* upcast = std::get_if<hir::HirDynamicUpcast>(&expression.data)) {
    merge(expr_origins(upcast->value));
  } else if (const auto* downcast = std::get_if<hir::HirDynamicCast>(&expression.data)) {
    merge(expr_origins(downcast->value));
  } else if (const auto* dynamic = std::get_if<hir::HirMakeDynamic>(&expression.data)) {
    merge(expr_origins(dynamic->value));
  }
  return origins;
}

void HirBuilder::merge_origins(LocalId local, const EscapeOrigins& origins) {
  if (origins.empty()) return;
  EscapeOrigins& slot = origins_[local.value()];
  slot.frame = slot.frame || origins.frame;
  slot.params.insert(origins.params.begin(), origins.params.end());
}

void HirBuilder::seed_parameter_origins() {
  if (current_ == nullptr) return;
  for (std::size_t i = 0; i < current_->params.size(); ++i) {
    const LocalId param = current_->params[i];
    if (!type_carries_delegate(current_->locals[param.value()].type)) continue;
    origins_[param.value()].params.emplace(current_func_id_.value(),
                                           static_cast<std::uint32_t>(i));
  }
}

void HirBuilder::note_escape(const EscapeOrigins& origins) {
  for (const auto& [func, param] : origins.params) {
    escape_seeds_.emplace_back(func, param);
  }
}

bool HirBuilder::aliases_caller_storage(const hir::HirPlace& place) const {
  if (current_ == nullptr) return false;
  const hir::HirLocal& local = current_->locals[place.local.value()];
  if (!local.is_param && !local.is_ref) return false;
  switch (types_.kind(local.type)) {
    case TypeKind::Pointer:
    case TypeKind::Class:
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::DynamicArray: return true;
    default: return local.is_ref;
  }
}

void HirBuilder::note_call_arguments(FuncId callee, std::size_t first_param,
                                     const std::vector<HirExprId>& args, Span span) {
  if (!callee.valid()) return;
  check_ref_params_before_throw(span, function_may_throw(callee));
  for (std::size_t i = 0; i < args.size(); ++i) {
    const EscapeOrigins origins = expr_origins(args[i]);
    if (origins.empty()) continue;
    if (origins.frame) {
      pending_call_escapes_.push_back(
          {span, callee.value(), static_cast<std::uint32_t>(first_param + i)});
    }
    for (const auto& [func, param] : origins.params) {
      param_edges_.push_back({func, param, callee.value(),
                              static_cast<std::uint32_t>(first_param + i)});
    }
  }
}

void HirBuilder::note_unknown_call_arguments(const std::vector<HirExprId>& args, Span span) {
  check_ref_params_before_throw(span, true);
  for (HirExprId arg : args) {
    const EscapeOrigins origins = expr_origins(arg);
    if (origins.frame) {
      error(span, DiagId::SemaUnsupported,
            "a ref capture of a function-local cannot escape through a call");
    }
    note_escape(origins);
  }
}

void HirBuilder::resolve_param_escapes() {
  std::vector<std::vector<bool>> escaping(unit_.functions.size());
  for (std::size_t f = 0; f < unit_.functions.size(); ++f) {
    escaping[f].assign(unit_.function(FuncId{static_cast<std::uint32_t>(f)}).params.size(),
                       false);
  }
  for (const auto& [func, param] : escape_seeds_) {
    if (func < escaping.size() && param < escaping[func].size()) {
      escaping[func][param] = true;
    }
  }
  bool changed = true;
  while (changed) {
    changed = false;
    for (const ParamEdge& edge : param_edges_) {
      if (edge.to_func >= escaping.size() || edge.from_func >= escaping.size()) continue;
      if (edge.to_param >= escaping[edge.to_func].size() ||
          edge.from_param >= escaping[edge.from_func].size()) {
        continue;
      }
      if (escaping[edge.to_func][edge.to_param] &&
          !escaping[edge.from_func][edge.from_param]) {
        escaping[edge.from_func][edge.from_param] = true;
        changed = true;
      }
    }
  }
  for (const PendingCallEscape& pending : pending_call_escapes_) {
    if (pending.callee >= escaping.size() ||
        pending.param >= escaping[pending.callee].size()) {
      continue;
    }
    if (escaping[pending.callee][pending.param]) {
      error(pending.span, DiagId::SemaUnsupported,
            "a ref capture of a function-local cannot escape through this call");
    }
  }
}

bool HirBuilder::type_carries_delegate(TypeId type) const {
  std::unordered_set<std::uint32_t> seen;
  return type_carries_delegate(type, seen);
}

bool HirBuilder::type_carries_delegate(
    TypeId type, std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || !seen.insert(type.value()).second) return false;
  switch (types_.kind(type)) {
    case TypeKind::Delegate: return true;
    case TypeKind::Array:
    case TypeKind::DynamicArray: {
      const TypeInfo& info = types_.info(type);
      return info.element.valid() && type_carries_delegate(info.element, seen);
    }
    case TypeKind::Struct:
    case TypeKind::Union:
    case TypeKind::Class: {
      for (const StructField& field : types_.info(type).fields) {
        if (type_carries_delegate(field.type, seen)) return true;
      }
      return false;
    }
    case TypeKind::Variant: {
      for (const VariantAlt& alternative : types_.info(type).alternatives) {
        for (TypeId payload : alternative.payload) {
          if (type_carries_delegate(payload, seen)) return true;
        }
      }
      return false;
    }
    default: return false;
  }
}

HirExprId HirBuilder::build_lambda_expression(const ast::LambdaExpr& lambda,
                                            TypeId expected) {
  (void)validate_default_arguments(lambda.params, false, lambda.span);
  const std::string name = "_mulan_lambda_" + std::to_string(lambda_counter_++);
  struct CaptureInfo {
    InternedString name;
    LocalId local;
    TypeId type;
    bool is_ref = false;
    bool is_weak = false;
    bool is_this = false;
    bool struct_this = false;
    EscapeOrigins origins;
  };
  std::vector<CaptureInfo> capture_infos;
  TypeId env_type{};
  if (!lambda.captures.empty()) {
    std::vector<StructFieldSpec> fields;
    fields.push_back({"$rc", types_.long_type(), false});
    fields.push_back({"$drop", types_.pointer_to(types_.byte_type()), false});
    for (const ast::LambdaCapture& capture : lambda.captures) {
      const bool is_ref = capture.mode == ast::CaptureMode::Ref;
      const bool is_weak = capture.mode == ast::CaptureMode::Weak;
      LocalId local_id{};
      InternedString capture_name = capture.name;
      if (capture.is_this) {
        if (!current_this_.valid()) {
          error(lambda.span, DiagId::SemaUnsupported,
                "'this' can only be captured inside a method");
          continue;
        }
        local_id = current_this_;
        capture_name = interner_.intern("$this");
      } else {
        const auto local = find_local(capture.name);
        if (!local.has_value()) {
          error(lambda.span, DiagId::SemaUnknownName,
                "captured variable '" +
                    std::string(interner_.view(capture.name)) +
                    "' is not in the enclosing scope");
          continue;
        }
        // A moved-from local cannot be captured (it is no longer a value).
        check_moved_place(hir::HirPlace{*local, {}}, lambda.span);
        local_id = *local;
      }
      const TypeId type = current_->locals[local_id.value()].type;
      const bool struct_this = capture.is_this && types_.is_pointer(type);
      const TypeId capture_type =
          struct_this ? types_.info(type).element : type;
      if (types_.is_interface_value(capture_type) || types_.is_void(capture_type)) {
        error(lambda.span, DiagId::SemaUnsupported,
              "capturing this type in a lambda is not implemented yet");
        continue;
      }
      if (capture.is_this && !struct_this && !types_.is_class(capture_type)) {
        error(lambda.span, DiagId::SemaUnsupported,
              "only class or struct 'this' can be captured");
        continue;
      }
      if (is_weak && !types_.is_class(capture_type)) {
        error(lambda.span, DiagId::SemaTypeMismatch,
              "weak capture requires a class handle");
        continue;
      }
      const TypeId field_type =
          is_ref ? types_.pointer_to(capture_type) : capture_type;
      // Every ref capture stores an address; a by-value capture of a value that already
      // carries a borrow keeps carrying it. Weak captures own nothing.
      EscapeOrigins origins;
      if (is_ref && !struct_this) {
        origins.frame = true;
      } else if (!is_weak) {
        if (const auto found = origins_.find(local_id.value());
            found != origins_.end()) {
          origins = found->second;
        }
      }
      capture_infos.push_back({capture_name, local_id, capture_type, is_ref, is_weak,
                               capture.is_this, struct_this, std::move(origins)});
      fields.push_back({std::string(interner_.view(capture_name)), field_type,
                        false, is_weak});
    }
    env_type = types_.struct_type("_mulan_lambda_env_" + name, name + " env",
                                  fields);
  }
  hir::HirFunction lowered;
  lowered.name = interner_.intern(name);
  lowered.return_type = types_.error_type();
  // The body is built in the enclosing lexical context; a lambda written inside an
  // `unsafe` block keeps that authority in its lifted body.
  lowered.is_unsafe = unsafe_depth_ > 0;
  const LocalId env_local{0};
  if (!capture_infos.empty()) {
    lowered.locals.push_back({interner_.intern("$env"), types_.pointer_to(env_type),
                              true, false, lambda.span, false});
    lowered.params.push_back(env_local);
  }
  for (const ast::Param& param : lambda.params) {
    const TypeId type = param.type != nullptr ? lower_type(*param.type)
                                              : types_.error_type();
    if (!param.name.valid()) continue;
    if (param.mode == ast::ParamMode::Move) {
      error(param.span, DiagId::SemaUnsupported,
            "move parameters are not supported on lambdas");
    }
    const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
    lowered.locals.push_back({param.name, type, true, false, param.span, false});
    lowered.params.push_back(local);
  }
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));

  hir::HirFunction* saved_current = current_;
  const FuncId saved_func = current_func_id_;
  const LocalId saved_this = current_this_;
  const TypeId saved_owner = current_method_owner_;
  auto saved_scope = std::move(scope_);
  auto saved_pending = std::move(pending_stmts_);
  auto saved_origins = std::move(origins_);
  auto saved_moved = std::move(moved_places_);
  auto saved_initialized = std::move(initialized_locals_);
  const bool saved_flow = flow_terminated_;
  auto saved_depths = std::move(local_control_depth_);
  const std::uint32_t saved_control_depth = control_depth_;
  const int saved_move_barrier = move_barrier_depth_;
  scope_.clear();
  pending_stmts_.clear();
  origins_.clear();
  moved_places_.clear();
  local_control_depth_.clear();
  control_depth_ = 0;
  move_barrier_depth_ = 0;
  current_func_id_ = id;
  current_ = &unit_.function(id);
  current_this_ = LocalId{};
  current_method_owner_ = TypeId{};
  initialized_locals_.clear();
  flow_terminated_ = false;
  for (LocalId param : unit_.function(id).params) {
    initialized_locals_.insert(param.value());
    const hir::HirLocal& local = unit_.function(id).locals[param.value()];
    scope_[local.name] = param;
  }
  seed_parameter_origins();

  std::vector<HirStmtId> prologue;
  for (std::size_t i = 0; i < capture_infos.size(); ++i) {
    const CaptureInfo& capture = capture_infos[i];
    const TypeId local_type =
        capture.is_ref ? types_.pointer_to(capture.type) : capture.type;
    // A struct `[ref this]` already stores a pointer; it must not become a ref-to-pointer binding.
    const bool binding_is_ref = capture.is_ref && !capture.struct_this;
    // The binding is a real local: the prologue assigns it (releasing its previous value),
    // so it must start zero-initialized and be released when the hidden function returns.
    const LocalId copy = add_local(capture.name, local_type, false, false,
                                   lambda.span, binding_is_ref);
    merge_origins(copy, capture.origins);
    hir::HirPlace place{
        env_local,
        {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0},
         hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{},
                            static_cast<std::uint32_t>(i + 2)}}};
    const HirExprId value =
        unit_.add_expr(local_type, lambda.span, hir::HirPlaceRead{place});
    if (capture.is_weak) {
      prologue.push_back(
          unit_.add_stmt(lambda.span, hir::HirWeakBind{copy, value}));
    } else {
      prologue.push_back(unit_.add_stmt(
          lambda.span, hir::HirAssign{hir::HirPlace{copy, {}}, value}));
    }
    if (capture.is_this) {
      if (capture.struct_this && !capture.is_ref) {
        // The environment holds a struct copy; implicit member access needs its address.
        const LocalId self = add_local(interner_.intern("$self"),
                                       types_.pointer_to(capture.type), false,
                                       false, lambda.span, false);
        const HirExprId address = unit_.add_expr(
            types_.pointer_to(capture.type), lambda.span,
            hir::HirAddressOf{hir::HirPlace{copy, {}}});
        prologue.push_back(unit_.add_stmt(
            lambda.span, hir::HirAssign{hir::HirPlace{self, {}}, address}));
        current_this_ = self;
      } else {
        current_this_ = copy;
      }
      // Implicit field access resolves against the captured receiver's type.
      current_method_owner_ = types_.unqualified(capture.type);
    }
  }

  TypeId return_type = types_.error_type();
  HirStmtId block_id{};
  if (lambda.body_block != nullptr) {
    block_id = build_block(*lambda.body_block);
    std::vector<HirStmtId> captured = std::move(pending_stmts_);
    pending_stmts_ = std::move(saved_pending);
    if (!captured.empty() || !prologue.empty()) {
      // Expression materialization inside the block belongs inside the lambda body.
      hir::HirBlock wrapper;
      wrapper.stmts = std::move(prologue);
      for (HirStmtId statement : captured) wrapper.stmts.push_back(statement);
      wrapper.stmts.push_back(block_id);
      block_id = unit_.add_stmt(lambda.span, std::move(wrapper));
    }
    const std::optional<TypeId> inferred = statement_return_type(block_id);
    if (!inferred.has_value()) {
      const bool expected_void =
          expected.valid() && !types_.is_error(expected) &&
          (types_.is_delegate(expected) || types_.is_function_pointer(expected)) &&
          types_.is_void(types_.info(expected).element);
      if (expected_void) {
        return_type = types_.void_type();
      } else {
        error(lambda.span, DiagId::SemaUnsupported,
              "a block-bodied lambda must return a value");
      }
    } else {
      return_type = *inferred;
      // S06.1.R03.1 applies to a lambda's inferred type as well: every path must return.
      if (!types_.is_void(return_type) && !always_returns(block_id)) {
        error(lambda.span, DiagId::SemaReturnType, "not all paths return a value");
      }
    }
  } else {
    const HirExprId body = build_expr(*lambda.body, TypeId{});
    const EscapeOrigins returned = expr_origins(body);
    if (returned.frame) {
      error(lambda.span, DiagId::SemaUnsupported,
            "a ref capture of a function-local cannot escape by return");
    }
    note_escape(returned);
    return_type = unit_.expr(body).type;
    const HirStmtId ret = unit_.add_stmt(lambda.span, hir::HirReturn{body});
    std::vector<HirStmtId> body_stmts = std::move(pending_stmts_);
    pending_stmts_ = std::move(saved_pending);
    body_stmts.insert(body_stmts.begin(), prologue.begin(), prologue.end());
    body_stmts.push_back(ret);
    hir::HirBlock block;
    block.stmts = std::move(body_stmts);
    block_id = unit_.add_stmt(lambda.span, std::move(block));
  }

  unit_.function(id).return_type = return_type;
  unit_.function(id).body = block_id;

  current_ = saved_current;
  current_func_id_ = saved_func;
  current_this_ = saved_this;
  current_method_owner_ = saved_owner;
  scope_ = std::move(saved_scope);
  origins_ = std::move(saved_origins);
  moved_places_ = std::move(saved_moved);
  local_control_depth_ = std::move(saved_depths);
  initialized_locals_ = std::move(saved_initialized);
  flow_terminated_ = saved_flow;
  control_depth_ = saved_control_depth;
  move_barrier_depth_ = saved_move_barrier;
  if (saved_func.valid()) current_ = &unit_.function(saved_func);

  std::vector<TypeId> params;
  for (LocalId param : unit_.function(id).params) {
    params.push_back(unit_.function(id).locals[param.value()].type);
  }
  if (!capture_infos.empty()) {
    std::vector<TypeId> user_params;
    for (std::size_t i = 1; i < params.size(); ++i) user_params.push_back(params[i]);
    const TypeId delegate_type = types_.delegate_type(user_params, return_type);
    std::vector<HirExprId> capture_values;
    for (const CaptureInfo& capture : capture_infos) {
      if (capture.struct_this) {
        hir::HirPlace place{capture.local, {}};
        if (!capture.is_ref) {
          place.projections.push_back(
              hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
        }
        const TypeId value_type =
            capture.is_ref ? types_.pointer_to(capture.type) : capture.type;
        capture_values.push_back(
            unit_.add_expr(value_type, lambda.span,
                           hir::HirPlaceRead{place}));
      } else if (capture.is_ref) {
        const bool outer_is_ref = current_->locals[capture.local.value()].is_ref;
        const TypeId pointer_type = types_.pointer_to(capture.type);
        capture_values.push_back(
            outer_is_ref
                ? unit_.add_expr(pointer_type, lambda.span,
                                 hir::HirPlaceRead{hir::HirPlace{capture.local, {}}})
                : unit_.add_expr(pointer_type, lambda.span,
                                 hir::HirAddressOf{hir::HirPlace{capture.local, {}}}));
      } else {
        capture_values.push_back(unit_.add_expr(
            capture.type, lambda.span,
            hir::HirPlaceRead{hir::HirPlace{capture.local, {}}}));
      }
    }
    bool has_frame_ref = false;
    for (const CaptureInfo& capture : capture_infos) {
      if (capture.origins.frame) has_frame_ref = true;
    }
    return coerce(unit_.add_expr(
                      delegate_type, lambda.span,
                      hir::HirMakeCapturingDelegate{id, env_type,
                                                    std::move(capture_values),
                                                    has_frame_ref}),
                  expected, lambda.span);
  }
  const TypeId function_type =
      types_.function_pointer_type(params, return_type);
  return coerce(unit_.add_expr(function_type, lambda.span, hir::HirFunctionValue{id}),
                expected, lambda.span);
}

HirExprId HirBuilder::build_expr(const ast::Expr& expr, TypeId expected,
                                 bool want_ref_pointer) {
  ExprDepthGuard depth_guard(*this);
  if (expr_depth_ > max_nesting_) {
    if (!expr_depth_reported_) {
      error(expr.span, DiagId::SemaUnsupported,
            "expression nesting exceeds the " + std::to_string(max_nesting_) +
                "-level limit");
      expr_depth_reported_ = true;
    }
    return make_error(expr.span);
  }
  // Binary operators recurse down flat chains. Keep their frames independent of
  // the much larger general expression builder, including in unoptimized builds.
  if (expr.kind == ast::NodeKind::Binary) {
    return build_binary_expression(static_cast<const ast::BinaryExpr&>(expr), expected);
  }
  return build_nonbinary_expression(expr, expected, want_ref_pointer);
}

HirExprId HirBuilder::build_binary_expression(const ast::BinaryExpr& binary, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, binary.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, binary.span, std::move(data));
  };

  if (binary.op == BinaryOp::LogicalOr || binary.op == BinaryOp::LogicalAnd) {
    const HirExprId lhs = build_expr(*binary.lhs, types_.bool_type());
    const HirExprId rhs = build_expr(*binary.rhs, types_.bool_type());
    const bool ok = (types_.is_bool(unit_.expr(lhs).type) || types_.is_error(unit_.expr(lhs).type)) &&
                    (types_.is_bool(unit_.expr(rhs).type) || types_.is_error(unit_.expr(rhs).type));
    if (!ok) {
      error(binary.span, DiagId::SemaInvalidOperand, "'and'/'or' require bool operands");
    }
    return finish(add(ok ? types_.bool_type() : types_.error_type(),
                      hir::HirBinary{binary.op, lhs, rhs}));
  }

  const auto lhs_guess = guess_expr_type(*binary.lhs);
  if (lhs_guess.has_value() && types_.is_struct(*lhs_guess) &&
      operator_types_.contains(lhs_guess->value()) &&
      binary_symbol(binary.op) != nullptr) {
    std::optional<hir::HirPlace> lhs_place;
    if (place_capable_expr(*binary.lhs)) lhs_place = resolve_place(*binary.lhs);
    HirExprId lhs_value;
    if (!lhs_place.has_value()) lhs_value = build_expr(*binary.lhs, TypeId{});
    std::optional<hir::HirPlace> rhs_place;
    if (place_capable_expr(*binary.rhs)) rhs_place = resolve_place(*binary.rhs);
    HirExprId rhs_value;
    if (!rhs_place.has_value()) rhs_value = build_expr(*binary.rhs, TypeId{});
    if (auto user = build_user_binary(lhs_place, lhs_value, rhs_place, rhs_value,
                                      binary.op, binary.span)) {
      return finish(*user);
    }
    return make_error(binary.span);
  }

  HirExprId lhs{};
  HirExprId rhs{};
  const bool equality =
      binary.op == BinaryOp::Equal || binary.op == BinaryOp::NotEqual;
  const bool null_on_left =
      equality && binary.lhs->kind == ast::NodeKind::NullLiteral;
  const bool null_on_right =
      equality && binary.rhs->kind == ast::NodeKind::NullLiteral;
  if (null_on_left || null_on_right) {
    // Build only the delegate side; the null literal is a compile-time probe.
    HirExprId other = build_expr(*(null_on_right ? binary.lhs : binary.rhs),
                                 TypeId{});
    if (types_.is_delegate(unit_.expr(other).type)) {
      HirExprId result = unit_.add_expr(
          types_.bool_type(), binary.span, hir::HirDelegateIsNull{other});
      if (binary.op == BinaryOp::NotEqual) {
        const HirExprId truth = unit_.add_expr(
            types_.bool_type(), binary.span, hir::HirBoolLiteral{true});
        result = unit_.add_expr(types_.bool_type(), binary.span,
                                hir::HirBinary{BinaryOp::NotEqual, result, truth});
      }
      return finish(result);
    }
    const TypeId other_type = unit_.expr(other).type;
    if (other_type == string_type_) {
      // `String` is a value type: null is not a member of its value set (02 S02.2.R07).
      error(binary.span, DiagId::SemaTypeMismatch,
            "'String' is a value type and cannot be compared with 'null'");
      return finish(add(types_.bool_type(), hir::HirBoolLiteral{false}));
    }
    if (types_.is_class(other_type) || types_.is_interface_value(other_type) ||
        types_.is_function_pointer(other_type) || types_.is_weak(other_type)) {
      const HirExprId typed_null =
          unit_.add_expr(other_type, binary.span, hir::HirNullLiteral{});
      return finish(add(types_.bool_type(),
                        hir::HirBinary{binary.op, other, typed_null}));
    }
    if (null_on_right) {
      lhs = other;
      rhs = build_expr(*binary.rhs, TypeId{});
    } else {
      rhs = other;
      lhs = build_expr(*binary.lhs, TypeId{});
    }
  } else {
    lhs = build_expr(*binary.lhs, TypeId{});
    rhs = build_expr(*binary.rhs, TypeId{});
  }
  const TypeId raw_lhs = unit_.expr(lhs).type;
  const TypeId raw_rhs = unit_.expr(rhs).type;
  const bool lhs_is_string = is_string_type(raw_lhs);
  const bool rhs_is_string = is_string_type(raw_rhs);
  if (is_comparison(binary.op) &&
      ((lhs_is_string && types_.is_null(raw_rhs)) ||
       (rhs_is_string && types_.is_null(raw_lhs)))) {
    // `String` is a value type: null is not a member of its value set (02 S02.2.R07).
    error(binary.span, DiagId::SemaTypeMismatch,
          "'String' is a value type and cannot be compared with 'null'");
    return finish(add(types_.bool_type(), hir::HirBoolLiteral{false}));
  }
  const bool member_operator_path =
      (types_.is_struct(raw_lhs) || types_.is_class(raw_lhs)) &&
      operator_types_.contains(raw_lhs.value());
  // `guess_expr_type` cannot type a static call on a type name (for example
  // `String.from_bytes(raw)`), so the member-operator pre-pass above is skipped. When the
  // actual operand type does have operators, run the user-operator path here; it covers
  // member operators, static operators, and derived comparisons.
  if (!lhs_guess.has_value() && !null_on_left && !null_on_right) {
    const TypeId actual_lhs = types_.unqualified(raw_lhs);
    if ((types_.is_struct(actual_lhs) || types_.is_class(actual_lhs)) &&
        operator_types_.contains(actual_lhs.value())) {
      if (auto user = build_user_binary(std::nullopt, lhs, std::nullopt, rhs,
                                        binary.op, binary.span)) {
        return finish(*user);
      }
    }
  }
  if (!member_operator_path && !null_on_left && !null_on_right) {
    if (auto user = build_static_binary(std::nullopt, lhs, std::nullopt, rhs,
                                        binary.op, binary.span)) {
      return finish(*user);
    }
  }
  if (types_.is_class(raw_lhs) && operator_types_.contains(raw_lhs.value())) {
    if (auto user = build_user_binary(std::nullopt, lhs, std::nullopt, rhs,
                                      binary.op, binary.span)) {
      return finish(*user);
    }
    if (binary.op != BinaryOp::Equal && binary.op != BinaryOp::NotEqual) {
      return make_error(binary.span);
    }
  }
  if ((binary.op == BinaryOp::Equal || binary.op == BinaryOp::NotEqual) &&
      (types_.is_delegate(raw_lhs) || types_.is_delegate(raw_rhs))) {
    HirExprId result{};
    if (types_.is_delegate(raw_lhs) && types_.is_delegate(raw_rhs)) {
      result = unit_.add_expr(types_.bool_type(), binary.span,
                              hir::HirDelegateEquals{lhs, rhs});
    } else {
      HirExprId delegate = lhs;
      TypeId other_type = raw_rhs;
      if (!types_.is_delegate(raw_lhs)) {
        delegate = rhs;
        other_type = raw_lhs;
      }
      if (!types_.is_null(other_type)) {
        error(binary.span, DiagId::SemaInvalidOperand,
              "delegates can only be compared with null or another delegate");
        return make_error(binary.span);
      }
      result = unit_.add_expr(
          types_.bool_type(), binary.span, hir::HirDelegateIsNull{delegate});
    }
    if (binary.op == BinaryOp::NotEqual) {
      const HirExprId truth = unit_.add_expr(
          types_.bool_type(), binary.span, hir::HirBoolLiteral{true});
      result = unit_.add_expr(types_.bool_type(), binary.span,
                              hir::HirBinary{BinaryOp::NotEqual, result, truth});
    }
    return finish(result);
  }
  if (binary.op == BinaryOp::Subtract && types_.is_pointer(raw_lhs) &&
      types_.is_pointer(raw_rhs)) {
    if (unsafe_depth_ == 0) {
      error(binary.span, DiagId::SemaUnsafeRequired,
            "pointer arithmetic requires an 'unsafe' block");
    }
    if (raw_lhs != raw_rhs) {
      error(binary.span, DiagId::SemaTypeMismatch,
            "pointer subtraction requires operands of the same type");
    }
    return finish(add(types_.isize_type(), hir::HirBinary{binary.op, lhs, rhs}));
  }
  if ((binary.op == BinaryOp::Add || binary.op == BinaryOp::Subtract) &&
      types_.is_pointer(raw_lhs) && types_.is_integer(raw_rhs)) {
    if (unsafe_depth_ == 0) {
      error(binary.span, DiagId::SemaUnsafeRequired,
            "pointer arithmetic requires an 'unsafe' block");
    }
    return finish(add(raw_lhs, hir::HirBinary{binary.op, lhs, rhs}));
  }
  if (binary.op == BinaryOp::Add && types_.is_integer(raw_lhs) &&
      types_.is_pointer(raw_rhs)) {
    if (unsafe_depth_ == 0) {
      error(binary.span, DiagId::SemaUnsafeRequired,
            "pointer arithmetic requires an 'unsafe' block");
    }
    return finish(add(raw_rhs, hir::HirBinary{binary.op, lhs, rhs}));
  }
  // Unsuffixed integer literals adapt to the other operand (S01.4.R03), including isize
  // and other integer targets where no implicit conversion exists.
  const auto retype_literal = [&](HirExprId id, TypeId target) {
    if (!types_.is_integer(target)) return;
    hir::HirExpr& node = unit_.expr(id);
    const auto* literal = std::get_if<hir::HirIntLiteral>(&node.data);
    if (literal != nullptr && types_.integer_fits(target, literal->value)) {
      node.type = target;
    }
  };
  retype_literal(lhs, unit_.expr(rhs).type);
  retype_literal(rhs, unit_.expr(lhs).type);
  TypeId lhs_type = unit_.expr(lhs).type;
  TypeId rhs_type = unit_.expr(rhs).type;
  if (lhs_type != rhs_type) {
    if (convert_to(rhs, lhs_type)) {
      rhs_type = unit_.expr(rhs).type;
    } else if (convert_to(lhs, rhs_type)) {
      lhs_type = unit_.expr(lhs).type;
    } else {
      error(binary.span, DiagId::SemaTypeMismatch,
            "operand types do not match: '" + type_name(lhs_type) + "' and '" +
                type_name(rhs_type) + "'");
      return finish(add(types_.error_type(), hir::HirBinary{binary.op, lhs, rhs}));
    }
  }

  const TypeId operand_type = unit_.expr(lhs).type;
  TypeId type = types_.error_type();
  if (is_comparison(binary.op)) {
    const bool identity_compare =
        binary.op == BinaryOp::Equal || binary.op == BinaryOp::NotEqual;
    if (types_.is_numeric(operand_type) || types_.is_pointer(operand_type) ||
        types_.is_function_pointer(operand_type) ||
        types_.is_bool(operand_type) || types_.is_enum(operand_type) ||
        (identity_compare && (types_.is_class(operand_type) ||
                             types_.is_interface_value(operand_type))) ||
        types_.is_error(operand_type)) {
      type = types_.bool_type();
    } else {
      error(binary.span, DiagId::SemaInvalidOperand, "values of this type cannot be compared");
    }
  } else if (is_arithmetic(binary.op)) {
    if (types_.is_numeric(operand_type) || types_.is_error(operand_type)) {
      type = operand_type;
    } else {
      error(binary.span, DiagId::SemaInvalidOperand, "arithmetic requires numeric operands");
    }
  } else if (is_bitwise_or_shift(binary.op)) {
    if (types_.is_integer(operand_type) || types_.is_error(operand_type)) {
      type = operand_type;
    } else {
      error(binary.span, DiagId::SemaInvalidOperand, "bitwise/shift requires integer operands");
    }
  }
  return finish(add(type, hir::HirBinary{binary.op, lhs, rhs}));
}

HirExprId HirBuilder::build_nonbinary_expression(const ast::Expr& expr, TypeId expected,
                                                bool want_ref_pointer) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };

  switch (expr.kind) {
    case ast::NodeKind::IntLiteral: {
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
        case IntSuffix::None:
          if (expected.valid() && types_.is_integer(expected) &&
              types_.integer_fits(expected, literal.value)) {
            type = expected;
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
      return finish(add(type, hir::HirIntLiteral{literal.value}));
    }
    case ast::NodeKind::FloatLiteral: {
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
    case ast::NodeKind::CharLiteral:
      return finish(add(types_.char_type(),
                        hir::HirCharLiteral{static_cast<const ast::CharLiteral&>(expr).value}));
    case ast::NodeKind::BoolLiteral:
      return finish(add(types_.bool_type(),
                        hir::HirBoolLiteral{static_cast<const ast::BoolLiteral&>(expr).value}));
    case ast::NodeKind::NullLiteral: {
      const TypeId type = types_.valid(expected) &&
                                  (types_.is_pointer(expected) ||
                                   types_.is_function_pointer(expected) ||
                                   types_.is_delegate(expected) ||
                                   types_.is_interface_value(expected))
                              ? expected
                              : types_.null_type();
      return finish(add(type, hir::HirNullLiteral{}));
    }
    case ast::NodeKind::FString: {
      const auto& fstring = static_cast<const ast::FString&>(expr);
      resolve_string_contract();
      // Builds a call to a prelude formatting helper; arguments are converted to the
      // declared parameter types (integer widening, const unqualification).
      const auto call_string_helper = [&](FuncId callee, Span span,
                                          std::vector<HirExprId> args) -> HirExprId {
        if (!callee.valid() || callee.value() >= unit_.function_count()) {
          return make_error(span);
        }
        const hir::HirFunction& function = unit_.function(callee);
        for (std::size_t i = 0; i < args.size() && i < function.params.size(); ++i) {
          const TypeId target = function.locals[function.params[i].value()].type;
          if (unit_.expr(args[i]).type == target) continue;
          if (!convert_to(args[i], target)) {
            args[i] = unit_.add_expr(target, span, hir::HirCast{args[i]});
          }
        }
        note_call_arguments(callee, 0, args, span);
        return unit_.add_expr(function.return_type, span,
                              hir::HirCall{callee, std::move(args)});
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
          } else if (types_.is_integer(type)) {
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
              const std::size_t digits = pos;
              while (pos < spec.size() && spec[pos] >= '0' && spec[pos] <= '9') {
                ++pos;
              }
              if (pos > digits) {
                width = std::stoi(spec.substr(digits, pos - digits));
              }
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
            const bool padded = center || custom_pad;
            piece = call_string_helper(
                types_.is_signed_integer(type) ? string_format_int_ : string_format_uint_,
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
                                hir::HirBoolLiteral{zero_pad}),
                 unit_.add_expr(types_.bool_type(), part.expression->span,
                                hir::HirBoolLiteral{left_align})});
            if (padded) {
              piece = call_string_helper(
                  string_pad_, part.expression->span,
                  {piece,
                   unit_.add_expr(types_.isize_type(), part.expression->span,
                                  hir::HirIntLiteral{static_cast<std::uint64_t>(width)}),
                   unit_.add_expr(types_.char_type(), part.expression->span,
                                  hir::HirCharLiteral{static_cast<std::uint8_t>(fill)}),
                   unit_.add_expr(types_.int_type(), part.expression->span,
                                  hir::HirIntLiteral{center ? 2u : (left_align ? 0u : 1u)})});
            }
          } else if (types_.is_float(type)) {
            char format = 'f';
            int width = 0;
            int precision = -1;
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
              const std::size_t digits = pos;
              while (pos < spec.size() && spec[pos] >= '0' && spec[pos] <= '9') {
                ++pos;
              }
              if (pos > digits) {
                width = std::stoi(spec.substr(digits, pos - digits));
              }
              if (pos < spec.size() && spec[pos] == '.') {
                ++pos;
                const std::size_t frac = pos;
                while (pos < spec.size() && spec[pos] >= '0' && spec[pos] <= '9') {
                  ++pos;
                }
                if (pos == frac) {
                  error(part.expression->span, DiagId::SemaUnsupported,
                        "missing precision after '.'");
                } else {
                  precision = std::stoi(spec.substr(frac, pos - frac));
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
            const bool padded = center || custom_pad;
            piece = call_string_helper(
                string_format_float_, part.expression->span,
                {piece,
                 unit_.add_expr(types_.char_type(), part.expression->span,
                                hir::HirCharLiteral{static_cast<std::uint8_t>(format)}),
                 unit_.add_expr(types_.int_type(), part.expression->span,
                                hir::HirIntLiteral{static_cast<std::uint64_t>(precision)}),
                 unit_.add_expr(types_.isize_type(), part.expression->span,
                                hir::HirIntLiteral{static_cast<std::uint64_t>(
                                    padded ? 0 : width)}),
                 unit_.add_expr(types_.bool_type(), part.expression->span,
                                hir::HirBoolLiteral{left_align})});
            if (padded) {
              piece = call_string_helper(
                  string_pad_, part.expression->span,
                  {piece,
                   unit_.add_expr(types_.isize_type(), part.expression->span,
                                  hir::HirIntLiteral{static_cast<std::uint64_t>(width)}),
                   unit_.add_expr(types_.char_type(), part.expression->span,
                                  hir::HirCharLiteral{static_cast<std::uint8_t>(fill)}),
                   unit_.add_expr(types_.int_type(), part.expression->span,
                                  hir::HirIntLiteral{center ? 2u : (left_align ? 0u : 1u)})});
            }
          } else if (types_.is_bool(type)) {
            const HirExprId yes = build_string_literal("true", part.expression->span);
            const HirExprId no = build_string_literal("false", part.expression->span);
            piece = unit_.add_expr(string_type_, part.expression->span,
                                   hir::HirConditional{piece, yes, no});
          } else {
            error(part.expression->span, DiagId::SemaUnsupported,
                  "f-string interpolation supports String, integers, and bool");
            piece = make_error(expr.span);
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
    case ast::NodeKind::LambdaExpr:
      return build_lambda_expression(static_cast<const ast::LambdaExpr&>(expr), expected);
    case ast::NodeKind::New: {
      const auto& new_expr = static_cast<const ast::NewExpr&>(expr);
      const TypeId class_type =
          new_expr.type != nullptr ? lower_type(*new_expr.type) : types_.error_type();
      if (types_.is_error(class_type)) return make_error(expr.span);
      if (!new_expr.array_lengths.empty()) {
        // `new T[n0][n1]...`: only n0 may be runtime; n1... are compile-time constants
        // and become the static element type `T[][n1]...` (decision 2026-12-05).
        TypeId element = class_type;
        std::uint64_t static_count = 1;
        for (std::size_t i = new_expr.array_lengths.size(); i-- > 1;) {
          const ast::Expr* length_expr = new_expr.array_lengths[i];
          const auto constant = eval_manifest(*length_expr);
          if (!constant.has_value() ||
              constant->kind != ManifestConstant::Kind::Integer ||
              constant->integer <= 0 ||
              constant->integer > 0xFFFFFFFFll) {
            error(length_expr->span, DiagId::SemaNotConstant,
                  "only the first 'new' dimension may be runtime; the rest must be "
                  "positive compile-time constants (use a library matrix type for fully "
                  "dynamic grids)");
            return make_error(expr.span);
          }
          const auto length = static_cast<std::uint64_t>(constant->integer);
          if (static_count > 0xFFFFFFFFull / length) {
            error(length_expr->span, DiagId::SemaLiteralRange,
                  "static array element is too large");
            return make_error(expr.span);
          }
          static_count *= length;
          element = types_.array_of(element, length);
        }
        const HirExprId outer_length =
            build_expr(*new_expr.array_lengths.front(), types_.isize_type());
        FuncId leaf_ctor{};
        if (types_.is_struct(class_type)) {
          if (const auto ctor = default_constructor_for(class_type, expr.span);
              ctor.has_value()) {
            leaf_ctor = *ctor;
          }
        }
        check_ref_params_before_throw(expr.span, true);
        const TypeId array_type = types_.dynamic_array_of(element);
        return finish(add(array_type,
                          hir::HirNewArray{element, outer_length, class_type,
                                           static_count, leaf_ctor}));
      }
      if (!types_.is_class(class_type)) {
        error(expr.span, DiagId::SemaTypeMismatch,
              "'new' requires a class type");
        return make_error(expr.span);
      }
      bool any_named = false;
      bool any_positional = false;
      for (std::size_t i = 0; i < new_expr.args.size(); ++i) {
        const bool named_arg =
            i < new_expr.arg_names.size() && new_expr.arg_names[i].valid();
        any_named = any_named || named_arg;
        any_positional = any_positional || !named_arg;
      }
      if (any_named && any_positional) {
        error(expr.span, DiagId::SemaArgumentCount,
              "named arguments cannot be mixed with positional arguments");
      }
      if (!ctor_lists_.contains(class_type.value())) {
        // S07.3.R02.8: a class without a user constructor gets a synthesized zero-arg
        // constructor that applies the const default member initializers.
        (void)ensure_default_constructor(class_type, expr.span);
      }
      const std::optional<FuncId> ctor_id =
          select_constructor(class_type, new_expr.args, new_expr.arg_names,
                             any_named, expr.span);
      if (!ctor_id.has_value()) return make_error(expr.span);
      if (ctor_private_by_id_[ctor_id->value()] &&
          current_method_owner_ != class_type) {
        error(expr.span, DiagId::SemaPrivateAccess,
              "constructor of '" + std::string(types_.name(class_type)) + "' is private");
      }
      const hir::HirFunction& function = unit_.function(*ctor_id);
      std::vector<HirExprId> args;
      if (any_named) {
        args.assign(function.params.size() > 0 ? function.params.size() - 1 : 0,
                    HirExprId{});
        std::vector<bool> seen(args.size(), false);
        for (std::size_t i = 0; i < new_expr.args.size(); ++i) {
          if (i >= new_expr.arg_names.size() || !new_expr.arg_names[i].valid()) continue;
          const std::string_view name = interner_.view(new_expr.arg_names[i]);
          std::optional<std::size_t> slot;
          for (std::size_t p = 0; p + 1 < function.params.size(); ++p) {
            if (interner_.view(function.locals[function.params[p + 1].value()].name) ==
                name) {
              slot = p;
              break;
            }
          }
          if (!slot.has_value() || seen[*slot]) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "constructor for '" + std::string(types_.name(class_type)) +
                      "' has no unique parameter named '" + std::string(name) + "'");
            continue;
          }
          seen[*slot] = true;
          const hir::HirLocal& parameter =
              function.locals[function.params[*slot + 1].value()];
          args[*slot] = build_argument(*new_expr.args[i], parameter, expr.span);
        }
        if (args.size() != new_expr.args.size()) {
          error(expr.span, DiagId::SemaArgumentCount,
                "constructor named arguments must cover every parameter");
        }
      } else {
        if (new_expr.args.size() + 1 != function.params.size()) {
          error(expr.span, DiagId::SemaArgumentCount,
                "constructor for '" + std::string(types_.name(class_type)) +
                    "' expects " + std::to_string(function.params.size() - 1) +
                    " argument(s), got " + std::to_string(new_expr.args.size()));
        }
        for (std::size_t i = 0; i < new_expr.args.size(); ++i) {
          if (i + 1 < function.params.size()) {
            const hir::HirLocal& parameter =
                function.locals[function.params[i + 1].value()];
            args.push_back(build_argument(*new_expr.args[i], parameter, expr.span));
          } else {
            args.push_back(build_expr(*new_expr.args[i], types_.error_type()));
          }
        }
      }
      note_call_arguments(*ctor_id, 1, args, expr.span);
      return finish(add(class_type, hir::HirConstruct{*ctor_id, std::move(args)}));
    }
    case ast::NodeKind::ParaExpr: {
      const auto& para = static_cast<const ast::ParaExpr&>(expr);
      if (para.sections.empty()) {
        return make_error(expr.span);
      }
      if (single_threaded_) {
        error(expr.span, DiagId::SemaUnsupported,
              "'para' is not available in single-threaded builds");
      }
      std::unordered_set<std::uint32_t> first_captures;
      active_captures_ = &first_captures;
      capture_boundary_ = current_->locals.size();
      captured_this_ = false;
      const HirExprId first = build_expr(*para.sections[0], TypeId{});
      check_para_captures(expr.span);
      const TypeId element = unit_.expr(first).type;
      if (types_.is_void(element) || types_.is_error(element)) {
        error(expr.span, DiagId::SemaVoidValue,
              "each 'para' expression section must produce a value");
        return make_error(expr.span);
      }
      std::vector<HirExprId> values;
      values.push_back(first);
      for (std::size_t i = 1; i < para.sections.size(); ++i) {
        std::unordered_set<std::uint32_t> captures;
        active_captures_ = &captures;
        capture_boundary_ = current_->locals.size();
        captured_this_ = false;
        values.push_back(build_expr(*para.sections[i], element));
        check_para_captures(expr.span);
      }
      const TypeId array_type = types_.array_of(element, para.sections.size());
      return finish(add(array_type, hir::HirArrayLiteral{std::move(values)}));
    }
    case ast::NodeKind::StringLiteral: {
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
        const TypeId pointer = types_.pointer_to(types_.char_type());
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
    case ast::NodeKind::This:
      if (!current_this_.valid()) {
        error(expr.span, DiagId::SemaUnsupported,
              current_method_is_static_ ? "'this' is not available in a static method"
                                        : "'this' is only valid in methods");
        return make_error(expr.span);
      }
      {
        const TypeId this_type = current_->locals[current_this_.value()].type;
        // A value-type receiver is a pointer internally; `this` in a value context (for
        // example a `Self`-returning interface default) is its dereference.
        if (expected.valid() && types_.is_pointer(this_type) &&
            types_.info(this_type).element == expected) {
          hir::HirPlace place{current_this_, {}};
          hir::HirProjection deref;
          deref.kind = hir::HirProjection::Kind::Deref;
          place.projections.push_back(deref);
          return finish(add(expected, hir::HirPlaceRead{place}));
        }
        return finish(add(this_type, hir::HirPlaceRead{hir::HirPlace{current_this_, {}}}));
      }
    case ast::NodeKind::SizeofType: {
      const auto& sizeof_expr = static_cast<const ast::SizeofTypeExpr&>(expr);
      const TypeId operand_type =
          sizeof_expr.type != nullptr ? lower_type(*sizeof_expr.type) : types_.error_type();
      if (types_.is_void(operand_type)) {
        error(expr.span, DiagId::SemaVoidValue,
              std::string("'") + (sizeof_expr.is_alignof ? "alignof" : "sizeof") +
                  "(void)' is not allowed");
        return make_error(expr.span);
      }
      if (types_.is_error(operand_type)) return make_error(expr.span);
      const TypeInfo& info = types_.info(operand_type);
      std::uint64_t value = 0;
      if (sizeof_expr.is_alignof) {
        value = info.align;
      } else {
        value = (info.bits + 7) / 8;
      }
      return finish(add(types_.isize_type(), hir::HirIntLiteral{value}));
    }
    case ast::NodeKind::SizeofExpr: {
      const auto& sizeof_expr = static_cast<const ast::SizeofExpr&>(expr);
      const auto operand_type =
          sizeof_expr.operand != nullptr ? sizeof_operand_type(*sizeof_expr.operand)
                                         : std::nullopt;
      if (!operand_type.has_value()) {
        error(expr.span, DiagId::SemaUnknownType,
              "cannot determine the type of the '" +
                  std::string(sizeof_expr.is_alignof ? "alignof" : "sizeof") + "' operand");
        return make_error(expr.span);
      }
      if (types_.is_void(*operand_type)) {
        error(expr.span, DiagId::SemaVoidValue,
              std::string("'") + (sizeof_expr.is_alignof ? "alignof" : "sizeof") +
                  "(void)' is not allowed");
        return make_error(expr.span);
      }
      if (types_.is_error(*operand_type)) return make_error(expr.span);
      const TypeInfo& info = types_.info(*operand_type);
      const std::uint64_t value =
          sizeof_expr.is_alignof ? info.align : (info.bits + 7) / 8;
      return finish(add(types_.isize_type(), hir::HirIntLiteral{value}));
    }
    case ast::NodeKind::MatchExpr:
      return finish(build_match_expression(static_cast<const ast::MatchExpr&>(expr), expected));
    case ast::NodeKind::Offsetof: {
      const auto& offsetof_expr = static_cast<const ast::OffsetofExpr&>(expr);
      const TypeId struct_type =
          offsetof_expr.type != nullptr ? lower_type(*offsetof_expr.type) : types_.error_type();
      if (types_.is_error(struct_type)) return make_error(expr.span);
      if (!types_.is_struct(struct_type) && !types_.is_union(struct_type)) {
        error(expr.span, DiagId::SemaTypeMismatch,
              "'offsetof' requires a struct or union type");
        return make_error(expr.span);
      }
      const TypeInfo& info = types_.info(struct_type);
      for (const StructField& field : info.fields) {
        if (field.name == interner_.view(offsetof_expr.field)) {
          return finish(add(types_.isize_type(), hir::HirIntLiteral{field.offset}));
        }
      }
      error(expr.span, DiagId::SemaUnknownName,
            "struct '" + std::string(types_.name(struct_type)) + "' has no field '" +
                std::string(interner_.view(offsetof_expr.field)) + "'");
      return make_error(expr.span);
    }
    case ast::NodeKind::Identifier: {
      const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
      if (const auto local = find_local(identifier.name); local.has_value()) {
        check_local_initialized(*local, expr.span);
      }
      if (types_.valid(expected) && types_.is_variant(expected) &&
          !find_local(identifier.name)) {
        // S03.4.R02.3: a target-known variant accepts a bare zero-payload alternative.
        if (const auto alt = variant_alt(expected, interner_.view(identifier.name));
            alt.has_value() &&
            types_.info(expected).alternatives[*alt].payload.empty()) {
          return finish(add(expected, hir::HirVariantConstruct{*alt, {}}));
        }
      }
      if (!find_local(identifier.name)) {
        bool implicit_field = false;
        if (current_this_.valid() && (types_.is_struct(current_method_owner_) ||
                                      types_.is_class(current_method_owner_))) {
          const TypeInfo& info = types_.info(current_method_owner_);
          for (const StructField& field : info.fields) {
            if (field.name == interner_.view(identifier.name)) implicit_field = true;
          }
        }
        if (!implicit_field) {
          if (const auto external = find_extern_var(identifier.name, expr.span);
              external.has_value()) {
            if (unsafe_depth_ == 0) {
              error(expr.span, DiagId::SemaUnsafeRequired,
                    "reading a global variable requires an 'unsafe' block");
            }
            return finish(add(external->type, hir::HirExternRead{external->symbol}));
          }
          if (const auto function = find_function(identifier.name, expr.span);
              function.has_value()) {
            const hir::HirFunction& lowered = unit_.function(*function);
            std::vector<TypeId> params;
            bool has_move_param = false;
            for (LocalId param : lowered.params) {
              params.push_back(lowered.locals[param.value()].type);
              has_move_param =
                  has_move_param ||
                  lowered.locals[param.value()].mode == hir::ParamMode::Move;
            }
            if (has_move_param) {
              error(expr.span, DiagId::SemaUnsupported,
                    "a function with 'move' parameters cannot be used as a value");
            }
            return finish(add(
                types_.function_pointer_type(
                    params, lowered.return_type,
                    lowered.is_unsafe || lowered.is_extern || lowered.is_export,
                    lowered.is_noexcept),
                hir::HirFunctionValue{*function}));
          }
        }
      }
      if (const auto value_param = value_bindings_.find(identifier.name);
          value_param != value_bindings_.end()) {
        // A compile-time value parameter (`N: isize`) used as an expression.
        return finish(add(types_.isize_type(),
                          hir::HirIntLiteral{static_cast<std::uint64_t>(
                              value_param->second)}));
      }
      if (const auto constant = find_manifest(identifier.name, expr.span);
          constant.has_value()) {
        return finish(build_manifest_value(*constant, expr.span));
      }
      std::optional<hir::HirPlace> place = resolve_place(expr);
      if (!place) return make_error(expr.span);
      check_moved_place(*place, expr.span);
      return finish(add(place_type(*place), hir::HirPlaceRead{*place}));
    }
    case ast::NodeKind::Paren:
      return build_expr(*static_cast<const ast::ParenExpr&>(expr).inner, expected);
    case ast::NodeKind::Unary: {
      const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
      // `-9223372036854775808` (long minimum): the magnitude 2^63 is only valid directly
      // under a unary `-` (S01.4.R03.5).
      if (unary.op == UnaryOp::Negate && unary.operand != nullptr &&
          unary.operand->kind == ast::NodeKind::IntLiteral) {
        const auto& literal = static_cast<const ast::IntLiteral&>(*unary.operand);
        constexpr std::uint64_t kLongMinMagnitude = 0x8000000000000000ULL;
        if ((literal.suffix == IntSuffix::None ||
             literal.suffix == IntSuffix::L) &&
            literal.value == kLongMinMagnitude) {
          const TypeId type = expected == types_.long_type() ? expected : types_.long_type();
          return finish(add(type, hir::HirIntLiteral{kLongMinMagnitude}));
        }
      }
      if (unary.op == UnaryOp::AddressOf) {
        if (!place_capable_expr(*unary.operand) &&
            unary.operand->kind != ast::NodeKind::Paren &&
            unary.operand->kind != ast::NodeKind::Call) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "cannot take the address of a temporary value");
          return make_error(expr.span);
        }
        if (auto global = build_global_place(*unary.operand, expr.span);
            global.has_value()) {
          return finish(add(types_.pointer_to(place_type(*global)),
                            hir::HirAddressOf{*global}));
        }
        if (unary.operand->kind == ast::NodeKind::Identifier) {
          const auto& identifier =
              static_cast<const ast::IdentifierExpr&>(*unary.operand);
          if (!find_local(identifier.name)) {
            if (const auto external = find_extern_var(identifier.name, expr.span);
                external.has_value()) {
              return finish(add(types_.pointer_to(external->type),
                                hir::HirGlobalAddress{external->symbol, external->type}));
            }
          }
        }
        std::optional<hir::HirPlace> place = resolve_place(*unary.operand);
        if (!place) return make_error(expr.span);
        const TypeId place_type_ = place_type(*place);
        if (types_.is_error(place_type_)) return make_error(expr.span);
        return finish(add(types_.pointer_to(place_type_), hir::HirAddressOf{*place}));
      }
      if (unary.op == UnaryOp::Deref) {
        const HirExprId pointer = build_expr(*unary.operand, TypeId{});
        const TypeId pointer_type = unit_.expr(pointer).type;
        TypeId type = types_.error_type();
        if (types_.is_pointer(pointer_type)) {
          type = types_.info(pointer_type).element;
        } else if (!types_.is_error(pointer_type)) {
          error(expr.span, DiagId::SemaInvalidOperand, "'*' requires a pointer operand");
        }
        if (unsafe_depth_ == 0 && !types_.is_error(pointer_type)) {
          error(expr.span, DiagId::SemaUnsafeRequired,
                "dereferencing a pointer requires an 'unsafe' block");
        }
        return finish(add(type, hir::HirDeref{pointer}));
      }
      if (unary.op == UnaryOp::Move) {
        std::optional<hir::HirPlace> place = resolve_place(*unary.operand);
        if (!place) {
          error(expr.span, DiagId::SemaUnsupported, "'move' needs a variable name");
          return make_error(expr.span);
        }
        check_moved_place(*place, expr.span);
        const TypeId moved_type = place_type(*place);
        if (types_.is_error(moved_type)) return make_error(expr.span);
        if (types_.is_const(moved_type) ||
            (place->projections.empty() &&
             current_->locals[place->local.value()].is_const)) {
          error(expr.span, DiagId::SemaConstAssignment, "cannot move a const value");
          return make_error(expr.span);
        }
        if (types_.kind(moved_type) == TypeKind::Struct ||
            types_.kind(moved_type) == TypeKind::Variant ||
            types_.kind(moved_type) == TypeKind::Union) {
          std::unordered_set<std::uint32_t> seen;
          if (!type_movable(moved_type, seen)) {
            error(expr.span, DiagId::SemaUnsupported,
                  "cannot move a value of a nomove type");
          }
        }
        // Dynamic indices are not tracked; safe code cannot prove which element moved.
        // A move receiver points at an owned temporary, so moves through `this` are safe.
        const bool owned_receiver_place =
            current_receiver_by_value_ && place->local == current_this_;
        const bool dynamic_place =
            place_has_dynamic_projection(*place) && !owned_receiver_place;
        if (dynamic_place && unsafe_depth_ == 0) {
          error(expr.span, DiagId::SemaUnsafeRequired,
                "moving through a dynamic index requires an 'unsafe' block");
        }
        if (!dynamic_place) mark_place_moved(place_key(*place));
        const bool handle_move = types_.is_class(moved_type) ||
                                 types_.is_interface_value(moved_type) ||
                                 types_.is_delegate(moved_type) ||
                                 types_.is_dynamic_array(moved_type) ||
                                 types_.is_weak(moved_type);
        const HirExprId moved =
            handle_move
                ? unit_.add_expr(moved_type, expr.span, hir::HirMove{*place})
                : unit_.add_expr(moved_type, expr.span, hir::HirPlaceRead{*place});
        move_exprs_.insert(moved.value());
        return finish(moved);
      }
      if (unary.op == UnaryOp::Negate || unary.op == UnaryOp::Positive ||
          unary.op == UnaryOp::BitNot) {
        const auto operand_guess = guess_expr_type(*unary.operand);
        if (operand_guess.has_value() && types_.is_struct(*operand_guess) &&
            operator_types_.contains(operand_guess->value())) {
          std::optional<hir::HirPlace> place;
          if (place_capable_expr(*unary.operand)) place = resolve_place(*unary.operand);
          HirExprId value;
          if (!place.has_value()) value = build_expr(*unary.operand, TypeId{});
          if (auto user = build_user_unary(place, value, unary.op, expr.span)) {
            return finish(*user);
          }
          return make_error(expr.span);
        }
      }
      const TypeId operand_expected = unary.op == UnaryOp::LogicalNot ? types_.bool_type() : TypeId{};
      const HirExprId operand = build_expr(*unary.operand, operand_expected);
      const TypeId operand_type = unit_.expr(operand).type;
      if (types_.is_class(operand_type) && operator_types_.contains(operand_type.value())) {
        if (unary.op == UnaryOp::Negate || unary.op == UnaryOp::Positive ||
            unary.op == UnaryOp::BitNot) {
          if (auto user = build_user_unary(std::nullopt, operand, unary.op, expr.span)) {
            return finish(*user);
          }
          return make_error(expr.span);
        }
      }
      TypeId type = types_.error_type();
      switch (unary.op) {
        case UnaryOp::LogicalNot:
          if (types_.is_bool(operand_type) || types_.is_error(operand_type)) {
            type = types_.bool_type();
          } else {
            error(expr.span, DiagId::SemaInvalidOperand, "'not' requires a bool operand");
          }
          break;
        case UnaryOp::Negate:
        case UnaryOp::Positive:
          if (types_.is_numeric(operand_type) || types_.is_error(operand_type)) {
            type = operand_type;
          } else {
            error(expr.span, DiagId::SemaInvalidOperand, "unary operator requires a number");
          }
          break;
        case UnaryOp::BitNot:
          if (types_.is_integer(operand_type) || types_.is_error(operand_type)) {
            type = operand_type;
          } else {
            error(expr.span, DiagId::SemaInvalidOperand, "'~' requires an integer operand");
          }
          break;
        case UnaryOp::Move: break;  // handled above
        case UnaryOp::AddressOf:
        case UnaryOp::Deref:
          break;  // handled above
      }
      return finish(add(type, hir::HirUnary{unary.op, operand}));
    }
    case ast::NodeKind::Conditional: {
      const auto& conditional = static_cast<const ast::ConditionalExpr&>(expr);
      const HirExprId condition = build_expr(*conditional.condition, types_.bool_type());
      if (!types_.is_bool(unit_.expr(condition).type) && !types_.is_error(unit_.expr(condition).type)) {
        error(expr.span, DiagId::SemaTypeMismatch, "'?:' condition must be bool");
      }
      // Branch-local move state: each arm may consume a value independently; after the
      // conditional the union (possibly moved) applies (strict merge).
      const auto initial_moved = moved_places_;
      HirExprId then_expr = build_expr(*conditional.then_expr, TypeId{});
      auto then_moved = std::move(moved_places_);
      moved_places_ = initial_moved;
      HirExprId else_expr = build_expr(*conditional.else_expr, TypeId{});
      auto else_moved = std::move(moved_places_);
      moved_places_ = std::move(then_moved);
      moved_places_.insert(else_moved.begin(), else_moved.end());
      TypeId then_type = unit_.expr(then_expr).type;
      TypeId else_type = unit_.expr(else_expr).type;
      TypeId type = types_.error_type();
      if (then_type == else_type) {
        type = then_type;
      } else if (convert_to(else_expr, then_type)) {
        type = then_type;
      } else if (convert_to(then_expr, else_type)) {
        type = else_type;
      } else {
        error(expr.span, DiagId::SemaTypeMismatch,
              "'?:' branches have no common type: '" + type_name(then_type) + "' and '" +
                  type_name(else_type) + "'");
      }
      return finish(add(type, hir::HirConditional{condition, then_expr, else_expr}));
    }
    case ast::NodeKind::Call: {
      const auto& call = static_cast<const ast::CallExpr&>(expr);
      if (builtin_call_kind(call).has_value()) {
        error(expr.span, DiagId::AssertAsValue,
              "'assert'/'debug_assert' cannot be used as a value");
        return make_error(expr.span);
      }
      if (auto define = build_define_call(call); define.has_value()) return finish(*define);
      bool uses_named_args = false;
      for (InternedString name : call.arg_names) {
        uses_named_args = uses_named_args || name.valid();
      }
      if (uses_named_args) {
        bool construction = false;
        if (call.callee->kind == ast::NodeKind::Identifier) {
          const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
          if (const auto type = peek_type(interner_.view(callee.name));
              type.has_value() &&
              (types_.is_struct(*type) || types_.is_class(*type))) {
            construction = true;
          }
        }
        if (!construction) {
          error(expr.span, DiagId::SemaArgumentCount,
                "named arguments are only allowed in struct/class construction");
        }
      }
      if (call.callee != nullptr &&
          call.callee->kind != ast::NodeKind::Identifier &&
          call.callee->kind != ast::NodeKind::Field) {
        const HirExprId callee_value = build_expr(*call.callee, TypeId{});
        const TypeId callee_type = unit_.expr(callee_value).type;
        if (!types_.is_function_pointer(callee_type) &&
            !types_.is_delegate(callee_type)) {
          error(expr.span, DiagId::SemaUnsupported,
                "only direct function calls are implemented yet");
          return make_error(expr.span);
        }
        const TypeInfo& signature = types_.info(callee_type);
        if (signature.is_unsafe && unsafe_depth_ == 0) {
          error(expr.span, DiagId::SemaUnsafeRequired,
                "calling an unsafe function value requires an 'unsafe' block");
        }
        if (call.args.size() != signature.fields.size()) {
          error(expr.span, DiagId::SemaArgumentCount,
                "function value expects " +
                    std::to_string(signature.fields.size()) + " argument(s), got " +
                    std::to_string(call.args.size()));
        }
        std::vector<HirExprId> args;
        for (std::size_t i = 0; i < call.args.size(); ++i) {
          const TypeId expected = i < signature.fields.size()
                                      ? signature.fields[i].type
                                      : types_.error_type();
          args.push_back(build_expr(*call.args[i], expected));
        }
        note_unknown_call_arguments(args, expr.span);
        return finish(add(signature.element,
                          hir::HirIndirectCall{callee_value, std::move(args)}));
      }
      if (call.callee != nullptr && call.callee->kind == ast::NodeKind::Field) {
        std::vector<std::string> segments;
        const ast::Expr* cursor = call.callee;
        bool flat = true;
        while (cursor != nullptr && cursor->kind == ast::NodeKind::Field) {
          const auto& field = static_cast<const ast::FieldExpr&>(*cursor);
          if (field.arrow) {
            flat = false;
            break;
          }
          segments.insert(segments.begin(), std::string(interner_.view(field.field)));
          cursor = field.base;
        }
        if (flat && cursor != nullptr && cursor->kind == ast::NodeKind::Identifier) {
          segments.insert(segments.begin(),
                          std::string(interner_.view(
                              static_cast<const ast::IdentifierExpr&>(*cursor).name)));
        } else {
          flat = false;
        }
        if (flat && segments.size() >= 2) {
          // A local variable shadows a same-named unit in member access.
          bool shadowed_by_local = false;
          if (cursor != nullptr && cursor->kind == ast::NodeKind::Identifier) {
            shadowed_by_local =
                find_local(static_cast<const ast::IdentifierExpr&>(*cursor).name)
                    .has_value();
          }
          std::string prefix;
          for (std::size_t i = 0; i + 1 < segments.size(); ++i) {
            if (!prefix.empty()) prefix += ".";
            prefix += segments[i];
          }
          if (!shadowed_by_local && unit_by_name_.contains(prefix)) {
            const auto unit_index = unit_by_name_.find(prefix);
            if (!unit_imported(unit_index->second)) {
              error(expr.span, DiagId::SemaUnknownName,
                    "unit '" + prefix + "' is not imported; add 'use " + prefix + ";'");
              return make_error(expr.span);
            }
            const InternedString callee_name = interner_.intern(segments.back());
            const auto callee = find_qualified_function(prefix, callee_name);
            if (!callee.has_value()) {
              std::vector<const GenericFuncDecl*> qualified_generics;
              for (const GenericFuncDecl* candidate :
                   find_generic_functions(std::string(interner_.view(callee_name)))) {
                if (candidate->unit != unit_index->second) continue;
                if (candidate->visibility == ast::Visibility::Private) continue;
                if (candidate->visibility == ast::Visibility::Internal &&
                    unit_library(prefix) !=
                        unit_library(programs_[current_unit_]->unit_name)) {
                  continue;
                }
                qualified_generics.push_back(candidate);
              }
              if (!qualified_generics.empty()) {
                if (const auto* generic =
                        pick_generic_function(qualified_generics, call)) {
                  std::vector<TypeId> explicit_types;
                  if (!call.type_args.empty()) {
                    for (const ast::TypeExpr* argument : call.type_args) {
                      explicit_types.push_back(argument != nullptr
                                                   ? lower_type(*argument)
                                                   : types_.error_type());
                    }
                  }
                  std::vector<HirExprId> args;
                  if (auto instance = resolve_generic_call(
                          *generic, callee_name, call, expr.span, args,
                          call.type_args.empty() ? nullptr : &explicit_types, expected)) {
                    const TypeId result = unit_.function(*instance).return_type;
                    note_call_arguments(*instance, 0, args, expr.span);
                    HirExprId call_expr =
                        add(result, hir::HirCall{*instance, std::move(args)});
                    if (unit_.function(*instance).returns_ref) {
                      call_expr = read_ref_result(call_expr, expr.span);
                    }
                    return finish(call_expr);
                  }
                  return make_error(expr.span);
                }
              }
            }
            if (!callee.has_value()) {
              // Qualified struct construction `a.b.T(...)`.
              const auto type_found = type_symbols_.find(callee_name);
              if (unit_index != unit_by_name_.end() && type_found != type_symbols_.end()) {
                for (const TypeSymbol& symbol : type_found->second) {
                  if (symbol.unit != unit_index->second) continue;
                  if (symbol.visibility == ast::Visibility::Private) continue;
                  if (symbol.visibility == ast::Visibility::Internal &&
                      unit_library(prefix) !=
                          unit_library(programs_[current_unit_]->unit_name)) {
                    continue;
                  }
                  if (!types_.is_struct(symbol.type)) continue;
                  const TypeInfo& info = types_.info(symbol.type);
                  if (call.args.size() > info.fields.size()) {
                    error(expr.span, DiagId::SemaArgumentCount,
                          "'" + std::string(info.name) + "' expects " +
                              std::to_string(info.fields.size()) + " value(s), got " +
                              std::to_string(call.args.size()));
                  }
                  std::vector<HirExprId> values;
                  for (std::size_t i = 0; i < info.fields.size(); ++i) {
                    if (info.fields[i].is_private &&
                        current_method_owner_ != symbol.type) {
                      error(expr.span, DiagId::SemaPrivateAccess,
                            "field '" + info.fields[i].name + "' of '" + info.name +
                                "' is private");
                    }
                    const TypeId field_type = info.fields[i].type;
                    if (i < call.args.size()) {
                      values.push_back(build_expr(*call.args[i], field_type));
                    } else {
                      values.push_back(default_field_value(field_type, expr.span));
                    }
                  }
                  return finish(
                      add(symbol.type, hir::HirStructLiteral{std::move(values)}));
                }
              }
              error(expr.span, DiagId::SemaUnknownName,
                    "unit '" + prefix + "' has no visible function or struct '" +
                        segments.back() + "'");
              return make_error(expr.span);
            }
            const hir::HirFunction& function = unit_.function(*callee);
            if (function.is_extern && unsafe_depth_ == 0) {
              error(expr.span, DiagId::SemaUnsafeRequired,
                    "calling an extern function requires an 'unsafe' block");
            }
            if ((!function.is_variadic && call.args.size() > function.params.size()) ||
                (function.is_variadic && call.args.size() < function.params.size())) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "function '" + segments.back() + "' expects " +
                        std::to_string(function.params.size()) + " argument(s), got " +
                        std::to_string(call.args.size()));
            }
            std::vector<TypeId> param_types;
            std::vector<hir::ParamMode> param_modes;
            for (LocalId param : function.params) {
              param_types.push_back(function.locals[param.value()].type);
              param_modes.push_back(function.locals[param.value()].mode);
            }
            std::vector<HirExprId> args;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              const TypeId expected_arg =
                  i < param_types.size() ? param_types[i] : types_.error_type();
              const hir::ParamMode mode =
                  i < param_modes.size() ? param_modes[i] : hir::ParamMode::Value;
              const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                            expr.span, false, mode};
              args.push_back(materialize_copy(
                  build_argument(*call.args[i], parameter, expr.span), expr.span));
            }
            const TypeId call_result = function.return_type;
            const bool call_returns_ref = function.returns_ref;
            if (!function.is_variadic) fill_default_arguments(*callee, args, expr.span);
            note_call_arguments(*callee, 0, args, expr.span);
            HirExprId call_expr =
                add(call_result, hir::HirCall{*callee, std::move(args)});
            if (call_returns_ref) call_expr = read_ref_result(call_expr, expr.span);
            return finish(call_expr);
          }
        }
      }
      if (call.callee->kind == ast::NodeKind::Identifier && types_.valid(expected) &&
          types_.is_variant(expected)) {
        const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
        const std::string_view callee_name = interner_.view(callee.name);
        // S03.4.R02.3: the target type is known, so any alternative may be written bare.
        if (const auto alt = variant_alt(expected, callee_name); alt.has_value() &&
            types_.info(expected).alternatives[*alt].payload.size() == call.args.size()) {
          std::vector<HirExprId> args;
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            args.push_back(build_expr(
                *call.args[i],
                types_.info(expected).alternatives[*alt].payload[i]));
          }
          return finish(
              add(expected, hir::HirVariantConstruct{*alt, std::move(args)}));
        }
      }
      if (call.callee->kind == ast::NodeKind::Field) {
        const auto& member = static_cast<const ast::FieldExpr&>(*call.callee);
        // `V.Alt(args...)` constructs a variant alternative.
        if (!member.arrow &&
            (member.base->kind == ast::NodeKind::Identifier ||
             member.base->kind == ast::NodeKind::TypeName)) {
          if (const auto variant_type = variant_type_of_base(*member.base);
              variant_type.has_value()) {
            const TypeInfo& info = types_.info(*variant_type);
            std::optional<std::uint32_t> alternative;
            for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
              if (info.alternatives[i].name == interner_.view(member.field)) {
                alternative = static_cast<std::uint32_t>(i);
                break;
              }
            }
            if (!alternative) {
              error(expr.span, DiagId::SemaUnknownName,
                    "variant '" + std::string(info.name) + "' has no alternative '" +
                        std::string(interner_.view(member.field)) + "'");
              return make_error(expr.span);
            }
            const VariantAlt& alt = info.alternatives[*alternative];
            if (call.args.size() != alt.payload.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "alternative '" + alt.name + "' expects " +
                        std::to_string(alt.payload.size()) + " value(s), got " +
                        std::to_string(call.args.size()));
            }
            std::vector<HirExprId> args;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              const TypeId expected_arg =
                  i < alt.payload.size() ? alt.payload[i] : types_.error_type();
              args.push_back(build_expr(*call.args[i], expected_arg));
            }
            return finish(add(*variant_type,
                              hir::HirVariantConstruct{*alternative, std::move(args)}));
          }
        }
        bool via_pointer = member.arrow;
        if (!via_pointer) {
          if (const auto owner = static_call_owner(*member.base); owner.has_value()) {
            if (types_.is_interface(*owner)) {
              const std::vector<InterfaceSig>* signatures = interface_signatures(*owner);
              const InterfaceSig* signature = nullptr;
              if (signatures != nullptr) {
                for (const InterfaceSig& candidate : *signatures) {
                  if (candidate.is_static && !candidate.is_operator &&
                      candidate.name == member.field) {
                    signature = &candidate;
                    break;
                  }
                }
              }
              if (signature == nullptr || signature->declaration == nullptr ||
                  signature->declaration->body == nullptr) {
                error(expr.span, DiagId::SemaUnknownName,
                      "interface '" + std::string(types_.name(*owner)) +
                          "' has no static default method '" +
                          std::string(interner_.view(member.field)) + "'");
                return make_error(expr.span);
              }
              if (!signature->type_params.empty()) {
                const ast::FuncDecl* synthetic =
                    synthetic_interface_func(*signature->declaration);
                std::uint32_t interface_unit = current_unit_;
                if (const auto found =
                        interface_instance_decls_.find(owner->value());
                    found != interface_instance_decls_.end()) {
                  interface_unit = found->second.second;
                } else if (const auto found =
                               interface_decls_.find(std::string(types_.name(*owner)));
                           found != interface_decls_.end()) {
                  interface_unit = found->second.second;
                }
                std::vector<std::pair<InternedString, TypeId>> bindings;
                if (const auto found =
                        interface_instance_bindings_.find(owner->value());
                    found != interface_instance_bindings_.end()) {
                  bindings = found->second;
                }
                std::vector<TypeId> explicit_types;
                explicit_types.reserve(call.type_args.size());
                for (const ast::TypeExpr* argument : call.type_args) {
                  explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                               : types_.error_type());
                }
                std::vector<HirExprId> args;
                const auto instance = resolve_generic_method(
                    *owner,
                    GenericMethodDecl{synthetic, interface_unit, *owner, false, bindings},
                    member, hir::HirPlace{}, false, call, expr.span, args,
                    call.type_args.empty() ? nullptr : &explicit_types, true);
                if (!instance.has_value()) return make_error(expr.span);
                const hir::HirFunction& function = unit_.function(*instance);
                if (function.is_unsafe && unsafe_depth_ == 0) {
                  error(expr.span, DiagId::SemaUnsafeRequired,
                        "calling unsafe static method '" +
                            std::string(interner_.view(member.field)) +
                            "' requires an 'unsafe' block");
                }
                note_call_arguments(*instance, 0, args, expr.span);
                HirExprId call_expr = add(function.return_type,
                                          hir::HirCall{*instance, std::move(args)});
                if (function.returns_ref && !want_ref_pointer) {
                  call_expr = read_ref_result(call_expr, expr.span);
                }
                return finish(call_expr);
              }
              if (!call.type_args.empty() || !call.value_args.empty()) {
                error(expr.span, DiagId::SemaUnsupported,
                      "generic static interface defaults are not implemented yet");
                return make_error(expr.span);
              }
              const auto instance =
                  synthesize_static_interface_default(*owner, *signature);
              if (!instance.has_value()) return make_error(expr.span);
              const hir::HirFunction& function = unit_.function(*instance);
              std::vector<TypeId> param_types;
              std::vector<hir::ParamMode> param_modes;
              for (LocalId param : function.params) {
                param_types.push_back(function.locals[param.value()].type);
                param_modes.push_back(function.locals[param.value()].mode);
              }
              std::vector<HirExprId> args;
              for (std::size_t i = 0; i < call.args.size(); ++i) {
                const TypeId expected_arg =
                    i < param_types.size() ? param_types[i] : types_.error_type();
                const hir::ParamMode mode =
                    i < param_modes.size() ? param_modes[i] : hir::ParamMode::Value;
                const hir::HirLocal parameter{InternedString{}, expected_arg, true,
                                              false, expr.span, false, mode};
                args.push_back(materialize_copy(
                    build_argument(*call.args[i], parameter, expr.span), expr.span));
              }
              note_call_arguments(*instance, 0, args, expr.span);
              HirExprId call_expr = add(function.return_type,
                                        hir::HirCall{*instance, std::move(args)});
              if (function.returns_ref && !want_ref_pointer) {
                call_expr = read_ref_result(call_expr, expr.span);
              }
              return finish(call_expr);
            }
            const std::uint64_t key = method_key(*owner, member.field);
            const auto static_id = find_static_method(*owner, member.field);
            if (!static_id.has_value()) {
              if (const auto generic = generic_methods_.find(key);
                  generic != generic_methods_.end()) {
                std::vector<TypeId> explicit_types;
                explicit_types.reserve(call.type_args.size());
                for (const ast::TypeExpr* argument : call.type_args) {
                  explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                               : types_.error_type());
                }
                std::vector<HirExprId> args;
                const auto instance = resolve_generic_method(
                    *owner, generic->second, member, hir::HirPlace{}, false, call,
                    expr.span, args,
                    call.type_args.empty() ? nullptr : &explicit_types, true);
                if (!instance.has_value()) return make_error(expr.span);
                const hir::HirFunction& function = unit_.function(*instance);
                if (function.is_unsafe && unsafe_depth_ == 0) {
                  error(expr.span, DiagId::SemaUnsafeRequired,
                        "calling unsafe static method '" +
                            std::string(interner_.view(member.field)) +
                            "' requires an 'unsafe' block");
                }
                note_call_arguments(*instance, 0, args, expr.span);
                HirExprId call_expr = add(function.return_type,
                                          hir::HirCall{*instance, std::move(args)});
                if (function.returns_ref && !want_ref_pointer) {
                  call_expr = read_ref_result(call_expr, expr.span);
                }
                return finish(call_expr);
              }
              const InterfaceSig* generic_default = nullptr;
              TypeId generic_default_interface;
              if (const auto conformed = class_interfaces_.find(owner->value());
                  conformed != class_interfaces_.end()) {
                for (TypeId interface_type : conformed->second) {
                  const std::vector<InterfaceSig>* signatures =
                      interface_signatures(interface_type);
                  if (signatures == nullptr) continue;
                  for (const InterfaceSig& signature : *signatures) {
                    if (!signature.is_static || signature.is_operator ||
                        signature.name != member.field ||
                        signature.type_params.empty() ||
                        signature.declaration == nullptr ||
                        signature.declaration->body == nullptr) {
                      continue;
                    }
                    if (generic_default == nullptr) {
                      generic_default = &signature;
                      generic_default_interface = interface_type;
                      continue;
                    }
                    if (generic_default->declaration == signature.declaration) continue;
                    std::vector<TypeId> candidate_supers;
                    collect_supers(interface_type, candidate_supers);
                    if (std::find(candidate_supers.begin(), candidate_supers.end(),
                                  generic_default_interface) !=
                        candidate_supers.end()) {
                      generic_default = &signature;
                      generic_default_interface = interface_type;
                      continue;
                    }
                    std::vector<TypeId> chosen_supers;
                    collect_supers(generic_default_interface, chosen_supers);
                    if (std::find(chosen_supers.begin(), chosen_supers.end(),
                                  interface_type) != chosen_supers.end()) {
                      continue;
                    }
                    error(expr.span, DiagId::SemaDuplicateName,
                          "ambiguous generic static interface default '" +
                              std::string(interner_.view(member.field)) + "' for '" +
                              std::string(types_.name(*owner)) + "'");
                    return make_error(expr.span);
                  }
                }
              }
              if (generic_default != nullptr) {
                const ast::FuncDecl* synthetic =
                    synthetic_interface_func(*generic_default->declaration);
                std::uint32_t interface_unit = current_unit_;
                if (const auto found =
                        interface_instance_decls_.find(generic_default_interface.value());
                    found != interface_instance_decls_.end()) {
                  interface_unit = found->second.second;
                } else if (const auto found = interface_decls_.find(
                               std::string(types_.name(generic_default_interface)));
                           found != interface_decls_.end()) {
                  interface_unit = found->second.second;
                }
                std::vector<std::pair<InternedString, TypeId>> bindings;
                if (const auto found =
                        interface_instance_bindings_.find(generic_default_interface.value());
                    found != interface_instance_bindings_.end()) {
                  bindings = found->second;
                }
                std::vector<TypeId> explicit_types;
                explicit_types.reserve(call.type_args.size());
                for (const ast::TypeExpr* argument : call.type_args) {
                  explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                               : types_.error_type());
                }
                std::vector<HirExprId> args;
                const auto instance = resolve_generic_method(
                    *owner,
                    GenericMethodDecl{synthetic, interface_unit, *owner, false, bindings},
                    member, hir::HirPlace{}, false, call, expr.span, args,
                    call.type_args.empty() ? nullptr : &explicit_types, true);
                if (!instance.has_value()) return make_error(expr.span);
                const hir::HirFunction& function = unit_.function(*instance);
                note_call_arguments(*instance, 0, args, expr.span);
                HirExprId call_expr = add(function.return_type,
                                          hir::HirCall{*instance, std::move(args)});
                if (function.returns_ref && !want_ref_pointer) {
                  call_expr = read_ref_result(call_expr, expr.span);
                }
                return finish(call_expr);
              }
              error(expr.span, DiagId::SemaUnknownName,
                    "type '" + std::string(types_.name(*owner)) +
                        "' has no static method '" +
                        std::string(interner_.view(member.field)) + "'");
              return make_error(expr.span);
            }
            if (!call.type_args.empty() || !call.value_args.empty()) {
              error(expr.span, DiagId::SemaTypeMismatch,
                    "static method '" + std::string(interner_.view(member.field)) +
                        "' is not generic");
            }
            const hir::HirFunction& function = unit_.function(*static_id);
            if (function.is_unsafe && unsafe_depth_ == 0) {
              error(expr.span, DiagId::SemaUnsafeRequired,
                    "calling unsafe static method '" +
                        std::string(interner_.view(member.field)) +
                        "' requires an 'unsafe' block");
            }
            if (static_method_private_.contains(key) && static_method_private_.at(key) &&
                current_method_owner_ != *owner) {
              error(expr.span, DiagId::SemaPrivateAccess,
                    "static method '" + std::string(interner_.view(member.field)) +
                        "' of '" + std::string(types_.name(*owner)) + "' is private");
            }
            if (call.args.size() > function.params.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "static method '" + std::string(interner_.view(member.field)) +
                        "' expects " + std::to_string(function.params.size()) +
                        " argument(s), got " + std::to_string(call.args.size()));
            }
            std::vector<TypeId> param_types;
            std::vector<hir::ParamMode> param_modes;
            for (LocalId param : function.params) {
              param_types.push_back(function.locals[param.value()].type);
              param_modes.push_back(function.locals[param.value()].mode);
            }
            const TypeId result_type = function.return_type;
            const bool result_returns_ref = function.returns_ref;
            std::vector<HirExprId> args;
            args.reserve(call.args.size());
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              const TypeId expected_arg =
                  i < param_types.size() ? param_types[i] : types_.error_type();
              const hir::ParamMode mode =
                  i < param_modes.size() ? param_modes[i] : hir::ParamMode::Value;
              const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                            expr.span, false, mode};
              args.push_back(materialize_copy(
                  build_argument(*call.args[i], parameter, expr.span), expr.span));
            }
            fill_default_arguments(*static_id, args, expr.span);
            note_call_arguments(*static_id, 0, args, expr.span);
            HirExprId call_expr = add(result_type, hir::HirCall{*static_id, std::move(args)});
            if (result_returns_ref && !want_ref_pointer) {
              call_expr = read_ref_result(call_expr, expr.span);
            }
            return finish(call_expr);
          }
        }
        // A value-array `.length()` is a compile-time constant. Resolve it from the type
        // guess so the receiver's index expressions are not built and then discarded.
        const auto length_receiver = guess_expr_type(*member.base);
        if (!via_pointer && member.field == interner_.intern("length") &&
            length_receiver.has_value() &&
            types_.kind(*length_receiver) == TypeKind::Array) {
          if (!call.args.empty()) {
            error(expr.span, DiagId::SemaArgumentCount, "'length()' takes no arguments");
          }
          return finish(add(types_.isize_type(),
                            hir::HirIntLiteral{types_.info(*length_receiver).length}));
        }
        std::optional<hir::HirPlace> receiver;
        TypeId receiver_type = types_.error_type();
        if (via_pointer) {
          hir::HirPlace pointer_place;
          TypeId pointer_type = types_.error_type();
          if (member.base->kind == ast::NodeKind::This) {
            if (!current_this_.valid()) {
              error(expr.span, DiagId::SemaUnsupported,
              current_method_is_static_ ? "'this' is not available in a static method"
                                        : "'this' is only valid in methods");
              return make_error(expr.span);
            }
            pointer_place = hir::HirPlace{current_this_, {}};
            pointer_type = current_->locals[current_this_.value()].type;
          } else {
            std::optional<hir::HirPlace> resolved = materialize_place(*member.base);
            if (!resolved) return make_error(expr.span);
            pointer_place = *resolved;
            pointer_type = place_type(pointer_place);
          }
          if (!types_.is_pointer(pointer_type)) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "'->' requires a pointer on the left");
            return make_error(expr.span);
          }
          receiver = pointer_place;
          receiver_type = types_.info(pointer_type).element;
        } else {
          if (member.base->kind == ast::NodeKind::Call) {
            bool ref_handled = false;
            std::optional<hir::HirPlace> ref_receiver = resolve_ref_assignment_place(
                *member.base, expr.span, &ref_handled, false);
            if (ref_handled) receiver = std::move(ref_receiver);
          }
          if (!receiver.has_value()) receiver = materialize_place(*member.base);
          if (!receiver) return make_error(expr.span);
          check_moved_place(*receiver, expr.span);
          receiver_type = place_type(*receiver);
        }
        if (types_.is_weak(receiver_type)) {
          if (interner_.view(member.field) == "upgrade" && call.args.empty()) {
            const TypeId element = types_.info(receiver_type).element;
            const HirExprId weak_value = unit_.add_expr(
                receiver_type, expr.span, hir::HirPlaceRead{*receiver});
            std::vector<VariantAlt> alternatives;
            alternatives.push_back({"Some", {element}, {}});
            alternatives.push_back({"None", {}, {}});
            const TypeId option = types_.variant_type(
                "Option<" + std::to_string(element.value()) + ">",
                "Option<" + type_name(element) + ">", alternatives);
            return finish(add(option, hir::HirWeakUpgradeOption{weak_value}));
          }
          error(expr.span, DiagId::SemaUnknownName,
                "weak references only support 'upgrade()'");
          return make_error(expr.span);
        }
        if (types_.is_struct(receiver_type) || types_.is_class(receiver_type)) {
          const TypeInfo& info = types_.info(receiver_type);
          for (std::size_t i = 0; i < info.fields.size(); ++i) {
            if (info.fields[i].name != interner_.view(member.field)) continue;
            if (!types_.is_function_pointer(info.fields[i].type) &&
                !types_.is_delegate(info.fields[i].type)) {
              break;
            }
            if (info.fields[i].is_private && current_method_owner_ != receiver_type) {
              error(expr.span, DiagId::SemaPrivateAccess,
                    "field '" + std::string(interner_.view(member.field)) + "' of '" +
                        std::string(types_.name(receiver_type)) + "' is private");
            }
            hir::HirPlace callee_place = *receiver;
            if (types_.is_class(receiver_type)) {
              callee_place.projections.push_back(
                  hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
            }
            callee_place.projections.push_back(hir::HirProjection{
                hir::HirProjection::Kind::Field, HirExprId{},
                static_cast<std::uint32_t>(i)});
            const TypeInfo& signature = types_.info(info.fields[i].type);
            if (call.args.size() != signature.fields.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "function value expects " +
                        std::to_string(signature.fields.size()) + " argument(s), got " +
                        std::to_string(call.args.size()));
            }
            std::vector<HirExprId> args;
            for (std::size_t a = 0; a < call.args.size(); ++a) {
              const TypeId expected_arg =
                  a < signature.fields.size() ? signature.fields[a].type
                                              : types_.error_type();
              args.push_back(build_expr(*call.args[a], expected_arg));
            }
            const HirExprId callee_value = unit_.add_expr(
                info.fields[i].type, expr.span, hir::HirPlaceRead{callee_place});
            note_unknown_call_arguments(args, expr.span);
            return finish(add(signature.element,
                              hir::HirIndirectCall{callee_value, std::move(args)}));
          }
        }
        if (types_.is_interface_value(receiver_type)) {
          const TypeId receiver_base = types_.unqualified(receiver_type);
          const TypeId interface_type = types_.is_dynamic_interface(receiver_base)
                                            ? types_.info(receiver_base).element
                                            : receiver_base;
          const std::vector<InterfaceSig>* signatures =
              dispatchable_signatures(interface_type);
          std::optional<std::uint32_t> slot;
          const InterfaceSig* signature = nullptr;
          if (signatures != nullptr) {
            for (std::size_t i = 0; i < signatures->size(); ++i) {
              if ((*signatures)[i].name == member.field) {
                slot = static_cast<std::uint32_t>(i);
                signature = &(*signatures)[i];
                break;
              }
            }
          }
          if (!slot.has_value() || signature == nullptr) {
            bool known = false;
            if (const std::vector<InterfaceSig>* all =
                    interface_signatures(interface_type);
                all != nullptr) {
              for (const InterfaceSig& candidate : *all) {
                known = known || candidate.name == member.field;
              }
            }
            if (known) {
              error(expr.span, DiagId::SemaUnsupported,
                    "method '" + std::string(interner_.view(member.field)) +
                        "' is not dispatchable through an interface value");
            } else {
              error(expr.span, DiagId::SemaUnknownName,
                    "interface '" + type_name(interface_type) + "' has no method '" +
                        std::string(interner_.view(member.field)) + "'");
            }
            return make_error(expr.span);
          }
          if (call.args.size() != signature->params.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "method '" + std::string(interner_.view(member.field)) + "' expects " +
                      std::to_string(signature->params.size()) + " argument(s), got " +
                      std::to_string(call.args.size()));
          }
          std::vector<HirExprId> args;
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            const TypeId expected_arg =
                i < signature->params.size() ? signature->params[i] : types_.error_type();
            const hir::ParamMode mode =
                i < signature->param_modes.size() ? signature->param_modes[i]
                                                  : hir::ParamMode::Value;
            const bool by_ref = mode == hir::ParamMode::Ref ||
                                mode == hir::ParamMode::ConstRef ||
                                mode == hir::ParamMode::MoveRef;
            if (by_ref) {
              const hir::HirLocal parameter{InternedString{},
                                            types_.pointer_to(expected_arg), true,
                                            mode == hir::ParamMode::ConstRef, expr.span,
                                            true, mode};
              args.push_back(build_argument(*call.args[i], parameter, expr.span));
            } else {
              args.push_back(build_expr(*call.args[i], expected_arg));
            }
          }
          const HirExprId receiver_value = unit_.add_expr(
              receiver_type, member.base->span, hir::HirPlaceRead{*receiver});
          note_unknown_call_arguments(args, expr.span);
          const TypeId result_type =
              signature->returns_ref
                  ? types_.pointer_to(signature->return_type)
                  : signature->return_type;
          HirExprId call = add(result_type, hir::HirDynamicCall{receiver_value,
                                                                interface_type, *slot,
                                                                std::move(args)});
          if (signature->returns_ref) {
            if (unsafe_depth_ == 0) {
              error(expr.span, DiagId::SemaUnsafeRequired,
                    "dynamic ref-returning calls require an 'unsafe' block");
            }
            call = read_ref_result(call, expr.span);
          }
          return finish(call);
        }
        if (types_.kind(receiver_type) == TypeKind::Array &&
            interner_.view(member.field) == "length") {
          if (!call.args.empty()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "'length()' takes no arguments");
          }
          return finish(add(types_.isize_type(),
                            hir::HirIntLiteral{types_.info(receiver_type).length}));
        }
        if (types_.is_dynamic_array(receiver_type) &&
            interner_.view(member.field) == "length") {
          if (!call.args.empty()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "'length()' takes no arguments");
          }
          const HirExprId value = unit_.add_expr(
              receiver_type, member.base->span, hir::HirPlaceRead{*receiver});
          return finish(
              add(types_.isize_type(), hir::HirDynamicLength{value}));
        }
        if (!types_.is_struct(receiver_type) && !types_.is_class(receiver_type) &&
            !types_.is_variant(receiver_type)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "method call on a value that is not a struct, class, or variant");
          return make_error(expr.span);
        }
        const MethodResolution resolved = resolve_method(receiver_type, member.field);
        if (resolved.const_violation) {
          error(expr.span, DiagId::SemaConstMethod,
                "cannot call non-const method '" +
                    std::string(interner_.view(member.field)) +
                    "' through a const view");
          return make_error(expr.span);
        }
        if (resolved.ambiguous) {
          error(expr.span, DiagId::SemaDuplicateName,
                "ambiguous extension method '" +
                    std::string(interner_.view(member.field)) + "' for '" +
                    std::string(types_.name(receiver_type)) + "'");
          return make_error(expr.span);
        }
        if (!resolved.found) {
          const GenericMethodResolution generic =
              resolve_generic_method_decl(receiver_type, member.field);
          if (generic.ambiguous) {
            error(expr.span, DiagId::SemaDuplicateName,
                  "ambiguous extension method '" +
                      std::string(interner_.view(member.field)) + "' for '" +
                      std::string(types_.name(receiver_type)) + "'");
            return make_error(expr.span);
          }
          if (generic.declaration.has_value()) {
            std::vector<TypeId> explicit_types;
            explicit_types.reserve(call.type_args.size());
            for (const ast::TypeExpr* argument : call.type_args) {
              explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                           : types_.error_type());
            }
            std::vector<HirExprId> generic_args;
            hir::HirPlace receiver_place = *receiver;
            bool receiver_via_pointer = via_pointer;
            if (generic.declaration.has_value() &&
                generic.declaration->declaration != nullptr &&
                generic.declaration->declaration->is_move_method) {
              const auto prepared = prepare_move_receiver(
                  *member.base, receiver_type, expr.span, via_pointer, receiver);
              if (!prepared.has_value()) return make_error(expr.span);
              receiver_place = *prepared;
              receiver_type = types_.unqualified(receiver_type);
              receiver_via_pointer = false;
            }
            if (auto instance = resolve_generic_method(
                    receiver_type, *generic.declaration, member, receiver_place,
                    receiver_via_pointer, call, expr.span, generic_args,
                    call.type_args.empty() ? nullptr : &explicit_types)) {
              const TypeId result = unit_.function(*instance).return_type;
              note_call_arguments(*instance, 0, generic_args, expr.span);
              HirExprId call =
                  add(result, hir::HirCall{*instance, std::move(generic_args)});
              if (unit_.function(*instance).returns_ref) {
                call = read_ref_result(call, expr.span);
              }
              return finish(call);
            }
            return make_error(expr.span);
          }
          if (resolved.has_invisible || generic.has_invisible) {
            const std::uint32_t unit = resolved.has_invisible
                                           ? resolved.invisible_unit
                                           : generic.invisible_unit;
            error(expr.span, DiagId::SemaUnknownName,
                  "extension method '" + std::string(interner_.view(member.field)) +
                      "' is not visible; add 'use " +
                      std::string(programs_[unit]->unit_name) + ";'");
            return make_error(expr.span);
          }
          error(expr.span, DiagId::SemaUnknownName,
                "struct '" + std::string(types_.name(receiver_type)) + "' has no method '" +
                    std::string(interner_.view(member.field)) + "'");
          return make_error(expr.span);
        }
        const FuncId callee = resolved.id;
        if (!call.type_args.empty()) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "method '" + std::string(interner_.view(member.field)) +
                    "' is not generic");
        }
        const hir::HirFunction& function = unit_.function(callee);
        if (function.is_unsafe && unsafe_depth_ == 0) {
          error(expr.span, DiagId::SemaUnsafeRequired,
                "calling unsafe method '" + std::string(interner_.view(member.field)) +
                    "' requires an 'unsafe' block");
        }
        if (method_private_[method_key(receiver_type, member.field)] &&
            current_method_owner_ != receiver_type) {
          error(expr.span, DiagId::SemaPrivateAccess,
                "method '" + std::string(interner_.view(member.field)) + "' of '" +
                    std::string(types_.name(receiver_type)) + "' is private");
        }
        if (current_method_is_const_ && !function.is_const_method &&
            receiver->local == current_this_) {
          error(expr.span, DiagId::SemaConstMethod,
                "const method cannot call a non-const method on 'this'");
        }
        if (function.is_move_method) {
          const auto prepared = prepare_move_receiver(
              *member.base, receiver_type, expr.span, via_pointer, receiver);
          if (!prepared.has_value()) return make_error(expr.span);
          receiver = *prepared;
          receiver_type = types_.unqualified(receiver_type);
          via_pointer = false;
        }
        if (call.args.size() + 1 > function.params.size()) {
          error(expr.span, DiagId::SemaArgumentCount,
                "method '" + std::string(interner_.view(member.field)) + "' expects " +
                    std::to_string(function.params.size() - 1) + " argument(s), got " +
                    std::to_string(call.args.size()));
        }

        std::vector<HirExprId> args;
        args.reserve(call.args.size() + 1);
        std::vector<TypeId> param_types;
        std::vector<hir::ParamMode> param_modes;
        param_types.reserve(function.params.size());
        param_modes.reserve(function.params.size());
        for (LocalId param : function.params) {
          param_types.push_back(function.locals[param.value()].type);
          param_modes.push_back(function.locals[param.value()].mode);
        }
        if (types_.is_class(receiver_type)) {
          // Class methods take the handle itself as `this`.
          args.push_back(unit_.add_expr(receiver_type, member.base->span,
                                        hir::HirPlaceRead{*receiver}));
        } else if (via_pointer) {
          if (unsafe_depth_ == 0) {
            error(member.base->span, DiagId::SemaUnsafeRequired,
                  "calling a method through a pointer requires an 'unsafe' block");
          }
          args.push_back(unit_.add_expr(types_.pointer_to(receiver_type), member.base->span,
                                        hir::HirPlaceRead{*receiver}));
        } else {
          require_aligned_place(*receiver, receiver_type, member.base->span,
                                "method receiver");
          args.push_back(unit_.add_expr(types_.pointer_to(receiver_type), member.base->span,
                                        hir::HirAddressOf{*receiver}));
        }
        for (std::size_t i = 0; i < call.args.size(); ++i) {
          const TypeId expected_arg =
              i + 1 < param_types.size() ? param_types[i + 1] : types_.error_type();
          const hir::ParamMode mode =
              i + 1 < param_modes.size() ? param_modes[i + 1] : hir::ParamMode::Value;
          const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                        expr.span, false, mode};
          args.push_back(materialize_copy(build_argument(*call.args[i], parameter, expr.span),
                                          expr.span));
        }
        fill_default_arguments(callee, args, expr.span);
        note_call_arguments(callee, 0, args, expr.span);
        HirExprId call_expr = add(function.return_type, hir::HirCall{callee, std::move(args)});
        if (unit_.function(callee).returns_ref && !want_ref_pointer) {
          call_expr = read_ref_result(call_expr, expr.span);
        }
        return finish(call_expr);
      }
      if (call.callee->kind != ast::NodeKind::Identifier) {
        error(expr.span, DiagId::SemaUnsupported, "only direct function calls are implemented yet");
        return make_error(expr.span);
      }
      const auto& callee_name = static_cast<const ast::IdentifierExpr&>(*call.callee).name;
      std::optional<TypeId> named = peek_type(interner_.view(callee_name));
      if (!named.has_value()) named = builtin_error_class(interner_.view(callee_name));
      if (named.has_value() &&
          (types_.is_struct(*named) || types_.is_class(*named))) {
        const TypeId struct_type = *named;
        if (types_.is_class(struct_type) &&
            !builtin_error_class(interner_.view(callee_name)).has_value()) {
          // S04.1.R02.1: class objects are created only with `new C` / `new C(...)`.
          error(expr.span, DiagId::SemaUnsupported,
                "class '" + type_name(struct_type) +
                    "' cannot be constructed with '" + type_name(struct_type) +
                    "(...)'; use 'new " + type_name(struct_type) + "'");
          return make_error(expr.span);
        }
        const TypeInfo& info = types_.info(struct_type);
        bool has_ctor = ctor_lists_.contains(struct_type.value());
        if (!has_ctor && types_.is_class(struct_type)) {
          // S07.3.R02.8: synthesized zero-arg constructor with default initializers.
          (void)ensure_default_constructor(struct_type, expr.span);
          has_ctor = true;
        }
        bool any_named = false;
        bool any_positional = false;
        for (std::size_t i = 0; i < call.args.size(); ++i) {
          const bool named_arg = i < call.arg_names.size() && call.arg_names[i].valid();
          any_named = any_named || named_arg;
          any_positional = any_positional || !named_arg;
        }
        if (any_named && any_positional) {
          error(expr.span, DiagId::SemaArgumentCount,
                "named arguments cannot be mixed with positional arguments");
        }
        if (has_ctor) {
          const std::optional<FuncId> ctor_id =
              select_constructor(struct_type, call.args, call.arg_names,
                                 any_named, expr.span);
          if (!ctor_id.has_value()) return make_error(expr.span);
          if (ctor_private_by_id_[ctor_id->value()] &&
              current_method_owner_ != struct_type) {
            error(expr.span, DiagId::SemaPrivateAccess,
                  "constructor of '" + std::string(info.name) + "' is private");
          }
          const hir::HirFunction& function = unit_.function(*ctor_id);
          if (any_named) {
            std::vector<HirExprId> args(function.params.size() > 0 ? function.params.size() - 1 : 0,
                                        HirExprId{});
            std::vector<bool> seen(args.size(), false);
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              if (i >= call.arg_names.size() || !call.arg_names[i].valid()) continue;
              const std::string_view name = interner_.view(call.arg_names[i]);
              std::optional<std::size_t> slot;
              for (std::size_t p = 0; p + 1 < function.params.size(); ++p) {
                if (interner_.view(function.locals[function.params[p + 1].value()].name) == name) {
                  slot = p;
                  break;
                }
              }
              if (!slot.has_value() || seen[*slot]) {
                error(expr.span, DiagId::SemaArgumentCount,
                      "constructor for '" + std::string(info.name) +
                          "' has no unique parameter named '" + std::string(name) + "'");
                continue;
              }
              seen[*slot] = true;
              const hir::HirLocal& parameter =
                  function.locals[function.params[*slot + 1].value()];
              args[*slot] = build_argument(*call.args[i], parameter, expr.span);
            }
            if (args.size() != call.args.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "constructor named arguments must cover every parameter");
            }
            note_call_arguments(*ctor_id, 1, args, expr.span);
            return finish(add(struct_type,
                              hir::HirConstruct{*ctor_id, std::move(args)}));
          }
          if (call.args.size() + 1 != function.params.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "constructor for '" + std::string(info.name) + "' expects " +
                      std::to_string(function.params.size() - 1) + " argument(s), got " +
                      std::to_string(call.args.size()));
          }
          std::vector<HirExprId> args;
          args.reserve(call.args.size());
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            if (i + 1 < function.params.size()) {
              const hir::HirLocal& parameter =
                  function.locals[function.params[i + 1].value()];
              args.push_back(build_argument(*call.args[i], parameter, expr.span));
            } else {
              args.push_back(build_expr(*call.args[i], types_.error_type()));
            }
          }
          note_call_arguments(*ctor_id, 1, args, expr.span);
          return finish(add(struct_type, hir::HirConstruct{*ctor_id, std::move(args)}));
        }

        if (call.args.size() > info.fields.size()) {
          error(expr.span, DiagId::SemaArgumentCount,
                "'" + std::string(info.name) + "' has " + std::to_string(info.fields.size()) +
                    " field(s), got " + std::to_string(call.args.size()) + " value(s)");
        }
        std::vector<HirExprId> values;
        values.reserve(info.fields.size());
        if (any_named) {
          values.assign(info.fields.size(), HirExprId{});
          std::vector<bool> seen(info.fields.size(), false);
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            if (i >= call.arg_names.size() || !call.arg_names[i].valid()) continue;
            const std::string_view name = interner_.view(call.arg_names[i]);
            std::optional<std::size_t> slot;
            for (std::size_t f = 0; f < info.fields.size(); ++f) {
              if (info.fields[f].name == std::string(name)) {
                slot = f;
                break;
              }
            }
            if (!slot.has_value() || seen[*slot]) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "'" + std::string(info.name) + "' has no unique field named '" +
                        std::string(name) + "'");
              continue;
            }
            seen[*slot] = true;
            if (info.fields[*slot].is_private && current_method_owner_ != struct_type) {
              error(expr.span, DiagId::SemaPrivateAccess,
                    "field '" + info.fields[*slot].name + "' of '" + info.name +
                        "' is private");
            }
            values[*slot] = build_expr(*call.args[i], info.fields[*slot].type);
          }
          for (std::size_t f = 0; f < info.fields.size(); ++f) {
            if (values[f].valid()) continue;
            error(expr.span, DiagId::SemaArgumentCount,
                  "missing named initializer for field '" + info.fields[f].name + "'");
            values[f] = zero_expr(info.fields[f].type, expr.span);
          }
          return finish(add(struct_type, hir::HirStructLiteral{std::move(values)}));
        }
        const ast::StructDecl* declaration = nullptr;
        for (const auto& [type, decl] : declared_structs_) {
          if (type == struct_type) {
            declaration = decl;
            break;
          }
        }
        if (declaration == nullptr) {
          if (const auto found = generic_instance_decls_.find(struct_type.value());
              found != generic_instance_decls_.end()) {
            declaration = found->second;
          }
        }
        for (std::size_t i = 0; i < info.fields.size(); ++i) {
          if (info.fields[i].is_private && current_method_owner_ != struct_type) {
            error(expr.span, DiagId::SemaPrivateAccess,
                  "field '" + info.fields[i].name + "' of '" + info.name + "' is private");
          }
          const TypeId field_type = info.fields[i].type;
          if (i < call.args.size()) {
            values.push_back(build_expr(*call.args[i], field_type));
          } else {
            const bool has_default =
                declaration != nullptr && i < declaration->fields.size() &&
                declaration->fields[i].default_init != nullptr;
            if (info.fields[i].is_const && !has_default) {
              error(expr.span, DiagId::SemaMissingInitializer,
                    "const field '" + info.fields[i].name + "' must be initialized");
            }
            values.push_back(default_field_value(field_type, expr.span));
          }
        }
        return finish(add(struct_type, hir::HirStructLiteral{std::move(values)}));
      }

      if (call.type_args.empty()) {
        const auto local = find_local(callee_name);
        if (local.has_value() &&
            (types_.is_function_pointer(current_->locals[local->value()].type) ||
             types_.is_delegate(current_->locals[local->value()].type))) {
          const TypeInfo& signature =
              types_.info(current_->locals[local->value()].type);
          if (signature.is_unsafe && unsafe_depth_ == 0) {
            error(expr.span, DiagId::SemaUnsafeRequired,
                  "calling an unsafe function value requires an 'unsafe' block");
          }
          if (call.args.size() != signature.fields.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "function value expects " +
                      std::to_string(signature.fields.size()) + " argument(s), got " +
                      std::to_string(call.args.size()));
          }
          std::vector<HirExprId> args;
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            const TypeId expected = i < signature.fields.size()
                                        ? signature.fields[i].type
                                        : types_.error_type();
            args.push_back(build_expr(*call.args[i], expected));
          }
          const HirExprId callee_value = unit_.add_expr(
              current_->locals[local->value()].type, expr.span,
              hir::HirPlaceRead{hir::HirPlace{*local, {}}});
          note_unknown_call_arguments(args, expr.span);
          return finish(add(signature.element,
                            hir::HirIndirectCall{callee_value, std::move(args)}));
        }
        if (const auto constant = find_manifest(callee_name, expr.span);
            constant.has_value() &&
            constant->kind == ManifestConstant::Kind::Function) {
          const HirExprId callee_value = build_manifest_value(*constant, expr.span);
          const TypeId callee_type = unit_.expr(callee_value).type;
          if (types_.is_function_pointer(callee_type) ||
              types_.is_delegate(callee_type)) {
            const TypeInfo& signature = types_.info(callee_type);
            if (signature.is_unsafe && unsafe_depth_ == 0) {
              error(expr.span, DiagId::SemaUnsafeRequired,
                    "calling an unsafe function value requires an 'unsafe' block");
            }
            if (call.args.size() != signature.fields.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "function value expects " +
                        std::to_string(signature.fields.size()) + " argument(s), got " +
                        std::to_string(call.args.size()));
            }
            std::vector<HirExprId> args;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              const TypeId expected = i < signature.fields.size()
                                          ? signature.fields[i].type
                                          : types_.error_type();
              args.push_back(build_expr(*call.args[i], expected));
            }
            note_unknown_call_arguments(args, expr.span);
            return finish(add(signature.element,
                              hir::HirIndirectCall{callee_value, std::move(args)}));
          }
        }
      }
      if (!call.type_args.empty()) {
        std::vector<TypeId> explicit_types;
        explicit_types.reserve(call.type_args.size());
        for (const ast::TypeExpr* argument : call.type_args) {
          explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                       : types_.error_type());
        }
        const std::string generic_name(interner_.view(callee_name));
        const auto candidates = find_generic_functions(generic_name);
        bool ambiguous = false;
        const auto* generic = pick_generic_function(candidates, call, &ambiguous);
        if (ambiguous) {
          error(expr.span, DiagId::SemaDuplicateName,
                "generic function `" + generic_name +
                    "` is ambiguous; qualify it with a unit name");
          return make_error(expr.span);
        }
        if (generic != nullptr) {
          std::vector<HirExprId> explicit_args;
          if (auto instance = resolve_generic_call(*generic, callee_name, call,
                                                   expr.span, explicit_args,
                                                   &explicit_types, expected)) {
            const TypeId result = unit_.function(*instance).return_type;
            note_call_arguments(*instance, 0, explicit_args, expr.span);
            HirExprId call =
                add(result, hir::HirCall{*instance, std::move(explicit_args)});
            if (unit_.function(*instance).returns_ref) {
              call = read_ref_result(call, expr.span);
            }
            return finish(call);
          }
          return make_error(expr.span);
        }
        if (const auto generic = generic_decls_.find(generic_name);
            generic != generic_decls_.end()) {
          const TypeId instance =
              instantiate_generic_class(generic->second, explicit_types, {}, expr.span);
          if (types_.is_error(instance)) return make_error(expr.span);
          const auto ctor = ctor_ids_.find(instance.value());
          if (ctor == ctor_ids_.end()) {
            if (!generic->second.declaration->is_class && call.args.empty()) {
              return finish(zero_expr(instance, expr.span));
            }
            error(expr.span, DiagId::SemaUnsupported,
                  "'" + type_name(instance) +
                      "' must declare a constructor before construction");
            return make_error(expr.span);
          }
          const hir::HirFunction& constructor = unit_.function(ctor->second);
          if (call.args.size() + 1 != constructor.params.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "constructor for '" + type_name(instance) + "' expects " +
                      std::to_string(constructor.params.size() - 1) +
                      " argument(s), got " + std::to_string(call.args.size()));
          }
          std::vector<HirExprId> args;
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            const TypeId expected_arg =
                i + 1 < constructor.params.size()
                    ? constructor.locals[constructor.params[i + 1].value()].type
                    : types_.error_type();
            args.push_back(materialize_copy(build_expr(*call.args[i], expected_arg), expr.span));
          }
          note_call_arguments(ctor->second, 1, args, expr.span);
          return finish(add(instance,
                            hir::HirConstruct{ctor->second, std::move(args)}));
        }
        error(expr.span, DiagId::SemaUnsupported,
              "explicit type arguments apply only to generic functions and types");
        return make_error(expr.span);
      }

      auto callee = find_function(callee_name, expr.span);
      std::vector<HirExprId> generic_args;
      bool generic_resolved = false;
      if (!callee) {
        const auto candidates =
            find_generic_functions(std::string(interner_.view(callee_name)));
        bool ambiguous = false;
        const auto* generic = pick_generic_function(candidates, call, &ambiguous);
        if (ambiguous) {
          error(expr.span, DiagId::SemaDuplicateName,
                "generic function `" + std::string(interner_.view(callee_name)) +
                    "` is ambiguous; qualify it with a unit name");
          return make_error(expr.span);
        }
        if (generic != nullptr) {
          if (auto instance = resolve_generic_call(*generic, callee_name, call,
                                                   expr.span, generic_args, nullptr,
                                                   expected)) {
            callee = instance;
            generic_resolved = true;
          }
        }
      }
      if (!callee && current_this_.valid()) {
        // Unqualified `method(...)` inside a method calls the method on `this`.
        const MethodResolution this_method =
            resolve_method(current_method_owner_, callee_name);
        if (this_method.ambiguous) {
          error(expr.span, DiagId::SemaDuplicateName,
                "ambiguous extension method '" +
                    std::string(interner_.view(callee_name)) + "' for '" +
                    std::string(types_.name(current_method_owner_)) + "'");
          return make_error(expr.span);
        }
        if (!this_method.found && this_method.has_invisible) {
          error(expr.span, DiagId::SemaUnknownName,
                "extension method '" + std::string(interner_.view(callee_name)) +
                    "' is not visible; add 'use " +
                    std::string(programs_[this_method.invisible_unit]->unit_name) + ";'");
          return make_error(expr.span);
        }
        if (this_method.found) {
          const FuncId method = this_method.id;
          const hir::HirFunction& function = unit_.function(method);
          if (current_method_is_const_ && !function.is_const_method) {
            error(expr.span, DiagId::SemaConstMethod,
                  "const method cannot call a non-const method on 'this'");
          }
          if (call.args.size() + 1 > function.params.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "method '" + std::string(interner_.view(callee_name)) + "' expects " +
                      std::to_string(function.params.size() - 1) + " argument(s), got " +
                      std::to_string(call.args.size()));
          }
          const TypeId method_result = function.return_type;
          std::vector<TypeId> param_types;
          std::vector<hir::ParamMode> param_modes;
          param_types.reserve(function.params.size());
          param_modes.reserve(function.params.size());
          for (LocalId param : function.params) {
            param_types.push_back(function.locals[param.value()].type);
            param_modes.push_back(function.locals[param.value()].mode);
          }
          std::vector<HirExprId> args;
          args.reserve(call.args.size() + 1);
          args.push_back(unit_.add_expr(param_types[0], expr.span,
                                        hir::HirPlaceRead{hir::HirPlace{current_this_, {}}}));
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            const TypeId expected_arg =
                i + 1 < param_types.size() ? param_types[i + 1] : types_.error_type();
            const hir::ParamMode mode =
                i + 1 < param_modes.size() ? param_modes[i + 1] : hir::ParamMode::Value;
            const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                          expr.span, false, mode};
            args.push_back(build_argument(*call.args[i], parameter, expr.span));
          }
          fill_default_arguments(method, args, expr.span);
          note_call_arguments(method, 0, args, expr.span);
          HirExprId call_expr = add(method_result, hir::HirCall{method, std::move(args)});
          if (unit_.function(method).returns_ref && !want_ref_pointer) {
            call_expr = read_ref_result(call_expr, expr.span);
          }
          return finish(call_expr);
        }
      }
      if (!callee && call.args.empty() && !find_local(callee_name)) {
        if (const auto binding = type_bindings_.find(callee_name);
            binding != type_bindings_.end()) {
          return finish(zero_expr(binding->second, expr.span));
        }
      }
      if (!callee && call.type_args.empty() && expected.valid() &&
          !types_.is_error(expected)) {
        const TypeId target = types_.unqualified(expected);
        if (const auto args = generic_instance_args_.find(target.value());
            args != generic_instance_args_.end()) {
          const auto generic = generic_decls_.find(args->second.name);
          if (generic != generic_decls_.end() &&
              !generic->second.declaration->is_class) {
            const TypeId struct_type = target;
            const TypeInfo& info = types_.info(struct_type);
            if (!ctor_lists_.contains(struct_type.value())) {
              if (call.args.empty()) return finish(zero_expr(struct_type, expr.span));
              error(expr.span, DiagId::SemaUnsupported,
                    "'" + std::string(info.name) +
                        "' must declare a constructor before construction");
              return make_error(expr.span);
            }
            bool any_named = false;
            bool any_positional = false;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              const bool named_arg = i < call.arg_names.size() &&
                                     call.arg_names[i].valid();
              any_named = any_named || named_arg;
              any_positional = any_positional || !named_arg;
            }
            if (any_named && any_positional) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "named arguments cannot be mixed with positional arguments");
            }
            const std::optional<FuncId> ctor_id =
                select_constructor(struct_type, call.args, call.arg_names,
                                   any_named, expr.span);
            if (!ctor_id.has_value()) return make_error(expr.span);
            if (ctor_private_by_id_[ctor_id->value()] &&
                current_method_owner_ != struct_type) {
              error(expr.span, DiagId::SemaPrivateAccess,
                    "constructor of '" + std::string(info.name) + "' is private");
            }
            const hir::HirFunction& function = unit_.function(*ctor_id);
            if (any_named) {
              std::vector<HirExprId> args(
                  function.params.size() > 0 ? function.params.size() - 1 : 0,
                  HirExprId{});
              std::vector<bool> seen(args.size(), false);
              for (std::size_t i = 0; i < call.args.size(); ++i) {
                if (i >= call.arg_names.size() || !call.arg_names[i].valid()) continue;
                const std::string_view name = interner_.view(call.arg_names[i]);
                std::optional<std::size_t> slot;
                for (std::size_t p = 0; p + 1 < function.params.size(); ++p) {
                  if (interner_.view(
                          function.locals[function.params[p + 1].value()].name) == name) {
                    slot = p;
                    break;
                  }
                }
                if (!slot.has_value() || seen[*slot]) {
                  error(expr.span, DiagId::SemaArgumentCount,
                        "constructor for '" + std::string(info.name) +
                            "' has no unique parameter named '" + std::string(name) + "'");
                  continue;
                }
                seen[*slot] = true;
                const hir::HirLocal& parameter =
                    function.locals[function.params[*slot + 1].value()];
                args[*slot] = build_argument(*call.args[i], parameter, expr.span);
              }
              if (args.size() != call.args.size()) {
                error(expr.span, DiagId::SemaArgumentCount,
                      "constructor named arguments must cover every parameter");
              }
              note_call_arguments(*ctor_id, 1, args, expr.span);
              return finish(add(struct_type,
                                hir::HirConstruct{*ctor_id, std::move(args)}));
            }
            if (call.args.size() + 1 != function.params.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "constructor for '" + std::string(info.name) + "' expects " +
                        std::to_string(function.params.size() - 1) +
                        " argument(s), got " + std::to_string(call.args.size()));
            }
            std::vector<HirExprId> args;
            args.reserve(call.args.size());
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              if (i + 1 < function.params.size()) {
                const hir::HirLocal& parameter =
                    function.locals[function.params[i + 1].value()];
                args.push_back(build_argument(*call.args[i], parameter, expr.span));
              } else {
                args.push_back(build_expr(*call.args[i], types_.error_type()));
              }
            }
            note_call_arguments(*ctor_id, 1, args, expr.span);
            return finish(add(struct_type,
                              hir::HirConstruct{*ctor_id, std::move(args)}));
          }
        }
      }
      if (!callee) {
        if (find_local(callee_name)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "called value is not a function or delegate");
        } else {
          error(expr.span, DiagId::SemaUnknownName,
                "unknown function '" + std::string(interner_.view(callee_name)) + "'");
        }
        return make_error(expr.span);
      }
      const hir::HirFunction& function = unit_.function(*callee);
      if (function.is_extern && unsafe_depth_ == 0) {
        error(expr.span, DiagId::SemaUnsafeRequired,
              "calling an extern function requires an 'unsafe' block");
      }
      if ((!function.is_variadic && call.args.size() > function.params.size()) ||
          (function.is_variadic && call.args.size() < function.params.size())) {
        error(expr.span, DiagId::SemaArgumentCount,
              "function '" + std::string(interner_.view(function.name)) + "' expects " +
                  std::to_string(function.params.size()) + " argument(s), got " +
                  std::to_string(call.args.size()));
      }
      // Building arguments may instantiate generic functions and reallocate the function
      // table, so capture the signature facts first.
      const TypeId call_result = function.return_type;
      const bool call_returns_ref = function.returns_ref;
      std::vector<TypeId> param_types;
      std::vector<hir::ParamMode> param_modes;
      param_types.reserve(function.params.size());
      param_modes.reserve(function.params.size());
      for (LocalId param : function.params) {
        param_types.push_back(function.locals[param.value()].type);
        param_modes.push_back(function.locals[param.value()].mode);
      }
      std::vector<HirExprId> args;
      if (generic_resolved) {
        args = std::move(generic_args);
      } else {
        for (std::size_t i = 0; i < call.args.size(); ++i) {
          const TypeId expected_arg =
              i < param_types.size() ? param_types[i] : types_.error_type();
          const hir::ParamMode mode =
              i < param_modes.size() ? param_modes[i] : hir::ParamMode::Value;
          const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                        expr.span, false, mode};
          args.push_back(materialize_copy(build_argument(*call.args[i], parameter, expr.span),
                                          expr.span));
        }
      }
      if (!generic_resolved && !function.is_variadic) {
        fill_default_arguments(*callee, args, expr.span);
      }
      note_call_arguments(*callee, 0, args, expr.span);
      HirExprId call_expr = add(call_result, hir::HirCall{*callee, std::move(args)});
      if (call_returns_ref && !want_ref_pointer) call_expr = read_ref_result(call_expr, expr.span);
      return finish(call_expr);
    }
    case ast::NodeKind::Field: {
      if (auto global = build_global_place(expr, expr.span); global.has_value()) {
        return finish(add(place_type(*global),
                          hir::HirPlaceRead{*global}));
      }
      const auto& field_expr = static_cast<const ast::FieldExpr&>(expr);
      if (!field_expr.arrow &&
          (field_expr.base->kind == ast::NodeKind::Identifier ||
           field_expr.base->kind == ast::NodeKind::TypeName)) {
        if (field_expr.base->kind == ast::NodeKind::Identifier) {
          const auto& base = static_cast<const ast::IdentifierExpr&>(*field_expr.base);
          if (const auto enum_type = peek_type(interner_.view(base.name));
              enum_type.has_value() && types_.is_enum(*enum_type)) {
            const TypeInfo& info = types_.info(*enum_type);
            for (const EnumVariant& variant : info.variants) {
              if (variant.name == interner_.view(field_expr.field)) {
                return finish(add(*enum_type,
                                  hir::HirIntLiteral{static_cast<std::uint64_t>(variant.value)}));
              }
            }
            error(expr.span, DiagId::SemaUnknownName,
                  "enum '" + std::string(info.name) + "' has no variant '" +
                      std::string(interner_.view(field_expr.field)) + "'");
            return make_error(expr.span);
          }
        }
        if (const auto variant_type = variant_type_of_base(*field_expr.base);
            variant_type.has_value()) {
          const TypeInfo& info = types_.info(*variant_type);
          for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
            if (info.alternatives[i].name == interner_.view(field_expr.field)) {
              if (!info.alternatives[i].payload.empty()) {
                error(expr.span, DiagId::SemaArgumentCount,
                      "alternative '" + info.alternatives[i].name + "' requires a payload");
                return make_error(expr.span);
              }
              return finish(add(*variant_type, hir::HirVariantConstruct{static_cast<std::uint32_t>(i), {}}));
            }
          }
          error(expr.span, DiagId::SemaUnknownName,
                "variant '" + std::string(info.name) + "' has no alternative '" +
                    std::string(interner_.view(field_expr.field)) + "'");
          return make_error(expr.span);
        }
      }
      if (const auto qualified = split_qualified_name(expr, expr.span);
          qualified.has_value() && qualified->trailing.size() == 1) {
        // `a.b.CONST`: the unit must be imported; the constant resolves as a value.
        if (const auto constant =
                find_manifest_in_unit(qualified->unit, qualified->trailing[0]);
            constant.has_value()) {
          return finish(build_manifest_value(*constant, expr.span));
        }
        error(expr.span, DiagId::SemaUnknownName,
              "unit '" + qualified->unit_name + "' has no constant or global named '" +
                  std::string(interner_.view(qualified->trailing[0])) + "'");
        return make_error(expr.span);
      }
      std::optional<hir::HirPlace> place = resolve_place(expr);
      if (!place) return make_error(expr.span);
      check_moved_place(*place, expr.span);
      check_union_field_read(*place, expr.span);
      const TypeId type = place_type(*place);
      return finish(add(type, hir::HirPlaceRead{*place}));
    }
    case ast::NodeKind::Index: {
      if (auto global = build_global_place(expr, expr.span); global.has_value()) {
        return finish(add(place_type(*global),
                          hir::HirPlaceRead{*global}));
      }
      const auto& index_expr = static_cast<const ast::IndexExpr&>(expr);
      auto base_guess = guess_expr_type(*index_expr.base);
      // `this[i]` in a method/default body indexes the receiver through its
      // operator[]; the receiver's pointer type is internal to value methods.
      if (index_expr.base->kind == ast::NodeKind::This &&
          current_method_owner_.valid()) {
        base_guess = current_method_owner_;
      }
      if (base_guess.has_value() && types_.is_interface_value(*base_guess)) {
        std::optional<hir::HirPlace> receiver = materialize_place(*index_expr.base);
        if (!receiver) return make_error(expr.span);
        check_moved_place(*receiver, expr.span);
        const TypeId interface_type =
            types_.is_dynamic_interface(*base_guess)
                ? types_.info(*base_guess).element
                : *base_guess;
        const std::size_t index_count = 1 + index_expr.extra_indices.size();
        const std::vector<InterfaceSig>* signatures =
            dispatchable_signatures(interface_type);
        std::optional<std::uint32_t> slot;
        const InterfaceSig* signature = nullptr;
        if (signatures != nullptr) {
          for (std::size_t i = 0; i < signatures->size(); ++i) {
            const InterfaceSig& candidate = (*signatures)[i];
            if (candidate.name != interner_.intern("operator[]")) continue;
            if (candidate.params.size() != index_count) continue;
            bool isize_params = true;
            for (TypeId param : candidate.params) {
              isize_params = isize_params && param == types_.isize_type();
            }
            if (!isize_params) continue;
            slot = static_cast<std::uint32_t>(i);
            signature = &candidate;
            break;
          }
        }
        if (!slot.has_value() || signature == nullptr) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "interface '" + std::string(types_.name(interface_type)) +
                    "' has no " + std::to_string(index_count) + "-index operator[]");
          return make_error(expr.span);
        }
        std::vector<HirExprId> index_values{
            build_index(*index_expr.index, expr.span)};
        for (const ast::Expr* extra : index_expr.extra_indices) {
          index_values.push_back(build_index(*extra, expr.span));
        }
        const HirExprId receiver_value = add(
            *base_guess, hir::HirPlaceRead{*receiver});
        const TypeId result_type =
            signature->returns_ref ? types_.pointer_to(signature->return_type)
                                   : signature->return_type;
        HirExprId call = add(result_type,
                             hir::HirDynamicCall{receiver_value, interface_type, *slot,
                                                 std::move(index_values)});
        if (signature->returns_ref) {
          if (unsafe_depth_ == 0) {
            error(expr.span, DiagId::SemaUnsafeRequired,
                  "dynamic ref-returning subscript requires an 'unsafe' block");
          }
          call = read_ref_result(call, expr.span);
        }
        return finish(call);
      }
      const TypeId base_hint =
          base_guess.has_value() ? types_.unqualified(*base_guess) : TypeId{};
      if (is_string_type(base_hint)) {
        // `String[i]` is the library operator[]; string bytes are immutable, so the
        // expression is always a value read (S13.4.R02.11).
        if (!index_expr.extra_indices.empty()) {
          error(expr.span, DiagId::SemaUnsupported,
                "String indexing takes one subscript per bracket");
          return make_error(expr.span);
        }
        std::optional<hir::HirPlace> base_place;
        HirExprId base_value;
        if (place_capable_expr(*index_expr.base)) {
          base_place = resolve_place(*index_expr.base);
        }
        if (!base_place.has_value()) {
          base_value = build_expr(*index_expr.base, TypeId{});
          convert_to(base_value, string_type_);
        }
        const std::vector<HirExprId> index_values{
            build_index(*index_expr.index, expr.span)};
        const std::vector<FuncId> found = matching_operators_multi(
            string_type_, interner_.intern("[]"),
            std::vector<TypeId>(1, types_.isize_type()));
        if (found.size() == 1) {
          return finish(build_operator_call_multi(found.front(), base_place,
                                                  base_value, index_values,
                                                  expr.span));
        }
        if (found.size() > 1) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "call to operator '[]' is ambiguous");
        } else {
          error(expr.span, DiagId::SemaTypeMismatch,
                "no matching operator '[]' for 'String'");
        }
        return make_error(expr.span);
      }
      if (base_guess.has_value() &&
          (types_.is_struct(base_hint) || types_.is_class(base_hint)) &&
          operator_types_.contains(base_hint.value())) {
        std::optional<hir::HirPlace> place;
        HirExprId base_value;
        if (place_capable_expr(*index_expr.base)) {
          place = resolve_place(*index_expr.base);
        }
        if (!place.has_value()) base_value = build_expr(*index_expr.base, TypeId{});
        if (place.has_value()) check_moved_place(*place, expr.span);
        const TypeId owner =
            types_.unqualified(place.has_value() ? place_type(*place)
                                                 : unit_.expr(base_value).type);
        std::vector<HirExprId> index_values{
            build_index(*index_expr.index, expr.span)};
        for (const ast::Expr* extra : index_expr.extra_indices) {
          index_values.push_back(build_index(*extra, expr.span));
        }
        const std::vector<TypeId> index_types(index_values.size(),
                                              types_.isize_type());
        const std::vector<FuncId> found =
            matching_operators_multi(owner, interner_.intern("[]"), index_types);
        if (found.size() == 1) {
          HirExprId call = build_operator_call_multi(
              found.front(), place, base_value, index_values, expr.span);
          if (unit_.function(found.front()).returns_ref) {
            call = read_ref_result(call, expr.span);
          }
          return finish(call);
        }
        if (found.size() > 1) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "call to operator '[]' is ambiguous");
        } else {
          error(expr.span, DiagId::SemaTypeMismatch,
                "no matching operator '[]' for '" +
                    std::string(types_.name(owner)) + "'");
        }
        return make_error(expr.span);
      }
      std::optional<hir::HirPlace> place = resolve_place(expr);
      if (!place) return make_error(expr.span);
      check_moved_place(*place, expr.span);
      const TypeId type = place_type(*place);
      return finish(add(type, hir::HirPlaceRead{*place}));
    }
    case ast::NodeKind::ArrayLiteral: {
      const auto& literal = static_cast<const ast::ArrayLiteralExpr&>(expr);
      bool has_named_init = false;
      for (const ast::Expr* element : literal.elements) {
        has_named_init = has_named_init || element->kind == ast::NodeKind::NamedInit;
      }
      if (has_named_init &&
          !(types_.valid(expected) && types_.kind(expected) == TypeKind::Union)) {
        error(expr.span, DiagId::SemaTypeMismatch,
              "named initializers are only allowed for union members");
        return make_error(expr.span);
      }
      if (types_.valid(expected) && types_.is_dynamic_array(expected)) {
        for (const ast::Expr* element_expr : literal.elements) {
          if (element_expr->kind == ast::NodeKind::RangePatternExpr) {
            // Range fill is a fixed-size array feature; an RC array has no fixed length
            // at compile time (S02.2.R06).
            error(element_expr->span, DiagId::SemaUnsupported,
                  "range fill ('a..b') is only allowed in fixed-size array initializers");
            return make_error(expr.span);
          }
        }
        const TypeId element = types_.info(expected).element;
        const TypeId isize = types_.isize_type();
        // The literal holds whole elements; the allocation constructs leaf objects.
        TypeId leaf = element;
        std::uint64_t static_count = 1;
        while (types_.kind(leaf) == TypeKind::Array) {
          static_count *= types_.info(leaf).length;
          leaf = types_.info(leaf).element;
        }
        const LocalId temp = add_local(
            interner_.intern("$dynlit" + std::to_string(match_counter_++)), expected,
            false, false, expr.span, false);
        const HirExprId length = unit_.add_expr(
            isize, expr.span,
            hir::HirIntLiteral{static_cast<std::uint64_t>(literal.elements.size())});
        check_ref_params_before_throw(expr.span, true);
        const HirExprId allocation = unit_.add_expr(
            expected, expr.span,
            hir::HirNewArray{element, length, leaf, static_count, FuncId{}});
        pending_stmts_.push_back(unit_.add_stmt(
            expr.span, hir::HirLocalDecl{temp, allocation}));
        for (std::size_t i = 0; i < literal.elements.size(); ++i) {
          const HirExprId index = unit_.add_expr(
              isize, expr.span,
              hir::HirIntLiteral{static_cast<std::uint64_t>(i)});
          const hir::HirPlace place{
              temp, {hir::HirProjection{hir::HirProjection::Kind::Index, index, 0}}};
          pending_stmts_.push_back(unit_.add_stmt(
              expr.span, hir::HirAssign{place,
                                        build_expr(*literal.elements[i], element)}));
        }
        return add(expected, hir::HirPlaceRead{hir::HirPlace{temp, {}}});
      }
      if (types_.valid(expected) && types_.kind(expected) == TypeKind::Union) {
        const TypeInfo& info = types_.info(expected);
        if (info.fields.empty()) {
          error(expr.span, DiagId::SemaTypeMismatch, "union has no members to initialize");
          return make_error(expr.span);
        }
        if (literal.elements.size() > 1) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "a union initializer may set at most one member");
        }
        const ast::NamedInitExpr* named = nullptr;
        if (literal.elements.size() == 1 &&
            literal.elements[0]->kind == ast::NodeKind::NamedInit) {
          named = static_cast<const ast::NamedInitExpr*>(literal.elements[0]);
        }
        if (named != nullptr) {
          const StructField* field = nullptr;
          for (const StructField& candidate : info.fields) {
            if (candidate.name == interner_.view(named->name)) {
              field = &candidate;
              break;
            }
          }
          if (field == nullptr) {
            error(named->span, DiagId::SemaUnknownName,
                  "union '" + info.name + "' has no member '" +
                      std::string(interner_.view(named->name)) + "'");
            return make_error(expr.span);
          }
          return add(expected,
                     hir::HirUnionLiteral{build_expr(*named->value, field->type)});
        }
        const HirExprId value =
            literal.elements.empty()
                ? zero_expr(info.fields[0].type, expr.span)
                : build_expr(*literal.elements[0], info.fields[0].type);
        return add(expected, hir::HirUnionLiteral{value});
      }
      if (types_.valid(expected) && types_.kind(expected) == TypeKind::Struct) {
        const TypeInfo& info = types_.info(expected);
        if (literal.elements.size() > info.fields.size()) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "struct initializer has " + std::to_string(literal.elements.size()) +
                    " value(s), but '" + std::string(info.name) + "' has " +
                    std::to_string(info.fields.size()) + " field(s)");
        }
        std::vector<HirExprId> values;
        values.reserve(info.fields.size());
        const ast::StructDecl* declaration = nullptr;
        for (const auto& [type, decl] : declared_structs_) {
          if (type == expected) {
            declaration = decl;
            break;
          }
        }
        if (declaration == nullptr) {
          if (const auto found = generic_instance_decls_.find(expected.value());
              found != generic_instance_decls_.end()) {
            declaration = found->second;
          }
        }
        const bool zero_literal = literal.elements.empty();
        for (std::size_t i = 0; i < info.fields.size(); ++i) {
          // `{}` zero-initializes the value and names no field, so private fields are fine.
          if (!zero_literal && info.fields[i].is_private &&
              current_method_owner_ != expected) {
            error(expr.span, DiagId::SemaPrivateAccess,
                  "field '" + info.fields[i].name + "' of '" + info.name + "' is private");
          }
          const TypeId field_type = info.fields[i].type;
          if (i < literal.elements.size()) {
            values.push_back(build_expr(*literal.elements[i], field_type));
          } else {
            const bool has_default =
                declaration != nullptr && i < declaration->fields.size() &&
                declaration->fields[i].default_init != nullptr;
            if (info.fields[i].is_const && !has_default) {
              error(expr.span, DiagId::SemaMissingInitializer,
                    "const field '" + info.fields[i].name + "' must be initialized");
            }
            values.push_back(default_field_value(field_type, expr.span));
          }
        }
        return add(expected, hir::HirStructLiteral{std::move(values)});
      }
      if (types_.valid(expected) && types_.kind(expected) == TypeKind::Array) {
        const TypeInfo& array = types_.info(expected);
        std::vector<HirExprId> elements;
        elements.reserve(static_cast<std::size_t>(array.length));
        for (const ast::Expr* element : literal.elements) {
          if (element->kind == ast::NodeKind::RangePatternExpr) {
            const auto& range = static_cast<const ast::RangePatternExpr&>(*element);
            const auto begin = eval_manifest(*range.begin);
            const auto end = eval_manifest(*range.end);
            if (!begin.has_value() || begin->kind != ManifestConstant::Kind::Integer ||
                !end.has_value() || end->kind != ManifestConstant::Kind::Integer) {
              error(element->span, DiagId::SemaTypeMismatch,
                    "a range fill requires integer constants");
              continue;
            }
            if (begin->integer <= end->integer) {
              const std::uint64_t distance =
                  static_cast<std::uint64_t>(end->integer) -
                  static_cast<std::uint64_t>(begin->integer);
              const std::uint64_t remaining =
                  elements.size() >= array.length ? 0 : array.length - elements.size();
              const bool exceeds_array =
                  range.inclusive ? distance >= remaining : distance > remaining;
              if (exceeds_array) {
                error(element->span, DiagId::SemaTypeMismatch,
                      "range fill exceeds the remaining array elements");
                continue;
              }
              if (range.inclusive) {
                std::int64_t value = begin->integer;
                while (true) {
                  elements.push_back(unit_.add_expr(
                      array.element, element->span,
                      hir::HirIntLiteral{static_cast<std::uint64_t>(value)}));
                  if (value == end->integer) break;
                  ++value;  // safe: the end bound is strictly greater than value
                }
              } else {
                for (std::int64_t value = begin->integer; value < end->integer; ++value) {
                  elements.push_back(unit_.add_expr(
                      array.element, element->span,
                      hir::HirIntLiteral{static_cast<std::uint64_t>(value)}));
                }
              }
            }
            continue;
          }
          elements.push_back(build_expr(*element, array.element));
        }
        if (elements.size() > array.length) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "array initializer has " + std::to_string(elements.size()) +
                    " element(s), but '" + std::string(array.name) + "' has " +
                    std::to_string(array.length));
        }
        while (elements.size() < array.length) {
          // Omitted elements are default-constructed when the element type has a
          // zero-argument constructor, exactly like a struct field.
          elements.push_back(default_field_value(array.element, expr.span));
        }
        if (elements.size() > array.length) elements.resize(array.length);
        return add(expected, hir::HirArrayLiteral{std::move(elements)});
      }
      error(expr.span, DiagId::SemaUnsupported,
            "initializer lists require an array or struct type");
      return make_error(expr.span);
    }
    case ast::NodeKind::Is: {
      const auto& is_expr = static_cast<const ast::IsExpr&>(expr);
      if (!is_expr.bindings.empty()) {
        error(expr.span, DiagId::SemaUnsupported,
              "'is' bindings are only allowed in an if condition");
        return make_error(expr.span);
      }
      const HirExprId value = build_expr(*is_expr.value, TypeId{});
      const TypeId from = unit_.expr(value).type;
      if (types_.is_variant(from) && is_expr.type != nullptr &&
          is_expr.type->kind == ast::NodeKind::NamedType) {
        // `v is Some`: a tag test against the named alternative (S03.5).
        const auto& named = static_cast<const ast::NamedType&>(*is_expr.type);
        const std::string_view name = interner_.view(named.name);
        const TypeInfo& info = types_.info(from);
        for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
          if (info.alternatives[i].name != name) continue;
          const LocalId temp = add_local(
              interner_.intern("$is" + std::to_string(match_counter_++)), from,
              false, false, expr.span, false);
          pending_stmts_.push_back(unit_.add_stmt(expr.span,
                                                  hir::HirLocalDecl{temp, value}));
          const auto tag_place = hir::HirPlace{
              temp,
              {hir::HirProjection{hir::HirProjection::Kind::VariantTag, HirExprId{}, 0}}};
          const HirExprId tag = unit_.add_expr(types_.int_type(), expr.span,
                                               hir::HirPlaceRead{tag_place});
          const HirExprId alt_value = unit_.add_expr(
              types_.int_type(), expr.span,
              hir::HirIntLiteral{static_cast<std::uint64_t>(i)});
          return finish(add(types_.bool_type(),
                            hir::HirBinary{BinaryOp::Equal, tag, alt_value}));
        }
      }
      const TypeId target = is_expr.type != nullptr ? lower_type(*is_expr.type)
                                                    : types_.error_type();
      if (types_.is_interface_value(from) && types_.is_class(target)) {
        const TypeId source_interface =
            types_.is_dynamic_interface(from) ? types_.info(from).element : from;
        if (!class_conforms(target, source_interface)) {
          const HirExprId null_value =
              unit_.add_expr(from, expr.span, hir::HirNullLiteral{});
          const HirExprId comparison = unit_.add_expr(
              types_.bool_type(), expr.span,
              hir::HirBinary{BinaryOp::NotEqual, value, null_value});
          const HirExprId false_value = unit_.add_expr(
              types_.bool_type(), expr.span, hir::HirBoolLiteral{false});
          return finish(add(types_.bool_type(),
                            hir::HirBinary{BinaryOp::LogicalAnd, comparison,
                                          false_value}));
        }
        return finish(add(types_.bool_type(), hir::HirDynamicIs{value, target}));
      }
      if (types_.is_interface_value(from) && types_.is_interface(target)) {
        return finish(add(types_.bool_type(), hir::HirDynamicIs{value, target}));
      }
      if (types_.is_class(from) && (types_.is_class(target) ||
                                    types_.is_interface(target))) {
        bool possible = true;
        if (types_.is_class(target)) {
          possible = target == from;
        } else {
          possible = class_conforms(from, target);
        }
        if (!possible) {
          const HirExprId null_value =
              unit_.add_expr(from, expr.span, hir::HirNullLiteral{});
          const HirExprId comparison = unit_.add_expr(
              types_.bool_type(), expr.span,
              hir::HirBinary{BinaryOp::NotEqual, value, null_value});
          const HirExprId false_value = unit_.add_expr(
              types_.bool_type(), expr.span, hir::HirBoolLiteral{false});
          return finish(add(types_.bool_type(),
                            hir::HirBinary{BinaryOp::LogicalAnd, comparison,
                                          false_value}));
        }
        const HirExprId null_value = unit_.add_expr(from, expr.span, hir::HirNullLiteral{});
        return finish(add(types_.bool_type(),
                          hir::HirBinary{BinaryOp::NotEqual, value, null_value}));
      }
      error(expr.span, DiagId::SemaUnsupported,
            "'is' supports class/interface values and class/interface targets");
      return make_error(expr.span);
    }
    case ast::NodeKind::Cast: {
      const auto& cast = static_cast<const ast::CastExpr&>(expr);
      const TypeId target = cast.type != nullptr ? lower_type(*cast.type) : types_.error_type();
      HirExprId value = build_expr(*cast.value, TypeId{});
      const TypeId from = unit_.expr(value).type;
      if (types_.is_interface_value(from) && types_.is_class(target)) {
        const TypeId source_interface =
            types_.is_dynamic_interface(from) ? types_.info(from).element : from;
        if (!class_conforms(target, source_interface)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "'" + type_name(target) + "' does not conform to the interface");
        }
        return finish(add(target, hir::HirDynamicCast{value, target}));
      }
      if (types_.is_interface_value(from) && types_.is_interface(target)) {
        return finish(add(types_.dynamic_interface_type(target),
                          hir::HirDynamicCast{value, target}));
      }
      if (types_.is_class(from) && types_.is_class(target)) {
        if (from != target) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "classes have no inheritance; this downcast cannot succeed");
          return make_error(expr.span);
        }
        return finish(value);
      }
      if (types_.is_class(from) && types_.is_interface(target)) {
        if (!class_conforms(from, target)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "'" + type_name(from) + "' does not conform to the interface");
          return make_error(expr.span);
        }
        if (!convert_to(value, target)) {
          return make_error(expr.span);
        }
        return finish(value);
      }
      if (!types_.explicitly_convertible(from, target)) {
        error(expr.span, DiagId::SemaTypeMismatch,
              "cannot cast '" + type_name(from) + "' to '" + type_name(target) + "'");
      }
      return finish(add(target, hir::HirCast{value}));
    }
    case ast::NodeKind::Question: {
      const auto& question = static_cast<const ast::QuestionExpr&>(expr);
      const HirExprId value = build_expr(*question.value, TypeId{});
      const TypeId source = unit_.expr(value).type;
      const TypeId result = current_->return_type;
      const auto source_some = variant_alt(source, "Some");
      const auto source_ok = variant_alt(source, "Ok");
      const auto target_some = variant_alt(result, "Some");
      const auto target_ok = variant_alt(result, "Ok");
      if (source_some.has_value() && target_some.has_value()) {
        return finish(add(types_.info(source).alternatives[*source_some].payload[0],
                          hir::HirQuestion{value, true}));
      }
      if (source_ok.has_value() && target_ok.has_value()) {
        const TypeInfo& source_info = types_.info(source);
        const TypeInfo& result_info = types_.info(result);
        if (source_info.alternatives.size() != 2 ||
            result_info.alternatives.size() != 2 ||
            source_info.alternatives[1].payload.empty() ||
            result_info.alternatives[1].payload.empty() ||
            source_info.alternatives[1].payload[0] !=
                result_info.alternatives[1].payload[0]) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "'?' requires the function to return Result with the same error type");
        }
        return finish(add(source_info.alternatives[*source_ok].payload[0],
                          hir::HirQuestion{value, false}));
      }
      error(expr.span, DiagId::SemaTypeMismatch,
            "'?' requires Option or Result values with a compatible return type");
      return make_error(expr.span);
    }
    default: break;
  }

  error(expr.span, DiagId::InternalError, "unhandled expression node in HIR builder");
  return make_error(expr.span);
}

}  // namespace muc
