// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      scope drops, constructor cleanup, and destructor protection
// not:       statement lowering
// pass:      lower
// concept:   MIR lowering

#include "mir/mir_lower.hpp"

#include <algorithm>
#include <cassert>
#include <functional>
#include <stdexcept>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>

namespace muc {

namespace {



}  // namespace

bool MirLowering::contains_user_destructor(TypeId type) const {
  if (!types_.valid(type)) return false;
  if (types_.is_const(type)) return contains_user_destructor(types_.unqualified(type));
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      if (hir_.destructors.contains(type.value())) return true;
      for (const StructField& field : types_.info(type).fields) {
        if (contains_user_destructor(field.type)) return true;
      }
      return false;
    }
    case TypeKind::Array: return contains_user_destructor(types_.info(type).element);
    case TypeKind::Variant: {
      for (const VariantAlt& alternative : types_.info(type).alternatives) {
        for (TypeId payload : alternative.payload) {
          if (contains_user_destructor(payload)) return true;
        }
      }
      return false;
    }
    default: return false;
  }
}

bool MirLowering::contains_nomove(TypeId type) const {
  if (!types_.valid(type)) return false;
  if (types_.is_const(type)) return contains_nomove(types_.unqualified(type));
  if (types_.info(type).is_nomove) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct:
    case TypeKind::Union: {
      for (const StructField& field : types_.info(type).fields) {
        if (contains_nomove(field.type)) return true;
      }
      return false;
    }
    case TypeKind::Array: return contains_nomove(types_.info(type).element);
    case TypeKind::Variant: {
      for (const VariantAlt& alternative : types_.info(type).alternatives) {
        for (TypeId payload : alternative.payload) {
          if (contains_nomove(payload)) return true;
        }
      }
      return false;
    }
    default: return false;
  }
}

bool MirLowering::release_needed(TypeId type) const {
  if (managed_value(type)) return true;
  // A static array or variant has no handle of its own, but its leaves may own destructors
  // (S07.4.R07.4: a variant destroys only its active payload).
  const TypeId base = types_.unqualified(type);
  if ((types_.kind(base) == TypeKind::Array || types_.kind(base) == TypeKind::Variant) &&
      contains_user_destructor(base)) {
    return true;
  }
  return false;
}

bool MirLowering::emit_struct_drop(MirLocalId local, Span span) {
  const TypeId type = types_.unqualified(function_->locals[local.value()].type);
  if (!types_.is_struct(type)) return false;
  if (!current_block_.valid() || block(current_block_).terminator) return false;
  // A struct with no user destructor still destroys its fields: recurse into fields that
  // have a user destructor (directly or nested). Managed fields without a destructor are
  // released by the recursive walk as well.
  if (!contains_user_destructor(type)) return false;
  const auto drop_place = [&](const auto& self, const mir::Place& place,
                              TypeId place_type) -> void {
    const TypeId base_type = types_.unqualified(place_type);
    if (types_.is_struct(base_type)) {
      const TypeInfo& info = types_.info(base_type);
      if (const auto dtor = hir_.destructors.find(base_type.value());
          dtor != hir_.destructors.end()) {
        mir::Operand self_operand = destructor_self(place, base_type, span);
        mir::CallStmt call;
        call.callee = dtor->second;
        call.args.push_back(std::move(self_operand));
        emitting_drop_ = true;
        emit(mir::Stmt{span, std::move(call)});
        if (!unwind_exceptions_ && !emitting_unwind_cleanup_) {
          // Destructors are implicitly noexcept: an escaping exception terminates. On a
          // pending failure path the flag already marks the exception being handled.
          emit(mir::Stmt{span, mir::UncaughtCheckStmt{}});
        }
        // Unwind mode: the destructor call gets a terminate landing pad (see emit()).
        emitting_drop_ = false;
      }
      for (std::size_t i = info.fields.size(); i-- > 0;) {
        const TypeId field_type = info.fields[i].type;
        mir::Place field_place = place;
        field_place.projections.push_back(mir::Projection{
            mir::Projection::Kind::Field, MirLocalId{},
            static_cast<std::uint32_t>(i)});
        if (types_.is_struct(types_.unqualified(field_type))) {
          if (this->contains_user_destructor(field_type)) {
            self(self, field_place, field_type);
          } else if (release_needed(field_type)) {
            // A managed struct field without its own destructor is released as a value.
            emit(mir::Stmt{span,
                           mir::ReleaseStmt{mir::Operand{field_type, field_place}}});
            emit(mir::Stmt{span, mir::ClearStmt{field_place, field_type}});
          }
        } else if (release_needed(field_type)) {
          emit(mir::Stmt{span,
                         mir::ReleaseStmt{mir::Operand{field_type, field_place}}});
          emit(mir::Stmt{span, mir::ClearStmt{field_place, field_type}});
        }
      }
      return;
    }
    if (release_needed(place_type)) {
      emit(mir::Stmt{span, mir::ReleaseStmt{mir::Operand{place_type, place}}});
      emit(mir::Stmt{span, mir::ClearStmt{place, place_type}});
    }
  };
  drop_place(drop_place, mir::Place{local, {}}, type);
  return true;
}

void MirLowering::emit_raw_drop(const mir::Place& place, TypeId type, Span span) {
  const TypeId base_type = types_.unqualified(type);
  if (types_.is_struct(base_type)) {
    const TypeInfo& info = types_.info(base_type);
    if (const auto dtor = hir_.destructors.find(base_type.value());
        dtor != hir_.destructors.end()) {
      mir::Operand self_operand = destructor_self(place, base_type, span);
      mir::CallStmt call;
      call.callee = dtor->second;
      call.args.push_back(std::move(self_operand));
      // Route through emit() rather than pushing the statement: the destructor is
      // implicitly noexcept (no pending check and no unwind edge; it terminates inside
      // itself if it throws), but the call keeps the common statement bookkeeping.
      const bool saved_drop = emitting_drop_;
      emitting_drop_ = true;
      emit(mir::Stmt{span, std::move(call)});
      emitting_drop_ = saved_drop;
    }
    for (std::size_t i = info.fields.size(); i-- > 0;) {
      const TypeId field_type = info.fields[i].type;
      mir::Place field_place = place;
      field_place.projections.push_back(mir::Projection{
          mir::Projection::Kind::Field, MirLocalId{}, static_cast<std::uint32_t>(i)});
      if (types_.is_struct(types_.unqualified(field_type))) {
        if (contains_user_destructor(field_type)) {
          emit_raw_drop(field_place, field_type, span);
        } else if (release_needed(field_type)) {
          // A managed struct field without its own destructor is released as a value.
          block(current_block_).stmts.push_back(
              mir::Stmt{span, mir::ReleaseStmt{mir::Operand{field_type, field_place}}});
          block(current_block_).stmts.push_back(
              mir::Stmt{span, mir::ClearStmt{field_place, field_type}});
        }
      } else if (release_needed(field_type)) {
        block(current_block_).stmts.push_back(
            mir::Stmt{span, mir::ReleaseStmt{mir::Operand{field_type, field_place}}});
        block(current_block_).stmts.push_back(
            mir::Stmt{span, mir::ClearStmt{field_place, field_type}});
      }
    }
    // Leave the storage zeroed so a second cleanup (delegating constructors) is a no-op.
    mir::AssignStmt zero;
    zero.place = place;
    zero.rvalue = mir::ZeroRvalue{type};
    block(current_block_).stmts.push_back(mir::Stmt{span, std::move(zero)});
    return;
  }
  if (release_needed(type)) {
    block(current_block_).stmts.push_back(
        mir::Stmt{span, mir::ReleaseStmt{mir::Operand{type, place}}});
    block(current_block_).stmts.push_back(mir::Stmt{span, mir::ClearStmt{place, type}});
  }
}

mir::Operand MirLowering::destructor_self(const mir::Place& place, TypeId base_type,
                                          Span span) {
  const TypeId pointer_type = types_.pointer_to(base_type);
  const TypeId address_type = types_.pointer_to(declared_place_type(*function_, place));
  const MirLocalId pointer = new_temp(address_type);
  mir::AssignStmt address;
  address.place = mir::Place{pointer, {}};
  address.rvalue = mir::AddressRvalue{place};
  emit(mir::Stmt{span, std::move(address)});
  // The hook mutates the object during destruction even when the source binding is const;
  // the operand view is retyped like any other const-compatible pointer conversion.
  return mir::Operand{pointer_type, mir::Place{pointer, {}}};
}

void MirLowering::emit_array_prefix_drop(MirLocalId local, TypeId type,
                                         MirLocalId count, Span span) {
  if (!current_block_.valid() || block(current_block_).terminator) return;
  const TypeId base = types_.unqualified(type);
  if (types_.kind(base) != TypeKind::Array) return;
  const TypeId element = types_.info(base).element;
  const std::uint64_t length = types_.info(base).length;
  const BlockId done = new_block();
  for (std::uint64_t i = 0; i < length; ++i) {
    const MirLocalId keep = new_temp(types_.bool_type());
    block(current_block_).stmts.push_back(
        mir::Stmt{span, mir::AssignStmt{
                            mir::Place{keep, {}},
                            mir::BinaryRvalue{
                                BinaryOp::Less,
                                mir::Operand{types_.isize_type(),
                                             mir::IntConstant{i}},
                                mir::Operand{types_.isize_type(),
                                             mir::Place{count, {}}}}}});
    const BlockId body = new_block();
    const BlockId next = (i + 1 == length) ? done : new_block();
    set_terminator(mir::BranchTerminator{
        mir::Operand{types_.bool_type(), mir::Place{keep, {}}}, body, next});
    current_block_ = body;
    const MirLocalId index = new_temp(types_.isize_type());
    block(current_block_).stmts.push_back(
        mir::Stmt{span, mir::AssignStmt{
                            mir::Place{index, {}},
                            mir::Operand{types_.isize_type(),
                                         mir::IntConstant{i}}}});
    mir::Place element_place{
        local, {mir::Projection{mir::Projection::Kind::Index, index}}};
    emit_raw_drop(element_place, element, span);
    set_terminator(mir::GotoTerminator{next});
    current_block_ = next;
  }
  block(current_block_).stmts.push_back(
      mir::Stmt{span, mir::ClearStmt{mir::Place{local, {}}, type}});
  block(current_block_).stmts.push_back(
      mir::Stmt{span, mir::AssignStmt{
                          mir::Place{count, {}},
                          mir::Operand{types_.isize_type(), mir::IntConstant{0}}}});
}

void MirLowering::fill_ctor_cleanup(const hir::HirFunction& function) {
  if (!ctor_cleanup_.valid()) return;
  const TypeId owner = function.constructor_owner;
  if (!types_.valid(owner) || function.params.empty()) return;
  current_block_ = ctor_cleanup_;
  const auto& info = types_.info(owner);
  const MirLocalId self{function.params.front().value()};
  const Span drop_span =
      function.body.valid() ? hir_.stmt(function.body).span : Span{};
  if (types_.is_variant(owner)) {
    // Only the slots whose copy completed are released; the rest may be zeroed or
    // partially constructed (S07.2.R04.3).
    for (std::size_t alt = info.alternatives.size(); alt-- > 0;) {
      const VariantAlt& alternative = info.alternatives[alt];
      for (std::size_t slot = alternative.payload.size(); slot-- > 0;) {
        const auto found = field_flags_.find(hir::payload_mark(
            static_cast<std::uint32_t>(alt), static_cast<std::uint32_t>(slot)));
        if (found == field_flags_.end()) continue;
        mir::Place payload_place{
            self,
            {mir::Projection{mir::Projection::Kind::Deref, MirLocalId{}, 0},
             mir::Projection{mir::Projection::Kind::VariantPayload, MirLocalId{},
                             static_cast<std::uint32_t>(alt),
                             static_cast<std::uint32_t>(slot)}}};
        const BlockId drop_block = new_block();
        const BlockId cont_block = new_block();
        set_terminator(mir::BranchTerminator{
            mir::Operand{types_.bool_type(), mir::Place{found->second, {}}}, drop_block,
            cont_block});
        current_block_ = drop_block;
        emit_raw_drop(payload_place, alternative.payload[slot], drop_span);
        set_terminator(mir::GotoTerminator{cont_block});
        current_block_ = cont_block;
      }
    }
    set_terminator(mir::GotoTerminator{function_unwind_});
    return;
  }
  if (types_.kind(owner) == TypeKind::Array) {
    const TypeId element = info.element;
    for (std::uint64_t i = info.length; i-- > 0;) {
      const auto found = field_flags_.find(
          hir::array_element_mark(static_cast<std::uint32_t>(i)));
      if (found == field_flags_.end()) continue;
      const MirLocalId index = new_temp(types_.isize_type());
      mir::AssignStmt store_index;
      store_index.place = mir::Place{index, {}};
      store_index.rvalue =
          mir::Operand{types_.isize_type(), mir::IntConstant{i}};
      block(current_block_).stmts.push_back(
          mir::Stmt{drop_span, std::move(store_index)});
      mir::Place element_place{
          self, {mir::Projection{mir::Projection::Kind::Deref, MirLocalId{}, 0},
                 mir::Projection{mir::Projection::Kind::Index, index}}};
      const BlockId drop_block = new_block();
      const BlockId cont_block = new_block();
      set_terminator(mir::BranchTerminator{
          mir::Operand{types_.bool_type(), mir::Place{found->second, {}}}, drop_block,
          cont_block});
      current_block_ = drop_block;
      emit_raw_drop(element_place, element, drop_span);
      set_terminator(mir::GotoTerminator{cont_block});
      current_block_ = cont_block;
    }
    set_terminator(mir::GotoTerminator{function_unwind_});
    return;
  }
  for (std::size_t i = info.fields.size(); i-- > 0;) {
    const TypeId field_type = info.fields[i].type;
    mir::Place field_place{
        self, {mir::Projection{mir::Projection::Kind::Deref, MirLocalId{}, 0},
               mir::Projection{mir::Projection::Kind::Field, MirLocalId{},
                               static_cast<std::uint32_t>(i)}}};
    if (types_.is_struct(field_type) && contains_user_destructor(field_type)) {
      const auto found = field_flags_.find(static_cast<std::uint32_t>(i));
      if (found == field_flags_.end()) continue;
      const BlockId drop_block = new_block();
      const BlockId cont_block = new_block();
      set_terminator(mir::BranchTerminator{
          mir::Operand{types_.bool_type(), mir::Place{found->second, {}}}, drop_block,
          cont_block});
      current_block_ = drop_block;
      emit_raw_drop(field_place, field_type, function.body.valid()
                                                 ? hir_.stmt(function.body).span
                                                 : Span{});
      set_terminator(mir::GotoTerminator{cont_block});
      current_block_ = cont_block;
      continue;
    }
    if (managed_value(field_type)) {
      const Span span = function.body.valid() ? hir_.stmt(function.body).span : Span{};
      block(current_block_).stmts.push_back(
          mir::Stmt{span, mir::ReleaseStmt{mir::Operand{field_type, field_place}}});
      block(current_block_).stmts.push_back(
          mir::Stmt{span, mir::ClearStmt{field_place, field_type}});
    }
  }
  set_terminator(mir::GotoTerminator{function_unwind_});
}

void MirLowering::emit_scope_drops(std::size_t stop_depth, Span span,
                                   bool include_top_level) {
  if (!current_block_.valid()) return;
  for (std::size_t depth = block_scopes_.size(); depth > stop_depth; --depth) {
    for (auto it = block_scopes_[depth - 1].rbegin();
         it != block_scopes_[depth - 1].rend(); ++it) {
      if (!it->valid() || it->value() >= function_->locals.size()) continue;
      if (function_->locals[it->value()].is_transferred) continue;
      if (function_->locals[it->value()].is_lock_guard) {
        const TypeId type = function_->locals[it->value()].type;
        mir::Place place{MirLocalId{it->value()}, {}};
        emit(mir::Stmt{span, mir::LockExitStmt{mir::Operand{type, place}}});
        mir::AssignStmt zero;
        zero.place = place;
        zero.rvalue = mir::ZeroRvalue{type};
        zero.moves = true;
        emit(mir::Stmt{span, std::move(zero)});
        continue;
      }
      if (include_top_level || it->value() >= top_level_locals_.size() ||
          !top_level_locals_[it->value()]) {
        if (pending_init_locals_.contains(it->value()) ||
            group_pending_locals_.contains(it->value())) {
          if (const auto count = array_init_counts_.find(it->value());
              count != array_init_counts_.end()) {
            emit_array_prefix_drop(MirLocalId{(*it).value()},
                                   function_->locals[it->value()].type,
                                   count->second, span);
          }
          continue;
        }
        // Values whose leaves own destructors must not be destroyed before their declaration
        // ran: unlike a handle they are not zero-initialized at entry, and destroying zeroed
        // elements would run destructors on unconstructed objects.
        {
          const TypeId type = function_->locals[it->value()].type;
          if ((types_.kind(type) == TypeKind::Array ||
               types_.kind(type) == TypeKind::Struct ||
               types_.kind(type) == TypeKind::Variant) &&
              contains_user_destructor(type) &&
              !initialized_locals_.contains(it->value())) {
            if (const auto count = array_init_counts_.find(it->value());
                count != array_init_counts_.end()) {
              emit_array_prefix_drop(MirLocalId{(*it).value()}, type, count->second, span);
            }
            continue;
          }
        }
        const TypeId type = function_->locals[it->value()].type;
        if (const auto count = array_init_counts_.find(it->value());
            count != array_init_counts_.end()) {
          emit_array_prefix_drop(MirLocalId{(*it).value()}, type, count->second, span);
          continue;
        }
        const bool dropped_fields = emit_struct_drop(MirLocalId{(*it).value()}, span);
        if (!dropped_fields && release_needed(type)) {
          mir::Place place{MirLocalId{it->value()}, {}};
          if (function_->locals[it->value()].is_borrow_guard) {
            emit(mir::Stmt{span, mir::BorrowReleaseStmt{mir::Operand{type, place}}});
          } else {
            emit(mir::Stmt{span, mir::ReleaseStmt{mir::Operand{type, place}}});
          }
          emit(mir::Stmt{span, mir::ClearStmt{place, type}});
        }
      }
    }
    // A catch handler whose binding lives in this scope releases the runtime exception here.
    emit_catch_end(depth, span);
  }
}

void MirLowering::emit_catch_end(std::size_t depth, Span span) {
  if (!current_block_.valid()) return;
  for (const CatchScope& scope : catch_scopes_) {
    if (scope.depth != depth) continue;
    if (scope.exception.valid()) {
      block(current_block_).stmts.push_back(
          mir::Stmt{span, mir::EndCatchStmt{scope.exception}});
    }
    if (!scope.binding.valid()) continue;
    const TypeId binding_type = function_->locals[scope.binding.value()].type;
    if (!managed_value(binding_type)) continue;
    mir::Place place{scope.binding, {}};
    block(current_block_).stmts.push_back(
        mir::Stmt{span, mir::ReleaseStmt{mir::Operand{binding_type, place}}});
    if (types_.is_variant(binding_type) || types_.kind(binding_type) == TypeKind::Array) {
      mir::AssignStmt zero;
      zero.place = place;
      zero.rvalue = mir::ZeroRvalue{binding_type};
      zero.moves = true;
      block(current_block_).stmts.push_back(mir::Stmt{span, std::move(zero)});
    } else {
      block(current_block_).stmts.push_back(
          mir::Stmt{span, mir::ClearStmt{place, binding_type}});
    }
  }
}

void MirLowering::forget_catch_end(std::size_t depth, MirLocalId exception) {
  catch_scopes_.erase(
      std::remove_if(catch_scopes_.begin(), catch_scopes_.end(),
                     [&](const CatchScope& entry) {
                       return entry.depth == depth &&
                              (!exception.valid() || entry.exception == exception);
                     }),
      catch_scopes_.end());
}
}  // namespace muc
