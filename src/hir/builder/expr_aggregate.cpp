// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      new-object and array-literal lowering
// not:       field/index expression lowering
// pass:      sema → hir
// concept:   aggregate expressions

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

HirExprId HirBuilder::build_new_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::New) {
        const auto& new_expr = static_cast<const ast::NewExpr&>(expr);
        TypeId class_type = types_.error_type();
        bool inferred_generic = false;
        if (new_expr.type != nullptr) {
          if (new_expr.type->kind == ast::NodeKind::NamedType) {
            // `new Box(7)` infers the type arguments of a generic class from the
            // constructor arguments (10 S10.4.R02.1).
            const auto& named = static_cast<const ast::NamedType&>(*new_expr.type);
            const std::string generic_name(interner_.view(named.name));
            const std::vector<GenericDecl> candidates =
                preferred_generic_classes(generic_name);
            if (!candidates.empty() && candidates.front().declaration != nullptr &&
                candidates.front().declaration->is_class) {
              const ast::StructDecl& declaration = *candidates.front().declaration;
              bool has_value_param = false;
              for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
                if (i < declaration.value_params.size() && declaration.value_params[i]) {
                  has_value_param = true;
                }
              }
              if (!has_value_param) {
                inferred_generic = true;
                if (auto inferred = infer_generic_construction_types(
                        declaration, new_expr.args, expr.span);
                    inferred.has_value()) {
                  const GenericDecl& selected =
                      select_generic_class(candidates, *inferred, {}, expr.span);
                  class_type =
                      instantiate_generic_class(selected, *inferred, {}, expr.span);
                }
              }
            }
          }
          if (!inferred_generic) class_type = lower_type(*new_expr.type);
        }
        if (types_.is_error(class_type)) return make_error(expr.span);
        if (types_.is_elements(class_type) && !new_expr.array_lengths.empty()) {
          error(new_expr.type != nullptr ? new_expr.type->span : expr.span,
                DiagId::SemaTypeMismatch,
                "'Elements<T>' is a borrowed view and cannot be stored in an array");
          return make_error(expr.span);
        }
        if (!new_expr.array_lengths.empty()) {
          // `new T[n0][n1]...`: only n0 may be runtime; n1... are compile-time constants
          // and become the static element type `T[][n1]...` (decision 2026-12-05).
          TypeId element = class_type;
          std::uint64_t static_count = 1;
          for (std::size_t i = new_expr.array_lengths.size(); i-- > 1;) {
            const ast::Expr* length_expr = new_expr.array_lengths[i];
            const auto constant = eval_manifest(*length_expr);
            if (!constant.has_value() ||
                constant->kind != ManifestConstant::Kind::Integer ||
                constant->integer <= 0 ||
                constant->integer > 0xFFFFFFFFll) {
              error(length_expr->span, DiagId::SemaNotConstant,
                    "only the first 'new' dimension may be runtime; the rest must be "
                    "positive compile-time constants (use a library matrix type for fully "
                    "dynamic grids)");
              return make_error(expr.span);
            }
            const auto length = static_cast<std::uint64_t>(constant->integer);
            if (static_count > 0xFFFFFFFFull / length) {
              error(length_expr->span, DiagId::SemaLiteralRange,
                    "static array element is too large");
              return make_error(expr.span);
            }
            static_count *= length;
            element = types_.array_of(element, length);
          }
          const HirExprId outer_length =
              build_expr(*new_expr.array_lengths.front(), types_.isize_type());
          FuncId leaf_ctor{};
          if (types_.is_struct(class_type)) {
            if (const auto ctor = default_constructor_for(class_type, expr.span);
                ctor.has_value()) {
              leaf_ctor = *ctor;
            } else if (has_user_constructor(class_type)) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "no constructor of '" + type_name(class_type) +
                        "' matches 0 argument(s)");
              return make_error(expr.span);
            }
          }
          check_ref_params_before_throw(expr.span, true);
          const TypeId array_type = types_.dynamic_array_of(element);
          return finish(add(array_type,
                            hir::HirNewArray{element, outer_length, class_type,
                                             static_count, leaf_ctor}));
        }
        if (!types_.is_class(class_type)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "'new' requires a class type");
          return make_error(expr.span);
        }
        bool any_named = false;
        bool any_positional = false;
        for (std::size_t i = 0; i < new_expr.args.size(); ++i) {
          const bool named_arg =
              i < new_expr.arg_names.size() && new_expr.arg_names[i].valid();
          any_named = any_named || named_arg;
          any_positional = any_positional || !named_arg;
        }
        if (any_named && any_positional) {
          error(expr.span, DiagId::NamedArgMismatch,
                "named arguments cannot be mixed with positional arguments");
        }
        if (!ctor_lists_.contains(class_type.value()) &&
            !copy_ctor_ids_.contains(class_type.value()) &&
            !move_ctor_ids_.contains(class_type.value())) {
          // S07.3.R02.8: a class without a user constructor gets a synthesized zero-arg
          // constructor that applies the const default member initializers.
          (void)ensure_default_constructor(class_type, expr.span);
        }
        const std::optional<FuncId> ctor_id =
            select_constructor(class_type, new_expr.args, new_expr.arg_names,
                               any_named, expr.span);
        if (!ctor_id.has_value()) return make_error(expr.span);
        if (ctor_private_by_id_[ctor_id->value()] &&
            current_method_owner_ != class_type) {
          error(expr.span, DiagId::SemaPrivateAccess,
                "constructor of '" + std::string(types_.name(class_type)) + "' is private");
        }
        const hir::HirFunction& function = unit_.function(*ctor_id);
        std::vector<HirExprId> args;
        if (any_named) {
          args.assign(function.params.size() > 0 ? function.params.size() - 1 : 0,
                      HirExprId{});
          std::vector<bool> seen(args.size(), false);
          bool named_ok = true;
          for (std::size_t i = 0; i < new_expr.args.size(); ++i) {
            if (i >= new_expr.arg_names.size() || !new_expr.arg_names[i].valid()) continue;
            const std::string_view name = interner_.view(new_expr.arg_names[i]);
            std::optional<std::size_t> slot;
            for (std::size_t p = 0; p + 1 < function.params.size(); ++p) {
              if (interner_.view(function.locals[function.params[p + 1].value()].name) ==
                  name) {
                slot = p;
                break;
              }
            }
            if (!slot.has_value() || seen[*slot]) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "constructor for '" + std::string(types_.name(class_type)) +
                        "' has no unique parameter named '" + std::string(name) + "'");
              named_ok = false;
              continue;
            }
            seen[*slot] = true;
            const hir::HirLocal& parameter =
                function.locals[function.params[*slot + 1].value()];
            args[*slot] = materialize_copy(build_argument(*new_expr.args[i], parameter, expr.span), expr.span);
          }
          if (std::find(seen.begin(), seen.end(), false) != seen.end() ||
              args.size() != new_expr.args.size()) {
            error(expr.span, DiagId::NamedArgMismatch,
                  "constructor named arguments must cover every parameter");
            named_ok = false;
          }
          if (!named_ok) return make_error(expr.span);
        } else {
          if (new_expr.args.size() + 1 != function.params.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "constructor for '" + std::string(types_.name(class_type)) +
                      "' expects " + std::to_string(function.params.size() - 1) +
                      " argument(s), got " + std::to_string(new_expr.args.size()));
          }
          for (std::size_t i = 0; i < new_expr.args.size(); ++i) {
            if (i + 1 < function.params.size()) {
              const hir::HirLocal& parameter =
                  function.locals[function.params[i + 1].value()];
              args.push_back(materialize_copy(build_argument(*new_expr.args[i], parameter, expr.span), expr.span));
            } else {
              args.push_back(build_expr(*new_expr.args[i], types_.error_type()));
            }
          }
        }
        note_call_arguments(*ctor_id, 1, args, expr.span);
        return finish(add(class_type, hir::HirConstruct{*ctor_id, std::move(args)}));
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_array_literal_expression(const ast::Expr& expr, TypeId expected) {
  expected = resolve_target_expected(expected);
  if (expr.kind != ast::NodeKind::ArrayLiteral) return make_error(expr.span);
  const auto& literal = static_cast<const ast::ArrayLiteralExpr&>(expr);
  if (literal.bracketed) {
    return build_bracketed_array_literal(literal, expected, expr.span);
  }
  if (types_.valid(expected) && types_.is_error(expected)) return make_error(expr.span);
  if (!types_.valid(expected)) {
    error(expr.span, DiagId::SemaTypeMismatch,
          "brace initializer '{...}' requires a struct or union type");
    return make_error(expr.span);
  }
  const TypeId base = types_.unqualified(expected);
  if (types_.is_elements(base)) {
    error(expr.span, DiagId::SemaTypeMismatch,
          "'Elements<T>' is a read-only view; use '[...]' array-literal syntax");
    return make_error(expr.span);
  }
  if (types_.is_struct(base)) {
    return build_struct_brace_literal(expected, literal, expr.span);
  }
  if (types_.is_union(base)) {
    return build_union_brace_literal(expected, literal, expr.span);
  }
  if (types_.kind(base) == TypeKind::Array || types_.is_dynamic_array(base)) {
    error(expr.span, DiagId::SemaTypeMismatch,
          "array initializers use '[...]' syntax; '{...}' is only allowed for struct and union types");
  } else if (types_.is_variant(base)) {
    error(expr.span, DiagId::SemaTypeMismatch,
          "variant values use 'V()' or 'V.Alt(...)'; '{...}' is only allowed for struct and union types");
  } else {
    error(expr.span, DiagId::SemaTypeMismatch,
          "brace initializer '{...}' is only allowed for struct and union types");
  }
  return make_error(expr.span);
}
}  // namespace muc
