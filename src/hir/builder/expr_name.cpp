// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      identifier, this, field, index, and para expression lowering
// not:       call and operator expression lowering
// pass:      sema → hir
// concept:   name expressions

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

HirExprId HirBuilder::build_function_value(FuncId function, Span span) {
  const hir::HirFunction& lowered = unit_.function(function);
  std::vector<TypeId> params;
  std::vector<CallableParamMode> param_modes;
  bool has_move_param = false;
  for (LocalId param : lowered.params) {
    const hir::HirLocal& local = lowered.locals[param.value()];
    if (local.mode == hir::ParamMode::Move) has_move_param = true;
    if (local.is_ref && types_.is_pointer(local.type)) {
      params.push_back(types_.info(local.type).element);
      param_modes.push_back(local.mode == hir::ParamMode::Ref ? CallableParamMode::Ref
                                                             : CallableParamMode::ConstRef);
    } else {
      params.push_back(local.type);
      param_modes.push_back(CallableParamMode::Value);
    }
  }
  if (has_move_param) {
    error(span, DiagId::SemaUnsupported,
          "a function with 'move' parameters cannot be used as a value");
  }
  const bool c_abi_pointer =
      lowered.is_unsafe || lowered.is_extern || lowered.is_export;
  if (c_abi_pointer) {
    // Its address can be called through an unsafe (C ABI) function pointer, so the
    // definition itself must use the C ABI signature (aggregate byval/sret coercions).
    unit_.function(function).is_c_abi = true;
  }
  return unit_.add_expr(
      types_.function_pointer_type(params, lowered.return_type, c_abi_pointer,
                                   lowered.is_noexcept, param_modes),
      span, hir::HirFunctionValue{function});
}

HirExprId HirBuilder::build_static_method_value(TypeId owner, InternedString name,
                                                Span span) {
  const std::uint64_t key = method_key(owner, name);
  const std::string owner_name = std::string(types_.name(owner));
  const std::string method_name = std::string(interner_.view(name));
  std::vector<FuncId> candidates;
  if (const auto primary = find_static_method(owner, name); primary.has_value()) {
    candidates.push_back(*primary);
    if (const auto extras = static_method_overloads_.find(key);
        extras != static_method_overloads_.end()) {
      candidates.insert(candidates.end(), extras->second.begin(), extras->second.end());
    }
  }
  std::size_t generic_static = 0;
  const auto count_generic = [&](const GenericMethodDecl& generic) {
    if (generic.declaration != nullptr && generic.declaration->is_static_method) {
      ++generic_static;
    }
  };
  if (const auto primary = generic_methods_.find(key);
      primary != generic_methods_.end()) {
    count_generic(primary->second);
  }
  if (const auto extras = extra_generic_methods_.find(key);
      extras != extra_generic_methods_.end()) {
    for (const GenericMethodDecl& generic : extras->second) count_generic(generic);
  }
  const std::size_t total = candidates.size() + generic_static;
  if (total == 0) {
    error(span, DiagId::SemaUnknownName,
          "type '" + owner_name + "' has no static method '" + method_name + "'");
    return make_error(span);
  }
  if (total > 1) {
    error(span, DiagId::SemaUnsupported,
          "overloaded static method '" + owner_name + "." + method_name +
              "' cannot be used as a value");
    return make_error(span);
  }
  if (generic_static != 0) {
    error(span, DiagId::SemaUnsupported,
          "generic static method '" + owner_name + "." + method_name +
              "' cannot be used as a value");
    return make_error(span);
  }
  if (static_method_private_.contains(key) && static_method_private_.at(key) &&
      current_method_owner_ != owner) {
    error(span, DiagId::SemaPrivateAccess,
          "static method '" + method_name + "' of '" + owner_name + "' is private");
    return make_error(span);
  }
  return build_function_value(candidates.front(), span);
}

HirExprId HirBuilder::build_identifier_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::Identifier) {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
        if (const auto local = find_local(identifier.name); local.has_value()) {
          check_local_initialized(*local, expr.span);
        }
        TypeId variant_expected = expected;
        if (types_.is_infer(types_.unqualified(expected))) {
          variant_expected = resolve_target_expected(expected);
        }
        if (types_.valid(variant_expected) && types_.is_variant(variant_expected) &&
            !find_local(identifier.name)) {
          // S03.4.R02.3: a target-known variant accepts a bare zero-payload alternative.
          if (const auto alt = variant_alt(variant_expected, interner_.view(identifier.name));
              alt.has_value() &&
              types_.info(variant_expected).alternatives[*alt].payload.empty()) {
            return finish(add(variant_expected, hir::HirVariantConstruct{*alt, {}}));
          }
        }
        if (!find_local(identifier.name)) {
          bool implicit_field = false;
          if (current_this_.valid() && (types_.is_struct(current_method_owner_) ||
                                        types_.is_class(current_method_owner_))) {
            const TypeInfo& info = types_.info(current_method_owner_);
            for (const StructField& field : info.fields) {
              if (field.name == interner_.view(identifier.name)) implicit_field = true;
            }
          }
          if (!implicit_field) {
            if (const auto external = find_extern_var(identifier.name, expr.span);
                external.has_value()) {
              if (external->is_runtime_object) {
                return finish(build_unit_object_read(*external, expr.span));
              }
              if (unsafe_depth_ == 0) {
                error(expr.span, DiagId::UnsafeUnitVarAccess,
                      "reading a global variable requires an 'unsafe' block");
              }
              return finish(add(external->type, hir::HirExternRead{external->symbol}));
            }
            if (const auto found = function_symbols_.find(identifier.name);
                found != function_symbols_.end()) {
              if (visible_functions(identifier.name).size() > 1) {
                error(expr.span, DiagId::SemaUnsupported,
                      "overloaded function '" +
                          std::string(interner_.view(identifier.name)) +
                          "' cannot be used as a value");
                return make_error(expr.span);
              }
            }
            if (const auto function = find_function(identifier.name);
                function.has_value()) {
              return finish(build_function_value(*function, expr.span));
            }
          }
        }
        if (const auto value_param = value_bindings_.find(identifier.name);
            value_param != value_bindings_.end()) {
          // A compile-time value parameter (`N: isize`) used as an expression.
          return finish(add(types_.isize_type(),
                            hir::HirIntLiteral{static_cast<std::uint64_t>(
                                value_param->second)}));
        }
        if (const auto constant = find_manifest(identifier.name, expr.span);
            constant.has_value()) {
          return finish(build_manifest_value(*constant, expr.span));
        }
        // A target type already rejected as invalid must not turn a bare alternative such as
        // `None` into a secondary unknown-name diagnostic.
        std::optional<hir::HirPlace> place =
            resolve_place(expr, types_.valid(expected) && types_.is_error(expected));
        if (!place) return make_error(expr.span);
        check_moved_place(*place, expr.span);
        return finish(add(place_type(*place), hir::HirPlaceRead{*place}));
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_this_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::This) {
        if (!current_this_.valid()) {
          error(expr.span, DiagId::SemaUnsupported,
                current_method_is_static_ ? "'this' is not available in a static method"
                                          : "'this' is only valid in methods");
          return make_error(expr.span);
        }
        if (current_ != nullptr && current_->is_constructor) {
          note_shared_this_escape(expr.span);
        }
        {
          const TypeId this_type = current_->locals[current_this_.value()].type;
          // A value-type receiver is a pointer internally; `this` in a value context (for
          // example a `Self`-returning interface default) is its dereference.
          if (expected.valid() && types_.is_pointer(this_type) &&
              types_.info(this_type).element == expected) {
            hir::HirPlace place{current_this_, {}};
            hir::HirProjection deref;
            deref.kind = hir::HirProjection::Kind::Deref;
            place.projections.push_back(deref);
            return finish(add(expected, hir::HirPlaceRead{place}));
          }
          return finish(add(this_type, hir::HirPlaceRead{hir::HirPlace{current_this_, {}}}));
        }
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_field_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::Field) {
        if (auto global = build_global_place(expr, expr.span); global.has_value()) {
          return finish(add(place_type(*global),
                            hir::HirPlaceRead{*global}));
        }
        const auto& field_expr = static_cast<const ast::FieldExpr&>(expr);
        if (!field_expr.arrow &&
            (field_expr.base->kind == ast::NodeKind::Identifier ||
             field_expr.base->kind == ast::NodeKind::TypeName)) {
          if (field_expr.base->kind == ast::NodeKind::Identifier) {
            const auto& base = static_cast<const ast::IdentifierExpr&>(*field_expr.base);
            if (const auto enum_type = peek_type(interner_.view(base.name));
                enum_type.has_value() && types_.is_enum(*enum_type)) {
              const TypeInfo& info = types_.info(*enum_type);
              for (const EnumVariant& variant : info.variants) {
                if (variant.name == interner_.view(field_expr.field)) {
                  return finish(add(*enum_type,
                                    hir::HirIntLiteral{
                                        static_cast<std::uint64_t>(variant.value), true}));
                }
              }
              error(expr.span, DiagId::SemaUnknownName,
                    "enum '" + std::string(info.name) + "' has no variant '" +
                        std::string(interner_.view(field_expr.field)) + "'");
              return make_error(expr.span);
            }
          }
          TypeId lowered_variant_base{};
          if (const auto variant_type =
                  variant_type_of_base(*field_expr.base, &lowered_variant_base);
              variant_type.has_value()) {
            const TypeInfo& info = types_.info(*variant_type);
            for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
              if (info.alternatives[i].name == interner_.view(field_expr.field)) {
                if (!info.alternatives[i].payload.empty()) {
                  error(expr.span, DiagId::SemaArgumentCount,
                        "alternative '" + info.alternatives[i].name + "' requires a payload");
                  return make_error(expr.span);
                }
                return finish(add(*variant_type, hir::HirVariantConstruct{static_cast<std::uint32_t>(i), {}}));
              }
            }
            error(expr.span, DiagId::SemaUnknownName,
                  "variant '" + std::string(info.name) + "' has no alternative '" +
                      std::string(interner_.view(field_expr.field)) + "'");
            return make_error(expr.span);
          } else if (lowered_variant_base.valid() && types_.is_error(lowered_variant_base)) {
            return make_error(expr.span);
          }
          if (const auto owner = static_call_owner(*field_expr.base);
              owner.has_value() &&
              (types_.is_struct(*owner) || types_.is_class(*owner))) {
            return finish(build_static_method_value(*owner, field_expr.field, expr.span));
          }
        }
        if (const auto qualified = split_qualified_name(expr, expr.span);
            qualified.has_value()) {
          if (qualified->trailing.size() == 1) {
            // `a.b.CONST`: the unit must be imported; the constant resolves as a value.
            if (const auto constant =
                    find_manifest_in_unit(qualified->unit, qualified->trailing[0]);
                constant.has_value()) {
              return finish(build_manifest_value(*constant, expr.span));
            }
            error(expr.span, DiagId::SemaUnknownName,
                  "unit '" + qualified->unit_name +
                      "' has no constant or global named '" +
                      std::string(interner_.view(qualified->trailing[0])) + "'");
            return make_error(expr.span);
          }
          if (qualified->trailing.size() == 2) {
            // `a.b.Enum.Variant`: resolve the qualified type in that unit, then its
            // enum member.
            const auto enum_type = find_unit_type(
                qualified->unit, interner_.view(qualified->trailing[0]));
            if (enum_type.has_value() && types_.is_enum(*enum_type)) {
              const TypeInfo& info = types_.info(*enum_type);
              for (const EnumVariant& variant : info.variants) {
                if (variant.name == interner_.view(qualified->trailing[1])) {
                  return finish(add(*enum_type,
                                    hir::HirIntLiteral{
                                        static_cast<std::uint64_t>(variant.value), true}));
                }
              }
              error(expr.span, DiagId::SemaUnknownName,
                    "enum '" + std::string(info.name) + "' has no variant '" +
                        std::string(interner_.view(qualified->trailing[1])) + "'");
              return make_error(expr.span);
            }
          }
        }
        std::optional<hir::HirPlace> place = resolve_place(expr);
        if (!place) return make_error(expr.span);
        check_moved_place(*place, expr.span);
        check_union_field_read(*place, expr.span);
        const TypeId type = place_type(*place);
        return finish(add(type, hir::HirPlaceRead{*place}));
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_index_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::Index) {
        if (auto global = build_global_place(expr, expr.span); global.has_value()) {
          return finish(add(place_type(*global),
                            hir::HirPlaceRead{*global}));
        }
        const auto& index_expr = static_cast<const ast::IndexExpr&>(expr);
        auto base_guess = infer_expr_type(*index_expr.base);
        // `this[i]` in a method/default body indexes the receiver through its
        // operator[]; the receiver's pointer type is internal to value methods.
        if (index_expr.base->kind == ast::NodeKind::This &&
            current_method_owner_.valid()) {
          base_guess = current_method_owner_;
        }
        if (base_guess.has_value() && types_.is_interface_value(*base_guess)) {
          std::optional<hir::HirPlace> receiver = materialize_place(*index_expr.base);
          if (!receiver) return make_error(expr.span);
          check_moved_place(*receiver, expr.span);
          const TypeId interface_type =
              types_.is_dynamic_interface(*base_guess)
                  ? types_.info(*base_guess).element
                  : *base_guess;
          const std::size_t index_count = 1 + index_expr.extra_indices.size();
          const std::vector<InterfaceSig>* signatures =
              dispatchable_signatures(interface_type);
          std::optional<std::uint32_t> slot;
          const InterfaceSig* signature = nullptr;
          if (signatures != nullptr) {
            for (std::size_t i = 0; i < signatures->size(); ++i) {
              const InterfaceSig& candidate = (*signatures)[i];
              if (candidate.name != interner_.intern("operator[]")) continue;
              if (candidate.params.size() != index_count) continue;
              bool isize_params = true;
              for (TypeId param : candidate.params) {
                isize_params = isize_params && param == types_.isize_type();
              }
              if (!isize_params) continue;
              slot = static_cast<std::uint32_t>(i);
              signature = &candidate;
              break;
            }
          }
          if (!slot.has_value() || signature == nullptr) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "interface '" + std::string(types_.name(interface_type)) +
                      "' has no " + std::to_string(index_count) + "-index operator[]");
            return make_error(expr.span);
          }
          std::vector<HirExprId> index_values{
              build_index(*index_expr.index, expr.span)};
          for (const ast::Expr* extra : index_expr.extra_indices) {
            index_values.push_back(build_index(*extra, expr.span));
          }
          const HirExprId receiver_value = add(
              *base_guess, hir::HirPlaceRead{*receiver});
          const TypeId result_type =
              signature->returns_ref ? types_.pointer_to(signature->return_type)
                                     : signature->return_type;
          HirExprId call = add(result_type,
                               hir::HirDynamicCall{receiver_value, interface_type, *slot,
                                                   std::move(index_values)});
          if (signature->returns_ref) {
            if (unsafe_depth_ == 0) {
              error(expr.span, DiagId::DynamicRefSafe,
                    "dynamic ref-returning subscript requires an 'unsafe' block");
            }
            call = read_ref_result(call, expr.span);
          }
          return finish(call);
        }
        const TypeId base_hint =
            base_guess.has_value() ? types_.unqualified(*base_guess) : TypeId{};
        if (is_string_type(base_hint)) {
          // `String[i]` is the library operator[]; string bytes are immutable, so the
          // expression is always a value read (S13.4.R02.11).
          if (!index_expr.extra_indices.empty()) {
            error(expr.span, DiagId::SemaUnsupported,
                  "String indexing takes one subscript per bracket");
            return make_error(expr.span);
          }
          std::optional<hir::HirPlace> base_place;
          HirExprId base_value;
          if (place_capable_expr(*index_expr.base)) {
            base_place = resolve_place(*index_expr.base);
          }
          if (!base_place.has_value()) {
            base_value = build_expr(*index_expr.base, TypeId{});
            convert_to(base_value, string_type_);
          }
          const std::vector<HirExprId> index_values{
              build_index(*index_expr.index, expr.span)};
          const std::vector<FuncId> found = matching_operators_multi(
              string_type_, interner_.intern("[]"),
              std::vector<TypeId>(1, types_.isize_type()));
          if (found.size() == 1) {
            return finish(build_operator_call_multi(found.front(), base_place,
                                                    base_value, index_values,
                                                    expr.span));
          }
          if (found.size() > 1) {
            error(expr.span, DiagId::SemaAmbiguous,
                  "call to operator '[]' is ambiguous");
          } else {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "no matching operator '[]' for 'String'");
          }
          return make_error(expr.span);
        }
        if (base_guess.has_value() &&
            (types_.is_struct(base_hint) || types_.is_class(base_hint)) &&
            operator_types_.contains(base_hint.value())) {
          std::optional<hir::HirPlace> place;
          HirExprId base_value;
          if (place_capable_expr(*index_expr.base)) {
            place = resolve_place(*index_expr.base);
          }
          if (!place.has_value()) base_value = build_expr(*index_expr.base, TypeId{});
          if (place.has_value()) {
            check_moved_place(*place, expr.span);
            check_union_field_read(*place, expr.span);
          }
          const TypeId owner =
              types_.unqualified(place.has_value() ? place_type(*place)
                                                   : unit_.expr(base_value).type);
          const std::size_t index_count = 1 + index_expr.extra_indices.size();
          const auto index_signature = user_index_operand_types(owner, index_count);
          bool legacy_isize_indices = true;
          if (index_signature.has_value()) {
            for (TypeId param : *index_signature) {
              if (types_.unqualified(param) != types_.isize_type()) {
                legacy_isize_indices = false;
                break;
              }
            }
          }
          std::vector<HirExprId> index_values;
          if (legacy_isize_indices || !index_signature.has_value()) {
            index_values.push_back(build_index(*index_expr.index, expr.span));
            for (const ast::Expr* extra : index_expr.extra_indices) {
              index_values.push_back(build_index(*extra, expr.span));
            }
          } else {
            // User operator[] with key/non-isize operands: build each argument with the
            // declared parameter type so key literals/conversions resolve naturally.
            index_values.push_back(
                build_expr(*index_expr.index, (*index_signature)[0]));
            for (std::size_t i = 0; i < index_expr.extra_indices.size(); ++i) {
              index_values.push_back(build_expr(
                  *index_expr.extra_indices[i], (*index_signature)[i + 1]));
            }
          }
          std::vector<TypeId> index_types;
          index_types.reserve(index_values.size());
          for (HirExprId value : index_values) {
            index_types.push_back(types_.unqualified(unit_.expr(value).type));
          }
          const std::vector<FuncId> found =
              matching_operators_multi(owner, interner_.intern("[]"), index_types);
          const bool receiver_const =
              types_.is_const(place.has_value() ? place_type(*place)
                                                : unit_.expr(base_value).type) ||
              (place.has_value() && place_is_const(*place));
          FuncId selected{};
          if (found.size() == 1) {
            selected = found.front();
            if (receiver_const && !unit_.function(selected).is_const_method) {
              error(expr.span, DiagId::SemaConstMethod,
                    "const view cannot call a non-const operator[]");
              return make_error(expr.span);
            }
          } else if (found.size() > 1) {
            for (FuncId candidate : found) {
              if (!receiver_const && !unit_.function(candidate).is_const_method) {
                if (selected.valid()) { selected = FuncId{}; break; }
                selected = candidate;
              }
            }
            if (receiver_const) {
              for (FuncId candidate : found) {
                if (unit_.function(candidate).is_const_method) {
                  if (selected.valid()) { selected = FuncId{}; break; }
                  selected = candidate;
                }
              }
              if (!selected.valid()) {
                error(expr.span, DiagId::SemaConstMethod,
                      "const view cannot call a non-const operator[]");
                return make_error(expr.span);
              }
            }
            if (!selected.valid()) {
              for (FuncId candidate : found) {
                if (unit_.function(candidate).is_const_method) {
                  if (selected.valid()) { selected = FuncId{}; break; }
                  selected = candidate;
                }
              }
            }
            if (!selected.valid()) {
              error(expr.span, DiagId::SemaAmbiguous,
                    "call to operator '[]' is ambiguous");
              return make_error(expr.span);
            }
          } else {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "no matching operator '[]' for '" +
                      std::string(types_.name(owner)) + "'");
            return make_error(expr.span);
          }
          HirExprId call = build_operator_call_multi(
              selected, place, base_value, index_values, expr.span);
          if (unit_.function(selected).returns_ref) {
            call = read_ref_result(call, expr.span);
          }
          return finish(call);
        }
        std::optional<hir::HirPlace> place = resolve_place(expr);
        if (!place) return make_error(expr.span);
        check_moved_place(*place, expr.span);
        check_union_field_read(*place, expr.span);
        const TypeId type = place_type(*place);
        return finish(add(type, hir::HirPlaceRead{*place}));
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_para_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::ParaForExpr) {
    const auto& para = static_cast<const ast::ParaForExpr&>(expr);
    if (para.loop == nullptr) return make_error(expr.span);
    return build_parallel_para_for_expression(*para.loop, expected, expr.span);
  }
  if (expr.kind == ast::NodeKind::ParaExpr) {
        const auto& para = static_cast<const ast::ParaExpr&>(expr);
        if (para.sections.empty()) {
          return make_error(expr.span);
        }
        if (single_threaded_) {
          error(expr.span, DiagId::SemaUnsupported,
                "'para' is not available in single-threaded builds");
        }
        if (parallel_para_enabled()) {
          const HirExprId result =
              build_parallel_para_expression(para, expected, expr.span);
          if (!result.valid()) return make_error(expr.span);
          parallel_exprs_.insert(result.value());
          return result;
        }
        TypeId expected_element{};
        if (types_.valid(expected) && !types_.is_error(expected)) {
          const TypeId base = types_.unqualified(expected);
          if (types_.kind(base) == TypeKind::Array) {
            expected_element = types_.info(base).element;
          }
        }
        const auto section_diverges = [&](const ast::ParaSectionAst& section) {
          return (section.body != nullptr &&
                  ast_block_diverges(*section.body, false)) ||
                 (section.value != nullptr && ast_expr_diverges(*section.value));
        };
        TypeId element{};
        bool element_known = false;
        for (const ast::ParaSectionAst& section : para.sections) {
          if (section_diverges(section) || section.value == nullptr) continue;
          if (const auto type = infer_expr_type(*section.value);
              type.has_value() && !types_.is_void(*type) && !types_.is_error(*type)) {
            element = types_.unqualified(*type);
            element_known = true;
            break;
          }
        }
        if (!element_known && expected_element.valid() &&
            !types_.is_void(expected_element) && !types_.is_error(expected_element)) {
          element = types_.unqualified(expected_element);
          element_known = true;
        }
        if (!element_known) {
          error(expr.span, DiagId::SemaParaSectionType,
                "each 'para' expression section must produce a value");
          return make_error(expr.span);
        }
        std::vector<HirExprId> values;
        values.reserve(para.sections.size());
        for (const ast::ParaSectionAst& section : para.sections) {
          const bool diverges = section_diverges(section);
          if (!diverges && section.value == nullptr) {
            error(section.span, DiagId::SemaParaSectionType,
                  "each 'para' expression section must end with a non-void expression "
                  "statement");
            return make_error(expr.span);
          }
          std::unordered_set<std::uint32_t> captures;
          active_captures_ = &captures;
          capture_boundary_ = current_->locals.size();
          captured_this_ = false;
          const HirExprId value = build_value_block_parts(
              section.body, section.value, element, expr.span, DiagId::SemaParaSectionType,
              "each 'para' expression section must end with a non-void expression statement",
              nullptr);
          check_para_captures(expr.span);
          if (!value.valid()) return make_error(expr.span);
          values.push_back(value);
        }
        const TypeId array_type = types_.array_of(element, para.sections.size());
        const HirExprId result =
            finish(add(array_type, hir::HirArrayLiteral{std::move(values)}));
        if (result.valid()) parallel_exprs_.insert(result.value());
        return result;
  }
  return make_error(expr.span);
}
}  // namespace muc
