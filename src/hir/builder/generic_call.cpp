// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      generic call instantiation and type-constraint checking
// not:       non-generic call lowering
// pass:      sema → hir
// concept:   generic calls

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

namespace {

bool constraint_uses_shared_capability(const ast::ConstraintExpr& constraint,
                                       const StringInterner& interner) {
  if (constraint.kind == ast::ConstraintExpr::Kind::And ||
      constraint.kind == ast::ConstraintExpr::Kind::Or) {
    if (constraint.lhs != nullptr &&
        constraint_uses_shared_capability(*constraint.lhs, interner)) {
      return true;
    }
    return constraint.rhs != nullptr &&
           constraint_uses_shared_capability(*constraint.rhs, interner);
  }
  if (!constraint.predicate.valid()) return false;
  const std::string_view name = interner.view(constraint.predicate);
  return name == "sendable" || name == "shareable" || name == "const_shareable";
}

}  // namespace

using namespace hir_detail;

std::optional<FuncId> HirBuilder::resolve_generic_call(
    const GenericFuncDecl& generic, InternedString name, const ast::CallExpr& call, Span span,
    std::vector<HirExprId>& args, const std::vector<TypeId>* explicit_types,
    TypeId expected) {
  const ast::FuncDecl* declaration = generic.declaration;
  std::size_t required_params = declaration->params.size();
  while (required_params > 0 &&
         declaration->params[required_params - 1].default_value != nullptr) {
    --required_params;
  }
  if (call.args.size() < required_params ||
      call.args.size() > declaration->params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "function '" + std::string(interner_.view(name)) + "' expects " +
              std::to_string(required_params) + " to " +
              std::to_string(declaration->params.size()) + " argument(s), got " +
              std::to_string(call.args.size()));
  }
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  args.clear();
  if (explicit_types != nullptr) {
    if (explicit_types->size() > declaration->type_params.size()) {
      error(span, DiagId::SemaArgumentCount,
            "generic function expects at most " +
                std::to_string(declaration->type_params.size()) +
                " type argument(s), got " + std::to_string(explicit_types->size()));
    } else {
      // Partial explicit lists are completed by inference from arguments and the target type.
      std::size_t type_index = 0;
      for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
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
                  "generic function expects a value argument for '" +
                      std::string(interner_.view(declaration->type_params[i])) + "'");
          }
          continue;
        }
        if (type_index < explicit_types->size()) {
          type_bindings_[declaration->type_params[i]] = (*explicit_types)[type_index++];
        }
      }
    }
  }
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
  struct InferenceConflict {
    InternedString param;
    TypeId first = TypeId{};
    TypeId second = TypeId{};
    std::size_t first_arg = 0;
    std::size_t second_arg = 0;
    bool target = false;
  };
  struct ShapeFailure {
    std::size_t argument = 0;
    const ast::TypeExpr* pattern = nullptr;
    TypeId actual = TypeId{};
    std::vector<InternedString> unbound;
  };
  std::vector<ShapeFailure> shape_failures;
  std::optional<InferenceConflict> inference_conflict;
  // `infer_argument` is the current argument index; `infer_target` marks target-type inference.
  std::size_t infer_argument = std::string::npos;
  bool infer_target = false;
  std::unordered_set<InternedString> inferred_params;
  std::unordered_map<InternedString, std::size_t> inferred_at;
  std::unordered_set<InternedString> target_bound;
  const auto collect_pattern_params = [&](const auto& self, const ast::TypeExpr* type,
                                          std::vector<InternedString>& out) -> void {
    if (type == nullptr) return;
    if (const auto param = is_type_param(type); param.has_value()) {
      if (std::find(out.begin(), out.end(), *param) == out.end()) out.push_back(*param);
      return;
    }
    if (type->kind == ast::NodeKind::GenericType) {
      for (const ast::TypeExpr* argument :
           static_cast<const ast::GenericType&>(*type).args) {
        self(self, argument, out);
      }
      return;
    }
    if (type->kind == ast::NodeKind::PointerType) {
      self(self, static_cast<const ast::PointerType&>(*type).element, out);
      return;
    }
    if (type->kind == ast::NodeKind::ArrayType) {
      self(self, static_cast<const ast::ArrayType&>(*type).element, out);
      return;
    }
    if (type->kind == ast::NodeKind::FunctionType) {
      const auto& function = static_cast<const ast::FunctionType&>(*type);
      for (const ast::TypeExpr* parameter : function.params) self(self, parameter, out);
      self(self, function.return_type, out);
    }
  };
  const auto record_shape_failure = [&](const ast::TypeExpr* pattern, TypeId actual) {
    if (infer_target || infer_argument == std::string::npos) return;
    if (types_.is_error(actual) || types_.is_void(actual) || types_.is_null(actual)) return;
    std::vector<InternedString> parameters;
    collect_pattern_params(collect_pattern_params, pattern, parameters);
    std::vector<InternedString> unbound;
    for (InternedString parameter : parameters) {
      // A parameter the target type bound still names the expected argument shape.
      if (!type_bindings_.contains(parameter) || target_bound.contains(parameter)) {
        unbound.push_back(parameter);
      }
    }
    if (unbound.empty()) return;  // all parameters are fixed by arguments: a plain mismatch
    for (const ShapeFailure& existing : shape_failures) {
      if (existing.argument == infer_argument) return;
    }
    shape_failures.push_back({infer_argument, pattern, actual, std::move(unbound)});
  };
  // Structural inference: binds type parameters inside `Option<T>` / `Result<T, E>`,
  // pointers, arrays, and function/delegate types from the argument's type.
  const auto infer_bindings = [&](const auto& self, const ast::TypeExpr* pattern,
                                  TypeId actual) -> void {
    if (pattern == nullptr || types_.is_error(actual)) return;
    // A const-qualified target still names the same instantiated type for inference.
    if (types_.is_const(actual)) actual = types_.unqualified(actual);
    if (const auto param = is_type_param(pattern); param.has_value()) {
      if (types_.is_void(actual) || types_.is_null(actual)) return;
      if (!type_bindings_.contains(*param)) {
        type_bindings_[*param] = actual;
        if (infer_target) {
          target_bound.insert(*param);
        } else if (infer_argument != std::string::npos) {
          inferred_params.insert(*param);
          inferred_at.emplace(*param, infer_argument);
        }
      } else if (!inference_conflict) {
        const TypeId bound = type_bindings_[*param];
        if (bound != actual) {
          if (infer_target) {
            // Two parts of the target disagree. (A later argument does not override an earlier
            // target binding; see the TODO on target inference.)
            if (target_bound.contains(*param)) {
              inference_conflict = InferenceConflict{*param, bound, actual, 0, 0, true};
            }
          } else if (infer_argument != std::string::npos &&
                     inferred_params.contains(*param)) {
            inference_conflict = InferenceConflict{*param, bound, actual,
                                                   inferred_at[*param], infer_argument, false};
          }
        }
      }
      return;
    }
    if (pattern->kind == ast::NodeKind::FunctionType) {
      const auto& function = static_cast<const ast::FunctionType&>(*pattern);
      if (!types_.is_function_pointer(actual) && !types_.is_delegate(actual)) {
        record_shape_failure(pattern, actual);
        return;
      }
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
        if (pattern_mode != actual_mode) {
          record_shape_failure(pattern, actual);
          return;
        }
        self(self, function.params[i], info.fields[i].type);
      }
      self(self, function.return_type, info.element);
      return;
    }
    if (pattern->kind == ast::NodeKind::PointerType) {
      if (types_.is_pointer(actual)) {
        self(self, static_cast<const ast::PointerType&>(*pattern).element,
             types_.info(actual).element);
        return;
      }
      // A static array decays to a pointer; inference uses the element type (S10.4.R03.2).
      if (types_.kind(actual) == TypeKind::Array) {
        self(self, static_cast<const ast::PointerType&>(*pattern).element,
             types_.info(actual).element);
        return;
      }
      record_shape_failure(pattern, actual);
      return;
    }
    if (pattern->kind == ast::NodeKind::ArrayType) {
      const auto& array_pattern = static_cast<const ast::ArrayType&>(*pattern);
      const bool pattern_dynamic = array_pattern.length == nullptr;
      const bool matches =
          pattern_dynamic ? types_.is_dynamic_array(actual)
                          : types_.kind(actual) == TypeKind::Array;
      if (matches) {
        self(self, array_pattern.element, types_.info(actual).element);
      } else {
        record_shape_failure(pattern, actual);
      }
      return;
    }
    if (pattern->kind == ast::NodeKind::GenericType) {
      const auto& generic = static_cast<const ast::GenericType&>(*pattern);
      std::string_view pattern_name = interner_.view(generic.name);
      if (const std::size_t dot = pattern_name.rfind('.');
          dot != std::string_view::npos) {
        pattern_name = pattern_name.substr(dot + 1);
      }
      if (pattern_name == "Elements" && generic.args.size() == 1 &&
          generic.args[0] != nullptr) {
        TypeId element{};
        if (types_.is_elements(actual)) {
          element = types_.info(actual).element;
        } else if (types_.kind(actual) == TypeKind::Array ||
                   types_.is_dynamic_array(actual)) {
          element = types_.info(actual).element;
        }
        if (types_.valid(element) && !types_.is_error(element)) {
          self(self, generic.args[0], element);
          return;
        }
      }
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
      record_shape_failure(pattern, actual);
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
        return;
      }
    } else if (name == "Result" && generic.args.size() == 2) {
      bool matched = false;
      if (const auto ok = payload_of("Ok", 0); ok.has_value()) {
        self(self, generic.args[0], *ok);
        matched = true;
      }
      if (const auto err = payload_of("Err", 0); err.has_value()) {
        self(self, generic.args[1], *err);
        matched = true;
      }
      if (matched) return;
    }
    record_shape_failure(pattern, actual);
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
  // Target inference runs first so arguments that need a parameter type (`Some(3)`, `null`) can
  // be built against a known type instead of a separate deferral pass. Argument inference below
  // only fills parameters the target left open.
  // TODO: S10.4.R01.2 gives arguments priority over the target; that needs deferred-argument
  //       typing so this pre-pass can go away.
  if (declaration->return_type != nullptr && expected.valid() &&
      !types_.is_error(expected) && !types_.is_void(expected)) {
    infer_target = true;
    infer_argument = std::string::npos;
    infer_bindings(infer_bindings, declaration->return_type, expected);
    infer_target = false;
  }
  // Whether a parameter type still mentions an unbound type/value parameter; only then is it
  // necessary to build the argument untyped.
  const auto has_unbound_param = [&](const auto& self,
                                     const ast::TypeExpr* type) -> bool {
    if (type == nullptr) return false;
    if (const auto param = is_type_param(type); param.has_value()) {
      return !type_bindings_.contains(*param);
    }
    if (type->kind == ast::NodeKind::NamedType) {
      const auto& named = static_cast<const ast::NamedType&>(*type);
      return value_param_at(named.name) && !value_bindings_.contains(named.name);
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
      if (array.length != nullptr && array.length->kind == ast::NodeKind::Identifier) {
        const auto& length = static_cast<const ast::IdentifierExpr&>(*array.length);
        if (value_param_at(length.name) && !value_bindings_.contains(length.name)) {
          return true;
        }
      }
      return self(self, array.element);
    }
    if (type->kind == ast::NodeKind::FunctionType) {
      const auto& function = static_cast<const ast::FunctionType&>(*type);
      for (const ast::TypeExpr* parameter : function.params) {
        if (self(self, parameter)) return true;
      }
      return self(self, function.return_type);
    }
    return false;
  };
  for (std::size_t i = 0; i < call.args.size(); ++i) {
    if (i >= declaration->params.size()) {
      args.push_back(build_expr(*call.args[i], TypeId{}));
      continue;
    }
    infer_argument = i;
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
    if (parameter.has_value()) {
      if (const auto bound = type_bindings_.find(*parameter);
          bound != type_bindings_.end()) {
        // The parameter is already fixed; still detect a conflicting argument type so the
        // diagnostic explains that inference stopped (the build below reports the conversion).
        if (const auto actual = guess_expr_type(*call.args[i]); actual.has_value()) {
          infer_bindings(infer_bindings, param.type, *actual);
        }
        args.push_back(build_expr(*call.args[i], bound->second));
        continue;
      }
      const HirExprId argument = build_expr(*call.args[i], TypeId{});
      const TypeId actual = unit_.expr(argument).type;
      if (!types_.is_error(actual) && !types_.is_void(actual) &&
          !types_.is_null(actual)) {
        type_bindings_[*parameter] = actual;
        inferred_params.insert(*parameter);
        inferred_at.emplace(*parameter, i);
      }
      args.push_back(argument);
      continue;
    }
    if (mentions_type_param(mentions_type_param, param.type) ||
        mentions_value_param(mentions_value_param, param.type)) {
      if (!has_unbound_param(has_unbound_param, param.type)) {
        // All parameters are fixed, but the target may have fixed them: still check the
        // argument's shape so a mismatch names the inference step instead of only the
        // conversion (the guess is side-effect free; the real build below resolves it once).
        if (const auto actual = guess_expr_type(*call.args[i]); actual.has_value()) {
          infer_bindings(infer_bindings, param.type, *actual);
          bind_array_values(bind_array_values, param.type, *actual);
        }
        const TypeId expected_arg =
            param.type != nullptr ? lower_type(*param.type) : types_.error_type();
        args.push_back(build_expr(*call.args[i], expected_arg));
        continue;
      }
      // A bare `Some(x)` / `Ok(x)` / `Err(x)` constructor needs an expected variant type;
      // infer the payload type first so the argument can be built with that target.
      if (param.type != nullptr && param.type->kind == ast::NodeKind::GenericType &&
          call.args[i]->kind == ast::NodeKind::Call) {
        const auto& pattern = static_cast<const ast::GenericType&>(*param.type);
        const auto& arg_call = static_cast<const ast::CallExpr&>(*call.args[i]);
        if (arg_call.callee != nullptr &&
            arg_call.callee->kind == ast::NodeKind::Identifier &&
            arg_call.args.size() == 1) {
          std::string_view pattern_name = interner_.view(pattern.name);
          if (const std::size_t dot = pattern_name.rfind('.');
              dot != std::string_view::npos) {
            pattern_name = pattern_name.substr(dot + 1);
          }
          const std::string_view callee_name = interner_.view(
              static_cast<const ast::IdentifierExpr&>(*arg_call.callee).name);
          const ast::TypeExpr* target = nullptr;
          if (pattern_name == "Option" && callee_name == "Some" &&
              pattern.args.size() == 1) {
            target = pattern.args[0];
          } else if (pattern_name == "Result" && pattern.args.size() == 2) {
            if (callee_name == "Ok") target = pattern.args[0];
            if (callee_name == "Err") target = pattern.args[1];
          }
          if (target != nullptr && is_type_param(target).has_value()) {
            const InternedString type_param = *is_type_param(target);
            if (!type_bindings_.contains(type_param)) {
              if (const auto payload = guess_expr_type(*arg_call.args[0]);
                  payload.has_value() && !types_.is_error(*payload) &&
                  !types_.is_void(*payload) && !types_.is_null(*payload)) {
                type_bindings_[type_param] = *payload;
                inferred_params.insert(type_param);
                inferred_at.emplace(type_param, i);
              }
            }
          }
        }
      }
      if (!has_unbound_param(has_unbound_param, param.type)) {
        const TypeId expected_arg =
            param.type != nullptr ? lower_type(*param.type) : types_.error_type();
        args.push_back(build_expr(*call.args[i], expected_arg));
        continue;
      }
      // Build untyped first, then bind the type/value parameters from the argument's type
      // (`Option<T>` / `Result<T, E>` / `T[N]`, S10).
      const HirExprId argument = build_expr(*call.args[i], TypeId{});
      const TypeId actual = unit_.expr(argument).type;
      infer_bindings(infer_bindings, param.type, actual);
      bind_array_values(bind_array_values, param.type, actual);
      args.push_back(argument);
      continue;
    }
    const TypeId expected = param.type != nullptr ? lower_type(*param.type)
            : types_.error_type();
    args.push_back(build_expr(*call.args[i], expected));
  }

  {
    std::unordered_map<InternedString, TypeId> inferred;
    for (const auto& [parameter, type] : type_bindings_) {
      if (std::find(declaration->type_params.begin(), declaration->type_params.end(),
                    parameter) != declaration->type_params.end()) {
        inferred.emplace(parameter, type);
      }
    }
    infer_constraint_bindings(*declaration, inferred);
    for (const auto& [parameter, type] : inferred) {
      if (!type_bindings_.contains(parameter)) type_bindings_[parameter] = type;
    }
  }
  infer_argument = std::string::npos;
  const bool exact_arity = call.args.size() >= required_params &&
                           call.args.size() <= declaration->params.size();
  bool inference_failed = !exact_arity;
  if (inference_conflict.has_value()) {
    inference_failed = true;
    const InferenceConflict& conflict = *inference_conflict;
    const std::string parameter = std::string(interner_.view(conflict.param));
    if (conflict.target) {
      error(span, DiagId::SemaTypeMismatch,
            "the target type requires the type argument `" + parameter +
                "` to be both `" + type_name(conflict.first) + "` and `" +
                type_name(conflict.second) +
                "`; write the type argument explicitly (`" +
                std::string(interner_.view(name)) + "<...>(...)`)");
    } else {
      error(call.args[conflict.second_arg]->span, DiagId::SemaTypeMismatch,
            "the type argument `" + parameter + "` inferred from argument " +
                std::to_string(conflict.first_arg + 1) + " is `" +
                type_name(conflict.first) + "`, but argument " +
                std::to_string(conflict.second_arg + 1) + " gives `" +
                type_name(conflict.second) + "`; write the type argument explicitly (`" +
                std::string(interner_.view(name)) + "<...>(...)`)");
    }
  }
  if (exact_arity) {
    const auto parameter_list = [&](const std::vector<InternedString>& parameters) {
      std::string list;
      for (std::size_t i = 0; i < parameters.size(); ++i) {
        if (i != 0) list += ", ";
        list += "`" + std::string(interner_.view(parameters[i])) + "`";
      }
      return list;
    };
    std::vector<std::string> template_note;
    if (declaration->span.file.valid()) {
      const LineColumn location = sources_.line_column(declaration->span);
      template_note.push_back("the template is declared at " +
                              sources_.file(declaration->span.file).path + ":" +
                              std::to_string(location.line));
    }
    std::unordered_set<InternedString> reported;
    for (const ShapeFailure& failure : shape_failures) {
      inference_failed = true;
      bool already = false;
      for (InternedString parameter : failure.unbound) {
        if (reported.contains(parameter)) already = true;
      }
      if (already) continue;
      for (InternedString parameter : failure.unbound) reported.insert(parameter);
      error(call.args[failure.argument]->span, DiagId::SemaTypeMismatch,
            "cannot infer the type argument" +
                std::string(failure.unbound.size() == 1 ? "" : "s") + " " +
                parameter_list(failure.unbound) + " from argument " +
                std::to_string(failure.argument + 1) + ": `" +
                type_name(failure.actual) + "` does not match the parameter type `" +
                std::string(sources_.text(failure.pattern->span)) + "`",
            template_note);
    }
    for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
      const InternedString parameter = declaration->type_params[i];
      const bool is_value =
          i < declaration->value_params.size() && declaration->value_params[i];
      if (is_value) {
        if (!value_bindings_.contains(parameter) && !reported.contains(parameter)) {
          inference_failed = true;
          error(span, DiagId::SemaTypeMismatch,
                "cannot infer the value argument `" +
                    std::string(interner_.view(parameter)) +
                    "`; write it explicitly (`" + std::string(interner_.view(name)) +
                    "<...>(...)`)");
        }
        continue;
      }
      if (type_bindings_.contains(parameter) || reported.contains(parameter)) continue;
      inference_failed = true;
      error(span, DiagId::SemaTypeMismatch,
            "cannot infer the type argument `" + std::string(interner_.view(parameter)) +
                "`; write the type argument explicitly (`" +
                std::string(interner_.view(name)) + "<...>(...)`)",
            template_note);
    }
  }
  // A failed call still instantiates so the rest of the HIR stays well-formed; bind the
  // missing parameters to the error type so lowering does not report a second, derived error.
  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
    const InternedString parameter = declaration->type_params[i];
    if (i < declaration->value_params.size() && declaration->value_params[i]) {
      if (!value_bindings_.contains(parameter)) value_bindings_[parameter] = 0;
    } else if (!type_bindings_.contains(parameter)) {
      type_bindings_[parameter] = types_.error_type();
    }
  }

  const TypeId return_type =
      declaration->return_type != nullptr ? lower_type(*declaration->return_type)
                                          : types_.void_type();
  std::string instance_key = "g" + std::to_string(generic.unit) + "$" +
                             std::string(interner_.view(name)) + "$" +
                             std::to_string(generic.ordinal) + "$";
  std::vector<std::pair<InternedString, TypeId>> bindings;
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
  // The bound is resolved where the template is declared, not at the call site; evidence
  // visibility is judged at the call site (15 S15.6.R02.5).
  {
    const std::uint32_t saved_constraint_unit = current_unit_;
    const auto saved_consumer = conformance_consumer_override_;
    current_unit_ = generic.unit;
    conformance_consumer_override_ = saved_constraint_unit;
    check_type_constraints(check_params, check_constraints, actual_arguments, span);
    conformance_consumer_override_ = saved_consumer;
    current_unit_ = saved_constraint_unit;
  }
  if (const auto cached = generic_func_instances_.find(instance_key);
      cached != generic_func_instances_.end()) {
    coerce_generic_call_args(cached->second, call, args, 0, span);
    type_bindings_ = saved_bindings;
    value_bindings_ = saved_values;
    return cached->second;
  }

  hir::HirFunction lowered;
  lowered.name = interner_.intern(instance_key);
  lowered.return_type = return_type;
  lowered.is_noexcept = declaration->is_noexcept;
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
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
  if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
  generic_func_instances_.emplace(instance_key, id);
  {
    const std::uint32_t saved_default_unit = current_unit_;
    current_unit_ = generic.unit;
    store_default_arguments(id, declaration->params, 0);
    current_unit_ = saved_default_unit;
  }
  std::string instance_display = std::string(interner_.view(name)) + "<";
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
  if (!inference_failed) {
    if (current_instance_notes_.size() >= 256) {
      error(span, DiagId::SemaUnsupported,
            "generic instantiation does not terminate (more than 256 nested instances)");
    } else {
      bodies_.push_back({id, declaration, nullptr, TypeId{}, LocalId{}, false,
                         generic.unit, std::move(bindings), std::move(body_values), false,
                         std::move(instance_notes)});
    }
  }
  coerce_generic_call_args(id, call, args, 0, span);
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  return id;
}

void HirBuilder::coerce_generic_call_args(FuncId instance, const ast::CallExpr& call,
                                          std::vector<HirExprId>& args,
                                          std::size_t ast_arg_offset, Span span) {
  const hir::HirFunction& function = unit_.function(instance);
  for (std::size_t i = ast_arg_offset;
       i < args.size() && i < function.params.size(); ++i) {
    const hir::HirLocal& parameter =
        function.locals[function.params[i].value()];
    if (parameter.mode != hir::ParamMode::Value) continue;
    if (!convert_to(args[i], parameter.type, true)) {
      const TypeId actual = unit_.expr(args[i]).type;
      if (types_.is_error(actual) || types_.is_error(parameter.type)) continue;
      const std::size_t ast_index = i - ast_arg_offset;
      const Span at = ast_index < call.args.size() && call.args[ast_index] != nullptr
                          ? call.args[ast_index]->span
                          : span;
      error(at, DiagId::SemaTypeMismatch,
            "argument of type `" + type_name(actual) +
                "` cannot be converted to parameter type `" +
                type_name(parameter.type) + "`");
      continue;
    }
    const std::size_t ast_index = i - ast_arg_offset;
    const Span at = ast_index < call.args.size() && call.args[ast_index] != nullptr
                        ? call.args[ast_index]->span
                        : span;
    args[i] = materialize_copy(
        adapt_value_argument(args[i], parameter.type, at), at);
  }
}


static bool constraint_mentions_nothrow(const ast::ConstraintExpr& constraint,
                                        const StringInterner& interner) {
  switch (constraint.kind) {
    case ast::ConstraintExpr::Kind::And:
    case ast::ConstraintExpr::Kind::Or:
      return (constraint.lhs != nullptr &&
              constraint_mentions_nothrow(*constraint.lhs, interner)) ||
             (constraint.rhs != nullptr &&
              constraint_mentions_nothrow(*constraint.rhs, interner));
    case ast::ConstraintExpr::Kind::Atom:
      if (!constraint.predicate.valid()) return false;
      {
        const std::string_view name = interner.view(constraint.predicate);
        return name == "nothrow_moveable" || name == "nothrow_default" ||
               name == "nothrow_assignable";
      }
  }
  return false;
}

void HirBuilder::check_type_constraints(const std::vector<InternedString>& params,
                                         const std::vector<ast::ConstraintExpr*>& constraints,
                                         const std::vector<TypeId>& arguments, Span span,
                                         std::string_view wrapper_name) {
  for (std::size_t i = 0; i < params.size() && i < arguments.size(); ++i) {
    if (i >= constraints.size() || constraints[i] == nullptr) continue;
    if (!shared_capabilities_final_ &&
        constraint_uses_shared_capability(*constraints[i], interner_)) {
      deferred_constraints_.push_back(
          DeferredConstraint{span, arguments[i], params[i], constraints[i],
                             current_instance_notes_, type_bindings_, value_bindings_,
                             conformance_consumer_unit()});
      continue;
    }
    InternedString unknown;
    switch (evaluate_constraint(arguments[i], *constraints[i], &unknown)) {
      case ConstraintOutcome::Satisfied: break;
      case ConstraintOutcome::Unsatisfied:
        {
          const bool sync_payload =
              wrapper_name == "Mutex" || wrapper_name == "RwLock" ||
              wrapper_name == "Channel" || wrapper_name == "Arc";
          std::vector<std::string> notes;
          if (constraints[i]->kind == ast::ConstraintExpr::Kind::Atom &&
              !constraints[i]->predicate.valid() &&
              constraints[i]->atom != nullptr) {
            const TypeId target = lower_type(*constraints[i]->atom);
            if (types_.is_interface(target)) {
              if (auto hint = hidden_evidence_hint(arguments[i], target,
                                                   conformance_consumer_unit())) {
                notes.push_back(std::move(*hint));
              }
            }
          }
          error(span,
                constraint_mentions_nothrow(*constraints[i], interner_)
                    ? DiagId::NothrowRequired
                    : (sync_payload ? DiagId::SyncPayloadNotSendable
                                    : DiagId::SemaTypeMismatch),
                "type argument '" + type_name(arguments[i]) + "' for '" +
                    std::string(interner_.view(params[i])) +
                    "' does not satisfy its constraint",
                notes);
        }
        break;
      case ConstraintOutcome::UnknownPredicate:
        error(span, DiagId::SemaUnsupported,
              "unknown compile-time predicate '" +
                  std::string(interner_.view(unknown)) + "'");
        break;
    }
  }
}

void HirBuilder::check_deferred_constraints() {
  const auto saved_type_bindings = type_bindings_;
  const auto saved_value_bindings = value_bindings_;
  for (const DeferredConstraint& check : deferred_constraints_) {
    type_bindings_ = check.type_bindings;
    value_bindings_ = check.value_bindings;
    const auto saved_consumer = conformance_consumer_override_;
    conformance_consumer_override_ = check.consumer_unit;
    InternedString unknown;
    switch (evaluate_constraint(check.argument, *check.constraint, &unknown)) {
      case ConstraintOutcome::Satisfied: break;
      case ConstraintOutcome::Unsatisfied:
        {
          std::vector<std::string> notes = check.notes;
          if (check.constraint->kind == ast::ConstraintExpr::Kind::Atom &&
              !check.constraint->predicate.valid() &&
              check.constraint->atom != nullptr) {
            const TypeId target = lower_type(*check.constraint->atom);
            if (types_.is_interface(target)) {
              if (auto hint = hidden_evidence_hint(check.argument, target,
                                                   conformance_consumer_unit())) {
                notes.push_back(std::move(*hint));
              }
            }
          }
          error(check.span,
                constraint_mentions_nothrow(*check.constraint, interner_)
                    ? DiagId::NothrowRequired
                    : DiagId::SemaTypeMismatch,
                "type argument '" + type_name(check.argument) + "' for '" +
                    std::string(interner_.view(check.param)) +
                    "' does not satisfy its constraint",
                notes);
        }
        break;
      case ConstraintOutcome::UnknownPredicate:
        error(check.span, DiagId::SemaUnsupported,
              "unknown compile-time predicate '" +
                  std::string(interner_.view(unknown)) + "'",
              check.notes);
        break;
    }
    conformance_consumer_override_ = saved_consumer;
  }
  type_bindings_ = saved_type_bindings;
  value_bindings_ = saved_value_bindings;
  deferred_constraints_.clear();
}
}  // namespace muc
