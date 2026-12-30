// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      block-style `if` expression lowering (04 S04.1.R04)
// not:       statement `if` lowering (stmt.cpp) or match expressions
// pass:      sema -> hir
// concept:   if expression

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace muc {

using namespace hir_detail;

HirStmtId HirBuilder::build_if_expression_block(const ast::BlockStmt& block, LocalId result,
                                                TypeId result_type, Span span,
                                                const std::vector<HirStmtId>* prelude,
                                                const std::vector<HirStmtId>* suffix) {
  auto saved_scope = scope_;
  scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
  scope_declared_.push_back({});
  const std::size_t saved_borrows = active_local_borrows_.size();
  ++block_depth_;
  hir::HirBlock out;
  if (prelude != nullptr) {
    for (HirStmtId id : *prelude) out.stmts.push_back(id);
  }
  const ast::Expr* tail_expr = block_value_expr(block);
  const bool diverges = ast_block_diverges(block, false);
  const std::size_t prefix_count =
      tail_expr != nullptr ? block.stmts.size() - 1 : block.stmts.size();
  for (std::size_t i = 0; i < prefix_count; ++i) {
    const HirStmtId id = build_stmt(*block.stmts[i]);
    if (id.valid()) out.stmts.push_back(id);
  }
  if (tail_expr != nullptr) {
    auto outer_pending = std::move(pending_stmts_);
    pending_stmts_.clear();
    HirExprId value;
    {
      struct VoidTailGuard {
        bool& flag;
        explicit VoidTailGuard(bool& f) : flag(f) { flag = true; }
        ~VoidTailGuard() { flag = false; }
      } void_tail_guard{allow_void_value_tail_};
      value = build_expr(*tail_expr, result_type);
    }
    std::vector<HirStmtId> local_pending = std::move(pending_stmts_);
    pending_stmts_ = std::move(outer_pending);
    for (HirStmtId pending : local_pending) out.stmts.push_back(pending);
    if (diverges) {
      // The branch diverges, so its value is not assigned; keep the type-checked tail
      // expression reachable to the verifier as a discarded expression statement.
      if (value.valid() && !types_.is_error(unit_.expr(value).type)) {
        out.stmts.push_back(
            unit_.add_stmt(tail_expr->span, hir::HirExprStmt{value}));
      }
    } else {
      if (value.valid() && !types_.is_error(unit_.expr(value).type)) {
        TypeId value_type = unit_.expr(value).type;
        if (types_.is_void(value_type)) {
          error(tail_expr->span, DiagId::IfExprNoValue,
                "if expression branch needs a non-void value statement");
        } else {
          if (result_type.valid() && value_type != result_type) {
            value = coerce(value, result_type, tail_expr->span);
          }
          if (value.valid() && !types_.is_error(unit_.expr(value).type)) {
            if (!emit_value_into_local(result, result_type, value, tail_expr->span,
                                       out.stmts)) {
              error(tail_expr->span, DiagId::IfExprNoValue,
                    "if expression branch needs a non-void value statement");
            }
          }
        }
      }
    }
  } else if (!diverges) {
    error(span, DiagId::IfExprNoValue,
          "if expression branch needs a non-void value statement");
  }
  if (suffix != nullptr) {
    for (HirStmtId id : *suffix) out.stmts.push_back(id);
  }
  active_local_borrows_.resize(saved_borrows);
  --block_depth_;
  scope_marks_.pop_back();
  scope_declared_.pop_back();
  scope_ = std::move(saved_scope);
  flow_terminated_ = diverges;
  return unit_.add_stmt(block.span, std::move(out));
}

HirExprId HirBuilder::build_if_expression(const ast::IfExpr& expr, TypeId expected) {
  const bool prior_flow = flow_terminated_;
  const ast::IsExpr* binding_is = nullptr;
  if (expr.condition != nullptr && expr.condition->kind == ast::NodeKind::Is) {
    const auto& is_candidate = static_cast<const ast::IsExpr&>(*expr.condition);
    if (!is_candidate.bindings.empty()) binding_is = &is_candidate;
  }
  const auto branch_expr = [](const ast::BlockStmt* block) -> const ast::Expr* {
    if (block == nullptr || block->stmts.size() != 1) return nullptr;
    const ast::Stmt* stmt = block->stmts.front();
    if (stmt == nullptr || stmt->kind != ast::NodeKind::ExprStmt) return nullptr;
    return static_cast<const ast::ExprStmt*>(stmt)->expr;
  };
  const auto branch_allowed = [&](const ast::Expr* expr) {
    if (expr == nullptr) return false;
    switch (expr->kind) {
      case ast::NodeKind::IfExpr:
      case ast::NodeKind::MatchExpr:
      case ast::NodeKind::ParaExpr:
      case ast::NodeKind::ParaForExpr:
      case ast::NodeKind::UnsafeValueExpr: return false;
      default: return !ast_expr_diverges(*expr);
    }
  };
  const ast::Expr* then_simple =
      branch_expr(expr.then_branch);
  const ast::Expr* else_simple =
      expr.else_if == nullptr ? branch_expr(expr.else_branch) : nullptr;
  if (binding_is == nullptr && then_simple != nullptr &&
      then_simple->kind != ast::NodeKind::IfExpr &&
      branch_allowed(then_simple) && branch_allowed(else_simple) &&
      !ast_block_diverges(*expr.then_branch, false) &&
      !ast_block_diverges(*expr.else_branch, false)) {
    // Single-expression branches: build the ordinary conditional when branches need no
    // materialization (preserves the historical hook/temporary behavior), otherwise place
    // each branch's pending statements in its own block before assigning the result.
    const TypeId branch_expected =
        types_.valid(expected) ? resolve_target_expected(expected) : TypeId{};
    const HirExprId condition = build_expr(*expr.condition, types_.bool_type());
    if (!types_.is_bool(unit_.expr(condition).type) &&
        !types_.is_error(unit_.expr(condition).type)) {
      error(expr.condition->span, DiagId::SemaTypeMismatch,
            "'if' condition must be bool");
    }
    auto outer_pending = std::move(pending_stmts_);
    pending_stmts_.clear();
    const auto initial_moved = moved_places_;
    const auto initial_init = initialized_locals_;
    struct SimpleBranch {
      HirExprId value;
      std::vector<HirStmtId> pending;
      std::unordered_set<std::string> moved;
      std::unordered_set<std::uint32_t> init;
      bool flow = false;
    };
    const auto build_one = [&](const ast::Expr& branch_expr_ast) {
      auto saved_scope = scope_;
      scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
      scope_declared_.push_back({});
      const std::size_t saved_borrows = active_local_borrows_.size();
      ++block_depth_;
      flow_terminated_ = false;
      moved_places_ = initial_moved;
      initialized_locals_ = initial_init;
      pending_stmts_.clear();
      SimpleBranch branch;
      branch.value = build_expr(branch_expr_ast, branch_expected);
      branch.pending = std::move(pending_stmts_);
      pending_stmts_.clear();
      branch.moved = std::move(moved_places_);
      branch.init = std::move(initialized_locals_);
      branch.flow = flow_terminated_;
      active_local_borrows_.resize(saved_borrows);
      --block_depth_;
      scope_marks_.pop_back();
      scope_declared_.pop_back();
      scope_ = std::move(saved_scope);
      return branch;
    };
    SimpleBranch then_branch = build_one(*then_simple);
    SimpleBranch else_branch = build_one(*else_simple);
    pending_stmts_ = std::move(outer_pending);
    flow_terminated_ = prior_flow;
    if (!then_branch.value.valid() || !else_branch.value.valid()) {
      moved_places_ = initial_moved;
      initialized_locals_ = initial_init;
      return make_error(expr.span);
    }
    TypeId then_type = unit_.expr(then_branch.value).type;
    TypeId else_type = unit_.expr(else_branch.value).type;
    TypeId result_type = types_.error_type();
    if (then_type == else_type) {
      result_type = then_type;
    } else if (convert_to(else_branch.value, then_type)) {
      result_type = then_type;
    } else if (convert_to(then_branch.value, else_type)) {
      result_type = else_type;
    } else {
      error(expr.span, DiagId::NoCommonType,
            "'if' branches have no common type: '" + type_name(then_type) + "' and '" +
                type_name(else_type) + "'");
      moved_places_ = initial_moved;
      initialized_locals_ = initial_init;
      return make_error(expr.span);
    }
    const bool needs_temp =
        !then_branch.pending.empty() || !else_branch.pending.empty() ||
        then_branch.flow || else_branch.flow;
    if (!needs_temp) {
      moved_places_ = then_branch.moved;
      moved_places_.insert(else_branch.moved.begin(), else_branch.moved.end());
      initialized_locals_.clear();
      for (const std::uint32_t id : then_branch.init) {
        if (else_branch.init.contains(id)) initialized_locals_.insert(id);
      }
      const HirExprId value = unit_.add_expr(
          result_type, expr.span,
          hir::HirConditional{condition, as_moved_value(then_branch.value),
                              as_moved_value(else_branch.value)});
      return coerce(value, expected, expr.span);
    }
    const LocalId result = add_local(
        interner_.intern("$if" + std::to_string(match_counter_++)), result_type, false,
        false, expr.span, false);
    pending_stmts_.push_back(unit_.add_stmt(
        expr.span, hir::HirLocalDecl{result, zero_expr(result_type, expr.span)}));
    const auto make_branch = [&](SimpleBranch& branch, Span span_expr) {
      hir::HirBlock block;
      block.stmts = std::move(branch.pending);
      if (branch.value.valid() && !types_.is_error(unit_.expr(branch.value).type)) {
        if (result_type.valid() && unit_.expr(branch.value).type != result_type) {
          branch.value = coerce(branch.value, result_type, span_expr);
        }
        if (branch.value.valid() &&
            !types_.is_error(unit_.expr(branch.value).type)) {
          (void)emit_value_into_local(result, result_type, branch.value, span_expr,
                                      block.stmts);
        }
      }
      return unit_.add_stmt(span_expr, std::move(block));
    };
    const HirStmtId then_block = make_branch(then_branch, then_simple->span);
    const HirStmtId else_block = make_branch(else_branch, else_simple->span);
    pending_stmts_.push_back(
        unit_.add_stmt(expr.span, hir::HirIf{condition, then_block, else_block}));
    moved_places_ = then_branch.moved;
    moved_places_.insert(else_branch.moved.begin(), else_branch.moved.end());
    initialized_locals_.clear();
    for (const std::uint32_t id : then_branch.init) {
      if (else_branch.init.contains(id)) initialized_locals_.insert(id);
    }
    initialized_locals_.insert(result.value());
    flow_terminated_ = prior_flow;
    const HirExprId read = unit_.add_expr(
        result_type, expr.span, hir::HirPlaceRead{hir::HirPlace{result, {}}});
    move_exprs_.insert(read.value());
    return coerce(read, expected, expr.span);
  }
  TypeId result_type = expected;
  if (result_type.valid() && !types_.is_error(result_type) &&
      !types_.is_void(result_type)) {
    result_type = resolve_target_expected(result_type);
  }
  if (!result_type.valid() || types_.is_error(result_type) ||
      types_.is_void(result_type)) {
    const auto inferred = infer_expr_type(expr);
    if (!inferred.has_value() || types_.is_void(*inferred) ||
        types_.is_error(*inferred)) {
      error(expr.span, DiagId::SemaTypeMismatch,
            "cannot infer the type of an if expression");
      return make_error(expr.span);
    }
    result_type = *inferred;
  }
  if (!types_.is_error(result_type)) result_type = types_.unqualified(result_type);

  const auto scope_before_condition = scope_;
  const bool bind_condition_scope = binding_is != nullptr;
  if (bind_condition_scope) {
    scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
    scope_declared_.push_back({});
  }
  IsPatternCondition binding_condition;
  HirExprId condition;
  if (binding_is != nullptr) {
    if (!build_is_pattern_condition(*binding_is, expr.condition->span,
                                    binding_condition)) {
      scope_marks_.pop_back();
      scope_declared_.pop_back();
      scope_ = scope_before_condition;
      return make_error(expr.span);
    }
    condition = binding_condition.condition;
    // The binding locals are declared inside the then branch block, one lexical level
    // deeper than the condition's enclosing scope.
    for (LocalId local : binding_condition.binding_locals) {
      local_block_depth_[local.value()] = block_depth_ + 1;
    }
  } else {
    condition = build_expr(*expr.condition, types_.bool_type());
    if (!types_.is_bool(unit_.expr(condition).type) &&
        !types_.is_error(unit_.expr(condition).type)) {
      error(expr.condition->span, DiagId::SemaTypeMismatch,
            "'if' condition must be bool");
    }
  }
  const LocalId result = add_local(
      interner_.intern("$if" + std::to_string(match_counter_++)), result_type, false,
      false, expr.span, false);
  pending_stmts_.push_back(unit_.add_stmt(
      expr.span, hir::HirLocalDecl{result, zero_expr(result_type, expr.span)}));

  const auto initial_moved = moved_places_;
  const auto initial_init = initialized_locals_;

  // Then branch.
  auto outer_pending = std::move(pending_stmts_);
  pending_stmts_.clear();
  flow_terminated_ = false;
  moved_places_ = initial_moved;
  initialized_locals_ = initial_init;
  const HirStmtId then_branch =
      expr.then_branch != nullptr
          ? build_if_expression_block(
                *expr.then_branch, result, result_type, expr.span,
                binding_is != nullptr ? &binding_condition.then_prefix : nullptr,
                binding_is != nullptr ? &binding_condition.then_release : nullptr)
          : HirStmtId{};
  if (bind_condition_scope) {
    scope_marks_.pop_back();
    scope_declared_.pop_back();
    scope_ = scope_before_condition;
  }
  const bool then_diverged =
      flow_terminated_ || (expr.then_branch != nullptr &&
                           ast_block_diverges(*expr.then_branch, false));
  auto then_moved = std::move(moved_places_);
  auto then_init = std::move(initialized_locals_);
  pending_stmts_ = std::move(outer_pending);

  // Else branch (`else { ... }` or `else if ...`).
  outer_pending = std::move(pending_stmts_);
  pending_stmts_.clear();
  flow_terminated_ = false;
  moved_places_ = initial_moved;
  initialized_locals_ = initial_init;
  HirStmtId else_branch;
  bool else_diverged = false;
  std::unordered_set<std::string> else_moved;
  std::unordered_set<std::uint32_t> else_init;
  if (expr.else_if != nullptr) {
    // An `else if` is a nested if expression whose result initializes the shared
    // destination temp. Give it a block scope so its own result temporary is declared
    // and dropped only on the else path.
    auto else_scope = scope_;
    scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
    scope_declared_.push_back({});
    const std::size_t saved_borrows = active_local_borrows_.size();
    ++block_depth_;
    HirExprId nested_value = build_if_expression(*expr.else_if, result_type);
    std::vector<HirStmtId> else_pending = std::move(pending_stmts_);
    pending_stmts_.clear();
    else_diverged = flow_terminated_ || ast_expr_diverges(*expr.else_if);
    hir::HirBlock else_block;
    else_block.stmts = std::move(else_pending);
    if (else_diverged && nested_value.valid() &&
        !types_.is_error(unit_.expr(nested_value).type)) {
      else_block.stmts.push_back(unit_.add_stmt(
          expr.else_if->span, hir::HirExprStmt{nested_value}));
    }
    if (!else_diverged && nested_value.valid() &&
        !types_.is_error(unit_.expr(nested_value).type)) {
      TypeId nested_type = unit_.expr(nested_value).type;
      if (result_type.valid() && nested_type != result_type) {
        nested_value = coerce(nested_value, result_type, expr.else_if->span);
      }
      if (nested_value.valid() && !types_.is_error(unit_.expr(nested_value).type)) {
        if (!emit_value_into_local(result, result_type, nested_value,
                                   expr.else_if->span, else_block.stmts)) {
          error(expr.else_if->span, DiagId::IfExprNoValue,
                "if expression branch needs a non-void value statement");
        }
      }
    }
    active_local_borrows_.resize(saved_borrows);
    --block_depth_;
    scope_marks_.pop_back();
    scope_declared_.pop_back();
    scope_ = std::move(else_scope);
    else_branch = unit_.add_stmt(expr.span, std::move(else_block));
    else_moved = std::move(moved_places_);
    else_init = std::move(initialized_locals_);
    flow_terminated_ = else_diverged;
  } else if (expr.else_branch != nullptr) {
    else_branch =
        build_if_expression_block(*expr.else_branch, result, result_type, expr.span);
    else_diverged =
        flow_terminated_ || ast_block_diverges(*expr.else_branch, false);
    else_moved = std::move(moved_places_);
    else_init = std::move(initialized_locals_);
  } else {
    error(expr.span, DiagId::ParseExpectedToken,
          "expected 'else' after the if expression branch");
    else_diverged = false;
    else_moved = initial_moved;
    else_init = initial_init;
  }
  pending_stmts_ = std::move(outer_pending);

  // Merge flow / move / initialization state over reachable paths only.
  if (then_diverged && else_diverged) {
    flow_terminated_ = true;
    initialized_locals_ = std::move(then_init);
    moved_places_.clear();
  } else if (then_diverged) {
    flow_terminated_ = false;
    initialized_locals_ = std::move(else_init);
    moved_places_ = std::move(else_moved);
  } else if (else_diverged) {
    flow_terminated_ = false;
    initialized_locals_ = std::move(then_init);
    moved_places_ = std::move(then_moved);
  } else {
    flow_terminated_ = false;
    initialized_locals_.clear();
    for (const std::uint32_t id : then_init) {
      if (else_init.contains(id)) initialized_locals_.insert(id);
    }
    moved_places_ = std::move(then_moved);
    moved_places_.insert(else_moved.begin(), else_moved.end());
  }
  if (prior_flow) flow_terminated_ = true;

  pending_stmts_.push_back(
      unit_.add_stmt(expr.span, hir::HirIf{condition, then_branch, else_branch}));
  const HirExprId result_read = unit_.add_expr(
      result_type, expr.span, hir::HirPlaceRead{hir::HirPlace{result, {}}});
  move_exprs_.insert(result_read.value());
  return coerce(result_read, expected, expr.span);
}

}  // namespace muc
