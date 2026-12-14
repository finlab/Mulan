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

HirExprId HirBuilder::build_union_construction(TypeId type, const ast::CallExpr& call,
                                               Span span) {
  if (call.args.empty()) return zero_expr(type, span);
  if (call.args.size() > 1) {
    error(span, DiagId::SemaTypeMismatch,
          "a union construction may set at most one member");
    return make_error(span);
  }
  const TypeInfo& info = types_.info(type);
  if (info.fields.empty()) {
    error(span, DiagId::SemaTypeMismatch, "union has no members to initialize");
    return make_error(span);
  }
  std::uint32_t member = 0;
  const bool named = !call.arg_names.empty() && call.arg_names[0].valid();
  if (named) {
    const std::string_view name = interner_.view(call.arg_names[0]);
    bool found = false;
    for (std::size_t i = 0; i < info.fields.size(); ++i) {
      if (info.fields[i].name == name) {
        member = static_cast<std::uint32_t>(i);
        found = true;
        break;
      }
    }
    if (!found) {
      error(span, DiagId::SemaUnknownName,
            "union '" + std::string(info.name) + "' has no member '" +
                std::string(name) + "'");
      return make_error(span);
    }
  }
  const TypeId member_type = info.fields[member].type;
  return unit_.add_expr(
      type, span, hir::HirUnionLiteral{member, build_expr(*call.args[0], member_type)});
}

HirExprId HirBuilder::build_struct_aggregate_construction(TypeId struct_type,
                                                          const ast::CallExpr& call,
                                                          Span span, bool any_named) {
  const TypeInfo& info = types_.info(struct_type);
  if (call.args.size() > info.fields.size()) {
    error(span, DiagId::SemaArgumentCount,
          "'" + std::string(info.name) + "' has " +
              std::to_string(info.fields.size()) + " field(s), got " +
              std::to_string(call.args.size()) + " value(s)");
  }
  std::vector<HirExprId> values;
  values.reserve(info.fields.size());
  if (any_named) {
    values.assign(info.fields.size(), HirExprId{});
    std::vector<bool> seen(info.fields.size(), false);
    for (std::size_t i = 0; i < call.args.size(); ++i) {
      if (i >= call.arg_names.size() || !call.arg_names[i].valid()) continue;
      const std::string_view name = interner_.view(call.arg_names[i]);
      std::optional<std::size_t> slot;
      for (std::size_t f = 0; f < info.fields.size(); ++f) {
        if (info.fields[f].name == std::string(name)) {
          slot = f;
          break;
        }
      }
      if (!slot.has_value() || seen[*slot]) {
        error(span, DiagId::SemaArgumentCount,
              "'" + std::string(info.name) + "' has no unique field named '" +
                  std::string(name) + "'");
        continue;
      }
      seen[*slot] = true;
      if (info.fields[*slot].is_private && current_method_owner_ != struct_type) {
        error(span, DiagId::SemaPrivateAccess,
              "field '" + info.fields[*slot].name + "' of '" + info.name +
                  "' is private");
      }
      values[*slot] = build_expr(*call.args[i], info.fields[*slot].type);
    }
    for (std::size_t f = 0; f < info.fields.size(); ++f) {
      if (values[f].valid()) continue;
      error(span, DiagId::SemaArgumentCount,
            "missing named initializer for field '" + info.fields[f].name + "'");
      values[f] = zero_expr(info.fields[f].type, span);
    }
    return unit_.add_expr(struct_type, span, hir::HirStructLiteral{std::move(values)});
  }
  const ast::StructDecl* declaration = nullptr;
  for (const auto& [type, decl] : declared_structs_) {
    if (type == struct_type) {
      declaration = decl;
      break;
    }
  }
  if (declaration == nullptr) {
    if (const auto found = generic_instance_decls_.find(struct_type.value());
        found != generic_instance_decls_.end()) {
      declaration = found->second;
    }
  }
  for (std::size_t i = 0; i < info.fields.size(); ++i) {
    if (info.fields[i].is_private && current_method_owner_ != struct_type) {
      error(span, DiagId::SemaPrivateAccess,
            "field '" + info.fields[i].name + "' of '" + info.name + "' is private");
    }
    const TypeId field_type = info.fields[i].type;
    if (i < call.args.size()) {
      values.push_back(build_expr(*call.args[i], field_type));
    } else {
      const bool has_default =
          declaration != nullptr && i < declaration->fields.size() &&
          declaration->fields[i].default_init != nullptr;
      if (info.fields[i].is_const && !has_default) {
        error(span, DiagId::SemaMissingInitializer,
              "const field '" + info.fields[i].name + "' must be initialized");
      }
      values.push_back(default_field_value(field_type, span));
    }
  }
  return unit_.add_expr(struct_type, span, hir::HirStructLiteral{std::move(values)});
}

HirExprId HirBuilder::build_identifier_call_expression(const ast::CallExpr& call, const ast::Expr& expr, TypeId expected, bool want_ref_pointer) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  {
      if (call.callee->kind == ast::NodeKind::Identifier && types_.valid(expected) &&
          types_.is_variant(expected)) {
        const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
        const std::string_view callee_name = interner_.view(callee.name);
        // S03.4.R02.3: the target type is known, so any alternative may be written bare.
        if (const auto alt = variant_alt(expected, callee_name); alt.has_value() &&
            types_.info(expected).alternatives[*alt].payload.size() == call.args.size()) {
          std::vector<HirExprId> args;
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            args.push_back(build_expr(
                *call.args[i],
                types_.info(expected).alternatives[*alt].payload[i]));
          }
          return finish(
              add(expected, hir::HirVariantConstruct{*alt, std::move(args)}));
        }
      }
  }
  {
      const auto& callee_name = static_cast<const ast::IdentifierExpr&>(*call.callee).name;
      std::optional<TypeId> named = peek_type(interner_.view(callee_name));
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
        if (!type_has_default(variant_type, default_seen)) {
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
      if (named.has_value() &&
          (types_.is_struct(*named) || types_.is_class(*named) ||
           types_.is_union(*named))) {
        const TypeId struct_type = *named;
        if (types_.is_union(struct_type)) {
          // S04.1.R02.3: `U()`, `U(expr)`, and `U(name = expr)` are value-type
          // construction expressions (at most one member).
          return finish(build_union_construction(struct_type, call, expr.span));
        }
        if (types_.is_class(struct_type) &&
            !builtin_error_class(interner_.view(callee_name)).has_value()) {
          // S04.1.R02.1: class objects are created only with `new C` / `new C(...)`.
          error(expr.span, DiagId::SemaUnsupported,
                "class '" + type_name(struct_type) +
                    "' cannot be constructed with '" + type_name(struct_type) +
                    "(...)'; use 'new " + type_name(struct_type) + "'");
          return make_error(expr.span);
        }
        const TypeInfo& info = types_.info(struct_type);
        bool has_ctor = ctor_lists_.contains(struct_type.value());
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
          error(expr.span, DiagId::SemaArgumentCount,
                "named arguments cannot be mixed with positional arguments");
        }
        if (has_ctor) {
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
                continue;
              }
              seen[*slot] = true;
              const hir::HirLocal& parameter =
                  function.locals[function.params[*slot + 1].value()];
              args[*slot] = build_argument(*call.args[i], parameter, expr.span);
            }
            if (args.size() != call.args.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "constructor named arguments must cover every parameter");
            }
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
              args.push_back(build_argument(*call.args[i], parameter, expr.span));
            } else {
              args.push_back(build_expr(*call.args[i], types_.error_type()));
            }
          }
          note_call_arguments(*ctor_id, 1, args, expr.span);
          return finish(add(struct_type, hir::HirConstruct{*ctor_id, std::move(args)}));
        }

        return finish(build_struct_aggregate_construction(struct_type, call, expr.span,
                                                          any_named));
      }

      if (call.type_args.empty()) {
        const auto local = find_local(callee_name);
        if (local.has_value() &&
            (types_.is_function_pointer(current_->locals[local->value()].type) ||
             types_.is_delegate(current_->locals[local->value()].type))) {
          const TypeInfo& signature =
              types_.info(current_->locals[local->value()].type);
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
          std::vector<HirExprId> args;
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            const TypeId expected = i < signature.fields.size()
                                        ? signature.fields[i].type
                                        : types_.error_type();
            args.push_back(build_expr(*call.args[i], expected));
          }
          const HirExprId callee_value = unit_.add_expr(
              current_->locals[local->value()].type, expr.span,
              hir::HirPlaceRead{hir::HirPlace{*local, {}}});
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
            std::vector<HirExprId> args;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              const TypeId expected = i < signature.fields.size()
                                          ? signature.fields[i].type
                                          : types_.error_type();
              args.push_back(build_expr(*call.args[i], expected));
            }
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
        const auto* generic =
            choose_generic_function(candidates, call, expr.span, generic_name);
        if (generic == nullptr && !candidates.empty()) return make_error(expr.span);
        if (generic != nullptr) {
          std::vector<HirExprId> explicit_args;
          if (auto instance = resolve_generic_call(*generic, callee_name, call,
                                                   expr.span, explicit_args,
                                                   &explicit_types, expected)) {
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
        if (const auto generic = generic_decls_.find(generic_name);
            generic != generic_decls_.end()) {
          const TypeId instance =
              instantiate_generic_class(generic->second, explicit_types, {}, expr.span);
          if (types_.is_error(instance)) return make_error(expr.span);
          const bool is_class = generic->second.declaration->is_class;
          bool any_named = false;
          bool any_positional = false;
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            const bool named_arg =
                i < call.arg_names.size() && call.arg_names[i].valid();
            any_named = any_named || named_arg;
            any_positional = any_positional || !named_arg;
          }
          if (any_named && any_positional) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "named arguments cannot be mixed with positional arguments");
          }
          const auto ctor = ctor_ids_.find(instance.value());
          if (ctor == ctor_ids_.end()) {
            if (!is_class && call.args.empty()) {
              return finish(zero_expr(instance, expr.span));
            }
            if (!is_class) {
              return finish(build_struct_aggregate_construction(instance, call, expr.span,
                                                                any_named));
            }
            error(expr.span, DiagId::SemaUnsupported,
                  "'" + type_name(instance) +
                      "' must declare a constructor before construction");
            return make_error(expr.span);
          }
          const hir::HirFunction& constructor = unit_.function(ctor->second);
          if (!is_class && any_named) {
            const std::size_t param_count =
                constructor.params.size() > 0 ? constructor.params.size() - 1 : 0;
            std::vector<HirExprId> args(param_count, HirExprId{});
            std::vector<bool> seen(param_count, false);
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
                continue;
              }
              seen[*slot] = true;
              const hir::HirLocal& parameter =
                  constructor.locals[constructor.params[*slot + 1].value()];
              args[*slot] = build_argument(*call.args[i], parameter, expr.span);
            }
            for (std::size_t p = 0; p < param_count; ++p) {
              if (args[p].valid()) continue;
              const hir::HirLocal& parameter =
                  constructor.locals[constructor.params[p + 1].value()];
              error(expr.span, DiagId::SemaArgumentCount,
                    "missing named initializer for parameter '" +
                        std::string(interner_.view(parameter.name)) + "'");
              args[p] = zero_expr(parameter.type, expr.span);
            }
            note_call_arguments(ctor->second, 1, args, expr.span);
            return finish(add(instance,
                              hir::HirConstruct{ctor->second, std::move(args)}));
          }
          if (call.args.size() + 1 != constructor.params.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "constructor for '" + type_name(instance) + "' expects " +
                      std::to_string(constructor.params.size() - 1) +
                      " argument(s), got " + std::to_string(call.args.size()));
          }
          std::vector<HirExprId> args;
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            const TypeId expected_arg =
                i + 1 < constructor.params.size()
                    ? constructor.locals[constructor.params[i + 1].value()].type
                    : types_.error_type();
            args.push_back(materialize_copy(build_expr(*call.args[i], expected_arg), expr.span));
          }
          note_call_arguments(ctor->second, 1, args, expr.span);
          return finish(add(instance,
                            hir::HirConstruct{ctor->second, std::move(args)}));
        }
        if (const auto generic = generic_union_decls_.find(generic_name);
            generic != generic_union_decls_.end()) {
          const TypeId instance =
              instantiate_generic_union(generic->second, explicit_types, {}, expr.span);
          if (types_.is_error(instance)) return make_error(expr.span);
          return finish(build_union_construction(instance, call, expr.span));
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
        const auto* generic = choose_generic_function(
            candidates, call, expr.span, interner_.view(callee_name));
        if (generic == nullptr && !candidates.empty()) return make_error(expr.span);
        if (generic != nullptr) {
          if (auto instance = resolve_generic_call(*generic, callee_name, call,
                                                   expr.span, generic_args, nullptr,
                                                   expected)) {
            callee = instance;
            generic_resolved = true;
          } else if (rejected_callee.has_value()) {
            // Generic inference already reported why no candidate fits.
            return make_error(expr.span);
          }
        }
      }
      if (!callee && current_this_.valid()) {
        // Unqualified `method(...)` inside a method calls the method on `this`.
        const MethodResolution this_method =
            resolve_method(current_method_owner_, callee_name);
        if (this_method.ambiguous) {
          error(expr.span, DiagId::SemaDuplicateName,
                "ambiguous extension method '" +
                    std::string(interner_.view(callee_name)) + "' for '" +
                    std::string(types_.name(current_method_owner_)) + "'");
          return make_error(expr.span);
        }
        if (!this_method.found && this_method.has_invisible) {
          error(expr.span, DiagId::SemaUnknownName,
                "extension method '" + std::string(interner_.view(callee_name)) +
                    "' is not visible; add 'use " +
                    std::string(programs_[this_method.invisible_unit]->unit_name) + ";'");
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
              false);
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
                call.type_args.empty() ? nullptr : &explicit_types);
            if (!instance.has_value()) return make_error(expr.span);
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
          args.push_back(unit_.add_expr(param_types[0], expr.span,
                                        hir::HirPlaceRead{hir::HirPlace{current_this_, {}}}));
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            const TypeId expected_arg =
                i + 1 < param_types.size() ? param_types[i + 1] : types_.error_type();
            const hir::ParamMode mode =
                i + 1 < param_modes.size() ? param_modes[i + 1] : hir::ParamMode::Value;
            const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                          expr.span, false, mode};
            args.push_back(build_argument(*call.args[i], parameter, expr.span));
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
          return finish(zero_expr(binding->second, expr.span));
        }
      }
      if (!callee && call.type_args.empty() && expected.valid() &&
          !types_.is_error(expected)) {
        const TypeId target = types_.unqualified(expected);
        if (const auto args = generic_instance_args_.find(target.value());
            args != generic_instance_args_.end()) {
          const auto generic = generic_decls_.find(args->second.name);
          if (generic != generic_decls_.end() &&
              !generic->second.declaration->is_class) {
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
              error(expr.span, DiagId::SemaArgumentCount,
                    "named arguments cannot be mixed with positional arguments");
            }
            if (!ctor_lists_.contains(struct_type.value())) {
              if (call.args.empty()) return finish(zero_expr(struct_type, expr.span));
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
                  continue;
                }
                seen[*slot] = true;
                const hir::HirLocal& parameter =
                    function.locals[function.params[*slot + 1].value()];
                args[*slot] = build_argument(*call.args[i], parameter, expr.span);
              }
              if (args.size() != call.args.size()) {
                error(expr.span, DiagId::SemaArgumentCount,
                      "constructor named arguments must cover every parameter");
              }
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
                args.push_back(build_argument(*call.args[i], parameter, expr.span));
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
      if ((!function.is_variadic && call.args.size() > function.params.size()) ||
          (function.is_variadic && call.args.size() < function.params.size())) {
        error(expr.span, DiagId::SemaArgumentCount,
              "function '" + std::string(interner_.view(function.name)) + "' expects " +
                  std::to_string(function.params.size()) + " argument(s), got " +
                  std::to_string(call.args.size()));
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
          args.push_back(materialize_copy(build_argument(*call.args[i], parameter, expr.span),
                                          expr.span));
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
}  // namespace muc
