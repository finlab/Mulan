// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      shared generic-candidate matching for overload and generic selection
// not:       expression inference rules (infer_*.cpp) or HIR lowering
// pass:      sema → hir
// concept:   overload resolution

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"
#include "hir/builder/infer_shared.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;
using namespace infer_detail;

bool HirBuilder::bind_expected_type_pattern(
    const ast::TypeExpr* pattern, TypeId actual, std::uint32_t unit,
    const ast::FuncDecl& declaration,
    const std::vector<std::pair<InternedString, TypeId>>& owner_bindings,
    std::unordered_map<InternedString, TypeId>& bindings) {
  const auto owner_param = [&](InternedString name) {
    for (const auto& [param, bound] : owner_bindings) {
      (void)bound;
      if (param == name) return true;
    }
    return false;
  };
  const auto type_param_of = [&](const ast::TypeExpr* type) -> std::optional<InternedString> {
    if (type == nullptr || type->kind != ast::NodeKind::NamedType) return std::nullopt;
    const auto& named = static_cast<const ast::NamedType&>(*type);
    if (owner_param(named.name)) return named.name;
    for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
      if (declaration.type_params[i] != named.name) continue;
      if (i < declaration.value_params.size() && declaration.value_params[i]) {
        return std::nullopt;
      }
      return named.name;
    }
    return std::nullopt;
  };
  const auto visit = [&](const auto& self, const ast::TypeExpr* pat,
                         TypeId act) -> bool {
    if (pat == nullptr) return true;
    if (!types_.valid(act) || types_.is_error(act) || types_.is_null(act)) return false;
    act = types_.unqualified(act);
    if (const auto param = type_param_of(pat); param.has_value()) {
      if (!bindings.contains(*param)) bindings[*param] = act;
      return true;
    }
    switch (pat->kind) {
      case ast::NodeKind::PointerType: {
        if (types_.is_pointer(act) || types_.kind(act) == TypeKind::Array) {
          return self(self, static_cast<const ast::PointerType&>(*pat).element,
                      types_.info(act).element);
        }
        return false;
      }
      case ast::NodeKind::ArrayType: {
        const auto& array_pattern = static_cast<const ast::ArrayType&>(*pat);
        const bool dynamic = array_pattern.length == nullptr;
        if (types_.kind(act) == TypeKind::Array || types_.is_dynamic_array(act)) {
          if (!dynamic && types_.kind(act) != TypeKind::Array) return false;
          return self(self, array_pattern.element, types_.info(act).element);
        }
        return false;
      }
      case ast::NodeKind::FunctionType: {
        if (!types_.is_function_pointer(act) && !types_.is_delegate(act)) return false;
        const auto& function = static_cast<const ast::FunctionType&>(*pat);
        const TypeInfo& info = types_.info(act);
        if (function.params.size() != info.fields.size()) return false;
        const auto callable_mode = [](ast::ParamMode ast_mode) {
          if (ast_mode == ast::ParamMode::Ref) return CallableParamMode::Ref;
          if (ast_mode == ast::ParamMode::ConstRef) return CallableParamMode::ConstRef;
          return CallableParamMode::Value;
        };
        for (std::size_t i = 0; i < function.params.size(); ++i) {
          const CallableParamMode pattern_mode =
              i < function.param_modes.size() ? callable_mode(function.param_modes[i])
                                              : CallableParamMode::Value;
          const CallableParamMode actual_mode =
              i < info.param_modes.size() ? info.param_modes[i] : CallableParamMode::Value;
          if (pattern_mode != actual_mode) return false;
          if (!self(self, function.params[i], info.fields[i].type)) return false;
        }
        return self(self, function.return_type, info.element);
      }
      case ast::NodeKind::GenericType: {
        const auto& generic = static_cast<const ast::GenericType&>(*pat);
        std::string_view name = interner_.view(generic.name);
        if (const std::size_t dot = name.rfind('.');
            dot != std::string_view::npos) {
          name = name.substr(dot + 1);
        }
        if (name == "Elements" && generic.args.size() == 1 &&
            generic.args[0] != nullptr &&
            (types_.is_elements(act) || types_.kind(act) == TypeKind::Array ||
             types_.is_dynamic_array(act))) {
          return self(self, generic.args[0], types_.info(act).element);
        }
        if (const auto found = generic_instance_args_.find(act.value());
            found != generic_instance_args_.end() && found->second.name == name) {
          std::size_t type_index = 0;
          for (const ast::TypeExpr* argument : generic.args) {
            if (argument == nullptr) continue;
            if (type_index >= found->second.type_arguments.size()) break;
            if (!self(self, argument, found->second.type_arguments[type_index++])) {
              return false;
            }
          }
          return true;
        }
        if (!types_.is_variant(act)) return false;
        const TypeInfo& info = types_.info(act);
        const auto payload_of = [&](std::string_view alternative_name,
                                    std::size_t index) -> std::optional<TypeId> {
          for (const VariantAlt& alternative : info.alternatives) {
            if (alternative.name == alternative_name &&
                index < alternative.payload.size()) {
              return alternative.payload[index];
            }
          }
          return std::nullopt;
        };
        if (name == "Option" && generic.args.size() == 1) {
          if (const auto some = payload_of("Some", 0); some.has_value()) {
            return self(self, generic.args[0], *some);
          }
          return false;
        }
        if (name == "Result" && generic.args.size() == 2) {
          if (const auto ok = payload_of("Ok", 0); ok.has_value()) {
            if (!self(self, generic.args[0], *ok)) return false;
          }
          if (const auto err = payload_of("Err", 0); err.has_value()) {
            if (!self(self, generic.args[1], *err)) return false;
          }
          return payload_of("Ok", 0).has_value() || payload_of("Err", 0).has_value();
        }
        return false;
      }
      default: {
        const TypeId lowered = lower_in_decl_unit(*pat, unit, bindings);
        if (!types_.valid(lowered) || types_.is_error(lowered)) return false;
        return types_.unqualified(lowered) == act;
      }
    }
  };
  return visit(visit, pattern, actual);
}

HirBuilder::GenericCandidateMatch HirBuilder::match_generic_candidate(
    const ast::FuncDecl& declaration, std::uint32_t unit,
    const std::vector<std::pair<InternedString, TypeId>>& owner_bindings,
    const ast::CallExpr& call, const std::vector<CallArgumentInfo>& arguments,
    const std::vector<TypeId>* explicit_types, TypeId expected, InferQueryState* state) {
  InferQueryState local_state;
  InferQueryState& infer_state = state != nullptr ? *state : local_state;
  GenericCandidateMatch result;
  if (arguments.size() > declaration.params.size()) {
    result.rejected = true;
    return result;
  }
  for (std::size_t i = arguments.size(); i < declaration.params.size(); ++i) {
    if (declaration.params[i].default_value == nullptr) {
      result.rejected = true;
      return result;
    }
  }
  bool has_value_params = false;
  for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
    if (i < declaration.value_params.size() && declaration.value_params[i]) {
      has_value_params = true;
      break;
    }
  }
  std::vector<int> mode_ranks(arguments.size(), 0);
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    const std::optional<int> rank = argument_mode_rank(
        arguments[i].category, param_mode(declaration.params[i].mode));
    if (!rank.has_value()) {
      result.rejected = true;
      return result;
    }
    mode_ranks[i] = *rank;
  }
  if (has_value_params) {
    // Value parameters are bound during lowering (array lengths, explicit value
    // arguments); selection only checks arity/modes and seeds explicit type arguments.
    std::unordered_map<InternedString, TypeId> value_case_bindings(owner_bindings.begin(),
                                                                   owner_bindings.end());
    if (explicit_types != nullptr) {
      if (explicit_types->size() > declaration.type_params.size()) {
        result.rejected = true;
        return result;
      }
      std::size_t type_index = 0;
      for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
        if (i < declaration.value_params.size() && declaration.value_params[i]) continue;
        if (type_index >= explicit_types->size()) break;
        const TypeId explicit_type = (*explicit_types)[type_index++];
        if (types_.valid(explicit_type) && !types_.is_error(explicit_type)) {
          value_case_bindings[declaration.type_params[i]] =
              types_.unqualified(explicit_type);
        }
      }
    }
    result.quality.reserve(arguments.size());
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      result.quality.emplace_back(1, mode_ranks[i]);
    }
    result.bindings = std::move(value_case_bindings);
    return result;
  }
  std::unordered_map<InternedString, TypeId> bindings(owner_bindings.begin(),
                                                      owner_bindings.end());
  const auto owner_param = [&](InternedString name) {
    for (const auto& [param, bound] : owner_bindings) {
      (void)bound;
      if (param == name) return true;
    }
    return false;
  };
  const auto is_type_param = [&](const ast::TypeExpr* type) -> std::optional<InternedString> {
    if (type == nullptr || type->kind != ast::NodeKind::NamedType) return std::nullopt;
    const auto& named = static_cast<const ast::NamedType&>(*type);
    if (owner_param(named.name)) return named.name;
    for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
      if (declaration.type_params[i] != named.name) continue;
      if (i < declaration.value_params.size() && declaration.value_params[i]) {
        return std::nullopt;
      }
      return named.name;
    }
    return std::nullopt;
  };
  if (explicit_types != nullptr) {
    if (explicit_types->size() > declaration.type_params.size()) {
      result.rejected = true;
      return result;
    }
    std::size_t type_index = 0;
    for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
      if (i < declaration.value_params.size() && declaration.value_params[i]) continue;
      if (type_index >= explicit_types->size()) break;
      const TypeId explicit_type = (*explicit_types)[type_index++];
      if (types_.valid(explicit_type) && !types_.is_error(explicit_type)) {
        bindings[declaration.type_params[i]] = types_.unqualified(explicit_type);
      }
    }
  }
  const auto mentions_unbound = [&](const auto& self, const ast::TypeExpr* type) -> bool {
    if (type == nullptr) return false;
    if (const auto param = is_type_param(type); param.has_value()) {
      return !bindings.contains(*param);
    }
    switch (type->kind) {
      case ast::NodeKind::GenericType: {
        for (const ast::TypeExpr* argument :
             static_cast<const ast::GenericType&>(*type).args) {
          if (argument != nullptr && self(self, argument)) return true;
        }
        return false;
      }
      case ast::NodeKind::PointerType:
        return self(self, static_cast<const ast::PointerType&>(*type).element);
      case ast::NodeKind::ArrayType:
        return self(self, static_cast<const ast::ArrayType&>(*type).element);
      case ast::NodeKind::FunctionType: {
        const auto& function = static_cast<const ast::FunctionType&>(*type);
        for (const ast::TypeExpr* parameter : function.params) {
          if (parameter != nullptr && self(self, parameter)) return true;
        }
        return self(self, function.return_type);
      }
      default: return false;
    }
  };
  bool pattern_undecidable = false;
  const auto match_pattern = [&](const auto& self, const ast::TypeExpr* pattern,
                                 TypeId actual) -> bool {
    if (pattern == nullptr) return true;
    if (!types_.valid(actual) || types_.is_error(actual)) return true;
    if (types_.is_void(actual) || types_.is_null(actual)) return true;
    actual = types_.unqualified(actual);
    if (const auto param = is_type_param(pattern); param.has_value()) {
      const auto existing = bindings.find(*param);
      if (existing == bindings.end()) {
        bindings[*param] = actual;
        return true;
      }
      return types_.unqualified(existing->second) == actual;
    }
    switch (pattern->kind) {
      case ast::NodeKind::PointerType: {
        if (types_.is_pointer(actual) || types_.kind(actual) == TypeKind::Array) {
          return self(self, static_cast<const ast::PointerType&>(*pattern).element,
                      types_.info(actual).element);
        }
        return false;
      }
      case ast::NodeKind::ArrayType: {
        const auto& array_pattern = static_cast<const ast::ArrayType&>(*pattern);
        const bool dynamic = array_pattern.length == nullptr;
        if (types_.kind(actual) == TypeKind::Array || types_.is_dynamic_array(actual)) {
          if (!dynamic && types_.kind(actual) != TypeKind::Array) return false;
          return self(self, array_pattern.element, types_.info(actual).element);
        }
        return false;
      }
      case ast::NodeKind::FunctionType: {
        if (!types_.is_function_pointer(actual) && !types_.is_delegate(actual)) {
          return false;
        }
        const auto& function = static_cast<const ast::FunctionType&>(*pattern);
        const TypeInfo& info = types_.info(actual);
        const auto callable_mode = [](ast::ParamMode ast_mode) {
          if (ast_mode == ast::ParamMode::Ref) return CallableParamMode::Ref;
          if (ast_mode == ast::ParamMode::ConstRef) return CallableParamMode::ConstRef;
          return CallableParamMode::Value;
        };
        for (std::size_t i = 0; i < function.params.size() && i < info.fields.size(); ++i) {
          const CallableParamMode pattern_mode =
              i < function.param_modes.size() ? callable_mode(function.param_modes[i])
                                              : CallableParamMode::Value;
          const CallableParamMode actual_mode =
              i < info.param_modes.size() ? info.param_modes[i] : CallableParamMode::Value;
          if (pattern_mode != actual_mode) return false;
          if (!self(self, function.params[i], info.fields[i].type)) return false;
        }
        return self(self, function.return_type, info.element);
      }
      case ast::NodeKind::GenericType: {
        const auto& generic = static_cast<const ast::GenericType&>(*pattern);
        std::string_view name = interner_.view(generic.name);
        if (const std::size_t dot = name.rfind('.');
            dot != std::string_view::npos) {
          name = name.substr(dot + 1);
        }
        if (name == "Elements" && generic.args.size() == 1 &&
            generic.args[0] != nullptr &&
            (types_.is_elements(actual) || types_.kind(actual) == TypeKind::Array ||
             types_.is_dynamic_array(actual))) {
          return self(self, generic.args[0], types_.info(actual).element);
        }
        if (const auto found = generic_instance_args_.find(actual.value());
            found != generic_instance_args_.end() && found->second.name == name) {
          std::size_t type_index = 0;
          for (const ast::TypeExpr* argument : generic.args) {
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
            if (alternative.name == alternative_name &&
                index < alternative.payload.size()) {
              return alternative.payload[index];
            }
          }
          return std::nullopt;
        };
        if (name == "Option" && generic.args.size() == 1) {
          if (const auto some = payload_of("Some", 0); some.has_value()) {
            return self(self, generic.args[0], *some);
          }
          return true;
        }
        if (name == "Result" && generic.args.size() == 2) {
          bool matched = true;
          bool any = false;
          if (const auto ok = payload_of("Ok", 0); ok.has_value()) {
            any = true;
            matched = self(self, generic.args[0], *ok) && matched;
          }
          if (const auto err = payload_of("Err", 0); err.has_value()) {
            any = true;
            matched = self(self, generic.args[1], *err) && matched;
          }
          return any ? matched : true;
        }
        return false;
      }
      default: {
        const TypeId lowered = lower_in_decl_unit(*pattern, unit, bindings);
        if (!types_.valid(lowered) || types_.is_error(lowered)) {
          pattern_undecidable = true;
          return true;
        }
        return types_.unqualified(lowered) == actual;
      }
    }
  };
  const auto is_literal_arg = [&](const ast::Expr* argument) -> bool {
    const ast::Expr* cur = unwrap_parens(argument);
    if (cur != nullptr && cur->kind == ast::NodeKind::Unary) {
      const auto& unary = static_cast<const ast::UnaryExpr&>(*cur);
      if (unary.op == UnaryOp::Negate) cur = unwrap_parens(unary.operand);
    }
    if (cur == nullptr) return false;
    switch (cur->kind) {
      case ast::NodeKind::IntLiteral:
      case ast::NodeKind::FloatLiteral:
      case ast::NodeKind::BoolLiteral:
      case ast::NodeKind::CharLiteral:
      case ast::NodeKind::StringLiteral:
      case ast::NodeKind::FString:
      case ast::NodeKind::NullLiteral: return true;
      default: return false;
    }
  };
  const std::size_t arg_count = call.args.size();
  std::vector<bool> done_flags(arg_count, false);
  std::size_t remaining = arg_count;
  const auto attempt_argument = [&](std::size_t i) -> int {
    const ast::TypeExpr* pattern = declaration.params[i].type;
    const bool param_unbound =
        pattern != nullptr && mentions_unbound(mentions_unbound, pattern);
    TypeId expected_arg{};
    if (pattern != nullptr && !param_unbound) {
      const TypeId lowered = lower_in_decl_unit(*pattern, unit, bindings);
      if (!types_.valid(lowered) || types_.is_error(lowered)) {
        // Preserve the legacy behaviour: an undecidable concrete pattern keeps the
        // candidate and contributes no binding for this argument.
        return 0;
      }
      expected_arg = lowered;
    }
    const std::optional<TypeId> actual =
        infer_expr_impl(*call.args[i], expected_arg, infer_state);
    if (!actual.has_value()) return 0;
    if (pattern != nullptr) {
      if (!match_pattern(match_pattern, pattern, *actual)) return -1;
      if (pattern_undecidable) {
        pattern_undecidable = false;
        return 0;
      }
    }
    done_flags[i] = true;
    --remaining;
    return 1;
  };
  while (remaining > 0) {
    bool progress = false;
    // Non-literal arguments bind type parameters first; literal and adaptive arguments
    // follow once the parameter type is known (S01.4.R03, S10.4.R04.4).
    for (int phase = 0; phase < 2 && !progress; ++phase) {
      for (std::size_t i = 0; i < arg_count; ++i) {
        if (done_flags[i]) continue;
        const bool literal = is_literal_arg(call.args[i]);
        if ((phase == 0 && literal) || (phase == 1 && !literal)) continue;
        const int outcome = attempt_argument(i);
        if (outcome < 0) {
          result.rejected = true;
          return result;
        }
        if (outcome > 0) progress = true;
      }
    }
    if (!progress) break;
  }
  if (expected.valid() && !types_.is_error(expected) && !types_.contains_infer(expected) &&
      declaration.return_type != nullptr) {
    auto trial = bindings;
    if (bind_expected_type_pattern(declaration.return_type, expected, unit, declaration,
                                   owner_bindings, trial)) {
      bindings = std::move(trial);
    }
  }
  {
    const std::uint32_t saved_unit = current_unit_;
    const std::optional<std::uint32_t> saved_consumer = conformance_consumer_override_;
    auto saved_bindings = type_bindings_;
    auto saved_values = value_bindings_;
    current_unit_ = unit;
    conformance_consumer_override_ = saved_unit;
    type_bindings_.clear();
    for (const auto& [name, bound] : bindings) type_bindings_[name] = bound;
    value_bindings_.clear();
    infer_constraint_bindings(declaration, bindings);
    current_unit_ = saved_unit;
    conformance_consumer_override_ = saved_consumer;
    type_bindings_ = std::move(saved_bindings);
    value_bindings_ = std::move(saved_values);
  }
  bool viable = true;
  {
    const std::uint32_t saved_unit = current_unit_;
    const std::optional<std::uint32_t> saved_consumer = conformance_consumer_override_;
    auto saved_bindings = type_bindings_;
    auto saved_values = value_bindings_;
    current_unit_ = unit;
    conformance_consumer_override_ = saved_unit;
    type_bindings_.clear();
    for (const auto& [name, bound] : bindings) type_bindings_[name] = bound;
    value_bindings_.clear();
    for (std::size_t i = 0; i < declaration.type_params.size() && viable; ++i) {
      const bool is_value =
          i < declaration.value_params.size() && declaration.value_params[i];
      if (is_value || i >= declaration.type_constraints.size()) continue;
      const ast::ConstraintExpr* constraint = declaration.type_constraints[i];
      if (constraint == nullptr) continue;
      const auto bound = bindings.find(declaration.type_params[i]);
      if (bound == bindings.end()) continue;
      if (evaluate_constraint(types_.unqualified(bound->second), *constraint) ==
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
      if (evaluate_constraint(types_.unqualified(bound->second), *constraint) ==
          ConstraintOutcome::Unsatisfied) {
        viable = false;
      }
    }
    current_unit_ = saved_unit;
    conformance_consumer_override_ = saved_consumer;
    type_bindings_ = std::move(saved_bindings);
    value_bindings_ = std::move(saved_values);
  }
  if (!viable) {
    result.rejected = true;
    return result;
  }
  result.quality.reserve(arg_count);
  for (std::size_t i = 0; i < arg_count; ++i) {
    result.quality.emplace_back(1, mode_ranks[i]);
  }
  result.bindings = std::move(bindings);
  return result;
}


std::optional<std::vector<std::pair<int, int>>> HirBuilder::match_arguments_with_expected(
    const std::vector<CallArgumentInfo>& arguments, const std::vector<ast::Expr*>& args,
    const std::vector<OverloadParameter>& parameters, InferQueryState* state) {
  if (parameters.size() != arguments.size()) return std::nullopt;
  InferQueryState local_state;
  InferQueryState& infer_state = state != nullptr ? *state : local_state;
  std::vector<CallArgumentInfo> specialized = arguments;
  for (std::size_t i = 0; i < specialized.size() && i < args.size(); ++i) {
    if (args[i] == nullptr) continue;
    if (specialized[i].bare_alternative.valid()) continue;
    if (!types_.valid(parameters[i].type) || types_.is_error(parameters[i].type)) continue;
    if (const auto inferred = infer_expr_impl(*args[i], parameters[i].type, infer_state);
        inferred.has_value()) {
      specialized[i].type = *inferred;
      specialized[i].has_type = true;
    }
  }
  return rank_call_arguments(specialized, parameters);
}

std::optional<std::vector<std::pair<int, int>>> HirBuilder::match_concrete_candidate(
    FuncId id, std::size_t first_param, const std::vector<ast::Expr*>& args,
    const std::vector<CallArgumentInfo>& arguments, InferQueryState* state) {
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
  return match_arguments_with_expected(ranked_arguments, args, parameters, state);
}

}  // namespace muc
