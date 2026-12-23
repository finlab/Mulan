// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      shared pure helpers for the infer_expr query files
// not:       builder state or HIR emission
// pass:      sema → hir (support)
// concept:   expression type inference helpers

#pragma once

#include <cstdint>
#include <limits>

#include "hir/hir.hpp"
#include "syntax/ast/ast.hpp"
#include "types/type_table.hpp"

namespace muc {
namespace infer_detail {

inline const ast::Expr* unwrap_parens(const ast::Expr* expr) {
  while (expr != nullptr && expr->kind == ast::NodeKind::Paren) {
    expr = static_cast<const ast::ParenExpr*>(expr)->inner;
  }
  return expr;
}

// Recognizes an unsuffixed integer literal (optionally negated through unary `-`).
inline bool unsuffixed_int_literal(const ast::Expr* expr, std::uint64_t& value,
                                   bool& negative) {
  const ast::Expr* cur = unwrap_parens(expr);
  if (cur == nullptr) return false;
  negative = false;
  if (cur->kind == ast::NodeKind::Unary) {
    const auto& unary = static_cast<const ast::UnaryExpr&>(*cur);
    if (unary.op != UnaryOp::Negate) return false;
    cur = unwrap_parens(unary.operand);
    if (cur == nullptr) return false;
    negative = true;
  }
  if (cur->kind != ast::NodeKind::IntLiteral) return false;
  const auto& literal = static_cast<const ast::IntLiteral&>(*cur);
  if (literal.suffix != IntSuffix::None) return false;
  value = literal.value;
  return true;
}

inline bool unsuffixed_literal_fits(const TypeTable& types, TypeId target,
                                    std::uint64_t magnitude, bool negative) {
  target = types.unqualified(target);
  if (types.is_integer(target)) {
    if (negative) {
      if (!types.is_signed_integer(target)) return false;
      const std::uint32_t bits = types.info(target).bits;
      const std::uint64_t limit =
          bits >= 64 ? (std::uint64_t{1} << 63)
                     : (std::uint64_t{1} << (bits - 1));
      return magnitude <= limit;
    }
    return types.integer_fits(target, magnitude);
  }
  if (types.kind(target) == TypeKind::Byte) {
    return !negative && magnitude <= 0xFFu;
  }
  return false;
}

inline TypeId natural_int_literal_type(const TypeTable& types, std::uint64_t value,
                                       bool negative) {
  if (negative) {
    return value <= 0x80000000ull ? types.int_type() : types.long_type();
  }
  if (value <= static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
    return types.int_type();
  }
  if (value <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
    return types.long_type();
  }
  return types.int_type();
}

inline bool type_id_equal_unqualified(const TypeTable& types, TypeId a, TypeId b) {
  if (!types.valid(a) || !types.valid(b)) return false;
  return types.unqualified(a) == types.unqualified(b);
}

}  // namespace infer_detail
}  // namespace muc
