// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      concrete overload argument classification, mode feasibility and ranking quality
// not:       candidate selection or generic matching (see symbols.cpp, overload_solver.cpp)
// pass:      sema → hir
// concept:   overload resolution

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/integer_ops.hpp"
#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

std::vector<HirBuilder::CallArgumentInfo> HirBuilder::classify_call_arguments(
    const std::vector<ast::Expr*>& args) {
  std::vector<CallArgumentInfo> arguments;
  arguments.reserve(args.size());
  const auto enum_member_type = [&](const ast::Expr& expression) -> std::optional<TypeId> {
    if (expression.kind != ast::NodeKind::Field) return std::nullopt;
    const auto& field = static_cast<const ast::FieldExpr&>(expression);
    if (field.arrow || field.base == nullptr ||
        field.base->kind != ast::NodeKind::Identifier) {
      return std::nullopt;
    }
    const auto& base_name = static_cast<const ast::IdentifierExpr&>(*field.base).name;
    const auto type = peek_type(interner_.view(base_name));
    if (!type.has_value() || !types_.is_enum(*type)) return std::nullopt;
    return type;
  };
  for (const ast::Expr* argument : args) {
    CallArgumentInfo info;
    if (argument != nullptr && argument->kind == ast::NodeKind::LambdaExpr) {
      info.is_lambda = true;
    }
    if (const ast::Expr* move = unwrap_move_expr(argument); move != nullptr) {
      info.category = CallArgumentCategory::MoveArg;
      const ast::Expr* operand = static_cast<const ast::UnaryExpr*>(move)->operand;
      if (operand != nullptr) {
        if (const auto type = infer_expr_type(*operand); type.has_value()) {
          info.type = *type;
          info.has_type = true;
        }
      }
    } else if (const auto enum_type = enum_member_type(*argument);
               enum_type.has_value()) {
      // Enum members are constants, not addressable places; do not probe resolve_place
      // (it reports the const-assignment error during overload ranking).
      info.category = CallArgumentCategory::Prvalue;
      info.type = *enum_type;
      info.has_type = true;
    } else if (argument != nullptr && argument->kind == ast::NodeKind::Index &&
               [&]() {
                 const auto& index_expr = static_cast<const ast::IndexExpr&>(*argument);
                 if (!index_expr.extra_indices.empty()) return false;
                 const auto base = infer_expr_type(*index_expr.base);
                 return base.has_value() &&
                        is_string_type(types_.unqualified(*base));
               }()) {
      // `String[i]` is an immutable byte read (a prvalue), never an assignable place;
      // classifying it must not call resolve_place (which reports the const-assignment
      // diagnostic and builds subscript expressions as a side effect).
      info.category = CallArgumentCategory::Prvalue;
      info.type = types_.byte_type();
      info.has_type = true;
    } else if (place_capable_expr(*argument)) {
      const bool is_const = guess_place_is_const(*argument);
      info.category = is_const ? CallArgumentCategory::ConstLvalue
                               : CallArgumentCategory::MutableLvalue;
      if (const auto type = infer_expr_type(*argument); type.has_value()) {
        info.type = *type;
        info.has_type = true;
      }
    } else if (const auto type = infer_expr_type(*argument); type.has_value()) {
      info.type = *type;
      info.has_type = true;
    }
    if (argument != nullptr) {
      const ast::Expr* literal = argument;
      while (literal != nullptr && literal->kind == ast::NodeKind::Paren) {
        literal = static_cast<const ast::ParenExpr*>(literal)->inner;
      }
      bool negative = false;
      if (literal != nullptr && literal->kind == ast::NodeKind::Unary &&
          static_cast<const ast::UnaryExpr*>(literal)->op == ast::UnaryOp::Negate) {
        negative = true;
        literal = static_cast<const ast::UnaryExpr*>(literal)->operand;
        while (literal != nullptr && literal->kind == ast::NodeKind::Paren) {
          literal = static_cast<const ast::ParenExpr*>(literal)->inner;
        }
      }
      if (literal != nullptr && literal->kind == ast::NodeKind::IntLiteral) {
        const auto& value = static_cast<const ast::IntLiteral&>(*literal);
        if (value.suffix == IntSuffix::None) {
          info.unsuffixed_integer = true;
          info.negative_literal = negative;
          info.integer_magnitude = value.value;
        }
      }
    }
    if (argument != nullptr && !info.has_type && !info.is_lambda &&
        !info.unsuffixed_integer) {
      const ast::Expr* bare = argument;
      while (bare != nullptr && bare->kind == ast::NodeKind::Paren) {
        bare = static_cast<const ast::ParenExpr*>(bare)->inner;
      }
      if (bare != nullptr && bare->kind == ast::NodeKind::Identifier) {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(*bare);
        if (interner_.view(identifier.name) == "None" &&
            !infer_expr_type(*bare).has_value()) {
          info.bare_alternative = identifier.name;
          info.bare_arity = 0;
        }
      } else if (bare != nullptr && bare->kind == ast::NodeKind::Call) {
        const auto& call = static_cast<const ast::CallExpr&>(*bare);
        if (call.callee != nullptr && call.callee->kind == ast::NodeKind::Identifier &&
            !infer_expr_type(*bare).has_value()) {
          const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
          const std::string_view name = interner_.view(callee.name);
          if (name == "Some" || name == "Ok" || name == "Err") {
            info.bare_alternative = callee.name;
            info.bare_arity = call.args.size();
          }
        }
      }
    }
    arguments.push_back(info);
  }
  return arguments;
}

std::optional<int> HirBuilder::argument_mode_rank(CallArgumentCategory category,
                                                  hir::ParamMode mode) {
  // Feasibility follows S06.3.R01.3 (Mulan place rules); the returned code is only used by
  // quality_dominates for C++ reference-binding tie-breaks.
  switch (category) {
    case CallArgumentCategory::MutableLvalue:
      if (mode == hir::ParamMode::Ref) return 2;
      if (mode == hir::ParamMode::ConstRef) return 1;
      if (mode == hir::ParamMode::Value || mode == hir::ParamMode::Const) return 0;
      return std::nullopt;
    case CallArgumentCategory::ConstLvalue:
      if (mode == hir::ParamMode::ConstRef) return 1;
      if (mode == hir::ParamMode::Value || mode == hir::ParamMode::Const) return 0;
      return std::nullopt;
    case CallArgumentCategory::Prvalue:
    case CallArgumentCategory::MoveArg:
      if (mode == hir::ParamMode::Move) return 3;
      if (mode == hir::ParamMode::Value || mode == hir::ParamMode::Const) return 0;
      return std::nullopt;
  }
  return std::nullopt;
}

bool HirBuilder::quality_dominates(const std::vector<std::pair<int, int>>& left,
                                   const std::vector<std::pair<int, int>>& right) {
  // S06.3.R01.3-4 (C++ overload resolution): compare conversion sequences first; within the
  // same conversion rank, reference bindings only beat other reference bindings
  // (`ref` > `const ref`, `move` > `const ref`). By-value versus any reference mode is a
  // tie and therefore ambiguous.
  const auto mode_compare = [](int l, int r) -> int {
    if (l == r) return 0;
    const int by_value = 0;
    if (l == by_value || r == by_value) return 0;
    if (l == 2 && r == 1) return 1;   // ref > const ref
    if (l == 1 && r == 2) return -1;
    if (l == 3 && r == 1) return 1;   // move > const ref
    if (l == 1 && r == 3) return -1;
    return 0;
  };
  bool strictly_better = false;
  const std::size_t common = std::min(left.size(), right.size());
  for (std::size_t i = 0; i < common; ++i) {
    if (left[i].first < right[i].first) return false;
    if (left[i].first > right[i].first) {
      strictly_better = true;
      continue;
    }
    const int cmp = mode_compare(left[i].second, right[i].second);
    if (cmp < 0) return false;
    if (cmp > 0) strictly_better = true;
  }
  return strictly_better;
}

std::optional<std::vector<std::pair<int, int>>> HirBuilder::rank_call_arguments(
    const std::vector<CallArgumentInfo>& arguments,
    const std::vector<OverloadParameter>& parameters) const {
  if (parameters.size() != arguments.size()) return std::nullopt;
  std::vector<std::pair<int, int>> quality;
  quality.reserve(arguments.size());
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    const TypeId referent = parameters[i].type;
    if (arguments[i].bare_alternative.valid()) {
      // A bare alternative only fits a variant parameter that declares that alternative
      // with the same payload arity (10 S10.3.R11 / 06 S06.3).
      const TypeId target = types_.unqualified(referent);
      const auto alternative =
          variant_alt(target, interner_.view(arguments[i].bare_alternative));
      if (!alternative.has_value()) return std::nullopt;
      const TypeInfo& target_info = types_.info(target);
      if (*alternative >= target_info.alternatives.size() ||
          target_info.alternatives[*alternative].payload.size() !=
              arguments[i].bare_arity) {
        return std::nullopt;
      }
      const std::optional<int> mode_rank =
          argument_mode_rank(arguments[i].category, parameters[i].mode);
      if (!mode_rank.has_value()) return std::nullopt;
      quality.emplace_back(1, *mode_rank);
      continue;
    }
    if (arguments[i].is_lambda && !types_.is_function_pointer(referent) &&
        !types_.is_delegate(referent)) {
      return std::nullopt;
    }
    bool literal_adapts = false;
    if (arguments[i].unsuffixed_integer) {
      const TypeId target = types_.unqualified(referent);
      if (types_.is_integer(target)) {
        if (arguments[i].negative_literal) {
          if (types_.is_signed_integer(target)) {
            const std::uint32_t bits = types_.info(target).bits;
            const std::uint64_t magnitude =
                bits >= 64 ? (std::uint64_t{1} << 63)
                           : (std::uint64_t{1} << (bits - 1));
            literal_adapts = arguments[i].integer_magnitude <= magnitude;
          }
        } else {
          literal_adapts =
              types_.integer_fits(target, arguments[i].integer_magnitude);
        }
      } else if (types_.kind(target) == TypeKind::Byte) {
        literal_adapts = !arguments[i].negative_literal &&
                         arguments[i].integer_magnitude <= 0xFFu;
      }
    }
    const bool exact = literal_adapts ||
                       (arguments[i].has_type &&
                        types_.unqualified(arguments[i].type) ==
                            types_.unqualified(referent));
    const bool pointer_binding =
        parameters[i].is_ref &&
        arguments[i].category != CallArgumentCategory::Prvalue;
    // An unknown argument type must not outrank a determined conversion; 0 is the lowest
    // viable rank for a converted argument (2 = exact, 1 = literal adaptation/widening).
    int conversion_rank = 0;
    if (literal_adapts) {
      // Prefer the unsuffixed literal's own integer type (int, then long) over an
      // adapted target; widening/context adaptation ranks below an exact match
      // (S06.3.R01.2, S01.4.R03).
      const TypeId target = types_.unqualified(referent);
      TypeId natural = types_.error_type();
      const std::uint64_t magnitude = arguments[i].integer_magnitude;
      if (arguments[i].negative_literal) {
        if (magnitude <= 2147483648ull) {
          natural = types_.int_type();
        } else if (magnitude <= 9223372036854775808ull) {
          natural = types_.long_type();
        }
      } else {
        if (magnitude <= 2147483647ull) {
          natural = types_.int_type();
        } else if (magnitude <= 9223372036854775807ull) {
          natural = types_.long_type();
        }
      }
      conversion_rank = (!natural.valid() || target != natural) ? 1 : 2;
    } else if (arguments[i].has_type && !exact) {
      if (parameters[i].mode == hir::ParamMode::ConstRef &&
          arguments[i].category != CallArgumentCategory::Prvalue &&
          arguments[i].category != CallArgumentCategory::MoveArg &&
          can_implicitly_convert(arguments[i].type, referent)) {
        // A const ref parameter accepts an implicitly converted lvalue through a
        // call-lifetime temporary.
        conversion_rank = 0;
      } else if (pointer_binding || types_.implicitly_convertible(arguments[i].type, referent)) {
        if (!types_.implicitly_convertible(arguments[i].type, referent) || pointer_binding) {
          return std::nullopt;
        }
        conversion_rank = 1;
      } else if (!parameters[i].is_ref &&
                 can_implicitly_convert(arguments[i].type, referent)) {
        conversion_rank = 0;
      } else {
        return std::nullopt;
      }
    } else if (exact) {
      conversion_rank = 2;
    }
    const std::optional<int> mode_rank =
        argument_mode_rank(arguments[i].category, parameters[i].mode);
    if (!mode_rank.has_value()) return std::nullopt;
    quality.emplace_back(conversion_rank, *mode_rank);
  }
  return quality;
}

}  // namespace muc
