// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      AST type-expression lowering
// not:       type layout and ABI facts
// pass:      sema → hir
// concept:   type lowering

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

TypeId HirBuilder::lower_type(const ast::TypeExpr& type) {
  TypeId base = lower_type_impl(type);
  if (type.is_const && !types_.is_error(base)) base = types_.const_type(base);
  if (!type.is_weak) return base;
  if (types_.is_error(base)) return base;
  if (types_.is_const(base)) {
    error(type.span, DiagId::SemaTypeMismatch, "'weak const' is not allowed");
    return types_.error_type();
  }
  if (!types_.is_class(base)) {
    error(type.span, DiagId::SemaTypeMismatch, "'weak' requires a class type");
    return types_.error_type();
  }
  if (types_.is_shared_class(base)) {
    error(type.span, DiagId::SemaUnsupported,
          "shared class weak references are not supported in 0.1");
    return types_.error_type();
  }
  return types_.weak_to(base);
}

TypeId HirBuilder::lower_type_impl(const ast::TypeExpr& type) {
  switch (type.kind) {
    case ast::NodeKind::NamedType: {
      const auto& named = static_cast<const ast::NamedType&>(type);
      const std::string_view name = interner_.view(named.name);
      if (const auto binding = type_bindings_.find(named.name);
          binding != type_bindings_.end()) {
        return binding->second;
      }
      if (name.find('.') != std::string_view::npos) {
        // Qualified type `a.b.T` (S15.3.R03): the dotted prefix resolves to one directly
        // imported unit by the strict suffix/alias rule.
        const std::size_t dot = name.rfind('.');
        const std::string prefix(name.substr(0, dot));
        const std::string type_name(name.substr(dot + 1));
        const UnitPrefixResolution resolved = resolve_unit_prefix(prefix);
        if (resolved.status != UnitPrefixResolution::Status::Found) {
          report_unit_prefix_error(resolved, prefix, type.span, DiagId::SemaUnknownName);
          return types_.error_type();
        }
        const std::uint32_t unit_index = resolved.unit;
        const std::string unit_name = resolved.full_name;
        bool hidden_internal = false;
        const auto found = type_symbols_.find(interner_.intern(type_name));
        if (found != type_symbols_.end()) {
          for (const TypeSymbol& symbol : found->second) {
            if (symbol.unit != unit_index) continue;
            if (symbol.visibility == ast::Visibility::Private) continue;
            if (!can_see(symbol.unit, symbol.visibility)) {
              hidden_internal = true;
              continue;
            }
            return symbol.type;
          }
        }
        if (const auto alias = aliases_.find(type_name); alias != aliases_.end()) {
          for (const AliasSymbol& symbol : alias->second) {
            if (symbol.unit != unit_index) continue;
            if (symbol.visibility == ast::Visibility::Private) continue;
            if (!can_see(symbol.unit, symbol.visibility)) {
              hidden_internal = true;
              continue;
            }
            return expand_alias(symbol, {}, {}, type.span);
          }
        }
        if (hidden_internal) {
          error(type.span, DiagId::InternalCrossLibrary,
                "internal type '" + type_name + "' of unit '" + unit_name +
                    "' is not accessible across libraries");
          return types_.error_type();
        }
        error(type.span, DiagId::SemaUnknownName,
              "unit '" + unit_name + "' has no type '" + type_name + "'");
        return types_.error_type();
      }
      TypeId base = types_.error_type();
      if (name == "Throwable") {
        error(type.span, DiagId::ThrowableRemoved,
              "the 'Throwable' interface has been removed; use 'Exception'");
        return types_.error_type();
      }
      if (name == "Elements") {
        error(type.span, DiagId::SemaTypeMismatch,
              "'Elements<T>' requires exactly one type argument");
        return types_.error_type();
      }
      if (name == "Self") {
        if (!allow_self_in_types_) {
          error(type.span, DiagId::SemaUnsupported,
                "'Self' is only valid inside an interface");
          return types_.error_type();
        }
        base = types_.self_type();
      } else if (const auto builtin = named_builtin_type(name)) {
        base = *builtin;
      } else if (aliases_.contains(std::string(name))) {
        const auto alias = find_alias(name, type.span);
        if (!alias.has_value()) {
          // find_alias already reports ambiguity. If no alias is visible at all, produce a
          // user-facing diagnostic instead of letting an error type reach MIR (which would
          // surface as an internal verifier error).
          bool any_visible = false;
          std::string owner;
          for (const AliasSymbol& symbol : aliases_[std::string(name)]) {
            if (can_see(symbol.unit, symbol.visibility)) {
              any_visible = true;
              break;
            }
            if (owner.empty()) owner = programs_[symbol.unit]->unit_name;
          }
          if (!any_visible) {
            error(type.span, DiagId::SemaUnknownType,
                  "type alias '" + std::string(name) + "' is not visible; add 'use " +
                      owner + ";'");
          }
          return types_.error_type();
        }
        base = expand_alias(*alias, {}, {}, type.span);
        if (types_.is_error(base)) return base;
      } else if (const auto user = peek_type(name); user.has_value()) {
        // A visible non-generic declaration shadows generic declarations with the same
        // name from other units (15 S15.5.R02.3), including the prelude.
        base = *user;
      } else if (const auto generic_hit = [&]() -> bool {
        const std::string generic_name(name);
        const auto report_missing = [&](std::size_t count, std::uint32_t unit,
                                        ast::Visibility visibility) {
          if (count == 0 || !can_see(unit, effective_visibility(visibility))) {
            return false;
          }
          const std::string key = std::to_string(type.span.file.value()) + ":" +
                                  std::to_string(sources_.line_column(type.span).line) +
                                  ":" + generic_name;
          if (!reported_missing_generic_types_.insert(key).second) return true;
          error(type.span, DiagId::SemaArgumentCount,
                "generic type '" + generic_name + "' requires " +
                    std::to_string(count) + " type argument(s); write '" +
                    generic_name + "<...>'");
          return true;
        };
        if (const auto found = generic_decls_.find(generic_name);
            found != generic_decls_.end() && !found->second.empty() &&
            found->second.front().declaration != nullptr) {
          const GenericDecl& generic = found->second.front();
          return report_missing(generic.declaration->type_params.size(), generic.unit,
                                generic.declaration->visibility);
        }
        if (const auto found = generic_union_decls_.find(generic_name);
            found != generic_union_decls_.end() && !found->second.empty() &&
            found->second.front().declaration != nullptr) {
          const GenericUnionDecl& generic = found->second.front();
          return report_missing(generic.declaration->type_params.size(), generic.unit,
                                generic.declaration->visibility);
        }
        if (const auto found = generic_variant_decls_.find(generic_name);
            found != generic_variant_decls_.end() && !found->second.empty() &&
            found->second.front().declaration != nullptr) {
          const GenericVariantDecl& generic = found->second.front();
          return report_missing(generic.declaration->type_params.size(), generic.unit,
                                generic.declaration->visibility);
        }
        return false;
      }(); generic_hit) {
        return types_.error_type();
      } else if (const auto user = find_type(name, type.span)) {
        base = *user;
      } else {
        return types_.error_type();
      }
      if (!type.is_dynamic) return base;
      if (!types_.is_interface(base)) {
        error(type.span, DiagId::SemaTypeMismatch,
              "'dynamic' applies only to interface types");
        return types_.error_type();
      }
      return types_.dynamic_interface_type(base);
    }
    case ast::NodeKind::GenericType: {
      const auto& generic = static_cast<const ast::GenericType&>(type);
      std::string_view name = interner_.view(generic.name);
      // Unit-qualified generic instance (`a.b.G<int>`); the unit must be imported.
      std::optional<std::uint32_t> qualified_unit;
      std::string qualified_unit_name;
      if (name.find('.') != std::string_view::npos) {
        const std::size_t dot = name.rfind('.');
        const std::string prefix(name.substr(0, dot));
        const std::string plain(name.substr(dot + 1));
        const UnitPrefixResolution resolved = resolve_unit_prefix(prefix);
        if (resolved.status != UnitPrefixResolution::Status::Found) {
          report_unit_prefix_error(resolved, prefix, type.span, DiagId::SemaUnknownName);
          return types_.error_type();
        }
        qualified_unit = resolved.unit;
        qualified_unit_name = resolved.full_name;
        name = interner_.view(interner_.intern(plain));
      }
      // Lower type-argument slots lazily: value-parameter positions must not be lowered as
      // types (an identifier may name a manifest constant or an outer value parameter).
      std::optional<std::vector<TypeId>> lowered_arguments;
      const auto arguments = [&]() -> const std::vector<TypeId>& {
        if (!lowered_arguments.has_value()) {
          std::vector<TypeId> lowered;
          for (const ast::TypeExpr* argument : generic.args) {
            if (argument == nullptr) continue;  // a value-argument position (`Buf<3>`)
            lowered.push_back(lower_type(*argument));
          }
          lowered_arguments = std::move(lowered);
        }
        return *lowered_arguments;
      };
      if (!qualified_unit.has_value() && name == "Elements") {
        if (generic.args.size() != 1 || generic.args[0] == nullptr) {
          error(type.span, DiagId::SemaArgumentCount,
                "'Elements<T>' requires exactly one type argument");
          return types_.error_type();
        }
        if (types_.is_error(arguments()[0])) return types_.error_type();
        // Every type argument must be storable (10 S10.3.R01); a nested view is rejected.
        if (!type_is_storable(arguments()[0])) {
          error(type.span, DiagId::SemaTypeMismatch,
                not_storable_type_argument_message(type_name(arguments()[0])));
          return types_.error_type();
        }
        return types_.elements_type(arguments()[0]);
      }
      // Maps explicit arguments to the declaration's type/value parameter kinds
      // (`<N: isize>` value parameters, S10.3.R10). Shared by generic structs and unions.
      const auto map_generic_arguments =
          [&](const std::vector<InternedString>& param_names,
              const std::vector<bool>& value_flags, std::vector<TypeId>& type_args,
              std::vector<std::int64_t>& value_args) {
            for (std::size_t i = 0; i < param_names.size(); ++i) {
              const bool is_value = i < value_flags.size() && value_flags[i];
              if (is_value) {
                std::int64_t value = 0;
                if (i < generic.value_args.size() && generic.value_args[i] != nullptr) {
                  const auto constant = eval_manifest(*generic.value_args[i]);
                  if (!constant.has_value() ||
                      constant->kind != ManifestConstant::Kind::Integer) {
                    error(type.span, DiagId::SemaTypeMismatch,
                          "generic value argument must be an integer constant");
                  } else {
                    value = constant->integer;
                  }
                } else if (i < generic.args.size() && generic.args[i] != nullptr &&
                           generic.args[i]->kind == ast::NodeKind::NamedType) {
                  // An identifier parsed as a type argument in a value position: resolve
                  // it as a manifest constant or an enclosing value parameter.
                  const std::string_view arg_name = interner_.view(
                      static_cast<const ast::NamedType&>(*generic.args[i]).name);
                  if (const auto bound = value_bindings_.find(
                          interner_.intern(arg_name));
                      bound != value_bindings_.end()) {
                    value = bound->second;
                  } else if (const auto found =
                                 find_manifest(interner_.intern(arg_name), type.span,
                                               false);
                             found.has_value() &&
                             found->kind == ManifestConstant::Kind::Integer) {
                    value = found->integer;
                  } else {
                    error(type.span, DiagId::SemaTypeMismatch,
                          "generic value argument must be an integer constant");
                  }
                } else {
                  error(type.span, DiagId::SemaArgumentCount,
                        "generic type '" + std::string(name) +
                            "' expects a value argument for '" +
                            std::string(interner_.view(param_names[i])) + "'");
                }
                value_args.push_back(value);
              } else {
                if (i < generic.args.size() && generic.args[i] != nullptr) {
                  type_args.push_back(lower_type(*generic.args[i]));
                } else {
                  error(type.span, DiagId::SemaArgumentCount,
                        "generic type '" + std::string(name) +
                            "' expects a type argument for '" +
                            std::string(interner_.view(param_names[i])) + "'");
                  type_args.push_back(types_.error_type());
                }
              }
            }
            if (generic.args.size() != param_names.size() ||
                generic.value_args.size() != param_names.size()) {
              error(type.span, DiagId::SemaArgumentCount,
                    "generic type '" + std::string(name) + "' expects " +
                        std::to_string(param_names.size()) + " argument(s), got " +
                        std::to_string(std::max(generic.args.size(),
                                                generic.value_args.size())));
            }
          };
      if (current_generic_type_override_.has_value()) {
        const GenericTypeOverride& type_override = *current_generic_type_override_;
        if (type_override.name == std::string(name) &&
            (!qualified_unit.has_value() || *qualified_unit == type_override.unit)) {
          std::vector<TypeId> type_arguments;
          std::vector<std::int64_t> value_arguments;
          switch (type_override.kind) {
            case GenericTypeOverride::Kind::Class: {
              const auto* declaration =
                  static_cast<const ast::StructDecl*>(type_override.declaration);
              map_generic_arguments(declaration->type_params, declaration->value_params,
                                    type_arguments, value_arguments);
              return instantiate_generic_class(
                  GenericDecl{declaration, type_override.unit, type_override.ordinal},
                  type_arguments, value_arguments, type.span);
            }
            case GenericTypeOverride::Kind::Variant: {
              const auto* declaration =
                  static_cast<const ast::VariantDecl*>(type_override.declaration);
              map_generic_arguments(declaration->type_params, std::vector<bool>{},
                                    type_arguments, value_arguments);
              return instantiate_generic_variant(
                  GenericVariantDecl{declaration, type_override.unit,
                                     type_override.ordinal},
                  type_arguments, type.span);
            }
            case GenericTypeOverride::Kind::Union: {
              const auto* declaration =
                  static_cast<const ast::UnionDecl*>(type_override.declaration);
              map_generic_arguments(declaration->type_params, declaration->value_params,
                                    type_arguments, value_arguments);
              return instantiate_generic_union(
                  GenericUnionDecl{declaration, type_override.unit,
                                   type_override.ordinal},
                  type_arguments, value_arguments, type.span);
            }
            case GenericTypeOverride::Kind::Interface: {
              const auto* declaration =
                  static_cast<const ast::InterfaceDecl*>(type_override.declaration);
              map_generic_arguments(declaration->type_params, declaration->value_params,
                                    type_arguments, value_arguments);
              const TypeId base = instantiate_interface(
                  declaration, type_override.unit, type_arguments, value_arguments,
                  type.span, type_override.ordinal);
              if (!type.is_dynamic) return base;
              if (types_.is_error(base)) return base;
              if (!types_.is_interface(base)) {
                error(type.span, DiagId::SemaTypeMismatch,
                      "'dynamic' applies only to interface types");
                return types_.error_type();
              }
              return types_.dynamic_interface_type(base);
            }
          }
        }
      }
      {
        auto variant_candidates = preferred_generic_variants(name);
        if (qualified_unit.has_value()) {
          variant_candidates.erase(
              std::remove_if(variant_candidates.begin(), variant_candidates.end(),
                             [&](const GenericVariantDecl& candidate) {
                               return candidate.unit != *qualified_unit;
                             }),
              variant_candidates.end());
        }
        if (!variant_candidates.empty()) {
          const GenericVariantDecl& primary_variant = variant_candidates.front();
          const ast::VariantDecl* declaration = primary_variant.declaration;
          if (!can_see(primary_variant.unit,
                       effective_visibility(declaration->visibility))) {
            error(type.span, DiagId::SemaUnknownName,
                  "generic type '" + std::string(name) +
                      "' is not visible; add 'use " +
                      std::string(programs_[primary_variant.unit]->unit_name) + ";'");
            return types_.error_type();
          }
          return instantiate_generic_variant(
              select_generic_variant(variant_candidates, arguments(), type.span),
              arguments(), type.span);
        }
      }
      if (!qualified_unit.has_value() && name == "Option" && arguments().size() == 1) {
        return option_variant_type(arguments()[0], type.span);
      } else if (!qualified_unit.has_value() && name == "Result" && arguments().size() == 2) {
        return result_variant_type(arguments()[0], arguments()[1], type.span);
      } else if (aliases_.contains(std::string(name))) {
        const auto alias = find_alias(name, type.span);
        if (!alias.has_value()) return types_.error_type();
        if (qualified_unit.has_value() && alias->unit != *qualified_unit) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
          return types_.error_type();
        }
        const ast::TypeAliasDecl* declaration = alias->declaration;
        std::vector<TypeId> type_arguments;
        std::vector<std::int64_t> value_arguments;
        for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
          const bool is_value =
              i < declaration->value_params.size() && declaration->value_params[i];
          if (is_value) {
            std::int64_t value = 0;
            if (i < generic.value_args.size() && generic.value_args[i] != nullptr) {
              const auto constant = eval_manifest(*generic.value_args[i]);
              if (!constant.has_value() ||
                  constant->kind != ManifestConstant::Kind::Integer) {
                error(type.span, DiagId::SemaTypeMismatch,
                      "generic value argument must be an integer constant");
              } else {
                value = constant->integer;
              }
            } else {
              error(type.span, DiagId::SemaArgumentCount,
                    "type alias '" + std::string(name) +
                        "' expects a value argument for '" +
                        std::string(interner_.view(declaration->type_params[i])) + "'");
            }
            value_arguments.push_back(value);
          } else {
            if (i < generic.args.size() && generic.args[i] != nullptr) {
              type_arguments.push_back(lower_type(*generic.args[i]));
            } else {
              error(type.span, DiagId::SemaArgumentCount,
                    "type alias '" + std::string(name) + "' expects a type argument for '" +
                        std::string(interner_.view(declaration->type_params[i])) + "'");
              type_arguments.push_back(types_.error_type());
            }
          }
        }
        if (generic.args.size() != declaration->type_params.size() ||
            generic.value_args.size() != declaration->type_params.size()) {
          error(type.span, DiagId::SemaArgumentCount,
                "type alias '" + std::string(name) + "' expects " +
                    std::to_string(declaration->type_params.size()) +
                    " argument(s), got " +
                    std::to_string(std::max(generic.args.size(),
                                            generic.value_args.size())));
        }
        const TypeId base =
            expand_alias(*alias, type_arguments, value_arguments, type.span);
        if (!type.is_dynamic) return base;
        if (types_.is_error(base)) return base;
        if (!types_.is_interface(base)) {
          error(type.span, DiagId::SemaTypeMismatch,
                "'dynamic' applies only to interface types");
          return types_.error_type();
        }
        return types_.dynamic_interface_type(base);
      } else if (const auto interface_candidates =
                     preferred_generic_interfaces(name);
                 !interface_candidates.empty()) {
        const GenericInterfaceDecl& primary_interface = interface_candidates.front();
        if (qualified_unit.has_value() &&
            primary_interface.unit != *qualified_unit) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
          return types_.error_type();
        }
        {
          const ast::InterfaceDecl* declaration = primary_interface.declaration;
          if (!can_see(primary_interface.unit,
                       effective_visibility(declaration->visibility))) {
            error(type.span, DiagId::SemaUnknownName,
                  "generic type '" + std::string(name) +
                      "' is not visible; add 'use " +
                      std::string(programs_[primary_interface.unit]->unit_name) +
                      ";'");
            return types_.error_type();
          }
        }
        const ast::InterfaceDecl* primary_declaration = primary_interface.declaration;
        std::vector<TypeId> type_arguments;
        std::vector<std::int64_t> value_arguments;
        map_generic_arguments(primary_declaration->type_params,
                              primary_declaration->value_params, type_arguments,
                              value_arguments);
        const GenericInterfaceDecl& selected_interface =
            select_generic_interface(interface_candidates, type_arguments,
                                     value_arguments, type.span);
        const ast::InterfaceDecl* declaration = selected_interface.declaration;
        const TypeId base =
            instantiate_interface(declaration, selected_interface.unit,
                                  type_arguments, value_arguments, type.span,
                                  selected_interface.ordinal);
        if (!type.is_dynamic) return base;
        if (types_.is_error(base)) return base;
        if (!types_.is_interface(base)) {
          error(type.span, DiagId::SemaTypeMismatch,
                "'dynamic' applies only to interface types");
          return types_.error_type();
        }
        return types_.dynamic_interface_type(base);
      } else if (const auto class_candidates = preferred_generic_classes(name);
                 !class_candidates.empty()) {
        const GenericDecl& primary_generic = class_candidates.front();
        if (qualified_unit.has_value() && primary_generic.unit != *qualified_unit) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
          return types_.error_type();
        }
        {
          const ast::StructDecl* declaration = primary_generic.declaration;
          if (!can_see(primary_generic.unit,
                       effective_visibility(declaration->visibility))) {
            error(type.span, DiagId::SemaUnknownName,
                  "generic type '" + std::string(name) +
                      "' is not visible; add 'use " +
                      std::string(programs_[primary_generic.unit]->unit_name) + ";'");
            return types_.error_type();
          }
        }
        // Map arguments to the declared kinds (type vs `<N: isize>` value, S10.3.R10).
        const ast::StructDecl* primary_declaration = primary_generic.declaration;
        std::vector<TypeId> type_arguments;
        std::vector<std::int64_t> value_arguments;
        map_generic_arguments(primary_declaration->type_params,
                              primary_declaration->value_params, type_arguments,
                              value_arguments);
        const GenericDecl& selected_generic =
            select_generic_class(class_candidates, type_arguments, value_arguments,
                                 type.span);
        return instantiate_generic_class(selected_generic, type_arguments,
                                         value_arguments, type.span);
      } else if (!qualified_unit.has_value() && name == "Weak" && arguments().size() == 1) {
        // Built-in weak class reference (`Weak<C>`, also written as a `weak` field).
        // When `std.rc` is imported, its generic `Weak<T>` class above takes precedence
        // (13 S13.2.R04); without it the class weak-reference form remains available.
        if (!type_is_storable(arguments()[0])) {
          error(type.span, DiagId::SemaTypeMismatch,
                not_storable_type_argument_message(type_name(arguments()[0])));
          return types_.error_type();
        }
        if (!types_.is_class(arguments()[0])) {
          error(type.span, DiagId::SemaTypeMismatch,
                "Weak<T> requires a class type argument");
          return types_.error_type();
        }
        if (types_.is_shared_class(arguments()[0])) {
          error(type.span, DiagId::SemaUnsupported,
                "weak references to a shared class are not supported in 0.1");
          return types_.error_type();
        }
        return types_.weak_to(arguments()[0]);
      } else if (const auto union_candidates = preferred_generic_unions(name);
                 !union_candidates.empty()) {
        const GenericUnionDecl& primary_union = union_candidates.front();
        if (qualified_unit.has_value() && primary_union.unit != *qualified_unit) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
          return types_.error_type();
        }
        const ast::UnionDecl* primary_declaration = primary_union.declaration;
        if (!can_see(primary_union.unit,
                     effective_visibility(primary_declaration->visibility))) {
          error(type.span, DiagId::SemaUnknownName,
                "generic type '" + std::string(name) +
                    "' is not visible; add 'use " +
                    std::string(programs_[primary_union.unit]->unit_name) +
                    ";'");
          return types_.error_type();
        }
        std::vector<TypeId> type_arguments;
        std::vector<std::int64_t> value_arguments;
        map_generic_arguments(primary_declaration->type_params,
                              primary_declaration->value_params, type_arguments,
                              value_arguments);
        const GenericUnionDecl& selected_union =
            select_generic_union(union_candidates, type_arguments, value_arguments,
                                 type.span);
        return instantiate_generic_union(selected_union, type_arguments,
                                         value_arguments, type.span);
      } else {
        if (qualified_unit.has_value()) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
        } else {
          error(type.span, DiagId::SemaUnsupported,
                "only Option<T>, Result<T, E>, and generic structs or unions are "
                "implemented yet");
        }
        return types_.error_type();
      }
    }
    case ast::NodeKind::FunctionType: {
      const auto& function = static_cast<const ast::FunctionType&>(type);
      // Top-level const on value parameters/returns is not part of the function
      // signature (S11.4.R01.1/R01.4); class/interface handle views keep their qualifier.
      const auto signature_type = [&](TypeId lowered) {
        if (types_.is_const(lowered) && !types_.is_class(lowered) &&
            !types_.is_interface_value(lowered)) {
          return types_.unqualified(lowered);
        }
        return lowered;
      };
      std::vector<TypeId> params;
      std::vector<CallableParamMode> param_modes;
      for (std::size_t i = 0; i < function.params.size(); ++i) {
        const ast::TypeExpr* param = function.params[i];
        const ast::ParamMode mode =
            i < function.param_modes.size() ? function.param_modes[i] : ast::ParamMode::Value;
        TypeId lowered_param = param != nullptr ? lower_type(*param) : types_.error_type();
        if (types_.is_void(lowered_param)) {
          error(type.span, DiagId::SemaVoidValue,
                "function pointer parameter cannot be 'void'");
          lowered_param = types_.error_type();
        }
        if (mode == ast::ParamMode::Ref) {
          param_modes.push_back(CallableParamMode::Ref);
          params.push_back(lowered_param);
        } else if (mode == ast::ParamMode::ConstRef) {
          param_modes.push_back(CallableParamMode::ConstRef);
          params.push_back(lowered_param);
        } else {
          if (mode == ast::ParamMode::Move) {
            error(type.span, DiagId::SemaUnsupported,
                  "'move' parameters are not supported in function types");
          }
          param_modes.push_back(CallableParamMode::Value);
          params.push_back(signature_type(lowered_param));
        }
      }
      TypeId return_type = function.return_type != nullptr
                               ? lower_type(*function.return_type)
                               : types_.error_type();
      return_type = signature_type(return_type);
      if (types_.is_elements(types_.unqualified(return_type))) {
        error(type.span, DiagId::SemaTypeMismatch,
              "'Elements<T>' is a borrowed view and cannot be returned");
        return types_.error_type();
      }
      if (function.is_delegate) {
        return types_.delegate_type(params, return_type, function.is_unsafe,
                                    function.is_noexcept, param_modes);
      }
      return types_.function_pointer_type(params, return_type, function.is_unsafe,
                                          function.is_noexcept, param_modes);
    }
    case ast::NodeKind::PointerType: {
      const auto& pointer = static_cast<const ast::PointerType&>(type);
      const TypeId element = lower_type(*pointer.element);
      if (types_.is_error(element)) return element;
      return types_.pointer_to(element);
    }
    case ast::NodeKind::ArrayType: {
      const auto& array = static_cast<const ast::ArrayType&>(type);
      const TypeId element = lower_type(*array.element);
      if (types_.is_error(element)) return element;
      if (types_.is_void(element)) {
        error(type.span, DiagId::SemaVoidValue, "array element cannot have type 'void'");
        return types_.error_type();
      }
      if (types_.is_elements(element)) {
        error(type.span, DiagId::SemaTypeMismatch,
              "'Elements<T>' is a borrowed view and cannot be stored in an array");
        return types_.error_type();
      }
      if (array.length == nullptr) {
        // Over-aligned elements are supported: the allocation is aligned to the element
        // type and the element data offset is rounded up to that alignment (13 S13.3.R02.3).
        return types_.dynamic_array_of(element);
      }
      std::uint64_t length_value = 0;
      if (array.length->kind == ast::NodeKind::IntLiteral) {
        length_value = static_cast<const ast::IntLiteral&>(*array.length).value;
      } else {
        const auto constant =
            eval_manifest(static_cast<const ast::Expr&>(*array.length));
        if (!constant.has_value() ||
            constant->kind != ManifestConstant::Kind::Integer) {
          error(type.span, DiagId::SemaNotConstant,
                "array length must be an integer constant");
          return types_.error_type();
        }
        length_value = static_cast<std::uint64_t>(constant->integer);
      }
      if (length_value == 0 || length_value > 0xFFFFFFFFu) {
        error(type.span, DiagId::SemaLiteralRange,
              "array length must be a positive constant that fits in 32 bits");
        return types_.error_type();
      }
      const std::uint64_t element_bits = types_.info(element).bits;
      if (element_bits != 0 &&
          element_bits > std::numeric_limits<std::uint64_t>::max() / length_value) {
        error(type.span, DiagId::SemaLiteralRange,
              "array size exceeds the maximum representable type layout");
        return types_.error_type();
      }
      return types_.array_of(element, length_value);
    }
    default:
      error(type.span, DiagId::SemaUnsupported, "this kind of type is not implemented yet");
      return types_.error_type();
  }
}
}  // namespace muc
