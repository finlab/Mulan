// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      extension conformance evidence, library limits, and use-site visibility
// not:       extension methods and member conformance checking
// pass:      sema → hir
// concept:   retroactive conformance evidence

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "load/unit_loader.hpp"
#include "base/string_interner.hpp"

namespace muc {

using namespace hir_detail;

std::uint32_t HirBuilder::conformance_consumer_unit() const {
  return conformance_consumer_override_.value_or(current_unit_);
}

std::string HirBuilder::type_library(TypeId type) const {
  const TypeId base = types_.unqualified(type);
  if (const auto found = type_decl_units_.find(base.value());
      found != type_decl_units_.end()) {
    return unit_library(programs_[found->second]->unit_name);
  }
  // Builtin/prelude types with no unit declaration (Option, Result, Exception,
  // built-in error classes) belong to the standard side.
  return "std";
}

bool HirBuilder::check_sealed_conformance(TypeId concrete, TypeId interface_type, Span span,
                                          std::unordered_set<std::uint32_t>* reported) {
  std::vector<TypeId> chain;
  chain.push_back(types_.unqualified(interface_type));
  collect_supers(types_.unqualified(interface_type), chain);
  bool violated = false;
  const std::string concrete_library = type_library(concrete);
  for (TypeId iface : chain) {
    if (!sealed_interfaces_.contains(iface.value())) continue;
    if (reported != nullptr && !reported->insert(iface.value()).second) continue;
    if (concrete_library != type_library(iface)) {
      error(span, DiagId::SealedIfaceEvidence,
            "implementers of the sealed interface '" + type_name(iface) +
                "' must be in the same library");
      violated = true;
    }
  }
  return violated;
}

bool HirBuilder::is_formattable_builtin(TypeId type) const {
  const TypeId base = types_.unqualified(type);
  if (is_formattable_pointer(base)) return true;
  if (is_string_type(base) || types_.is_enum(base) || types_.is_variant(base) ||
      types_.is_dynamic_array(base) || types_.kind(base) == TypeKind::Array) {
    return true;
  }
  switch (types_.kind(base)) {
    case TypeKind::Bool:
    case TypeKind::Byte:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::UShort:
    case TypeKind::Int:
    case TypeKind::UInt:
    case TypeKind::Long:
    case TypeKind::ULong:
    case TypeKind::Float:
    case TypeKind::Double:
    case TypeKind::USize:
    case TypeKind::ISize: return true;
    default: return false;
  }
}

bool HirBuilder::is_formattable_pointer(TypeId type) const {
  const TypeId base = types_.unqualified(type);
  if (!types_.is_pointer(base)) return false;
  const TypeId element = types_.unqualified(types_.info(base).element);
  return types_.is_void(element) || element == types_.char_type();
}

bool HirBuilder::class_conforms_from(std::uint32_t consumer, TypeId concrete,
                                     TypeId interface_type) const {
  const TypeId base = types_.unqualified(concrete);
  const TypeId iface = types_.unqualified(interface_type);
  if (is_formattable_interface(iface) && is_formattable_builtin(base)) return true;
  if (intrinsic_protocol_conforms(base, iface)) return true;
  // An interface value conforms to itself and to its superinterfaces; a dynamic
  // interface value carries the same conformance chain as its static interface.
  const TypeId interface_argument =
      types_.is_dynamic_interface(base) ? types_.unqualified(types_.info(base).element)
                                        : base;
  if (types_.is_interface(interface_argument)) {
    if (interface_argument == iface) return true;
    std::vector<TypeId> supers;
    collect_supers(interface_argument, supers);
    if (std::find(supers.begin(), supers.end(), iface) != supers.end()) return true;
  }
  if (const auto found = class_interfaces_.find(base.value());
      found != class_interfaces_.end() &&
      std::find(found->second.begin(), found->second.end(), iface) != found->second.end()) {
    return true;
  }
  for (const ExtensionEvidence& evidence : extension_evidence_) {
    if (!evidence.valid) continue;
    if (types_.unqualified(evidence.target) != base) continue;
    if (std::find(evidence.conformed.begin(), evidence.conformed.end(), iface) ==
        evidence.conformed.end()) {
      continue;
    }
    if (can_see_from(consumer, evidence.unit, evidence.visibility)) return true;
  }
  return false;
}

bool HirBuilder::class_conforms(TypeId concrete, TypeId interface_type) const {
  return class_conforms_from(conformance_consumer_unit(), concrete, interface_type);
}

bool HirBuilder::default_method_visible(FuncId id) const {
  if (!id.valid()) return true;
  const auto found = default_method_sources_.find(id.value());
  if (found == default_method_sources_.end()) return true;
  if (found->second.unit == 0xFFFFFFFFu) return true;
  return can_see_from(current_unit_, found->second.unit, found->second.visibility);
}

std::vector<TypeId> HirBuilder::visible_conformed_interfaces_from(
    TypeId concrete, std::uint32_t consumer) const {
  const TypeId base = types_.unqualified(concrete);
  std::vector<TypeId> result;
  const auto append = [&](TypeId iface) {
    if (std::find(result.begin(), result.end(), iface) == result.end()) {
      result.push_back(iface);
    }
  };
  if (is_formattable_interface(base) && is_formattable_builtin(base)) {
    append(formattable_interface_);
  }
  if (const auto found = class_interfaces_.find(base.value());
      found != class_interfaces_.end()) {
    for (TypeId iface : found->second) append(iface);
  }
  for (const ExtensionEvidence& evidence : extension_evidence_) {
    if (!evidence.valid) continue;
    if (types_.unqualified(evidence.target) != base) continue;
    if (!can_see_from(consumer, evidence.unit, evidence.visibility)) continue;
    for (TypeId iface : evidence.conformed) append(iface);
  }
  return result;
}

std::vector<TypeId> HirBuilder::visible_conformed_interfaces(TypeId concrete) const {
  return visible_conformed_interfaces_from(concrete, conformance_consumer_unit());
}

bool HirBuilder::interface_is_std(TypeId interface_type, std::string_view unit_name,
                                  std::string_view name) const {
  const TypeId base = types_.unqualified(interface_type);
  const auto found = interface_decl_by_type_.find(base.value());
  if (found == interface_decl_by_type_.end() || found->second.first == nullptr) {
    return false;
  }
  if (interner_.view(found->second.first->name) != name) return false;
  const std::uint32_t unit = found->second.second;
  if (unit >= programs_.size() || programs_[unit] == nullptr) return false;
  return programs_[unit]->unit_name == unit_name;
}

bool HirBuilder::type_conforms_std(TypeId type, std::string_view unit_name,
                                   std::string_view name) const {
  const TypeId base = types_.unqualified(type);
  if (!types_.is_struct(base) && !types_.is_class(base)) return false;
  for (TypeId iface : visible_conformed_interfaces(base)) {
    if (interface_is_std(iface, unit_name, name)) return true;
  }
  return false;
}

bool HirBuilder::is_borrow_managed(TypeId type) const {
  return type_conforms_std(type, "std.borrow", "IBorrowManaged") ||
         type_conforms_std(type, "std.borrow", "IBorrowGuarded");
}

bool HirBuilder::is_borrow_guarded(TypeId type) const {
  return type_conforms_std(type, "std.borrow", "IBorrowGuarded");
}

bool HirBuilder::is_guarded_cursor(TypeId type) const {
  return type_conforms_std(type, "std.cursors", "IRefCursor") ||
         type_conforms_std(type, "std.cursors", "IConstRefCursor");
}

bool HirBuilder::evidence_visibility_overlaps(const ExtensionEvidence& left,
                                              const ExtensionEvidence& right) const {
  for (std::uint32_t unit = 0; unit < programs_.size(); ++unit) {
    if (can_see_from(unit, left.unit, left.visibility) &&
        can_see_from(unit, right.unit, right.visibility)) {
      return true;
    }
  }
  return false;
}

std::optional<std::string> HirBuilder::hidden_evidence_hint(
    TypeId concrete, TypeId interface_type, std::uint32_t consumer) const {
  const TypeId base = types_.unqualified(concrete);
  const TypeId iface = types_.unqualified(interface_type);
  for (const ExtensionEvidence& evidence : extension_evidence_) {
    if (!evidence.valid) continue;
    if (types_.unqualified(evidence.target) != base) continue;
    if (std::find(evidence.conformed.begin(), evidence.conformed.end(), iface) ==
        evidence.conformed.end()) {
      continue;
    }
    if (can_see_from(consumer, evidence.unit, evidence.visibility)) continue;
    const ast::Program& provider = *programs_[evidence.unit];
    const std::string unit_name = provider.unit_name;
    const std::string library = unit_library(provider.unit_name);
    const ast::Visibility visibility = effective_visibility(evidence.visibility);
    const bool same_library =
        library == unit_library(programs_[consumer]->unit_name);
    const std::string prefix =
        "evidence for '" + type_name(base) + "' conforming to '" + type_name(iface) +
        "' is declared in unit '" + unit_name + "'";
    if (visibility == ast::Visibility::Private ||
        provider.unit_visibility == ast::Visibility::Private) {
      return prefix + " and is private to that unit";
    }
    if (!same_library && (visibility == ast::Visibility::Internal ||
                          provider.unit_visibility == ast::Visibility::Internal)) {
      return prefix + " and is internal to library '" + library +
             "', so it is not visible across libraries";
    }
    bool directly_used = false;
    for (std::size_t used : uses_[consumer]) {
      if (static_cast<std::uint32_t>(used) == evidence.unit) directly_used = true;
    }
    if (!directly_used) {
      return prefix + "; add 'use " + unit_name +
             "' (evidence does not cross 'use' transitively)";
    }
    return prefix + " and is not visible here";
  }
  return std::nullopt;
}

void HirBuilder::collect_extension_conformance(const ast::ExtendDecl* declaration,
                                               std::uint32_t unit) {
  if (declaration == nullptr || declaration->target == nullptr) return;
  const std::uint32_t saved_unit = current_unit_;
  current_unit_ = unit;
  const TypeId target = lower_type(*declaration->target);
  if (types_.is_error(target)) {
    current_unit_ = saved_unit;
    return;
  }
  if (!types_.is_struct(target) && !types_.is_class(target)) {
    error(declaration->target->span, DiagId::SemaTypeMismatch,
          "'extend' target must be a struct or class");
    current_unit_ = saved_unit;
    return;
  }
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
    const ast::InterfaceDecl* interface_decl = nullptr;
    std::uint32_t interface_unit = unit;
    if (const auto found =
            interface_decls_.find(std::string(types_.name(interface_type)));
        found != interface_decls_.end()) {
      interface_decl = found->second.first;
      interface_unit = found->second.second;
    } else if (const auto found =
                   interface_instance_decls_.find(interface_type.value());
               found != interface_instance_decls_.end()) {
      interface_decl = found->second.first;
      interface_unit = found->second.second;
    }
    if (interface_decl == nullptr) {
      error(interface_expr->span, DiagId::SemaUnknownName,
            "missing interface declaration for '" + type_name(interface_type) + "'");
      continue;
    }
    if (!can_see_from(unit, interface_unit,
                      effective_visibility(interface_decl->visibility))) {
      error(interface_expr->span, DiagId::SemaPrivateAccess,
            "interface '" + type_name(interface_type) + "' is not visible here");
      continue;
    }
    ExtensionEvidence evidence;
    evidence.target = target;
    evidence.interface_type = interface_type;
    evidence.unit = unit;
    evidence.visibility = declaration->visibility;
    evidence.span = interface_expr->span;
    evidence.conformed.push_back(interface_type);
    collect_supers(interface_type, evidence.conformed);
    bool ok = true;
    const std::string declaration_library = unit_library(programs_[unit]->unit_name);
    const std::string target_library = type_library(target);
    const std::string interface_library = type_library(interface_type);
    if (declaration_library != target_library &&
        declaration_library != interface_library) {
      error(interface_expr->span, DiagId::ExtendOrphan,
            "extend conformance for '" + type_name(target) + "' with '" +
                type_name(interface_type) + "' must be declared in the library of the "
                "target type ('" + target_library + "') or the interface ('" +
                interface_library + "'), not '" + declaration_library + "'");
      ok = false;
    }
    if (check_sealed_conformance(target, interface_type, interface_expr->span, nullptr)) {
      ok = false;
    }
    evidence.valid = ok;
    extension_evidence_.push_back(std::move(evidence));
  }
  current_unit_ = saved_unit;
}

void HirBuilder::finalize_extension_evidence_declarations() {
  for (std::size_t index = 0; index < extension_evidence_.size(); ++index) {
    ExtensionEvidence& current = extension_evidence_[index];
    if (!current.valid || current.skip_merge) continue;
    for (std::size_t earlier = 0; earlier < index; ++earlier) {
      const ExtensionEvidence& previous = extension_evidence_[earlier];
      if (!previous.valid || previous.skip_merge) continue;
      if (previous.target != current.target ||
          previous.interface_type != current.interface_type) {
        continue;
      }
      if (previous.unit == current.unit) {
        error(current.span, DiagId::SemaDuplicateName,
              "duplicate extension evidence for conformance to '" +
                  type_name(current.interface_type) + "'");
        current.valid = false;
        break;
      }
      if (evidence_visibility_overlaps(previous, current)) {
        error(current.span, DiagId::SemaAmbiguous,
              "ambiguous extension evidence for conformance to '" +
                  type_name(current.interface_type) + "' declared in units '" +
                  std::string(programs_[previous.unit]->unit_name) + "' and '" +
                  std::string(programs_[current.unit]->unit_name) + "'");
        current.valid = false;
        break;
      }
      // Disjoint visibility domains: one conformance table entry and one member check
      // suffice; the use-site visibility query still distinguishes the evidence units.
      current.skip_merge = true;
      break;
    }
  }
}

void HirBuilder::validate_remaining_extension_evidence() {
  for (ExtensionEvidence& evidence : extension_evidence_) {
    if (!evidence.valid || evidence.skip_merge || evidence.validated) continue;
    evidence.validated = true;
    bool duplicate_intrinsic = false;
    if (const auto intrinsic = class_interfaces_.find(evidence.target.value());
        intrinsic != class_interfaces_.end()) {
      if (std::find(intrinsic->second.begin(), intrinsic->second.end(),
                    evidence.interface_type) != intrinsic->second.end()) {
        duplicate_intrinsic = true;
      }
    }
    if (duplicate_intrinsic) {
      error(evidence.span, DiagId::SemaDuplicateName,
            "duplicate conformance to '" + type_name(evidence.interface_type) + "'");
      evidence.valid = false;
      continue;
    }
    const std::vector<InterfaceSig>* required_sigs =
        interface_signatures(evidence.interface_type);
    if (required_sigs == nullptr) continue;
    bool needs_defaults = false;
    for (const InterfaceSig& required : *required_sigs) {
      if (required.is_static) {
        if (!find_static_method(evidence.target, required.name).has_value()) {
          const bool static_default =
              required.declaration != nullptr && required.declaration->body != nullptr;
          if (!static_default) {
            error(evidence.span, DiagId::SemaTypeMismatch,
                  "type '" + type_name(evidence.target) +
                      "' does not implement static interface member '" +
                      std::string(interner_.view(required.name)) + "'");
          }
        }
        continue;
      }
      if (!find_interface_implementation(evidence.target, required).has_value()) {
        if (required.declaration != nullptr && required.declaration->body != nullptr) {
          needs_defaults = true;
        } else {
          error(evidence.span, DiagId::SemaTypeMismatch,
                "type '" + type_name(evidence.target) +
                    "' does not implement interface method '" +
                    std::string(interner_.view(required.name)) + "'");
        }
      }
    }
    if (needs_defaults) {
      const std::uint32_t saved_unit = current_unit_;
      const TypeId concrete = evidence.target;
      const std::vector<TypeId> interfaces = evidence.conformed;
      synthesize_interface_defaults(concrete, interfaces, evidence.unit,
                                    evidence.visibility);
      current_unit_ = saved_unit;
    }
    for (TypeId iface : evidence.conformed) {
      bool emitted = false;
      for (const hir::HirUnit::Conformance& conformance : unit_.conformances) {
        if (conformance.concrete == evidence.target &&
            conformance.interface_type == iface) {
          emitted = true;
          break;
        }
      }
      if (!emitted) append_conformance(evidence.target, iface);
    }
  }
}

}  // namespace muc
