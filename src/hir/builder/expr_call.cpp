// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      call lowering: name resolution, construction, and method calls through fields
// not:       identifier calls (expr_call_name.cpp) and non-call expressions
// pass:      sema → hir
// concept:   call expressions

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

namespace {

struct SpawnCallableGuard {
  HirBuilder* builder;
  bool active = false;
  explicit SpawnCallableGuard(HirBuilder* value) : builder(value) {}
  SpawnCallableGuard(const SpawnCallableGuard&) = delete;
  SpawnCallableGuard& operator=(const SpawnCallableGuard&) = delete;
  void enable() {
    if (active) return;
    active = true;
    builder->begin_spawn_callable_check();
  }
  ~SpawnCallableGuard() {
    if (active) builder->end_spawn_callable_check();
  }
};

}  // namespace

HirExprId HirBuilder::build_call_expression(const ast::CallExpr& call, const ast::Expr& expr, TypeId expected, bool want_ref_pointer) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  {
      if (const auto kind = builtin_call_kind(call); kind.has_value()) {
        if (*kind == BuiltinKind::ConstructAt) {
          return build_builtin_construct_at(call, expr.span);
        }
        if (*kind == BuiltinKind::ArrayFromBlock) {
          return build_builtin_array_from_block(call, expr.span);
        }
        if (*kind == BuiltinKind::TaskGroupSpawn) {
          return finish(build_builtin_task_group_spawn(call, expr.span));
        }
        if (*kind == BuiltinKind::ThreadSpawnRaw) {
          return finish(build_builtin_thread_spawn_raw(call, expr.span));
        }
        if (*kind == BuiltinKind::FiberSpawnRaw) {
          return finish(build_builtin_fiber_spawn_raw(call, expr.span));
        }
        if (*kind == BuiltinKind::FiberBlockingSpawnRaw) {
          return finish(build_builtin_fiber_blocking_spawn_raw(call, expr.span));
        }
        if (*kind != BuiltinKind::Assert && *kind != BuiltinKind::DebugAssert &&
            *kind != BuiltinKind::DestroyAt) {
          return finish(build_builtin_atomic(call, *kind, expr.span));
        }
        error(expr.span, DiagId::AssertAsValue,
              *kind == BuiltinKind::DestroyAt
                  ? "'destroy_at' cannot be used as a value"
                  : "'assert'/'debug_assert' cannot be used as a value");
        return make_error(expr.span);
      }
      if (is_embed_call(call)) return finish(build_embed_call(call, expected, expr.span));
      if (auto define = build_define_call(call); define.has_value()) return finish(*define);
      bool uses_named_args = false;
      for (InternedString name : call.arg_names) {
        uses_named_args = uses_named_args || name.valid();
      }
      if (uses_named_args) {
        bool construction = false;
        if (call.callee->kind == ast::NodeKind::Identifier) {
          const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
          if (const auto type = peek_type(interner_.view(callee.name));
              type.has_value() &&
              (types_.is_struct(*type) || types_.is_class(*type) ||
               types_.is_union(*type))) {
            construction = true;
          }
          const std::string generic_name(interner_.view(callee.name));
          // `B<T>(field = expr)` names aggregate fields of a generic struct.
          if (!construction) {
            const std::vector<GenericDecl> candidates =
                preferred_generic_classes(generic_name);
            if (!candidates.empty() &&
                !candidates.front().declaration->is_class) {
              construction = true;
            }
          }
          // `Slot<int>(value = expr)` names members of a generic union instance.
          if (!construction && generic_union_decls_.contains(generic_name)) {
            construction = true;
          }
        }
        if (!construction && call.callee->kind == ast::NodeKind::Field) {
          // A unit-qualified aggregate construction: `u3.PS(x = 1)` / `u3.PS<int>(...)`.
          std::vector<std::string> segments;
          const ast::Expr* cursor = call.callee;
          bool flat = true;
          while (cursor != nullptr && cursor->kind == ast::NodeKind::Field) {
            const auto& field = static_cast<const ast::FieldExpr&>(*cursor);
            if (field.arrow) {
              flat = false;
              break;
            }
            segments.insert(segments.begin(), std::string(interner_.view(field.field)));
            cursor = field.base;
          }
          if (flat && cursor != nullptr && cursor->kind == ast::NodeKind::Identifier) {
            const auto& root = static_cast<const ast::IdentifierExpr&>(*cursor);
            if (!find_local(root.name).has_value()) {
              segments.insert(segments.begin(), std::string(interner_.view(root.name)));
            } else {
              flat = false;
            }
          } else {
            flat = false;
          }
          if (flat && segments.size() >= 2) {
            std::string prefix;
            for (std::size_t i = 0; i + 1 < segments.size(); ++i) {
              if (!prefix.empty()) prefix += ".";
              prefix += segments[i];
            }
            const UnitPrefixResolution resolved = resolve_unit_prefix(prefix);
            if (resolved.status == UnitPrefixResolution::Status::Found) {
              const InternedString last = interner_.intern(segments.back());
              if (const auto found = type_symbols_.find(last);
                  found != type_symbols_.end()) {
                for (const TypeSymbol& symbol : found->second) {
                  if (symbol.unit != resolved.unit) continue;
                  if (types_.is_struct(symbol.type) || types_.is_union(symbol.type) ||
                      types_.is_variant(symbol.type)) {
                    construction = true;
                    break;
                  }
                }
              }
              for (const GenericDecl& candidate :
                   preferred_generic_classes(std::string(interner_.view(last)))) {
                if (candidate.unit == resolved.unit && !candidate.declaration->is_class) {
                  construction = true;
                  break;
                }
              }
            }
          }
        }
        if (!construction) {
          error(expr.span, DiagId::NamedArgNonCtor,
                "named arguments are only allowed in struct/class/union construction");
        }
      }
      if (call.callee != nullptr && call.callee->kind == ast::NodeKind::TypeName) {
        const auto& type_name = static_cast<const ast::TypeNameExpr&>(*call.callee);
        const TypeId type = type_name.type != nullptr ? lower_type(*type_name.type)
                                                      : types_.error_type();
        if (types_.is_error(type)) return make_error(expr.span);
        if (types_.is_class(type)) {
          error(expr.span, DiagId::ClassCtorSyntax,
                "class '" + this->type_name(type) + "' cannot be constructed with '" +
                    this->type_name(type) + "(...)'; use 'new " + this->type_name(type) + "'");
          return make_error(expr.span);
        }
        if (!call.args.empty() || !call.arg_names.empty()) {
          error(expr.span, DiagId::SemaArgumentCount,
                "default construction of '" + this->type_name(type) +
                    "' takes no arguments");
          return make_error(expr.span);
        }
        const TypeId base = types_.unqualified(type);
        if (types_.is_void(base) || types_.is_elements(base) ||
            types_.is_dynamic_array(base) || types_.is_interface_value(base)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "'" + this->type_name(type) + "()' has no default construction");
          return make_error(expr.span);
        }
        return finish(default_value(type, expr.span));
      }
      if (call.callee != nullptr &&
          call.callee->kind != ast::NodeKind::Identifier &&
          call.callee->kind != ast::NodeKind::Field) {
        const HirExprId callee_value = build_expr(*call.callee, TypeId{});
        const TypeId callee_type = unit_.expr(callee_value).type;
        if (!types_.is_function_pointer(callee_type) &&
            !types_.is_delegate(callee_type)) {
          error(expr.span, DiagId::SemaUnsupported,
                "only direct function calls are implemented yet");
          return make_error(expr.span);
        }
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
  if (call.callee->kind == ast::NodeKind::Field) {
    return build_field_call_expression(call, expr, expected, want_ref_pointer);
  }
      if (call.callee->kind != ast::NodeKind::Identifier) {
        error(expr.span, DiagId::SemaUnsupported, "only direct function calls are implemented yet");
        return make_error(expr.span);
      }
  return build_identifier_call_expression(call, expr, expected, want_ref_pointer);
  }
}

HirExprId HirBuilder::build_field_call_expression(const ast::CallExpr& call, const ast::Expr& expr, TypeId expected, bool want_ref_pointer, bool promoted_receiver) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  {
      if (call.callee != nullptr && call.callee->kind == ast::NodeKind::Field) {
        std::vector<std::string> segments;
        const ast::Expr* cursor = call.callee;
        bool flat = true;
        while (cursor != nullptr && cursor->kind == ast::NodeKind::Field) {
          const auto& field = static_cast<const ast::FieldExpr&>(*cursor);
          if (field.arrow) {
            flat = false;
            break;
          }
          segments.insert(segments.begin(), std::string(interner_.view(field.field)));
          cursor = field.base;
        }
        if (flat && cursor != nullptr && cursor->kind == ast::NodeKind::Identifier) {
          segments.insert(segments.begin(),
                          std::string(interner_.view(
                              static_cast<const ast::IdentifierExpr&>(*cursor).name)));
        } else {
          flat = false;
        }
        if (flat && segments.size() >= 2) {
          // A local variable shadows a same-named unit in member access.
          bool shadowed_by_local = false;
          if (cursor != nullptr && cursor->kind == ast::NodeKind::Identifier) {
            shadowed_by_local =
                find_local(static_cast<const ast::IdentifierExpr&>(*cursor).name)
                    .has_value();
          }
          std::string prefix;
          for (std::size_t i = 0; i + 1 < segments.size(); ++i) {
            if (!prefix.empty()) prefix += ".";
            prefix += segments[i];
          }
          if (!shadowed_by_local) {
            UnitPrefixResolution resolved = resolve_unit_prefix(prefix);
            if (resolved.status != UnitPrefixResolution::Status::Found &&
                resolved.status != UnitPrefixResolution::Status::NotUnit) {
              report_unit_prefix_error(resolved, prefix, expr.span);
              return make_error(expr.span);
            }
            if (resolved.status == UnitPrefixResolution::Status::Found) {
            const std::uint32_t unit_index = resolved.unit;
            const std::string unit_full_name = resolved.full_name;
            const InternedString callee_name = interner_.intern(segments.back());
            const std::vector<FuncId> qualified =
                find_qualified_functions(unit_index, callee_name);
            std::vector<const GenericFuncDecl*> qualified_generics;
            for (const GenericFuncDecl* candidate :
                 find_generic_functions(std::string(interner_.view(callee_name)))) {
              if (candidate->unit != unit_index) continue;
              if (candidate->visibility == ast::Visibility::Private) continue;
              if (candidate->visibility == ast::Visibility::Internal &&
                  unit_library(unit_full_name) !=
                      unit_library(programs_[current_unit_]->unit_name)) {
                continue;
              }
              qualified_generics.push_back(candidate);
            }
            std::optional<FuncId> callee;
            if (!qualified.empty()) {
              std::vector<FuncId> viable;
              for (FuncId candidate : qualified) {
                if (function_accepts_arguments(candidate, call.args)) {
                  viable.push_back(candidate);
                }
              }
              if (viable.size() == 1) {
                callee = viable.front();
              } else if (viable.size() > 1) {
                callee = choose_overload(viable, call.args, 0, expr.span,
                                         interner_.view(callee_name));
                if (!callee.has_value()) return make_error(expr.span);
              } else if (qualified_generics.empty()) {
                // No candidate binds and there is no generic fallback: report the
                // no-match diagnostic from the full candidate set.
                callee = choose_overload(qualified, call.args, 0, expr.span,
                                         interner_.view(callee_name));
                if (!callee.has_value()) return make_error(expr.span);
              }
            }
            if (!callee.has_value() && !qualified_generics.empty()) {
              std::unordered_map<InternedString, TypeId> generic_bindings;
              const auto* generic = choose_generic_function(
                  qualified_generics, call, expr.span, interner_.view(callee_name),
                  &generic_bindings, expected);
              if (generic == nullptr) return make_error(expr.span);
              {
                std::vector<TypeId> explicit_types;
                if (!call.type_args.empty()) {
                  for (const ast::TypeExpr* argument : call.type_args) {
                    explicit_types.push_back(argument != nullptr
                                                 ? lower_type(*argument)
                                                 : types_.error_type());
                  }
                }
                std::vector<HirExprId> args;
                SpawnCallableGuard spawn_guard(this);
                if (is_std_thread_spawn_generic(generic)) spawn_guard.enable();
                if (auto instance = resolve_generic_call(
                        *generic, callee_name, call, expr.span, args,
                        call.type_args.empty() ? nullptr : &explicit_types, expected,
                        &generic_bindings)) {
                  fill_default_arguments(*instance, args, expr.span);
                  const TypeId result = unit_.function(*instance).return_type;
                  note_call_arguments(*instance, 0, args, expr.span);
                  HirExprId call_expr =
                      add(result, hir::HirCall{*instance, std::move(args)});
                  if (unit_.function(*instance).returns_ref) {
                    call_expr = read_ref_result(call_expr, expr.span);
                  }
                  return finish(call_expr);
                }
                return make_error(expr.span);
              }
            }
            if (!callee.has_value()) {
              // Qualified generic struct construction `a.b.T<int>(...)`.
              std::vector<GenericDecl> qualified_classes;
              for (const GenericDecl& candidate :
                   preferred_generic_classes(interner_.view(callee_name))) {
                if (candidate.unit == unit_index) qualified_classes.push_back(candidate);
              }
              if (!qualified_classes.empty()) {
                std::vector<TypeId> explicit_types;
                for (const ast::TypeExpr* argument : call.type_args) {
                  if (argument == nullptr) continue;
                  explicit_types.push_back(lower_type(*argument));
                }
                std::vector<std::int64_t> explicit_values;
                for (const ast::Expr* value : call.value_args) {
                  if (value == nullptr) continue;
                  const auto constant = eval_manifest(*value);
                  explicit_values.push_back(
                      constant.has_value() &&
                              constant->kind == ManifestConstant::Kind::Integer
                          ? constant->integer
                          : 0);
                }
                const GenericDecl& selected = select_generic_class(
                    qualified_classes, explicit_types, explicit_values, expr.span);
                const TypeId instance = instantiate_generic_class(
                    selected, explicit_types, explicit_values, expr.span);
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
                  return finish(build_struct_aggregate_construction(
                      instance, call, expr.span, any_named));
                }
                const std::optional<FuncId> selected_ctor =
                    select_constructor(instance, call.args, call.arg_names, any_named,
                                       expr.span);
                if (!selected_ctor.has_value()) return make_error(expr.span);
                const FuncId ctor_id = *selected_ctor;
                if (ctor_private_by_id_[ctor_id.value()] &&
                    current_method_owner_ != instance) {
                  error(expr.span, DiagId::SemaPrivateAccess,
                        "constructor of '" + type_name(instance) + "' is private");
                }
                const hir::HirFunction& constructor = unit_.function(ctor_id);
                std::vector<HirExprId> args;
                for (std::size_t i = 0; i < call.args.size(); ++i) {
                  const TypeId expected_arg =
                      i + 1 < constructor.params.size()
                          ? constructor.locals[constructor.params[i + 1].value()].type
                          : types_.error_type();
                  const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                                expr.span, false, hir::ParamMode::Value};
                  args.push_back(materialize_copy(
                      build_argument(*call.args[i], parameter, expr.span), expr.span));
                }
                fill_default_arguments(ctor_id, args, expr.span);
                note_call_arguments(ctor_id, 0, args, expr.span);
                HirExprId call_expr = add(constructor.return_type,
                                          hir::HirCall{ctor_id, std::move(args)});
                if (constructor.returns_ref && !want_ref_pointer) {
                  call_expr = read_ref_result(call_expr, expr.span);
                }
                return finish(call_expr);
              }
              // Qualified struct construction `a.b.T(...)`.
              const auto type_found = type_symbols_.find(callee_name);
              if (type_found != type_symbols_.end()) {
                for (const TypeSymbol& symbol : type_found->second) {
                  if (symbol.unit != unit_index) continue;
                  if (symbol.visibility == ast::Visibility::Private) continue;
                  if (symbol.visibility == ast::Visibility::Internal &&
                      unit_library(unit_full_name) !=
                          unit_library(programs_[current_unit_]->unit_name)) {
                    continue;
                  }
                  if (types_.is_union(symbol.type)) {
                    return finish(build_union_construction(symbol.type, call, expr.span));
                  }
                  if (!types_.is_struct(symbol.type)) continue;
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
                  return finish(build_struct_aggregate_construction(
                      symbol.type, call, expr.span, any_named));
                }
              }
              error(expr.span, DiagId::SemaUnknownName,
                    "unit '" + unit_full_name + "' has no visible function or struct '" +
                        segments.back() + "'");
              return make_error(expr.span);
            }
            const hir::HirFunction& function = unit_.function(*callee);
            if (function.is_extern && unsafe_depth_ == 0) {
              error(expr.span, DiagId::SemaUnsafeRequired,
                    "calling an extern function requires an 'unsafe' block");
            }
            {
              const std::string_view raw_name = interner_.view(function.name);
              std::string display_name(segments.back());
              const std::size_t ext = raw_name.find(".__iface_ext_");
              if (ext != std::string_view::npos) {
                display_name = std::string(raw_name.substr(0, ext));
              }
              const bool instance_method =
                  !function.params.empty() &&
                  interner_.view(function.locals[function.params[0].value()].name) == "this";
              const std::size_t expected_args =
                  function.params.size() - (instance_method ? 1 : 0);
              const std::size_t got_args =
                  call.args.size() + (instance_method ? 1 : 0);
              if ((!function.is_variadic && got_args > function.params.size()) ||
                  (function.is_variadic && got_args < function.params.size())) {
                error(expr.span, DiagId::SemaArgumentCount,
                      "method '" + display_name + "' expects " +
                          std::to_string(expected_args) + " argument(s), got " +
                          std::to_string(call.args.size()));
              }
            }
            std::vector<TypeId> param_types;
            std::vector<hir::ParamMode> param_modes;
            for (LocalId param : function.params) {
              param_types.push_back(function.locals[param.value()].type);
              param_modes.push_back(function.locals[param.value()].mode);
            }
            std::vector<HirExprId> args;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              const bool variadic_tail = function.is_variadic && i >= param_types.size();
              HirExprId arg;
              if (variadic_tail) {
                // Variadic trailing arguments have no expected type; passing the error
                // type would suppress the argument's own unknown-name/type diagnostics.
                arg = materialize_copy(build_expr(*call.args[i], TypeId{}), expr.span);
              } else {
                const TypeId expected_arg =
                    i < param_types.size() ? param_types[i] : types_.error_type();
                const hir::ParamMode mode =
                    i < param_modes.size() ? param_modes[i] : hir::ParamMode::Value;
                const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                              expr.span, false, mode};
                arg = materialize_copy(build_argument(*call.args[i], parameter, expr.span),
                                       expr.span);
              }
              if (variadic_tail) {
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
            const TypeId call_result = function.return_type;
            const bool call_returns_ref = function.returns_ref;
            if (!function.is_variadic) fill_default_arguments(*callee, args, expr.span);
            note_call_arguments(*callee, 0, args, expr.span);
            HirExprId call_expr =
                add(call_result, hir::HirCall{*callee, std::move(args)});
            if (call_returns_ref) call_expr = read_ref_result(call_expr, expr.span);
            return finish(call_expr);
            }
          }
        }
      }
  }
  {
      if (call.callee->kind == ast::NodeKind::Field) {
        const auto& member = static_cast<const ast::FieldExpr&>(*call.callee);
        // `V.Alt(args...)` constructs a variant alternative.
        if (!member.arrow &&
            (member.base->kind == ast::NodeKind::Identifier ||
             member.base->kind == ast::NodeKind::TypeName)) {
          TypeId lowered_base{};
          if (const auto variant_type = variant_type_of_base(*member.base, &lowered_base);
              variant_type.has_value()) {
            const TypeInfo& info = types_.info(*variant_type);
            std::optional<std::uint32_t> alternative;
            for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
              if (info.alternatives[i].name == interner_.view(member.field)) {
                alternative = static_cast<std::uint32_t>(i);
                break;
              }
            }
            if (!alternative) {
              error(expr.span, DiagId::SemaUnknownName,
                    "variant '" + std::string(info.name) + "' has no alternative '" +
                        std::string(interner_.view(member.field)) + "'");
              return make_error(expr.span);
            }
            const VariantAlt& alt = info.alternatives[*alternative];
            if (call.args.size() != alt.payload.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "alternative '" + alt.name + "' expects " +
                        std::to_string(alt.payload.size()) + " value(s), got " +
                        std::to_string(call.args.size()));
            }
            std::vector<HirExprId> args;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              const TypeId expected_arg =
                  i < alt.payload.size() ? alt.payload[i] : types_.error_type();
              args.push_back(build_variant_payload(*call.args[i], expected_arg));
            }
            if (!validate_niche_option_some(*variant_type, *alternative, args,
                                            expr.span)) {
              return make_error(expr.span);
            }
            return finish(add(*variant_type,
                              hir::HirVariantConstruct{*alternative, std::move(args)}));
          } else if (lowered_base.valid() && types_.is_error(lowered_base)) {
            // The base type expression already failed to lower; do not fall through to
            // method/field lowering, which would lower it again and cascade.
            return make_error(expr.span);
          }
        }
        bool via_pointer = member.arrow;
        if (!via_pointer) {
          if (const auto owner = static_call_owner(*member.base); owner.has_value()) {
            if (types_.is_enum(types_.unqualified(*owner))) {
              if (member.field == interner_.intern("parse")) {
                if (!call.type_args.empty()) {
                  error(expr.span, DiagId::SemaTypeMismatch, "method 'parse' is not generic");
                  return make_error(expr.span);
                }
                if (call.args.size() != 1 || call.args[0] == nullptr) {
                  error(expr.span, DiagId::SemaArgumentCount,
                        "method 'parse' expects 1 argument, got " +
                            std::to_string(call.args.size()));
                  return make_error(expr.span);
                }
                HirExprId text = build_expr(*call.args[0], string_type_);
                if (!text.valid() || types_.is_error(unit_.expr(text).type)) {
                  return make_error(expr.span);
                }
                if (types_.unqualified(unit_.expr(text).type) != string_type_) {
                  error(expr.span, DiagId::SemaTypeMismatch,
                        "enum parse argument must be String");
                  return make_error(expr.span);
                }
                return finish(build_enum_parse(types_.unqualified(*owner), text, expr.span));
              }
            }
            if (types_.is_interface(*owner)) {
              const std::vector<InterfaceSig>* signatures = interface_signatures(*owner);
              const InterfaceSig* signature = nullptr;
              if (signatures != nullptr) {
                for (const InterfaceSig& candidate : *signatures) {
                  if (candidate.is_static && !candidate.is_operator &&
                      candidate.name == member.field) {
                    signature = &candidate;
                    break;
                  }
                }
              }
              if (signature == nullptr || signature->declaration == nullptr ||
                  signature->declaration->body == nullptr) {
                const InterfaceSig* explicit_sig = nullptr;
                if (signatures != nullptr) {
                  for (const InterfaceSig& candidate : *signatures) {
                    if (!candidate.is_static && !candidate.is_operator &&
                        candidate.name == member.field) {
                      explicit_sig = &candidate;
                      break;
                    }
                  }
                }
                if (explicit_sig != nullptr) {
                  if (call.args.empty() || call.args[0] == nullptr) {
                    error(expr.span, DiagId::IfaceExplicitCallTarget,
                          "explicit interface call '" +
                              std::string(types_.name(*owner)) + "." +
                              std::string(interner_.view(member.field)) +
                              "' requires a receiver argument");
                    return make_error(expr.span);
                  }
                  const HirExprId receiver = build_expr(*call.args[0], TypeId{});
                  TypeId receiver_type = types_.unqualified(unit_.expr(receiver).type);
                  if (types_.is_dynamic_interface(receiver_type)) {
                    receiver_type = types_.unqualified(types_.info(receiver_type).element);
                  }
                  if (!class_conforms(receiver_type, *owner)) {
                    error(expr.span, DiagId::IfaceExplicitCallTarget,
                          "receiver of explicit interface call '" +
                              std::string(types_.name(*owner)) + "." +
                              std::string(interner_.view(member.field)) +
                              "' does not satisfy interface '" +
                              std::string(types_.name(*owner)) + "'");
                    return make_error(expr.span);
                  }
                  error(expr.span, DiagId::SemaUnsupported,
                        "explicit interface method calls are not implemented yet");
                  return make_error(expr.span);
                }
                error(expr.span, DiagId::SemaUnknownName,
                      "interface '" + std::string(types_.name(*owner)) +
                          "' has no static default method '" +
                          std::string(interner_.view(member.field)) + "'");
                return make_error(expr.span);
              }
              if (!signature->type_params.empty()) {
                const ast::FuncDecl* synthetic =
                    synthetic_interface_func(*signature->declaration);
                std::uint32_t interface_unit = current_unit_;
                if (const auto found =
                        interface_instance_decls_.find(owner->value());
                    found != interface_instance_decls_.end()) {
                  interface_unit = found->second.second;
                } else if (const auto found =
                               interface_decls_.find(std::string(types_.name(*owner)));
                           found != interface_decls_.end()) {
                  interface_unit = found->second.second;
                }
                std::vector<std::pair<InternedString, TypeId>> bindings;
                if (const auto found =
                        interface_instance_bindings_.find(owner->value());
                    found != interface_instance_bindings_.end()) {
                  bindings = found->second;
                }
                std::vector<std::pair<InternedString, std::int64_t>> value_bindings;
                if (const auto found =
                        interface_instance_value_bindings_.find(owner->value());
                    found != interface_instance_value_bindings_.end()) {
                  value_bindings = found->second;
                }
                std::vector<TypeId> explicit_types;
                explicit_types.reserve(call.type_args.size());
                for (const ast::TypeExpr* argument : call.type_args) {
                  explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                               : types_.error_type());
                }
                std::vector<HirExprId> args;
                GenericMethodDecl generic{synthetic, interface_unit, *owner, false,
                                          bindings, 0, std::move(value_bindings)};
                const auto instance = resolve_generic_method(
                    *owner, generic, member, hir::HirPlace{}, false, call, expr.span,
                    args, call.type_args.empty() ? nullptr : &explicit_types, true,
                    expected);
                if (!instance.has_value()) return make_error(expr.span);
                fill_default_arguments(*instance, args, expr.span);
                const hir::HirFunction& function = unit_.function(*instance);
                if (function.is_unsafe && unsafe_depth_ == 0) {
                  error(expr.span, DiagId::SemaUnsafeRequired,
                        "calling unsafe static method '" +
                            std::string(interner_.view(member.field)) +
                            "' requires an 'unsafe' block");
                }
                note_call_arguments(*instance, 0, args, expr.span);
                HirExprId call_expr = add(function.return_type,
                                          hir::HirCall{*instance, std::move(args)});
                if (function.returns_ref && !want_ref_pointer) {
                  call_expr = read_ref_result(call_expr, expr.span);
                }
                return finish(call_expr);
              }
              if (!call.type_args.empty() || !call.value_args.empty()) {
                error(expr.span, DiagId::SemaUnsupported,
                      "generic static interface defaults are not implemented yet");
                return make_error(expr.span);
              }
              const auto instance =
                  synthesize_static_interface_default(*owner, *signature);
              if (!instance.has_value()) return make_error(expr.span);
              const hir::HirFunction& function = unit_.function(*instance);
              const std::vector<ast::Param>& declared = signature->declaration->params;
              std::size_t required = declared.size();
              while (required > 0 && declared[required - 1].default_value != nullptr) {
                --required;
              }
              if (call.args.size() < required || call.args.size() > declared.size()) {
                error(expr.span, DiagId::SemaArgumentCount,
                      "static method '" + std::string(interner_.view(member.field)) +
                          "' expects " + std::to_string(required) + " to " +
                          std::to_string(declared.size()) + " argument(s), got " +
                          std::to_string(call.args.size()));
                return make_error(expr.span);
              }
              if (function.is_unsafe && unsafe_depth_ == 0) {
                error(expr.span, DiagId::SemaUnsafeRequired,
                      "calling unsafe static method '" +
                          std::string(interner_.view(member.field)) +
                          "' requires an 'unsafe' block");
              }
              std::vector<TypeId> param_types;
              std::vector<hir::ParamMode> param_modes;
              for (LocalId param : function.params) {
                param_types.push_back(function.locals[param.value()].type);
                param_modes.push_back(function.locals[param.value()].mode);
              }
              std::vector<HirExprId> args;
              for (std::size_t i = 0; i < call.args.size(); ++i) {
                const bool variadic_tail =
                    function.is_variadic && i >= param_types.size();
                HirExprId arg;
                if (variadic_tail) {
                  arg = materialize_copy(build_expr(*call.args[i], TypeId{}), expr.span);
                } else {
                  const TypeId expected_arg =
                      i < param_types.size() ? param_types[i] : types_.error_type();
                  const hir::ParamMode mode =
                      i < param_modes.size() ? param_modes[i] : hir::ParamMode::Value;
                  const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                                expr.span, false, mode};
                  arg = materialize_copy(build_argument(*call.args[i], parameter, expr.span),
                                         expr.span);
                }
                if (variadic_tail) {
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
              fill_default_arguments(*instance, args, expr.span);
              note_call_arguments(*instance, 0, args, expr.span);
              HirExprId call_expr = add(function.return_type,
                                        hir::HirCall{*instance, std::move(args)});
              if (function.returns_ref && !want_ref_pointer) {
                call_expr = read_ref_result(call_expr, expr.span);
              }
              return finish(call_expr);
            }
            const std::uint64_t key = method_key(*owner, member.field);
            auto static_id = find_static_method(*owner, member.field);
            // A non-generic static member wins when it can bind the arguments; otherwise a
            // same-name generic static member takes the call (S06.3.R01).
            std::vector<GenericMethodDecl> generic_static_candidates;
            if (const auto generics = generic_methods_.find(key);
                generics != generic_methods_.end()) {
              const auto add = [&](const GenericMethodDecl& candidate) {
                if (candidate.declaration != nullptr &&
                    candidate.declaration->is_static_method) {
                  generic_static_candidates.push_back(candidate);
                }
              };
              add(generics->second);
              if (const auto extras = extra_generic_methods_.find(key);
                  extras != extra_generic_methods_.end()) {
                for (const GenericMethodDecl& extra : extras->second) add(extra);
              }
            }
            const bool generic_static_available = !generic_static_candidates.empty();
            std::string static_constraint_message;
            if (static_id.has_value()) {
              std::vector<FuncId> candidates{*static_id};
              if (const auto extras = static_method_overloads_.find(key);
                  extras != static_method_overloads_.end()) {
                candidates.insert(candidates.end(), extras->second.begin(),
                                  extras->second.end());
              }
              std::vector<FuncId> viable;
              for (FuncId candidate : candidates) {
                std::string unmet;
                if (!method_constraints_hold(candidate, &unmet)) {
                  if (static_constraint_message.empty()) {
                    static_constraint_message = unmet;
                  }
                  continue;
                }
                viable.push_back(candidate);
              }
              std::vector<FuncId> collapsed;
              std::vector<bool> used(viable.size(), false);
              for (std::size_t i = 0; i < viable.size(); ++i) {
                if (used[i]) continue;
                std::vector<std::size_t> members;
                for (std::size_t j = i; j < viable.size(); ++j) {
                  if (used[j]) continue;
                  if (j == i ||
                      same_mulan_signature(unit_.function(viable[i]),
                                           unit_.function(viable[j]))) {
                    used[j] = true;
                    members.push_back(j);
                  }
                }
                std::size_t winner = members.front();
                for (std::size_t member : members) {
                  if (!method_outer_keys_[viable[member].value()].empty()) {
                    winner = member;
                    break;
                  }
                }
                collapsed.push_back(viable[winner]);
              }
              if (collapsed.size() == 1) {
                static_id = collapsed.front();
                if (generic_static_available &&
                    !function_accepts_arguments(*static_id, call.args, 0)) {
                  static_id.reset();
                }
              } else if (collapsed.size() > 1) {
                if (generic_static_available) {
                  bool any_viable = false;
                  for (FuncId candidate : collapsed) {
                    if (function_accepts_arguments(candidate, call.args, 0)) {
                      any_viable = true;
                      break;
                    }
                  }
                  if (!any_viable) static_id.reset();
                }
                if (static_id.has_value()) {
                  const auto chosen = choose_overload(collapsed, call.args, 0, expr.span,
                                                      interner_.view(member.field));
                  if (!chosen.has_value()) return make_error(expr.span);
                  static_id = chosen;
                }
              } else {
                static_id.reset();
                if (!generic_static_available && !static_constraint_message.empty()) {
                  error(expr.span, DiagId::SemaUnsupported,
                        "method '" + std::string(interner_.view(member.field)) + "' " +
                            static_constraint_message);
                  return make_error(expr.span);
                }
              }
            }
            if (!static_id.has_value() && generic_static_available) {
              const GenericMethodChoice chosen = choose_generic_method(
                  generic_static_candidates, call, expr.span,
                  interner_.view(member.field), true, expected);
              if (chosen.reported) return make_error(expr.span);
              if (chosen.declaration != nullptr) {
                const GenericMethodDecl* generic_decl = chosen.declaration;
                std::vector<TypeId> explicit_types;
                explicit_types.reserve(call.type_args.size());
                for (const ast::TypeExpr* argument : call.type_args) {
                  explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                               : types_.error_type());
                }
                std::vector<HirExprId> args;
                const auto instance = resolve_generic_method(
                    *owner, *generic_decl, member, hir::HirPlace{}, false, call,
                    expr.span, args,
                    call.type_args.empty() ? nullptr : &explicit_types, true, expected,
                    &chosen.bindings);
                if (!instance.has_value()) return make_error(expr.span);
                fill_default_arguments(*instance, args, expr.span);
                const hir::HirFunction& function = unit_.function(*instance);
                if (function.is_unsafe && unsafe_depth_ == 0) {
                  error(expr.span, DiagId::SemaUnsafeRequired,
                        "calling unsafe static method '" +
                            std::string(interner_.view(member.field)) +
                            "' requires an 'unsafe' block");
                }
                note_call_arguments(*instance, 0, args, expr.span);
                HirExprId call_expr = add(function.return_type,
                                          hir::HirCall{*instance, std::move(args)});
                if (function.returns_ref && !want_ref_pointer) {
                  call_expr = read_ref_result(call_expr, expr.span);
                }
                return finish(call_expr);
              }
            }
            if (!static_id.has_value()) {
              const InterfaceSig* generic_default = nullptr;
              TypeId generic_default_interface;
              for (TypeId interface_type : visible_conformed_interfaces(*owner)) {
                  const std::vector<InterfaceSig>* signatures =
                      interface_signatures(interface_type);
                  if (signatures == nullptr) continue;
                  for (const InterfaceSig& signature : *signatures) {
                    if (!signature.is_static || signature.is_operator ||
                        signature.name != member.field ||
                        signature.type_params.empty() ||
                        signature.declaration == nullptr ||
                        signature.declaration->body == nullptr) {
                      continue;
                    }
                    if (generic_default == nullptr) {
                      generic_default = &signature;
                      generic_default_interface = interface_type;
                      continue;
                    }
                    if (generic_default->declaration == signature.declaration) continue;
                    std::vector<TypeId> candidate_supers;
                    collect_supers(interface_type, candidate_supers);
                    if (std::find(candidate_supers.begin(), candidate_supers.end(),
                                  generic_default_interface) !=
                        candidate_supers.end()) {
                      generic_default = &signature;
                      generic_default_interface = interface_type;
                      continue;
                    }
                    std::vector<TypeId> chosen_supers;
                    collect_supers(generic_default_interface, chosen_supers);
                    if (std::find(chosen_supers.begin(), chosen_supers.end(),
                                  interface_type) != chosen_supers.end()) {
                      continue;
                    }
                    error(expr.span, DiagId::SemaAmbiguous,
                          "ambiguous generic static interface default '" +
                              std::string(interner_.view(member.field)) + "' for '" +
                              std::string(types_.name(*owner)) + "'");
                    return make_error(expr.span);
                  }
                }
              if (generic_default != nullptr) {
                const ast::FuncDecl* synthetic =
                    synthetic_interface_func(*generic_default->declaration);
                std::uint32_t interface_unit = current_unit_;
                if (const auto found =
                        interface_instance_decls_.find(generic_default_interface.value());
                    found != interface_instance_decls_.end()) {
                  interface_unit = found->second.second;
                } else if (const auto found = interface_decls_.find(
                               std::string(types_.name(generic_default_interface)));
                           found != interface_decls_.end()) {
                  interface_unit = found->second.second;
                }
                std::vector<std::pair<InternedString, TypeId>> bindings;
                if (const auto found =
                        interface_instance_bindings_.find(generic_default_interface.value());
                    found != interface_instance_bindings_.end()) {
                  bindings = found->second;
                }
                std::vector<std::pair<InternedString, std::int64_t>> value_bindings;
                if (const auto found = interface_instance_value_bindings_.find(
                        generic_default_interface.value());
                    found != interface_instance_value_bindings_.end()) {
                  value_bindings = found->second;
                }
                std::vector<TypeId> explicit_types;
                explicit_types.reserve(call.type_args.size());
                for (const ast::TypeExpr* argument : call.type_args) {
                  explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                               : types_.error_type());
                }
                std::vector<HirExprId> args;
                GenericMethodDecl generic{synthetic, interface_unit, *owner, false,
                                          bindings, 0, std::move(value_bindings)};
                const auto instance = resolve_generic_method(
                    *owner, generic, member, hir::HirPlace{}, false, call, expr.span,
                    args, call.type_args.empty() ? nullptr : &explicit_types, true,
                    expected);
                if (!instance.has_value()) return make_error(expr.span);
                fill_default_arguments(*instance, args, expr.span);
                const hir::HirFunction& function = unit_.function(*instance);
                if (function.is_unsafe && unsafe_depth_ == 0) {
                  error(expr.span, DiagId::SemaUnsafeRequired,
                        "calling unsafe static method '" +
                            std::string(interner_.view(member.field)) +
                            "' requires an 'unsafe' block");
                }
                note_call_arguments(*instance, 0, args, expr.span);
                HirExprId call_expr = add(function.return_type,
                                          hir::HirCall{*instance, std::move(args)});
                if (function.returns_ref && !want_ref_pointer) {
                  call_expr = read_ref_result(call_expr, expr.span);
                }
                return finish(call_expr);
              }
              error(expr.span, DiagId::SemaUnknownName,
                    "type '" + std::string(types_.name(*owner)) +
                        "' has no static method '" +
                        std::string(interner_.view(member.field)) + "'");
              return make_error(expr.span);
            }
            if (!call.type_args.empty() || !call.value_args.empty()) {
              error(expr.span, DiagId::SemaTypeMismatch,
                    "static method '" + std::string(interner_.view(member.field)) +
                        "' is not generic");
            }
            const hir::HirFunction& function = unit_.function(*static_id);
            if (function.is_unsafe && unsafe_depth_ == 0) {
              error(expr.span, DiagId::SemaUnsafeRequired,
                    "calling unsafe static method '" +
                        std::string(interner_.view(member.field)) +
                        "' requires an 'unsafe' block");
            }
            if (static_method_private_.contains(key) && static_method_private_.at(key) &&
                current_method_owner_ != *owner) {
              error(expr.span, DiagId::SemaPrivateAccess,
                    "static method '" + std::string(interner_.view(member.field)) +
                        "' of '" + std::string(types_.name(*owner)) + "' is private");
            }
            if (call.args.size() > function.params.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "static method '" + std::string(interner_.view(member.field)) +
                        "' expects " + std::to_string(function.params.size()) +
                        " argument(s), got " + std::to_string(call.args.size()));
            }
            std::vector<TypeId> param_types;
            std::vector<hir::ParamMode> param_modes;
            for (LocalId param : function.params) {
              param_types.push_back(function.locals[param.value()].type);
              param_modes.push_back(function.locals[param.value()].mode);
            }
            const TypeId result_type = function.return_type;
            const bool result_returns_ref = function.returns_ref;
            std::vector<HirExprId> args;
            args.reserve(call.args.size());
            for (std::size_t i = 0; i < call.args.size(); ++i) {
              const bool variadic_tail =
                  function.is_variadic && i >= param_types.size();
              HirExprId arg;
              if (variadic_tail) {
                arg = materialize_copy(build_expr(*call.args[i], TypeId{}), expr.span);
              } else {
                const TypeId expected_arg =
                    i < param_types.size() ? param_types[i] : types_.error_type();
                const hir::ParamMode mode =
                    i < param_modes.size() ? param_modes[i] : hir::ParamMode::Value;
                const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                              expr.span, false, mode};
                arg = materialize_copy(build_argument(*call.args[i], parameter, expr.span),
                                       expr.span);
              }
              if (variadic_tail) {
                const TypeId arg_type = unit_.expr(arg).type;
                if (!types_.is_error(arg_type) && !c_abi_compatible(arg_type)) {
                  error(call.args[i]->span, DiagId::SemaTypeMismatch,
                        "variadic argument type is not C-compatible");
                }
              }
              args.push_back(arg);
            }
            if (!function.is_variadic) fill_default_arguments(*static_id, args, expr.span);
            note_call_arguments(*static_id, 0, args, expr.span);
            HirExprId call_expr = add(result_type, hir::HirCall{*static_id, std::move(args)});
            if (result_returns_ref && !want_ref_pointer) {
              call_expr = read_ref_result(call_expr, expr.span);
            }
            return finish(call_expr);
          }
        }
        // A value-array `.length()` is a compile-time constant. Resolve it from the type
        // guess so the receiver's index expressions are not built and then discarded.
        const auto length_receiver = infer_expr_type(*member.base);
        if (!via_pointer && member.field == interner_.intern("length") &&
            length_receiver.has_value() &&
            types_.kind(*length_receiver) == TypeKind::Array) {
          if (!call.args.empty()) {
            error(expr.span, DiagId::SemaArgumentCount, "'length()' takes no arguments");
          }
          return finish(add(types_.isize_type(),
                            hir::HirIntLiteral{types_.info(*length_receiver).length}));
        }
        std::optional<hir::HirPlace> receiver;
        TypeId receiver_type = types_.error_type();
        if (via_pointer) {
          hir::HirPlace pointer_place;
          TypeId pointer_type = types_.error_type();
          if (member.base->kind == ast::NodeKind::This) {
            if (!current_this_.valid()) {
              error(expr.span, DiagId::SemaUnsupported,
              current_method_is_static_ ? "'this' is not available in a static method"
                                        : "'this' is only valid in methods");
              return make_error(expr.span);
            }
            pointer_place = hir::HirPlace{current_this_, {}};
            pointer_type = current_->locals[current_this_.value()].type;
          } else {
            std::optional<hir::HirPlace> resolved = materialize_place(*member.base);
            if (!resolved) return make_error(expr.span);
            pointer_place = *resolved;
            pointer_type = place_type(pointer_place);
          }
          if (!types_.is_pointer(pointer_type)) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "'->' requires a pointer on the left");
            return make_error(expr.span);
          }
          receiver = pointer_place;
          receiver_type = types_.info(pointer_type).element;
        } else {
          const ast::Expr* base_expr = member.base;
          while (base_expr->kind == ast::NodeKind::Paren) {
            base_expr = static_cast<const ast::ParenExpr&>(*base_expr).inner;
          }
          if (base_expr->kind == ast::NodeKind::Call ||
              base_expr->kind == ast::NodeKind::Index) {
            bool ref_handled = false;
            std::optional<hir::HirPlace> ref_receiver = resolve_ref_assignment_place(
                *member.base, expr.span, &ref_handled, false);
            if (ref_handled) receiver = std::move(ref_receiver);
          }
          if (!receiver.has_value()) receiver = materialize_place(*member.base);
          if (!receiver) return make_error(expr.span);
          check_moved_place(*receiver, expr.span);
          // A method call may mutate the receiver (or read it); a direct call on a borrowed
          // root is a conflict, while calls through the ref binding itself are allowed.
          check_local_borrow_access(*receiver, expr.span, true);
          receiver_type = place_type(*receiver);
        }
        check_union_field_read(*receiver, expr.span);
        if (types_.is_weak(receiver_type)) {
          if (interner_.view(member.field) == "upgrade" && call.args.empty()) {
            const TypeId element = types_.info(receiver_type).element;
            const HirExprId weak_value = unit_.add_expr(
                receiver_type, expr.span, hir::HirPlaceRead{*receiver});
            const TypeId option = option_variant_type(element, expr.span);
            return finish(add(option, hir::HirWeakUpgradeOption{weak_value}));
          }
          error(expr.span, DiagId::SemaUnknownName,
                "weak references only support 'upgrade()'");
          return make_error(expr.span);
        }
        const TypeId receiver_base = types_.unqualified(receiver_type);
        const auto read_receiver = [&]() -> HirExprId {
          hir::HirPlace place = *receiver;
          if (via_pointer) {
            place.projections.push_back(hir::HirProjection{
                hir::HirProjection::Kind::Deref, HirExprId{}, 0});
          }
          return unit_.add_expr(receiver_type, expr.span, hir::HirPlaceRead{place});
        };
        if (types_.is_type_info(receiver_base)) {
          const std::string_view method = interner_.view(member.field);
          if (!call.args.empty()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "'" + std::string(method) + "()' takes no arguments");
            return make_error(expr.span);
          }
          const HirExprId value = read_receiver();
          if (method == "name") return finish(build_type_info_name(value, expr.span));
          if (method == "size") {
            return finish(
                build_type_info_query(value, hir::TypeInfoQuery::Size, expr.span));
          }
          if (method == "align") {
            return finish(
                build_type_info_query(value, hir::TypeInfoQuery::Align, expr.span));
          }
          if (method == "id") {
            return finish(
                build_type_info_query(value, hir::TypeInfoQuery::Id, expr.span));
          }
          error(expr.span, DiagId::SemaUnknownName,
                "type_info has no member '" + std::string(method) +
                    "'; supported members: name(), size(), align(), id()");
          return make_error(expr.span);
        }
        if (types_.is_interface_value(receiver_base) &&
            interner_.view(member.field) == "type_info") {
          if (!call.args.empty()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "'type_info()' takes no arguments");
            return make_error(expr.span);
          }
          const HirExprId value = read_receiver();
          return finish(add(types_.type_info_type(), hir::HirDynamicTypeInfo{value}));
        }
        if (const auto atomic_call = build_atomic_method_call(
                call, member, *receiver, receiver_type, expr.span);
            atomic_call.has_value()) {
          return finish(*atomic_call);
        }
        SpawnCallableGuard spawn_guard(this);
        if (types_.is_class(types_.unqualified(receiver_type)) &&
            is_std_type(receiver_type, "std.fiber", "FiberGroup") &&
            interner_.view(member.field) == "spawn") {
          spawn_guard.enable();
        }
        // A promoted member only participates when the receiver has no own/interface/extension
        // member of that name (03 S03.2.R03.7/.9). Rewrite to the field path and resolve the
        // member on the field's type; this also keeps promotion non-transitive.
        // Promoted names are not members of the wrapper inside its own bodies (03
        // S03.2.R03.9): `this.f()` does not resolve through the promoted surface; write
        // the field path (`a.f()` / `p->f()`) instead.
        if (const auto promoted =
                find_promote_member(receiver_type, interner_.view(member.field));
            !is_this_expr(member.base) && promoted.has_value() &&
            !container_has_member(receiver_type, interner_.view(member.field))) {
          if (!promoted_member_visible(*promoted)) {
            error(expr.span, DiagId::SemaUnknownName,
                  "promoted member '" + std::string(interner_.view(member.field)) +
                      "' is not visible: the field type '" +
                      std::string(types_.name(promoted->source_type)) +
                      "' is not visible from this unit");
            return make_error(expr.span);
          }
          // Keep the receiver form: `p->m()` becomes `p->field.m()`, while `w.m()` becomes
          // `w.field.m()`.
          ast::FieldExpr source_field(expr.span, member.base, promoted->field, member.arrow);
          source_field.is_promote_source = true;
          ast::UnaryExpr promoted_deref(expr.span, UnaryOp::Deref, &source_field);
          ast::Expr* promoted_base = &source_field;
          const bool pointer_to_handle =
              promoted->via_pointer &&
              (types_.is_class(types_.unqualified(promoted->source_type)) ||
               types_.is_interface_value(types_.unqualified(promoted->source_type)));
          if (pointer_to_handle) {
            promoted_deref.is_promoted_deref = true;
            promoted_base = &promoted_deref;
          }
          ast::FieldExpr promoted_field(
              expr.span, promoted_base, promoted->name,
              promoted->via_pointer && !pointer_to_handle);
          ast::CallExpr synthetic_call(expr.span, &promoted_field, call.args);
          synthetic_call.arg_names = call.arg_names;
          synthetic_call.type_args = call.type_args;
          synthetic_call.value_args = call.value_args;
          return build_field_call_expression(synthetic_call, expr, expected,
                                             want_ref_pointer, true);
        }
        if (types_.is_struct(receiver_type) || types_.is_class(receiver_type) ||
            types_.is_union(receiver_type)) {
          const auto callable_field = [&](TypeId type) {
            return types_.is_function_pointer(type) || types_.is_delegate(type);
          };
          const auto emit_indirect = [&](hir::HirPlace callee_place, TypeId field_type) {
            const TypeInfo& signature = types_.info(field_type);
            if (call.args.size() != signature.fields.size()) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "function value expects " +
                        std::to_string(signature.fields.size()) + " argument(s), got " +
                        std::to_string(call.args.size()));
            }
            std::vector<HirExprId> args =
                build_callable_call_arguments(signature, call.args, expr.span);
            check_union_field_read(callee_place, expr.span);
            const HirExprId callee_value = unit_.add_expr(
                field_type, expr.span, hir::HirPlaceRead{callee_place});
            note_unknown_call_arguments(args, expr.span);
            return add(signature.element,
                       hir::HirIndirectCall{callee_value, std::move(args)});
          };
          const auto with_receiver_prefix = [&](hir::HirPlace place) {
            // `->` dereferences a pointer; a class handle needs the same implicit deref.
            if (via_pointer || types_.is_class(receiver_type)) {
              place.projections.push_back(
                  hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
            }
            return place;
          };
          const TypeInfo& info = types_.info(receiver_type);
          for (std::size_t i = 0; i < info.fields.size(); ++i) {
            if (info.fields[i].name != interner_.view(member.field)) continue;
            if (!callable_field(info.fields[i].type)) break;
            if (info.fields[i].is_private && current_method_owner_ != receiver_type) {
              error(expr.span, DiagId::SemaPrivateAccess,
                    "field '" + std::string(interner_.view(member.field)) + "' of '" +
                        std::string(types_.name(receiver_type)) + "' is private");
            }
            hir::HirPlace callee_place = with_receiver_prefix(*receiver);
            callee_place.projections.push_back(hir::HirProjection{
                hir::HirProjection::Kind::Field, HirExprId{},
                static_cast<std::uint32_t>(i)});
            return finish(emit_indirect(std::move(callee_place), info.fields[i].type));
          }
          // An anonymous union promotes its members: `s.f(...)` calls a promoted
          // function value exactly like a declared field.
          if (const auto promoted = find_promoted_field(
                  receiver_type, interner_.view(member.field));
              promoted.has_value() && callable_field(promoted->type)) {
            hir::HirPlace callee_place = with_receiver_prefix(*receiver);
            append_promoted_field(callee_place, receiver_type, *promoted, expr.span);
            return finish(emit_indirect(std::move(callee_place), promoted->type));
          }
        }
        if (types_.is_interface_value(receiver_type)) {
          const TypeId receiver_base = types_.unqualified(receiver_type);
          const TypeId interface_type = types_.is_dynamic_interface(receiver_base)
                                            ? types_.info(receiver_base).element
                                            : receiver_base;
          const std::vector<InterfaceSig>* signatures =
              dispatchable_signatures(interface_type);
          std::optional<std::uint32_t> slot;
          const InterfaceSig* signature = nullptr;
          bool reported = false;
          if (signatures != nullptr) {
            std::vector<std::size_t> candidates;
            std::vector<std::size_t> named_candidates;
            for (std::size_t i = 0; i < signatures->size(); ++i) {
              if ((*signatures)[i].name != member.field) continue;
              named_candidates.push_back(i);
              // Same-signature `where`-overloaded defaults form an ordered group: the
              // interface instance's type arguments already settle which one applies, so
              // drop candidates whose constraints do not hold before ranking.
              if (interface_signature_constraints_hold(interface_type, (*signatures)[i])) {
                candidates.push_back(i);
              }
            }
            if (candidates.empty()) candidates = std::move(named_candidates);
            if (!candidates.empty()) {
              if (const auto chosen = choose_interface_signature(
                      *signatures, candidates, call.args, expr.span);
                  chosen.has_value()) {
                slot = static_cast<std::uint32_t>(*chosen);
                signature = &(*signatures)[*chosen];
              } else {
                reported = true;
              }
            }
          }
          if (!slot.has_value() || signature == nullptr) {
            if (reported) return make_error(expr.span);
            bool known = false;
            if (const std::vector<InterfaceSig>* all =
                    interface_signatures(interface_type);
                all != nullptr) {
              for (const InterfaceSig& candidate : *all) {
                known = known || candidate.name == member.field;
              }
            }
            if (known) {
              error(expr.span, DiagId::SemaUnsupported,
                    "method '" + std::string(interner_.view(member.field)) +
                        "' is not dispatchable through an interface value");
            } else {
              error(expr.span, DiagId::SemaUnknownName,
                    "interface '" + type_name(interface_type) + "' has no method '" +
                        std::string(interner_.view(member.field)) + "'");
            }
            return make_error(expr.span);
          }
          if (!signature->is_const &&
              (types_.is_const(receiver_type) ||
               (receiver.has_value() && place_is_const(*receiver)))) {
            error(expr.span, DiagId::SemaConstMethod,
                  "const interface view cannot call non-const method '" +
                      std::string(interner_.view(member.field)) + "'");
            return make_error(expr.span);
          }
          if (signature->is_unsafe && unsafe_depth_ == 0) {
            error(expr.span, DiagId::SemaUnsafeRequired,
                  "calling unsafe interface method '" +
                      std::string(interner_.view(member.field)) +
                      "' requires an 'unsafe' block");
          }
          if (call.args.size() != signature->params.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "method '" + std::string(interner_.view(member.field)) + "' expects " +
                      std::to_string(signature->params.size()) + " argument(s), got " +
                      std::to_string(call.args.size()));
          }
          std::vector<HirExprId> args;
          for (std::size_t i = 0; i < call.args.size(); ++i) {
            const TypeId expected_arg =
                i < signature->params.size() ? signature->params[i] : types_.error_type();
            const hir::ParamMode mode =
                i < signature->param_modes.size() ? signature->param_modes[i]
                                                  : hir::ParamMode::Value;
            const bool by_ref = mode == hir::ParamMode::Ref ||
                                mode == hir::ParamMode::ConstRef;
            if (by_ref) {
              const hir::HirLocal parameter{InternedString{},
                                            types_.pointer_to(expected_arg), true,
                                            mode == hir::ParamMode::ConstRef, expr.span,
                                            true, mode};
              args.push_back(build_argument(*call.args[i], parameter, expr.span));
            } else {
              args.push_back(build_expr(*call.args[i], expected_arg));
            }
          }
          hir::HirPlace dispatch_place = *receiver;
          if (via_pointer) {
            if (!promoted_receiver && unsafe_depth_ == 0) {
              error(member.base->span, DiagId::SemaUnsafeRequired,
                    "calling a method through a pointer requires an 'unsafe' block");
            }
            dispatch_place.projections.push_back(hir::HirProjection{
                hir::HirProjection::Kind::Deref, HirExprId{}, 0});
          }
          const HirExprId receiver_value = unit_.add_expr(
              receiver_type, member.base->span, hir::HirPlaceRead{dispatch_place});
          note_unknown_call_arguments(args, expr.span);
          const TypeId result_type =
              signature->returns_ref
                  ? types_.pointer_to(signature->return_type)
                  : signature->return_type;
          HirExprId call = add(result_type, hir::HirDynamicCall{receiver_value,
                                                                interface_type, *slot,
                                                                std::move(args)});
          if (signature->returns_ref) {
            if (unsafe_depth_ == 0) {
              error(expr.span, DiagId::DynamicRefSafe,
                    "dynamic ref-returning calls require an 'unsafe' block");
            }
            if (!want_ref_pointer) call = read_ref_result(call, expr.span);
          }
          return finish(call);
        }
        if (types_.kind(receiver_type) == TypeKind::Array &&
            interner_.view(member.field) == "length") {
          if (!call.args.empty()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "'length()' takes no arguments");
          }
          return finish(add(types_.isize_type(),
                            hir::HirIntLiteral{types_.info(receiver_type).length}));
        }
        if (types_.is_dynamic_array(receiver_type) &&
            interner_.view(member.field) == "length") {
          if (!call.args.empty()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "'length()' takes no arguments");
          }
          const HirExprId value = unit_.add_expr(
              receiver_type, member.base->span, hir::HirPlaceRead{*receiver});
          return finish(
              add(types_.isize_type(), hir::HirDynamicLength{value}));
        }
        if (types_.is_dynamic_array(receiver_type) &&
            interner_.view(member.field) == "ptr") {
          if (!call.args.empty()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "'ptr()' takes no arguments");
          }
          const TypeId element = types_.info(receiver_type).element;
          const HirExprId value = unit_.add_expr(
              receiver_type, member.base->span, hir::HirPlaceRead{*receiver});
          return finish(add(types_.pointer_to(element), hir::HirArrayData{value}));
        }
        if (types_.is_elements(receiver_type) &&
            interner_.view(member.field) == "length") {
          if (!call.args.empty()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "'length()' takes no arguments");
          }
          hir::HirPlace len_place = *receiver;
          len_place.projections.push_back(
              hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{}, 1});
          return finish(add(types_.isize_type(),
                            hir::HirPlaceRead{len_place}));
        }
        if (call.args.empty() &&
            interner_.view(member.field) == "to_string" &&
            is_formattable_builtin(receiver_type) &&
            !is_string_type(receiver_type)) {
          if (!call.type_args.empty()) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "method 'to_string' is not generic");
            return make_error(expr.span);
          }
          bool has_override = false;
          if (types_.is_enum(types_.unqualified(receiver_type)) ||
              types_.is_variant(types_.unqualified(receiver_type))) {
            const MethodResolution override_resolution =
                resolve_method(receiver_type, member.field);
            has_override = override_resolution.found;
          }
          if (!has_override) {
            const HirExprId receiver_value = unit_.add_expr(
                receiver_type, member.base->span, hir::HirPlaceRead{*receiver});
            return finish(build_builtin_to_string(receiver_value, expr.span));
          }
        }
        if (building_generic_body_) {
          HirExprId built_protocol = {};
          if (build_builtin_protocol_call(call, member, *receiver, receiver_type,
                                          expr.span, &built_protocol)) {
            return finish(built_protocol);
          }
        }
        if (!types_.is_struct(receiver_type) && !types_.is_class(receiver_type) &&
            !types_.is_variant(receiver_type) && !types_.is_enum(receiver_type)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "method call on a value that is not a struct, class, variant, or enum");
          return make_error(expr.span);
        }
        MethodResolution resolved = resolve_method(receiver_type, member.field);
        if (resolved.constraint_violation) {
          error(expr.span, DiagId::SemaUnsupported,
                "method '" + std::string(interner_.view(member.field)) + "' " +
                    resolved.constraint_message);
          return make_error(expr.span);
        }
        if (resolved.const_violation) {
          error(expr.span, DiagId::SemaConstMethod,
                "cannot call non-const method '" +
                    std::string(interner_.view(member.field)) +
                    "' through a const view");
          return make_error(expr.span);
        }
        if (resolved.ambiguous) {
          error(expr.span, DiagId::SemaAmbiguous,
                "ambiguous extension method '" +
                    std::string(interner_.view(member.field)) + "' for '" +
                    std::string(types_.name(receiver_type)) + "'");
          return make_error(expr.span);
        }
        // A non-generic member wins whenever it can bind the arguments; otherwise a
        // same-name generic member candidate takes the call (S06.3.R01).
        std::optional<GenericMethodResolution> generic_probe;
        if (call.type_args.empty() && (resolved.found || !resolved.overloads.empty())) {
          GenericMethodResolution probe =
              resolve_generic_method_decl(receiver_type, member.field);
          if (!probe.candidates.empty()) generic_probe = std::move(probe);
        }
        if (generic_probe.has_value()) {
          if (!resolved.overloads.empty()) {
            bool any_viable = false;
            for (FuncId candidate : resolved.overloads) {
              if (function_accepts_arguments(candidate, call.args, 1)) {
                any_viable = true;
                break;
              }
            }
            if (!any_viable) {
              resolved.overloads.clear();
              resolved.found = false;
            }
          } else if (resolved.found &&
                     !function_accepts_arguments(resolved.id, call.args, 1)) {
            resolved.found = false;
          }
        }
        if (!resolved.overloads.empty()) {
          const auto chosen = choose_overload(resolved.overloads, call.args, 1, expr.span,
                                              interner_.view(member.field));
          if (!chosen.has_value()) return make_error(expr.span);
          resolved.id = *chosen;
          resolved.found = true;
        }
        if (!resolved.found) {
          const GenericMethodResolution generic =
              generic_probe.has_value()
                  ? *generic_probe
                  : resolve_generic_method_decl(receiver_type, member.field);
          const GenericMethodChoice chosen = choose_generic_method(
              generic.candidates, call, expr.span, interner_.view(member.field), false,
              expected);
          if (chosen.reported) return make_error(expr.span);
          if (chosen.declaration != nullptr) {
            const GenericMethodDecl* generic_decl = chosen.declaration;
            std::vector<TypeId> explicit_types;
            explicit_types.reserve(call.type_args.size());
            for (const ast::TypeExpr* argument : call.type_args) {
              explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                           : types_.error_type());
            }
            std::vector<HirExprId> generic_args;
            hir::HirPlace receiver_place = *receiver;
            bool receiver_via_pointer = via_pointer;
            if (generic_decl->declaration != nullptr &&
                generic_decl->declaration->is_move_method) {
              const auto prepared = prepare_move_receiver(
                  *member.base, receiver_type, expr.span, via_pointer, receiver);
              if (!prepared.has_value()) return make_error(expr.span);
              receiver_place = *prepared;
              receiver_type = types_.unqualified(receiver_type);
              receiver_via_pointer = false;
            }
            if (auto instance = resolve_generic_method(
                    receiver_type, *generic_decl, member, receiver_place,
                    receiver_via_pointer, call, expr.span, generic_args,
                    call.type_args.empty() ? nullptr : &explicit_types, false,
                    expected, &chosen.bindings)) {
              check_const_object_call(receiver_type, receiver_place,
                                      unit_.function(*instance).is_const_method, expr.span);
              fill_default_arguments(*instance, generic_args, expr.span);
              const TypeId result = unit_.function(*instance).return_type;
              note_call_arguments(*instance, 0, generic_args, expr.span);
              HirExprId call =
                  add(result, hir::HirCall{*instance, std::move(generic_args)});
              if (unit_.function(*instance).returns_ref) {
                call = read_ref_result(call, expr.span);
              }
              return finish(call);
            }
            return make_error(expr.span);
          }
          if (resolved.has_invisible || generic.has_invisible) {
            const std::uint32_t unit = resolved.has_invisible
                                           ? resolved.invisible_unit
                                           : generic.invisible_unit;
            if (resolved.has_invisible && resolved.invisible_private) {
              error(expr.span, DiagId::SemaPrivateAccess,
                    "extension method '" + std::string(interner_.view(member.field)) +
                        "' is private to unit '" +
                        std::string(programs_[unit]->unit_name) + "'");
            } else {
              error(expr.span, DiagId::SemaUnknownName,
                    "extension method '" + std::string(interner_.view(member.field)) +
                        "' is not visible; add 'use " +
                        std::string(programs_[unit]->unit_name) + ";'");
            }
            return make_error(expr.span);
          }
          if (rejected_interface_extension_methods_.contains(
                  method_key(receiver_type, member.field))) {
            // The extension was found and rejected during materialization; the primary
            // diagnostic is already reported.
            return make_error(expr.span);
          }
          // std.algorithm is not loaded unless imported, so its hidden cursor terminal
          // extensions cannot be discovered the way std.cursors' extensions are. Point at
          // the missing import instead of claiming the method does not exist.
          {
            static constexpr std::string_view kAlgorithmTerminals[] = {
                "count", "fold", "for_each", "any", "all", "find_index"};
            const std::string_view method_name = interner_.view(member.field);
            if (std::find(std::begin(kAlgorithmTerminals), std::end(kAlgorithmTerminals),
                          method_name) != std::end(kAlgorithmTerminals)) {
              error(expr.span, DiagId::SemaUnknownName,
                    "extension method '" + std::string(method_name) +
                        "' is not visible; add 'use std.algorithm;'");
              return make_error(expr.span);
            }
          }
          const TypeId display_type = types_.unqualified(receiver_type);
          const char* kind_label = types_.is_class(display_type) ? "class"
                                   : types_.is_interface_value(display_type) ? "interface"
                                   : types_.is_variant(display_type) ? "variant"
                                   : "struct";
          error(expr.span, DiagId::SemaUnknownName,
                std::string(kind_label) + " '" + std::string(types_.name(display_type)) +
                    "' has no method '" + std::string(interner_.view(member.field)) + "'");
          return make_error(expr.span);
        }
        const FuncId callee = resolved.id;
        if (!call.type_args.empty()) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "method '" + std::string(interner_.view(member.field)) +
                    "' is not generic");
        }
        const hir::HirFunction& function = unit_.function(callee);
        if (function.is_unsafe && unsafe_depth_ == 0) {
          error(expr.span, DiagId::SemaUnsafeRequired,
                "calling unsafe method '" + std::string(interner_.view(member.field)) +
                    "' requires an 'unsafe' block");
        }
        if (method_private_[method_key(receiver_type, member.field)] &&
            current_method_owner_ != receiver_type) {
          error(expr.span, DiagId::SemaPrivateAccess,
                "method '" + std::string(interner_.view(member.field)) + "' of '" +
                    std::string(types_.name(receiver_type)) + "' is private");
        }
        if (current_method_is_const_ && !function.is_const_method &&
            receiver->local == current_this_) {
          error(expr.span, DiagId::SemaConstMethod,
                "const method cannot call a non-const method on 'this'");
        }
        check_const_object_call(receiver_type, *receiver, function.is_const_method, expr.span);
        if (!function.is_const_method && !function.is_move_method &&
            place_is_const(*receiver)) {
          // A `const` local, `const ref` parameter, or const view is readonly
          // (11 S11.2.R01.4): non-const methods need a mutable view. `move` methods keep
          // their own const handling (copyable receivers copy through a const view).
          error(expr.span, DiagId::SemaConstMethod,
                "cannot call a non-const method on a const receiver");
        }
        const bool const_receiver_move =
            function.is_move_method &&
            (types_.is_const(receiver_type) ||
             (receiver.has_value() && place_is_const(*receiver)));
        if (function.is_move_method) {
          const auto prepared = prepare_move_receiver(
              *member.base, receiver_type, expr.span, via_pointer, receiver);
          if (!prepared.has_value()) return make_error(expr.span);
          receiver = *prepared;
          receiver_type = types_.unqualified(receiver_type);
          via_pointer = false;
        }
        if (call.args.size() + 1 > function.params.size()) {
          error(expr.span, DiagId::SemaArgumentCount,
                "method '" + std::string(interner_.view(member.field)) + "' expects " +
                    std::to_string(function.params.size() - 1) + " argument(s), got " +
                    std::to_string(call.args.size()));
        }

        std::vector<HirExprId> args;
        args.reserve(call.args.size() + 1);
        std::vector<TypeId> param_types;
        std::vector<hir::ParamMode> param_modes;
        param_types.reserve(function.params.size());
        param_modes.reserve(function.params.size());
        for (LocalId param : function.params) {
          param_types.push_back(function.locals[param.value()].type);
          param_modes.push_back(function.locals[param.value()].mode);
        }
        if (types_.is_class(receiver_type)) {
          // Class methods take the handle itself as `this`; `p->m()` reads the handle
          // through a checked dereference of the pointer place.
          hir::HirPlace handle_place = *receiver;
          if (via_pointer) {
            if (!promoted_receiver && unsafe_depth_ == 0) {
              error(member.base->span, DiagId::SemaUnsafeRequired,
                    "calling a method through a pointer requires an 'unsafe' block");
            }
            handle_place.projections.push_back(hir::HirProjection{
                hir::HirProjection::Kind::Deref, HirExprId{}, 0});
          }
          args.push_back(unit_.add_expr(receiver_type, member.base->span,
                                        hir::HirPlaceRead{handle_place}));
        } else if (via_pointer) {
          if (!promoted_receiver && unsafe_depth_ == 0) {
            error(member.base->span, DiagId::SemaUnsafeRequired,
                  "calling a method through a pointer requires an 'unsafe' block");
          }
          if (promoted_receiver) {
            // The promoted call is safe by the `unsafe promote *p` author assertion. Address of
            // the dereferenced place reuses the normal place null check and yields the same
            // pointer as `this`.
            hir::HirPlace dereferenced = *receiver;
            dereferenced.projections.push_back(hir::HirProjection{
                hir::HirProjection::Kind::Deref, HirExprId{}, 0});
            dereferenced.projections.back().trusted = true;
            args.push_back(unit_.add_expr(types_.pointer_to(receiver_type),
                                          member.base->span,
                                          hir::HirAddressOf{dereferenced}));
          } else {
            args.push_back(unit_.add_expr(types_.pointer_to(receiver_type),
                                          member.base->span,
                                          hir::HirPlaceRead{*receiver}));
          }
        } else {
          require_aligned_place(*receiver, receiver_type, member.base->span,
                                "method receiver");
          if (!function.is_const_method) {
            check_para_place_use(*receiver, member.base->span,
                                 "call a non-const method on");
          }
          args.push_back(unit_.add_expr(types_.pointer_to(receiver_type), member.base->span,
                                        hir::HirAddressOf{*receiver}));
        }
        for (std::size_t i = 0; i < call.args.size(); ++i) {
          const bool variadic_tail =
              function.is_variadic && i + 1 >= param_types.size();
          HirExprId arg;
          if (variadic_tail) {
            arg = materialize_copy(build_expr(*call.args[i], TypeId{}), expr.span);
          } else {
            const TypeId expected_arg =
                i + 1 < param_types.size() ? param_types[i + 1] : types_.error_type();
            const hir::ParamMode mode =
                i + 1 < param_modes.size() ? param_modes[i + 1] : hir::ParamMode::Value;
            const hir::HirLocal parameter{InternedString{}, expected_arg, true, false,
                                          expr.span, false, mode};
            arg = materialize_copy(build_argument(*call.args[i], parameter, expr.span),
                                   expr.span);
          }
          if (variadic_tail) {
            const TypeId arg_type = unit_.expr(arg).type;
            if (!types_.is_error(arg_type) && !c_abi_compatible(arg_type)) {
              error(call.args[i]->span, DiagId::SemaTypeMismatch,
                    "variadic argument type is not C-compatible");
            }
          }
          args.push_back(arg);
        }
        if (!function.is_variadic) fill_default_arguments(callee, args, expr.span);
        note_call_arguments(callee, 0, args, expr.span);
        HirExprId call_expr = add(function.return_type, hir::HirCall{callee, std::move(args)});
        if (const_receiver_move && types_.valid(function.return_type) &&
            !types_.is_void(function.return_type) &&
            !types_.is_error(function.return_type) &&
            !types_.is_const(function.return_type)) {
          // A copy of a const receiver keeps the const view: consuming methods such as
          // Option<C>.unwrap() yield a const result instead of a mutable alias.
          const TypeId view = types_.const_type(function.return_type);
          call_expr = add(view, hir::HirConvert{call_expr});
        }
        if (unit_.function(callee).returns_ref && !want_ref_pointer) {
          call_expr = read_ref_result(call_expr, expr.span);
        }
        return finish(call_expr);
      }
  }
  return make_error(expr.span);
}
}  // namespace muc
