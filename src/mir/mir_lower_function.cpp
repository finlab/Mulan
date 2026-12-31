// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      per-function lowering, reference-value marking, and memory intrinsics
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

namespace {



}  // namespace

mir::MirFunction MirLowering::lower_function(const hir::HirFunction& function, std::size_t index) {
  mir::MirFunction lowered;
  lowered.id = FuncId{static_cast<std::uint32_t>(index)};
  lowered.name = function.name;
  lowered.codegen_name = function.codegen_name;
  lowered.return_type = function.return_type;
  lowered.returns_ref = function.returns_ref;
  lowered.is_extern = function.is_extern;
  lowered.is_export = function.is_export;
  lowered.is_unsafe = function.is_unsafe;
  lowered.is_c_abi = function.is_c_abi;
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
    lowered.locals.back().is_ref = local.is_ref;
    // Compiler-generated locals use a `$` prefix; pointer bindings among them (`$env`,
    // `$this`, `$self`, `$ref`, ...) are managed and aligned by lowering.
    const std::string_view local_name = interner_.view(local.name);
    lowered.locals.back().is_trusted =
        (!local_name.empty() && local_name.front() == '$') ||
        local.capture_env_alias;
  }
  for (LocalId param : function.params) lowered.params.push_back(MirLocalId{param.value()});

  function_ = &lowered;
  unsafe_depth_ = 0;
  safety_note_depth_ = 0;
  function_unsafe_ = function.is_unsafe;
  lowered.scopes.push_back(mir::MirScope{});
  current_scope_ = 0;
  block_scopes_.clear();
  statement_temps_.clear();
  // Local ids are per function; a previous function's initialized set must not leak.
  initialized_locals_.clear();
  return_initialized_snapshots_.clear();
  current_block_ = BlockId{};
  function_unwind_ = BlockId{};
  inflight_exception_ = MirLocalId{};
  catch_scopes_.clear();
  cleanup_chain_cache_.clear();
  exception_targets_.clear();
  ctor_cleanup_ = BlockId{};
  field_flags_.clear();
  array_init_counts_.clear();
  ctor_this_ = LocalId{};
  if (function.body.valid()) {
    lowered.entry = new_block();
    current_block_ = lowered.entry;
    // Every landing pad and the catch dispatch share one in-flight slot per function.
    if (unwind_exceptions_) {
      inflight_exception_ = new_temp(types_.pointer_to(types_.byte_type()));
    }
    const auto has_struct_dtor = [&](TypeId type) {
      const TypeId base = types_.unqualified(type);
      return types_.is_struct(base) && hir_.destructors.contains(base.value());
    };
    const std::function<bool(TypeId)> has_dtor_field = [&](TypeId type) -> bool {
      const TypeId base = types_.unqualified(type);
      if (types_.is_struct(base)) {
        for (const StructField& field : types_.info(base).fields) {
          if (has_struct_dtor(field.type) || has_dtor_field(field.type)) return true;
        }
        return false;
      }
      if (types_.is_variant(base)) {
        for (const VariantAlt& alternative : types_.info(base).alternatives) {
          for (TypeId payload : alternative.payload) {
            if (has_struct_dtor(payload) || has_dtor_field(payload)) return true;
          }
        }
        return false;
      }
      if (types_.kind(base) == TypeKind::Array) {
        const TypeId element = types_.info(base).element;
        return has_struct_dtor(element) || has_dtor_field(element);
      }
      return false;
    };
    // Arrays and variants own their leaves even without a handle of their own; their
    // release path destroys the element / active payload (S07.4.R07.4).
    const auto dtor_value = [&](TypeId type) {
      if (has_struct_dtor(type) || has_dtor_field(type)) return true;
      return (types_.kind(type) == TypeKind::Array ||
              types_.kind(type) == TypeKind::Variant) &&
             contains_user_destructor(type);
    };
    top_level_locals_.assign(lowered.locals.size(), false);
    std::vector<bool>& top_level = top_level_locals_;
    if (function.is_constructor && types_.valid(function.constructor_owner)) {
      // Fields or variant payload slots that own a destructor/managed value need a
      // "construction finished" flag so an unwind drops only the members whose
      // construction returned (S07.2.R04.3/R04.4).
      const TypeId owner = function.constructor_owner;
      const TypeInfo& owner_info = types_.info(owner);
      const auto needs_flag = [&](TypeId member) {
        return contains_user_destructor(member) || managed_value(member);
      };
      bool needs_cleanup = false;
      if (types_.is_variant(owner)) {
        for (const VariantAlt& alternative : owner_info.alternatives) {
          for (TypeId payload : alternative.payload) {
            if (!needs_flag(payload)) continue;
            needs_cleanup = true;
            break;
          }
          if (needs_cleanup) break;
        }
      } else if (types_.kind(owner) == TypeKind::Array) {
        if (needs_flag(owner_info.element)) needs_cleanup = true;
      } else {
        for (const StructField& field : owner_info.fields) {
          if (!needs_flag(field.type)) continue;
          needs_cleanup = true;
          break;
        }
      }
      if (needs_cleanup) {
        ctor_cleanup_ = new_block();
        if (!function_unwind_.valid()) function_unwind_ = new_block();
        if (!function.params.empty()) ctor_this_ = function.params.front();
        const auto add_flag = [&](std::uint32_t key) {
          const MirLocalId flag = new_temp(types_.bool_type());
          field_flags_[key] = flag;
          mir::AssignStmt zero;
          zero.place = mir::Place{flag, {}};
          zero.rvalue = mir::Operand{types_.bool_type(), mir::BoolConstant{false}};
          emit(mir::Stmt{lowered.span, std::move(zero)});
        };
        if (types_.is_variant(owner)) {
          for (std::size_t alt = 0; alt < owner_info.alternatives.size(); ++alt) {
            const VariantAlt& alternative = owner_info.alternatives[alt];
            for (std::size_t slot = 0; slot < alternative.payload.size(); ++slot) {
              if (!needs_flag(alternative.payload[slot])) continue;
              add_flag(hir::payload_mark(static_cast<std::uint32_t>(alt),
                                         static_cast<std::uint32_t>(slot)));
            }
          }
        } else if (types_.kind(owner) == TypeKind::Array) {
          if (needs_flag(owner_info.element)) {
            for (std::uint64_t i = 0; i < owner_info.length; ++i) {
              add_flag(hir::array_element_mark(static_cast<std::uint32_t>(i)));
            }
          }
        } else {
          for (std::size_t i = 0; i < owner_info.fields.size(); ++i) {
            if (!types_.is_struct(owner_info.fields[i].type) ||
                !contains_user_destructor(owner_info.fields[i].type)) {
              continue;
            }
            add_flag(static_cast<std::uint32_t>(i));
          }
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
              if (name.valid()) {
                const std::string_view text = interner_.view(name);
                if (text.rfind("$tmp", 0) == 0 || text.rfind("$if", 0) == 0 ||
                    text.rfind("$value_block", 0) == 0 ||
                    text.rfind("$match", 0) == 0 ||
                    text.rfind("$para_result", 0) == 0 ||
                    text.rfind("$refarg", 0) == 0 ||
                    text.rfind("$move_receiver", 0) == 0 ||
                    text.rfind("$move_arg", 0) == 0 ||
                    text.rfind("$move_ret", 0) == 0 ||
                    text.rfind("$dynlit", 0) == 0 ||
                    text.rfind("$elemlit", 0) == 0 ||
                    text.rfind("$elemtemp", 0) == 0 ||
                    text.rfind("$implicit_elements", 0) == 0 ||
                    text.rfind("$eq_arg", 0) == 0 || text.rfind("$op", 0) == 0 ||
                    text.rfind("$ref", 0) == 0) {
                  continue;  // group-scoped materialization temporary
                }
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
      check.fail = emit_raise(types_.borrow_conflict_exception_type(), lowered.span, "borrow conflict");
      emit(mir::Stmt{lowered.span, std::move(check)});
    };
    const auto borrow_managed = [&](TypeId type) {
      return hir_.borrow_managed_types.contains(types_.unqualified(type).value());
    };
    if (function.is_class_method && !function.is_const_method && !function.params.empty()) {
      const std::string_view full = interner_.view(function.name);
      const std::size_t dot = full.rfind('.');
      const std::string_view method = dot == std::string_view::npos ? full : full.substr(dot + 1);
      // `operator[]` (or its legacy `__op_index_<n>` spelling) is the borrow-only
      // subscript role (S05.2.R04.16); cursor protocol and construction/destruction are
      // structure-neutral.
      const bool borrow_only =
          method == "operator[]" || method.starts_with("__op_index") ||
          method == "next" || method == "current" || method == "iterator" ||
          method == "__ctor" || method == "__dtor";
      const LocalId self = function.params.front();
      const TypeId self_type = lowered.locals[self.value()].type;
      if (!borrow_only && !borrow_managed(self_type)) {
        borrow_check(self_type, mir::Place{MirLocalId{self.value()}, {}});
      }
    }
    for (LocalId param : function.params) {
      const hir::HirLocal& local = function.locals[param.value()];
      if (!local.is_ref || local.is_const) continue;
      const TypeId owner =
          types_.unqualified(types_.info(lowered.locals[param.value()].type).element);
      if (!types_.is_class(owner) || borrow_managed(owner)) continue;
      mir::Place place{MirLocalId{param.value()}, {}};
      place.projections.push_back(
          mir::Projection{mir::Projection::Kind::Deref, MirLocalId{}, 0});
      borrow_check(owner, std::move(place));
    }
    // Zero locals whose tree owns a destructor so every return path can drop safely.
    for (std::size_t i = 0; i < lowered.locals.size(); ++i) {
      const mir::MirLocal& local = lowered.locals[i];
      if (local.is_param || !dtor_value(local.type)) {
        continue;
      }
      mir::AssignStmt zero;
      zero.place = mir::Place{MirLocalId{static_cast<std::uint32_t>(i)}, {}};
      zero.rvalue = mir::ZeroRvalue{local.type};
      emit(mir::Stmt{lowered.span, std::move(zero)});
    }
    // Runtime construction flags for top-level locals whose cleanup would otherwise run
    // on a zero shell when the shared unwind pad is entered before their declaration.
    top_level_init_flags_.clear();
    for (std::size_t i = 0; i < top_level.size(); ++i) {
      if (!top_level[i]) continue;
      const mir::MirLocal& local = lowered.locals[i];
      if (local.is_param || !dtor_value(local.type)) continue;
      const MirLocalId flag = new_temp(types_.bool_type());
      top_level_init_flags_[static_cast<std::uint32_t>(i)] = flag;
      mir::AssignStmt zero_flag;
      zero_flag.place = mir::Place{flag, {}};
      zero_flag.rvalue = mir::Operand{types_.bool_type(), mir::BoolConstant{false}};
      emit(mir::Stmt{lowered.span, std::move(zero_flag)});
    }
    // Software stack-limit check at function entry: when the runtime reports an exhausted
    // task stack, the fail block raises a catchable StackOverflowException.
    {
      const TypeId overflow_type = types_.stack_overflow_exception_type();
      BlockId fail;
      if (unwind_exceptions_) {
        // Nothing is scope-live at function entry, so the raise needs no landing pad or
        // unwind edge: it propagates straight to the caller (a landing pad here would add
        // an exception temporary to every frame).
        fail = new_block();
        const BlockId saved = current_block_;
        current_block_ = fail;
        mir::RaiseExceptionStmt raised{};
        raised.tag = overflow_type;
        raised.message = "task stack overflow";
        emit(mir::Stmt{lowered.span, std::move(raised)});
        set_terminator(mir::UnreachableTerminator{});
        current_block_ = saved;
      } else {
        fail = emit_raise(overflow_type, lowered.span, "task stack overflow");
      }
      mir::StackCheckStmt check;
      check.fail = fail;
      emit(mir::Stmt{lowered.span, std::move(check)});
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
    const auto drop_local_once = [&](std::size_t i, const mir::MirLocal& local) {
      mir::Place place{MirLocalId{static_cast<std::uint32_t>(i)}, {}};
      if (const auto count = array_init_counts_.find(static_cast<std::uint32_t>(i));
          count != array_init_counts_.end()) {
        emit_array_prefix_drop(MirLocalId{static_cast<std::uint32_t>(i)}, local.type,
                               count->second, lowered.span);
        return;
      }
      if (managed_value(local.type)) {
        block(current_block_).stmts.push_back(mir::Stmt{
            lowered.span, mir::ReleaseStmt{mir::Operand{local.type, place}}});
      } else if (dtor_value(local.type) && !(local.is_param && lifecycle_hook)) {
        emit_raw_drop(place, local.type, lowered.span);
      }
    };
    const auto guarded_drop_local = [&](std::size_t i, const mir::MirLocal& local) {
      const auto flag = top_level_init_flags_.find(static_cast<std::uint32_t>(i));
      if (flag == top_level_init_flags_.end() ||
          array_init_counts_.contains(static_cast<std::uint32_t>(i))) {
        drop_local_once(i, local);
        return;
      }
      const BlockId drop_block = new_block();
      const BlockId skip_block = new_block();
      set_terminator(mir::BranchTerminator{
          mir::Operand{types_.bool_type(), mir::Place{flag->second, {}}}, drop_block,
          skip_block});
      current_block_ = drop_block;
      drop_local_once(i, local);
      if (current_block_.valid()) set_terminator(mir::GotoTerminator{skip_block});
      current_block_ = skip_block;
    };
    if (function_unwind_.valid()) {
      current_block_ = function_unwind_;
      if (unwind_exceptions_) {
        // Landing pads drop the block scopes they cross. Owned parameters and top-level
        // locals are not in a block scope, and no Return terminator exists on this path,
        // so the resume pad releases them here (mirroring insert_class_rc's return and
        // the return-path destructor walk).
        for (std::size_t i = lowered.locals.size(); i-- > 0;) {
          const mir::MirLocal& local = lowered.locals[i];
          if (local.is_transferred || local.block_scoped) continue;
          if (local.is_param) {
            const TypeId type = local.type;
            const bool owned_handle =
                types_.is_class(type) || types_.is_interface_value(type) ||
                types_.is_dynamic_array(type) || types_.is_delegate(type) ||
                types_.is_weak(type);
            const bool owned_aggregate =
                (types_.is_struct(type) || types_.is_union(type) ||
                 types_.is_variant(type) ||
                 types_.kind(type) == TypeKind::Array) &&
                managed_value(type) && !contains_user_destructor(type);
            const bool owned_manual =
                dtor_value(type) && !lifecycle_hook;
            if (local.is_receiver || local.is_ref ||
                (!owned_handle && !owned_aggregate && !owned_manual)) {
              continue;
            }
          } else if (i >= top_level_locals_.size() || !top_level_locals_[i]) {
            continue;
          }
          if (local.is_param) {
            drop_local_once(i, local);
          } else {
            guarded_drop_local(i, local);
          }
        }
        // A noexcept function and a C ABI boundary must not let an exception escape:
        // terminate after the frame's own cleanups ran.
        const bool boundary = lowered.is_noexcept || function.is_export;
        if (boundary) {
          block(current_block_).stmts.push_back(
              mir::Stmt{lowered.span, mir::TerminateStmt{}});
        } else {
          // No handler in this frame matched: continue unwinding in the caller.
          block(current_block_).stmts.push_back(
              mir::Stmt{lowered.span, mir::ResumeStmt{inflight_exception_}});
        }
        set_terminator(mir::UnreachableTerminator{});
      } else {
        // Only the entry point reports an uncaught exception; other functions return a default
        // value with the pending flag set so callers can continue unwinding.
        const bool boundary =
            interner_.view(function.name) == "main" || lowered.is_noexcept;
        if (boundary) {
          // The boundary aborts after its cleanup, so it cannot rely on the return-path
          // passes; drop top-level locals/owned parameters here once, before the check.
          const bool saved_cleanup = emitting_unwind_cleanup_;
          emitting_unwind_cleanup_ = true;
          for (std::size_t i = lowered.locals.size(); i-- > 0;) {
            const mir::MirLocal& local = lowered.locals[i];
            if (local.is_transferred || local.block_scoped) continue;
            if (local.is_param) {
              const TypeId type = local.type;
              const bool owned_handle =
                  types_.is_class(type) || types_.is_interface_value(type) ||
                  types_.is_dynamic_array(type) || types_.is_delegate(type) ||
                  types_.is_weak(type);
              const bool owned_aggregate =
                  (types_.is_struct(type) || types_.is_union(type) ||
                   types_.is_variant(type) ||
                   types_.kind(type) == TypeKind::Array) &&
                  managed_value(type) && !contains_user_destructor(type);
              const bool owned_manual =
                  dtor_value(type) && !lifecycle_hook;
              if (local.is_receiver || local.is_ref ||
                  (!owned_handle && !owned_aggregate && !owned_manual)) {
                continue;
              }
            } else if (i >= top_level_locals_.size() || !top_level_locals_[i]) {
              continue;
            }
            if (local.is_param) {
              drop_local_once(i, local);
            } else {
              guarded_drop_local(i, local);
            }
          }
          emitting_unwind_cleanup_ = saved_cleanup;
          mir::Stmt uncaught{lowered.span, mir::UncaughtCheckStmt{}};
          block(current_block_).stmts.push_back(std::move(uncaught));
          set_terminator(mir::UnreachableTerminator{});
        } else if (types_.is_void(lowered.return_type)) {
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
    }

    // Run struct destructors in reverse declaration order before each return.
    const std::size_t local_count = lowered.locals.size();
    std::vector<BlockId> return_blocks;
    for (const mir::BasicBlock& bb : lowered.blocks) {
      if (!bb.terminator) continue;
      if (!std::holds_alternative<mir::ReturnTerminator>(*bb.terminator)) continue;
      return_blocks.push_back(bb.id);
    }
    for (BlockId return_block : return_blocks) {
      auto terminator = std::move(block(return_block).terminator);
      block(return_block).terminator.reset();
      current_block_ = return_block;
      std::unordered_set<std::uint32_t> snapshot;
      bool has_snapshot = false;
      if (const auto found = return_initialized_snapshots_.find(return_block.value());
          found != return_initialized_snapshots_.end()) {
        snapshot = found->second;
        has_snapshot = true;
      }
      for (std::size_t i = local_count; i-- > 0;) {
        const mir::MirLocal& local = lowered.locals[i];
        if (local.is_transferred) continue;
        // A by-value parameter owns its value (S06.1.R02.2): the callee drops structs
        // whose tree owns a destructor, whether declared on the type or on a field.
        if (!dtor_value(local.type)) continue;
        if (local.is_param && lifecycle_hook) continue;
        if (!local.is_param &&
            (i >= top_level_locals_.size() || !top_level[i])) {
          continue;
        }
        if (has_snapshot && !local.is_param &&
            !snapshot.contains(static_cast<std::uint32_t>(i))) {
          continue;
        }
        // Same walk as a scope drop: the user destructor runs first, then the owned
        // fields are released and the storage is zeroed.
        if (const auto count = array_init_counts_.find(static_cast<std::uint32_t>(i));
            count != array_init_counts_.end()) {
          emit_array_prefix_drop(MirLocalId{static_cast<std::uint32_t>(i)},
                                 local.type, count->second, lowered.span);
          continue;
        }
        emit_raw_drop(mir::Place{MirLocalId{static_cast<std::uint32_t>(i)}, {}},
                      local.type, lowered.span);
      }
      block(current_block_).terminator = std::move(terminator);
    }
    fill_ctor_cleanup(function);
    if (unwind_exceptions_) {
      prune_trivial_unwind_edges();
      compact_dead_landing_pads();
    }
  }

  function_ = nullptr;
  return lowered;
}

void MirLowering::prune_trivial_unwind_edges() {
  if (!function_unwind_.valid()) return;
  // The resume pad does work when it releases owned parameters or top-level locals before
  // resuming: then every throwing call still needs its landing pad.
  const mir::BasicBlock& resume = function_->blocks[function_unwind_.value()];
  if (resume.stmts.size() != 1 ||
      !std::holds_alternative<mir::ResumeStmt>(resume.stmts.front().data)) {
    return;
  }
  // Follow pass-through blocks (an empty constructor cleanup pad, for example) to the
  // resume pad.
  const auto reaches_resume = [&](BlockId target) {
    for (std::size_t hops = 0; hops < function_->blocks.size(); ++hops) {
      if (target == function_unwind_) return true;
      if (!target.valid() || target.value() >= function_->blocks.size()) return false;
      const mir::BasicBlock& pass = function_->blocks[target.value()];
      if (!pass.stmts.empty() || !pass.terminator.has_value()) return false;
      const auto* next = std::get_if<mir::GotoTerminator>(&*pass.terminator);
      if (next == nullptr) return false;
      target = next->target;
    }
    return false;
  };
  const auto pad_is_trivial = [&](BlockId pad) {
    if (!pad.valid() || pad.value() >= function_->blocks.size()) return false;
    const mir::BasicBlock& pad_block = function_->blocks[pad.value()];
    if (pad_block.stmts.size() != 2) return false;
    const auto* landing = std::get_if<mir::LandingPadStmt>(&pad_block.stmts[0].data);
    if (landing == nullptr || landing->dispatch) return false;
    const auto* save = std::get_if<mir::AssignStmt>(&pad_block.stmts[1].data);
    if (save == nullptr || !save->place.projections.empty() ||
        save->place.local != inflight_exception_) {
      return false;
    }
    if (!pad_block.terminator.has_value()) return false;
    const auto* next = std::get_if<mir::GotoTerminator>(&*pad_block.terminator);
    return next != nullptr && reaches_resume(next->target);
  };
  for (mir::BasicBlock& block : function_->blocks) {
    for (mir::Stmt& statement : block.stmts) {
      std::visit(
          [&](auto& data) {
            using T = std::decay_t<decltype(data)>;
            if constexpr (std::is_same_v<T, mir::CallStmt> ||
                          std::is_same_v<T, mir::DynamicCallStmt> ||
                          std::is_same_v<T, mir::IndirectCallStmt> ||
                          std::is_same_v<T, mir::ThrowStmt> ||
                          std::is_same_v<T, mir::ThrowTransferredStmt> ||
                          std::is_same_v<T, mir::RaiseExceptionStmt>) {
              if (data.unwind.present && pad_is_trivial(data.unwind.target)) {
                // Nothing in this frame runs on the exceptional path: a plain call lets
                // the unwinder skip the frame through CFI alone instead of installing a
                // landing pad that saves the exception object and resumes immediately.
                data.unwind.present = false;
                data.unwind.target = BlockId{};
              }
            }
          },
          statement.data);
    }
  }
}

void MirLowering::compact_dead_landing_pads() {
  const std::size_t count = function_->blocks.size();
  const auto for_each_block_ref = [](mir::StmtData& data, auto&& apply) {
    std::visit(
        [&](auto& d) {
          using T = std::decay_t<decltype(d)>;
          if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
            apply(d.arithmetic_fail);
            apply(d.oom_fail);
          } else if constexpr (std::is_same_v<T, mir::CallStmt> ||
                               std::is_same_v<T, mir::DynamicCallStmt> ||
                               std::is_same_v<T, mir::IndirectCallStmt> ||
                               std::is_same_v<T, mir::ThrowStmt> ||
                               std::is_same_v<T, mir::ThrowTransferredStmt> ||
                               std::is_same_v<T, mir::RaiseExceptionStmt>) {
            apply(d.unwind.target);
          } else if constexpr (std::is_same_v<T, mir::CheckBoundsStmt> ||
                               std::is_same_v<T, mir::CheckNullStmt> ||
                               std::is_same_v<T, mir::StackCheckStmt> ||
                               std::is_same_v<T, mir::CheckFloatToIntStmt> ||
                               std::is_same_v<T, mir::CheckEnumValueStmt> ||
                               std::is_same_v<T, mir::WeakUpgradeStmt> ||
                               std::is_same_v<T, mir::BorrowCheckStmt> ||
                               std::is_same_v<T, mir::TagCheckStmt> ||
                               std::is_same_v<T, mir::DynamicCastStmt>) {
            apply(d.fail);
          } else if constexpr (std::is_same_v<T, mir::CheckArithmeticStmt>) {
            apply(d.fail);
            apply(d.overflow_fail);
          } else if constexpr (std::is_same_v<T, mir::LockEnterStmt> ||
                               std::is_same_v<T, mir::AllocateStmt> ||
                               std::is_same_v<T, mir::TaskListCreateStmt> ||
                               std::is_same_v<T, mir::TaskListSpawnStmt>) {
            apply(d.oom_fail);
          }
        },
        data);
  };
  const auto for_each_terminator_ref = [](mir::Terminator& terminator, auto&& apply) {
    std::visit(
        [&](auto& d) {
          using T = std::decay_t<decltype(d)>;
          if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
            apply(d.target);
          } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
            apply(d.then_block);
            apply(d.else_block);
          }
        },
        terminator);
  };

  // Delete landing pads that no live edge targets any more, plus the orbit of a pruned pad:
  // an unreferenced block whose only statement is ResumeStmt/TerminateStmt (the function's
  // resume pad left behind when every edge that reached it was pruned). Dead pads still
  // reference their target through their goto terminator, so recompute the referenced set
  // after each round until nothing changes.
  std::vector<bool> dead(count, false);
  bool any_dead = false;
  for (;;) {
    std::vector<bool> referenced(count, false);
    const auto mark = [&](BlockId id) {
      if (id.valid() && id.value() < count) referenced[id.value()] = true;
    };
    if (function_->entry.valid() && function_->entry.value() < count) {
      referenced[function_->entry.value()] = true;
    }
    for (std::size_t i = 0; i < count; ++i) {
      if (dead[i]) continue;
      mir::BasicBlock& block = function_->blocks[i];
      for (mir::Stmt& statement : block.stmts) {
        for_each_block_ref(statement.data, mark);
      }
      if (block.terminator.has_value()) for_each_terminator_ref(*block.terminator, mark);
    }
    bool changed = false;
    for (std::size_t i = 0; i < count; ++i) {
      if (dead[i] || referenced[i]) continue;
      const mir::BasicBlock& block = function_->blocks[i];
      bool drop = false;
      if (!block.stmts.empty() &&
          std::holds_alternative<mir::LandingPadStmt>(block.stmts.front().data)) {
        drop = true;
      } else if (block.stmts.size() == 1 &&
                 (std::holds_alternative<mir::ResumeStmt>(block.stmts.front().data) ||
                  std::holds_alternative<mir::TerminateStmt>(block.stmts.front().data))) {
        drop = true;
      }
      if (!drop) continue;
      dead[i] = true;
      any_dead = true;
      changed = true;
    }
    if (!changed) break;
  }
  if (!any_dead) return;

  std::vector<BlockId> remap(count);
  std::uint32_t next = 0;
  for (std::size_t i = 0; i < count; ++i) {
    if (!dead[i]) remap[i] = BlockId{next++};
  }
  const auto remap_id = [&](BlockId& id) {
    if (id.valid() && id.value() < count) id = remap[id.value()];
  };
  std::vector<mir::BasicBlock> compacted;
  compacted.reserve(next);
  for (std::size_t i = 0; i < count; ++i) {
    if (dead[i]) continue;
    mir::BasicBlock block = std::move(function_->blocks[i]);
    for (mir::Stmt& statement : block.stmts) {
      for_each_block_ref(statement.data, remap_id);
    }
    if (block.terminator.has_value()) for_each_terminator_ref(*block.terminator, remap_id);
    block.id = remap[i];
    compacted.push_back(std::move(block));
  }
  function_->blocks = std::move(compacted);
  function_->entry = remap[function_->entry.value()];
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
}  // namespace muc
