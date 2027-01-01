// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      expression entry points: build_expr and binary lowering
// not:       per-node expression lowering (see the expr_*.cpp files)
// pass:      sema → hir
// concept:   expression entry points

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

HirExprId HirBuilder::coerce(HirExprId value, TypeId expected, Span span) {
  if (!value.valid() || !expected.valid()) return value;
  const TypeId actual = unit_.expr(value).type;
  if (allow_void_value_tail_ && types_.is_void(actual)) return value;
  HirExprId converted = value;
  implicit_conversion_unmet_.clear();
  if (convert_to(converted, expected, implicit_conversion_allowed())) return converted;
  if (!implicit_conversion_unmet_.empty()) {
    error(span, DiagId::SemaUnsupported,
          "constructor of '" + type_name(expected) + "' " + implicit_conversion_unmet_);
    implicit_conversion_unmet_.clear();
    return value;
  }
  error(span, DiagId::SemaTypeMismatch,
        "cannot convert '" + type_name(actual) + "' to '" + type_name(expected) + "'");
  return value;
}

HirExprId HirBuilder::build_expr(const ast::Expr& expr, TypeId expected,
                                 bool want_ref_pointer, bool allow_implicit) {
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
  implicit_conversion_stack_.push_back(allow_implicit);
  HirExprId result{};
  // Binary operators recurse down flat chains. Keep their frames independent of
  // the much larger general expression builder, including in unoptimized builds.
  if (expr.kind == ast::NodeKind::Binary) {
    result = build_binary_expression(static_cast<const ast::BinaryExpr&>(expr), expected);
  } else {
    result = build_nonbinary_expression(expr, expected, want_ref_pointer);
  }
  implicit_conversion_stack_.pop_back();
  return result;
}

HirExprId HirBuilder::build_binary_expression(const ast::BinaryExpr& binary, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, binary.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, binary.span, std::move(data));
  };

  if (binary.op == BinaryOp::LogicalOr || binary.op == BinaryOp::LogicalAnd) {
    const HirExprId lhs = build_expr(*binary.lhs, types_.bool_type());
    // Materialization statements for the right operand belong to the evaluated branch
    // only: building them into the enclosing pending list would run them before the
    // left operand and defeat short-circuit evaluation (S04.2).
    auto lhs_pending = std::move(pending_stmts_);
    pending_stmts_.clear();
    const HirExprId rhs = build_expr(*binary.rhs, types_.bool_type());
    auto rhs_pending = std::move(pending_stmts_);
    pending_stmts_ = std::move(lhs_pending);
    const bool ok = (types_.is_bool(unit_.expr(lhs).type) || types_.is_error(unit_.expr(lhs).type)) &&
                    (types_.is_bool(unit_.expr(rhs).type) || types_.is_error(unit_.expr(rhs).type));
    if (!ok) {
      error(binary.span, DiagId::SemaInvalidOperand, "'and'/'or' require bool operands");
      for (HirStmtId id : rhs_pending) pending_stmts_.push_back(id);
      return finish(add(types_.error_type(), hir::HirBinary{binary.op, lhs, rhs}));
    }
    if (!rhs_pending.empty()) {
      // Replay the short-circuit through a result temporary so the right operand's
      // materialization statements live inside the guarded branch:
      //   tmp = lhs; if (tmp [and] / not tmp [or]) { <rhs pending>; tmp = rhs; }
      const LocalId temp = add_local(interner_.intern("$tmp_short_circuit"),
                                     types_.bool_type(), false, false, binary.span);
      pending_stmts_.push_back(
          unit_.add_stmt(binary.span, hir::HirLocalDecl{temp, lhs}));
      const HirExprId test = unit_.add_expr(
          types_.bool_type(), binary.span,
          hir::HirPlaceRead{hir::HirPlace{temp, {}}});
      HirExprId condition = test;
      if (binary.op == BinaryOp::LogicalOr) {
        condition = unit_.add_expr(types_.bool_type(), binary.span,
                                   hir::HirUnary{UnaryOp::LogicalNot, test});
      }
      hir::HirBlock body;
      body.stmts = std::move(rhs_pending);
      body.stmts.push_back(unit_.add_stmt(
          binary.span, hir::HirAssign{hir::HirPlace{temp, {}}, rhs}));
      const HirStmtId body_id = unit_.add_stmt(binary.span, std::move(body));
      pending_stmts_.push_back(
          unit_.add_stmt(binary.span, hir::HirIf{condition, body_id, HirStmtId{}}));
      const HirExprId result = unit_.add_expr(
          types_.bool_type(), binary.span,
          hir::HirPlaceRead{hir::HirPlace{temp, {}}});
      return finish(result);
    }
    return finish(add(types_.bool_type(), hir::HirBinary{binary.op, lhs, rhs}));
  }

  const auto lhs_guess = infer_expr_type(*binary.lhs);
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
  // `void*` carries no element stride, so arithmetic on it is not defined (02 S02.2.R06.2).
  const auto rejects_void_pointer_arithmetic = [&](TypeId pointer) {
    if (!types_.is_pointer(pointer)) return false;
    if (!types_.is_void(types_.info(pointer).element)) return false;
    error(binary.span, DiagId::SemaInvalidOperand,
          "pointer arithmetic is not allowed on 'void*'");
    return true;
  };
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
  // `infer_expr_type` cannot type a static call on a type name (for example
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
    if (rejects_void_pointer_arithmetic(raw_lhs)) return make_error(binary.span);
    if (unsafe_depth_ == 0) {
      error(binary.span, DiagId::PointerExplosionUnsafe,
            "pointer arithmetic requires an 'unsafe' block");
    }
    if (raw_lhs != raw_rhs) {
      error(binary.span, DiagId::SemaTypeMismatch,
            "pointer subtraction requires operands of the same type");
    }
    const TypeInfo& pointee = types_.info(types_.info(raw_lhs).element);
    if (pointee.is_complete && pointee.bits == 0) {
      error(binary.span, DiagId::SemaZeroSizePointerDiff,
            "pointer subtraction requires a non-zero-sized pointee; use an index or length");
      return make_error(binary.span);
    }
    return finish(add(types_.isize_type(), hir::HirBinary{binary.op, lhs, rhs}));
  }
  if ((binary.op == BinaryOp::Add || binary.op == BinaryOp::Subtract) &&
      types_.is_pointer(raw_lhs) && types_.is_integer(raw_rhs)) {
    if (rejects_void_pointer_arithmetic(raw_lhs)) return make_error(binary.span);
    if (unsafe_depth_ == 0) {
      error(binary.span, DiagId::PointerExplosionUnsafe,
            "pointer arithmetic requires an 'unsafe' block");
    }
    return finish(add(raw_lhs, hir::HirBinary{binary.op, lhs, rhs}));
  }
  if (binary.op == BinaryOp::Add && types_.is_integer(raw_lhs) &&
      types_.is_pointer(raw_rhs)) {
    if (rejects_void_pointer_arithmetic(raw_rhs)) return make_error(binary.span);
    if (unsafe_depth_ == 0) {
      error(binary.span, DiagId::PointerExplosionUnsafe,
            "pointer arithmetic requires an 'unsafe' block");
    }
    return finish(add(raw_rhs, hir::HirBinary{binary.op, lhs, rhs}));
  }
  // Unsuffixed integer literals adapt to the other operand (S01.4.R03) when the default
  // literal type and the sibling have no common numeric type (for example `uint + 1`);
  // when a common type exists (`ushort + 1` -> `int`) the normal join applies.
  const auto retype_literal = [&](HirExprId id, TypeId target) {
    if (!types_.is_integer(target)) return;
    hir::HirExpr& node = unit_.expr(id);
    const auto* literal = std::get_if<hir::HirIntLiteral>(&node.data);
    if (literal == nullptr || !literal->unsuffixed) return;
    const TypeId source = node.type;
    if (types_.is_enum(source)) {
      if (types_.integer_fits(target, literal->value)) node.type = target;
      return;
    }
    if (!types_.is_integer(source)) return;
    if (types_.common_numeric_type(source, target).valid()) return;
    if (types_.integer_fits(target, literal->value)) {
      node.type = target;
    }
  };
  retype_literal(lhs, unit_.expr(rhs).type);
  retype_literal(rhs, unit_.expr(lhs).type);
  TypeId lhs_type = unit_.expr(lhs).type;
  TypeId rhs_type = unit_.expr(rhs).type;
  if (lhs_type != rhs_type) {
    const bool numeric_join =
        (is_arithmetic(binary.op) || is_comparison(binary.op)) &&
        types_.is_numeric(lhs_type) && types_.is_numeric(rhs_type);
    if (numeric_join) {
      const TypeId join = types_.common_numeric_type(lhs_type, rhs_type);
      if (!join.valid()) {
        error(binary.span, DiagId::SemaTypeMismatch,
              "operand types do not match: '" + type_name(lhs_type) + "' and '" +
                  type_name(rhs_type) + "'");
        return finish(add(types_.error_type(), hir::HirBinary{binary.op, lhs, rhs}));
      }
      convert_to(lhs, join, false);
      convert_to(rhs, join, false);
      lhs_type = join;
      rhs_type = join;
    } else if (convert_to(rhs, lhs_type, false)) {
      rhs_type = unit_.expr(rhs).type;
    } else if (convert_to(lhs, rhs_type, false)) {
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
                             types_.is_interface_value(operand_type) ||
                             types_.is_dynamic_array(operand_type) ||
                             types_.is_type_info(operand_type))) ||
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
}  // namespace muc
