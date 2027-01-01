// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the MIR data model: places, operands, rvalues, statements, terminators, CFG
// not:       lowering (mir/mir_lower.hpp), printing, verification, or codegen
// pass:      mir onwards
// concept:   MIR

#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include "base/id.hpp"
#include "source/span.hpp"
#include "syntax/operator.hpp"
#include "types/type_table.hpp"

namespace muc::mir {

struct MirLocal {
  MirLocal() = default;
  MirLocal(InternedString name, TypeId type, bool is_param, bool is_temp, bool block_scoped,
           bool is_borrow_guard)
      : name(name),
        type(type),
        is_param(is_param),
        is_temp(is_temp),
        block_scoped(block_scoped),
        is_borrow_guard(is_borrow_guard) {}

  InternedString name;  // invalid for compiler temporaries
  TypeId type;
  bool is_param = false;
  bool is_temp = false;
  bool block_scoped = false;
  bool is_borrow_guard = false;
  // Synthetic `lock{}` guard: holds the runtime gate pointer and is released by scope cleanup.
  bool is_lock_guard = false;
  // The implicit class receiver (`this`); borrowed from the caller, never retained here.
  bool is_receiver = false;
  // Compiler temporary whose ownership was transferred to a callee; never released here.
  bool is_transferred = false;
  // A `ref`/`const ref`/`move` parameter: the local holds a pointer to the
  // caller's place. Dereferencing it is safe (alignment is guaranteed by the caller).
  bool is_ref = false;
  // Compiler-managed pointer (closure environment, self binding): lowering guarantees a
  // valid, aligned address, so dereferencing it is trusted even in safe statements.
  bool is_trusted = false;
  // Source position of the declaration; invalid for compiler temporaries.
  Span span;
};

// Lexical scope tree for debug info. Scope 0 is the function body; every other entry is a
// source block, nested in `parent` and carrying the span of its braces. Statements and
// variables are attributed to the innermost scope whose span contains them.
struct MirScope {
  std::uint32_t parent = 0;
  Span span;
};

// Index is the only projection today; field/deref join with aggregates and pointers.
struct Projection {
  enum class Kind : std::uint8_t {
    Index,
    Deref,
    Field,
    PtrIndex,
    VariantTag,
    VariantPayload,
    DynamicIndex,
  } kind = Kind::Index;
  MirLocalId index;              // an isize-typed local holding the index (Index only)
  std::uint32_t field = 0;       // struct field index (Field) or alternative index
  std::uint32_t payload_index = 0;  // payload position within a variant alternative
  // Carried from `hir::HirProjection::trusted`: an `unsafe promote *p` author assertion makes
  // the dereference safe without a surrounding `unsafe` block. Null checks still apply.
  bool trusted = false;
};

struct Place {
  MirLocalId local;
  std::vector<Projection> projections;
};

struct IntConstant {
  std::uint64_t value = 0;
};
struct FloatConstant {
  double value = 0.0;
};
struct BoolConstant {
  bool value = false;
};
struct CharConstant {
  std::uint8_t value = 0;
};
struct NullConstant {};
struct CStringConstant {
  InternedString value;
};
struct VoidValue {};

// An operand is always typed. Void is not a value: it only marks a call without a
// destination and may not be stored anywhere. Constants are flattened into the operand so a
// single visit sees them directly.
using OperandValue =
    std::variant<Place, IntConstant, FloatConstant, BoolConstant, CharConstant, NullConstant,
                 CStringConstant, VoidValue>;

struct Operand {
  TypeId type;
  OperandValue value;
};

struct UnaryRvalue {
  UnaryOp op = UnaryOp::Positive;
  Operand operand;
};

struct BinaryRvalue {
  BinaryOp op = BinaryOp::Add;
  Operand lhs;
  Operand rhs;
};

// A conversion; `to` is also the destination type. `explicit_cast` distinguishes `as`
// (any explicit conversion) from sema-inserted implicit widening.
struct CastRvalue {
  Operand operand;
  TypeId to;
  bool explicit_cast = false;
  bool array_adopt = false;  // internal std.mem.array_from_block adoption (ownership transfer)
};

// `&place`: the address of a place (safe pointer formation).
struct AddressRvalue {
  Place place;
};

// A zero value of a (possibly aggregate) type.
struct ZeroRvalue {
  TypeId type;
};
struct ExternGlobalRvalue {
  InternedString name;
  TypeId type;
};
struct GlobalAddressRvalue {
  InternedString name;
  TypeId base_type;
  TypeId type;
};
struct FunctionAddressRvalue {
  FuncId function;
  TypeId type;
};
struct DelegateEqualsStmt {
  Operand left;
  Operand right;
  MirLocalId destination;
};
struct DelegateIsNullStmt {
  Operand value;
  MirLocalId destination;
};

// Reads dimension `axis` (0-based) of a rectangular dynamic array header.
struct DynamicLengthStmt {
  Operand value;
  MirLocalId destination;
};
struct NewArrayStmt {
  TypeId element;
  Operand length;       // runtime outer length
  TypeId leaf;
  std::uint64_t static_count = 1;
  MirLocalId destination;
  // S13.3.R01.3: negative size or byte-count overflow raises ArithmeticException;
  // a failed allocation raises OutOfMemoryException.
  BlockId arithmetic_fail;
  BlockId oom_fail;
};
// Overwrites a dynamic array header's recorded element count; construction uses it to
// expose only the constructed prefix when a leaf constructor unwinds.
struct SetArrayLengthStmt {
  Operand array;
  Operand length;
};
// Address of one flat element inside a dynamic array's data area (`handle + data_offset + i *
// sizeof(leaf)`, data_offset >= 16 aligned to the element), used to construct leaf elements
// in place.
struct ArrayElementAddressStmt {
  Operand array;        // dynamic array handle
  Operand index;        // isize flat index
  TypeId element;       // leaf type
  MirLocalId destination;  // pointer to element
};
struct MakeCapturingDelegateStmt {
  FuncId function;
  TypeId env_type;
  std::vector<Operand> captures;
  MirLocalId destination;
  std::vector<bool> capture_moves{};
  std::vector<FuncId> capture_hooks{};
};
struct MakeDelegateStmt {
  Operand value;
  MirLocalId destination;
  FuncId source;
};
// Exceptional successor of a statement that can raise. When the statement unwinds, control
// resumes at `target`, a landing-pad block (`LandingPadStmt` first). The normal path continues
// with the next statement, or is unreachable for throw/raise statements.
struct UnwindEdge {
  BlockId target;
  bool present = false;
};

struct IndirectCallStmt {
  Operand callee;
  std::vector<Operand> args;
  bool has_destination = false;
  MirLocalId destination;
  UnwindEdge unwind;
};
struct ExternStoreStmt {
  InternedString name;
  TypeId type;
  Operand value;
};

using Rvalue = std::variant<Operand, UnaryRvalue, BinaryRvalue, CastRvalue, AddressRvalue,
                            ZeroRvalue, ExternGlobalRvalue, GlobalAddressRvalue, FunctionAddressRvalue>;

struct AssignStmt {
  Place place;
  Rvalue rvalue;
  bool moves = false;  // ownership transfers from the rvalue; no retain
  // The destination is uninitialized storage being initialized (runtime unit object):
  // do not release the previous destination value before storing.
  bool fresh = false;
};

// Clears a managed handle place to null without releasing the old value.
struct ClearStmt {
  Place place;
  TypeId type;
};

// Recognized C memory operations on `CallStmt`. The call still carries the generic argument
// list; the tag lets the verifier apply the byte-range rules (destination capacity, overlap).
enum class MemIntrinsic : std::uint8_t { None, Copy, Move, Fill, Compare };

struct CallStmt {
  FuncId callee;
  std::vector<Operand> args;
  bool has_destination = false;
  Place destination;
  MemIntrinsic mem = MemIntrinsic::None;
  UnwindEdge unwind;
};

// Runtime-check policy carried by check statements (mir-contracts §4.4). 0.1 lowering emits
// either the check (AlwaysCheck) or no node at all for the global `--bounds/--null/--overflow`
// opt-outs; the remaining values are reserved for per-operation policies.
enum class CheckPolicy : std::uint8_t {
  AlwaysCheck,
  DebugOnly,
  ReleaseElidable,
  UnsafeNoCheck,
};

// `0 <= index < length`, checked before a place with an index projection is used.
struct CheckBoundsStmt {  Operand index;
  std::uint64_t length = 0;
  bool has_dynamic_length = false;
  Operand length_operand;
  // The array place being indexed (the prefix before this projection). Keeps the check tied
  // to the array whose length it read, so the verifier can match it to the guarded access.
  Place array;
  BlockId fail;  // raised as IndexException when the check fails
  CheckPolicy policy = CheckPolicy::AlwaysCheck;
};

// The pointer must be non-null before a deref projection is used.
struct CheckNullStmt {
  Operand pointer;
  BlockId fail;  // raised as NullReferenceException when the pointer is null
  CheckPolicy policy = CheckPolicy::AlwaysCheck;
};

// Software stack-limit check at Mulan function entry. The runtime's
// muc_task_stack_check reports whether the current task's stack is exhausted; when it
// returns non-zero control transfers to `fail`, which raises StackOverflowException.
struct StackCheckStmt {
  BlockId fail;  // raised as StackOverflowException when the stack is exhausted
};

// Traps signed overflow, division by zero, and invalid shift counts (S04.5.R01).
// `op` is Add/Sub/Mul/Divide/Remainder/ShiftLeft/ShiftRight; unsigned Add/Sub/Mul are
// never checked. Unary negation is expressed as Sub with a zero lhs.
struct CheckArithmeticStmt {
  BinaryOp op = BinaryOp::Add;
  Operand lhs;
  Operand rhs;
  BlockId fail;  // raised as ArithmeticException when the check fails
  // Signed `<<` result overflow only: when valid, that failure branches here instead of
  // `fail` so the two shift errors raise distinct messages. Invalid when unused.
  BlockId overflow_fail;
  CheckPolicy policy = CheckPolicy::AlwaysCheck;
};

// Traps NaN and out-of-range float → integer casts (S02.5).
struct CheckFloatToIntStmt {
  Operand value;  // float operand
  TypeId to;      // integer destination type
  BlockId fail;   // raised as ArithmeticException when the check fails
  CheckPolicy policy = CheckPolicy::AlwaysCheck;
};

// Traps an integer value that is not one of an enum's variant values (S03.3.R02.3).
struct CheckEnumValueStmt {
  Operand value;
  TypeId enum_type;
  BlockId fail;  // raised as TypeCastException when no variant matches
  CheckPolicy policy = CheckPolicy::AlwaysCheck;
};

// Upgrade a weak class handle; a dead target branches to `fail` (WeakExpiredException).
struct WeakUpgradeStmt {
  MirLocalId destination;
  Operand weak;
  BlockId fail;
  bool throwing = true;  // false: explicit upgrade, null is a normal result
  CheckPolicy policy = CheckPolicy::AlwaysCheck;
};

// Raises a language-provided error (used by the safety checks above).
struct RaiseExceptionStmt {
  TypeId tag;
  UnwindEdge unwind;
  // Optional runtime diagnostic: printf-style format plus integer operands (all formatted
  // as signed 64-bit decimal). Empty format prints only the dynamic type at the top level.
  std::string message;
  std::vector<Operand> message_args;
};

// Acquire a class-header borrow guard: retain the owner handle, increment its active-borrow
// word, and store the owned handle in `destination` (a managed guard local released at scope
// end). IBorrowManaged containers use protocol guard values instead; fixed-storage arrays
// have no borrow word (dynamic arrays here only keep the handle alive).
struct BorrowAcquireStmt {
  MirLocalId destination;
  Operand value;
};

// `lock{}` enter: lazily acquire the object's gate and store it in `destination`.
struct LockEnterStmt {
  MirLocalId destination;
  Operand value;
  BlockId oom_fail;
};

// `lock{}` exit: release the gate stored in `value` (null is a no-op).
struct LockExitStmt {
  Operand value;
};

// Spawn a Mulan task from a capturing delegate value. `delegate` is a `() -> void`
// delegate whose code word is called by the task runtime with its environment pointer;
// `destination` receives the opaque task handle (`byte*`) or null when task creation
// fails (the caller checks the handle).
struct TaskSpawnStmt {
  Operand delegate;
  MirLocalId destination;
  Operand stack_bytes;  // isize: requested task stack size (0 = runtime default)
};

// Spawn an OS thread from a delegate value; the destination receives the opaque thread
// handle (`void*`) or null when the OS thread could not be created.
struct ThreadSpawnStmt {
  Operand delegate;
  MirLocalId destination;
  bool blocking = false;  // blocking offload pool job instead of a new OS thread
};

// Join a task handle. The runtime transfers any boundary exception record into the two
// pointer destinations (null when none). The caller's MIR branches on payload != null.
// A non-OK runtime status is an internal invariant failure; codegen aborts on it.
struct TaskJoinStmt {
  Operand handle;
  MirLocalId exception_type;
  MirLocalId exception_payload;
};

// `payload != null` as a bool.
struct TaskExceptionPresentStmt {
  MirLocalId destination;
  Operand payload;
};

// Catch-handler body of a task-entry function: retain the caught exception payload for the
// task's boundary exception slot and store `{descriptor, payload}` on the current task.
struct TaskBoundaryCaptureStmt {
  Operand binding;  // dynamic interface catch binding
};

// Throw a transferred boundary exception record; the payload reference is already owned by
// the caller and is handed to the exception runtime.
struct TaskPendingRethrowStmt {
  Operand type_descriptor;  // pointer slot encoding the concrete tag in pending mode
  Operand payload;
};
struct TaskListCreateStmt {
  MirLocalId destination;
  BlockId oom_fail;
};
struct TaskListSpawnStmt {
  Operand list;
  Operand delegate;
  BlockId oom_fail;             // used only when `destination` is invalid
  MirLocalId destination;       // optional bool success result (invalid => raise OOM)
};
// Join every task in a task list. Non-OK runtime status is an internal invariant failure;
// codegen aborts on it.
struct TaskListJoinStmt {
  Operand list;
  MirLocalId exception_type;
  MirLocalId exception_payload;
};

struct ThrowTransferredStmt {
  Operand type_descriptor;
  Operand payload;
  UnwindEdge unwind;
};

// Release a class-header borrow guard: decrement the active-borrow word, then drop the owned
// handle (dynamic arrays only drop the keepalive handle).
struct BorrowReleaseStmt {
  Operand value;
};

// Class-header structural mutation entry check: active borrows reject the mutation
// (BorrowConflictException). IBorrowManaged containers check in library entry methods;
// fixed-storage arrays have no borrow word and are no-ops.
struct BorrowCheckStmt {
  Operand value;  // owner handle; null is skipped
  BlockId fail;
  CheckPolicy policy = CheckPolicy::AlwaysCheck;
};

// Scoped payload ref use: the variant's active tag must still equal `alternative`
// (S03.5.R05/R06); a mismatch raises BorrowConflictException.
struct TagCheckStmt {
  Operand value;  // the variant value
  std::uint32_t alternative = 0;
  BlockId fail;
  CheckPolicy policy = CheckPolicy::AlwaysCheck;
};

// Allocates a class object: refcount header is initialized to one; the handle is stored in
// `destination`. A failed allocation raises OutOfMemoryException through `oom_fail`.
struct AllocateStmt {
  MirLocalId destination;
  std::uint32_t bytes = 0;
  BlockId oom_fail;
};
// Frees a class object without running its destructor: a constructor that threw leaves an
// unconstructed object whose memory the allocating `new` still owns (S07.3.R02).
struct FreeObjectStmt {
  Operand value;  // class handle
};

// Builds a dynamic interface value: data handle plus an itable of method pointers.
struct MakeDynamicStmt {
  MirLocalId destination;
  Operand value;
  TypeId interface_type;
  TypeId concrete;  // class type of `value`
  std::vector<FuncId> methods;
};

// dynamic J -> dynamic I: rebuild the itable for the target interface.
struct DynamicUpcastStmt {
  MirLocalId receiver;
  MirLocalId destination;
  TypeId target_interface;
};

// Runtime type tests/downcasts on dynamic interface values.
struct DynamicIsStmt {
  MirLocalId receiver;     // dynamic interface value
  TypeId concrete;         // class to test
  MirLocalId destination;  // bool
};
struct DynamicCastStmt {
  MirLocalId receiver;     // dynamic interface value
  TypeId concrete;         // class to cast to
  MirLocalId destination;  // class handle
  BlockId fail;            // raises TypeCastException when the tag does not match
  CheckPolicy policy = CheckPolicy::AlwaysCheck;
};

// Virtual call through a dynamic interface value.
struct DynamicCallStmt {
  MirLocalId receiver;  // local holding the dynamic value
  TypeId interface_type;
  std::uint32_t slot = 0;
  std::vector<Operand> args;  // excludes the data pointer
  bool has_destination = false;
  MirLocalId destination;
  UnwindEdge unwind;
};

// Queries on a `type_info` id, or extracts the concrete class id of an interface value.
enum class TypeInfoQueryKind : std::uint8_t {
  Size,
  Align,
  Id,
  NamePtr,
  NameLen,
  Dynamic,
};
struct TypeInfoQueryStmt {
  MirLocalId receiver;
  MirLocalId destination;
  TypeInfoQueryKind query = TypeInfoQueryKind::Size;
};

// Exceptions propagate through a pending flag: throws set it and return; every call site
// branches to the innermost try handler or the function's unwind return.
struct ExceptionPendingStmt {
  MirLocalId destination;  // bool
};
struct SetExceptionPendingStmt {
  bool pending = false;
};
// Restores the saved pending byte. Destructors save the flag on entry and clear it while
// they run (their calls must not observe the in-flight exception) and put it back on return.
struct RestoreExceptionPendingStmt {
  MirLocalId source;  // bool
};
// Saves/restores the in-flight exception value, tag and diagnostic message: a destructor
// that throws and catches its own exception must not lose the exception it is unwinding
// (S07.2.R04.5).
struct ExceptionStateStmt {
  MirLocalId value;        // byte pointer (class handle)
  MirLocalId tag;          // ulong
  MirLocalId message;      // byte pointer (diagnostic text, may be null)
  MirLocalId message_len;  // ulong
};
struct RestoreExceptionStateStmt {
  MirLocalId value;
  MirLocalId tag;
  MirLocalId message;
  MirLocalId message_len;
};
struct ThrowStmt {
  Operand value;  // invalid for `throw;`
  TypeId tag;
  bool rethrow = false;
  // `throw;` from a concrete class catch: the raw handle and tag captured with the binding.
  MirLocalId raw_value;
  bool tag_from_local = false;
  MirLocalId tag_local;
  // The thrown class handle is an expression temporary whose reference is transferred to
  // the runtime instead of retained: the local is marked `is_transferred` so no cleanup
  // path releases it (and the throw site keeps no landing pad for a trivial cleanup).
  bool value_transferred = false;
  UnwindEdge unwind;
};
// First statement of a landing-pad block: the unwinder has installed this frame at the block
// and the in-flight exception object is stored in `destination` (a raw byte pointer).
struct LandingPadStmt {
  MirLocalId destination;
  // true: the pad dispatches to the enclosing catch clauses; false: the pad only runs
  // cleanups and then resumes unwinding. Mirrors the LSDA action (non-zero vs cleanup).
  bool dispatch = false;
};
// No handler in this function matched: continue unwinding in the caller.
struct ResumeStmt {
  MirLocalId exception;
};
// The exception must not propagate (a destructor running during cleanup, or an ABI
// boundary): call the runtime terminate path.
struct TerminateStmt {};
// The handler finished: release the catch binding and the exception object.
struct EndCatchStmt {
  MirLocalId exception;
};
// Terminates with an uncaught-exception report when the pending flag is set.
struct UncaughtCheckStmt {};
struct CatchMatchStmt {
  MirLocalId destination;  // bool
  TypeId type;
  // Unwind mode: test this exception object (`LandingPadStmt` destination) instead of the
  // pending tag globals.
  MirLocalId exception;
  bool from_unwind = false;
};
struct CatchBindStmt {
  MirLocalId destination;  // class handle, or a dynamic interface value
  TypeId type;
  bool dynamic_binding = false;
  // Raw exception handle and concrete tag captured for `throw;` (optional).
  MirLocalId value_destination;
  MirLocalId tag_destination;
  // Unwind mode: bind from this exception object (`LandingPadStmt` destination). The raw
  // capture then holds the exception object itself, for `muc_rt_rethrow`.
  MirLocalId exception;
  bool from_unwind = false;
};

// Class reference counting; operands are handles (null is a no-op).
struct RetainStmt {
  Operand value;
};
struct ReleaseStmt {
  Operand value;
};

// Atomic primitive (16 S16.1.R05 / std.atomic). `address` points to the atomic slot
// (invalid for Fence/SpinHint); `value` carries the store/RMW/CAS desired value (invalid
// for Load/Fence/SpinHint); `expected` is the CAS in/out place (valid only for CAS).
enum class AtomicOp : std::uint8_t {
  Load,
  Store,
  Swap,
  FetchAdd,
  FetchSub,
  FetchAnd,
  FetchOr,
  FetchXor,
  CompareExchange,
  CompareExchangeWeak,
  Fence,
  SpinHint,
};

enum class AtomicOrder : std::uint8_t {
  Relaxed = 0,
  Acquire = 1,
  Release = 2,
  AcqRel = 3,
  SeqCst = 4,
};

struct AtomicStmt {
  AtomicOp op = AtomicOp::Load;
  TypeId value_type;
  AtomicOrder order = AtomicOrder::Relaxed;
  AtomicOrder failure_order = AtomicOrder::Relaxed;
  Operand address;
  Operand value;
  Place expected;
  bool has_expected = false;
  bool has_destination = false;
  MirLocalId destination;
};

using StmtData = std::variant<AssignStmt, ClearStmt, CallStmt, CheckBoundsStmt, CheckNullStmt,
                              StackCheckStmt,
                              CheckArithmeticStmt,
                              CheckFloatToIntStmt,
                              CheckEnumValueStmt,
                              WeakUpgradeStmt, BorrowAcquireStmt, BorrowReleaseStmt,
                              LockEnterStmt, LockExitStmt,
                              TaskSpawnStmt, ThreadSpawnStmt, TaskJoinStmt, TaskExceptionPresentStmt,
                              TaskBoundaryCaptureStmt, TaskPendingRethrowStmt,
                              TaskListCreateStmt,
                              TaskListSpawnStmt, TaskListJoinStmt, ThrowTransferredStmt,
                              BorrowCheckStmt, TagCheckStmt,
                              AllocateStmt, FreeObjectStmt, MakeDynamicStmt,
                              DynamicUpcastStmt, DynamicIsStmt,
                              DynamicCastStmt,
                              DynamicCallStmt, TypeInfoQueryStmt, ExternStoreStmt,
                              DelegateIsNullStmt,
                              DelegateEqualsStmt,
                              DynamicLengthStmt,
                              NewArrayStmt,
                              SetArrayLengthStmt,
                              ArrayElementAddressStmt,
                              MakeCapturingDelegateStmt,
                              MakeDelegateStmt,
                              IndirectCallStmt,
                              RetainStmt,
                              ReleaseStmt, ExceptionPendingStmt, SetExceptionPendingStmt,
                              RestoreExceptionPendingStmt, ExceptionStateStmt,
                              RestoreExceptionStateStmt,
                              ThrowStmt, UncaughtCheckStmt, CatchMatchStmt, CatchBindStmt,
                              LandingPadStmt, ResumeStmt, EndCatchStmt, TerminateStmt,
                              RaiseExceptionStmt, AtomicStmt>;

// Why a statement is unsafe: raw pointer access, a call into an unsafe function, or a raw
// storage intrinsic. `None` means either the statement is safe or the unsafe marking comes
// from the enclosing unsafe function only (a plain arithmetic statement in an unsafe
// function is unsafe by context, not by operation).
enum class UnsafeKind : std::uint8_t {
  None = 0,
  PointerAccess,
  PointerStore,
  MoveThroughPointer,
  UnsafeCall,
  RawStorage,
};

const char* unsafe_kind_name(UnsafeKind kind);

struct Stmt {
  Span span;
  StmtData data;
  // Lowered under an `unsafe { }` block or inside an unsafe function: unchecked pointer and
  // array operations are allowed, and the verifier skips the corresponding runtime-check
  // requirements. Compiler-generated statements default to false.
  bool unsafe = false;
  // The classified unsafe operation (audit metadata; `None` when the safety comes from the
  // enclosing unsafe function alone).
  UnsafeKind unsafe_kind = UnsafeKind::None;
  // The statement is covered by a safety rationale: an enclosing `unsafe { }` block with a
  // `// SAFETY:` comment, or an unsafe function with its `/// # Safety` documentation.
  bool has_safety_note = false;
};

struct GotoTerminator {
  BlockId target;
};

struct BranchTerminator {
  Operand condition;
  BlockId then_block;
  BlockId else_block;
  // Lowered in an unsafe lexical context (see Stmt::unsafe).
  bool unsafe = false;
  UnsafeKind unsafe_kind = UnsafeKind::None;
  bool has_safety_note = false;
};

struct ReturnTerminator {
  bool has_value = false;
  Operand value;
  // Lowered in an unsafe lexical context (see Stmt::unsafe).
  bool unsafe = false;
  UnsafeKind unsafe_kind = UnsafeKind::None;
  bool has_safety_note = false;
};

struct UnreachableTerminator {};

using Terminator = std::variant<GotoTerminator, BranchTerminator, ReturnTerminator,
                                UnreachableTerminator>;

struct BasicBlock {
  BlockId id;
  std::vector<Stmt> stmts;
  std::optional<Terminator> terminator;
  Span span;
};

struct MirGlobalInitializer {
  enum class Kind : std::uint8_t { None, Integer, Float, Bool, Char, Null, Bytes };
  Kind kind = Kind::None;
  std::uint64_t bits = 0;
  // Kind::Bytes: raw object representation, scalar elements stored little-endian.
  std::vector<std::uint8_t> bytes;
};

struct MirDefinedGlobal {
  InternedString name;
  TypeId type;
  MirGlobalInitializer initializer;
  bool is_const = false;
};

struct MirFunction {
  FuncId id;  // index in MirUnit::functions; calls use the same index
  InternedString name;
  // Distinct linkage name for overloads; invalid when `name` is already unique.
  InternedString codegen_name;
  TypeId return_type;
  bool returns_ref = false;
  bool is_noexcept = false;
  bool is_variadic = false;
  bool is_extern = false;
  bool is_export = false;
  // The source function (or method) is declared `unsafe`: every statement in it is an
  // explicitly unchecked context.
  bool is_unsafe = false;
  // The function's address is used as a C ABI function pointer (unsafe function type).
  bool is_c_abi = false;
  std::vector<MirLocalId> params;
  std::vector<MirLocal> locals;
  // Index 0 is the function body (the enclosing scope of top-level locals); blocks that
  // introduce a lexical scope append nested entries.
  std::vector<MirScope> scopes;
  std::vector<BasicBlock> blocks;
  BlockId entry;
  Span span;
};

struct MirUnit {
  struct Conformance {
    TypeId concrete;
    TypeId interface_type;
    std::vector<FuncId> methods;
  };
  std::vector<MirFunction> functions;
  std::vector<Conformance> conformances;
  std::unordered_map<std::uint32_t, FuncId> destructors;
  std::vector<MirDefinedGlobal> defined_globals;
  // Type ids referenced by `typeof`/`type_info` queries; codegen emits descriptors and a
  // lookup table only for these plus any dynamically reachable interface implementers.
  std::unordered_set<std::uint32_t> type_info_ids;
  bool uses_type_info_query = false;
  bool uses_dynamic_type_info = false;
  struct UnitInit {
    std::uint32_t unit = 0;
    FuncId init;
    FuncId cleanup;
  };
  std::vector<UnitInit> unit_init_order;
  FuncId entry_main;
  // The unit was lowered with table-driven unwinding: calls/throws carry `UnwindEdge`s and
  // landing-pad blocks replace the pending-flag statements. Codegen must match the mode.
  bool unwind_exceptions = false;
};

}  // namespace muc::mir
