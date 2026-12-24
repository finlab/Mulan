// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      named value type construction calls (variant/scalar/struct/class/union)
// not:       function lookup or generic call resolution (see expr_call_name.cpp)
// pass:      sema → hir
// concept:   identifier call expressions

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
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "base/string_interner.hpp"
#include "hir/builder/infer_shared.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

HirExprId HirBuilder::build_named_type_call(TypeId named_type, InternedString callee_name,
                                            const ast::CallExpr& call,
                                            const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  const std::optional<TypeId> named = named_type;
      if (named.has_value() && types_.is_variant(*named)) {
        // S03.5.R04.6: `V()` default-constructs the first alternative.
        const TypeId variant_type = *named;
        if (!call.args.empty() || !call.arg_names.empty()) {
          error(expr.span, DiagId::SemaArgumentCount,
                "variant default construction takes no arguments; construct an "
                "alternative like 'V.Alt(...)'");
          return make_error(expr.span);
        }
        std::unordered_set<std::uint32_t> default_seen;
        if (!type_has_default_value(variant_type, default_seen)) {
          error(expr.span, DiagId::SemaMissingInitializer,
                "variant '" + type_name(variant_type) +
                    "' has no default value; construct an alternative");
          return make_error(expr.span);
        }
        std::vector<HirExprId> args;
        for (TypeId payload : types_.info(variant_type).alternatives.front().payload) {
          args.push_back(default_field_value(payload, expr.span));
        }
        return finish(add(variant_type,
                          hir::HirVariantConstruct{0, std::move(args)}));
      }
      if (named.has_value() && !types_.is_variant(*named) &&
          !types_.is_struct(*named) && !types_.is_class(*named) &&
          !types_.is_union(*named)) {
        const TypeId target = *named;
        const TypeId base = types_.unqualified(target);
        if (!call.args.empty() || !call.arg_names.empty()) {
          error(expr.span, DiagId::SemaArgumentCount,
                "default construction of '" + type_name(target) +
                    "' takes no arguments");
          return make_error(expr.span);
        }
        if (types_.is_void(base) || types_.is_dynamic_array(base) ||
            types_.is_interface_value(base)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "'" + type_name(target) + "()' has no default construction");
          return make_error(expr.span);
        }
        return finish(default_value(target, expr.span));
      }
      if (named.has_value() &&
          (types_.is_struct(*named) || types_.is_class(*named) ||
           types_.is_union(*named))) {
        const TypeId struct_type = *named;
        if (types_.is_elements(struct_type)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "'Elements<T>' is a read-only view and has no default construction");
          return make_error(expr.span);
        }
        if (types_.is_union(struct_type)) {
          // S04.1.R02.3: `U()`, `U(expr)`, and `U(name = expr)` are value-type
          // construction expressions (at most one member).
          return finish(build_union_construction(struct_type, call, expr.span));
        }
        if (types_.is_class(struct_type) &&
            !builtin_exception_class(interner_.view(callee_name)).has_value()) {
          // S04.1.R02.1: class objects are created only with `new C` / `new C(...)`.
          error(expr.span, DiagId::ClassCtorSyntax,
                "class '" + type_name(struct_type) +
                    "' cannot be constructed with '" + type_name(struct_type) +
                    "(...)'; use 'new " + type_name(struct_type) + "'");
          return make_error(expr.span);
        }
        const TypeInfo& info = types_.info(struct_type);
        bool has_ctor = types_.is_class(struct_type)
                            ? ctor_lists_.contains(struct_type.value())
                            : has_user_constructor(struct_type);
        if (!has_ctor && types_.is_class(struct_type)) {
          // S07.3.R02.8: synthesized zero-arg constructor with default initializers.
          (void)ensure_default_constructor(struct_type, expr.span);
          has_ctor = true;
        }
        bool any_named = false;
        bool any_positional = false;
        for (std::size_t i = 0; i < call.args.size(); ++i) {
          const bool named_arg = i < call.arg_names.size() && call.arg_names[i].valid();
          any_named = any_named || named_arg;
          any_positional = any_positional || !named_arg;
        }
        if (any_named && any_positional) {
          error(expr.span, DiagId::NamedArgMismatch,
                "named arguments cannot be mixed with positional arguments");
        }
        if (has_ctor) {
          if (!ctor_lists_.contains(struct_type.value())) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "no constructor of '" + std::string(info.name) + "' matches " +
                      std::to_string(call.args.size()) + " argument(s)");
            return make_error(expr.span);
          }
          const std::optional<FuncId> ctor_id =
              select_constructor(struct_type, call.args, call.arg_names,
                                 any_named, expr.span);
          if (!ctor_id.has_value()) return make_error(expr.span);
          if (ctor_private_by_id_[ctor_id->value()] &&
              current_method_owner_ != struct_type) {
            error(expr.span, DiagId::SemaPrivateAccess,
                  "constructor of '" + std::string(info.name) + "' is private");
          }
          const hir::HirFunction& function = unit_.function(*ctor_id);
          if (any_named) {
            std::vector<HirExprId> args(function.params.size() > 0 ? function.params.size() - 1 : 0,
                                        HirExprId{});
            std::vector<bool> seen(args.size(), false);
            bool named_ok = true;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              if (i >= call.arg_names.size() || !call.arg_names[i].valid()) continue;
              const std::string_view name = interner_.view(call.arg_names[i]);
              std::optional<std::size_t> slot;
              for (std::size_t p = 0; p + 1 < function.params.size(); ++p) {
                if (interner_.view(function.locals[function.params[p + 1].value()].name) == name) {
                  slot = p;
                  break;
                }
              }
              if (!slot.has_value() || seen[*slot]) {
                error(expr.span, DiagId::SemaArgumentCount,
                      "constructor for '" + std::string(info.name) +
                          "' has no unique parameter named '" + std::string(name) + "'");
                named_ok = false;
                continue;
              }
              seen[*slot] = true;
              const hir::HirLocal& parameter =
                  function.locals[function.params[*slot + 1].value()];
              args[*slot] = materialize_copy(build_argument(*call.args[i], parameter, expr.span), expr.span);
            }
            if (std::find(seen.begin(), seen.end(), false) != seen.end() ||
                call.args.size() != args.size()) {
              error(expr.span, DiagId::NamedArgMismatch,
                    "constructor named arguments must cover every parameter");
              named_ok = false;
            }
            if (!named_ok) return make_error(expr.span);
            note_call_arguments(*ctor_id, 1, args, expr.span);
            return finish(add(struct_type,
                              hir::HirConstruct{*ctor_id, std::move(args)}));
          }
          if (call.args.size() + 1 != function.params.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "constructor for '" + std::string(info.name) + "' expects " +
                      std::to_string(function.params.size() - 1) + " argument(s), got " +
                      std::to_string(call.args.size()));
          }
          std::vector<HirExprId> args;
          args.reserve(call.args.size());
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            if (i + 1 < function.params.size()) {
              const hir::HirLocal& parameter =
                  function.locals[function.params[i + 1].value()];
              args.push_back(materialize_copy(build_argument(*call.args[i], parameter, expr.span), expr.span));
            } else {
              args.push_back(build_expr(*call.args[i], types_.error_type()));
            }
          }
          note_call_arguments(*ctor_id, 1, args, expr.span);
          return finish(add(struct_type, hir::HirConstruct{*ctor_id, std::move(args)}));
        }

        if (!has_ctor && call.args.empty() && call.arg_names.empty()) {
          return finish(default_value(struct_type, expr.span));
        }
        return finish(build_struct_aggregate_construction(struct_type, call, expr.span,
                                                          any_named));
      }


  return make_error(expr.span);
}

}  // namespace muc
