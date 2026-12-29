# Safety

Status: draft (0.1 safety-contract master chapter; details are defined in each chapter)  
Depends: 00 Scope, 01 Lexical, 02 Types, 03 Aggregate, 04 Expressions, 05 Control flow, 06 Functions, 07 Struct & value, 08 Class, 09 Interfaces, 10 Generics, 11 Const, 12 Extension, 13 Memory, 14 Errors, 15 Modules, 16 Concurrency, 17 FFI/ABI, 18 Comptime, 19 Conformance  
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: SS.1.R01 ...

> This chapter is the **safety-contract master chapter** of Mulan 0.1: it defines the safe/unsafe boundary, failure classification, the safety mechanisms the compiler/runtime must guarantee, and how the safety rules of the individual chapters compose.
> Concrete semantics remain governed by the corresponding chapters; this chapter only specifies "what the safety mechanisms must satisfy" and provides a unified index.

---

## 1. Scope

This chapter specifies:

- the safety guarantees of safe code and the unsafe boundary;
- the layering of compile-time errors / runtime `Exception` / `unsafe` UB;
- unified requirements for memory safety, initialization, borrowing/aliasing, containers, concurrency, and error paths;
- array/null/divide-by-zero and similar safety checks are always enabled and cannot be turned off by language code; signed overflow/illegal shifts follow the build mode (debug checks, release wrap/mask), and neither mode is UB;
- `unsafe` contracts, FFI boundaries, and audit requirements;
- the relationship between the safety mechanisms and the conformance/UB list.

This chapter does not specify:

- the concrete syntax of individual types/expressions (01–18);
- the concrete diagnostic text of individual safety rules (19);
- the safety policy of standard-library APIs (StdLibSPEC).

---

## 2. Safety contract

### SS.1.R01 Safe code MUST NOT produce UB

1. **Safe code MUST NOT produce undefined behavior**; this is the core safety promise of Mulan 0.1.
2. Every operation that may produce UB MUST satisfy one of the following:
   - rejected at compile time;
   - at runtime, throw a catchable `Exception` / the defined behavior of terminate;
   - explicitly inside an `unsafe` capability.
3. Safe code's UB MUST NOT be legitimized by "documented convention" or "the author MUST guarantee"; such paths MUST be classified as `unsafe`.
4. The authoritative UB list is in `appendix/ub.md`; each UB entry MUST be labeled "unsafe-only" or with the corresponding runtime `Exception`.

### SS.1.R02 Failure classification

1. **Compile-time error**: errors that can be statically proven — type/visibility/borrow/initialization/layout/ABI — MUST fail compilation.
2. **Runtime exception**: failures in safe code that cannot be statically proven but can be intercepted by runtime metadata MUST throw the specific built-in `Exception` subclass (catchable); MUST NOT abort, MUST NOT UB.
3. **terminate**: used only for paths that cannot safely continue (`noexcept` violation, exception crossing C ABI, destructor throwing an exception, uncaught boundary, etc.).
4. **abort**: used only for UB, corrupted runtime metadata, stack overflow, hardware fault, OOM when emergency memory is unavailable, external forced termination, explicit unsafe abort.
5. **unsafe UB**: only a contract violation inside explicit `unsafe` may be UB; the caller is responsible for the preconditions.

### SS.1.R03 Safety checks and build modes

1. Array indexing, `length()`, null checks, dynamic type checks, and initialization checks are **always enabled** in safe semantics.
2. **Signed overflow/illegal shifts are not UB**: debug builds insert checks by default and throw `ArithmeticException`; release builds wrap/mask by bit width by default (performance first). **Integer division by zero and `MIN / -1` throw `ArithmeticException` in all builds**.
3. Default builds do not provide semantics for disabling safe checks; the build mode only determines the default for overflow checks; MUST NOT treat "release build" as a UB license, and MUST NOT rely on debug checks as program semantics.
   The compiler MAY provide an **explicit UB opt-out** at the build-configuration layer (e.g. `--bounds=off` / `--null=off` / `--overflow=off`); these are build options,
   not language directives, and language code cannot observe/control them. Once used, the corresponding checks are no longer guaranteed, and safe code may also produce UB; this is the user's explicit choice,
   not part of the default safe contract (00 S00.2.R05.2, 18 S18.5.R10.10).
4. A safety-check failure MUST be a specific `Exception` subclass or a compile error; it MUST NOT silently produce an incorrect value.

### SS.1.R04 unsafe is an explicit capability

1. `unsafe` is an explicit capability, but not "the pointer type itself": forming, storing, comparing, passing, taking the address of, and converting `T*`/`void*` values is safe; only hazard sites — dereferencing, pointer arithmetic, reading/writing through pointers, raw allocation, FFI/`unsafe fn` calls, `unsafe` unit variables, unchecked views, uninitialized storage — MUST be inside `unsafe`.
2. `unsafe` does not legitimize UB; it only shifts the "proof responsibility" to the caller/author.
3. safe wrappers MUST validate unsafe preconditions; MUST NOT expose unvalidated pointers/lengths/alignment/lifetimes as safe APIs.
4. `unsafe` blocks (statement form and value form) MUST be as small as possible; lifetimes across FFI/DSO/C callbacks are defined by the FFI contract.

### SS.1.R05 Do not abort lightly

1. Failures that are representable in safe code and can be safely unwound/cleaned up MUST use `Result`/`Exception`; MUST NOT abort.
2. `terminate` is used only for situations that cannot safely continue: `noexcept` violation, destructor throwing, an exception crossing a C ABI without translation, an unhandled task/fiber boundary, corrupted runtime-internal invariants.
3. `abort` is used only for situations where the program can no longer fend for itself: UB/unsafe violation, double free/use-after-free, stack overflow, hardware fault, corrupted runtime metadata, OOM with emergency memory unavailable, external C abort/signal, explicit unsafe abort.
4. Top level, tasks, and C ABI boundaries MUST first attempt catch/translate/orderly exit; MUST NOT convert recoverable failures directly into abort.
5. abort/terminate do not unwind the stack and do not guarantee destructors/cleanup; an orderly top-level exit path MUST explicitly perform the prescribed cleanup.

### SS.1.R06 Safe semantics MUST be total

1. Every operation in safe code MUST have a **defined result**: a return value, `Result`, a catchable `Exception`, a deterministic wrap/mask value, or compile-time rejection.
2. Paths "unrecognized by the compiler" MUST NOT be left as UB; UB exists only in unsafe/FFI.
3. A safe operation that cannot give a defined result MUST:
   - be changed to `Exception`/`Result`;
   - or be rewritten with a deterministic rule;
   - or be downgraded to `unsafe`;
   - or be explicitly classified as fatal (terminate/abort).
4. The language MUST NOT rely on "unspecified value/undefined behavior" as safe semantics; implementation-defined behavior MUST state the allowed range.
5. Safety rules MUST be testable: each totalization rule has a corresponding positive example/negative example/diagnostic/UB list entry.

### SS.1.R07 Minimizing unsafe and SAFETY comments

1. `unsafe` blocks (statement form `unsafe { ... }` and the value form at whitelist positions, 05 S05.6.R02) enclose only hazard sites (dereference/pointer arithmetic/read-write through pointers/`extern`/`unsafe fn` call/`unsafe` unit variable/raw storage/unchecked view); safe operations stay outside the block.
2. Every `unsafe` block MUST be **immediately preceded** by a non-empty `// SAFETY: <reason>` comment explaining why the preconditions — alignment/length/liveness/ownership/provenance/synchronization — are met; a missing or empty comment is a compile error. The value form follows the same rule (not exempt because the block produces a value).
3. `unsafe` function declarations MUST have `/// # Safety` documentation listing the preconditions the caller MUST satisfy; call sites MUST be within an `unsafe` block and carry a SAFETY comment.
4. An `unsafe` function body is not an exemption: every hazard site in the body still requires an explicit `unsafe` block and SAFETY comment.
5. safe wrappers MAY contain `unsafe` implementations, but the wrapper MUST validate the preconditions; callers do not need to write unsafe; the wrapper's SAFETY comment is part of the proof responsibility.
6. Comments are not a formal proof, but **an unsafe without a comment is treated as unaudited**; the toolchain MAY lint vague/boilerplate reasons.

### SS.1.R08 safe / debug four quadrants

1. `safe` is language semantics, not a build mode; `debug`/`release` may affect **signed overflow/illegal-shift checks** (Decision 79: debug throws `ArithmeticException`, release wraps/masks), but both modes MUST be UB-free; release MUST NOT be treated as a UB license.
2. Four quadrants:
   - **safe + debug**: compile-time/runtime safety checks fully on; debug assertions/diagnostics available; failures MUST be `Exception`/compile errors, MUST NOT substitute abort.
   - **safe + release**: array/null/divide-by-zero checks still fully on; signed overflow/illegal-shift checks off (semantics are wrap/mask); debug-only assertions off; the optimizer MAY eliminate checks when provable, but MUST NOT change safe semantics.
   - **unsafe + debug**: safety checks for the safe portion still fully on; inside `unsafe`, extra debug checks/sanitizer/guard page/`debug_assert` may be added, but these are diagnostics only, not a contract; UB may still occur.
   - **unsafe + release**: safety checks for the safe portion still fully on; language safety checks are not inserted inside `unsafe`; UB may occur; performance first.
3. debug-only assertions/checks **MUST NOT be the sole guarantee of memory safety**; if removing them would produce UB, that path MUST be classified as `unsafe` and carry a SAFETY contract.
4. Extra checks in unsafe + debug cannot define UB as safe; failures may be reported/terminated, but release still handles according to the unsafe contract.
5. `// SAFETY:`/`/// # Safety` MUST exist in all builds; release does not exempt auditing.
6. release does not relax safe checks such as array/null/divide-by-zero, it only changes signed overflow/illegal shift to wrap/mask; only explicit
   `--bounds=off` / `--null=off` / `--overflow=off` disable the corresponding checks, and explicitly accept the UB risk (SS.1.R03.3).

---

## 3. Memory safety

### SS.2.R01 Initialization

1. locals MUST be initialized at declaration; there is no safe uninitialized local.
2. Field/array/object storage MUST be initialized per the construction rules of 03/07/04; reading unconstructed/destroyed storage is unsafe UB.
3. At unit level, simple `const` (compile-time manifest), complex `const` and `unsafe` unit variables with explicit initializers (runtime-initialized unit objects, which the compiler initializes single-threaded before `main` and cleans up in reverse order on exit), and bare-declaration `unsafe` unit variables (trivial/POD zero-initialization, no automatic cleanup) are allowed; no other mutable unit state with implicit runtime initialization exists, and access to `unsafe` unit variables is still inside `unsafe` (15 S15.7).
4. `std.mem` raw storage/`construct_at`/`destroy_at` are unsafe; safe wrappers take care of construction/destruction state.

### SS.2.R02 Ownership and RC

1. `struct` is value semantics; `class` is RC reference semantics; `Box`/`Rc`/`Arc`/`Weak` are library ownership types.
2. A strong handle guarantees object liveness; `ref`/`weak` do not own the object.
3. The object is destroyed after the last strong release; use-after-free/double-free/double-destroy occur only when unsafe bypasses RC.
4. An RC cycle is a leak, not UB; it needs a weak/ID to break it.

### SS.2.R03 Borrowing, root, and aliasing

1. `ref`/`const ref` are not storable types (cannot be fields/array elements/generic arguments); local `ref`/`const ref` bindings are limited to the restricted forms of S06.7.R03 (addressable named place, valid within the lexical block, non-escaping); `ref` parameters/returns/`for` bindings are valid only within the prescribed scope.
2. The lifetime of a `ref` MUST be covered by its root:
   - when a method returns `ref`, the root is fixed to `this`; `ref`/`const ref` parameters are only non-escaping borrows and may pass large objects without copying;
   - when a free function returns `ref`, the root is fixed to its unique `ref`/`const ref` parameter;
   - multiple roots/no root/returning a parameter field MUST all be rejected;
   - a returned `ref` may only point to storage owned by the root.
3. A `move` parameter cannot be a root; a method/function returning ref MUST NOT have a `move` parameter.
4. class handle/member borrowing are mutually exclusive: during a borrow the handle MUST NOT move/drop/reassign/be set to null; conflicting borrows of the same place tree MUST be rejected.
5. When dynamic aliasing cannot be statically proven, a layout-mutable container's reference guard (active reference count) intercepts at structural-modification entry points; version is debug/diagnostic only; a conflict throws `BorrowConflictException`. Fixed-storage arrays/value places have no runtime guard; element value read/write is shallow aliasing and is not checked.
6. Unchecked raw pointers/custom cursors/dynamic interface ref returns are unsafe.

### SS.2.R04 Containers and iteration

1. `for ref`/`const ref`/`ref` returns become invalid after container structural modification (insert/remove, reallocation, clearing).
2. Layout-mutable built-in/standard containers (`Vector` etc.) MUST detect structural modification via reference guard counting (version is debug/diagnostic only); a conflict throws `BorrowConflictException`, MUST NOT UB. Fixed-storage sequences (`T[N]`, `T[]`, `Elements<T>`) need no guard; a loop snapshot/handle keep-alive suffices.
3. A custom container that cannot provide the guard protocol (`std.borrow.IBorrowGuarded<G>`) MUST use `unsafe` for `for ref`/`const ref`; the implementation maintains the guard and blocks structural modification according to the protocol.
4. A `variant` payload ref MUST check the active tag; continuing to use it after the tag changes is UB-19 (unsafe/unchecked paths only).
5. A `union`'s active member/validity follows 03; safe reads are restricted, unsafe reads may produce invalid values.

### SS.2.R05 null, bounds, and arithmetic

1. Dereferencing a null class/interface/function/delegate → `NullReferenceException`; calling a null C pointer is unsafe/UB.
2. Array index out of bounds → `IndexException`; MUST NOT silently wrap.
3. Integer division by zero, `MIN / -1` in all builds → `ArithmeticException`; signed overflow/illegal shift when debug-checked → `ArithmeticException`, release wraps/masks; unsigned wraps modulo.
4. `as`/dynamic type check failure → `TypeCastException`; MUST NOT silently truncate/reinterpret.
5. The above failures are catchable by `catch (Exception)` in safe code; MUST NOT abort.

---

## 4. Concurrency safety

### SS.3.R01 Safe concurrency MUST NOT have data races

1. Safe parallel code MUST NOT produce data races or other UB caused by sharing.
2. This guarantee MUST be checked by the compiler, not merely rely on documentation/runtime detection/user convention.
3. Concurrency patterns that cannot be proven safe MUST be classified as `unsafe` or kept out of the safe subset.
4. 0.1's sharing/sending capability model, channel/FiberGroup/thread boundaries, and `shared class`'s `shareable`/`const_shareable`/gate MUST meet this goal; the current thread-safety model is draft, pending freeze in 16.

### SS.3.R02 Shared state MUST be explicit

1. safe code uses values/immutable data by default; cross-task sharing MUST go through explicit library synchronization types (`Mutex`/`Atomic`/channel/actor) or checked capabilities (`shareable`/`const_shareable` shared class gate).
2. Mutable non-shared values MUST NOT be implicitly captured into tasks; raw pointers/raw storage MUST NOT be passed across tasks as safe.
3. Lock ordering/cancellation/backpressure/timeout of shared mutable state are library contracts; deadlock is a safety error, not UB.
4. Synchronization with external C threads/FFI is the FFI boundary's responsibility; data races are UB-07/UB-09.

---

## 5. Errors and contracts

### SS.4.R01 Recoverable failures use `Result`, unrecoverable ones use `Exception`

1. Expected failures use `Result`/`Option` + `?`; the caller MUST handle them.
2. Runtime safety-check failures throw the specific built-in `Exception` subclass; `catch (Exception)` covers all exceptions (14).
3. Exceptions MUST NOT cross the C ABI; the boundary MUST catch/translate/terminate.
4. `noexcept` violation, destructor throwing, and an exception escaping a task boundary terminate per 14/16.
5. catch is not required to be exhaustive; but boundaries MUST handle Exception separately and translate it, and MUST NOT swallow unhandled errors.

### SS.4.R02 Assertions and contracts

1. `#assert` is a compile-time assertion; failure is a compile error.
2. `#warning`/`#hint` only affect diagnostics and do not change runtime safety.
3. The runtime `std.debug.assert` is an always-on builtin with automatic call-site file/line, failing by throwing `AssertionException` (`Exception`); `debug_assert` is a narrow builtin of std.debug: checked in debug, and in release the call/arguments are not evaluated at all; it may only serve as a diagnostic, MUST NOT be the sole guarantee of memory safety; "assert failure = UB" MUST NOT be used.
4. Documented/API preconditions MUST be checked by safe wrappers or classified as `unsafe`; "the author guarantees" MUST NOT be written as a safe contract.

---

## 6. FFI and unsafe

### SS.5.R01 FFI is an unsafe boundary

1. `extern`/`export` C ABI accepts only C-compatible types; class/interface/RC/Result/Exception MUST NOT cross C directly.
2. C pointers/lengths/ownership/alignment/thread model are validated by the wrapper; MUST NOT assume the same allocator/same heap.
3. The lifetime of Mulan pointers/refs held by C callbacks is the author's responsibility; safe code MUST NOT rely on lifetimes undeclared on the C side.
4. External C++ EH/SEH/longjmp crossing Mulan frames is UB-18; the C ABI boundary MUST catch/terminate/translate.
5. FFI boundaries MUST have conformance tests/documentation; unsafe wrappers MUST be audited.

---

## 7. Verification and conformance

### SS.6.R01 Safety mechanisms MUST be verifiable

1. Every safety rule MUST have a rule-map row, a diagnostic ID, and at least one conformance test (positive/negative).
2. Every UB in `appendix/ub.md` MUST correspond to an unsafe rule or a runtime `Exception`; there MUST NOT be "safe optional UB".
3. Safety-mechanism changes MUST synchronize 00 decisions, 15/19, rule-map, and compiler tests.
4. Migration: paths that disabled checks/implicit global initialization/unchecked destruction in old code MUST be migrated explicitly and MUST NOT silently downgrade.

---

## 8. Rationale (informative)

- **Safety is the default, not an optional check**: default non-null/initialization/bounds/borrow checks; dangerous capabilities are explicit unsafe.
- **The safe/unsafe boundary MUST be auditable**: all UB is concentrated in `ub.md`; safe wrappers handle validation.
- **Runtime checks are a safety net, not a proof**: what can be statically rejected MUST be statically rejected; what cannot be proven uses `Exception`, MUST NOT UB.
- **Concurrency safety takes priority over convenience**: sharing that cannot be proven goes to unsafe; library-level synchronization types carry sharing.
- **The safety contract is consolidated into one chapter**: avoid rules scattered across 02/04/06/09/16/17; AI/tools can index from one chapter to each chapter's details.
