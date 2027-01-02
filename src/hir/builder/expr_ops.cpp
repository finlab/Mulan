// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unary, cast, is, question, sizeof, and offsetof lowering
// not:       literal/name/call expression lowering
// pass:      sema → hir
// concept:   operator expressions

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

HirExprId HirBuilder::build_unary_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::Paren) {
        return build_expr(*static_cast<const ast::ParenExpr&>(expr).inner, expected);
  }
  if (expr.kind == ast::NodeKind::Unary) {
        const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
        // `-9223372036854775808` (long minimum): the magnitude 2^63 is only valid directly
        // under a unary `-` (S01.4.R03.5).
        if (unary.op == UnaryOp::Negate && unary.operand != nullptr &&
            unary.operand->kind == ast::NodeKind::IntLiteral) {
          const auto& literal = static_cast<const ast::IntLiteral&>(*unary.operand);
          constexpr std::uint64_t kLongMinMagnitude = 0x8000000000000000ULL;
          if ((literal.suffix == IntSuffix::None ||
               literal.suffix == IntSuffix::L) &&
              literal.value == kLongMinMagnitude) {
            const TypeId type = expected == types_.long_type() ? expected : types_.long_type();
            return finish(add(type, hir::HirIntLiteral{kLongMinMagnitude}));
          }
          // A negated unsuffixed literal takes the expected type when the negative value
          // fits it (S01.4.R03.1): `char c = -1` is one char literal, not a narrowing
          // conversion of an int value. `-` stays the ordinary unary operator (S01.4.R05).
          if (literal.suffix == IntSuffix::None && expected.valid() &&
              types_.is_signed_integer(expected)) {
            const std::uint64_t bits = types_.info(expected).bits;
            const std::uint64_t magnitude_limit =
                bits >= 64 ? kLongMinMagnitude : (std::uint64_t{1} << (bits - 1));
            if (literal.value <= magnitude_limit) {
              const std::uint64_t mask =
                  bits >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << bits) - 1;
              return finish(add(expected, hir::HirIntLiteral{(0 - literal.value) & mask}));
            }
          }
        }
        if (unary.op == UnaryOp::AddressOf) {
          if (unary.operand->kind == ast::NodeKind::Identifier) {
            const auto& identifier =
                static_cast<const ast::IdentifierExpr&>(*unary.operand);
            if (!find_local(identifier.name)) {
              if (const auto functions = function_symbols_.find(identifier.name);
                  functions != function_symbols_.end() &&
                  std::any_of(functions->second.begin(), functions->second.end(),
                              [&](const FunctionSymbol& symbol) {
                                return can_see(symbol.unit, symbol.visibility);
                              })) {
                // A function name already denotes a function value (06): `&f` is not a
                // pointer-to-function spelling.
                error(expr.span, DiagId::SemaUnsupported,
                      "a function name is already a function value; use it without '&'");
                return make_error(expr.span);
              }
            }
          }
          // A call denotes storage only when it returns `ref`/`const ref` (06); every other
          // call produces a temporary value, which has no address (02 S02.4.R07.1).
          const ast::Expr* called = unary.operand;
          while (called->kind == ast::NodeKind::Paren) {
            called = static_cast<const ast::ParenExpr&>(*called).inner;
          }
          if (called->kind == ast::NodeKind::Call) {
            const auto callee = direct_callee(static_cast<const ast::CallExpr&>(*called));
            if (!callee.has_value() || !unit_.function(*callee).returns_ref) {
              error(expr.span, DiagId::SemaTypeMismatch,
                    "cannot take the address of a temporary value");
              return make_error(expr.span);
            }
            // The ref return already is the referent's address; `&f()` is that pointer.
            const HirExprId pointer = build_expr(*called, TypeId{}, true);
            const TypeId pointer_type = unit_.expr(pointer).type;
            if (types_.is_error(pointer_type)) return make_error(expr.span);
            if (!types_.is_pointer(pointer_type)) {
              error(expr.span, DiagId::SemaTypeMismatch,
                    "a ref-returning call did not produce a reference");
              return make_error(expr.span);
            }
            return finish(pointer);
          }
          if (!place_capable_expr(*unary.operand)) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "cannot take the address of a temporary value");
            return make_error(expr.span);
          }
          if (auto global = build_global_place(*unary.operand, expr.span);
              global.has_value()) {
            return finish(add(types_.pointer_to(place_type(*global)),
                              hir::HirAddressOf{*global}));
          }
          if (unary.operand->kind == ast::NodeKind::Identifier) {
            const auto& identifier =
                static_cast<const ast::IdentifierExpr&>(*unary.operand);
            if (!find_local(identifier.name)) {
              if (const auto external = find_extern_var(identifier.name, expr.span);
                  external.has_value()) {
                const TypeId pointee = external->is_runtime_object &&
                                               external->is_const_object
                                           ? types_.const_type(external->type)
                                           : external->type;
                return finish(add(types_.pointer_to(pointee),
                                  hir::HirGlobalAddress{external->symbol, pointee}));
              }
            }
          }
          std::optional<hir::HirPlace> place = resolve_place(*unary.operand);
          if (!place) return make_error(expr.span);
          // A moved-from value may not be read, referenced, moved again, or addressed
          // (02 S02.4.R07.1).
          check_moved_place(*place, expr.span);
          check_para_place_use(*place, expr.span, "take the address of");
          note_shared_ref_escape(*place, expr.span);
          const TypeId place_type_ = place_type(*place);
          if (types_.is_error(place_type_)) return make_error(expr.span);
          const TypeId pointed_type =
              place_is_const(*place) && !types_.is_const(place_type_)
                  ? types_.const_type(place_type_)
                  : place_type_;
          return finish(add(types_.pointer_to(pointed_type), hir::HirAddressOf{*place}));
        }
        if (unary.op == UnaryOp::Deref) {
          const HirExprId pointer = build_expr(*unary.operand, TypeId{});
          const TypeId pointer_type = unit_.expr(pointer).type;
          TypeId type = types_.error_type();
          if (types_.is_pointer(pointer_type)) {
            type = types_.info(pointer_type).element;
          } else if (!types_.is_error(pointer_type)) {
            error(expr.span, DiagId::SemaInvalidOperand, "'*' requires a pointer operand");
          }
          if (unsafe_depth_ == 0 && !unary.is_promoted_deref &&
              !types_.is_error(pointer_type)) {
            error(expr.span, DiagId::PointerExplosionUnsafe,
                  "dereferencing a pointer requires an 'unsafe' block");
          }
          return finish(add(type, hir::HirDeref{pointer}));
        }
        if (unary.op == UnaryOp::Move) {
          if (!place_capable_expr(*unary.operand)) {
            error(expr.span, DiagId::SemaUnsupported, "'move' needs a variable name");
            return make_error(expr.span);
          }
          std::optional<hir::HirPlace> place = resolve_place(*unary.operand);
          if (!place) return make_error(expr.span);
          check_moved_place(*place, expr.span);
          check_para_place_use(*place, expr.span, "move");
          note_shared_ref_escape(*place, expr.span);
          check_union_field_read(*place, expr.span);
          check_const_object_write(*place, expr.span);
          const TypeId moved_type = place_type(*place);
          if (types_.is_error(moved_type)) return make_error(expr.span);
          if (types_.is_const(moved_type) || place_is_const(*place)) {
            error(expr.span, DiagId::SemaConstAssignment, "cannot move a const value");
            return make_error(expr.span);
          }
          if (types_.kind(moved_type) == TypeKind::Struct ||
              types_.kind(moved_type) == TypeKind::Variant ||
              types_.kind(moved_type) == TypeKind::Union ||
              types_.kind(moved_type) == TypeKind::Array) {
            std::unordered_set<std::uint32_t> seen;
            if (!type_movable(moved_type, seen)) {
              error(expr.span, DiagId::SemaUnsupported,
                    "cannot move a value of a nomove type");
            }
          }
          // Dynamic indices are not tracked; safe code cannot prove which element moved.
          // A move receiver points at an owned temporary, so moves through `this` are safe.
          const bool owned_receiver_place =
              current_receiver_by_value_ && place->local == current_this_;
          const bool dynamic_place =
              place_has_dynamic_projection(*place) && !owned_receiver_place;
          if (dynamic_place && unsafe_depth_ == 0) {
            error(expr.span, DiagId::SemaUnsafeRequired,
                  "moving through a dynamic index requires an 'unsafe' block");
          }
          check_local_borrow_move(*place, expr.span);
          if (!dynamic_place) mark_place_moved(place_key(*place));
          const bool handle_move = types_.is_class(moved_type) ||
                                   types_.is_interface_value(moved_type) ||
                                   types_.is_delegate(moved_type) ||
                                   types_.is_dynamic_array(moved_type) ||
                                   types_.is_weak(moved_type);
          const HirExprId moved =
              handle_move
                  ? unit_.add_expr(moved_type, expr.span, hir::HirMove{*place})
                  : unit_.add_expr(moved_type, expr.span, hir::HirPlaceRead{*place});
          move_exprs_.insert(moved.value());
          return finish(moved);
        }
        if (unary.op == UnaryOp::Negate || unary.op == UnaryOp::Positive ||
            unary.op == UnaryOp::BitNot) {
          const auto operand_guess = infer_expr_type(*unary.operand);
          if (operand_guess.has_value() && types_.is_struct(*operand_guess) &&
              operator_types_.contains(operand_guess->value())) {
            std::optional<hir::HirPlace> place;
            if (place_capable_expr(*unary.operand)) place = resolve_place(*unary.operand);
            HirExprId value;
            if (!place.has_value()) value = build_expr(*unary.operand, TypeId{});
            if (auto user = build_user_unary(place, value, unary.op, expr.span)) {
              return finish(*user);
            }
            return make_error(expr.span);
          }
        }
        const TypeId operand_expected = unary.op == UnaryOp::LogicalNot ? types_.bool_type() : TypeId{};
        const HirExprId operand = build_expr(*unary.operand, operand_expected);
        const TypeId operand_type = unit_.expr(operand).type;
        if (types_.is_class(operand_type) && operator_types_.contains(operand_type.value())) {
          if (unary.op == UnaryOp::Negate || unary.op == UnaryOp::Positive ||
              unary.op == UnaryOp::BitNot) {
            if (auto user = build_user_unary(std::nullopt, operand, unary.op, expr.span)) {
              return finish(*user);
            }
            return make_error(expr.span);
          }
        }
        TypeId type = types_.error_type();
        switch (unary.op) {
          case UnaryOp::LogicalNot:
            if (types_.is_bool(operand_type) || types_.is_error(operand_type)) {
              type = types_.bool_type();
            } else {
              error(expr.span, DiagId::SemaInvalidOperand, "'not' requires a bool operand");
            }
            break;
          case UnaryOp::Negate:
          case UnaryOp::Positive:
            if (types_.is_numeric(operand_type) || types_.is_error(operand_type)) {
              type = operand_type;
            } else {
              error(expr.span, DiagId::SemaInvalidOperand, "unary operator requires a number");
            }
            break;
          case UnaryOp::BitNot:
            if (types_.is_integer(operand_type) || types_.is_error(operand_type)) {
              type = operand_type;
            } else {
              error(expr.span, DiagId::SemaInvalidOperand, "'~' requires an integer operand");
            }
            break;
          case UnaryOp::Move: break;  // handled above
          case UnaryOp::AddressOf:
          case UnaryOp::Deref:
            break;  // handled above
        }
        return finish(add(type, hir::HirUnary{unary.op, operand}));
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_is_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::Is) {
        const auto& is_expr = static_cast<const ast::IsExpr&>(expr);
        if (!is_expr.bindings.empty()) {
          error(expr.span, DiagId::SemaUnsupported,
                "'is' bindings are only allowed in an 'if' condition");
          return make_error(expr.span);
        }
        const HirExprId value = build_expr(*is_expr.value, TypeId{});
        const TypeId from = unit_.expr(value).type;
        if (types_.is_variant(from) && is_expr.type != nullptr &&
            is_expr.type->kind == ast::NodeKind::NamedType) {
          // `v is Some`: a tag test against the named alternative (S03.5).
          const auto& named = static_cast<const ast::NamedType&>(*is_expr.type);
          const std::string_view name = interner_.view(named.name);
          const TypeInfo& info = types_.info(from);
          for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
            if (info.alternatives[i].name != name) continue;
            const LocalId temp = add_local(
                interner_.intern("$is" + std::to_string(match_counter_++)), from,
                false, false, expr.span, false);
            pending_stmts_.push_back(unit_.add_stmt(expr.span,
                                                    hir::HirLocalDecl{temp, value}));
            const auto tag_place = hir::HirPlace{
                temp,
                {hir::HirProjection{hir::HirProjection::Kind::VariantTag, HirExprId{}, 0}}};
            const HirExprId tag = unit_.add_expr(types_.int_type(), expr.span,
                                                 hir::HirPlaceRead{tag_place});
            const HirExprId alt_value = unit_.add_expr(
                types_.int_type(), expr.span,
                hir::HirIntLiteral{static_cast<std::uint64_t>(i)});
            return finish(add(types_.bool_type(),
                              hir::HirBinary{BinaryOp::Equal, tag, alt_value}));
          }
        }
        const TypeId target = is_expr.type != nullptr ? lower_type(*is_expr.type)
                                                      : types_.error_type();
        const TypeId from_base = types_.unqualified(from);
        const TypeId target_base = types_.unqualified(target);
        const TypeId target_interface =
            types_.is_dynamic_interface(target_base)
                ? types_.info(target_base).element
                : target_base;
        if (types_.is_interface_value(from) && types_.is_class(target)) {
          const TypeId source_interface =
              types_.is_dynamic_interface(from) ? types_.info(from).element : from_base;
          if (!class_conforms(target_base, source_interface)) {
            const HirExprId null_value =
                unit_.add_expr(from, expr.span, hir::HirNullLiteral{});
            const HirExprId comparison = unit_.add_expr(
                types_.bool_type(), expr.span,
                hir::HirBinary{BinaryOp::NotEqual, value, null_value});
            const HirExprId false_value = unit_.add_expr(
                types_.bool_type(), expr.span, hir::HirBoolLiteral{false});
            return finish(add(types_.bool_type(),
                              hir::HirBinary{BinaryOp::LogicalAnd, comparison,
                                            false_value}));
          }
          return finish(add(types_.bool_type(), hir::HirDynamicIs{value, target_base}));
        }
        if (types_.is_interface_value(from) && types_.is_interface_value(target)) {
          return finish(add(types_.bool_type(),
                            hir::HirDynamicIs{value, target_interface}));
        }
        if (types_.is_class(from) && (types_.is_class(target) ||
                                      types_.is_interface_value(target))) {
          bool possible = true;
          if (types_.is_class(target)) {
            possible = target_base == from_base;
          } else {
            possible = class_conforms(from_base, target_interface);
          }
          if (!possible) {
            const HirExprId null_value =
                unit_.add_expr(from, expr.span, hir::HirNullLiteral{});
            const HirExprId comparison = unit_.add_expr(
                types_.bool_type(), expr.span,
                hir::HirBinary{BinaryOp::NotEqual, value, null_value});
            const HirExprId false_value = unit_.add_expr(
                types_.bool_type(), expr.span, hir::HirBoolLiteral{false});
            return finish(add(types_.bool_type(),
                              hir::HirBinary{BinaryOp::LogicalAnd, comparison,
                                            false_value}));
          }
          const HirExprId null_value = unit_.add_expr(from, expr.span, hir::HirNullLiteral{});
          return finish(add(types_.bool_type(),
                            hir::HirBinary{BinaryOp::NotEqual, value, null_value}));
        }
        error(expr.span, DiagId::SemaUnsupported,
              "'is' supports class/interface values and class/interface targets");
        return make_error(expr.span);
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_cast_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::Cast) {
        const auto& cast = static_cast<const ast::CastExpr&>(expr);
        const TypeId target = cast.type != nullptr ? lower_type(*cast.type) : types_.error_type();
        HirExprId value = build_expr(*cast.value, TypeId{});
        const TypeId from = unit_.expr(value).type;
        const TypeId from_base = types_.unqualified(from);
        const TypeId target_base = types_.unqualified(target);
        const bool removes_const = types_.is_const(from) && !types_.is_const(target);
        const auto require_unsafe_for_const_removal = [&]() {
          if (removes_const && unsafe_depth_ == 0) {
            error(expr.span, DiagId::SemaUnsafeRequired,
                  "removing const from a class or interface handle requires an 'unsafe' block");
          }
        };
        if (types_.is_interface_value(from) && types_.is_class(target)) {
          const TypeId source_interface =
              types_.is_dynamic_interface(from) ? types_.info(from).element : from_base;
          if (!class_conforms(target_base, source_interface)) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "'" + type_name(target) + "' does not conform to the interface");
          }
          require_unsafe_for_const_removal();
          return finish(add(target, hir::HirDynamicCast{value, target}));
        }
        if (types_.is_interface_value(from) && types_.is_interface_value(target)) {
          require_unsafe_for_const_removal();
          const TypeId target_interface =
              types_.is_dynamic_interface(target_base)
                  ? types_.info(target_base).element
                  : target_base;
          const TypeId dynamic_target = types_.dynamic_interface_type(target_interface);
          const TypeId result_type = types_.is_const(target)
                                         ? types_.const_type(dynamic_target)
                                         : dynamic_target;
          return finish(add(result_type, hir::HirDynamicCast{value, target_interface}));
        }
        if (types_.is_class(from) && types_.is_class(target)) {
          if (from_base == target_base) {
            // Classes have no inheritance, so only the const view can differ. Removing
            // const is the unsafe direction (11 S11.6.R01); adding it is an implicit
            // view widening.
            if (from == target) return finish(value);
            if (removes_const) {
              if (unsafe_depth_ == 0) {
                error(expr.span, DiagId::SemaUnsafeRequired,
                      "removing const from a class handle requires an 'unsafe' block");
              }
              return finish(add(target, hir::HirCast{value}));
            }
            if (!convert_to(value, target)) return make_error(expr.span);
            return finish(value);
          }
          error(expr.span, DiagId::SemaTypeMismatch,
                "classes have no inheritance; this downcast cannot succeed");
          return make_error(expr.span);
        }
        if (types_.is_class(from) && types_.is_interface_value(target)) {
          const TypeId target_interface =
              types_.is_dynamic_interface(target_base)
                  ? types_.info(target_base).element
                  : target_base;
          if (!class_conforms(from_base, target_interface)) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "'" + type_name(from) + "' does not conform to the interface");
            return make_error(expr.span);
          }
          require_unsafe_for_const_removal();
          const TypeId dynamic_target = types_.dynamic_interface_type(target_interface);
          const TypeId result_type = types_.is_const(target)
                                         ? types_.const_type(dynamic_target)
                                         : dynamic_target;
          if (!convert_to(value, result_type)) {
            return make_error(expr.span);
          }
          return finish(value);
        }
        if (from_base == target_base &&
            (types_.is_struct(target_base) || types_.is_variant(target_base) ||
             types_.is_union(target_base) || types_.kind(target_base) == TypeKind::Array)) {
          // A same-type value cast is an identity view: the consumer still copies/moves the
          // place through its lifecycle hook instead of bit-copying the storage.
          if (from != target) {
            if (cast_removes_const(from, target) && unsafe_depth_ == 0) {
              error(expr.span, DiagId::SemaUnsafeRequired,
                    "removing const from a pointer or array requires an 'unsafe' block (S11.6.R01)");
            }
            value = add(target, hir::HirConvert{value});
          }
          return finish(value);
        }
        if (types_.is_function_pointer(from) && types_.is_function_pointer(target) &&
            types_.info(target).is_unsafe) {
          if (const auto* fv = std::get_if<hir::HirFunctionValue>(&unit_.expr(value).data)) {
            const hir::HirFunction& f = unit_.function(fv->function);
            if (!f.is_unsafe && !f.is_extern && !f.is_export) {
              unit_.function(fv->function).is_c_abi = true;
            }
          }
        }
        if (!types_.explicitly_convertible(from, target)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "cannot cast '" + type_name(from) + "' to '" + type_name(target) + "'");
        } else if (cast_removes_const(from, target) && unsafe_depth_ == 0) {
          error(expr.span, DiagId::SemaUnsafeRequired,
                "removing const from a pointer or array requires an 'unsafe' block (S11.6.R01)");
        }
        return finish(add(target, hir::HirCast{value}));
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_question_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::Question) {
        // `?` early-returns a value; it is forbidden in a noexcept context, where it could
        // only fail by escaping as an exception (S04.5.R03.7, S05.5.R02.4).
        if (current_ != nullptr && current_->is_noexcept) {
          error(expr.span, DiagId::SemaUnsupported,
                "'?' cannot be used in a noexcept function");
          return make_error(expr.span);
        }
        if (para_section_depth_ > 0) {
          error(expr.span, DiagId::SemaUnsupported,
                "'?' cannot be used in a para section");
          return make_error(expr.span);
        }
        const auto& question = static_cast<const ast::QuestionExpr&>(expr);
        const HirExprId value = build_expr(*question.value, TypeId{});
        const TypeId source = unit_.expr(value).type;
        const TypeId result = current_->return_type;
        const auto source_some = variant_alt(source, "Some");
        const auto source_ok = variant_alt(source, "Ok");
        const auto target_some = variant_alt(result, "Some");
        const auto target_ok = variant_alt(result, "Ok");
        if (source_some.has_value()) {
          if (target_some.has_value()) {
            const TypeId payload_type =
                types_.info(source).alternatives[*source_some].payload[0];
            const bool moved_scrutinee = move_exprs_.contains(value.value());
            // `?` lowering copies an lvalue scrutinee into an owned temporary and moves
            // the extracted payload out: make sure the derived hooks exist for MIR.
            if (!moved_scrutinee) (void)hook_for(source, false, false);
            (void)hook_for(payload_type, true, false);
            return finish(add(payload_type,
                              hir::HirQuestion{value, true, moved_scrutinee}));
          }
          if (target_ok.has_value()) {
            error(expr.span, DiagId::QuestionOptionInResult,
                  "Option '?' cannot be used in a function returning Result");
            return make_error(expr.span);
          }
          error(expr.span, DiagId::QuestionOutsideResultFn,
                "'?' requires the enclosing function to return Option or Result");
          return make_error(expr.span);
        }
        if (source_ok.has_value()) {
          if (!target_ok.has_value()) {
            if (target_some.has_value()) {
              error(expr.span, DiagId::QuestionResultInOption,
                    "Result '?' cannot be used in a function returning Option");
            } else {
              error(expr.span, DiagId::QuestionOutsideResultFn,
                    "'?' requires the enclosing function to return Option or Result");
            }
            return make_error(expr.span);
          }
          const TypeInfo& source_info = types_.info(source);
          const TypeInfo& result_info = types_.info(result);
          if (source_info.alternatives.size() != 2 ||
              result_info.alternatives.size() != 2 ||
              source_info.alternatives[1].payload.empty() ||
              result_info.alternatives[1].payload.empty() ||
              source_info.alternatives[1].payload[0] !=
                  result_info.alternatives[1].payload[0]) {
            error(expr.span, DiagId::QuestionErrorMismatch,
                  "'?' requires the function to return Result with the same error type");
            return make_error(expr.span);
          }
          {
            const TypeId ok_type = source_info.alternatives[*source_ok].payload[0];
            const TypeId error_type = source_info.alternatives[1].payload[0];
            const bool moved_scrutinee = move_exprs_.contains(value.value());
            if (!moved_scrutinee) (void)hook_for(source, false, false);
            (void)hook_for(ok_type, true, false);
            (void)hook_for(error_type, true, false);
            return finish(add(ok_type, hir::HirQuestion{value, false, moved_scrutinee}));
          }
        }
        error(expr.span, DiagId::QuestionOnNonResult,
              "'?' requires an Option or Result value");
        return make_error(expr.span);
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_sizeof_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::SizeofType) {
        const auto& sizeof_expr = static_cast<const ast::SizeofTypeExpr&>(expr);
        const TypeId operand_type =
            sizeof_expr.type != nullptr ? lower_type(*sizeof_expr.type) : types_.error_type();
        if (types_.is_void(operand_type)) {
          error(expr.span, DiagId::SemaVoidValue,
                std::string("'") + (sizeof_expr.is_alignof ? "alignof" : "sizeof") +
                    "(void)' is not allowed");
          return make_error(expr.span);
        }
        if (types_.is_error(operand_type)) return make_error(expr.span);
        const TypeInfo& info = types_.info(operand_type);
        std::uint64_t value = 0;
        if (sizeof_expr.is_alignof) {
          value = info.align;
        } else {
          value = (info.bits + 7) / 8;
        }
        return finish(add(types_.isize_type(), hir::HirIntLiteral{value}));
  }
  if (expr.kind == ast::NodeKind::SizeofExpr) {
        const auto& sizeof_expr = static_cast<const ast::SizeofExpr&>(expr);
        const auto operand_type =
            sizeof_expr.operand != nullptr ? sizeof_operand_type(*sizeof_expr.operand)
                                           : std::nullopt;
        if (!operand_type.has_value()) {
          error(expr.span, DiagId::SemaUnknownType,
                "cannot determine the type of the '" +
                    std::string(sizeof_expr.is_alignof ? "alignof" : "sizeof") + "' operand");
          return make_error(expr.span);
        }
        if (types_.is_void(*operand_type)) {
          error(expr.span, DiagId::SemaVoidValue,
                std::string("'") + (sizeof_expr.is_alignof ? "alignof" : "sizeof") +
                    "(void)' is not allowed");
          return make_error(expr.span);
        }
        if (types_.is_error(*operand_type)) return make_error(expr.span);
        const TypeInfo& info = types_.info(*operand_type);
        const std::uint64_t value =
            sizeof_expr.is_alignof ? info.align : (info.bits + 7) / 8;
        return finish(add(types_.isize_type(), hir::HirIntLiteral{value}));
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_typeof_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  TypeId operand_type = types_.error_type();
  if (expr.kind == ast::NodeKind::TypeofType) {
    const auto& type = static_cast<const ast::TypeofTypeExpr&>(expr);
    operand_type = type.type != nullptr ? lower_type(*type.type) : types_.error_type();
  } else if (expr.kind == ast::NodeKind::TypeofExpr) {
    const auto& type = static_cast<const ast::TypeofExpr&>(expr);
    const auto inferred =
        type.operand != nullptr ? sizeof_operand_type(*type.operand) : std::nullopt;
    if (inferred.has_value()) {
      operand_type = *inferred;
    } else {
      error(expr.span, DiagId::SemaUnknownType,
            "cannot determine the type of the 'typeof' operand");
      return make_error(expr.span);
    }
  }
  if (types_.is_error(operand_type)) return make_error(expr.span);
  if (types_.is_void(operand_type)) {
    error(expr.span, DiagId::SemaVoidValue, "'typeof(void)' is not allowed");
    return make_error(expr.span);
  }
  // The null type has no identity of its own: both `typeof(null)` and the default
  // `type_info()` value denote the reserved id 0 (04 S04.6.R05.2).
  const std::uint64_t id = types_.is_null(operand_type)
                               ? 0
                               : static_cast<std::uint64_t>(operand_type.value());
  return finish(add(types_.type_info_type(), hir::HirIntLiteral{id}));
}

HirExprId HirBuilder::build_type_info_query(HirExprId value, hir::TypeInfoQuery query,
                                            Span span) {
  TypeId result = types_.isize_type();
  if (query == hir::TypeInfoQuery::Id) {
    result = types_.ulong_type();
  } else if (query == hir::TypeInfoQuery::NamePtr) {
    result = types_.pointer_to(types_.char_type());
  }
  return unit_.add_expr(result, span, hir::HirTypeInfoQuery{value, query});
}

HirExprId HirBuilder::build_type_info_name(HirExprId value, Span span) {
  if (!string_type_.valid()) {
    error(span, DiagId::SemaUnknownType,
          "'type_info.name()' requires the prelude type 'String'");
    return make_error(span);
  }
  resolve_string_contract();
  if (!string_factory_.valid() || string_factory_.value() >= unit_.function_count()) {
    return make_error(span);
  }
  const LocalId temp = add_local(
      interner_.intern("$typeinfo_name" + std::to_string(match_counter_++)),
      types_.type_info_type(), false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirAssign{hir::HirPlace{temp, {}}, value}));
  const hir::HirPlace place{temp, {}};
  const auto read = [&]() -> HirExprId {
    return unit_.add_expr(types_.type_info_type(), span, hir::HirPlaceRead{place});
  };
  const HirExprId pointer =
      build_type_info_query(read(), hir::TypeInfoQuery::NamePtr, span);
  const HirExprId length =
      build_type_info_query(read(), hir::TypeInfoQuery::NameLen, span);
  return unit_.add_expr(string_type_, span, hir::HirCall{string_factory_, {pointer, length}});
}

HirExprId HirBuilder::build_offsetof_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::Offsetof) {
        const auto& offsetof_expr = static_cast<const ast::OffsetofExpr&>(expr);
        const TypeId struct_type =
            offsetof_expr.type != nullptr ? lower_type(*offsetof_expr.type) : types_.error_type();
        if (types_.is_error(struct_type)) return make_error(expr.span);
        if (!types_.is_struct(struct_type) && !types_.is_union(struct_type)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "'offsetof' requires a struct or union type");
          return make_error(expr.span);
        }
        const TypeInfo& info = types_.info(struct_type);
        for (const StructField& field : info.fields) {
          if (field.name == interner_.view(offsetof_expr.field)) {
            return finish(add(types_.isize_type(), hir::HirIntLiteral{field.offset}));
          }
        }
        if (const auto promoted =
                find_promoted_field(struct_type, interner_.view(offsetof_expr.field));
            promoted.has_value()) {
          if (const auto value = promoted_field_offset(struct_type, *promoted);
              value.has_value()) {
            return finish(add(types_.isize_type(), hir::HirIntLiteral{*value}));
          }
        }
        error(expr.span, DiagId::SemaUnknownName,
              "struct '" + std::string(types_.name(struct_type)) + "' has no field '" +
                  std::string(interner_.view(offsetof_expr.field)) + "'");
        return make_error(expr.span);
  }
  return make_error(expr.span);
}
}  // namespace muc
