// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      assignment and compound-assignment lowering
// not:       for-in/match lowering
// pass:      sema → hir
// concept:   assignment lowering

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
          external.has_value() && !external->is_runtime_object) {
        if (unsafe_depth_ == 0) {
          error(assign.span, DiagId::UnsafeUnitVarAccess,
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
        if (pointer_arithmetic && unsafe_depth_ == 0) {
          error(assign.span, DiagId::PointerExplosionUnsafe,
                "pointer arithmetic requires an 'unsafe' block");
        }
        if (!pointer_arithmetic && lhs_type != rhs_type) {
          if (convert_to(rhs, lhs_type, false)) {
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
          external.has_value() && !external->is_runtime_object) {
        if (unsafe_depth_ == 0) {
          error(assign.span, DiagId::UnsafeUnitVarAccess,
                "writing a global variable requires an 'unsafe' block");
        }
        const HirExprId value = build_expr(*assign.value, external->type, false, false);
        const EscapeOrigins origins = expr_origins(value);
        if (origins.frame) {
          error(assign.span, DiagId::BorrowEscape,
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
  check_para_place_use(*place, assign.span, "assign to");
  check_local_borrow_access(*place, assign.span, true);
  check_guard_root_stable(*place, assign.span, "modify");
  if (assign.op != ast::AssignOp::Assign) {
    check_moved_place(*place, assign.span);
    check_union_field_read(*place, assign.span);
  } else {
    check_union_field_write(*place, assign.span);
  }
  if (current_method_is_const_ && place->local == current_this_) {
    error(assign.span, DiagId::SemaConstMethod,
          "cannot modify fields in a const method");
  }
  check_const_object_write(*place, assign.span);
  const TypeId target_type = place_type(*place);
  if (types_.is_elements(target_type)) {
    error(assign.span, DiagId::SemaConstAssignment,
          "'Elements<T>' is a read-only view and cannot be assigned");
    return {};
  }
  if (types_.is_const(target_type) || place_is_const(*place)) {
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
        error(assign.span, DiagId::SemaAmbiguous,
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
        if (!convert_to(combined, target_type, false)) {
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
    if (union_has_lifecycle_members(target_type)) {
      error(assign.span, DiagId::SemaUnsupported,
            "assignment to a union with hook-bearing members is not supported; use a "
            "pointer or construct a new value in place");
      return {};
    }
    const bool target_carries_guard = type_contains_sync_guard(target_type);
    if (target_carries_guard && !place->projections.empty()) {
      error(assign.span, DiagId::SyncGuardEscape,
            "a sync guard cannot be assigned through a field or index");
      return {};
    }
    HirExprId value = build_expr(*assign.value, target_type, false, false);
    if (target_carries_guard) {
      bind_assigned_guard(place->local, target_type, *assign.value, assign.span);
    }
    if (const auto* move = std::get_if<hir::HirMove>(&unit_.expr(value).data);
        move != nullptr && same_place(move->place, *place)) {
      error(assign.span, DiagId::SemaUnsupported, "cannot move a value into itself");
      return {};
    }
    if ((types_.is_struct(target_type) || types_.is_variant(target_type) ||
         types_.is_union(target_type) ||
         types_.kind(target_type) == TypeKind::Array) &&
        is_place_value(value) &&
        !move_exprs_.contains(value.value())) {
      std::unordered_set<std::uint32_t> copy_seen;
      if (!type_copyable(target_type, copy_seen)) {
        error(assign.span, DiagId::SemaUnsupported,
              "cannot copy a value of a move-only type");
        return {};
      }
      check_large_array_copy(target_type, assign.span);
    }
    const EscapeOrigins origins = expr_origins(value);
    if (place->projections.empty()) {
      merge_origins(place->local, origins);
    } else if (!origins.empty()) {
      const auto target_depth = local_block_depth_.find(place->local.value());
      const int target_block = target_depth == local_block_depth_.end()
                                   ? 0
                                   : target_depth->second;
      if (origins.frame &&
          (origins.frame_depth > target_block || aliases_caller_storage(*place))) {
        error(assign.span, DiagId::BorrowEscape,
              "a ref capture of a function-local cannot escape into outer storage");
      } else if (origins.frame && origins.frame_depth == target_block) {
        // The captured local lives at least as long as the aggregate slot; keep the origin
        // on the aggregate so a later return/escape is still caught.
        merge_origins(place->local, origins);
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
    const bool from_lvalue = is_place_value(value);
    clear_moved_place(place_key(*place));
    if (place->projections.empty()) initialized_locals_.insert(place->local.value());
    bool value_from_place = from_lvalue;
    bool moving = from_lvalue && move_exprs_.contains(value.value());
    const TypeId target_base = types_.unqualified(target_type);
    const TypeId value_base = types_.unqualified(unit_.expr(value).type);
    if ((types_.is_struct(target_base) || types_.kind(target_base) == TypeKind::Array) &&
        !from_lvalue && value_base == target_base &&
        (hook_for(target_base, true, true).has_value() ||
         hook_for(target_base, false, true).has_value())) {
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
    if (types_.is_variant(target_base) &&
        (member_hooks_needed(target_base, false, false) ||
         member_hooks_needed(target_base, true, false) ||
         member_hooks_needed(target_base, false, true) ||
         member_hooks_needed(target_base, true, true))) {
      return build_variant_assignment(*place, value, moving, assign.span);
    }
    if ((types_.is_struct(target_base) || types_.kind(target_base) == TypeKind::Array) &&
        value_from_place && value_base == target_base) {
      if (const auto hook = hook_for(target_base, moving, true)) {
        const HirExprId slot = unit_.add_expr(types_.pointer_to(target_base), assign.span,
                                              hir::HirAddressOf{*place});
        const HirExprId argument = ref_argument(value, *hook, assign.span);
        const HirExprId call = unit_.add_expr(types_.void_type(), assign.span,
                                              hir::HirCall{*hook, {slot, argument}});
        note_call_arguments(*hook, 0, {slot, argument}, assign.span);
        return unit_.add_stmt(assign.span, hir::HirExprStmt{call});
      }
    }
    if (moving && value_from_place &&
        (types_.is_struct(target_base) || types_.is_variant(target_base) ||
         types_.is_union(target_base) ||
         types_.kind(target_base) == TypeKind::Array)) {
      // A field-derived aggregate has no assignment hook: `dest = move src` transfers the
      // managed value in place. Mark the read as an explicit move so MIR stores the bits
      // without a retain and zeroes the source (S07.4.R02.1); a plain store would retain
      // the value and leak the reference when the source is a hook parameter or a shell.
      if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
        const hir::HirPlace moved_place = read->place;
        unit_.expr(value).data = hir::HirMove{moved_place};
      }
    }
    if ((types_.is_struct(target_base) || types_.kind(target_base) == TypeKind::Array) &&
        member_hooks_needed(target_base, moving, true) &&
        !hook_for(target_base, moving, true).has_value()) {
      error(assign.span, DiagId::SemaUnsupported,
            std::string("cannot ") + (moving ? "move-assign" : "copy-assign") +
                " a value whose member type declares no matching assignment");
      return {};
    }
    if (place->projections.empty()) {
      note_delegate_local_init(place->local, value);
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
  if (pointer_arithmetic && unsafe_depth_ == 0) {
    error(assign.span, DiagId::PointerExplosionUnsafe,
          "pointer arithmetic requires an 'unsafe' block");
  }
  if (pointer_arithmetic) {
    if (!types_.is_integer(rhs_type)) {
      error(assign.span, DiagId::SemaInvalidOperand,
            "pointer arithmetic requires an integer operand");
    }
    if (types_.is_void(types_.info(lhs_type).element)) {
      error(assign.span, DiagId::SemaInvalidOperand,
            "pointer arithmetic is not allowed on 'void*'");
    }
  } else if (lhs_type != rhs_type) {
    // Compound assignment reads `lhs op rhs` and stores back into the same place, so the
    // right side must be safely convertible to the left value type (no implicit widening).
    if (convert_to(rhs, lhs_type, false)) {
      // rhs now has the local's type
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
  HirExprId value = combined;
  if (!convert_to(value, target_type, false)) {
    error(assign.span, DiagId::SemaTypeMismatch,
          "cannot convert '" + type_name(unit_.expr(combined).type) + "' to '" +
              type_name(target_type) + "'");
    value = combined;
  }
  return unit_.add_stmt(assign.span, hir::HirAssign{write_place, value});
}
}  // namespace muc
