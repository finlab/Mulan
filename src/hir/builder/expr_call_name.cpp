// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      direct identifier call lowering (functions, constructors, generic calls)
// not:       field calls (expr_call.cpp)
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
#include <unordered_set>
#include <utility>

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

HirExprId HirBuilder::build_identifier_call_expression(const ast::CallExpr& call, const ast::Expr& expr, TypeId expected, bool want_ref_pointer) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  {
      TypeId variant_expected = expected;
      if (call.callee->kind == ast::NodeKind::Identifier &&
          types_.is_infer(types_.unqualified(expected))) {
        const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
        // `Some(x)` stays self-inferring from its payload (arguments outrank a target).
        if (interner_.view(callee.name) != "Some") {
          variant_expected = resolve_target_expected(expected);
        }
      }
      if (call.callee->kind == ast::NodeKind::Identifier &&
          types_.valid(variant_expected) && types_.is_variant(variant_expected)) {
        const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
        const std::string_view callee_name = interner_.view(callee.name);
        // S03.4.R02.3: the target type is known, so any alternative may be written bare.
        const auto alt = variant_alt(variant_expected, callee_name);
        bool payload_unknown = false;
        if (alt.has_value()) {
          for (TypeId payload : types_.info(variant_expected).alternatives[*alt].payload) {
            if (types_.is_error(payload)) payload_unknown = true;
          }
        }
        if (alt.has_value() && !payload_unknown &&
            types_.info(variant_expected).alternatives[*alt].payload.size() ==
                call.args.size()) {
          std::vector<HirExprId> args;
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            args.push_back(build_variant_payload(
                *call.args[i],
                types_.info(variant_expected).alternatives[*alt].payload[i]));
          }
          if (!validate_niche_option_some(variant_expected, *alt, args, expr.span)) {
            return make_error(expr.span);
          }
          return finish(
              add(variant_expected, hir::HirVariantConstruct{*alt, std::move(args)}));
        }
      }
      // A bare `Some(x)` without a target type is unambiguous: the payload type fixes
      // `Option<payload>` (useful in lambda bodies and other inferred-return contexts).
      if (call.callee->kind == ast::NodeKind::Identifier &&
          (!types_.valid(expected) || types_.is_error(expected) ||
           types_.is_infer(expected)) &&
          call.args.size() == 1) {
        const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
        if (interner_.view(callee.name) == "Some") {
          HirExprId payload = build_expr(*call.args[0], TypeId{});
          if (payload.valid() && !types_.is_error(unit_.expr(payload).type)) {
            const TypeId option = option_variant_type(unit_.expr(payload).type, expr.span);
            if (types_.is_variant(option)) {
              if (const auto alt = variant_alt(option, "Some"); alt.has_value()) {
                std::vector<HirExprId> args{payload};
                if (!validate_niche_option_some(option, *alt, args, expr.span)) {
                  return make_error(expr.span);
                }
                if (types_.is_infer(expected) && inference_active()) {
                  if (!unify_inference(expected, option, InferenceOrigin::Argument,
                                       expr.span)) {
                    error(expr.span, DiagId::SemaTypeMismatch,
                          "cannot unify inferred type `" + type_name(expected) +
                              "` with `" + type_name(option) + "`");
                    return make_error(expr.span);
                  }
                }
                return finish(add(option, hir::HirVariantConstruct{*alt, std::move(args)}));
              }
            }
          }
        }
      }
  }
  {
      const auto& callee_name = static_cast<const ast::IdentifierExpr&>(*call.callee).name;
      std::optional<TypeId> named = peek_type(interner_.view(callee_name));
      if (!named.has_value() && call.type_args.empty()) {
        if (aliases_.contains(std::string(interner_.view(callee_name)))) {
          const auto alias = find_alias(interner_.view(callee_name), expr.span);
          if (alias.has_value()) {
            named = expand_alias(*alias, {}, {}, expr.span);
          }
        }
      }
      if (!named.has_value()) named = builtin_error_class(interner_.view(callee_name));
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
            !builtin_error_class(interner_.view(callee_name)).has_value()) {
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

      if (call.type_args.empty()) {
        const auto local = find_local(callee_name);
        if (local.has_value()) {
          const hir::HirLocal& local_info = current_->locals[local->value()];
          const bool local_is_ref =
              local_info.is_ref && types_.is_pointer(local_info.type);
          const TypeId callee_type =
              local_is_ref ? types_.info(local_info.type).element : local_info.type;
          if ((types_.is_function_pointer(callee_type) ||
               types_.is_delegate(callee_type))) {
            const TypeInfo& signature = types_.info(callee_type);
            if (signature.is_unsafe && unsafe_depth_ == 0) {
              error(expr.span, DiagId::SemaUnsafeRequired,
                    "calling an unsafe function value requires an 'unsafe' block");
            }
            if (call.args.size() != signature.fields.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "function value expects " +
                        std::to_string(signature.fields.size()) + " argument(s), got " +
                        std::to_string(call.args.size()));
            }
            std::vector<HirExprId> args =
                build_callable_call_arguments(signature, call.args, expr.span);
            hir::HirPlace callee_place{*local, {}};
            if (local_is_ref) {
              callee_place.projections.push_back(hir::HirProjection{
                  hir::HirProjection::Kind::Deref, HirExprId{}, 0});
            }
            const HirExprId callee_value =
                unit_.add_expr(callee_type, expr.span,
                               hir::HirPlaceRead{callee_place});
            note_unknown_call_arguments(args, expr.span);
            return finish(add(signature.element,
                              hir::HirIndirectCall{callee_value, std::move(args)}));
          }
        }
        if (const auto external = find_extern_var(callee_name, expr.span);
            external.has_value() &&
            (types_.is_function_pointer(external->type) ||
             types_.is_delegate(external->type))) {
          const TypeId callee_type = external->type;
          const TypeInfo& signature = types_.info(callee_type);
          if (signature.is_unsafe && unsafe_depth_ == 0) {
            error(expr.span, DiagId::SemaUnsafeRequired,
                  "calling an unsafe function value requires an 'unsafe' block");
          }
          if (call.args.size() != signature.fields.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "function value expects " +
                      std::to_string(signature.fields.size()) + " argument(s), got " +
                      std::to_string(call.args.size()));
          }
          std::vector<HirExprId> args =
              build_callable_call_arguments(signature, call.args, expr.span);
          const HirExprId callee_value =
              external->is_runtime_object
                  ? build_unit_object_read(*external, expr.span)
                  : unit_.add_expr(callee_type, expr.span,
                                   hir::HirExternRead{external->symbol});
          note_unknown_call_arguments(args, expr.span);
          return finish(add(signature.element,
                            hir::HirIndirectCall{callee_value, std::move(args)}));
        }
        if (const auto constant = find_manifest(callee_name, expr.span);
            constant.has_value() &&
            constant->kind == ManifestConstant::Kind::Function) {
          const HirExprId callee_value = build_manifest_value(*constant, expr.span);
          const TypeId callee_type = unit_.expr(callee_value).type;
          if (types_.is_function_pointer(callee_type) ||
              types_.is_delegate(callee_type)) {
            const TypeInfo& signature = types_.info(callee_type);
            if (signature.is_unsafe && unsafe_depth_ == 0) {
              error(expr.span, DiagId::SemaUnsafeRequired,
                    "calling an unsafe function value requires an 'unsafe' block");
            }
            if (call.args.size() != signature.fields.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "function value expects " +
                        std::to_string(signature.fields.size()) + " argument(s), got " +
                        std::to_string(call.args.size()));
            }
            std::vector<HirExprId> args =
                build_callable_call_arguments(signature, call.args, expr.span);
            note_unknown_call_arguments(args, expr.span);
            return finish(add(signature.element,
                              hir::HirIndirectCall{callee_value, std::move(args)}));
          }
        }
      }
      if (!call.type_args.empty()) {
        std::vector<TypeId> explicit_types;
        explicit_types.reserve(call.type_args.size());
        for (const ast::TypeExpr* argument : call.type_args) {
          explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                       : types_.error_type());
        }
        const std::string generic_name(interner_.view(callee_name));
        const auto candidates = find_generic_functions(generic_name);
        std::unordered_map<InternedString, TypeId> generic_bindings;
        const auto* generic = choose_generic_function(candidates, call, expr.span,
                                                      generic_name, &generic_bindings,
                                                      expected);
        if (generic == nullptr && !candidates.empty()) return make_error(expr.span);
        if (generic != nullptr) {
          std::vector<HirExprId> explicit_args;
          if (auto instance = resolve_generic_call(*generic, callee_name, call,
                                                   expr.span, explicit_args,
                                                   &explicit_types, expected,
                                                   &generic_bindings)) {
            fill_default_arguments(*instance, explicit_args, expr.span);
            const TypeId result = unit_.function(*instance).return_type;
            note_call_arguments(*instance, 0, explicit_args, expr.span);
            HirExprId call =
                add(result, hir::HirCall{*instance, std::move(explicit_args)});
            if (unit_.function(*instance).returns_ref) {
              call = read_ref_result(call, expr.span);
            }
            return finish(call);
          }
          return make_error(expr.span);
        }
        if (generic_name == "Option" || generic_name == "Result" ||
            generic_variant_decls_.contains(generic_name)) {
          TypeId variant_instance = types_.error_type();
          if (generic_name == "Option") {
            if (explicit_types.size() != 1) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "Option<T> expects 1 type argument");
              return make_error(expr.span);
            }
            variant_instance = option_variant_type(explicit_types[0], expr.span);
          } else if (generic_name == "Result") {
            if (explicit_types.size() != 2) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "Result<T, E> expects 2 type arguments");
              return make_error(expr.span);
            }
            variant_instance =
                result_variant_type(explicit_types[0], explicit_types[1], expr.span);
          } else {
            variant_instance = instantiate_generic_variant(
                select_generic_variant(generic_variant_decls_.at(generic_name),
                                       explicit_types, expr.span),
                explicit_types, expr.span);
          }
          if (types_.is_error(variant_instance)) return make_error(expr.span);
          if (!call.args.empty() || !call.arg_names.empty()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "variant default construction takes no arguments; construct an "
                  "alternative like 'V.Alt(...)'");
            return make_error(expr.span);
          }
          std::unordered_set<std::uint32_t> default_seen;
          if (!type_has_default_value(variant_instance, default_seen)) {
            error(expr.span, DiagId::SemaMissingInitializer,
                  "variant '" + type_name(variant_instance) +
                      "' has no default value; construct an alternative");
            return make_error(expr.span);
          }
          std::vector<HirExprId> args;
          for (TypeId payload : types_.info(variant_instance).alternatives.front().payload) {
            args.push_back(default_field_value(payload, expr.span));
          }
          return finish(add(variant_instance,
                            hir::HirVariantConstruct{0, std::move(args)}));
        }
        if (const auto generic = generic_decls_.find(generic_name);
            generic != generic_decls_.end() && !generic->second.empty()) {
          const GenericDecl& selected =
              select_generic_class(generic->second, explicit_types, {}, expr.span);
          const TypeId instance =
              instantiate_generic_class(selected, explicit_types, {}, expr.span);
          if (types_.is_error(instance)) return make_error(expr.span);
          const bool is_class = selected.declaration->is_class;
          bool any_named = false;
          bool any_positional = false;
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            const bool named_arg =
                i < call.arg_names.size() && call.arg_names[i].valid();
            any_named = any_named || named_arg;
            any_positional = any_positional || !named_arg;
          }
          if (any_named && any_positional) {
            error(expr.span, DiagId::NamedArgMismatch,
                  "named arguments cannot be mixed with positional arguments");
          }
          const bool user_ctor = has_user_constructor(instance);
          if (!is_class && !user_ctor) {
            if (call.args.empty() && call.arg_names.empty()) {
              return finish(default_value(instance, expr.span));
            }
            return finish(build_struct_aggregate_construction(instance, call, expr.span,
                                                              any_named));
          }
          const std::optional<FuncId> selected_ctor = select_constructor(
              instance, call.args, call.arg_names, any_named, expr.span);
          if (!selected_ctor.has_value()) return make_error(expr.span);
          const FuncId ctor_id = *selected_ctor;
          if (ctor_private_by_id_[ctor_id.value()] &&
              current_method_owner_ != instance) {
            error(expr.span, DiagId::SemaPrivateAccess,
                  "constructor of '" + type_name(instance) + "' is private");
          }
          const hir::HirFunction& constructor = unit_.function(ctor_id);
          if (!is_class && any_named) {
            const std::size_t param_count =
                constructor.params.size() > 0 ? constructor.params.size() - 1 : 0;
            std::vector<HirExprId> args(param_count, HirExprId{});
            std::vector<bool> seen(param_count, false);
            bool named_ok = true;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              if (i >= call.arg_names.size() || !call.arg_names[i].valid()) continue;
              const std::string_view name = interner_.view(call.arg_names[i]);
              std::optional<std::size_t> slot;
              for (std::size_t p = 0; p < param_count; ++p) {
                if (interner_.view(
                        constructor.locals[constructor.params[p + 1].value()].name) == name) {
                  slot = p;
                  break;
                }
              }
              if (!slot.has_value() || seen[*slot]) {
                error(expr.span, DiagId::SemaArgumentCount,
                      "constructor for '" + type_name(instance) +
                          "' has no unique parameter named '" + std::string(name) + "'");
                named_ok = false;
                continue;
              }
              seen[*slot] = true;
              const hir::HirLocal& parameter =
                  constructor.locals[constructor.params[*slot + 1].value()];
              args[*slot] = materialize_copy(build_argument(*call.args[i], parameter, expr.span), expr.span);
            }
            for (std::size_t p = 0; p < param_count; ++p) {
              if (seen[p]) continue;
              const hir::HirLocal& parameter =
                  constructor.locals[constructor.params[p + 1].value()];
              error(expr.span, DiagId::NamedArgMismatch,
                    "missing named initializer for parameter '" +
                        std::string(interner_.view(parameter.name)) + "'");
              named_ok = false;
            }
            if (call.args.size() != param_count) named_ok = false;
            if (!named_ok) return make_error(expr.span);
            note_call_arguments(ctor_id, 1, args, expr.span);
            return finish(add(instance,
                              hir::HirConstruct{ctor_id, std::move(args)}));
          }
          if (call.args.size() + 1 != constructor.params.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "constructor for '" + type_name(instance) + "' expects " +
                      std::to_string(constructor.params.size() - 1) +
                      " argument(s), got " + std::to_string(call.args.size()));
          }
          std::vector<HirExprId> args;
          args.reserve(call.args.size());
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            if (i + 1 < constructor.params.size()) {
              const hir::HirLocal& parameter =
                  constructor.locals[constructor.params[i + 1].value()];
              args.push_back(materialize_copy(build_argument(*call.args[i], parameter, expr.span), expr.span));
            } else {
              args.push_back(materialize_copy(
                  build_expr(*call.args[i], types_.error_type()), expr.span));
            }
          }
          note_call_arguments(ctor_id, 1, args, expr.span);
          return finish(add(instance,
                            hir::HirConstruct{ctor_id, std::move(args)}));
        }
        if (const auto generic = generic_union_decls_.find(generic_name);
            generic != generic_union_decls_.end() && !generic->second.empty()) {
          const TypeId instance = instantiate_generic_union(
              select_generic_union(generic->second, explicit_types, {}, expr.span),
              explicit_types, {}, expr.span);
          if (types_.is_error(instance)) return make_error(expr.span);
          return finish(build_union_construction(instance, call, expr.span));
        }
        if (aliases_.contains(generic_name)) {
          const auto alias = find_alias(interner_.view(callee_name), expr.span);
          if (alias.has_value() && !alias->declaration->type_params.empty()) {
            const std::size_t arity = alias->declaration->type_params.size();
            if (explicit_types.size() != arity) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "type alias '" + generic_name + "' expects " +
                        std::to_string(arity) + " argument(s), got " +
                        std::to_string(explicit_types.size()));
              return make_error(expr.span);
            }
            const TypeId instance = expand_alias(*alias, explicit_types, {}, expr.span);
            if (types_.is_error(instance)) return make_error(expr.span);
            bool any_named = false;
            bool any_positional = false;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              const bool named_arg =
                  i < call.arg_names.size() && call.arg_names[i].valid();
              any_named = any_named || named_arg;
              any_positional = any_positional || !named_arg;
            }
            if (any_named && any_positional) {
              error(expr.span, DiagId::NamedArgMismatch,
                    "named arguments cannot be mixed with positional arguments");
            }
            if (types_.is_variant(instance)) {
              if (!call.args.empty() || !call.arg_names.empty()) {
                error(expr.span, DiagId::SemaArgumentCount,
                      "variant default construction takes no arguments; construct an "
                      "alternative like 'V.Alt(...)'");
                return make_error(expr.span);
              }
              std::unordered_set<std::uint32_t> default_seen;
              if (!type_has_default_value(instance, default_seen)) {
                error(expr.span, DiagId::SemaMissingInitializer,
                      "variant '" + type_name(instance) +
                          "' has no default value; construct an alternative");
                return make_error(expr.span);
              }
              std::vector<HirExprId> args;
              for (TypeId payload : types_.info(instance).alternatives.front().payload) {
                args.push_back(default_field_value(payload, expr.span));
              }
              return finish(add(instance,
                                hir::HirVariantConstruct{0, std::move(args)}));
            }
            if (types_.is_union(instance)) {
              return finish(build_union_construction(instance, call, expr.span));
            }
            if (types_.is_class(instance)) {
              error(expr.span, DiagId::SemaUnsupported,
                    "class '" + type_name(instance) +
                        "' cannot be constructed with '" + type_name(instance) +
                        "(...)'; use 'new " + type_name(instance) + "'");
              return make_error(expr.span);
            }
            if (!types_.is_struct(instance)) {
              error(expr.span, DiagId::SemaTypeMismatch,
                    "type alias '" + generic_name + "' does not name a constructible type");
              return make_error(expr.span);
            }
            const bool has_ctor = has_user_constructor(instance);
            if (has_ctor) {
              const std::optional<FuncId> ctor_id =
                  select_constructor(instance, call.args, call.arg_names, any_named,
                                     expr.span);
              if (!ctor_id.has_value()) return make_error(expr.span);
              const hir::HirFunction& ctor_function = unit_.function(*ctor_id);
              if (ctor_private_by_id_[ctor_id->value()] &&
                  current_method_owner_ != instance) {
                error(expr.span, DiagId::SemaPrivateAccess,
                      "constructor of '" + type_name(instance) + "' is private");
              }
              std::vector<HirExprId> args;
              if (any_named) {
                args.assign(ctor_function.params.size() > 0
                                ? ctor_function.params.size() - 1
                                : 0,
                            HirExprId{});
                std::vector<bool> seen(args.size(), false);
                bool named_ok = true;
                for (std::size_t i = 0; i < call.args.size(); ++i) {
                  if (i >= call.arg_names.size() || !call.arg_names[i].valid()) continue;
                  const std::string_view name = interner_.view(call.arg_names[i]);
                  std::optional<std::size_t> slot;
                  for (std::size_t p = 0; p + 1 < ctor_function.params.size(); ++p) {
                    if (interner_.view(
                            ctor_function.locals[ctor_function.params[p + 1].value()].name) ==
                        name) {
                      slot = p;
                      break;
                    }
                  }
                  if (!slot.has_value() || seen[*slot]) {
                    error(expr.span, DiagId::SemaArgumentCount,
                          "constructor for '" + type_name(instance) +
                              "' has no unique parameter named '" + std::string(name) +
                              "'");
                    named_ok = false;
                    continue;
                  }
                  seen[*slot] = true;
                  args[*slot] = materialize_copy(build_argument(
                      *call.args[i],
                      ctor_function.locals[ctor_function.params[*slot + 1].value()],
                      expr.span), expr.span);
                }
                if (call.args.size() != args.size() ||
                    std::find(seen.begin(), seen.end(), false) != seen.end()) {
                  error(expr.span, DiagId::NamedArgMismatch,
                        "constructor named arguments must cover every parameter");
                  named_ok = false;
                }
                if (!named_ok) return make_error(expr.span);
              } else {
                if (call.args.size() + 1 != ctor_function.params.size()) {
                  error(expr.span, DiagId::SemaArgumentCount,
                        "constructor for '" + type_name(instance) + "' expects " +
                            std::to_string(ctor_function.params.size() - 1) +
                            " argument(s), got " + std::to_string(call.args.size()));
                }
                for (std::size_t i = 0; i < call.args.size(); ++i) {
                  if (i + 1 < ctor_function.params.size()) {
                    args.push_back(materialize_copy(build_argument(
                        *call.args[i],
                        ctor_function.locals[ctor_function.params[i + 1].value()],
                        expr.span), expr.span));
                  } else {
                    args.push_back(materialize_copy(
                        build_expr(*call.args[i], types_.error_type()), expr.span));
                  }
                }
              }
              note_call_arguments(*ctor_id, 1, args, expr.span);
              return finish(add(instance, hir::HirConstruct{*ctor_id, std::move(args)}));
            }
            if (call.args.empty() && call.arg_names.empty()) {
              return finish(default_value(instance, expr.span));
            }
            return finish(build_struct_aggregate_construction(instance, call, expr.span,
                                                              any_named));
          }
        }
        error(expr.span, DiagId::SemaUnsupported,
              "explicit type arguments apply only to generic functions and types");
        return make_error(expr.span);
      }

      std::optional<FuncId> callee;
      const OverloadResolution overload =
          resolve_function_call(callee_name, call, expr.span);
      if (overload.handled) {
        if (!overload.id.valid()) return make_error(expr.span);
        callee = overload.id;
      } else {
        callee = find_function(callee_name);
      }
      std::vector<HirExprId> generic_args;
      bool generic_resolved = false;
      std::vector<const GenericFuncDecl*> generic_candidates;
      bool generics_loaded = false;
      const auto load_generics = [&]() -> const std::vector<const GenericFuncDecl*>& {
        if (!generics_loaded) {
          generic_candidates =
              find_generic_functions(std::string(interner_.view(callee_name)));
          generics_loaded = true;
        }
        return generic_candidates;
      };
      // A non-generic candidate wins whenever it can bind the arguments; otherwise a
      // same-name generic candidate takes the call (S06.3.R01).
      std::optional<FuncId> rejected_callee;
      if (callee && !load_generics().empty() &&
          !function_accepts_arguments(*callee, call.args)) {
        rejected_callee = callee;
        callee.reset();
      }
      if (!callee) {
        const auto& candidates = load_generics();
        std::unordered_map<InternedString, TypeId> generic_bindings;
        const auto* generic = choose_generic_function(
            candidates, call, expr.span, interner_.view(callee_name),
            &generic_bindings, expected);
        if (generic == nullptr && !candidates.empty()) return make_error(expr.span);
        if (generic != nullptr) {
          if (auto instance = resolve_generic_call(*generic, callee_name, call,
                                                   expr.span, generic_args, nullptr,
                                                   expected, &generic_bindings)) {
            fill_default_arguments(*instance, generic_args, expr.span);
            callee = instance;
            generic_resolved = true;
          } else if (rejected_callee.has_value()) {
            // Generic inference already reported why no candidate fits.
            return make_error(expr.span);
          }
        }
      }
      if (!callee && current_this_.valid()) {
        if (active_captures_ != nullptr) captured_this_ = true;
        // Unqualified `method(...)` inside a method calls the method on `this`.
        const MethodResolution this_method =
            resolve_method(current_method_owner_, callee_name);
        if (this_method.ambiguous) {
          error(expr.span, DiagId::SemaAmbiguous,
                "ambiguous extension method '" +
                    std::string(interner_.view(callee_name)) + "' for '" +
                    std::string(types_.name(current_method_owner_)) + "'");
          return make_error(expr.span);
        }
        if (!this_method.found && this_method.constraint_violation) {
          error(expr.span, DiagId::SemaUnsupported,
                "method '" + std::string(interner_.view(callee_name)) + "' " +
                    this_method.constraint_message);
          return make_error(expr.span);
        }
        if (!this_method.found && this_method.has_invisible) {
          if (this_method.invisible_private) {
            error(expr.span, DiagId::SemaPrivateAccess,
                  "extension method '" + std::string(interner_.view(callee_name)) +
                      "' is private to unit '" +
                      std::string(programs_[this_method.invisible_unit]->unit_name) + "'");
          } else {
            error(expr.span, DiagId::SemaUnknownName,
                  "extension method '" + std::string(interner_.view(callee_name)) +
                      "' is not visible; add 'use " +
                      std::string(programs_[this_method.invisible_unit]->unit_name) + ";'");
          }
          return make_error(expr.span);
        }
        FuncId this_method_id;
        if (!this_method.overloads.empty()) {
          const auto chosen = choose_overload(this_method.overloads, call.args, 1,
                                              expr.span, interner_.view(callee_name));
          if (!chosen.has_value()) return make_error(expr.span);
          this_method_id = *chosen;
        } else if (this_method.found) {
          this_method_id = this_method.id;
        }
        // A non-generic method on `this` wins whenever it can bind the arguments;
        // otherwise a same-name generic method takes the call (S06.3.R01).
        const GenericMethodResolution generic_this =
            resolve_generic_method_decl(current_method_owner_, callee_name);
        const bool generic_this_available = !generic_this.candidates.empty();
        if (this_method_id.valid() && generic_this_available &&
            !function_accepts_arguments(this_method_id, call.args, 1)) {
          this_method_id = FuncId{};
        }
        if (!this_method_id.valid() && generic_this_available) {
          const GenericMethodChoice chosen = choose_generic_method(
              generic_this.candidates, call, expr.span, interner_.view(callee_name),
              false, expected);
          if (chosen.reported) return make_error(expr.span);
          if (chosen.declaration != nullptr) {
            ast::ThisExpr this_expr(expr.span);
            ast::FieldExpr member(expr.span, &this_expr, callee_name, false);
            std::vector<TypeId> explicit_types;
            explicit_types.reserve(call.type_args.size());
            for (const ast::TypeExpr* argument : call.type_args) {
              explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                           : types_.error_type());
            }
            std::vector<HirExprId> generic_args;
            const auto instance = resolve_generic_method(
                current_method_owner_, *chosen.declaration, member,
                hir::HirPlace{current_this_, {}}, true, call, expr.span, generic_args,
                call.type_args.empty() ? nullptr : &explicit_types, false, expected,
                &chosen.bindings);
            if (!instance.has_value()) return make_error(expr.span);
            fill_default_arguments(*instance, generic_args, expr.span);
            const hir::HirFunction& function = unit_.function(*instance);
            if (current_method_is_const_ && !function.is_const_method) {
              error(expr.span, DiagId::SemaConstMethod,
                    "const method cannot call a non-const method on 'this'");
            }
            note_call_arguments(*instance, 0, generic_args, expr.span);
            HirExprId call_expr = add(function.return_type,
                                      hir::HirCall{*instance, std::move(generic_args)});
            if (function.returns_ref && !want_ref_pointer) {
              call_expr = read_ref_result(call_expr, expr.span);
            }
            return finish(call_expr);
          }
        }
        if (this_method_id.valid()) {
          const FuncId method = this_method_id;
          const hir::HirFunction& function = unit_.function(method);
          if (current_method_is_const_ && !function.is_const_method) {
            error(expr.span, DiagId::SemaConstMethod,
                  "const method cannot call a non-const method on 'this'");
          }
          if (call.args.size() + 1 > function.params.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "method '" + std::string(interner_.view(callee_name)) + "' expects " +
                      std::to_string(function.params.size() - 1) + " argument(s), got " +
                      std::to_string(call.args.size()));
          }
          const TypeId method_result = function.return_type;
          std::vector<TypeId> param_types;
          std::vector<hir::ParamMode> param_modes;
          param_types.reserve(function.params.size());
          param_modes.reserve(function.params.size());
          for (LocalId param : function.params) {
            param_types.push_back(function.locals[param.value()].type);
            param_modes.push_back(function.locals[param.value()].mode);
          }
          std::vector<HirExprId> args;
          args.reserve(call.args.size() + 1);
          const TypeId this_local_type =
              current_->locals[current_this_.value()].type;
          HirExprId this_value = unit_.add_expr(
              this_local_type, expr.span,
              hir::HirPlaceRead{hir::HirPlace{current_this_, {}}});
          if (!convert_to(this_value, param_types[0])) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "cannot pass 'this' to method '" +
                      std::string(interner_.view(callee_name)) + "'");
          }
          args.push_back(this_value);
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            const TypeId expected_arg =
                i + 1 < param_types.size() ? param_types[i + 1] : types_.error_type();
            const hir::ParamMode mode =
                i + 1 < param_modes.size() ? param_modes[i + 1] : hir::ParamMode::Value;
            const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                          expr.span, false, mode};
            args.push_back(materialize_copy(build_argument(*call.args[i], parameter, expr.span), expr.span));
          }
          fill_default_arguments(method, args, expr.span);
          note_call_arguments(method, 0, args, expr.span);
          HirExprId call_expr = add(method_result, hir::HirCall{method, std::move(args)});
          if (unit_.function(method).returns_ref && !want_ref_pointer) {
            call_expr = read_ref_result(call_expr, expr.span);
          }
          return finish(call_expr);
        }
      }
      if (!callee && call.args.empty() && !find_local(callee_name)) {
        if (const auto binding = type_bindings_.find(callee_name);
            binding != type_bindings_.end()) {
          const TypeId bound = binding->second;
          const TypeId base = types_.unqualified(bound);
          if (types_.is_void(base) || types_.is_class(base) ||
              types_.is_interface_value(base) || types_.is_dynamic_array(base) ||
              types_.is_elements(base)) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "'" + type_name(bound) + "()' has no default construction");
            return make_error(expr.span);
          }
          return finish(default_value(bound, expr.span));
        }
      }
      if (!callee && call.type_args.empty() &&
          (!expected.valid() || types_.is_error(expected))) {
        // A bare generic struct value construction infers its type arguments from the
        // arguments when no target type is known (10 S10.4.R02.1/R02.3).
        const std::string generic_name(interner_.view(callee_name));
        if (const auto generic = generic_decls_.find(generic_name);
            generic != generic_decls_.end() && !generic->second.empty() &&
            generic->second.front().declaration != nullptr &&
            !generic->second.front().declaration->is_class) {
          const ast::StructDecl& declaration = *generic->second.front().declaration;
          bool has_value_param = false;
          for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
            if (i < declaration.value_params.size() && declaration.value_params[i]) {
              has_value_param = true;
            }
          }
          if (!has_value_param) {
            if (auto inferred = infer_generic_construction_types(declaration, call.args,
                                                                 expr.span);
                inferred.has_value()) {
              const GenericDecl& selected =
                  select_generic_class(generic->second, *inferred, {}, expr.span);
              const TypeId instance =
                  instantiate_generic_class(selected, *inferred, {}, expr.span);
              if (!types_.is_error(instance)) {
                return finish(build_generic_struct_value(instance, call, expr.span));
              }
            }
            return make_error(expr.span);
          }
        }
      }
      if (!callee && call.type_args.empty() && expected.valid() &&
          !types_.is_error(expected)) {
        const TypeId target = types_.unqualified(expected);
        if (const auto args = generic_instance_args_.find(target.value());
            args != generic_instance_args_.end()) {
          const auto generic = generic_decls_.find(args->second.name);
          if (generic != generic_decls_.end() && !generic->second.empty() &&
              !generic->second.front().declaration->is_class) {
            const TypeId struct_type = target;
            const TypeInfo& info = types_.info(struct_type);
            bool any_named = false;
            bool any_positional = false;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              const bool named_arg = i < call.arg_names.size() &&
                                     call.arg_names[i].valid();
              any_named = any_named || named_arg;
              any_positional = any_positional || !named_arg;
            }
            if (any_named && any_positional) {
              error(expr.span, DiagId::NamedArgMismatch,
                    "named arguments cannot be mixed with positional arguments");
            }
            if (!has_user_constructor(struct_type)) {
              if (call.args.empty()) return finish(default_value(struct_type, expr.span));
              return finish(build_struct_aggregate_construction(struct_type, call, expr.span,
                                                                any_named));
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
              std::vector<HirExprId> args(
                  function.params.size() > 0 ? function.params.size() - 1 : 0,
                  HirExprId{});
              std::vector<bool> seen(args.size(), false);
              bool named_ok = true;
              for (std::size_t i = 0; i < call.args.size(); ++i) {
                if (i >= call.arg_names.size() || !call.arg_names[i].valid()) continue;
                const std::string_view name = interner_.view(call.arg_names[i]);
                std::optional<std::size_t> slot;
                for (std::size_t p = 0; p + 1 < function.params.size(); ++p) {
                  if (interner_.view(
                          function.locals[function.params[p + 1].value()].name) == name) {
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
                        std::to_string(function.params.size() - 1) +
                        " argument(s), got " + std::to_string(call.args.size()));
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
            return finish(add(struct_type,
                              hir::HirConstruct{*ctor_id, std::move(args)}));
          }
        }
      }
      if (!callee) {
        if (const auto type = peek_type(interner_.view(callee_name));
            type.has_value() && types_.is_union(*type)) {
          return finish(build_union_construction(*type, call, expr.span));
        }
        if (find_local(callee_name)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "called value is not a function or delegate");
        } else {
          error(expr.span, DiagId::SemaUnknownName,
                "unknown function '" + std::string(interner_.view(callee_name)) + "'");
        }
        return make_error(expr.span);
      }
      const hir::HirFunction& function = unit_.function(*callee);
      if (function.is_extern && unsafe_depth_ == 0) {
        error(expr.span, DiagId::SemaUnsafeRequired,
              "calling an extern function requires an 'unsafe' block");
      }
      {
        const std::string_view raw_name = interner_.view(function.name);
        std::string display_name(raw_name);
        const std::size_t ext = raw_name.find(".__iface_ext_");
        if (ext != std::string_view::npos) {
          display_name = std::string(raw_name.substr(0, ext));
        }
        const bool instance_method =
            !function.params.empty() &&
            interner_.view(function.locals[function.params[0].value()].name) == "this";
        const std::size_t expected_args =
            function.params.size() - (instance_method ? 1 : 0);
        const std::size_t got_args = call.args.size() + (instance_method ? 1 : 0);
        if ((!function.is_variadic && got_args > function.params.size()) ||
            (function.is_variadic && got_args < function.params.size())) {
          error(expr.span, DiagId::SemaArgumentCount,
                "method '" + display_name + "' expects " +
                    std::to_string(expected_args) + " argument(s), got " +
                    std::to_string(call.args.size()));
        }
      }
      // Building arguments may instantiate generic functions and reallocate the function
      // table, so capture the signature facts first.
      const TypeId call_result = function.return_type;
      const bool call_returns_ref = function.returns_ref;
      std::vector<TypeId> param_types;
      std::vector<hir::ParamMode> param_modes;
      param_types.reserve(function.params.size());
      param_modes.reserve(function.params.size());
      for (LocalId param : function.params) {
        param_types.push_back(function.locals[param.value()].type);
        param_modes.push_back(function.locals[param.value()].mode);
      }
      std::vector<HirExprId> args;
      if (generic_resolved) {
        args = std::move(generic_args);
      } else {
        for (std::size_t i = 0; i < call.args.size(); ++i) {
          const TypeId expected_arg =
              i < param_types.size() ? param_types[i] : types_.error_type();
          const hir::ParamMode mode =
              i < param_modes.size() ? param_modes[i] : hir::ParamMode::Value;
          const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                        expr.span, false, mode};
          const HirExprId arg = materialize_copy(
              build_argument(*call.args[i], parameter, expr.span), expr.span);
          if (function.is_variadic && i >= param_types.size()) {
            const TypeId arg_type = unit_.expr(arg).type;
            if (!types_.is_error(arg_type) && !c_abi_compatible(arg_type)) {
              if (type_contains_safe_function_pointer(arg_type)) {
                error(call.args[i]->span, DiagId::CAbiType,
                      "variadic argument type is not C-compatible: C function pointer "
                      "types must be declared 'unsafe (...)' (S17.3.R01.8)");
              } else {
                error(call.args[i]->span, DiagId::SemaTypeMismatch,
                      "variadic argument type is not C-compatible");
              }
            }
          }
          args.push_back(arg);
        }
      }
      if (!generic_resolved && !function.is_variadic) {
        fill_default_arguments(*callee, args, expr.span);
      }
      note_call_arguments(*callee, 0, args, expr.span);
      HirExprId call_expr = add(call_result, hir::HirCall{*callee, std::move(args)});
      if (call_returns_ref && !want_ref_pointer) call_expr = read_ref_result(call_expr, expr.span);
      return finish(call_expr);
  }
}
std::optional<std::vector<TypeId>> HirBuilder::infer_generic_construction_types(
    const ast::StructDecl& declaration, const std::vector<ast::Expr*>& args, Span span) {
  std::vector<InternedString> type_params;
  for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
    if (i < declaration.value_params.size() && declaration.value_params[i]) continue;
    type_params.push_back(declaration.type_params[i]);
  }
  if (type_params.empty()) return std::nullopt;
  const std::string name(interner_.view(declaration.name));
  std::vector<const ast::TypeExpr*> patterns;
  bool has_ctor = false;
  for (const ast::FuncDecl* method : declaration.methods) {
    if (method == nullptr || !method->is_constructor) continue;
    has_ctor = true;
    if (method->params.size() != args.size()) continue;
    for (const ast::Param& param : method->params) patterns.push_back(param.type);
    break;
  }
  if (!has_ctor && !declaration.is_class) {
    for (const ast::FieldDecl& field : declaration.fields) {
      if (field.is_anonymous_union) continue;
      patterns.push_back(field.type);
    }
  }
  if (patterns.empty()) {
    error(span, DiagId::SemaTypeMismatch,
          "cannot infer the type argument(s) for generic type '" + name +
              "'; write them explicitly (`" + name + "<...>(...)`)");
    return std::nullopt;
  }
  std::unordered_map<InternedString, TypeId> bound;
  bool conflict = false;
  const auto bind_pattern = [&](const auto& self, const ast::TypeExpr* pattern,
                                TypeId actual) -> void {
    if (pattern == nullptr || conflict || types_.is_error(actual)) return;
    switch (pattern->kind) {
      case ast::NodeKind::NamedType: {
        const auto& named = static_cast<const ast::NamedType&>(*pattern);
        if (std::find(type_params.begin(), type_params.end(), named.name) ==
            type_params.end()) {
          return;
        }
        if (types_.is_void(actual) || types_.is_null(actual)) return;
        const TypeId concrete = types_.unqualified(actual);
        const auto found = bound.find(named.name);
        if (found == bound.end()) {
          bound.emplace(named.name, concrete);
        } else if (types_.unqualified(found->second) != concrete) {
          conflict = true;
        }
        return;
      }
      case ast::NodeKind::GenericType: {
        const auto& generic = static_cast<const ast::GenericType&>(*pattern);
        const std::string_view pattern_name = interner_.view(generic.name);
        const TypeId actual_base = types_.unqualified(actual);
        if (const auto instance = generic_instance_args_.find(actual_base.value());
            instance != generic_instance_args_.end() &&
            instance->second.name == pattern_name) {
          for (std::size_t i = 0;
               i < generic.args.size() && i < instance->second.type_arguments.size(); ++i) {
            self(self, generic.args[i], instance->second.type_arguments[i]);
          }
          return;
        }
        if (!types_.is_variant(actual_base)) return;
        const TypeInfo& info = types_.info(actual_base);
        const auto payload = [&](std::string_view alternative) -> std::optional<TypeId> {
          for (const VariantAlt& alt : info.alternatives) {
            if (alt.name == alternative && !alt.payload.empty()) return alt.payload[0];
          }
          return std::nullopt;
        };
        if (pattern_name == "Option" && generic.args.size() == 1) {
          if (const auto some = payload("Some"); some.has_value()) {
            self(self, generic.args[0], *some);
          }
        } else if (pattern_name == "Result" && generic.args.size() == 2) {
          if (const auto ok = payload("Ok"); ok.has_value()) {
            self(self, generic.args[0], *ok);
          }
          if (const auto err = payload("Err"); err.has_value()) {
            self(self, generic.args[1], *err);
          }
        }
        return;
      }
      case ast::NodeKind::PointerType: {
        if (types_.is_pointer(actual) || types_.kind(actual) == TypeKind::Array) {
          self(self, static_cast<const ast::PointerType&>(*pattern).element,
               types_.info(types_.unqualified(actual)).element);
        }
        return;
      }
      case ast::NodeKind::ArrayType: {
        const auto& array = static_cast<const ast::ArrayType&>(*pattern);
        const bool matches =
            array.length != nullptr
                ? types_.kind(types_.unqualified(actual)) == TypeKind::Array
                : types_.is_dynamic_array(actual);
        if (matches) {
          self(self, array.element, types_.info(types_.unqualified(actual)).element);
        }
        return;
      }
      case ast::NodeKind::FunctionType: {
        const auto& function = static_cast<const ast::FunctionType&>(*pattern);
        const TypeId actual_base = types_.unqualified(actual);
        if (!types_.is_delegate(actual_base) &&
            !types_.is_function_pointer(actual_base)) {
          return;
        }
        const TypeInfo& info = types_.info(actual_base);
        for (std::size_t i = 0; i < function.params.size() && i < info.fields.size(); ++i) {
          self(self, function.params[i], info.fields[i].type);
        }
        if (function.return_type != nullptr) {
          self(self, function.return_type, info.element);
        }
        return;
      }
      default: return;
    }
  };
  for (std::size_t i = 0; i < patterns.size() && i < args.size(); ++i) {
    if (args[i] == nullptr) continue;
    const auto actual = infer_expr_type(*args[i]);
    if (!actual.has_value()) continue;
    bind_pattern(bind_pattern, patterns[i], *actual);
  }
  if (conflict) {
    error(span, DiagId::SemaTypeMismatch,
          "conflicting argument types for generic type '" + name +
              "'; write the type argument(s) explicitly (`" + name + "<...>(...)`)");
    return std::nullopt;
  }
  std::vector<TypeId> explicit_types;
  explicit_types.reserve(type_params.size());
  for (InternedString parameter : type_params) {
    const auto found = bound.find(parameter);
    if (found == bound.end()) {
      error(span, DiagId::SemaTypeMismatch,
            "cannot infer the type argument `" + std::string(interner_.view(parameter)) +
                "` for generic type '" + name + "'; write it explicitly (`" + name +
                "<...>(...)`)");
      return std::nullopt;
    }
    explicit_types.push_back(found->second);
  }
  return explicit_types;
}

HirExprId HirBuilder::build_generic_struct_value(TypeId struct_type, const ast::CallExpr& call,
                                                Span span) {
  const TypeInfo& info = types_.info(struct_type);
  bool any_named = false;
  bool any_positional = false;
  for (std::size_t i = 0; i < call.args.size(); ++i) {
    const bool named_arg = i < call.arg_names.size() && call.arg_names[i].valid();
    any_named = any_named || named_arg;
    any_positional = any_positional || !named_arg;
  }
  if (any_named && any_positional) {
    error(span, DiagId::NamedArgMismatch,
          "named arguments cannot be mixed with positional arguments");
  }
  if (!has_user_constructor(struct_type)) {
    if (call.args.empty()) return default_value(struct_type, span);
    return build_struct_aggregate_construction(struct_type, call, span, any_named);
  }
  const std::optional<FuncId> ctor_id =
      select_constructor(struct_type, call.args, call.arg_names, any_named, span);
  if (!ctor_id.has_value()) return make_error(span);
  if (ctor_private_by_id_[ctor_id->value()] && current_method_owner_ != struct_type) {
    error(span, DiagId::SemaPrivateAccess,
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
        error(span, DiagId::SemaArgumentCount,
              "constructor for '" + std::string(info.name) +
                  "' has no unique parameter named '" + std::string(name) + "'");
        named_ok = false;
        continue;
      }
      seen[*slot] = true;
      const hir::HirLocal& parameter = function.locals[function.params[*slot + 1].value()];
      args[*slot] = materialize_copy(build_argument(*call.args[i], parameter, span), span);
    }
    if (std::find(seen.begin(), seen.end(), false) != seen.end() ||
        call.args.size() != args.size()) {
      error(span, DiagId::NamedArgMismatch,
            "constructor named arguments must cover every parameter");
      named_ok = false;
    }
    if (!named_ok) return make_error(span);
    note_call_arguments(*ctor_id, 1, args, span);
    return unit_.add_expr(struct_type, span, hir::HirConstruct{*ctor_id, std::move(args)});
  }
  if (call.args.size() + 1 != function.params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "constructor for '" + std::string(info.name) + "' expects " +
              std::to_string(function.params.size() - 1) + " argument(s), got " +
              std::to_string(call.args.size()));
  }
  std::vector<HirExprId> args;
  args.reserve(call.args.size());
  for (std::size_t i = 0; i < call.args.size(); ++i) {
    if (i + 1 < function.params.size()) {
      const hir::HirLocal& parameter = function.locals[function.params[i + 1].value()];
      args.push_back(materialize_copy(build_argument(*call.args[i], parameter, span), span));
    } else {
      args.push_back(build_expr(*call.args[i], types_.error_type()));
    }
  }
  note_call_arguments(*ctor_id, 1, args, span);
  return unit_.add_expr(struct_type, span, hir::HirConstruct{*ctor_id, std::move(args)});
}

}  // namespace muc
