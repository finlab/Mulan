// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      extension methods, builtin error classes, default constructors, and lifecycle validation
// not:       ordinary declarations
// pass:      sema → hir
// concept:   extensions and synthesized members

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

ast::Visibility HirBuilder::extension_decl_visibility_of(
    const ast::FuncDecl* declaration) const {
  const auto found = extension_decl_visibility_.find(declaration);
  return found != extension_decl_visibility_.end() ? found->second
                                                   : ast::Visibility::Internal;
}

bool HirBuilder::extension_func_visible(FuncId id, std::uint32_t unit) const {
  const auto found = extension_func_visibility_.find(id.value());
  const ast::Visibility visibility =
      found != extension_func_visibility_.end() ? found->second
                                                : ast::Visibility::Public;
  return can_see_from(conformance_consumer_override_.value_or(current_unit_), unit,
                      visibility);
}

void HirBuilder::record_extension_visibility(const ast::FuncDecl* declaration,
                                             ast::Visibility visibility) {
  extension_decl_visibility_[declaration] = visibility;
}

void HirBuilder::record_extension_function(FuncId id,
                                           const ast::FuncDecl* declaration) {
  extension_func_visibility_[id.value()] = extension_decl_visibility_of(declaration);
}

void HirBuilder::record_builtin_extensions() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::ExtendDecl* declaration : programs_[unit]->extends) {
      if (declaration->methods.empty() || declaration->target == nullptr) continue;
      if (declaration->target->kind != ast::NodeKind::GenericType) continue;
      const auto& generic = static_cast<const ast::GenericType&>(*declaration->target);
      std::string target_name(interner_.view(generic.name));
      bool has_target_unit = false;
      std::uint32_t target_unit = 0;
      if (target_name.find('.') != std::string::npos) {
        const std::size_t dot = target_name.rfind('.');
        const std::string prefix = target_name.substr(0, dot);
        const std::string plain = target_name.substr(dot + 1);
        const UnitPrefixResolution resolved = resolve_unit_prefix(prefix);
        if (resolved.status != UnitPrefixResolution::Status::Found) {
          report_unit_prefix_error(resolved, prefix, declaration->target->span,
                                   DiagId::SemaUnknownName);
          continue;
        }
        target_name = plain;
        has_target_unit = true;
        target_unit = resolved.unit;
      }
      std::vector<InternedString> params;
      std::vector<InternedString> value_params;
      bool ok = true;
      for (std::size_t i = 0; i < generic.args.size(); ++i) {
        const ast::TypeExpr* argument = generic.args[i];
        if (argument == nullptr || argument->kind != ast::NodeKind::NamedType ||
            static_cast<const ast::NamedType&>(*argument).builtin) {
          ok = false;
          break;
        }
        const InternedString name_param =
            static_cast<const ast::NamedType&>(*argument).name;
        if (i < generic.value_param_flags.size() && generic.value_param_flags[i]) {
          value_params.push_back(name_param);
        } else {
          params.push_back(name_param);
        }
      }
      if (!ok) {
        error(declaration->target->span, DiagId::SemaTypeMismatch,
              "a generic extension target must use plain type parameter names");
        continue;
      }
      auto& list = builtin_extensions_[target_name];
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      for (const ast::FuncDecl* method : declaration->methods) {
        record_extension_visibility(method, visibility);
        list.push_back({method, static_cast<std::uint32_t>(unit), params, value_params,
                        declaration->target->span, has_target_unit, target_unit,
                        visibility});
      }
    }
  }
}

std::optional<TypeId> HirBuilder::builtin_exception_class(std::string_view name) const {
  if (name == "IndexException") return types_.index_exception_type();
  if (name == "KeyException") return types_.key_exception_type();
  if (name == "NullReferenceException") return types_.null_reference_exception_type();
  if (name == "TypeCastException") return types_.type_cast_exception_type();
  if (name == "BorrowConflictException") return types_.borrow_conflict_exception_type();
  if (name == "InvalidOperationException") return types_.invalid_operation_exception_type();
  if (name == "ArithmeticException") return types_.arithmetic_exception_type();
  if (name == "OutOfMemoryException") return types_.out_of_memory_exception_type();
  if (name == "ThreadStartException") return types_.thread_start_exception_type();
  if (name == "StackOverflowException") return types_.stack_overflow_exception_type();
  return std::nullopt;
}

FuncId HirBuilder::ensure_default_constructor(TypeId class_type, Span span,
                                               bool implicit) {
  if (implicit) {
    if (const auto found = implicit_default_ctors_.find(class_type.value());
        found != implicit_default_ctors_.end()) {
      return found->second;
    }
  } else if (const auto found = ctor_lists_.find(class_type.value());
             found != ctor_lists_.end() && !found->second.empty()) {
    return found->second.front();
  }
  hir::HirFunction lowered;
  lowered.name =
      interner_.intern(std::string(types_.name(class_type)) + ".__ctor");
  lowered.return_type = types_.void_type();
  lowered.is_class_method = !types_.is_struct(class_type);
  lowered.is_constructor = true;
  lowered.constructor_owner = class_type;
  lowered.is_synthesized_default = true;
  const LocalId this_local{0};
  const TypeId this_type = types_.is_class(class_type)
                               ? class_type
                               : types_.pointer_to(class_type);
  lowered.locals.push_back(
      {interner_.intern("this"), this_type, true, false, span, false});
  lowered.params.push_back(this_local);
  const FuncId id = unit_.add_function(std::move(lowered));
  if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
  if (implicit) {
    implicit_default_ctors_[class_type.value()] = id;
    implicit_ctor_ids_.insert(id.value());
  } else {
    ctor_lists_[class_type.value()].push_back(id);
    ctor_ids_.emplace(class_type.value(), id);
    ctor_private_.emplace(class_type.value(), false);
  }
  constructor_functions_.insert(id.value());
  ctor_private_by_id_[id.value()] = false;

  // Build the body in the declaring unit so default member initializers resolve there
  // (S11.2.R01.8). The object storage is already zeroed before the constructor runs.
  const ast::StructDecl* declaration = nullptr;
  std::uint32_t declaration_unit = current_unit_;
  for (const auto& [type, decl] : declared_structs_) {
    if (type == class_type) {
      declaration = decl;
      break;
    }
  }
  if (declaration == nullptr) {
    if (const auto found = generic_instance_decls_.find(class_type.value());
        found != generic_instance_decls_.end()) {
      declaration = found->second;
    }
  }
  if (declaration != nullptr) {
    for (std::size_t unit_index = 0; unit_index < programs_.size(); ++unit_index) {
      for (const ast::StructDecl* candidate : programs_[unit_index]->structs) {
        if (candidate == declaration) {
          declaration_unit = static_cast<std::uint32_t>(unit_index);
        }
      }
    }
  }
  const std::uint32_t saved_unit = current_unit_;
  const FuncId saved_function = current_func_id_;
  const LocalId saved_this = current_this_;
  const TypeId saved_owner = current_method_owner_;
  const bool saved_const = current_method_is_const_;
  const bool saved_static = current_method_is_static_;
  const auto saved_scope = scope_;
  const auto saved_initialized = initialized_locals_;

  current_unit_ = declaration_unit;
  current_func_id_ = id;
  current_ = &unit_.function(id);
  current_this_ = this_local;
  current_method_owner_ = class_type;
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  scope_.clear();
  scope_[interner_.intern("this")] = this_local;
  initialized_locals_.clear();
  initialized_locals_.insert(this_local.value());
  std::vector<HirStmtId> inits = build_member_initializers(nullptr, class_type, true);
  hir::HirBlock body;
  body.stmts = std::move(inits);
  const HirStmtId body_id = unit_.add_stmt(span, std::move(body));
  unit_.function(id).body = body_id;

  current_unit_ = saved_unit;
  current_func_id_ = saved_function;
  current_ = saved_function.valid() ? &unit_.function(saved_function) : nullptr;
  current_this_ = saved_this;
  current_method_owner_ = saved_owner;
  current_method_is_const_ = saved_const;
  current_method_is_static_ = saved_static;
  scope_ = saved_scope;
  initialized_locals_ = saved_initialized;
  return id;
}

bool HirBuilder::type_needs_default_construction(
    TypeId type, std::unordered_set<std::uint32_t>& seen) {
  if (!types_.valid(type) || types_.is_error(type) || !types_.is_struct(type)) {
    return false;
  }
  if (!seen.insert(type.value()).second) return false;
  if (implicit_default_ctors_.contains(type.value())) return true;
  if (const auto found = ctor_lists_.find(type.value()); found != ctor_lists_.end()) {
    bool any_user = false;
    for (FuncId id : found->second) {
      if (implicit_ctor_ids_.contains(id.value())) continue;
      any_user = true;
      if (unit_.function(id).params.size() == 1) return true;
    }
    // A user-provided constructor suppresses the C++ implicit default constructor.
    if (any_user) return false;
  }
  for (const StructField& field : types_.info(type).fields) {
    if (type_needs_default_construction(field.type, seen)) return true;
  }
  return false;
}

std::optional<FuncId> HirBuilder::default_constructor_for(TypeId type, Span span) {
  if (!types_.valid(type) || types_.is_error(type) || !types_.is_struct(type)) {
    return std::nullopt;
  }
  // A user zero-argument constructor (or the constructor synthesized from default member
  // initializers) wins over an implicit one.
  if (const auto found = ctor_lists_.find(type.value()); found != ctor_lists_.end()) {
    bool any_user = false;
    for (FuncId id : found->second) {
      if (implicit_ctor_ids_.contains(id.value())) continue;
      any_user = true;
      if (unit_.function(id).params.size() == 1) {
        if (ctor_private_by_id_[id.value()] &&
            current_method_owner_ != types_.unqualified(type)) {
          error(span, DiagId::SemaPrivateAccess,
                "constructor of '" + type_name(type) + "' is private");
        }
        return id;
      }
    }
    // User constructors that all require arguments suppress the implicit default constructor.
    if (any_user) return std::nullopt;
  }
  if (const auto found = implicit_default_ctors_.find(type.value());
      found != implicit_default_ctors_.end()) {
    return found->second;
  }
  if (copy_ctor_ids_.contains(type.value()) || move_ctor_ids_.contains(type.value())) {
    // A user copy/move constructor suppresses implicit default construction.
    return std::nullopt;
  }
  std::unordered_set<std::uint32_t> seen;
  if (!type_needs_default_construction(type, seen)) return std::nullopt;
  // A by-value cycle cannot be completed anyway; stop if a synthesis is already in flight.
  if (!synthesizing_default_ctors_.insert(type.value()).second) return std::nullopt;
  const FuncId id = ensure_default_constructor(type, span, /*implicit=*/true);
  synthesizing_default_ctors_.erase(type.value());
  return id;
}

void HirBuilder::declare_aliases() {
  static const std::unordered_set<std::string> reserved = {
      "Elements", "type_info", "Option", "Result", "Weak", "String", "Exception", "Self",
      "IndexException", "KeyException", "NullReferenceException", "TypeCastException",
      "BorrowConflictException", "InvalidOperationException",
      "ArithmeticException", "OutOfMemoryException", "ThreadStartException",
      "StackOverflowException"};
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::TypeAliasDecl* declaration : programs_[unit]->type_aliases) {
      const std::string name(interner_.view(declaration->name));
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      if (reserved.contains(name)) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "'" + name + "' is a builtin type name and cannot be aliased");
        continue;
      }
      std::unordered_set<InternedString> seen_params;
      bool bad_params = false;
      for (const InternedString param : declaration->type_params) {
        if (!seen_params.insert(param).second) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "duplicate type parameter '" + std::string(interner_.view(param)) +
                    "' in alias '" + name + "'");
          bad_params = true;
        }
      }
      if (bad_params) continue;
      bool duplicate = false;
      if (const auto found = type_symbols_.find(declaration->name);
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_ ||
              (symbol.visibility != ast::Visibility::Private &&
               visibility != ast::Visibility::Private)) {
            duplicate = true;
          }
        }
      }
      if (const auto found = aliases_.find(name); found != aliases_.end()) {
        for (const AliasSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_ ||
              (symbol.visibility != ast::Visibility::Private &&
               visibility != ast::Visibility::Private)) {
            duplicate = true;
          }
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate type alias '" + name + "'");
        continue;
      }
      aliases_[name].push_back({declaration, current_unit_, visibility});
    }
  }
  diagnose_recursive_aliases();
}

std::optional<HirBuilder::AliasSymbol> HirBuilder::find_alias(std::string_view name,
                                                             Span span) {
  const auto found = aliases_.find(std::string(name));
  if (found == aliases_.end()) return std::nullopt;
  std::optional<AliasSymbol> result;
  for (const AliasSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility) &&
        !closure_visible(current_unit_, symbol.unit, name)) {
      continue;
    }
    if (result.has_value()) {
      error(span, DiagId::SemaAmbiguous,
            "ambiguous type alias '" + std::string(name) + "'");
      return std::nullopt;
    }
    result = symbol;
  }
  return result;
}

TypeId HirBuilder::expand_alias(const AliasSymbol& alias,
                                const std::vector<TypeId>& arguments,
                                const std::vector<std::int64_t>& value_arguments,
                                Span span) {
  const ast::TypeAliasDecl* declaration = alias.declaration;
  if (recursive_aliases_.contains(declaration)) return types_.error_type();
  std::size_t type_param_count = 0;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    if (i >= declaration->value_params.size() || !declaration->value_params[i]) {
      ++type_param_count;
    }
  }
  if (arguments.size() != type_param_count ||
      value_arguments.size() + type_param_count != declaration->type_params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "type alias '" + std::string(interner_.view(declaration->name)) +
              "' expects " + std::to_string(declaration->type_params.size()) +
              " argument(s)");
    return types_.error_type();
  }
  if (alias_depth_ >= 256) {
    error(span, DiagId::RecursiveTypeAlias,
          "type alias expansion exceeds 256 levels (recursive alias?)");
    return types_.error_type();
  }
  if (!alias_visiting_.insert(declaration).second) {
    error(span, DiagId::RecursiveTypeAlias,
          "recursive type alias '" +
              std::string(interner_.view(declaration->name)) + "'");
    return types_.error_type();
  }
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  current_unit_ = alias.unit;
  std::vector<InternedString> param_names;
  std::vector<ast::ConstraintExpr*> constraints;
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
    param_names.push_back(declaration->type_params[i]);
    constraints.push_back(i < declaration->type_constraints.size()
                              ? declaration->type_constraints[i]
                              : nullptr);
    ++type_index;
  }
  // Reports violated constraints; instantiation continues for error recovery. Poison
  // non-storable bindings so a generic alias target does not report the same type
  // argument again at the alias declaration.
  (void)check_type_constraints(param_names, constraints, arguments, span);
  {
    std::size_t type_index = 0;
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      const bool is_value =
          i < declaration->value_params.size() && declaration->value_params[i];
      if (is_value) continue;
      if (type_index < arguments.size() && !type_is_storable(arguments[type_index])) {
        type_bindings_[declaration->type_params[i]] = types_.error_type();
      }
      ++type_index;
    }
  }
  ++alias_depth_;
  const TypeId result =
      declaration->target != nullptr ? lower_type(*declaration->target)
                                     : types_.error_type();
  --alias_depth_;
  alias_visiting_.erase(declaration);
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  current_unit_ = saved_unit;
  return result;
}

void HirBuilder::declare_extensions() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::ExtendDecl* declaration : programs_[unit]->extends) {
      if (declaration->target == nullptr) continue;
      if (declaration->methods.empty()) {
        collect_extension_conformance(declaration, static_cast<std::uint32_t>(unit));
        continue;
      }
      if (declaration->target->kind == ast::NodeKind::GenericType) {
        continue;  // recorded by record_builtin_extensions
      }
      TypeId target = types_.unqualified(lower_type(*declaration->target));
      if (types_.is_error(target)) continue;
      if (types_.is_dynamic_interface(target)) target = types_.info(target).element;
      if (types_.is_interface(target)) {
        if (interface_instance_decls_.contains(target.value()) ||
            generic_instance_args_.contains(target.value())) {
          error(declaration->target->span, DiagId::SemaTypeMismatch,
                "extending a concrete generic interface instance is not supported; "
                "write the interface with type parameters (for example "
                "'extend ICursor<T>')");
          continue;
        }
        collect_interface_extensions_for_type(declaration, target,
                                              static_cast<std::uint32_t>(unit));
        continue;
      }
      if (!types_.is_struct(target) && !types_.is_class(target) &&
          !types_.is_variant(target) && !types_.is_enum(target)) {
        error(declaration->target->span, DiagId::SemaTypeMismatch,
              "'extend' target must be a struct, class, variant, enum, or interface");
        continue;
      }
      auto& methods = extension_methods_[target.value()];
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      for (const ast::FuncDecl* method : declaration->methods) {
        record_extension_visibility(method, visibility);
        methods.push_back({method, static_cast<std::uint32_t>(unit), visibility});
      }
    }
  }
  finalize_extension_evidence_declarations();
  // Generic extension targets must name a generic struct/class with matching arity
  // (S12.4.R06).
  for (const auto& [name, extensions] : builtin_extensions_) {
    const bool builtin = name == "Option" || name == "Result";
    const std::vector<GenericDecl> generic_candidates =
        preferred_generic_classes(name);
    if (generic_candidates.empty()) {
      if (const auto iface = generic_interfaces_.find(name);
          iface != generic_interfaces_.end() && !iface->second.empty()) {
        for (const GenericInterfaceDecl& interface_decl : iface->second) {
          collect_interface_extensions_for_template(extensions,
                                                    interface_decl.declaration,
                                                    interface_decl.unit);
        }
        continue;
      }
    }
    for (const BuiltinExtension& extension : extensions) {
      if (builtin) {
        if (extension.has_target_unit) {
          error(extension.span, DiagId::SemaTypeMismatch,
                "generic extension target '" + name +
                    "' is not a generic struct or class");
        } else {
          const std::size_t expected = name == "Option" ? 1u : 2u;
          if (extension.type_params.size() != expected) {
            error(extension.span, DiagId::SemaArgumentCount,
                  "generic extension target '" + name + "' expects " +
                      std::to_string(expected) + " argument(s)");
          }
        }
        continue;
      }
      if (generic_candidates.empty()) {
        const std::vector<GenericVariantDecl> variant_candidates =
            preferred_generic_variants(name);
        if (!variant_candidates.empty()) {
          const GenericVariantDecl& primary_variant = variant_candidates.front();
          if (extension.has_target_unit &&
              primary_variant.unit != extension.target_unit) {
            error(extension.span, DiagId::SemaUnknownName,
                  "unit '" +
                      std::string(programs_[extension.target_unit]->unit_name) +
                      "' has no generic type '" + name + "'");
            continue;
          }
          const std::size_t expected = primary_variant.declaration->type_params.size();
          if (extension.type_params.size() != expected ||
              !extension.value_params.empty()) {
            error(extension.span, DiagId::SemaArgumentCount,
                  "generic extension target '" + name + "' expects " +
                      std::to_string(expected) + " type and 0 value parameter(s)");
          }
          continue;
        }
        error(extension.span, DiagId::SemaTypeMismatch,
              "generic extension target '" + name +
                  "' is not a generic struct, class, or variant");
        continue;
      }
      const GenericDecl& primary_generic = generic_candidates.front();
      if (extension.has_target_unit &&
          primary_generic.unit != extension.target_unit) {
        error(extension.span, DiagId::SemaUnknownName,
              "unit '" +
                  std::string(programs_[extension.target_unit]->unit_name) +
                  "' has no generic type '" + name + "'");
        continue;
      }
      const ast::StructDecl* declaration = primary_generic.declaration;
      std::size_t type_param_count = 0;
      std::size_t value_param_count = 0;
      for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
        if (i < declaration->value_params.size() && declaration->value_params[i]) {
          ++value_param_count;
        } else {
          ++type_param_count;
        }
      }
      if (extension.type_params.size() != type_param_count ||
          extension.value_params.size() != value_param_count) {
        error(extension.span, DiagId::SemaArgumentCount,
              "generic extension target '" + name + "' expects " +
                  std::to_string(type_param_count) + " type and " +
                  std::to_string(value_param_count) + " value parameter(s)");
      }
    }
  }
}

void HirBuilder::declare_builtin_extension_methods(std::string_view base_name,
                                                   const std::vector<TypeId>& arguments,
                                                   TypeId instance) {
  if (!builtin_extensions_ready_.insert(instance.value()).second) return;
  const auto found = builtin_extensions_.find(std::string(base_name));
  if (found == builtin_extensions_.end()) return;
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  const std::string display(types_.name(instance));
  for (const BuiltinExtension& extension : found->second) {
    const ast::FuncDecl* method = extension.declaration;
    if (extension.type_params.size() != arguments.size()) continue;  // arity diagnosed above
    current_unit_ = extension.unit;
    for (std::size_t i = 0; i < extension.type_params.size(); ++i) {
      type_bindings_[extension.type_params[i]] = arguments[i];
    }
    if (method->is_move_method &&
        (method->is_const_method || method->is_static_method ||
         method->returns_ref)) {
      error(method->span, DiagId::SemaUnsupported,
            "a move receiver is only allowed on a non-static, non-const value method");
      continue;
    }
    if (method->is_move_method && types_.is_class(instance)) {
      error(method->span, DiagId::SemaUnsupported,
            "a move receiver is only allowed on a struct or variant");
      continue;
    }
    const std::uint64_t key = method_key(instance, method->name);
    if (method_ids_.contains(key)) {
      if (!is_extension_method(key)) {
        error(method->span, DiagId::SemaDuplicateName,
              "duplicate method '" + display + "." +
                  std::string(interner_.view(method->name)) + "'");
        continue;
      }
      const std::string new_outer_key = outer_where_key(method->outer_constraints);
      const auto same_existing = [&](FuncId existing, std::uint32_t existing_unit) {
        if (existing_unit != extension.unit) return false;
        if (!same_method_signature(*method, unit_.function(existing),
                                   method->is_static_method)) {
          return false;
        }
        const auto key_found = method_outer_keys_.find(existing.value());
        const std::string existing_key =
            key_found == method_outer_keys_.end() ? std::string() : key_found->second;
        return existing_key == new_outer_key;
      };
      bool duplicate = false;
      if (extension_method_units_.at(key) == extension.unit) {
        duplicate = same_existing(method_ids_.at(key), extension_method_units_.at(key));
      }
      if (!duplicate) {
        if (const auto extras = extra_extension_methods_.find(key);
            extras != extra_extension_methods_.end()) {
          for (const ExtensionMethodInstance& candidate : extras->second) {
            if (same_existing(candidate.id, candidate.unit)) {
              duplicate = true;
              break;
            }
          }
        }
      }
      if (duplicate) {
        error(method->span, DiagId::SemaDuplicateName,
              "duplicate method '" + display + "." +
                  std::string(interner_.view(method->name)) + "'");
        continue;
      }
      // A same-named extension with a different signature/where or from another unit
      // coexists; resolution picks by overload/order rules.
    }
    if (!method->type_params.empty()) {
      GenericMethodDecl generic;
      generic.declaration = method;
      generic.unit = extension.unit;
      generic.owner = instance;
      generic.is_extension = true;
      for (std::size_t i = 0; i < extension.type_params.size(); ++i) {
        generic.owner_bindings.emplace_back(extension.type_params[i], arguments[i]);
      }
      if (const auto existing = generic_methods_.find(key);
          existing != generic_methods_.end()) {
        if (!existing->second.is_extension) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate method '" + display + "." +
                    std::string(interner_.view(method->name)) + "'");
          continue;
        }
        const auto same_decl = [&](const GenericMethodDecl& candidate) {
          return candidate.declaration != nullptr &&
                 candidate.unit == extension.unit &&
                 same_generic_signature(*candidate.declaration, *method) &&
                 same_constraint_list(candidate.declaration->type_constraints,
                                      method->type_constraints) &&
                 same_outer_constraint_list(candidate.declaration->outer_constraints,
                                            method->outer_constraints);
        };
        bool duplicate = same_decl(existing->second);
        if (!duplicate) {
          if (const auto extras = extra_generic_extension_methods_.find(key);
              extras != extra_generic_extension_methods_.end()) {
            for (const GenericMethodDecl& candidate : extras->second) {
              if (same_decl(candidate)) { duplicate = true; break; }
            }
          }
        }
        if (duplicate) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate method '" + display + "." +
                    std::string(interner_.view(method->name)) + "'");
          continue;
        }
        generic.ordinal = 1 + static_cast<std::uint32_t>(
                                  extra_generic_extension_methods_[key].size());
        extra_generic_extension_methods_[key].push_back(std::move(generic));
        continue;
      }
      generic_methods_.emplace(key, std::move(generic));
      continue;
    }
    hir::HirFunction lowered;
    lowered.name =
        interner_.intern(display + "." + std::string(interner_.view(method->name)));
    lowered.return_type =
        method->return_type ? lower_type(*method->return_type) : types_.error_type();
    lowered.returns_ref = method->returns_ref;
    lowered.returns_const_ref = method->returns_const_ref;
    check_ref_return_type(lowered, method->span);
    lowered.is_noexcept = method->is_noexcept;
    lowered.is_unsafe = method->is_unsafe;
    lowered.is_const_method = method->is_const_method;
    lowered.is_move_method = method->is_move_method;
    lowered.is_class_method = types_.is_class(instance);
    lowered.is_extension = true;
    lowered.method_owner = instance;
    const LocalId this_local{0};
    const TypeId this_base =
        method->is_const_method ? types_.const_type(instance) : instance;
    const TypeId this_type =
        types_.is_class(instance) ? this_base : types_.pointer_to(this_base);
    lowered.locals.push_back({interner_.intern("this"), this_type, true,
                              false, method->span, false});
    lowered.params.push_back(this_local);
    std::unordered_map<InternedString, bool> seen_params;
    for (const ast::Param& param : method->params) {
      TypeId type = param.type ? lower_type(*param.type) : types_.error_type();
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
      lowered.locals.push_back({param.name, local_type, true,
                                param_is_const(param.mode), param.span, by_ref,
                                stored_mode});
      lowered.params.push_back(local);
    }
    if (lowered.is_const_method && lowered.returns_ref && !lowered.returns_const_ref) {
      error(method->span, DiagId::SemaConstAssignment,
            "a const method must return a const ref, not a mutable ref");
    }
    const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
    record_extension_function(id, method);
    if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
    if (method_ids_.contains(key)) {
      extra_extension_methods_[key].push_back({id, extension.unit});
    } else {
      method_ids_.emplace(key, id);
      method_private_.emplace(key, false);
      extension_method_units_.emplace(key, extension.unit);
    }
    std::vector<std::pair<InternedString, TypeId>> bindings;
    for (std::size_t i = 0; i < extension.type_params.size(); ++i) {
      bindings.emplace_back(extension.type_params[i], arguments[i]);
    }
    std::vector<std::pair<InternedString, std::int64_t>> value_bindings;
    if (const auto stored = generic_instance_value_bindings_.find(instance.value());
        stored != generic_instance_value_bindings_.end()) {
      for (InternedString parameter : extension.value_params) {
        for (const auto& [name_param, value] : stored->second) {
          if (name_param == parameter) {
            value_bindings.emplace_back(parameter, value);
            value_bindings_.emplace(parameter, value);
            break;
          }
        }
      }
    }
    // S10.6.R06.6 / S12.4.R06.2: signature and body are both checked at instantiation time
    // against the concrete type; an unused method still rejects an unsupported instantiation.
    register_method_constraints(id, method->outer_constraints, extension.unit, bindings);
    if (method_constraints_hold(id)) {
      bodies_.push_back(BodyEntry{id, method, nullptr, instance, this_local,
                                  method->is_const_method, extension.unit,
                                  std::move(bindings), std::move(value_bindings), false, {}});
    }
  }
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  current_unit_ = saved_unit;
}

void HirBuilder::validate_manual_lifecycle_for(TypeId type,
                                               const ast::StructDecl* declaration) {
  {
    if (declaration->is_class) return;
    const bool has_hooks =
        dtor_ids_.contains(type.value()) || copy_ctor_ids_.contains(type.value()) ||
        move_ctor_ids_.contains(type.value()) || copy_assign_ids_.contains(type.value()) ||
        move_assign_ids_.contains(type.value());
    if (!has_hooks) return;
    if (!dtor_ids_.contains(type.value())) {
      error(declaration->span, DiagId::SemaUnsupported,
            "a manual-lifecycle struct requires a destructor");
    }
    if (declaration->is_nocopy) {
      if (copy_ctor_ids_.contains(type.value()) ||
          copy_assign_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a nocopy struct cannot declare copy hooks");
      }
    } else {
      if (!copy_ctor_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a manual-lifecycle struct requires a copy constructor (or declare nocopy)");
      }
      if (!copy_assign_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a manual-lifecycle struct requires a copy assignment (or declare nocopy)");
      }
    }
    if (declaration->is_nomove) {
      if (move_ctor_ids_.contains(type.value()) ||
          move_assign_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a nomove struct cannot declare move hooks");
      }
    } else {
      if (!move_ctor_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a manual-lifecycle struct requires a move constructor (or declare nomove)");
      }
      if (!move_assign_ids_.contains(type.value())) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a manual-lifecycle struct requires a move assignment (or declare nomove)");
      }
    }
  }
}

void HirBuilder::validate_manual_lifecycle() {
  for (const auto& [type, declaration] : declared_structs_) {
    validate_manual_lifecycle_for(TypeId{type}, declaration);
  }
}

void HirBuilder::validate_generic_manual_lifecycle() {
  for (const auto& [type, declaration] : generic_instance_decls_) {
    validate_manual_lifecycle_for(TypeId{type}, declaration);
  }
}

bool HirBuilder::is_place_value(HirExprId value) const {
  if (!value.valid()) return false;
  const hir::HirExpr& expr = unit_.expr(value);
  if (std::holds_alternative<hir::HirPlaceRead>(expr.data) ||
      std::holds_alternative<hir::HirDeref>(expr.data)) {
    return true;
  }
  if (const auto* convert = std::get_if<hir::HirConvert>(&expr.data)) {
    if (types_.unqualified(unit_.expr(convert->value).type) !=
        types_.unqualified(expr.type)) {
      return false;
    }
    return is_place_value(convert->value);
  }
  return false;
}

std::optional<hir::HirPlace> HirBuilder::value_reference_place(
    HirExprId value, Span span, HirExprId* source_value) {
  if (!value.valid()) return std::nullopt;
  if (source_value != nullptr) *source_value = value;
  // Peel const-only conversions to locate the underlying place expression. The original
  // expression (with its conversions) stays as the ref-arg value so no node is orphaned.
  HirExprId base = value;
  while (true) {
    const hir::HirExpr& expr = unit_.expr(base);
    const auto* convert = std::get_if<hir::HirConvert>(&expr.data);
    if (convert == nullptr ||
        !types_.const_compatible(unit_.expr(convert->value).type, expr.type)) {
      break;
    }
    base = convert->value;
  }
  const auto has_index = [](const hir::HirPlace& place) {
    for (const hir::HirProjection& projection : place.projections) {
      if ((projection.kind == hir::HirProjection::Kind::Index ||
           projection.kind == hir::HirProjection::Kind::PtrIndex) &&
          projection.index.valid()) {
        return true;
      }
    }
    return false;
  };
  if (const auto* move = std::get_if<hir::HirMove>(&unit_.expr(base).data)) {
    hir::HirPlace place = move->place;
    if (!has_index(place)) return place;
    return compound_write_place(&place, span);
  }
  if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(base).data)) {
    if (!has_index(read->place)) return read->place;
    // Split index expressions between the source read and the address place: HIR is a tree,
    // so the source place keeps the first fresh index read and the address gets the second.
    return compound_write_place(&read->place, span);
  }
  if (auto* deref = std::get_if<hir::HirDeref>(&unit_.expr(base).data)) {
    const HirExprId original_pointer = deref->pointer;
    HirExprId pointer = original_pointer;
    while (true) {
      const hir::HirExpr& pointer_expr = unit_.expr(pointer);
      const auto* convert = std::get_if<hir::HirConvert>(&pointer_expr.data);
      if (convert == nullptr ||
          !types_.const_compatible(unit_.expr(convert->value).type,
                                   pointer_expr.type)) {
        break;
      }
      pointer = convert->value;
    }
    if (auto* pointer_read = std::get_if<hir::HirPlaceRead>(&unit_.expr(pointer).data)) {
      if (!types_.is_pointer(place_type(pointer_read->place))) return std::nullopt;
      hir::HirPlace address_place = pointer_read->place;
      if (has_index(pointer_read->place)) {
        address_place = compound_write_place(&pointer_read->place, span);
      }
      address_place.projections.push_back(
          hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
      return address_place;
    }
    const TypeId pointer_type = unit_.expr(original_pointer).type;
    if (!types_.is_pointer(pointer_type)) return std::nullopt;
    const LocalId temp = add_local(
        interner_.intern("$tmp_deref_place" + std::to_string(match_counter_++)),
        pointer_type, false, false, span, false);
    pending_stmts_.push_back(
        unit_.add_stmt(span, hir::HirLocalDecl{temp, original_pointer}));
    const HirExprId temp_read = unit_.add_expr(
        pointer_type, span, hir::HirPlaceRead{hir::HirPlace{temp, {}}});
    // Rebind the deref to the materialized pointer so the original pointer expression is
    // consumed once by the temp declaration and no enclosing conversion becomes orphaned.
    unit_.expr(base).data = hir::HirDeref{temp_read};
    return hir::HirPlace{temp,
                         {hir::HirProjection{hir::HirProjection::Kind::Deref,
                                             HirExprId{}, 0}}};
  }
  return std::nullopt;
}

HirExprId HirBuilder::build_variant_payload(const ast::Expr& argument, TypeId payload) {
  HirExprId value = build_expr(argument, payload);
  if (!value.valid()) return value;
  if (inference_active() &&
      (types_.contains_infer(payload) || types_.contains_infer(unit_.expr(value).type))) {
    if (!unify_inference(payload, unit_.expr(value).type, inference_evidence_origin_,
                         argument.span)) {
      error(argument.span, DiagId::SemaTypeMismatch,
            "variant payload of type `" + type_name(unit_.expr(value).type) +
                "` does not match `" + type_name(payload) + "`");
      return make_error(argument.span);
    }
    if (types_.contains_infer(payload)) payload = substitute_inference_type(payload);
  }
  const TypeId base = types_.unqualified(payload);
  const bool moving = move_exprs_.contains(value.value());
  if (!moving && is_place_value(value) &&
      (types_.is_struct(base) || types_.is_variant(base) ||
       types_.kind(base) == TypeKind::Array)) {
    std::unordered_set<std::uint32_t> copy_seen;
    if (!type_copyable(payload, copy_seen)) {
      error(argument.span, DiagId::SemaUnsupported,
            "cannot copy a value of a move-only type into a variant payload");
    } else {
      check_large_array_copy(payload, argument.span);
    }
  }
  if (!moving) return value;
  if (!types_.is_struct(base) && !types_.is_variant(base) && !types_.is_union(base)) {
    return value;
  }
  if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
    const hir::HirPlace place = read->place;
    unit_.expr(value).data = hir::HirMove{place};
  }
  if (types_.is_struct(base) || types_.is_variant(base)) {
    // Register the derived move hook now so MIR can find it when storing the payload.
    (void)hook_for(base, true, /*assignment=*/false);
  }
  return value;
}

HirExprId HirBuilder::as_moved_value(HirExprId value) {
  if (!value.valid()) return value;
  if (!move_exprs_.contains(value.value())) return value;
  hir::HirExpr& expression = unit_.expr(value);
  const TypeId base = types_.unqualified(expression.type);
  if (!types_.is_struct(base) && !types_.is_variant(base) && !types_.is_union(base) &&
      types_.kind(base) != TypeKind::Array) {
    return value;
  }
  if (auto* read = std::get_if<hir::HirPlaceRead>(&expression.data)) {
    const hir::HirPlace moved_place = read->place;
    expression.data = hir::HirMove{moved_place};
  }
  return value;
}

HirExprId HirBuilder::materialize_copy(HirExprId value, Span span) {
  if (!value.valid()) return value;
  const TypeId value_type = unit_.expr(value).type;
  const TypeId type = types_.unqualified(value_type);
  if ((!types_.is_struct(type) && !types_.is_variant(type) &&
       types_.kind(type) != TypeKind::Array) ||
      !is_place_value(value)) {
    return value;
  }
  const bool is_move = move_exprs_.contains(value.value());
  const auto hook = hook_for(type, is_move, false);
  if (!hook) return value;
  const LocalId temp = add_local(
      interner_.intern(is_move ? "$mhook" : "$hook"), type, false, false, span, false);
  const hir::HirPlace place{temp, {}};
  const HirExprId slot =
      unit_.add_expr(types_.pointer_to(type), span, hir::HirAddressOf{place});
  const HirExprId argument = ref_argument(value, *hook, span);
  const HirExprId call =
      unit_.add_expr(types_.void_type(), span, hir::HirCall{*hook, {slot, argument}});
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{temp, zero_expr(type, span)}));
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
  // The move hook receives a reference to the source and leaves it in a destructible
  // moved-from state; the source is destroyed normally by its owner (S07.4.R02.11).
  return unit_.add_expr(type, span, hir::HirPlaceRead{place});
}
}  // namespace muc
