// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      value-form block lowering shared by unsafe value blocks
// not:       match/para value arms (see match*.cpp and para.cpp)
// pass:      sema -> hir
// concept:   value block lowering

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"

namespace muc {

using namespace hir_detail;

HirExprId HirBuilder::build_value_block_expr(const ast::BlockStmt* block, TypeId expected,
                                             Span span, DiagId missing_diag,
                                             std::string_view missing_message) {
  if (block == nullptr) {
    error(span, missing_diag, std::string(missing_message));
    return make_error(span);
  }
  const ast::Expr* tail_expr = block_value_expr(*block);
  const bool diverges = ast_block_diverges(*block, false);
  if (tail_expr == nullptr && !diverges) {
    const ast::Stmt* last = block->stmts.empty() ? nullptr : block->stmts.back();
    error(last != nullptr ? last->span : span, missing_diag,
          std::string(missing_message));
    return make_error(span);
  }
  ast::BlockStmt prefix(block->span);
  prefix.span = block->span;
  if (tail_expr != nullptr) {
    prefix.stmts.assign(block->stmts.begin(), block->stmts.end() - 1);
  } else {
    prefix.stmts = block->stmts;
  }
  return build_value_block_parts(&prefix, tail_expr, expected, span, missing_diag,
                                 missing_message);
}

HirExprId HirBuilder::build_value_block_parts(const ast::BlockStmt* block,
                                              const ast::Expr* tail_expr, TypeId expected,
                                              Span span, DiagId missing_diag,
                                              std::string_view missing_message,
                                              bool* diverged_out) {
  const bool prefix_diverges =
      block != nullptr && ast_block_diverges(*block, false);
  const bool tail_diverges = tail_expr != nullptr && ast_expr_diverges(*tail_expr);
  const bool diverges = prefix_diverges || tail_diverges;
  if (diverged_out != nullptr) *diverged_out = diverges;
  if (tail_expr == nullptr && !diverges) {
    error(span, missing_diag, std::string(missing_message));
    return make_error(span);
  }
  const bool missing_type =
      diverges && (!expected.valid() || types_.is_error(expected) ||
                   types_.is_void(expected));
  if (missing_type) {
    error(span, DiagId::SemaTypeMismatch,
          "cannot infer the type of a diverging value block");
  }
  // Build the preceding statements and the final expression in the block's lexical scope
  // without leaking pending materializations to the enclosing scope.
  auto saved_pending = std::move(pending_stmts_);
  pending_stmts_.clear();
  auto saved_scope = scope_;
  const std::size_t saved_borrows = active_local_borrows_.size();
  scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
  scope_declared_.push_back({});
  hir::HirBlock inner;
  if (block != nullptr) {
    for (const ast::Stmt* statement : block->stmts) {
      const HirStmtId id = build_stmt(*statement);
      if (id.valid()) inner.stmts.push_back(id);
    }
  }
  pending_stmts_.clear();
  HirExprId value;
  std::vector<HirStmtId> tail_pending;
  if (tail_expr != nullptr) {
    struct VoidTailGuard {
      bool& flag;
      explicit VoidTailGuard(bool& f) : flag(f) { flag = true; }
      ~VoidTailGuard() { flag = false; }
    } void_tail_guard{allow_void_value_tail_};
    const TypeId tail_expected =
        missing_type ? TypeId{} : expected;
    value = build_expr(*tail_expr, tail_expected);
    tail_pending = std::move(pending_stmts_);
    pending_stmts_.clear();
  }
  active_local_borrows_.resize(saved_borrows);
  scope_marks_.pop_back();
  scope_declared_.pop_back();
  scope_ = std::move(saved_scope);
  pending_stmts_ = std::move(saved_pending);

  if (missing_type) return make_error(span);
  TypeId result_type = expected;
  if (!diverges) {
    if (!value.valid()) return make_error(span);
    result_type = unit_.expr(value).type;
    if (types_.is_error(result_type)) return make_error(span);
    if (types_.is_void(result_type)) {
      error(tail_expr != nullptr ? tail_expr->span : span, missing_diag,
            std::string(missing_message));
      return make_error(span);
    }
    const TypeId unqualified = types_.unqualified(result_type);
    if (unqualified != result_type) {
      value = coerce(value, unqualified, span);
      if (!value.valid() || types_.is_error(unit_.expr(value).type)) {
        return make_error(span);
      }
      result_type = unit_.expr(value).type;
    }
    if (expected.valid() && result_type != expected) {
      value = coerce(value, expected, span);
      if (!value.valid() || types_.is_error(unit_.expr(value).type)) {
        return make_error(span);
      }
      result_type = unit_.expr(value).type;
    }
  } else if (!types_.is_error(result_type)) {
    result_type = types_.unqualified(result_type);
  }

  const LocalId result = add_local(
      interner_.intern("$value_block" + std::to_string(match_counter_++)), result_type,
      false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(
      span, hir::HirLocalDecl{result, zero_expr(result_type, span)}));
  for (HirStmtId pending : tail_pending) inner.stmts.push_back(pending);
  if (!diverges) {
    if (!emit_value_into_local(result, result_type, value, tail_expr->span, inner.stmts)) {
      return make_error(span);
    }
  } else if (value.valid() && !types_.is_error(unit_.expr(value).type)) {
    // Keep a type-checked tail expression referenced even though the block diverges.
    inner.stmts.push_back(
        unit_.add_stmt(tail_expr != nullptr ? tail_expr->span : span,
                       hir::HirExprStmt{value}));
  }
  pending_stmts_.push_back(unit_.add_stmt(span, std::move(inner)));
  const HirExprId result_read = unit_.add_expr(
      result_type, span, hir::HirPlaceRead{hir::HirPlace{result, {}}});
  // The result local is a compiler-owned temporary consumed by the enclosing expression.
  move_exprs_.insert(result_read.value());
  return result_read;
}

bool HirBuilder::emit_value_into_local(LocalId destination, TypeId type, HirExprId value,
                                       Span span, std::vector<HirStmtId>& out) {
  if (!value.valid() || !destination.valid()) return false;
  // Result-temporary reads must carry any frame-borrow origins of the branch value so
  // escape checks still see ref-capturing delegates flowing through block values.
  merge_origins(destination, expr_origins(value));
  const TypeId unqualified = types_.unqualified(type);
  const bool from_lvalue = is_place_value(value);
  const bool moving = from_lvalue && move_exprs_.contains(value.value());
  if (types_.is_union(unqualified) && from_lvalue &&
      union_has_lifecycle_members(unqualified)) {
    error(span, DiagId::SemaUnsupported,
          "a union with hook-bearing members cannot be initialized from another value; "
          "use a pointer or construct it in place");
    return false;
  }
  if ((types_.is_struct(unqualified) || types_.is_variant(unqualified) ||
       types_.is_union(unqualified) || types_.kind(unqualified) == TypeKind::Array) &&
      from_lvalue && !move_exprs_.contains(value.value())) {
    std::unordered_set<std::uint32_t> copy_seen;
    if (!type_copyable(unqualified, copy_seen)) {
      error(span, DiagId::SemaUnsupported, "cannot copy a value of a move-only type");
      return false;
    }
    check_large_array_copy(unqualified, span);
  }
  if ((types_.is_struct(unqualified) || types_.is_variant(unqualified) ||
       types_.kind(unqualified) == TypeKind::Array) &&
      from_lvalue && types_.unqualified(unit_.expr(value).type) == unqualified) {
    if (const auto hook = hook_for(unqualified, moving, false)) {
      const hir::HirPlace destination_place{destination, {}};
      const HirExprId slot = unit_.add_expr(
          types_.pointer_to(unqualified), span, hir::HirAddressOf{destination_place});
      const HirExprId argument = ref_argument(value, *hook, span);
      const HirExprId call = unit_.add_expr(
          types_.void_type(), span, hir::HirCall{*hook, {slot, argument}});
      note_call_arguments(*hook, 0, {slot, argument}, span);
      out.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      return true;
    }
  }
  if (moving && from_lvalue &&
      (types_.is_struct(unqualified) || types_.is_variant(unqualified) ||
       types_.is_union(unqualified) || types_.kind(unqualified) == TypeKind::Array)) {
    if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
      const hir::HirPlace moved_place = read->place;
      unit_.expr(value).data = hir::HirMove{moved_place};
    }
  }
  out.push_back(unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{destination, {}}, value}));
  return true;
}

HirExprId HirBuilder::build_unsafe_value_expression(const ast::UnsafeValueExpr& unsafe_expr,
                                                    TypeId expected, Span span) {
  if (!unsafe_expr.has_safety_comment) {
    error(span, DiagId::UnsafeSafetyCommentMissing,
          "unsafe block requires a non-empty '// SAFETY:' comment");
  } else if (unsafe_expr.safety_comment_empty) {
    error(span, DiagId::UnsafeSafetyCommentEmpty,
          "unsafe block's '// SAFETY:' comment must state why the preconditions hold");
  }
  if (unsafe_expr.body == nullptr || unsafe_expr.body->stmts.empty()) {
    hint(span, DiagId::UnsafeUnused, "unsafe block contains no operations requiring unsafe");
  }
  ++unsafe_depth_;
  HirExprId result =
      build_value_block_expr(unsafe_expr.body, expected, span, DiagId::UnsafeValueMissing,
                             "unsafe value block must end with a non-void expression statement");
  --unsafe_depth_;
  if (result.valid() && !pending_stmts_.empty()) {
    const HirStmtId body_stmt = pending_stmts_.back();
    pending_stmts_.back() = unit_.add_stmt(
        span, hir::HirUnsafeBlock{body_stmt,
                                  unsafe_expr.has_safety_comment &&
                                      !unsafe_expr.safety_comment_empty});
  }
  return result;
}

}  // namespace muc
