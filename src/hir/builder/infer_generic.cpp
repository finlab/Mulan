// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      generic declaration candidate return-type query and declaration-unit lowering
// not:       concrete overload sets or expression rules (see infer_overload.cpp, infer_expr.cpp)
// pass:      sema → hir
// concept:   generic call type inference

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"
#include "hir/builder/infer_shared.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

using namespace infer_detail;

TypeId HirBuilder::lower_in_decl_unit(
    const ast::TypeExpr& type, std::uint32_t unit,
    const std::unordered_map<InternedString, TypeId>& bindings) {
  const std::uint32_t saved_unit = current_unit_;
  const std::optional<std::uint32_t> saved_consumer = conformance_consumer_override_;
  auto saved_bindings = type_bindings_;
  auto saved_values = value_bindings_;
  current_unit_ = unit;
  conformance_consumer_override_ = saved_unit;
  type_bindings_.clear();
  for (const auto& [name, bound] : bindings) type_bindings_[name] = bound;
  value_bindings_.clear();
  const TypeId result = lower_type(type);
  current_unit_ = saved_unit;
  conformance_consumer_override_ = saved_consumer;
  type_bindings_ = std::move(saved_bindings);
  value_bindings_ = std::move(saved_values);
  return result;
}

std::optional<TypeId> HirBuilder::infer_generic_decl_return(
    const ast::FuncDecl& declaration, std::uint32_t unit,
    const std::vector<std::pair<InternedString, TypeId>>& owner_bindings,
    const ast::CallExpr& call, TypeId expected, InferState& state, bool& rejected) {
  rejected = false;
  if (declaration.return_type == nullptr) return std::nullopt;
  for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
    if (i < declaration.value_params.size() && declaration.value_params[i]) {
      return std::nullopt;
    }
  }
  for (const ast::Expr* value_arg : call.value_args) {
    if (value_arg != nullptr) return std::nullopt;
  }
  if (call.args.size() > declaration.params.size()) {
    rejected = true;
    return std::nullopt;
  }
  for (std::size_t i = call.args.size(); i < declaration.params.size(); ++i) {
    if (declaration.params[i].default_value == nullptr) {
      rejected = true;
      return std::nullopt;
    }
  }
  std::unordered_map<InternedString, TypeId> bindings;
  for (const auto& [param, type] : owner_bindings) bindings.emplace(param, type);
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
  if (!call.type_args.empty()) {
    if (call.type_args.size() > declaration.type_params.size()) {
      rejected = true;
      return std::nullopt;
    }
    std::size_t type_index = 0;
    for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
      if (i < declaration.value_params.size() && declaration.value_params[i]) continue;
      if (type_index >= call.type_args.size()) break;
      const ast::TypeExpr* argument = call.type_args[type_index++];
      if (argument == nullptr) return std::nullopt;
      const TypeId lowered = lower_type(*argument);
      if (!types_.valid(lowered) || types_.is_error(lowered)) return std::nullopt;
      bindings[declaration.type_params[i]] = lowered;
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
  enum class MatchMode { Strict, Expected };
  const auto match_pattern = [&](const auto& self, const ast::TypeExpr* pattern,
                                 TypeId actual, MatchMode mode) -> bool {
    if (pattern == nullptr) return true;
    if (!types_.valid(actual) || types_.is_error(actual)) {
      if (mode == MatchMode::Strict) pattern_undecidable = true;
      return true;
    }
    if (types_.is_void(actual) || types_.is_null(actual)) return true;
    actual = types_.unqualified(actual);
    if (const auto param = is_type_param(pattern); param.has_value()) {
      const auto existing = bindings.find(*param);
      if (existing == bindings.end()) {
        bindings[*param] = actual;
        return true;
      }
      if (types_.unqualified(existing->second) == actual) return true;
      return mode == MatchMode::Expected;
    }
    switch (pattern->kind) {
      case ast::NodeKind::PointerType: {
        if (types_.is_pointer(actual) || types_.kind(actual) == TypeKind::Array) {
          return self(self, static_cast<const ast::PointerType&>(*pattern).element,
                      types_.info(actual).element, mode);
        }
        return false;
      }
      case ast::NodeKind::ArrayType: {
        const auto& array_pattern = static_cast<const ast::ArrayType&>(*pattern);
        const bool dynamic = array_pattern.length == nullptr;
        if (types_.kind(actual) == TypeKind::Array || types_.is_dynamic_array(actual)) {
          if (!dynamic && types_.kind(actual) != TypeKind::Array) return false;
          return self(self, array_pattern.element, types_.info(actual).element, mode);
        }
        return false;
      }
      case ast::NodeKind::FunctionType: {
        if (!types_.is_function_pointer(actual) && !types_.is_delegate(actual)) {
          return false;
        }
        const auto& function = static_cast<const ast::FunctionType&>(*pattern);
        const TypeInfo& info = types_.info(actual);
        const auto callable_mode = [](ast::ParamMode param_mode) {
          if (param_mode == ast::ParamMode::Ref) return CallableParamMode::Ref;
          if (param_mode == ast::ParamMode::ConstRef) return CallableParamMode::ConstRef;
          return CallableParamMode::Value;
        };
        for (std::size_t i = 0; i < function.params.size() && i < info.fields.size(); ++i) {
          const CallableParamMode pattern_mode =
              i < function.param_modes.size() ? callable_mode(function.param_modes[i])
                                              : CallableParamMode::Value;
          const CallableParamMode actual_mode =
              i < info.param_modes.size() ? info.param_modes[i] : CallableParamMode::Value;
          if (pattern_mode != actual_mode) return false;
          if (!self(self, function.params[i], info.fields[i].type, mode)) return false;
        }
        return self(self, function.return_type, info.element, mode);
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
          return self(self, generic.args[0], types_.info(actual).element, mode);
        }
        if (const auto found = generic_instance_args_.find(actual.value());
            found != generic_instance_args_.end() && found->second.name == name) {
          std::size_t type_index = 0;
          for (const ast::TypeExpr* argument : generic.args) {
            if (argument == nullptr) continue;
            if (type_index >= found->second.type_arguments.size()) break;
            if (!self(self, argument, found->second.type_arguments[type_index++], mode)) {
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
            return self(self, generic.args[0], *some, mode);
          }
          return mode == MatchMode::Expected;
        }
        if (name == "Result" && generic.args.size() == 2) {
          bool matched = true;
          bool any = false;
          if (const auto ok = payload_of("Ok", 0); ok.has_value()) {
            any = true;
            matched = self(self, generic.args[0], *ok, mode) && matched;
          }
          if (const auto err = payload_of("Err", 0); err.has_value()) {
            any = true;
            matched = self(self, generic.args[1], *err, mode) && matched;
          }
          return any ? matched : mode == MatchMode::Expected;
        }
        return false;
      }
      default: {
        const TypeId lowered = lower_in_decl_unit(*pattern, unit, bindings);
        if (!types_.valid(lowered) || types_.is_error(lowered)) {
          if (mode == MatchMode::Strict) pattern_undecidable = true;
          return mode == MatchMode::Strict;
        }
        return types_.unqualified(lowered) == types_.unqualified(actual);
      }
    }
  };
  const auto is_adaptive_expr = [&](const ast::Expr* argument) -> bool {
    const ast::Expr* cur = unwrap_parens(argument);
    if (cur == nullptr) return false;
    if (cur->kind == ast::NodeKind::Unary) {
      const auto& unary = static_cast<const ast::UnaryExpr&>(*cur);
      if (unary.op == UnaryOp::Negate) cur = unwrap_parens(unary.operand);
    }
    if (cur == nullptr) return false;
    switch (cur->kind) {
      case ast::NodeKind::IntLiteral: {
        const auto& literal = static_cast<const ast::IntLiteral&>(*cur);
        return literal.suffix == IntSuffix::None;
      }
      case ast::NodeKind::NullLiteral:
      case ast::NodeKind::LambdaExpr:
      case ast::NodeKind::ArrayLiteral: return true;
      case ast::NodeKind::Identifier: {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(*cur);
        return interner_.view(identifier.name) == "None" && !find_local(identifier.name).has_value();
      }
      case ast::NodeKind::Call: {
        const auto& inner = static_cast<const ast::CallExpr&>(*cur);
        if (inner.callee != nullptr && inner.callee->kind == ast::NodeKind::Identifier) {
          const auto& callee = static_cast<const ast::IdentifierExpr&>(*inner.callee);
          const std::string_view name = interner_.view(callee.name);
          return name == "Some" || name == "Ok" || name == "Err";
        }
        return false;
      }
      default: return false;
    }
  };
  const auto mode_feasible = [&](const ast::Expr* argument, ast::ParamMode ast_mode) -> bool {
    if (argument == nullptr) return true;
    const hir::ParamMode param = param_mode(ast_mode);
    if (param == hir::ParamMode::Value || param == hir::ParamMode::Const) return true;
    const bool move_expr = unwrap_move_expr(argument) != nullptr;
    const bool is_place = place_capable_expr(*argument);
    const bool is_const = is_place && guess_place_is_const(*argument);
    if (param == hir::ParamMode::Ref) return is_place && !is_const && !move_expr;
    if (param == hir::ParamMode::ConstRef) return is_place && !move_expr;
    if (param == hir::ParamMode::Move) return move_expr || !is_place;
    return true;
  };
  std::vector<bool> done_flags(call.args.size(), false);
  std::size_t remaining = call.args.size();
  while (remaining > 0) {
    bool progress = false;
    for (int phase = 0; phase < 2 && !progress; ++phase) {
      for (std::size_t i = 0; i < call.args.size(); ++i) {
        if (done_flags[i]) continue;
        const bool adaptive = is_adaptive_expr(call.args[i]);
        if ((phase == 0 && adaptive) || (phase == 1 && !adaptive)) continue;
        const ast::TypeExpr* pattern =
            i < declaration.params.size() ? declaration.params[i].type : nullptr;
        const bool param_unbound = pattern != nullptr && mentions_unbound(mentions_unbound, pattern);
        TypeId expected_arg{};
        if (!param_unbound && pattern != nullptr) {
          const TypeId lowered = lower_in_decl_unit(*pattern, unit, bindings);
          if (!types_.valid(lowered) || types_.is_error(lowered)) {
            // A pattern that cannot be lowered yet stays undecidable for this candidate.
            return std::nullopt;
          }
          expected_arg = lowered;
        }
        const auto actual = infer_expr_impl(*call.args[i], expected_arg, state);
        if (!actual.has_value()) continue;
        if (!mode_feasible(call.args[i], declaration.params[i].mode)) {
          rejected = true;
          return std::nullopt;
        }
        if (pattern != nullptr) {
          if (!match_pattern(match_pattern, pattern, *actual, MatchMode::Strict)) {
            rejected = true;
            return std::nullopt;
          }
          if (pattern_undecidable) return std::nullopt;
        }
        done_flags[i] = true;
        --remaining;
        progress = true;
      }
    }
    if (!progress) break;
  }
  if (remaining > 0) return std::nullopt;
  if (expected.valid() && !types_.is_error(expected) &&
      !types_.contains_infer(expected) && declaration.return_type != nullptr) {
    auto trial = bindings;
    auto match_expected = [&](const auto& self, const ast::TypeExpr* pattern,
                              TypeId actual) -> bool {
      if (pattern == nullptr) return true;
      if (!types_.valid(actual) || types_.is_error(actual)) return false;
      actual = types_.unqualified(actual);
      if (const auto param = is_type_param(pattern); param.has_value()) {
        const auto existing = trial.find(*param);
        if (existing == trial.end()) {
          trial[*param] = actual;
          return true;
        }
        return true;
      }
      switch (pattern->kind) {
        case ast::NodeKind::PointerType:
          if (types_.is_pointer(actual) || types_.kind(actual) == TypeKind::Array) {
            return self(self, static_cast<const ast::PointerType&>(*pattern).element,
                        types_.info(actual).element);
          }
          return false;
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
          for (std::size_t i = 0; i < function.params.size() && i < info.fields.size(); ++i) {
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
          const TypeId lowered = lower_in_decl_unit(*pattern, unit, trial);
          if (!types_.valid(lowered) || types_.is_error(lowered)) return false;
          return types_.unqualified(lowered) == types_.unqualified(actual);
        }
      }
    };
    if (match_expected(match_expected, declaration.return_type, expected)) {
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
    rejected = true;
    return std::nullopt;
  }
  if (mentions_unbound(mentions_unbound, declaration.return_type)) return std::nullopt;
  const TypeId result = lower_in_decl_unit(*declaration.return_type, unit, bindings);
  if (!types_.valid(result) || types_.is_error(result)) return std::nullopt;
  return result;
}

}  // namespace muc
