// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      generic function/method lookup and per-call resolution
// not:       generic type instantiation (see instantiate_type.cpp)
// pass:      sema → hir
// concept:   generic resolution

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

std::vector<FuncId> HirBuilder::find_qualified_functions(const std::string& unit_name,
                                                        InternedString name) {
  std::vector<FuncId> result;
  const auto unit = unit_by_name_.find(unit_name);
  if (unit == unit_by_name_.end()) return result;
  const ast::Program* target = programs_[unit->second];
  if (target->unit_visibility == ast::Visibility::Private) return result;
  const auto found = function_symbols_.find(name);
  if (found == function_symbols_.end()) return result;
  const std::string current_library = unit_library(programs_[current_unit_]->unit_name);
  const std::string target_library = unit_library(unit_name);
  for (const FunctionSymbol& symbol : found->second) {
    if (symbol.unit != unit->second) continue;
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

std::optional<FuncId> HirBuilder::find_function(InternedString name) {
  const auto found = function_symbols_.find(name);
  if (found == function_symbols_.end()) return std::nullopt;
  std::optional<FuncId> result;
  for (const FunctionSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility)) continue;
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
    bool is_static) {
  const ast::FuncDecl* declaration = generic.declaration;
  if (!is_static && declaration->is_move_method &&
      (declaration->returns_ref || types_.is_class(owner))) {
    error(span, DiagId::SemaUnsupported,
          "a move receiver is only allowed on a struct or variant");
    return std::nullopt;
  }
  if (call.args.size() != declaration->params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "method '" + std::string(interner_.view(member.field)) + "' expects " +
              std::to_string(declaration->params.size()) + " argument(s), got " +
              std::to_string(call.args.size()));
  }
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  for (const auto& [parameter, argument] : generic.owner_bindings) {
    type_bindings_[parameter] = argument;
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
      for (std::size_t i = 0; i < function.params.size() && i < info.fields.size(); ++i) {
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
    if (parameter.has_value()) {
      if (const auto bound = type_bindings_.find(*parameter);
          bound != type_bindings_.end()) {
        args.push_back(build_expr(*call.args[i], bound->second));
        continue;
      }
      const HirExprId argument = build_expr(*call.args[i], TypeId{});
      const TypeId actual = unit_.expr(argument).type;
      if (!types_.is_error(actual)) type_bindings_[*parameter] = actual;
      args.push_back(argument);
      continue;
    }
    if (mentions_type_param(mentions_type_param, param.type) ||
        mentions_value_param(mentions_value_param, param.type)) {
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

  const TypeId return_type =
      declaration->return_type != nullptr ? lower_type(*declaration->return_type)
                                          : types_.void_type();
  std::string instance_key = std::string(interner_.view(member.field)) + "$";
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
    type_bindings_ = saved_bindings;
    value_bindings_ = saved_values;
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
  (void)validate_default_arguments(declaration->params, false, declaration->span);
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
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
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  args = std::move(call_args);
  return id;
}
}  // namespace muc
