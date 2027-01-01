// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      extern/export variables, method resolution, and extension bookkeeping
// not:       alias expansion and generic instantiation
// pass:      sema → hir
// concept:   symbol lookup

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"
#include "hir/builder/infer_shared.hpp"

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

bool HirBuilder::check_shadowing_identifier(InternedString name, Span span,
                                            std::string_view kind) {
  if (name.valid() &&
      (interner_.view(name) == "Elements" || interner_.view(name) == "type_info")) {
    error(span, DiagId::SemaDuplicateName,
          "'" + std::string(interner_.view(name)) +
              "' is a built-in identifier and cannot be declared as " + std::string(kind));
    return false;
  }
  return true;
}

void HirBuilder::declare_extern_vars() {
  
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::ExternVarDecl* declaration : programs_[unit]->extern_vars) {
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      bool duplicate = false;
      if (const auto found = extern_vars_.find(declaration->name);
          found != extern_vars_.end()) {
        for (const ExternVarSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_ ||
              (symbol.visibility != ast::Visibility::Private &&
               visibility != ast::Visibility::Private)) {
            duplicate = true;
          }
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate extern variable '" +
                  std::string(interner_.view(declaration->name)) + "'");
        continue;
      }
      const TypeId type = declaration->type != nullptr ? lower_type(*declaration->type)
              : types_.error_type();
      if (!types_.is_error(type) && !c_abi_compatible(type)) {
        if (type_contains_safe_function_pointer(type)) {
          error(declaration->span, DiagId::CAbiType,
                "extern variable type is not C-compatible: C function pointer types must "
                "be declared 'unsafe (...)' (S17.3.R01.8)");
        } else {
          error(declaration->span, DiagId::SemaTypeMismatch,
                "extern variable type is not C-compatible");
        }
      }
      extern_vars_[declaration->name].push_back(
          {type, current_unit_, visibility, declaration->name});
    }
  }
}

void HirBuilder::declare_export_vars() {
  
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::ExportVarDecl* declaration : programs_[unit]->export_vars) {
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      bool duplicate = false;
      if (const auto found = extern_vars_.find(declaration->name);
          found != extern_vars_.end()) {
        for (const ExternVarSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_ ||
              (symbol.visibility != ast::Visibility::Private &&
               visibility != ast::Visibility::Private)) {
            duplicate = true;
          }
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate global variable '" +
                  std::string(interner_.view(declaration->name)) + "'");
        continue;
      }
      const TypeId type = declaration->type != nullptr ? lower_type(*declaration->type)
              : types_.error_type();
      if (!types_.is_error(type) && !c_abi_compatible(type)) {
        if (type_contains_safe_function_pointer(type)) {
          error(declaration->span, DiagId::CAbiType,
                "export variable type is not C-compatible: C function pointer types must "
                "be declared 'unsafe (...)' (S17.3.R01.8)");
        } else {
          error(declaration->span, DiagId::SemaTypeMismatch,
                "export variable type is not C-compatible");
        }
      }
      extern_vars_[declaration->name].push_back(
          {type, current_unit_, visibility, declaration->name});
      hir::DefinedGlobal global;
      global.name = declaration->name;
      global.type = type;
      if (declaration->initializer != nullptr) {
        const ast::Expr& init = *declaration->initializer;
        const auto value = eval_const_expression(init);
        if (!value.has_value()) {
          error(init.span, DiagId::SemaUnsupported,
                "export variable initializer must be a constant expression");
        } else {
          switch (value->kind) {
            case ConstValue::Kind::Integer:
              global.initializer.kind = hir::GlobalInitializer::Kind::Integer;
              global.initializer.bits = static_cast<std::uint64_t>(value->integer);
              break;
            case ConstValue::Kind::Float: {
              std::uint64_t bits = 0;
              std::memcpy(&bits, &value->floating, sizeof(bits));
              global.initializer.kind = hir::GlobalInitializer::Kind::Float;
              global.initializer.bits = bits;
              break;
            }
            case ConstValue::Kind::Bool:
              global.initializer.kind = hir::GlobalInitializer::Kind::Bool;
              global.initializer.bits = value->integer != 0 ? 1 : 0;
              break;
            case ConstValue::Kind::Null:
              global.initializer.kind = hir::GlobalInitializer::Kind::Null;
              break;
          }
        }
      }
      unit_.defined_globals.push_back(global);
    }
  }
}

InternedString HirBuilder::unit_global_symbol(std::uint32_t unit, InternedString name) {
  return interner_.intern("__mug_u" + std::to_string(unit) + "_" +
                          std::string(interner_.view(name)));
}

std::optional<HirBuilder::ExternVarRef> HirBuilder::find_extern_var(InternedString name,
                                                                  Span span,
                                                                  bool report_ambiguous) {
  const auto found = extern_vars_.find(name);
  if (found == extern_vars_.end()) return std::nullopt;
  std::optional<ExternVarRef> result;
  for (const ExternVarSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    if (result.has_value()) {
      if (result->symbol != symbol.symbol) {
        if (report_ambiguous) {
          error(span, DiagId::SemaAmbiguous,
                "ambiguous global variable '" + std::string(interner_.view(name)) + "'");
        }
        return std::nullopt;
      }
      continue;
    }
    result = ExternVarRef{symbol.type, symbol.symbol, symbol.is_runtime_object,
                          symbol.is_const_object};
  }
  return result;
}

std::optional<HirBuilder::ExternVarRef> HirBuilder::find_extern_var_in_unit(
    std::uint32_t unit, InternedString name) const {
  const auto found = extern_vars_.find(name);
  if (found == extern_vars_.end()) return std::nullopt;
  for (const ExternVarSymbol& symbol : found->second) {
    if (symbol.unit != unit) continue;
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    return ExternVarRef{symbol.type, symbol.symbol, symbol.is_runtime_object,
                        symbol.is_const_object};
  }
  return std::nullopt;
}

bool HirBuilder::unit_imported(std::uint32_t unit) const {
  if (unit == current_unit_) return true;
  for (std::size_t used : uses_[current_unit_]) {
    if (used == unit) return true;
  }
  return false;
}

bool HirBuilder::same_constraint_list(
    const std::vector<ast::ConstraintExpr*>& left,
    const std::vector<ast::ConstraintExpr*>& right) const {
  if (left.size() != right.size()) return false;
  for (std::size_t i = 0; i < left.size(); ++i) {
    const ast::ConstraintExpr* l = left[i];
    const ast::ConstraintExpr* r = right[i];
    if ((l == nullptr) != (r == nullptr)) return false;
    if (l == nullptr) continue;
    if (sources_.text(l->span) != sources_.text(r->span)) return false;
  }
  return true;
}

bool HirBuilder::same_value_param_shape(const std::vector<bool>& left,
                                        const std::vector<bool>& right) const {
  const std::size_t count = std::max(left.size(), right.size());
  for (std::size_t i = 0; i < count; ++i) {
    const bool l = i < left.size() && left[i];
    const bool r = i < right.size() && right[i];
    if (l != r) return false;
  }
  return true;
}

bool HirBuilder::same_outer_constraint_list(
    const std::vector<std::pair<InternedString, ast::ConstraintExpr*>>& left,
    const std::vector<std::pair<InternedString, ast::ConstraintExpr*>>& right) const {
  if (left.size() != right.size()) return false;
  for (std::size_t i = 0; i < left.size(); ++i) {
    if (left[i].first != right[i].first) return false;
    const ast::ConstraintExpr* l = left[i].second;
    const ast::ConstraintExpr* r = right[i].second;
    if ((l == nullptr) != (r == nullptr)) return false;
    if (l == nullptr) continue;
    if (sources_.text(l->span) != sources_.text(r->span)) return false;
  }
  return true;
}

std::string HirBuilder::outer_where_key(
    const std::vector<std::pair<InternedString, ast::ConstraintExpr*>>& constraints) const {
  std::string key;
  for (const auto& [param, constraint] : constraints) {
    if (constraint == nullptr) continue;
    key += std::string(interner_.view(param));
    key += ':';
    key += std::string(sources_.text(constraint->span));
    key += ';';
  }
  return key;
}

bool HirBuilder::func_has_where(const ast::FuncDecl& declaration) const {
  if (!declaration.outer_constraints.empty()) return true;
  for (const ast::ConstraintExpr* constraint : declaration.type_constraints) {
    if (constraint != nullptr) return true;
  }
  return false;
}

bool HirBuilder::generic_constraints_satisfied(
    const std::vector<InternedString>& params,
    const std::vector<ast::ConstraintExpr*>& constraints,
    const std::vector<bool>& value_flags, const std::vector<TypeId>& type_args,
    const std::vector<std::int64_t>& value_args, std::uint32_t unit) {
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  const auto saved_consumer = conformance_consumer_override_;
  current_unit_ = unit;
  conformance_consumer_override_ = saved_unit;
  type_bindings_.clear();
  std::vector<TypeId> param_types(params.size(), TypeId{});
  {
    std::size_t type_index = 0;
    std::size_t value_index = 0;
    for (std::size_t i = 0; i < params.size(); ++i) {
      const bool is_value = i < value_flags.size() && value_flags[i];
      if (is_value) {
        if (value_index < value_args.size()) ++value_index;
        continue;
      }
      if (type_index < type_args.size()) {
        param_types[i] = type_args[type_index];
        type_bindings_[params[i]] = type_args[type_index];
      }
      ++type_index;
    }
  }
  bool ok = true;
  for (std::size_t i = 0; i < params.size(); ++i) {
    const bool is_value = i < value_flags.size() && value_flags[i];
    if (is_value) continue;
    if (!types_.valid(param_types[i]) || types_.is_error(param_types[i])) continue;
    // Every type parameter implicitly requires a storable type (10 S10.3.R01).
    if (!type_is_storable(param_types[i])) {
      ok = false;
      break;
    }
    if (i >= constraints.size() || constraints[i] == nullptr) continue;
    if (evaluate_constraint(param_types[i], *constraints[i]) ==
        ConstraintOutcome::Unsatisfied) {
      ok = false;
      break;
    }
  }
  current_unit_ = saved_unit;
  type_bindings_ = saved_bindings;
  conformance_consumer_override_ = saved_consumer;
  return ok;
}

const HirBuilder::GenericDecl& HirBuilder::select_generic_class(
    const std::vector<GenericDecl>& candidates, const std::vector<TypeId>& type_args,
    const std::vector<std::int64_t>& value_args, Span) {
  for (const GenericDecl& candidate : candidates) {
    if (candidate.declaration == nullptr) continue;
    const ast::StructDecl& d = *candidate.declaration;
    if (generic_constraints_satisfied(d.type_params, d.type_constraints,
                                      d.value_params, type_args, value_args,
                                      candidate.unit)) {
      return candidate;
    }
  }
  return candidates.front();
}

const HirBuilder::GenericVariantDecl& HirBuilder::select_generic_variant(
    const std::vector<GenericVariantDecl>& candidates,
    const std::vector<TypeId>& type_args, Span) {
  for (const GenericVariantDecl& candidate : candidates) {
    if (candidate.declaration == nullptr) continue;
    const ast::VariantDecl& d = *candidate.declaration;
    if (generic_constraints_satisfied(d.type_params, d.type_constraints, {},
                                      type_args, {}, candidate.unit)) {
      return candidate;
    }
  }
  return candidates.front();
}

const HirBuilder::GenericUnionDecl& HirBuilder::select_generic_union(
    const std::vector<GenericUnionDecl>& candidates,
    const std::vector<TypeId>& type_args,
    const std::vector<std::int64_t>& value_args, Span) {
  for (const GenericUnionDecl& candidate : candidates) {
    if (candidate.declaration == nullptr) continue;
    const ast::UnionDecl& d = *candidate.declaration;
    if (generic_constraints_satisfied(d.type_params, d.type_constraints,
                                      d.value_params, type_args, value_args,
                                      candidate.unit)) {
      return candidate;
    }
  }
  return candidates.front();
}

const HirBuilder::GenericInterfaceDecl& HirBuilder::select_generic_interface(
    const std::vector<GenericInterfaceDecl>& candidates,
    const std::vector<TypeId>& type_args,
    const std::vector<std::int64_t>& value_args, Span) {
  for (const GenericInterfaceDecl& candidate : candidates) {
    if (candidate.declaration == nullptr) continue;
    const ast::InterfaceDecl& d = *candidate.declaration;
    if (generic_constraints_satisfied(d.type_params, d.type_constraints,
                                      d.value_params, type_args, value_args,
                                      candidate.unit)) {
      return candidate;
    }
  }
  return candidates.front();
}

void HirBuilder::register_method_constraints(
    FuncId id,
    const std::vector<std::pair<InternedString, ast::ConstraintExpr*>>& outer_constraints,
    std::uint32_t unit,
    const std::vector<std::pair<InternedString, TypeId>>& bindings) {
  if (!id.valid()) return;
  method_outer_keys_[id.value()] = outer_where_key(outer_constraints);
  if (outer_constraints.empty()) return;
  MethodConstraintCheck check;
  check.unit = unit;
  check.bindings = bindings;
  for (const auto& [param, constraint] : outer_constraints) {
    if (constraint == nullptr) continue;
    check.constraints.emplace_back(param, constraint);
  }
  if (!check.constraints.empty()) method_constraints_[id.value()] = std::move(check);
}

bool HirBuilder::method_constraints_hold(FuncId id, std::string* unmet) {
  const auto found = method_constraints_.find(id.value());
  if (found == method_constraints_.end()) return true;
  const MethodConstraintCheck& check = found->second;
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  const auto saved_consumer = conformance_consumer_override_;
  current_unit_ = check.unit;
  type_bindings_.clear();
  for (const auto& [name, type] : check.bindings) type_bindings_[name] = type;
  conformance_consumer_override_ = saved_unit;
  bool ok = true;
  for (const auto& [param, constraint] : check.constraints) {
    TypeId actual{};
    for (const auto& [name, type] : check.bindings) {
      if (name == param) { actual = type; break; }
    }
    if (!types_.valid(actual)) {
      ok = false;
      if (unmet != nullptr) {
        *unmet = "requires 'where " + std::string(interner_.view(param)) + ": " +
                 std::string(sources_.text(constraint->span)) +
                 "' (unbound type parameter)";
      }
      break;
    }
    if (evaluate_constraint(actual, *constraint) == ConstraintOutcome::Unsatisfied) {
      ok = false;
      if (unmet != nullptr) {
        *unmet = "requires 'where " + std::string(interner_.view(param)) + ": " +
                 std::string(sources_.text(constraint->span)) + "'";
      }
      break;
    }
  }
  current_unit_ = saved_unit;
  type_bindings_ = saved_bindings;
  conformance_consumer_override_ = saved_consumer;
  return ok;
}

bool HirBuilder::outer_constraints_hold(
    const ast::FuncDecl& declaration, std::uint32_t unit,
    const std::vector<std::pair<InternedString, TypeId>>& bindings,
    std::string* unmet) {
  if (declaration.outer_constraints.empty()) return true;
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  const auto saved_consumer = conformance_consumer_override_;
  current_unit_ = unit;
  type_bindings_.clear();
  for (const auto& [name, type] : bindings) type_bindings_[name] = type;
  conformance_consumer_override_ = saved_unit;
  bool ok = true;
  for (const auto& [param, constraint] : declaration.outer_constraints) {
    if (constraint == nullptr) continue;
    TypeId actual{};
    for (const auto& [name, type] : bindings) {
      if (name == param) { actual = type; break; }
    }
    if (!types_.valid(actual)) {
      ok = false;
      if (unmet != nullptr) {
        *unmet = "requires 'where " + std::string(interner_.view(param)) + ": " +
                 std::string(sources_.text(constraint->span)) +
                 "' (unbound type parameter)";
      }
      break;
    }
    if (evaluate_constraint(actual, *constraint) == ConstraintOutcome::Unsatisfied) {
      ok = false;
      if (unmet != nullptr) {
        *unmet = "requires 'where " + std::string(interner_.view(param)) + ": " +
                 std::string(sources_.text(constraint->span)) + "'";
      }
      break;
    }
  }
  current_unit_ = saved_unit;
  type_bindings_ = saved_bindings;
  conformance_consumer_override_ = saved_consumer;
  return ok;
}

bool HirBuilder::method_visible(std::uint64_t key) const {
  const auto found = extension_method_units_.find(key);
  if (found == extension_method_units_.end()) return true;
  const auto primary = method_ids_.find(key);
  if (primary == method_ids_.end()) return false;
  // Extension methods follow their declaration's effective visibility.
  return extension_func_visible(primary->second, found->second);
}

HirBuilder::MethodResolution HirBuilder::resolve_method(TypeId owner, InternedString name) {
  const TypeId base_owner = types_.unqualified(owner);
  ensure_interface_extensions(base_owner, name);
  const std::uint64_t key = method_key(base_owner, name);
  // A move method on a copyable value can be called through a const view: the receiver is
  // copied and the const source is not modified. A move-only value cannot be consumed.
  const auto callable_on_const = [&](FuncId id) {
    const hir::HirFunction& function = unit_.function(id);
    if (function.is_const_method) return true;
    if (!function.is_move_method) return false;
    std::unordered_set<std::uint32_t> seen;
    return type_copyable(base_owner, seen);
  };
  MethodResolution resolution;
  bool hidden_default = false;
  std::uint32_t hidden_default_unit = 0;
  std::string constraint_message;
  const auto consider = [&](FuncId id) {
    if (default_method_sources_.contains(id.value()) && !default_method_visible(id)) {
      if (!hidden_default) {
        hidden_default = true;
        hidden_default_unit = default_method_sources_.at(id.value()).unit;
      }
      return false;
    }
    std::string unmet;
    if (!method_constraints_hold(id, &unmet)) {
      if (constraint_message.empty()) constraint_message = unmet;
      return false;
    }
    if (types_.is_const(owner) && !callable_on_const(id)) return false;
    return true;
  };
  const auto primary = method_ids_.find(key);
  if (primary != method_ids_.end() && !is_extension_method(key)) {
    // Declared member methods may overload; a const view filters out candidates that
    // would consume it (non-const methods on a move-only receiver).
    std::vector<FuncId> viable;
    if (consider(primary->second)) viable.push_back(primary->second);
    if (const auto extras = extra_extension_methods_.find(key);
        extras != extra_extension_methods_.end()) {
      for (const ExtensionMethodInstance& candidate : extras->second) {
        if (consider(candidate.id)) viable.push_back(candidate.id);
      }
    }
    std::vector<FuncId> collapsed;
    for (FuncId candidate : viable) {
      bool same_group = false;
      for (FuncId kept : collapsed) {
        if (same_mulan_signature(unit_.function(kept), unit_.function(candidate))) {
          same_group = true;
          break;
        }
      }
      if (same_group) continue;
      // Within a same-signature group, prefer the first constrained member in source
      // order; an unconstrained declaration is only a fallback when no constrained
      // member is viable.
      bool candidate_constrained = !method_outer_keys_[candidate.value()].empty();
      if (!candidate_constrained) {
        for (FuncId later : viable) {
          if (same_mulan_signature(unit_.function(candidate), unit_.function(later)) &&
              !method_outer_keys_[later.value()].empty() &&
              std::find(collapsed.begin(), collapsed.end(), later) == collapsed.end() &&
              std::find(viable.begin(), viable.end(), later) != viable.end()) {
            // A constrained later candidate that is viable wins over the fallback.
            candidate = later;
            break;
          }
        }
      }
      collapsed.push_back(candidate);
    }
    if (collapsed.size() == 1) {
      resolution.id = collapsed.front();
      resolution.found = true;
    } else if (collapsed.size() > 1) {
      resolution.overloads = std::move(collapsed);
    } else if (!constraint_message.empty()) {
      resolution.constraint_violation = true;
      resolution.constraint_message = constraint_message;
    } else if (hidden_default) {
      resolution.has_invisible = true;
      resolution.invisible_unit = hidden_default_unit;
    } else {
      resolution.const_violation = true;
    }
    return resolution;
  }
  bool hidden_private = false;
  const auto extension_candidate_visible = [&](FuncId id, std::uint32_t fallback_unit,
                                               std::uint32_t& hidden_unit) {
    const auto source = default_method_sources_.find(id.value());
    if (source != default_method_sources_.end()) {
      if (default_method_visible(id)) return true;
      hidden_unit = source->second.unit;
      return false;
    }
    if (extension_func_visible(id, fallback_unit)) return true;
    const auto visibility = extension_func_visibility_.find(id.value());
    if (visibility != extension_func_visibility_.end() &&
        visibility->second == ast::Visibility::Private) {
      hidden_private = true;
    }
    hidden_unit = fallback_unit;
    return false;
  };
  std::vector<std::pair<FuncId, std::uint32_t>> visible;
  const auto constraint_ok = [&](FuncId id) {
    std::string unmet;
    if (method_constraints_hold(id, &unmet)) return true;
    if (constraint_message.empty()) constraint_message = unmet;
    return false;
  };
  if (primary != method_ids_.end()) {
    const std::uint32_t unit = extension_method_units_.at(key);
    std::uint32_t hidden_unit = unit;
    if (extension_candidate_visible(primary->second, unit, hidden_unit)) {
      if (constraint_ok(primary->second)) visible.emplace_back(primary->second, unit);
    } else {
      resolution.has_invisible = true;
      resolution.invisible_private = hidden_private;
      resolution.invisible_unit = hidden_unit;
    }
  }
  if (const auto extras = extra_extension_methods_.find(key);
      extras != extra_extension_methods_.end()) {
    for (const ExtensionMethodInstance& candidate : extras->second) {
      std::uint32_t hidden_unit = candidate.unit;
      if (extension_candidate_visible(candidate.id, candidate.unit, hidden_unit)) {
        if (constraint_ok(candidate.id)) visible.emplace_back(candidate.id, candidate.unit);
      } else if (!resolution.has_invisible) {
        resolution.has_invisible = true;
        resolution.invisible_private = hidden_private;
        resolution.invisible_unit = hidden_unit;
      }
    }
  }
  std::vector<FuncId> collapsed;
  for (std::size_t i = 0; i < visible.size(); ++i) {
    const auto [candidate, unit] = visible[i];
    bool same_group = false;
    for (FuncId kept : collapsed) {
      for (const auto& [other, other_unit] : visible) {
        if (other == kept && other_unit == unit &&
            same_mulan_signature(unit_.function(kept), unit_.function(candidate))) {
          same_group = true;
          break;
        }
      }
      if (same_group) break;
    }
    if (same_group) continue;
    FuncId chosen = candidate;
    if (method_outer_keys_[candidate.value()].empty()) {
      for (const auto& [other, other_unit] : visible) {
        if (other_unit == unit &&
            !method_outer_keys_[other.value()].empty() &&
            same_mulan_signature(unit_.function(candidate), unit_.function(other)) &&
            std::find(collapsed.begin(), collapsed.end(), other) == collapsed.end()) {
          chosen = other;
          break;
        }
      }
    }
    collapsed.push_back(chosen);
  }
  if (collapsed.size() == 1) {
    resolution.id = collapsed.front();
    resolution.found = true;
  } else if (collapsed.size() > 1) {
    resolution.overloads = std::move(collapsed);
  } else if (!constraint_message.empty()) {
    resolution.constraint_violation = true;
    resolution.constraint_message = constraint_message;
  }
  if (resolution.found && types_.is_const(owner) &&
      !callable_on_const(resolution.id)) {
    resolution.found = false;
    resolution.const_violation = true;
  }
  if (resolution.found) activate_extension_method(resolution.id);
  return resolution;
}

std::optional<FuncId> HirBuilder::find_method(TypeId owner, InternedString name) {
  const MethodResolution resolution = resolve_method(owner, name);
  if (resolution.found) return resolution.id;
  return std::nullopt;
}

bool HirBuilder::function_accepts_arguments(FuncId id,
                                            const std::vector<ast::Expr*>& args,
                                            std::size_t first_param) {
  const std::vector<CallArgumentInfo> arguments = classify_call_arguments(args);
  InferQueryState infer_state;
  return match_concrete_candidate(id, first_param, args, arguments, &infer_state)
      .has_value();
}

std::optional<FuncId> HirBuilder::choose_overload(
    const std::vector<FuncId>& candidates, const std::vector<ast::Expr*>& call_args,
    std::size_t first_param, Span span, std::string_view what) {
  const std::vector<CallArgumentInfo> arguments = classify_call_arguments(call_args);
  InferQueryState infer_state;
  const auto evaluate = [&](FuncId candidate)
      -> std::optional<std::vector<std::pair<int, int>>> {
    return match_concrete_candidate(candidate, first_param, call_args, arguments,
                                    &infer_state);
  };

  std::vector<std::pair<FuncId, std::vector<std::pair<int, int>>>> viable;
  for (FuncId candidate : candidates) {
    if (auto quality = evaluate(candidate); quality.has_value()) {
      viable.emplace_back(candidate, std::move(*quality));
    }
  }
  if (viable.empty()) {
    bool ref_from_temporary = false;
    for (FuncId candidate : candidates) {
      const hir::HirFunction& function = unit_.function(candidate);
      if (function.params.size() < first_param + arguments.size()) continue;
      for (std::size_t i = 0; i < arguments.size(); ++i) {
        const hir::HirLocal& parameter =
            function.locals[function.params[first_param + i].value()];
        const bool prvalue = arguments[i].category == CallArgumentCategory::Prvalue ||
                             arguments[i].category == CallArgumentCategory::MoveArg;
        if (parameter.mode == hir::ParamMode::Ref && prvalue) {
          ref_from_temporary = true;
          break;
        }
      }
      if (ref_from_temporary) break;
    }
    if (ref_from_temporary) {
      error(span, DiagId::SemaTypeMismatch,
            "a ref argument must be an addressable lvalue; bind the value to a named local first");
    } else {
      error(span, DiagId::SemaArgumentCount,
            "no matching overload for '" + std::string(what) + "'");
    }
    return std::nullopt;
  }

  for (const auto& [id, quality] : viable) {
    bool best = true;
    for (const auto& [other_id, other_quality] : viable) {
      if (other_id.value() == id.value()) continue;
      if (!quality_dominates(quality, other_quality)) {
        best = false;
        break;
      }
    }
    if (best) return id;
  }
  error(span, DiagId::SemaAmbiguous,
        "ambiguous call to overloaded function '" + std::string(what) + "'");
  return std::nullopt;
}

bool HirBuilder::interface_signature_constraints_hold(TypeId interface_type,
                                                      const InterfaceSig& signature) {
  if (signature.declaration == nullptr ||
      signature.declaration->outer_constraints.empty()) {
    return true;
  }
  const auto found = interface_instance_bindings_.find(interface_type.value());
  if (found == interface_instance_bindings_.end()) return true;
  std::uint32_t constraint_unit = current_unit_;
  if (const auto decl = interface_instance_decls_.find(interface_type.value());
      decl != interface_instance_decls_.end()) {
    constraint_unit = decl->second.second;
  }
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_bindings = type_bindings_;
  const auto saved_consumer = conformance_consumer_override_;
  current_unit_ = constraint_unit;
  type_bindings_.clear();
  for (const auto& [name, type] : found->second) type_bindings_[name] = type;
  conformance_consumer_override_ = saved_unit;
  bool ok = true;
  for (const auto& [param, constraint] : signature.declaration->outer_constraints) {
    if (constraint == nullptr) continue;
    TypeId actual{};
    for (const auto& [name, type] : found->second) {
      if (name == param) {
        actual = type;
        break;
      }
    }
    if (!types_.valid(actual) ||
        evaluate_constraint(actual, *constraint) == ConstraintOutcome::Unsatisfied) {
      ok = false;
      break;
    }
  }
  current_unit_ = saved_unit;
  type_bindings_ = saved_bindings;
  conformance_consumer_override_ = saved_consumer;
  return ok;
}

std::optional<std::size_t> HirBuilder::choose_interface_signature(
    const std::vector<InterfaceSig>& signatures,
    const std::vector<std::size_t>& candidates,
    const std::vector<ast::Expr*>& call_args, Span span) {
  if (candidates.empty()) return std::nullopt;
  if (candidates.size() == 1) return candidates.front();
  const std::vector<CallArgumentInfo> arguments = classify_call_arguments(call_args);
  InferQueryState infer_state;
  std::vector<std::pair<std::size_t, std::vector<std::pair<int, int>>>> viable;
  for (std::size_t index : candidates) {
    const InterfaceSig& signature = signatures[index];
    std::vector<OverloadParameter> parameters;
    parameters.reserve(signature.params.size());
    for (std::size_t i = 0; i < signature.params.size(); ++i) {
      const hir::ParamMode mode =
          i < signature.param_modes.size() ? signature.param_modes[i]
                                           : hir::ParamMode::Value;
      const bool by_ref = mode == hir::ParamMode::Ref ||
                          mode == hir::ParamMode::ConstRef;
      parameters.push_back({signature.params[i], mode, by_ref});
    }
    if (auto quality =
            match_arguments_with_expected(arguments, call_args, parameters, &infer_state);
        quality.has_value()) {
      viable.emplace_back(index, std::move(*quality));
    }
  }
  const std::string_view what = interner_.view(signatures[candidates.front()].name);
  if (viable.empty()) {
    error(span, DiagId::SemaArgumentCount,
          "no matching overload for interface method '" + std::string(what) + "'");
    return std::nullopt;
  }

  for (const auto& [index, quality] : viable) {
    bool best = true;
    for (const auto& [other_index, other_quality] : viable) {
      if (other_index == index) continue;
      if (!quality_dominates(quality, other_quality)) {
        best = false;
        break;
      }
    }
    if (best) return index;
  }
  error(span, DiagId::SemaAmbiguous,
        "ambiguous call to overloaded interface method '" + std::string(what) + "'");
  return std::nullopt;
}

HirBuilder::OverloadResolution HirBuilder::resolve_function_call(
    InternedString name, const ast::CallExpr& call, Span span) {
  OverloadResolution result;
  const auto found = function_symbols_.find(name);
  if (found == function_symbols_.end()) return result;
  std::vector<FuncId> candidates;
  for (FuncId id : visible_functions(name)) {
    if (unit_.function(id).is_export) continue;
    candidates.push_back(id);
  }
  if (candidates.size() < 2) return result;
  // A same-name generic function participates only when no non-generic candidate can bind
  // the arguments; a viable non-generic candidate always wins (S06.3.R01). Leave the call
  // to the generic path instead of reporting "no matching overload" here.
  bool any_viable = false;
  for (FuncId candidate : candidates) {
    if (function_accepts_arguments(candidate, call.args)) {
      any_viable = true;
      break;
    }
  }
  if (!any_viable &&
      !find_generic_functions(std::string(interner_.view(name))).empty()) {
    return result;
  }
  result.handled = true;
  if (const auto chosen = choose_overload(candidates, call.args, 0, span,
                                          interner_.view(name));
      chosen.has_value()) {
    result.id = *chosen;
  }
  return result;
}

void HirBuilder::activate_extension_method(FuncId id) {
  if (!id.valid()) return;
  const auto found = lazy_extension_bodies_.find(id.value());
  if (found == lazy_extension_bodies_.end()) return;
  bodies_.push_back(std::move(found->second));
  lazy_extension_bodies_.erase(found);
}

std::optional<FuncId> HirBuilder::find_static_method(TypeId owner, InternedString name) {
  const std::uint64_t key = method_key(owner, name);
  const auto found = static_method_ids_.find(key);
  if (found == static_method_ids_.end()) return std::nullopt;
  const auto source = default_static_sources_.find(key);
  if (source != default_static_sources_.end() && source->second.unit != 0xFFFFFFFFu &&
      !can_see_from(current_unit_, source->second.unit, source->second.visibility)) {
    return std::nullopt;
  }
  return found->second;
}

std::optional<TypeId> HirBuilder::static_call_owner(const ast::Expr& base) {
  if (base.kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(base);
    if (const auto bound = type_bindings_.find(identifier.name);
        bound != type_bindings_.end()) {
      TypeId type = types_.unqualified(bound->second);
      if (types_.is_dynamic_interface(type)) type = types_.info(type).element;
      if (types_.is_struct(type) || types_.is_class(type) ||
          types_.is_interface(type)) {
        return type;
      }
      return std::nullopt;
    }
    const auto type = peek_type(interner_.view(identifier.name));
    if (type.has_value() &&
        (types_.is_struct(*type) || types_.is_class(*type) ||
         types_.is_interface(*type) || types_.is_enum(*type))) {
      return type;
    }
    return std::nullopt;
  }
  if (base.kind == ast::NodeKind::Field) {
    if (const auto qualified = split_qualified_name(base, base.span, false);
        qualified.has_value() && qualified->trailing.size() == 1) {
      const InternedString name = qualified->trailing[0];
      if (const auto found = type_symbols_.find(name); found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit != qualified->unit) continue;
          if (symbol.visibility == ast::Visibility::Private) continue;
          if (!can_see(symbol.unit, symbol.visibility)) continue;
          if (types_.is_struct(symbol.type) || types_.is_class(symbol.type) ||
              types_.is_interface(symbol.type) || types_.is_enum(symbol.type)) {
            return symbol.type;
          }
        }
      }
      const std::string_view alias_name = interner_.view(name);
      if (const auto alias = aliases_.find(std::string(alias_name));
          alias != aliases_.end()) {
        for (const AliasSymbol& symbol : alias->second) {
          if (symbol.unit != qualified->unit) continue;
          if (symbol.visibility == ast::Visibility::Private) continue;
          if (!can_see(symbol.unit, symbol.visibility)) continue;
          const TypeId type = expand_alias(symbol, {}, {}, base.span);
          if (types_.is_struct(type) || types_.is_class(type) ||
              types_.is_interface(type) || types_.is_enum(type)) {
            return type;
          }
        }
      }
    }
    return std::nullopt;
  }
  if (base.kind == ast::NodeKind::TypeName) {
    const auto& type_name = static_cast<const ast::TypeNameExpr&>(base);
    if (type_name.type == nullptr) return std::nullopt;
    const TypeId lowered = types_.unqualified(lower_type(*type_name.type));
    const TypeId type = types_.is_dynamic_interface(lowered)
                            ? types_.info(lowered).element
                            : lowered;
    if (types_.is_struct(type) || types_.is_class(type) || types_.is_interface(type) ||
        types_.is_enum(type)) {
      return type;
    }
  }
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::variant_type_of_base(const ast::Expr& base,
                                                       TypeId* lowered_base) {
  if (base.kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(base);
    const auto type = peek_type(interner_.view(identifier.name));
    if (type.has_value() && types_.is_variant(*type)) return type;
    return std::nullopt;
  }
  if (base.kind == ast::NodeKind::TypeName) {
    const auto& type_name = static_cast<const ast::TypeNameExpr&>(base);
    if (type_name.type == nullptr) return std::nullopt;
    const TypeId type = lower_type(*type_name.type);
    if (lowered_base != nullptr) *lowered_base = type;
    if (types_.is_variant(type)) return type;
  }
  return std::nullopt;
}

HirBuilder::GenericMethodResolution HirBuilder::resolve_generic_method_decl(
    TypeId owner, InternedString name) {
  const TypeId base_owner = types_.unqualified(owner);
  ensure_interface_extensions(base_owner, name);
  const std::uint64_t key = method_key(base_owner, name);
  GenericMethodResolution resolution;
  const auto primary = generic_methods_.find(key);
  if (primary == generic_methods_.end()) return resolution;
  if (!primary->second.is_extension) {
    resolution.candidates.push_back(primary->second);
    if (const auto extras = extra_generic_methods_.find(key);
        extras != extra_generic_methods_.end()) {
      resolution.candidates.insert(resolution.candidates.end(), extras->second.begin(),
                                   extras->second.end());
    }
    return resolution;
  }
  std::vector<const GenericMethodDecl*> visible;
  const auto consider = [&](const GenericMethodDecl& candidate) {
    if (can_see(candidate.unit,
                extension_decl_visibility_of(candidate.declaration))) {
      visible.push_back(&candidate);
    } else if (!resolution.has_invisible) {
      resolution.has_invisible = true;
      resolution.invisible_unit = candidate.unit;
    }
  };
  consider(primary->second);
  if (const auto extras = extra_generic_extension_methods_.find(key);
      extras != extra_generic_extension_methods_.end()) {
    for (const GenericMethodDecl& candidate : extras->second) consider(candidate);
  }
  for (const GenericMethodDecl* candidate : visible) {
    resolution.candidates.push_back(*candidate);
  }
  return resolution;
}
}  // namespace muc
