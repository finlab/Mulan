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
  if (const auto found = class_interfaces_.find(container.value());
      found != class_interfaces_.end()) {
    for (const TypeId interface_type : found->second) {
      const std::vector<InterfaceSig>* signatures = interface_signatures(interface_type);
      if (signatures == nullptr) continue;
      for (const InterfaceSig& signature : *signatures) {
        if (signature.is_static || signature.is_operator) continue;
        if (interner_.view(signature.name) == name) return true;
      }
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
      if (const auto generic = generic_decls_.find(name);
          generic != generic_decls_.end()) {
        return std::make_pair(generic->second.unit,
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
  const bool is_generic_instance =
      generic_instance_decls_.contains(container.value());
  // Extension visibility and diagnostics are resolved relative to the declaring unit.
  const std::uint32_t saved_unit = current_unit_;
  current_unit_ = unit;

  struct ClauseProvider {
    PromoteMember member;
    bool explicit_provider = false;
    Span span;
  };
  struct ClauseClaim {
    PromoteMember member;
    bool is_this = false;
    Span span;
  };
  struct Clause {
    const ast::PromoteDecl* declaration = nullptr;
    InternedString field;
    std::uint32_t field_index = 0;
    bool via_pointer = false;
    TypeId source_type = TypeId{};
    std::map<std::string, ClauseProvider> providers;
    std::map<std::string, ClauseClaim> claims;
  };

  std::vector<Clause> clauses;
  clauses.reserve(declaration->promotes.size());
  std::set<std::string> declared_fields;

  const auto make_member = [&](const PromoteCandidate& candidate,
                               const ast::PromoteDecl& promote,
                               std::uint32_t field_index, bool via_pointer,
                               TypeId source_type, Span span) {
    PromoteMember member;
    member.name = candidate.name;
    member.field = promote.field;
    member.field_index = field_index;
    member.via_pointer = via_pointer;
    member.is_field = candidate.is_field;
    member.source_field_index = candidate.field_index;
    member.source_type = source_type;
    member.span = span;
    return member;
  };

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

    Clause clause;
    clause.declaration = &promote;
    clause.field = promote.field;
    clause.field_index = *field_index;
    clause.via_pointer = via_pointer;
    clause.source_type = source_type;

    // Fields are resolvable by an explicit `+name` / `=field.name` even when the base is
    // methods-only; only the automatic base filter below depends on `all`.
    std::map<std::string, PromoteCandidate> candidate_by_name;
    for (const PromoteCandidate& candidate : candidates) {
      candidate_by_name.emplace(std::string(interner_.view(candidate.name)), candidate);
    }

    const auto provider = [&](const std::string& name) -> ClauseProvider* {
      const auto found = clause.providers.find(name);
      return found == clause.providers.end() ? nullptr : &found->second;
    };
    const auto add_provider = [&](const PromoteCandidate& candidate, bool explicit_provider,
                                  Span span) {
      const std::string name(interner_.view(candidate.name));
      clause.providers.emplace(
          name, ClauseProvider{make_member(candidate, promote, *field_index, via_pointer,
                                           source_type, span),
                               explicit_provider, span});
    };

    if (!promote.has_selection || promote.is_incremental) {
      for (const PromoteCandidate& candidate : candidates) {
        if (!promote.is_all && candidate.is_field) continue;
        add_provider(candidate, false, promote.span);
      }
    }

    std::set<std::string> touched;
    for (const ast::PromoteItem& item : promote.items) {
      const std::string name(interner_.view(item.name));
      if (!touched.insert(name).second) {
        error(item.span, DiagId::SemaPromoteTarget,
              "member '" + name + "' appears more than once in a promote selection");
        continue;
      }
      switch (item.kind) {
        case ast::PromoteItemKind::Name: {
          const auto found = candidate_by_name.find(name);
          if (found == candidate_by_name.end()) {
            error(item.span, DiagId::SemaUnknownName,
                  "type '" + std::string(types_.name(source_type)) +
                      "' has no public member '" + name + "'");
            break;
          }
          if (provider(name) != nullptr) {
            error(item.span, DiagId::SemaPromoteConflict,
                  "member '" + name + "' is already selected");
            break;
          }
          add_provider(found->second, true, item.span);
          break;
        }
        case ast::PromoteItemKind::Add: {
          const auto found = candidate_by_name.find(name);
          if (found == candidate_by_name.end()) {
            error(item.span, DiagId::SemaUnknownName,
                  "type '" + std::string(types_.name(source_type)) +
                      "' has no public member '" + name + "'");
            break;
          }
          if (provider(name) != nullptr) {
            error(item.span, DiagId::SemaPromoteConflict,
                  "member '" + name +
                      "' is already in the promote base; use '=field." + name +
                      "' to claim it");
            break;
          }
          add_provider(found->second, true, item.span);
          break;
        }
        case ast::PromoteItemKind::Remove: {
          if (clause.providers.erase(name) != 0) break;
          if (candidate_by_name.contains(name)) break;  // explicit exclusion is a no-op
          if (is_generic_instance) break;
          error(item.span, DiagId::SemaUnknownName,
                "type '" + std::string(types_.name(source_type)) +
                    "' has no member '" + name + "' to exclude");
          break;
        }
        case ast::PromoteItemKind::ThisClaim: {
          if (!container_has_own_or_interface_member(container, name)) {
            error(item.span, DiagId::SemaPromoteConflict,
                  "cannot claim '" + name +
                      "': the wrapper has no own or interface member with that name");
            clause.providers.erase(name);
            break;
          }
          ClauseClaim claim;
          claim.is_this = true;
          claim.member.name = item.name;
          claim.member.field = promote.field;
          claim.member.field_index = *field_index;
          claim.member.via_pointer = via_pointer;
          claim.member.source_type = source_type;
          claim.member.span = item.span;
          claim.span = item.span;
          clause.claims.emplace(name, std::move(claim));
          clause.providers.erase(name);
          break;
        }
        case ast::PromoteItemKind::FieldClaim: {
          if (item.field != promote.field) {
            error(item.span, DiagId::SemaPromoteTarget,
                  "a field claim must name the promote clause's own field '" +
                      std::string(interner_.view(promote.field)) + "'");
            clause.providers.erase(name);
            break;
          }
          const auto found = candidate_by_name.find(name);
          if (found == candidate_by_name.end()) {
            error(item.span, DiagId::SemaUnknownName,
                  "type '" + std::string(types_.name(source_type)) +
                      "' has no public member '" + name + "'");
            clause.providers.erase(name);
            break;
          }
          if (container_has_own_or_interface_member(container, name)) {
            error(item.span, DiagId::SemaPromoteConflict,
                  "cannot claim '" + name +
                      "': a wrapper own/interface member cannot be shadowed");
            clause.providers.erase(name);
            break;
          }
          ClauseClaim claim;
          claim.is_this = false;
          claim.member = make_member(found->second, promote, *field_index,
                                     via_pointer, source_type, item.span);
          claim.span = item.span;
          clause.claims.emplace(name, std::move(claim));
          clause.providers.erase(name);
          break;
        }
      }
    }

    bool has_promoted_claim = false;
    for (const auto& [name, claim] : clause.claims) {
      (void)name;
      if (!claim.is_this) has_promoted_claim = true;
    }
    if (!promote.is_incremental && promote.has_selection &&
        clause.providers.empty() && !has_promoted_claim) {
      error(promote.span, DiagId::SemaPromoteNoEffect,
            "'promote' in '" + owner_name +
                "' selects only own/interface claims and promotes no member; "
                "use an incremental '=this.name' declaration or remove it");
    }
    clauses.push_back(std::move(clause));
  }

  // Global resolution across all clauses of this type.
  std::map<std::string, std::vector<std::pair<std::size_t, bool>>> providers;
  std::map<std::string, std::vector<std::pair<std::size_t, std::size_t>>> claims;
  for (std::size_t i = 0; i < clauses.size(); ++i) {
    for (const auto& [name, provider] : clauses[i].providers) {
      providers[name].push_back({i, provider.explicit_provider});
    }
    for (const auto& [name, claim] : clauses[i].claims) {
      (void)claim;
      claims[name].push_back({i, 0});
    }
  }

  std::map<std::string, PromoteMember> final_members;
  std::set<std::string> names;
  for (const auto& [name, _] : providers) names.insert(name);
  for (const auto& [name, _] : claims) names.insert(name);

  for (const std::string& name : names) {
    const auto claim_found = claims.find(name);
    const auto provider_found = providers.find(name);
    if (claim_found != claims.end() && claim_found->second.size() > 1) {
      std::string sources;
      for (const auto& [index, unused] : claim_found->second) {
        (void)unused;
        if (!sources.empty()) sources += ", ";
        sources += std::string(interner_.view(clauses[index].field));
      }
      error(clauses[claim_found->second.front().first].declaration->span,
            DiagId::SemaPromoteConflict,
            "multiple 'promote' claims for member '" + name + "' in '" + owner_name +
                "' (fields " + sources + ")");
      continue;
    }
    if (claim_found != claims.end() && !claim_found->second.empty()) {
      const std::size_t clause_index = claim_found->second.front().first;
      const Clause& clause = clauses[clause_index];
      const auto claim_it = clause.claims.find(name);
      if (claim_it == clause.claims.end()) continue;
      const ClauseClaim& claim = claim_it->second;
      if (claim.is_this) {
        if (provider_found != providers.end()) {
          for (const auto& [index, explicit_provider] : provider_found->second) {
            if (explicit_provider) {
              error(clause.declaration->span, DiagId::SemaPromoteConflict,
                    "promoted member '" + name +
                        "' in '" + owner_name +
                        "' conflicts with an explicit selection in another promote clause");
              break;
            }
          }
        }
        continue;  // own/interface keeps the name; no promoted member
      }
      if (provider_found != providers.end()) {
        for (const auto& [index, explicit_provider] : provider_found->second) {
          if (explicit_provider) {
            error(clause.declaration->span, DiagId::SemaPromoteConflict,
                  "promoted member '" + name + "' in '" + owner_name +
                      "' conflicts with an explicit selection in another promote clause");
            break;
          }
        }
      }
      final_members.emplace(name, claim.member);
      continue;
    }

    if (provider_found == providers.end() || provider_found->second.empty()) continue;
    if (provider_found->second.size() > 1) {
      std::string sources;
      for (const auto& [index, unused] : provider_found->second) {
        (void)unused;
        if (!sources.empty()) sources += ", ";
        sources += std::string(interner_.view(clauses[index].field));
      }
      error(clauses[provider_found->second.front().first].declaration->span,
            DiagId::SemaPromoteConflict,
            "multiple promote clauses provide member '" + name + "' in '" + owner_name +
                "' (fields " + sources + "); add '=this." + name + "' or '=field." + name +
                "' to choose one, or exclude it with '-" + name + "'");
      continue;
    }
    const std::size_t clause_index = provider_found->second.front().first;
    const Clause& clause = clauses[clause_index];
    const auto member_it = clause.providers.find(name);
    if (member_it == clause.providers.end()) continue;
    final_members.emplace(name, member_it->second.member);
  }

  std::vector<PromoteMember> table;
  table.reserve(final_members.size());
  for (const auto& [name, member] : final_members) {
    // Every extension declaration on the container conflicts, even one not visible to the
    // container's own unit: the extension declaration itself must be rejected.
    if (container_has_any_extension(container, name)) {
      error(member.span, DiagId::SemaPromoteConflict,
            "promoted member '" + name + "' conflicts with an extension method on '" +
                std::string(types_.name(container)) + "'");
      continue;
    }
    if (container_has_member(container, name)) {
      error(member.span, DiagId::SemaPromoteConflict,
            "promoted member '" + name + "' conflicts with an own or interface member of '" +
                std::string(types_.name(container)) + "'");
      continue;
    }
    table.push_back(member);
  }
  promote_members_[container.value()] = std::move(table);
  current_unit_ = saved_unit;
}

}  // namespace muc
