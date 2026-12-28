// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      managed-value classification and class retain/release insertion
// not:       expression and statement lowering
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

TypeId MirLowering::declared_place_type(const mir::MirFunction& function,
                                        const mir::Place& place) const {
  TypeId type = function.locals.at(place.local.value()).type;
  for (const mir::Projection& projection : place.projections) {
    switch (projection.kind) {
      case mir::Projection::Kind::Index:
      case mir::Projection::Kind::DynamicIndex:
      case mir::Projection::Kind::PtrIndex:
        if (types_.kind(type) == TypeKind::Array ||
            types_.is_dynamic_array(type) || types_.is_pointer(type)) {
          type = types_.info(type).element;
        }
        break;
      case mir::Projection::Kind::Deref:
        if (!types_.is_class(type)) type = types_.info(type).element;
        break;
      case mir::Projection::Kind::Field:
        if (projection.field < types_.info(type).fields.size()) {
          type = types_.info(type).fields[projection.field].type;
        }
        break;
      case mir::Projection::Kind::VariantTag: type = types_.int_type(); break;
      case mir::Projection::Kind::VariantPayload: {
        const TypeInfo& info = types_.info(type);
        if (projection.field < info.alternatives.size() &&
            projection.payload_index <
                info.alternatives[projection.field].payload.size()) {
          type = info.alternatives[projection.field].payload[projection.payload_index];
        }
        break;
      }
    }
  }
  return type;
}

bool MirLowering::managed_value(TypeId type) const {
  const TypeId base = types_.unqualified(type);
  // A value whose tree owns a user destructor is dropped through emit_struct_drop /
  // emit_raw_drop (destructor + fields), so the whole-value retain/release machinery must
  // not also touch it (retaining such a value would not mirror its destructor side effects).
  if ((types_.is_struct(base) || types_.is_variant(base) ||
       types_.kind(base) == TypeKind::Array) &&
      contains_user_destructor(base)) {
    return false;
  }
  return types_.needs_lifecycle(base);
}

void MirLowering::insert_class_rc(mir::MirUnit& unit) {
  for (mir::MirFunction& function : unit.functions) {
    if (!function.entry.valid()) continue;
    const auto make_stmt = [&](Span span, mir::StmtData data, bool unsafe) {
      mir::Stmt statement{span, std::move(data)};
      statement.unsafe = unsafe || function.is_unsafe;
      return statement;
    };
    mir::BasicBlock& entry = function.blocks[function.entry.value()];
    // A by-value reference-storage parameter (`T name` for class/interface/dynamic array/
    // delegate/weak) owns its copy: retain it on entry and release it on every exit. `ref`
    // parameters and the implicit class receiver are borrowed and stay untouched.
    const auto by_value_handle_param = [&](const mir::MirLocal& local) {
      if (!local.is_param || local.is_receiver || local.is_ref) return false;
      const TypeId type = types_.unqualified(local.type);
      return types_.is_class(type) || types_.is_interface_value(type) ||
             types_.is_dynamic_array(type) || types_.is_delegate(type) ||
             types_.is_weak(type);
    };
    // A by-value aggregate with managed leaves owns the reference the call site handed
    // over (the caller retains an lvalue or transfers a temporary); it is released on
    // every exit. Manual-lifecycle aggregates keep their destructor as the release path.
    const auto by_value_aggregate_param = [&](const mir::MirLocal& local) {
      if (!local.is_param || local.is_receiver || local.is_ref) return false;
      const TypeId type = types_.unqualified(local.type);
      if (!types_.is_struct(type) && !types_.is_union(type) &&
          !types_.is_variant(type) && types_.kind(type) != TypeKind::Array) {
        return false;
      }
      return managed_value(type) && !contains_user_destructor(type);
    };
    const auto owned_param = [&](const mir::MirLocal& local) {
      return by_value_handle_param(local) || by_value_aggregate_param(local);
    };
    // Zero-initialize managed locals so releases are safe on every path.
    const auto managed_storage = [&](TypeId type) -> bool { return managed_value(type); };
    std::vector<mir::Stmt> entry_init;
    for (std::size_t i = 0; i < function.locals.size(); ++i) {
      const mir::MirLocal& local = function.locals[i];
      if (managed_storage(local.type) && !local.is_param) {
        mir::AssignStmt assign;
        assign.place = mir::Place{MirLocalId{static_cast<std::uint32_t>(i)}, {}};
        assign.rvalue = mir::ZeroRvalue{local.type};
        entry_init.push_back(make_stmt(function.span, std::move(assign), false));
      }
    }
    for (std::size_t i = 0; i < function.locals.size(); ++i) {
      const mir::MirLocal& local = function.locals[i];
      if (!by_value_handle_param(local)) continue;
      entry_init.push_back(make_stmt(
          function.span,
          mir::RetainStmt{mir::Operand{local.type,
                                       mir::Place{MirLocalId{static_cast<std::uint32_t>(i)},
                                                  {}}}},
          false));
    }
    entry.stmts.insert(entry.stmts.begin(), entry_init.begin(), entry_init.end());

    for (mir::BasicBlock& block : function.blocks) {
      std::vector<mir::Stmt> rewritten;
      rewritten.reserve(block.stmts.size() + 4);
      for (mir::Stmt& stmt : block.stmts) {
        if (auto* assign = std::get_if<mir::AssignStmt>(&stmt.data)) {
          const TypeId destination = declared_place_type(function, assign->place);
          const bool zero_initialization =
              std::holds_alternative<mir::ZeroRvalue>(assign->rvalue);
          // A transferred temporary already handed its previous value to a callee; moving
          // the next iteration's value into it must not release that old transfer.
          const bool transferred_destination =
              assign->moves && assign->place.projections.empty() &&
              assign->place.local.valid() &&
              assign->place.local.value() < function.locals.size() &&
              function.locals[assign->place.local.value()].is_transferred;
          // A whole-array assignment stores element-wise into a slot that is not itself a
          // managed value; the array's scope drop owns the leaves once, so releasing the
          // destination here would destroy elements that were never constructed.
          // A move into a compiler temporary initializes it: the destination has no
          // previous value to release. A variant temp is zero-initialized, and releasing a
          // zeroed variant would call the first alternative's destructor on zeros.
          const bool fresh_move_target =
              assign->moves && assign->place.projections.empty() &&
              assign->place.local.valid() &&
              assign->place.local.value() < function.locals.size() &&
              (function.locals[assign->place.local.value()].is_temp ||
               function.locals[assign->place.local.value()].is_trusted) &&
              (!managed_value(destination) || types_.is_variant(destination));
          const bool release_destination =
              !fresh_move_target && !assign->fresh &&
              (managed_value(destination) ||
               (release_needed(destination) && types_.kind(destination) != TypeKind::Array));
          if (!zero_initialization && !assign->moves &&
              managed_value(destination)) {
            if (const auto* operand = std::get_if<mir::Operand>(&assign->rvalue)) {
              const bool null_source =
                  std::holds_alternative<mir::NullConstant>(operand->value);
              if (!null_source) {
                if (types_.is_weak(destination)) {
                  rewritten.push_back(make_stmt(
                      stmt.span,
                      mir::RetainStmt{mir::Operand{destination, operand->value}},
                      stmt.unsafe));
                } else {
                  rewritten.push_back(make_stmt(
                      stmt.span, mir::RetainStmt{*operand}, stmt.unsafe));
                }
              }
            }
          }
          if (release_destination && !zero_initialization) {
            if (!transferred_destination) {
              rewritten.push_back(make_stmt(
                  stmt.span,
                  mir::ReleaseStmt{mir::Operand{destination, assign->place}},
                  stmt.unsafe));
            }
          }
        }
        rewritten.push_back(std::move(stmt));
      }
      block.stmts = std::move(rewritten);

      if (!block.terminator) continue;
      auto* ret = std::get_if<mir::ReturnTerminator>(&*block.terminator);
      if (ret == nullptr) continue;
      if (ret->has_value && managed_value(ret->value.type) &&
          !std::holds_alternative<mir::NullConstant>(ret->value.value)) {
        block.stmts.push_back(
            make_stmt(function.span, mir::RetainStmt{ret->value}, false));
      }
      for (std::size_t i = 0; i < function.locals.size(); ++i) {
        const mir::MirLocal& local = function.locals[i];
        if (!managed_value(local.type) || local.block_scoped) continue;
        if (local.is_transferred) continue;
        // Borrowed params (ref/receiver) are not ours to release; owned params are.
        if (local.is_param && !owned_param(local)) continue;
        mir::Operand handle{local.type,
                            mir::Place{MirLocalId{static_cast<std::uint32_t>(i)}, {}}};
        block.stmts.push_back(make_stmt(
            function.span, mir::ReleaseStmt{handle}, false));
      }
      // Scope cleanup normally releases borrow guards, but an unmatched catch dispatch can
      // jump straight to the function unwind block. BorrowRelease is null-safe, so releasing
      // every guard at the return point is a no-op for already-released guards and covers
      // those bypassed paths.
      for (std::size_t i = 0; i < function.locals.size(); ++i) {
        const mir::MirLocal& local = function.locals[i];
        if (!local.is_borrow_guard) continue;
        block.stmts.push_back(mir::Stmt{
            function.span,
            mir::BorrowReleaseStmt{mir::Operand{
                local.type,
                mir::Place{MirLocalId{static_cast<std::uint32_t>(i)}, {}}}}});
      }
    }
  }
}

void MirLowering::protect_destructors(mir::MirUnit& unit) {
  std::unordered_set<std::uint32_t> destructor_ids;
  destructor_ids.reserve(hir_.destructors.size());
  for (const auto& [type, id] : hir_.destructors) {
    (void)type;
    destructor_ids.insert(id.value());
  }
  if (destructor_ids.empty()) return;
  for (mir::MirFunction& function : unit.functions) {
    if (!function.entry.valid() || !destructor_ids.contains(function.id.value())) continue;
    // A destructor can run while an exception is in flight (unwinding). Its own calls must
    // not observe that pending flag as a failure, so the destructor saves the exception
    // state, runs with the flag cleared, and restores it before returning (S07.2.R04.5).
    const auto add_local = [&](TypeId type) {
      const MirLocalId id{static_cast<std::uint32_t>(function.locals.size())};
      function.locals.push_back({InternedString{}, type, false, true, false, false});
      return id;
    };
    const MirLocalId saved = add_local(types_.bool_type());
    const MirLocalId saved_value = add_local(types_.pointer_to(types_.byte_type()));
    const MirLocalId saved_tag = add_local(types_.ulong_type());
    const MirLocalId saved_message = add_local(types_.pointer_to(types_.byte_type()));
    const MirLocalId saved_message_len = add_local(types_.ulong_type());
    mir::BasicBlock& entry = function.blocks[function.entry.value()];
    entry.stmts.insert(entry.stmts.begin(),
                       mir::Stmt{function.span, mir::SetExceptionPendingStmt{false}});
    entry.stmts.insert(entry.stmts.begin(),
                       mir::Stmt{function.span,
                                 mir::ExceptionStateStmt{saved_value, saved_tag,
                                                         saved_message,
                                                         saved_message_len}});
    entry.stmts.insert(
        entry.stmts.begin(),
        mir::Stmt{function.span, mir::ExceptionPendingStmt{saved}});
    for (mir::BasicBlock& block : function.blocks) {
      if (!block.terminator) continue;
      if (!std::holds_alternative<mir::ReturnTerminator>(*block.terminator)) continue;
      block.stmts.push_back(
          mir::Stmt{function.span, mir::RestoreExceptionStateStmt{
                                      saved_value, saved_tag, saved_message,
                                      saved_message_len}});
      block.stmts.push_back(
          mir::Stmt{function.span, mir::RestoreExceptionPendingStmt{saved}});
    }
  }
}
}  // namespace muc
