// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      interface extension collection and lazy per-receiver materialization
// not:       type extension declarations and generic instantiation
// pass:      sema → hir
// concept:   interface extension methods

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"

namespace muc {

using namespace hir_detail;

bool HirBuilder::same_interface_extension_signature(const ast::FuncDecl& left,
                                                    const ast::FuncDecl& right) {
  if (left.is_static_method != right.is_static_method ||
      left.is_const_method != right.is_const_method ||
      left.type_params.size() != right.type_params.size() ||
      left.params.size() != right.params.size()) {
    return false;
  }
  const auto normalized_mode = [](ast::ParamMode mode) {
    return mode == ast::ParamMode::Const ? ast::ParamMode::Value : mode;
  };
  for (std::size_t i = 0; i < left.params.size(); ++i) {
    const ast::Param& lp = left.params[i];
    const ast::Param& rp = right.params[i];
    if (normalized_mode(lp.mode) != normalized_mode(rp.mode)) return false;
    if (lp.type == nullptr || rp.type == nullptr) {
      if (lp.type != rp.type) return false;
      continue;
    }
    if (!left.type_params.empty()) {
      if (sources_.text(lp.type->span) != sources_.text(rp.type->span)) return false;
      continue;
    }
    const TypeId lt = lower_type(*lp.type);
    const TypeId rt = lower_type(*rp.type);
    if (types_.is_error(lt) || types_.is_error(rt)) continue;
    if (types_.unqualified(lt) != types_.unqualified(rt)) return false;
  }
  return true;
}

void HirBuilder::collect_interface_extensions_for_type(
    const ast::ExtendDecl* declaration, TypeId interface_type, std::uint32_t unit) {
  if (declaration == nullptr || declaration->target == nullptr) return;
  const auto found = interface_decl_by_type_.find(interface_type.value());
  if (found == interface_decl_by_type_.end() || found->second.first == nullptr) {
    error(declaration->target->span, DiagId::SemaUnknownName,
          "missing interface declaration for '" + type_name(interface_type) + "'");
    return;
  }
  const ast::InterfaceDecl* interface_decl = found->second.first;
  const std::uint32_t interface_unit = found->second.second;
  if (!can_see_from(unit, interface_unit,
                    effective_visibility(interface_decl->visibility))) {
    error(declaration->target->span, DiagId::SemaPrivateAccess,
          "interface '" + type_name(interface_type) + "' is not visible here");
    return;
  }
  const ast::Visibility visibility = effective_visibility(declaration->visibility);
  auto& methods = interface_extensions_[interface_decl];
  for (const ast::FuncDecl* method : declaration->methods) {
    if (method == nullptr) continue;
    record_extension_visibility(method, visibility);
    const bool duplicate = std::any_of(
        methods.begin(), methods.end(),
        [&](const InterfaceExtensionMethod& existing) {
          return existing.unit == unit && existing.declaration != nullptr &&
                 existing.declaration->name == method->name &&
                 same_interface_extension_signature(*existing.declaration, *method) &&
                 same_constraint_list(existing.declaration->type_constraints,
                                      method->type_constraints) &&
                 same_outer_constraint_list(existing.declaration->outer_constraints,
                                            method->outer_constraints);
        });
    if (duplicate) {
      error(method->span, DiagId::SemaDuplicateName,
            "duplicate interface extension method '" +
                std::string(interner_.view(method->name)) + "' for '" +
                type_name(interface_type) + "'");
      continue;
    }
    methods.push_back({method, unit, visibility, {}});
  }
}

void HirBuilder::collect_interface_extensions_for_template(
    const std::vector<BuiltinExtension>& extensions,
    const ast::InterfaceDecl* interface_decl, std::uint32_t interface_unit) {
  if (interface_decl == nullptr) return;
  std::size_t type_param_count = 0;
  bool has_value_params = false;
  for (std::size_t i = 0; i < interface_decl->type_params.size(); ++i) {
    if (i < interface_decl->value_params.size() && interface_decl->value_params[i]) {
      has_value_params = true;
    } else {
      ++type_param_count;
    }
  }
  const std::string interface_name(interner_.view(interface_decl->name));
  const ast::Visibility interface_visibility =
      effective_visibility(interface_decl->visibility);
  auto& methods = interface_extensions_[interface_decl];
  for (const BuiltinExtension& extension : extensions) {
    if (extension.declaration == nullptr) continue;
    if (extension.has_target_unit && extension.target_unit != interface_unit) {
      error(extension.span, DiagId::SemaUnknownName,
            "unit '" +
                std::string(programs_[extension.target_unit]->unit_name) +
                "' has no generic interface '" + interface_name + "'");
      continue;
    }
    if (!can_see_from(extension.unit, interface_unit, interface_visibility)) {
      error(extension.span, DiagId::SemaPrivateAccess,
            "interface '" + interface_name + "' is not visible here");
      continue;
    }
    if (has_value_params || !extension.value_params.empty()) {
      error(extension.span, DiagId::SemaUnsupported,
            "generic interface extension with value parameters is not supported yet");
      continue;
    }
    if (extension.type_params.size() != type_param_count) {
      error(extension.span, DiagId::SemaArgumentCount,
            "generic interface extension '" + interface_name + "' expects " +
                std::to_string(type_param_count) + " type argument(s), got " +
                std::to_string(extension.type_params.size()));
      continue;
    }
    record_extension_visibility(extension.declaration, extension.visibility);
    const bool duplicate = std::any_of(
        methods.begin(), methods.end(),
        [&](const InterfaceExtensionMethod& existing) {
          return existing.unit == extension.unit && existing.declaration != nullptr &&
                 existing.declaration->name == extension.declaration->name &&
                 same_interface_extension_signature(*existing.declaration,
                                                    *extension.declaration) &&
                 same_constraint_list(existing.declaration->type_constraints,
                                      extension.declaration->type_constraints) &&
                 same_outer_constraint_list(existing.declaration->outer_constraints,
                                            extension.declaration->outer_constraints);
        });
    if (duplicate) {
      error(extension.declaration->span, DiagId::SemaDuplicateName,
            "duplicate interface extension method '" +
                std::string(interner_.view(extension.declaration->name)) + "' for '" +
                interface_name + "'");
      continue;
    }
    methods.push_back(
        {extension.declaration, extension.unit, extension.visibility,
         extension.type_params});
  }
}

void HirBuilder::ensure_interface_extensions(TypeId owner, InternedString name) {
  const TypeId base = types_.unqualified(owner);
  if (!types_.valid(base) || types_.is_error(base)) return;
  if (!types_.is_struct(base) && !types_.is_class(base)) return;
  const std::uint64_t key = method_key(base, name);
  if (const auto member = method_ids_.find(key);
      member != method_ids_.end() && !is_extension_method(key)) {
    return;
  }
  if (const auto generic = generic_methods_.find(key);
      generic != generic_methods_.end() && !generic->second.is_extension) {
    return;
  }
  const std::string guard_key =
      std::to_string(base.value()) + ":" + std::to_string(name.value());
  if (!interface_extension_materializing_.insert(guard_key).second) return;

  std::vector<TypeId> ordered;
  const auto append_interface = [&](TypeId interface_type) {
    if (std::find(ordered.begin(), ordered.end(), interface_type) == ordered.end()) {
      ordered.push_back(interface_type);
    }
  };
  for (TypeId interface_type :
       visible_conformed_interfaces_from(base, current_unit_)) {
    append_interface(interface_type);
    std::vector<TypeId> supers;
    collect_supers(interface_type, supers);
    for (TypeId super : supers) append_interface(super);
  }

  for (TypeId interface_type : ordered) {
    const auto decl_it = interface_decl_by_type_.find(interface_type.value());
    if (decl_it == interface_decl_by_type_.end() || decl_it->second.first == nullptr) {
      continue;
    }
    const auto extensions = interface_extensions_.find(decl_it->second.first);
    if (extensions == interface_extensions_.end()) continue;
    std::vector<TypeId> interface_arguments;
    if (const auto args = generic_instance_args_.find(interface_type.value());
        args != generic_instance_args_.end()) {
      interface_arguments = args->second.type_arguments;
    }
    for (const InterfaceExtensionMethod& extension : extensions->second) {
      if (extension.declaration == nullptr || extension.declaration->name != name) {
        continue;
      }
      if (extension.target_type_params.size() != interface_arguments.size()) continue;
      auto& materialized = materialized_interface_extensions_[extension.declaration];
      if (!materialized.insert(base.value()).second) continue;
      materialize_interface_extension(base, extension, interface_arguments);
    }
  }
  interface_extension_materializing_.erase(guard_key);
}

void HirBuilder::materialize_interface_extension(
    TypeId owner, const InterfaceExtensionMethod& extension,
    const std::vector<TypeId>& interface_arguments) {
  const ast::FuncDecl* method = extension.declaration;
  if (method == nullptr) return;
  const TypeId base = types_.unqualified(owner);
  const std::uint64_t key = method_key(base, method->name);
  if (const auto member = method_ids_.find(key);
      member != method_ids_.end() && !is_extension_method(key)) {
    return;
  }
  if (const auto generic = generic_methods_.find(key);
      generic != generic_methods_.end() && !generic->second.is_extension) {
    return;
  }

  std::vector<std::pair<InternedString, TypeId>> owner_bindings;
  owner_bindings.emplace_back(interner_.intern("Self"), base);
  for (std::size_t i = 0; i < extension.target_type_params.size(); ++i) {
    owner_bindings.emplace_back(extension.target_type_params[i],
                                interface_arguments[i]);
  }

  if (!method->type_params.empty()) {
    GenericMethodDecl generic;
    generic.declaration = method;
    generic.unit = extension.unit;
    generic.owner = base;
    generic.is_extension = true;
    generic.owner_bindings = std::move(owner_bindings);
    if (const auto primary = generic_methods_.find(key);
        primary != generic_methods_.end()) {
      if (!primary->second.is_extension) return;
      generic.ordinal =
          1 + static_cast<std::uint32_t>(extra_generic_extension_methods_[key].size());
      extra_generic_extension_methods_[key].push_back(std::move(generic));
    } else {
      generic.ordinal = 0;
      generic_methods_.emplace(key, std::move(generic));
    }
    return;
  }

  if (method->is_move_method &&
      (method->is_const_method || method->is_static_method || method->returns_ref)) {
    error(method->span, DiagId::SemaUnsupported,
          "a move receiver is only allowed on a non-static, non-const value method");
    return;
  }
  if (method->is_move_method && types_.is_class(base)) {
    rejected_interface_extension_methods_.insert(key);
    error(method->span, DiagId::SemaUnsupported,
          "a move receiver is only allowed on a struct or variant");
    return;
  }

  const std::uint32_t saved_unit = current_unit_;
  const FuncId saved_function = current_func_id_;
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  const bool saved_allow_self = allow_self_in_types_;
  current_unit_ = extension.unit;
  allow_self_in_types_ = true;
  for (const auto& [parameter, argument] : owner_bindings) {
    type_bindings_[parameter] = argument;
  }

  hir::HirFunction lowered;
  const std::string display =
      std::string(types_.name(base)) + "." + std::string(interner_.view(method->name));
  lowered.name = interner_.intern(
      display + ".__iface_ext_" + std::to_string(interface_extension_instance_counter_++));
  lowered.return_type = method->return_type != nullptr ? lower_type(*method->return_type)
                                                       : types_.error_type();
  lowered.returns_ref = method->returns_ref;
  lowered.returns_const_ref = method->returns_const_ref;
  lowered.is_noexcept = method->is_noexcept;
  lowered.is_unsafe = method->is_unsafe;
  lowered.is_const_method = method->is_const_method;
  lowered.is_move_method = method->is_move_method;
  lowered.is_static_method = false;
  lowered.is_extension = true;
  lowered.is_class_method = types_.is_class(base);
  lowered.method_owner = base;
  check_ref_return_type(lowered, method->span);
  const LocalId this_local{0};
  const TypeId this_base =
      method->is_const_method ? types_.const_type(base) : base;
  const TypeId this_type =
      types_.is_class(base) ? this_base : types_.pointer_to(this_base);
  lowered.locals.push_back(
      {interner_.intern("this"), this_type, true, false, method->span, false});
  lowered.params.push_back(this_local);
  std::unordered_map<InternedString, bool> seen_params;
  for (const ast::Param& param : method->params) {
    TypeId type = param.type != nullptr ? lower_type(*param.type) : types_.error_type();
    if (types_.is_void(type)) {
      error(param.span, DiagId::SemaVoidValue, "parameter cannot have type 'void'");
      type = types_.error_type();
    }
    if (!param.name.valid()) continue;
    if (!seen_params.emplace(param.name, true).second) {
      error(param.span, DiagId::SemaDuplicateName,
            "duplicate parameter '" + std::string(interner_.view(param.name)) + "'");
      continue;
    }
    const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
    const bool by_ref = param.mode == ast::ParamMode::Ref ||
                        param.mode == ast::ParamMode::ConstRef ||
                        param.mode == ast::ParamMode::Move;
    const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
    const hir::ParamMode stored_mode =
        by_ref || param.mode == ast::ParamMode::Move ? param_mode(param.mode)
                                                     : hir::ParamMode::Value;
    lowered.locals.push_back({param.name, local_type, true, param_is_const(param.mode),
                              param.span, by_ref, stored_mode});
    lowered.params.push_back(local);
  }
  if (lowered.is_const_method && lowered.returns_ref && !lowered.returns_const_ref) {
    error(method->span, DiagId::SemaConstAssignment,
          "a const method must return a const ref, not a mutable ref");
  }
  const bool defaults_ok = validate_default_arguments(method->params, true, method->span);
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
  record_extension_function(id, method);
  if (defaults_ok) store_default_arguments(id, method->params, 1);
  if (const auto member = method_ids_.find(key);
      member != method_ids_.end() && !is_extension_method(key)) {
    // An own member appeared while lowering the signature; keep member priority.
  } else if (method_ids_.contains(key)) {
    extra_extension_methods_[key].push_back({id, extension.unit});
  } else {
    method_ids_.emplace(key, id);
    method_private_.emplace(key, false);
    extension_method_units_.emplace(key, extension.unit);
  }
  register_method_constraints(id, method->outer_constraints, extension.unit, owner_bindings);
  if (method_constraints_hold(id)) {
    bodies_.push_back({id, method, nullptr, base, this_local, method->is_const_method,
                       extension.unit, owner_bindings, {}, false, {}});
  }

  current_unit_ = saved_unit;
  current_func_id_ = saved_function;
  if (saved_function.valid()) current_ = &unit_.function(saved_function);
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  allow_self_in_types_ = saved_allow_self;
}

}  // namespace muc
