// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      generic class, variant, and union instantiation
// not:       generic function instantiation
// pass:      sema → hir
// concept:   generic type instantiation

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"
#include "config/compiler_limits.hpp"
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

TypeId HirBuilder::instantiate_generic_class(
    const GenericDecl& generic, const std::vector<TypeId>& arguments,
    const std::vector<std::int64_t>& value_arguments, Span span) {
  const ast::StructDecl* declaration = generic.declaration;
  std::size_t type_param_count = 0;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    if (i >= declaration->value_params.size() || !declaration->value_params[i]) {
      ++type_param_count;
    }
  }
  if (arguments.size() != type_param_count ||
      value_arguments.size() + type_param_count != declaration->type_params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "generic type expects " + std::to_string(declaration->type_params.size()) +
              " argument(s)");
    return types_.error_type();
  }
  std::string instance_key = "g" + std::to_string(generic.unit) + "$" +
                             std::string(interner_.view(declaration->name));
  if (generic.ordinal != 0) instance_key += "#" + std::to_string(generic.ordinal);
  instance_key += "<";
  for (TypeId argument : arguments) {
    instance_key += std::to_string(argument.value()) + ",";
  }
  for (std::int64_t value : value_arguments) {
    instance_key += "v" + std::to_string(value) + ",";
  }
  instance_key += ">";
  if (const auto cached = generic_instances_.find(instance_key);
      cached != generic_instances_.end()) {
    return cached->second;
  }
  if (!generic_in_progress_.insert(instance_key).second) {
    error(span, DiagId::SemaUnsupported,
          "recursive generic instantiation by value is not allowed");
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
    generic_in_progress_.erase(instance_key);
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

  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  std::vector<std::pair<InternedString, TypeId>> bindings;
  std::vector<InternedString> type_param_names;
  std::vector<ast::ConstraintExpr*> type_constraints;
  {
    std::size_t type_index = 0;
    std::size_t value_index = 0;
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      const bool is_value =
          i < declaration->value_params.size() && declaration->value_params[i];
      if (is_value) {
        value_bindings_[declaration->type_params[i]] =
            value_arguments[value_index++];
        continue;
      }
      type_bindings_[declaration->type_params[i]] = arguments[type_index];
      bindings.emplace_back(declaration->type_params[i], arguments[type_index]);
      type_param_names.push_back(declaration->type_params[i]);
      type_constraints.push_back(i < declaration->type_constraints.size()
                                     ? declaration->type_constraints[i]
                                     : nullptr);
      ++type_index;
    }
  }
  bool has_infer_argument = false;
  for (TypeId argument : arguments) {
    if (types_.contains_infer(argument)) has_infer_argument = true;
  }
  if (!has_infer_argument) {
    // Generic type constraints are part of the declaration and name interfaces/types
    // visible in the declaring unit, not in the unit that triggers instantiation.
    const std::uint32_t saved_constraint_unit = current_unit_;
    current_unit_ = generic.unit;
    const bool constraints_ok =
        check_type_constraints(type_param_names, type_constraints, arguments, span,
                               interner_.view(declaration->name));
    current_unit_ = saved_constraint_unit;
    if (!constraints_ok) {
      // The violated constraint is reported once; instantiating the fields and methods of
      // a poisoned instance would only cascade library-internal diagnostics.
      generic_in_progress_.erase(instance_key);
      type_bindings_ = saved_bindings;
      value_bindings_ = saved_values;
      return types_.error_type();
    }
  }
  // Register an incomplete instance before lowering fields so a pointer, class handle, or
  // dynamic array element can refer to the instance being defined.
  const TypeId instance =
      types_.declare_aggregate_type(instance_key, display, declaration->is_class);
  const auto saved_override = current_generic_type_override_;
  GenericTypeOverride type_override{
      GenericTypeOverride::Kind::Class,
      std::string(interner_.view(declaration->name)), generic.unit, generic.ordinal,
      declaration};
  current_generic_type_override_ = type_override;
  generic_type_origins_[instance.value()] = type_override;
  type_decl_units_[instance.value()] = generic.unit;
  if (declaration->is_class && declaration->is_shared) {
    shared_classes_[instance.value()] = SharedClassState{};
  }
  generic_instances_[instance_key] = instance;
  generic_instance_args_[instance.value()] = {
      std::string(interner_.view(declaration->name)), arguments, value_arguments};
  generic_instance_decls_[instance.value()] = declaration;
  {
    std::vector<std::pair<InternedString, TypeId>> type_bindings;
    std::vector<std::pair<InternedString, std::int64_t>> value_bindings;
    std::size_t type_index = 0;
    std::size_t value_index = 0;
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      const bool is_value =
          i < declaration->value_params.size() && declaration->value_params[i];
      if (is_value) {
        value_bindings.emplace_back(declaration->type_params[i],
                                    value_arguments[value_index++]);
      } else {
        type_bindings.emplace_back(declaration->type_params[i], arguments[type_index++]);
      }
    }
    generic_instance_type_bindings_[instance.value()] = std::move(type_bindings);
    generic_instance_value_bindings_[instance.value()] = std::move(value_bindings);
  }
  std::vector<StructFieldSpec> fields;
  std::vector<PromotedField> promoted;
  // Field types in a generic declaration are resolved in the declaration's unit (its
  // `use` imports), not in the unit that triggered the instantiation.
  const std::uint32_t saved_field_unit = current_unit_;
  current_unit_ = generic.unit;
  for (const ast::FieldDecl& field : declaration->fields) {
    if (field.is_anonymous_union) {
      const auto index = static_cast<std::uint32_t>(fields.size());
      std::vector<PromotedField> nested;
      const TypeId anon = build_anonymous_union_type(
          field, std::string(types_.name(instance)) + ".$anon", nested);
      fields.push_back(
          {"$anon$" + std::to_string(index), anon, field.is_private, false, false});
      for (PromotedField& entry : nested) {
        entry.path.insert(entry.path.begin(), index);
        promoted.push_back(std::move(entry));
      }
      continue;
    }
    if (!field.name.valid()) continue;
    TypeId field_type = field.type != nullptr ? lower_type(*field.type)
                                              : types_.error_type();
    if (types_.is_void(field_type)) {
      error(field.span, DiagId::SemaVoidValue, "struct field cannot have type 'void'");
      field_type = types_.error_type();
    }
    if (types_.is_elements(field_type)) {
      error(field.span, DiagId::SemaTypeMismatch,
            "'Elements<T>' is a borrowed view and cannot be stored in a field");
      field_type = types_.error_type();
    }
    if (!types_.contains_infer(field_type) && !storage_type_complete(field_type)) {
      error(field.span, DiagId::SemaTypeMismatch,
            "field '" + std::string(interner_.view(field.name)) +
                "' has incomplete type '" +
                std::string(types_.name(types_.unqualified(field_type))) + "'");
      field_type = types_.error_type();
    }
    if (declaration->is_class && declaration->is_shared) {
      if (!field.is_private && !field.is_const) {
        error(field.span, DiagId::SemaUnsupported,
              "mutable fields of a shared class must be private");
      }
      if (types_.is_weak(field_type) &&
          types_.is_shared_class(types_.info(field_type).element)) {
        error(field.span, DiagId::SemaUnsupported,
              "shared class weak references are not supported in 0.1");
      }
      if (!field.is_private) {
        shared_classes_[instance.value()].public_fields.push_back(
            SharedClassState::PublicFieldCheck{field_type, field.span, field.is_const});
      }
    }
    fields.push_back({std::string(interner_.view(field.name)), field_type,
                      field.is_private, false, field.is_const});
  }
  current_unit_ = saved_field_unit;
  std::uint32_t field_depth = 0;
  for (const StructFieldSpec& field : fields) {
    field_depth = std::max(field_depth, types_.value_depth(field.type));
  }
  if (field_depth + 1 > kMaxTypeValueDepth) {
    error(declaration->span, DiagId::LimitExceeded,
          "type nesting exceeds the " + std::to_string(kMaxTypeValueDepth) +
              "-level limit");
    fields.clear();
    promoted.clear();
  }
  ResolvedLayout layout;
  layout.packed = declaration->layout.packed;
  if (const auto resolved = resolve_layout(declaration->layout, declaration->span);
      resolved.has_value()) {
    layout = *resolved;
  }
  if (declaration->is_class) {
    types_.complete_class(instance, fields, declaration->is_shared);
  } else {
    if (!has_infer_argument) validate_layout(fields, layout, declaration->span);
    register_promoted_fields(instance, fields, std::move(promoted), types_.name(instance),
                             declaration->span);
    if (!has_infer_argument && layout.packed) {
      pending_packed_checks_.push_back({instance, declaration->span, true, false});
    }
    types_.complete_struct(instance, fields, layout.packed, layout.align,
                           declaration->is_nocopy, declaration->is_nomove);
  }
  if (!has_infer_argument && !types_.layout_valid(instance)) {
    error(declaration->span, DiagId::SemaTypeMismatch,
          "generic class or struct layout exceeds the supported offset or size representation");
  }
  if (has_infer_argument) {
    // A pattern instance carrying inference variables is only a type shape; concrete
    // substitution instantiates the real type (and its methods/bodies) again.
    generic_in_progress_.erase(instance_key);
    current_generic_type_override_ = saved_override;
    type_bindings_ = saved_bindings;
    value_bindings_ = saved_values;
    return instance;
  }
  if (declaration->is_const_decl) types_.mark_const_decl(instance);
  for (const ast::FuncDecl* method : declaration->methods) {
    const bool is_static = method->is_static_method;
    // S03.2.R01.6: a method and a field (including a promoted anonymous-union member)
    // cannot share a name. Generic instances must reject this like declared types do.
    if (!method->is_constructor && !method->is_destructor && !method->is_operator) {
      const std::string_view method_name = interner_.view(method->name);
      bool conflict = false;
      for (const StructField& field : types_.info(instance).fields) {
        if (field.name == method_name) {
          conflict = true;
          break;
        }
      }
      if (!conflict && find_promoted_field(instance, method_name).has_value()) {
        conflict = true;
      }
      if (conflict) {
        error(method->span, DiagId::SemaDuplicateName,
              "method '" + std::string(method_name) + "' in '" + display +
                  "' has the same name as a field");
      }
    }
    if (method->is_move_method &&
        (is_static || method->is_const_method || method->returns_ref ||
         types_.is_class(instance))) {
      error(method->span, DiagId::SemaUnsupported,
            "a move receiver is only allowed on a non-static, non-const struct or "
            "variant method");
      continue;
    }
    if (!method->type_params.empty()) {
      if (is_static) {
        const std::uint64_t key = method_key(instance, method->name);
        if (const auto existing = generic_methods_.find(key);
            existing != generic_methods_.end()) {
          const auto same_decl = [&](const GenericMethodDecl& candidate) {
            return candidate.declaration != nullptr &&
                   same_generic_signature(*candidate.declaration, *method) &&
                   same_constraint_list(candidate.declaration->type_constraints,
                                        method->type_constraints) &&
                   same_outer_constraint_list(candidate.declaration->outer_constraints,
                                              method->outer_constraints);
          };
          bool duplicate = same_decl(existing->second);
          if (!duplicate) {
            if (const auto extras = extra_generic_methods_.find(key);
                extras != extra_generic_methods_.end()) {
              for (const GenericMethodDecl& candidate : extras->second) {
                if (same_decl(candidate)) { duplicate = true; break; }
              }
            }
          }
          if (duplicate) {
            error(method->span, DiagId::SemaDuplicateName,
                  "duplicate generic static method '" +
                      std::string(interner_.view(method->name)) + "'");
            continue;
          }
          const std::uint32_t ordinal = static_cast<std::uint32_t>(
              extra_generic_methods_[key].size()) + 1;
          extra_generic_methods_[key].push_back(
              GenericMethodDecl{method, generic.unit, instance, false, bindings, ordinal, {}});
          continue;
        }
        generic_methods_.emplace(
            key, GenericMethodDecl{method, generic.unit, instance, false, bindings, 0, {}});
        continue;
      }
      const std::uint64_t key = method_key(instance, method->name);
      if (const auto existing = generic_methods_.find(key);
          existing != generic_methods_.end()) {
        const auto same_decl = [&](const GenericMethodDecl& candidate) {
          return candidate.declaration != nullptr &&
                 same_generic_signature(*candidate.declaration, *method) &&
                 same_constraint_list(candidate.declaration->type_constraints,
                                      method->type_constraints) &&
                 same_outer_constraint_list(candidate.declaration->outer_constraints,
                                            method->outer_constraints);
        };
        bool duplicate = same_decl(existing->second);
        if (!duplicate) {
          if (const auto extras = extra_generic_methods_.find(key);
              extras != extra_generic_methods_.end()) {
            for (const GenericMethodDecl& candidate : extras->second) {
              if (same_decl(candidate)) { duplicate = true; break; }
            }
          }
        }
        if (duplicate) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate generic method '" +
                    std::string(interner_.view(method->name)) + "'");
          continue;
        }
        const std::uint32_t ordinal = static_cast<std::uint32_t>(
            extra_generic_methods_[key].size()) + 1;
        extra_generic_methods_[key].push_back(
            GenericMethodDecl{method, generic.unit, instance, false, bindings, ordinal, {}});
        continue;
      }
      generic_methods_.emplace(
          key, GenericMethodDecl{method, generic.unit, instance, false, bindings, 0, {}});
      continue;
    }
    if (is_static && method->is_operator) {
      const std::uint32_t saved_unit = current_unit_;
      current_unit_ = generic.unit;
      lower_static_operator(method, instance, generic.unit, bindings);
      current_unit_ = saved_unit;
      continue;
    }
    if (is_static && (method->is_constructor || method->is_destructor)) {
      error(method->span, DiagId::SemaUnsupported,
            "constructors and destructors cannot be static");
      continue;
    }
    std::string method_display;
    if (method->is_copy_constructor) {
      method_display = display + ".__copy_ctor";
    } else if (method->is_move_constructor) {
      method_display = display + ".__move_ctor";
    } else if (method->is_copy_assignment) {
      method_display = display + ".__copy_assign";
    } else if (method->is_move_assignment) {
      method_display = display + ".__move_assign";
    } else if (method->is_constructor) {
      method_display = display + ".__ctor";
    } else if (method->is_destructor) {
      method_display = display + ".__dtor";
    } else {
      method_display = display + "." + std::string(interner_.view(method->name));
    }
    // Duplicate checks and method signatures resolve in the declaration's unit (its
    // `use` imports), not in the unit that triggered the instantiation.
    const std::uint32_t saved_method_unit = current_unit_;
    current_unit_ = generic.unit;
    if (!method->is_constructor && !method->is_destructor && !method->is_operator) {
      const std::uint64_t duplicate_key = method_key(instance, method->name);
      const std::string new_outer_key = outer_where_key(method->outer_constraints);
      const auto same_existing = [&](FuncId existing) {
        return same_method_signature(*method, unit_.function(existing), is_static);
      };
      const auto same_where = [&](FuncId existing) {
        const auto found = method_outer_keys_.find(existing.value());
        return (found == method_outer_keys_.end() ? std::string() : found->second) ==
               new_outer_key;
      };
      bool duplicate = false;
      if (is_static) {
        if (method_ids_.contains(duplicate_key)) {
          duplicate = true;
        } else if (static_method_ids_.contains(duplicate_key) &&
                   same_existing(static_method_ids_.at(duplicate_key)) &&
                   same_where(static_method_ids_.at(duplicate_key))) {
          duplicate = true;
        } else if (const auto overloads =
                       static_method_overloads_.find(duplicate_key);
                   overloads != static_method_overloads_.end()) {
          for (FuncId existing : overloads->second) {
            if (same_existing(existing) && same_where(existing)) {
              duplicate = true;
              break;
            }
          }
        }
      } else if (static_method_ids_.contains(duplicate_key)) {
        duplicate = true;
      } else if (method_ids_.contains(duplicate_key) &&
                 same_existing(method_ids_.at(duplicate_key)) &&
                 same_where(method_ids_.at(duplicate_key))) {
        duplicate = true;
      } else if (const auto extras =
                     extra_extension_methods_.find(duplicate_key);
                 extras != extra_extension_methods_.end()) {
        for (const ExtensionMethodInstance& existing : extras->second) {
          if (existing.unit == generic.unit && same_existing(existing.id) &&
              same_where(existing.id)) {
            duplicate = true;
            break;
          }
        }
      }
      if (duplicate) {
        error(method->span, DiagId::SemaDuplicateName,
              "duplicate method '" + method_display + "'");
        current_unit_ = saved_method_unit;
        continue;
      }
    }
    hir::HirFunction lowered;
    lowered.name = interner_.intern(method_display);
    lowered.is_noexcept = method->is_noexcept;
    lowered.is_unsafe = method->is_unsafe;
    lowered.is_const_method = method->is_const_method;
    lowered.is_move_method = method->is_move_method;
    lowered.is_static_method = is_static;
    lowered.is_noexcept = method->is_noexcept || method->is_destructor;
    lowered.is_class_method = !is_static && types_.is_class(instance);
    lowered.is_destructor = method->is_destructor;
    lowered.method_owner = instance;
    lowered.is_constructor = method->is_constructor;
    lowered.is_implicit = method->is_implicit;
    if (method->is_constructor) lowered.constructor_owner = instance;
    if (method->is_operator) {
      lowered.is_operator = true;
      lowered.operator_symbol = method->operator_symbol;
    }
    if (method->is_constructor || method->is_destructor) {
      lowered.return_type = types_.void_type();
    } else {
      lowered.return_type = method->return_type != nullptr
                                ? lower_type(*method->return_type)
                                : types_.error_type();
      lowered.returns_ref = method->returns_ref;
        lowered.returns_const_ref = method->returns_const_ref;
      check_ref_return_type(lowered, method->span);
    }
    const LocalId this_local = is_static ? LocalId{} : LocalId{0};
    const TypeId this_base =
        method->is_const_method ? types_.const_type(instance) : instance;
    const TypeId this_type =
        declaration->is_class ? this_base : types_.pointer_to(this_base);
    if (!is_static) {
      lowered.locals.push_back(
          {interner_.intern("this"), this_type, true, false, method->span, false});
      lowered.params.push_back(this_local);
    }
    for (const ast::Param& param : method->params) {
      TypeId type = param.type != nullptr ? lower_type(*param.type) : types_.error_type();
      if (!param.name.valid()) continue;
      const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
      const bool by_ref = param.mode == ast::ParamMode::Ref ||
                          param.mode == ast::ParamMode::ConstRef ||
                          param.mode == ast::ParamMode::Move;
      const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
      const hir::ParamMode stored_mode =
          by_ref || param.mode == ast::ParamMode::Move ? param_mode(param.mode)
                                                       : hir::ParamMode::Value;
      lowered.locals.push_back({param.name, local_type, true,
                                param_is_const(param.mode), param.span, by_ref,
                                stored_mode});
      lowered.params.push_back(local);
    }
    const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
    current_unit_ = saved_method_unit;
    register_method_constraints(id, method->outer_constraints, generic.unit, bindings);
    if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
    if (method->is_constructor) {
      ctor_lists_[instance.value()].push_back(id);
      constructor_functions_.insert(id.value());
      ctor_private_by_id_[id.value()] = method->is_private;
      ctor_ids_.emplace(instance.value(), id);
      ctor_private_.emplace(instance.value(), method->is_private);
      if (method->is_copy_constructor) {
        copy_ctor_ids_.emplace(instance.value(), id);
      } else if (method->is_move_constructor) {
        move_ctor_ids_.emplace(instance.value(), id);
      }
    } else if (method->is_destructor) {
      dtor_ids_.emplace(instance.value(), id);
    } else if (method->is_copy_assignment) {
      copy_assign_ids_.emplace(instance.value(), id);
    } else if (method->is_move_assignment) {
      move_assign_ids_.emplace(instance.value(), id);
    } else {
      const std::uint64_t key = method_key(instance, method->name);
      if (is_static) {
        if (method_ids_.contains(key)) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate method '" + method_display + "'");
          continue;
        }
        if (static_method_ids_.contains(key)) {
          static_method_overloads_[key].push_back(id);
        } else {
          static_method_ids_.emplace(key, id);
          static_method_private_.emplace(key, method->is_private);
        }
      } else if (static_method_ids_.contains(key)) {
        error(method->span, DiagId::SemaDuplicateName,
              "duplicate method '" + method_display + "'");
        continue;
      } else if (method->is_operator) {
        const std::uint64_t operator_key =
            method_key(instance, method->operator_symbol);
        operator_ids_[operator_key].push_back(id);
        operator_types_.insert(instance.value());
      } else {
        if (method_ids_.contains(key)) {
          extra_extension_methods_[key].push_back({id, generic.unit});
        } else {
          method_ids_.emplace(key, id);
          method_private_.emplace(key, method->is_private);
        }
      }
    }
    if (method_constraints_hold(id)) {
      bodies_.push_back({id, method, nullptr, instance, this_local,
                         method->is_const_method, generic.unit, bindings, {}, is_static, {}});
    }
  }
  if (!ctor_lists_.contains(instance.value())) {
    bool has_default = false;
    bool missing_const = false;
    for (const ast::FieldDecl& field : declaration->fields) {
      if (!field.name.valid()) continue;
      if (field.default_init != nullptr) {
        has_default = true;
      } else if (field.is_const) {
        missing_const = true;
      }
    }
    if (!missing_const && (declaration->is_class || has_default)) {
      (void)ensure_default_constructor(instance, declaration->span);
    }
  }
  if (!declaration->interfaces.empty()) {
    const std::uint32_t saved_unit = current_unit_;
    current_unit_ = generic.unit;
    std::unordered_set<std::uint32_t> seen;
    std::vector<TypeId> conformed;
    for (const ast::TypeExpr* interface_expr : declaration->interfaces) {
      if (interface_expr == nullptr) continue;
      TypeId interface_type = types_.unqualified(lower_type(*interface_expr));
      if (types_.is_error(interface_type)) continue;
      if (types_.is_dynamic_interface(interface_type)) {
        interface_type = types_.info(interface_type).element;
      }
      if (!types_.is_interface(interface_type)) {
        error(interface_expr->span, DiagId::SemaTypeMismatch,
              "'" + type_name(interface_type) + "' is not an interface");
        continue;
      }
      if (!seen.insert(interface_type.value()).second) {
        error(interface_expr->span, DiagId::SemaDuplicateName,
              "duplicate conformance to '" + type_name(interface_type) + "'");
        continue;
      }
      conformed.push_back(interface_type);
      std::vector<TypeId> inherited;
      collect_supers(interface_type, inherited);
      for (TypeId super : inherited) {
        if (std::find(conformed.begin(), conformed.end(), super) == conformed.end()) {
          conformed.push_back(super);
        }
      }
    }
    current_unit_ = saved_unit;
    std::unordered_set<std::uint32_t> reported_sealed;
    for (TypeId interface_type : conformed) {
      check_sealed_conformance(instance, interface_type, declaration->span,
                               &reported_sealed);
    }
    synthesize_interface_defaults(instance, conformed);
    class_interfaces_[instance.value()] = conformed;
    for (TypeId interface_type : conformed) {
      append_conformance(instance, interface_type);
    }
  }
  declare_builtin_extension_methods(interner_.view(declaration->name), arguments,
                                    instance);
  if (promote_pass_ready_) {
    declare_promotes_for(instance, declaration, generic.unit);
  } else {
    pending_promotes_.push_back({instance, declaration, generic.unit});
  }
  generic_in_progress_.erase(instance_key);
  current_generic_type_override_ = saved_override;
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  return instance;
}

TypeId HirBuilder::instantiate_generic_variant(
    const GenericVariantDecl& generic, const std::vector<TypeId>& arguments, Span span) {
  const ast::VariantDecl* declaration = generic.declaration;
  if (arguments.size() != declaration->type_params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "generic variant expects " + std::to_string(declaration->type_params.size()) +
              " argument(s)");
    return types_.error_type();
  }
  std::string instance_key = "gv" + std::to_string(generic.unit) + "$" +
                             std::string(interner_.view(declaration->name));
  if (generic.ordinal != 0) instance_key += "#" + std::to_string(generic.ordinal);
  instance_key += "<";
  for (TypeId argument : arguments) {
    instance_key += std::to_string(argument.value()) + ",";
  }
  instance_key += ">";
  if (const auto cached = generic_instances_.find(instance_key);
      cached != generic_instances_.end()) {
    return cached->second;
  }
  if (!generic_in_progress_.insert(instance_key).second) {
    error(span, DiagId::SemaUnsupported,
          "recursive generic instantiation by value is not allowed");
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
    generic_in_progress_.erase(instance_key);
    return types_.error_type();
  }
  std::string display = std::string(interner_.view(declaration->name)) + "<";
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    if (i != 0) display += ", ";
    display += type_name(arguments[i]);
  }
  display += ">";
  const auto saved_bindings = type_bindings_;
  std::vector<InternedString> param_names;
  std::vector<ast::ConstraintExpr*> constraints;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    type_bindings_[declaration->type_params[i]] = arguments[i];
    param_names.push_back(declaration->type_params[i]);
    constraints.push_back(i < declaration->type_constraints.size()
                              ? declaration->type_constraints[i]
                              : nullptr);
  }
  bool has_infer_argument = false;
  for (TypeId argument : arguments) {
    if (types_.contains_infer(argument)) has_infer_argument = true;
  }
  if (!has_infer_argument) {
    const bool constraints_ok = check_type_constraints(param_names, constraints, arguments, span);
    if (!constraints_ok) {
      generic_in_progress_.erase(instance_key);
      type_bindings_ = saved_bindings;
      return types_.error_type();
    }
  }
  // Register an empty instance first so a payload can point at the variant being defined
  // (`Node Tree<T>*`).
  const TypeId instance = types_.declare_variant(instance_key, display);
  const auto saved_override = current_generic_type_override_;
  GenericTypeOverride type_override{
      GenericTypeOverride::Kind::Variant,
      std::string(interner_.view(declaration->name)), generic.unit, generic.ordinal,
      declaration};
  current_generic_type_override_ = type_override;
  generic_type_origins_[instance.value()] = type_override;
  type_decl_units_[instance.value()] = generic.unit;
  generic_instances_[instance_key] = instance;
  generic_instance_args_[instance.value()] = {
      std::string(interner_.view(declaration->name)), arguments, {}};
  std::vector<VariantAlt> alternatives;
  std::unordered_map<std::string, bool> seen;
  for (const ast::VariantAltDecl& alt : declaration->alternatives) {
    const std::string alt_name(interner_.view(alt.name));
    if (!seen.emplace(alt_name, true).second) {
      error(alt.span, DiagId::SemaDuplicateName,
            "duplicate alternative '" + alt_name + "' in '" +
                std::string(interner_.view(declaration->name)) + "'");
      continue;
    }
    VariantAlt lowered;
    lowered.name = alt_name;
    for (const ast::TypeExpr* payload : alt.payload) {
      TypeId type = payload != nullptr ? lower_type(*payload) : types_.error_type();
      if (types_.is_void(type)) {
        error(alt.span, DiagId::SemaVoidValue, "variant payload cannot have type 'void'");
        type = types_.error_type();
      }
      if (types_.is_elements(type)) {
        error(alt.span, DiagId::SemaTypeMismatch,
              "'Elements<T>' is a borrowed view and cannot be a variant payload");
        type = types_.error_type();
      }
      lowered.payload.push_back(type);
    }
    alternatives.push_back(std::move(lowered));
  }
  if (alternatives.size() < 2) {
    error(declaration->span, DiagId::SemaTypeMismatch,
          "a variant needs at least two alternatives");
  }
  std::uint32_t payload_depth = 0;
  for (const VariantAlt& alt : alternatives) {
    for (TypeId payload : alt.payload) {
      payload_depth = std::max(payload_depth, types_.value_depth(payload));
    }
  }
  if (payload_depth + 1 > kMaxTypeValueDepth) {
    error(declaration->span, DiagId::LimitExceeded,
          "type nesting exceeds the " + std::to_string(kMaxTypeValueDepth) +
              "-level limit");
    for (VariantAlt& alt : alternatives) alt.payload.clear();
  }
  types_.complete_variant(instance, alternatives);
  declare_builtin_extension_methods(interner_.view(declaration->name), arguments,
                                    instance);
  if (!has_infer_argument && !types_.layout_valid(instance)) {
    error(span, DiagId::SemaTypeMismatch,
          "variant payload layout exceeds the supported offset or size representation");
  }
  generic_in_progress_.erase(instance_key);
  current_generic_type_override_ = saved_override;
  type_bindings_ = saved_bindings;
  return instance;
}

TypeId HirBuilder::instantiate_generic_union(
    const GenericUnionDecl& generic, const std::vector<TypeId>& arguments,
    const std::vector<std::int64_t>& value_arguments, Span span) {
  const ast::UnionDecl* declaration = generic.declaration;
  std::size_t type_param_count = 0;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    if (i >= declaration->value_params.size() || !declaration->value_params[i]) {
      ++type_param_count;
    }
  }
  if (arguments.size() != type_param_count ||
      value_arguments.size() + type_param_count != declaration->type_params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "generic union expects " + std::to_string(declaration->type_params.size()) +
              " argument(s)");
    return types_.error_type();
  }
  std::string instance_key = "gu" + std::to_string(generic.unit) + "$" +
                             std::string(interner_.view(declaration->name));
  if (generic.ordinal != 0) instance_key += "#" + std::to_string(generic.ordinal);
  instance_key += "<";
  for (TypeId argument : arguments) {
    instance_key += std::to_string(argument.value()) + ",";
  }
  for (std::int64_t value : value_arguments) {
    instance_key += "v" + std::to_string(value) + ",";
  }
  instance_key += ">";
  if (const auto cached = generic_instances_.find(instance_key);
      cached != generic_instances_.end()) {
    return cached->second;
  }
  if (!generic_in_progress_.insert(instance_key).second) {
    error(span, DiagId::SemaUnsupported,
          "recursive generic instantiation by value is not allowed");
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
    generic_in_progress_.erase(instance_key);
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

  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  std::vector<InternedString> type_param_names;
  std::vector<ast::ConstraintExpr*> type_constraints;
  {
    std::size_t type_index = 0;
    std::size_t value_index = 0;
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      const bool is_value =
          i < declaration->value_params.size() && declaration->value_params[i];
      if (is_value) {
        value_bindings_[declaration->type_params[i]] = value_arguments[value_index++];
        continue;
      }
      type_bindings_[declaration->type_params[i]] = arguments[type_index];
      type_param_names.push_back(declaration->type_params[i]);
      type_constraints.push_back(i < declaration->type_constraints.size()
                                     ? declaration->type_constraints[i]
                                     : nullptr);
      ++type_index;
    }
  }
  bool has_infer_argument = false;
  for (TypeId argument : arguments) {
    if (types_.contains_infer(argument)) has_infer_argument = true;
  }
  if (!has_infer_argument) {
    const bool constraints_ok =
        check_type_constraints(type_param_names, type_constraints, arguments, span);
    if (!constraints_ok) {
      generic_in_progress_.erase(instance_key);
      type_bindings_ = saved_bindings;
      value_bindings_ = saved_values;
      return types_.error_type();
    }
  }
  const TypeId instance = types_.declare_union(instance_key, display);
  const auto saved_override = current_generic_type_override_;
  GenericTypeOverride type_override{
      GenericTypeOverride::Kind::Union,
      std::string(interner_.view(declaration->name)), generic.unit, generic.ordinal,
      declaration};
  current_generic_type_override_ = type_override;
  generic_type_origins_[instance.value()] = type_override;
  type_decl_units_[instance.value()] = generic.unit;
  generic_instances_[instance_key] = instance;
  generic_instance_args_[instance.value()] = {
      std::string(interner_.view(declaration->name)), arguments, value_arguments};
  std::vector<StructFieldSpec> fields;
  std::vector<PromotedField> promoted;
  std::unordered_map<std::string, bool> seen;
  for (const ast::FieldDecl& field : declaration->fields) {
    if (field.is_anonymous_union) {
      const auto index = static_cast<std::uint32_t>(fields.size());
      std::vector<PromotedField> nested;
      const TypeId anon = build_anonymous_union_type(field, display + ".$anon", nested);
      fields.push_back(
          {"$anon$" + std::to_string(index), anon, field.is_private, false, false});
      for (PromotedField& entry : nested) {
        entry.path.insert(entry.path.begin(), index);
        promoted.push_back(std::move(entry));
      }
      continue;
    }
    if (!field.name.valid()) continue;
    const std::string field_name(interner_.view(field.name));
    if (!seen.emplace(field_name, true).second) {
      error(field.span, DiagId::SemaDuplicateName,
            "duplicate union member '" + field_name + "' in '" +
                std::string(interner_.view(declaration->name)) + "'");
      continue;
    }
    TypeId field_type = field.type != nullptr ? lower_type(*field.type) : types_.error_type();
    if (types_.is_const(field_type)) {
      error(field.span, DiagId::SemaUnsupported,
            "union member '" + field_name + "' cannot be const");
      field_type = types_.unqualified(field_type);
    }
    if (types_.is_void(field_type)) {
      error(field.span, DiagId::SemaVoidValue, "union member cannot have type 'void'");
      field_type = types_.error_type();
    }
    if (types_.is_elements(field_type)) {
      error(field.span, DiagId::SemaTypeMismatch,
            "'Elements<T>' is a borrowed view and cannot be stored in a field");
      field_type = types_.error_type();
    }
    if (!types_.contains_infer(field_type) && !storage_type_complete(field_type)) {
      error(field.span, DiagId::SemaTypeMismatch,
            "union member '" + field_name + "' has incomplete type '" +
                std::string(types_.name(types_.unqualified(field_type))) + "'");
      field_type = types_.error_type();
    }
    fields.push_back({field_name, field_type, false, false, field.is_const});
  }
  std::uint32_t field_depth = 0;
  for (const StructFieldSpec& field : fields) {
    field_depth = std::max(field_depth, types_.value_depth(field.type));
  }
  if (field_depth + 1 > kMaxTypeValueDepth) {
    error(declaration->span, DiagId::LimitExceeded,
          "type nesting exceeds the " + std::to_string(kMaxTypeValueDepth) +
              "-level limit");
    fields.clear();
    promoted.clear();
  }
  ResolvedLayout layout;
  layout.packed = declaration->layout.packed;
  if (const auto resolved = resolve_layout(declaration->layout, declaration->span);
      resolved.has_value()) {
    layout = *resolved;
  }
  if (!has_infer_argument) validate_layout(fields, layout, declaration->span);
  register_promoted_fields(instance, fields, std::move(promoted), display,
                           declaration->span);
  if (!has_infer_argument && !declaration->is_unsafe) {
    pending_packed_checks_.push_back({instance, declaration->span, layout.packed, true});
  }
  types_.complete_union(instance, fields, layout.packed, layout.align,
                        declaration->is_unsafe);
  if (!has_infer_argument && !types_.layout_valid(instance)) {
    error(declaration->span, DiagId::SemaTypeMismatch,
          "generic union layout exceeds the supported size representation");
  }
  generic_in_progress_.erase(instance_key);
  current_generic_type_override_ = saved_override;
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  return instance;
}
}  // namespace muc
