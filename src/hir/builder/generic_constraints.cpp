// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      generic constraint evaluation and conformance-derived binding inference
// not:       generic candidate selection or instantiation (see generic.cpp, generic_call.cpp)
// pass:      sema → hir
// concept:   generic constraints

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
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
    if (name == "atomic_scalar") return predicate(type_atomic_scalar(subject));
    if (name == "atomic_integer") return predicate(type_atomic_integer(subject));
    if (unknown_predicate != nullptr) *unknown_predicate = constraint.predicate;
    return ConstraintOutcome::UnknownPredicate;
  }
  if (constraint.atom == nullptr) return ConstraintOutcome::Satisfied;
  TypeId target = lower_type(*constraint.atom);
  if (types_.is_error(target) || types_.is_error(argument)) {
    return ConstraintOutcome::Satisfied;
  }
  target = types_.unqualified(target);
  if (types_.is_dynamic_interface(target)) target = types_.info(target).element;
  if (types_.is_interface(target)) {
    if (argument == target) return ConstraintOutcome::Satisfied;
    if (intrinsic_protocol_conforms(argument, target)) {
      return ConstraintOutcome::Satisfied;
    }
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

}  // namespace muc
