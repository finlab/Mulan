# Appendix: Undefined behavior

Status: draft (0.1 safety-boundary convergence)  
Depends: 00–18  
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY

> This appendix lists **all** undefined behaviors (UB) in Mulan 0.1, along with the alternatives allowed when safe code fails.
> Chapter bodies write only "unsafe only (ub.md UB-xx)"; no UB entries are added outside this appendix.

---

## 1. Safety boundary principles

### SU.1.R01 Failure classification for safe code

1. Failures of safe code can only be:
   - **compile-time errors**; or
  - **runtime exceptions**: a concrete `Exception` subclass (catchable, 14); or
   - **explicit `unsafe` contracts** (§1.3 / §2).
2. There MUST NOT be "safe code + documented convention = UB". Any invariant that a safe operation can violate MUST be rejected by the compiler, throw a concrete `Exception` subclass at run time, or have the corresponding operation marked `unsafe`.
3. UB can only be triggered by the following sources:
   - explicit operations inside `unsafe` regions;
   - `extern` / FFI boundary violations;
   - violation of a precondition explicitly asserted by the author via `unsafe` (including `unsafe sendable/shareable`).
4. `unsafe` does not make UB legal; the caller MUST satisfy the contract. The consequence of violating the contract is the UB listed in this appendix.
5. 0.1 does not promise TSAN/runtime UB detection; debug builds MAY insert checks, but they MUST NOT change defined behavior.

### SU.1.R02 Recording and maintenance

1. A new UB MUST first be registered in this appendix before being referenced in the corresponding chapter.
2. Chapter rules MUST be labeled "unsafe only (ub.md UB-xx)"; safe paths MUST map to compile-time errors or concrete runtime `Exception` subclasses.
3. `19-conformance.md` records a diagnostic/test for each UB, or explicitly states that it can only be triggered by `unsafe`.
4. This appendix lists only UB; implementation-defined and unspecified behavior remains in the chapter bodies and is not repeated here.
5. `SU.*` IDs are internal to the appendix; they do not take up rule numbers in chapters 00–19 and do not enter `rule-map.csv`; chapter references write `ub.md UB-xx` or `SU.1.Rxx`.

---

## 2. UB list

| ID | Condition | Trigger surface | Related rules |
|---|---|---|---|
| UB-01 | Dereferencing an invalid pointer: dangling, out of bounds, across allocations, provenance lost through integer reconstruction, pointing to moved/dropped/reallocated storage; a zero-sized dereference of a ZST also requires non-null and alignment | unsafe only | 02 S02.4.R03, S02.4.R05 |
| UB-02 | Dereferencing an unaligned address (including ordinary pointer access to packed fields / unaligned buffers) | unsafe only | 02 S02.4.R05.1–2 |
| UB-03 | Pointer arithmetic beyond the same allocation (past one-past-end), or subtracting unrelated pointers; `p - q` on ZSTs is a compile-time error and does not enter UB | unsafe only | 02 S02.4.R04.3–5, R04.9 |
| UB-04 | raw allocation precondition violation: negative/overflowing size, invalid `align`, free/realloc across allocator families | unsafe only | 13 S13.3.R01.3–5, S13.3.R05.3 |
| UB-05 | double free, use-after-free, double destroy, destroy on unconstructed storage | unsafe only | 13 S13.3.R01.2, S13.3.R04.2 |
| UB-06 | Reading unconstructed/uninitialized/destroyed storage; calling a member/destructor on unconstructed storage | unsafe only (an uninitialized safe local is a compile-time error) | 07 S07.3.R01.7, 13 S13.3.R04 |
| UB-07 | data race: two different tasks conflictingly access the same memory location, at least one write and at least one non-atomic, with no HB edge | unsafe/FFI only; safe code MUST be rejected by the compiler | 16 S16.1.R01, S16.3.R01.5 |
| UB-08 | Performing atomic operations on unsupported sizes or unaligned addresses; atomic operations on ordinary/unaligned memory | unsafe only | 16 S16.1.R05.3 |
| UB-09 | FFI boundary violation: wrong pointer/length/ownership, allocation/free across families, wrong threading model, calling convention mismatch | unsafe/`extern` only | 17 S17.1.R01, S17.5.R01, S17.6.R01, S17.8.R01 |
| UB-10 | Writing to a read-only object/read-only storage after `as` strips const | unsafe only | 11 S11.6.R01.2–3 |
| UB-11 | promoted access through an invalid pointer: dangling, wrong type (object type mismatch after dereference), unaligned. null is not UB—the runtime check for promoted access throws `NullReferenceException` (see Section 3) | unsafe only (the author's assertion in `unsafe promote *p` no longer holds) | 03 S03.2.R03.13, S03.2.R03.9; 00 decision 54(c) (restored by decision 104, 2026-12-13) |
| UB-12 | Structural modification of a sequence while iterating through an unsafe/raw view or an unchecked custom cursor (inserting/removing elements, reallocation, invalidating element references); in safe code, for layout-mutable containers the borrow guard throws `BorrowConflictException` at structural-modification entry points (fixed-storage array snapshots do not invalidate and have no guard) | unsafe / unchecked only | 05 S05.2.R04.3, S05.2.R04.11–15 |
| UB-13 | The root is destroyed, moved, or reallocated during a borrow via unsafe/FFI; safe code is rejected by the compiler | unsafe bypass only | 06 S06.7.R02 |
| UB-14 | Writing a non-trivial element through a raw pointer/`ptr()`, bypassing retain/release/destruction | unsafe only | 02 S02.4.R06.4 |
| UB-15 | Calling a null C function pointer or one whose signature does not match | unsafe only | 17 S17.3.R01 |
| UB-16 | `construct_at`/`destroy_at` on aliased storage, or on storage still held by a safe owner | unsafe only | 13 S13.3.R04.5 |
| UB-17 | Producing an invalid bool/enum/reference value through unsafe union reads, unchecked int→enum, or other unsafe memory reinterpretation; using that invalid value is UB | unsafe only | 03 S03.3.R02.3, S03.4.R02.2; 02 S02.6.R03.8 |
| UB-18 | `longjmp`, external C++ EH, or SEH crossing Mulan stack frames (skipping destructors, corrupting the stack/invariants) | unsafe/FFI only | 17 S17.8.R01 |
| UB-19 | Using an unsafe / tag-check-bypassing variant payload `ref`/`const ref` after the active alternative/tag has been replaced; a safe scoped payload ref is checked by the runtime tag check and throws `BorrowConflictException`, which is not UB | unsafe / unchecked only | 03 S03.5.R05.2, S03.5.R06.3; 06 S06.7.R02 |

> No UB in the table is "optionally entered by safe code": the principles in Section 1 take precedence over the wording of any chapter.

> **ZST addendum (00 decision 107)**: Different ZST objects MAY have the same address; this is not UB and does not guarantee identity; a zero-sized load/store does not access memory, but the pointer MUST be non-null and aligned for the type, and a zero-sized access does not require an allocation. `p ± n` / `p[i]` are no-ops for ZSTs; `p - q` is a compile-time error. ZSTs are not C ABI by-value types.

---

## 3. Runtime exceptions (safe paths)

The following failures throw a concrete built-in `Exception` subclass in safe code per the rules (14 S14.3.R01), and MUST NOT abort or invoke UB (signed overflow / invalid shift only when overflow checks are enabled):

| Scenario | Standard error class | Related rules |
|---|---|---|
| Array index out of bounds | `IndexException` | 02, 14 S14.3.R01 |
| Calling a null class/interface/function/delegate; `length()`/`ptr()`/subscript on a null `T[]`; a class/interface field or an `unsafe promote *p` pointer field being null during promoted access | `NullReferenceException` | 08 S08.2.R02, 06, 02 S02.2.R08.4, 03 S03.2.R03.9/13 |
| Integer division by zero, `MIN / -1` | `ArithmeticException` | 04 S04.5.R01 |
| Signed overflow / invalid shift (with overflow checks enabled) | `ArithmeticException` | 04 S04.5.R01 |
| `as` / dynamic type check failure | `TypeCastException` | 05/14 |
| Allocation failure (`new`/Box/Vector/RC/String) | `OutOfMemoryException` | 13 S13.3.R02, 14 S14.3.R02 |
| Thread creation failure | `ThreadStartException` | 14, 16 |
| Structural modification of a built-in container during `for-in` | `BorrowConflictException` | 05 S05.2.R04 |

The fields/messages of concrete exception classes are defined by StdLibSPEC; the language freezes only that a corresponding `Exception` subclass MUST be thrown rather than UB.

---

## 4. Defined termination (not UB)

The following paths are **defined behavior** and are not UB in this appendix:

1. An exception crossing a C ABI / `extern` callback boundary → terminate (14 S14.7.R01, 17 S17.4.R02).
2. An exception escaping a `noexcept` function → terminate (14 S14.2.R02).
3. An exception escaping a destructor → terminate (14 S14.4.R01).
4. Reference-count/weak-count overflow → terminate (13 S13.2.R00.2, S13.2.R04).
5. Invariant violation / unrecoverable runtime error → abort; abort performs no cleanup (14 S14.5.R01).
6. An uncaught exception reaches the top level → runtime termination (14 S14.5.R01).

These terminations are the last line of defense for safe failure; they do not send the program into UB.

---

## 5. Platform differences

1. UB conditions are platform-independent; every target MUST reject/terminate the same set of programs and MUST NOT silently define some platform's UB as "usable".
2. Platform-dependent behaviors such as read-only segment layout, unwind, and `atexit` ordering are implementation-defined/unspecified and are written in the corresponding chapters (11/14/15/17), not repeated in this appendix.
3. An implementation MAY turn some UB into a diagnostic/termination in debug builds; release builds MUST NOT rely on those checks.
