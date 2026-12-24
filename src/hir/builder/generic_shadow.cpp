// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      generic type name shadowing/preference across loaded units
// not:       generic instantiation, constraints, or method overload selection
// pass:      sema → hir
// concept:   generic name visibility

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/string_interner.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

namespace {

template <typename Entry>
bool is_prelude_entry(const std::vector<const ast::Program*>& programs,
                      const Entry& entry) {
  if (entry.unit >= programs.size() || programs[entry.unit] == nullptr) return false;
  const std::string_view unit_name = programs[entry.unit]->unit_name;
  for (std::string_view prelude : kPreludeUnitNames) {
    if (unit_name == prelude) return true;
  }
  return false;
}

template <typename Entry>
bool has_local_entry(const std::unordered_map<std::string, std::vector<Entry>>& map,
                     std::uint32_t current_unit, std::string_view name) {
  const auto found = map.find(std::string(name));
  if (found == map.end()) return false;
  for (const Entry& entry : found->second) {
    if (entry.unit == current_unit) return true;
  }
  return false;
}

}  // namespace

bool HirBuilder::has_local_named_type(std::string_view name) const {
  const auto found = type_symbols_.find(interner_.intern(name));
  if (found == type_symbols_.end()) return false;
  for (const TypeSymbol& symbol : found->second) {
    if (symbol.unit == current_unit_) return true;
  }
  return false;
}

std::vector<HirBuilder::GenericDecl> HirBuilder::preferred_generic_classes(
    std::string_view name) const {
  if (has_local_named_type(name)) return {};
  const auto found = generic_decls_.find(std::string(name));
  if (found == generic_decls_.end()) return {};
  std::vector<GenericDecl> local;
  std::vector<GenericDecl> imported;
  std::vector<GenericDecl> prelude;
  for (const GenericDecl& entry : found->second) {
    if (entry.unit == current_unit_) {
      local.push_back(entry);
      continue;
    }
    if (entry.declaration == nullptr ||
        !can_see(entry.unit, entry.declaration->visibility)) {
      continue;
    }
    if (is_prelude_entry(programs_, entry)) prelude.push_back(entry);
    else imported.push_back(entry);
  }
  if (!local.empty()) return local;
  if (has_local_entry(generic_variant_decls_, current_unit_, name) ||
      has_local_entry(generic_union_decls_, current_unit_, name) ||
      has_local_entry(generic_interfaces_, current_unit_, name)) {
    return {};
  }
  return !imported.empty() ? imported : prelude;
}

std::vector<HirBuilder::GenericVariantDecl> HirBuilder::preferred_generic_variants(
    std::string_view name) const {
  if (has_local_named_type(name)) return {};
  const auto found = generic_variant_decls_.find(std::string(name));
  if (found == generic_variant_decls_.end()) return {};
  std::vector<GenericVariantDecl> local;
  std::vector<GenericVariantDecl> imported;
  std::vector<GenericVariantDecl> prelude;
  for (const GenericVariantDecl& entry : found->second) {
    if (entry.unit == current_unit_) {
      local.push_back(entry);
      continue;
    }
    if (entry.declaration == nullptr ||
        !can_see(entry.unit, entry.declaration->visibility)) {
      continue;
    }
    if (is_prelude_entry(programs_, entry)) prelude.push_back(entry);
    else imported.push_back(entry);
  }
  if (!local.empty()) return local;
  if (has_local_entry(generic_decls_, current_unit_, name) ||
      has_local_entry(generic_union_decls_, current_unit_, name) ||
      has_local_entry(generic_interfaces_, current_unit_, name)) {
    return {};
  }
  return !imported.empty() ? imported : prelude;
}

std::vector<HirBuilder::GenericUnionDecl> HirBuilder::preferred_generic_unions(
    std::string_view name) const {
  if (has_local_named_type(name)) return {};
  const auto found = generic_union_decls_.find(std::string(name));
  if (found == generic_union_decls_.end()) return {};
  std::vector<GenericUnionDecl> local;
  std::vector<GenericUnionDecl> imported;
  std::vector<GenericUnionDecl> prelude;
  for (const GenericUnionDecl& entry : found->second) {
    if (entry.unit == current_unit_) {
      local.push_back(entry);
      continue;
    }
    if (entry.declaration == nullptr ||
        !can_see(entry.unit, entry.declaration->visibility)) {
      continue;
    }
    if (is_prelude_entry(programs_, entry)) prelude.push_back(entry);
    else imported.push_back(entry);
  }
  if (!local.empty()) return local;
  if (has_local_entry(generic_decls_, current_unit_, name) ||
      has_local_entry(generic_variant_decls_, current_unit_, name) ||
      has_local_entry(generic_interfaces_, current_unit_, name)) {
    return {};
  }
  return !imported.empty() ? imported : prelude;
}

std::vector<HirBuilder::GenericInterfaceDecl> HirBuilder::preferred_generic_interfaces(
    std::string_view name) const {
  if (has_local_named_type(name)) return {};
  const auto found = generic_interfaces_.find(std::string(name));
  if (found == generic_interfaces_.end()) return {};
  std::vector<GenericInterfaceDecl> local;
  std::vector<GenericInterfaceDecl> imported;
  std::vector<GenericInterfaceDecl> prelude;
  for (const GenericInterfaceDecl& entry : found->second) {
    if (entry.unit == current_unit_) {
      local.push_back(entry);
      continue;
    }
    if (entry.declaration == nullptr ||
        !can_see(entry.unit, entry.declaration->visibility)) {
      continue;
    }
    if (is_prelude_entry(programs_, entry)) prelude.push_back(entry);
    else imported.push_back(entry);
  }
  if (!local.empty()) return local;
  if (has_local_entry(generic_decls_, current_unit_, name) ||
      has_local_entry(generic_variant_decls_, current_unit_, name) ||
      has_local_entry(generic_union_decls_, current_unit_, name)) {
    return {};
  }
  return !imported.empty() ? imported : prelude;
}

}  // namespace muc
