// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      out-of-line lowering for large expression categories
// not:       the expression dispatcher (mir_lower_expr.cpp)
// pass:      lower
// concept:   MIR expression categories

#include "mir/mir_lower.hpp"
#include "mir/mir_lower_detail.hpp"

#include <algorithm>
#include <cassert>
#include <functional>
#include <stdexcept>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>

namespace muc {

using namespace mir_lower_detail;

bool MirLowering::emit_hook_construct(const mir::Place& destination,
                                      const mir::Operand& source, TypeId type,
                                      bool is_move, Span span, bool allow_temp) {
  if (!types_.is_struct(type) && !types_.is_variant(type)) return false;
  const TypeId base = types_.unqualified(type);
  const auto& hooks = is_move ? hir_.move_constructors : hir_.copy_constructors;
  const auto hook = hooks.find(base.value());
  if (hook == hooks.end()) return false;
  const auto* place = std::get_if<mir::Place>(&source.value);
  if (place == nullptr) return false;
  // A whole temporary transfers its storage; only a borrowed place needs the copy/move
  // hook. A projected place is never a temporary value even when its root local is one
  // (for example `*p` lowers through a temporary pointer local).
  if (!allow_temp && place->projections.empty() && place->local.valid() &&
      place->local.value() < function_->locals.size() &&
      function_->locals[place->local.value()].is_temp) {
    return false;
  }
  mir::AssignStmt zero;
  zero.place = destination;
  zero.rvalue = mir::ZeroRvalue{type};
  emit(mir::Stmt{span, std::move(zero)});
  // Hooks take `this` and the source as `T*`. The address locals keep each place's own
  // (possibly const-qualified) pointer type and the call operands are retyped to the
  // unqualified pointer, like destructor_self.
  const TypeId pointer_type = types_.pointer_to(base);
  const TypeId self_pointer_type =
      types_.pointer_to(declared_place_type(*function_, destination));
  const MirLocalId self = new_temp(self_pointer_type);
  mir::AssignStmt self_address;
  self_address.place = mir::Place{self, {}};
  self_address.rvalue = mir::AddressRvalue{destination};
  emit(mir::Stmt{span, std::move(self_address)});
  const TypeId source_pointer_type =
      types_.pointer_to(declared_place_type(*function_, *place));
  const MirLocalId source_pointer = new_temp(source_pointer_type);
  mir::AssignStmt source_address;
  source_address.place = mir::Place{source_pointer, {}};
  source_address.rvalue = mir::AddressRvalue{*place};
  emit(mir::Stmt{span, std::move(source_address)});
  mir::CallStmt call;
  call.callee = hook->second;
  call.args.push_back(mir::Operand{pointer_type, mir::Place{self, {}}});
  call.args.push_back(mir::Operand{pointer_type, mir::Place{source_pointer, {}}});
  emit(mir::Stmt{span, std::move(call)});
  emit_exception_check();
  return true;
}

void MirLowering::emit_member_init(const mir::Place& destination, HirExprId source_id,
                                   Span span, bool fresh) {
  const hir::HirExpr& source_expr = hir_.expr(source_id);
  mir::Operand value = lower_expr(source_id);
  emit_member_store(destination, source_expr, std::move(value), span, fresh);
}

void MirLowering::emit_member_store(const mir::Place& destination,
                                    const hir::HirExpr& source_expr, mir::Operand value,
                                    Span span, bool fresh) {
  const bool moving = std::holds_alternative<hir::HirMove>(source_expr.data);
  const TypeId type = value.type;
  if (types_.is_struct(type) && contains_user_destructor(type)) {
    const auto* place = std::get_if<mir::Place>(&value.value);
    if (place != nullptr && place->projections.empty() && place->local.valid() &&
        place->local.value() < function_->locals.size() &&
        function_->locals[place->local.value()].is_temp) {
      // Mirrors local declaration initialization: a returned manual-lifecycle value moves
      // through the move hook; an in-place prvalue transfers its storage.
      if (std::holds_alternative<hir::HirCall>(source_expr.data) &&
          emit_hook_construct(destination, value, type, true, span,
                              /*allow_temp=*/true)) {
        return;
      }
      const mir::Place source = *place;
      const TypeId source_type = function_->locals[source.local.value()].type;
      mir::AssignStmt moved;
      moved.place = destination;
      moved.rvalue = mir::Operand{type, source};
      moved.moves = true;
      moved.fresh = fresh;
      emit(mir::Stmt{span, std::move(moved)});
      mir::AssignStmt zero;
      zero.place = source;
      zero.rvalue = mir::ZeroRvalue{source_type};
      emit(mir::Stmt{span, std::move(zero)});
      function_->locals[place->local.value()].is_transferred = true;
      return;
    }
  }
  // A variant with a managed or destructible payload is owned by its value: moving a
  // temporary into a member/element transfers the storage and leaves a zeroed source
  // shell (otherwise the source cleanup drops the payload the destination now owns).
  if (types_.is_variant(type) && release_needed(type)) {
    const auto* place = std::get_if<mir::Place>(&value.value);
    if (place != nullptr && place->projections.empty() && place->local.valid() &&
        place->local.value() < function_->locals.size() &&
        function_->locals[place->local.value()].is_temp) {
      const mir::Place source = *place;
      const TypeId source_type = function_->locals[source.local.value()].type;
      mir::AssignStmt moved;
      moved.place = destination;
      moved.rvalue = mir::Operand{type, source};
      moved.moves = true;
      moved.fresh = fresh;
      emit(mir::Stmt{span, std::move(moved)});
      mir::AssignStmt zero;
      zero.place = source;
      zero.rvalue = mir::ZeroRvalue{source_type};
      emit(mir::Stmt{span, std::move(zero)});
      function_->locals[source.local.value()].is_transferred = true;
      return;
    }
  }
  if (emit_hook_construct(destination, value, type, moving, span)) return;
  mir::AssignStmt store;
  store.place = destination;
  store.rvalue = std::move(value);
  store.fresh = fresh;
  emit(mir::Stmt{span, std::move(store)});
}

mir::Operand MirLowering::lower_expr_construct(const hir::HirExpr& expr,
                                              const hir::HirConstruct& data) {
  const hir::HirFunction& ctor_function = hir_.function(data.ctor);
  // A manual-lifecycle by-value parameter is constructed into a `$hook` temporary by the
  // caller and owned by the callee; transfer that temporary across the call so the caller
  // scope cleanup does not release it a second time.
  const auto transfer_hook_temp = [&](mir::Operand& operand,
                                      std::size_t arg_index,
                                      ArgumentTransfers& transfers) {
    if (arg_index + 1 >= ctor_function.params.size()) return;
    const hir::HirLocal& parameter =
        ctor_function.locals[ctor_function.params[arg_index + 1].value()];
    if (parameter.mode != hir::ParamMode::Value) return;
    const TypeId operand_base = types_.unqualified(operand.type);
    if (!types_.is_struct(operand_base) ||
        !contains_user_destructor(operand_base)) {
      return;
    }
    const auto* place = std::get_if<mir::Place>(&operand.value);
    if (place == nullptr || !place->projections.empty() || !place->local.valid() ||
        place->local.value() >= function_->locals.size()) {
      return;
    }
    const std::uint32_t id = place->local.value();
    const InternedString local_name = function_->locals[id].name;
    const std::string_view temp_name =
        local_name.valid() ? interner_.view(local_name) : std::string_view{};
    const bool hook_temp =
        temp_name.rfind("$hook", 0) == 0 || temp_name.rfind("$mhook", 0) == 0;
    if (!function_->locals[id].is_temp && !hook_temp) return;
    transfer_argument_temporary(transfers, *place, function_->locals[id].type);
  };
  if (types_.is_class(expr.type)) {
    // Evaluate the arguments first: an argument that throws must not leak the
    // object that has not been allocated yet.
    std::vector<mir::Operand> args;
    args.reserve(data.args.size() + 1);
    ArgumentTransfers transfers;
    std::vector<mir::Operand> retain_before_call;
    for (std::size_t index = 0; index < data.args.size(); ++index) {
      HirExprId arg = data.args[index];
      // The implicit `this` is the constructor's first parameter.
      const hir::HirLocal* parameter =
          index + 1 < ctor_function.params.size()
              ? &ctor_function.locals[ctor_function.params[index + 1].value()]
              : nullptr;
      if (const auto* move = std::get_if<hir::HirMove>(&hir_.expr(arg).data)) {
        TypeId source_type = types_.error_type();
        mir::Place source = lower_place(move->place, &source_type, expr.span);
        args.push_back(mir::Operand{hir_.expr(arg).type, source});
        transfers.sources.emplace_back(std::move(source), source_type);
      } else {
        mir::Operand operand = lower_expr(arg);
        transfer_hook_temp(operand, index, transfers);
        if (prepare_owned_aggregate_argument(parameter, operand, transfers)) {
          retain_before_call.push_back(
              mir::Operand{operand.type, *std::get_if<mir::Place>(&operand.value)});
        }
        args.push_back(std::move(operand));
      }
    }
    const MirLocalId destination = new_temp(expr.type);
    // A constructed object used as a temporary is released at the end of the
    // statement; storing it elsewhere leaves a retained reference.
    function_->locals[destination.value()].block_scoped = true;
    mir::AllocateStmt allocate;
    allocate.destination = destination;
    allocate.bytes = (types_.info(expr.type).object_bits + 7) / 8;
    allocate.oom_fail = emit_raise(types_.out_of_memory_exception_type(), expr.span, "out of memory");
    emit(mir::Stmt{expr.span, std::move(allocate)});
    // The allocation succeeded: from here the temporary owns the object and must be
    // released on any later unwind. Failure above must not release the unowned slot.
    statement_temps_.push_back(destination);

    constructing_temps_.push_back(destination);
    args.insert(args.begin(), copy_of(destination, expr.type));
    for (const mir::Operand& value : retain_before_call) {
      // The constructor owns its by-value aggregates and releases them on every exit.
      emit(mir::Stmt{expr.span, mir::RetainStmt{value}});
    }
    commit_argument_transfers(transfers);

    mir::CallStmt call;
    call.callee = data.ctor;
    call.args = std::move(args);
    block(current_block_).stmts.push_back(
        mir::Stmt{expr.span, std::move(call)});
    // The constructor threw: the object is not constructed, so do not run its
    // destructor, but the allocating `new` still owns the memory (S07.3.R02).
    emit_exception_check(destination);
    constructing_temps_.pop_back();
    for (auto& [source, source_type] : transfers.sources) {
      mir::AssignStmt clear;
      clear.place = std::move(source);
      clear.rvalue = mir::ZeroRvalue{source_type};
      emit(mir::Stmt{expr.span, std::move(clear)});
    }
    return copy_of(destination, expr.type);
  }
  const MirLocalId destination = new_temp(expr.type);
  mir::AssignStmt zero;
  zero.place = mir::Place{destination, {}};
  zero.rvalue = mir::ZeroRvalue{expr.type};
  emit(mir::Stmt{expr.span, std::move(zero)});

  const TypeId pointer_type = types_.pointer_to(expr.type);
  const MirLocalId this_pointer = new_temp(pointer_type);
  mir::AssignStmt address;
  address.place = mir::Place{this_pointer, {}};
  address.rvalue = mir::AddressRvalue{mir::Place{destination, {}}};
  emit(mir::Stmt{expr.span, std::move(address)});

  std::vector<mir::Operand> args;
  args.reserve(data.args.size() + 1);
  args.push_back(copy_of(this_pointer, pointer_type));
  ArgumentTransfers transfers;
  std::vector<mir::Operand> retain_before_call;
  for (std::size_t index = 0; index < data.args.size(); ++index) {
    HirExprId arg = data.args[index];
    // The implicit `this` is the constructor's first parameter.
    const hir::HirLocal* parameter =
        index + 1 < ctor_function.params.size()
            ? &ctor_function.locals[ctor_function.params[index + 1].value()]
            : nullptr;
    if (const auto* move = std::get_if<hir::HirMove>(&hir_.expr(arg).data)) {
      TypeId source_type = types_.error_type();
      mir::Place source = lower_place(move->place, &source_type, expr.span);
      args.push_back(mir::Operand{hir_.expr(arg).type, source});
      transfers.sources.emplace_back(std::move(source), source_type);
    } else {
      mir::Operand operand = lower_expr(arg);
      transfer_hook_temp(operand, index, transfers);
      if (prepare_owned_aggregate_argument(parameter, operand, transfers)) {
        retain_before_call.push_back(
            mir::Operand{operand.type, *std::get_if<mir::Place>(&operand.value)});
      }
      args.push_back(std::move(operand));
    }
  }
  for (const mir::Operand& value : retain_before_call) {
    // The constructor owns its by-value aggregates and releases them on every exit.
    emit(mir::Stmt{expr.span, mir::RetainStmt{value}});
  }
  commit_argument_transfers(transfers);

  mir::CallStmt call;
  call.callee = data.ctor;
  call.args = std::move(args);
  emit(mir::Stmt{expr.span, std::move(call)});
  // The constructed value is a statement temporary once the constructor returned: a
  // throw while evaluating later arguments (or a later statement cleanup) must destroy
  // it, and a by-value handoff to a callee transfers it (commit_argument_transfers
  // removes it from the temp list and marks it transferred).
  if (release_needed(expr.type) || contains_user_destructor(expr.type)) {
    statement_temps_.push_back(destination);
  }
  for (auto& [source, source_type] : transfers.sources) {
    mir::AssignStmt clear;
    clear.place = std::move(source);
    clear.rvalue = mir::ZeroRvalue{source_type};
    emit(mir::Stmt{expr.span, std::move(clear)});
  }
  return copy_of(destination, expr.type);
}

mir::Operand MirLowering::lower_expr_new_array(const hir::HirExpr& expr,
                                              const hir::HirNewArray& data) {
  const MirLocalId destination = new_temp(expr.type);
  mir::NewArrayStmt allocate;
  allocate.element = data.element;
  allocate.length = lower_expr(data.length);
  allocate.leaf = data.leaf;
  allocate.static_count = data.static_count;
  allocate.destination = destination;
  allocate.arithmetic_fail = emit_raise(types_.arithmetic_exception_type(), expr.span, "integer arithmetic check failed");
  allocate.oom_fail = emit_raise(types_.out_of_memory_exception_type(), expr.span, "out of memory");
  const mir::Operand element_count = allocate.length;
  emit(mir::Stmt{expr.span, std::move(allocate)});
  // The fresh array handle is a temporary, like a constructed class temporary: consumers
  // that retain it into a field or slot leave this reference to the statement end, and a
  // declaration that transfers it clears the slot first.
  function_->locals[destination.value()].block_scoped = true;
  statement_temps_.push_back(destination);
  const auto emit_set_length = [&](mir::Operand length_operand) {
    mir::SetArrayLengthStmt set;
    set.array = mir::Operand{expr.type, mir::Place{destination, {}}};
    set.length = std::move(length_operand);
    emit(mir::Stmt{expr.span, std::move(set)});
  };
  if (data.leaf_ctor.valid() && element_count.type.valid()) {
    // While leaf constructors run, expose only the constructed prefix: an unwinding array
    // temporary then drops exactly the elements that completed.
    emit_set_length(mir::Operand{types_.isize_type(), mir::IntConstant{0}});
    // Construct every leaf (`outer length × static element count`) in place.
    const MirLocalId total = new_temp(types_.isize_type());
    mir::AssignStmt total_init;
    total_init.place = mir::Place{total, {}};
    if (data.static_count == 1) {
      total_init.rvalue = element_count;
    } else {
      total_init.rvalue = mir::BinaryRvalue{
          BinaryOp::Multiply, element_count,
          mir::Operand{types_.isize_type(),
                       mir::IntConstant{static_cast<std::uint64_t>(
                           data.static_count)}}};
    }
    emit(mir::Stmt{expr.span, std::move(total_init)});
    const MirLocalId index = new_temp(types_.isize_type());
    mir::AssignStmt index_init;
    index_init.place = mir::Place{index, {}};
    index_init.rvalue = mir::Operand{types_.isize_type(), mir::IntConstant{0}};
    emit(mir::Stmt{expr.span, std::move(index_init)});
    const BlockId header = new_block();
    const BlockId body = new_block();
    const BlockId done = new_block();
    set_terminator(mir::GotoTerminator{header});
    current_block_ = header;
    const MirLocalId keep = new_temp(types_.bool_type());
    mir::AssignStmt test;
    test.place = mir::Place{keep, {}};
    test.rvalue = mir::BinaryRvalue{
        BinaryOp::Less,
        mir::Operand{types_.isize_type(), mir::Place{index, {}}},
        mir::Operand{types_.isize_type(), mir::Place{total, {}}}};
    emit(mir::Stmt{expr.span, std::move(test)});
    mir::BranchTerminator branch;
    branch.condition = mir::Operand{types_.bool_type(), mir::Place{keep, {}}};
    branch.then_block = body;
    branch.else_block = done;
    set_terminator(std::move(branch));
    current_block_ = body;
    const TypeId pointer_type = types_.pointer_to(data.leaf);
    const MirLocalId address = new_temp(pointer_type);
    mir::ArrayElementAddressStmt address_stmt;
    address_stmt.array = mir::Operand{expr.type, mir::Place{destination, {}}};
    address_stmt.index =
        mir::Operand{types_.isize_type(), mir::Place{index, {}}};
    address_stmt.element = data.leaf;
    address_stmt.destination = address;
    emit(mir::Stmt{expr.span, std::move(address_stmt)});
    mir::CallStmt construct;
    construct.callee = data.leaf_ctor;
    construct.args.push_back(
        mir::Operand{pointer_type, mir::Place{address, {}}});
    emit(mir::Stmt{expr.span, std::move(construct)});
    emit_exception_check();
    const MirLocalId next = new_temp(types_.isize_type());
    mir::AssignStmt increment;
    increment.place = mir::Place{next, {}};
    increment.rvalue = mir::BinaryRvalue{
        BinaryOp::Add,
        mir::Operand{types_.isize_type(), mir::Place{index, {}}},
        mir::Operand{types_.isize_type(), mir::IntConstant{1}}};
    emit(mir::Stmt{expr.span, std::move(increment)});
    mir::AssignStmt store_index;
    store_index.place = mir::Place{index, {}};
    store_index.rvalue =
        mir::Operand{types_.isize_type(), mir::Place{next, {}}};
    emit(mir::Stmt{expr.span, std::move(store_index)});
    if (data.static_count == 1) {
      emit_set_length(mir::Operand{types_.isize_type(), mir::Place{next, {}}});
    }
    set_terminator(mir::GotoTerminator{header});
    current_block_ = done;
    emit_set_length(element_count);
  }
  return copy_of(destination, expr.type);
}

mir::Operand MirLowering::lower_expr_question(const hir::HirExpr& expr,
                                              const hir::HirQuestion& data) {
  mir::Operand value = lower_expr(data.value);
  const TypeId variant_type = value.type;
  const auto* value_place = std::get_if<mir::Place>(&value.value);
  const bool value_is_temp =
      value_place != nullptr && value_place->projections.empty() &&
      value_place->local.valid() &&
      value_place->local.value() < function_->locals.size() &&
      function_->locals[value_place->local.value()].is_temp;
  const bool owns_scrutinee = release_needed(variant_type);

  // The scrutinee becomes an owned temporary `temp` whose payload can be moved out:
  //  - a fresh temporary (constructor / call result) is adopted: its storage is ours and
  //    its own statement cleanup is suppressed;
  //  - an explicit `move` transfers the storage and zeroes the source shell;
  //  - an lvalue is copied through the variant copy constructor, or retained + bit copied
  //    when only handle-like payloads need lifecycle. Copying the raw bytes would leave
  //    the source and the extracted payload owning the same storage (double free).
  // `temp` is released after the extraction so both sides stay balanced.
  MirLocalId temp{};
  bool temp_owned = false;
  if (value_is_temp) {
    temp = value_place->local;
    const std::uint32_t id = temp.value();
    statement_temps_.erase(
        std::remove_if(statement_temps_.begin(), statement_temps_.end(),
                       [id](MirLocalId candidate) { return candidate.value() == id; }),
        statement_temps_.end());
    function_->locals[id].is_transferred = true;
    temp_owned = owns_scrutinee;
  } else if (data.moves && value_place != nullptr) {
    const mir::Place source = *value_place;
    temp = new_temp(variant_type);
    mir::AssignStmt moved;
    moved.place = mir::Place{temp, {}};
    moved.rvalue = std::move(value);
    moved.moves = true;
    moved.fresh = true;
    emit(mir::Stmt{expr.span, std::move(moved)});
    mir::AssignStmt zero_source;
    zero_source.place = source;
    zero_source.rvalue = mir::ZeroRvalue{function_->locals[source.local.value()].type};
    zero_source.moves = true;
    emit(mir::Stmt{expr.span, std::move(zero_source)});
    temp_owned = owns_scrutinee;
  } else {
    temp = new_temp(variant_type);
    if (!emit_hook_construct(mir::Place{temp, {}}, value, variant_type, /*is_move=*/false,
                             expr.span, /*allow_temp=*/true)) {
      // A managed destination is retained by the ordinary assignment rewrite; only a
      // destructor-driven variant (not `managed_value`) needs the retain emitted here.
      if (owns_scrutinee && value_place != nullptr && !managed_value(variant_type)) {
        emit(mir::Stmt{expr.span, mir::RetainStmt{value}});
      }
      mir::AssignStmt copy;
      copy.place = mir::Place{temp, {}};
      copy.rvalue = std::move(value);
      copy.fresh = true;
      emit(mir::Stmt{expr.span, std::move(copy)});
    }
    temp_owned = owns_scrutinee;
  }
  const auto release_scrutinee = [&]() {
    if (!temp_owned) return;
    // The active payload was moved out (moved-from) or zeroed; release drops that harmless
    // remainder, then the shell is zeroed so no later cleanup can touch it again.
    emit(mir::Stmt{expr.span,
                   mir::ReleaseStmt{mir::Operand{variant_type, mir::Place{temp, {}}}}});
    mir::AssignStmt zero_temp;
    zero_temp.place = mir::Place{temp, {}};
    zero_temp.rvalue = mir::ZeroRvalue{variant_type};
    zero_temp.moves = true;
    emit(mir::Stmt{expr.span, std::move(zero_temp)});
  };

  const MirLocalId tag = new_temp(types_.int_type());
  mir::AssignStmt read_tag;
  read_tag.place = mir::Place{tag, {}};
  read_tag.rvalue = mir::Operand{
      types_.int_type(),
      mir::Place{temp,
                 {mir::Projection{mir::Projection::Kind::VariantTag,
                                  MirLocalId{}, 0, 0}}}};
  emit(mir::Stmt{expr.span, std::move(read_tag)});

  const MirLocalId success = new_temp(types_.bool_type());
  const std::uint32_t success_alt = data.is_option ? 1u : 0u;
  const std::uint32_t failure_alt = data.is_option ? 0u : 1u;
  mir::AssignStmt compare;
  compare.place = mir::Place{success, {}};
  compare.rvalue = mir::BinaryRvalue{
      BinaryOp::Equal, mir::Operand{types_.int_type(), mir::Place{tag, {}}},
      mir::Operand{types_.int_type(), mir::IntConstant{success_alt}}};
  emit(mir::Stmt{expr.span, std::move(compare)});

  const BlockId success_block = new_block();
  const BlockId fail_block = new_block();
  const BlockId cont_block = new_block();
  set_terminator(mir::BranchTerminator{
      mir::Operand{types_.bool_type(), mir::Place{success, {}}}, success_block,
      fail_block});

  // Moves one payload slot out of `temp` into `destination`: through the payload's move
  // constructor when it has one (leaves a destructible moved-from slot), otherwise a bit
  // copy that zeroes the source slot.
  const auto move_payload_out = [&](mir::Place destination, TypeId payload_type,
                                    std::uint32_t alt) {
    const TypeId payload_base = types_.unqualified(payload_type);
    const mir::Place source_slot{
        temp, {mir::Projection{mir::Projection::Kind::VariantPayload, MirLocalId{}, alt,
                               0}}};
    if (const auto hook = hir_.move_constructors.find(payload_base.value());
        hook != hir_.move_constructors.end()) {
      const TypeId pointer_type = types_.pointer_to(payload_base);
      const MirLocalId self = new_temp(pointer_type);
      mir::AssignStmt self_address;
      self_address.place = mir::Place{self, {}};
      self_address.rvalue = mir::AddressRvalue{destination};
      emit(mir::Stmt{expr.span, std::move(self_address)});
      const MirLocalId from = new_temp(pointer_type);
      mir::AssignStmt from_address;
      from_address.place = mir::Place{from, {}};
      from_address.rvalue = mir::AddressRvalue{source_slot};
      emit(mir::Stmt{expr.span, std::move(from_address)});
      mir::CallStmt call;
      call.callee = hook->second;
      call.args.push_back(mir::Operand{pointer_type, mir::Place{self, {}}});
      call.args.push_back(mir::Operand{pointer_type, mir::Place{from, {}}});
      block(current_block_).stmts.push_back(mir::Stmt{expr.span, std::move(call)});
      emit_exception_check();
      return;
    }
    mir::AssignStmt extract;
    extract.place = destination;
    extract.rvalue = mir::Operand{payload_type, source_slot};
    extract.moves = true;
    emit(mir::Stmt{expr.span, std::move(extract)});
    mir::AssignStmt zero_slot;
    zero_slot.place = source_slot;
    zero_slot.rvalue = mir::ZeroRvalue{payload_type};
    zero_slot.moves = true;
    emit(mir::Stmt{expr.span, std::move(zero_slot)});
  };

  current_block_ = success_block;
  const MirLocalId result = new_temp(expr.type);
  {
    mir::AssignStmt zero;
    zero.place = mir::Place{result, {}};
    zero.rvalue = mir::ZeroRvalue{expr.type};
    zero.fresh = true;
    emit(mir::Stmt{expr.span, std::move(zero)});
  }
  move_payload_out(mir::Place{result, {}}, expr.type, success_alt);
  release_scrutinee();
  set_terminator(mir::GotoTerminator{cont_block});

  current_block_ = fail_block;
  const MirLocalId fallback = new_temp(function_->return_type);
  mir::AssignStmt zero;
  zero.place = mir::Place{fallback, {}};
  zero.rvalue = mir::ZeroRvalue{function_->return_type};
  emit(mir::Stmt{expr.span, std::move(zero)});
  mir::AssignStmt set_tag;
  set_tag.place = mir::Place{fallback,
                             {mir::Projection{mir::Projection::Kind::VariantTag,
                                              MirLocalId{}, 0, 0}}};
  set_tag.rvalue =
      mir::Operand{types_.int_type(), mir::IntConstant{failure_alt}};
  emit(mir::Stmt{expr.span, std::move(set_tag)});
  if (!data.is_option) {
    // Return the error payload unchanged: move it out of the owned scrutinee copy.
    const mir::Place error_destination{
        fallback,
        {mir::Projection{mir::Projection::Kind::VariantPayload,
                         MirLocalId{}, failure_alt, 0}}};
    move_payload_out(error_destination,
                     types_.info(function_->return_type).alternatives[failure_alt].payload[0],
                     failure_alt);
  }
  release_scrutinee();
  mir::ReturnTerminator ret;
  ret.has_value = true;
  ret.value = mir::Operand{function_->return_type,
                           mir::Place{fallback, {}}};
  set_terminator(std::move(ret));
  current_block_ = BlockId{};

  current_block_ = cont_block;
  return copy_of(result, expr.type);
}

mir::Operand MirLowering::lower_expr_call(const hir::HirExpr& expr,
                                              const hir::HirCall& data) {
  std::vector<mir::Operand> args;
  args.reserve(data.args.size());
  ArgumentTransfers transfers;
  const hir::HirFunction& callee_function = hir_.function(data.callee);
  const auto transfer_by_value_temp = [&](mir::Operand& operand, std::size_t index) {
    if (index >= callee_function.params.size()) return;
    const hir::HirLocal& parameter =
        callee_function.locals[callee_function.params[index].value()];
    const bool by_value = parameter.mode == hir::ParamMode::Value;
    if (!by_value ||
        types_.unqualified(operand.type) != types_.unqualified(parameter.type)) {
      return;
    }
    const TypeId operand_base = types_.unqualified(operand.type);
    if (!types_.is_struct(operand_base) ||
        !contains_user_destructor(operand_base)) {
      return;
    }
    const auto* place = std::get_if<mir::Place>(&operand.value);
    if (place == nullptr || !place->projections.empty() || !place->local.valid() ||
        place->local.value() >= function_->locals.size()) {
      return;
    }
    if (!function_->locals[place->local.value()].is_temp) return;
    // The callee owns its by-value manual-lifecycle parameter and drops it at its
    // return; hand the temporary over (zeroed after the call) instead of releasing
    // the caller's copy as well.
    transfer_argument_temporary(transfers, *place,
                                function_->locals[place->local.value()].type);
  };
  std::vector<mir::Operand> retain_before_call;
  for (std::size_t index = 0; index < data.args.size(); ++index) {
    HirExprId arg = data.args[index];
    const hir::HirLocal* parameter = nullptr;
    if (index < callee_function.params.size()) {
      parameter = &callee_function.locals[callee_function.params[index].value()];
    }
    // A by-value aggregate with managed leaves is owned by the callee: the call site
    // hands over an owned copy (retain for an lvalue, transfer for a temporary) and the
    // callee releases it on every exit. Manual-lifecycle structs keep their copy-hook
    // temporaries (transfer_by_value_temp).
    const auto take_ownership = [&](mir::Operand& operand) {
      if (prepare_owned_aggregate_argument(parameter, operand, transfers)) {
        retain_before_call.push_back(
            mir::Operand{operand.type, *std::get_if<mir::Place>(&operand.value)});
      }
    };
    if (const auto* move = std::get_if<hir::HirMove>(&hir_.expr(arg).data)) {
      TypeId source_type = types_.error_type();
      mir::Place source = lower_place(move->place, &source_type, expr.span);
      args.push_back(mir::Operand{hir_.expr(arg).type, source});
      transfers.sources.emplace_back(std::move(source), source_type);
    } else if (const auto* read =
                   std::get_if<hir::HirPlaceRead>(&hir_.expr(arg).data);
               read != nullptr && read->place.projections.empty() &&
               read->place.local.valid() &&
               read->place.local.value() < function_->locals.size() &&
               (types_.is_struct(hir_.expr(arg).type) ||
                types_.is_variant(hir_.expr(arg).type) ||
                types_.kind(hir_.expr(arg).type) == TypeKind::Array)) {
      const InternedString local_name =
          function_->locals[read->place.local.value()].name;
      const std::string_view temp_name =
          local_name.valid() ? interner_.view(local_name) : std::string_view{};
      const bool move_temp =
          temp_name.rfind("$mhook", 0) == 0 ||
          temp_name.rfind("$hook", 0) == 0;
      if (move_temp) {
        // A move-only compiler temporary is consumed by the call; the callee owns the
        // by-value parameter and drops it, so the caller must not also destroy it.
        TypeId source_type = types_.error_type();
        mir::Place source = lower_place(read->place, &source_type, expr.span);
        args.push_back(mir::Operand{hir_.expr(arg).type, source});
        transfer_argument_temporary(transfers, source, source_type);
      } else {
        mir::Operand operand = lower_expr(arg);
        take_ownership(operand);
        transfer_by_value_temp(operand, index);
        args.push_back(std::move(operand));
      }
    } else {
      mir::Operand operand = lower_expr(arg);
      take_ownership(operand);
      transfer_by_value_temp(operand, index);
      args.push_back(std::move(operand));
    }
  }
  const auto clear_move_sources = [&]() {
    for (auto& [source, source_type] : transfers.sources) {
      if (types_.kind(source_type) == TypeKind::Array &&
          contains_user_destructor(source_type) && source.projections.empty() &&
          source.local.valid()) {
        // The callee owns the by-value array now; its zeroed source must not run the
        // element destructors again from the caller's scope cleanup.
        function_->locals[source.local.value()].is_transferred = true;
      }
      mir::AssignStmt clear;
      clear.place = std::move(source);
      clear.rvalue = mir::ZeroRvalue{source_type};
      emit(mir::Stmt{expr.span, std::move(clear)});
    }
  };
  if (null_checks_ && hir_.function(data.callee).is_class_method &&
      !args.empty() && types_.is_class(args.front().type)) {
    mir::CheckNullStmt null_check;
    null_check.pointer = args.front();
    null_check.fail = emit_raise(types_.null_reference_exception_type(), expr.span, "null reference");
    emit(mir::Stmt{expr.span, std::move(null_check)});
  }

  for (const mir::Operand& value : retain_before_call) {
    // The callee releases its owned by-value aggregate on every exit; this retained
    // reference is the caller's copy handed over. Emitted after argument evaluation and
    // the null check so a failed call never strands the extra reference.
    emit(mir::Stmt{expr.span, mir::RetainStmt{value}});
  }
  commit_argument_transfers(transfers);

  mir::CallStmt call;
  call.callee = data.callee;
  call.args = std::move(args);
  call.mem = mem_intrinsic(call.callee, call.args);
  if (types_.is_void(expr.type)) {
    emit(mir::Stmt{expr.span, std::move(call)});
    clear_move_sources();
    return void_operand(expr.type);
  }
  const MirLocalId destination = new_temp(expr.type);
  call.has_destination = true;
  call.destination = mir::Place{destination, {}};
  if (managed_value(expr.type)) {
    // A returned managed value used as a temporary is released at statement end; without
    // this the per-iteration value of a call inside a loop is only released at return.
    function_->locals[destination.value()].block_scoped = true;
    statement_temps_.push_back(destination);
  }
  emit(mir::Stmt{expr.span, std::move(call)});
  const TypeId result_base = types_.unqualified(expr.type);
  const bool aggregate_destructor =
      (types_.is_struct(result_base) || types_.is_variant(result_base) ||
       types_.kind(result_base) == TypeKind::Array) &&
      contains_user_destructor(expr.type);
  if (aggregate_destructor && !managed_value(expr.type)) {
    // A returned manual-lifecycle or destructible aggregate value is a temporary too:
    // drop it (user destructor / active payload / elements) at statement end.
    // Registration happens after the call so the exception edge never destroys a value
    // that was never constructed; the local is zero-initialized at entry, so a zeroed
    // shell is still safe to drop.
    function_->locals[destination.value()].block_scoped = true;
    statement_temps_.push_back(destination);
  }
  clear_move_sources();
  return copy_of(destination, expr.type);
}

mir::Operand MirLowering::lower_expr_weak_upgrade_option(const hir::HirExpr& expr,
                                              const hir::HirWeakUpgradeOption& data) {
  // Option alternatives are [None, Some]; Some carries the upgraded handle.
  const TypeId element = types_.info(expr.type).alternatives[1].payload[0];
  const MirLocalId upgraded = new_temp(element);
  mir::WeakUpgradeStmt upgrade;
  upgrade.destination = upgraded;
  upgrade.weak = lower_expr(data.value);
  upgrade.fail = BlockId{};
  upgrade.throwing = false;
  emit(mir::Stmt{expr.span, std::move(upgrade)});

  const MirLocalId destination = new_temp(expr.type);
  // The Option is an expression temporary: drop it at statement end.
  function_->locals[destination.value()].block_scoped = true;
  statement_temps_.push_back(destination);
  mir::AssignStmt zero;
  zero.place = mir::Place{destination, {}};
  zero.rvalue = mir::ZeroRvalue{expr.type};
  emit(mir::Stmt{expr.span, std::move(zero)});

  const MirLocalId is_null = new_temp(types_.bool_type());
  mir::AssignStmt compare;
  compare.place = mir::Place{is_null, {}};
  compare.rvalue = mir::BinaryRvalue{
      BinaryOp::Equal, mir::Operand{element, mir::Place{upgraded, {}}},
      mir::Operand{element, mir::NullConstant{}}};
  emit(mir::Stmt{expr.span, std::move(compare)});

  const BlockId none_block = new_block();
  const BlockId some_block = new_block();
  const BlockId join_block = new_block();
  mir::BranchTerminator branch;
  branch.condition = mir::Operand{types_.bool_type(), mir::Place{is_null, {}}};
  branch.then_block = none_block;
  branch.else_block = some_block;
  set_terminator(std::move(branch));

  current_block_ = none_block;
  {
    mir::AssignStmt tag;
    tag.place = mir::Place{
        destination,
        {mir::Projection{mir::Projection::Kind::VariantTag, MirLocalId{}, 0, 0}}};
    tag.rvalue = mir::Operand{types_.int_type(), mir::IntConstant{0}};
    emit(mir::Stmt{expr.span, std::move(tag)});
  }
  set_terminator(mir::GotoTerminator{join_block});

  current_block_ = some_block;
  {
    mir::AssignStmt tag;
    tag.place = mir::Place{
        destination,
        {mir::Projection{mir::Projection::Kind::VariantTag, MirLocalId{}, 1, 0}}};
    tag.rvalue = mir::Operand{types_.int_type(), mir::IntConstant{1}};
    emit(mir::Stmt{expr.span, std::move(tag)});
    mir::AssignStmt payload;
    payload.place = mir::Place{
        destination,
        {mir::Projection{mir::Projection::Kind::VariantPayload, MirLocalId{}, 1, 0}}};
    payload.rvalue = mir::Operand{element, mir::Place{upgraded, {}}};
    payload.moves = true;  // transfer the upgraded reference into the payload
    emit(mir::Stmt{expr.span, std::move(payload)});
    mir::ClearStmt clear;
    clear.place = mir::Place{upgraded, {}};
    clear.type = element;
    emit(mir::Stmt{expr.span, std::move(clear)});
  }
  set_terminator(mir::GotoTerminator{join_block});

  current_block_ = join_block;
  return copy_of(destination, expr.type);
}

mir::Operand MirLowering::lower_expr_binary(const hir::HirExpr& expr,
                                              const hir::HirBinary& data) {
  if (data.op == BinaryOp::LogicalAnd || data.op == BinaryOp::LogicalOr) {
    mir::Operand lhs = lower_expr(data.lhs);
    const MirLocalId destination = new_temp(expr.type);
    const BlockId rhs_block = new_block();
    const BlockId short_block = new_block();
    const BlockId join_block = new_block();

    mir::BranchTerminator branch;
    branch.condition = std::move(lhs);
    branch.then_block = data.op == BinaryOp::LogicalAnd ? rhs_block : short_block;
    branch.else_block = data.op == BinaryOp::LogicalAnd ? short_block : rhs_block;
    set_terminator(std::move(branch));

    current_block_ = short_block;
    emit(mir::Stmt{expr.span,
                   mir::AssignStmt{mir::Place{destination, {}},
                                   mir::Operand{expr.type,
                                                mir::BoolConstant{data.op ==
                                                                  BinaryOp::LogicalOr}}}});
    set_terminator(mir::GotoTerminator{join_block});

    current_block_ = rhs_block;
    const std::size_t rhs_temp_mark = statement_temps_.size();
    mir::Operand rhs = lower_expr(data.rhs);
    emit(mir::Stmt{expr.span,
                   mir::AssignStmt{mir::Place{destination, {}}, std::move(rhs)}});
    // Temporaries created while lowering the right operand only exist on this branch;
    // release them here so the skip path never touches uninitialized locals.
    emit_statement_temp_releases(rhs_temp_mark, expr.span);
    set_terminator(mir::GotoTerminator{join_block});

    current_block_ = join_block;
    return copy_of(destination, expr.type);
  }

  mir::Operand lhs = lower_expr(data.lhs);
  mir::Operand rhs = lower_expr(data.rhs);
  if (types_.is_integer(expr.type)) {
    const bool signed_type = types_.is_signed_integer(expr.type);
    const bool always_checked =
        data.op == BinaryOp::Divide || data.op == BinaryOp::Remainder;
    const bool debug_checked =
        data.op == BinaryOp::ShiftLeft || data.op == BinaryOp::ShiftRight ||
        (signed_type && (data.op == BinaryOp::Add ||
                         data.op == BinaryOp::Subtract ||
                         data.op == BinaryOp::Multiply));
    const bool checked = always_checked || (overflow_checks_ && debug_checked);
    const bool pointer_operands =
        types_.is_pointer(lhs.type) && types_.is_pointer(rhs.type);
    if (checked && !pointer_operands) {
      mir::CheckArithmeticStmt check;
      check.op = data.op;
      check.lhs = lhs;
      check.rhs = rhs;
      const char* message = "signed integer overflow";
      if (data.op == BinaryOp::Divide || data.op == BinaryOp::Remainder) {
        message = "integer division by zero or signed overflow";
      } else if (data.op == BinaryOp::ShiftLeft || data.op == BinaryOp::ShiftRight) {
        message = "invalid shift count";
      } else if (data.op == BinaryOp::Add) {
        message = "signed integer overflow in addition";
      } else if (data.op == BinaryOp::Subtract) {
        message = "signed integer overflow in subtraction";
      } else if (data.op == BinaryOp::Multiply) {
        message = "signed integer overflow in multiplication";
      }
      check.fail = emit_raise(types_.arithmetic_exception_type(), expr.span, message);
      if (data.op == BinaryOp::ShiftLeft && signed_type) {
        // A valid count whose signed result overflows is reported separately from an
        // out-of-range count ("invalid shift count").
        check.overflow_fail = emit_raise(types_.arithmetic_exception_type(), expr.span,
                                         "signed shift overflow");
      }
      emit(mir::Stmt{expr.span, std::move(check)});
    }
  }
  const MirLocalId destination = new_temp(expr.type);
  mir::AssignStmt assign;
  assign.place = mir::Place{destination, {}};
  assign.rvalue = mir::BinaryRvalue{data.op, std::move(lhs), std::move(rhs)};
  emit(mir::Stmt{expr.span, std::move(assign)});
  return copy_of(destination, expr.type);
}

mir::Operand MirLowering::lower_expr_conditional(const hir::HirExpr& expr,
                                              const hir::HirConditional& data) {
  mir::Operand condition = lower_expr(data.condition);
  const MirLocalId destination = new_temp(expr.type);
  const BlockId then_block = new_block();
  const BlockId else_block = new_block();
  const BlockId join_block = new_block();

  // The destination owns a lifecycle value on every branch: zero it up front so a branch's
  // managed assignment never releases an uninitialized shell, and register it as a
  // statement temporary so it is destroyed at the end of the full expression.
  const TypeId cond_base = types_.unqualified(expr.type);
  const bool aggregate_destructor =
      (types_.is_struct(cond_base) || types_.is_variant(cond_base) ||
       types_.kind(cond_base) == TypeKind::Array) &&
      contains_user_destructor(expr.type);
  const bool conditional_managed = managed_value(expr.type);
  if (conditional_managed || aggregate_destructor ||
      types_.is_variant(cond_base) ||
      (types_.is_struct(cond_base) && contains_user_destructor(cond_base)) ||
      types_.kind(cond_base) == TypeKind::Array) {
    mir::AssignStmt zero;
    zero.place = mir::Place{destination, {}};
    zero.rvalue = mir::ZeroRvalue{expr.type};
    emit(mir::Stmt{expr.span, std::move(zero)});
  }
  if (conditional_managed || (aggregate_destructor && !conditional_managed)) {
    function_->locals[destination.value()].block_scoped = true;
    statement_temps_.push_back(destination);
  }

  mir::BranchTerminator branch;
  branch.condition = std::move(condition);
  branch.then_block = then_block;
  branch.else_block = else_block;
  set_terminator(std::move(branch));

  // A struct with a user copy constructor cannot be bit-copied: an lvalue branch is
  // materialized through the copy hook; a fresh temporary transfers its bits. A
  // `move` branch runs the move hook (or transfers the storage and clears the source).
  const auto copy_hook = hir_.copy_constructors.find(expr.type.value());
  const bool hook_copy =
      (types_.is_struct(expr.type) || types_.is_variant(expr.type)) &&
      copy_hook != hir_.copy_constructors.end();
  const auto store_branch = [&](HirExprId branch_id, Span span) {
    mir::Operand value = lower_expr(branch_id);
    const bool moving =
        std::holds_alternative<hir::HirMove>(hir_.expr(branch_id).data);
    const auto* source = std::get_if<mir::Place>(&value.value);
    if (moving && source != nullptr) {
      const mir::Place source_place = *source;
      const TypeId value_base = types_.unqualified(expr.type);
      if ((types_.is_struct(value_base) || types_.is_variant(value_base)) &&
          emit_hook_construct(mir::Place{destination, {}}, value, expr.type,
                              /*is_move=*/true, span, /*allow_temp=*/true)) {
        return;
      }
      mir::AssignStmt moved;
      moved.place = mir::Place{destination, {}};
      moved.rvalue = std::move(value);
      moved.moves = true;
      emit(mir::Stmt{span, std::move(moved)});
      mir::AssignStmt zero;
      zero.place = source_place;
      zero.rvalue =
          mir::ZeroRvalue{function_->locals[source_place.local.value()].type};
      zero.moves = types_.is_variant(expr.type) ||
                   types_.kind(expr.type) == TypeKind::Array;
      emit(mir::Stmt{span, std::move(zero)});
      return;
    }
    const bool source_temp =
        source != nullptr && source->projections.empty() &&
        function_->locals[source->local.value()].is_temp;
    if (hook_copy && source != nullptr && !source_temp) {
      mir::AssignStmt zero;
      zero.place = mir::Place{destination, {}};
      zero.rvalue = mir::ZeroRvalue{expr.type};
      emit(mir::Stmt{span, std::move(zero)});
      const TypeId pointer_type = types_.pointer_to(expr.type);
      const MirLocalId self = new_temp(pointer_type);
      mir::AssignStmt address;
      address.place = mir::Place{self, {}};
      address.rvalue = mir::AddressRvalue{mir::Place{destination, {}}};
      emit(mir::Stmt{span, std::move(address)});
      const MirLocalId source_pointer = new_temp(pointer_type);
      mir::AssignStmt source_address;
      source_address.place = mir::Place{source_pointer, {}};
      source_address.rvalue = mir::AddressRvalue{*source};
      emit(mir::Stmt{span, std::move(source_address)});
      mir::CallStmt call;
      call.callee = copy_hook->second;
      call.args.push_back(
          mir::Operand{pointer_type, mir::Place{self, {}}});
      call.args.push_back(
          mir::Operand{pointer_type, mir::Place{source_pointer, {}}});
      block(current_block_).stmts.push_back(
          mir::Stmt{span, std::move(call)});
      emit_exception_check();
      return;
    }
    const TypeId cond_base = types_.unqualified(expr.type);
    const bool manual_struct =
        types_.is_struct(cond_base) && hir_.destructors.contains(cond_base.value());
    const mir::Place* transfer_source =
        (source_temp && source != nullptr && manual_struct) ? source : nullptr;
    const mir::Place source_copy = transfer_source != nullptr ? *transfer_source
                                                               : mir::Place{};
    emit(mir::Stmt{
        span, mir::AssignStmt{mir::Place{destination, {}}, std::move(value)}});
    if (transfer_source != nullptr) {
      // A temporary branch value transfers its storage into the result: zero the source
      // and mark it transferred so its statement-end cleanup does not destroy the moved
      // value as well.
      emit(mir::Stmt{span, mir::ClearStmt{source_copy, expr.type}});
      if (source_copy.local.valid() &&
          source_copy.local.value() < function_->locals.size()) {
        const std::uint32_t id = source_copy.local.value();
        function_->locals[id].is_transferred = true;
        statement_temps_.erase(
            std::remove_if(statement_temps_.begin(), statement_temps_.end(),
                           [id](MirLocalId candidate) { return candidate.value() == id; }),
            statement_temps_.end());
      }
    }
  };

  current_block_ = then_block;
  {
    const std::size_t branch_temp_mark = statement_temps_.size();
    store_branch(data.then_expr, expr.span);
    // Temporaries created while lowering a branch only exist on that branch.
    emit_statement_temp_releases(branch_temp_mark, expr.span);
  }
  set_terminator(mir::GotoTerminator{join_block});

  current_block_ = else_block;
  {
    const std::size_t branch_temp_mark = statement_temps_.size();
    store_branch(data.else_expr, expr.span);
    emit_statement_temp_releases(branch_temp_mark, expr.span);
  }
  set_terminator(mir::GotoTerminator{join_block});

  current_block_ = join_block;
  return copy_of(destination, expr.type);
}

}  // namespace muc
