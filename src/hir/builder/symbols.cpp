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
  if (name.valid() && interner_.view(name) == "Elements") {
    error(span, DiagId::SemaDuplicateName,
          "'Elements' is a built-in identifier and cannot be declared as " +
              std::string(kind));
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
    if (is_value || i >= constraints.size() || constraints[i] == nullptr) continue;
    if (!types_.valid(param_types[i]) || types_.is_error(param_types[i])) continue;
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

std::vector<HirBuilder::CallArgumentInfo> HirBuilder::classify_call_arguments(
    const std::vector<ast::Expr*>& args) {
  std::vector<CallArgumentInfo> arguments;
  arguments.reserve(args.size());
  const auto enum_member_type = [&](const ast::Expr& expression) -> std::optional<TypeId> {
    if (expression.kind != ast::NodeKind::Field) return std::nullopt;
    const auto& field = static_cast<const ast::FieldExpr&>(expression);
    if (field.arrow || field.base == nullptr ||
        field.base->kind != ast::NodeKind::Identifier) {
      return std::nullopt;
    }
    const auto& base_name = static_cast<const ast::IdentifierExpr&>(*field.base).name;
    const auto type = peek_type(interner_.view(base_name));
    if (!type.has_value() || !types_.is_enum(*type)) return std::nullopt;
    return type;
  };
  for (const ast::Expr* argument : args) {
    CallArgumentInfo info;
    if (argument != nullptr && argument->kind == ast::NodeKind::LambdaExpr) {
      info.is_lambda = true;
    }
    if (const ast::Expr* move = unwrap_move_expr(argument); move != nullptr) {
      info.category = CallArgumentCategory::MoveArg;
      const ast::Expr* operand = static_cast<const ast::UnaryExpr*>(move)->operand;
      if (operand != nullptr) {
        if (const auto type = guess_expr_type(*operand); type.has_value()) {
          info.type = *type;
          info.has_type = true;
        }
      }
    } else if (const auto enum_type = enum_member_type(*argument);
               enum_type.has_value()) {
      // Enum members are constants, not addressable places; do not probe resolve_place
      // (it reports the const-assignment error during overload ranking).
      info.category = CallArgumentCategory::Prvalue;
      info.type = *enum_type;
      info.has_type = true;
    } else if (argument != nullptr && argument->kind == ast::NodeKind::Index &&
               [&]() {
                 const auto& index_expr = static_cast<const ast::IndexExpr&>(*argument);
                 if (!index_expr.extra_indices.empty()) return false;
                 const auto base = guess_expr_type(*index_expr.base);
                 return base.has_value() &&
                        is_string_type(types_.unqualified(*base));
               }()) {
      // `String[i]` is an immutable byte read (a prvalue), never an assignable place;
      // classifying it must not call resolve_place (which reports the const-assignment
      // diagnostic and builds subscript expressions as a side effect).
      info.category = CallArgumentCategory::Prvalue;
      info.type = types_.byte_type();
      info.has_type = true;
    } else if (place_capable_expr(*argument)) {
      const bool is_const = guess_place_is_const(*argument);
      info.category = is_const ? CallArgumentCategory::ConstLvalue
                               : CallArgumentCategory::MutableLvalue;
      if (const auto type = guess_expr_type(*argument); type.has_value()) {
        info.type = *type;
        info.has_type = true;
      }
    } else if (const auto type = guess_expr_type(*argument); type.has_value()) {
      info.type = *type;
      info.has_type = true;
    }
    if (argument != nullptr) {
      const ast::Expr* literal = argument;
      while (literal != nullptr && literal->kind == ast::NodeKind::Paren) {
        literal = static_cast<const ast::ParenExpr*>(literal)->inner;
      }
      bool negative = false;
      if (literal != nullptr && literal->kind == ast::NodeKind::Unary &&
          static_cast<const ast::UnaryExpr*>(literal)->op == ast::UnaryOp::Negate) {
        negative = true;
        literal = static_cast<const ast::UnaryExpr*>(literal)->operand;
        while (literal != nullptr && literal->kind == ast::NodeKind::Paren) {
          literal = static_cast<const ast::ParenExpr*>(literal)->inner;
        }
      }
      if (literal != nullptr && literal->kind == ast::NodeKind::IntLiteral) {
        const auto& value = static_cast<const ast::IntLiteral&>(*literal);
        if (value.suffix == IntSuffix::None) {
          info.unsuffixed_integer = true;
          info.negative_literal = negative;
          info.integer_magnitude = value.value;
        }
      }
    }
    if (argument != nullptr && !info.has_type && !info.is_lambda &&
        !info.unsuffixed_integer) {
      const ast::Expr* bare = argument;
      while (bare != nullptr && bare->kind == ast::NodeKind::Paren) {
        bare = static_cast<const ast::ParenExpr*>(bare)->inner;
      }
      if (bare != nullptr && bare->kind == ast::NodeKind::Identifier) {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(*bare);
        if (interner_.view(identifier.name) == "None" &&
            !guess_expr_type(*bare).has_value()) {
          info.bare_alternative = identifier.name;
          info.bare_arity = 0;
        }
      } else if (bare != nullptr && bare->kind == ast::NodeKind::Call) {
        const auto& call = static_cast<const ast::CallExpr&>(*bare);
        if (call.callee != nullptr && call.callee->kind == ast::NodeKind::Identifier &&
            !guess_expr_type(*bare).has_value()) {
          const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
          const std::string_view name = interner_.view(callee.name);
          if (name == "Some" || name == "Ok" || name == "Err") {
            info.bare_alternative = callee.name;
            info.bare_arity = call.args.size();
          }
        }
      }
    }
    arguments.push_back(info);
  }
  return arguments;
}

std::optional<int> HirBuilder::argument_mode_rank(CallArgumentCategory category,
                                                  hir::ParamMode mode) {
  // Feasibility follows S06.3.R01.3 (Mulan place rules); the returned code is only used by
  // quality_dominates for C++ reference-binding tie-breaks.
  switch (category) {
    case CallArgumentCategory::MutableLvalue:
      if (mode == hir::ParamMode::Ref) return 2;
      if (mode == hir::ParamMode::ConstRef) return 1;
      if (mode == hir::ParamMode::Value || mode == hir::ParamMode::Const) return 0;
      return std::nullopt;
    case CallArgumentCategory::ConstLvalue:
      if (mode == hir::ParamMode::ConstRef) return 1;
      if (mode == hir::ParamMode::Value || mode == hir::ParamMode::Const) return 0;
      return std::nullopt;
    case CallArgumentCategory::Prvalue:
    case CallArgumentCategory::MoveArg:
      if (mode == hir::ParamMode::Move) return 3;
      if (mode == hir::ParamMode::Value || mode == hir::ParamMode::Const) return 0;
      return std::nullopt;
  }
  return std::nullopt;
}

bool HirBuilder::quality_dominates(const std::vector<std::pair<int, int>>& left,
                                   const std::vector<std::pair<int, int>>& right) {
  // S06.3.R01.3-4 (C++ overload resolution): compare conversion sequences first; within the
  // same conversion rank, reference bindings only beat other reference bindings
  // (`ref` > `const ref`, `move` > `const ref`). By-value versus any reference mode is a
  // tie and therefore ambiguous.
  const auto mode_compare = [](int l, int r) -> int {
    if (l == r) return 0;
    const int by_value = 0;
    if (l == by_value || r == by_value) return 0;
    if (l == 2 && r == 1) return 1;   // ref > const ref
    if (l == 1 && r == 2) return -1;
    if (l == 3 && r == 1) return 1;   // move > const ref
    if (l == 1 && r == 3) return -1;
    return 0;
  };
  bool strictly_better = false;
  const std::size_t common = std::min(left.size(), right.size());
  for (std::size_t i = 0; i < common; ++i) {
    if (left[i].first < right[i].first) return false;
    if (left[i].first > right[i].first) {
      strictly_better = true;
      continue;
    }
    const int cmp = mode_compare(left[i].second, right[i].second);
    if (cmp < 0) return false;
    if (cmp > 0) strictly_better = true;
  }
  return strictly_better;
}

std::optional<std::vector<std::pair<int, int>>> HirBuilder::rank_call_arguments(
    const std::vector<CallArgumentInfo>& arguments,
    const std::vector<OverloadParameter>& parameters) const {
  if (parameters.size() != arguments.size()) return std::nullopt;
  std::vector<std::pair<int, int>> quality;
  quality.reserve(arguments.size());
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    const TypeId referent = parameters[i].type;
    if (arguments[i].bare_alternative.valid()) {
      // A bare alternative only fits a variant parameter that declares that alternative
      // with the same payload arity (10 S10.3.R11 / 06 S06.3).
      const TypeId target = types_.unqualified(referent);
      const auto alternative =
          variant_alt(target, interner_.view(arguments[i].bare_alternative));
      if (!alternative.has_value()) return std::nullopt;
      const TypeInfo& target_info = types_.info(target);
      if (*alternative >= target_info.alternatives.size() ||
          target_info.alternatives[*alternative].payload.size() !=
              arguments[i].bare_arity) {
        return std::nullopt;
      }
      const std::optional<int> mode_rank =
          argument_mode_rank(arguments[i].category, parameters[i].mode);
      if (!mode_rank.has_value()) return std::nullopt;
      quality.emplace_back(1, *mode_rank);
      continue;
    }
    if (arguments[i].is_lambda && !types_.is_function_pointer(referent) &&
        !types_.is_delegate(referent)) {
      return std::nullopt;
    }
    bool literal_adapts = false;
    if (arguments[i].unsuffixed_integer) {
      const TypeId target = types_.unqualified(referent);
      if (types_.is_integer(target)) {
        if (arguments[i].negative_literal) {
          if (types_.is_signed_integer(target)) {
            const std::uint32_t bits = types_.info(target).bits;
            const std::uint64_t magnitude =
                bits >= 64 ? (std::uint64_t{1} << 63)
                           : (std::uint64_t{1} << (bits - 1));
            literal_adapts = arguments[i].integer_magnitude <= magnitude;
          }
        } else {
          literal_adapts =
              types_.integer_fits(target, arguments[i].integer_magnitude);
        }
      } else if (types_.kind(target) == TypeKind::Byte) {
        literal_adapts = !arguments[i].negative_literal &&
                         arguments[i].integer_magnitude <= 0xFFu;
      }
    }
    const bool exact = literal_adapts ||
                       (arguments[i].has_type &&
                        types_.unqualified(arguments[i].type) ==
                            types_.unqualified(referent));
    const bool pointer_binding =
        parameters[i].is_ref &&
        arguments[i].category != CallArgumentCategory::Prvalue;
    // An unknown argument type must not outrank a determined conversion; 0 is the lowest
    // viable rank for a converted argument (2 = exact, 1 = literal adaptation/widening).
    int conversion_rank = 0;
    if (literal_adapts) {
      // Prefer the unsuffixed literal's own integer type (int, then long) over an
      // adapted target; widening/context adaptation ranks below an exact match
      // (S06.3.R01.2, S01.4.R03).
      const TypeId target = types_.unqualified(referent);
      TypeId natural = types_.error_type();
      const std::uint64_t magnitude = arguments[i].integer_magnitude;
      if (arguments[i].negative_literal) {
        if (magnitude <= 2147483648ull) {
          natural = types_.int_type();
        } else if (magnitude <= 9223372036854775808ull) {
          natural = types_.long_type();
        }
      } else {
        if (magnitude <= 2147483647ull) {
          natural = types_.int_type();
        } else if (magnitude <= 9223372036854775807ull) {
          natural = types_.long_type();
        }
      }
      conversion_rank = (!natural.valid() || target != natural) ? 1 : 2;
    } else if (arguments[i].has_type && !exact) {
      if (parameters[i].mode == hir::ParamMode::ConstRef &&
          arguments[i].category != CallArgumentCategory::Prvalue &&
          arguments[i].category != CallArgumentCategory::MoveArg &&
          can_implicitly_convert(arguments[i].type, referent)) {
        // A const ref parameter accepts an implicitly converted lvalue through a
        // call-lifetime temporary.
        conversion_rank = 0;
      } else if (pointer_binding || types_.implicitly_convertible(arguments[i].type, referent)) {
        if (!types_.implicitly_convertible(arguments[i].type, referent) || pointer_binding) {
          return std::nullopt;
        }
        conversion_rank = 1;
      } else if (!parameters[i].is_ref &&
                 can_implicitly_convert(arguments[i].type, referent)) {
        conversion_rank = 0;
      } else {
        return std::nullopt;
      }
    } else if (exact) {
      conversion_rank = 2;
    }
    const std::optional<int> mode_rank =
        argument_mode_rank(arguments[i].category, parameters[i].mode);
    if (!mode_rank.has_value()) return std::nullopt;
    quality.emplace_back(conversion_rank, *mode_rank);
  }
  return quality;
}

std::optional<std::vector<std::pair<int, int>>> HirBuilder::rank_candidate(
    FuncId id, std::size_t first_param,
    const std::vector<CallArgumentInfo>& arguments) const {
  if (!id.valid()) return std::nullopt;
  const hir::HirFunction& function = unit_.function(id);
  if (function.params.size() < first_param) return std::nullopt;
  const std::size_t fixed = function.params.size() - first_param;
  if (arguments.size() < fixed) {
    const auto defaults = parameter_defaults_.find(id.value());
    if (defaults == parameter_defaults_.end() ||
        defaults->second.size() != function.params.size()) {
      return std::nullopt;
    }
    for (std::size_t i = first_param + arguments.size(); i < function.params.size(); ++i) {
      if (defaults->second[i].expr == nullptr) return std::nullopt;
    }
  } else if (arguments.size() > fixed && !function.is_variadic) {
    return std::nullopt;
  }
  // Only fixed parameters are ranked; a variadic tail accepts the remaining arguments.
  const std::size_t ranked = std::min(arguments.size(), fixed);
  std::vector<OverloadParameter> parameters;
  parameters.reserve(ranked);
  for (std::size_t i = 0; i < ranked; ++i) {
    const hir::HirLocal& parameter =
        function.locals[function.params[first_param + i].value()];
    const TypeId referent = parameter.is_ref && types_.is_pointer(parameter.type)
                                ? types_.info(parameter.type).element
                                : parameter.type;
    parameters.push_back({referent, parameter.mode, parameter.is_ref});
  }
  const std::vector<CallArgumentInfo> ranked_arguments(arguments.begin(),
                                                       arguments.begin() + ranked);
  return rank_call_arguments(ranked_arguments, parameters);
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
        if ((parameter.mode == hir::ParamMode::Ref ||
             parameter.mode == hir::ParamMode::ConstRef) &&
            prvalue) {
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
  for (const FunctionSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    if (!symbol.id.valid() || symbol.id.value() >= unit_.functions.size()) continue;
    const hir::HirFunction& function = unit_.function(symbol.id);
    if (function.is_extern || function.is_export) continue;
    candidates.push_back(symbol.id);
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
      if (types_.is_struct(bound->second) || types_.is_class(bound->second) ||
          types_.is_interface(bound->second)) {
        return bound->second;
      }
      return std::nullopt;
    }
    const auto type = peek_type(interner_.view(identifier.name));
    if (type.has_value() &&
        (types_.is_struct(*type) || types_.is_class(*type) ||
         types_.is_interface(*type))) {
      return type;
    }
    return std::nullopt;
  }
  if (base.kind == ast::NodeKind::TypeName) {
    const auto& type_name = static_cast<const ast::TypeNameExpr&>(base);
    if (type_name.type == nullptr) return std::nullopt;
    const TypeId type = lower_type(*type_name.type);
    if (types_.is_struct(type) || types_.is_class(type) || types_.is_interface(type)) {
      return type;
    }
  }
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::variant_type_of_base(const ast::Expr& base) {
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
