// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      generic interface instantiation and default-method synthesis
// not:       generic class/variant instantiation
// pass:      sema → hir
// concept:   interface instantiation

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"
#include "config/generic_limits.hpp"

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

TypeId HirBuilder::instantiate_interface(
    const ast::InterfaceDecl* declaration, std::uint32_t unit,
    const std::vector<TypeId>& arguments,
    const std::vector<std::int64_t>& value_arguments, Span span,
    std::uint32_t ordinal) {
  std::size_t type_param_count = 0;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    if (i >= declaration->value_params.size() || !declaration->value_params[i]) {
      ++type_param_count;
    }
  }
  if (arguments.size() != type_param_count ||
      value_arguments.size() + type_param_count != declaration->type_params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "generic interface expects " +
              std::to_string(declaration->type_params.size()) + " argument(s), got " +
              std::to_string(arguments.size() + value_arguments.size()));
    return types_.error_type();
  }
  std::string instance_key = "gi" + std::to_string(unit) + "$" +
                             std::string(interner_.view(declaration->name));
  if (ordinal != 0) instance_key += "#" + std::to_string(ordinal);
  instance_key += "<";
  for (TypeId argument : arguments) {
    instance_key += std::to_string(argument.value()) + ",";
  }
  for (std::int64_t value : value_arguments) {
    instance_key += "v" + std::to_string(value) + ",";
  }
  instance_key += ">";
  if (const auto cached = interface_instances_.find(instance_key);
      cached != interface_instances_.end()) {
    return cached->second;
  }
  if (!interface_instances_in_progress_.insert(instance_key).second) {
    error(span, DiagId::SemaUnsupported,
          "recursive generic interface instantiation is not allowed");
    return types_.error_type();
  }

  InstantiationDepthGuard depth_guard(generic_depth_);
  if (generic_depth_ > kGenericInstantiationLimit) {
    error(span, DiagId::SemaUnsupported,
          "generic instantiation does not terminate (more than " +
              std::to_string(kGenericInstantiationLimit) + " nested instances)");
    return types_.error_type();
  }
  if (!reserve_generic_instantiation(span)) {
    interface_instances_in_progress_.erase(instance_key);
    return types_.error_type();
  }
  std::string display = std::string(interner_.view(declaration->name)) + "<";
  {
    std::size_t type_index = 0;
    std::size_t value_index = 0;
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      if (i != 0) display += ", ";
      const bool is_value =
          i < declaration->value_params.size() && declaration->value_params[i];
      if (is_value) {
        display += std::to_string(value_arguments[value_index++]);
      } else {
        display += type_name(arguments[type_index++]);
      }
    }
  }
  display += ">";

  const std::uint32_t saved_unit = current_unit_;
  current_unit_ = unit;
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  std::vector<InternedString> type_param_names;
  std::vector<ast::ConstraintExpr*> type_constraints;
  std::vector<std::pair<InternedString, TypeId>> type_bindings;
  std::vector<std::pair<InternedString, std::int64_t>> value_bindings;
  {
    std::size_t type_index = 0;
    std::size_t value_index = 0;
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      const bool is_value =
          i < declaration->value_params.size() && declaration->value_params[i];
      if (is_value) {
        const std::int64_t value = value_arguments[value_index++];
        value_bindings_[declaration->type_params[i]] = value;
        value_bindings.emplace_back(declaration->type_params[i], value);
        continue;
      }
      const TypeId argument = arguments[type_index++];
      type_bindings_[declaration->type_params[i]] = argument;
      type_bindings.emplace_back(declaration->type_params[i], argument);
      type_param_names.push_back(declaration->type_params[i]);
      type_constraints.push_back(i < declaration->type_constraints.size()
                                     ? declaration->type_constraints[i]
                                     : nullptr);
    }
  }
  bool has_infer_argument = false;
  for (TypeId argument : arguments) {
    if (types_.contains_infer(argument)) has_infer_argument = true;
  }
  if (!has_infer_argument) {
    // Reports violated constraints; interface instantiation continues for error recovery.
    (void)check_type_constraints(type_param_names, type_constraints, arguments, span,
                                 interner_.view(declaration->name));
  }
  const TypeId interface_type = types_.interface_type(instance_key, display);
  const auto saved_override = current_generic_type_override_;
  GenericTypeOverride type_override{
      GenericTypeOverride::Kind::Interface,
      std::string(interner_.view(declaration->name)), unit, ordinal, declaration};
  current_generic_type_override_ = type_override;
  generic_type_origins_[interface_type.value()] = type_override;
  type_decl_units_[interface_type.value()] = unit;
  interface_decl_by_type_[interface_type.value()] = {declaration, unit};
  if (declaration->is_sealed) sealed_interfaces_.insert(interface_type.value());
  interface_instances_[instance_key] = interface_type;
  generic_instance_args_[interface_type.value()] = {
      std::string(interner_.view(declaration->name)), arguments, value_arguments};
  if (has_infer_argument) {
    // A pattern interface is only a type shape for unification/substitution; the
    // concrete interface is built once the inference variables are solved.
    types_.mark_contains_infer(interface_type);
    interface_instance_decls_[interface_type.value()] = {declaration, unit};
    interface_instance_bindings_[interface_type.value()] = type_bindings;
    interface_instance_value_bindings_[interface_type.value()] = value_bindings;
    current_unit_ = saved_unit;
    type_bindings_ = saved_bindings;
    value_bindings_ = saved_values;
    interface_instances_in_progress_.erase(instance_key);
    current_generic_type_override_ = saved_override;
    return interface_type;
  }

  std::vector<InterfaceSig> signatures;
  std::vector<TypeId> supers;
  const auto same_signature = [](const InterfaceSig& left, const InterfaceSig& right) {
    if (left.name != right.name) return false;
    if (left.is_static != right.is_static) return false;
    if (!left.is_operator) {
      return left.params == right.params && left.param_modes == right.param_modes;
    }
    return left.params == right.params && left.return_type == right.return_type &&
           left.is_const == right.is_const;
  };
  for (const ast::TypeExpr* super : declaration->supers) {
    TypeId lowered = super != nullptr ? types_.unqualified(lower_type(*super))
                                      : types_.error_type();
    if (types_.is_dynamic_interface(lowered)) lowered = types_.info(lowered).element;
    if (types_.is_interface(lowered)) {
      supers.push_back(lowered);
      if (const std::vector<InterfaceSig>* inherited = interface_signatures(lowered);
          inherited != nullptr) {
        for (const InterfaceSig& signature : *inherited) {
          if (std::none_of(signatures.begin(), signatures.end(),
                           [&](const InterfaceSig& existing) {
                             return same_signature(existing, signature) &&
                                    same_interface_constraints(existing, signature);
                           })) {
            signatures.push_back(signature);
          }
        }
      }
    }
  }
  interface_supers_[interface_type.value()] = supers;
  for (TypeId super : supers) {
    if (sealed_interfaces_.contains(super.value()) && !declaration->is_sealed) {
      error(declaration->span, DiagId::SemaUnsupported,
            "a sub-interface of a sealed interface must be sealed");
    }
  }

  const bool saved_allow_self = allow_self_in_types_;
  allow_self_in_types_ = true;
  for (const ast::InterfaceMethodDecl& method : declaration->methods) {
    (void)validate_default_arguments(method.params, false, method.span);
    const auto saved_method_bindings = type_bindings_;
    const auto saved_method_values = value_bindings_;
    for (std::size_t i = 0; i < method.type_params.size(); ++i) {
      if (i < method.value_params.size() && method.value_params[i]) {
        value_bindings_[method.type_params[i]] = 0;
      } else {
        type_bindings_[method.type_params[i]] = types_.error_type();
      }
    }
    InterfaceSig signature;
    signature.name = method.name;
    signature.return_type = method.return_type != nullptr ? lower_type(*method.return_type)
                                                          : types_.void_type();
    for (const ast::Param& param : method.params) {
      if (param.mode == ast::ParamMode::Move) {
        error(param.span, DiagId::SemaUnsupported,
              "move parameters are not supported on interface members yet");
      }
      signature.params.push_back(param.type != nullptr ? lower_type(*param.type)
                                                       : types_.error_type());
      signature.param_names.push_back(param.name);
      signature.param_modes.push_back(param_mode(param.mode));
    }
    signature.type_params = method.type_params;
    signature.type_constraints = method.type_constraints;
    signature.value_params = method.value_params;
    signature.is_const = method.is_const;
    signature.is_noexcept = method.is_noexcept;
    signature.is_static = method.is_static;
    signature.is_unsafe = method.is_unsafe;
    signature.is_virtual = !method.is_static && (method.is_virtual || method.body == nullptr);
    signature.is_final = method.is_final;
    signature.returns_ref = method.returns_ref;
    signature.returns_const_ref = method.returns_const_ref;
    if (!method.is_static && signature.is_const && signature.returns_ref &&
        !signature.returns_const_ref) {
      error(method.span, DiagId::SemaConstAssignment,
            "a const interface method must return a const ref, not a mutable ref");
    }
    signature.declaration = &method;
    signature.is_operator = method.is_operator;
    signature.operator_symbol = method.operator_symbol;
    if (const auto existing = std::find_if(
            signatures.begin(), signatures.end(),
            [&](const InterfaceSig& candidate) {
              return same_signature(candidate, signature) &&
                     same_interface_constraints(candidate, signature);
            });
        existing != signatures.end()) {
      const bool declared_here =
          existing->declaration != nullptr &&
          std::any_of(declaration->methods.begin(), declaration->methods.end(),
                      [&](const ast::InterfaceMethodDecl& own) {
                        return &own == existing->declaration;
                      });
      if (declared_here) {
        error(method.span, DiagId::SemaDuplicateName,
              "duplicate interface method '" +
                  std::string(interner_.view(method.name)) + "'");
      } else {
        *existing = std::move(signature);
      }
    } else {
      signatures.push_back(std::move(signature));
    }
    type_bindings_ = saved_method_bindings;
    value_bindings_ = saved_method_values;
  }
  allow_self_in_types_ = saved_allow_self;
  interface_sigs_[interface_type.value()] = std::move(signatures);
  interface_instance_decls_[interface_type.value()] = {declaration, unit};
  interface_instance_bindings_[interface_type.value()] = std::move(type_bindings);
  interface_instance_value_bindings_[interface_type.value()] = std::move(value_bindings);
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  current_unit_ = saved_unit;
  interface_instances_in_progress_.erase(instance_key);
  current_generic_type_override_ = saved_override;
  return interface_type;
}

const ast::FuncDecl* HirBuilder::synthetic_interface_func(
    const ast::InterfaceMethodDecl& method) {
  if (const auto found = synthetic_interface_funcs_.find(&method);
      found != synthetic_interface_funcs_.end()) {
    return found->second;
  }
  synthetic_func_decls_.emplace_back(
      method.span, ast::Visibility::Public, method.is_unsafe, method.returns_ref,
      method.return_type, method.name, method.params, method.body);
  ast::FuncDecl& function = synthetic_func_decls_.back();
  function.type_params = method.type_params;
  function.type_constraints = method.type_constraints;
  function.value_params = method.value_params;
  function.is_static_method = true;
  function.is_noexcept = method.is_noexcept;
  function.returns_const_ref = method.returns_const_ref;
  synthetic_interface_funcs_[&method] = &function;
  return &function;
}

std::optional<FuncId> HirBuilder::synthesize_static_interface_default(
    TypeId interface_type, const InterfaceSig& signature) {
  if (signature.declaration == nullptr || signature.declaration->body == nullptr) {
    return std::nullopt;
  }
  if (!signature.type_params.empty()) {
    error(signature.declaration->span, DiagId::SemaUnsupported,
          "generic static interface defaults are not implemented yet");
    return std::nullopt;
  }
  const std::uint64_t key = method_key(interface_type, signature.name);
  if (const auto cached = static_method_ids_.find(key);
      cached != static_method_ids_.end()) {
    return cached->second;
  }
  const auto mentions_self = [&](const auto& self, TypeId type) -> bool {
    if (type == types_.self_type()) return true;
    if (!types_.valid(type)) return false;
    if (types_.is_pointer(type) || types_.is_dynamic_array(type) ||
        types_.kind(type) == TypeKind::Array) {
      return self(self, types_.info(type).element);
    }
    if (types_.kind(type) == TypeKind::Variant) {
      for (const VariantAlt& alternative : types_.info(type).alternatives) {
        for (TypeId payload : alternative.payload) {
          if (self(self, payload)) return true;
        }
      }
    }
    if (types_.is_struct(type) || types_.is_class(type)) {
      for (const StructField& field : types_.info(type).fields) {
        if (self(self, field.type)) return true;
      }
    }
    return false;
  };
  if (mentions_self(mentions_self, signature.return_type)) {
    error(signature.declaration->span, DiagId::SemaTypeMismatch,
          "interface static default '" +
              std::string(interner_.view(signature.name)) +
              "' uses Self; call it through a concrete type");
    return std::nullopt;
  }
  for (TypeId param : signature.params) {
    if (mentions_self(mentions_self, param)) {
      error(signature.declaration->span, DiagId::SemaTypeMismatch,
            "interface static default '" +
                std::string(interner_.view(signature.name)) +
                "' uses Self; call it through a concrete type");
      return std::nullopt;
    }
  }
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  std::uint32_t interface_unit = current_unit_;
  if (const auto found = interface_instance_decls_.find(interface_type.value());
      found != interface_instance_decls_.end()) {
    interface_unit = found->second.second;
  }
  std::vector<std::pair<InternedString, TypeId>> bindings;
  if (const auto found = interface_instance_bindings_.find(interface_type.value());
      found != interface_instance_bindings_.end()) {
    bindings = found->second;
    for (const auto& [parameter, argument] : bindings) {
      type_bindings_[parameter] = argument;
    }
  }
  std::vector<std::pair<InternedString, std::int64_t>> value_bindings;
  if (const auto found =
          interface_instance_value_bindings_.find(interface_type.value());
      found != interface_instance_value_bindings_.end()) {
    value_bindings = found->second;
    for (const auto& [parameter, value] : value_bindings) {
      value_bindings_[parameter] = value;
    }
  }
  current_unit_ = interface_unit;
  hir::HirFunction lowered;
  lowered.name = interner_.intern(
      type_name(interface_type) + "." + std::string(interner_.view(signature.name)));
  lowered.return_type = signature.return_type;
  lowered.returns_ref = signature.returns_ref;
  lowered.returns_const_ref = signature.returns_const_ref;
  lowered.is_static_method = true;
  lowered.is_unsafe = signature.is_unsafe;
  for (std::size_t i = 0; i < signature.params.size(); ++i) {
    InternedString param_name = i < signature.param_names.size()
                                    ? signature.param_names[i]
                                    : InternedString{};
    if (!param_name.valid()) {
      param_name = interner_.intern("$p" + std::to_string(i));
    }
    const hir::ParamMode mode = i < signature.param_modes.size()
                                    ? signature.param_modes[i]
                                    : hir::ParamMode::Value;
    const bool by_ref = mode == hir::ParamMode::Ref ||
                        mode == hir::ParamMode::ConstRef;
    const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
    lowered.locals.push_back(
        {param_name, by_ref ? types_.pointer_to(signature.params[i])
                            : signature.params[i],
         true, mode == hir::ParamMode::ConstRef, signature.declaration->span, by_ref,
         mode});
    lowered.params.push_back(local);
  }
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
  register_method_constraints(id, signature.declaration->outer_constraints, interface_unit, bindings);
  static_method_ids_.emplace(key, id);
  static_method_private_.emplace(key, false);
  if (method_constraints_hold(id)) {
    bodies_.push_back({id, nullptr, signature.declaration->body, interface_type,
                       LocalId{}, false, interface_unit, std::move(bindings),
                       std::move(value_bindings), true, {}});
  }
  current_unit_ = saved_unit;
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  return id;
}

void HirBuilder::synthesize_static_interface_defaults(
    TypeId instance, const std::vector<TypeId>& interfaces,
    std::uint32_t source_unit, ast::Visibility source_visibility) {
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  std::vector<TypeId> ordered = interfaces;
  std::stable_sort(ordered.begin(), ordered.end(), [&](TypeId left, TypeId right) {
    std::vector<TypeId> supers;
    collect_supers(left, supers);
    return std::find(supers.begin(), supers.end(), right) != supers.end();
  });
  for (TypeId interface_type : ordered) {
    const std::vector<InterfaceSig>* signatures = interface_signatures(interface_type);
    if (signatures == nullptr) continue;
    std::uint32_t interface_unit = current_unit_;
    if (const auto found = interface_instance_decls_.find(interface_type.value());
        found != interface_instance_decls_.end()) {
      interface_unit = found->second.second;
    } else if (const auto found = interface_decls_.find(
                   type_name(interface_type));
               found != interface_decls_.end()) {
      interface_unit = found->second.second;
    }
    std::vector<std::pair<InternedString, TypeId>> bindings;
    if (const auto found = interface_instance_bindings_.find(interface_type.value());
        found != interface_instance_bindings_.end()) {
      bindings = found->second;
    }
    std::vector<std::pair<InternedString, std::int64_t>> value_bindings;
    if (const auto found =
            interface_instance_value_bindings_.find(interface_type.value());
        found != interface_instance_value_bindings_.end()) {
      value_bindings = found->second;
    }
    for (const InterfaceSig& signature : *signatures) {
      if (!signature.is_static || signature.is_operator) continue;
      if (!signature.type_params.empty()) continue;
      const std::uint64_t key = method_key(instance, signature.name);
      if (static_method_ids_.contains(key)) {
        const auto existing = synthesized_static_defaults_.find(key);
        if (existing != synthesized_static_defaults_.end() &&
            existing->second.first != interface_type &&
            existing->second.second != signature.declaration) {
          std::vector<TypeId> existing_supers;
          collect_supers(existing->second.first, existing_supers);
          const bool existing_derived =
              std::find(existing_supers.begin(), existing_supers.end(),
                        interface_type) != existing_supers.end();
          if (!existing_derived) {
            error(signature.declaration != nullptr ? signature.declaration->span
                                                   : Span{},
                  DiagId::SemaAmbiguous,
                  "ambiguous static interface default '" +
                      std::string(interner_.view(signature.name)) + "' for '" +
                      type_name(instance) + "' from '" + type_name(interface_type) +
                      "' and '" + type_name(existing->second.first) +
                      "'; provide a matching static member");
          }
        }
        continue;
      }
      if (signature.declaration == nullptr || signature.declaration->body == nullptr) {
        continue;
      }
      const auto required_type = [&](TypeId type) {
        return substitute_self_type(type, instance);
      };
      current_unit_ = interface_unit;
      hir::HirFunction synthesized;
      synthesized.name = interner_.intern(
          type_name(instance) + "." + std::string(interner_.view(signature.name)));
      synthesized.return_type = required_type(signature.return_type);
      synthesized.is_static_method = true;
      synthesized.is_unsafe = signature.is_unsafe;
      synthesized.returns_ref = signature.returns_ref;
      synthesized.returns_const_ref = signature.returns_const_ref;
      for (std::size_t i = 0; i < signature.params.size(); ++i) {
        InternedString param_name = i < signature.param_names.size()
                                        ? signature.param_names[i]
                                        : InternedString{};
        if (!param_name.valid()) {
          param_name = interner_.intern("$p" + std::to_string(i));
        }
        const hir::ParamMode mode = i < signature.param_modes.size()
                                        ? signature.param_modes[i]
                                        : hir::ParamMode::Value;
        const bool by_ref = mode == hir::ParamMode::Ref ||
                            mode == hir::ParamMode::ConstRef;
        const LocalId local{static_cast<std::uint32_t>(synthesized.locals.size())};
        synthesized.locals.push_back(
            {param_name, by_ref ? types_.pointer_to(required_type(signature.params[i]))
                                : required_type(signature.params[i]),
             true, mode == hir::ParamMode::ConstRef, signature.declaration->span, by_ref,
             mode});
        synthesized.params.push_back(local);
      }
      const FuncId id = unit_.add_function(std::move(apply_returns_ref(synthesized)));
      register_method_constraints(id, signature.declaration->outer_constraints, interface_unit, bindings);
      static_method_ids_.emplace(key, id);
      static_method_private_.emplace(key, false);
      synthesized_static_defaults_[key] = {interface_type, signature.declaration};
      default_static_sources_[key] = {interface_type, signature.declaration, source_unit,
                                      source_visibility};
      if (method_constraints_hold(id)) {
        bodies_.push_back({id, nullptr, signature.declaration->body, instance,
                           LocalId{}, false, interface_unit, bindings, value_bindings,
                           true, {}});
      }
      current_unit_ = saved_unit;
    }
  }
  current_unit_ = saved_unit;
  type_bindings_ = saved_bindings;
}

void HirBuilder::synthesize_interface_defaults(
    TypeId instance, const std::vector<TypeId>& interfaces,
    std::uint32_t source_unit, ast::Visibility source_visibility) {
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  for (TypeId interface_type : interfaces) {
    const std::vector<InterfaceSig>* signatures = interface_signatures(interface_type);
    if (signatures == nullptr) continue;
    std::uint32_t interface_unit = current_unit_;
    if (const auto found = interface_instance_decls_.find(interface_type.value());
        found != interface_instance_decls_.end()) {
      interface_unit = found->second.second;
    } else if (const auto found = interface_decls_.find(type_name(interface_type));
               found != interface_decls_.end()) {
      interface_unit = found->second.second;
    }
    std::vector<std::pair<InternedString, TypeId>> bindings;
    if (const auto found = interface_instance_bindings_.find(interface_type.value());
        found != interface_instance_bindings_.end()) {
      bindings = found->second;
    }
    std::vector<std::pair<InternedString, std::int64_t>> value_bindings;
    if (const auto found =
            interface_instance_value_bindings_.find(interface_type.value());
        found != interface_instance_value_bindings_.end()) {
      value_bindings = found->second;
    }
    for (const InterfaceSig& signature : *signatures) {
      const bool has_default =
          signature.declaration != nullptr && signature.declaration->body != nullptr;
      const auto required_type = [&](TypeId type) {
        return substitute_self_type(type, instance);
      };
      // A default body's `Self` (including nested uses in types) is the concrete instance.
      auto default_bindings = bindings;
      default_bindings.push_back({interner_.intern("Self"), instance});
      // Builds the parameters after `this` (or the full list for static members).
      const auto build_parameters = [&](hir::HirFunction& function) {
        for (std::size_t i = 0; i < signature.params.size(); ++i) {
          InternedString param_name =
              i < signature.param_names.size() ? signature.param_names[i]
                                               : InternedString{};
          if (!param_name.valid()) {
            param_name = interner_.intern("$p" + std::to_string(i));
          }
          const TypeId param_type = required_type(signature.params[i]);
          const hir::ParamMode mode = i < signature.param_modes.size()
                                          ? signature.param_modes[i]
                                          : hir::ParamMode::Value;
          const bool by_ref = mode == hir::ParamMode::Ref ||
                              mode == hir::ParamMode::ConstRef;
          const LocalId local{static_cast<std::uint32_t>(function.locals.size())};
          function.locals.push_back(
              {param_name, by_ref ? types_.pointer_to(param_type) : param_type, true,
               mode == hir::ParamMode::ConstRef, signature.declaration->span, by_ref,
               mode});
          function.params.push_back(local);
        }
      };
      const auto missing = [&](std::string_view what) {
        error(signature.declaration != nullptr ? signature.declaration->span : Span{},
              DiagId::SemaTypeMismatch,
              "type '" + type_name(instance) + "' does not implement interface " +
                  std::string(what) + " '" +
                  std::string(interner_.view(signature.is_operator
                                                 ? signature.operator_symbol
                                                 : signature.name)) +
                  "'");
      };

      if (signature.is_operator) {
        const std::uint64_t key =
            method_key(instance, signature.operator_symbol);
        const bool implicit_receiver =
            interner_.view(signature.operator_symbol) == "[]" &&
            !signature.params.empty() &&
            (signature.params[0] == types_.self_type() ||
             signature.params[0] == instance);
        const std::size_t receiver_offset = implicit_receiver ? 1 : 0;
        bool already = false;
        for (FuncId candidate : operator_ids_[key]) {
          const hir::HirFunction& function = unit_.function(candidate);
          if (function.params.size() != signature.params.size()) continue;
          bool same = function.is_const_method == signature.is_const;
          for (std::size_t i = receiver_offset; same && i < signature.params.size(); ++i) {
            same = function.locals[function.params[i].value()].type ==
                   required_type(signature.params[i]);
          }
          if (same) {
            already = true;
            break;
          }
        }
        if (already) continue;
        if (!has_default) {
          missing("operator");
          continue;
        }
        current_unit_ = interface_unit;
        hir::HirFunction synthesized;
        const std::uint32_t ordinal = operator_counts_[key]++;
        synthesized.name = interner_.intern(
            type_name(instance) + ".__sop_default_" +
            operator_tag(interner_.view(signature.operator_symbol)) + "_" +
            std::to_string(ordinal));
        synthesized.return_type = required_type(signature.return_type);
        synthesized.is_static_method = true;
        synthesized.is_const_method = signature.is_const;
        synthesized.is_unsafe = signature.is_unsafe;
        synthesized.is_operator = true;
        synthesized.operator_symbol = signature.operator_symbol;
        synthesized.returns_ref = signature.returns_ref;
        synthesized.returns_const_ref = signature.returns_const_ref;
        build_parameters(synthesized);
        const FuncId id = unit_.add_function(std::move(apply_returns_ref(synthesized)));
        register_method_constraints(id, signature.declaration->outer_constraints, interface_unit,
                                    default_bindings);
        operator_ids_[key].push_back(id);
        operator_types_.insert(instance.value());
        if (method_constraints_hold(id)) {
          bodies_.push_back({id, nullptr, signature.declaration->body, instance,
                             LocalId{}, signature.is_const, interface_unit,
                             default_bindings, value_bindings, true, {}});
        }
        current_unit_ = saved_unit;
        continue;
      }

      if (signature.is_static) {
        if (!signature.type_params.empty()) continue;
        const std::uint64_t key = method_key(instance, signature.name);
        if (static_method_ids_.contains(key)) {
          const auto existing = synthesized_static_defaults_.find(key);
          if (existing != synthesized_static_defaults_.end() &&
              existing->second.first != interface_type &&
              existing->second.second != signature.declaration) {
            error(signature.declaration != nullptr ? signature.declaration->span : Span{},
                  DiagId::SemaAmbiguous,
                  "ambiguous static interface default '" +
                      std::string(interner_.view(signature.name)) + "' for '" +
                      type_name(instance) + "' from '" + type_name(interface_type) +
                      "' and '" + type_name(existing->second.first) +
                      "'; provide a matching static member");
          }
          continue;
        }
        if (!has_default) {
          missing("method");
          continue;
        }
        current_unit_ = interface_unit;
        hir::HirFunction synthesized;
        synthesized.name = interner_.intern(
            type_name(instance) + "." + std::string(interner_.view(signature.name)));
        synthesized.return_type = required_type(signature.return_type);
        synthesized.is_static_method = true;
        synthesized.is_unsafe = signature.is_unsafe;
        synthesized.returns_ref = signature.returns_ref;
        synthesized.returns_const_ref = signature.returns_const_ref;
        build_parameters(synthesized);
        const FuncId id = unit_.add_function(std::move(apply_returns_ref(synthesized)));
        register_method_constraints(id, signature.declaration->outer_constraints, interface_unit,
                                    default_bindings);
        static_method_ids_.emplace(key, id);
        synthesized_static_defaults_[key] = {interface_type, signature.declaration};
        default_static_sources_[key] = {interface_type, signature.declaration,
                                        source_unit, source_visibility};
        static_method_private_.emplace(key, false);
        if (method_constraints_hold(id)) {
          bodies_.push_back({id, nullptr, signature.declaration->body, instance,
                             LocalId{}, false, interface_unit, default_bindings,
                             value_bindings, true, {}});
        }
        current_unit_ = saved_unit;
        continue;
      }

      const std::uint64_t key = method_key(instance, signature.name);
      if (const auto existing = find_interface_implementation(instance, signature);
          existing.has_value()) {
        // A synthesized default from an unrelated interface with the same signature is an
        // explicit ambiguity (same rule as static defaults), never first-declaration-wins.
        const auto source = default_method_sources_.find(existing->value());
        const bool same_interface_overload =
            source != default_method_sources_.end() &&
            source->second.interface_type == interface_type &&
            source->second.declaration != signature.declaration;
        if (!same_interface_overload) {
          if (source != default_method_sources_.end() &&
              source->second.interface_type != interface_type &&
              source->second.declaration != signature.declaration) {
            std::vector<TypeId> existing_supers;
            collect_supers(source->second.interface_type, existing_supers);
            const bool existing_derived =
                std::find(existing_supers.begin(), existing_supers.end(), interface_type) !=
                existing_supers.end();
            std::vector<TypeId> current_supers;
            collect_supers(interface_type, current_supers);
            const bool current_derived =
                std::find(current_supers.begin(), current_supers.end(),
                          source->second.interface_type) != current_supers.end();
            if (!existing_derived && !current_derived) {
              error(signature.declaration != nullptr ? signature.declaration->span : Span{},
                    DiagId::SemaAmbiguous,
                    "ambiguous interface default '" +
                        std::string(interner_.view(signature.name)) + "' for '" +
                        type_name(instance) + "' from '" + type_name(interface_type) +
                        "' and '" + type_name(source->second.interface_type) +
                        "'; provide a matching method");
            }
          }
          continue;
        }
      }
      if (!has_default) {
        missing("method");
        continue;
      }
      current_unit_ = interface_unit;
      hir::HirFunction synthesized;
      const std::uint32_t ordinal = method_default_counts_[key]++;
      synthesized.name = interner_.intern(
          type_name(instance) + "." + std::string(interner_.view(signature.name)) +
          ".__default_" + std::to_string(ordinal));
      synthesized.return_type = required_type(signature.return_type);
      synthesized.is_const_method = signature.is_const;
      synthesized.is_unsafe = signature.is_unsafe;
      synthesized.returns_ref = signature.returns_ref;
      synthesized.returns_const_ref = signature.returns_const_ref;
      const LocalId this_local{0};
      const TypeId this_base =
          signature.is_const ? types_.const_type(instance) : instance;
      const TypeId this_type =
          types_.is_class(instance) ? this_base : types_.pointer_to(this_base);
      synthesized.locals.push_back({interner_.intern("this"), this_type, true, false,
                                    signature.declaration->span, false});
      synthesized.params.push_back(this_local);
      build_parameters(synthesized);
      const FuncId id = unit_.add_function(std::move(apply_returns_ref(synthesized)));
      register_method_constraints(id, signature.declaration->outer_constraints, interface_unit,
                                  default_bindings);
      if (method_ids_.contains(key)) {
        extra_extension_methods_[key].push_back({id, interface_unit});
      } else {
        method_ids_.emplace(key, id);
        method_private_.emplace(key, false);
      }
      default_method_sources_[id.value()] = {interface_type, signature.declaration,
                                             source_unit, source_visibility};
      if (method_constraints_hold(id)) {
        bodies_.push_back({id, nullptr, signature.declaration->body, instance,
                           this_local, signature.is_const, interface_unit,
                           default_bindings, value_bindings, false, {}});
      }
      current_unit_ = saved_unit;
    }
  }
  type_bindings_ = saved_bindings;
  current_unit_ = saved_unit;
}
}  // namespace muc
