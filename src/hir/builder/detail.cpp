// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      shared helper definitions for the HirBuilder implementation files
// not:       declarations (see detail.hpp)
// pass:      sema → hir (support)
// concept:   HIR builder internals

#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

#include "base/integer_ops.hpp"

namespace muc {
namespace hir_detail {

bool param_is_const(ast::ParamMode mode) {
  return mode == ast::ParamMode::Const || mode == ast::ParamMode::ConstRef;
}

bool is_this_expr(const ast::Expr* expr) {
  while (expr != nullptr && expr->kind == ast::NodeKind::Paren) {
    expr = static_cast<const ast::ParenExpr*>(expr)->inner;
  }
  return expr != nullptr && expr->kind == ast::NodeKind::This;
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

bool same_generic_signature(const ast::FuncDecl& left, const ast::FuncDecl& right) {
  if (left.params.size() != right.params.size() ||
      left.type_params.size() != right.type_params.size() ||
      left.is_static_method != right.is_static_method) {
    return false;
  }
  const auto value_flag = [](const std::vector<bool>& flags, std::size_t i) {
    return i < flags.size() && flags[i];
  };
  for (std::size_t i = 0; i < left.type_params.size(); ++i) {
    if (value_flag(left.value_params, i) != value_flag(right.value_params, i)) {
      return false;
    }
  }
  const auto type_param_index =
      [](const ast::FuncDecl& declaration,
         const ast::TypeExpr* type) -> std::optional<std::size_t> {
    if (type == nullptr || type->kind != ast::NodeKind::NamedType) return std::nullopt;
    const auto& named = static_cast<const ast::NamedType&>(*type);
    for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
      if (declaration.type_params[i] == named.name) return i;
    }
    return std::nullopt;
  };
  const auto same_shape = [&](const auto& self, const ast::TypeExpr* left_type,
                              const ast::TypeExpr* right_type) -> bool {
    if (left_type == nullptr || right_type == nullptr) {
      return left_type == right_type;
    }
    const auto left_param = type_param_index(left, left_type);
    const auto right_param = type_param_index(right, right_type);
    if (left_param.has_value() || right_param.has_value()) {
      return left_param.has_value() && right_param.has_value() &&
             *left_param == *right_param;
    }
    if (left_type->kind != right_type->kind) return false;
    switch (left_type->kind) {
      case ast::NodeKind::NamedType:
        return static_cast<const ast::NamedType&>(*left_type).name ==
               static_cast<const ast::NamedType&>(*right_type).name;
      case ast::NodeKind::GenericType: {
        const auto& left_generic = static_cast<const ast::GenericType&>(*left_type);
        const auto& right_generic = static_cast<const ast::GenericType&>(*right_type);
        if (left_generic.name != right_generic.name ||
            left_generic.args.size() != right_generic.args.size()) {
          return false;
        }
        for (std::size_t i = 0; i < left_generic.args.size(); ++i) {
          if (!self(self, left_generic.args[i], right_generic.args[i])) return false;
        }
        return true;
      }
      case ast::NodeKind::PointerType:
        return self(self, static_cast<const ast::PointerType&>(*left_type).element,
                    static_cast<const ast::PointerType&>(*right_type).element);
      case ast::NodeKind::ArrayType: {
        const auto& left_array = static_cast<const ast::ArrayType&>(*left_type);
        const auto& right_array = static_cast<const ast::ArrayType&>(*right_type);
        return left_array.rank == right_array.rank &&
               self(self, left_array.element, right_array.element);
      }
      case ast::NodeKind::FunctionType: {
        const auto& left_function = static_cast<const ast::FunctionType&>(*left_type);
        const auto& right_function = static_cast<const ast::FunctionType&>(*right_type);
        if (left_function.params.size() != right_function.params.size()) return false;
        for (std::size_t i = 0; i < left_function.params.size(); ++i) {
          if (!self(self, left_function.params[i], right_function.params[i])) {
            return false;
          }
        }
        return self(self, left_function.return_type, right_function.return_type);
      }
      default: return true;  // same-kind opaque type expression
    }
  };
  for (std::size_t i = 0; i < left.params.size(); ++i) {
    const ast::ParamMode left_mode = left.params[i].mode == ast::ParamMode::Const
                                         ? ast::ParamMode::Value
                                         : left.params[i].mode;
    const ast::ParamMode right_mode = right.params[i].mode == ast::ParamMode::Const
                                          ? ast::ParamMode::Value
                                          : right.params[i].mode;
    if (left_mode != right_mode) return false;
    if (!same_shape(same_shape, left.params[i].type, right.params[i].type)) {
      return false;
    }
  }
  return true;
}


std::optional<ConstValue> eval_const_expression(
    const ast::Expr& expr,
    const std::function<std::optional<ConstValue>(InternedString)>& resolve,
    const std::function<void(const ast::Expr&, std::string_view)>& report,
    const std::function<std::optional<ConstValue>(const ast::CastExpr&, const ConstValue&)>&
        cast,
    const std::function<std::optional<ConstValue>(const ast::Expr&)>& sizeof_like,
    const std::function<std::optional<ConstValue>(const ast::Expr&)>& field_like) {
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
  if (expr.kind == ast::NodeKind::Field && field_like) {
    if (auto value = field_like(expr); value.has_value()) return value;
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
        eval_const_expression(*cast_expr.value, resolve, report, cast, sizeof_like, field_like);
    if (!operand) return std::nullopt;
    return cast(cast_expr, *operand);
  }
  if (expr.kind == ast::NodeKind::Unary) {
    const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
    const auto value =
        eval_const_expression(*unary.operand, resolve, report, cast, sizeof_like, field_like);
    if (!value) return std::nullopt;
    switch (unary.op) {
      case UnaryOp::Negate: {
        ConstValue operand = promote(*value);
        if (operand.kind == ConstValue::Kind::Float) {
          return ConstValue{ConstValue::Kind::Float, 0, -operand.floating};
        }
        if (operand.kind != ConstValue::Kind::Integer) return std::nullopt;
        if (unary.operand->kind == ast::NodeKind::IntLiteral && !operand.is_unsigned) {
          const auto& literal = static_cast<const ast::IntLiteral&>(*unary.operand);
          constexpr std::uint64_t kInt64MinMagnitude = 0x8000000000000000ULL;
          if ((literal.suffix == IntSuffix::None || literal.suffix == IntSuffix::L) &&
              literal.value == kInt64MinMagnitude) {
            return integer(std::numeric_limits<std::int64_t>::min(), 64, false);
          }
        }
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
        eval_const_expression(*binary.lhs, resolve, report, cast, sizeof_like, field_like);
    const auto rhs_value =
        eval_const_expression(*binary.rhs, resolve, report, cast, sizeof_like, field_like);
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
                                 report, cast, sizeof_like, field_like);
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

}  // namespace hir_detail
}  // namespace muc
