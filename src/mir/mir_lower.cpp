// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      MirLowering implementation
// not:       see mir/mir_lower.hpp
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

mir::Operand void_operand(TypeId type) { return mir::Operand{type, mir::VoidValue{}}; }

}  // namespace

MirLowering::MirLowering(const hir::HirUnit& hir, const TypeTable& types,
                         const StringInterner& interner, bool overflow_checks,
                         bool bounds_checks, bool null_checks, bool debug_assertions)
    : overflow_checks_(overflow_checks),
      bounds_checks_(bounds_checks),
      null_checks_(null_checks),
      debug_assertions_(debug_assertions),
      hir_(hir),
      types_(types),
      interner_(interner) {}

void MirLowering::internal(const char* message) { throw std::logic_error(message); }

mir::MirUnit MirLowering::lower() {
  mir::MirUnit unit;
  for (std::size_t i = 0; i < hir_.function_count(); ++i) {
    unit.functions.push_back(lower_function(hir_.function(FuncId{static_cast<std::uint32_t>(i)}), i));
  }
  mark_ref_return_values(unit);
  insert_class_rc(unit);
  protect_destructors(unit);
  unit.destructors = hir_.destructors;
  for (const hir::DefinedGlobal& global : hir_.defined_globals) {
    mir::MirDefinedGlobal lowered_global;
    lowered_global.name = global.name;
    lowered_global.type = global.type;
    lowered_global.initializer.kind =
        static_cast<mir::MirGlobalInitializer::Kind>(global.initializer.kind);
    lowered_global.initializer.bits = global.initializer.bits;
    unit.defined_globals.push_back(lowered_global);
  }
  for (const hir::HirUnit::Conformance& conformance : hir_.conformances) {
    mir::MirUnit::Conformance lowered;
    lowered.concrete = conformance.concrete;
    lowered.interface_type = conformance.interface_type;
    lowered.methods = conformance.methods;
    unit.conformances.push_back(std::move(lowered));
  }
  return unit;
}

namespace {

TypeId mirror_place_type(const TypeTable& types, const mir::MirFunction& function,
                         const mir::Place& place) {
  TypeId type = function.locals.at(place.local.value()).type;
  for (const mir::Projection& projection : place.projections) {
    switch (projection.kind) {
      case mir::Projection::Kind::Index:
      case mir::Projection::Kind::DynamicIndex:
      case mir::Projection::Kind::PtrIndex:
        if (types.kind(type) == TypeKind::Array ||
            types.is_dynamic_array(type) || types.is_pointer(type)) {
          type = types.info(type).element;
        }
        break;
      case mir::Projection::Kind::Deref:
        if (!types.is_class(type)) type = types.info(type).element;
        break;
      case mir::Projection::Kind::Field:
        if (projection.field < types.info(type).fields.size()) {
          type = types.info(type).fields[projection.field].type;
        }
        break;
      case mir::Projection::Kind::VariantTag: type = types.int_type(); break;
      case mir::Projection::Kind::VariantPayload: {
        const TypeInfo& info = types.info(type);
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

}  // namespace

bool MirLowering::managed_value(TypeId type) const {
  // A struct with a user destructor owns its fields: the destructor (emit_struct_drop) is the
  // single release path, so the whole-value machinery must not release through it as well.
  if (types_.is_struct(type) && hir_.destructors.contains(type.value())) return false;
  return types_.needs_lifecycle(type);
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
      if (!local.is_param || local.is_receiver || local.is_move_param) return false;
      const TypeId type = local.type;
      return types_.is_class(type) || types_.is_interface_value(type) ||
             types_.is_dynamic_array(type) || types_.is_delegate(type) ||
             types_.is_weak(type);
    };
    const auto owned_param = [&](const mir::MirLocal& local) {
      return local.is_move_param || by_value_handle_param(local);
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
          const TypeId destination =
              mirror_place_type(types_, function, assign->place);
          const bool zero_initialization =
              std::holds_alternative<mir::ZeroRvalue>(assign->rvalue);
          // A transferred temporary already handed its previous value to a callee; moving
          // the next iteration's value into it must not release that old transfer.
          const bool transferred_destination =
              assign->moves && assign->place.projections.empty() &&
              assign->place.local.valid() &&
              assign->place.local.value() < function.locals.size() &&
              function.locals[assign->place.local.value()].is_transferred;
          if (managed_value(destination) && !zero_initialization) {
            if (const auto* operand = std::get_if<mir::Operand>(&assign->rvalue)) {
              const bool null_source =
                  std::holds_alternative<mir::NullConstant>(operand->value);
              if (!assign->moves && !null_source) {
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
    mir::BasicBlock& entry = function.blocks[function.entry.value()];
    entry.stmts.insert(entry.stmts.begin(),
                       mir::Stmt{function.span, mir::SetExceptionPendingStmt{false}});
    entry.stmts.insert(entry.stmts.begin(),
                       mir::Stmt{function.span,
                                 mir::ExceptionStateStmt{saved_value, saved_tag}});
    entry.stmts.insert(
        entry.stmts.begin(),
        mir::Stmt{function.span, mir::ExceptionPendingStmt{saved}});
    for (mir::BasicBlock& block : function.blocks) {
      if (!block.terminator) continue;
      if (!std::holds_alternative<mir::ReturnTerminator>(*block.terminator)) continue;
      block.stmts.push_back(
          mir::Stmt{function.span, mir::RestoreExceptionStateStmt{saved_value, saved_tag}});
      block.stmts.push_back(
          mir::Stmt{function.span, mir::RestoreExceptionPendingStmt{saved}});
    }
  }
}

mir::MirFunction MirLowering::lower_function(const hir::HirFunction& function, std::size_t index) {
  mir::MirFunction lowered;
  lowered.id = FuncId{static_cast<std::uint32_t>(index)};
  lowered.name = function.name;
  lowered.return_type = function.return_type;
  lowered.returns_ref = function.returns_ref;
  lowered.is_extern = function.is_extern;
  lowered.is_export = function.is_export;
  lowered.is_unsafe = function.is_unsafe;
  lowered.is_noexcept = function.is_noexcept;
  lowered.is_variadic = function.is_variadic;
  lowered.span = function.body.valid() ? hir_.stmt(function.body).span : function.locals.empty()
                                                    ? Span{}
                                                    : function.locals.front().span;
  const bool class_receiver = function.is_class_method && !function.params.empty();
  const bool implicit_receiver =
      !function.params.empty() &&
      interner_.view(function.locals[function.params.front().value()].name) == "this";
  for (std::size_t i = 0; i < function.locals.size(); ++i) {
    const hir::HirLocal& local = function.locals[i];
    lowered.locals.push_back({local.name, local.type, local.is_param, false, false, false});
    lowered.locals.back().span = local.span;
    if ((class_receiver || implicit_receiver) && i == function.params.front().value()) {
      lowered.locals.back().is_receiver = true;
    }
    lowered.locals.back().is_move_param =
        local.is_param && !local.is_ref && local.mode == hir::ParamMode::Move;
    lowered.locals.back().is_ref = local.is_ref;
    // Compiler-generated locals use a `$` prefix; pointer bindings among them (`$env`,
    // `$this`, `$self`, `$ref`, ...) are managed and aligned by lowering.
    const std::string_view local_name = interner_.view(local.name);
    lowered.locals.back().is_trusted =
        !local_name.empty() && local_name.front() == '$';
  }
  for (LocalId param : function.params) lowered.params.push_back(MirLocalId{param.value()});

  function_ = &lowered;
  unsafe_depth_ = 0;
  function_unsafe_ = function.is_unsafe;
  block_scopes_.clear();
  statement_temps_.clear();
  // Local ids are per function; a previous function's initialized set must not leak.
  initialized_locals_.clear();
  current_block_ = BlockId{};
  function_unwind_ = BlockId{};
  exception_targets_.clear();
  ctor_cleanup_ = BlockId{};
  field_flags_.clear();
  ctor_this_ = LocalId{};
  if (function.body.valid()) {
    lowered.entry = new_block();
    current_block_ = lowered.entry;
    const auto has_struct_dtor = [&](TypeId type) {
      return types_.is_struct(type) && hir_.destructors.contains(type.value());
    };
    const std::function<bool(TypeId)> has_dtor_field = [&](TypeId type) -> bool {
      if (!types_.is_struct(type)) return false;
      for (const StructField& field : types_.info(type).fields) {
        if (has_struct_dtor(field.type) || has_dtor_field(field.type)) return true;
      }
      return false;
    };
    top_level_locals_.assign(lowered.locals.size(), false);
    std::vector<bool>& top_level = top_level_locals_;
    if (function.is_constructor && types_.valid(function.constructor_owner)) {
      // Fields that are structs with destructors need a "construction finished" flag so an
      // unwind drops only the fields whose constructor returned (S07.2.R04.3/R04.4).
      bool needs_cleanup = false;
      for (const StructField& field : types_.info(function.constructor_owner).fields) {
        if (types_.is_struct(field.type) ? contains_user_destructor(field.type)
                                         : managed_value(field.type)) {
          needs_cleanup = true;
          break;
        }
      }
      if (needs_cleanup) {
        ctor_cleanup_ = new_block();
        if (!function_unwind_.valid()) function_unwind_ = new_block();
        if (!function.params.empty()) ctor_this_ = function.params.front();
        const auto& fields = types_.info(function.constructor_owner).fields;
        for (std::size_t i = 0; i < fields.size(); ++i) {
          if (!types_.is_struct(fields[i].type) ||
              !contains_user_destructor(fields[i].type)) {
            continue;
          }
          const MirLocalId flag = new_temp(types_.bool_type());
          field_flags_[static_cast<std::uint32_t>(i)] = flag;
          mir::AssignStmt zero;
          zero.place = mir::Place{flag, {}};
          zero.rvalue = mir::Operand{types_.bool_type(), mir::BoolConstant{false}};
          emit(mir::Stmt{lowered.span, std::move(zero)});
        }
      }
    }
    if (const auto* body = std::get_if<hir::HirBlock>(&hir_.stmt(function.body).data)) {
      for (HirStmtId child : body->stmts) {
        if (const auto* decl = std::get_if<hir::HirLocalDecl>(&hir_.stmt(child).data)) {
          if (decl->local.valid() && decl->local.value() < top_level.size()) {
            top_level[decl->local.value()] = true;
          }
        }
        if (const auto* group = std::get_if<hir::HirStmtGroup>(&hir_.stmt(child).data)) {
          for (HirStmtId member : group->stmts) {
            if (const auto* decl =
                    std::get_if<hir::HirLocalDecl>(&hir_.stmt(member).data)) {
              if (!decl->local.valid() || decl->local.value() >= top_level.size()) {
                continue;
              }
              const InternedString name = lowered.locals[decl->local.value()].name;
              if (name.valid() && interner_.view(name).rfind("$tmp", 0) == 0) {
                continue;  // group-scoped materialization temporary
              }
              top_level[decl->local.value()] = true;
            }
          }
        }
      }
    }
    // By-value struct parameters own their copy; the return-path pass below drops them.
    // S05.2.R04.12: structural-mutation entries reject active borrows. `const` methods and
    // the borrow-only surface (subscript, cursor protocol, construction/destruction) are
    // read-only or structure-neutral and stay silent.
    const auto borrow_check = [&](TypeId type, mir::Place place) {
      mir::BorrowCheckStmt check;
      check.value = mir::Operand{type, std::move(place)};
      check.fail = emit_raise(types_.borrow_conflict_error_type(), lowered.span);
      emit(mir::Stmt{lowered.span, std::move(check)});
    };
    if (function.is_class_method && !function.is_const_method && !function.params.empty()) {
      const std::string_view full = interner_.view(function.name);
      const std::size_t dot = full.rfind('.');
      const std::string_view method = dot == std::string_view::npos ? full : full.substr(dot + 1);
      // `__op_index_<n>` is the mangled `operator[]`: the borrow-only subscript role
      // (S05.2.R04.16); cursor protocol and construction/destruction are structure-neutral.
      const bool borrow_only =
          method.starts_with("__op_index") || method == "next" || method == "current" ||
          method == "iterator" || method == "__ctor" || method == "__dtor";
      if (!borrow_only) {
        const LocalId self = function.params.front();
        borrow_check(lowered.locals[self.value()].type,
                     mir::Place{MirLocalId{self.value()}, {}});
      }
    }
    for (LocalId param : function.params) {
      const hir::HirLocal& local = function.locals[param.value()];
      if (!local.is_ref || local.is_const) continue;
      const TypeId owner = types_.info(lowered.locals[param.value()].type).element;
      if (!types_.is_class(owner) && !types_.is_dynamic_array(owner)) continue;
      mir::Place place{MirLocalId{param.value()}, {}};
      place.projections.push_back(
          mir::Projection{mir::Projection::Kind::Deref, MirLocalId{}, 0});
      borrow_check(owner, std::move(place));
    }
    // Zero struct locals that own a destructor so every return path can drop safely.
    for (std::size_t i = 0; i < lowered.locals.size(); ++i) {
      const mir::MirLocal& local = lowered.locals[i];
      if (local.is_param ||
          (!has_struct_dtor(local.type) && !has_dtor_field(local.type))) {
        continue;
      }
      mir::AssignStmt zero;
      zero.place = mir::Place{MirLocalId{static_cast<std::uint32_t>(i)}, {}};
      zero.rvalue = mir::ZeroRvalue{local.type};
      emit(mir::Stmt{lowered.span, std::move(zero)});
    }
    lower_stmt(hir_.stmt(function.body));

    // A straight-line function may fall off its end; HIR rejects that for non-void functions,
    // and the verifier re-checks the return type, so lowering only needs a terminal here.
    if (current_block_.valid() && !block(current_block_).terminator) {
      if (types_.is_void(lowered.return_type)) {
        set_terminator(mir::ReturnTerminator{});
      } else {
        // All paths returned; a trailing block without predecessors is dead.
        set_terminator(mir::UnreachableTerminator{});
      }
    }
    if (function_unwind_.valid()) {
      current_block_ = function_unwind_;
      // Only the entry point reports an uncaught exception; other functions return a default
      // value with the pending flag set so callers can continue unwinding.
      if (interner_.view(function.name) == "main" || lowered.is_noexcept) {
        mir::Stmt uncaught{lowered.span, mir::UncaughtCheckStmt{}};
        block(current_block_).stmts.push_back(std::move(uncaught));
      }
      if (types_.is_void(lowered.return_type)) {
        set_terminator(mir::ReturnTerminator{});
      } else {
        const MirLocalId fallback = new_temp(lowered.return_type);
        mir::AssignStmt zero;
        zero.place = mir::Place{fallback, {}};
        zero.rvalue = mir::ZeroRvalue{lowered.return_type};
        emit(mir::Stmt{lowered.span, std::move(zero)});
        mir::ReturnTerminator ret;
        ret.has_value = true;
        ret.value = mir::Operand{lowered.return_type, mir::Place{fallback, {}}};
        set_terminator(std::move(ret));
      }
    }

    // Run struct destructors in reverse declaration order before each return.
    const auto is_lifecycle_hook = [&](const auto& hooks) {
      for (const auto& [type, id] : hooks) {
        if (id == lowered.id) return true;
      }
      return false;
    };
    const bool lifecycle_hook =
        is_lifecycle_hook(hir_.copy_constructors) ||
        is_lifecycle_hook(hir_.move_constructors) ||
        is_lifecycle_hook(hir_.copy_assignments) ||
        is_lifecycle_hook(hir_.move_assignments);
    const std::size_t local_count = lowered.locals.size();
    for (mir::BasicBlock& bb : lowered.blocks) {
      if (!bb.terminator) continue;
      if (!std::holds_alternative<mir::ReturnTerminator>(*bb.terminator)) continue;
      for (std::size_t i = local_count; i-- > 0;) {
        const mir::MirLocal& local = lowered.locals[i];
        if (local.is_transferred) continue;
        if (!has_struct_dtor(local.type)) continue;
        if (local.is_param && lifecycle_hook) continue;
        if (!local.is_param &&
            (i >= top_level_locals_.size() || !top_level[i])) {
          continue;
        }
        const auto destructor = hir_.destructors.find(local.type.value());
        if (destructor == hir_.destructors.end()) continue;
        const TypeId pointer_type = types_.pointer_to(local.type);
        const MirLocalId pointer = new_temp(pointer_type);
        mir::AssignStmt address;
        address.place = mir::Place{pointer, {}};
        address.rvalue = mir::AddressRvalue{
            mir::Place{MirLocalId{static_cast<std::uint32_t>(i)}, {}}};
        bb.stmts.push_back(mir::Stmt{lowered.span, std::move(address)});
        mir::CallStmt call;
        call.callee = destructor->second;
        call.args.push_back(mir::Operand{pointer_type, mir::Place{pointer, {}}});
        bb.stmts.push_back(mir::Stmt{lowered.span, std::move(call)});
      }
    }
    fill_ctor_cleanup(function);
  }

  function_ = nullptr;
  return lowered;
}

bool MirLowering::contains_user_destructor(TypeId type) const {
  if (!types_.valid(type)) return false;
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

bool MirLowering::release_needed(TypeId type) const {
  if (managed_value(type)) return true;
  // A static array has no handle to release, but its leaves may still own destructors.
  return types_.kind(type) == TypeKind::Array && contains_user_destructor(type);
}

bool MirLowering::emit_struct_drop(LocalId local, Span span) {
  const TypeId type = function_->locals[local.value()].type;
  if (!types_.is_struct(type)) return false;
  if (!current_block_.valid() || block(current_block_).terminator) return false;
  // A struct with no user destructor still destroys its fields: recurse into fields that
  // have a user destructor (directly or nested). Managed fields without a destructor are
  // released by the recursive walk as well.
  if (!contains_user_destructor(type)) return false;
  const auto drop_place = [&](const auto& self, const mir::Place& place,
                              TypeId place_type) -> void {
    if (types_.is_struct(place_type)) {
      const TypeInfo& info = types_.info(place_type);
      if (const auto dtor = hir_.destructors.find(place_type.value());
          dtor != hir_.destructors.end()) {
        const TypeId pointer_type = types_.pointer_to(place_type);
        const MirLocalId pointer = new_temp(pointer_type);
        mir::AssignStmt address;
        address.place = mir::Place{pointer, {}};
        address.rvalue = mir::AddressRvalue{place};
        emit(mir::Stmt{span, std::move(address)});
        mir::CallStmt call;
        call.callee = dtor->second;
        call.args.push_back(mir::Operand{pointer_type, mir::Place{pointer, {}}});
        emitting_drop_ = true;
        emit(mir::Stmt{span, std::move(call)});
        // Destructors are implicitly noexcept: an escaping exception terminates.
        emit(mir::Stmt{span, mir::UncaughtCheckStmt{}});
        emitting_drop_ = false;
      }
      for (std::size_t i = info.fields.size(); i-- > 0;) {
        const TypeId field_type = info.fields[i].type;
        mir::Place field_place = place;
        field_place.projections.push_back(mir::Projection{
            mir::Projection::Kind::Field, MirLocalId{},
            static_cast<std::uint32_t>(i)});
        if (types_.is_struct(field_type)) {
          if (this->contains_user_destructor(field_type)) self(self, field_place, field_type);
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
  drop_place(drop_place, mir::Place{MirLocalId{local.value()}, {}}, type);
  return true;
}

void MirLowering::emit_raw_drop(const mir::Place& place, TypeId type, Span span) {
  mir::BasicBlock& bb = block(current_block_);
  if (types_.is_struct(type)) {
    const TypeInfo& info = types_.info(type);
    if (const auto dtor = hir_.destructors.find(type.value());
        dtor != hir_.destructors.end()) {
      const TypeId pointer_type = types_.pointer_to(type);
      const MirLocalId pointer = new_temp(pointer_type);
      mir::AssignStmt address;
      address.place = mir::Place{pointer, {}};
      address.rvalue = mir::AddressRvalue{place};
      bb.stmts.push_back(mir::Stmt{span, std::move(address)});
      mir::CallStmt call;
      call.callee = dtor->second;
      call.args.push_back(mir::Operand{pointer_type, mir::Place{pointer, {}}});
      bb.stmts.push_back(mir::Stmt{span, std::move(call)});
    }
    for (std::size_t i = info.fields.size(); i-- > 0;) {
      const TypeId field_type = info.fields[i].type;
      mir::Place field_place = place;
      field_place.projections.push_back(mir::Projection{
          mir::Projection::Kind::Field, MirLocalId{}, static_cast<std::uint32_t>(i)});
      if (types_.is_struct(field_type)) {
        if (contains_user_destructor(field_type)) emit_raw_drop(field_place, field_type, span);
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

void MirLowering::fill_ctor_cleanup(const hir::HirFunction& function) {
  if (!ctor_cleanup_.valid()) return;
  const TypeId owner = function.constructor_owner;
  if (!types_.valid(owner) || function.params.empty()) return;
  current_block_ = ctor_cleanup_;
  const auto& info = types_.info(owner);
  const MirLocalId self{function.params.front().value()};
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
      if (include_top_level || it->value() >= top_level_locals_.size() ||
          !top_level_locals_[it->value()]) {
        if (pending_init_locals_.contains(it->value())) continue;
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
            continue;
          }
        }
        const TypeId type = function_->locals[it->value()].type;
        const bool dropped_fields = emit_struct_drop(*it, span);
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
  }
}

void MirLowering::mark_ref_return_values(mir::MirUnit& unit) {
  const auto mark = [](mir::MirFunction& function, MirLocalId id) {
    if (!id.valid() || id.value() >= function.locals.size()) return false;
    if (function.locals[id.value()].is_ref) return false;
    function.locals[id.value()].is_ref = true;
    return true;
  };
  bool changed = true;
  while (changed) {
    changed = false;
    for (mir::MirFunction& function : unit.functions) {
      for (mir::BasicBlock& block : function.blocks) {
        for (mir::Stmt& statement : block.stmts) {
          if (const auto* call = std::get_if<mir::CallStmt>(&statement.data)) {
            if (!call->has_destination || !call->callee.valid() ||
                call->callee.value() >= unit.functions.size()) {
              continue;
            }
            if (unit.functions[call->callee.value()].returns_ref) {
              changed = mark(function, call->destination.local) || changed;
            }
            continue;
          }
          const auto* assign = std::get_if<mir::AssignStmt>(&statement.data);
          if (assign == nullptr || !assign->place.projections.empty()) continue;
          const auto* operand = std::get_if<mir::Operand>(&assign->rvalue);
          const mir::Operand* value = operand;
          if (value == nullptr) {
            if (const auto* cast = std::get_if<mir::CastRvalue>(&assign->rvalue)) {
              value = &cast->operand;
            }
          }
          if (value == nullptr) continue;
          const auto* place = std::get_if<mir::Place>(&value->value);
          if (place == nullptr || !place->projections.empty() ||
              !place->local.valid() || place->local.value() >= function.locals.size()) {
            continue;
          }
          if (!function.locals[place->local.value()].is_ref) continue;
          changed = mark(function, assign->place.local) || changed;
        }
      }
    }
  }
}

mir::MemIntrinsic MirLowering::mem_intrinsic(    FuncId callee, const std::vector<mir::Operand>& args) const {
  const hir::HirFunction& function = hir_.function(callee);
  if (!function.is_extern || args.size() != 3) return mir::MemIntrinsic::None;
  const std::string_view name = interner_.view(function.name);
  const auto pointer = [&](const mir::Operand& arg) {
    return types_.is_pointer(arg.type) || types_.is_null(arg.type);
  };
  const auto integer = [&](const mir::Operand& arg) {
    return types_.is_integer(arg.type) || types_.is_enum(arg.type);
  };
  if (name == "memcpy" && pointer(args[0]) && pointer(args[1]) && integer(args[2])) {
    return mir::MemIntrinsic::Copy;
  }
  if (name == "memmove" && pointer(args[0]) && pointer(args[1]) && integer(args[2])) {
    return mir::MemIntrinsic::Move;
  }
  if (name == "memset" && pointer(args[0]) && integer(args[1]) && integer(args[2])) {
    return mir::MemIntrinsic::Fill;
  }
  if (name == "memcmp" && pointer(args[0]) && pointer(args[1]) && integer(args[2])) {
    return mir::MemIntrinsic::Compare;
  }
  return mir::MemIntrinsic::None;
}

void MirLowering::lower_stmt(const hir::HirStmt& statement) {
  if (!current_block_.valid()) return;  // dead code after a return

  const std::size_t temp_mark = statement_temps_.size();
  statement_temp_marks_.push_back(temp_mark);
  std::visit(
      [&](const auto& data) {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, hir::HirBlock>) {
          std::vector<LocalId> declared;
          for (HirStmtId child : data.stmts) {
            if (const auto* decl =
                    std::get_if<hir::HirLocalDecl>(&hir_.stmt(child).data)) {
              if (decl->local.valid()) declared.push_back(decl->local);
            }
            if (const auto* group =
                    std::get_if<hir::HirStmtGroup>(&hir_.stmt(child).data)) {
              for (HirStmtId member : group->stmts) {
                if (const auto* decl =
                        std::get_if<hir::HirLocalDecl>(&hir_.stmt(member).data)) {
                  if (!decl->local.valid() ||
                      decl->local.value() >= function_->locals.size()) {
                    continue;
                  }
                  // `$tmp*` locals are scoped and dropped by the group itself.
                  const InternedString name =
                      function_->locals[decl->local.value()].name;
                  if (name.valid() && interner_.view(name).rfind("$tmp", 0) == 0) {
                    continue;
                  }
                  declared.push_back(decl->local);
                }
              }
            }
          }
          for (LocalId scoped : declared) {
            if (!scoped.valid() || scoped.value() >= function_->locals.size()) continue;
            const bool top = scoped.value() < top_level_locals_.size() &&
                             top_level_locals_[scoped.value()];
            if (!top) function_->locals[scoped.value()].block_scoped = true;
          }
          block_scopes_.push_back(std::move(declared));
          for (HirStmtId child : data.stmts) {
            lower_stmt(hir_.stmt(child));
          }
          emit_scope_drops(block_scopes_.size() - 1, statement.span);
          block_scopes_.pop_back();
        } else if constexpr (std::is_same_v<T, hir::HirTagCheck>) {
          TypeId variant_type = types_.error_type();
          mir::Place variant = lower_place(data.variant, &variant_type, statement.span);
          mir::TagCheckStmt check;
          check.value = mir::Operand{variant_type, std::move(variant)};
          check.alternative = data.alternative;
          check.fail = emit_raise(types_.borrow_conflict_error_type(), statement.span);
          emit(mir::Stmt{statement.span, std::move(check)});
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
          const auto materialization_temp = [&](LocalId id) {
            if (!id.valid() || id.value() >= function_->locals.size()) return false;
            const InternedString name = function_->locals[id.value()].name;
            if (!name.valid()) return false;
            return interner_.view(name).rfind("$tmp", 0) == 0;
          };
          for (std::size_t i = 0; i + 1 < data.stmts.size(); ++i) {
            const hir::HirStmt& member = hir_.stmt(data.stmts[i]);
            if (const auto* decl = std::get_if<hir::HirLocalDecl>(&member.data)) {
              if (materialization_temp(decl->local)) declared.push_back(decl->local);
            } else if (const auto* assign = std::get_if<hir::HirAssign>(&member.data)) {
              // Materialized temporaries are introduced by a pending whole-local assign.
              if (assign->place.projections.empty() &&
                  materialization_temp(assign->place.local)) {
                declared.push_back(assign->place.local);
              }
            }
          }
          for (LocalId scoped : declared) {
            if (!scoped.valid() || scoped.value() >= function_->locals.size()) continue;
            function_->locals[scoped.value()].block_scoped = true;
          }
          block_scopes_.push_back(std::move(declared));
          for (HirStmtId child : data.stmts) {
            lower_stmt(hir_.stmt(child));
          }
          emit_scope_drops(block_scopes_.size() - 1, statement.span);
          block_scopes_.pop_back();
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
                hir_.destructors.contains(local.type.value());
            if (struct_dtor || (!local.is_param && managed_value(local.type))) {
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
              if (!transfer_temp) {
                if (const auto* place = std::get_if<mir::Place>(&value.value);
                    place != nullptr && place->projections.empty() &&
                    place->local.valid() &&
                    place->local.value() < function_->locals.size() &&
                    (function_->locals[place->local.value()].is_temp ||
                     function_->locals[place->local.value()].block_scoped) &&
                    (types_.is_class(value.type) ||
                     types_.is_interface_value(value.type) ||
                     types_.is_delegate(value.type) ||
                     types_.is_dynamic_array(value.type) ||
                     types_.is_variant(value.type))) {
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
                  if (temp_place.has_value()) {
                    const TypeId cleared_type = hir_.expr(data.value).type;
                    if (types_.is_variant(cleared_type)) {
                      mir::AssignStmt zero;
                      zero.place = *temp_place;
                      zero.rvalue = mir::ZeroRvalue{cleared_type};
                      zero.moves = true;
                      emit(mir::Stmt{statement.span, std::move(zero)});
                    } else {
                      emit(mir::Stmt{
                          statement.span,
                          mir::ClearStmt{*temp_place, cleared_type}});
                    }
                  } else {
                    const auto* read =
                        std::get_if<hir::HirPlaceRead>(&hir_.expr(data.value).data);
                    TypeId source_type = types_.error_type();
                    mir::Place source =
                        lower_place(read->place, &source_type, statement.span);
                    mir::AssignStmt clear;
                    clear.place = std::move(source);
                    clear.rvalue = mir::ZeroRvalue{source_type};
                    clear.moves = types_.is_variant(source_type);
                    emit(mir::Stmt{statement.span, std::move(clear)});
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
            std::unordered_set<std::uint32_t>& set;
            std::uint32_t id;
            ~MarkInitialized() { set.insert(id); }
          } mark_initialized{initialized_locals_, data.local.value()};
          const hir::HirExpr& init_expr = hir_.expr(data.init);
          if (const auto* move = std::get_if<hir::HirMove>(&init_expr.data);
              move != nullptr && managed_value(init_expr.type)) {
            TypeId source_type = types_.error_type();
            mir::Place source = lower_place(move->place, &source_type, statement.span);
            mir::AssignStmt assign;
            assign.place = mir::Place{MirLocalId{data.local.value()}, {}};
            assign.rvalue = mir::Operand{init_expr.type, source};
            assign.moves = true;
            emit(mir::Stmt{statement.span, std::move(assign)});
            mir::ClearStmt clear;
            clear.place = std::move(source);
            clear.type = source_type;
            emit(mir::Stmt{statement.span, std::move(clear)});
            return;
          }
          if (const auto* literal = std::get_if<hir::HirStructLiteral>(&init_expr.data)) {
            // Zero the whole value first so empty literals still initialize the local and
            // omitted fields are well defined.
            mir::AssignStmt zero;
            zero.place = mir::Place{MirLocalId{data.local.value()}, {}};
            zero.rvalue = mir::ZeroRvalue{init_expr.type};
            emit(mir::Stmt{statement.span, std::move(zero)});
            for (std::size_t i = 0; i < literal->fields.size(); ++i) {
              mir::Place place{
                  MirLocalId{data.local.value()},
                  {mir::Projection{mir::Projection::Kind::Field, MirLocalId{},
                                   static_cast<std::uint32_t>(i)}}};
              mir::AssignStmt store;
              store.place = std::move(place);
              store.rvalue = lower_expr(literal->fields[i]);
              emit(mir::Stmt{statement.span, std::move(store)});
            }
            return;
          }
          if (const auto* literal = std::get_if<hir::HirArrayLiteral>(&init_expr.data)) {
            // Array literals are only allowed as initializers; store element by element so the
            // index projection stays the single representation of element access.
            for (std::size_t i = 0; i < literal->elements.size(); ++i) {
              const MirLocalId index = new_temp(types_.isize_type());
              mir::AssignStmt store_index;
              store_index.place = mir::Place{index, {}};
              store_index.rvalue = mir::Operand{types_.isize_type(), mir::IntConstant{i}};
              emit(mir::Stmt{statement.span, std::move(store_index)});

              mir::Place place{MirLocalId{data.local.value()},
                               {mir::Projection{mir::Projection::Kind::Index, index}}};
              mir::AssignStmt store;
              store.place = std::move(place);
              store.rvalue = lower_expr(literal->elements[i]);
              emit(mir::Stmt{statement.span, std::move(store)});
            }
            return;
          }

          mir::Operand init = lower_expr(data.init);
          if (std::holds_alternative<mir::VoidValue>(init.value)) {
            internal("local variable initialized with a void value");
          }
          const bool managed = managed_value(init_expr.type);
          if (managed) {
            if (const auto* place = std::get_if<mir::Place>(&init.value);
                place != nullptr && place->projections.empty() &&
                function_->locals[place->local.value()].is_temp) {
              mir::Place source = *place;
              mir::AssignStmt moved;
              moved.place = mir::Place{MirLocalId{data.local.value()}, {}};
              moved.rvalue = mir::Operand{init_expr.type, source};
              moved.moves = true;
              emit(mir::Stmt{statement.span, std::move(moved)});
              // The source place keeps its own (possibly unqualified) type; a const
              // conversion only changed the operand view.
              const TypeId source_type =
                  function_->locals[source.local.value()].type;
              emit(mir::Stmt{statement.span, mir::ClearStmt{source, source_type}});
              return;
            }
          }
          mir::AssignStmt assign;
          assign.place = mir::Place{MirLocalId{data.local.value()}, {}};
          assign.rvalue = std::move(init);
          emit(mir::Stmt{statement.span, std::move(assign)});
        } else if constexpr (std::is_same_v<T, hir::HirAssign>) {
          const hir::HirExpr& value_expr = hir_.expr(data.value);
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, statement.span);
          if (const auto* move = std::get_if<hir::HirMove>(&value_expr.data);
              move != nullptr && managed_value(value_expr.type)) {
            TypeId source_type = types_.error_type();
            mir::Place source = lower_place(move->place, &source_type, statement.span);
            mir::AssignStmt assign;
            assign.place = std::move(place);
            assign.rvalue = mir::Operand{value_expr.type, source};
            assign.moves = true;
            emit(mir::Stmt{statement.span, std::move(assign)});
            mir::ClearStmt clear;
            clear.place = std::move(source);
            clear.type = source_type;
            emit(mir::Stmt{statement.span, std::move(clear)});
            return;
          }
          mir::Operand value = lower_expr(data.value);
          if (std::holds_alternative<mir::VoidValue>(value.value)) {
            internal("assignment of a void value");
          }
          mir::AssignStmt assign;
          assign.place = std::move(place);
          assign.rvalue = std::move(value);
          emit(mir::Stmt{statement.span, std::move(assign)});
        } else if constexpr (std::is_same_v<T, hir::HirWeakBind>) {
          mir::WeakUpgradeStmt upgrade;
          upgrade.destination = MirLocalId{data.local.value()};
          upgrade.weak = lower_expr(data.value);
          upgrade.fail = emit_raise(types_.weak_error_type(), statement.span);
          emit(mir::Stmt{statement.span, std::move(upgrade)});
        } else if constexpr (std::is_same_v<T, hir::HirIf>) {
          mir::Operand condition = lower_expr(data.condition);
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
          // them from the runtime-check requirements.
          ++unsafe_depth_;
          lower_stmt(hir_.stmt(data.body));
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
            thrown.tag = thrown.value.type;
          } else if (data.value_binding.valid() && data.tag_binding.valid()) {
            // Concrete-class `throw;`: rethrow the captured handle with its captured tag.
            thrown.raw_value = MirLocalId{data.value_binding.value()};
            thrown.tag_from_local = true;
            thrown.tag_local = MirLocalId{data.tag_binding.value()};
          }
          emit_scope_drops(
              try_scope_depths_.empty() ? 0 : try_scope_depths_.back(),
              statement.span);
          emit(mir::Stmt{statement.span, std::move(thrown)});
          // The runtime retained the exception value; abandon the statement's temporaries
          // (including the thrown value expression) on this path.
          if (!statement_temp_marks_.empty()) {
            emit_temp_releases_from(statement_temp_marks_.back(), statement.span);
          }
          const BlockId target =
              exception_targets_.empty() ? ensure_unwind() : exception_targets_.back();
          set_terminator(mir::GotoTerminator{target});
          current_block_ = BlockId{};
        } else if constexpr (std::is_same_v<T, hir::HirPara>) {
          // Sequential bootstrap: sections capture the enclosing scope and run in order.
          for (HirStmtId section : data.sections) {
            lower_stmt(hir_.stmt(section));
          }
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
          assign->place.projections[1].kind == hir::HirProjection::Kind::Field) {
        const auto flag = field_flags_.find(assign->place.projections[1].field);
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
    const TypeId type = function_->locals[id.value()].type;
    if (!managed_value(type)) continue;
    mir::Place place{id, {}};
    emit(mir::Stmt{span, mir::ReleaseStmt{mir::Operand{type, place}}});
    if (types_.is_variant(type) || types_.kind(type) == TypeKind::Array) {
      // ClearStmt accepts only handle-like locals; zero a variant bitwise without RC.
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

void MirLowering::transfer_move_arguments(FuncId callee, std::size_t first_param,
                                          std::vector<mir::Operand>& args, Span span) {
  const hir::HirFunction& function = hir_.function(callee);
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::size_t parameter_index = first_param + i;
    if (parameter_index >= function.params.size()) continue;
    const hir::HirLocal& parameter =
        function.locals[function.params[parameter_index].value()];
    if (parameter.mode != hir::ParamMode::Move) continue;
    const TypeId type = args[i].type;
    const bool handle = types_.is_class(type) || types_.is_interface_value(type) ||
                        types_.is_dynamic_array(type) || types_.is_delegate(type) ||
                        types_.is_weak(type);
    // Managed aggregates without user lifecycle hooks can be relocated bitwise. Manual
    // lifecycle structs keep the existing move-hook path, which already clears the source.
    const bool relocatable = handle || (managed_value(type) && !contains_user_destructor(type));
    if (!relocatable) continue;
    const auto* source = std::get_if<mir::Place>(&args[i].value);
    if (source == nullptr) continue;  // null constant: nothing owns the value
    const MirLocalId pass = new_temp(type);
    // The callee owns this reference after the call; this function must not release it.
    function_->locals[pass.value()].is_transferred = true;
    mir::AssignStmt move;
    move.place = mir::Place{pass, {}};
    move.rvalue = mir::Operand{type, *source};
    move.moves = true;
    emit(mir::Stmt{span, std::move(move)});
    mir::ClearStmt clear;
    clear.place = *source;
    clear.type = type;
    emit(mir::Stmt{span, std::move(clear)});
    args[i] = copy_of(pass, type);
  }
}

mir::Operand MirLowering::lower_expr(HirExprId id) {
  const hir::HirExpr& expr = hir_.expr(id);

  return std::visit(
      [&](const auto& data) -> mir::Operand {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, hir::HirError>) {
          internal("error expression reached MIR lowering");
        } else if constexpr (std::is_same_v<T, hir::HirIntLiteral>) {
          return mir::Operand{expr.type, mir::IntConstant{data.value}};
        } else if constexpr (std::is_same_v<T, hir::HirFloatLiteral>) {
          return mir::Operand{expr.type, mir::FloatConstant{data.value}};
        } else if constexpr (std::is_same_v<T, hir::HirCharLiteral>) {
          return mir::Operand{expr.type, mir::CharConstant{data.value}};
        } else if constexpr (std::is_same_v<T, hir::HirBoolLiteral>) {
          return mir::Operand{expr.type, mir::BoolConstant{data.value}};
        } else if constexpr (std::is_same_v<T, hir::HirNullLiteral>) {
          return mir::Operand{expr.type, mir::NullConstant{}};
        } else if constexpr (std::is_same_v<T, hir::HirCStringLiteral>) {
          return mir::Operand{expr.type, mir::CStringConstant{data.value}};
        } else if constexpr (std::is_same_v<T, hir::HirPlaceRead>) {
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, expr.span);
          return mir::Operand{expr.type, std::move(place)};
        } else if constexpr (std::is_same_v<T, hir::HirStructLiteral>) {
          const MirLocalId destination = new_temp(expr.type);
          for (std::size_t i = 0; i < data.fields.size(); ++i) {
            mir::Place place{destination,
                             {mir::Projection{mir::Projection::Kind::Field, MirLocalId{},
                                              static_cast<std::uint32_t>(i)}}};
            mir::AssignStmt store;
            store.place = std::move(place);
            store.rvalue = lower_expr(data.fields[i]);
            emit(mir::Stmt{expr.span, std::move(store)});
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirVariantConstruct>) {
          const MirLocalId destination = new_temp(expr.type);
          // A constructed variant used as a temporary is released at statement end; storing
          // it elsewhere leaves a retained reference (same rule as call results).
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::AssignStmt zero;
          zero.place = mir::Place{destination, {}};
          zero.rvalue = mir::ZeroRvalue{expr.type};
          emit(mir::Stmt{expr.span, std::move(zero)});

          mir::AssignStmt tag;
          tag.place = mir::Place{
              destination,
              {mir::Projection{mir::Projection::Kind::VariantTag, MirLocalId{}, 0, 0}}};
          tag.rvalue = mir::Operand{types_.int_type(), mir::IntConstant{data.alternative}};
          emit(mir::Stmt{expr.span, std::move(tag)});

          for (std::size_t i = 0; i < data.args.size(); ++i) {
            mir::AssignStmt payload;
            payload.place = mir::Place{
                destination,
                {mir::Projection{mir::Projection::Kind::VariantPayload, MirLocalId{},
                                 data.alternative, static_cast<std::uint32_t>(i)}}};
            const hir::HirExpr& argument = hir_.expr(data.args[i]);
            const mir::Operand value = lower_expr(data.args[i]);
            payload.rvalue = value;
            emit(mir::Stmt{expr.span, std::move(payload)});
            // The payload store retained a freshly constructed managed temporary; release the
            // source shell now instead of leaving it to function teardown (which never runs for
            // a returned variant).
            const bool temporary =
                std::holds_alternative<hir::HirConstruct>(argument.data) ||
                std::holds_alternative<hir::HirCall>(argument.data) ||
                std::holds_alternative<hir::HirVariantConstruct>(argument.data) ||
                std::holds_alternative<hir::HirArrayLiteral>(argument.data);
            if (temporary && managed_value(value.type) &&
                (types_.is_class(value.type) || types_.is_interface_value(value.type) ||
                 types_.is_delegate(value.type) || types_.is_dynamic_array(value.type)) &&
                std::holds_alternative<mir::Place>(value.value)) {
              const mir::Place source = std::get<mir::Place>(value.value);
              emit(mir::Stmt{expr.span,
                             mir::ReleaseStmt{mir::Operand{value.type, source}}});
              emit(mir::Stmt{expr.span, mir::ClearStmt{source, value.type}});
            }
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirUnionLiteral>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt zero;
          zero.place = mir::Place{destination, {}};
          zero.rvalue = mir::ZeroRvalue{expr.type};
          emit(mir::Stmt{expr.span, std::move(zero)});

          mir::Place place{destination,
                           {mir::Projection{mir::Projection::Kind::Field, MirLocalId{}, 0}}};
          mir::AssignStmt store;
          store.place = std::move(place);
          store.rvalue = lower_expr(data.value);
          emit(mir::Stmt{expr.span, std::move(store)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirArrayLiteral>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt zero;
          zero.place = mir::Place{destination, {}};
          zero.rvalue = mir::ZeroRvalue{expr.type};
          emit(mir::Stmt{expr.span, std::move(zero)});
          for (std::size_t i = 0; i < data.elements.size(); ++i) {
            const MirLocalId index = new_temp(types_.isize_type());
            mir::AssignStmt store_index;
            store_index.place = mir::Place{index, {}};
            store_index.rvalue = mir::Operand{types_.isize_type(), mir::IntConstant{i}};
            emit(mir::Stmt{expr.span, std::move(store_index)});
            mir::AssignStmt store;
            store.place = mir::Place{destination,
                                     {mir::Projection{mir::Projection::Kind::Index, index}}};
            store.rvalue = lower_expr(data.elements[i]);
            emit(mir::Stmt{expr.span, std::move(store)});
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirMakeDynamic>) {
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::MakeDynamicStmt make;
          make.destination = destination;
          make.value = lower_expr(data.value);
          make.interface_type = types_.is_dynamic_interface(expr.type)
                                    ? types_.info(expr.type).element
                                    : expr.type;
          make.concrete = make.value.type;
          make.methods = data.methods;
          emit(mir::Stmt{expr.span, std::move(make)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirDynamicUpcast>) {
          mir::Operand receiver_value = lower_expr(data.value);
          const MirLocalId receiver = new_temp(receiver_value.type);
          function_->locals[receiver.value()].block_scoped = true;
          statement_temps_.push_back(receiver);
          mir::AssignStmt store;
          store.place = mir::Place{receiver, {}};
          store.rvalue = std::move(receiver_value);
          emit(mir::Stmt{expr.span, std::move(store)});
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::DynamicUpcastStmt upcast;
          upcast.receiver = receiver;
          upcast.destination = destination;
          upcast.target_interface = data.target_interface;
          emit(mir::Stmt{expr.span, std::move(upcast)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirDynamicIs>) {
          mir::Operand receiver_value = lower_expr(data.value);
          const MirLocalId receiver = new_temp(receiver_value.type);
          function_->locals[receiver.value()].block_scoped = true;
          statement_temps_.push_back(receiver);
          mir::AssignStmt store;
          store.place = mir::Place{receiver, {}};
          store.rvalue = std::move(receiver_value);
          emit(mir::Stmt{expr.span, std::move(store)});
          const MirLocalId destination = new_temp(types_.bool_type());
          mir::DynamicIsStmt test;
          test.receiver = receiver;
          test.concrete = data.concrete;
          test.destination = destination;
          emit(mir::Stmt{expr.span, std::move(test)});
          return copy_of(destination, types_.bool_type());
        } else if constexpr (std::is_same_v<T, hir::HirDynamicCast>) {
          mir::Operand receiver_value = lower_expr(data.value);
          const MirLocalId receiver = new_temp(receiver_value.type);
          function_->locals[receiver.value()].block_scoped = true;
          statement_temps_.push_back(receiver);
          mir::AssignStmt store;
          store.place = mir::Place{receiver, {}};
          store.rvalue = std::move(receiver_value);
          emit(mir::Stmt{expr.span, std::move(store)});
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::DynamicCastStmt cast;
          cast.receiver = receiver;
          cast.concrete = data.concrete;
          cast.destination = destination;
          cast.fail = emit_raise(types_.type_cast_error_type(), expr.span);
          emit(mir::Stmt{expr.span, std::move(cast)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirDynamicCall>) {
          // The receiver has its own dynamic type, not the call return type.
          mir::Operand receiver_value = lower_expr(data.receiver);
          const MirLocalId receiver = new_temp(receiver_value.type);
          function_->locals[receiver.value()].block_scoped = true;
          statement_temps_.push_back(receiver);
          mir::AssignStmt store;
          store.place = mir::Place{receiver, {}};
          store.rvalue = std::move(receiver_value);
          emit(mir::Stmt{expr.span, std::move(store)});
          if (null_checks_) {
            mir::CheckNullStmt null_check;
            null_check.pointer = copy_of(receiver, receiver_value.type);
            null_check.fail = emit_raise(types_.null_reference_error_type(), expr.span);
            emit(mir::Stmt{expr.span, std::move(null_check)});
          }

          std::vector<mir::Operand> args;
          args.reserve(data.args.size());
          for (HirExprId arg : data.args) args.push_back(lower_expr(arg));

          mir::DynamicCallStmt call;
          call.receiver = receiver;
          call.interface_type = data.interface_type;
          call.slot = data.slot;
          call.args = std::move(args);
          if (types_.is_void(expr.type)) {
            emit(mir::Stmt{expr.span, std::move(call)});
            return void_operand(expr.type);
          }
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          call.has_destination = true;
          call.destination = destination;
          emit(mir::Stmt{expr.span, std::move(call)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirConstruct>) {
          if (types_.is_class(expr.type)) {
            // Evaluate the arguments first: an argument that throws must not leak the
            // object that has not been allocated yet.
            std::vector<mir::Operand> args;
            args.reserve(data.args.size() + 1);
            std::vector<std::pair<mir::Place, TypeId>> move_sources;
            for (HirExprId arg : data.args) {
              if (const auto* move = std::get_if<hir::HirMove>(&hir_.expr(arg).data)) {
                TypeId source_type = types_.error_type();
                mir::Place source = lower_place(move->place, &source_type, expr.span);
                args.push_back(mir::Operand{hir_.expr(arg).type, source});
                move_sources.emplace_back(std::move(source), source_type);
              } else {
                args.push_back(lower_expr(arg));
              }
            }
            const MirLocalId destination = new_temp(expr.type);
            // A constructed object used as a temporary is released at the end of the
            // statement; storing it elsewhere leaves a retained reference.
            function_->locals[destination.value()].block_scoped = true;
            statement_temps_.push_back(destination);
            mir::AllocateStmt allocate;
            allocate.destination = destination;
            allocate.bytes = (types_.info(expr.type).object_bits + 7) / 8;
            emit(mir::Stmt{expr.span, std::move(allocate)});

            constructing_temps_.push_back(destination);
            args.insert(args.begin(), copy_of(destination, expr.type));
            transfer_move_arguments(data.ctor, 1, args, expr.span);

            mir::CallStmt call;
            call.callee = data.ctor;
            call.args = std::move(args);
            block(current_block_).stmts.push_back(
                mir::Stmt{expr.span, std::move(call)});
            // The constructor threw: the object is not constructed, so do not run its
            // destructor, but the allocating `new` still owns the memory (S07.3.R02).
            emit_exception_check(destination);
            constructing_temps_.pop_back();
            for (auto& [source, source_type] : move_sources) {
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
          std::vector<std::pair<mir::Place, TypeId>> move_sources;
          for (HirExprId arg : data.args) {
            if (const auto* move = std::get_if<hir::HirMove>(&hir_.expr(arg).data)) {
              TypeId source_type = types_.error_type();
              mir::Place source = lower_place(move->place, &source_type, expr.span);
              args.push_back(mir::Operand{hir_.expr(arg).type, source});
              move_sources.emplace_back(std::move(source), source_type);
            } else {
              args.push_back(lower_expr(arg));
            }
          }

          transfer_move_arguments(data.ctor, 1, args, expr.span);
          mir::CallStmt call;
          call.callee = data.ctor;
          call.args = std::move(args);
          emit(mir::Stmt{expr.span, std::move(call)});
          for (auto& [source, source_type] : move_sources) {
            mir::AssignStmt clear;
            clear.place = std::move(source);
            clear.rvalue = mir::ZeroRvalue{source_type};
            emit(mir::Stmt{expr.span, std::move(clear)});
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirZero>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::ZeroRvalue{expr.type};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirAddressOf>) {
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, expr.span);
          const TypeId address_type = types_.pointer_to(place_type);
          const MirLocalId destination = new_temp(address_type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::AddressRvalue{std::move(place)};
          emit(mir::Stmt{expr.span, std::move(assign)});
          if (address_type != expr.type) {
            if (types_.const_compatible(address_type, expr.type)) {
              return mir::Operand{expr.type, mir::Place{destination, {}}};
            }
            const MirLocalId converted = new_temp(expr.type);
            mir::AssignStmt convert;
            convert.place = mir::Place{converted, {}};
            convert.rvalue = mir::CastRvalue{
                mir::Operand{address_type, mir::Place{destination, {}}}, expr.type,
                true};
            emit(mir::Stmt{expr.span, std::move(convert)});
            return copy_of(converted, expr.type);
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirDeref>) {
          mir::Operand pointer = lower_expr(data.pointer);
          const TypeId pointer_type = pointer.type;
          const MirLocalId pointer_local = new_temp(pointer.type);
          mir::AssignStmt store;
          store.place = mir::Place{pointer_local, {}};
          store.rvalue = std::move(pointer);
          emit(mir::Stmt{expr.span, std::move(store)});

          if (null_checks_) {
            mir::CheckNullStmt check;
            check.pointer = copy_of(pointer_local, pointer_type);
            check.fail = emit_raise(types_.null_reference_error_type(), expr.span);
            emit(mir::Stmt{expr.span, std::move(check)});
          }

          mir::Place place;
          place.local = pointer_local;
          place.projections.push_back(
              mir::Projection{mir::Projection::Kind::Deref, MirLocalId{}, 0});
          return mir::Operand{expr.type, std::move(place)};
        } else if constexpr (std::is_same_v<T, hir::HirUnary>) {
          mir::Operand operand = lower_expr(data.operand);
          if (overflow_checks_ && data.op == UnaryOp::Negate &&
              types_.is_integer(expr.type) &&
              types_.is_signed_integer(expr.type)) {
            // Negation overflow is `0 - x` overflow (S04.5.R01).
            mir::CheckArithmeticStmt check;
            check.op = BinaryOp::Subtract;
            check.lhs = mir::Operand{expr.type, mir::IntConstant{0}};
            check.rhs = operand;
            check.fail = emit_raise(types_.arithmetic_error_type(), expr.span);
            emit(mir::Stmt{expr.span, std::move(check)});
          }
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::UnaryRvalue{data.op, std::move(operand)};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirBinary>) {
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
            mir::Operand rhs = lower_expr(data.rhs);
            emit(mir::Stmt{expr.span,
                           mir::AssignStmt{mir::Place{destination, {}}, std::move(rhs)}});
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
              check.fail = emit_raise(types_.arithmetic_error_type(), expr.span);
              emit(mir::Stmt{expr.span, std::move(check)});
            }
          }
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::BinaryRvalue{data.op, std::move(lhs), std::move(rhs)};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirConditional>) {
          mir::Operand condition = lower_expr(data.condition);
          const MirLocalId destination = new_temp(expr.type);
          const BlockId then_block = new_block();
          const BlockId else_block = new_block();
          const BlockId join_block = new_block();

          mir::BranchTerminator branch;
          branch.condition = std::move(condition);
          branch.then_block = then_block;
          branch.else_block = else_block;
          set_terminator(std::move(branch));

          // A struct with a user copy constructor cannot be bit-copied: an lvalue branch is
          // materialized through the copy hook; a fresh temporary transfers its bits.
          const auto copy_hook = hir_.copy_constructors.find(expr.type.value());
          const bool hook_copy =
              types_.is_struct(expr.type) && copy_hook != hir_.copy_constructors.end();
          const auto store_branch = [&](mir::Operand value, Span span) {
            const auto* source = std::get_if<mir::Place>(&value.value);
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
            emit(mir::Stmt{
                span, mir::AssignStmt{mir::Place{destination, {}}, std::move(value)}});
          };

          current_block_ = then_block;
          store_branch(lower_expr(data.then_expr), expr.span);
          set_terminator(mir::GotoTerminator{join_block});

          current_block_ = else_block;
          store_branch(lower_expr(data.else_expr), expr.span);
          set_terminator(mir::GotoTerminator{join_block});

          current_block_ = join_block;
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirCall>) {
          std::vector<mir::Operand> args;
          args.reserve(data.args.size());
          std::vector<std::pair<mir::Place, TypeId>> move_sources;
          for (HirExprId arg : data.args) {
            if (const auto* move = std::get_if<hir::HirMove>(&hir_.expr(arg).data)) {
              TypeId source_type = types_.error_type();
              mir::Place source = lower_place(move->place, &source_type, expr.span);
              args.push_back(mir::Operand{hir_.expr(arg).type, source});
              move_sources.emplace_back(std::move(source), source_type);
            } else if (const auto* read =
                           std::get_if<hir::HirPlaceRead>(&hir_.expr(arg).data);
                       read != nullptr && read->place.projections.empty() &&
                       read->place.local.valid() &&
                       read->place.local.value() < function_->locals.size() &&
                       types_.is_struct(hir_.expr(arg).type)) {
              const InternedString local_name =
                  function_->locals[read->place.local.value()].name;
              const std::string_view temp_name =
                  local_name.valid() ? interner_.view(local_name) : std::string_view{};
              const bool move_temp =
                  temp_name.rfind("$mhook", 0) == 0 ||
                  temp_name.rfind("$hook", 0) == 0;
              if (move_temp) {
                // A move-only compiler temporary is consumed by the call.
                TypeId source_type = types_.error_type();
                mir::Place source = lower_place(read->place, &source_type, expr.span);
                args.push_back(mir::Operand{hir_.expr(arg).type, source});
                move_sources.emplace_back(std::move(source), source_type);
              } else {
                args.push_back(lower_expr(arg));
              }
            } else {
              args.push_back(lower_expr(arg));
            }
          }
          const auto clear_move_sources = [&]() {
            for (auto& [source, source_type] : move_sources) {
              mir::AssignStmt clear;
              clear.place = std::move(source);
              clear.rvalue = mir::ZeroRvalue{source_type};
              emit(mir::Stmt{expr.span, std::move(clear)});
            }
          };
          transfer_move_arguments(data.callee, 0, args, expr.span);
          if (null_checks_ && hir_.function(data.callee).is_class_method &&
              !args.empty() && types_.is_class(args.front().type)) {
            mir::CheckNullStmt null_check;
            null_check.pointer = args.front();
            null_check.fail = emit_raise(types_.null_reference_error_type(), expr.span);
            emit(mir::Stmt{expr.span, std::move(null_check)});
          }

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
          if (types_.is_class(expr.type) || types_.is_variant(expr.type) ||
              types_.is_delegate(expr.type) ||
              (types_.kind(expr.type) == TypeKind::Array &&
               types_.needs_lifecycle(expr.type))) {
            // A returned handle used as a temporary is released at statement end.
            function_->locals[destination.value()].block_scoped = true;
            statement_temps_.push_back(destination);
          }
          emit(mir::Stmt{expr.span, std::move(call)});
          clear_move_sources();
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirDelegateEquals>) {
          const MirLocalId destination = new_temp(types_.bool_type());
          mir::DelegateEqualsStmt equals;
          equals.left = lower_expr(data.left);
          equals.right = lower_expr(data.right);
          equals.destination = destination;
          emit(mir::Stmt{expr.span, std::move(equals)});
          return copy_of(destination, types_.bool_type());
        } else if constexpr (std::is_same_v<T, hir::HirDelegateIsNull>) {
          const MirLocalId destination = new_temp(types_.bool_type());
          mir::DelegateIsNullStmt check;
          check.value = lower_expr(data.value);
          check.destination = destination;
          emit(mir::Stmt{expr.span, std::move(check)});
          return copy_of(destination, types_.bool_type());
        } else if constexpr (std::is_same_v<T, hir::HirDynamicLength>) {
          mir::Operand array = lower_expr(data.value);
          const MirLocalId destination = new_temp(types_.isize_type());
          mir::DynamicLengthStmt length;
          length.value = std::move(array);
          length.destination = destination;
          emit(mir::Stmt{expr.span, std::move(length)});
          return copy_of(destination, types_.isize_type());
        } else if constexpr (std::is_same_v<T, hir::HirMakeCapturingDelegate>) {
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::MakeCapturingDelegateStmt make;
          make.function = data.function;
          make.env_type = data.env_type;
          for (HirExprId capture : data.captures) {
            make.captures.push_back(lower_expr(capture));
          }
          make.destination = destination;
          emit(mir::Stmt{expr.span, std::move(make)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirNewArray>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::NewArrayStmt allocate;
          allocate.element = data.element;
          allocate.length = lower_expr(data.length);
          allocate.leaf = data.leaf;
          allocate.static_count = data.static_count;
          allocate.destination = destination;
          allocate.arithmetic_fail = emit_raise(types_.arithmetic_error_type(), expr.span);
          allocate.oom_fail = emit_raise(types_.out_of_memory_error_type(), expr.span);
          const mir::Operand element_count = allocate.length;
          emit(mir::Stmt{expr.span, std::move(allocate)});
          if (data.leaf_ctor.valid() && element_count.type.valid()) {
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
            set_terminator(mir::GotoTerminator{header});
            current_block_ = done;
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirMakeDelegate>) {
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::MakeDelegateStmt make;
          make.value = lower_expr(data.value);
          make.destination = destination;
          make.source = data.source;
          emit(mir::Stmt{expr.span, std::move(make)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirFunctionValue>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::FunctionAddressRvalue{data.function, expr.type};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirIndirectCall>) {
          mir::Operand callee_value = lower_expr(data.callee);
          const TypeId callee_type = callee_value.type;
          const MirLocalId callee = new_temp(callee_type);
          const bool managed_callee = types_.is_delegate(callee_type);
          if (managed_callee) {
            // The callee copy owns an environment reference for the duration of the call.
            function_->locals[callee.value()].block_scoped = true;
          }
          mir::AssignStmt store_callee;
          store_callee.place = mir::Place{callee, {}};
          std::optional<mir::Place> callee_source;
          if (managed_callee) {
            if (auto* place = std::get_if<mir::Place>(&callee_value.value);
                place != nullptr && place->projections.empty() &&
                function_->locals[place->local.value()].is_temp) {
              // Move an rvalue callee (for example an immediately invoked lambda) into the
              // call-only temp; the call releases that reference afterwards.
              callee_source = *place;
              store_callee.moves = true;
            }
          }
          store_callee.rvalue = std::move(callee_value);
          emit(mir::Stmt{expr.span, std::move(store_callee)});
          if (callee_source.has_value()) {
            emit(mir::Stmt{expr.span,
                           mir::ClearStmt{*callee_source, callee_type}});
          }

          if (null_checks_ &&
              (types_.is_function_pointer(callee_type) ||
               types_.is_delegate(callee_type))) {
            mir::CheckNullStmt check;
            check.pointer = mir::Operand{callee_type, mir::Place{callee, {}}};
            check.fail = emit_raise(types_.null_reference_error_type(), expr.span);
            emit(mir::Stmt{expr.span, std::move(check)});
          }

          std::vector<mir::Operand> args;
          for (HirExprId arg : data.args) args.push_back(lower_expr(arg));

          mir::IndirectCallStmt call;
          call.callee = mir::Operand{callee_type, mir::Place{callee, {}}};
          call.args = std::move(args);
          if (types_.is_void(expr.type)) {
            emit(mir::Stmt{expr.span, std::move(call)});
            if (managed_callee) {
              emit(mir::Stmt{expr.span, mir::ReleaseStmt{mir::Operand{
                                             callee_type, mir::Place{callee, {}}}}});
              emit(mir::Stmt{expr.span, mir::ClearStmt{mir::Place{callee, {}}, callee_type}});
            }
            return void_operand(expr.type);
          }
          const MirLocalId destination = new_temp(expr.type);
          call.has_destination = true;
          call.destination = destination;
          emit(mir::Stmt{expr.span, std::move(call)});
          if (managed_callee) {
            emit(mir::Stmt{expr.span, mir::ReleaseStmt{mir::Operand{
                                           callee_type, mir::Place{callee, {}}}}});
            emit(mir::Stmt{expr.span, mir::ClearStmt{mir::Place{callee, {}}, callee_type}});
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirGlobalAddress>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::GlobalAddressRvalue{data.name, data.base_type, expr.type};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirExternRead>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::ExternGlobalRvalue{data.name, expr.type};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirStringLiteral>) {
          // Literal construction goes through the prelude factory, so the compiler never
          // depends on the library layout (S13.4.R02.8).
          const std::string_view text = interner_.view(data.value);
          const MirLocalId destination = new_temp(expr.type);
          mir::CallStmt call;
          call.callee = data.factory;
          call.args.push_back(mir::Operand{
              types_.pointer_to(types_.char_type()),
              mir::CStringConstant{data.value}});
          call.args.push_back(mir::Operand{types_.isize_type(),
                                           mir::IntConstant{text.size()}});
          call.has_destination = true;
          call.destination = mir::Place{destination, {}};
          emit(mir::Stmt{expr.span, std::move(call)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirQuestion>) {
          mir::Operand value = lower_expr(data.value);
          const TypeId variant_type = value.type;
          const MirLocalId temp = new_temp(variant_type);
          mir::AssignStmt store_value;
          store_value.place = mir::Place{temp, {}};
          store_value.rvalue = std::move(value);
          emit(mir::Stmt{expr.span, std::move(store_value)});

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
          mir::AssignStmt compare;
          compare.place = mir::Place{success, {}};
          compare.rvalue = mir::BinaryRvalue{
              BinaryOp::Equal, mir::Operand{types_.int_type(), mir::Place{tag, {}}},
              mir::Operand{types_.int_type(), mir::IntConstant{0}}};
          emit(mir::Stmt{expr.span, std::move(compare)});

          const BlockId success_block = new_block();
          const BlockId fail_block = new_block();
          const BlockId cont_block = new_block();
          set_terminator(mir::BranchTerminator{
              mir::Operand{types_.bool_type(), mir::Place{success, {}}}, success_block,
              fail_block});

          current_block_ = success_block;
          const MirLocalId result = new_temp(expr.type);
          mir::AssignStmt extract;
          extract.place = mir::Place{result, {}};
          extract.rvalue = mir::Operand{
              expr.type,
              mir::Place{temp,
                         {mir::Projection{mir::Projection::Kind::VariantPayload,
                                          MirLocalId{}, 0, 0}}}};
          emit(mir::Stmt{expr.span, std::move(extract)});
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
              mir::Operand{types_.int_type(), mir::IntConstant{1}};
          emit(mir::Stmt{expr.span, std::move(set_tag)});
          if (!data.is_option) {
            mir::AssignStmt set_error;
            set_error.place = mir::Place{
                fallback,
                {mir::Projection{mir::Projection::Kind::VariantPayload,
                                 MirLocalId{}, 1, 0}}};
            set_error.rvalue = mir::Operand{
                types_.info(function_->return_type).alternatives[1].payload[0],
                mir::Place{temp,
                           {mir::Projection{mir::Projection::Kind::VariantPayload,
                                            MirLocalId{}, 1, 0}}}};
            emit(mir::Stmt{expr.span, std::move(set_error)});
          }
          mir::ReturnTerminator ret;
          ret.has_value = true;
          ret.value = mir::Operand{function_->return_type,
                                   mir::Place{fallback, {}}};
          set_terminator(std::move(ret));
          current_block_ = BlockId{};

          current_block_ = cont_block;
          return copy_of(result, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirWeakUpgrade>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::WeakUpgradeStmt upgrade;
          upgrade.destination = destination;
          upgrade.weak = lower_expr(data.value);
          upgrade.fail = BlockId{};
          upgrade.throwing = false;
          emit(mir::Stmt{expr.span, std::move(upgrade)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirWeakUpgradeOption>) {
          const TypeId element = types_.info(expr.type).alternatives[0].payload[0];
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
                {mir::Projection{mir::Projection::Kind::VariantTag, MirLocalId{}, 1, 0}}};
            tag.rvalue = mir::Operand{types_.int_type(), mir::IntConstant{1}};
            emit(mir::Stmt{expr.span, std::move(tag)});
          }
          set_terminator(mir::GotoTerminator{join_block});

          current_block_ = some_block;
          {
            mir::AssignStmt tag;
            tag.place = mir::Place{
                destination,
                {mir::Projection{mir::Projection::Kind::VariantTag, MirLocalId{}, 0, 0}}};
            tag.rvalue = mir::Operand{types_.int_type(), mir::IntConstant{0}};
            emit(mir::Stmt{expr.span, std::move(tag)});
            mir::AssignStmt payload;
            payload.place = mir::Place{
                destination,
                {mir::Projection{mir::Projection::Kind::VariantPayload, MirLocalId{}, 0, 0}}};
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
        } else if constexpr (std::is_same_v<T, hir::HirMove>) {
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, expr.span);
          return mir::Operand{expr.type, std::move(place)};
        } else if constexpr (std::is_same_v<T, hir::HirAddressOfRead>) {
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, expr.span);
          const TypeId address_type = types_.pointer_to(place_type);
          const MirLocalId destination = new_temp(address_type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::AddressRvalue{std::move(place)};
          emit(mir::Stmt{expr.span, std::move(assign)});
          if (address_type != expr.type) {
            if (types_.const_compatible(address_type, expr.type)) {
              return mir::Operand{expr.type, mir::Place{destination, {}}};
            }
            const MirLocalId converted = new_temp(expr.type);
            mir::AssignStmt convert;
            convert.place = mir::Place{converted, {}};
            convert.rvalue = mir::CastRvalue{
                mir::Operand{address_type, mir::Place{destination, {}}}, expr.type,
                true};
            emit(mir::Stmt{expr.span, std::move(convert)});
            return copy_of(converted, expr.type);
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirConvert>) {
          mir::Operand operand = lower_expr(data.value);
          if (types_.const_compatible(operand.type, expr.type)) {
            // Const-only conversions have the same representation; no runtime cast.
            return mir::Operand{expr.type, std::move(operand.value)};
          }
          if (types_.is_weak(expr.type) && types_.is_class(operand.type)) {
            // Strong-to-weak is a representation-preserving view; ownership is handled by
            // the destination (weak_retain/weak_release), not by a temporary.
            return mir::Operand{expr.type, std::move(operand.value)};
          }
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::CastRvalue{std::move(operand), expr.type, false};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirCast>) {
          mir::Operand operand = lower_expr(data.value);
          if (types_.is_float(hir_.expr(data.value).type) &&
              types_.is_integer(expr.type)) {
            mir::CheckFloatToIntStmt check;
            check.value = operand;
            check.to = expr.type;
            check.fail = emit_raise(types_.arithmetic_error_type(), expr.span);
            emit(mir::Stmt{expr.span, std::move(check)});
          }
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::CastRvalue{std::move(operand), expr.type, true};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else {
          internal("unhandled HIR expression in MIR lowering");
        }
      },
      expr.data);
}

mir::Place MirLowering::lower_place(const hir::HirPlace& place, TypeId* out_type, Span span) {
  mir::Place lowered;
  lowered.local = MirLocalId{place.local.value()};
  TypeId type = function_->locals.at(place.local.value()).type;
  const auto lower_dynamic_index = [&](HirExprId index_expr) -> MirLocalId {
    const MirLocalId index = new_temp(types_.isize_type());
    mir::AssignStmt store_index;
    store_index.place = mir::Place{index, {}};
    store_index.rvalue = lower_expr(index_expr);
    emit(mir::Stmt{span, std::move(store_index)});
    return index;
  };
  const auto check_dimension = [&](const MirLocalId index) {
    const MirLocalId dimension = new_temp(types_.isize_type());
    mir::DynamicLengthStmt dim;
    dim.value = mir::Operand{type, lowered};
    dim.destination = dimension;
    emit(mir::Stmt{span, std::move(dim)});
    mir::CheckBoundsStmt check;
    check.index = copy_of(index, types_.isize_type());
    check.has_dynamic_length = true;
    check.length_operand =
        mir::Operand{types_.isize_type(), mir::Place{dimension, {}}};
    check.array = lowered;
    check.fail = emit_raise(types_.index_error_type(), span);
    emit(mir::Stmt{span, std::move(check)});
  };
  for (std::size_t p = 0; p < place.projections.size(); ++p) {
    const hir::HirProjection& projection = place.projections[p];
    if (projection.kind == hir::HirProjection::Kind::Index &&
        types_.kind(type) == TypeKind::DynamicArray) {
      // RC arrays are one-dimensional; a row is a static array element reached by the next
      // `[i]` (decision 2026-12-05).
      const MirLocalId index = lower_dynamic_index(projection.index);
      if (bounds_checks_) check_dimension(index);
      lowered.projections.push_back(
          mir::Projection{mir::Projection::Kind::DynamicIndex, index, 0});
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::Index) {
      if (types_.kind(type) != TypeKind::Array) internal("index projection on a non-array");
      const std::uint64_t length = types_.info(type).length;

      const MirLocalId index = new_temp(types_.isize_type());
      mir::AssignStmt store_index;
      store_index.place = mir::Place{index, {}};
      store_index.rvalue = lower_expr(projection.index);
      emit(mir::Stmt{span, std::move(store_index)});

      if (bounds_checks_) {
        mir::CheckBoundsStmt check;
        check.index = copy_of(index, types_.isize_type());
        check.length = length;
        check.array = lowered;
        check.fail = emit_raise(types_.index_error_type(), span);
        emit(mir::Stmt{span, std::move(check)});
      }

      lowered.projections.push_back(
          mir::Projection{mir::Projection::Kind::Index, index, 0});
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::Deref ||
               projection.kind == hir::HirProjection::Kind::PtrIndex) {
      const bool is_class_deref = types_.is_class(type);
      if (!types_.is_pointer(type) && !is_class_deref) {
        internal("deref projection on a non-pointer");
      }
      // A method receiver (`this`) is non-null by contract: call sites check the receiver
      // before the call, and constructors/destructors run on live objects. Skipping the
      // check keeps null-failure cleanup paths from dereferencing a null receiver.
      const bool receiver_only =
          lowered.projections.empty() && lowered.local.valid() &&
          lowered.local.value() < function_->locals.size() &&
          function_->locals[lowered.local.value()].is_receiver;
      if (null_checks_ && !receiver_only) {
        mir::CheckNullStmt null_check;
        null_check.pointer = mir::Operand{type, lowered};
        null_check.fail = emit_raise(types_.null_reference_error_type(), span);
        emit(mir::Stmt{span, std::move(null_check)});
      }

      if (projection.kind == hir::HirProjection::Kind::PtrIndex) {
        const MirLocalId index = new_temp(types_.isize_type());
        mir::AssignStmt store_index;
        store_index.place = mir::Place{index, {}};
        store_index.rvalue = lower_expr(projection.index);
        emit(mir::Stmt{span, std::move(store_index)});
        lowered.projections.push_back(
            mir::Projection{mir::Projection::Kind::PtrIndex, index, 0});
      } else {
        lowered.projections.push_back(
            mir::Projection{mir::Projection::Kind::Deref, MirLocalId{}, 0});
      }
      if (!is_class_deref) type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::VariantTag) {
      if (types_.kind(type) != TypeKind::Variant) internal("tag projection on a non-variant");
      lowered.projections.push_back(
          mir::Projection{mir::Projection::Kind::VariantTag, MirLocalId{}, 0, 0});
      type = types_.int_type();
    } else if (projection.kind == hir::HirProjection::Kind::VariantPayload) {
      if (types_.kind(type) != TypeKind::Variant) {
        internal("payload projection on a non-variant");
      }
      const TypeInfo& info = types_.info(type);
      if (projection.field >= info.alternatives.size() ||
          projection.payload_index >= info.alternatives[projection.field].payload.size()) {
        internal("variant payload index out of range");
      }
      lowered.projections.push_back(mir::Projection{mir::Projection::Kind::VariantPayload,
                                                    MirLocalId{}, projection.field,
                                                    projection.payload_index});
      type = info.alternatives[projection.field].payload[projection.payload_index];
    } else {
      if (types_.kind(type) != TypeKind::Struct && types_.kind(type) != TypeKind::Union &&
          types_.kind(type) != TypeKind::Class) {
        internal("field projection on a non-aggregate");
      }
      const TypeInfo& info = types_.info(type);
      if (projection.field >= info.fields.size()) internal("field index out of range");
      lowered.projections.push_back(mir::Projection{mir::Projection::Kind::Field, MirLocalId{},
                                                    projection.field});
      type = info.fields[projection.field].type;
    }
  }
  *out_type = type;
  return lowered;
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
  const bool is_call = std::holds_alternative<mir::CallStmt>(statement.data) ||
                       std::holds_alternative<mir::DynamicCallStmt>(statement.data) ||
                       std::holds_alternative<mir::IndirectCallStmt>(statement.data);
  block(current_block_).stmts.push_back(std::move(statement));
  if (is_call) emit_exception_check();
}

void MirLowering::emit_exception_check(MirLocalId free_on_failure) {
  const MirLocalId flag = new_temp(types_.bool_type());
  mir::ExceptionPendingStmt pending;
  pending.destination = flag;
  block(current_block_).stmts.push_back(mir::Stmt{function_->span, std::move(pending)});

  const BlockId target =
      exception_targets_.empty() ? ensure_unwind() : exception_targets_.back();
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
  }
  set_terminator(mir::GotoTerminator{target});
  current_block_ = cont;
}

BlockId MirLowering::ensure_unwind() {
  if (ctor_cleanup_.valid()) return ctor_cleanup_;
  if (!function_unwind_.valid()) function_unwind_ = new_block();
  return function_unwind_;
}

BlockId MirLowering::emit_raise(TypeId tag, Span span) {
  const BlockId fail = new_block();
  const BlockId saved = current_block_;
  current_block_ = fail;
  emit(mir::Stmt{span, mir::RaiseExceptionStmt{tag}});
  if (try_scope_depths_.empty()) {
    emit_scope_drops(0, span, true);
  } else {
    emit_scope_drops(try_scope_depths_.back(), span);
  }
  const BlockId target =
      exception_targets_.empty() ? ensure_unwind() : exception_targets_.back();
  set_terminator(mir::GotoTerminator{target});
  current_block_ = saved;
  return fail;
}

void MirLowering::lower_try(const hir::HirTry& try_stmt, Span span) {
  const BlockId catch_entry = new_block();
  const BlockId end_block = new_block();

  exception_targets_.push_back(catch_entry);
  try_scope_depths_.push_back(block_scopes_.size());
  lower_stmt(hir_.stmt(try_stmt.body));
  try_scope_depths_.pop_back();
  exception_targets_.pop_back();
  if (current_block_.valid()) set_terminator(mir::GotoTerminator{end_block});

  // An exception that no catch in this try matches continues unwinding to the enclosing try
  // (or to the function's uncaught handler).
  const BlockId unmatched_target =
      exception_targets_.empty() ? ensure_unwind() : exception_targets_.back();

  std::vector<BlockId> tests;
  std::vector<BlockId> handlers;
  tests.reserve(try_stmt.catches.size());
  handlers.reserve(try_stmt.catches.size());
  for (std::size_t i = 0; i < try_stmt.catches.size(); ++i) {
    tests.push_back(new_block());
    handlers.push_back(new_block());
  }

  current_block_ = catch_entry;
  set_terminator(mir::GotoTerminator{tests.empty() ? unmatched_target : tests[0]});

  for (std::size_t i = 0; i < try_stmt.catches.size(); ++i) {
    const hir::HirCatch& clause = try_stmt.catches[i];
    current_block_ = tests[i];
    const MirLocalId flag = new_temp(types_.bool_type());
    mir::CatchMatchStmt match;
    match.destination = flag;
    match.type = clause.type;
    emit(mir::Stmt{span, std::move(match)});
    set_terminator(mir::BranchTerminator{
        mir::Operand{types_.bool_type(), mir::Place{flag, {}}}, handlers[i],
        i + 1 < tests.size() ? tests[i + 1] : unmatched_target});

    current_block_ = handlers[i];
    block(current_block_).stmts.push_back(
        mir::Stmt{span, mir::SetExceptionPendingStmt{false}});
    mir::CatchBindStmt bind;
    bind.destination = MirLocalId{clause.binding.value()};
    bind.type = clause.type;
    bind.dynamic_binding = clause.dynamic_binding;
    if (clause.value_binding.valid()) {
      bind.value_destination = MirLocalId{clause.value_binding.value()};
    }
    if (clause.tag_binding.valid()) {
      bind.tag_destination = MirLocalId{clause.tag_binding.value()};
    }
    emit(mir::Stmt{span, std::move(bind)});
    lower_stmt(hir_.stmt(clause.body));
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
        }
      },
      terminator);
  mir::BasicBlock& bb = block(current_block_);
  assert(!bb.terminator && "block already has a terminator");
  bb.terminator = std::move(terminator);
}

}  // namespace muc
