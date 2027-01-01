// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the per-node expression dispatcher
// not:       per-node lowering (see the other expr_*.cpp files)
// pass:      sema → hir
// concept:   expression dispatch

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

HirExprId HirBuilder::build_nonbinary_expression(const ast::Expr& expr, TypeId expected,
                                                bool want_ref_pointer) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  switch (expr.kind) {
    case ast::NodeKind::IntLiteral: return build_literal_expression(expr, expected);
    case ast::NodeKind::FloatLiteral: return build_literal_expression(expr, expected);
    case ast::NodeKind::CharLiteral: return build_literal_expression(expr, expected);
    case ast::NodeKind::BoolLiteral: return build_literal_expression(expr, expected);
    case ast::NodeKind::NullLiteral: return build_literal_expression(expr, expected);
    case ast::NodeKind::StringLiteral: return build_string_expression(expr, expected);
    case ast::NodeKind::FString: return build_string_expression(expr, expected);
    case ast::NodeKind::Identifier: return build_identifier_expression(expr, expected);
    case ast::NodeKind::This: return build_this_expression(expr, expected);
    case ast::NodeKind::Field: return build_field_expression(expr, expected);
    case ast::NodeKind::Index: return build_index_expression(expr, expected);
    case ast::NodeKind::ParaExpr: return build_para_expression(expr, expected);
    case ast::NodeKind::ParaForExpr: return build_para_expression(expr, expected);
    case ast::NodeKind::UnsafeValueExpr:
      return finish(build_unsafe_value_expression(
          static_cast<const ast::UnsafeValueExpr&>(expr), expected, expr.span));
    case ast::NodeKind::Paren: return build_unary_expression(expr, expected);
    case ast::NodeKind::Unary: return build_unary_expression(expr, expected);
    case ast::NodeKind::IfExpr:
      return build_if_expression(static_cast<const ast::IfExpr&>(expr), expected);
    case ast::NodeKind::Is: return build_is_expression(expr, expected);
    case ast::NodeKind::Cast: return build_cast_expression(expr, expected);
    case ast::NodeKind::Question: return build_question_expression(expr, expected);
    case ast::NodeKind::SizeofType: return build_sizeof_expression(expr, expected);
    case ast::NodeKind::SizeofExpr: return build_sizeof_expression(expr, expected);
    case ast::NodeKind::TypeofType: return build_typeof_expression(expr, expected);
    case ast::NodeKind::TypeofExpr: return build_typeof_expression(expr, expected);
    case ast::NodeKind::Offsetof: return build_offsetof_expression(expr, expected);
    case ast::NodeKind::New: return build_new_expression(expr, expected);
    case ast::NodeKind::ArrayLiteral: return build_array_literal_expression(expr, expected);
    case ast::NodeKind::Call: return build_call_expression(static_cast<const ast::CallExpr&>(expr), expr, expected, want_ref_pointer);
    case ast::NodeKind::LambdaExpr:
      return build_lambda_expression(static_cast<const ast::LambdaExpr&>(expr), expected);
    case ast::NodeKind::MatchExpr:
      return finish(build_match_expression(static_cast<const ast::MatchExpr&>(expr), expected));
    case ast::NodeKind::BindingRefExpr:
      error(expr.span, DiagId::SemaUnsupported,
            "'ref' bindings are only allowed in match patterns and capture lists");
      return make_error(expr.span);
    default: break;
  }

  error(expr.span, DiagId::InternalError, "unhandled expression node in HIR builder");
  return make_error(expr.span);
}
}  // namespace muc
