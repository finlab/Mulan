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
  if (!types_.is_class(base)) {
    error(type.span, DiagId::SemaTypeMismatch, "'weak' requires a class type");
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
        // Qualified type `a.b.T` (S15.3.R03): the dotted prefix names a loaded unit.
        const std::size_t dot = name.rfind('.');
        const std::string unit_name(name.substr(0, dot));
        const std::string type_name(name.substr(dot + 1));
        const auto unit = unit_by_name_.find(unit_name);
        if (unit == unit_by_name_.end()) {
          error(type.span, DiagId::SemaUnknownName,
                "unknown unit '" + unit_name + "'");
          return types_.error_type();
        }
        if (programs_[unit->second]->unit_visibility == ast::Visibility::Private) {
          error(type.span, DiagId::SemaUnknownName,
                "private unit '" + unit_name + "' is not accessible");
          return types_.error_type();
        }
        if (!unit_imported(unit->second)) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + unit_name + "' is not imported; add 'use " + unit_name + ";'");
          return types_.error_type();
        }
        bool hidden_internal = false;
        const auto found = type_symbols_.find(interner_.intern(type_name));
        if (found != type_symbols_.end()) {
          for (const TypeSymbol& symbol : found->second) {
            if (symbol.unit != unit->second) continue;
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
            if (symbol.unit != unit->second) continue;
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
              "the 'Throwable' interface has been removed; use 'Error' or 'Exception'");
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
        qualified_unit_name = std::string(name.substr(0, dot));
        const std::string plain(name.substr(dot + 1));
        const auto unit = unit_by_name_.find(qualified_unit_name);
        if (unit == unit_by_name_.end()) {
          error(type.span, DiagId::SemaUnknownName,
                "unknown unit '" + qualified_unit_name + "'");
          return types_.error_type();
        }
        if (programs_[unit->second]->unit_visibility == ast::Visibility::Private) {
          error(type.span, DiagId::SemaUnknownName,
                "private unit '" + qualified_unit_name + "' is not accessible");
          return types_.error_type();
        }
        if (!unit_imported(unit->second)) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' is not imported; add 'use " +
                    qualified_unit_name + ";'");
          return types_.error_type();
        }
        qualified_unit = unit->second;
        name = interner_.view(interner_.intern(plain));
      }
      std::vector<TypeId> arguments;
      for (const ast::TypeExpr* argument : generic.args) {
        if (argument == nullptr) continue;  // a value-argument position (`Buf<3>`)
        TypeId lowered_arg = lower_type(*argument);
        if (types_.is_void(lowered_arg)) {
          error(type.span, DiagId::SemaVoidValue,
                "generic argument cannot be 'void'");
          lowered_arg = types_.error_type();
        }
        arguments.push_back(lowered_arg);
      }
      if (!qualified_unit.has_value() && name == "Elements") {
        if (generic.args.size() != 1 || generic.args[0] == nullptr) {
          error(type.span, DiagId::SemaArgumentCount,
                "'Elements<T>' requires exactly one type argument");
          return types_.error_type();
        }
        if (types_.is_error(arguments[0])) return types_.error_type();
        return types_.elements_type(arguments[0]);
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
      std::vector<VariantAlt> alternatives;
      std::string key;
      std::string display;
      if (!qualified_unit.has_value() &&
          generic_variant_decls_.contains(std::string(name))) {
        return instantiate_generic_variant(
            generic_variant_decls_.at(std::string(name)), arguments, type.span);
      }
      if (!qualified_unit.has_value() && name == "Option" && arguments.size() == 1) {
        if (types_.is_elements(arguments[0])) {
          error(type.span, DiagId::SemaTypeMismatch,
                "'Elements<T>' is a borrowed view and cannot be a variant payload");
          return types_.error_type();
        }
        alternatives.push_back({"Some", {arguments[0]}, {}});
        alternatives.push_back({"None", {}, {}});
        key = "Option<" + std::to_string(arguments[0].value()) + ">";
        display = "Option<" + type_name(arguments[0]) + ">";
      } else if (!qualified_unit.has_value() && name == "Result" && arguments.size() == 2) {
        if (types_.is_elements(arguments[0]) || types_.is_elements(arguments[1])) {
          error(type.span, DiagId::SemaTypeMismatch,
                "'Elements<T>' is a borrowed view and cannot be a variant payload");
          return types_.error_type();
        }
        alternatives.push_back({"Ok", {arguments[0]}, {}});
        alternatives.push_back({"Err", {arguments[1]}, {}});
        key = "Result<" + std::to_string(arguments[0].value()) + "," +
              std::to_string(arguments[1].value()) + ">";
        display = "Result<" + type_name(arguments[0]) + ", " +
                  type_name(arguments[1]) + ">";
      } else if (!qualified_unit.has_value() && name == "Weak" && arguments.size() == 1) {
        if (!types_.is_class(arguments[0])) {
          error(type.span, DiagId::SemaTypeMismatch,
                "Weak<T> requires a class type argument");
          return types_.error_type();
        }
        if (types_.is_shared_class(arguments[0])) {
          error(type.span, DiagId::SemaUnsupported,
                "weak references to a shared class are not supported in 0.1");
          return types_.error_type();
        }
        return types_.weak_to(arguments[0]);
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
      } else if (const auto generic_interface =
                     generic_interfaces_.find(std::string(name));
                 generic_interface != generic_interfaces_.end()) {
        if (qualified_unit.has_value() &&
            generic_interface->second.second != *qualified_unit) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
          return types_.error_type();
        }
        {
          const ast::InterfaceDecl* declaration = generic_interface->second.first;
          if (!can_see(generic_interface->second.second,
                       effective_visibility(declaration->visibility))) {
            error(type.span, DiagId::SemaUnknownName,
                  "generic type '" + std::string(name) +
                      "' is not visible; add 'use " +
                      std::string(programs_[generic_interface->second.second]->unit_name) +
                      ";'");
            return types_.error_type();
          }
        }
        const TypeId base = instantiate_interface(generic_interface->second.first,
                                                  generic_interface->second.second,
                                                  arguments, type.span);
        if (!type.is_dynamic) return base;
        if (types_.is_error(base)) return base;
        if (!types_.is_interface(base)) {
          error(type.span, DiagId::SemaTypeMismatch,
                "'dynamic' applies only to interface types");
          return types_.error_type();
        }
        return types_.dynamic_interface_type(base);
      } else if (const auto generic_decl = generic_decls_.find(std::string(name));
                 generic_decl != generic_decls_.end()) {
        if (qualified_unit.has_value() && generic_decl->second.unit != *qualified_unit) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
          return types_.error_type();
        }
        {
          const ast::StructDecl* declaration = generic_decl->second.declaration;
          if (!can_see(generic_decl->second.unit,
                       effective_visibility(declaration->visibility))) {
            error(type.span, DiagId::SemaUnknownName,
                  "generic type '" + std::string(name) +
                      "' is not visible; add 'use " +
                      std::string(programs_[generic_decl->second.unit]->unit_name) + ";'");
            return types_.error_type();
          }
        }
        // Map arguments to the declared kinds (type vs `<N: isize>` value, S10.3.R10).
        const ast::StructDecl* declaration = generic_decl->second.declaration;
        std::vector<TypeId> type_arguments;
        std::vector<std::int64_t> value_arguments;
        map_generic_arguments(declaration->type_params, declaration->value_params,
                              type_arguments, value_arguments);
        return instantiate_generic_class(generic_decl->second, type_arguments,
                                         value_arguments, type.span);
      } else if (const auto generic_union = generic_union_decls_.find(std::string(name));
                 generic_union != generic_union_decls_.end()) {
        if (qualified_unit.has_value() && generic_union->second.unit != *qualified_unit) {
          error(type.span, DiagId::SemaUnknownName,
                "unit '" + qualified_unit_name + "' has no generic type '" +
                    std::string(name) + "'");
          return types_.error_type();
        }
        const ast::UnionDecl* declaration = generic_union->second.declaration;
        if (!can_see(generic_union->second.unit,
                     effective_visibility(declaration->visibility))) {
          error(type.span, DiagId::SemaUnknownName,
                "generic type '" + std::string(name) +
                    "' is not visible; add 'use " +
                    std::string(programs_[generic_union->second.unit]->unit_name) +
                    ";'");
          return types_.error_type();
        }
        std::vector<TypeId> type_arguments;
        std::vector<std::int64_t> value_arguments;
        map_generic_arguments(declaration->type_params, declaration->value_params,
                              type_arguments, value_arguments);
        return instantiate_generic_union(generic_union->second, type_arguments,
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
      const TypeId instance =
          types_.variant_type(std::move(key), std::move(display), alternatives);
      if (name == "Option" || name == "Result") {
        declare_builtin_extension_methods(name, arguments, instance);
      }
      return instance;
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
      for (const ast::TypeExpr* param : function.params) {
        TypeId lowered_param = param != nullptr ? lower_type(*param) : types_.error_type();
        if (types_.is_void(lowered_param)) {
          error(type.span, DiagId::SemaVoidValue,
                "function pointer parameter cannot be 'void'");
          lowered_param = types_.error_type();
        }
        params.push_back(signature_type(lowered_param));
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
                                    function.is_noexcept);
      }
      return types_.function_pointer_type(params, return_type, function.is_unsafe,
                                          function.is_noexcept);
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
        // S13.3.R02.3: the element area follows the 24-byte array header, which is at most
        // 8-byte aligned, so an over-aligned element type would be misaligned on the heap.
        if (types_.info(element).align > 8) {
          error(type.span, DiagId::SemaUnsupported,
                "dynamic array element type '" + std::string(types_.name(element)) +
                    "' has alignment greater than 8");
          return types_.error_type();
        }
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
