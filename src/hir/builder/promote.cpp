// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      `promote` tables, conflict resolution, and promoted member lookup
// not:       parsing (syntax/parse) or code generation
// pass:      sema → hir
// concept:   field member promotion

#include "hir/hir_builder.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"

namespace muc {

const ast::StructDecl* HirBuilder::struct_decl_for(TypeId type) const {
  type = types_.unqualified(type);
  if (const auto found = generic_instance_decls_.find(type.value());
      found != generic_instance_decls_.end()) {
    return found->second;
  }
  for (const auto& [candidate, declaration] : declared_structs_) {
    if (candidate == type) return declaration;
  }
  return nullptr;
}

bool HirBuilder::container_has_own_or_interface_member(
    TypeId container, std::string_view name) {
  container = types_.unqualified(container);
  if (!types_.valid(container)) return false;
  const TypeInfo& info = types_.info(container);
  for (const StructField& field : info.fields) {
    if (field.name.rfind("$anon$", 0) == 0) continue;
    if (field.name == name) return true;
  }
  if (find_promoted_field(container, name).has_value()) return true;
  if (const ast::StructDecl* declaration = struct_decl_for(container);
      declaration != nullptr) {
    for (const ast::FuncDecl* method : declaration->methods) {
      if (method == nullptr) continue;
      if (method->is_constructor || method->is_destructor || method->is_operator) {
        continue;
      }
      if (interner_.view(method->name) == name) return true;
    }
  }
  for (const TypeId interface_type : visible_conformed_interfaces(container)) {
      const std::vector<InterfaceSig>* signatures = interface_signatures(interface_type);
      if (signatures == nullptr) continue;
      for (const InterfaceSig& signature : *signatures) {
        if (signature.is_static || signature.is_operator) continue;
        if (interner_.view(signature.name) == name) return true;
      }
  }
  return false;
}

bool HirBuilder::container_has_extension(TypeId container, std::string_view name) {
  container = types_.unqualified(container);
  if (const auto found = extension_methods_.find(container.value());
      found != extension_methods_.end()) {
    for (const ExtensionMethod& method : found->second) {
      if (method.declaration == nullptr) continue;
      if (interner_.view(method.declaration->name) != name) continue;
      if (can_see(method.unit, ast::Visibility::Internal)) return true;
    }
  }
  // Extensions on a generic instance live in the method tables, not the per-target vector.
  // `extra_extension_methods_` also stores member overloads; only consult it when the key's
  // primary is an extension.
  const std::uint64_t key = method_key(container, interner_.intern(name));
  if (!is_extension_method(key)) return false;
  const auto unit = extension_method_units_.find(key);
  if (unit != extension_method_units_.end() &&
      can_see(unit->second, ast::Visibility::Internal)) {
    return true;
  }
  if (const auto extras = extra_extension_methods_.find(key);
      extras != extra_extension_methods_.end()) {
    for (const ExtensionMethodInstance& candidate : extras->second) {
      if (can_see(candidate.unit, ast::Visibility::Internal)) return true;
    }
  }
  return false;
}

bool HirBuilder::container_has_any_extension(TypeId container, std::string_view name) {
  container = types_.unqualified(container);
  if (const auto found = extension_methods_.find(container.value());
      found != extension_methods_.end()) {
    for (const ExtensionMethod& method : found->second) {
      if (method.declaration == nullptr) continue;
      if (interner_.view(method.declaration->name) == name) return true;
    }
  }
  const std::uint64_t key = method_key(container, interner_.intern(name));
  return is_extension_method(key);
}

bool HirBuilder::container_has_member(TypeId container, std::string_view name) {
  return container_has_own_or_interface_member(container, name) ||
         container_has_extension(container, name);
}

std::vector<HirBuilder::PromoteCandidate> HirBuilder::promote_candidates(
    TypeId source_type, bool include_fields) {
  std::vector<PromoteCandidate> result;
  const TypeId base = types_.unqualified(source_type);
  std::set<std::string> seen;

  const auto add_method = [&](InternedString name) {
    const std::string text(interner_.view(name));
    if (!seen.insert(text).second) return;
    PromoteCandidate candidate;
    candidate.name = name;
    candidate.is_field = false;
    result.push_back(std::move(candidate));
  };
  const auto add_field = [&](InternedString name, std::uint32_t index, TypeId type) {
    const std::string text(interner_.view(name));
    if (!seen.insert(text).second) return;
    PromoteCandidate candidate;
    candidate.name = name;
    candidate.is_field = true;
    candidate.field_index = index;
    candidate.type = type;
    result.push_back(std::move(candidate));
  };

  if (types_.is_interface_value(base)) {
    const TypeId interface_type =
        types_.is_dynamic_interface(base) ? types_.info(base).element : base;
    if (const std::vector<InterfaceSig>* signatures =
            interface_signatures(interface_type);
        signatures != nullptr) {
      for (const InterfaceSig& signature : *signatures) {
        if (signature.is_static || signature.is_operator) continue;
        add_method(signature.name);
      }
    }
    return result;
  }

  if (!types_.is_struct(base) && !types_.is_class(base)) return result;

  if (const ast::StructDecl* declaration = struct_decl_for(base);
      declaration != nullptr) {
    for (const ast::FuncDecl* method : declaration->methods) {
      if (method == nullptr) continue;
      if (method->is_constructor || method->is_destructor || method->is_operator) {
        continue;
      }
      if (method->is_static_method || method->is_move_method || method->is_private) {
        continue;
      }
      add_method(method->name);
    }
  }

  if (include_fields) {
    const TypeInfo& info = types_.info(base);
    for (std::size_t i = 0; i < info.fields.size(); ++i) {
      const StructField& field = info.fields[i];
      if (field.is_private) continue;
      if (field.name.rfind("$anon$", 0) == 0) continue;
      add_field(interner_.intern(field.name), static_cast<std::uint32_t>(i),
                field.type);
    }
  }
  return result;
}

std::optional<HirBuilder::PromoteMember> HirBuilder::find_promote_member(
    TypeId type, std::string_view name) const {
  type = types_.unqualified(type);
  const auto found = promote_members_.find(type.value());
  if (found == promote_members_.end()) return std::nullopt;
  for (const PromoteMember& member : found->second) {
    if (interner_.view(member.name) == name) return member;
  }
  return std::nullopt;
}

std::optional<std::pair<std::uint32_t, ast::Visibility>> HirBuilder::type_visibility(
    TypeId type) const {
  type = types_.unqualified(type);
  if (const auto found = generic_instance_decls_.find(type.value());
      found != generic_instance_decls_.end()) {
    const ast::StructDecl* declaration = found->second;
    if (declaration != nullptr) {
      const std::string name(interner_.view(declaration->name));
      const std::vector<GenericDecl> candidates = preferred_generic_classes(name);
      if (!candidates.empty()) {
        return std::make_pair(candidates.front().unit,
                              effective_visibility(declaration->visibility));
      }
    }
  }
  TypeId interface_type = type;
  if (types_.is_dynamic_interface(type)) {
    interface_type = types_.info(type).element;
  }
  if (types_.is_interface(interface_type)) {
    if (const auto found = interface_instance_decls_.find(interface_type.value());
        found != interface_instance_decls_.end() && found->second.first != nullptr) {
      return std::make_pair(found->second.second,
                            effective_visibility(found->second.first->visibility));
    }
    if (const auto found = interface_decls_.find(std::string(types_.name(interface_type)));
        found != interface_decls_.end() && found->second.first != nullptr) {
      return std::make_pair(found->second.second,
                            effective_visibility(found->second.first->visibility));
    }
  }
  for (const auto& [name, symbols] : type_symbols_) {
    (void)name;
    for (const TypeSymbol& symbol : symbols) {
      if (symbol.type == type) return std::make_pair(symbol.unit, symbol.visibility);
    }
  }
  return std::nullopt;
}

bool HirBuilder::promoted_member_visible(const PromoteMember& member) const {
  const auto visibility = type_visibility(member.source_type);
  if (!visibility.has_value()) return true;  // builtins and unknown types are public
  return can_see(visibility->first, visibility->second);
}

void HirBuilder::append_promote_member_place(hir::HirPlace& place, TypeId container,
                                             const PromoteMember& member, Span) {
  place.projections.push_back(
      hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{},
                         member.field_index});
  if (member.via_pointer) {
    // The pointer itself needs a checked dereference to reach the pointee. The `unsafe
    // promote` declaration makes it safe outside `unsafe`; lowering keeps the null check.
    place.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::Deref, HirExprId{}, 0});
    place.projections.back().trusted = true;
  }
  if (types_.is_class(types_.unqualified(member.source_type))) {
    // A class-handle value needs a second (checked) dereference to reach its object.
    place.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::Deref, HirExprId{}, 0});
  }
  place.projections.push_back(
      hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{},
                         member.source_field_index});
  (void)container;
}

void HirBuilder::declare_promotes() {
  promote_pass_ready_ = true;
  for (const auto& [type, declaration] : declared_structs_) {
    std::uint32_t unit = 0;
    for (std::uint32_t candidate = 0; candidate < programs_.size(); ++candidate) {
      const auto& structs = programs_[candidate]->structs;
      if (std::find(structs.begin(), structs.end(), declaration) != structs.end()) {
        unit = candidate;
        break;
      }
    }
    declare_promotes_for(type, declaration, unit);
  }
  // Generic instances created during type/function declaration ran before extensions and
  // conformance were final; build their tables now (extensions are declared, conformance is
  // complete). Instances created after this pass build immediately.
  for (const PendingPromote& pending : pending_promotes_) {
    declare_promotes_for(pending.type, pending.declaration, pending.unit);
  }
  pending_promotes_.clear();
}

void HirBuilder::declare_promotes_for(TypeId container, const ast::StructDecl* declaration,
                                      std::uint32_t unit) {
  if (declaration == nullptr) return;
  if (!promotes_declared_.insert(container.value()).second) return;
  if (declaration->promotes.empty()) return;

  container = types_.unqualified(container);
  if (types_.is_shared_class(container)) {
    // Promoted fields/methods reach the shared class storage outside `this` + `lock`: an
    // external `c.field = x` or a promoted mutating method would bypass the gate, so the
    // capability analysis cannot see it. Keep promote out of shared classes in 0.1.
    for (const ast::PromoteDecl& promote : declaration->promotes) {
      error(promote.span, DiagId::SemaUnsupported,
            "'promote' is not supported in a shared class in 0.1");
    }
    return;
  }
  const TypeInfo& container_info = types_.info(container);
  const std::string owner_name(types_.name(container));
  // Extension visibility and diagnostics are resolved relative to the declaring unit.
  const std::uint32_t saved_unit = current_unit_;
  current_unit_ = unit;

  struct Provider {
    PromoteMember member;
    InternedString field;
  };

  std::map<std::string, std::vector<Provider>> providers;
  std::set<std::string> declared_fields;

  for (const ast::PromoteDecl& promote : declaration->promotes) {
    if (!declared_fields.insert(std::string(interner_.view(promote.field))).second) {
      error(promote.span, DiagId::SemaDuplicateName,
            "'promote' is declared more than once for field '" +
                std::string(interner_.view(promote.field)) + "'");
      continue;
    }
    std::optional<std::uint32_t> field_index;
    TypeId field_type = types_.error_type();
    for (std::size_t i = 0; i < container_info.fields.size(); ++i) {
      if (container_info.fields[i].name == interner_.view(promote.field)) {
        field_index = static_cast<std::uint32_t>(i);
        field_type = container_info.fields[i].type;
        break;
      }
    }
    if (!field_index.has_value()) {
      error(promote.span, DiagId::SemaPromoteTarget,
            "type '" + std::string(types_.name(container)) +
                "' has no field '" + std::string(interner_.view(promote.field)) +
                "' for 'promote'");
      continue;
    }

    const bool via_pointer = types_.is_pointer(field_type);
    const TypeId source_type =
        via_pointer ? types_.unqualified(types_.info(field_type).element)
                    : types_.unqualified(field_type);
    // The `*` marker must match the field: pointer fields are promoted as `*p` (the
    // pointee), and `*` on a value field is an error (03 S03.2.R03.2).
    if (via_pointer && !promote.is_pointer_target) {
      error(promote.span, DiagId::SemaPromotePointerSafe,
            "pointer field '" + std::string(interner_.view(promote.field)) +
                "' must be promoted as '*" + std::string(interner_.view(promote.field)) +
                "'; a pointer is never promoted directly");
      continue;
    }
    if (via_pointer && !promote.is_unsafe) {
      error(promote.span, DiagId::SemaPromotePointerSafe,
            "pointer field '" + std::string(interner_.view(promote.field)) +
                "' requires 'unsafe': write 'unsafe promote *" +
                std::string(interner_.view(promote.field)) + "'");
      continue;
    }
    if (!via_pointer && promote.is_pointer_target) {
      error(promote.span, DiagId::SemaPromoteTarget,
            "'*' requires a pointer field; '" +
                std::string(interner_.view(promote.field)) + "' is not a pointer");
      continue;
    }
    if (!via_pointer && promote.is_unsafe) {
      error(promote.unsafe_span, DiagId::SemaPromoteUnsafeNonPointer,
            "'unsafe promote' requires a pointer field");
      continue;
    }
    // A field whose declared type is a type parameter may instantiate to a scalar; that is
    // allowed and yields an empty promoted set. Concrete scalar fields are rejected.
    bool type_parameter_target = false;
    for (const ast::FieldDecl& field : declaration->fields) {
      if (field.name != promote.field || field.type == nullptr) continue;
      const ast::TypeExpr* declared = field.type;
      if (declared->kind == ast::NodeKind::PointerType) {
        declared = static_cast<const ast::PointerType*>(declared)->element;
      }
      if (declared != nullptr && declared->kind == ast::NodeKind::NamedType) {
        const ast::NamedType& named = static_cast<const ast::NamedType&>(*declared);
        for (const InternedString parameter : declaration->type_params) {
          if (parameter == named.name) {
            type_parameter_target = true;
            break;
          }
        }
      }
      break;
    }

    if (via_pointer && !types_.is_struct(source_type) &&
        !types_.is_class(source_type) && !types_.is_interface_value(source_type) &&
        !type_parameter_target) {
      error(promote.span, DiagId::SemaPromoteTarget,
            "pointer 'promote' requires a struct, class, or interface pointee");
      continue;
    }

    std::vector<PromoteCandidate> candidates;
    if (types_.is_struct(source_type) || types_.is_class(source_type) ||
        types_.is_interface_value(source_type)) {
      candidates = promote_candidates(source_type, /*include_fields=*/true);
    } else if (!type_parameter_target) {
      error(promote.span, DiagId::SemaPromoteTarget,
            "field '" + std::string(interner_.view(promote.field)) +
                "' has a non-promotable type '" +
                std::string(types_.name(types_.unqualified(source_type))) + "'");
      continue;
    }

    for (const PromoteCandidate& candidate : candidates) {
      if (!promote.is_all && candidate.is_field) continue;
      const std::string name(interner_.view(candidate.name));
      // The wrapper's own/interface/flattened surface wins; the promoted shorthand is not
      // added and the field path remains usable.
      if (container_has_own_or_interface_member(container, name)) continue;
      // An extension declaration on the wrapper still conflicts as a declaration error.
      if (container_has_any_extension(container, name)) {
        error(promote.span, DiagId::SemaPromoteConflict,
              "promoted member '" + name + "' conflicts with an extension method on '" +
                  std::string(types_.name(container)) + "'");
        continue;
      }
      PromoteMember member;
      member.name = candidate.name;
      member.field = promote.field;
      member.field_index = *field_index;
      member.via_pointer = via_pointer;
      member.is_field = candidate.is_field;
      member.source_field_index = candidate.field_index;
      member.source_type = source_type;
      member.span = promote.span;
      providers[name].push_back(Provider{member, promote.field});
    }
  }

  std::vector<PromoteMember> table;
  table.reserve(providers.size());
  for (const auto& [name, list] : providers) {
    if (list.size() > 1) {
      std::string sources;
      for (const Provider& provider : list) {
        if (!sources.empty()) sources += ", ";
        sources += std::string(interner_.view(provider.field));
      }
      error(list.front().member.span, DiagId::SemaPromoteConflict,
            "multiple promote clauses provide member '" + name + "' in '" + owner_name +
                "' (fields " + sources +
                "); call the member through the field path instead");
      continue;
    }
    table.push_back(list.front().member);
  }
  promote_members_[container.value()] = std::move(table);
  current_unit_ = saved_unit;
}

}  // namespace muc
