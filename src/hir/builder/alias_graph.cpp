// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      declaration-time recursive type alias detection
// not:       alias expansion and visibility lookup
// pass:      sema → hir
// concept:   generic type alias declarations

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace muc {

void HirBuilder::diagnose_recursive_aliases() {
  // Recursive aliases are illegal even when never referenced (S10.3.R06.6). Resolve through
  // the visible alias table up front so ill-formed declarations are rejected where they appear.
  std::unordered_map<const ast::TypeAliasDecl*, AliasSymbol> alias_symbols;
  for (const auto& [name, symbols] : aliases_) {
    (void)name;
    for (const AliasSymbol& symbol : symbols) alias_symbols.emplace(symbol.declaration, symbol);
  }
  const auto collect_alias_names = [&](const auto& self, const ast::TypeExpr* type,
                                       const std::vector<InternedString>& params,
                                       std::vector<std::string>& out) -> void {
    if (type == nullptr) return;
    const auto add = [&](InternedString name) {
      if (std::find(params.begin(), params.end(), name) != params.end()) return;
      const std::string text(interner_.view(name));
      if (std::find(out.begin(), out.end(), text) == out.end()) out.push_back(text);
    };
    if (type->kind == ast::NodeKind::NamedType) {
      add(static_cast<const ast::NamedType&>(*type).name);
    } else if (type->kind == ast::NodeKind::GenericType) {
      const auto& generic = static_cast<const ast::GenericType&>(*type);
      add(generic.name);
      for (const ast::TypeExpr* argument : generic.args) {
        self(self, argument, params, out);
      }
    } else if (type->kind == ast::NodeKind::FunctionType) {
      const auto& function = static_cast<const ast::FunctionType&>(*type);
      for (const ast::TypeExpr* parameter : function.params) {
        self(self, parameter, params, out);
      }
      self(self, function.return_type, params, out);
    } else if (type->kind == ast::NodeKind::PointerType) {
      self(self, static_cast<const ast::PointerType&>(*type).element, params, out);
    } else if (type->kind == ast::NodeKind::ArrayType) {
      self(self, static_cast<const ast::ArrayType&>(*type).element, params, out);
    }
  };
  const auto resolve_visible_alias = [&](const std::string& name,
                                         std::uint32_t from_unit)
      -> const ast::TypeAliasDecl* {
    const auto found = aliases_.find(name);
    if (found == aliases_.end()) return nullptr;
    current_unit_ = from_unit;
    const ast::TypeAliasDecl* result = nullptr;
    for (const AliasSymbol& symbol : found->second) {
      if (!can_see(symbol.unit, symbol.visibility) &&
          !closure_visible(from_unit, symbol.unit, name)) {
        continue;
      }
      if (result != nullptr) return nullptr;  // ambiguous; reported when the alias is used
      result = symbol.declaration;
    }
    return result;
  };
  for (const auto& [alias_name, symbols] : aliases_) {
    for (const AliasSymbol& start : symbols) {
      if (recursive_aliases_.contains(start.declaration)) continue;
      std::unordered_set<const ast::TypeAliasDecl*> seen;
      std::function<bool(const ast::TypeAliasDecl*)> reaches_start;
      reaches_start = [&](const ast::TypeAliasDecl* current) -> bool {
        if (current == start.declaration) return true;
        if (!seen.insert(current).second) return false;
        const auto symbol = alias_symbols.find(current);
        if (symbol == alias_symbols.end()) return false;
        std::vector<std::string> refs;
        collect_alias_names(collect_alias_names, current->target, current->type_params, refs);
        for (const std::string& ref : refs) {
          const ast::TypeAliasDecl* next = resolve_visible_alias(ref, symbol->second.unit);
          if (next != nullptr && reaches_start(next)) return true;
        }
        return false;
      };
      std::vector<std::string> refs;
      collect_alias_names(collect_alias_names, start.declaration->target,
                          start.declaration->type_params, refs);
      bool recursive = false;
      for (const std::string& ref : refs) {
        const ast::TypeAliasDecl* next = resolve_visible_alias(ref, start.unit);
        if (next != nullptr && reaches_start(next)) {
          recursive = true;
          break;
        }
      }
      if (!recursive) continue;
      error(start.declaration->span, DiagId::RecursiveTypeAlias,
            "recursive type alias '" + alias_name + "'");
      recursive_aliases_.insert(start.declaration);
    }
  }
}

void HirBuilder::check_type_name_conflicts() {
  for (const auto& [name, symbols] : aliases_) {
    const auto found = type_symbols_.find(interner_.intern(name));
    if (found == type_symbols_.end()) continue;
    for (const AliasSymbol& alias : symbols) {
      for (const TypeSymbol& type : found->second) {
        if (type.unit != alias.unit) continue;
        error(alias.declaration->span, DiagId::SemaDuplicateName,
              "type '" + name + "' is declared more than once in the same unit");
        break;
      }
    }
  }
}

}  // namespace muc
