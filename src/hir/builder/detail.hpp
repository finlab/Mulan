// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      shared helpers for the HirBuilder implementation files
// not:       HirBuilder methods (see hir/hir_builder.hpp) or pass logic
// pass:      sema → hir (support)
// concept:   HIR builder internals

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "hir/hir.hpp"
#include "syntax/ast/ast.hpp"

namespace muc {
namespace hir_detail {

// Implementation limit for compile-time array-literal expansion and recursive default
// filling. Prevents range fills like `[0..1000000000]` from exhausting compiler memory.
inline constexpr std::uint64_t kMaxExpandedArrayElements = 1'000'000;

bool param_is_const(ast::ParamMode mode);

// Returns the `move` expression at the root of `expr` (through parentheses), or null.
const ast::Expr* unwrap_move_expr(const ast::Expr* expr);

// Final top-level expression statement of a block, or null when the last statement is
// not an expression statement.
inline const ast::Expr* block_value_expr(const ast::BlockStmt& block) {
  if (block.stmts.empty()) return nullptr;
  const ast::Stmt* last = block.stmts.back();
  if (last == nullptr || last->kind != ast::NodeKind::ExprStmt) return nullptr;
  return static_cast<const ast::ExprStmt*>(last)->expr;
}

// The body statement of a match arm: the block arm or the single-statement arm.
inline const ast::Stmt* match_arm_body_stmt(const ast::MatchArmAst& arm) {
  if (arm.body != nullptr) return arm.body;
  return arm.single;
}

// Returns the value expression of a match arm (single ExprStmt arm or the final ExprStmt
// of a block arm), or null when the arm does not end in an expression statement.
inline const ast::Expr* match_arm_value_expr(const ast::MatchArmAst& arm) {
  if (arm.single != nullptr) {
    if (arm.single->kind != ast::NodeKind::ExprStmt) return nullptr;
    return static_cast<const ast::ExprStmt*>(arm.single)->expr;
  }
  if (arm.body != nullptr) return block_value_expr(*arm.body);
  return nullptr;
}

// Diagnostic message for a generic type argument without a value/reference storage mode
// (S10.3.R01): `void` and `Elements<T>` are not storable types.
inline std::string not_storable_type_argument_message(std::string_view type,
                                                      std::string_view parameter = {}) {
  std::string message = "type argument '";
  message.append(type);
  message += "'";
  if (!parameter.empty()) {
    message += " for '";
    message.append(parameter);
    message += "'";
  }
  message += " is not storable (type arguments must satisfy is_value | is_reference)";
  return message;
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

const char* binary_symbol(BinaryOp op);
const char* assign_symbol(ast::AssignOp op);
std::optional<BinaryOp> assign_binary(ast::AssignOp op);
bool place_capable_expr(const ast::Expr& expr);
// True when `expr` is `this` through any number of parentheses.
bool is_this_expr(const ast::Expr* expr);
bool same_place(const hir::HirPlace& left, const hir::HirPlace& right);
std::string operator_tag(std::string_view symbol);
// Compares generic declaration parameter lists modulo type-parameter names: `f<T>(T)` and
// `f<U>(U)` are the same signature; staticness and parameter modes participate.
bool same_generic_signature(const ast::FuncDecl& left, const ast::FuncDecl& right);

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
    const std::function<std::optional<ConstValue>(const ast::Expr&)>& sizeof_like = {},
    const std::function<std::optional<ConstValue>(const ast::Expr&)>& field_like = {});

bool is_arithmetic(BinaryOp op);
bool is_bitwise_or_shift(BinaryOp op);
std::optional<BinaryOp> compound_op(ast::AssignOp op);
bool is_comparison(BinaryOp op);

}  // namespace hir_detail
}  // namespace muc
