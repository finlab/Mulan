// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      typed HIR nodes, stable IDs, and the HIR unit
// not:       building (hir/hir_builder.hpp), printing, verification, or lowering
// pass:      hir onwards
// concept:   HIR

#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "base/arena.hpp"
#include "base/id.hpp"
#include "source/span.hpp"
#include "syntax/operator.hpp"
#include "types/type_table.hpp"

namespace muc::hir {

// A member-init delegation statement constructs every field of the object, so the
// delegating constructor's unwind cleanup treats all fields as constructed once it returns.
inline constexpr std::uint32_t kAllFieldsConstructed = 0xFFFFFFFFu;
// A variant constructor marks the payload slot it just copied; the high bit separates the
// encoded (alternative, slot) key from a struct field index in `constructed_field_marks`.
inline constexpr std::uint32_t kPayloadMark = 0x80000000u;
[[nodiscard]] constexpr std::uint32_t payload_mark(std::uint32_t alternative,
                                                   std::uint32_t slot) {
  return kPayloadMark | (alternative << 16) | (slot & 0xFFFFu);
}
// A static-array constructor marks the element it just copied.
inline constexpr std::uint32_t kArrayElementMark = 0x40000000u;
[[nodiscard]] constexpr std::uint32_t array_element_mark(std::uint32_t index) {
  return kArrayElementMark | index;
}

struct HirError {};

struct HirIntLiteral {
  std::uint64_t value = 0;
  // True for source literals written without a `u`/`l`/`ul` suffix; only those take part
  // in contextual sibling-type adaptation (S01.4.R02.3).
  bool unsuffixed = false;
};

struct HirFloatLiteral {
  double value = 0.0;
};

struct HirCharLiteral {
  std::uint8_t value = 0;
};

struct HirBoolLiteral {
  bool value = false;
};

struct HirNullLiteral {};

// A place is a local plus projections. Only array indexing exists today; deref/fields join
// when pointers and aggregates land.
struct HirProjection {
  enum class Kind : std::uint8_t {
    Index,
    Field,
    Deref,
    PtrIndex,
    VariantTag,
    VariantPayload,
  } kind = Kind::Index;
  HirExprId index;                 // already typed as isize (Index only)
  std::uint32_t field = 0;         // field index (Field) or alternative index
  std::uint32_t payload_index = 0; // payload position (VariantPayload only)
  // Author-asserted pointer dereference from `unsafe promote *p` (03 S03.2.R03.13): the
  // call site is safe; lowering still emits the null check.
  bool trusted = false;
};

struct HirPlace {
  LocalId local;
  std::vector<HirProjection> projections;
};

struct HirPlaceRead {
  HirPlace place;
};

// Non-throwing weak upgrade: null when the target has been destroyed.
struct HirWeakUpgrade {
  HirExprId value;
};

// `weak.upgrade()` as an `Option<T>`: `None` when the target has been destroyed,
// `Some(handle)` otherwise. Kept as one node so the upgraded reference is transferred
// into the variant payload without a copy.
struct HirWeakUpgradeOption {
  HirExprId value;
};

// A consuming read used by `move`: ownership transfers without an extra retain.
struct HirMove {
  HirPlace place;
};

// Address of an already-built place read, used to pass `const ref` hook/operator arguments.
struct HirAddressOfRead {
  HirExprId value;
  HirPlace place;
};

struct HirArrayLiteral {
  std::vector<HirExprId> elements;
};

struct HirStructLiteral {
  std::vector<HirExprId> fields;  // one per declared field; missing fields are zero
  // Optional pointer-to-struct local bound to the destination while fields are built.
  // Default-member initializers read earlier fields through it.
  LocalId self{};
};

// Class value converted to `dynamic I`: data handle plus the interface table.
struct HirMakeDynamic {
  HirExprId value;
  std::vector<FuncId> methods;  // one per interface method, in slot order
};

// Runtime length of a dynamic array handle.
// `a.length()` / `a.length(i)` / `a.length(i,j)` on a built-in dynamic array: `axis` is the
// prefix length and selects the dimension; `prefix` values are bounds-checked first.
struct HirDynamicLength {
  HirExprId value;
};

// `new T[n0][n1]...`: an RC array whose element is the static array `T[n1]...`.
struct HirNewArray {
  TypeId element;      // element type (static array, or T for one dimension)
  HirExprId length;    // runtime outer length
  TypeId leaf;         // deepest non-array element (constructed per leaf)
  std::uint64_t static_count = 1;  // product of the compile-time inner dimensions
  FuncId leaf_ctor;    // zero-argument constructor run for each leaf, if any
};

// Address of a named function used as a function value.
struct HirFunctionValue {
  FuncId function;
};

// `delegate == null`: true when the code word is null.
struct HirDelegateIsNull {
  HirExprId value;
};

// `left == right` for two delegate values (code and env both equal).
struct HirDelegateEquals {
  HirExprId left;
  HirExprId right;
};

// Create a delegate whose environment holds captured values.
struct HirMakeCapturingDelegate {
  FuncId function;
  TypeId env_type;
  std::vector<HirExprId> captures;
  bool has_frame_ref = false;
  int frame_depth = 0;
  // Optional per-capture metadata (empty means legacy copy-only capture). A hook, when
  // valid, constructs the env field from the capture source; `capture_moves` marks a
  // source whose ownership transfers into the env.
  std::vector<bool> capture_moves{};
  std::vector<FuncId> capture_hooks{};
};

// Wrap a function-pointer value as a delegate (null environment, no captures).
struct HirMakeDelegate {
  HirExprId value;
  FuncId source;
};

// Call through a function-pointer value.
struct HirIndirectCall {
  HirExprId callee;
  std::vector<HirExprId> args;
};

// Unsafe read/write of an extern global variable.
struct HirExternRead {
  InternedString name;
};
struct HirExternStore {
  InternedString name;
  TypeId type;
  HirExprId value;
};

// A decoded string literal; `factory` is the prelude `String.__from_static` contract that
// turns the static bytes into the library `String` value.
struct HirStringLiteral {
  InternedString value;
  FuncId factory;
};

// A decoded NUL-terminated C string; evaluates to const char*.
struct HirCStringLiteral {
  InternedString value;
};

// `expr?`: unwrap an Option/Result or return its error/None from the current function.
struct HirQuestion {
  HirExprId value;
  bool is_option = false;
  // The scrutinee was written as `move expr`: its storage is consumed by the extraction.
  bool moves = false;
};

// `dynamic I is C` / `dynamic I as C`: compare the dynamic value's class tag with C.
struct HirDynamicUpcast {
  HirExprId value;
  TypeId target_interface;
};
struct HirDynamicIs {
  HirExprId value;
  TypeId concrete;
};
struct HirDynamicCast {
  HirExprId value;
  TypeId concrete;
};

// Call through a dynamic interface value: load the itable entry `slot` and call it.
struct HirDynamicCall {
  HirExprId receiver;
  TypeId interface_type;
  std::uint32_t slot = 0;
  std::vector<HirExprId> args;  // excludes the implicit data pointer
};

// Compile-time/static type metadata queries on a `type_info` value (an id).
enum class TypeInfoQuery : std::uint8_t { Size, Align, Id, NamePtr, NameLen };
struct HirTypeInfoQuery {
  HirExprId value;
  TypeInfoQuery query = TypeInfoQuery::Size;
};

// Runtime concrete type of an interface value (`I.type_info()`): the value's class tag id.
struct HirDynamicTypeInfo {
  HirExprId value;
};

// `V.Alt(args...)`: one variant alternative with its payload written in declaration order.
struct HirVariantConstruct {
  std::uint32_t alternative = 0;
  std::vector<HirExprId> args;
};

// `U { [member:] value }`: a union initializer; the remaining bytes are zero.
struct HirUnionLiteral {
  std::uint32_t member = 0;  // index into the union's declared fields
  HirExprId value;
};

// `Type(args...)` through a user constructor; the result is the struct value.
struct HirConstruct {
  FuncId ctor;
  std::vector<HirExprId> args;  // excludes `this`
};

// A zero value of the expression's type (used for omitted aggregate elements).
struct HirZero {};

// Data pointer of a dynamic array handle (`handle + 24`), used for `Elements<T>` views.
struct HirArrayData {
  HirExprId value;
};

struct HirAddressOf {
  HirPlace place;
};

struct HirDeref {
  HirExprId pointer;
};

struct HirUnary {
  UnaryOp op = UnaryOp::Positive;
  HirExprId operand;
};

struct HirBinary {
  BinaryOp op = BinaryOp::Add;
  HirExprId lhs;
  HirExprId rhs;
};

struct HirConditional {
  HirExprId condition;
  HirExprId then_expr;
  HirExprId else_expr;
};

struct HirCall {
  FuncId callee;
  std::vector<HirExprId> args;
};

// An implicit widening inserted by sema; its `value` has a narrower type.
struct HirConvert {
  HirExprId value;
};

// An explicit `as` conversion; the result type is the cast target.
// `array_adopt` is the compiler-internal std.mem.array_from_block path: it reinterprets a
// raw block pointer as an owning T[] handle and is never produced by source `as`.
struct HirCast {
  HirExprId value;
  bool array_adopt = false;
};

// Address of a unit/extern global variable.
struct HirGlobalAddress {
  InternedString name;
  TypeId base_type;
};

// Atomic primitive operations (16 S16.1.R05, `std.atomic`). The order values mirror
// `std.atomic.MemoryOrder`; literal validity was checked in HIR building.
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

enum class AtomicOrder : std::uint8_t { Relaxed = 0, Acquire = 1, Release = 2, AcqRel = 3, SeqCst = 4 };

// One atomic operation. `address` is a pointer operand (invalid for Fence/SpinHint); `value`
// is the store value / RMW operand / CAS desired value (invalid for Load/Fence/SpinHint);
// `expected` is the CAS in/out place (valid only for CompareExchange*). `value_type` is the
// atomic operand type T (invalid for Fence/SpinHint).
struct HirAtomic {
  AtomicOp op = AtomicOp::Load;
  TypeId value_type;
  AtomicOrder order = AtomicOrder::Relaxed;
  AtomicOrder failure_order = AtomicOrder::Relaxed;
  bool weak = false;
  HirExprId address;
  HirExprId value;
  HirPlace expected;
  bool has_expected = false;
};

using HirExprData =
    std::variant<HirError, HirIntLiteral, HirFloatLiteral, HirCharLiteral, HirBoolLiteral,
                 HirNullLiteral, HirPlaceRead, HirWeakUpgrade, HirWeakUpgradeOption, HirMove, HirAddressOfRead,
                 HirArrayLiteral, HirStructLiteral,
                 HirUnionLiteral, HirVariantConstruct, HirConstruct, HirStringLiteral,
                 HirCStringLiteral,
                 HirMakeDynamic,
                 HirFunctionValue, HirMakeCapturingDelegate, HirDynamicLength, HirNewArray, HirMakeDelegate, HirDelegateIsNull, HirDelegateEquals, HirGlobalAddress, HirIndirectCall, HirExternRead, HirQuestion,
                 HirDynamicUpcast, HirDynamicIs, HirDynamicCast, HirDynamicCall,
                 HirTypeInfoQuery, HirDynamicTypeInfo, HirZero,
                 HirArrayData,
                 HirAddressOf,
                 HirDeref, HirUnary,
                 HirBinary,
                 HirConditional, HirCall, HirConvert, HirCast, HirAtomic>;

struct HirExpr {
  HirId id;
  TypeId type;
  Span span;
  HirExprData data;
};

struct HirBlock {
  std::vector<HirStmtId> stmts;
};

// A flat sequence of statements that does not introduce a lexical scope.
struct HirStmtGroup {
  std::vector<HirStmtId> stmts;
};

struct HirReturn {
  HirExprId value;  // invalid for `return;`
};

struct HirExprStmt {
  HirExprId expr;
};

struct HirLocalDecl {
  LocalId local;
  HirExprId init;
};

struct HirAssign {
  HirPlace place;
  HirExprId value;  // already typed to the place (conversions are explicit)
};

// Upgrade a weak class reference into `local`, raising WeakExpiredException when the target is dead.
struct HirWeakBind {
  LocalId local;
  HirExprId value;
};

struct HirIf {
  HirExprId condition;
  HirStmtId then_branch;
  HirStmtId else_branch;  // invalid when there is no `else`
};

struct HirWhile {
  HirExprId condition;
  HirStmtId body;
};

struct HirFor {
  HirStmtId init;       // invalid when absent
  HirExprId condition;  // invalid means "true"
  HirStmtId step;       // invalid when absent
  HirStmtId body;
};

struct HirBreak {};

struct HirContinue {};

struct HirUnsafeBlock {
  HirStmtId body;
  // The block carried a `// SAFETY:` rationale (checked by the parser).
  bool has_safety_comment = false;
};

// `lock { ... }` on a shared class instance. `guard` is a synthetic pointer local holding the
// runtime gate; scope cleanup releases it on every exit path.
struct HirLock {
  LocalId guard;
  LocalId object;
  HirStmtId body;
};

// A path that cannot be reached (synthesized for exhaustive matches without `_`).
struct HirUnreachable {};

struct HirThrow {
  HirExprId value;  // invalid for a plain `throw;`
  bool rethrow = false;
  // For a concrete class catch, `throw;` rethrows the captured raw handle and tag.
  LocalId value_binding;  // invalid: fall back to the runtime exception globals
  LocalId tag_binding;
};

struct HirCatch {
  TypeId type;
  LocalId binding;
  HirStmtId body;
  bool dynamic_binding = false;  // interface catch binds a `dynamic I` value
  LocalId value_binding;         // raw exception handle captured for `throw;`
  LocalId tag_binding;           // concrete exception tag captured for `throw;`
};

struct HirTry {
  HirStmtId body;
  std::vector<HirCatch> catches;
};

// Sequential bootstrap for `para` on targets without a task runtime backend yet.
struct HirPara {
  std::vector<HirStmtId> sections;
};

// Spawn a lifted section as a runtime task from the parent delegate local.
struct HirTaskSpawn {
  LocalId delegate;
  LocalId handle;
  LocalId stack_bytes;  // isize local: requested task stack (0 = runtime default)
};

// Spawn an OS thread from a delegate whose code is a boundary-wrapped task entry.
struct HirThreadSpawn {
  LocalId delegate;
  LocalId handle;
  bool blocking = false;  // blocking offload pool job (muc_task_blocking_spawn_handle)
};

// Join a runtime task handle; rethrows a boundary exception record at the join point.
struct HirTaskJoin {
  LocalId handle;
};

// Catch-handler body of a lifted task section: transfer the caught exception payload into
// the task boundary slot.
struct HirTaskBoundaryCapture {
  LocalId binding;  // dynamic interface catch binding
};

// Dynamic `para for` task list operations.
struct HirTaskListCreate {
  LocalId list;
};
struct HirTaskListSpawn {
  LocalId list;
  LocalId delegate;
  // Optional bool destination receiving the spawn status (true on success). Invalid when
  // the caller cannot observe failure; the failure path then raises OutOfMemoryException.
  LocalId result;
};
struct HirTaskListJoin {
  LocalId list;
};

// Acquire a borrow guard over a reference-storage value (class handle or dynamic array):
// the owner is retained and its active-borrow count is incremented for the guard's scope.
struct HirBorrowAcquire {
  LocalId destination;
  HirPlace source;
};

// Scoped payload ref re-check (S03.5.R05/R06): the active tag of `variant` must still be
// `alternative` at each use of the binding; a mismatch raises BorrowConflictException.
struct HirTagCheck {
  HirPlace variant;
  std::uint32_t alternative = 0;
};

// Compiler-generated: destroy the value in `place`, then leave it zeroed. Derived variant
// assignment uses it to release the previous active payload before constructing the new one.
struct HirRelease {
  HirPlace place;
};

// Compiler-generated: store the all-zero representation without releasing the destination.
// Used by `std.mem.construct_at` placement construction into uninitialized storage.
struct HirZeroPlace {
  HirPlace place;
  TypeId type;
};

// Compiler-generated: initialize a runtime unit object in place through `place`
// (S15.7.R01). The destination storage is zero-initialized global storage; the
// initializer is stored/constructed directly without an intermediate copy.
struct HirInitPlace {
  HirPlace place;
  TypeId type;
  HirExprId init;
};

using HirStmtData =
    std::variant<HirBlock, HirReturn, HirExprStmt, HirLocalDecl, HirAssign, HirWeakBind,
                 HirIf, HirWhile,
                 HirFor, HirBreak, HirContinue, HirUnsafeBlock, HirLock, HirUnreachable, HirThrow,
                 HirTry, HirExternStore, HirPara, HirTaskSpawn, HirThreadSpawn,
                 HirTaskJoin, HirTaskBoundaryCapture, HirTaskListCreate, HirTaskListSpawn,
                 HirTaskListJoin, HirStmtGroup, HirBorrowAcquire,
                 HirTagCheck, HirRelease, HirZeroPlace, HirInitPlace>;

struct HirStmt {
  HirId id;
  Span span;
  HirStmtData data;
};

enum class ParamMode : std::uint8_t { Value, Const, Ref, ConstRef, Move };

struct HirLocal {
  InternedString name;
  TypeId type;
  bool is_param = false;
  bool is_const = false;
  Span span;
  bool is_ref = false;  // the local holds a pointer; name access dereferences it
  ParamMode mode = ParamMode::Value;
  // A by-value lambda capture bound as a pointer to its environment field (mutable
  // across calls). Nested lambdas may copy the referent value, but it is not a
  // user-visible ref binding and cannot be re-captured by reference.
  bool capture_env_alias = false;
};

struct GlobalInitializer {
  enum class Kind : std::uint8_t { None, Integer, Float, Bool, Char, Null, Bytes };
  Kind kind = Kind::None;
  std::uint64_t bits = 0;
  // Kind::Bytes: raw object representation, scalar elements stored little-endian.
  std::vector<std::uint8_t> bytes;
};

struct DefinedGlobal {
  InternedString name;
  TypeId type;
  GlobalInitializer initializer;
  bool is_const = false;
};

struct HirFunction {
  HirId id;
  InternedString name;
  // Unique internal symbol for overloads; invalid means `name` is already unique.
  InternedString codegen_name;
  TypeId return_type;
  bool returns_ref = false;
  bool returns_const_ref = false;
  bool is_extern = false;
  bool is_export = false;
  bool is_unsafe = false;
  // The function's address escapes as an unsafe function pointer, so its definition must
  // use the C ABI signature (aggregate byval/sret) to match indirect C calls.
  bool is_c_abi = false;
  bool is_noexcept = false;
  bool is_variadic = false;
  bool is_const_method = false;
  bool is_move_method = false;  // consuming receiver; `this` points at an owned value
  bool is_static_method = false;
  bool is_class_method = false;
  bool is_extension = false;
  bool is_destructor = false;
  bool is_constructor = false;
  bool is_implicit = false;            // `implicit T(S)` conversion constructor
  bool is_synthesized_default = false; // compiler-synthesized zero-arg constructor
  TypeId constructor_owner;
  TypeId method_owner;
  bool is_operator = false;
  InternedString operator_symbol;  // e.g. "+", "+=", "[]"
  std::vector<LocalId> params;  // indices into `locals`, params first
  std::vector<HirLocal> locals;
  HirStmtId body;  // invalid for a declaration
};

class HirUnit {
 public:
  HirUnit() = default;
  HirUnit(HirUnit&&) = default;
  HirUnit& operator=(HirUnit&&) = default;
  HirUnit(const HirUnit&) = delete;
  HirUnit& operator=(const HirUnit&) = delete;

  HirExprId add_expr(TypeId type, Span span, HirExprData data);
  HirStmtId add_stmt(Span span, HirStmtData data);
  FuncId add_function(HirFunction function);

  [[nodiscard]] HirExpr& expr(HirExprId id) { return exprs_[id.value()]; }
  [[nodiscard]] const HirExpr& expr(HirExprId id) const { return exprs_[id.value()]; }
  [[nodiscard]] HirStmt& stmt(HirStmtId id) { return stmts_[id.value()]; }
  [[nodiscard]] const HirStmt& stmt(HirStmtId id) const { return stmts_[id.value()]; }
  [[nodiscard]] HirFunction& function(FuncId id) { return functions[id.value()]; }
  [[nodiscard]] const HirFunction& function(FuncId id) const { return functions[id.value()]; }

  [[nodiscard]] std::size_t function_count() const { return functions.size(); }
  [[nodiscard]] std::size_t expr_count() const { return exprs_.size(); }
  [[nodiscard]] std::size_t stmt_count() const { return stmts_.size(); }

  struct Conformance {
    TypeId concrete;
    TypeId interface_type;
    std::vector<FuncId> methods;  // interface slots, in declaration order
  };

  std::vector<HirFunction> functions;
  std::vector<Conformance> conformances;
  // Concrete types implementing std.borrow.IBorrowManaged/IBorrowGuarded: their methods
  // manage reference guards themselves, so MIR omits automatic class-header checks.
  std::unordered_set<std::uint32_t> borrow_managed_types;
  std::unordered_map<std::uint32_t, FuncId> destructors;
  // Member-init statements that construct fields in place: statement id -> field index
  // (kAllFieldsConstructed for a delegation). Only marked fields are destroyed on unwind.
  std::unordered_map<std::uint32_t, std::uint32_t> constructed_field_marks;
  std::unordered_map<std::uint32_t, FuncId> copy_constructors;
  std::unordered_map<std::uint32_t, FuncId> move_constructors;
  std::unordered_map<std::uint32_t, FuncId> copy_assignments;
  std::unordered_map<std::uint32_t, FuncId> move_assignments;
  // member operators keyed by (owner, symbol); a symbol may have several overloads.
  std::unordered_map<std::uint64_t, std::vector<FuncId>> operators;
  std::vector<DefinedGlobal> defined_globals;

  // One entry per reachable unit that owns runtime-initialized unit objects, in
  // deterministic `use`-graph DFS postorder (S15.7.R01.3). `init` initializes the unit's
  // objects in declaration order; `cleanup` destroys them in reverse declaration order.
  struct UnitInit {
    std::uint32_t unit = 0;
    FuncId init;
    FuncId cleanup;
  };
  std::vector<UnitInit> unit_init_order;
  // User `main` of the entry unit; invalid when the entry unit declares none.
  FuncId entry_main;

 private:
  [[nodiscard]] HirId next_id() { return HirId{next_hir_id_++}; }

  Arena<HirExpr> exprs_;
  Arena<HirStmt> stmts_;
  std::uint32_t next_hir_id_ = 0;
};

}  // namespace muc::hir
