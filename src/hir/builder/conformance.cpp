// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      interface signature tables and conformance checking
// not:       interface declaration and generic instantiation
// pass:      sema → hir
// concept:   interface conformance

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

const std::vector<HirBuilder::InterfaceSig>* HirBuilder::interface_signatures(
    TypeId interface_type) {
  const auto cached = interface_sigs_.find(interface_type.value());
  if (cached != interface_sigs_.end()) return &cached->second;
  if (interface_type == types_.error_interface_type() ||
      interface_type == types_.exception_interface_type()) {
    auto& empty = interface_sigs_[interface_type.value()];
    return &empty;
  }
  const auto found = interface_decls_.find(std::string(types_.name(interface_type)));
  if (found == interface_decls_.end()) return nullptr;
  if (!interface_sigs_in_progress_.insert(interface_type.value()).second) {
    // Cyclic inheritance is diagnosed by validate_interface_hierarchy; return an empty set
    // here so the recursive collection terminates instead of overflowing the stack.
    static const std::vector<InterfaceSig> cycle_placeholder;
    return &cycle_placeholder;
  }

  const std::uint32_t saved_unit = current_unit_;
  current_unit_ = found->second.second;
  std::vector<InterfaceSig> signatures;
  const auto same_signature = [&](const InterfaceSig& left, const InterfaceSig& right) {
    return same_interface_signature(left, right);
  };
  std::vector<TypeId> supers;
  collect_supers(interface_type, supers);
  for (TypeId super : supers) {
    if (super == interface_type) continue;
    if (const std::vector<InterfaceSig>* inherited = interface_signatures(super);
        inherited != nullptr) {
      for (const InterfaceSig& signature : *inherited) {
        if (std::none_of(signatures.begin(), signatures.end(),
                         [&](const InterfaceSig& existing) {
                           return same_signature(existing, signature);
                         })) {
          signatures.push_back(signature);
        }
      }
    }
  }
  const bool saved_allow_self = allow_self_in_types_;
  allow_self_in_types_ = true;
  for (const ast::InterfaceMethodDecl& method : found->second.first->methods) {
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
      signature.params.push_back(param.type != nullptr ? lower_type(*param.type)
                                                       : types_.error_type());
    }
    for (const ast::Param& param : method.params) {
      if (param.mode == ast::ParamMode::Move) {
        error(param.span, DiagId::SemaUnsupported,
              "move parameters are not supported on interface members yet");
      }
      signature.param_names.push_back(param.name);
      signature.param_modes.push_back(param_mode(param.mode));
    }
    signature.type_params = method.type_params;
    signature.type_constraints = method.type_constraints;
    signature.value_params = method.value_params;
    signature.is_const = method.is_const;
    signature.is_noexcept = method.is_noexcept;
    signature.is_static = method.is_static;
    signature.is_virtual = !method.is_static && (method.is_virtual || method.body == nullptr);
    signature.is_final = method.is_final;
    signature.is_unsafe = method.is_unsafe;
    signature.returns_ref = method.returns_ref;
    signature.returns_const_ref = method.returns_const_ref;
    if (!method.is_static && signature.is_const && signature.returns_ref &&
        !signature.returns_const_ref) {
      error(method.span, DiagId::SemaConstAssignment,
            "a const interface method must return a const ref, not a mutable ref");
    }
    signature.is_operator = method.is_operator;
    signature.operator_symbol = method.operator_symbol;
    signature.declaration = &method;
    if (method.is_static) {
      if (method.is_operator && method.body != nullptr) {
        error(method.span, DiagId::SemaUnsupported,
              "a static interface operator cannot have a default body");
      }
      if (method.is_const) {
        error(method.span, DiagId::SemaUnsupported,
              "a static interface member cannot be const");
      }
      if (method.is_operator) {
        if (method.params.size() != 2) {
          error(method.span, DiagId::SemaArgumentCount,
                "a static interface binary operator must take exactly two parameters");
        }
        bool has_self = false;
        for (TypeId param : signature.params) {
          has_self = has_self || type_mentions_self(param);
        }
        if (!has_self) {
          error(method.span, DiagId::SemaTypeMismatch,
                "a static interface operator must take at least one Self operand");
        }
        for (const ast::Param& param : method.params) {
          if (param.mode == ast::ParamMode::Ref ||
              param.mode == ast::ParamMode::Move) {
            error(param.span, DiagId::SemaUnsupported,
                  "operator parameters must be by value or const ref");
          }
        }
        const std::string_view symbol = interner_.view(signature.operator_symbol);
        const bool comparison = symbol == "==" || symbol == "!=" || symbol == "<" ||
                                symbol == "<=" || symbol == ">" || symbol == ">=";
        if (comparison && !types_.is_error(signature.return_type) &&
            !types_.is_bool(signature.return_type)) {
          error(method.span, DiagId::SemaTypeMismatch,
                "a comparison operator must return bool");
        }
        if (!comparison && !types_.is_error(signature.return_type) &&
            types_.is_void(signature.return_type)) {
          error(method.span, DiagId::SemaTypeMismatch,
                "a binary operator must return a value");
        }
      }
    }
    for (const InterfaceSig& existing : signatures) {
      if (existing.name == signature.name && existing.is_static != signature.is_static) {
        error(method.span, DiagId::SemaDuplicateName,
              "interface member '" + std::string(interner_.view(signature.name)) +
                  "' cannot be both static and instance");
        break;
      }
      // Static members resolve defaults by name (S09.3.R02.10); only instance members
      // overload in 0.1 (S09.3.R02.11).
      if (existing.name == signature.name && signature.is_static &&
          !same_signature(existing, signature)) {
        error(method.span, DiagId::SemaUnsupported,
              "static interface member '" + std::string(interner_.view(signature.name)) +
                  "' cannot be overloaded");
        break;
      }
    }
    const auto existing = std::find_if(
        signatures.begin(), signatures.end(),
        [&](const InterfaceSig& candidate) {
          return same_signature(candidate, signature) &&
                 same_interface_constraints(candidate, signature);
        });
    if (existing != signatures.end()) {
      const bool declared_here =
          existing->declaration != nullptr &&
          std::any_of(found->second.first->methods.begin(),
                      found->second.first->methods.end(),
                      [&](const ast::InterfaceMethodDecl& own) {
                        return &own == existing->declaration;
                      });
      if (declared_here) {
        error(method.span, DiagId::SemaDuplicateName,
              "duplicate interface method '" +
                  std::string(interner_.view(method.name)) + "'");
      } else {
        // Same-signature redeclaration of an inherited member (`override` or a child
        // static default) replaces the inherited entry.
        *existing = std::move(signature);
      }
    } else {
      // Return type, ref qualifiers, and `const` are not part of the overload signature;
      // declarations that differ only there are duplicate declarations (S06.3.R01).
      for (const InterfaceSig& other : signatures) {
        if (other.name != signature.name ||
            other.is_static != signature.is_static ||
            other.is_operator != signature.is_operator) {
          continue;
        }
        if (other.params == signature.params &&
            other.param_modes == signature.param_modes &&
            same_interface_constraints(other, signature)) {
          error(method.span, DiagId::SemaDuplicateName,
                "interface method '" + std::string(interner_.view(method.name)) +
                    "' cannot be overloaded by return type, ref, or const");
          break;
        }
      }
      signatures.push_back(std::move(signature));
    }
    type_bindings_ = saved_method_bindings;
    value_bindings_ = saved_method_values;
  }
  allow_self_in_types_ = saved_allow_self;
  current_unit_ = saved_unit;
  interface_sigs_in_progress_.erase(interface_type.value());
  auto& entry = interface_sigs_[interface_type.value()];
  entry = std::move(signatures);
  return &entry;
}

const std::vector<HirBuilder::InterfaceSig>* HirBuilder::dispatchable_signatures(
    TypeId interface_type) {
  if (const auto cached = dispatchable_sigs_.find(interface_type.value());
      cached != dispatchable_sigs_.end()) {
    return &cached->second;
  }
  const std::vector<InterfaceSig>* all = interface_signatures(interface_type);
  if (all == nullptr) return nullptr;
  const auto mentions_self = [&](const auto& self, TypeId type,
                                 int depth) -> bool {
    if (!types_.valid(type) || depth > 8) return false;
    if (type == types_.self_type()) return true;
    switch (types_.kind(type)) {
      case TypeKind::Pointer:
      case TypeKind::Array: return self(self, types_.info(type).element, depth + 1);
      case TypeKind::Variant:
        for (const VariantAlt& alt : types_.info(type).alternatives) {
          for (TypeId payload : alt.payload) {
            if (self(self, payload, depth + 1)) return true;
          }
        }
        return false;
      case TypeKind::FunctionPointer:
      case TypeKind::Delegate:
        if (self(self, types_.info(type).element, depth + 1)) return true;
        for (const StructField& field : types_.info(type).fields) {
          if (self(self, field.type, depth + 1)) return true;
        }
        return false;
      case TypeKind::Struct:
      case TypeKind::Union:
      case TypeKind::Class:
        for (const StructField& field : types_.info(type).fields) {
          if (self(self, field.type, depth + 1)) return true;
        }
        return false;
      default: return false;
    }
  };
  std::vector<InterfaceSig> filtered;
  for (const InterfaceSig& signature : *all) {
    if (signature.is_static) continue;
    bool mentions = mentions_self(mentions_self, signature.return_type, 0);
    for (TypeId param : signature.params) {
      mentions = mentions || mentions_self(mentions_self, param, 0);
    }
    if (!mentions) filtered.push_back(signature);
  }
  auto& entry = dispatchable_sigs_[interface_type.value()];
  entry = std::move(filtered);
  return &entry;
}

bool HirBuilder::same_interface_constraints(const InterfaceSig& left,
                                            const InterfaceSig& right) const {
  if (left.declaration == nullptr || right.declaration == nullptr) {
    return left.declaration == right.declaration;
  }
  return same_constraint_list(left.declaration->type_constraints,
                              right.declaration->type_constraints) &&
         same_outer_constraint_list(left.declaration->outer_constraints,
                                    right.declaration->outer_constraints);
}

bool HirBuilder::same_interface_signature(const InterfaceSig& left,
                                          const InterfaceSig& right) const {
  if (left.name != right.name || left.is_static != right.is_static ||
      left.is_operator != right.is_operator || left.is_unsafe != right.is_unsafe) {
    return false;
  }
  if (left.is_operator) {
    return left.params == right.params && left.return_type == right.return_type &&
           left.is_const == right.is_const &&
           left.is_noexcept == right.is_noexcept;
  }
  return left.params == right.params && left.param_modes == right.param_modes &&
         left.return_type == right.return_type && left.is_const == right.is_const &&
         left.is_noexcept == right.is_noexcept &&
         left.returns_ref == right.returns_ref &&
         left.returns_const_ref == right.returns_const_ref;
}

std::optional<FuncId> HirBuilder::find_interface_implementation(
    TypeId concrete, const InterfaceSig& signature) {
  if (signature.is_static) return std::nullopt;
  const TypeId base_concrete = types_.unqualified(concrete);
  const auto required_type = [&](TypeId type) {
    return substitute_self_type(type, base_concrete);
  };
  // A member `operator[]` has an implicit receiver; the contract may spell it as an
  // explicit leading `Self` parameter (S09.5).
  const bool implicit_receiver =
      signature.is_operator && interner_.view(signature.operator_symbol) == "[]" &&
      !signature.params.empty() &&
      signature.params[0] == types_.self_type();
  const std::size_t receiver_offset = implicit_receiver ? 1 : 0;
  if (signature.params.size() < receiver_offset) return std::nullopt;
  const std::size_t argument_count = signature.params.size() - receiver_offset;
  const auto matches = [&](FuncId id) {
    const hir::HirFunction& function = unit_.function(id);
    if (function.params.size() != argument_count + 1) return false;
    if (function.is_unsafe != signature.is_unsafe) return false;
    if (function.is_const_method != signature.is_const) return false;
    if (function.is_noexcept != signature.is_noexcept) return false;
    if (function.returns_ref != signature.returns_ref ||
        function.returns_const_ref != signature.returns_const_ref) {
      return false;
    }
    TypeId expected_return = required_type(signature.return_type);
    if (signature.returns_ref) expected_return = types_.pointer_to(expected_return);
    if (types_.unqualified(function.return_type) !=
        types_.unqualified(expected_return)) {
      return false;
    }
    for (std::size_t i = 0; i < argument_count; ++i) {
      const hir::HirLocal& parameter = function.locals[function.params[i + 1].value()];
      const TypeId referent = parameter.is_ref && types_.is_pointer(parameter.type)
                                  ? types_.info(parameter.type).element
                                  : parameter.type;
      if (types_.unqualified(referent) !=
          types_.unqualified(required_type(signature.params[i + receiver_offset]))) {
        return false;
      }
      if (!signature.is_operator &&
          parameter.mode != signature.param_modes[i + receiver_offset]) {
        return false;
      }
    }
    return true;
  };
  if (signature.is_operator) {
    const auto found = operator_ids_.find(
        method_key(base_concrete, signature.operator_symbol));
    if (found != operator_ids_.end()) {
      for (FuncId candidate : found->second) {
        if (matches(candidate)) return candidate;
      }
    }
    return std::nullopt;
  }
  // Extension methods are not members and cannot satisfy an interface (S12.4.R04).
  const std::uint64_t key = method_key(base_concrete, signature.name);
  if (is_extension_method(key)) return std::nullopt;
  std::vector<FuncId> matched;
  if (const auto primary = method_ids_.find(key);
      primary != method_ids_.end() && matches(primary->second)) {
    matched.push_back(primary->second);
  }
  if (const auto extras = extra_extension_methods_.find(key);
      extras != extra_extension_methods_.end()) {
    for (const ExtensionMethodInstance& candidate : extras->second) {
      if (matches(candidate.id)) matched.push_back(candidate.id);
    }
  }
  if (matched.empty()) return std::nullopt;
  // Same-signature where-overloaded defaults form an ordered group: for this concrete type
  // exactly one member's constraints hold (and only that one has a body built), so prefer it
  // over the declaration-order first match.
  for (FuncId candidate : matched) {
    if (method_constraints_hold(candidate)) return candidate;
  }
  return matched.front();
}

void HirBuilder::check_conformance() {
  struct ConformanceItem {
    bool is_evidence = false;
    std::size_t evidence_index = 0;
    const ast::TypeExpr* expr = nullptr;
    TypeId interface_type = {};
    Span span;
  };
  struct SeenConformance {
    bool is_evidence = false;
    std::size_t evidence_index = 0;
  };
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::StructDecl* declaration : programs_[unit]->structs) {
      if (!declaration->type_params.empty()) continue;  // conformance is per instance
      std::unordered_set<std::uint32_t> seen;
      std::unordered_map<std::uint32_t, SeenConformance> seen_sources;
      std::vector<TypeId> own_conformed;
      TypeId owner_type = types_.error_type();
      if (const auto symbols = type_symbols_.find(declaration->name);
          symbols != type_symbols_.end()) {
        for (const TypeSymbol& symbol : symbols->second) {
          if (symbol.unit == current_unit_) owner_type = symbol.type;
        }
      }
      std::vector<ConformanceItem> items;
      for (const ast::TypeExpr* interface_expr : declaration->interfaces) {
        if (interface_expr == nullptr) continue;
        ConformanceItem item;
        item.expr = interface_expr;
        item.span = interface_expr->span;
        items.push_back(item);
      }
      for (std::size_t index = 0; index < extension_evidence_.size(); ++index) {
        const ExtensionEvidence& evidence = extension_evidence_[index];
        if (!evidence.valid || evidence.skip_merge || evidence.validated) continue;
        if (evidence.target != owner_type) continue;
        ConformanceItem item;
        item.is_evidence = true;
        item.evidence_index = index;
        item.interface_type = evidence.interface_type;
        item.span = evidence.span;
        items.push_back(item);
      }
      if (items.empty()) continue;
      for (const ConformanceItem& item : items) {
        TypeId interface_type = item.interface_type;
        if (!item.is_evidence) {
          interface_type = lower_type(*item.expr);
          if (types_.is_error(interface_type)) continue;
          if (!types_.is_interface(interface_type)) {
            if (declaration->is_class) {
              if (types_.is_class(interface_type)) {
                error(item.span, DiagId::ClassInherit,
                      "class inheritance is not supported; classes only implement interfaces");
              } else {
                error(item.span, DiagId::ClassBase,
                      "a class declaration cannot name a base class; ':' accepts interfaces only");
              }
            } else {
              error(item.span, DiagId::SemaTypeMismatch,
                    "'" + type_name(interface_type) + "' is not an interface");
            }
            continue;
          }
        }
        if (!item.is_evidence) {
          if (!seen.insert(interface_type.value()).second) {
            error(item.span, DiagId::SemaDuplicateName,
                  "duplicate conformance to '" + type_name(interface_type) + "'");
            continue;
          }
          seen_sources[interface_type.value()] =
              SeenConformance{false, 0};
          own_conformed.push_back(interface_type);
          std::vector<TypeId> inherited;
          collect_supers(interface_type, inherited);
          for (TypeId super : inherited) {
            if (std::find(own_conformed.begin(), own_conformed.end(), super) ==
                own_conformed.end()) {
              own_conformed.push_back(super);
            }
          }
        } else {
          ExtensionEvidence& evidence =
              extension_evidence_[item.evidence_index];
          if (std::find(own_conformed.begin(), own_conformed.end(), interface_type) !=
              own_conformed.end()) {
            error(item.span, DiagId::SemaDuplicateName,
                  "duplicate conformance to '" + type_name(interface_type) + "'");
            evidence.valid = false;
            continue;
          }
          if (const auto prior = seen.find(interface_type.value());
              prior != seen.end()) {
            const SeenConformance& source = seen_sources[interface_type.value()];
            if (!source.is_evidence) {
              error(item.span, DiagId::SemaDuplicateName,
                    "duplicate conformance to '" + type_name(interface_type) + "'");
              evidence.valid = false;
            } else {
              ExtensionEvidence& earlier =
                  extension_evidence_[source.evidence_index];
              if (earlier.unit == evidence.unit) {
                error(item.span, DiagId::SemaDuplicateName,
                      "duplicate extension evidence for conformance to '" +
                          type_name(interface_type) + "'");
                evidence.valid = false;
              } else if (evidence_visibility_overlaps(earlier, evidence)) {
                error(item.span, DiagId::SemaAmbiguous,
                      "ambiguous extension evidence for conformance to '" +
                          type_name(interface_type) + "'");
                evidence.valid = false;
              } else {
                evidence.skip_merge = true;
              }
            }
            continue;
          }
          seen.insert(interface_type.value());
          seen_sources[interface_type.value()] =
              SeenConformance{true, item.evidence_index};
          evidence.validated = true;
        }
        const bool builtin_root = interface_type == types_.error_interface_type() ||
                                  interface_type == types_.exception_interface_type();
        if (builtin_root) continue;
        const ast::InterfaceDecl* interface_decl = nullptr;
        std::pair<const ast::InterfaceDecl*, std::uint32_t> found_decl;
        bool has_decl = false;
        if (const auto found =
                interface_decls_.find(std::string(types_.name(interface_type)));
            found != interface_decls_.end()) {
          found_decl = found->second;
          has_decl = true;
        } else if (const auto found =
                       interface_instance_decls_.find(interface_type.value());
                   found != interface_instance_decls_.end()) {
          found_decl = found->second;
          has_decl = true;
        }
        if (has_decl) {
          interface_decl = found_decl.first;
          if (!item.is_evidence &&
              !can_see(found_decl.second,
                       effective_visibility(interface_decl->visibility))) {
            error(item.span, DiagId::SemaPrivateAccess,
                  "interface '" + type_name(interface_type) + "' is not visible here");
            interface_decl = nullptr;
          }
        }
        if (interface_decl == nullptr) {
          error(item.span, DiagId::SemaUnknownName,
                "missing interface declaration for '" +
                    type_name(interface_type) + "'");
          if (item.is_evidence) {
            extension_evidence_[item.evidence_index].valid = false;
          }
          continue;
        }
        const std::vector<InterfaceSig>* required_sigs =
            interface_signatures(interface_type);
        if (required_sigs == nullptr) continue;
        const Span owner_span = item.is_evidence ? item.span : declaration->span;
        for (const InterfaceSig& required : *required_sigs) {
          const auto matches_type = [&](TypeId required_type, TypeId actual) {
            return substitute_self_type(required_type, owner_type) == actual;
          };
          const auto type_param_index =
              [](const std::vector<InternedString>& params,
                 const ast::TypeExpr* type) -> std::optional<std::size_t> {
            if (type == nullptr || type->kind != ast::NodeKind::NamedType) {
              return std::nullopt;
            }
            const auto& named = static_cast<const ast::NamedType&>(*type);
            for (std::size_t i = 0; i < params.size(); ++i) {
              if (params[i] == named.name) return i;
            }
            return std::nullopt;
          };
          const auto ast_type_matches = [&](const auto& self,
                                            const ast::TypeExpr* required_type,
                                            const std::vector<InternedString>& required_params,
                                            const ast::TypeExpr* actual_type,
                                            const std::vector<InternedString>& actual_params)
              -> bool {
            if (required_type == nullptr || actual_type == nullptr) {
              return required_type == actual_type;
            }
            if (const auto required_index =
                    type_param_index(required_params, required_type);
                required_index.has_value()) {
              const auto actual_index = type_param_index(actual_params, actual_type);
              return actual_index.has_value() && *actual_index == *required_index;
            }
            if (required_type->kind == ast::NodeKind::NamedType) {
              if (actual_type->kind != ast::NodeKind::NamedType) return false;
              const auto& required_named =
                  static_cast<const ast::NamedType&>(*required_type);
              const auto& actual_named = static_cast<const ast::NamedType&>(*actual_type);
              const std::string_view required_name = interner_.view(required_named.name);
              const std::string_view actual_name = interner_.view(actual_named.name);
              if (required_name == "Self") return actual_name == types_.name(owner_type);
              return required_name == actual_name;
            }
            if (required_type->kind == ast::NodeKind::GenericType) {
              if (actual_type->kind != ast::NodeKind::GenericType) return false;
              const auto& required_generic =
                  static_cast<const ast::GenericType&>(*required_type);
              const auto& actual_generic =
                  static_cast<const ast::GenericType&>(*actual_type);
              if (required_generic.name != actual_generic.name ||
                  required_generic.args.size() != actual_generic.args.size()) {
                return false;
              }
              for (std::size_t i = 0; i < required_generic.args.size(); ++i) {
                if (!self(self, required_generic.args[i], required_params,
                          actual_generic.args[i], actual_params)) {
                  return false;
                }
              }
              return true;
            }
            if (required_type->kind == ast::NodeKind::PointerType) {
              if (actual_type->kind != ast::NodeKind::PointerType) return false;
              return self(self,
                          static_cast<const ast::PointerType&>(*required_type).element,
                          required_params,
                          static_cast<const ast::PointerType&>(*actual_type).element,
                          actual_params);
            }
            if (required_type->kind == ast::NodeKind::ArrayType) {
              if (actual_type->kind != ast::NodeKind::ArrayType) return false;
              const auto& required_array =
                  static_cast<const ast::ArrayType&>(*required_type);
              const auto& actual_array = static_cast<const ast::ArrayType&>(*actual_type);
              return required_array.rank == actual_array.rank &&
                     self(self, required_array.element, required_params,
                          actual_array.element, actual_params);
            }
            if (required_type->kind == ast::NodeKind::FunctionType) {
              if (actual_type->kind != ast::NodeKind::FunctionType) return false;
              const auto& required_function =
                  static_cast<const ast::FunctionType&>(*required_type);
              const auto& actual_function =
                  static_cast<const ast::FunctionType&>(*actual_type);
              if (required_function.params.size() != actual_function.params.size()) {
                return false;
              }
              for (std::size_t i = 0; i < required_function.params.size(); ++i) {
                if (!self(self, required_function.params[i], required_params,
                          actual_function.params[i], actual_params)) {
                  return false;
                }
              }
              return self(self, required_function.return_type, required_params,
                          actual_function.return_type, actual_params);
            }
            return false;
          };
          if (required.is_static) {
            std::string required_signature =
                std::string(interner_.view(required.name)) + "(";
            for (std::size_t i = 0; i < required.params.size(); ++i) {
              if (i != 0) required_signature += ", ";
              required_signature += type_name(required.params[i]);
            }
            required_signature += ")";
            if (!types_.is_void(required.return_type)) {
              required_signature += " -> " + type_name(required.return_type);
            }
            const ast::FuncDecl* candidate = nullptr;
            bool matched = false;
            for (const ast::FuncDecl* method : declaration->methods) {
              if (!method->is_static_method || method->is_constructor ||
                  method->is_destructor || method->is_move_method ||
                  method->is_unsafe != required.is_unsafe) {
                continue;
              }
              if (required.is_operator) {
                if (!method->is_operator ||
                    method->operator_symbol != required.operator_symbol) {
                  continue;
                }
              } else if (method->is_operator || method->name != required.name) {
                continue;
              }
              const bool generic_signature =
                  !required.type_params.empty() || !method->type_params.empty();
              if (generic_signature) {
                if (required.declaration == nullptr ||
                    required.type_params.size() != method->type_params.size() ||
                    required.value_params.size() != method->value_params.size() ||
                    required.declaration->params.size() != method->params.size()) {
                  continue;
                }
                bool same = ast_type_matches(
                    ast_type_matches, required.declaration->return_type,
                    required.type_params, method->return_type, method->type_params);
                same = same && method->returns_ref == required.returns_ref &&
                       method->returns_const_ref == required.returns_const_ref;
                for (std::size_t i = 0; same && i < method->params.size(); ++i) {
                  same = ast_type_matches(
                      ast_type_matches, required.declaration->params[i].type,
                      required.type_params, method->params[i].type,
                      method->type_params);
                  if (same && !required.is_operator) {
                    same = param_mode(method->params[i].mode) ==
                           required.param_modes[i];
                  }
                }
                if (same) {
                  if (method->is_private) {
                    error(method->span, DiagId::IfaceImplVisibility,
                          "static interface member '" +
                              std::string(interner_.view(required.name)) +
                              "' must be public");
                  }
                  candidate = method;
                  matched = true;
                  break;
                }
                continue;
              }
              if (candidate == nullptr) candidate = method;
              const TypeId actual_return =
                  method->return_type != nullptr ? lower_type(*method->return_type)
                                                 : types_.void_type();
              bool same = matches_type(required.return_type, actual_return) &&
                          method->returns_ref == required.returns_ref &&
                          method->returns_const_ref == required.returns_const_ref &&
                          method->params.size() == required.params.size() &&
                          method->params.size() == required.param_modes.size();
              for (std::size_t i = 0; same && i < required.params.size(); ++i) {
                const TypeId actual =
                    method->params[i].type != nullptr
                        ? lower_type(*method->params[i].type)
                        : types_.error_type();
                same = matches_type(required.params[i], actual);
                if (same && !required.is_operator) {
                  same = param_mode(method->params[i].mode) == required.param_modes[i];
                }
              }
              if (same) {
                if (method->is_private) {
                  error(method->span, DiagId::IfaceImplVisibility,
                        "static interface member '" +
                            std::string(interner_.view(required.name)) +
                            "' must be public");
                }
                candidate = method;
                matched = true;
                break;
              }
            }
            if (!matched) {
              const bool static_default =
                  required.declaration != nullptr &&
                  required.declaration->body != nullptr;
              if (static_default) {
                // The interface default is synthesized after conformance validation
                // (declaration-site and extend evidence alike).
              } else if (candidate != nullptr) {
                error(candidate->span, DiagId::SemaTypeMismatch,
                      "missing static interface member overload '" +
                          required_signature + "'");
              } else {
                error(owner_span, DiagId::SemaTypeMismatch,
                      "type '" + std::string(interner_.view(declaration->name)) +
                          "' does not implement static interface member '" +
                          required_signature + "'");
              }
            }
            continue;
          }
          const ast::FuncDecl* implementation = nullptr;
          // Same-name member with a different signature; used for a better diagnostic when
          // no overload matches the interface signature.
          const ast::FuncDecl* named_candidate = nullptr;
          for (const ast::FuncDecl* method : declaration->methods) {
            if (method->is_constructor || method->is_destructor ||
                method->is_move_method || method->is_unsafe != required.is_unsafe ||
                method->name != required.name) {
              continue;
            }
            if (!required.is_operator) {
              if (named_candidate == nullptr) named_candidate = method;
              const TypeId actual_return =
                  method->return_type != nullptr ? lower_type(*method->return_type)
                                                 : types_.void_type();
              bool same = matches_type(required.return_type, actual_return) &&
                          method->is_const_method == required.is_const &&
                          method->is_noexcept == required.is_noexcept &&
                          method->returns_ref == required.returns_ref &&
                          method->returns_const_ref == required.returns_const_ref &&
                          method->params.size() == required.params.size();
              for (std::size_t i = 0; same && i < required.params.size(); ++i) {
                const TypeId actual =
                    method->params[i].type != nullptr
                        ? lower_type(*method->params[i].type)
                        : types_.error_type();
                same = matches_type(required.params[i], actual) &&
                       param_mode(method->params[i].mode) == required.param_modes[i];
              }
              if (same) {
                implementation = method;
                break;
              }
              continue;
            }
            const TypeId actual_return =
                method->return_type != nullptr ? lower_type(*method->return_type)
                                               : types_.void_type();
            // A member `operator[]` has an implicit receiver; the contract may spell it as an
            // explicit leading `Self` parameter (S09.5).
            const bool implicit_receiver =
                required.is_operator && interner_.view(required.operator_symbol) == "[]" &&
                !required.params.empty() &&
                required.params[0] == types_.self_type();
            const std::size_t receiver_offset = implicit_receiver ? 1 : 0;
            bool operator_matches =
                matches_type(required.return_type, actual_return) &&
                method->is_const_method == required.is_const &&
                method->is_noexcept == required.is_noexcept &&
                method->params.size() + receiver_offset == required.params.size();
            for (std::size_t i = receiver_offset; operator_matches && i < required.params.size();
                 ++i) {
              const TypeId actual =
                  method->params[i - receiver_offset].type != nullptr
                      ? lower_type(*method->params[i - receiver_offset].type)
                      : types_.error_type();
              operator_matches = matches_type(required.params[i], actual);
            }
            if (operator_matches) {
              implementation = method;
              break;
            }
          }
          if (implementation == nullptr) {
            const bool has_default = required.declaration != nullptr &&
                                     required.declaration->body != nullptr;
            const std::uint64_t key =
                required.is_operator ? method_key(owner_type, required.operator_symbol)
                                     : method_key(owner_type, required.name);
            std::optional<FuncId> existing_default;
            bool already_synthesized = false;
            if (required.is_operator) {
              for (FuncId existing : operator_ids_[key]) {
                const hir::HirFunction& function = unit_.function(existing);
                if (function.params.size() != required.params.size() + 1) continue;
                bool same = function.is_const_method == required.is_const &&
                            function.is_noexcept == required.is_noexcept;
                for (std::size_t i = 0; same && i < required.params.size(); ++i) {
                  const TypeId required_type =
                      substitute_self_type(required.params[i], owner_type);
                  same = function.locals[function.params[i + 1].value()].type ==
                         required_type;
                }
                if (same) {
                  already_synthesized = true;
                  existing_default = existing;
                  break;
                }
              }
            } else {
              existing_default = find_interface_implementation(owner_type, required);
              already_synthesized = existing_default.has_value();
            }
            if (has_default) {
              if (types_.is_error(owner_type)) continue;
              if (already_synthesized && existing_default.has_value()) {
                const auto source =
                    default_method_sources_.find(existing_default->value());
                if (source != default_method_sources_.end() &&
                    source->second.interface_type == interface_type &&
                    source->second.declaration != required.declaration) {
                  // Another `where` overload of the same interface default: synthesize it.
                  already_synthesized = false;
                }
              }
              if (already_synthesized) {
                // A synthesized default from an unrelated interface with the same
                // signature is an explicit ambiguity (same rule as static defaults).
                if (existing_default.has_value()) {
                  const auto source =
                      default_method_sources_.find(existing_default->value());
                  if (source != default_method_sources_.end() &&
                      source->second.interface_type != interface_type &&
                      source->second.declaration != required.declaration) {
                    std::vector<TypeId> existing_supers;
                    collect_supers(source->second.interface_type, existing_supers);
                    std::vector<TypeId> current_supers;
                    collect_supers(interface_type, current_supers);
                    const bool related =
                        std::find(existing_supers.begin(), existing_supers.end(),
                                  interface_type) != existing_supers.end() ||
                        std::find(current_supers.begin(), current_supers.end(),
                                  source->second.interface_type) != current_supers.end();
                    if (!related) {
                      error(required.declaration != nullptr
                                ? required.declaration->span
                                : Span{},
                            DiagId::SemaAmbiguous,
                            "ambiguous interface default '" +
                                std::string(interner_.view(required.name)) + "' for '" +
                                std::string(interner_.view(declaration->name)) +
                                "' from '" + type_name(interface_type) + "' and '" +
                                type_name(source->second.interface_type) +
                                "'; provide a matching method");
                    }
                  }
                }
                // A shared ancestor's default was already materialized through another path.
                continue;
              }
              {
                hir::HirFunction synthesized;
                if (required.is_operator) {
                  const std::uint32_t ordinal = operator_counts_[key]++;
                  synthesized.name = interner_.intern(
                      std::string(interner_.view(declaration->name)) + ".__op_" +
                      operator_tag(interner_.view(required.operator_symbol)) + "_" +
                      std::to_string(ordinal));
                } else {
                  const std::uint32_t ordinal = method_default_counts_[key]++;
                  synthesized.name = interner_.intern(
                      std::string(interner_.view(declaration->name)) + "." +
                      std::string(interner_.view(required.name)) + ".__default_" +
                      std::to_string(ordinal));
                }
                synthesized.return_type =
                    substitute_self_type(required.return_type, owner_type);
                synthesized.is_const_method = required.is_const;
                synthesized.is_noexcept = required.is_noexcept;
                synthesized.is_unsafe = required.is_unsafe;
                synthesized.returns_ref = required.returns_ref;
                synthesized.returns_const_ref = required.returns_const_ref;
                synthesized.is_operator = required.is_operator;
                synthesized.operator_symbol = required.operator_symbol;
                const LocalId this_local{0};
                const TypeId this_base = required.is_const
                                             ? types_.const_type(owner_type)
                                             : owner_type;
                const TypeId this_type = types_.is_class(owner_type)
                                             ? this_base
                                             : types_.pointer_to(this_base);
                synthesized.locals.push_back({interner_.intern("this"), this_type,
                                              true, false, required.declaration->span,
                                              false});
                synthesized.params.push_back(this_local);
                for (std::size_t i = 0; i < required.params.size(); ++i) {
                  InternedString param_name =
                      i < required.param_names.size() ? required.param_names[i]
                                                      : InternedString{};
                  if (!param_name.valid()) {
                    param_name = interner_.intern("$p" + std::to_string(i));
                  }
                  const LocalId local{
                      static_cast<std::uint32_t>(synthesized.locals.size())};
                  const TypeId param_type =
                      substitute_self_type(required.params[i], owner_type);
                  const hir::ParamMode mode =
                      i < required.param_modes.size() ? required.param_modes[i]
                                                      : hir::ParamMode::Value;
                  const bool by_ref = mode == hir::ParamMode::Ref ||
                                      mode == hir::ParamMode::ConstRef;
                  synthesized.locals.push_back(
                      {param_name, by_ref ? types_.pointer_to(param_type) : param_type,
                       true, mode == hir::ParamMode::ConstRef,
                       required.declaration->span, by_ref, mode});
                  synthesized.params.push_back(local);
                }
                const FuncId id =
                    unit_.add_function(std::move(apply_returns_ref(synthesized)));
                if (required.is_operator) {
                  operator_ids_[key].push_back(id);
                  operator_types_.insert(owner_type.value());
                } else if (method_ids_.contains(key)) {
                  extra_extension_methods_[key].push_back({id, current_unit_});
                } else {
                  method_ids_.emplace(key, id);
                  method_private_.emplace(key, false);
                }
                SynthesizedDefaultSource source_provenance{interface_type,
                                                           required.declaration};
                if (item.is_evidence) {
                  const ExtensionEvidence& evidence =
                      extension_evidence_[item.evidence_index];
                  source_provenance.unit = evidence.unit;
                  source_provenance.visibility = evidence.visibility;
                }
                default_method_sources_[id.value()] = source_provenance;
                std::vector<std::pair<InternedString, TypeId>> default_bindings;
                if (const auto found =
                        interface_instance_bindings_.find(interface_type.value());
                    found != interface_instance_bindings_.end()) {
                  default_bindings = found->second;
                }
                default_bindings.emplace_back(interner_.intern("Self"), owner_type);
                std::vector<std::pair<InternedString, std::int64_t>> default_values;
                if (const auto found = interface_instance_value_bindings_.find(
                        interface_type.value());
                    found != interface_instance_value_bindings_.end()) {
                  default_values = found->second;
                }
                register_method_constraints(id, required.declaration->outer_constraints,
                                            found_decl.second, default_bindings);
                if (method_constraints_hold(id)) {
                  bodies_.push_back({id, nullptr, required.declaration->body, owner_type,
                                     this_local, required.is_const, found_decl.second,
                                     std::move(default_bindings),
                                     std::move(default_values), false, {}});
                }
              }
              continue;
            }
            if (!required.is_operator && named_candidate != nullptr) {
              error(named_candidate->span, DiagId::SemaTypeMismatch,
                    "implementation of interface method '" +
                        std::string(interner_.view(required.name)) +
                        "' has a mismatched signature");
              continue;
            }
            error(owner_span, DiagId::SemaTypeMismatch,
                  "type '" + std::string(interner_.view(declaration->name)) +
                      "' does not implement interface method '" +
                      std::string(interner_.view(required.name)) + "'");
            continue;
          }
          const TypeId actual_return =
              implementation->return_type != nullptr
                  ? lower_type(*implementation->return_type)
                  : types_.void_type();
          const bool implicit_receiver =
              required.is_operator && interner_.view(required.operator_symbol) == "[]" &&
              !required.params.empty() &&
              required.params[0] == types_.self_type();
          const std::size_t receiver_offset = implicit_receiver ? 1 : 0;
          bool matches = matches_type(required.return_type, actual_return) &&
                         implementation->is_const_method == required.is_const &&
                         implementation->returns_ref == required.returns_ref &&
                         implementation->returns_const_ref == required.returns_const_ref &&
                         implementation->params.size() + receiver_offset ==
                             required.params.size() &&
                         implementation->params.size() + receiver_offset ==
                             required.param_modes.size();
          if (matches) {
            for (std::size_t i = receiver_offset; i < required.params.size(); ++i) {
              const TypeId actual =
                  implementation->params[i - receiver_offset].type != nullptr
                      ? lower_type(*implementation->params[i - receiver_offset].type)
                      : types_.error_type();
              if (!matches_type(required.params[i], actual) ||
                  param_mode(implementation->params[i - receiver_offset].mode) !=
                      required.param_modes[i]) {
                matches = false;
              }
            }
          }
          if (!matches) {
            error(implementation->span, DiagId::SemaTypeMismatch,
                  "implementation of interface method '" +
                      std::string(interner_.view(required.name)) +
                      "' has a mismatched signature");
          } else if (implementation->is_private) {
            error(implementation->span, DiagId::IfaceImplVisibility,
                  "implementation of interface method '" +
                      std::string(interner_.view(required.name)) +
                      "' must be public");
          }
        }
      }
      if (!own_conformed.empty()) {
        const bool conforms_error =
            std::find(own_conformed.begin(), own_conformed.end(),
                      types_.error_interface_type()) != own_conformed.end();
        const bool conforms_exception =
            std::find(own_conformed.begin(), own_conformed.end(),
                      types_.exception_interface_type()) != own_conformed.end();
        if (conforms_error && conforms_exception) {
          error(declaration->span, DiagId::ThrowableBothRoots,
                "a class cannot implement both Error and Exception");
        }
        // Sealed interfaces require implementers in the same library (S09.3.R01.6).
        std::unordered_set<std::uint32_t> reported_sealed;
        for (TypeId iface : own_conformed) {
          check_sealed_conformance(owner_type, iface, declaration->span,
                                   &reported_sealed);
        }
        if (const auto symbols = type_symbols_.find(declaration->name);
            symbols != type_symbols_.end()) {
          for (const TypeSymbol& symbol : symbols->second) {
            if (symbol.unit == current_unit_) {
              class_interfaces_[symbol.type.value()] = own_conformed;
              synthesize_static_interface_defaults(symbol.type, own_conformed);
            }
          }
        }
      }
    }
  }

  // Builtin safety errors conform to Error.
  class_interfaces_[types_.index_error_type().value()] = {types_.error_interface_type()};
  class_interfaces_[types_.key_error_type().value()] = {types_.error_interface_type()};
  class_interfaces_[types_.null_reference_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.type_cast_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.weak_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.borrow_conflict_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.invalid_operation_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.arithmetic_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.out_of_memory_error_type().value()] = {
      types_.error_interface_type()};
  class_interfaces_[types_.thread_start_error_type().value()] = {
      types_.error_interface_type()};

  for (const auto& [concrete, interfaces] : class_interfaces_) {
    for (TypeId interface_type : interfaces) {
      append_conformance(TypeId{concrete}, interface_type);
    }
  }
  validate_remaining_extension_evidence();
  for (const ExtensionEvidence& evidence : extension_evidence_) {
    if (!evidence.valid) continue;
    const std::uint32_t saved_unit = current_unit_;
    current_unit_ = evidence.unit;
    synthesize_static_interface_defaults(evidence.target, evidence.conformed,
                                         evidence.unit, evidence.visibility);
    current_unit_ = saved_unit;
  }
  for (const ExtensionEvidence& evidence : extension_evidence_) {
    if (!evidence.valid || evidence.skip_merge || !evidence.validated) continue;
    for (TypeId interface_type : evidence.conformed) {
      bool emitted = false;
      for (const hir::HirUnit::Conformance& conformance : unit_.conformances) {
        if (conformance.concrete == evidence.target &&
            conformance.interface_type == interface_type) {
          emitted = true;
          break;
        }
      }
      if (!emitted) append_conformance(evidence.target, interface_type);
    }
  }
}

void HirBuilder::append_conformance(TypeId concrete, TypeId interface_type) {
  hir::HirUnit::Conformance conformance;
  conformance.concrete = concrete;
  conformance.interface_type = interface_type;
  if (const std::vector<InterfaceSig>* signatures =
          interface_signatures(interface_type);
      signatures != nullptr) {
    for (const InterfaceSig& signature : *signatures) {
      if (signature.is_static) continue;
      if (signature.is_operator) {
        const auto found = operator_ids_.find(
            method_key(concrete, signature.operator_symbol));
        if (found == operator_ids_.end()) continue;
        for (FuncId candidate : found->second) {
          const hir::HirFunction& function = unit_.function(candidate);
          if (function.params.size() != signature.params.size() + 1) continue;
          bool matches = function.is_const_method == signature.is_const;
          for (std::size_t i = 0; matches && i < signature.params.size(); ++i) {
            const TypeId required = substitute_self_type(signature.params[i], concrete);
            matches = function.locals[function.params[i + 1].value()].type == required;
          }
          const TypeId required_return =
              substitute_self_type(signature.return_type, concrete);
          if (matches && function.return_type == required_return) {
            conformance.methods.push_back(candidate);
            break;
          }
        }
      } else {
        if (const auto method = find_interface_implementation(concrete, signature);
            method.has_value()) {
          conformance.methods.push_back(*method);
        }
      }
    }
  }
  unit_.conformances.push_back(std::move(conformance));
  // Conformance to the standard managed/guarded protocol suppresses automatic class-header
  // borrow checks for the concrete type in MIR lowering.
  if (interface_is_std(interface_type, "std.borrow", "IBorrowManaged") ||
      interface_is_std(interface_type, "std.borrow", "IBorrowGuarded")) {
    unit_.borrow_managed_types.insert(types_.unqualified(concrete).value());
  }
}
}  // namespace muc
