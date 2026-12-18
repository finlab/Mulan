// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the lowering driver (constructor, unit pass order, CFG and exception helpers)
// not:       expression, statement, and place lowering (see mir_lower_*.cpp)
// pass:      lower
// concept:   MIR lowering

#include "mir/mir_lower.hpp"

#include <cassert>
#include <functional>
#include <stdexcept>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>

namespace muc {

namespace {

bool has_pointer_projection(const mir::Place& place) {
  for (const mir::Projection& projection : place.projections) {
    if (projection.kind == mir::Projection::Kind::Deref ||
        projection.kind == mir::Projection::Kind::PtrIndex) {
      return true;
    }
  }
  return false;
}

void set_unwind_edge(mir::StmtData& data, BlockId target) {
  std::visit(
      [&](auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, mir::CallStmt> ||
                      std::is_same_v<T, mir::DynamicCallStmt> ||
                      std::is_same_v<T, mir::IndirectCallStmt> ||
                      std::is_same_v<T, mir::ThrowStmt> ||
                      std::is_same_v<T, mir::ThrowTransferredStmt> ||
                      std::is_same_v<T, mir::RaiseExceptionStmt>) {
          value.unwind.target = target;
          value.unwind.present = true;
        }
      },
      data);
}

}  // namespace

MirLowering::MirLowering(const hir::HirUnit& hir, const TypeTable& types,
                         const StringInterner& interner, bool overflow_checks,
                         bool bounds_checks, bool null_checks, bool debug_assertions,
                         bool unwind_exceptions)
    : overflow_checks_(overflow_checks),
      bounds_checks_(bounds_checks),
      null_checks_(null_checks),
      debug_assertions_(debug_assertions),
      unwind_exceptions_(unwind_exceptions),
      hir_(hir),
      types_(types),
      interner_(interner) {}

void MirLowering::internal(const char* message) { throw std::logic_error(message); }

mir::MirUnit MirLowering::lower() {
  mir::MirUnit unit;
  unit.unwind_exceptions = unwind_exceptions_;
  for (std::size_t i = 0; i < hir_.function_count(); ++i) {
    unit.functions.push_back(lower_function(hir_.function(FuncId{static_cast<std::uint32_t>(i)}), i));
  }
  mark_ref_return_values(unit);
  insert_class_rc(unit);
  if (!unwind_exceptions_) protect_destructors(unit);
  unit.destructors = hir_.destructors;
  for (const hir::DefinedGlobal& global : hir_.defined_globals) {
    mir::MirDefinedGlobal lowered_global;
    lowered_global.name = global.name;
    lowered_global.type = global.type;
    lowered_global.initializer.kind =
        static_cast<mir::MirGlobalInitializer::Kind>(global.initializer.kind);
    lowered_global.initializer.bits = global.initializer.bits;
    lowered_global.initializer.bytes = global.initializer.bytes;
    lowered_global.is_const = global.is_const;
    unit.defined_globals.push_back(lowered_global);
  }
  for (const hir::HirUnit::Conformance& conformance : hir_.conformances) {
    mir::MirUnit::Conformance lowered;
    lowered.concrete = conformance.concrete;
    lowered.interface_type = conformance.interface_type;
    lowered.methods = conformance.methods;
    unit.conformances.push_back(std::move(lowered));
  }
  unit.entry_main = hir_.entry_main;
  for (const hir::HirUnit::UnitInit& entry : hir_.unit_init_order) {
    unit.unit_init_order.push_back({entry.unit, entry.init, entry.cleanup});
  }
  return unit;
}

BlockId MirLowering::new_block() {
  const BlockId id{static_cast<std::uint32_t>(function_->blocks.size())};
  mir::BasicBlock bb;
  bb.id = id;
  bb.span = function_->span;
  function_->blocks.push_back(std::move(bb));
  return id;
}

MirLocalId MirLowering::new_temp(TypeId type) {
  const MirLocalId id{static_cast<std::uint32_t>(function_->locals.size())};
  function_->locals.push_back({InternedString{}, type, false, true, false, false});
  return id;
}

mir::BasicBlock& MirLowering::block(BlockId id) { return function_->blocks.at(id.value()); }

mir::Operand MirLowering::copy_of(MirLocalId local, TypeId type) const {
  return mir::Operand{type, mir::Place{local, {}}};
}

void MirLowering::emit(mir::Stmt statement) {
  statement.unsafe = unsafe_depth_ > 0 || function_unsafe_;
  if (statement.unsafe) {
    statement.unsafe_kind = classify_unsafe(statement);
    // An unsafe function carries its own `/// # Safety` documentation contract.
    statement.has_safety_note = safety_note_depth_ > 0 || function_unsafe_;
  }
  const bool is_call = std::holds_alternative<mir::CallStmt>(statement.data) ||
                       std::holds_alternative<mir::DynamicCallStmt>(statement.data) ||
                       std::holds_alternative<mir::IndirectCallStmt>(statement.data);
  block(current_block_).stmts.push_back(std::move(statement));
  if (!is_call) return;
  if (unwind_exceptions_) {
    if (call_may_throw(block(current_block_).stmts.back())) emit_unwind_edge();
  } else if (!emitting_drop_) {
    // A destructor call emitted by a drop already gets UncaughtCheckStmt: destructors
    // are noexcept, and wrapping each one in a pending branch would clone the whole
    // scope-drop chain into two extra blocks per call.
    emit_exception_check();
  }
}

mir::UnsafeKind MirLowering::classify_unsafe(const mir::Stmt& statement) const {
  using Kind = mir::UnsafeKind;
  return std::visit(
      [&](const auto& data) -> Kind {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, mir::AssignStmt>) {
          const bool pointer_store = has_pointer_projection(data.place);
          if (const auto* operand = std::get_if<mir::Operand>(&data.rvalue)) {
            const auto* value_place = std::get_if<mir::Place>(&operand->value);
            const bool pointer_load = value_place != nullptr &&
                                      has_pointer_projection(*value_place);
            if (data.moves && (pointer_store || pointer_load)) {
              return Kind::MoveThroughPointer;
            }
            if (pointer_store) return Kind::PointerStore;
            if (pointer_load) return Kind::PointerAccess;
            return Kind::None;
          }
          if (const auto* address = std::get_if<mir::AddressRvalue>(&data.rvalue)) {
            if (has_pointer_projection(address->place)) return Kind::PointerAccess;
            return Kind::None;
          }
          return pointer_store ? Kind::PointerStore : Kind::None;
        } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
          return has_pointer_projection(data.place) ? Kind::PointerAccess : Kind::None;
        } else if constexpr (std::is_same_v<T, mir::RetainStmt> ||
                             std::is_same_v<T, mir::ReleaseStmt>) {
          const auto* place = std::get_if<mir::Place>(&data.value.value);
          return place != nullptr && has_pointer_projection(*place) ? Kind::PointerAccess
                                                                    : Kind::None;
        } else if constexpr (std::is_same_v<T, mir::CallStmt>) {
          if (data.mem != mir::MemIntrinsic::None) return Kind::RawStorage;
          if (data.callee.valid() && hir_.function(data.callee).is_unsafe) {
            return Kind::UnsafeCall;
          }
          return Kind::None;
        } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt> ||
                             std::is_same_v<T, mir::IndirectCallStmt>) {
          return Kind::UnsafeCall;
        } else {
          return Kind::None;
        }
      },
      statement.data);
}

bool MirLowering::call_may_throw(const mir::Stmt& statement) const {
  return std::visit(
      [&](const auto& data) -> bool {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, mir::CallStmt>) {
          if (data.mem != mir::MemIntrinsic::None || !data.callee.valid()) return false;
          const hir::HirFunction& callee = hir_.function(data.callee);
          return !callee.is_extern && !callee.is_noexcept;
        } else if constexpr (std::is_same_v<T, mir::IndirectCallStmt>) {
          return !types_.info(data.callee.type).is_noexcept;
        } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt>) {
          // An interface slot does not record noexcept, so keep the edge.
          return true;
        } else {
          return false;
        }
      },
      statement.data);
}

void MirLowering::emit_unwind_edge(MirLocalId free_on_failure) {
  const BlockId pad = new_block();
  set_unwind_edge(block(current_block_).stmts.back().data, pad);

  // A call emitted inside a destructor or cleanup pad must not start a second unwind.
  const bool terminate = emitting_drop_ || emitting_unwind_cleanup_;
  // noexcept functions and C ABI boundaries act as handler frames so the unwinder stops
  // there and the frame's resume pad terminates after running its cleanups.
  const bool boundary = function_->is_noexcept || function_->is_export;
  const bool dispatch =
      !terminate && (!exception_targets_.empty() || boundary);
  const BlockId saved = current_block_;
  current_block_ = pad;
  const TypeId exception_type = types_.pointer_to(types_.byte_type());
  const MirLocalId exception = new_temp(exception_type);
  block(current_block_).stmts.push_back(
      mir::Stmt{function_->span, mir::LandingPadStmt{exception, dispatch}});
  if (terminate) {
    block(current_block_).stmts.push_back(
        mir::Stmt{function_->span, mir::TerminateStmt{}});
    set_terminator(mir::UnreachableTerminator{});
    current_block_ = saved;
    return;
  }
  mir::AssignStmt save;
  save.place = mir::Place{exception_targets_.empty() ? inflight_exception_
                                                     : exception_targets_.back().slot,
                          {}};
  save.rvalue = mir::Operand{exception_type, mir::Place{exception, {}}};
  block(current_block_).stmts.push_back(mir::Stmt{function_->span, std::move(save)});
  if (free_on_failure.valid()) {
    // The constructor of an allocated object threw: free the storage, no destructor.
    mir::FreeObjectStmt release;
    release.value =
        mir::Operand{function_->locals[free_on_failure.value()].type,
                     mir::Place{free_on_failure, {}}};
    block(current_block_).stmts.push_back(mir::Stmt{function_->span, std::move(release)});
  }
  const bool saved_cleanup = emitting_unwind_cleanup_;
  emitting_unwind_cleanup_ = true;
  if (!statement_temp_marks_.empty()) {
    const std::size_t from = exception_targets_.empty()
                                 ? 0
                                 : statement_temp_marks_.back();
    emit_temp_releases_from(from, function_->span);
  }
  if (try_scope_depths_.empty()) {
    // Top-level locals and owned parameters stay live for the function's resume pad,
    // which drops them once before continuing the unwind.
    emit_scope_drops(0, function_->span);
  } else {
    emit_scope_drops(try_scope_depths_.back(), function_->span);
  }
  emitting_unwind_cleanup_ = saved_cleanup;
  const BlockId target =
      exception_targets_.empty() ? ensure_unwind() : exception_targets_.back().block;
  set_terminator(mir::GotoTerminator{target});
  current_block_ = saved;
}

void MirLowering::emit_exception_check(MirLocalId free_on_failure) {
  if (unwind_exceptions_) {
    emit_unwind_edge(free_on_failure);
    return;
  }
  const MirLocalId flag = new_temp(types_.bool_type());
  mir::ExceptionPendingStmt pending;
  pending.destination = flag;
  block(current_block_).stmts.push_back(mir::Stmt{function_->span, std::move(pending)});

  const BlockId target =
      exception_targets_.empty() ? ensure_unwind() : exception_targets_.back().block;
  const BlockId failure = new_block();
  const BlockId cont = new_block();
  mir::BranchTerminator branch;
  branch.condition = mir::Operand{types_.bool_type(), mir::Place{flag, {}}};
  branch.then_block = failure;
  branch.else_block = cont;
  set_terminator(std::move(branch));
  current_block_ = failure;
  if (free_on_failure.valid()) {
    // The constructor of an allocated object threw: free the storage, no destructor.
    mir::FreeObjectStmt release;
    release.value =
        mir::Operand{function_->locals[free_on_failure.value()].type,
                     mir::Place{free_on_failure, {}}};
    block(current_block_).stmts.push_back(mir::Stmt{function_->span, std::move(release)});
  }
  if (!emitting_drop_) {
    // Abandoned expression temporaries are released on the exception edge; the normal
    // statement-end release still covers the success path.
    const bool saved_cleanup = emitting_unwind_cleanup_;
    emitting_unwind_cleanup_ = true;
    if (!statement_temp_marks_.empty()) {
      const std::size_t from = exception_targets_.empty()
                                   ? 0
                                   : statement_temp_marks_.back();
      emit_temp_releases_from(from, function_->span);
    }
    if (try_scope_depths_.empty()) {
      emit_scope_drops(0, function_->span, true);
    } else {
      emit_scope_drops(try_scope_depths_.back(), function_->span);
    }
    emitting_unwind_cleanup_ = saved_cleanup;
  }
  set_terminator(mir::GotoTerminator{target});
  current_block_ = cont;
}

BlockId MirLowering::ensure_unwind() {
  if (ctor_cleanup_.valid()) return ctor_cleanup_;
  if (!function_unwind_.valid()) function_unwind_ = new_block();
  return function_unwind_;
}

BlockId MirLowering::emit_raise(TypeId tag, Span span, std::string message,
                                std::vector<mir::Operand> message_args) {
  const BlockId fail = new_block();
  const BlockId saved = current_block_;
  current_block_ = fail;
  mir::RaiseExceptionStmt raise{};
  raise.tag = tag;
  raise.message = std::move(message);
  raise.message_args = std::move(message_args);
  emit(mir::Stmt{span, std::move(raise)});
  if (unwind_exceptions_) {
    // The raise unwinds like a throwing call; its landing pad runs the scope cleanups.
    emit_exception_check();
    set_terminator(mir::UnreachableTerminator{});
    current_block_ = saved;
    return fail;
  }
  const bool saved_cleanup = emitting_unwind_cleanup_;
  emitting_unwind_cleanup_ = true;
  if (!statement_temp_marks_.empty()) {
    const std::size_t from =
        try_scope_depths_.empty() ? 0 : statement_temp_marks_.back();
    emit_temp_releases_from(from, span);
  }
  if (try_scope_depths_.empty()) {
    emit_scope_drops(0, span, true);
  } else {
    emit_scope_drops(try_scope_depths_.back(), span);
  }
  emitting_unwind_cleanup_ = saved_cleanup;
  const BlockId target =
      exception_targets_.empty() ? ensure_unwind() : exception_targets_.back().block;
  set_terminator(mir::GotoTerminator{target});
  current_block_ = saved;
  return fail;
}

void MirLowering::lower_try(const hir::HirTry& try_stmt, Span span) {
  const BlockId catch_entry = new_block();
  const BlockId end_block = new_block();
  // One slot per try: a nested handler's exception must not overwrite an outer one.
  const MirLocalId catch_slot =
      unwind_exceptions_
          ? new_temp(types_.pointer_to(types_.byte_type()))
          : MirLocalId{};

  exception_targets_.push_back(ExceptionTarget{catch_entry, catch_slot});
  try_scope_depths_.push_back(block_scopes_.size());
  lower_stmt(hir_.stmt(try_stmt.body));
  try_scope_depths_.pop_back();
  exception_targets_.pop_back();
  if (current_block_.valid()) set_terminator(mir::GotoTerminator{end_block});

  // An exception that no catch in this try matches continues unwinding to the enclosing try
  // (or to the function's uncaught handler). Each try has its own exception slot, so hand
  // the value to the outer target before leaving this dispatch.
  const BlockId unmatched_target =
      exception_targets_.empty() ? ensure_unwind() : exception_targets_.back().block;
  BlockId unmatched_entry = unmatched_target;
  if (unwind_exceptions_) {
    const BlockId saved = current_block_;
    unmatched_entry = new_block();
    current_block_ = unmatched_entry;
    const MirLocalId outer_slot = exception_targets_.empty()
                                      ? inflight_exception_
                                      : exception_targets_.back().slot;
    mir::AssignStmt pass;
    pass.place = mir::Place{outer_slot, {}};
    pass.rvalue = mir::Operand{function_->locals[catch_slot.value()].type,
                               mir::Place{catch_slot, {}}};
    block(current_block_).stmts.push_back(
        mir::Stmt{span, std::move(pass)});
    set_terminator(mir::GotoTerminator{unmatched_target});
    current_block_ = saved;
  }

  std::vector<BlockId> tests;
  std::vector<BlockId> handlers;
  tests.reserve(try_stmt.catches.size());
  handlers.reserve(try_stmt.catches.size());
  for (std::size_t i = 0; i < try_stmt.catches.size(); ++i) {
    tests.push_back(new_block());
    handlers.push_back(new_block());
  }

  current_block_ = catch_entry;
  set_terminator(mir::GotoTerminator{tests.empty() ? unmatched_entry : tests[0]});

  for (std::size_t i = 0; i < try_stmt.catches.size(); ++i) {
    const hir::HirCatch& clause = try_stmt.catches[i];
    current_block_ = tests[i];
    const MirLocalId flag = new_temp(types_.bool_type());
    mir::CatchMatchStmt match;
    match.destination = flag;
    match.type = clause.type;
    if (unwind_exceptions_) {
      match.from_unwind = true;
      match.exception = catch_slot;
    }
    emit(mir::Stmt{span, std::move(match)});
    set_terminator(mir::BranchTerminator{
        mir::Operand{types_.bool_type(), mir::Place{flag, {}}}, handlers[i],
        i + 1 < tests.size() ? tests[i + 1] : unmatched_entry});

    current_block_ = handlers[i];
    if (!unwind_exceptions_) {
      block(current_block_).stmts.push_back(
          mir::Stmt{span, mir::SetExceptionPendingStmt{false}});
    }
    mir::CatchBindStmt bind;
    bind.destination = MirLocalId{clause.binding.value()};
    bind.type = clause.type;
    bind.dynamic_binding = clause.dynamic_binding;
    if (unwind_exceptions_) {
      bind.from_unwind = true;
      bind.exception = catch_slot;
      // The raw capture keeps the runtime exception object for `throw;`.
      if (clause.value_binding.valid()) {
        bind.value_destination = MirLocalId{clause.value_binding.value()};
      }
    } else {
      if (clause.value_binding.valid()) {
        bind.value_destination = MirLocalId{clause.value_binding.value()};
      }
      if (clause.tag_binding.valid()) {
        bind.tag_destination = MirLocalId{clause.tag_binding.value()};
      }
    }
    emit(mir::Stmt{span, std::move(bind)});
    const bool block_body =
        std::holds_alternative<hir::HirBlock>(hir_.stmt(clause.body).data);
    // The handler body block owns one scope; every exit out of it emits `end_catch`.
    const std::size_t catch_depth =
        block_scopes_.size() + (block_body ? 1 : 0);
    if (unwind_exceptions_) {
      catch_scopes_.push_back(CatchScope{
          catch_depth, catch_slot,
          clause.binding.valid() ? MirLocalId{clause.binding.value()} : MirLocalId{}});
    }
    lower_stmt(hir_.stmt(clause.body));
    if (unwind_exceptions_) {
      if (!block_body && current_block_.valid()) {
        emit_catch_end(catch_depth, span);
      }
      forget_catch_end(catch_depth, catch_slot);
    }
    if (current_block_.valid()) {
      // The handler owns the caught reference; release it on normal completion so the
      // object is not kept alive until function teardown.
      if (clause.binding.valid()) {
        const TypeId binding_type =
            function_->locals[clause.binding.value()].type;
        if (managed_value(binding_type)) {
          mir::Place place{MirLocalId{clause.binding.value()}, {}};
          emit(mir::Stmt{span,
                         mir::ReleaseStmt{mir::Operand{binding_type, place}}});
          if (types_.is_variant(binding_type) ||
              types_.kind(binding_type) == TypeKind::Array) {
            mir::AssignStmt zero;
            zero.place = place;
            zero.rvalue = mir::ZeroRvalue{binding_type};
            zero.moves = true;
            emit(mir::Stmt{span, std::move(zero)});
          } else {
            emit(mir::Stmt{span, mir::ClearStmt{place, binding_type}});
          }
        }
      }
      set_terminator(mir::GotoTerminator{end_block});
    }
  }

  current_block_ = end_block;
}

void MirLowering::set_terminator(mir::Terminator terminator) {
  const bool unsafe = unsafe_depth_ > 0 || function_unsafe_;
  std::visit(
      [&](auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, mir::BranchTerminator> ||
                      std::is_same_v<T, mir::ReturnTerminator>) {
          value.unsafe = unsafe;
          if (!unsafe) return;
          value.has_safety_note = safety_note_depth_ > 0 || function_unsafe_;
          const mir::Operand* operand = nullptr;
          if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
            operand = &value.condition;
          } else {
            operand = &value.value;
          }
          if (const auto* place = std::get_if<mir::Place>(&operand->value);
              place != nullptr && has_pointer_projection(*place)) {
            value.unsafe_kind = mir::UnsafeKind::PointerAccess;
          }
        }
      },
      terminator);
  mir::BasicBlock& bb = block(current_block_);
  assert(!bb.terminator && "block already has a terminator");
  bb.terminator = std::move(terminator);
}
}  // namespace muc
