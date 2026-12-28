// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      conservative syntactic "definitely diverging" analysis for value blocks
// not:       HIR flow lowering or return analysis (see bodies.cpp)
// pass:      sema -> hir
// concept:   value-block divergence (05 S05.1.R05)

#include "hir/hir_builder.hpp"

#include "syntax/ast/ast.hpp"

namespace muc {
namespace {

bool is_true_literal(const ast::Expr* expr) {
  while (expr != nullptr && expr->kind == ast::NodeKind::Paren) {
    expr = static_cast<const ast::ParenExpr*>(expr)->inner;
  }
  return expr != nullptr && expr->kind == ast::NodeKind::BoolLiteral &&
         static_cast<const ast::BoolLiteral*>(expr)->value;
}

bool stmt_has_loop_break(const ast::Stmt* stmt);
bool block_has_loop_break(const ast::BlockStmt* block) {
  if (block == nullptr) return false;
  for (const ast::Stmt* child : block->stmts) {
    if (stmt_has_loop_break(child)) return true;
  }
  return false;
}

// Whether `stmt` contains a `break` bound to an enclosing loop (nested loops/para absorb
// their own break/continue statements).
bool stmt_has_loop_break(const ast::Stmt* stmt) {
  if (stmt == nullptr) return false;
  switch (stmt->kind) {
    case ast::NodeKind::BreakStmt: return true;
    case ast::NodeKind::Block:
      return block_has_loop_break(static_cast<const ast::BlockStmt*>(stmt));
    case ast::NodeKind::IfStmt: {
      const auto& if_stmt = static_cast<const ast::IfStmt&>(*stmt);
      if (block_has_loop_break(if_stmt.then_branch)) return true;
      return stmt_has_loop_break(if_stmt.else_branch);
    }
    case ast::NodeKind::MatchStmt: {
      const auto& match_stmt = static_cast<const ast::MatchStmt&>(*stmt);
      for (const ast::MatchArmAst& arm : match_stmt.arms) {
        const ast::Stmt* body = arm.body != nullptr
                                    ? static_cast<const ast::Stmt*>(arm.body)
                                    : arm.single;
        if (stmt_has_loop_break(body)) return true;
      }
      return false;
    }
    case ast::NodeKind::TryStmt: {
      const auto& try_stmt = static_cast<const ast::TryStmt&>(*stmt);
      if (block_has_loop_break(try_stmt.body)) return true;
      for (const ast::CatchClause& clause : try_stmt.catches) {
        if (block_has_loop_break(clause.body)) return true;
      }
      return false;
    }
    case ast::NodeKind::UnsafeStmt:
      return block_has_loop_break(static_cast<const ast::UnsafeStmt&>(*stmt).body);
    case ast::NodeKind::LockStmt:
      return block_has_loop_break(static_cast<const ast::LockStmt&>(*stmt).body);
    case ast::NodeKind::WhileStmt:
    case ast::NodeKind::ForStmt:
    case ast::NodeKind::ForInStmt:
    case ast::NodeKind::ParaStmt: return false;
    default: return false;
  }
}

}  // namespace

bool HirBuilder::ast_block_diverges(const ast::BlockStmt& block, bool break_absorbed) const {
  for (const ast::Stmt* stmt : block.stmts) {
    if (stmt != nullptr && ast_stmt_diverges(*stmt, break_absorbed)) return true;
  }
  return false;
}

bool HirBuilder::ast_stmt_diverges(const ast::Stmt& stmt, bool break_absorbed) const {
  switch (stmt.kind) {
    case ast::NodeKind::Block:
      return ast_block_diverges(static_cast<const ast::BlockStmt&>(stmt), break_absorbed);
    case ast::NodeKind::Return:
    case ast::NodeKind::ThrowStmt: return true;
    case ast::NodeKind::BreakStmt:
    case ast::NodeKind::ContinueStmt: return !break_absorbed;
    case ast::NodeKind::IfStmt: {
      const auto& if_stmt = static_cast<const ast::IfStmt&>(stmt);
      if (if_stmt.then_branch == nullptr || if_stmt.else_branch == nullptr) return false;
      return ast_block_diverges(*if_stmt.then_branch, break_absorbed) &&
             ast_stmt_diverges(*if_stmt.else_branch, break_absorbed);
    }
    case ast::NodeKind::MatchStmt: {
      const auto& match_stmt = static_cast<const ast::MatchStmt&>(stmt);
      if (match_stmt.arms.empty()) return false;
      for (const ast::MatchArmAst& arm : match_stmt.arms) {
        const ast::Stmt* body = arm.body != nullptr
                                    ? static_cast<const ast::Stmt*>(arm.body)
                                    : arm.single;
        // Exhaustiveness is checked separately; if the match is ill-formed the compiler
        // reports that error independently, so all-diverging arms are enough here.
        if (body == nullptr || !ast_stmt_diverges(*body, break_absorbed)) return false;
      }
      return true;
    }
    case ast::NodeKind::TryStmt: {
      const auto& try_stmt = static_cast<const ast::TryStmt&>(stmt);
      if (try_stmt.body == nullptr || try_stmt.catches.empty()) return false;
      if (!ast_block_diverges(*try_stmt.body, break_absorbed)) return false;
      for (const ast::CatchClause& clause : try_stmt.catches) {
        if (clause.body == nullptr ||
            !ast_block_diverges(*clause.body, break_absorbed)) {
          return false;
        }
      }
      return true;
    }
    case ast::NodeKind::WhileStmt: {
      const auto& while_stmt = static_cast<const ast::WhileStmt&>(stmt);
      return is_true_literal(while_stmt.condition) && while_stmt.body != nullptr &&
             !block_has_loop_break(while_stmt.body);
    }
    case ast::NodeKind::ForStmt: {
      const auto& for_stmt = static_cast<const ast::ForStmt&>(stmt);
      const bool infinite_condition =
          for_stmt.condition == nullptr || is_true_literal(for_stmt.condition);
      return infinite_condition && for_stmt.body != nullptr &&
             !block_has_loop_break(for_stmt.body);
    }
    case ast::NodeKind::UnsafeStmt: {
      const auto& unsafe_stmt = static_cast<const ast::UnsafeStmt&>(stmt);
      return unsafe_stmt.body != nullptr &&
             ast_block_diverges(*unsafe_stmt.body, break_absorbed);
    }
    case ast::NodeKind::LockStmt: {
      const auto& lock_stmt = static_cast<const ast::LockStmt&>(stmt);
      return lock_stmt.body != nullptr &&
             ast_block_diverges(*lock_stmt.body, break_absorbed);
    }
    case ast::NodeKind::ParaStmt: {
      const auto& para = static_cast<const ast::ParaStmt&>(stmt);
      for (const ast::BlockStmt* section : para.sections) {
        if (section != nullptr && ast_block_diverges(*section, /*break_absorbed=*/true)) {
          return true;
        }
      }
      return false;
    }
    case ast::NodeKind::ExprStmt: {
      const auto& expr_stmt = static_cast<const ast::ExprStmt&>(stmt);
      return expr_stmt.expr != nullptr && ast_expr_diverges(*expr_stmt.expr);
    }
    case ast::NodeKind::AssignStmt: {
      const auto& assign = static_cast<const ast::AssignStmt&>(stmt);
      return assign.value != nullptr && ast_expr_diverges(*assign.value);
    }
    case ast::NodeKind::DeclStmt: {
      const auto& decl = static_cast<const ast::DeclStmt&>(stmt);
      if (decl.init != nullptr && ast_expr_diverges(*decl.init)) return true;
      for (const auto& [name, extra_init] : decl.extra_declarators) {
        (void)name;
        if (extra_init != nullptr && ast_expr_diverges(*extra_init)) return true;
      }
      return false;
    }
    default: return false;
  }
}

bool HirBuilder::ast_expr_diverges(const ast::Expr& expr) const {
  switch (expr.kind) {
    case ast::NodeKind::Paren: {
      const auto& paren = static_cast<const ast::ParenExpr&>(expr);
      return paren.inner != nullptr && ast_expr_diverges(*paren.inner);
    }
    case ast::NodeKind::IfExpr: {
      const auto& if_expr = static_cast<const ast::IfExpr&>(expr);
      if (if_expr.then_branch == nullptr ||
          !ast_block_diverges(*if_expr.then_branch, false)) {
        return false;
      }
      if (if_expr.else_if != nullptr) return ast_expr_diverges(*if_expr.else_if);
      return if_expr.else_branch != nullptr &&
             ast_block_diverges(*if_expr.else_branch, false);
    }
    case ast::NodeKind::MatchExpr: {
      const auto& match_expr = static_cast<const ast::MatchExpr&>(expr);
      if (match_expr.arms.empty()) return false;
      for (const ast::MatchArmAst& arm : match_expr.arms) {
        const ast::Stmt* body = arm.body != nullptr
                                    ? static_cast<const ast::Stmt*>(arm.body)
                                    : arm.single;
        if (body == nullptr || !ast_stmt_diverges(*body, false)) return false;
      }
      return true;
    }
    case ast::NodeKind::UnsafeValueExpr: {
      const auto& unsafe_expr = static_cast<const ast::UnsafeValueExpr&>(expr);
      return unsafe_expr.body != nullptr && ast_block_diverges(*unsafe_expr.body, false);
    }
    case ast::NodeKind::ParaExpr: {
      const auto& para = static_cast<const ast::ParaExpr&>(expr);
      for (const ast::ParaSectionAst& section : para.sections) {
        if (section.body != nullptr &&
            ast_block_diverges(*section.body, /*break_absorbed=*/true)) {
          return true;
        }
        if (section.value != nullptr && ast_expr_diverges(*section.value)) return true;
      }
      return false;
    }
    default: return false;
  }
}

}  // namespace muc
