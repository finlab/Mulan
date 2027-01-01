// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      HIR → MIR lowering (CFG, temporaries, explicit calls and conversions)
// not:       safety plans, drop/guard/check insertion, or codegen
// pass:      lower
// concept:   MIR lowering

#pragma once

#include <map>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"
#include "hir/hir.hpp"
#include "mir/mir.hpp"
#include "types/type_table.hpp"

namespace muc {

class MirLowering {
 public:
  // Expects a HIR unit that passed verification: lowering trusts types and ids and treats
  // inconsistencies as internal errors. TypeTable is only read for void-ness and types.
  // `unwind_exceptions` selects table-driven unwinding: throwing calls get landing-pad
  // successors instead of the pending-flag check statements.
  MirLowering(const hir::HirUnit& hir, const TypeTable& types,
              const StringInterner& interner, bool overflow_checks = true,
              bool bounds_checks = true, bool null_checks = true,
              bool debug_assertions = true, bool unwind_exceptions = false);

  mir::MirUnit lower();

 private:
  bool overflow_checks_ = true;
  bool bounds_checks_ = true;
  bool null_checks_ = true;
  // Lexical unsafe nesting (HIR `unsafe { }` blocks) in the current function. Statements
  // emitted while it is non-zero, or from an unsafe function, are marked unchecked.
  std::uint32_t unsafe_depth_ = 0;
  // Enclosing unsafe blocks that carry a `// SAFETY:` rationale; statements emitted while it
  // is non-zero are covered by a safety note.
  std::uint32_t safety_note_depth_ = 0;
  bool function_unsafe_ = false;
  // Unsafe operations keep a debug-build precondition check when this is true.
  bool debug_assertions_ = true;
  // Table-driven unwinding: calls that can raise carry `UnwindEdge`s to landing pads instead
  // of the pending-flag check statements.
  bool unwind_exceptions_ = false;
  [[nodiscard]] mir::MirFunction lower_function(const hir::HirFunction& function,
                                                std::size_t index);
  void insert_class_rc(mir::MirUnit& unit);
  // Destructors run during unwinding with the pending flag cleared and restore it on return.
  void protect_destructors(mir::MirUnit& unit);
  std::unordered_set<std::uint32_t> type_info_ids_;
  bool uses_type_info_query_ = false;
  bool uses_dynamic_type_info_ = false;
  // True when the type (at any depth, including static arrays and variant payloads) contains
  // a struct with a user destructor.
  [[nodiscard]] bool contains_user_destructor(TypeId type) const;
  // True when the type or any nested field/payload is declared `nomove`: storage-level
  // transfers (return elision) must keep the copy path for it.
  [[nodiscard]] bool contains_nomove(TypeId type) const;
  // Whole values that must be destroyed at scope exit: managed handles plus aggregates whose
  // leaves declare a destructor.
  [[nodiscard]] bool release_needed(TypeId type) const;
  // Constructor unwind: drop the fields that finished construction, in reverse order.
  void fill_ctor_cleanup(const hir::HirFunction& function);
  void emit_raw_drop(const mir::Place& place, TypeId type, Span span);
  // Destroys elements 0..count-1 of a static-array local (in element order, matching array
  // release), clears the storage, and resets `count` to zero.
  void emit_array_prefix_drop(MirLocalId local, TypeId type, MirLocalId count, Span span);
  // Whole values that transitively own managed handles (including variant payloads and
  // struct fields); struct-with-user-destructor is excluded because its destructor owns them.
  [[nodiscard]] bool managed_value(TypeId type) const;
  // Ownership handoff for one call-like expression. `sources` are zeroed after the call.
  // `temporaries` are compiler locals whose ownership moves to the callee: their statement
  // cleanup registration is suspended only by `commit_argument_transfers`, so an exception
  // raised while later arguments are evaluated still releases them.
  struct ArgumentTransfers {
    std::vector<std::pair<mir::Place, TypeId>> sources;
    std::vector<MirLocalId> temporaries;
  };
  // Prepares one argument for a by-value aggregate parameter the callee owns: a borrowed
  // lvalue reports `true` (the call site retains it right before the call), a temporary
  // queues an ownership handoff in `transfers`.
  [[nodiscard]] bool prepare_owned_aggregate_argument(
      const hir::HirLocal* parameter, mir::Operand& operand,
      ArgumentTransfers& transfers);
  // Queues a temporary argument for ownership transfer at the call.
  void transfer_argument_temporary(ArgumentTransfers& transfers,
                                   const mir::Place& place, TypeId type);
  // Applies the queued temporary handoffs right before the call is emitted.
  void commit_argument_transfers(ArgumentTransfers& transfers);
  // Marks a whole-local move source as transferred when its cleanup would otherwise
  // destroy a zeroed shell (variants, destructible structs, arrays).
  void mark_moved_from_transferred(const mir::Place& source, TypeId source_type);
  // Zeroes every deferred move source after a call and marks it transferred.
  void clear_moved_sources(ArgumentTransfers& transfers, Span span);
  // Copy/move-constructs a struct field from a borrowed place through the type's hook.
  // Returns false when the value is a temporary (storage transfer instead) or the type has
  // no hook. Used by aggregate literals so member hooks run in copy positions.
  // `allow_temp` forces the hook even for a temporary source: manual-lifecycle values
  // must never be moved by a compiler bit copy across a declaration/return boundary.
  [[nodiscard]] bool emit_hook_construct(const mir::Place& destination,
                                         const mir::Operand& source, TypeId type,
                                         bool is_move, Span span,
                                         bool allow_temp = false);
  // Initializes a fresh aggregate member (struct field, array element, union member, or
  // variant payload) from `source_id`. Unlike emit_hook_construct, this also consumes a
  // temporary source of a manual-lifecycle struct (user destructor): it runs the move hook
  // or transfers the storage and keeps the temporary's cleanup from destroying it.
  void emit_member_init(const mir::Place& destination, HirExprId source_id, Span span,
                        bool fresh = false);
  // Same as emit_member_init for an already-lowered operand; `source_expr` is still
  // inspected for `HirMove` / `HirCall`.
  void emit_member_store(const mir::Place& destination, const hir::HirExpr& source_expr,
                         mir::Operand value, Span span, bool fresh = false);
  void lower_stmt(const hir::HirStmt& statement);
  // Marks locals that hold a borrowed reference: ref-returning call results and copies /
  // casts of them. Dereferencing such a local is safe (the reference is valid by contract).
  static void mark_ref_return_values(mir::MirUnit& unit);
  // Recognizes calls to the C byte operations (memcpy/memmove/memset/memcmp) by symbol and
  // argument shape, so the verifier can apply byte-range rules to them.
  [[nodiscard]] mir::MemIntrinsic mem_intrinsic(
      FuncId callee, const std::vector<mir::Operand>& args) const;
  // Destroys a struct local (user destructor and nested destructor fields); returns true
  // when it handled the cleanup so the caller does not also release the whole value.
  bool emit_struct_drop(MirLocalId local, Span span);
  // Calls the user destructor registered for `type` on `place`, if any. The pointer passed to
  // the hook is mutable even when `place` is a const-qualified object: destruction is lifetime
  // management, not source-level mutation.
  [[nodiscard]] mir::Operand destructor_self(const mir::Place& place, TypeId base_type,
                                             Span span);
  [[nodiscard]] TypeId declared_place_type(const mir::MirFunction& function,
                                           const mir::Place& place) const;
  // Releases expression temporaries created since `mark` and truncates the list.
  void emit_statement_temp_releases(std::size_t mark, Span span);
  // Releases (without truncating) expression temporaries created since `mark`; used on
  // exception edges so the normal statement-end release still runs on the success path.
  void emit_temp_releases_from(std::size_t mark, Span span);
  // Shared exception-cleanup chains (#605). A landing pad or pending failure path jumps to
  // a hash-consed (action, next) chain instead of inlining every live local's drop at each
  // throw point, so identical drop suffixes are emitted once per function.
  enum class CleanupActionKind : std::uint8_t {
    StructDrop,
    ReleaseClear,
    BorrowRelease,
    PrefixArrayDrop,
    LockExit,
    EndCatch,
  };
  struct CleanupAction {
    CleanupActionKind kind = CleanupActionKind::ReleaseClear;
    MirLocalId local;
    TypeId type;
    MirLocalId aux;  // array prefix counter or catch exception slot
  };
  // Appends what `emit_temp_releases_from(mark, ...)` would emit, in execution order.
  void collect_temp_release_actions(std::vector<CleanupAction>& actions,
                                    std::size_t mark) const;
  // Appends what `emit_scope_drops(stop_depth, ..., include_top_level)` would emit.
  void collect_scope_drop_actions(std::vector<CleanupAction>& actions,
                                  std::size_t stop_depth, bool include_top_level) const;
  // Returns the entry block of a shared chain that runs `actions` then jumps to `target`.
  BlockId cleanup_chain(const std::vector<CleanupAction>& actions, BlockId target);
  void emit_cleanup_action(const CleanupAction& action, Span span);
  using CleanupChainKey =
      std::tuple<std::uint8_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t>;
  std::map<CleanupChainKey, BlockId> cleanup_chain_cache_;
  std::vector<bool> top_level_locals_;
  std::vector<MirLocalId> statement_temps_;
  // Class-construction temps whose constructor has not completed; their destructor must not
  // run if the constructor (or an argument) throws.
  std::vector<MirLocalId> constructing_temps_;
  // Marks of the statement-temp list for each active `lower_stmt` invocation; the exception
  // edge releases everything evaluated so far in the innermost statement.
  std::vector<std::size_t> statement_temp_marks_;
  // Locals whose initializer is in flight; an exception edge must not drop them yet.
  std::unordered_set<std::uint32_t> pending_init_locals_;
  // Declarations in a statement group (for example `T x = y;` lowered through a hook) are
  // not initialized until the group's final statement completes.
  std::unordered_set<std::uint32_t> group_pending_locals_;
  // Locals whose declaration has finished at the current program point; scope drops on an
  // exception edge only release these (later declarations have not run at runtime).
  std::unordered_set<std::uint32_t> initialized_locals_;
  // Initialized-set snapshot at each return block, so return cleanup never drops a local
  // declared after the return point.
  std::unordered_map<std::uint32_t, std::unordered_set<std::uint32_t>>
      return_initialized_snapshots_;
  // Runtime "constructed" flag for top-level locals with destructors, used by the shared
  // unwind pad (which may be entered before the local's declaration executed).
  std::unordered_map<std::uint32_t, MirLocalId> top_level_init_flags_;
  void mark_local_initialized(std::uint32_t id);
  // Constructor unwind target and per-field "construction finished" flags (only for struct
  // fields that need a destructor).
  BlockId ctor_cleanup_;
  std::unordered_map<std::uint32_t, MirLocalId> field_flags_;
  // Static-array locals initialized element-by-element: runtime count of fully constructed
  // elements so unwinding destroys only the constructed prefix.
  std::unordered_map<std::uint32_t, MirLocalId> array_init_counts_;
  LocalId ctor_this_;
  std::vector<std::vector<LocalId>> block_scopes_;
  // Debug-info lexical scope stack: index into MirFunction::scopes (0 = function body).
  std::uint32_t current_scope_ = 0;
  std::vector<std::size_t> loop_scope_depths_;
  std::vector<std::size_t> try_scope_depths_;
  bool emitting_drop_ = false;
  // Emits `end_catch` for the handlers that own `depth` and leaves the entries in place:
  // every exit path out of the scope needs its own end-catch. `forget_catch_end` drops the
  // entries once the lexical scope is finished.
  void emit_catch_end(std::size_t depth, Span span);
  void forget_catch_end(std::size_t depth, MirLocalId exception);
  void emit_scope_drops(std::size_t stop_depth, Span span, bool include_top_level = false);
  [[nodiscard]] mir::Operand lower_expr(HirExprId id);
  // Large expression categories are lowered out of line; `lower_expr` dispatches to them.
  [[nodiscard]] mir::Operand lower_expr_construct(const hir::HirExpr& expr,
                                                  const hir::HirConstruct& data);
  [[nodiscard]] mir::Operand lower_expr_new_array(const hir::HirExpr& expr,
                                                  const hir::HirNewArray& data);
  [[nodiscard]] mir::Operand lower_expr_question(const hir::HirExpr& expr,
                                                 const hir::HirQuestion& data);
  [[nodiscard]] mir::Operand lower_expr_call(const hir::HirExpr& expr,
                                             const hir::HirCall& data);
  [[nodiscard]] mir::Operand lower_expr_weak_upgrade_option(
      const hir::HirExpr& expr, const hir::HirWeakUpgradeOption& data);
  [[nodiscard]] mir::Operand lower_expr_binary(const hir::HirExpr& expr,
                                               const hir::HirBinary& data);
  [[nodiscard]] mir::Operand lower_expr_conditional(const hir::HirExpr& expr,
                                                    const hir::HirConditional& data);
  [[nodiscard]] mir::Place lower_place(const hir::HirPlace& place, TypeId* out_type, Span span);

  [[nodiscard]] BlockId new_block();
  [[nodiscard]] MirLocalId new_temp(TypeId type);
  [[nodiscard]] mir::BasicBlock& block(BlockId id);
  [[nodiscard]] mir::Operand copy_of(MirLocalId local, TypeId type) const;
  void emit(mir::Stmt statement);
  // Opens a nested lexical scope for debug info (span = the block's braces) and makes it
  // current; leave_lexical_scope() returns to its parent.
  std::uint32_t enter_lexical_scope(Span span);
  void leave_lexical_scope();
  void set_terminator(mir::Terminator terminator);
  void emit_exception_check(MirLocalId free_on_failure = {});
  // Unwind mode: whether a call statement can raise and therefore needs an unwind edge.
  [[nodiscard]] bool call_may_throw(const mir::Stmt& statement) const;
  // Unwind mode: attaches the landing-pad successor to the statement just emitted.
  void emit_unwind_edge(MirLocalId free_on_failure = {});
  // Unwind mode, after the function is fully lowered (resume and constructor pads filled):
  // drops the unwind edges whose landing pad only saves the exception and jumps to a
  // resume pad that has nothing to release. The unwinder then skips the frame through
  // CFI alone, instead of installing a landing pad that just resumes.
  void prune_trivial_unwind_edges();
  // Unwind mode: removes landing-pad blocks that no live unwind edge targets any more and
  // renumbers the remaining blocks (every BlockId field is remapped).
  void compact_dead_landing_pads();
  [[nodiscard]] BlockId ensure_unwind();
  void lower_try(const hir::HirTry& try_stmt, Span span);
  // Lowers `HirInitPlace`: stores/constructs the initializer directly into the
  // zero-initialized unit-object destination place (S15.7.R01).
  void lower_init_place(const hir::HirInitPlace& data, Span span);
  [[nodiscard]] BlockId emit_raise(TypeId tag, Span span,
                                   std::string message = {},
                                   std::vector<mir::Operand> message_args = {});

  [[noreturn]] static void internal(const char* message);
  // Classifies why an unsafe statement is unsafe (audit metadata; see mir::UnsafeKind).
  [[nodiscard]] mir::UnsafeKind classify_unsafe(const mir::Stmt& statement) const;

  struct LoopTargets {
    BlockId break_target;
    BlockId continue_target;
  };

  const hir::HirUnit& hir_;
  const TypeTable& types_;
  const StringInterner& interner_;
  mir::MirFunction* function_ = nullptr;
  BlockId current_block_;
  BlockId function_unwind_;
  // Unwind mode: the in-flight exception object, shared by the per-call landing pads and the
  // catch dispatch; allocated once per function.
  MirLocalId inflight_exception_;
  // Set while cleanup statements for an exception already in flight are emitted: unwind
  // landing pads (a nested call gets a terminate pad) and pending-mode failure paths (the
  // pending flag is already set, so destructor drops must not report it as uncaught).
  bool emitting_unwind_cleanup_ = false;
  // Unwind mode: active catch handlers keyed by the scope depth that owns the binding.
  // Leaving that scope (return, break, throw, normal fall-through) ends the catch and
  // releases the binding, so the runtime reference is released on every exit path. The
  // binding clear makes a second release on a path that also drops it a no-op.
  struct CatchScope {
    std::size_t depth = 0;
    MirLocalId exception;
    MirLocalId binding;
  };
  std::vector<CatchScope> catch_scopes_;
  // Each try owns an exception slot so nested handlers keep their in-flight exception
  // apart; pads targeting the function resume pad use `inflight_exception_`.
  struct ExceptionTarget {
    BlockId block;
    MirLocalId slot;
  };
  std::vector<ExceptionTarget> exception_targets_;
  std::vector<LoopTargets> loop_stack_;
};

}  // namespace muc
