// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      generic function/method lookup and per-call resolution
// not:       generic type instantiation (see instantiate_type.cpp)
// pass:      sema → hir
// concept:   generic resolution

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

std::vector<FuncId> HirBuilder::find_qualified_functions(std::uint32_t unit,
                                                        InternedString name) {
  std::vector<FuncId> result;
  if (unit >= programs_.size()) return result;
  const ast::Program* target = programs_[unit];
  if (target->unit_visibility == ast::Visibility::Private && unit != current_unit_) {
    return result;
  }
  const auto found = function_symbols_.find(name);
  if (found == function_symbols_.end()) return result;
  const std::string current_library = unit_library(programs_[current_unit_]->unit_name);
  const std::string target_library = unit_library(target->unit_name);
  for (const FunctionSymbol& symbol : found->second) {
    if (symbol.unit != unit) continue;
    if (symbol.visibility == ast::Visibility::Private) continue;
    if (symbol.visibility == ast::Visibility::Internal &&
        current_library != target_library) {
      continue;
    }
    if (!symbol.id.valid() || symbol.id.value() >= unit_.functions.size()) continue;
    result.push_back(symbol.id);
  }
  return result;
}

std::vector<const HirBuilder::GenericFuncDecl*> HirBuilder::find_generic_functions(
    const std::string& name) const {
  std::vector<const GenericFuncDecl*> result;
  const auto found = generic_funcs_.find(name);
  if (found == generic_funcs_.end()) return result;
  for (const GenericFuncDecl& symbol : found->second) {
    if (symbol.unit == current_unit_) result.push_back(&symbol);
  }
  for (const GenericFuncDecl& symbol : found->second) {
    if (symbol.unit != current_unit_ && can_see(symbol.unit, symbol.visibility)) {
      result.push_back(&symbol);
    }
  }
  return result;
}

const HirBuilder::GenericFuncDecl* HirBuilder::pick_generic_function(
    const std::vector<const GenericFuncDecl*>& candidates,
    const ast::CallExpr& call, bool* ambiguous) {
  if (ambiguous != nullptr) *ambiguous = false;
  if (candidates.empty()) return nullptr;
  if (candidates.size() == 1) return candidates.front();
  if (call.args.empty()) {
    if (ambiguous != nullptr) *ambiguous = true;
    return candidates.front();
  }
  // Same-name helpers in different units (`unwrap_or` for Option and Result): prefer the
  // candidate whose first variant-shaped parameter matches the argument's alternatives.
  const ast::Expr* first_arg = call.args.front();
  TypeId argument_type = types_.error_type();
  if (first_arg->kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(*first_arg);
    if (const auto local = find_local(identifier.name); local.has_value()) {
      argument_type = current_->locals[local->value()].type;
    }
  }
  if (!types_.is_variant(argument_type)) {
    if (ambiguous != nullptr) *ambiguous = true;
    return candidates.front();
  }
  const TypeInfo& info = types_.info(argument_type);
  const auto has_alternative = [&](std::string_view name) {
    for (const VariantAlt& alternative : info.alternatives) {
      if (alternative.name == name) return true;
    }
    return false;
  };
  const bool option_like = has_alternative("Some") && has_alternative("None");
  const bool result_like = has_alternative("Ok") && has_alternative("Err");
  const GenericFuncDecl* matched = nullptr;
  std::size_t match_count = 0;
  for (const GenericFuncDecl* candidate : candidates) {
    const ast::FuncDecl* declaration = candidate->declaration;
    if (declaration == nullptr || declaration->params.empty() ||
        declaration->params.front().type == nullptr) {
      continue;
    }
    const ast::TypeExpr* param = declaration->params.front().type;
    if (param->kind != ast::NodeKind::GenericType) continue;
    const std::string_view param_name =
        interner_.view(static_cast<const ast::GenericType&>(*param).name);
    if ((param_name == "Option" && option_like) ||
        (param_name == "Result" && result_like)) {
      matched = candidate;
      ++match_count;
    }
  }
  if (match_count == 1) return matched;
  if (ambiguous != nullptr) *ambiguous = true;
  return candidates.front();
}

HirBuilder::ConstraintOutcome HirBuilder::evaluate_constraint(
    TypeId argument, const ast::ConstraintExpr& constraint,
    InternedString* unknown_predicate) {
  switch (constraint.kind) {
    case ast::ConstraintExpr::Kind::And: {
      const ConstraintOutcome left =
          constraint.lhs != nullptr ? evaluate_constraint(argument, *constraint.lhs,
                                                          unknown_predicate)
                                    : ConstraintOutcome::Satisfied;
      const ConstraintOutcome right =
          constraint.rhs != nullptr ? evaluate_constraint(argument, *constraint.rhs,
                                                          unknown_predicate)
                                    : ConstraintOutcome::Satisfied;
      if (left == ConstraintOutcome::Unsatisfied ||
          right == ConstraintOutcome::Unsatisfied) {
        return ConstraintOutcome::Unsatisfied;
      }
      if (left == ConstraintOutcome::UnknownPredicate ||
          right == ConstraintOutcome::UnknownPredicate) {
        return ConstraintOutcome::UnknownPredicate;
      }
      return ConstraintOutcome::Satisfied;
    }
    case ast::ConstraintExpr::Kind::Or: {
      const ConstraintOutcome left =
          constraint.lhs != nullptr ? evaluate_constraint(argument, *constraint.lhs,
                                                          unknown_predicate)
                                    : ConstraintOutcome::Unsatisfied;
      const ConstraintOutcome right =
          constraint.rhs != nullptr ? evaluate_constraint(argument, *constraint.rhs,
                                                          unknown_predicate)
                                    : ConstraintOutcome::Unsatisfied;
      if (left == ConstraintOutcome::Satisfied ||
          right == ConstraintOutcome::Satisfied) {
        return ConstraintOutcome::Satisfied;
      }
      if (left == ConstraintOutcome::UnknownPredicate ||
          right == ConstraintOutcome::UnknownPredicate) {
        return ConstraintOutcome::UnknownPredicate;
      }
      return ConstraintOutcome::Unsatisfied;
    }
    case ast::ConstraintExpr::Kind::Atom: break;
  }
  if (constraint.predicate.valid()) {
    const TypeId raw = constraint.predicate_arg != nullptr
                           ? lower_type(*constraint.predicate_arg)
                           : argument;
    const TypeId subject = types_.is_error(raw) ? argument : raw;
    const std::string_view name = interner_.view(constraint.predicate);
    std::unordered_set<std::uint32_t> seen;
    if (name == "is_class") return types_.is_class(subject) ? ConstraintOutcome::Satisfied
                                                            : ConstraintOutcome::Unsatisfied;
    if (name == "is_value") {
      const bool ok = !types_.is_class(subject) && !types_.is_interface_value(subject) &&
                      !types_.is_dynamic_array(subject) && !types_.is_void(subject) &&
                      !types_.is_elements(subject);
      return ok ? ConstraintOutcome::Satisfied : ConstraintOutcome::Unsatisfied;
    }
    if (name == "is_reference") {
      const bool ok = types_.is_class(subject) || types_.is_interface_value(subject) ||
                      types_.is_dynamic_array(subject);
      return ok ? ConstraintOutcome::Satisfied : ConstraintOutcome::Unsatisfied;
    }
    const auto predicate = [&](bool value) {
      return value ? ConstraintOutcome::Satisfied : ConstraintOutcome::Unsatisfied;
    };
    if (name == "is_pod") return predicate(type_is_pod(subject, seen));
    if (name == "is_const") return predicate(types_.is_const_decl(subject));
    if (name == "packed_safe") return predicate(packed_safe(subject));
    if (name == "union_member_safe") return predicate(union_member_safe(subject));
    if (name == "copyable") return predicate(type_copyable(subject, seen));
    if (name == "movable") return predicate(type_movable(subject, seen));
    if (name == "has_default") return predicate(type_has_default(subject, seen));
    if (name == "nothrow_moveable") return predicate(type_nothrow_moveable(subject, seen));
    if (name == "nothrow_default") return predicate(type_nothrow_default(subject, seen));
    if (name == "nothrow_assignable") return predicate(type_nothrow_assignable(subject, seen));
    if (name == "sendable") return predicate(type_sendable(subject, seen));
    if (name == "shareable") return predicate(type_shareable(subject, seen));
    if (name == "const_shareable") return predicate(type_shareable(subject, seen));
    if (unknown_predicate != nullptr) *unknown_predicate = constraint.predicate;
    return ConstraintOutcome::UnknownPredicate;
  }
  if (constraint.atom == nullptr) return ConstraintOutcome::Satisfied;
  const TypeId target = lower_type(*constraint.atom);
  if (types_.is_error(target) || types_.is_error(argument)) {
    return ConstraintOutcome::Satisfied;
  }
  if (types_.is_interface(target)) {
    if (argument == target) return ConstraintOutcome::Satisfied;
    const bool intrinsic_formattable =
        is_formattable_interface(target) && is_formattable_builtin(argument);
    const bool interface_value =
        types_.is_interface(argument) || types_.is_dynamic_interface(argument);
    if (!types_.is_class(argument) && !types_.is_struct(argument) && !interface_value &&
        !intrinsic_formattable) {
      return ConstraintOutcome::Unsatisfied;
    }
    return class_conforms(argument, target) ? ConstraintOutcome::Satisfied
                                            : ConstraintOutcome::Unsatisfied;
  }
  return argument == target ? ConstraintOutcome::Satisfied : ConstraintOutcome::Unsatisfied;
}

void HirBuilder::infer_constraint_bindings(
    const ast::FuncDecl& declaration,
    std::unordered_map<InternedString, TypeId>& bindings) const {
  const auto type_param = [&](const ast::TypeExpr* type) -> std::optional<InternedString> {
    if (type == nullptr || type->kind != ast::NodeKind::NamedType) return std::nullopt;
    const auto& named = static_cast<const ast::NamedType&>(*type);
    for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
      if (declaration.type_params[i] != named.name) continue;
      if (i < declaration.value_params.size() && declaration.value_params[i]) {
        return std::nullopt;
      }
      return named.name;
    }
    return std::nullopt;
  };
  bool progress = true;
  while (progress) {
    progress = false;
    for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
      if (i < declaration.value_params.size() && declaration.value_params[i]) continue;
      if (i >= declaration.type_constraints.size() ||
          declaration.type_constraints[i] == nullptr) {
        continue;
      }
      const auto owner_bound = bindings.find(declaration.type_params[i]);
      if (owner_bound == bindings.end()) continue;
      const TypeId owner = types_.unqualified(owner_bound->second);
      const std::function<void(const ast::ConstraintExpr&)> visit =
          [&](const ast::ConstraintExpr& constraint) {
            if (constraint.kind == ast::ConstraintExpr::Kind::And) {
              if (constraint.lhs != nullptr) visit(*constraint.lhs);
              if (constraint.rhs != nullptr) visit(*constraint.rhs);
              return;
            }
            if (constraint.kind != ast::ConstraintExpr::Kind::Atom ||
                constraint.atom == nullptr ||
                constraint.atom->kind != ast::NodeKind::GenericType) {
              return;
            }
            const auto& generic_type =
                static_cast<const ast::GenericType&>(*constraint.atom);
            std::string_view name = interner_.view(generic_type.name);
            if (const std::size_t dot = name.rfind('.');
                dot != std::string_view::npos) {
              name = name.substr(dot + 1);
            }
            const auto match_interface = [&](TypeId interface_type) {
              if (!types_.is_interface(interface_type)) return;
              const auto instance = generic_instance_args_.find(interface_type.value());
              if (instance == generic_instance_args_.end() ||
                  instance->second.name != name) {
                return;
              }
              const std::size_t count =
                  std::min(generic_type.args.size(), instance->second.type_arguments.size());
              for (std::size_t k = 0; k < count; ++k) {
                const auto parameter = type_param(generic_type.args[k]);
                if (!parameter.has_value() || bindings.contains(*parameter)) continue;
                bindings.emplace(*parameter, instance->second.type_arguments[k]);
                progress = true;
              }
            };
            if (types_.is_interface(owner)) match_interface(owner);
            for (TypeId interface_type : visible_conformed_interfaces(owner)) {
                match_interface(interface_type);
            }
          };
      visit(*declaration.type_constraints[i]);
    }
  }
}

std::optional<std::vector<std::pair<int, int>>> HirBuilder::generic_candidate_quality(
    const ast::FuncDecl& declaration, std::uint32_t unit,
    const std::vector<std::pair<InternedString, TypeId>>& owner_bindings,
    const std::vector<CallArgumentInfo>& arguments,
    const std::vector<TypeId>* explicit_types) {
  if (arguments.size() > declaration.params.size()) return std::nullopt;
  for (std::size_t i = arguments.size(); i < declaration.params.size(); ++i) {
    if (declaration.params[i].default_value == nullptr) return std::nullopt;
  }
  std::vector<std::pair<int, int>> quality;
  quality.reserve(arguments.size());
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    const std::optional<int> rank = argument_mode_rank(
        arguments[i].category, param_mode(declaration.params[i].mode));
    if (!rank.has_value()) return std::nullopt;
    // A structurally matching generic candidate binds the argument's type exactly;
    // ranking between survivors is by value-category mode.
    quality.emplace_back(1, *rank);
  }
  std::unordered_map<InternedString, TypeId> bindings(owner_bindings.begin(),
                                                      owner_bindings.end());
  const auto is_type_param =
      [&](const ast::TypeExpr* type) -> std::optional<InternedString> {
    if (type == nullptr || type->kind != ast::NodeKind::NamedType) return std::nullopt;
    const auto& named = static_cast<const ast::NamedType&>(*type);
    for (const auto& [parameter, bound] : owner_bindings) {
      (void)bound;
      if (parameter == named.name) return named.name;
    }
    for (InternedString parameter : declaration.type_params) {
      if (parameter == named.name) return named.name;
    }
    return std::nullopt;
  };
  if (explicit_types != nullptr) {
    if (explicit_types->size() > declaration.type_params.size()) return std::nullopt;
    std::size_t type_index = 0;
    for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
      const bool is_value =
          i < declaration.value_params.size() && declaration.value_params[i];
      if (is_value) continue;
      if (type_index >= explicit_types->size()) break;
      bindings[declaration.type_params[i]] = (*explicit_types)[type_index++];
    }
  }
  // Structural match against the argument types. Unknown argument types (unbuilt
  // expressions) keep the candidate; a definite shape mismatch rejects it.
  const auto match = [&](const auto& self, const ast::TypeExpr* pattern,
                         TypeId actual) -> bool {
    if (pattern == nullptr || types_.is_error(actual) || types_.is_void(actual) ||
        types_.is_null(actual)) {
      return true;
    }
    if (types_.is_const(actual)) actual = types_.unqualified(actual);
    if (const auto parameter = is_type_param(pattern); parameter.has_value()) {
      const auto bound = bindings.find(*parameter);
      if (bound == bindings.end()) {
        bindings.emplace(*parameter, actual);
        return true;
      }
      return types_.unqualified(bound->second) == types_.unqualified(actual);
    }
    switch (pattern->kind) {
      case ast::NodeKind::PointerType:
        if (types_.is_pointer(actual) || types_.kind(actual) == TypeKind::Array) {
          return self(self, static_cast<const ast::PointerType&>(*pattern).element,
                      types_.info(actual).element);
        }
        return false;
      case ast::NodeKind::ArrayType:
        if (types_.kind(actual) == TypeKind::Array || types_.is_dynamic_array(actual)) {
          return self(self, static_cast<const ast::ArrayType&>(*pattern).element,
                      types_.info(actual).element);
        }
        return false;
      case ast::NodeKind::FunctionType: {
        if (!types_.is_function_pointer(actual) && !types_.is_delegate(actual)) {
          return false;
        }
        const auto& function = static_cast<const ast::FunctionType&>(*pattern);
        const TypeInfo& info = types_.info(actual);
        const auto callable_mode = [](ast::ParamMode mode) {
          if (mode == ast::ParamMode::Ref) return CallableParamMode::Ref;
          if (mode == ast::ParamMode::ConstRef) return CallableParamMode::ConstRef;
          return CallableParamMode::Value;
        };
        for (std::size_t i = 0; i < function.params.size() && i < info.fields.size(); ++i) {
          const CallableParamMode pattern_mode =
              i < function.param_modes.size() ? callable_mode(function.param_modes[i])
                                              : CallableParamMode::Value;
          const CallableParamMode actual_mode =
              i < info.param_modes.size() ? info.param_modes[i]
                                          : CallableParamMode::Value;
          if (pattern_mode != actual_mode) return false;
          if (!self(self, function.params[i], info.fields[i].type)) return false;
        }
        return self(self, function.return_type, info.element);
      }
      case ast::NodeKind::GenericType: {
        const auto& generic_type = static_cast<const ast::GenericType&>(*pattern);
        std::string_view name = interner_.view(generic_type.name);
        if (const std::size_t dot = name.rfind('.'); dot != std::string_view::npos) {
          name = name.substr(dot + 1);
        }
        if (const auto found = generic_instance_args_.find(actual.value());
            found != generic_instance_args_.end() && found->second.name == name) {
          std::size_t type_index = 0;
          for (const ast::TypeExpr* argument : generic_type.args) {
            if (argument == nullptr) continue;
            if (type_index >= found->second.type_arguments.size()) break;
            if (!self(self, argument, found->second.type_arguments[type_index++])) {
              return false;
            }
          }
          return true;
        }
        if (!types_.is_variant(actual)) return false;
        const TypeInfo& info = types_.info(actual);
        const auto payload_of = [&](std::string_view alternative_name,
                                    std::size_t index) -> std::optional<TypeId> {
          for (const VariantAlt& alternative : info.alternatives) {
            if (alternative.name == alternative_name && index < alternative.payload.size()) {
              return alternative.payload[index];
            }
          }
          return std::nullopt;
        };
        if (name == "Option" && generic_type.args.size() == 1) {
          if (const auto some = payload_of("Some", 0); some.has_value()) {
            return self(self, generic_type.args[0], *some);
          }
        } else if (name == "Result" && generic_type.args.size() == 2) {
          bool matched = true;
          bool any = false;
          if (const auto ok = payload_of("Ok", 0); ok.has_value()) {
            any = true;
            matched = self(self, generic_type.args[0], *ok) && matched;
          }
          if (const auto err = payload_of("Err", 0); err.has_value()) {
            any = true;
            matched = self(self, generic_type.args[1], *err) && matched;
          }
          if (any) return matched;
        }
        return false;
      }
      default: {
        // Concrete pattern: resolve it where the template is declared and compare types.
        const std::uint32_t saved_unit = current_unit_;
        current_unit_ = unit;
        const TypeId lowered = lower_type(*pattern);
        current_unit_ = saved_unit;
        if (types_.is_error(lowered)) return true;  // undecidable
        return types_.unqualified(lowered) == types_.unqualified(actual);
      }
    }
  };
  for (std::size_t i = 0; i < declaration.params.size(); ++i) {
    if (!arguments[i].has_type) continue;
    if (!match(match, declaration.params[i].type, arguments[i].type)) {
      return std::nullopt;
    }
  }
  infer_constraint_bindings(declaration, bindings);
  const std::uint32_t saved_unit = current_unit_;
  const auto saved_consumer = conformance_consumer_override_;
  const auto saved_type_bindings = type_bindings_;
  current_unit_ = unit;
  conformance_consumer_override_ = saved_unit;
  type_bindings_.clear();
  for (const auto& [name, type] : bindings) type_bindings_[name] = type;
  bool viable = true;
  for (std::size_t i = 0; i < declaration.type_params.size() && viable; ++i) {
    const bool is_value =
        i < declaration.value_params.size() && declaration.value_params[i];
    if (is_value || i >= declaration.type_constraints.size()) continue;
    const ast::ConstraintExpr* constraint = declaration.type_constraints[i];
    if (constraint == nullptr) continue;
    const auto bound = bindings.find(declaration.type_params[i]);
    if (bound == bindings.end()) continue;
    if (evaluate_constraint(bound->second, *constraint) ==
        ConstraintOutcome::Unsatisfied) {
      viable = false;
    }
  }
  for (const auto& [param, constraint] : declaration.outer_constraints) {
    if (!viable) break;
    if (constraint == nullptr) continue;
    const auto bound = bindings.find(param);
    if (bound == bindings.end()) {
      viable = false;
      break;
    }
    if (evaluate_constraint(bound->second, *constraint) ==
        ConstraintOutcome::Unsatisfied) {
      viable = false;
    }
  }
  conformance_consumer_override_ = saved_consumer;
  current_unit_ = saved_unit;
  type_bindings_ = saved_type_bindings;
  if (!viable) return std::nullopt;
  return quality;
}

const HirBuilder::GenericFuncDecl* HirBuilder::choose_generic_function(
    const std::vector<const GenericFuncDecl*>& candidates, const ast::CallExpr& call,
    Span span, std::string_view what,
    std::unordered_map<InternedString, TypeId>* inferred_bindings, TypeId expected) {
  if (inferred_bindings != nullptr) inferred_bindings->clear();
  if (candidates.empty()) return nullptr;
  const std::vector<CallArgumentInfo> arguments = classify_call_arguments(call.args);
  std::vector<TypeId> explicit_types;
  for (const ast::TypeExpr* argument : call.type_args) {
    explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                 : types_.error_type());
  }
  const std::vector<TypeId>* explicit_list =
      call.type_args.empty() ? nullptr : &explicit_types;
  struct Viable {
    const GenericFuncDecl* generic;
    GenericCandidateMatch match;
  };
  std::vector<Viable> viable;
  InferQueryState infer_state;
  if (candidates.size() == 1 && candidates.front() != nullptr &&
      candidates.front()->declaration != nullptr) {
    // A lone candidate is always selected so that lowering reports the precise inference
    // or constraint diagnostic; keep any bindings that did match.
    GenericCandidateMatch match = match_generic_candidate(
        *candidates.front()->declaration, candidates.front()->unit, {}, call, arguments,
        explicit_list, expected, &infer_state);
    if (inferred_bindings != nullptr && !match.rejected) {
      *inferred_bindings = match.bindings;
    }
    return candidates.front();
  }
  for (const GenericFuncDecl* candidate : candidates) {
    if (candidate == nullptr || candidate->declaration == nullptr) continue;
    GenericCandidateMatch match = match_generic_candidate(
        *candidate->declaration, candidate->unit, {}, call, arguments, explicit_list,
        expected, &infer_state);
    if (!match.rejected) viable.push_back({candidate, std::move(match)});
  }
  if (viable.empty()) {
    error(span, DiagId::SemaArgumentCount,
          "no matching overload for generic function '" + std::string(what) + "'");
    return nullptr;
  }
  // Same-signature declarations with different `where` clauses form an ordered group:
  // first matching declaration in source order wins, and an unconstrained fallback is
  // considered after constrained candidates.
  std::vector<bool> consumed(viable.size(), false);
  std::vector<std::size_t> ordered;
  for (std::size_t i = 0; i < viable.size(); ++i) {
    if (consumed[i]) continue;
    std::vector<std::size_t> members;
    for (std::size_t j = i; j < viable.size(); ++j) {
      if (consumed[j]) continue;
      if (j == i ||
          (viable[i].generic->unit == viable[j].generic->unit &&
           same_generic_signature(*viable[i].generic->declaration,
                                  *viable[j].generic->declaration))) {
        consumed[j] = true;
        members.push_back(j);
      }
    }
    std::size_t winner = members.front();
    for (std::size_t member : members) {
      if (func_has_where(*viable[member].generic->declaration)) {
        winner = member;
        break;
      }
    }
    ordered.push_back(winner);
  }
  const auto select = [&](std::size_t index) -> const GenericFuncDecl* {
    if (inferred_bindings != nullptr) *inferred_bindings = viable[index].match.bindings;
    return viable[index].generic;
  };
  if (ordered.size() == 1) return select(ordered.front());
  for (std::size_t candidate : ordered) {
    bool best = true;
    for (std::size_t other : ordered) {
      if (other == candidate) continue;
      if (!quality_dominates(viable[candidate].match.quality,
                             viable[other].match.quality)) {
        best = false;
        break;
      }
    }
    if (best) return select(candidate);
  }
  error(span, DiagId::SemaAmbiguous,
        "ambiguous call to overloaded generic function '" + std::string(what) +
            "'; qualify it with a unit name");
  return nullptr;
}

HirBuilder::GenericMethodChoice HirBuilder::choose_generic_method(
    const std::vector<GenericMethodDecl>& candidates, const ast::CallExpr& call,
    Span span, std::string_view what, bool is_static, TypeId expected) {
  GenericMethodChoice choice;
  std::vector<const GenericMethodDecl*> same_kind;
  for (const GenericMethodDecl& candidate : candidates) {
    if (candidate.declaration == nullptr) continue;
    if (candidate.declaration->is_static_method != is_static) continue;
    same_kind.push_back(&candidate);
  }
  if (same_kind.empty()) return choice;
  const std::vector<CallArgumentInfo> arguments = classify_call_arguments(call.args);
  std::vector<TypeId> explicit_types;
  for (const ast::TypeExpr* argument : call.type_args) {
    explicit_types.push_back(argument != nullptr ? lower_type(*argument)
                                                 : types_.error_type());
  }
  const std::vector<TypeId>* explicit_list =
      call.type_args.empty() ? nullptr : &explicit_types;
  struct Viable {
    const GenericMethodDecl* method;
    GenericCandidateMatch match;
  };
  std::vector<Viable> viable;
  InferQueryState infer_state;
  if (same_kind.size() == 1) {
    GenericMethodDecl const* candidate = same_kind.front();
    GenericCandidateMatch match = match_generic_candidate(
        *candidate->declaration, candidate->unit, candidate->owner_bindings, call,
        arguments, explicit_list, expected, &infer_state);
    choice.declaration = candidate;
    if (!match.rejected) choice.bindings = match.bindings;
    return choice;
  }
  for (const GenericMethodDecl* candidate : same_kind) {
    GenericCandidateMatch match = match_generic_candidate(
        *candidate->declaration, candidate->unit, candidate->owner_bindings, call,
        arguments, explicit_list, expected, &infer_state);
    if (!match.rejected) viable.push_back({candidate, std::move(match)});
  }
  if (viable.empty()) {
    error(span, DiagId::SemaArgumentCount,
          "no matching overload for generic method '" + std::string(what) + "'");
    choice.reported = true;
    return choice;
  }
  std::vector<bool> consumed(viable.size(), false);
  std::vector<std::size_t> ordered;
  for (std::size_t i = 0; i < viable.size(); ++i) {
    if (consumed[i]) continue;
    std::vector<std::size_t> members;
    for (std::size_t j = i; j < viable.size(); ++j) {
      if (consumed[j]) continue;
      if (j == i ||
          (viable[i].method->unit == viable[j].method->unit &&
           same_generic_signature(*viable[i].method->declaration,
                                  *viable[j].method->declaration))) {
        consumed[j] = true;
        members.push_back(j);
      }
    }
    std::size_t winner = members.front();
    for (std::size_t member : members) {
      if (func_has_where(*viable[member].method->declaration)) {
        winner = member;
        break;
      }
    }
    ordered.push_back(winner);
  }
  const auto select = [&](std::size_t index) {
    choice.declaration = viable[index].method;
    choice.bindings = viable[index].match.bindings;
  };
  if (ordered.size() == 1) {
    select(ordered.front());
    return choice;
  }
  for (std::size_t candidate : ordered) {
    bool best = true;
    for (std::size_t other : ordered) {
      if (other == candidate) continue;
      if (!quality_dominates(viable[candidate].match.quality,
                             viable[other].match.quality)) {
        best = false;
        break;
      }
    }
    if (best) {
      select(candidate);
      return choice;
    }
  }
  error(span, DiagId::SemaAmbiguous,
        "ambiguous call to overloaded generic method '" + std::string(what) + "'");
  choice.reported = true;
  return choice;
}

std::optional<FuncId> HirBuilder::find_function(InternedString name) {
  const auto found = function_symbols_.find(name);
  if (found == function_symbols_.end()) return std::nullopt;
  // A visible Mulan declaration (normal or generic) shadows same-named C externs from
  // other units in unqualified lookup; externs stay reachable via their unit qualifier.
  bool has_visible_mulan = false;
  for (const FunctionSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    if (!symbol.id.valid() || symbol.id.value() >= unit_.functions.size()) continue;
    if (!unit_.function(symbol.id).is_extern) {
      has_visible_mulan = true;
      break;
    }
  }
  if (!has_visible_mulan &&
      !find_generic_functions(std::string(interner_.view(name))).empty()) {
    has_visible_mulan = true;
  }
  std::optional<FuncId> result;
  for (const FunctionSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    if (symbol.id.valid() && symbol.id.value() < unit_.functions.size() &&
        unit_.function(symbol.id).is_extern && has_visible_mulan) {
      continue;
    }
    if (result.has_value()) {
      const hir::HirFunction& left = unit_.function(*result);
      const hir::HirFunction& right = unit_.function(symbol.id);
      if (left.is_extern && right.is_extern && same_extern_signature(left, right)) {
        continue;
      }
      // An overload set: call sites resolve it from the argument list; a bare function
      // name has no unique value.
      return std::nullopt;
    }
    result = symbol.id;
  }
  return result;
}

std::optional<FuncId> HirBuilder::resolve_generic_method(
    TypeId owner, const GenericMethodDecl& generic, const ast::FieldExpr& member,
    const hir::HirPlace& receiver, bool via_pointer, const ast::CallExpr& call, Span span,
    std::vector<HirExprId>& args, const std::vector<TypeId>* explicit_types,
    bool is_static, TypeId expected,
    const std::unordered_map<InternedString, TypeId>* inferred_bindings) {
  const ast::FuncDecl* declaration = generic.declaration;
  {
    std::string unmet;
    if (!outer_constraints_hold(*declaration, generic.unit, generic.owner_bindings,
                                &unmet)) {
      error(span, DiagId::SemaUnsupported, unmet);
      return std::nullopt;
    }
  }
  if (!is_static && declaration->is_move_method &&
      (declaration->returns_ref || types_.is_class(owner))) {
    error(span, DiagId::SemaUnsupported,
          "a move receiver is only allowed on a struct or variant");
    return std::nullopt;
  }
  std::size_t required_params = declaration->params.size();
  while (required_params > 0 &&
         declaration->params[required_params - 1].default_value != nullptr) {
    --required_params;
  }
  if (call.args.size() < required_params ||
      call.args.size() > declaration->params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "method '" + std::string(interner_.view(member.field)) + "' expects " +
              std::to_string(required_params) + " to " +
              std::to_string(declaration->params.size()) + " argument(s), got " +
              std::to_string(call.args.size()));
  }
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  const InferenceOrigin saved_evidence_origin = inference_evidence_origin_;
  const bool inference_root = !inference_active();
  if (inference_root) begin_inference();
  struct InferenceScopeGuard {
    HirBuilder* builder;
    bool root;
    ~InferenceScopeGuard() { builder->finish_inference(root); }
  } inference_guard{this, inference_root};
  for (const auto& [parameter, argument] : generic.owner_bindings) {
    type_bindings_[parameter] = argument;
  }
  for (const auto& [parameter, value] : generic.owner_value_bindings) {
    value_bindings_[parameter] = value;
  }
  if (explicit_types != nullptr) {
    if (explicit_types->size() > declaration->type_params.size()) {
      error(span, DiagId::SemaArgumentCount,
            "method '" + std::string(interner_.view(member.field)) +
                "' expects at most " +
                std::to_string(declaration->type_params.size()) +
                " type argument(s), got " + std::to_string(explicit_types->size()));
    } else {
      for (std::size_t i = 0; i < explicit_types->size(); ++i) {
        const bool is_value =
            i < declaration->value_params.size() && declaration->value_params[i];
        if (is_value) {
          if (i < call.value_args.size() && call.value_args[i] != nullptr) {
            const auto constant = eval_manifest(*call.value_args[i]);
            if (!constant.has_value() ||
                constant->kind != ManifestConstant::Kind::Integer) {
              error(span, DiagId::SemaTypeMismatch,
                    "generic value argument must be an integer constant");
            } else {
              value_bindings_[declaration->type_params[i]] = constant->integer;
            }
          } else {
            error(span, DiagId::SemaArgumentCount,
                  "method expects a value argument for '" +
                      std::string(interner_.view(declaration->type_params[i])) + "'");
          }
          continue;
        }
        type_bindings_[declaration->type_params[i]] = (*explicit_types)[i];
      }
    }
  }
  if (inferred_bindings != nullptr) {
    for (const auto& [parameter, bound] : *inferred_bindings) {
      if (!types_.valid(bound) || types_.is_error(bound)) continue;
      if (type_bindings_.contains(parameter)) continue;
      type_bindings_[parameter] = bound;
    }
  }
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    const bool is_value =
        i < declaration->value_params.size() && declaration->value_params[i];
    if (is_value) continue;
    const InternedString parameter = declaration->type_params[i];
    if (!type_bindings_.contains(parameter)) {
      type_bindings_[parameter] = add_inference_var(parameter, declaration->span);
    }
  }
  const auto lower_decl_type = [&](const ast::TypeExpr* type) -> TypeId {
    if (type == nullptr) return types_.error_type();
    const std::uint32_t saved_unit = current_unit_;
    current_unit_ = generic.unit;
    const TypeId lowered = lower_type(*type);
    current_unit_ = saved_unit;
    return lowered;
  };
  if (expected.valid() && !types_.is_error(expected) &&
      declaration->return_type != nullptr) {
    inference_evidence_origin_ = InferenceOrigin::Expected;
    const TypeId return_pattern = lower_decl_type(declaration->return_type);
    (void)unify_inference(return_pattern, expected, InferenceOrigin::Expected, span);
  }
  args.clear();
  const auto is_type_param = [&](const ast::TypeExpr* type) -> std::optional<InternedString> {
    if (type == nullptr || type->kind != ast::NodeKind::NamedType) return std::nullopt;
    const auto& named = static_cast<const ast::NamedType&>(*type);
    if (std::find(declaration->type_params.begin(), declaration->type_params.end(),
                  named.name) != declaration->type_params.end()) {
      return named.name;
    }
    return std::nullopt;
  };
  // Whether a parameter type mentions a type parameter anywhere (e.g. `Option<T>`,
  // `(T) => U`).
  const auto mentions_type_param = [&](const auto& self,
                                       const ast::TypeExpr* type) -> bool {
    if (type == nullptr) return false;
    if (is_type_param(type).has_value()) return true;
    if (type->kind == ast::NodeKind::GenericType) {
      for (const ast::TypeExpr* argument :
           static_cast<const ast::GenericType&>(*type).args) {
        if (self(self, argument)) return true;
      }
      return false;
    }
    if (type->kind == ast::NodeKind::PointerType) {
      return self(self, static_cast<const ast::PointerType&>(*type).element);
    }
    if (type->kind == ast::NodeKind::ArrayType) {
      return self(self, static_cast<const ast::ArrayType&>(*type).element);
    }
    if (type->kind == ast::NodeKind::FunctionType) {
      const auto& function = static_cast<const ast::FunctionType&>(*type);
      for (const ast::TypeExpr* param : function.params) {
        if (self(self, param)) return true;
      }
      return self(self, function.return_type);
    }
    return false;
  };
  // Structural inference: binds type parameters inside `Option<T>` / `Result<T, E>`,
  // pointers, arrays, and function/delegate types from the argument's type.
  const auto infer_bindings = [&](const auto& self, const ast::TypeExpr* pattern,
                                  TypeId actual) -> void {
    if (pattern == nullptr || types_.is_error(actual)) return;
    // A const-qualified target still names the same instantiated type for inference.
    if (types_.is_const(actual)) actual = types_.unqualified(actual);
    if (const auto param = is_type_param(pattern); param.has_value()) {
      if (!type_bindings_.contains(*param)) type_bindings_[*param] = actual;
      return;
    }
    if (pattern->kind == ast::NodeKind::FunctionType) {
      if (!types_.is_function_pointer(actual) && !types_.is_delegate(actual)) return;
      const auto& function = static_cast<const ast::FunctionType&>(*pattern);
      const TypeInfo& info = types_.info(actual);
      const auto callable_mode = [](ast::ParamMode mode) {
        if (mode == ast::ParamMode::Ref) return CallableParamMode::Ref;
        if (mode == ast::ParamMode::ConstRef) return CallableParamMode::ConstRef;
        return CallableParamMode::Value;
      };
      for (std::size_t i = 0; i < function.params.size() && i < info.fields.size(); ++i) {
        const CallableParamMode pattern_mode =
            i < function.param_modes.size() ? callable_mode(function.param_modes[i])
                                            : CallableParamMode::Value;
        const CallableParamMode actual_mode =
            i < info.param_modes.size() ? info.param_modes[i]
                                        : CallableParamMode::Value;
        if (pattern_mode != actual_mode) return;
        self(self, function.params[i], info.fields[i].type);
      }
      self(self, function.return_type, info.element);
      return;
    }
    if (pattern->kind == ast::NodeKind::PointerType) {
      if (types_.is_pointer(actual)) {
        self(self, static_cast<const ast::PointerType&>(*pattern).element,
             types_.info(actual).element);
      }
      return;
    }
    if (pattern->kind == ast::NodeKind::ArrayType) {
      if (types_.kind(actual) == TypeKind::Array || types_.is_dynamic_array(actual)) {
        self(self, static_cast<const ast::ArrayType&>(*pattern).element,
             types_.info(actual).element);
      }
      return;
    }
    if (pattern->kind == ast::NodeKind::GenericType) {
      const auto& generic = static_cast<const ast::GenericType&>(*pattern);
      if (const auto found = generic_instance_args_.find(actual.value());
          found != generic_instance_args_.end()) {
        std::string_view pattern_name = interner_.view(generic.name);
        if (const std::size_t dot = pattern_name.rfind('.');
            dot != std::string_view::npos) {
          pattern_name = pattern_name.substr(dot + 1);
        }
        if (found->second.name == pattern_name) {
          std::size_t type_index = 0;
          for (const ast::TypeExpr* argument : generic.args) {
            if (argument == nullptr) continue;  // value argument position
            if (type_index >= found->second.type_arguments.size()) break;
            self(self, argument, found->second.type_arguments[type_index++]);
          }
          return;
        }
      }
    }
    if (pattern->kind != ast::NodeKind::GenericType || !types_.is_variant(actual)) {
      return;
    }
    const auto& generic = static_cast<const ast::GenericType&>(*pattern);
    const std::string_view name = interner_.view(generic.name);
    const TypeInfo& info = types_.info(actual);
    const auto payload_of = [&](std::string_view alternative_name,
                                std::size_t index) -> std::optional<TypeId> {
      for (const VariantAlt& alternative : info.alternatives) {
        if (alternative.name == alternative_name && index < alternative.payload.size()) {
          return alternative.payload[index];
        }
      }
      return std::nullopt;
    };
    if (name == "Option" && generic.args.size() == 1) {
      if (const auto some = payload_of("Some", 0); some.has_value()) {
        self(self, generic.args[0], *some);
      }
    } else if (name == "Result" && generic.args.size() == 2) {
      if (const auto ok = payload_of("Ok", 0); ok.has_value()) {
        self(self, generic.args[0], *ok);
      }
      if (const auto err = payload_of("Err", 0); err.has_value()) {
        self(self, generic.args[1], *err);
      }
    }
  };
  const auto value_param_at = [&](InternedString candidate) -> bool {
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      if (declaration->type_params[i] == candidate &&
          i < declaration->value_params.size() && declaration->value_params[i]) {
        return true;
      }
    }
    return false;
  };
  const auto mentions_value_param = [&](const auto& self,
                                        const ast::TypeExpr* type) -> bool {
    if (type == nullptr) return false;
    if (type->kind == ast::NodeKind::NamedType &&
        value_param_at(static_cast<const ast::NamedType&>(*type).name)) {
      return true;
    }
    if (type->kind == ast::NodeKind::GenericType) {
      for (const ast::TypeExpr* argument :
           static_cast<const ast::GenericType&>(*type).args) {
        if (self(self, argument)) return true;
      }
      return false;
    }
    if (type->kind == ast::NodeKind::PointerType) {
      return self(self, static_cast<const ast::PointerType&>(*type).element);
    }
    if (type->kind == ast::NodeKind::ArrayType) {
      const auto& array = static_cast<const ast::ArrayType&>(*type);
      if (array.length != nullptr &&
          array.length->kind == ast::NodeKind::Identifier &&
          value_param_at(
              static_cast<const ast::IdentifierExpr&>(*array.length).name)) {
        return true;
      }
      return self(self, array.element);
    }
    return false;
  };
  // Binds `T[N]` value parameters from the argument's static array length (S10.4.R03.4).
  const auto bind_array_values = [&](const auto& self, const ast::TypeExpr* pattern,
                                     TypeId actual) -> void {
    if (pattern == nullptr || types_.is_error(actual)) return;
    if (pattern->kind == ast::NodeKind::ArrayType) {
      const auto& array = static_cast<const ast::ArrayType&>(*pattern);
      if (array.length != nullptr && array.length->kind == ast::NodeKind::Identifier) {
        const InternedString length_name =
            static_cast<const ast::IdentifierExpr&>(*array.length).name;
        if (value_param_at(length_name) && !value_bindings_.contains(length_name) &&
            types_.kind(actual) == TypeKind::Array) {
          value_bindings_[length_name] =
              static_cast<std::int64_t>(types_.info(actual).length);
        }
      }
      if (types_.kind(actual) == TypeKind::Array || types_.is_dynamic_array(actual)) {
        self(self, array.element, types_.info(actual).element);
      }
      return;
    }
    if (pattern->kind == ast::NodeKind::PointerType && types_.is_pointer(actual)) {
      self(self, static_cast<const ast::PointerType&>(*pattern).element,
           types_.info(actual).element);
    }
  };
  struct DeferredArgument {
    std::size_t index;
    const ast::Expr* expr;
    TypeId expected;
    std::size_t pending_position;
  };
  std::vector<DeferredArgument> deferred_arguments;
  inference_evidence_origin_ = InferenceOrigin::Argument;
  for (std::size_t i = 0; i < call.args.size(); ++i) {
    const ast::Param& param = declaration->params[i];
    const std::optional<InternedString> parameter = is_type_param(param.type);
    if (param.mode == ast::ParamMode::Ref ||
        param.mode == ast::ParamMode::ConstRef ||
        param.mode == ast::ParamMode::Move) {
      // A structured ref parameter (`ref T[N]`) binds its type/value parameters from the
      // argument's place type before the signature is lowered. The guess is side-effect
      // free, so the real argument build resolves the place exactly once.
      if (!parameter.has_value() && param.type != nullptr &&
          (mentions_type_param(mentions_type_param, param.type) ||
           mentions_value_param(mentions_value_param, param.type))) {
        if (const auto actual = guess_expr_type(*call.args[i]); actual.has_value()) {
          infer_bindings(infer_bindings, param.type, *actual);
          bind_array_values(bind_array_values, param.type, *actual);
        }
      }
      args.push_back(build_generic_ref_argument(*call.args[i], param, parameter, span));
      continue;
    }
    if (param.type != nullptr && mentions_value_param(mentions_value_param, param.type)) {
      // Static-array length value parameters are bound from the argument's array type.
      const HirExprId argument = build_expr(*call.args[i], TypeId{});
      const TypeId actual = unit_.expr(argument).type;
      infer_bindings(infer_bindings, param.type, actual);
      bind_array_values(bind_array_values, param.type, actual);
      args.push_back(argument);
      continue;
    }
    const TypeId expected_arg = lower_decl_type(param.type);
    bool defer_argument = inference_needs_deferred_argument(expected_arg, *call.args[i]);
    if (defer_argument) {
      // An unsuffixed integer literal only defers when a later non-literal argument can
      // bind the parameter; otherwise it fixes the parameter at its default int.
      const ast::Expr* literal = call.args[i];
      if (literal != nullptr && literal->kind == ast::NodeKind::Unary) {
        literal = static_cast<const ast::UnaryExpr*>(literal)->operand;
      }
      if (literal != nullptr && literal->kind == ast::NodeKind::IntLiteral &&
          !inference_later_nonliteral_evidence(call.args, i)) {
        defer_argument = false;
      }
    }
    if (defer_argument) {
      deferred_arguments.push_back(
          {i, call.args[i], expected_arg, pending_stmts_.size()});
      args.push_back(HirExprId{});
      continue;
    }
    HirExprId argument = build_expr(*call.args[i], expected_arg);
    const TypeId actual = unit_.expr(argument).type;
    if (!types_.is_error(actual) &&
        (types_.contains_infer(expected_arg) || types_.contains_infer(actual))) {
      if (!unify_inference(expected_arg, actual, InferenceOrigin::Argument,
                           call.args[i]->span)) {
        error(call.args[i]->span, DiagId::SemaTypeMismatch,
              "argument of type `" + type_name(actual) +
                  "` does not match inferred parameter type `" +
                  type_name(expected_arg) + "`");
      }
    }
    args.push_back(argument);
  }
  inference_evidence_origin_ = saved_evidence_origin;

  if (inference_active()) {
    std::unordered_map<InternedString, TypeId> concrete;
    for (const auto& [parameter, type] : type_bindings_) {
      if (const auto resolved = inference_->resolve_bound(type); resolved.has_value()) {
        concrete.emplace(parameter, *resolved);
      } else if (!types_.is_infer(type)) {
        concrete.emplace(parameter, type);
      }
    }
    infer_constraint_bindings(*declaration, concrete);
    for (const auto& [parameter, type] : concrete) {
      const auto existing = type_bindings_.find(parameter);
      if (existing == type_bindings_.end()) continue;
      if (types_.is_infer(existing->second)) {
        (void)unify_inference(existing->second, type, InferenceOrigin::Argument, span);
      }
    }
  }
  // Integer literals deferred because their parameter was still unbound fall back to the
  // literal's default type when no other argument bound the parameter (pure-literal or
  // partially-explicit calls). Evidence from other arguments is already in place.
  for (const DeferredArgument& deferred : deferred_arguments) {
    const ast::Expr* literal = deferred.expr;
    if (literal == nullptr) continue;
    if (literal->kind == ast::NodeKind::Unary) {
      const auto& unary = static_cast<const ast::UnaryExpr&>(*literal);
      if (unary.op != ast::UnaryOp::Negate || unary.operand == nullptr) continue;
      literal = unary.operand;
    }
    if (literal->kind != ast::NodeKind::IntLiteral ||
        !types_.contains_infer(deferred.expected)) {
      continue;
    }
    const InferenceVar* var = inference_
                                  ? inference_->find(types_.unqualified(deferred.expected))
                                  : nullptr;
    if (var == nullptr || var->binding.has_value()) continue;
    if (const auto default_type = guess_expr_type(*deferred.expr);
        default_type.has_value()) {
      (void)unify_inference(deferred.expected, *default_type, InferenceOrigin::Argument,
                            deferred.expr->span);
    }
  }
  // Resolve inference variables before lowering the instantiated signature.
  if (inference_root) inference_resolve_tentative_ = true;
  bool inference_failed = false;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    const bool is_value =
        i < declaration->value_params.size() && declaration->value_params[i];
    if (is_value) continue;
    const InternedString parameter = declaration->type_params[i];
    const auto bound = type_bindings_.find(parameter);
    if (bound == type_bindings_.end()) continue;
    if (inference_active()) {
      if (InferenceVar* var = inference_->find(bound->second); var != nullptr) {
        if (var->conflict_type.has_value()) {
          error(span, DiagId::SemaTypeMismatch,
                "the type argument `" + std::string(interner_.view(parameter)) +
                    "` is inferred as `" +
                    type_name(var->binding.value_or(types_.error_type())) +
                    "`, but another source gives `" + type_name(*var->conflict_type) +
                    "`; write the type argument explicitly");
          var->binding = types_.error_type();
          type_bindings_[parameter] = types_.error_type();
          inference_failed = true;
          continue;
        }
        if (!var->binding.has_value()) {
          error(span, DiagId::SemaTypeMismatch,
                "cannot infer the type argument `" +
                    std::string(interner_.view(parameter)) +
                    "`; write the type argument explicitly");
          var->binding = types_.error_type();
          type_bindings_[parameter] = types_.error_type();
          inference_failed = true;
          continue;
        }
      }
      type_bindings_[parameter] = substitute_inference_type(bound->second);
    }
  }
  for (auto it = deferred_arguments.rbegin(); it != deferred_arguments.rend(); ++it) {
    args[it->index] =
        build_deferred_argument(*it->expr, it->expected, it->pending_position);
    // A deferred integer literal that had no bound type to adapt to (all-literal call)
    // still supplies the default type binding for the parameter.
    const ast::Expr* deferred = it->expr;
    if (deferred != nullptr && deferred->kind == ast::NodeKind::Unary &&
        static_cast<const ast::UnaryExpr*>(deferred)->op == ast::UnaryOp::Negate) {
      deferred = static_cast<const ast::UnaryExpr*>(deferred)->operand;
    }
    if (deferred != nullptr && deferred->kind == ast::NodeKind::IntLiteral) {
      const TypeId actual = unit_.expr(args[it->index]).type;
      if (!types_.is_error(actual)) {
        (void)unify_inference(it->expected, actual, InferenceOrigin::Argument,
                              it->expr->span);
      }
    }
  }
  if (inference_root) refresh_inference_journal();

  const TypeId this_type = types_.is_class(owner) ? owner : types_.pointer_to(owner);
  std::vector<HirExprId> call_args;
  call_args.reserve(args.size() + 1);
  if (!is_static) {
    if (types_.is_class(owner)) {
      call_args.push_back(
          unit_.add_expr(owner, member.base->span, hir::HirPlaceRead{receiver}));
    } else if (via_pointer) {
      call_args.push_back(unit_.add_expr(types_.pointer_to(owner), member.base->span,
                                         hir::HirPlaceRead{receiver}));
    } else {
      call_args.push_back(
          unit_.add_expr(types_.pointer_to(owner), member.base->span,
                         hir::HirAddressOf{receiver}));
    }
  }
  for (HirExprId argument : args) call_args.push_back(argument);


  // Declaration types, constraints, and parameter types are resolved in the template's
  // declaring unit, not the caller's unit.
  const std::uint32_t saved_declaration_unit = current_unit_;
  current_unit_ = generic.unit;
  const TypeId return_type =
      declaration->return_type != nullptr ? lower_type(*declaration->return_type)
                                          : types_.void_type();
  std::string instance_key = std::string(interner_.view(member.field)) + "$" +
                             std::to_string(generic.ordinal) + "$";
  std::vector<std::pair<InternedString, TypeId>> bindings = generic.owner_bindings;
  std::vector<std::pair<InternedString, std::int64_t>> body_values;
  std::vector<InternedString> check_params;
  std::vector<ast::ConstraintExpr*> check_constraints;
  std::vector<TypeId> actual_arguments;
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    const InternedString parameter = declaration->type_params[i];
    const bool is_value =
        i < declaration->value_params.size() && declaration->value_params[i];
    if (is_value) {
      const auto bound = value_bindings_.find(parameter);
      const std::int64_t value = bound != value_bindings_.end() ? bound->second : 0;
      body_values.emplace_back(parameter, value);
      instance_key += "v" + std::to_string(value) + "_";
      continue;
    }
    const auto bound = type_bindings_.find(parameter);
    const TypeId argument = bound != type_bindings_.end() ? bound->second
            : types_.error_type();
    bindings.emplace_back(parameter, argument);
    check_params.push_back(parameter);
    check_constraints.push_back(i < declaration->type_constraints.size()
                                    ? declaration->type_constraints[i]
                                    : nullptr);
    actual_arguments.push_back(argument);
    instance_key += std::to_string(argument.value()) + "_";
  }
  check_type_constraints(check_params, check_constraints, actual_arguments, span);
  // Include the declaring unit so same-named generic extensions from different units
  // never share an instance.
  instance_key = std::string(types_.name(owner)) + "." +
                 std::to_string(generic.unit) + "." + instance_key;
  if (const auto cached = generic_method_instances_.find(instance_key);
      cached != generic_method_instances_.end()) {
    current_unit_ = saved_declaration_unit;
    coerce_generic_call_args(cached->second, call, call_args, is_static ? 0 : 1, span);
    type_bindings_ = saved_bindings;
    value_bindings_ = saved_values;
    inference_evidence_origin_ = saved_evidence_origin;
    args = std::move(call_args);
    return cached->second;
  }

  hir::HirFunction lowered;
  lowered.name = interner_.intern(instance_key);
  lowered.return_type = return_type;
  lowered.is_noexcept = declaration->is_noexcept;
  lowered.is_unsafe = declaration->is_unsafe;
  lowered.is_const_method = !is_static && declaration->is_const_method;
  lowered.is_move_method = !is_static && declaration->is_move_method;
  lowered.is_static_method = is_static;
  const LocalId this_local = is_static ? LocalId{} : LocalId{0};
  if (!is_static) {
    lowered.locals.push_back(
        {interner_.intern("this"), this_type, true, false, declaration->span, false});
    lowered.params.push_back(this_local);
  }
  for (const ast::Param& param : declaration->params) {
    TypeId type = param.type != nullptr ? lower_type(*param.type) : types_.error_type();
    if (!param.name.valid()) continue;
    const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
    const bool by_ref = param.mode == ast::ParamMode::Ref ||
                        param.mode == ast::ParamMode::ConstRef ||
                        param.mode == ast::ParamMode::Move;
    const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
    const hir::ParamMode stored_mode =
        by_ref || param.mode == ast::ParamMode::Move ? param_mode(param.mode)
                                                     : hir::ParamMode::Value;
    lowered.locals.push_back({param.name, local_type, true,
                              param_is_const(param.mode), param.span, by_ref,
                              stored_mode});
    lowered.params.push_back(local);
  }
  const bool defaults_ok =
      validate_default_arguments(declaration->params, true, declaration->span);
  current_unit_ = saved_declaration_unit;
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
  if (defaults_ok) {
    const std::uint32_t saved_default_unit = current_unit_;
    current_unit_ = generic.unit;
    store_default_arguments(id, declaration->params, is_static ? 0 : 1);
    current_unit_ = saved_default_unit;
  }
  if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
  generic_method_instances_.emplace(instance_key, id);
  std::string instance_display =
      std::string(types_.name(owner)) + "." + std::string(interner_.view(member.field)) + "<";
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    if (i != 0) instance_display += ", ";
    const InternedString parameter = declaration->type_params[i];
    const bool is_value =
        i < declaration->value_params.size() && declaration->value_params[i];
    if (is_value) {
      std::int64_t value = 0;
      for (const auto& entry : body_values) {
        if (entry.first == parameter) value = entry.second;
      }
      instance_display += std::to_string(value);
    } else {
      TypeId argument = types_.error_type();
      for (const auto& entry : bindings) {
        if (entry.first == parameter) argument = entry.second;
      }
      instance_display += type_name(argument);
    }
  }
  instance_display += ">";
  std::vector<std::string> instance_notes = current_instance_notes_;
  std::string request_note = "while instantiating `" + instance_display + "`";
  if (span.file.valid()) {
    const LineColumn location = sources_.line_column(span);
    request_note += " (requested at " + sources_.file(span.file).path + ":" +
                    std::to_string(location.line) + ")";
  }
  instance_notes.push_back(std::move(request_note));
  if (current_instance_notes_.size() >= 256) {
    error(span, DiagId::SemaUnsupported,
          "generic instantiation does not terminate (more than 256 nested instances)");
  } else {
    bodies_.push_back({id, declaration, nullptr, owner, this_local,
                       lowered.is_const_method, generic.unit, std::move(bindings),
                       std::move(body_values), is_static, std::move(instance_notes)});
  }
  coerce_generic_call_args(id, call, call_args, is_static ? 0 : 1, span);
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  inference_evidence_origin_ = saved_evidence_origin;
  args = std::move(call_args);
  (void)inference_failed;
  return id;
}
}  // namespace muc
