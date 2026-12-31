// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      statement lowering and temporary releases
// not:       expression and place lowering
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

void MirLowering::mark_local_initialized(std::uint32_t id) {
  initialized_locals_.insert(id);
  const auto flag = top_level_init_flags_.find(id);
  if (flag == top_level_init_flags_.end() || !current_block_.valid()) return;
  mir::AssignStmt set;
  set.place = mir::Place{flag->second, {}};
  set.rvalue = mir::Operand{types_.bool_type(), mir::BoolConstant{true}};
  emit(mir::Stmt{function_->span, std::move(set)});
}

namespace {

// Compiler-owned expression-result temporaries are declared in a statement group and
// dropped when that group finishes rather than at the enclosing block exit.
bool is_group_scoped_temp(std::string_view text) {
  return text.rfind("$tmp", 0) == 0 || text.rfind("$if", 0) == 0 ||
         text.rfind("$value_block", 0) == 0 || text.rfind("$match", 0) == 0 ||
         text.rfind("$para_result", 0) == 0 || text.rfind("$refarg", 0) == 0 ||
         text.rfind("$move_receiver", 0) == 0 || text.rfind("$move_arg", 0) == 0 ||
         text.rfind("$move_ret", 0) == 0 || text.rfind("$dynlit", 0) == 0 ||
         text.rfind("$elemlit", 0) == 0 || text.rfind("$elemtemp", 0) == 0 ||
         text.rfind("$implicit_elements", 0) == 0 || text.rfind("$eq_arg", 0) == 0 ||
         text.rfind("$op", 0) == 0 || text.rfind("$ref", 0) == 0;
}

}  // namespace

void MirLowering::lower_stmt(const hir::HirStmt& statement) {
  if (!current_block_.valid()) return;  // dead code after a return

  const std::size_t temp_mark = statement_temps_.size();
  statement_temp_marks_.push_back(temp_mark);
  // A `this.field` address handed to a call may be assigned inside it (a helper taking
  // `ref`); mark the field constructed before the call so the constructor unwind drops
  // it. Fields are zeroed at entry, so marking one the callee does not touch is still
  // safe to drop.
  if (ctor_this_.valid() && current_block_.valid()) {
    const auto mark_called_field = [&]() {
      const auto* expr_stmt = std::get_if<hir::HirExprStmt>(&statement.data);
      if (expr_stmt == nullptr) return;
      const hir::HirExpr& called = hir_.expr(expr_stmt->expr);
      const auto* call = std::get_if<hir::HirCall>(&called.data);
      if (call == nullptr) return;
      const hir::HirFunction& callee = hir_.function(call->callee);
      // The receiver argument names the object, it does not construct or assign it.
      const bool has_receiver =
          !callee.params.empty() &&
          interner_.view(callee.locals[callee.params.front().value()].name) == "this";
      for (std::size_t index = 0; index < call->args.size(); ++index) {
        if (has_receiver && index == 0) continue;
        const hir::HirExpr& arg_expr = hir_.expr(call->args[index]);
        const hir::HirPlace* place = nullptr;
        if (const auto* address = std::get_if<hir::HirAddressOf>(&arg_expr.data)) {
          place = &address->place;
        } else if (const auto* read = std::get_if<hir::HirAddressOfRead>(&arg_expr.data)) {
          place = &read->place;
        }
        if (place == nullptr || place->local != ctor_this_ ||
            place->projections.size() != 2 ||
            place->projections[0].kind != hir::HirProjection::Kind::Deref ||
            place->projections[1].kind != hir::HirProjection::Kind::Field) {
          continue;
        }
        const auto flag = field_flags_.find(place->projections[1].field);
        if (flag == field_flags_.end()) continue;
        mir::AssignStmt set;
        set.place = mir::Place{flag->second, {}};
        set.rvalue = mir::Operand{types_.bool_type(), mir::BoolConstant{true}};
        emit(mir::Stmt{statement.span, std::move(set)});
      }
    };
    mark_called_field();
  }
  std::visit(
      [&](const auto& data) {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, hir::HirBlock>) {
          std::vector<LocalId> declared;
          std::unordered_set<std::uint32_t> declared_seen;
          const auto declare_local = [&](LocalId local) {
            if (!local.valid() || local.value() >= function_->locals.size()) return;
            if (declared_seen.insert(local.value()).second) declared.push_back(local);
          };
          std::function<void(HirStmtId, bool)> collect_declared = [&](HirStmtId child,
                                                                      bool inside_group) {
            const auto& child_data = hir_.stmt(child).data;
            if (const auto* decl = std::get_if<hir::HirLocalDecl>(&child_data)) {
              if (inside_group && decl->local.valid() &&
                  decl->local.value() < function_->locals.size()) {
                // Compiler materialization locals are scoped and dropped by the group itself.
                const InternedString name = function_->locals[decl->local.value()].name;
                if (name.valid()) {
                  if (is_group_scoped_temp(interner_.view(name))) return;
                }
              }
              declare_local(decl->local);
              return;
            }
            if (const auto* group = std::get_if<hir::HirStmtGroup>(&child_data)) {
              for (HirStmtId member : group->stmts) collect_declared(member, true);
              return;
            }
            if (!inside_group) {
              if (const auto* assign = std::get_if<hir::HirAssign>(&child_data)) {
                // A whole-local assignment to a `$tmp*` materialization local (a method
                // receiver, for example) scopes that local to this block so its drop
                // runs at block exit.
                if (assign->place.projections.empty() && assign->place.local.valid() &&
                    assign->place.local.value() < function_->locals.size()) {
                  const InternedString name =
                      function_->locals[assign->place.local.value()].name;
                  if (name.valid() &&
                      interner_.view(name).rfind("$tmp", 0) == 0) {
                    declare_local(assign->place.local);
                  }
                }
              }
            }
          };
          for (HirStmtId child : data.stmts) collect_declared(child, false);
          for (LocalId scoped : declared) {
            if (!scoped.valid() || scoped.value() >= function_->locals.size()) continue;
            const bool top = scoped.value() < top_level_locals_.size() &&
                             top_level_locals_[scoped.value()];
            if (!top) function_->locals[scoped.value()].block_scoped = true;
          }
          // Top-level locals are dropped by the function unwind/return paths, never by a
          // scope drop (collect_scope_drop_actions already skips them when
          // include_top_level is false). Keep them out of the scope list: a block scope
          // with thousands of top-level declarations must not be scanned at every check
          // failure / throw point.
          declared.erase(std::remove_if(declared.begin(), declared.end(),
                                        [&](LocalId local) {
                                          return local.valid() &&
                                                 local.value() < top_level_locals_.size() &&
                                                 top_level_locals_[local.value()];
                                        }),
                         declared.end());
          block_scopes_.push_back(std::move(declared));
          // The function's own body block is the function scope (0), not a nested scope.
          const bool body_scope = current_scope_ == 0 && block_scopes_.size() == 1 &&
                                  statement.span == function_->span;
          if (!body_scope) enter_lexical_scope(statement.span);
          for (HirStmtId child : data.stmts) {
            lower_stmt(hir_.stmt(child));
          }
          if (!body_scope) leave_lexical_scope();
          emit_scope_drops(block_scopes_.size() - 1, statement.span);
          forget_catch_end(block_scopes_.size(), /*exception=*/MirLocalId{});
          block_scopes_.pop_back();
        } else if constexpr (std::is_same_v<T, hir::HirLock>) {
          const MirLocalId guard{data.guard.value()};
          if (guard.value() < function_->locals.size()) {
            function_->locals[guard.value()].is_lock_guard = true;
            function_->locals[guard.value()].block_scoped = true;
          }
          block_scopes_.push_back(std::vector<LocalId>{data.guard});
          TypeId object_type = function_->locals[data.object.value()].type;
          mir::LockEnterStmt enter;
          enter.destination = guard;
          enter.value = mir::Operand{
              object_type, mir::Place{MirLocalId{data.object.value()}, {}}};
          enter.oom_fail = emit_raise(types_.out_of_memory_exception_type(), statement.span, "out of memory");
          emit(mir::Stmt{statement.span, std::move(enter)});
          if (data.body.valid()) lower_stmt(hir_.stmt(data.body));
          emit_scope_drops(block_scopes_.size() - 1, statement.span);
          forget_catch_end(block_scopes_.size(), /*exception=*/MirLocalId{});
          block_scopes_.pop_back();
        } else if constexpr (std::is_same_v<T, hir::HirTagCheck>) {
          TypeId variant_type = types_.error_type();
          mir::Place variant = lower_place(data.variant, &variant_type, statement.span);
          mir::TagCheckStmt check;
          check.value = mir::Operand{variant_type, std::move(variant)};
          check.alternative = data.alternative;
          check.fail = emit_raise(types_.borrow_conflict_exception_type(), statement.span, "borrow conflict");
          emit(mir::Stmt{statement.span, std::move(check)});
        } else if constexpr (std::is_same_v<T, hir::HirRelease>) {
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, statement.span);
          // Destroy the value (manual hooks and managed leaves), then leave a zeroed shell
          // for the construction that follows.
          if (types_.needs_lifecycle(place_type) || contains_user_destructor(place_type)) {
            emit(mir::Stmt{statement.span,
                           mir::ReleaseStmt{mir::Operand{place_type, place}}});
            emit(mir::Stmt{statement.span, mir::ClearStmt{std::move(place), place_type}});
          } else {
            mir::AssignStmt zero;
            zero.place = std::move(place);
            zero.rvalue = mir::ZeroRvalue{place_type};
            emit(mir::Stmt{statement.span, std::move(zero)});
          }
          // The local now holds a zeroed shell; a scope drop at block exit must not
          // destroy it a second time.
          if (data.place.projections.empty() && data.place.local.valid()) {
            initialized_locals_.erase(data.place.local.value());
          }
        } else if constexpr (std::is_same_v<T, hir::HirZeroPlace>) {
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, statement.span);
          mir::AssignStmt zero;
          zero.place = std::move(place);
          zero.rvalue = mir::ZeroRvalue{data.type};
          emit(mir::Stmt{statement.span, std::move(zero)});
        } else if constexpr (std::is_same_v<T, hir::HirInitPlace>) {
          lower_init_place(data, statement.span);
        } else if constexpr (std::is_same_v<T, hir::HirBorrowAcquire>) {
          function_->locals[data.destination.value()].is_borrow_guard = true;
          TypeId source_type = types_.error_type();
          mir::Place source = lower_place(data.source, &source_type, statement.span);
          mir::BorrowAcquireStmt acquire;
          acquire.destination = MirLocalId{data.destination.value()};
          acquire.value = mir::Operand{source_type, std::move(source)};
          emit(mir::Stmt{statement.span, std::move(acquire)});
        } else if constexpr (std::is_same_v<T, hir::HirStmtGroup>) {
          // Leading members materialize temporaries for the final statement; scope them to
          // the group so they are released at the end of the full statement.
          std::vector<LocalId> declared;
          for (std::size_t i = 0; i + 1 < data.stmts.size(); ++i) {
            const hir::HirStmt& member = hir_.stmt(data.stmts[i]);
            if (const auto* decl = std::get_if<hir::HirLocalDecl>(&member.data)) {
              if (!decl->local.valid() ||
                  decl->local.value() >= function_->locals.size()) {
                continue;
              }
              const InternedString name = function_->locals[decl->local.value()].name;
              if (name.valid() && is_group_scoped_temp(interner_.view(name))) {
                declared.push_back(decl->local);
              }
            } else if (const auto* assign = std::get_if<hir::HirAssign>(&member.data)) {
              // Materialized `$tmp*` temporaries are introduced by a pending whole-local
              // assign.
              if (assign->place.projections.empty() && assign->place.local.valid() &&
                  assign->place.local.value() < function_->locals.size()) {
                const InternedString name =
                    function_->locals[assign->place.local.value()].name;
                if (name.valid() && interner_.view(name).rfind("$tmp", 0) == 0) {
                  declared.push_back(assign->place.local);
                }
              }
            }
          }
          for (LocalId scoped : declared) {
            if (!scoped.valid() || scoped.value() >= function_->locals.size()) continue;
            function_->locals[scoped.value()].block_scoped = true;
          }
          declared.erase(std::remove_if(declared.begin(), declared.end(),
                                        [&](LocalId local) {
                                          return local.valid() &&
                                                 local.value() < top_level_locals_.size() &&
                                                 top_level_locals_[local.value()];
                                        }),
                         declared.end());
          // A user declaration in a group (for example `T x = y;` lowered through a hook)
          // is not initialized until the group's final statement completes; an exception
          // before that must not release its zero shell.
          std::vector<std::uint32_t> grouped;
          for (HirStmtId child : data.stmts) {
            const auto* decl = std::get_if<hir::HirLocalDecl>(&hir_.stmt(child).data);
            if (decl == nullptr || !decl->local.valid() ||
                decl->local.value() >= function_->locals.size()) {
              continue;
            }
            const InternedString name = function_->locals[decl->local.value()].name;
            if (!name.valid() || interner_.view(name).rfind("$", 0) == 0) continue;
            grouped.push_back(decl->local.value());
            group_pending_locals_.insert(decl->local.value());
          }
          block_scopes_.push_back(std::move(declared));
          for (HirStmtId child : data.stmts) {
            lower_stmt(hir_.stmt(child));
          }
          emit_scope_drops(block_scopes_.size() - 1, statement.span);
          forget_catch_end(block_scopes_.size(), /*exception=*/MirLocalId{});
          block_scopes_.pop_back();
          for (std::uint32_t local : grouped) group_pending_locals_.erase(local);
        } else if constexpr (std::is_same_v<T, hir::HirReturn>) {
          mir::ReturnTerminator terminator;
          const auto is_lifecycle_hook = [&](const auto& hooks) {
            for (const auto& [type, id] : hooks) {
              (void)type;
              if (id == function_->id) return true;
            }
            return false;
          };
          const bool in_lifecycle_hook =
              is_lifecycle_hook(hir_.copy_constructors) ||
              is_lifecycle_hook(hir_.move_constructors) ||
              is_lifecycle_hook(hir_.copy_assignments) ||
              is_lifecycle_hook(hir_.move_assignments);
          // Locals that a return path drops before the `return` terminator, and by-value
          // struct parameters (also dropped there): a return value that reads through them
          // must be evaluated first.
          bool drops_before_return = false;
          for (const mir::MirLocal& local : function_->locals) {
            if (local.is_param && in_lifecycle_hook) continue;
            const bool struct_dtor =
                types_.is_struct(local.type) &&
                hir_.destructors.contains(types_.unqualified(local.type).value());
            const bool array_dtor =
                types_.kind(local.type) == TypeKind::Array &&
                contains_user_destructor(local.type);
            if (struct_dtor || array_dtor ||
                (!local.is_param && managed_value(local.type))) {
              drops_before_return = true;
              break;
            }
          }
          if (data.value.valid()) {
            terminator.has_value = true;
            if (const auto* move = std::get_if<hir::HirMove>(&hir_.expr(data.value).data)) {
              TypeId source_type = types_.error_type();
              mir::Place source = lower_place(move->place, &source_type, statement.span);
              const TypeId value_type = hir_.expr(data.value).type;
              const MirLocalId snapshot = new_temp(value_type);
              mir::AssignStmt store;
              store.place = mir::Place{snapshot, {}};
              store.rvalue = mir::Operand{value_type, source};
              store.moves = true;
              emit(mir::Stmt{statement.span, std::move(store)});
              mark_moved_from_transferred(source, source_type);
              mir::AssignStmt clear;
              clear.place = std::move(source);
              clear.rvalue = mir::ZeroRvalue{source_type};
              emit(mir::Stmt{statement.span, std::move(clear)});
              terminator.value = mir::Operand{value_type, mir::Place{snapshot, {}}};
            } else {
              mir::Operand value = lower_expr(data.value);
              bool transfer_temp = false;
              std::optional<mir::Place> temp_place;
              if (const auto* read =
                      std::get_if<hir::HirPlaceRead>(&hir_.expr(data.value).data);
                  read != nullptr && read->place.projections.empty() &&
                  read->place.local.valid() &&
                  read->place.local.value() < function_->locals.size()) {
                const InternedString local_name =
                    function_->locals[read->place.local.value()].name;
                transfer_temp =
                    local_name.valid() &&
                    interner_.view(local_name).rfind("$", 0) == 0;
              }
              bool whole_local_value = false;
              if (const auto* read =
                      std::get_if<hir::HirPlaceRead>(&hir_.expr(data.value).data);
                  read != nullptr && read->place.projections.empty() &&
                  read->place.local.valid()) {
                whole_local_value = true;
              }
              if (!transfer_temp) {
                if (const auto* place = std::get_if<mir::Place>(&value.value);
                    place != nullptr && place->projections.empty() &&
                    place->local.valid() &&
                    place->local.value() < function_->locals.size() &&
                    (function_->locals[place->local.value()].is_temp ||
                     function_->locals[place->local.value()].block_scoped ||
                     // A whole local the callee owns is dead after this return: transfer
                     // the value instead of copying and then dropping the shell. A
                     // by-value managed struct parameter is borrowed from the caller and
                     // keeps the copy path; a nomove value never transfers (decision A).
                     (whole_local_value && !function_->locals[place->local.value()].is_param &&
                      managed_value(value.type) && !contains_nomove(value.type))) &&
                    (types_.is_variant(value.type) ||
                     managed_value(value.type) ||
                     (types_.is_struct(value.type) &&
                      contains_user_destructor(value.type)))) {
                  // A returned temporary transfers into a snapshot: the statement-end
                  // drop below would otherwise destroy it before the return value is
                  // handed to the caller.
                  temp_place = *place;
                  transfer_temp = true;
                }
              }
              if (drops_before_return || transfer_temp) {
                const MirLocalId snapshot = new_temp(value.type);
                mir::AssignStmt store;
                store.place = mir::Place{snapshot, {}};
                store.rvalue = std::move(value);
                store.moves = transfer_temp;
                emit(mir::Stmt{statement.span, std::move(store)});
                if (transfer_temp) {
                  const auto transfer_manual_source =
                      [&](const mir::Place& source, TypeId source_type) {
                        // A manual-lifecycle value transfers by storage without a compiler
                        // zero or destructor on the source: the returned value owns the
                        // storage, and the source is never a separate live object.
                        if (!source.projections.empty() || !source.local.valid() ||
                            source.local.value() >= function_->locals.size()) {
                          return false;
                        }
                        if (!types_.is_struct(types_.unqualified(source_type)) ||
                            !contains_user_destructor(source_type)) {
                          return false;
                        }
                        const std::uint32_t id = source.local.value();
                        function_->locals[id].is_transferred = true;
                        statement_temps_.erase(
                            std::remove_if(statement_temps_.begin(), statement_temps_.end(),
                                           [id](MirLocalId candidate) {
                                             return candidate.value() == id;
                                           }),
                            statement_temps_.end());
                        return true;
                      };
                  if (temp_place.has_value()) {
                    const TypeId cleared_type = hir_.expr(data.value).type;
                    if (transfer_manual_source(*temp_place, cleared_type)) {
                    } else if (types_.is_variant(cleared_type) ||
                        (types_.is_struct(cleared_type) &&
                         contains_user_destructor(cleared_type))) {
                      mir::AssignStmt zero;
                      zero.place = *temp_place;
                      zero.rvalue = mir::ZeroRvalue{cleared_type};
                      zero.moves = types_.is_variant(cleared_type);
                      emit(mir::Stmt{statement.span, std::move(zero)});
                      // The zeroed shell no longer owns a payload: statement-temp and
                      // scope cleanup must not release it again (tag 0 would run a ghost
                      // destructor).
                      if (temp_place->local.valid() &&
                          temp_place->local.value() < function_->locals.size()) {
                        function_->locals[temp_place->local.value()].is_transferred = true;
                      }
                    } else {
                      emit(mir::Stmt{
                          statement.span,
                          mir::ClearStmt{*temp_place, cleared_type}});
                      if (types_.kind(cleared_type) == TypeKind::Array &&
                          contains_user_destructor(cleared_type)) {
                        // The snapshot took the array's storage; the zeroed source must not
                        // run its element destructors again on every scope-drop path.
                        function_->locals[temp_place->local.value()].is_transferred = true;
                      }
                    }
                  } else {
                    const auto* read =
                        std::get_if<hir::HirPlaceRead>(&hir_.expr(data.value).data);
                    TypeId source_type = types_.error_type();
                    mir::Place source =
                        lower_place(read->place, &source_type, statement.span);
                    if (!transfer_manual_source(source, source_type)) {
                      mark_moved_from_transferred(source, source_type);
                      mir::AssignStmt clear;
                      clear.place = std::move(source);
                      clear.rvalue = mir::ZeroRvalue{source_type};
                      clear.moves = types_.is_variant(source_type);
                      emit(mir::Stmt{statement.span, std::move(clear)});
                    }
                  }
                }
                terminator.value = mir::Operand{value.type, mir::Place{snapshot, {}}};
              } else {
                terminator.value = std::move(value);
              }
            }
          }
          emit_statement_temp_releases(temp_mark, statement.span);
          emit_scope_drops(0, statement.span);
          if (current_block_.valid()) {
            return_initialized_snapshots_[current_block_.value()] = initialized_locals_;
          }
          set_terminator(std::move(terminator));
          current_block_ = BlockId{};
        } else if constexpr (std::is_same_v<T, hir::HirExprStmt>) {
          (void)lower_expr(data.expr);
        } else if constexpr (std::is_same_v<T, hir::HirLocalDecl>) {
          // The local does not exist until its initializer finishes: an exception raised
          // while evaluating the initializer must not drop (or run the destructor of) it.
          struct PendingInit {
            std::unordered_set<std::uint32_t>& set;
            std::uint32_t id;
            ~PendingInit() { set.erase(id); }
          } pending_init_guard{pending_init_locals_, data.local.value()};
          pending_init_locals_.insert(data.local.value());
          // The declaration is initialized on every path that leaves this statement.
          struct MarkInitialized {
            MirLowering* self;
            std::uint32_t id;
            ~MarkInitialized() { self->mark_local_initialized(id); }
          } mark_initialized{this, data.local.value()};
          const hir::HirExpr& init_expr = hir_.expr(data.init);
          // A derived-lifecycle aggregate moves by storage transfer; manual-lifecycle
          // structs move through their hook (materialized by HIR), so only their handles
          // use the clear path below.
          const bool aggregate_move =
              (types_.is_struct(init_expr.type) &&
               !hir_.destructors.contains(types_.unqualified(init_expr.type).value())) ||
              types_.is_variant(init_expr.type) || types_.is_union(init_expr.type) ||
              types_.kind(init_expr.type) == TypeKind::Array;
          if (const auto* move = std::get_if<hir::HirMove>(&init_expr.data);
              move != nullptr && (managed_value(init_expr.type) || aggregate_move)) {
            TypeId source_type = types_.error_type();
            mir::Place source = lower_place(move->place, &source_type, statement.span);
            mir::AssignStmt assign;
            assign.place = mir::Place{MirLocalId{data.local.value()}, {}};
            assign.rvalue = mir::Operand{init_expr.type, source};
            assign.moves = true;
            emit(mir::Stmt{statement.span, std::move(assign)});
            if (aggregate_move) {
              mir::AssignStmt zero;
              zero.place = std::move(source);
              zero.rvalue = mir::ZeroRvalue{source_type};
              zero.moves = types_.is_variant(init_expr.type);
              emit(mir::Stmt{statement.span, std::move(zero)});
              if (move->place.projections.empty() && move->place.local.valid() &&
                  move->place.local.value() < function_->locals.size()) {
                function_->locals[move->place.local.value()].is_transferred = true;
              }
            } else {
              mir::ClearStmt clear;
              clear.place = std::move(source);
              clear.type = source_type;
              emit(mir::Stmt{statement.span, std::move(clear)});
            }
            return;
          }
          if (std::holds_alternative<hir::HirZero>(init_expr.data)) {
            // A zero initializer writes the storage directly: materializing a zero temporary
            // and assigning it would release the zeroed destination shell.
            mir::AssignStmt zero;
            zero.place = mir::Place{MirLocalId{data.local.value()}, {}};
            zero.rvalue = mir::ZeroRvalue{init_expr.type};
            emit(mir::Stmt{statement.span, std::move(zero)});
            return;
          }
          if (const auto* literal = std::get_if<hir::HirStructLiteral>(&init_expr.data)) {
            // Zero the whole value first so empty literals still initialize the local and
            // omitted fields are well defined.
            mir::AssignStmt zero;
            zero.place = mir::Place{MirLocalId{data.local.value()}, {}};
            zero.rvalue = mir::ZeroRvalue{init_expr.type};
            emit(mir::Stmt{statement.span, std::move(zero)});
            if (literal->self.valid()) {
              mir::AssignStmt bind_self;
              bind_self.place = mir::Place{MirLocalId{literal->self.value()}, {}};
              bind_self.rvalue = mir::AddressRvalue{
                  mir::Place{MirLocalId{data.local.value()}, {}}};
              emit(mir::Stmt{statement.span, std::move(bind_self)});
            }
            for (std::size_t i = 0; i < literal->fields.size(); ++i) {
              mir::Place place{
                  MirLocalId{data.local.value()},
                  {mir::Projection{mir::Projection::Kind::Field, MirLocalId{},
                                   static_cast<std::uint32_t>(i)}}};
              emit_member_init(place, literal->fields[i], statement.span);
            }
            return;
          }
          if (const auto* literal = std::get_if<hir::HirArrayLiteral>(&init_expr.data)) {
            // Array literals are only allowed as initializers; store element by element so the
            // index projection stays the single representation of element access. For arrays
            // whose leaves have destructors, remember how many top-level elements completed so
            // an unwinding constructor destroys only the constructed prefix.
            const bool track_prefix =
                types_.kind(types_.unqualified(init_expr.type)) == TypeKind::Array &&
                contains_user_destructor(init_expr.type);
            MirLocalId count;
            if (track_prefix) {
              count = new_temp(types_.isize_type());
              // The shared unwind/failure edge drops the partially initialized array through
              // this counter, so it must hold zero on every path from function entry.
              if (function_->entry.valid()) {
                mir::AssignStmt entry_zero;
                entry_zero.place = mir::Place{count, {}};
                entry_zero.rvalue =
                    mir::Operand{types_.isize_type(), mir::IntConstant{0}};
                mir::BasicBlock& entry = block(function_->entry);
                entry.stmts.insert(
                    entry.stmts.begin(),
                    mir::Stmt{statement.span, std::move(entry_zero)});
              }
              mir::AssignStmt zero_count;
              zero_count.place = mir::Place{count, {}};
              zero_count.rvalue =
                  mir::Operand{types_.isize_type(), mir::IntConstant{0}};
              emit(mir::Stmt{statement.span, std::move(zero_count)});
              array_init_counts_[data.local.value()] = count;
            }
            const auto bump_count = [&]() {
              if (!count.valid()) return;
              mir::AssignStmt bump;
              bump.place = mir::Place{count, {}};
              bump.rvalue = mir::BinaryRvalue{
                  BinaryOp::Add,
                  mir::Operand{types_.isize_type(), mir::Place{count, {}}},
                  mir::Operand{types_.isize_type(), mir::IntConstant{1}}};
              emit(mir::Stmt{statement.span, std::move(bump)});
            };
            const MirLocalId index =
                literal->elements.empty() ? MirLocalId{} : new_temp(types_.isize_type());
            for (std::size_t i = 0; i < literal->elements.size(); ++i) {
              mir::AssignStmt store_index;
              store_index.place = mir::Place{index, {}};
              store_index.rvalue = mir::Operand{types_.isize_type(), mir::IntConstant{i}};
              emit(mir::Stmt{statement.span, std::move(store_index)});

              mir::Place place{MirLocalId{data.local.value()},
                               {mir::Projection{mir::Projection::Kind::Index, index}}};
              emit_member_init(place, literal->elements[i], statement.span);
              bump_count();
            }
            return;
          }

          mir::Operand init = lower_expr(data.init);
          if (std::holds_alternative<mir::VoidValue>(init.value)) {
            internal("local variable initialized with a void value");
          }
          // A constructed variant temporary transfers its storage into the declaration;
          // a whole-value copy would release the zeroed destination shell and call the
          // first alternative's destructor on zeros.
          const bool managed = managed_value(init_expr.type) ||
                               types_.is_variant(init_expr.type) ||
                               (types_.kind(init_expr.type) == TypeKind::Array &&
                                contains_user_destructor(init_expr.type));
          if (managed) {
            if (const auto* place = std::get_if<mir::Place>(&init.value);
                place != nullptr && place->projections.empty() &&
                function_->locals[place->local.value()].is_temp) {
              mir::Place source = *place;
              mir::AssignStmt moved;
              moved.place = mir::Place{MirLocalId{data.local.value()}, {}};
              moved.rvalue = mir::Operand{init_expr.type, source};
              moved.moves = true;
              // The declared local is fresh (zero-initialized): move into it without
              // releasing the zero shell first.
              moved.fresh = true;
              emit(mir::Stmt{statement.span, std::move(moved)});
              // The source place keeps its own (possibly unqualified) type; a const
              // conversion only changed the operand view.
              const TypeId source_type =
                  function_->locals[source.local.value()].type;
              if (types_.is_variant(source_type) ||
                  types_.kind(source_type) == TypeKind::Array) {
                // A moved-out variant/array temp leaves a zeroed shell; marking it
                // transferred keeps every cleanup path from destroying the newly owned
                // payload/elements twice.
                mir::AssignStmt zero;
                zero.place = source;
                zero.rvalue = mir::ZeroRvalue{source_type};
                zero.moves = true;
                emit(mir::Stmt{statement.span, std::move(zero)});
                function_->locals[source.local.value()].is_transferred = true;
              } else {
                emit(mir::Stmt{statement.span, mir::ClearStmt{source, source_type}});
              }
              return;
            }
          }
          if (types_.is_struct(init_expr.type) && contains_user_destructor(init_expr.type)) {
            if (const auto* place = std::get_if<mir::Place>(&init.value);
                place != nullptr && place->projections.empty() &&
                function_->locals[place->local.value()].is_temp) {
              // A returned manual-lifecycle value moves through the user move hook; an
              // in-place prvalue construction (`T()`) is elided instead (S07.4.R02.9).
              if (std::holds_alternative<hir::HirCall>(init_expr.data)) {
                mir::Place destination{MirLocalId{data.local.value()}, {}};
                if (emit_hook_construct(destination, init, init_expr.type, true,
                                        statement.span, /*allow_temp=*/true)) {
                  return;
                }
              }
              // No move hook (or elided construction): storage transfer; keep the source
              // from being dropped as a zeroed shell.
              mir::Place source = *place;
              mir::AssignStmt moved;
              moved.place = mir::Place{MirLocalId{data.local.value()}, {}};
              moved.rvalue = mir::Operand{init_expr.type, source};
              moved.moves = true;
              moved.fresh = true;
              emit(mir::Stmt{statement.span, std::move(moved)});
              const TypeId source_type = function_->locals[source.local.value()].type;
              mir::AssignStmt zero;
              zero.place = std::move(source);
              zero.rvalue = mir::ZeroRvalue{source_type};
              emit(mir::Stmt{statement.span, std::move(zero)});
              function_->locals[place->local.value()].is_transferred = true;
              return;
            }
          }
          mir::AssignStmt assign;
          assign.place = mir::Place{MirLocalId{data.local.value()}, {}};
          assign.rvalue = std::move(init);
          emit(mir::Stmt{statement.span, std::move(assign)});
        } else if constexpr (std::is_same_v<T, hir::HirAssign>) {
          const hir::HirExpr& value_expr = hir_.expr(data.value);
          const auto mark_assigned_initialized = [&]() {
            // A whole-local assignment initializes it (compiler materialization temps are
            // introduced by assignments, not declarations); subsequent scope drops may
            // destroy it.
            if (data.place.projections.empty() && data.place.local.valid()) {
              mark_local_initialized(data.place.local.value());
            }
          };
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, statement.span);
          const auto* move = std::get_if<hir::HirMove>(&value_expr.data);
          // An aggregate move transfers storage: bit copy plus a zeroed source. Handle
          // types clear the source instead (ClearStmt accepts handle-like locals).
          const bool aggregate_source =
              types_.is_struct(value_expr.type) || types_.is_variant(value_expr.type) ||
              types_.is_union(value_expr.type) ||
              types_.kind(value_expr.type) == TypeKind::Array;
          if (move != nullptr && (managed_value(value_expr.type) || aggregate_source)) {
            TypeId source_type = types_.error_type();
            mir::Place source = lower_place(move->place, &source_type, statement.span);
            mir::AssignStmt assign;
            assign.place = std::move(place);
            assign.rvalue = mir::Operand{value_expr.type, source};
            assign.moves = true;
            emit(mir::Stmt{statement.span, std::move(assign)});
            if (aggregate_source) {
              mark_moved_from_transferred(source, source_type);
              mir::AssignStmt zero;
              zero.place = std::move(source);
              zero.rvalue = mir::ZeroRvalue{source_type};
              zero.moves = types_.is_variant(value_expr.type);
              emit(mir::Stmt{statement.span, std::move(zero)});
            } else {
              mir::ClearStmt clear;
              clear.place = std::move(source);
              clear.type = source_type;
              emit(mir::Stmt{statement.span, std::move(clear)});
            }
            mark_assigned_initialized();
            return;
          }
          mir::Operand value = lower_expr(data.value);
          if (std::holds_alternative<mir::VoidValue>(value.value)) {
            internal("assignment of a void value");
          }
          const TypeId value_base_type = types_.unqualified(value_expr.type);
          const bool manual_struct_assignment =
              types_.is_struct(value_expr.type) &&
              contains_user_destructor(value_expr.type);
          const bool variant_array_assignment =
              (types_.is_variant(value_expr.type) ||
               types_.kind(value_expr.type) == TypeKind::Array) &&
              contains_user_destructor(value_expr.type);
          if ((manual_struct_assignment || variant_array_assignment) &&
              data.place.projections.empty() && data.place.local.valid() &&
              data.place.local.value() < function_->locals.size()) {
            const InternedString destination_name =
                function_->locals[data.place.local.value()].name;
            const bool compiler_destination =
                destination_name.valid() &&
                interner_.view(destination_name).rfind("$", 0) == 0;
            const auto* source_place = std::get_if<mir::Place>(&value.value);
            if (compiler_destination && source_place != nullptr &&
                source_place->projections.empty() &&
                function_->locals[source_place->local.value()].is_temp) {
              // A returned manual-lifecycle value moves through the user move hook; an
              // in-place prvalue construction is elided instead (S07.4.R02.9).
              if (manual_struct_assignment &&
                  std::holds_alternative<hir::HirCall>(value_expr.data) &&
                  emit_hook_construct(place, value, value.type, true, statement.span,
                                      /*allow_temp=*/true)) {
                mark_assigned_initialized();
                return;
              }
              // Storage transfer into a compiler temporary: moves the value and keeps
              // the source from being dropped as a shell by a later temp release.
              mir::Place source = *source_place;
              mir::AssignStmt moved;
              moved.place = std::move(place);
              moved.rvalue = mir::Operand{value.type, source};
              moved.moves = true;
              emit(mir::Stmt{statement.span, std::move(moved)});
              const TypeId source_type = function_->locals[source.local.value()].type;
              mir::AssignStmt zero;
              zero.place = std::move(source);
              zero.rvalue = mir::ZeroRvalue{source_type};
              zero.moves = types_.is_variant(source_type) ||
                           types_.kind(source_type) == TypeKind::Array;
              emit(mir::Stmt{statement.span, std::move(zero)});
              function_->locals[source_place->local.value()].is_transferred = true;
              mark_assigned_initialized();
              return;
            }
          }
          mir::AssignStmt assign;
          assign.place = std::move(place);
          assign.rvalue = std::move(value);
          emit(mir::Stmt{statement.span, std::move(assign)});
          mark_assigned_initialized();
        } else if constexpr (std::is_same_v<T, hir::HirWeakBind>) {
          mir::WeakUpgradeStmt upgrade;
          upgrade.destination = MirLocalId{data.local.value()};
          upgrade.weak = lower_expr(data.value);
          upgrade.fail = emit_raise(types_.weak_exception_type(), statement.span, "weak reference expired");
          emit(mir::Stmt{statement.span, std::move(upgrade)});
        } else if constexpr (std::is_same_v<T, hir::HirIf>) {
          const std::size_t condition_temp_mark = statement_temps_.size();
          mir::Operand condition = lower_expr(data.condition);
          // Condition temporaries (for example the interface value materialized by
          // `is` binding) must be released before entering the branches so early
          // `return`/`break`/`throw` paths cannot leak them.
          const MirLocalId condition_value = new_temp(types_.bool_type());
          mir::AssignStmt save_condition;
          save_condition.place = mir::Place{condition_value, {}};
          save_condition.rvalue = std::move(condition);
          emit(mir::Stmt{statement.span, std::move(save_condition)});
          emit_statement_temp_releases(condition_temp_mark, statement.span);
          condition = copy_of(condition_value, types_.bool_type());
          const BlockId then_block = new_block();
          const bool has_else = data.else_branch.valid();
          const BlockId else_block = has_else ? new_block() : BlockId{};
          const BlockId join_block = new_block();

          mir::BranchTerminator branch;
          branch.condition = std::move(condition);
          branch.then_block = then_block;
          branch.else_block = has_else ? else_block : join_block;
          set_terminator(std::move(branch));

          current_block_ = then_block;
          lower_stmt(hir_.stmt(data.then_branch));
          const bool then_falls = current_block_.valid();
          if (then_falls) set_terminator(mir::GotoTerminator{join_block});

          bool else_falls = true;  // without an `else`, the branch edge reaches the join
          if (has_else) {
            current_block_ = else_block;
            lower_stmt(hir_.stmt(data.else_branch));
            else_falls = current_block_.valid();
            if (else_falls) set_terminator(mir::GotoTerminator{join_block});
          }

          current_block_ = join_block;
          if (!then_falls && has_else && !else_falls) {
            // Every path returned: the join is unreachable and later statements are dead.
            set_terminator(mir::UnreachableTerminator{});
            current_block_ = BlockId{};
          }
        } else if constexpr (std::is_same_v<T, hir::HirWhile>) {
          const BlockId header = new_block();
          const BlockId body = new_block();
          const BlockId exit_block = new_block();
          set_terminator(mir::GotoTerminator{header});

          current_block_ = header;
          mir::Operand condition = lower_expr(data.condition);
          mir::BranchTerminator branch;
          branch.condition = std::move(condition);
          branch.then_block = body;
          branch.else_block = exit_block;
          set_terminator(std::move(branch));

          current_block_ = body;
          loop_stack_.push_back({exit_block, header});
          loop_scope_depths_.push_back(block_scopes_.size());
          lower_stmt(hir_.stmt(data.body));
          loop_scope_depths_.pop_back();
          loop_stack_.pop_back();
          if (current_block_.valid()) set_terminator(mir::GotoTerminator{header});

          current_block_ = exit_block;
        } else if constexpr (std::is_same_v<T, hir::HirFor>) {
          if (data.init.valid()) lower_stmt(hir_.stmt(data.init));

          const BlockId header = new_block();
          const BlockId body = new_block();
          const BlockId step = new_block();
          const BlockId exit_block = new_block();
          set_terminator(mir::GotoTerminator{header});

          current_block_ = header;
          if (data.condition.valid()) {
            mir::Operand condition = lower_expr(data.condition);
            set_terminator(mir::BranchTerminator{std::move(condition), body, exit_block});
          } else {
            set_terminator(mir::GotoTerminator{body});
          }

          current_block_ = body;
          loop_stack_.push_back({exit_block, step});
          loop_scope_depths_.push_back(block_scopes_.size());
          lower_stmt(hir_.stmt(data.body));
          if (current_block_.valid()) set_terminator(mir::GotoTerminator{step});

          current_block_ = step;
          // The step block is part of the loop: a guard emitted there may break out
          // before the induction update wraps.
          if (data.step.valid()) lower_stmt(hir_.stmt(data.step));
          if (current_block_.valid()) set_terminator(mir::GotoTerminator{header});
          loop_scope_depths_.pop_back();
          loop_stack_.pop_back();

          current_block_ = exit_block;
        } else if constexpr (std::is_same_v<T, hir::HirUnsafeBlock>) {
          // Statements lowered inside keep the unchecked marker; the verifier then exempts
          // them from the runtime-check requirements. A block-level `// SAFETY:` comment
          // covers every statement the block lowers.
          ++unsafe_depth_;
          if (data.has_safety_comment) ++safety_note_depth_;
          lower_stmt(hir_.stmt(data.body));
          if (data.has_safety_comment) --safety_note_depth_;
          --unsafe_depth_;
        } else if constexpr (std::is_same_v<T, hir::HirExternStore>) {
          mir::ExternStoreStmt store;
          store.name = data.name;
          store.type = data.type;
          store.value = lower_expr(data.value);
          emit(mir::Stmt{statement.span, std::move(store)});
        } else if constexpr (std::is_same_v<T, hir::HirThrow>) {
          mir::ThrowStmt thrown;
          thrown.rethrow = data.rethrow;
          if (!data.rethrow) {
            thrown.value = lower_expr(data.value);
            thrown.tag = types_.unqualified(thrown.value.type);
            // S14.1.R04.2: a null handle at the throw point raises NullReferenceException,
            // rather than entering the unwinder with nothing to catch.
            if (types_.is_class(thrown.value.type) ||
                types_.is_dynamic_interface(thrown.value.type)) {
              mir::CheckNullStmt null_check;
              null_check.pointer = thrown.value;
              null_check.fail =
                  emit_raise(types_.null_reference_exception_type(), statement.span, "null reference");
              emit(mir::Stmt{statement.span, std::move(null_check)});
            }
            if (unwind_exceptions_ && types_.is_class(thrown.tag)) {
              // Hand a thrown temporary's reference to the runtime instead of retaining it
              // and releasing it again on the throw's cleanup path: with no temporary left
              // to clean up, the throw site needs no landing pad.
              auto* place = std::get_if<mir::Place>(&thrown.value.value);
              if (place != nullptr && place->projections.empty() && place->local.valid() &&
                  place->local.value() < function_->locals.size()) {
                const mir::MirLocal& local = function_->locals[place->local.value()];
                if (local.is_temp && !local.is_transferred && !local.is_ref) {
                  function_->locals[place->local.value()].is_transferred = true;
                  thrown.value_transferred = true;
                }
              }
            }
          } else if (data.value_binding.valid() && data.tag_binding.valid()) {
            // Concrete-class `throw;`: rethrow the captured handle with its captured tag.
            thrown.raw_value = MirLocalId{data.value_binding.value()};
            thrown.tag_from_local = true;
            thrown.tag_local = MirLocalId{data.tag_binding.value()};
          }
          if (unwind_exceptions_) {
            // The throw raises immediately; the landing pad runs the scope cleanups.
            emit(mir::Stmt{statement.span, std::move(thrown)});
            emit_exception_check();
            set_terminator(mir::UnreachableTerminator{});
            current_block_ = BlockId{};
          } else {
            // Pending mode: capture/store the exception before scope cleanup so the thrown
            // value (including catch bindings and block locals) is still live; then run
            // cleanup with the pending flag already set, suppressing destructor uncaught
            // checks as on any other unwind-cleanup path.
            emit(mir::Stmt{statement.span, std::move(thrown)});
            const bool saved_cleanup = emitting_unwind_cleanup_;
            emitting_unwind_cleanup_ = true;
            emit_scope_drops(
                try_scope_depths_.empty() ? 0 : try_scope_depths_.back(),
                statement.span);
            // The runtime retained the exception value; abandon the statement's temporaries
            // (including the thrown value expression) on this path.
            if (!statement_temp_marks_.empty()) {
              emit_temp_releases_from(statement_temp_marks_.back(), statement.span);
            }
            emitting_unwind_cleanup_ = saved_cleanup;
            const BlockId target =
                exception_targets_.empty() ? ensure_unwind() : exception_targets_.back().block;
            set_terminator(mir::GotoTerminator{target});
            current_block_ = BlockId{};
          }
        } else if constexpr (std::is_same_v<T, hir::HirPara>) {
          // Sequential bootstrap: sections capture the enclosing scope and run in order.
          for (HirStmtId section : data.sections) {
            lower_stmt(hir_.stmt(section));
          }
        } else if constexpr (std::is_same_v<T, hir::HirTaskSpawn>) {
          mir::TaskSpawnStmt spawn;
          const TypeId delegate_type = function_->locals[data.delegate.value()].type;
          spawn.delegate = mir::Operand{
              delegate_type, mir::Place{MirLocalId{data.delegate.value()}, {}}};
          spawn.destination = MirLocalId{data.handle.value()};
          const TypeId stack_type = function_->locals[data.stack_bytes.value()].type;
          spawn.stack_bytes = mir::Operand{
              stack_type, mir::Place{MirLocalId{data.stack_bytes.value()}, {}}};
          emit(mir::Stmt{statement.span, std::move(spawn)});
        } else if constexpr (std::is_same_v<T, hir::HirThreadSpawn>) {
          mir::ThreadSpawnStmt spawn;
          const TypeId delegate_type = function_->locals[data.delegate.value()].type;
          spawn.delegate = mir::Operand{
              delegate_type, mir::Place{MirLocalId{data.delegate.value()}, {}}};
          spawn.destination = MirLocalId{data.handle.value()};
          spawn.blocking = data.blocking;
          emit(mir::Stmt{statement.span, std::move(spawn)});
        } else if constexpr (std::is_same_v<T, hir::HirTaskJoin>) {
          const TypeId ptr_type = types_.pointer_to(types_.byte_type());
          const TypeId handle_type = function_->locals[data.handle.value()].type;
          const MirLocalId exception_type = new_temp(ptr_type);
          const MirLocalId exception_payload = new_temp(ptr_type);
          mir::TaskJoinStmt join;
          join.handle = mir::Operand{
              handle_type, mir::Place{MirLocalId{data.handle.value()}, {}}};
          join.exception_type = exception_type;
          join.exception_payload = exception_payload;
          emit(mir::Stmt{statement.span, std::move(join)});
          {
            const MirLocalId present = new_temp(types_.bool_type());
            mir::TaskExceptionPresentStmt check;
            check.destination = present;
            check.payload = mir::Operand{
                ptr_type, mir::Place{exception_payload, {}}};
            block(current_block_).stmts.push_back(
                mir::Stmt{statement.span, std::move(check)});
            const BlockId raise = new_block();
            const BlockId cont = new_block();
            mir::BranchTerminator branch;
            branch.condition =
                mir::Operand{types_.bool_type(), mir::Place{present, {}}};
            branch.then_block = raise;
            branch.else_block = cont;
            set_terminator(std::move(branch));
            current_block_ = raise;
            if (unwind_exceptions_) {
              mir::ThrowTransferredStmt thrown;
              thrown.type_descriptor =
                  mir::Operand{ptr_type, mir::Place{exception_type, {}}};
              thrown.payload =
                  mir::Operand{ptr_type, mir::Place{exception_payload, {}}};
              emit(mir::Stmt{statement.span, std::move(thrown)});
              emit_exception_check();
            } else {
              mir::TaskPendingRethrowStmt thrown;
              thrown.type_descriptor =
                  mir::Operand{ptr_type, mir::Place{exception_type, {}}};
              thrown.payload =
                  mir::Operand{ptr_type, mir::Place{exception_payload, {}}};
              emit(mir::Stmt{statement.span, std::move(thrown)});
              emit_exception_check();
            }
            set_terminator(mir::UnreachableTerminator{});
            current_block_ = BlockId{};
            current_block_ = cont;
          }
        } else if constexpr (std::is_same_v<T, hir::HirTaskListCreate>) {
          mir::TaskListCreateStmt create;
          create.destination = MirLocalId{data.list.value()};
          create.oom_fail =
              emit_raise(types_.out_of_memory_exception_type(), statement.span, "out of memory");
          emit(mir::Stmt{statement.span, std::move(create)});
        } else if constexpr (std::is_same_v<T, hir::HirTaskListSpawn>) {
          mir::TaskListSpawnStmt spawn;
          const TypeId ptr_type = types_.pointer_to(types_.byte_type());
          const TypeId list_type = function_->locals[data.list.value()].type;
          const TypeId delegate_type = function_->locals[data.delegate.value()].type;
          spawn.list = mir::Operand{
              list_type, mir::Place{MirLocalId{data.list.value()}, {}}};
          spawn.delegate = mir::Operand{
              delegate_type, mir::Place{MirLocalId{data.delegate.value()}, {}}};
          if (data.result.valid()) {
            spawn.destination = MirLocalId{data.result.value()};
          } else {
            spawn.oom_fail = emit_raise(types_.out_of_memory_exception_type(),
                                        statement.span, "out of memory");
          }
          (void)ptr_type;
          emit(mir::Stmt{statement.span, std::move(spawn)});
        } else if constexpr (std::is_same_v<T, hir::HirTaskListJoin>) {
          const TypeId ptr_type = types_.pointer_to(types_.byte_type());
          const MirLocalId exception_type = new_temp(ptr_type);
          const MirLocalId exception_payload = new_temp(ptr_type);
          mir::TaskListJoinStmt join;
          join.list = mir::Operand{function_->locals[data.list.value()].type,
                                   mir::Place{MirLocalId{data.list.value()}, {}}};
          join.exception_type = exception_type;
          join.exception_payload = exception_payload;
          emit(mir::Stmt{statement.span, std::move(join)});
          {
            const MirLocalId present = new_temp(types_.bool_type());
            mir::TaskExceptionPresentStmt check;
            check.destination = present;
            check.payload = mir::Operand{
                ptr_type, mir::Place{exception_payload, {}}};
            block(current_block_).stmts.push_back(
                mir::Stmt{statement.span, std::move(check)});
            const BlockId raise = new_block();
            const BlockId cont = new_block();
            mir::BranchTerminator branch;
            branch.condition =
                mir::Operand{types_.bool_type(), mir::Place{present, {}}};
            branch.then_block = raise;
            branch.else_block = cont;
            set_terminator(std::move(branch));
            current_block_ = raise;
            if (unwind_exceptions_) {
              mir::ThrowTransferredStmt thrown;
              thrown.type_descriptor =
                  mir::Operand{ptr_type, mir::Place{exception_type, {}}};
              thrown.payload =
                  mir::Operand{ptr_type, mir::Place{exception_payload, {}}};
              emit(mir::Stmt{statement.span, std::move(thrown)});
              emit_exception_check();
            } else {
              mir::TaskPendingRethrowStmt thrown;
              thrown.type_descriptor =
                  mir::Operand{ptr_type, mir::Place{exception_type, {}}};
              thrown.payload =
                  mir::Operand{ptr_type, mir::Place{exception_payload, {}}};
              emit(mir::Stmt{statement.span, std::move(thrown)});
              emit_exception_check();
            }
            set_terminator(mir::UnreachableTerminator{});
            current_block_ = BlockId{};
            current_block_ = cont;
          }
        } else if constexpr (std::is_same_v<T, hir::HirTaskBoundaryCapture>) {
          mir::TaskBoundaryCaptureStmt capture;
          capture.binding = mir::Operand{
              function_->locals[data.binding.value()].type,
              mir::Place{MirLocalId{data.binding.value()}, {}}};
          emit(mir::Stmt{statement.span, std::move(capture)});
        } else if constexpr (std::is_same_v<T, hir::HirTry>) {
          lower_try(data, statement.span);
        } else if constexpr (std::is_same_v<T, hir::HirUnreachable>) {
          set_terminator(mir::UnreachableTerminator{});
          current_block_ = BlockId{};
        } else if constexpr (std::is_same_v<T, hir::HirBreak>) {
          if (loop_stack_.empty()) internal("break outside a loop reached MIR lowering");
          emit_scope_drops(loop_scope_depths_.empty() ? 0 : loop_scope_depths_.back(),
                           statement.span);
          set_terminator(mir::GotoTerminator{loop_stack_.back().break_target});
          current_block_ = BlockId{};
        } else if constexpr (std::is_same_v<T, hir::HirContinue>) {
          if (loop_stack_.empty()) internal("continue outside a loop reached MIR lowering");
          emit_scope_drops(loop_scope_depths_.empty() ? 0 : loop_scope_depths_.back(),
                           statement.span);
          set_terminator(mir::GotoTerminator{loop_stack_.back().continue_target});
          current_block_ = BlockId{};
        }
      }, statement.data);

  statement_temp_marks_.pop_back();
  // Release owned temporaries created by this statement's expressions.
  emit_statement_temp_releases(temp_mark, statement.span);
  // Record that a member-init step finished constructing its field (unwind drops it).
  if (current_block_.valid()) {
    const auto mark = hir_.constructed_field_marks.find(statement.id.value());
    if (mark != hir_.constructed_field_marks.end()) {
      const auto set_flag = [&](MirLocalId flag) {
        mir::AssignStmt set;
        set.place = mir::Place{flag, {}};
        set.rvalue = mir::Operand{types_.bool_type(), mir::BoolConstant{true}};
        emit(mir::Stmt{statement.span, std::move(set)});
      };
      if (mark->second == hir::kAllFieldsConstructed) {
        for (const auto& [index, flag] : field_flags_) {
          (void)index;
          set_flag(flag);
        }
      } else {
        const auto flag = field_flags_.find(mark->second);
        if (flag != field_flags_.end()) set_flag(flag->second);
      }
    }
    // A body assignment directly constructs a struct field through its assignment hook:
    // treat the field as constructed once the assignment completed.
    if (ctor_this_.valid()) {
      if (const auto* assign = std::get_if<hir::HirAssign>(&statement.data);
          assign != nullptr && assign->place.local == ctor_this_ &&
          assign->place.projections.size() == 2 &&
          assign->place.projections[0].kind == hir::HirProjection::Kind::Deref &&
          (assign->place.projections[1].kind == hir::HirProjection::Kind::Field ||
           assign->place.projections[1].kind ==
               hir::HirProjection::Kind::VariantPayload)) {
        const hir::HirProjection& member = assign->place.projections[1];
        const std::uint32_t key =
            member.kind == hir::HirProjection::Kind::Field
                ? member.field
                : hir::payload_mark(member.field, member.payload_index);
        const auto flag = field_flags_.find(key);
        if (flag != field_flags_.end()) {
          mir::AssignStmt set;
          set.place = mir::Place{flag->second, {}};
          set.rvalue = mir::Operand{types_.bool_type(), mir::BoolConstant{true}};
          emit(mir::Stmt{statement.span, std::move(set)});
        }
      }
    }
  }
}

void MirLowering::emit_statement_temp_releases(std::size_t mark, Span span) {
  emit_temp_releases_from(mark, span);
  if (statement_temps_.size() > mark) statement_temps_.resize(mark);
}

void MirLowering::emit_temp_releases_from(std::size_t mark, Span span) {
  if (!current_block_.valid()) return;
  for (std::size_t i = statement_temps_.size(); i > mark; --i) {
    const MirLocalId id = statement_temps_[i - 1];
    if (!id.valid() || id.value() >= function_->locals.size()) continue;
    bool constructing = false;
    for (MirLocalId candidate : constructing_temps_) {
      if (candidate.value() == id.value()) {
        constructing = true;
        break;
      }
    }
    if (constructing) continue;  // partially constructed: the destructor must not run
    if (function_->locals[id.value()].is_transferred) continue;
    const TypeId type = function_->locals[id.value()].type;
    if (const auto count = array_init_counts_.find(id.value());
        count != array_init_counts_.end()) {
      emit_array_prefix_drop(id, type, count->second, span);
      continue;
    }
    if (types_.is_struct(type) && contains_user_destructor(type)) {
      // A struct temporary owns its fields through the destructor walk (the single
      // release path), so the user destructor and the field drops both run here.
      emit_struct_drop(id, span);
      continue;
    }
    if (!release_needed(type)) continue;
    mir::Place place{id, {}};
    emit(mir::Stmt{span, mir::ReleaseStmt{mir::Operand{type, place}}});
    if (types_.is_variant(type) || types_.kind(type) == TypeKind::Array) {
      // ClearStmt accepts only handle-like locals; zero a variant/array bitwise without RC.
      mir::AssignStmt zero;
      zero.place = place;
      zero.rvalue = mir::ZeroRvalue{type};
      zero.moves = true;
      emit(mir::Stmt{span, std::move(zero)});
    } else {
      emit(mir::Stmt{span, mir::ClearStmt{place, type}});
    }
  }
}

}  // namespace muc
