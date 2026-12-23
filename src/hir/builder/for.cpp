// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      for-in lowering over ranges, cursors, and containers
// not:       match lowering
// pass:      sema → hir
// concept:   for-in lowering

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

HirStmtId HirBuilder::borrow_guard(TypeId owner, const hir::HirPlace& source,
                                   bool by_reference, Span span) {
  if (!by_reference) return {};
  // Layout-mutable containers manage their own guards through std.borrow.IBorrowGuarded;
  // fixed-storage sequences (T[N], T[]) require no guard.
  if (is_borrow_managed(owner)) return {};
  if (!types_.is_class(owner)) return {};
  const LocalId guard = add_local(
      interner_.intern("$borrow" + std::to_string(match_counter_++)), owner, false,
      false, span, false);
  // The declaration puts the guard in the loop's block scope so every exit path releases
  // it; the acquire statement itself performs the retain + count increment.
  const HirStmtId declare =
      unit_.add_stmt(span, hir::HirLocalDecl{guard, zero_expr(owner, span)});
  const HirStmtId acquire = unit_.add_stmt(span, hir::HirBorrowAcquire{guard, source});
  return unit_.add_stmt(span, hir::HirStmtGroup{{declare, acquire}});
}

bool HirBuilder::check_for_in_copy(TypeId element, bool by_reference, bool by_move,
                                   Span span) {
  if (by_reference || by_move) return true;
  std::unordered_set<std::uint32_t> seen;
  if (type_copyable(types_.unqualified(element), seen)) return true;
  error(span, DiagId::SemaUnsupported,
        "cannot copy a value of a move-only type in a for-in binding; use 'for ref' "
        "or 'for move'");
  return false;
}

HirStmtId HirBuilder::bind_for_in_copy_value(LocalId value_local, TypeId element,
                                             HirExprId element_value, FuncId copy_hook,
                                             Span span) {
  const HirExprId slot = unit_.add_expr(
      types_.pointer_to(element), span, hir::HirAddressOf{hir::HirPlace{value_local, {}}});
  // `ref_argument` may materialize the source into a temporary through pending_stmts_;
  // those temporaries must run inside the loop body before the call, not be hoisted to
  // the enclosing statement (where the hidden index would still be uninitialized).
  const std::size_t pending_before = pending_stmts_.size();
  const HirExprId argument = ref_argument(element_value, copy_hook, span);
  std::vector<HirStmtId> materialized;
  if (pending_stmts_.size() > pending_before) {
    materialized.assign(pending_stmts_.begin() + static_cast<std::ptrdiff_t>(pending_before),
                        pending_stmts_.end());
    pending_stmts_.resize(pending_before);
  }
  const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                        hir::HirCall{copy_hook, {slot, argument}});
  note_call_arguments(copy_hook, 0, {slot, argument}, span);
  hir::HirStmtGroup group;
  group.stmts.push_back(unit_.add_stmt(
      span, hir::HirLocalDecl{value_local, zero_expr(element, span)}));
  for (const HirStmtId stmt : materialized) group.stmts.push_back(stmt);
  group.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
  return unit_.add_stmt(span, std::move(group));
}

HirStmtId HirBuilder::build_for_in_cursor(const ast::ForInStmt& for_in,
                                          const hir::HirPlace& iterable,
                                          TypeId owner) {
  const Span span = for_in.span;
  if (for_in.step != nullptr) {
    const auto step_value = eval_manifest(*for_in.step);
    const bool unit_step = step_value.has_value() &&
                           step_value->kind == ManifestConstant::Kind::Integer &&
                           step_value->integer == 1;
    if (!unit_step) {
      error(for_in.step->span, DiagId::SemaUnsupported,
            "cursor iteration does not support a 'step'");
      return {};
    }
  }
  if (para_for_ctx_.has_value() && para_for_ctx_->value_form) {
    // A cursor has no precomputable length; lower its value form sequentially and append
    // each produced element to a growing result array.
    para_for_ctx_->append_result = true;
    para_for_ctx_->parallel = false;
  }
  const auto receiver = [&](TypeId type, const hir::HirPlace& place) {
    return types_.is_class(type)
               ? unit_.add_expr(type, span, hir::HirPlaceRead{place})
               : unit_.add_expr(types_.pointer_to(type), span,
                                hir::HirAddressOf{place});
  };
  TypeId cursor_type = owner;
  hir::HirPlace cursor_place = iterable;
  HirStmtId cursor_init{};
  const auto iterator = find_method(owner, interner_.intern("iterator"));
  if (iterator.has_value()) {
    const hir::HirFunction& fn = unit_.function(*iterator);
    std::vector<HirExprId> args{receiver(owner, iterable)};
    note_call_arguments(*iterator, 0, args, span);
    const HirExprId call = unit_.add_expr(
        fn.return_type, span, hir::HirCall{*iterator, std::move(args)});
    cursor_type = fn.return_type;
    const LocalId temp = add_local(
        interner_.intern("$cursor" + std::to_string(match_counter_++)), cursor_type,
        false, false, span, false);
    cursor_init = unit_.add_stmt(span, hir::HirLocalDecl{temp, call});
    cursor_place = hir::HirPlace{temp, {}};
  }
  const auto next = find_method(cursor_type, interner_.intern("next"));
  if (!next.has_value()) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for-in cursor requires Option<T> next() (value cursor) or bool next() with "
          "ref current() (ref cursor)");
    return {};
  }
  if (for_in.index_name.valid()) {
    error(for_in.iterable->span, DiagId::SemaUnsupported,
          "a cursor for-in has no index binding");
  }
  const hir::HirFunction& next_fn = unit_.function(*next);
  const TypeId next_return = types_.unqualified(next_fn.return_type);
  const std::optional<std::uint32_t> some_alt =
      types_.is_variant(next_return) && variant_alt(next_return, "None").has_value()
          ? variant_alt(next_return, "Some")
          : std::nullopt;
  if (some_alt.has_value()) {
    const VariantAlt& some = types_.info(next_return).alternatives[*some_alt];
    if (some.payload.size() != 1) {
      error(for_in.iterable->span, DiagId::SemaTypeMismatch,
            "value cursor next() must return Option<T> with one payload");
      return {};
    }
    const TypeId element = some.payload[0];
    if (types_.is_void(element) || types_.is_error(element)) {
      error(for_in.iterable->span, DiagId::SemaTypeMismatch,
            "cursor next() has no element type");
      return {};
    }
    if (for_in.by_reference) {
      error(for_in.iterable->span, DiagId::SemaTypeMismatch,
            "for ref requires a ref cursor: bool next() with current() returning ref");
      return {};
    }
    if (!check_for_in_copy(element, false, for_in.by_move, for_in.iterable->span)) {
      return {};
    }
    if (for_in.by_move) {
      std::unordered_set<std::uint32_t> movable_seen;
      if (!type_movable(types_.unqualified(element), movable_seen)) {
        error(span, DiagId::SemaUnsupported,
              "for move requires a movable element type");
        return {};
      }
    }
    const bool hookable_element =
        types_.is_struct(element) || types_.kind(element) == TypeKind::Array ||
        types_.is_variant(element);
    const std::optional<FuncId> move_ctor_hook =
        for_in.by_move && hookable_element ? hook_for(element, true, false)
                                           : std::nullopt;
    // A by-value binding of an element with lifecycle hooks copies through the element's
    // copy constructor per iteration (a plain assignment would share managed payloads).
    const std::optional<FuncId> copy_ctor_hook =
        !for_in.by_move && hookable_element ? hook_for(element, false, false)
                                            : std::nullopt;
    const std::optional<LocalId> previous_value = find_local(for_in.value_name);
    const LocalId value_local = add_local(for_in.value_name, element, false, false,
                                          span, false);
    scope_[for_in.value_name] = value_local;

    const LocalId next_temp = add_local(
        interner_.intern("$next" + std::to_string(match_counter_++)), next_return,
        false, false, span, false);
    hir::HirBlock iter_block;
    std::vector<HirExprId> next_args{receiver(cursor_type, cursor_place)};
    note_call_arguments(*next, 0, next_args, span);
    const HirExprId next_call =
        unit_.add_expr(next_fn.return_type, span,
                       hir::HirCall{*next, std::move(next_args)});
    iter_block.stmts.push_back(
        unit_.add_stmt(span, hir::HirLocalDecl{next_temp, next_call}));
    hir::HirPlace tag_place{next_temp,
                            {hir::HirProjection{hir::HirProjection::Kind::VariantTag,
                                                HirExprId{}, 0, 0}}};
    const HirExprId tag_value =
        unit_.add_expr(types_.int_type(), span, hir::HirPlaceRead{tag_place});
    const HirExprId expected_tag =
        unit_.add_expr(types_.int_type(), span, hir::HirIntLiteral{*some_alt});
    const HirExprId is_some =
        unit_.add_expr(types_.bool_type(), span,
                       hir::HirBinary{BinaryOp::Equal, tag_value, expected_tag});
    const HirExprId is_none =
        unit_.add_expr(types_.bool_type(), span,
                       hir::HirUnary{UnaryOp::LogicalNot, is_some});
    const HirStmtId break_stmt = unit_.add_stmt(span, hir::HirBreak{});
    iter_block.stmts.push_back(
        unit_.add_stmt(span, hir::HirIf{is_none, break_stmt, HirStmtId{}}));
    const hir::HirPlace payload_place{
        next_temp,
        {hir::HirProjection{hir::HirProjection::Kind::VariantPayload, HirExprId{},
                            *some_alt, 0}}};
    if (for_in.by_move) {
      const LocalId pointer_local = add_local(
          interner_.intern("$move_cur" + std::to_string(match_counter_++)),
          types_.pointer_to(element), false, false, span, false);
      const HirExprId address = unit_.add_expr(
          types_.pointer_to(element), span, hir::HirAddressOf{payload_place});
      iter_block.stmts.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{pointer_local, address}));
      const hir::HirPlace move_place{
          pointer_local,
          {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
      const bool handle_move = types_.is_class(element) ||
                               types_.is_interface_value(element) ||
                               types_.is_delegate(element) ||
                               types_.is_dynamic_array(element) ||
                               types_.is_weak(element) ||
                               types_.is_variant(element);
      if (move_ctor_hook.has_value()) {
        const HirExprId slot = unit_.add_expr(
            types_.pointer_to(element), span,
            hir::HirAddressOf{hir::HirPlace{value_local, {}}});
        const HirExprId source = unit_.add_expr(
            element, span, hir::HirPlaceRead{move_place});
        const HirExprId argument = ref_argument(source, *move_ctor_hook, span);
        const HirExprId call = unit_.add_expr(
            types_.void_type(), span, hir::HirCall{*move_ctor_hook, {slot, argument}});
        note_call_arguments(*move_ctor_hook, 0, {slot, argument}, span);
        hir::HirStmtGroup group;
        group.stmts.push_back(unit_.add_stmt(
            span, hir::HirLocalDecl{value_local, zero_expr(element, span)}));
        group.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
        iter_block.stmts.push_back(unit_.add_stmt(span, std::move(group)));
      } else if (handle_move) {
        const HirExprId moved =
            unit_.add_expr(element, span, hir::HirMove{move_place});
        iter_block.stmts.push_back(unit_.add_stmt(
            span, hir::HirLocalDecl{value_local, moved}));
      } else {
        const HirExprId source = unit_.add_expr(
            element, span, hir::HirPlaceRead{move_place});
        iter_block.stmts.push_back(unit_.add_stmt(
            span, hir::HirLocalDecl{value_local, source}));
        iter_block.stmts.push_back(unit_.add_stmt(
            span, hir::HirAssign{move_place, zero_expr(element, span)}));
      }
    } else if (copy_ctor_hook.has_value()) {
      const HirExprId element_value =
          unit_.add_expr(element, span, hir::HirPlaceRead{payload_place});
      iter_block.stmts.push_back(bind_for_in_copy_value(value_local, element,
                                                        element_value, *copy_ctor_hook,
                                                        span));
    } else {
      const HirExprId element_value =
          unit_.add_expr(element, span, hir::HirPlaceRead{payload_place});
      iter_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{value_local, {}}, element_value}));
    }
    ++loop_depth_;
    ++control_depth_;
    ++move_barrier_depth_;
    if (para_for_ctx_.has_value()) {
      build_para_for_body(for_in, value_local, LocalId{}, span, iter_block);
    } else if (for_in.body != nullptr) {
      build_block_into(*for_in.body, iter_block);
    }
    --move_barrier_depth_;
    --control_depth_;
    --loop_depth_;
    if (previous_value.has_value()) {
      scope_[for_in.value_name] = *previous_value;
    } else {
      scope_.erase(for_in.value_name);
    }
    const HirStmtId loop_body = unit_.add_stmt(span, std::move(iter_block));
    hir::HirBlock outer;
    if (!for_in.by_move && !copy_ctor_hook.has_value()) {
      outer.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{value_local, zero_expr(element, span)}));
    }
    if (cursor_init.valid()) outer.stmts.push_back(cursor_init);
    const HirStmtId loop = unit_.add_stmt(
        span, hir::HirFor{HirStmtId{}, HirExprId{}, HirStmtId{}, loop_body});
    if (outer.stmts.empty()) return loop;
    outer.stmts.push_back(loop);
    return unit_.add_stmt(span, std::move(outer));
  }
  const auto current = find_method(cursor_type, interner_.intern("current"));
  if (!current.has_value()) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for-in cursor requires Option<T> next() (value cursor) or bool next() with "
          "ref current() (ref cursor)");
    return {};
  }
  const hir::HirFunction& current_fn = unit_.function(*current);
  if (next_fn.return_type != types_.bool_type()) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "cursor next() must return Option<T> or bool");
    return {};
  }
  const TypeId element = current_fn.returns_ref &&
                                 types_.is_pointer(current_fn.return_type)
                             ? types_.info(current_fn.return_type).element
                             : current_fn.return_type;
  if (types_.is_void(element) || types_.is_error(element)) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "cursor current() has no element type");
    return {};
  }
  if ((for_in.by_reference || for_in.by_move) && !for_in.is_const_ref &&
      (current_fn.returns_const_ref || types_.is_const(element))) {
    if (for_in.by_move) {
      error(for_in.iterable->span, DiagId::SemaConstAssignment,
            "for move requires a cursor current() returning a writable ref; a read-only "
            "cursor cannot move elements; iterate a value cursor or the container directly");
    } else {
      // A `const ref` element is a readonly view; a mutable binding needs `for const ref`
      // (05 S05.2.R04.4).
      error(for_in.iterable->span, DiagId::SemaConstAssignment,
            "a mutable for-in binding cannot bind a const element; use 'for const ref'");
    }
  }
  if (!check_for_in_copy(element, for_in.by_reference, for_in.by_move,
                         for_in.iterable->span)) {
    return {};
  }
  if (for_in.by_reference && !current_fn.returns_ref) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for ref requires cursor current() to return ref");
    return {};
  }
  if (for_in.by_move && !current_fn.returns_ref) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for move requires cursor current() to return ref");
    return {};
  }
  // S05.2.R04.11: a struct cursor without a recognized guard protocol has no borrow guard;
  // a borrowed binding is only sound when the user takes responsibility through `unsafe`.
  // Conforming to std.cursors.IRefCursor / IConstRefCursor is the guarded-cursor contract.
  if (for_in.by_reference && types_.is_struct(owner) && unsafe_depth_ == 0 &&
      !is_guarded_cursor(owner)) {
    error(for_in.iterable->span, DiagId::SemaCustomForRefUnsafe,
          "a borrowed for-in binding over a custom cursor requires a borrow guard or "
          "an 'unsafe' block");
    return {};
  }
  const TypeId value_type =
      for_in.by_reference ? types_.pointer_to(element) : element;
  if (for_in.by_move) {
    std::unordered_set<std::uint32_t> movable_seen;
    if (!type_movable(types_.unqualified(element), movable_seen)) {
      error(span, DiagId::SemaUnsupported,
            "for move requires a movable element type");
      return {};
    }
  }
  const bool hookable_element =
      types_.is_struct(element) || types_.kind(element) == TypeKind::Array ||
      types_.is_variant(element);
  const std::optional<FuncId> move_ctor_hook =
      for_in.by_move && hookable_element ? hook_for(element, true, false)
                                         : std::nullopt;
  // A by-value binding of an element with lifecycle hooks copies through the element's
  // copy constructor per iteration (a plain assignment would share managed payloads).
  const std::optional<FuncId> copy_ctor_hook =
      !for_in.by_move && !for_in.by_reference && hookable_element
          ? hook_for(element, false, false)
          : std::nullopt;
  const std::optional<LocalId> previous_value = find_local(for_in.value_name);
  const LocalId value_local = add_local(for_in.value_name, value_type, false,
                                        for_in.is_const_ref, span,
                                        for_in.by_reference);
  scope_[for_in.value_name] = value_local;

  hir::HirBlock body_block;
  std::vector<HirExprId> current_args{receiver(cursor_type, cursor_place)};
  note_call_arguments(*current, 0, current_args, span);
  HirExprId element_value = unit_.add_expr(
      current_fn.return_type, span,
      hir::HirCall{*current, std::move(current_args)});
  if (for_in.by_move) {
    const bool handle_move = types_.is_class(element) ||
                             types_.is_interface_value(element) ||
                             types_.is_delegate(element) ||
                             types_.is_dynamic_array(element) ||
                             types_.is_weak(element) ||
                             types_.is_variant(element);
    const LocalId pointer_local = add_local(
        interner_.intern("$move_cur" + std::to_string(match_counter_++)),
        current_fn.return_type, false, false, span, false);
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{pointer_local, element_value}));
    const hir::HirPlace move_place{
        pointer_local,
        {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
    if (move_ctor_hook.has_value()) {
      const HirExprId slot = unit_.add_expr(
          types_.pointer_to(element), span,
          hir::HirAddressOf{hir::HirPlace{value_local, {}}});
      const HirExprId source = unit_.add_expr(
          element, span, hir::HirPlaceRead{move_place});
      const HirExprId argument = ref_argument(source, *move_ctor_hook, span);
      const HirExprId call = unit_.add_expr(
          types_.void_type(), span, hir::HirCall{*move_ctor_hook, {slot, argument}});
      note_call_arguments(*move_ctor_hook, 0, {slot, argument}, span);
      hir::HirStmtGroup group;
      group.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{value_local, zero_expr(element, span)}));
      group.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      body_block.stmts.push_back(unit_.add_stmt(span, std::move(group)));
    } else if (handle_move) {
      const HirExprId moved =
          unit_.add_expr(element, span, hir::HirMove{move_place});
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{value_local, moved}));
    } else {
      const HirExprId source = unit_.add_expr(
          element, span, hir::HirPlaceRead{move_place});
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{value_local, source}));
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{move_place, zero_expr(element, span)}));
    }
  } else {
    if (!for_in.by_reference) {
      element_value = read_ref_result(element_value, span);
    }
    if (copy_ctor_hook.has_value()) {
      body_block.stmts.push_back(bind_for_in_copy_value(
          value_local, element, element_value, *copy_ctor_hook, span));
    } else {
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{value_local, {}}, element_value}));
    }
  }
  ++loop_depth_;
  ++control_depth_;
  ++move_barrier_depth_;
  if (para_for_ctx_.has_value()) {
    build_para_for_body(for_in, value_local, LocalId{}, span, body_block);
  } else if (for_in.body != nullptr) {
    build_block_into(*for_in.body, body_block);
  }
  --move_barrier_depth_;
  --control_depth_;
  --loop_depth_;
  const HirStmtId body = unit_.add_stmt(span, std::move(body_block));
  if (previous_value.has_value()) {
    scope_[for_in.value_name] = *previous_value;
  } else {
    scope_.erase(for_in.value_name);
  }

  std::vector<HirExprId> next_args{receiver(cursor_type, cursor_place)};
  note_call_arguments(*next, 0, next_args, span);
  const HirExprId condition = unit_.add_expr(
      types_.bool_type(), span, hir::HirCall{*next, std::move(next_args)});
  hir::HirBlock outer;
  if (const HirStmtId guard = borrow_guard(owner, iterable, for_in.by_reference, span);
      guard.valid()) {
    outer.stmts.push_back(guard);
  }
  if (!for_in.by_move && !copy_ctor_hook.has_value()) {
    outer.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{value_local, zero_expr(value_type, span)}));
  }
  if (cursor_init.valid()) outer.stmts.push_back(cursor_init);
  if (outer.stmts.empty()) {
    return unit_.add_stmt(span,
                          hir::HirFor{HirStmtId{}, condition, HirStmtId{}, body});
  }
  outer.stmts.push_back(unit_.add_stmt(
      span, hir::HirFor{HirStmtId{}, condition, HirStmtId{}, body}));
  return unit_.add_stmt(span, std::move(outer));
}

HirStmtId HirBuilder::build_for_in_container(const ast::ForInStmt& for_in,
                                             const hir::HirPlace& iterable,
                                             TypeId owner) {
  const TypeId isize = types_.isize_type();
  const Span span = for_in.span;
  const auto integer = [&](std::uint64_t value, TypeId type) {
    return unit_.add_expr(type, span, hir::HirIntLiteral{value});
  };
  const auto read = [&](LocalId local, TypeId type) {
    return unit_.add_expr(type, span, hir::HirPlaceRead{hir::HirPlace{local, {}}});
  };
  const auto length_method = find_method(owner, interner_.intern("length"));
  if (!length_method.has_value()) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for-in container requires a length() method");
    return {};
  }
  const std::vector<FuncId> index_ops =
      matching_operators(owner, interner_.intern("[]"), isize, true);
  // S02.2.R05 dual-view subscript: a const receiver only sees const overloads; a mutable
  // receiver prefers the mutable view and falls back to the const one (same selection as
  // `c[i]`). `for ref`/`for move` validate that the selected view yields a mutable ref.
  const bool receiver_const = types_.is_const(owner) || place_is_const(iterable);
  std::vector<FuncId> mutable_ops;
  std::vector<FuncId> const_ops;
  for (FuncId id : index_ops) {
    if (unit_.function(id).is_const_method) {
      const_ops.push_back(id);
    } else {
      mutable_ops.push_back(id);
    }
  }
  std::vector<FuncId> selected_ops;
  if (receiver_const) {
    selected_ops = const_ops;
    if (selected_ops.empty() && !mutable_ops.empty()) {
      error(for_in.iterable->span, DiagId::SemaConstMethod,
            "const view cannot call a non-const operator[]");
      return {};
    }
  } else {
    selected_ops = mutable_ops.empty() ? const_ops : mutable_ops;
  }
  if (selected_ops.size() != 1) {
    if (selected_ops.empty()) {
      error(for_in.iterable->span, DiagId::SemaTypeMismatch,
            "for-in container requires operator[](isize)");
    } else {
      error(for_in.iterable->span, DiagId::SemaAmbiguous,
            "container operator[](isize) is ambiguous");
    }
    return {};
  }
  const FuncId index_op = selected_ops.front();
  const hir::HirFunction& index_fn = unit_.function(index_op);
  if (for_in.by_reference && !for_in.is_const_ref && !index_fn.returns_ref) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for ref requires a container operator[](isize) that returns ref");
    return {};
  }
  if (for_in.by_move && !index_fn.returns_ref) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for move requires a container operator[](isize) that returns ref");
    return {};
  }
  const TypeId index_return = index_fn.return_type;
  const TypeId element =
      index_fn.returns_ref && types_.is_pointer(index_return)
          ? types_.info(index_return).element
          : index_return;
  if (types_.is_void(element) || types_.is_error(element)) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "container operator[] has no element type");
    return {};
  }
  if ((for_in.by_reference || for_in.by_move) && !for_in.is_const_ref &&
      (index_fn.returns_const_ref || types_.is_const(element))) {
    if (for_in.by_move) {
      error(for_in.iterable->span, DiagId::SemaConstAssignment,
            "for move requires a container operator[](isize) returning a writable ref; a "
            "read-only view cannot move elements");
    } else {
      // A `const ref` element is a readonly view; a mutable binding needs `for const ref`
      // (05 S05.2.R04.4).
      error(for_in.iterable->span, DiagId::SemaConstAssignment,
            "a mutable for-in binding cannot bind a const element; use 'for const ref'");
    }
  }
  if (!check_for_in_copy(element, for_in.by_reference, for_in.by_move,
                         for_in.iterable->span)) {
    return {};
  }
  // S05.2.R04.11: a struct container without a guard protocol has no borrow guard; a
  // borrowed binding is only sound when the user takes responsibility through `unsafe`.
  if (for_in.by_reference && types_.is_struct(owner) && unsafe_depth_ == 0 &&
      !is_borrow_guarded(owner)) {
    error(for_in.iterable->span, DiagId::SemaCustomForRefUnsafe,
          "a borrowed for-in binding over a custom container requires a borrow guard or "
          "an 'unsafe' block");
    return {};
  }
  const TypeId value_type =
      for_in.by_reference ? types_.pointer_to(element) : element;

  const HirExprId stride =
      for_in.step != nullptr ? build_index(*for_in.step, span) : integer(1, isize);
  const std::optional<LocalId> previous_value = find_local(for_in.value_name);
  const std::optional<LocalId> previous_index =
      for_in.index_name.valid() ? find_local(for_in.index_name) : std::nullopt;

  const std::string hidden_name = "$citer" + std::to_string(match_counter_++);
  const LocalId hidden_index =
      add_local(interner_.intern(hidden_name), isize, false, false, span);
  const LocalId hidden_length =
      add_local(interner_.intern(hidden_name + "len"), isize, false, false, span);
  const bool snapshot_receiver =
      types_.is_class(owner) || (!for_in.by_reference && !for_in.by_move);
  LocalId hidden_receiver{};
  HirStmtId receiver_init{};
  if (snapshot_receiver) {
    hidden_receiver =
        add_local(interner_.intern(hidden_name + "recv"), owner, false, false, span);
    if (types_.is_class(owner)) {
      // A class receiver is a handle: snapshotting retains the same object.
      const HirExprId receiver_snapshot =
          unit_.add_expr(owner, span, hir::HirPlaceRead{iterable});
      receiver_init = unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{hidden_receiver, {}}, receiver_snapshot});
    }
  }
  const LocalId value_local = add_local(for_in.value_name, value_type, false,
                                        for_in.is_const_ref, span,
                                        for_in.by_reference);
  scope_[for_in.value_name] = value_local;
  LocalId index_local;
  if (for_in.index_name.valid()) {
    index_local = add_local(for_in.index_name, isize, false, false, span);
    readonly_locals_[current_func_id_.value()].insert(index_local.value());
    scope_[for_in.index_name] = index_local;
  }

  const auto receiver = [&]() {
    const hir::HirPlace receiver_place =
        snapshot_receiver ? hir::HirPlace{hidden_receiver, {}} : iterable;
    return types_.is_class(owner)
               ? unit_.add_expr(owner, span, hir::HirPlaceRead{receiver_place})
               : unit_.add_expr(types_.pointer_to(owner), span,
                                hir::HirAddressOf{receiver_place});
  };
  const hir::HirFunction& length_fn = unit_.function(*length_method);
  const TypeId length_result = length_fn.return_type;
  std::vector<HirExprId> length_args{receiver()};
  note_call_arguments(*length_method, 0, length_args, span);
  HirExprId length_value = unit_.add_expr(
      length_result, span,
      hir::HirCall{*length_method, std::move(length_args)});
  if (length_result != isize) {
    if (types_.is_integer(length_result)) {
      length_value = unit_.add_expr(isize, span, hir::HirCast{length_value});
    } else {
      error(for_in.iterable->span, DiagId::SemaTypeMismatch,
            "container length() must return an integer");
      return {};
    }
  }
  const HirStmtId length_init =
      unit_.add_stmt(span, hir::HirAssign{hir::HirPlace{hidden_length, {}}, length_value});

  std::vector<HirExprId> index_args{receiver(), read(hidden_index, isize)};
  note_call_arguments(index_op, 0, index_args, span);
  HirExprId element_value = unit_.add_expr(
      index_return, span, hir::HirCall{index_op, std::move(index_args)});
  if (for_in.by_move) {
    std::unordered_set<std::uint32_t> movable_seen;
    if (!type_movable(types_.unqualified(element), movable_seen)) {
      error(span, DiagId::SemaUnsupported,
            "for move requires a movable element type");
      return {};
    }
  }
  const bool hookable_element =
      types_.is_struct(element) || types_.kind(element) == TypeKind::Array ||
      types_.is_variant(element);
  const std::optional<FuncId> move_ctor_hook =
      for_in.by_move && hookable_element ? hook_for(element, true, false)
                                         : std::nullopt;
  // A by-value binding of an element with lifecycle hooks copies through the element's
  // copy constructor per iteration (a plain assignment would share managed payloads).
  const std::optional<FuncId> copy_ctor_hook =
      !for_in.by_move && !for_in.by_reference && hookable_element
          ? hook_for(element, false, false)
          : std::nullopt;
  hir::HirBlock body_block;
  if (for_in.by_move) {
    const bool handle_move = types_.is_class(element) ||
                             types_.is_interface_value(element) ||
                             types_.is_delegate(element) ||
                             types_.is_dynamic_array(element) ||
                             types_.is_weak(element) ||
                             types_.is_variant(element);
    const LocalId pointer_local = add_local(
        interner_.intern("$move_elem" + std::to_string(match_counter_++)),
        index_return, false, false, span, false);
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{pointer_local, element_value}));
    const hir::HirPlace move_place{
        pointer_local,
        {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
    if (move_ctor_hook.has_value()) {
      const HirExprId slot = unit_.add_expr(
          types_.pointer_to(element), span,
          hir::HirAddressOf{hir::HirPlace{value_local, {}}});
      const HirExprId source = unit_.add_expr(
          element, span, hir::HirPlaceRead{move_place});
      const HirExprId argument = ref_argument(source, *move_ctor_hook, span);
      const HirExprId call = unit_.add_expr(
          types_.void_type(), span, hir::HirCall{*move_ctor_hook, {slot, argument}});
      note_call_arguments(*move_ctor_hook, 0, {slot, argument}, span);
      hir::HirStmtGroup group;
      group.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{value_local, zero_expr(element, span)}));
      group.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      body_block.stmts.push_back(unit_.add_stmt(span, std::move(group)));
    } else if (handle_move) {
      const HirExprId moved =
          unit_.add_expr(element, span, hir::HirMove{move_place});
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{value_local, moved}));
    } else {
      const HirExprId source = unit_.add_expr(
          element, span, hir::HirPlaceRead{move_place});
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{value_local, source}));
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{move_place, zero_expr(element, span)}));
    }
  } else {
    if (!for_in.by_reference) {
      element_value = read_ref_result(element_value, span);
      if (copy_ctor_hook.has_value()) {
        body_block.stmts.push_back(bind_for_in_copy_value(
            value_local, element, element_value, *copy_ctor_hook, span));
      } else {
        body_block.stmts.push_back(unit_.add_stmt(
            span, hir::HirAssign{hir::HirPlace{value_local, {}}, element_value}));
      }
    } else if (index_fn.returns_ref) {
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{value_local, {}}, element_value}));
    } else {
      // `for const ref` over a value-returning const operator[] binds the per-iteration
      // temporary element, whose lifetime ends with the loop body iteration.
      const LocalId element_temp = add_local(
          interner_.intern("$for_elem" + std::to_string(match_counter_++)), element,
          false, false, span, false);
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{element_temp, element_value}));
      const HirExprId element_address = unit_.add_expr(
          types_.pointer_to(element), span,
          hir::HirAddressOf{hir::HirPlace{element_temp, {}}});
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{value_local, {}}, element_address}));
    }
  }
  if (index_local.valid()) {
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{index_local, {}}, read(hidden_index, isize)}));
  }
  ++loop_depth_;
  ++control_depth_;
  ++move_barrier_depth_;
  if (para_for_ctx_.has_value()) {
    build_para_for_body(for_in, value_local, index_local, span, body_block);
  } else if (for_in.body != nullptr) {
    build_block_into(*for_in.body, body_block);
  }
  --move_barrier_depth_;
  --control_depth_;
  --loop_depth_;
  const HirStmtId body = unit_.add_stmt(span, std::move(body_block));

  if (previous_value.has_value()) {
    scope_[for_in.value_name] = *previous_value;
  } else {
    scope_.erase(for_in.value_name);
  }
  if (for_in.index_name.valid()) {
    if (previous_index.has_value()) {
      scope_[for_in.index_name] = *previous_index;
    } else {
      scope_.erase(for_in.index_name);
    }
  }

  const HirExprId zero = integer(0, isize);
  const HirStmtId index_init = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden_index, {}}, zero});
  std::vector<HirStmtId> para_setup;
  HirExprId step_stride = stride;
  if (para_for_ctx_.has_value() && para_for_ctx_->value_form) {
    HirExprId alloc_length;
    LocalId stride_local;
    para_setup = para_for_length_setup(0, false, hidden_length, stride,
                                        for_in.step != nullptr, span, alloc_length,
                                        stride_local);
    if (stride_local.valid()) {
      step_stride = unit_.add_expr(
          isize, span, hir::HirPlaceRead{hir::HirPlace{stride_local, {}}});
    }
    const HirStmtId alloc_stmt = para_for_alloc_statement(alloc_length, span);
    if (alloc_stmt.valid()) para_setup.push_back(alloc_stmt);
  }
  hir::HirStmtGroup init_block;
  if (receiver_init.valid()) init_block.stmts.push_back(receiver_init);
  init_block.stmts.push_back(length_init);
  init_block.stmts.push_back(index_init);
  for (HirStmtId stmt : para_setup) init_block.stmts.push_back(stmt);
  const HirStmtId init = unit_.add_stmt(span, std::move(init_block));
  const HirExprId condition = unit_.add_expr(
      types_.bool_type(), span,
      hir::HirBinary{BinaryOp::Less, read(hidden_index, isize),
                     read(hidden_length, isize)});
  const HirExprId next_index = unit_.add_expr(
      isize, span,
      hir::HirBinary{BinaryOp::Add, read(hidden_index, isize), step_stride});
  const HirStmtId step = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden_index, {}}, next_index});
  hir::HirBlock outer;
  if ((for_in.by_reference || for_in.by_move) && is_borrow_guarded(owner)) {
    const InternedString method_name =
        interner_.intern(for_in.is_const_ref ? "acquire_read" : "acquire_write");
    const auto acquire_method = find_method(owner, method_name);
    if (!acquire_method.has_value()) {
      error(for_in.iterable->span, DiagId::SemaTypeMismatch,
            "for-in guarded container is missing '" +
                std::string(interner_.view(method_name)) + "'");
      return {};
    }
    const hir::HirFunction& acquire_fn = unit_.function(*acquire_method);
    const TypeId guard_type = acquire_fn.return_type;
    if (types_.is_void(guard_type) || types_.is_error(guard_type)) {
      error(for_in.iterable->span, DiagId::SemaTypeMismatch,
            "guarded container acquire method has no guard type");
      return {};
    }
    const HirExprId guard_receiver =
        types_.is_class(owner)
            ? unit_.add_expr(owner, span, hir::HirPlaceRead{iterable})
            : unit_.add_expr(types_.pointer_to(owner), span, hir::HirAddressOf{iterable});
    std::vector<HirExprId> acquire_args{guard_receiver};
    note_call_arguments(*acquire_method, 0, acquire_args, span);
    const HirExprId acquire_call = unit_.add_expr(
        guard_type, span, hir::HirCall{*acquire_method, std::move(acquire_args)});
    const LocalId guard_local = add_local(
        interner_.intern("$borrow" + std::to_string(match_counter_++)), guard_type, false,
        false, span, false);
    outer.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{guard_local, acquire_call}));
  }
  if (const HirStmtId guard = borrow_guard(owner, iterable, for_in.by_reference, span);
      guard.valid()) {
    outer.stmts.push_back(guard);
  }
  if (hidden_receiver.valid()) {
    if (types_.is_class(owner)) {
      outer.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{hidden_receiver, zero_expr(owner, span)}));
    } else {
      // A value receiver (struct with inline fields, array) is copied; using a copy
      // construction honors lifecycle hooks instead of aliasing managed fields.
      const HirExprId receiver_snapshot =
          unit_.add_expr(owner, span, hir::HirPlaceRead{iterable});
      const auto receiver_hook = hook_for(owner, false, false);
      if (receiver_hook.has_value()) {
        outer.stmts.push_back(bind_for_in_copy_value(hidden_receiver, owner,
                                                     receiver_snapshot, *receiver_hook,
                                                     span));
      } else {
        outer.stmts.push_back(unit_.add_stmt(
            span, hir::HirLocalDecl{hidden_receiver, receiver_snapshot}));
      }
    }
  }
  if (!for_in.by_move && !copy_ctor_hook.has_value()) {
    outer.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{value_local, zero_expr(value_type, span)}));
  }
  outer.stmts.push_back(unit_.add_stmt(
      span, hir::HirFor{init, condition, step, body}));
  return unit_.add_stmt(span, std::move(outer));
}

HirStmtId HirBuilder::build_for_in_range(const ast::ForInStmt& for_in) {
  const Span span = for_in.span;
  if (for_in.by_reference) {
    error(span, DiagId::SemaUnsupported, "a range for-in cannot bind by reference");
    return {};
  }
  HirExprId begin = build_expr(*for_in.iterable, TypeId{});
  HirExprId end = build_expr(*for_in.range_end, TypeId{});
  const TypeId begin_type = unit_.expr(begin).type;
  const TypeId end_type = unit_.expr(end).type;
  if (!types_.is_integer(begin_type) || !types_.is_integer(end_type)) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "a range for-in requires integer bounds");
    return {};
  }
  const TypeId value_type = types_.common_numeric_type(begin_type, end_type);
  if (!value_type.valid()) {
    error(for_in.range_end->span, DiagId::SemaTypeMismatch,
          "range bounds must have the same integer type");
    return {};
  }
  convert_to(begin, value_type);
  convert_to(end, value_type);
  HirExprId stride =
      for_in.step != nullptr ? build_expr(*for_in.step, value_type)
                             : unit_.add_expr(value_type, span, hir::HirIntLiteral{1});
  if (unit_.expr(stride).type != value_type && !convert_to(stride, value_type)) {
    error(for_in.step->span, DiagId::SemaTypeMismatch,
          "range step must match the bound type");
    return {};
  }
  std::int64_t step_value = 1;
  if (for_in.step != nullptr) {
    const auto constant = eval_manifest(*for_in.step);
    if (!constant.has_value() || constant->kind != ManifestConstant::Kind::Integer) {
      error(for_in.step->span, DiagId::SemaTypeMismatch,
            "range step must be an integer constant");
      return {};
    }
    step_value = constant->integer;
    if (step_value == 0) {
      error(for_in.step->span, DiagId::SemaLiteralRange,
            "range step must be non-zero");
      return {};
    }
  }
  const Span step_span = for_in.step != nullptr ? for_in.step->span : span;
  const bool signed_range = types_.is_signed_integer(value_type);
  if (step_value < 0 && !signed_range) {
    error(step_span, DiagId::SemaTypeMismatch,
          "an unsigned range cannot use a negative step");
    return {};
  }
  const int step_bits = static_cast<int>(types_.info(value_type).bits);
  if (signed_range) {
    const std::int64_t minimum =
        step_bits >= 64 ? std::numeric_limits<std::int64_t>::min()
                        : -(std::int64_t{1} << (step_bits - 1));
    const std::int64_t maximum =
        step_bits >= 64 ? std::numeric_limits<std::int64_t>::max()
                        : (std::int64_t{1} << (step_bits - 1)) - 1;
    if (step_value < minimum || step_value > maximum) {
      error(step_span, DiagId::SemaLiteralRange,
            "range step is outside the range type's representable limits");
      return {};
    }
  } else {
    const std::uint64_t maximum =
        step_bits >= 64 ? std::numeric_limits<std::uint64_t>::max()
                        : (std::uint64_t{1} << step_bits) - 1;
    if (static_cast<std::uint64_t>(step_value) > maximum) {
      error(step_span, DiagId::SemaLiteralRange,
            "range step is outside the range type's representable limits");
      return {};
    }
  }
  const bool reverse = step_value < 0;
  const auto read = [&](LocalId local) {
    return unit_.add_expr(value_type, span, hir::HirPlaceRead{hir::HirPlace{local, {}}});
  };
  const std::optional<LocalId> previous_value = find_local(for_in.value_name);
  const std::optional<LocalId> previous_index =
      for_in.index_name.valid() ? find_local(for_in.index_name) : std::nullopt;
  const std::string hidden_name = "$range" + std::to_string(match_counter_++);
  const LocalId hidden = add_local(interner_.intern(hidden_name), value_type, false,
                                   false, span);
  const LocalId value_local =
      add_local(for_in.value_name, value_type, false, false, span);
  scope_[for_in.value_name] = value_local;
  LocalId index_local;
  LocalId counter_local;
  if (for_in.index_name.valid()) {
    index_local = add_local(for_in.index_name, types_.isize_type(), false, false, span);
    readonly_locals_[current_func_id_.value()].insert(index_local.value());
    counter_local = add_local(interner_.intern(hidden_name + "n"),
                               types_.isize_type(), false, false, span);
    scope_[for_in.index_name] = index_local;
  }
  const bool para_value = para_for_ctx_.has_value() && para_for_ctx_->value_form;
  HirExprId range_begin_source = begin;
  HirExprId range_end_source = end;
  LocalId range_begin_local;
  LocalId range_end_local;
  if (para_value) {
    range_begin_local = add_local(interner_.intern(hidden_name + "begin"), value_type,
                                  false, false, span, false);
    range_end_local = add_local(interner_.intern(hidden_name + "end"), value_type,
                                false, false, span, false);
    begin = unit_.add_expr(
        value_type, span, hir::HirPlaceRead{hir::HirPlace{range_begin_local, {}}});
    end = unit_.add_expr(
        value_type, span, hir::HirPlaceRead{hir::HirPlace{range_end_local, {}}});
  }
  hir::HirBlock body_block;
  body_block.stmts.push_back(unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{value_local, {}}, read(hidden)}));
  if (index_local.valid()) {
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{
                  hir::HirPlace{index_local, {}},
                  unit_.add_expr(types_.isize_type(), span,
                                 hir::HirPlaceRead{hir::HirPlace{counter_local, {}}})}));
  }
  ++loop_depth_;
  ++control_depth_;
  ++move_barrier_depth_;
  if (para_for_ctx_.has_value()) {
    build_para_for_body(for_in, value_local, index_local, span, body_block);
  } else if (for_in.body != nullptr) {
    build_block_into(*for_in.body, body_block);
  }
  --move_barrier_depth_;
  --control_depth_;
  --loop_depth_;
  const HirStmtId body = unit_.add_stmt(span, std::move(body_block));
  if (previous_value.has_value()) {
    scope_[for_in.value_name] = *previous_value;
  } else {
    scope_.erase(for_in.value_name);
  }
  if (for_in.index_name.valid()) {
    if (previous_index.has_value()) {
      scope_[for_in.index_name] = *previous_index;
    } else {
      scope_.erase(for_in.index_name);
    }
  }
  HirStmtId init = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden, {}}, begin});
  if (index_local.valid()) {
    const HirStmtId counter_init = unit_.add_stmt(
        span,
        hir::HirAssign{hir::HirPlace{counter_local, {}},
                       unit_.add_expr(types_.isize_type(), span,
                                      hir::HirIntLiteral{0})});
    init = unit_.add_stmt(span, hir::HirStmtGroup{{init, counter_init}});
  }
  const HirExprId condition = unit_.add_expr(
      types_.bool_type(), span,
      hir::HirBinary{
          reverse ? (for_in.range_inclusive ? BinaryOp::GreaterEqual : BinaryOp::Greater)
                  : (for_in.range_inclusive ? BinaryOp::LessEqual : BinaryOp::Less),
          read(hidden), end});
  const HirExprId next = unit_.add_expr(
      value_type, span, hir::HirBinary{BinaryOp::Add, read(hidden), stride});
  HirStmtId step = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden, {}}, next});
  if (index_local.valid()) {
    const HirExprId counter = unit_.add_expr(
        types_.isize_type(), span,
        hir::HirPlaceRead{hir::HirPlace{counter_local, {}}});
    const HirExprId counter_next = unit_.add_expr(
        types_.isize_type(), span,
        hir::HirBinary{BinaryOp::Add, counter,
                       unit_.add_expr(types_.isize_type(), span,
                                      hir::HirIntLiteral{1})});
    const HirStmtId counter_step = unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{counter_local, {}}, counter_next});
    step = unit_.add_stmt(span, hir::HirStmtGroup{{step, counter_step}});
  }
  // The induction variable is updated by the loop's step block, which also runs after
  // a continue. Stop there before a signed or unsigned addition can wrap.
  const int integer_bits = static_cast<int>(types_.info(value_type).bits);
  HirExprId would_overflow;
  if (step_value > 0) {
    std::uint64_t threshold = 0;
    if (signed_range) {
      const std::int64_t maximum =
          integer_bits >= 64 ? std::numeric_limits<std::int64_t>::max()
                             : (std::int64_t{1} << (integer_bits - 1)) - 1;
      const std::int64_t minimum =
          integer_bits >= 64 ? std::numeric_limits<std::int64_t>::min()
                             : -(std::int64_t{1} << (integer_bits - 1));
      const std::uint64_t span =
          static_cast<std::uint64_t>(maximum) - static_cast<std::uint64_t>(minimum);
      threshold = static_cast<std::uint64_t>(step_value) > span
                      ? static_cast<std::uint64_t>(minimum - 1)
                      : static_cast<std::uint64_t>(maximum - step_value);
    } else {
      const std::uint64_t maximum =
          integer_bits >= 64 ? std::numeric_limits<std::uint64_t>::max()
                             : (std::uint64_t{1} << integer_bits) - 1;
      threshold = maximum - static_cast<std::uint64_t>(step_value);
    }
    would_overflow = unit_.add_expr(
        types_.bool_type(), span,
        hir::HirBinary{BinaryOp::Greater, read(hidden),
                       unit_.add_expr(value_type, span, hir::HirIntLiteral{threshold})});
  } else {
    const std::int64_t minimum =
        integer_bits >= 64 ? std::numeric_limits<std::int64_t>::min()
                           : -(std::int64_t{1} << (integer_bits - 1));
    const std::int64_t threshold = minimum - step_value;
    would_overflow = unit_.add_expr(
        types_.bool_type(), span,
        hir::HirBinary{BinaryOp::Less, read(hidden),
                       unit_.add_expr(value_type, span,
                                      hir::HirIntLiteral{static_cast<std::uint64_t>(
                                          threshold)})});
  }
  if (index_local.valid()) {
    const HirExprId counter = unit_.add_expr(
        types_.isize_type(), span,
        hir::HirPlaceRead{hir::HirPlace{counter_local, {}}});
    const HirExprId counter_at_max = unit_.add_expr(
        types_.bool_type(), span,
        hir::HirBinary{BinaryOp::Equal, counter,
                       unit_.add_expr(types_.isize_type(), span,
                                      hir::HirIntLiteral{static_cast<std::uint64_t>(
                                          std::numeric_limits<std::int64_t>::max())})});
    would_overflow = unit_.add_expr(
        types_.bool_type(), span,
        hir::HirBinary{BinaryOp::LogicalOr, would_overflow, counter_at_max});
  }
  const HirStmtId stop = unit_.add_stmt(span, hir::HirBreak{});
  step = unit_.add_stmt(span, hir::HirIf{would_overflow, stop, step});
  std::vector<HirStmtId> para_outer_setup;
  if (para_value) {
    const TypeId isize = types_.isize_type();
    const TypeId ulong = types_.ulong_type();
    const TypeId bool_type = types_.bool_type();
    const auto read_value = [&](LocalId local) {
      return unit_.add_expr(
          value_type, span, hir::HirPlaceRead{hir::HirPlace{local, {}}});
    };
    const auto ulong_literal = [&](std::uint64_t value) {
      return unit_.add_expr(ulong, span, hir::HirIntLiteral{value});
    };
    const auto isize_literal = [&](std::uint64_t value) {
      return unit_.add_expr(isize, span, hir::HirIntLiteral{value});
    };
    para_outer_setup.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{range_begin_local, {}}, range_begin_source}));
    para_outer_setup.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{range_end_local, {}}, range_end_source}));
    const LocalId count_local = add_local(
        interner_.intern(hidden_name + "count"), isize, false, false, span, false);
    para_outer_setup.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{count_local, {}}, isize_literal(0)}));
    const BinaryOp compare =
        reverse ? (for_in.range_inclusive ? BinaryOp::GreaterEqual : BinaryOp::Greater)
                : (for_in.range_inclusive ? BinaryOp::LessEqual : BinaryOp::Less);
    const HirExprId nonempty = unit_.add_expr(
        bool_type, span,
        hir::HirBinary{compare, read_value(range_begin_local), read_value(range_end_local)});
    const HirExprId unsigned_begin = unit_.add_expr(
        ulong, span, hir::HirCast{read_value(range_begin_local)});
    const HirExprId unsigned_end = unit_.add_expr(
        ulong, span, hir::HirCast{read_value(range_end_local)});
    const HirExprId distance = unit_.add_expr(
        ulong, span,
        hir::HirBinary{BinaryOp::Subtract, reverse ? unsigned_begin : unsigned_end,
                       reverse ? unsigned_end : unsigned_begin});
    const std::uint64_t magnitude =
        step_value < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(step_value)
                       : static_cast<std::uint64_t>(step_value);
    HirExprId numerator = distance;
    if (!for_in.range_inclusive) {
      numerator = unit_.add_expr(
          ulong, span, hir::HirBinary{BinaryOp::Subtract, distance, ulong_literal(1)});
    }
    HirExprId count_unsigned = unit_.add_expr(
        ulong, span,
        hir::HirBinary{BinaryOp::Divide, numerator, ulong_literal(magnitude)});
    count_unsigned = unit_.add_expr(
        ulong, span,
        hir::HirBinary{BinaryOp::Add, count_unsigned, ulong_literal(1)});
    const HirExprId count_isize = unit_.add_expr(
        isize, span, hir::HirCast{count_unsigned});
    const HirStmtId set_count = unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{count_local, {}}, count_isize});
    para_outer_setup.push_back(
        unit_.add_stmt(span, hir::HirIf{nonempty, set_count, HirStmtId{}}));
    const HirExprId alloc_length = unit_.add_expr(
        isize, span, hir::HirPlaceRead{hir::HirPlace{count_local, {}}});
    const HirStmtId alloc_stmt = para_for_alloc_statement(alloc_length, span);
    if (alloc_stmt.valid()) para_outer_setup.push_back(alloc_stmt);
  }
  hir::HirBlock outer;
  for (HirStmtId stmt : para_outer_setup) outer.stmts.push_back(stmt);
  outer.stmts.push_back(unit_.add_stmt(
      span, hir::HirFor{init, condition, step, body}));
  return unit_.add_stmt(span, std::move(outer));
}

HirStmtId HirBuilder::build_for_in(const ast::ForInStmt& for_in) {
  if (for_in.is_para && for_in.by_reference) {
    error(for_in.span, DiagId::SemaUnsupported,
          "'para for' does not support ref bindings; use a value or 'move' binding");
    return {};
  }
  if (for_in.range_end != nullptr) return build_for_in_range(for_in);
  const bool iterable_is_place = place_capable_expr(*for_in.iterable);
  std::optional<hir::HirPlace> iterable =
      iterable_is_place ? resolve_place(*for_in.iterable)
                        : materialize_place(*for_in.iterable);
  if (!iterable) return {};
  check_moved_place(*iterable, for_in.span);
  check_union_field_read(*iterable, for_in.span);
  if (for_in.by_reference && !for_in.is_const_ref) {
    check_const_object_write(*iterable, for_in.iterable->span);
  }
  if (for_in.by_move) check_const_object_write(*iterable, for_in.iterable->span);
  const TypeId array_type = place_type(*iterable);
  const bool elements = types_.is_elements(array_type);
  if (elements && (for_in.by_move || (for_in.by_reference && !for_in.is_const_ref))) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          elements && for_in.by_reference
              ? "'for ref' is not allowed on Elements<T>; use 'for const ref'"
              : "'for move' is not allowed on the read-only Elements<T> view");
    return {};
  }
  const bool dynamic = types_.is_dynamic_array(array_type) || elements;
  const bool const_sequence =
      types_.is_const(array_type) ||
      ((dynamic || types_.kind(array_type) == TypeKind::Array) &&
       types_.is_const(types_.info(array_type).element)) ||
      place_is_const(*iterable);
  if (for_in.by_reference && !for_in.is_const_ref && const_sequence) {
    // A const sequence binds only through `for const ref` (05 S05.2.R04.4).
    error(for_in.iterable->span, DiagId::SemaConstAssignment,
          "'for ref' cannot bind a const sequence; use 'for const ref'");
  }
  if (for_in.by_move && const_sequence) {
    // Moving out of const storage would leave a readonly object moved-from.
    error(for_in.iterable->span, DiagId::SemaConstAssignment,
          "'for move' cannot consume a const sequence");
    return {};
  }
  if (types_.kind(array_type) != TypeKind::Array && !dynamic) {
    if (types_.is_struct(array_type) || types_.is_class(array_type)) {
      const auto next_method = find_method(array_type, interner_.intern("next"));
      const bool has_next = next_method.has_value();
      const bool has_current =
          find_method(array_type, interner_.intern("current")).has_value();
      const bool has_iterator =
          find_method(array_type, interner_.intern("iterator")).has_value();
      bool option_next = false;
      if (next_method.has_value()) {
        const TypeId next_return =
            types_.unqualified(unit_.function(*next_method).return_type);
        option_next = types_.is_variant(next_return) &&
                      variant_alt(next_return, "Some").has_value() &&
                      variant_alt(next_return, "None").has_value();
      }
      if (has_iterator || (has_next && (has_current || option_next))) {
        // A cursor temporary is materialized once as a hidden local whose lifetime covers
        // the loop (05 S05.2.R04.8), so a borrowed binding over it is sound.
        return build_for_in_cursor(for_in, *iterable, array_type);
      }
      if (has_next && !has_current && !option_next) {
        const TypeId actual =
            types_.unqualified(unit_.function(*next_method).return_type);
        error(for_in.iterable->span, DiagId::SemaTypeMismatch,
              "for-in cursor requires Option<T> next() (value cursor) or bool next() "
              "with ref current() (ref cursor); 'next' returns '" +
                  type_name(actual) + "'");
        return {};
      }
      // S05.2.R04.8: a borrowed binding needs addressable element storage. Materializing a
      // temporary would make every write through the binding disappear into the hidden copy.
      if (for_in.by_reference && !iterable_is_place) {
        error(for_in.iterable->span, DiagId::SemaTypeMismatch,
              "a 'for ref' binding requires an addressable sequence, not a temporary");
        return {};
      }
      return build_for_in_container(for_in, *iterable, array_type);
    }
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "for-in requires an array, a dynamic array, or a container with length()/operator[] or an Option<T> next() / bool next()+current() cursor");
    return {};
  }
  if (for_in.by_reference && !iterable_is_place) {
    error(for_in.iterable->span, DiagId::SemaTypeMismatch,
          "a 'for ref' binding requires an addressable sequence, not a temporary");
    return {};
  }
  const TypeInfo& array = types_.info(array_type);
  const TypeId element_type = array.element;
  if (!check_for_in_copy(element_type, for_in.by_reference, for_in.by_move,
                         for_in.iterable->span)) {
    return {};
  }
  if (!for_in.by_reference && !for_in.by_move) {
    check_large_array_copy(element_type, for_in.iterable->span);
  }
  const TypeId isize = types_.isize_type();
  const Span span = for_in.span;
  const auto integer = [&](std::uint64_t value, TypeId type) {
    return unit_.add_expr(type, span, hir::HirIntLiteral{value});
  };
  const auto read = [&](LocalId local, TypeId type) {
    return unit_.add_expr(type, span, hir::HirPlaceRead{hir::HirPlace{local, {}}});
  };

  // The step expression is evaluated in the enclosing scope, before the bindings.
  const HirExprId stride =
      for_in.step != nullptr ? build_index(*for_in.step, span) : integer(1, isize);

  const std::optional<LocalId> previous_value = find_local(for_in.value_name);
  const std::optional<LocalId> previous_index =
      for_in.index_name.valid() ? find_local(for_in.index_name) : std::nullopt;

  const std::string hidden_name = "$iter" + std::to_string(match_counter_++);
  const LocalId hidden_index =
      add_local(interner_.intern(hidden_name), isize, false, false, span);
  LocalId hidden_length;
  LocalId hidden_source;
  HirStmtId source_init{};
  HirStmtId length_init{};
  if (dynamic) {
    // S05.2.R04.2: `seq` is evaluated once; the length and the element view are fixed at
    // loop entry. Keep the handle in a hidden local so reassigning the source variable in
    // the body cannot switch the loop to a different array.
    hidden_source = add_local(interner_.intern(hidden_name + "src"), array_type, false,
                              false, span);
    const HirExprId source_value = unit_.add_expr(
        array_type, span, hir::HirPlaceRead{*iterable});
    source_init = unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{hidden_source, {}}, source_value});
    hidden_length = add_local(interner_.intern(hidden_name + "len"), isize, false,
                              false, span);
    HirExprId length_value{};
    if (elements) {
      hir::HirPlace length_place{
          hidden_source,
          {hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{}, 1}}};
      length_value = unit_.add_expr(isize, span, hir::HirPlaceRead{length_place});
    } else {
      const HirExprId iterable_value = unit_.add_expr(
          array_type, span, hir::HirPlaceRead{hir::HirPlace{hidden_source, {}}});
      length_value = unit_.add_expr(isize, span, hir::HirDynamicLength{iterable_value});
    }
    length_init = unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{hidden_length, {}}, length_value});
  }
  const TypeId value_type =
      for_in.by_reference ? types_.pointer_to(element_type) : element_type;
  if (for_in.by_move) {
    std::unordered_set<std::uint32_t> movable_seen;
    if (!type_movable(types_.unqualified(element_type), movable_seen)) {
      error(span, DiagId::SemaUnsupported,
            "for move requires a movable element type");
      return {};
    }
  }
  const bool hookable_element =
      types_.is_struct(element_type) ||
      types_.kind(element_type) == TypeKind::Array ||
      types_.is_variant(element_type);
  const std::optional<FuncId> move_ctor_hook =
      for_in.by_move && hookable_element ? hook_for(element_type, true, false)
                                         : std::nullopt;
  const LocalId value_local =
      add_local(for_in.value_name, value_type, false, for_in.is_const_ref, span,
                for_in.by_reference);
  if (type_carries_delegate(element_type)) {
    if (const auto found = origins_.find(iterable->local.value());
        found != origins_.end()) {
      merge_origins(value_local, found->second);
    }
  }
  scope_[for_in.value_name] = value_local;
  LocalId index_local;
  if (for_in.index_name.valid()) {
    index_local = add_local(for_in.index_name, isize, false, false, span);
    readonly_locals_[current_func_id_.value()].insert(index_local.value());
    scope_[for_in.index_name] = index_local;
  }

  hir::HirBlock body_block;
  hir::HirPlace element_place =
      dynamic ? hir::HirPlace{hidden_source, {}} : *iterable;
  element_place.projections.push_back(hir::HirProjection{
      hir::HirProjection::Kind::Index, read(hidden_index, isize), 0});
  const std::optional<FuncId> value_copy_hook =
      (!for_in.by_reference && !for_in.by_move)
          ? hook_for(element_type, false, false)
          : std::nullopt;
  if (for_in.by_move) {
    const bool handle_move = types_.is_class(element_type) ||
                             types_.is_interface_value(element_type) ||
                             types_.is_delegate(element_type) ||
                             types_.is_dynamic_array(element_type) ||
                             types_.is_weak(element_type) ||
                             types_.is_variant(element_type) ||
                             types_.kind(element_type) == TypeKind::Array;
    if (move_ctor_hook.has_value()) {
      const HirExprId slot = unit_.add_expr(
          types_.pointer_to(element_type), span,
          hir::HirAddressOf{hir::HirPlace{value_local, {}}});
      // The element place's index is the loop's own local, so its address can be taken
      // directly; materializing a snapshot here would read the index before the loop init.
      const HirExprId argument = unit_.add_expr(
          types_.pointer_to(element_type), span, hir::HirAddressOf{element_place});
      const HirExprId call = unit_.add_expr(
          types_.void_type(), span, hir::HirCall{*move_ctor_hook, {slot, argument}});
      note_call_arguments(*move_ctor_hook, 0, {slot, argument}, span);
      hir::HirStmtGroup group;
      group.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{value_local, zero_expr(element_type, span)}));
      group.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      body_block.stmts.push_back(unit_.add_stmt(span, std::move(group)));
    } else if (handle_move) {
      const HirExprId moved =
          unit_.add_expr(element_type, span, hir::HirMove{element_place});
      body_block.stmts.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{value_local, moved}));
    } else {
      const HirExprId source = unit_.add_expr(
          element_type, span, hir::HirPlaceRead{element_place});
      body_block.stmts.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{value_local, source}));
      hir::HirPlace zero_place =
          dynamic ? hir::HirPlace{hidden_source, {}} : *iterable;
      zero_place.projections.push_back(hir::HirProjection{
          hir::HirProjection::Kind::Index, read(hidden_index, isize), 0});
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{zero_place, zero_expr(element_type, span)}));
    }
  } else if (for_in.by_reference) {
    const HirExprId address =
        unit_.add_expr(value_type, span, hir::HirAddressOf{element_place});
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{value_local, {}}, address}));
  } else if (value_copy_hook.has_value()) {
    // A value binding is a fresh copy per iteration: declare it inside the body so its
    // copy constructor runs and its destructor fires at the end of each iteration. The
    // element place is addressable; hand it to the copy hook directly instead of
    // materializing a temporary the hook would then copy again.
    const HirExprId slot = unit_.add_expr(
        types_.pointer_to(element_type), span,
        hir::HirAddressOf{hir::HirPlace{value_local, {}}});
    const HirExprId argument = unit_.add_expr(
        types_.pointer_to(element_type), span, hir::HirAddressOf{element_place});
    const HirExprId call = unit_.add_expr(
        types_.void_type(), span, hir::HirCall{*value_copy_hook, {slot, argument}});
    note_call_arguments(*value_copy_hook, 0, {slot, argument}, span);
    hir::HirStmtGroup group;
    group.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{value_local, zero_expr(element_type, span)}));
    group.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
    body_block.stmts.push_back(unit_.add_stmt(span, std::move(group)));
  } else {
    const HirExprId read_value = unit_.add_expr(
        element_type, span, hir::HirPlaceRead{element_place});
    body_block.stmts.push_back(
        unit_.add_stmt(span, hir::HirLocalDecl{value_local, read_value}));
  }
  if (index_local.valid()) {
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{index_local, {}}, read(hidden_index, isize)}));
  }
  ++loop_depth_;
  ++control_depth_;
  ++move_barrier_depth_;
  if (para_for_ctx_.has_value()) {
    build_para_for_body(for_in, value_local, index_local, span, body_block);
  } else if (for_in.body != nullptr) {
    build_block_into(*for_in.body, body_block);
  }
  --move_barrier_depth_;
  --control_depth_;
  --loop_depth_;
  const HirStmtId body = unit_.add_stmt(span, std::move(body_block));

  // Loop bindings are scoped to the loop body.
  if (previous_value.has_value()) {
    scope_[for_in.value_name] = *previous_value;
  } else {
    scope_.erase(for_in.value_name);
  }
  if (for_in.index_name.valid()) {
    if (previous_index.has_value()) {
      scope_[for_in.index_name] = *previous_index;
    } else {
      scope_.erase(for_in.index_name);
    }
  }

  const HirStmtId index_init = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden_index, {}}, integer(0, isize)});
  HirStmtId init = index_init;
  std::vector<HirStmtId> para_outer_setup;
  HirExprId step_stride = stride;
  if (para_for_ctx_.has_value() && para_for_ctx_->value_form) {
    HirExprId alloc_length;
    LocalId stride_local;
    const std::vector<HirStmtId> setup =
        dynamic ? para_for_length_setup(0, false, hidden_length, stride,
                                         for_in.step != nullptr, span, alloc_length,
                                         stride_local)
                : para_for_length_setup(array.length, true, LocalId{}, stride,
                                         for_in.step != nullptr, span, alloc_length,
                                         stride_local);
    if (stride_local.valid()) {
      step_stride = unit_.add_expr(
          isize, span, hir::HirPlaceRead{hir::HirPlace{stride_local, {}}});
    }
    const HirStmtId alloc_stmt = para_for_alloc_statement(alloc_length, span);
    if (dynamic) {
      hir::HirStmtGroup init_block;
      init_block.stmts.push_back(source_init);
      init_block.stmts.push_back(length_init);
      init_block.stmts.push_back(index_init);
      for (HirStmtId stmt : setup) init_block.stmts.push_back(stmt);
      if (alloc_stmt.valid()) init_block.stmts.push_back(alloc_stmt);
      init = unit_.add_stmt(span, std::move(init_block));
    } else {
      para_outer_setup = setup;
      if (alloc_stmt.valid()) para_outer_setup.push_back(alloc_stmt);
    }
  } else if (dynamic) {
    hir::HirStmtGroup init_block;
    init_block.stmts.push_back(source_init);
    init_block.stmts.push_back(length_init);
    init_block.stmts.push_back(index_init);
    init = unit_.add_stmt(span, std::move(init_block));
  }
  const HirExprId condition =
      unit_.add_expr(types_.bool_type(), span,
                     hir::HirBinary{BinaryOp::Less, read(hidden_index, isize),
                                    dynamic ? read(hidden_length, isize)
                                            : integer(array.length, isize)});
  const HirExprId sum = unit_.add_expr(
      isize, span, hir::HirBinary{BinaryOp::Add, read(hidden_index, isize), step_stride});
  const HirStmtId step = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{hidden_index, {}}, sum});

  hir::HirBlock outer;
  if (const HirStmtId guard =
          borrow_guard(array_type, *iterable, dynamic && for_in.by_reference, span);
      guard.valid()) {
    outer.stmts.push_back(guard);
  }
  if (dynamic) {
    // Declared in the loop's scope so the snapshot's reference is released on every exit.
    outer.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{hidden_source, zero_expr(array_type, span)}));
  }
  if (for_in.by_reference) {
    outer.stmts.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{value_local, zero_expr(value_type, span)}));
  }
  for (HirStmtId stmt : para_outer_setup) outer.stmts.push_back(stmt);
  outer.stmts.push_back(unit_.add_stmt(span, hir::HirFor{init, condition, step, body}));
  return unit_.add_stmt(span, std::move(outer));
}
}  // namespace muc
