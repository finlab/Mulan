// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      argument/ref/pointer adaptation and alignment checks at call sites
// not:       call resolution and body lowering
// pass:      sema → hir
// concept:   call arguments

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

HirExprId HirBuilder::build_argument(const ast::Expr& argument,
                                     const hir::HirLocal& parameter, Span span) {
  const bool by_ref = parameter.mode == hir::ParamMode::Ref ||
                      parameter.mode == hir::ParamMode::ConstRef ||
                      parameter.mode == hir::ParamMode::Move;
  // Decision 91 rejects hook-bearing and managed union members at declaration; this is a
  // defensive guard for erroneous unions kept alive during error recovery. Even a `move`
  // parameter would need derived operations the union cannot provide.
  if (union_has_lifecycle_members(parameter.type) &&
      parameter.mode != hir::ParamMode::Ref &&
      parameter.mode != hir::ParamMode::ConstRef) {
    error(span, DiagId::SemaUnsupported,
          "a union with hook-bearing members cannot be passed by value; take a "
          "'const ref' or a pointer");
    return make_error(span);
  }
  if (!by_ref) {
    return adapt_value_argument(build_expr(argument, parameter.type), parameter.type,
                                span);
  }
  // A `move` parameter is a reference to the caller's value: the call site writes
  // `move x` (or passes a temporary) and the callee may move out of that storage. The
  // source stays alive and is destroyed by its owner (S06.1.R02.2). A `const ref`
  // parameter accepts a `move x` offer without consuming it: the binding is read-only
  // and the source stays readable and valid.
  const ast::Expr* move_argument =
      (parameter.mode == hir::ParamMode::Move ||
       parameter.mode == hir::ParamMode::ConstRef)
          ? unwrap_move_expr(&argument)
          : nullptr;
  const ast::Expr* bound_ptr = &argument;
  if (move_argument != nullptr) {
    bound_ptr = static_cast<const ast::UnaryExpr*>(move_argument)->operand;
  }
  const ast::Expr& bound = *bound_ptr;
  std::optional<hir::HirPlace> place;
  if (place_capable_expr(bound)) {
    place = resolve_place(bound);
  } else if (bound.kind == ast::NodeKind::Call) {
    // A ref-returning call is a place; bind the parameter to the returned storage.
    bool handled = false;
    place = resolve_ref_assignment_place(bound, span, &handled,
                                         parameter.mode != hir::ParamMode::ConstRef);
    if (!handled) place.reset();
  }
  if (!place) {
    if (move_argument != nullptr && parameter.mode == hir::ParamMode::ConstRef) {
      error(span, DiagId::SemaUnsupported, "'move' needs a variable name");
      return make_error(span);
    }
    if (parameter.mode == hir::ParamMode::Move && move_argument == nullptr) {
      // A temporary argument is materialized once; the callee binds to that storage and
      // may move out of it, which the temporary's own destruction then observes.
      const TypeId element = types_.info(parameter.type).element;
      HirExprId value = build_expr(argument, element);
      if (!value.valid()) return make_error(span);
      const TypeId type = unit_.expr(value).type;
      const LocalId temp = add_local(interner_.intern("$tmp_move_arg"), type, false,
                                     false, span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
      const hir::HirPlace temp_place{temp, {}};
      return unit_.add_expr(parameter.type, span, hir::HirAddressOf{temp_place});
    }
    if (parameter.mode == hir::ParamMode::ConstRef) {
      // A prvalue argument is materialized once into a hidden temporary place whose
      // lifetime ends with the full expression (S06.1.R02).
      const TypeId referent =
          types_.is_pointer(parameter.type) ? types_.info(parameter.type).element
                                            : parameter.type;
      HirExprId value = build_expr(argument, referent);
      if (!value.valid()) return make_error(span);
      const TypeId value_type = unit_.expr(value).type;
      if (types_.is_error(value_type)) return make_error(span);
      const LocalId temp = add_local(interner_.intern("$tmp_ref_arg"), value_type,
                                     false, false, span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
      const hir::HirPlace temp_place{temp, {}};
      return unit_.add_expr(parameter.type, span, hir::HirAddressOf{temp_place});
    }
    if (parameter.mode == hir::ParamMode::Move) {
      error(span, DiagId::SemaUnsupported,
            "a 'move' parameter requires a temporary or an explicit 'move' argument");
    } else {
      error(span, DiagId::SemaTypeMismatch,
            "a ref argument must be an addressable lvalue; bind the value to a named local first");
    }
    return make_error(span);
  }
  if (parameter.mode == hir::ParamMode::Move && move_argument == nullptr) {
    error(span, DiagId::SemaUnsupported,
          "a 'move' parameter requires a temporary or an explicit 'move' argument");
    return make_error(span);
  }
  check_moved_place(*place, span);
  if (parameter.mode == hir::ParamMode::Ref ||
      parameter.mode == hir::ParamMode::Move) {
    check_const_object_write(*place, span);
  }
  if (parameter.mode == hir::ParamMode::ConstRef && move_argument != nullptr) {
    // `move x` is a move request: reject an offer from a const or non-movable place even
    // though this parameter does not consume it (S06.1.R02, S07.4.R02).
    const TypeId offer_type = place_type(*place);
    if (!types_.is_error(offer_type)) {
      if (types_.is_const(offer_type) || place_is_const(*place)) {
        error(span, DiagId::SemaConstAssignment, "cannot move a const value");
      } else if (types_.kind(offer_type) == TypeKind::Struct ||
                 types_.kind(offer_type) == TypeKind::Variant ||
                 types_.kind(offer_type) == TypeKind::Union ||
                 types_.kind(offer_type) == TypeKind::Array) {
        std::unordered_set<std::uint32_t> seen;
        if (!type_movable(offer_type, seen)) {
          error(span, DiagId::SemaUnsupported,
                "cannot move a value of a nomove type");
        }
      }
    }
  }
  // A ref/const-ref/move argument hands the callee the address of the place. A mutable
  // shared-class field, or the constructor's `this`, thereby escapes the lock discipline
  // (S08.3.R05: shareable requires no ref escape and no constructor publication).
  note_shared_ref_escape(*place, span);
  if (current_ != nullptr && current_->is_constructor && current_this_.valid() &&
      place->local == current_this_) {
    note_shared_this_escape(span);
  }
  if (parameter.mode != hir::ParamMode::ConstRef) {
    check_para_place_use(*place, span,
                         parameter.mode == hir::ParamMode::Move ? "move from" : "borrow");
  }
  {
    bool through_active_ref = false;
    for (const LocalBorrow& borrow : active_local_borrows_) {
      if (borrow.is_guard || borrow.disabled) continue;
      if (borrow.ref_local == place->local) {
        through_active_ref = true;
        break;
      }
    }
    if (!through_active_ref) {
      if (parameter.mode == hir::ParamMode::Ref ||
          parameter.mode == hir::ParamMode::ConstRef) {
        check_local_borrow_borrow(effective_ref_root(place->local),
                                  parameter.mode == hir::ParamMode::ConstRef, span);
      } else if (parameter.mode == hir::ParamMode::Move) {
        check_local_borrow_move(*place, span);
      }
    }
  }
  if ((parameter.mode == hir::ParamMode::Ref ||
       parameter.mode == hir::ParamMode::Move) &&
      place->projections.empty()) {
    // The callee may write through a mutable ref parameter.
    initialized_locals_.insert(place->local.value());
  }
  const bool readonly_place =
      types_.is_const(place_type(*place)) || place_is_const(*place);
  if (parameter.mode != hir::ParamMode::ConstRef && readonly_place) {
    error(span, DiagId::SemaConstAssignment,
          "a mutable ref argument cannot bind a const value");
  }
  // A `ref` parameter is a pointer to a borrowed place: the callee may read or write it
  // without an `unsafe` block, so the referent must be naturally aligned. Packed fields and
  // other unaligned subobjects require an explicit `unsafe` binding.
  require_aligned_place(*place, place_type(*place), span, "ref argument");
  if (parameter.mode == hir::ParamMode::Move) {
    // `move x` marks the source moved; the callee moves out only if the call happens, so
    // the strict may-moved rule covers a skipped call (for example an earlier argument
    // throwing). A dynamic index is not tracked and requires `unsafe`, as in `move x`.
    const bool dynamic_place = place_has_dynamic_projection(*place);
    if (dynamic_place && unsafe_depth_ == 0) {
      error(span, DiagId::SemaUnsafeRequired,
            "moving through a dynamic index requires an 'unsafe' block");
    }
    check_local_borrow_move(*place, span);
    if (!dynamic_place) mark_place_moved(place_key(*place));
  }
  const TypeId referent =
      types_.is_pointer(parameter.type) ? types_.info(parameter.type).element
                                        : parameter.type;
  const TypeId actual_type = place_type(*place);
  if (inference_active() &&
      (types_.contains_infer(actual_type) || types_.contains_infer(referent))) {
    if (!unify_inference(referent, actual_type, inference_evidence_origin_, span)) {
      error(span, DiagId::SemaTypeMismatch,
            "an argument of type '" + type_name(actual_type) +
                "' cannot bind a parameter of type '" + type_name(referent) + "'");
      return make_error(span);
    }
    const TypeId resolved = substitute_inference_type(referent);
    if (!types_.contains_infer(resolved) &&
        types_.unqualified(actual_type) != types_.unqualified(resolved)) {
      error(span, DiagId::SemaTypeMismatch,
            "an argument of type '" + type_name(actual_type) +
                "' cannot bind a parameter of type '" + type_name(resolved) + "'");
      return make_error(span);
    }
    return unit_.add_expr(parameter.type, span, hir::HirAddressOf{*place});
  }
  if (types_.unqualified(actual_type) != types_.unqualified(referent)) {
    if (parameter.mode == hir::ParamMode::ConstRef &&
        can_implicitly_convert(types_.unqualified(actual_type),
                               types_.unqualified(referent))) {
      // An implicit conversion of an lvalue produces a full-expression temporary; the
      // const ref binds to that temporary instead of the mismatched source place.
      HirExprId value = unit_.add_expr(actual_type, span, hir::HirPlaceRead{*place});
      if (convert_to(value, referent, true)) {
        const TypeId converted_type = unit_.expr(value).type;
        const LocalId temp = add_local(interner_.intern("$tmp_ref_arg"),
                                       converted_type, false, false, span, false);
        pending_stmts_.push_back(
            unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
        return unit_.add_expr(parameter.type, span,
                              hir::HirAddressOf{hir::HirPlace{temp, {}}});
      }
    }
    error(span, DiagId::SemaTypeMismatch,
          "an argument of type '" + type_name(actual_type) +
              "' cannot bind a parameter of type '" + type_name(referent) + "'");
    return make_error(span);
  }
  return unit_.add_expr(parameter.type, span, hir::HirAddressOf{*place});
}

HirExprId HirBuilder::adapt_value_argument(HirExprId value, TypeId parameter_type,
                                           Span span) {
  if (!value.valid()) return value;
  if (spawn_callable_check_active() &&
      types_.is_delegate(types_.unqualified(parameter_type))) {
    const bool direct_lambda =
        std::holds_alternative<hir::HirMakeCapturingDelegate>(unit_.expr(value).data);
    if (!direct_lambda && !delegate_expr_sendable(value)) {
      error(span, DiagId::ThreadCaptureNotSendable,
            "task callable argument must be a sendable delegate");
    }
  }
  if ((types_.is_struct(parameter_type) || types_.is_variant(parameter_type) ||
       types_.kind(parameter_type) == TypeKind::Array) &&
      is_place_value(value) && !move_exprs_.contains(value.value())) {
    std::unordered_set<std::uint32_t> copy_seen;
    if (!type_copyable(parameter_type, copy_seen)) {
      error(span, DiagId::SemaUnsupported,
            "cannot copy a value of a move-only type as an argument");
    } else {
      check_large_array_copy(parameter_type, span);
    }
  }
  // A derived-lifecycle aggregate has no hook to hold the move; mark the transfer so
  // MIR hands the storage to the callee and zeroes the source. A manual-lifecycle
  // struct moves through its move constructor (materialized by materialize_copy).
  const TypeId parameter_base = types_.unqualified(parameter_type);
  const bool manual_struct =
      types_.is_struct(parameter_base) && dtor_ids_.contains(parameter_base.value());
  if (!manual_struct && move_exprs_.contains(value.value()) &&
      (types_.is_struct(parameter_type) || types_.is_variant(parameter_type) ||
       types_.is_union(parameter_type) ||
       types_.kind(parameter_type) == TypeKind::Array)) {
    if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
      const hir::HirPlace moved_place = read->place;
      unit_.expr(value).data = hir::HirMove{moved_place};
    }
  }
  // A by-value managed struct without a user destructor is owned by the callee: the
  // call site retains an lvalue or transfers a temporary, and the callee releases it
  // on every exit (S06.1.R02). Materialize a moved argument into a caller temporary so
  // the transfer operates on a local slot; the `move` zeroes the source.
  if (types_.is_struct(parameter_type) &&
      std::holds_alternative<hir::HirMove>(unit_.expr(value).data)) {
    std::unordered_set<std::uint32_t> dtor_seen;
    if (!type_has_user_destructor(parameter_type, dtor_seen) &&
        types_.needs_lifecycle(parameter_type)) {
      const TypeId type = unit_.expr(value).type;
      const LocalId temp = add_local(interner_.intern("$move_arg"), type, false,
                                     false, span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
      return unit_.add_expr(type, span,
                            hir::HirPlaceRead{hir::HirPlace{temp, {}}});
    }
  }
  if (std::holds_alternative<hir::HirMove>(unit_.expr(value).data) &&
      (types_.is_class(unit_.expr(value).type) ||
       types_.is_interface_value(unit_.expr(value).type) ||
       types_.is_delegate(unit_.expr(value).type) ||
       types_.is_dynamic_array(unit_.expr(value).type) ||
       types_.is_weak(unit_.expr(value).type))) {
    const TypeId type = unit_.expr(value).type;
    const LocalId temp = add_local(interner_.intern("$move_arg"), type, false,
                                   false, span, false);
    pending_stmts_.push_back(
        unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
    return unit_.add_expr(type, span, hir::HirPlaceRead{hir::HirPlace{temp, {}}});
  }
  return value;
}

std::vector<HirExprId> HirBuilder::build_callable_call_arguments(
    const TypeInfo& signature, const std::vector<ast::Expr*>& call_args, Span span) {
  std::vector<HirExprId> args;
  args.reserve(call_args.size());
  for (std::size_t i = 0; i < call_args.size(); ++i) {
    const TypeId referent = i < signature.fields.size()
                                ? signature.fields[i].type
                                : types_.error_type();
    const CallableParamMode mode =
        i < signature.param_modes.size() ? signature.param_modes[i]
                                         : CallableParamMode::Value;
    const hir::ParamMode parameter_mode =
        mode == CallableParamMode::Ref
            ? hir::ParamMode::Ref
            : mode == CallableParamMode::ConstRef ? hir::ParamMode::ConstRef
                                                  : hir::ParamMode::Value;
    const bool by_ref = parameter_mode != hir::ParamMode::Value;
    const TypeId local_type = by_ref ? types_.pointer_to(referent) : referent;
    const hir::HirLocal parameter{InternedString{}, local_type, true,
                                  parameter_mode == hir::ParamMode::ConstRef, span,
                                  by_ref, parameter_mode};
    args.push_back(materialize_copy(
        build_argument(*call_args[i], parameter, span), span));
  }
  return args;
}

std::optional<std::uint32_t> HirBuilder::place_alignment(
    const hir::HirPlace& place) const {
  if (current_ == nullptr || !place.local.valid() ||
      place.local.value() >= current_->locals.size()) {
    return std::nullopt;
  }
  TypeId type = current_->locals[place.local.value()].type;
  if (!types_.valid(type)) return std::nullopt;
  std::uint64_t alignment = types_.info(type).align;
  for (const hir::HirProjection& projection : place.projections) {
    switch (projection.kind) {
      case hir::HirProjection::Kind::Field: {
        const TypeKind kind = types_.kind(type);
        if (kind != TypeKind::Struct && kind != TypeKind::Union) return std::nullopt;
        if (projection.field >= types_.info(type).fields.size()) return std::nullopt;
        const StructField& field = types_.info(type).fields[projection.field];
        alignment = std::gcd(alignment, static_cast<std::uint64_t>(field.offset));
        type = field.type;
        break;
      }
      case hir::HirProjection::Kind::Index: {
        if (types_.kind(type) != TypeKind::Array && !types_.is_elements(type)) {
          return std::nullopt;
        }
        const TypeId element = types_.info(type).element;
        alignment = std::gcd(alignment, static_cast<std::uint64_t>(
                                            types_.info(element).align));
        type = element;
        break;
      }
      case hir::HirProjection::Kind::VariantTag:
        type = types_.int_type();
        break;
      case hir::HirProjection::Kind::VariantPayload: {
        if (types_.kind(type) != TypeKind::Variant) return std::nullopt;
        const TypeInfo& info = types_.info(type);
        if (projection.field >= info.alternatives.size() ||
            projection.payload_index >=
                info.alternatives[projection.field].payload.size()) {
          return std::nullopt;
        }
        alignment =
            std::gcd(alignment, static_cast<std::uint64_t>(info.payload_offset));
        type = info.alternatives[projection.field].payload[projection.payload_index];
        break;
      }
      case hir::HirProjection::Kind::Deref:
      case hir::HirProjection::Kind::PtrIndex:
        return std::nullopt;
    }
  }
  return static_cast<std::uint32_t>(alignment);
}

void HirBuilder::require_aligned_place(const hir::HirPlace& place, TypeId referent,
                                       Span span, const char* what) {
  if (unsafe_depth_ > 0) return;
  const TypeId type = types_.unqualified(referent);
  if (!types_.valid(type)) return;
  const std::optional<std::uint32_t> alignment = place_alignment(place);
  if (!alignment.has_value() || *alignment >= types_.info(type).align) return;
  error(span, DiagId::PackedRef,
        std::string("a ") + what +
            " is not aligned for its type; bind it inside an 'unsafe' block");
}

void HirBuilder::check_ref_return_type(const hir::HirFunction& function, Span span) {
  if (function.returns_ref && types_.is_void(function.return_type)) {
    error(span, DiagId::SemaTypeMismatch, "a ref return type cannot be 'void'");
  }
}

hir::HirFunction& HirBuilder::apply_returns_ref(hir::HirFunction& function) {  if (function.returns_ref && !types_.is_void(function.return_type) &&
      !types_.is_error(function.return_type)) {
    function.return_type = types_.pointer_to(function.return_type);
  }
  return function;
}

HirExprId HirBuilder::read_ref_result(HirExprId call, Span span) {
  const TypeId type = unit_.expr(call).type;
  if (!types_.is_pointer(type)) return call;
  return unit_.add_expr(types_.info(type).element, span, hir::HirDeref{call});
}

HirExprId HirBuilder::ref_argument_for(HirExprId value,
                                       const hir::HirLocal& parameter, Span span) {
  if (!parameter.is_ref) {
    // The operator matcher accepts by-value parameters when the operand is implicitly
    // convertible; materialize that conversion before codegen sees the call.
    convert_to(value, parameter.type);
    return materialize_copy(value, span);
  }
  const TypeId pointer_type =
      types_.is_pointer(parameter.type) ? parameter.type
                                        : types_.pointer_to(parameter.type);
  HirExprId source_value = value;
  if (const auto resolved = value_reference_place(value, span, &source_value);
      resolved.has_value()) {
    require_aligned_place(*resolved, types_.info(pointer_type).element, span,
                          "ref argument");
    return unit_.add_expr(pointer_type, span,
                          hir::HirAddressOfRead{source_value, *resolved});
  }
  const LocalId temp = add_local(interner_.intern("$refarg"), unit_.expr(value).type,
                                 false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
  const hir::HirPlace place{temp, {}};
  const HirExprId read =
      unit_.add_expr(unit_.expr(value).type, span, hir::HirPlaceRead{place});
  return unit_.add_expr(pointer_type, span, hir::HirAddressOfRead{read, place});
}

std::optional<hir::HirPlace> HirBuilder::prepare_move_receiver(
    const ast::Expr& receiver_expr, TypeId receiver_type, Span span, bool via_pointer,
    const std::optional<hir::HirPlace>& receiver_place) {
  if (via_pointer) {
    error(span, DiagId::SemaUnsupported,
          "a move method cannot be called through '->'");
    return std::nullopt;
  }
  const TypeId base = types_.unqualified(receiver_type);
  if (types_.is_error(base) || types_.is_void(base)) return std::nullopt;
  const bool explicit_move = unwrap_move_expr(&receiver_expr) != nullptr;
  const bool temporary_receiver = !place_capable_expr(receiver_expr);
  std::unordered_set<std::uint32_t> seen;
  const bool copyable = type_copyable(base, seen);
  if (!explicit_move && !temporary_receiver && !copyable) {
    error(span, DiagId::SemaUnsupported,
          "a move method receiver is move-only; write '(move value).method(...)'");
    return std::nullopt;
  }
  // An explicit move or a temporary already produced an owned place; use it directly.
  if ((explicit_move || temporary_receiver) && receiver_place.has_value()) {
    return *receiver_place;
  }
  HirExprId value;
  if (receiver_place.has_value()) {
    const TypeId place_type_value = place_type(*receiver_place);
    value = unit_.add_expr(place_type_value, span,
                           hir::HirPlaceRead{*receiver_place});
    if (place_type_value != base) {
      value = unit_.add_expr(base, span, hir::HirConvert{value});
    }
  } else {
    value = build_expr(receiver_expr, base);
  }
  if (!value.valid() || types_.is_error(unit_.expr(value).type)) {
    return std::nullopt;
  }
  const LocalId temp = add_local(
      interner_.intern("$move_receiver" + std::to_string(match_counter_++)), base,
      false, false, span, false);
  if (is_place_value(value)) {
    // A copyable lvalue receiver is copied into the receiver temporary (the source stays
    // owned by the caller); copying the bytes would drop the retain and unbalance the
    // reference count of managed payloads.
    if (const auto hook = hook_for(base, false, false)) {
      const hir::HirPlace destination{temp, {}};
      const HirExprId slot = unit_.add_expr(types_.pointer_to(base), span,
                                            hir::HirAddressOf{destination});
      const HirExprId argument = ref_argument(value, *hook, span);
      const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                            hir::HirCall{*hook, {slot, argument}});
      note_call_arguments(*hook, 0, {slot, argument}, span);
      pending_stmts_.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{temp, zero_expr(base, span)}));
      pending_stmts_.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      return hir::HirPlace{temp, {}};
    }
  }
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
  return hir::HirPlace{temp, {}};
}

HirExprId HirBuilder::ref_argument(HirExprId value, FuncId callee, Span span) {
  const hir::HirFunction& function = unit_.function(callee);
  if (function.params.size() < 2) return value;
  const hir::HirLocal& parameter = function.locals[function.params[1].value()];
  if (!parameter.is_ref) {
    // Member operator operands follow the same implicit-conversion rule as static ones.
    convert_to(value, parameter.type);
    return value;
  }
  const TypeId pointer_type =
      types_.is_pointer(parameter.type) ? parameter.type
                                        : types_.pointer_to(parameter.type);
  HirExprId source_value = value;
  if (const auto resolved = value_reference_place(value, span, &source_value);
      resolved.has_value()) {
    require_aligned_place(*resolved, types_.info(pointer_type).element, span,
                          "ref argument");
    return unit_.add_expr(pointer_type, span,
                          hir::HirAddressOfRead{source_value, *resolved});
  }
  const LocalId temp = add_local(interner_.intern("$refarg"), unit_.expr(value).type,
                                 false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
  const hir::HirPlace place{temp, {}};
  const HirExprId read =
      unit_.add_expr(unit_.expr(value).type, span, hir::HirPlaceRead{place});
  return unit_.add_expr(pointer_type, span, hir::HirAddressOfRead{read, place});
}

HirExprId HirBuilder::build_generic_ref_argument(
    const ast::Expr& argument, const ast::Param& parameter,
    std::optional<InternedString> type_parameter, Span span) {
  TypeId referent = types_.error_type();
  const ast::Expr* value_expr = &argument;
  if (parameter.mode == ast::ParamMode::Move ||
      parameter.mode == ast::ParamMode::ConstRef) {
    if (const ast::Expr* move = unwrap_move_expr(&argument)) {
      value_expr = static_cast<const ast::UnaryExpr*>(move)->operand;
    }
  }
  if (type_parameter.has_value()) {
    const auto bound = type_bindings_.find(*type_parameter);
    const bool concrete_bound =
        bound != type_bindings_.end() && types_.valid(bound->second) &&
        !types_.contains_infer(bound->second);
    if (concrete_bound) {
      referent = bound->second;
    } else if (const auto inferred = infer_expr_type(*value_expr);
               inferred.has_value() && types_.valid(*inferred) &&
               !types_.is_error(*inferred) && !types_.is_void(*inferred) &&
               !types_.is_null(*inferred)) {
      // A prvalue (or move offer) carries its own type; bind the type parameter from it
      // so the argument can be materialized as a temporary of the concrete referent.
      referent = types_.unqualified(*inferred);
      type_bindings_[*type_parameter] = referent;
    } else if (bound != type_bindings_.end()) {
      referent = bound->second;
    } else if (place_capable_expr(*value_expr)) {
      if (std::optional<hir::HirPlace> place = resolve_place(*value_expr)) {
        referent = place_type(*place);
        if (!types_.is_error(referent)) type_bindings_[*type_parameter] = referent;
      }
    }
  } else if (parameter.type != nullptr) {
    referent = lower_type(*parameter.type);
  }
  if (types_.is_error(referent)) {
    error(span, DiagId::SemaTypeMismatch,
          "cannot determine the referent type of a ref argument");
    return make_error(span);
  }
  const hir::HirLocal synthetic{InternedString{}, types_.pointer_to(referent), true,
                                param_is_const(parameter.mode), span, true,
                                param_mode(parameter.mode)};
  return build_argument(argument, synthetic, span);
}

std::optional<hir::HirPlace> HirBuilder::resolve_ref_assignment_place(
    const ast::Expr& target, Span span, bool* handled, bool for_write) {
  *handled = false;
  if (target.kind == ast::NodeKind::Paren) {
    return resolve_ref_assignment_place(
        *static_cast<const ast::ParenExpr&>(target).inner, span, handled, for_write);
  }

  if (target.kind == ast::NodeKind::Field) {
    const auto& field_expr = static_cast<const ast::FieldExpr&>(target);
    if (field_expr.arrow) return std::nullopt;
    bool base_handled = false;
    std::optional<hir::HirPlace> base =
        resolve_ref_assignment_place(*field_expr.base, span, &base_handled, for_write);
    if (!base_handled) return std::nullopt;
    *handled = true;
    if (!base.has_value()) return std::nullopt;
    const TypeId base_type = place_type(*base);
    if (!types_.is_struct(base_type) && !types_.is_union(base_type)) {
      error(span, DiagId::SemaTypeMismatch,
            "field assignment through a ref return requires a struct base");
      return std::nullopt;
    }
    const TypeInfo& info = types_.info(base_type);
    for (std::size_t i = 0; i < info.fields.size(); ++i) {
      if (info.fields[i].name != interner_.view(field_expr.field)) continue;
      base->projections.push_back(hir::HirProjection{
          hir::HirProjection::Kind::Field, HirExprId{}, static_cast<std::uint32_t>(i)});
      return base;
    }
    if (const auto promoted =
            find_promoted_field(base_type, interner_.view(field_expr.field));
        promoted.has_value()) {
      append_promoted_field(*base, base_type, *promoted, span);
      return base;
    }
    if (const auto promote =
            find_promote_member(base_type, interner_.view(field_expr.field));
        promote.has_value() && promote->is_field) {
      if (!promoted_member_visible(*promote)) {
        error(span, DiagId::SemaUnknownName,
              "promoted field '" + std::string(interner_.view(field_expr.field)) +
                  "' is not visible: the field type '" +
                  std::string(types_.name(promote->source_type)) +
                  "' is not visible from this unit");
        return std::nullopt;
      }
      append_promote_member_place(*base, base_type, *promote, span);
      return base;
    }
    error(span, DiagId::SemaUnknownName,
          "struct '" + std::string(info.name) + "' has no field '" +
              std::string(interner_.view(field_expr.field)) + "'");
    return std::nullopt;
  }
  if (target.kind == ast::NodeKind::Call) {
    const auto& call = static_cast<const ast::CallExpr&>(target);
    if (call.callee->kind == ast::NodeKind::Field) {
      const auto& member = static_cast<const ast::FieldExpr&>(*call.callee);
      const auto base_guess = infer_expr_type(*member.base);
      if (base_guess.has_value() && types_.is_interface_value(*base_guess)) {
        const TypeId base = types_.unqualified(*base_guess);
        const TypeId interface_type =
            types_.is_dynamic_interface(base) ? types_.info(base).element : base;
        const std::vector<InterfaceSig>* signatures =
            dispatchable_signatures(interface_type);
        const InterfaceSig* matched = nullptr;
        if (signatures != nullptr) {
          for (const InterfaceSig& candidate : *signatures) {
            if (candidate.name != member.field) continue;
            if (candidate.params.size() != call.args.size()) continue;
            matched = &candidate;
            break;
          }
        }
        if (matched == nullptr || !matched->returns_ref) return std::nullopt;
        *handled = true;
        if (for_write &&
            (matched->returns_const_ref || current_method_is_const_)) {
          error(span, DiagId::SemaConstAssignment,
                "cannot assign through a const ref return");
          return std::nullopt;
        }
        const HirExprId pointer = build_expr(target, TypeId{}, true);
        const TypeId pointer_type = unit_.expr(pointer).type;
        if (!types_.is_pointer(pointer_type)) {
          error(span, DiagId::SemaTypeMismatch,
                "a ref-returning call did not produce a reference");
          return std::nullopt;
        }
        const LocalId temp = add_local(interner_.intern("$ref"), pointer_type, false,
                                       false, span, false);
        if (const auto call_root = ref_call_root(target, &unit_.expr(pointer), span);
            call_root.has_value()) {
          local_ref_roots_[temp.value()] = effective_ref_root(*call_root);
        }
        pending_stmts_.push_back(
            unit_.add_stmt(span, hir::HirLocalDecl{temp, pointer}));
        return hir::HirPlace{temp, {hir::HirProjection{
                                       hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
      }
    }
    const auto callee = direct_callee(call);
    if (!callee.has_value() || !unit_.function(*callee).returns_ref) return std::nullopt;
    *handled = true;
    if (for_write &&
        (unit_.function(*callee).returns_const_ref || current_method_is_const_)) {
      error(span, DiagId::SemaConstAssignment,
            "cannot assign through a const ref return");
      return std::nullopt;
    }
    const HirExprId pointer = build_expr(target, TypeId{}, true);
    const TypeId pointer_type = unit_.expr(pointer).type;
    if (!types_.is_pointer(pointer_type)) {
      error(span, DiagId::SemaTypeMismatch,
            "a ref-returning call did not produce a reference");
      return std::nullopt;
    }
    const LocalId temp = add_local(interner_.intern("$ref"), pointer_type, false, false,
                                   span, false);
    if (const auto call_root = ref_call_root(target, &unit_.expr(pointer), span);
        call_root.has_value()) {
      local_ref_roots_[temp.value()] = effective_ref_root(*call_root);
    }
    pending_stmts_.push_back(
        unit_.add_stmt(span, hir::HirLocalDecl{temp, pointer}));
    return hir::HirPlace{temp, {hir::HirProjection{
                                   hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
  }
  if (target.kind == ast::NodeKind::Index) {
    const auto& index_target = static_cast<const ast::IndexExpr&>(target);
    const auto base_guess = infer_expr_type(*index_target.base);
    if (base_guess.has_value() && types_.is_interface_value(*base_guess)) {
      *handled = true;
      std::optional<hir::HirPlace> receiver = materialize_place(*index_target.base);
      if (!receiver.has_value()) return std::nullopt;
      const TypeId interface_type =
          types_.is_dynamic_interface(*base_guess) ? types_.info(*base_guess).element
                                                   : *base_guess;
      const std::size_t index_count = 1 + index_target.extra_indices.size();
      const std::vector<InterfaceSig>* signatures =
          dispatchable_signatures(interface_type);
      const InterfaceSig* signature = nullptr;
      std::optional<std::uint32_t> slot;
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
        error(span, DiagId::SemaTypeMismatch,
              "interface '" + std::string(types_.name(interface_type)) + "' has no " +
                  std::to_string(index_count) + "-index operator[]");
        return std::nullopt;
      }
      if (!signature->returns_ref) {
        error(span, DiagId::SemaTypeMismatch,
              "interface operator[] must return ref to support assignment");
        return std::nullopt;
      }
      if (signature->returns_const_ref) {
        error(span, DiagId::SemaConstAssignment,
              "cannot assign through a const ref interface operator[]");
        return std::nullopt;
      }
      if (unsafe_depth_ == 0) {
        error(span, DiagId::DynamicRefSafe,
              "dynamic ref-returning subscript requires an 'unsafe' block");
        return std::nullopt;
      }
      std::vector<HirExprId> index_values{build_index(*index_target.index, span)};
      for (const ast::Expr* extra : index_target.extra_indices) {
        index_values.push_back(build_index(*extra, span));
      }
      const HirExprId receiver_value =
          unit_.add_expr(*base_guess, span, hir::HirPlaceRead{*receiver});
      const TypeId pointer_type = types_.pointer_to(signature->return_type);
      const HirExprId pointer = unit_.add_expr(
          pointer_type, span,
          hir::HirDynamicCall{receiver_value, interface_type, *slot,
                              std::move(index_values)});
      const LocalId temp = add_local(interner_.intern("$ref"), pointer_type, false,
                                     false, span, false);
      if (receiver.has_value()) {
        local_ref_roots_[temp.value()] = effective_ref_root(receiver->local);
      }
      pending_stmts_.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{temp, pointer}));
      return hir::HirPlace{temp, {hir::HirProjection{
                                     hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
    }
    if (!base_guess.has_value() ||
        (!types_.is_struct(*base_guess) && !types_.is_class(*base_guess)) ||
        !operator_types_.contains(base_guess->value())) {
      return std::nullopt;
    }
    *handled = true;
    std::optional<hir::HirPlace> receiver;
    HirExprId base_value;
    if (place_capable_expr(*index_target.base)) {
      receiver = resolve_place(*index_target.base);
    }
    if (!receiver.has_value()) base_value = build_expr(*index_target.base, TypeId{});
    const TypeId owner =
        types_.unqualified(receiver.has_value() ? place_type(*receiver)
                                                : unit_.expr(base_value).type);
    const std::size_t index_count = 1 + index_target.extra_indices.size();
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
      index_values.push_back(build_index(*index_target.index, span));
      for (const ast::Expr* extra : index_target.extra_indices) {
        index_values.push_back(build_index(*extra, span));
      }
    } else {
      index_values.push_back(build_expr(*index_target.index, (*index_signature)[0]));
      for (std::size_t i = 0; i < index_target.extra_indices.size(); ++i) {
        index_values.push_back(build_expr(
            *index_target.extra_indices[i], (*index_signature)[i + 1]));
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
        types_.is_const(receiver.has_value() ? place_type(*receiver)
                                             : unit_.expr(base_value).type) ||
        (receiver.has_value() && place_is_const(*receiver));
    FuncId selected{};
    if (found.size() == 1) {
      selected = found.front();
    } else if (found.size() > 1) {
      for (FuncId candidate : found) {
        const bool is_const = unit_.function(candidate).is_const_method;
        if (is_const == receiver_const) {
          if (selected.valid()) { selected = FuncId{}; break; }
          selected = candidate;
        }
      }
    }
    if (!selected.valid()) {
      if (found.empty()) {
        error(span, DiagId::SemaTypeMismatch,
              "no matching operator '[]' for assignment");
      } else {
        error(span, DiagId::SemaAmbiguous,
              "call to operator '[]' is ambiguous");
      }
      return std::nullopt;
    }
    const hir::HirFunction& function = unit_.function(selected);
    if (!function.returns_ref) {
      if (is_string_type(owner)) {
        error(span, DiagId::SemaConstAssignment,
              "String is immutable; its bytes cannot be assigned");
      } else {
        error(span, DiagId::SemaTypeMismatch,
              "operator[] must return ref to support assignment");
      }
      return std::nullopt;
    }
    if (for_write && function.returns_const_ref) {
      error(span, DiagId::SemaConstAssignment,
            "cannot assign through a const ref operator[]");
      return std::nullopt;
    }
    const HirExprId pointer = build_operator_call_multi(selected, receiver, base_value,
                                                        index_values, span);
    const TypeId pointer_type = unit_.expr(pointer).type;
    if (!types_.is_pointer(pointer_type)) {
      error(span, DiagId::SemaTypeMismatch,
            "ref-returning operator[] did not produce a reference");
      return std::nullopt;
    }
    const LocalId temp = add_local(interner_.intern("$ref"), pointer_type, false, false,
                                   span, false);
    if (receiver.has_value()) {
      local_ref_roots_[temp.value()] = effective_ref_root(receiver->local);
    }
    pending_stmts_.push_back(
        unit_.add_stmt(span, hir::HirLocalDecl{temp, pointer}));
    return hir::HirPlace{temp, {hir::HirProjection{
                                   hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
  }
  return std::nullopt;
}

std::optional<FuncId> HirBuilder::direct_callee(const ast::CallExpr& call) {
  if (call.callee == nullptr) return std::nullopt;
  if (call.callee->kind == ast::NodeKind::Identifier) {
    const auto& name = static_cast<const ast::IdentifierExpr&>(*call.callee).name;
    if (const auto found = function_symbols_.find(name);
        found != function_symbols_.end()) {
      for (const FunctionSymbol& symbol : found->second) {
        if (symbol.unit == current_unit_) return symbol.id;
      }
      if (!found->second.empty()) return found->second.front().id;
    }
    if (current_this_.valid()) {
      if (const auto method = find_method(current_method_owner_, name);
          method.has_value()) {
        return *method;
      }
    }
    return std::nullopt;
  }
  if (call.callee->kind == ast::NodeKind::Field) {
    const auto& member = static_cast<const ast::FieldExpr&>(*call.callee);
    if (member.arrow) return std::nullopt;
    if (const auto owner = static_call_owner(*member.base); owner.has_value()) {
      if (const auto method = find_static_method(*owner, member.field);
          method.has_value()) {
        return *method;
      }
    }
    const auto receiver = infer_expr_type(*member.base);
    if (!receiver.has_value()) return std::nullopt;
    if (const auto method = find_method(*receiver, member.field);
        method.has_value()) {
      return *method;
    }
    // A ref-returning promoted method is still a direct call on the field's type; the
    // ordinary promoted-call rewrite supplies the adjusted receiver. Promoted names are
    // not members of the wrapper inside its own bodies (03 S03.2.R03.9).
    if (const auto promote =
            find_promote_member(*receiver, interner_.view(member.field));
        !is_this_expr(member.base) && promote.has_value() &&
        !promote->is_field && promoted_member_visible(*promote) &&
        !container_has_member(*receiver, interner_.view(member.field))) {
      if (const auto method = find_method(promote->source_type, member.field);
          method.has_value()) {
        return *method;
      }
    }
  }
  return std::nullopt;
}
}  // namespace muc
