# 16 Concurrency

Status: draft (hard requirements + `std.atomic`/`std.rc`/`std.sync`/`std.channel`/`std.concurrent` + `para`/`para for` + C++/LLVM memory model + FiberGroup/std.thread + `shared class`'s `shareable`/`const_shareable`/gate + runtime address-wait primitives/root task; **safe subset conservative**; cross-task exception one-time reference transfer (decision 108); API see spec/lib_spec/{atomic,sync,concurrent}-api.md; task-local single slot provided (build 923), by-key/by-type registry 0.2+; Fiber<T>/Thread<T> handles and mode tools see sync-api.md §7)
Depends: 00 Scope, 02 Types, 03 Aggregate, 07 Struct & value, 08 Class, 09 Interfaces, 10 Generics, 13 Memory, 14 Errors
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY (effective once this chapter is frozen)
Rule IDs: S16.1.R01 ...

---

## 1. Scope

This chapter will define:

- structured concurrency (`para` / `para for`, etc.);
- task/thread boundaries;
- sharing/sending/immutability rules;
- language-side constraints on library contracts such as channel/task groups;
- concurrency error propagation;
- safety mechanisms checked by the compiler;
- interaction with FFI/memory model.

The concurrency model in this chapter is **stackful task/fiber + synchronous-style blocking**: it introduces no `async`/`await`, future coloring, or `Pin`; `para` is syntactic sugar for fixed structured parallelism, and `FiberGroup` is dynamic structured concurrency (00 decision 69). Concrete mechanisms will be frozen in subsequent discussions.

---

## 2. Hard requirement

### S16.1.R01 Parallel safe code MUST be checked by the compiler

1. **Safe parallel code MUST NOT produce data races or other UB caused by sharing** (ub.md UB-07).
2. This guarantee MUST be checked by the compiler, and MUST NOT rely solely on:
   - documentation conventions;
   - programming guidelines;
   - runtime detection as the only means;
   - "the user guarantees it".
3. If a concurrency pattern cannot be proven safe by the compiler, that API/operation MUST be marked `unsafe`, or not be provided within the safe subset.
4. Mechanisms adopted by 0.1:
   - `sendable(T)`/`shareable(T)`/`const_shareable(T)` capability predicates;
   - three entry points: `para` capture, `FiberGroup.spawn`, `std.thread.spawn`;
   - only by-value transfer/copy; ordinary class/arrays/interfaces forbidden; `shared class` handle according to `shareable`/`const_shareable`;
   - mutable sharing MUST go through `Arc<Mutex<T>>`/RwLock/Atomic/Channel, or a `shareable` `shared class`'s `lock{}`/gate;
   - structured join of `para`/FiberGroup and channel message ownership.
5. Concurrency patterns outside the safe subset MUST be `unsafe`; "documentation requires single-threaded use" MUST NOT be treated as a safe guarantee.

### S16.1.R02 Non-atomic values MUST NOT cross task/thread boundaries

1. The following values are not `sendable`/`shareable`:
   - `Rc<T>` / `Weak<T>`;
   - ordinary classes and their interface values;
   - `T[]` / `T[][N]` that always use non-atomic RC (no ARC);
   - `Elements<T>` (read-only borrowed view, non-escaping, MUST NOT be passed across tasks);
   - structs/classes containing the above fields.
2. A `shared class` handle's RC is atomic, but is **not automatically sendable/shareable**: it can cross tasks only when `shareable(C)` or `const_shareable(C)` holds (08 S08.3.R05); when neither holds it is ARC-only and can only be used within a single task.
3. `String` exception: under parallel build the library owner uses atomic ARC, so String is a `sendable`/`shareable` candidate; `is_single_threaded` build may degrade it to non-atomic, in which case it is not `sendable`.
4. The compiler MUST reject the following cross-thread paths:
   - captures or returns of `para` / `para for` sections, and of `std.thread` library APIs;
   - sharing (as opposed to transfer) of a channel;
   - globals (safe access paths)/function values/interface values exposing non-atomic handles to other tasks; access to `unsafe` unit variables can only occur within `unsafe` (S16.5.R01);
   - ARC-only handles of `shared class`, or fields/handles of a `shared class` where `shareable`/`const_shareable` does not hold;
   - any known cross-thread aliasing.
5. "Documentation requires single-threaded use" MUST NOT substitute for compile-time checking.
6. Non-atomic objects crossing threads are a data race/UB (ub.md UB-07); safe code MUST NOT be able to construct such a path.

### S16.1.R03 Atomic values still require capability checks
1. `Arc<T>` / `WeakArc<T>` / `String` (parallel build) / `shared class` handle are cross-thread candidates, but still require fields/types to satisfy `sendable`/`shareable` rules; `shared class` additionally requires `shareable(C)` or `const_shareable(C)` (08 S08.3.R05).
2. Channel ownership transfer can avoid sharing; the source can no longer be used after transfer.
3. The compiler MAY eliminate atomic operations on `Arc` when it can prove thread-locality; when it cannot prove it, it keeps them atomic.
4. Non-atomic objects MUST NOT be "upgraded" to atomic at runtime; atomicity is determined at the allocation/type level.

### S16.1.R04 Single-threaded build (`is_single_threaded`)

1. `is_single_threaded` is a whole-program build commitment (18 S18.5.R04); when true, no concurrent execution exists.
2. In this mode the compiler MUST reject `para` / `para for` / task creation and concurrency APIs such as `std.thread` (compile error); libraries MUST NOT bypass this.
3. Non-atomic RC/arrays/String are safe under this commitment; if FFI or external code creates threads, the responsibility lies at the `unsafe`/FFI boundary, and it is handled as a data race/UB (ub.md UB-07/UB-09). This commitment does not change the access fence for `unsafe` unit variables/non-Shareable globals: they still must be accessed within `unsafe` (S16.5.R01.2, 15 S15.7.R02.4).
4. This mode is not a per-library option; a program is consistent.
5. In this mode `shared class` may lower atomic RC/gate to no-ops, but object layout/slots stay unchanged; `shareable`/`const_shareable` capability determination stays unchanged (does not vary with build). `std.atomic` atomic operations may lower to ordinary memory accesses, and `std.sync` synchronization state may lower to no-ops/ordinary accesses (no contention, observable semantics unchanged); synchronous blocking calls no longer suspend.

### S16.1.R05 Atomic primitives, `std.atomic`, and `std.sync`
1. Unit ownership: `std.atomic` holds `MemoryOrder`, `Atomic<T>`, atomic primitives, and `spin_hint` (no OS/CRT dependency, does not depend on other concurrency units); `std.sync` holds `SpinLock<T>`/`Mutex<T>`/`RwLock<T>`/`Condvar`/`Once`/`Barrier`/`Semaphore` and guards; `std.rc` holds `Arc/WeakArc`; `std.channel` holds `Channel`; `std.concurrent` holds `ConcurrentMap`/`ConcurrentSet`/`ConcurrentStack`. For API details see `spec/lib_spec/atomic-api.md`, `sync-api.md`, `concurrent-api.md`.
2. Atomic primitives (`std.atomic`, unsafe builtins): `atomic_load` / `atomic_store` / `atomic_swap` / `atomic_fetch_add` / `atomic_fetch_sub` / `atomic_fetch_and` / `atomic_fetch_or` / `atomic_fetch_xor` / `atomic_compare_exchange` / `atomic_compare_exchange_weak` / `atomic_fence`; plus the safe `spin_hint()`. `MemoryOrder` = `Relaxed` / `Acquire` / `Release` / `AcqRel` / `SeqCst` (no `Consume`).
3. Operands of atomic operations are constrained by compiler predicates: `atomic_scalar(T)` (1/2/4/8-byte integers, `bool`, raw pointers) for load/store/swap/CAS; `atomic_integer(T)` (the above integers, excluding `bool`/pointers) for `fetch_*`. Natural alignment is required; performing atomic operations on ordinary memory/unaligned addresses is UB (ub.md UB-08). 0.1 does not promise 16-byte atomics or non-lock-free fallback.
4. Lock-freedom guarantees follow the target's capability table (see `design_spec/target-info.md` §6): on x86_64/AArch64, 1/2/4/8-byte aligned atomics are lock-free inline and do not depend on OS/CRT; compiler runtime fallback is not part of the 0.1 contract.
5. `Atomic<T>` is a library type of `std.atomic`: `nocopy`, `movable` (movable when not shared/not yet borrowed; movement forbidden by root stability while shared), private value, `sizeof(Atomic<T>) == sizeof(T)`, naturally aligned, not in C ABI/packed; methods `load/store/swap/compare_exchange` (`T: atomic_scalar(T)`) and `fetch_add/fetch_sub/fetch_and/fetch_or/fetch_xor` (`T: atomic_integer(T)`) are all safe and `const` (callable on a `const` binding/read-only view, interior mutability per S16.1.R06.6); memory order is passed explicitly. `compare_exchange` is a strong CAS (`ref T expected`, writes the current value back on failure; 0.1 `Atomic<T>` does not provide weak CAS); `fetch_*` returns the old value before the operation, and integers wrap modulo 2^N with no UB. `Atomic<T>` declares `sendable & shareable`. 0.1 does not expose `Atomic::wait`/`notify_*`.
6. **Memory-order arguments MUST be compile-time constant expressions**; an operation with an incompatible memory order (e.g., load using Release/AcqRel, store using Acquire/AcqRel, CAS failure being Release/AcqRel or stronger than success, fence using Relaxed) or an argument that is not a compile-time constant is a compile error (not UB). Valid combinations and CAS failure write-back rules see `atomic-api.md` §3; fences follow LLVM/C++ rules.
7. `SpinLock<T>` is a library type of `std.sync`, based on a CAS state word in `std.atomic` + `spin_hint()` busy-waiting; it does not depend on the OS, does not park, does not depend on runtime wait hooks; it is not a builtin; it is the only lock available in freestanding; while holding the lock it MUST NOT yield/block.
8. `Mutex` / `RwLock` / `Condvar` / `Once` / `Barrier` / `Semaphore` are library types of `std.sync`, implemented in Mulan (audited unsafe core) on top of `std.atomic` + **runtime address-wait hooks** (`muc_rt_wait32`/`muc_rt_wake32`, `runtime-abi.md` §8.3); they are not builtins and do not call platform APIs directly; freestanding builds or builds without wait hooks guarantee only `Atomic`/`SpinLock` (`Channel`, `std.concurrent` containers are likewise based on `std.atomic` + wait hooks / `Mutex`). `Arc<Mutex<T>>` is the standard combination for ordinary mutable values across threads (S16.1.R07); ordinary class handles/`T[]`/container handles are not sendable and cannot be synchronization payloads (for shared containers use `std.concurrent`).
   - **Unified blocking semantics**: when the current context is a task, park the task and do not block the carrier; otherwise block the OS thread (`runtime-abi.md` §8.3). wait/wake itself does not establish HB (it is only a wake-up hint); HB comes from Release/Acquire on the state word (same as C++ `atomic::wait`/`notify`).
   - `std.sync` locks/condition variables do not poison and do not promise fairness; 0.1's only timeout is `Condvar::wait_timeout` (`Channel::receive_timeout`/`select_timeout` see `sync-api.md`), the other primitives only have `try_*`; the carrier task's own cancel flag (`Fiber::cancel()`) wakes it out of a wait through the wait table and returns `MUC_WAIT_CANCELED` (the library layer throws `InvalidOperationException`), `FiberGroup.cancel` does not interrupt blocking waits; deadlock/livelock are logical errors, not UB.
9. Atomic operations protect only a single slot; they do not protect multi-field invariants and do not replace locks; for the complete memory model see S16.3.

### S16.1.R06 Entry points and capabilities across task/thread boundaries

1. Safe code has only three entry points to hand values to another executor:
   - implicit capture in a `para` section;
   - the callable of `FiberGroup.spawn`;
   - the callable of `std.thread.spawn`.
2. Entry points copy/move by value and do not pass `ref`/`const ref`/`move`/raw pointers/FFI handles; an ordinary class's `this` is not passed, a `shared class`'s `this` may be captured by value but requires `shareable`/`const_shareable` (S16.2.R01.9); there is no implicit borrow capture.
3. Values crossing an entry point MUST satisfy `sendable(T)`:
   - scalars, POD, value types with no RC/references/destructors: sendable;
   - `Box<T>`: sendable when `T: sendable(T)`; `Rc`/`Weak`/ordinary class handles/`T[]`/`dynamic I`: not sendable;
   - `String`, `Arc<T>`, `Mutex<T>`, `Atomic<T>`, `Channel<T>`, etc. are defined per the library spec; `Arc<T>` is sendable/shareable only when `T: sendable(T) & shareable(T)`;
   - `shared class` handle: `sendable(C) = shareable(C)`; `const C` follows `const_shareable(C)` (08 S08.3.R05).
4. `para` section captures, `para for` elements, and the callables of `FiberGroup.spawn`/`std.thread.spawn` uniformly require `sendable(T) & (copyable(T) | movable(T))`; entry points copy by value (copyable) or move (movable, source enters moved-from), and the task/thread owns the captured value. The compiler MAY relax this to an equivalently safe form when it can statically prove safety (e.g., unique ownership transfer, no aliasing, no borrow escape); when it cannot prove it, it MUST reject per this section, and any relaxation MUST NOT introduce data races/UB (S16.1.R01).
   - copyable values are always copied and the source stays valid; a move-only movable value becomes moved-from after moving and can enter only one task (repeatedly capturing the same move-only local in multiple sections of the same `para`, or capturing an outer move-only local element-by-element in `para for`, are both compile errors). Move-only capture applies to lambdas, `para`, `para for`, `FiberGroup.spawn`, `std.thread.spawn`, and delegate variables passed as callable arguments; capture constructs the environment via the move hook/transfer, the source is marked moved-from, and the environment is destroyed exactly once on release.
   - `const` move-only values are not movable (not capturable); move-only elements in `para for` require a `for move` binding to move element-by-element. `ref`/`const ref`/weak captures and guard captures cannot cross entry points; guard capture is rejected with `E_SYNC_GUARD_ESCAPE`.
5. `shareable(T)` means safely shareable by multiple tasks/threads; mutable sharing MUST go through library synchronization types (`Arc<Mutex<T>>`/`RwLock`/`SpinLock`/`Atomic`/`Channel`/`std.concurrent` containers) or a `shared class`'s `lock{}`/gate; `const T` views are shared per `const_shareable(T)`. Ordinary mutable classes/arrays/`dynamic I` MUST NOT be shared directly.
6. It MUST NOT implicitly capture `unsafe` unit variables, global mutable state, or `ref` bindings; when access is needed, use an explicit `unsafe` inside the entry point and synchronize it at the author's responsibility.
7. **Exception record transfer at the task boundary is not a source-level entry point**: the runtime hands the exception object to the join result as a reference at the task boundary (14 S14.6.R01.8); it does not go through the capture/spawn entry-point checks in items 1–4 of this section, nor does it require the payload's class handle or its fields to satisfy `sendable`. This transfer relies on the task-completion → join HB edge to guarantee visibility; safe code still MUST NOT hand the same non-sendable payload to another task through the entry points of items 1–4 or through a channel.
8. **Task suspension/migration and borrowing**: yield/suspend does not end a scope and does not move active stack storage; fiber stack addresses are stable over the task lifetime, and carrier migration only switches contexts; `ref`/guards remain valid across a yield (06 S06.7.R04). Synchronous blocking calls MUST park the task and not block the carrier (all blocking primitives are uniformly implemented via runtime wait/wake, `runtime-abi.md` §8.3; main runs in the root task, S16.6.R03); `MutexGuard`/`RwLockGuard` are memory-safe across yields (the lock stays held), deadlock is a logical error not UB; `Condvar::wait` explicitly releases/re-attaches the guard and returns a new guard; `shared class lock{}` preserves the no-yield contract (08 S08.3.R06.6).

### S16.1.R07 Library tools for ordinary objects across threads
1. **`Arc<Mutex<T>>`** is the standard way to share ordinary mutable values:
   - `Arc<T>::value() const -> const ref T` gives a read-only view (root = `this`); `Arc<T>` does not provide a mutable `ref T`;
   - when mutable sharing is needed, `value()` on `Arc<Mutex<T>>`/`Arc<RwLock<T>>` gives `const ref Mutex<T>`/`const ref RwLock<T>`; synchronization types call `const` `lock()`/`with()`/`read()`/`write()` on a `const` view (interior mutability, S16.1.R06.6); `MutexGuard::value()` returns `ref T`, and `RwLockReadGuard::value()` returns `const ref T`;
   - `Mutex<T>` is `nocopy`, and `movable` if and only if `movable(T)`; `RwLock<T>` is likewise `nocopy`, and `movable` if and only if `movable(T)`; `Atomic<T>` is `nocopy movable`;
   - payload constraints: `Mutex<T>`/`Channel<T>` require `T: sendable(T)` (Mutex gives one exclusive `ref T` at a time); the read guard of `RwLock<T>` may concurrently share `const ref T`, requiring `T: sendable(T) & shareable(T)`; `Arc<T>` requires `T: sendable(T) & shareable(T)`;
   - the `MutexGuard<T>` returned by `Mutex::lock()` is neither sendable nor shareable and MUST NOT escape its scope; a guard obtained from a borrowed view (such as `a.value().lock()`) is bound to its root (the root cannot be moved/dropped/reassigned);
   - the compiler tracks the root of local guard variables (including `Option`/`Result` and other wrappers that carry a guard): while the guard is alive, the root MUST NOT be moved, dropped, reassigned/modified, or mutably borrowed; a guard MUST NOT be returned from an expression whose root is function-local, MUST NOT be rebound to a different root, and MUST NOT be stored in a field, array, variant payload, or lambda/`para` capture (`E_SYNC_GUARD_ESCAPE`). A guard obtained from a unique `ref`/`const ref` parameter or from `this` MAY be returned by the function, and the caller binds it to its own root; the new guard returned by `Condvar::wait` inherits the old guard's root, and when the caller transfers the guard with `move`, the root transfers with ownership;
   - `Arc<Mutex<T>>` is copyable, sendable, and shareable.
2. Unit ownership: `Arc`/`WeakArc` are in `std.rc`, `Atomic`/`MemoryOrder`/atomic primitives/`spin_hint` are in `std.atomic`, `SpinLock`/`Mutex`/`RwLock`/`Condvar`/`Once`/`Barrier`/`Semaphore` are in `std.sync`, `Channel` is in `std.channel`, `Thread`/`ThreadId` are in `std.thread`, `FiberGroup`/`CancellationToken`/`yield` are in `std.fiber`, and `ConcurrentMap`/`ConcurrentSet`/`ConcurrentStack` are in `std.concurrent`; see `spec/lib_spec/{atomic,sync,concurrent}-api.md` for concrete signatures.
3. `Arc<T>` is only for immutable sharing; it requires `T: sendable(T) & shareable(T)`. `Arc::value()` only returns `const ref T`; for modification use `Arc<Mutex<T>>`/`RwLock`, and MUST NOT cast `T` inside `Arc<T>` to mutable.
4. Ordinary container handles such as `Rc`/`Weak`/ordinary class handle/`T[]`/`dynamic I`/`Vector`/`HashMap` are not sendable/shareable; they MUST NOT be placed in `Mutex<C>`/`SpinLock<C>`/`RwLock<C>`/`Channel<C>`/`Arc<Mutex<C>>` across threads (for example, `Arc<Mutex<HashMap<K,V>>>` is illegal). A `shared class` handle can serve as the payload of these library types only when `shareable(C)` holds; for `const C`, use `const_shareable(C)`. Transfer via by-value/POD, `Arc<Mutex<value>>`, channel/actor, or `std.concurrent` shared containers; disguising with `as`/`unsafe` is forbidden. A runtime RC>1 check cannot serve as a safety mechanism (future aliases, non-atomic counting, and races are not guaranteed).
5. `MutexGuard`/`RwLockGuard` MUST NOT be stored or sent across tasks/threads; lock ordering/deadlock/timeout are library contracts; deadlock is a logic error, not UB; a task holding a guard may suspend/migrate (06 S06.7.R04, S16.1.R06.8), with `Condvar::wait` exceptionally releasing/re-attaching the guard.
6. **Synchronization library type contract (interior mutability)**: the unsafe backend of library synchronization types must be encapsulated into a safe API and audited; unverified atomic/lock semantics MUST NOT be exposed to safe users. As part of this contract, synchronization state operations of library synchronization/atomic types (`Mutex`/`SpinLock`/`RwLock`/`Condvar`/`Semaphore`/`Barrier`/`Once`/`Atomic`/`Channel`, `ConcurrentMap`/`ConcurrentSet`/`ConcurrentStack`, and the `Arc`/`WeakArc` control block) are all `const` methods (callable on `const` bindings, `const ref` views, `Arc::value()`, and other read-only views); their `const` methods may modify private synchronization state through audited unsafe backends and hand an exclusive `ref T` of the payload to the caller via a guard or a non-escaping delegate (`Mutex::lock() const -> MutexGuard<T>`, `Mutex::with(...) const`, etc.). This is a **library type contract**, not a language-level interior mutability concept: `const` methods of ordinary user types still MUST NOT write fields and MUST NOT return a mutable `ref T` (11 S11.3.R01); if a user type needs similar capability, it must wrap it with library synchronization types. A guard binds its root (while the guard from `a.value().lock()` is alive, `a` MUST NOT be moved/dropped/reassigned), and a guard is neither `sendable` nor `shareable` and MUST NOT escape its scope.

### S16.1.R08 `sendable` / `shareable` derivation

1. `sendable(T)`: ownership/destruction can be safely transferred to another task/thread; `shareable(T)`: can be safely shared by multiple tasks/threads (mutable access must go through `lock{}`/library synchronization). These two are **built-in capability predicates**, not user-implemented auto traits; in generics they can only be obtained through the constraints `T: sendable(T)` / `T: shareable(T)`. `is_const(T)` (11 S11.4.R03) only indicates that the declaration-level public surface is read-only, and does **not** automatically give `sendable`/`shareable`; the RC of a `const class` handle still follows the thread rules of 08/13.
2. Structural derivation (user types):
   - scalars, `enum`, `bool`, pointers (`T*`/`void*`, by the value semantics of R08.3), and POD structs/unions all of whose fields satisfy the same predicate: sendable & shareable;
   - `struct`/`union`/`variant`/`Option<T>`/`Result<T,E>`: all fields/alternatives satisfy the same predicate; the shareable status of a `const T` field is determined by `const_shareable(T)` (08 S08.3.R05);
   - static array `T[N]`: derived from `T`;
   - `const T`: when T is a `shared class`, use `const_shareable(T)` (08 S08.3.R05); for other types, const does not change the underlying capability;
   - generic parameters: both are false without constraints; checked against the actual arguments at instantiation;
   - types containing non-atomic runtime borrow guard / `borrow_count` state (see 13 S13.2.R00 and 05 S05.2.R04.11–18): `shareable=false` (declared by the RC header contract/library metadata; user structs containing such fields automatically become false by this structural derivation and MUST NOT override; except for borrow state protected by atomics or a gate).
3. Prohibitions/exceptions:
   - **ordinary class** handle, `dynamic I`, dynamic array `T[]`, `Rc<T>`, `Weak<T>`: both are false;
   - non-atomic runtime borrow guard state: `shareable=false` (R08.2);
   - `shared class` handle: `sendable(C) = shareable(C)`; `const C` uses `const_shareable(C)` (08 S08.3.R05); ARC-only is false for both;
   - structs/variants containing the above fields: false by structural derivation;
   - `T*`/`void*` pointer values: as values they are sendable/shareable; dereferencing is still unsafe and does not make the pointee shareable.
4. Library types (declared by StdLibSPEC, checked by the compiler against the declaration):
   - `String` (parallel build): sendable & shareable; `is_single_threaded` build has no concurrency, and the predicates do not participate in safe entry points;
   - `Box<T>`: sendable when `T: sendable(T)`; shareable when `T: shareable(T)` (only provides a read-only shared view via `const ref Box<T>`; for paths and ownership boundaries see 13 S13.2.R01.7; Box ownership remains unique/move-only, and mutable access requires an exclusive `ref Box<T>` or a synchronization type);
   - `Arc<T>`/`WeakArc<T>`: sendable & shareable when `T: sendable(T) & shareable(T)`;
   - `Mutex<T>`: sendable & shareable when `T: sendable(T)`;
   - `RwLock<T>`: sendable & shareable when `T: sendable(T) & shareable(T)` (read guards concurrently share `const ref T`);
   - `Atomic<T>`: sendable & shareable (T is limited to 1/2/4/8-byte integers/pointers; `nocopy movable`);
   - `Channel<T>`: sendable & shareable when `T: sendable(T)`;
   - `MutexGuard`/`RwLockGuard`: both are false, and they MUST NOT cross entry boundaries;
   - `Thread`/`FiberGroup`: both are false, and they MUST NOT escape;
   - `SpinLock<T>`: sendable & shareable when `T: sendable(T)` (same as `Mutex<T>`);
   - `Condvar`/`Once`/`Barrier`/`Semaphore`: sendable & shareable (no payload, library-declared).
   - `ConcurrentMap<K,V>`/`ConcurrentSet<K>`: sendable & shareable when `K,V: sendable`; `ConcurrentStack<T>`: sendable & shareable when `T: sendable(T)` (library-declared; internal state is protected by locks, an audited unsafe implementation, and does not change the structural derivation rules).
   - `CancellationToken`: sendable & shareable (a copyable value handle).
5. `delegate`: sendable when all captured values are `sendable` and there is no `[ref]`; not shareable by default (a call may modify the captured environment); a captureless `fn` function value is sendable & shareable.
6. `shareable` does not imply writable; mutable sharing must go through `Mutex`/`RwLock`/`Atomic`/`Channel` or the `lock{}`/gate of a `shared class`. `sendable` does not imply shareable; it only indicates ownership transfer.
7. The library declarations of `sendable`/`shareable` must be consistent with the implementation; user types cannot hand-write overrides. If manual hooks/private state cannot satisfy the predicate, the type must be declared not sendable/shareable through structure/library declarations, or encapsulate cross-thread capability in library synchronization types.
8. The capability of a `shared class` is derived by 08 S08.3.R05 and is not reimplemented in this chapter: `shareable(C)` covers full mutable sharing; `const_shareable(C)` covers the const view; when neither holds, it is ARC-only. The `const T` field/argument is judged by `const_shareable(T)`, not `shareable(T)`. The `const_shareable` determination in 0.1 follows the conservative rules of 08 S08.3.R05 as the final criterion (no field-level read/write set relaxation; relaxation is a separate proposal).

## 3. `para` syntax (draft)

### S16.2.R01 `para` fixed sections

1. Syntax:
   ```text
   para { { statement* } { statement* } ... }
   ```
   Each `{ ... }` is a section; there must be at least one section. A section is an ordinary block with its own local scope; in **expression form**, the last top-level statement of a section must be a value statement (S05.1.R04), whose value is the value of the section; if the entire section definitely diverges (05 S05.1.R05), it produces no value and no trailing value statement is required; the `;` of the last simple statement may be omitted before `}` (`{ square(1) }` and `{ square(1); }` are equivalent).
2. All sections execute concurrently; both statement and expression forms continue only after all sections complete (implicit join). No detached sections are provided.
3. A section is a hidden function; free variables are captured per S16.1.R06. A section MUST NOT `return` to the enclosing function and MUST NOT `break`/`continue` out of the section; `break`/`continue` of loops inside the section are legal.
4. **Statement form**: a section is a statement block and may be `void`; the value of the last expression statement is discarded; no result is produced; results are returned via pre-allocated outputs/shared containers/library APIs; a pure expression statement is still diagnosed per S05.1.R03.4.
5. **Expression form** (context requires a value): the last top-level statement of each section must be a value statement (a non-`void` expression statement, S05.1.R04), or the section definitely diverges (05 S05.1.R05; produces no value and requires no value statement); all value-producing sections must have a common type `T` (02 S02.3.R10), and diverging sections do not participate in the common type. The `para` expression type is the static array `T[N]` (`N` = number of sections), with elements in section order; values are copied/moved into the array per 07/08/13; a non-diverging section with no common type/no value statement/being void is a compile error (`E_PARA_SECTION_TYPE`); when all sections diverge, the expression is bottom and the result type must be determined by the expected type, otherwise it cannot be inferred and is a compile error; the trailing `;` is optional and does not change value semantics.
6. Exceptions thrown by a section are caught at the task boundary, and on join the first is rethrown in section order (deterministic order); in expression form no value is produced, and values of already-completed sections are dropped; FiberGroup aggregates the rest at the library level. All exceptions come from the single `Exception` root, and rethrowing preserves the original dynamic type; `catch (Exception)` catches all exceptions, and to handle only a specific category, catch the specific class/sub-interface; unhandled exceptions inside a section are rethrown/aggregated at the task boundary on join per the join rules; fatal paths that cannot continue terminate, and UB/corruption aborts; no unwinding. Reference handover of exception records is a one-time reference transfer per 14 S14.6.R01.8, without copying/sharing the exception object.
7. `?` MUST NOT propagate out of a section to the outer scope; expected failures are written to an explicit `Result` output/channel and aggregated at join by the caller or the library (such as FiberGroup).
8. Nested `para` is allowed; an inner `para` completes its join within the outer section, and capture rules apply recursively.
9. `this` of an ordinary class is not captured into `para`; the `this` of a `shared class` method may be captured by value (atomic retain), requiring `shareable(this)` or `const_shareable(this)` (08 S08.3.R05). Mutable fields MUST NOT be accessed directly inside a section, only methods may be called; read-only access to `const` fields is allowed. `lock{}` is not allowed inside a section (08 S08.3.R06).
10. **Concurrency limit**: the language provides no concurrency parameter for `para`; the fiber manager/carrier pool determines the number of concurrently running tasks; users control the number of tasks via the number of sections. There is no implicit task throttling.

### S16.2.R02 `para for`

1. Syntax:
   ```text
   para for x in expr { statement* }              // statement form
   para for x in expr { statement* value_stmt }   // expression form (last top-level statement is a value statement)
   ```
   In expression form, the last top-level statement of the body must be a value statement (S05.1.R04), whose value is the value of that element; if the body definitely diverges (05 S05.1.R05), it produces no element value and no trailing value statement is required (an empty sequence still yields an empty array; the element type must be determined by the expected type, otherwise it cannot be inferred); the `;` of the last simple statement may be omitted before `}`. `para for` only supports value binding and `move` binding; 0.1 does not provide `para for ref` / `para for const ref` (00 decision 34), and these are compile errors in both statement and expression form.
2. The iterable expression is evaluated once before starting tasks; the iterable object must remain alive until join. One task per element; implicit join; `break`/`continue`/`return` MUST NOT jump out of `para for`; control flow of loops inside is legal. Iterables are the same as `for-in`: ranges (may have `step`), static arrays, `T[]`, `Elements<T>`, and built-in/user containers providing `length()`+`operator[]` or a cursor; 0.1 reports unsupported for custom cursors (use `for-in` or a library API instead).
3. Value form (statement): elements are sent into tasks by value, requiring `sendable(T) & (copyable(T) | movable(T))`; failure to satisfy is a compile error.
4. Value form (expression): the last top-level statement of the body must be a non-`void` value statement, or the body definitely diverges (05 S05.1.R05); the result type is the dynamic array `T[]`, in input order; an empty sequence yields an empty array (even if the body definitely diverges, it still yields an empty array); element values are copied/moved into the array per 07/08/13; a non-diverging body with no value statement/being `void` is a compile error (`E_PARA_FOR_RESULT`); if the body diverges and there is no expected element type, `T` cannot be inferred and it is a compile error.
5. An empty iterable is legal: zero tasks, join immediately; expression form yields an empty array; a single element is equally legal.
6. Exceptions are caught at the task boundary, and on join the first is rethrown/aggregated in input order (14 S14.6.R01.2); expression form produces no result, and already-produced element values are dropped; reference handover of exception records is a one-time reference transfer per 14 S14.6.R01.8.
7. **Concurrency limit**: the language provides no concurrency parameter for `para for`; the fiber manager/carrier pool determines the number of concurrently running tasks; users control the number of tasks via range/partition. One task per element, so very large sequences require user-side sharding or a library worker pool; the language does no implicit throttling.
8. 0.1 does not provide a language `thread` section; manual OS threads use the `std.thread` library. `std.thread`'s API/capture/lifetime is constrained by the library specification and the capability rules of S16.1.R02/R10; this section only defines `para`/`para for`.

---

## 4. Memory model (draft)

### S16.3.R01 Basic model

1. 0.1 adopts the **C++/LLVM memory model**; no separate weak memory model is defined. `std.atomic`, `std.sync`, FFI, and compiler backends map according to that model.
2. **sequenced-before**: program order within the same task.
3. **synchronizes-with**: edges established by release/acquire on the same atomic, unlock/lock on the same lock, task creation/join, channel send/receive, standard synchronization primitives, etc.
4. **happens-before (HB)** = the transitive closure of sequenced-before and synchronizes-with.
5. **data race**: two different tasks access the same memory location, at least one is a write, at least one access is non-atomic, and there is no HB edge. A data race is **UB** (ub.md UB-07).
6. Conflicting accesses of two atomics are not a data race; their visibility is determined by the modification order and each access's MemoryOrder.

### S16.3.R02 HB edges
1. **task/para creation**: parent task's operations before creation → child task/section start.
2. **task/para join**: child task/section completes → after parent task joins.
3. **Between `para` sections**: no ordering; HB can only be established via atomics, locks, channels, or explicit synchronization.
4. **`std.thread` start/join**: same as task creation/join edges; 0.1 has no safe detach; a future unsafe detach has no join edge and is defined by the library contract.
5. **Mutex / `lock{}` gate / SpinLock**: unlock/release → subsequent successful lock/acquire; critical sections of the same object are mutually exclusive. A `shared class` gate is reentrant per task: entry Acquire, exit Release, and only the outermost exit releases.
6. **`Atomic<T>`**: Release store → Acquire load (same object); AcqRel/SeqCst per C++ rules; fence per LLVM/C++ rules. `Atomic<T>` methods MUST take an explicit `MemoryOrder`; no implicit default order/implicit operators.
7. **Condvar / Semaphore / Barrier / Once / RwLock**: per standard synchronization semantics; library contract.
8. **channel send/receive**: send of the same message completes → receive completes; ordering between close and already-sent messages, and buffering semantics, are defined by the library contract.
9. **FiberGroup join**: all child tasks complete → caller after join; cancellation/terminate visibility is defined separately.
10. **App initialization/cleanup**: App/Context construction completes → first task/user code; all tasks/threads finish → App/Context deinit; no concurrency during these windows.
11. **Cross-task exception transfer at task boundaries**: when a child task catches an exception at the boundary, it transfers the exception object as a reference into the join result; this transfer completes before the child task completes, and after join the parent task becomes the sole holder (14 S14.6.R01.8). The transfer itself does not require atomic RC; concurrent references to the same exception object MUST NOT be left in another task.
12. **Runtime address wait (`muc_rt_wait32`/`muc_rt_wake32`)**: wait/wake are only wakeup hints and do not themselves establish HB (same semantics as C++ `atomic::wait`/`notify`); HB comes from the Release write to the state word before waiting and the Acquire read after waiting. HB for locks/condition variables/semaphores/Barrier/Once/Channel/concurrent containers is established by each library protocol (unlock Release → lock Acquire, etc.) (S16.3.R02.5–8, `runtime-abi.md` §8.3).

### S16.3.R03 RC, String, and the sharing model

1. `Rc`/`Weak` are non-atomic; `T[]`/plain classes are non-atomic; these values MAY only be accessed within the same task (except via unsafe/explicit synchronization). The one-shot transfer of exception records across task boundaries is an exception: the payload is accessed by only one task at any given moment (only by the joining side after the original task ends), not concurrently (S16.3.R02.11, 14 S14.6.R01.8).
2. `Arc`/`WeakArc` are atomic; cross-thread capability follows S16.1.R07/R08; `Arc<T>` requires `T: sendable(T) & shareable(T)`.
3. `String` library owner: parallel build uses atomic ARC, retain Relaxed, release Release; contents are immutable; `is_single_threaded` build MAY lower it to non-atomic (Decision 80).
4. `shared class` uses atomic strong RC (weak references are not provided in this round); handle copy/release MAY happen in any task, but object access capability is determined by `shareable(C)`/`const_shareable(C)` (08 S08.3.R05). `lock{}` entry = Acquire, exit = Release, gate reentrant per task; classes without `lock` do not allocate a gate. 0.1 provides no `shared struct`/`shared I`/shared class weak; a `shared class` is not "shareable by declaration"—ARC-only objects can only be used within a single task.
5. Mutex/atomics/channels are retained as library-level synchronization tools; `shared class` is an opt-in language-level ARC + gate mechanism and does not replace library-level concurrent containers/`Arc<Mutex<T>>`.

### S16.3.R04 FFI, build modes, and diagnostics
1. FFI: C15 atomics/OS synchronization primitives can only be mapped through the `unsafe` boundary; external C threads do not automatically gain Mulan task semantics, and HB is established only by explicit synchronization; C TLS/errno are carrier/thread-local, not task-local. Violation is UB (ub.md UB-07/UB-09).
2. Precompiled modules MUST use the same memory model, Atomic representation, and MemoryOrder encoding.
3. `is_single_threaded` builds have no concurrent execution; the compiler MAY lower/eliminate atomic operations, but MUST NOT change single-thread observable semantics.
4. 0.1 commits only to static rules, documentation, and conformance tests; it does not commit to TSAN/runtime data-race detection. Data races in unsafe/FFI code are the author's responsibility (ub.md UB-07).

---

## 5. Channel message contract (draft)

### S16.4.R01 Message ownership and HB

1. `Channel<T>` is a library-level concurrency-safe type; this chapter defines only message semantics, not concrete APIs/buffering/selectors.
2. `T` MUST satisfy `sendable(T)`; sending by value additionally requires `copyable(T) | movable(T)`. `ref`/pointer/reference views cannot be messages; the compiler rejects `T` that do not satisfy these requirements.
3. Sending transfers ownership:
   - `copyable(T)`: send copies (or uses the library API's move form);
   - move-only `T`: send moves, and the source value enters the moved-from state;
   - the receiver gets a new owned value and does not share message storage with the sender.
4. `send` completion → corresponding `receive` completion establishes HB; each message is acquired by exactly one receiver; queueing/fairness for multiple senders/receivers is defined by the library.
5. A `Channel<T>` handle itself is library-level sendable & shareable (internally synchronized); `T` only needs to be sendable, not shareable. `T` can be sendable values such as `Box<T>`, `String`; a `shared class` handle requires `shareable(C)` (for `const C`, `const_shareable(C)`); it cannot be `dynamic I`, `T[]`, a plain class, `Rc`, or an ARC-only shared class.
6. close:
   - send fails after close;
   - receive drains all enqueued messages first, then reports closed;
   - expected errors (closed/full, etc.) are expressed with `Result`/`Option`, with concrete APIs defined by the library; system/allocation errors throw concrete built-in `Exception` subclasses per 14 (e.g., `InvalidOperationException`/`OutOfMemoryException`);
   - when a channel is destroyed, pending messages are released per T's drop rules; `T: sendable(T)` guarantees drop can happen in any task.
7. Cancellation/terminate: not expanded here; pending messages are released per library/FiberGroup rules; cancellation visibility is defined by the library contract.
8. channels do not enter the C ABI; no language-level channel syntax is provided.
9. **Non-blocking forms**: `try_send`/`try_receive` do not wait: full/empty/closed are reported as `Result` error values (on send failure, ownership of `T` is returned in the error value); on close, send failure takes precedence over writing, and receive drains enqueued messages first; `try_*` and the blocking forms share the same linearization point and send→receive HB. `Channel<T>` is the only bounded MPMC queue in 0.1 (blocking and `try_*` are the same type, also serving as a work queue; there is no separate `ConcurrentQueue`); concrete error types and semantics are in `sync-api.md` §5. `select`/`select_timeout` and `Channel::receive_timeout` were delivered with Phase B4 (build 922, `sync-api.md` §5); 0.1 provides no unbounded mode and no 0-capacity rendezvous.

---

## 6. Unit-level state (draft)

### S16.5.R01 Cross-thread access to unit-level state

1. A unit's top-level simple `const` is a compile-time constant with no storage/runtime initialization/cleanup, and is safe to read across threads; a complex unit `const` is a read-only runtime object initialized by the startup thread before `main` (15 S15.7.R01), its initialization path MUST NOT create threads/tasks/`para`, and read-only reads after initialization completes do not themselves introduce data races (if the underlying object is mutated through a non-const alias, the synchronization rules of 11/this section still apply).
2. An `unsafe` unit variable is C-style static storage: any access—read, write, copy, move, member/index access, method call, `ref` borrow, etc.—MUST be inside `unsafe` (15 S15.7.R02.4); taking its address to form a pointer is safe, but dereferencing/reading/writing still follows the hazard-point rules; no exemption based on private/internal/public. Forms with runtime initializers follow 15 S15.7.R02: the compiler constructs them single-threaded before `main` and cleans them up in reverse order at exit (RC/destructible types are allowed); bare declarations (no initializer) are zero-initialized with no automatic init/cleanup.
3. Recommended way to safely share mutable state: App/Context holds `Arc<Mutex<T>>` / `Atomic<T>` / `SpinLock` / `Channel<T>` / library concurrent containers, or a `shareable` `shared class`, and accesses them through their safe API/`lock{}`. A complex unit `const` whose type itself provides a library-level `const` synchronization/sharing API (non-rebindable, e.g., `const Arc<Mutex<T>>`, `const Atomic<T>`, a `shared class` handle satisfying `const_shareable`) MAY safely call its `const` synchronized methods/APIs across tasks without `unsafe`; interior mutability of synchronized state operations follows the library type contract in S16.1.R06.6.
4. Non-Shareable values such as plain class handles, `T[]`, `Rc`, and `dynamic I` MAY be placed in `unsafe` unit variables and participate in ordinary construction/destruction/RC cleanup (15 S15.7.R02), but their access MUST be inside `unsafe` and synchronized by the author, and they cannot serve as a safe cross-task sharing path; safe cross-task sharing still requires `Shareable`/`const_shareable` or library synchronization types/App. A `shared class` handle can be safely shared across tasks only when `shareable(C)` or `const_shareable(C)` holds; ARC-only handles are still treated as non-Shareable.
5. Visibility does not change the rules: private/internal `unsafe` unit variables likewise require synchronization/`unsafe` encapsulation; internal is only library visibility and does not provide thread safety.
6. App initialization/cleanup: no thread/task/`para` MAY be created during App/Context construction; construction completes → first task/user code; all tasks/threads finish → deinit; access to `unsafe` unit variables still follows item 2.
7. `is_single_threaded` is a whole-program commitment: such a build has no concurrency; precompiled modules MUST use the same build commitment.
8. Reentrancy/deadlock are library contracts; deadlock is a safety error, not UB.
9. Pointer escape: taking the address of an `unsafe` unit variable to form a pointer is safe; reading/writing/dereferencing through the pointer after it is carried out is still unsafe; C globals/extern globals follow FFI/unsafe.
10. C globals/extern globals are outside this rule and are handled per FFI/unsafe.

### S16.5.R02 task-local and TLS

1. 0.1 does not expose OS TLS to users; task-local is provided as **one opaque `byte*` slot per execution context** (`std.fiber.task_local()` / `set_task_local(byte*)` / `TaskLocalScope`, build 923): each task (`spawn` fiber, `blocking` job, `std.thread` root, main root) has its own slot, child tasks start as null and **do not inherit** the creator's slot, and the value migrates with the task across carriers. The slot stores only a borrowed pointer; it does not transfer ownership and is not destructed when the task ends; keyed/typed task-local registries and inheritance rules remain deferred to 0.2+ (§8 Deferred items 1).
2. C TLS is carrier-local, not Mulan task-local; FFI access MUST be inside `unsafe` and the wrapper must guarantee the same carrier/thread.
3. `is_single_threaded` is a whole-program build commitment; it does not change the access fence: read/write/`ref` access to bare mutable unit variables/non-Shareable globals MUST still be inside `unsafe` (15 S15.7.R02.4, S16.5.R01.2); the commitment only makes single-threaded use of non-atomic RC/arrays/String safe and allows atomics/gates to be lowered (S16.1.R04).
4. thread/task creation failure throws `ThreadStartException`/returns `Result`; it MUST NOT silently downgrade or let an uncaught exception cross the scheduler.

## 7. FiberGroup and std.thread contract (draft)

### S16.6.R01 Structured task groups

1. `FiberGroup` is a library-level structured concurrency type; this chapter defines only semantics, not concrete APIs/generic shapes. `FiberGroup.spawn` creates `std.fiber` M:N tasks/fibers, not `std.thread` OS threads; `std.thread` is for manual OS threads/blocking FFI/thread-affinity scenarios, and `std.fiber` carriers are the internal OS threads.
2. `FiberGroup` is used in the task that created it, and its lifetime is constrained by that scope; `spawn` starts child tasks and `join` waits for all child tasks. Detaching is MUST NOT; the group MUST NOT escape to another task. The group handle is not sendable/shareable.
3. `spawn` capture/ownership follows S16.1.R06: only local values that are `sendable & (copyable | movable)` are captured by value; the entry consumes the callable and does not capture shared references/mutable locals.
4. HB: parent task's operations before spawn → child task start; child task completion → parent task after join. Synchronization inside the group is implemented by the library.
5. `join` MUST wait for all child tasks; expected failures are written by the child task as an explicit `Result`/output; exceptions are caught at task boundaries and `join()` returns them aggregated as `FiberGroupError` (or rethrows per the library API); the group does not let exceptions cross the scheduler stack. All exceptions share the single `Exception` root and preserve their original dynamic type.
6. `cancel` is cooperative cancellation: it sets a cancellation signal without forcibly ending or unwinding the task; `join` still waits for tasks to end on their own; cancellation visibility/`CancellationToken` API is defined by the library.
7. Invariant breakage/assertions inside a task are handled as terminate; UB/runtime corruption is handled as abort; no unwinding, no catching; FiberGroup is not responsible for recovery.
8. FiberGroup cannot be created on the App construction path; all groups must join/finish before deinit.
9. If a group is destroyed while any child task remains unjoined, the library MUST terminate (silent detach is not allowed); concrete destruction/error APIs are defined by the library.
10. Nested FiberGroups are allowed; a child task can create its own group.
11. task-local slots are not inherited (child tasks start as null, S16.5.R02); concrete `spawn/join/cancel` signatures and group/channel combinations are defined by the library specification.

### S16.6.R02 `std.thread` entry

1. `std.thread.spawn(callable)` creates an OS thread (the thread body runs a root task bound to that thread, S16.6.R03); callable MUST be `sendable & (copyable | movable)`; movable is consumed/moved, copyable-only is copied; captures are by value and MUST NOT contain `ref`/`this`/raw/FFI borrows (S16.1.R06.4).
2. Returns `Thread<R>` (a class alias handle, build 920); `Thread` is not sendable/shareable; `join()` succeeds only once per object overall (joining again or joining after detach throws `InvalidOperationException`); `detach()` MAY be called explicitly (abandon join, thread continues running independently); `ThreadOptions{name, stack_size}` is supplied with `spawn` (`sync-api.md` §6).
3. `join()` returns `Result<R, JoinError>`: an uncaught `Exception` inside the thread is caught at the OS thread boundary and placed in the error; ordinary exceptions MUST NOT terminate the entire process.
4. `terminate`/`abort`/UB inside the thread body cannot be converted to `Result`; they are still handled per 14's fatal rules.
5. Creation failure throws `ThreadStartException` (`Exception`) and MUST NOT abort without a diagnostic.
6. When the last alias of `Thread` is released (RC→0) and it was not joined → detach (OS threads cannot be cancelled: the thread continues running, its result/exception is discarded, and the runtime releases the record when the thread exits); scope tools such as `FiberGroup` still terminate when destroyed unjoined (S16.6.R01.9).
7. Thread entry may use library synchronization tools such as `Arc<Mutex<T>>`/channels; `unsafe` unit variable access MUST be inside `unsafe`.
8. 0.1's `std.thread` does not support scoped threads that borrow stack values; when borrowing is needed, use `para`/FiberGroup or a future scoped API.

### S16.6.R03 Execution contexts, root tasks, and blocking contexts

1. **Execution context**: each context executing Mulan code has a stable, non-zero context id; tasks (fibers) and thread root contexts (root tasks) are allocated from the same id space (main's root task is id 1). The context id does not change as it migrates across carriers; the `shared class` gate's reentrancy owner, task-local, and diagnostics use this id. `std.thread.current_id()` returns the OS thread's `ThreadId`, not the context id.
2. **main**: in parallel builds, the process `main` runs inside the root task (id 1). This root task is a real task (can park/wake, has a context id), is bound to the main thread (carrier 0), and its stack is the main thread's OS stack; it does not migrate, does not participate in work stealing, cannot be joined, and does not expose a handle. Any blocking operation in main (`join`, channel, lock, `sleep`, etc.) parks the root task, and carrier 0 continues scheduling other tasks. `is_single_threaded` or builds without a task runtime have no root task; main is an ordinary OS thread.
3. **`std.thread`**: the OS thread created by `spawn` hosts a root task bound to that thread (not added to the carrier pool, not migrated/stolen); the thread body may call `para`/`FiberGroup` (their tasks are still executed by the global carrier pool) and all blocking APIs; when the thread body blocks, it parks that root task and the thread waits.
4. **FFI attach**: a C thread that enters Mulan via `std.runtime.attach_thread()` (0.2 API; 0.1 does not expose `std.runtime`) or an equivalent FFI attach obtains the same thread root context and may safely use `std.sync`/`std.channel`/`std.fiber` blocking APIs; external threads that have not attached calling APIs that require a context/synchronization are UB/diagnostics (16/17).
5. **Unified blocking**: all blocking primitives are implemented via runtime address wait (`muc_rt_wait32`/`muc_rt_wake32`, `runtime-abi.md` §8.3): if the current context is a task → park the task (without occupying a carrier); otherwise block the OS thread. Blocking behavior of `std.sync`/`std.channel`/`std.concurrent` is unified by this rule, not split by type into backends.
6. **Stack overflow**: when a managed task's stack is exhausted, the software stack check at Mulan function entries (`muc_task_stack_check`) throws a catchable `StackOverflowException` (`const class : Exception`); it can be caught by `try/catch`, and if uncaught is converted by the task/thread boundary into `JoinError`/`FiberGroupError` (build 961). A hardware guard page hit (a single frame too large via stack probe, C/FFI recursion, etc. paths that miss the software check) still aborts and prints `muc: task stack overflow (task N)` (S16.6.R03.6).

---

## 8. Deferred items (outside 0.1 scope, ruled 2026-12-24)

> 2026-12-24: all open items in this chapter have been ruled (Decision 162). The following are items explicitly
> deferred to 0.2+ or out of scope, and are no longer 0.1 open items. Concrete 0.1 APIs are in
> `spec/lib_spec/{atomic,sync,concurrent}-api.md` and `design_spec/runtime-abi.md` §8.3.
>
> 2026-12-26 (Decision 167): the concurrency runtime proceeds in two phases per
> `discuss/2026-12-26-concurrency-runtime-design.md`—Phase A lower-level mechanisms (wait primitive v2 timeouts/cancellation/`wait_many`,
> stack pool and on-demand commit, safepoint polling preemption,
> scheduling hot path, blocking offload pool, I/O reactor core), Phase B concurrency model interfaces (`Fiber<T>`/`Thread<T>`
> handles, `FiberGroup`, `select`, etc.). Items below under "not in 0.1" that belong to Phase A/B are taken over by that plan and are no longer
> ultimately out of scope (the runtime portion of A1 landed with build 910: timeouts/cancellation/`wait_many`/task-aware sleep).
>
> 2026-12-27: Phases A/B have wrapped up (build 910–933); items 2, 4, and 8 in this table are rewritten to match the current state; the remaining items are unchanged.
1. **task-local extension**: 0.1 provides only one opaque `byte*` slot per context (`std.fiber.task_local`/`set_task_local`/`TaskLocalScope`, build 923, decision 170, S16.5.R02); key-based/type-based task-local registries, destructor callbacks, and inheritance rules will be designed in 0.2 (OS TLS is not exposed).
2. **FiberGroup/Task extension**: the `Fiber<T>` handle, `select`/`select_timeout`, `Channel::receive_timeout`, and `Condvar::wait_timeout` were delivered with stage B (build 919–922, `sync-api.md` §7); `lock_timeout`/`token.wait` and access to FiberGroup's aggregated exception list are still not done, and will be designed uniformly with timers in 0.2.
3. **`Atomic<T>::wait`/`notify_*`**: not public in 0.1 (only runtime-internal wait/wake); to be evaluated with timers in 0.2 (including timeouts and 64-bit words); atomic enums, 16-byte atomics, non-lock-free targets, and `std.comptime` atomic capability queries are likewise outside the scope of 0.1 (`atomic-api.md` §8).
4. **I/O and scheduling**: the runtime kernel (timer queue, blocking offload pool, IOCP/epoll reactor, safepoint poll-based preemption) landed with stage A (build 910–925, `runtime-abi.md` §8.3); fiber-aware APIs of `std.io`/`std.net` and the library-layer integration of the reactor are for 0.2; signal-based asynchronous preemption is not done.
5. **Atomic mapping for weak memory targets, C11 atomics/FFI compatibility, reordering boundaries, fence optimization**: 0.1 verifies only the x86_64/AArch64 backends; capability tables for new targets are added per `target-info.md` §6.
6. **`shared class` extension**: weak references, `shared I`, `const shared class`, and the freestanding gate: none are done in 0.1 (decision 106 has deferred them; the 0.1 gate is provided only on host targets with atomic/wait support). `const_shareable` uses the conservative rule of 08 S08.3.R05 as the final determination for 0.1.
7. **Concurrent container extension**: `ConcurrentMap` closure-style entry/update API and snapshot iteration; `ConcurrentVector`/`ConcurrentDeque`; adaptive sharding: none are done in 0.1 (to be evaluated in 0.2; `concurrent-api.md` §6).
8. **`std.thread` extension**: scoped threads are not done in 0.1, a 0.2+ candidate; `ThreadOptions{name, stack_size}` has been delivered (build 920, `sync-api.md` §6).
9. **`Once` value storage (`OnceCell`/`Lazy`), `Condvar::wait_while`**: not done in 0.1, 0.2 candidates.
10. **`std.runtime` public API (explicit `Runtime`/`App`, `attach_thread`)**: not public in 0.1; parallel build initializes automatically before `main`; to be designed together with `std.net` in 0.2.
11. ~~**Catchable `StackOverflowException`**~~: implemented (build 961; software stack checks throw `StackOverflowException`, S16.6.R03.6; the hardware guard page path still aborts).
12. **Concurrency conformance and test matrix**: compiler diagnostic regressions for the rules, and the unsafe/FFI thread-creation and data-race responsibility-boundary cases in `design_spec/test-matrix.md`, are to be filled in per implementation stage (a test planning item, not a pending 0.1 design item).

---

## 9. Rationale (informative)

- "Safe concurrency" without compiler checking is merely a documentation promise; as long as safe code can share a mutable `class`/array with multiple tasks, a data race is UB and the safe promise collapses.
- Therefore the hard constraint of this chapter is: **the parallel safe subset MUST be statically checkable; patterns that cannot be checked fall under `unsafe`.**
- The specific mechanisms may be settled later, but "MUST be checked by the compiler" is frozen now.
- Non-atomic by default on a single thread is a performance goal; the compiler MUST reject known non-atomic cross-thread paths, otherwise the safe promise fails.
- Atomicity is determined by type/allocation: `Rc`/ordinary classes/arrays are non-atomic by default; `Arc` is explicitly atomic; `String`'s library owner is atomic under parallel build and MAY be lowered to non-atomic under single_thread build; the compiler only performs atomicity-elision optimization after proving safety.
- **Atomics and blocking synchronization are separate**: atomic primitives come from the CPU/LLVM, live in `std.atomic`, and do not depend on the OS/CRT; `std.sync` is built on `std.atomic`, but blocking goes through only one runtime address-wait primitive (`muc_rt_wait32`/`muc_rt_wake32`, futex protocol: task park and OS-thread futex/`WaitOnAddress` are unified into one). `Mutex`/`RwLock`/`Condvar`/`Once`/`Barrier`/`Semaphore`/`Channel`/concurrent containers are all Mulan library implementations (audited unsafe kernels), with no more C runtime written per primitive; freestanding has only `Atomic`/`SpinLock` and is not forced to bring in the OS.
- **`Atomic<T>` single generic + compile-time constant memory order**: naming by width (Rust/Java style) is a relic of limited language expressiveness; Mulan has `where` predicates, so one `Atomic<T>` type plus the two predicates `atomic_scalar`/`atomic_integer` is sufficient, and `0.1` provides only strong CAS, with `fetch_*` returning the old value. Making memory order a compile-time constant turns illegal combinations into compile errors rather than UB (C++ leaves misuse to UB, Rust relies on documentation/debug assertions).
- **main is the root task, not an ordinary OS thread**: when `carrier_count == 1`, if main blocked as an OS thread, the sole carrier would be blocked and the task it waits for could never run → deadlock. Therefore main's blocking MUST park the root task; the root task uses a real task object (context id 1, park/wake, unified task-local/gate) but reuses the main thread's OS stack (preserving the large stack) and is bound to carrier 0. `std.thread`/attach threads likewise host-bind their own root task (not participating in stealing), and the owner of the `shared class` gate uses the unified context id.
- **Fixed stacks + stack pool, no growable stacks**: copying stacks requires exact stack maps to fix up pointers (the Go route, conflicting with the C ABI/exception metadata); segmented stacks require frames on the heap (the Loom route, impossible with the native ABI); 0.1 keeps fixed stacks + guard pages + caching by size class; software entry checks throw `StackOverflowException` when the stack is exhausted (build 961), while hardware guard-page hits that outrun software checks still abort. Scheduling remains cooperative (signal-based preemption is costly).
- **Channel doubles as a queue, so no ConcurrentQueue/ConcurrentVector**: `Channel` already has blocking + `try_send`/`try_receive` + close, and a separate non-blocking queue is merely a subset of it (and 0.1 has no lock-free implementation anyway); `ConcurrentVector` has no irreplaceable use case in 0.1 (building an array in parallel uses a `para for` expression), so the budget goes to core primitives and the shared Map/Set/Stack.
- **Library-declared capability is not relaxed structural inference**: `ConcurrentMap`/`Set`/`Stack` internally hold non-`sendable` state (`T[]`/hash tables), accessed only while holding the lock (HB is established by the lock, audited unsafe kernels), and declare `sendable & shareable` externally; user types still follow structural inference, so compositions such as `Arc<Mutex<HashMap>>` remain illegal.
- **`shared class` is an opt-in ARC mechanism, not "declaring it makes it shareable"**: ARC only guarantees handle lifetime safety across tasks; field/method access capability is inferred from `shareable`/`const_shareable`. `const` is a view, not deep immutability, so `const T` across tasks MUST also pass the `const_shareable` check and cannot rely on ARC alone.
