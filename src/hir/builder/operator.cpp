// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      operator overload resolution and lowering
// not:       ordinary function/method calls
// pass:      sema → hir
// concept:   operator lowering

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

std::optional<FuncId> HirBuilder::declared_hook_for(TypeId type, bool is_move,
                                                   bool assignment) const {
  const auto& hooks = assignment ? (is_move ? move_assign_ids_ : copy_assign_ids_)
                                 : (is_move ? move_ctor_ids_ : copy_ctor_ids_);
  const auto found = hooks.find(type.value());
  if (found == hooks.end()) return std::nullopt;
  return found->second;
}

bool HirBuilder::type_has_declared_hooks(TypeId type) const {
  if (types_.is_const(type)) return type_has_declared_hooks(types_.unqualified(type));
  return dtor_ids_.contains(type.value()) || copy_ctor_ids_.contains(type.value()) ||
         move_ctor_ids_.contains(type.value()) ||
         copy_assign_ids_.contains(type.value()) ||
         move_assign_ids_.contains(type.value());
}

std::optional<FuncId> HirBuilder::hook_for(TypeId type, bool is_move, bool assignment) {
  if (const auto declared = declared_hook_for(type, is_move, assignment)) {
    return declared;
  }
  if (!derived_hook_supported(type, is_move, assignment)) return std::nullopt;
  const FuncId id = synthesize_derived_hook(type, is_move, assignment);
  if (!id.valid()) return std::nullopt;
  return id;
}

std::vector<FuncId> HirBuilder::matching_operators(TypeId owner, InternedString symbol,
                                                   TypeId operand,
                                                   bool has_operand) const {
  const auto found = operator_ids_.find(method_key(owner, symbol));
  if (found == operator_ids_.end()) return {};
  std::vector<FuncId> matches;
  for (FuncId id : found->second) {
    const hir::HirFunction& function = unit_.function(id);
    if (function.params.size() != (has_operand ? 2u : 1u)) continue;
    if (has_operand) {
      const hir::HirLocal& parameter = function.locals[function.params[1].value()];
      const TypeId param = parameter.is_ref && types_.is_pointer(parameter.type)
                               ? types_.info(parameter.type).element
                               : parameter.type;
      if (!types_.implicitly_convertible(operand, param)) continue;
    }
    matches.push_back(id);
  }
  return matches;
}

std::vector<FuncId> HirBuilder::matching_static_operators(TypeId owner,
                                                         InternedString symbol,
                                                         TypeId left,
                                                         TypeId right) const {
  const auto found = static_operator_ids_.find(method_key(owner, symbol));
  if (found == static_operator_ids_.end()) return {};
  std::vector<FuncId> matches;
  for (FuncId id : found->second) {
    const hir::HirFunction& function = unit_.function(id);
    if (function.params.size() != 2) continue;
    const hir::HirLocal& p0 = function.locals[function.params[0].value()];
    const hir::HirLocal& p1 = function.locals[function.params[1].value()];
    const TypeId t0 = p0.is_ref && types_.is_pointer(p0.type)
                          ? types_.info(p0.type).element
                          : p0.type;
    const TypeId t1 = p1.is_ref && types_.is_pointer(p1.type)
                          ? types_.info(p1.type).element
                          : p1.type;
    if (types_.implicitly_convertible(left, t0) &&
        types_.implicitly_convertible(right, t1)) {
      matches.push_back(id);
    }
  }
  return matches;
}

std::vector<FuncId> HirBuilder::matching_operators_multi(
    TypeId owner, InternedString symbol,
    const std::vector<TypeId>& operands) const {
  const auto found = operator_ids_.find(method_key(owner, symbol));
  if (found == operator_ids_.end()) return {};
  std::vector<FuncId> matches;
  for (FuncId id : found->second) {
    const hir::HirFunction& function = unit_.function(id);
    if (function.params.size() != operands.size() + 1) continue;
    bool compatible = true;
    for (std::size_t i = 0; i < operands.size() && compatible; ++i) {
      const hir::HirLocal& parameter = function.locals[function.params[i + 1].value()];
      const TypeId param = parameter.is_ref && types_.is_pointer(parameter.type)
                               ? types_.info(parameter.type).element
                               : parameter.type;
      compatible = types_.implicitly_convertible(operands[i], param);
    }
    if (compatible) matches.push_back(id);
  }
  return matches;
}

std::optional<FuncId> HirBuilder::select_operator(TypeId owner, std::string_view symbol,
                                                  TypeId operand, bool has_operand,
                                                  Span span) {
  const InternedString id = interner_.intern(symbol);
  std::vector<FuncId> matches = matching_operators(owner, id, operand, has_operand);
  if (matches.size() == 1) return matches.front();
  if (matches.empty()) {
    error(span, DiagId::SemaTypeMismatch,
          "no matching operator '" + std::string(symbol) + "' for '" +
              std::string(types_.name(owner)) + "'");
  } else {
    error(span, DiagId::SemaTypeMismatch,
          "call to operator '" + std::string(symbol) + "' is ambiguous");
  }
  return std::nullopt;
}

hir::HirPlace HirBuilder::materialize_operator_receiver(
    const std::optional<hir::HirPlace>& place, HirExprId value, Span span) {
  if (place.has_value()) return *place;
  if (const auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data);
      read != nullptr) {
    return read->place;
  }
  const TypeId type = unit_.expr(value).type;
  const LocalId temp = add_local(interner_.intern("$op"), type, false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
  return hir::HirPlace{temp, {}};
}

HirExprId HirBuilder::build_operator_call(
    FuncId callee, const std::optional<hir::HirPlace>& receiver_place,
    HirExprId receiver_value, HirExprId operand, bool has_operand, Span span) {
  const TypeId receiver_type = receiver_place.has_value()
                                   ? place_type(*receiver_place)
                                   : unit_.expr(receiver_value).type;
  std::vector<HirExprId> args;
  if (types_.is_class(receiver_type)) {
    args.push_back(receiver_value.valid()
                       ? receiver_value
                       : unit_.add_expr(receiver_type, span,
                                        hir::HirPlaceRead{*receiver_place}));
  } else {
    const hir::HirPlace place =
        materialize_operator_receiver(receiver_place, receiver_value, span);
    args.push_back(unit_.add_expr(types_.pointer_to(receiver_type), span,
                                  hir::HirAddressOf{place}));
  }
  if (has_operand) args.push_back(ref_argument(operand, callee, span));
  note_call_arguments(callee, 0, args, span);
  return unit_.add_expr(unit_.function(callee).return_type, span,
                        hir::HirCall{callee, std::move(args)});
}

HirExprId HirBuilder::build_operator_call_multi(
    FuncId callee, const std::optional<hir::HirPlace>& receiver_place,
    HirExprId receiver_value, const std::vector<HirExprId>& operands, Span span) {
  const TypeId receiver_type = receiver_place.has_value()
                                   ? place_type(*receiver_place)
                                   : unit_.expr(receiver_value).type;
  std::vector<HirExprId> args;
  if (types_.is_class(receiver_type)) {
    args.push_back(receiver_value.valid()
                       ? receiver_value
                       : unit_.add_expr(receiver_type, span,
                                        hir::HirPlaceRead{*receiver_place}));
  } else {
    const hir::HirPlace place =
        materialize_operator_receiver(receiver_place, receiver_value, span);
    args.push_back(unit_.add_expr(types_.pointer_to(receiver_type), span,
                                  hir::HirAddressOf{place}));
  }
  for (HirExprId operand : operands) args.push_back(ref_argument(operand, callee, span));
  note_call_arguments(callee, 0, args, span);
  return unit_.add_expr(unit_.function(callee).return_type, span,
                        hir::HirCall{callee, std::move(args)});
}

std::optional<HirExprId> HirBuilder::build_user_binary(
    const std::optional<hir::HirPlace>& lhs_place, HirExprId lhs_value,
    const std::optional<hir::HirPlace>& rhs_place, HirExprId rhs_value, BinaryOp op,
    Span span) {
  const TypeId left = lhs_place.has_value() ? place_type(*lhs_place)
                                            : unit_.expr(lhs_value).type;
  if (!types_.is_struct(left) && !types_.is_class(left)) return std::nullopt;
  if (lhs_place.has_value()) check_moved_place(*lhs_place, span);
  if (rhs_place.has_value()) check_moved_place(*rhs_place, span);
  const char* symbol = binary_symbol(op);
  if (symbol == nullptr) return std::nullopt;
  const InternedString sym = interner_.intern(symbol);
  const TypeId right = rhs_place.has_value() ? place_type(*rhs_place)
                                             : unit_.expr(rhs_value).type;
  const auto value_of = [&](const std::optional<hir::HirPlace>& place,
                            HirExprId value) -> HirExprId {
    if (value.valid()) return value;
    return unit_.add_expr(place_type(*place), span, hir::HirPlaceRead{*place});
  };
  std::vector<FuncId> matches = matching_operators(left, sym, right, true);
  if (matches.size() == 1) {
    return build_operator_call(matches.front(), lhs_place, lhs_value,
                               value_of(rhs_place, rhs_value), true, span);
  }
  if (matches.size() > 1) {
    error(span, DiagId::SemaTypeMismatch,
          "call to operator '" + std::string(symbol) + "' is ambiguous");
    return std::nullopt;
  }

  const bool comparison = op == BinaryOp::Equal || op == BinaryOp::NotEqual ||
                          op == BinaryOp::Less || op == BinaryOp::LessEqual ||
                          op == BinaryOp::Greater || op == BinaryOp::GreaterEqual;
  if (comparison && left == right) {
    const InternedString eq = interner_.intern("==");
    const InternedString lt = interner_.intern("<");
    const auto direct = [&](InternedString tag,
                            const std::optional<hir::HirPlace>& receiver_place,
                            HirExprId receiver_value,
                            const std::optional<hir::HirPlace>& operand_place,
                            HirExprId operand_value) -> std::optional<HirExprId> {
      std::vector<FuncId> found = matching_operators(left, tag, right, true);
      if (found.size() != 1) return std::nullopt;
      return build_operator_call(found.front(), receiver_place, receiver_value,
                                 value_of(operand_place, operand_value), true, span);
    };
    const auto logical_not = [&](HirExprId value) {
      return unit_.add_expr(types_.bool_type(), span,
                            hir::HirUnary{UnaryOp::LogicalNot, value});
    };
    const HirExprId lhs_read = lhs_value;
    const HirExprId rhs_read = rhs_value;
    if (op == BinaryOp::NotEqual) {
      if (auto equal = direct(eq, lhs_place, lhs_read, rhs_place, rhs_read)) {
        return logical_not(*equal);
      }
      if (auto less_ab = direct(lt, lhs_place, lhs_read, rhs_place, rhs_read)) {
        if (auto less_ba = direct(lt, rhs_place, rhs_read, lhs_place, lhs_read)) {
          return unit_.add_expr(types_.bool_type(), span,
                                hir::HirBinary{BinaryOp::LogicalOr, *less_ab, *less_ba});
        }
      }
    } else if (op == BinaryOp::Equal) {
      if (auto less_ab = direct(lt, lhs_place, lhs_read, rhs_place, rhs_read)) {
        if (auto less_ba = direct(lt, rhs_place, rhs_read, lhs_place, lhs_read)) {
          const HirExprId either = unit_.add_expr(
              types_.bool_type(), span,
              hir::HirBinary{BinaryOp::LogicalOr, *less_ab, *less_ba});
          return logical_not(either);
        }
      }
    } else if (op == BinaryOp::Greater) {
      if (auto less = direct(lt, rhs_place, rhs_read, lhs_place, lhs_read)) {
        return *less;
      }
    } else if (op == BinaryOp::LessEqual) {
      if (auto less = direct(lt, rhs_place, rhs_read, lhs_place, lhs_read)) {
        return logical_not(*less);
      }
    } else if (op == BinaryOp::GreaterEqual) {
      if (auto less = direct(lt, lhs_place, lhs_read, rhs_place, rhs_read)) {
        return logical_not(*less);
      }
    }
  }

  if (auto static_call = build_static_binary(lhs_place, lhs_value, rhs_place, rhs_value,
                                             op, span)) {
    return static_call;
  }
  if (types_.is_class(left) && (op == BinaryOp::Equal || op == BinaryOp::NotEqual)) {
    return std::nullopt;  // class handles keep their built-in identity comparison
  }
  if (is_string_type(left) && is_string_type(right)) {
    error(span, DiagId::SemaInvalidOperand,
          "operator '" + std::string(symbol) + "' is not defined for 'String'");
  } else {
    error(span, DiagId::SemaTypeMismatch,
          "no matching operator '" + std::string(symbol) + "' for '" +
              std::string(types_.name(left)) + "'");
  }
  return std::nullopt;
}

std::optional<HirExprId> HirBuilder::build_static_binary(
    const std::optional<hir::HirPlace>& lhs_place, HirExprId lhs_value,
    const std::optional<hir::HirPlace>& rhs_place, HirExprId rhs_value, BinaryOp op,
    Span span) {
  const char* symbol = binary_symbol(op);
  if (symbol == nullptr) return std::nullopt;
  if ((!lhs_place.has_value() && !lhs_value.valid()) ||
      (!rhs_place.has_value() && !rhs_value.valid())) {
    return std::nullopt;
  }
  const TypeId left = lhs_place.has_value() ? place_type(*lhs_place)
                                            : unit_.expr(lhs_value).type;
  const TypeId right = rhs_place.has_value() ? place_type(*rhs_place)
                                             : unit_.expr(rhs_value).type;
  if (!types_.valid(left) || !types_.valid(right)) return std::nullopt;
  const InternedString sym = interner_.intern(symbol);
  std::vector<FuncId> matches;
  const auto collect = [&](TypeId owner) {
    for (FuncId id : matching_static_operators(owner, sym, left, right)) {
      if (std::find(matches.begin(), matches.end(), id) == matches.end()) {
        matches.push_back(id);
      }
    }
  };
  if (types_.is_struct(left) || types_.is_class(left)) collect(left);
  if (right != left && (types_.is_struct(right) || types_.is_class(right))) {
    collect(right);
  }
  if (matches.empty()) {
    const auto has_direct = [&](BinaryOp derived_op, TypeId derived_left,
                                TypeId derived_right) {
      const char* derived_symbol = binary_symbol(derived_op);
      if (derived_symbol == nullptr) return false;
      const InternedString derived_id = interner_.intern(derived_symbol);
      if ((types_.is_struct(derived_left) || types_.is_class(derived_left)) &&
          !matching_static_operators(derived_left, derived_id, derived_left,
                                     derived_right).empty()) {
        return true;
      }
      if (derived_right != derived_left &&
          (types_.is_struct(derived_right) || types_.is_class(derived_right)) &&
          !matching_static_operators(derived_right, derived_id, derived_left,
                                     derived_right).empty()) {
        return true;
      }
      return false;
    };
    bool can_derive = false;
    if (op == BinaryOp::NotEqual) {
      can_derive = has_direct(BinaryOp::Equal, left, right) ||
                   has_direct(BinaryOp::Less, left, right) ||
                   has_direct(BinaryOp::Less, right, left);
    } else if (op == BinaryOp::Equal) {
      can_derive = has_direct(BinaryOp::Less, left, right) &&
                   has_direct(BinaryOp::Less, right, left);
    } else if (op == BinaryOp::Greater || op == BinaryOp::LessEqual) {
      can_derive = has_direct(BinaryOp::Less, right, left);
    } else if (op == BinaryOp::GreaterEqual) {
      can_derive = has_direct(BinaryOp::Less, left, right);
    }
    if (!can_derive) return std::nullopt;
    auto derive_left_place = lhs_place;
    auto derive_right_place = rhs_place;
    HirExprId derive_left_value = lhs_value;
    HirExprId derive_right_value = rhs_value;
    const auto stabilize = [&](std::optional<hir::HirPlace>& place,
                               HirExprId& value) {
      if (place.has_value() || !value.valid()) return;
      const TypeId type = unit_.expr(value).type;
      const LocalId temp =
          add_local(interner_.intern("$sop"), type, false, false, span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
      place = hir::HirPlace{temp, {}};
      value = HirExprId{};
    };
    stabilize(derive_left_place, derive_left_value);
    stabilize(derive_right_place, derive_right_value);
    const auto logical_not = [&](HirExprId value) {
      return unit_.add_expr(types_.bool_type(), span,
                            hir::HirUnary{UnaryOp::LogicalNot, value});
    };
    const auto derive = [&](BinaryOp derived_op,
                            std::optional<hir::HirPlace>& derived_left_place,
                            HirExprId derived_left,
                            std::optional<hir::HirPlace>& derived_right_place,
                            HirExprId derived_right)
        -> std::optional<HirExprId> {
      return build_static_binary(derived_left_place, derived_left,
                                 derived_right_place, derived_right, derived_op, span);
    };
    if (op == BinaryOp::NotEqual) {
      if (auto equal = derive(BinaryOp::Equal, derive_left_place, derive_left_value,
                              derive_right_place, derive_right_value)) {
        return logical_not(*equal);
      }
    } else if (op == BinaryOp::Equal) {
      auto less_ab = derive(BinaryOp::Less, derive_left_place, derive_left_value,
                            derive_right_place, derive_right_value);
      auto less_ba = derive(BinaryOp::Less, derive_right_place, derive_right_value,
                            derive_left_place, derive_left_value);
      if (less_ab.has_value() && less_ba.has_value()) {
        const HirExprId either = unit_.add_expr(
            types_.bool_type(), span,
            hir::HirBinary{BinaryOp::LogicalOr, *less_ab, *less_ba});
        return logical_not(either);
      }
    } else if (op == BinaryOp::Greater) {
      return derive(BinaryOp::Less, derive_right_place, derive_right_value,
                    derive_left_place, derive_left_value);
    } else if (op == BinaryOp::LessEqual) {
      if (auto less = derive(BinaryOp::Less, derive_right_place, derive_right_value,
                             derive_left_place, derive_left_value)) {
        return logical_not(*less);
      }
    } else if (op == BinaryOp::GreaterEqual) {
      if (auto less = derive(BinaryOp::Less, derive_left_place, derive_left_value,
                             derive_right_place, derive_right_value)) {
        return logical_not(*less);
      }
    }
    return std::nullopt;
  }
  if (matches.size() > 1) {
    error(span, DiagId::SemaTypeMismatch,
          "call to static operator '" + std::string(symbol) + "' is ambiguous");
    return make_error(span);
  }
  const FuncId callee = matches.front();
  const auto owner_it = static_operator_owner_by_id_.find(callee.value());
  if (owner_it != static_operator_owner_by_id_.end() &&
      static_operator_private_by_id_.contains(callee.value()) &&
      static_operator_private_by_id_.at(callee.value()) &&
      current_method_owner_ != owner_it->second) {
    error(span, DiagId::SemaPrivateAccess,
          "static operator '" + std::string(symbol) + "' of '" +
              std::string(types_.name(owner_it->second)) + "' is private");
    return make_error(span);
  }
  const hir::HirFunction& function = unit_.function(callee);
  std::vector<hir::HirLocal> params;
  params.reserve(function.params.size());
  for (LocalId param : function.params) {
    params.push_back(function.locals[param.value()]);
  }
  const TypeId return_type = function.return_type;
  const bool returns_ref = function.returns_ref;
  const auto value_of = [&](const std::optional<hir::HirPlace>& place,
                            HirExprId value) -> HirExprId {
    if (value.valid()) return value;
    return unit_.add_expr(place_type(*place), span, hir::HirPlaceRead{*place});
  };
  std::vector<HirExprId> args;
  args.reserve(2);
  args.push_back(ref_argument_for(value_of(lhs_place, lhs_value), params[0], span));
  args.push_back(ref_argument_for(value_of(rhs_place, rhs_value), params[1], span));
  note_call_arguments(callee, 0, args, span);
  HirExprId call = unit_.add_expr(return_type, span, hir::HirCall{callee, std::move(args)});
  if (returns_ref) call = read_ref_result(call, span);
  return call;
}

void HirBuilder::lower_static_operator(
    const ast::FuncDecl* method, TypeId owner, std::uint32_t unit,
    const std::vector<std::pair<InternedString, TypeId>>& bindings) {
  const std::string symbol(interner_.view(method->operator_symbol));
  const bool binary_operator =
      symbol == "+" || symbol == "-" || symbol == "*" || symbol == "/" ||
      symbol == "%" || symbol == "&" || symbol == "|" || symbol == "^" ||
      symbol == "<<" || symbol == ">>" || symbol == "==" || symbol == "!=" ||
      symbol == "<" || symbol == "<=" || symbol == ">" || symbol == ">=";
  if (!binary_operator) {
    error(method->span, DiagId::SemaUnsupported,
          "a static operator must be a binary arithmetic, bit, shift, or comparison operator");
    return;
  }
  if (!method->type_params.empty()) {
    error(method->span, DiagId::SemaUnsupported,
          "a static operator cannot declare its own type parameters");
    return;
  }
  if (method->is_const_method) {
    error(method->span, DiagId::SemaUnsupported, "a static operator cannot be const");
    return;
  }
  if (method->params.size() != 2) {
    error(method->span, DiagId::SemaArgumentCount,
          "a static binary operator must take exactly two parameters");
    return;
  }
  const bool comparison = symbol == "==" || symbol == "!=" || symbol == "<" ||
                          symbol == "<=" || symbol == ">" || symbol == ">=";
  hir::HirFunction lowered;
  lowered.is_static_method = true;
  lowered.is_operator = true;
  lowered.operator_symbol = method->operator_symbol;
  lowered.is_noexcept = method->is_noexcept;
  lowered.returns_ref = method->returns_ref;
  lowered.returns_const_ref = method->returns_const_ref;
  lowered.return_type = method->return_type != nullptr
                            ? lower_type(*method->return_type)
                            : types_.error_type();
  check_ref_return_type(lowered, method->span);
  if (comparison && !types_.is_error(lowered.return_type) &&
      !types_.is_bool(lowered.return_type)) {
    error(method->span, DiagId::SemaTypeMismatch,
          "a comparison operator must return bool");
  }
  if (!comparison && !types_.is_error(lowered.return_type) &&
      types_.is_void(lowered.return_type)) {
    error(method->span, DiagId::SemaTypeMismatch,
          "a binary operator must return a value");
  }
  std::vector<TypeId> param_types;
  param_types.reserve(2);
  bool owner_operand = false;
  for (const ast::Param& param : method->params) {
    const TypeId type = param.type != nullptr ? lower_type(*param.type)
                                              : types_.error_type();
    if (types_.is_void(type)) {
      error(param.span, DiagId::SemaVoidValue, "parameter cannot have type 'void'");
    }
    if (param.mode == ast::ParamMode::Ref || param.mode == ast::ParamMode::Move) {
      error(param.span, DiagId::SemaUnsupported,
            "operator parameters must be by value or const ref");
    }
    const bool by_ref = param.mode == ast::ParamMode::ConstRef;
    const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
    lowered.locals.push_back(
        {param.name, by_ref ? types_.pointer_to(type) : type, true,
         param_is_const(param.mode), param.span, by_ref,
         by_ref ? param_mode(param.mode) : hir::ParamMode::Value});
    lowered.params.push_back(local);
    param_types.push_back(type);
    owner_operand = owner_operand || type == owner;
  }
  if (!owner_operand) {
    error(method->span, DiagId::SemaTypeMismatch,
          "a static operator must take at least one operand of '" +
              std::string(types_.name(owner)) + "'");
    return;
  }
  if (types_.is_class(owner) && (symbol == "==" || symbol == "!=") &&
      param_types[0] == owner && param_types[1] == owner) {
    error(method->span, DiagId::SemaTypeMismatch,
          "class equality is identity and cannot be overloaded by a static operator");
    return;
  }
  (void)validate_default_arguments(method->params, false, method->span);
  const std::uint64_t key = method_key(owner, method->operator_symbol);
  for (FuncId existing : static_operator_ids_[key]) {
    const hir::HirFunction& other = unit_.function(existing);
    if (other.params.size() != lowered.params.size()) continue;
    bool same = true;
    for (std::size_t i = 0; i < lowered.params.size(); ++i) {
      const hir::HirLocal& mine = lowered.locals[lowered.params[i].value()];
      const hir::HirLocal& theirs = other.locals[other.params[i].value()];
      if (mine.type != theirs.type || mine.mode != theirs.mode) {
        same = false;
        break;
      }
    }
    if (same) {
      error(method->span, DiagId::SemaDuplicateName,
            "duplicate static operator '" + symbol + "' for '" +
                std::string(types_.name(owner)) + "'");
      return;
    }
  }
  const std::string owner_name(types_.name(owner));
  const std::uint32_t ordinal = operator_counts_[key]++;
  lowered.name = interner_.intern(owner_name + ".__sop_" + operator_tag(symbol) + "_" +
                                  std::to_string(ordinal));
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
  static_operator_ids_[key].push_back(id);
  static_operator_private_by_id_[id.value()] = method->is_private;
  static_operator_owner_by_id_[id.value()] = owner;
  if (method->body != nullptr) {
    bodies_.push_back({id, method, nullptr, owner, LocalId{}, false, unit, bindings, {}, true, {}});
  }
}

std::optional<HirExprId> HirBuilder::build_user_unary(
    const std::optional<hir::HirPlace>& operand_place, HirExprId operand_value,
    UnaryOp op, Span span) {
  const TypeId type = operand_place.has_value() ? place_type(*operand_place)
                                                : unit_.expr(operand_value).type;
  if (!types_.is_struct(type) && !types_.is_class(type)) return std::nullopt;
  const char* symbol = op == UnaryOp::Negate    ? "-"
                       : op == UnaryOp::Positive ? "+"
                       : op == UnaryOp::BitNot   ? "~"
                                                 : nullptr;
  if (symbol == nullptr) return std::nullopt;
  const auto found = matching_operators(type, interner_.intern(symbol), TypeId{}, false);
  if (found.size() == 1) {
    return build_operator_call(found.front(), operand_place, operand_value,
                               HirExprId{}, false, span);
  }
  if (found.size() > 1) {
    error(span, DiagId::SemaTypeMismatch,
          "call to operator '" + std::string(symbol) + "' is ambiguous");
  } else {
    error(span, DiagId::SemaTypeMismatch,
          "no matching operator '" + std::string(symbol) + "' for '" +
              std::string(types_.name(type)) + "'");
  }
  return std::nullopt;
}
}  // namespace muc
