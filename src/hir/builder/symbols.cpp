// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      extern/export variables, method resolution, and extension bookkeeping
// not:       alias expansion and generic instantiation
// pass:      sema → hir
// concept:   symbol lookup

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
        error(declaration->span, DiagId::SemaTypeMismatch,
              "extern variable type is not C-compatible");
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
        error(declaration->span, DiagId::SemaTypeMismatch,
              "export variable type is not C-compatible");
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
          error(span, DiagId::SemaDuplicateName,
                "ambiguous global variable '" + std::string(interner_.view(name)) + "'");
        }
        return std::nullopt;
      }
      continue;
    }
    result = ExternVarRef{symbol.type, symbol.symbol};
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
    return ExternVarRef{symbol.type, symbol.symbol};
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

bool HirBuilder::method_visible(std::uint64_t key) const {
  const auto found = extension_method_units_.find(key);
  if (found == extension_method_units_.end()) return true;
  // Extension methods follow their declaring unit's gate and `use` edge.
  return can_see(found->second, ast::Visibility::Internal);
}

HirBuilder::MethodResolution HirBuilder::resolve_method(TypeId owner, InternedString name) {
  const TypeId base_owner = types_.unqualified(owner);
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
  const auto primary = method_ids_.find(key);
  if (primary != method_ids_.end() && !is_extension_method(key)) {
    // Declared member methods may overload; a const view filters out candidates that
    // would consume it (non-const methods on a move-only receiver).
    std::vector<FuncId> viable;
    const auto consider = [&](FuncId id) {
      if (types_.is_const(owner) && !callable_on_const(id)) return;
      viable.push_back(id);
    };
    consider(primary->second);
    if (const auto extras = extra_extension_methods_.find(key);
        extras != extra_extension_methods_.end()) {
      for (const ExtensionMethodInstance& candidate : extras->second) {
        consider(candidate.id);
      }
    }
    if (viable.size() == 1) {
      resolution.id = viable.front();
      resolution.found = true;
    } else if (viable.size() > 1) {
      resolution.overloads = std::move(viable);
    } else {
      resolution.const_violation = true;
    }
    return resolution;
  }
  std::vector<FuncId> visible;
  if (primary != method_ids_.end()) {
    const std::uint32_t unit = extension_method_units_.at(key);
    if (can_see(unit, ast::Visibility::Internal)) {
      visible.push_back(primary->second);
    } else {
      resolution.has_invisible = true;
      resolution.invisible_unit = unit;
    }
  }
  if (const auto extras = extra_extension_methods_.find(key);
      extras != extra_extension_methods_.end()) {
    for (const ExtensionMethodInstance& candidate : extras->second) {
      if (can_see(candidate.unit, ast::Visibility::Internal)) {
        visible.push_back(candidate.id);
      } else if (!resolution.has_invisible) {
        resolution.has_invisible = true;
        resolution.invisible_unit = candidate.unit;
      }
    }
  }
  if (visible.size() == 1) {
    resolution.id = visible.front();
    resolution.found = true;
  } else if (visible.size() > 1) {
    resolution.ambiguous = true;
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

namespace {

enum class CallArgumentCategory { MutableLvalue, ConstLvalue, Prvalue, MoveArg };

struct CallArgumentInfo {
  CallArgumentCategory category = CallArgumentCategory::Prvalue;
  TypeId type = TypeId{};
  bool has_type = false;
};

}  // namespace

std::optional<FuncId> HirBuilder::choose_overload(
    const std::vector<FuncId>& candidates, const std::vector<ast::Expr*>& call_args,
    std::size_t first_param, Span span, std::string_view what) {
  std::vector<CallArgumentInfo> arguments;
  arguments.reserve(call_args.size());
  for (const ast::Expr* argument : call_args) {
    CallArgumentInfo info;
    if (const ast::Expr* move = unwrap_move_expr(argument); move != nullptr) {
      info.category = CallArgumentCategory::MoveArg;
      const ast::Expr* operand = static_cast<const ast::UnaryExpr*>(move)->operand;
      if (operand != nullptr) {
        if (const auto type = guess_expr_type(*operand); type.has_value()) {
          info.type = *type;
          info.has_type = true;
        }
      }
    } else if (place_capable_expr(*argument)) {
      bool is_const = false;
      if (const auto place = resolve_place(*argument);
          place.has_value() && place->local.valid() && current_ != nullptr &&
          place->local.value() < current_->locals.size()) {
        is_const = types_.is_const(place_type(*place)) ||
                   current_->locals[place->local.value()].is_const;
      }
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
    arguments.push_back(info);
  }

  const auto evaluate = [&](const hir::HirFunction& function)
      -> std::optional<std::vector<std::pair<int, int>>> {
    if (function.params.size() != first_param + arguments.size()) return std::nullopt;
    std::vector<std::pair<int, int>> quality;
    quality.reserve(arguments.size());
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      const hir::HirLocal& parameter =
          function.locals[function.params[first_param + i].value()];
      const TypeId referent =
          parameter.is_ref ? types_.info(parameter.type).element : parameter.type;
      const bool exact = arguments[i].has_type &&
                         types_.unqualified(arguments[i].type) ==
                             types_.unqualified(referent);
      const bool pointer_binding =
          parameter.is_ref && arguments[i].category != CallArgumentCategory::Prvalue;
      if (arguments[i].has_type && !exact) {
        if (pointer_binding ||
            !types_.implicitly_convertible(arguments[i].type, referent)) {
          return std::nullopt;
        }
      }
      int mode_rank = 0;
      switch (arguments[i].category) {
        case CallArgumentCategory::MutableLvalue:
          if (parameter.mode == hir::ParamMode::Ref) {
            mode_rank = 3;
          } else if (parameter.mode == hir::ParamMode::ConstRef ||
                     parameter.mode == hir::ParamMode::Value ||
                     parameter.mode == hir::ParamMode::Const) {
            mode_rank = 2;
          } else {
            return std::nullopt;
          }
          break;
        case CallArgumentCategory::ConstLvalue:
          if (parameter.mode == hir::ParamMode::ConstRef) {
            mode_rank = 3;
          } else if (parameter.mode == hir::ParamMode::Value ||
                     parameter.mode == hir::ParamMode::Const) {
            mode_rank = 1;
          } else {
            return std::nullopt;
          }
          break;
        case CallArgumentCategory::Prvalue:
        case CallArgumentCategory::MoveArg:
          if (parameter.mode == hir::ParamMode::Move) {
            mode_rank = 2;
          } else if (parameter.mode == hir::ParamMode::Value ||
                     parameter.mode == hir::ParamMode::Const) {
            mode_rank = 1;
          } else {
            return std::nullopt;
          }
          break;
      }
      quality.emplace_back(exact ? 1 : 0, mode_rank);
    }
    return quality;
  };

  std::vector<std::pair<FuncId, std::vector<std::pair<int, int>>>> viable;
  for (FuncId candidate : candidates) {
    if (auto quality = evaluate(unit_.function(candidate)); quality.has_value()) {
      viable.emplace_back(candidate, std::move(*quality));
    }
  }
  if (viable.empty()) {
    error(span, DiagId::SemaArgumentCount,
          "no matching overload for '" + std::string(what) + "'");
    return std::nullopt;
  }
  const auto dominates = [](const auto& left, const auto& right) {
    bool strictly_better = false;
    for (std::size_t i = 0; i < left.size(); ++i) {
      if (left[i].first < right[i].first ||
          (left[i].first == right[i].first && left[i].second < right[i].second)) {
        return false;
      }
      if (left[i] != right[i]) strictly_better = true;
    }
    return strictly_better;
  };
  for (const auto& [id, quality] : viable) {
    bool best = true;
    for (const auto& [other_id, other_quality] : viable) {
      if (other_id.value() == id.value()) continue;
      if (!dominates(quality, other_quality)) {
        best = false;
        break;
      }
    }
    if (best) return id;
  }
  error(span, DiagId::SemaDuplicateName,
        "ambiguous call to overloaded function '" + std::string(what) + "'");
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
    if (function.params.size() != call.args.size()) continue;
    candidates.push_back(symbol.id);
  }
  if (candidates.size() < 2) return result;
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
  const auto found = static_method_ids_.find(method_key(owner, name));
  if (found == static_method_ids_.end()) return std::nullopt;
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
  const std::uint64_t key = method_key(types_.unqualified(owner), name);
  GenericMethodResolution resolution;
  std::vector<const GenericMethodDecl*> visible;
  const auto consider = [&](const GenericMethodDecl& candidate) {
    if (can_see(candidate.unit, ast::Visibility::Internal)) {
      visible.push_back(&candidate);
    } else if (!resolution.has_invisible) {
      resolution.has_invisible = true;
      resolution.invisible_unit = candidate.unit;
    }
  };
  if (const auto primary = generic_methods_.find(key);
      primary != generic_methods_.end()) {
    if (!primary->second.is_extension) {
      resolution.declaration = primary->second;
      return resolution;
    }
    consider(primary->second);
  }
  if (const auto extras = extra_generic_extension_methods_.find(key);
      extras != extra_generic_extension_methods_.end()) {
    for (const GenericMethodDecl& candidate : extras->second) consider(candidate);
  }
  if (visible.size() == 1) {
    resolution.declaration = *visible.front();
  } else if (visible.size() > 1) {
    resolution.ambiguous = true;
  }
  return resolution;
}
}  // namespace muc
