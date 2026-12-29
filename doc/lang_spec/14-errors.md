# 14 Errors and Exceptions

Status: draft (single `Exception` root, decision 164; division of labor between Result/Option and exceptions, cross-task one-shot reference transfer (decision 108), const class exceptions (decision 109), exact catch matching/no exhaustiveness, exceptions immutable; `Error` reserved for Result value-error naming)
Depends: 00 Scope, 03 Aggregate, 07 Struct & value, 08 Class, 09 Interfaces, 10 Generics, 13 Memory, 16 Concurrency, 17 FFI/ABI
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S14.1.R01 ...

> This chapter defines expected failures (`Result`/`Option`), catchable exceptions (`Exception`), the abort/terminate boundary, and the interaction of exceptions with concurrency/FFI/initialization. The language provides only one exception root interface: `Exception`; `Error` is no longer the exception root and, by convention, is used for value error type names of `Result<T,E>`.

---

## 1. Scope

This chapter specifies:

- the division of labor between `Result`/`Option` and exceptions; `Error` as the convention for naming Result value errors;
- the single `Exception` root interface and catch matching;
- the semantics of `throw`/`try`/`catch`/`throw;`/`noexcept`;
- exception object lifetime, stack unwinding, and destructors;
- the specific subclasses of `Exception` thrown by runtime safety checks;
- exception rules for allocation failure, lifecycle hooks, cross-task, FFI, and unit-level state;
- uncaught exceptions and the terminate/abort boundary.

This chapter does not specify:

- the list of standard library concrete exception classes/Result error classes and message formats (StdLibSPEC);
- library conventions for cancellation/optional classification sub-interfaces (such as `SystemException`/`AppException`);
- the ABI layout of exception objects (implementation-defined, see 17 S17.2.R03 and `design_spec/runtime-abi.md` §7);
- the complete method set of `Result`/`Option` (StdLibSPEC).

---

## 2. Error classification

### S14.1.R01 Three kinds of failure

1. **Expected failure** (expected): I/O, parsing, validation, business rejection → `Result<T,E>` + `?`; `E` is any value type, named `*Error` by convention (such as `ParseError`, `JoinError`), not an exception root.
2. **Absence/optional** (absence): lookup miss, optional configuration → `Option<T>`.
3. **Exceptional** (exceptional): a failure that cannot be recovered as a value at the current layer → `throw`/`catch`; both system/runtime errors and application/business exceptions use `const class` types under the single root `Exception`.

The distinction between system/runtime and business exceptions is a semantic/library convention, not two mutually exclusive roots enforced by the compiler. When a distinction is needed, a library or application MAY define optional sub-interfaces such as `interface SystemException : Exception` and `interface AppException : Exception` and use them in catch; the language does not provide them, and catch does not become invalid for lack of them.

Expected failures MUST NOT all be turned into exceptions; nor MUST system/runtime errors be silently aborted.

4. **null is only a handle representation/state** (uninitialized/reset to null/weak underlying storage/C boundary/`as` pass-through); dereferencing null on a raw nullable class/interface/function/delegate throws `NullReferenceException` (`Exception`), which is a runtime error signal, not an absence API. Library/language built-in APIs that express absence/optionality always return `Option<T>` (StdLibSPEC constraint).
5. **`Option<T>` uses null as the niche representation of `None` for nullable types T**: nullable types are defined in 02 S02.3.R08.2 — class/interface handle (including `dynamic I`), function pointer/function value, delegate, dynamic array `T[]`, raw pointer `T*`. `None` = null, and the x of `Some(x)` is non-null; `sizeof(Option<T>) == sizeof(T)` (no extra tag; multi-word representations such as `dynamic I`/delegate are determined by the first word of their null representation). `Some(null)` is forbidden: a construction with a statically known null is a compile error, and a dynamic null throws `NullReferenceException` at the construction point (if the niche encoding makes `Some(null)` unrepresentable, no runtime check is needed).

### S14.1.R02 Exception root (the single `Exception`)

```mu
interface Exception {}    // single exception root; both system errors and business exceptions can implement it
```

1. `Exception` is the language's only pre-provided exception root interface, `open`; the language provides no `Error` exception root, `Throwable`, or common parent interface.
2. A concrete exception MUST be a **`const class`** (11 S11.4.R03) and directly implement `Exception` (or implement it through a sub-interface). 0.1 does not support class inheritance; cross-task exception propagation is described in S14.6.R01.8 and 16. Compiler-provided built-in exception classes such as `IndexException` are all `const class` and implement `Exception`.
3. An exception object is **immutable** after construction: `const class` guarantees that public instance fields are `const` and that instance fields are read-only after construction (including private fields and objects of the same class obtained through `ref`/parameters), and public methods are all `const`; constructors/destructors/lifecycle hooks MAY write `this` per S11.4.R03. An exception object is an ordinary class (not a `shared class`) and uses non-atomic RC; `const class` is 0.1's condition for exception immutability and does not separately require "all fields to be declared const one by one".
4. When a `const class` implements `Exception`, it MAY also implement other user interfaces (including user-defined classification interfaces); the language has no "MUST NOT implement both Error and Exception" dual-root rule, and there is no pre-provided `Error` interface to implement.
5. Writing `catch (Throwable)` in source, or `throw`ing a class that does not implement `Exception`, is a compile error (`Throwable` itself is not a built-in type either). There is no language-provided `catch (...)`. 
6. `Exception` is the language's pre-provided root interface; concrete exception classes are defined by the standard library/users. Shared diagnostic APIs such as `message`/`cause`/`source_location` can be implemented by concrete exceptions, composed by concrete exceptions, or declared by a library-convention sub-interface; no other catchable common parent interface is introduced. Optional classification sub-interfaces (such as `SystemException`/`AppException`) are ordinary user/library interfaces that inherit `Exception`, with the same catch rules as other interfaces.
7. `Exception` itself cannot be instantiated.
8. Exception metadata (`source_location`/stack trace) is defined by StdLibSPEC; by default it is not captured automatically, but is an explicit opt-in/library capability, avoiding a per-frame capture cost on every throw. If it is a field of the exception object, it MUST be `const` and provided by constructor parameters/default member initializers; the runtime MUST NOT write the exception object at throw/catch (the object is immutable).

### S14.1.R03 catch semantics

1. `catch (C e)`: matches when the dynamic type is exactly class `C`, binding a class handle; there are no class subclasses. `C` MUST implement `Exception`.
2. `catch (I e)`: matches when the dynamic type implements interface `I`, binding a `dynamic I` value; `I` can be `Exception`, a sub-interface of it, or another interface that the exception class also implements. The interface target MUST be potentially implemented by some legal exception branch, otherwise an unreachable diagnostic is issued.
3. `catch (Exception e)` matches all legal exceptions (all system/runtime exceptions and user business exceptions); there are no sibling roots that need to be caught separately anymore. When only handling a specific class or sub-interface, catch the more specific type.
4. **`catch (Throwable)` is not provided, and neither is `catch (...)`**; `catch` MUST bind an explicit class/interface type. Writing `catch (...)` is a compile error (`E_CATCH_ALL_REMOVED`); `Throwable` is not pre-provided, and `catch (Throwable)` is diagnosed as an unknown type.
5. catch clauses are matched in written order; the catch variable is valid within its block; the exception object reference is released at the end of the block.
6. The catch target MUST be a class or interface; a class target MUST implement `Exception`, and an interface target MUST be a possible implementer of exceptions; otherwise it is a compile error/unreachable diagnostic. The built-in `Error` is no longer a special catch target.
7. A class implementing multiple interfaces (for example multiple user classifications) is not a type error; only `Exception` is the necessary condition for being throwable.
8. catch does not change the dynamic type of the exception object; no slicing is done; the catch binding does not copy the object.
9. **No exhaustiveness check**: there is no requirement to cover all exception types; the compiler checks specific → general order, unreachability/duplication, and that `throw;` appears only inside catch. Boundaries SHOULD translate/record with `catch (Exception)` or be `noexcept`, see S14.5.
10. Any more specific class/interface catch after `catch (Exception)` is unreachable; `catch (I)` after `catch (C)` (where C implements I) is unreachable. Overlap between interfaces is determined by the interface matching rules in 09; covering all concrete exceptions is not required.

### S14.1.R04 throw/rethrow

1. `throw expr;`: `expr` MUST be a `const class` handle (including a `const` view) or `dynamic I`; the dynamic type MUST be a `const class` implementing `Exception`. Cross-task throw/rethrow is handled as a one-shot reference transfer per S14.6.R01.8.
   - When the static type is a concrete const class handle, legality MUST be checked at compile time; not implementing `Exception` reports `E_THROW_NOT_THROWABLE`, and a non-`const class` reports `E_THROWABLE_NOT_CONST`;
   - When the static type is `dynamic I`, the compiler cannot prove the dynamic type; at run time, the dynamic type is checked at the `throw` point to be a legal const `Exception` implementation; failure throws `TypeCastException` (`Exception`); non-throwable/non-const objects MUST NOT be pushed into the exception mechanism.
2. Writing the `null` literal directly in `throw null;` is a compile error (`E_THROW_NULL`); a nullable class/interface value that evaluates to null dynamically throws `NullReferenceException` (`Exception`) at the `throw` point and MUST NOT terminate.
3. An empty interface value/empty class handle cannot be a legal exception object; the runtime check rejects it.
4. `throw;`: allowed only inside a catch block, rethrows the current exception; preserves the same object/dynamic type and does not copy.
5. An exception thrown during evaluation/construction of `throw` propagates as an ordinary exception.
6. An exception MUST NOT escape from a `noexcept` function/destructor; escape → terminate.
7. The runtime holds a reference to the exception object; it stays alive during catch/rethrow and is released by RC after leaving catch. The catch binding does not copy the object; only when the catch variable escapes is it retained. Across tasks, the exception object's payload reference together with the descriptor is transferred as one reference to the joining party at the task boundary (S14.6.R01.8); the original task MUST NOT access that payload after the boundary; the implementation may complete its own retain/release within the boundary, but MUST NOT carry the reference out of the boundary.

---

## 3. Syntax

### S14.2.R01 try/catch

```mu
try {
    ...
} catch (MyAppException e) {
    ...
} catch (Exception e) {
    ...
}
```

1. `try` MUST have at least one `catch`; no `finally` is provided; cleanup uses RAII/destructors.
2. catch order MUST be specific to general; unreachable/duplicate catches SHOULD be diagnosed (for example `catch (Exception)` before `catch (MyException)`, or `catch (I)` after a concrete class catch that implements I).
3. `catch (...)` is not provided; to catch all exceptions write `catch (Exception e)`. When only business exceptions need handling, the library SHOULD define and catch a sub-interface such as `AppException`; `catch (Exception)` catches both system runtime exceptions and business exceptions.
4. Inside a catch block, `throw;` is allowed; `throw new OtherException(...)` is also allowed.
5. `try`/`catch` are statements; they do not produce a value.
6. **catch is a filter, not a total function**: there is no requirement to cover all exception types; only intercept what can be handled, and let the rest continue propagating to a boundary that can handle it or to top-level terminate.
7. **Do not use catch for cleanup**: cleanup uses RAII/destructors; exception unwinding cleanup runs destructors directly and does not enter user catch.
8. **catch-rethrow is only for** logging/metrics/boundary translation; pure forwarding is an anti-pattern. Expected failures use `Result`, not exceptions + catch-rethrow as control flow.
9. **Boundaries MUST handle exceptions explicitly**: C ABI/callbacks, task boundaries, App init/cleanup, top level; `catch (Exception)` translates/records and then returns/rethrows, or `noexcept` terminates; exceptions MUST NOT be silently swallowed.
10. `catch (C e)` matches an exact class (no class inheritance); `catch (I e)` matches implementers; `catch (Exception e)` is the root catch for all exceptions, not the only required form.

### S14.2.R02 noexcept

1. `noexcept` may modify functions/methods/lifecycle hooks; the syntax for function types/delegates/lambdas is in 06. `noexcept(expr)` is not provided.
2. An exception escaping a `noexcept` function → terminate (diagnostic).
3. Destructors are **implicitly noexcept**; users cannot declare throwing destructors.
4. `noexcept` is part of the function type; function values/interface methods need to match (06/09).
5. `throw`/`catch` themselves may be used inside `noexcept` functions; as long as exceptions do not escape.

---

## 4. Runtime errors

### S14.3.R01 Safety checks throw `Exception`

1. The following failures in safe code throw built-in `Exception` subclasses rather than abort:
   - array index out of bounds → `IndexException`;
   - map missing key → `KeyException`;
   - null class/interface dereference → `NullReferenceException`;
   - integer division by zero, `MIN / -1`, and signed overflow/illegal shift when overflow checks are enabled → `ArithmeticException`;
   - `as`/dynamic type check failure → `TypeCastException`;
   - explicit checked API failure (if the API chooses exceptions);
   - runtime resource limits (such as task limit) are handled by concrete built-in/library `Exception` classes.
2. These exceptions are ordinary `Exception` implementations and can be explicitly caught by concrete classes such as `catch (IndexException)` or by `catch (Exception)`; there is no longer a sibling-root rule where "only `catch (Error)` can catch it, and `catch (Exception)` does not catch it". Normal business code usually does not catch all Exception; it catches only the concrete exception classes it can recover from.
3. What release builds disable is overflow/illegal-shift checks (semantics become wrapping/masking), not the safety guarantee; wrapping MUST NOT be treated as UB. Checks such as array/null/division-by-zero are not disabled by build mode.
4. `IndexException` / `KeyException` / `NullReferenceException` / `ArithmeticException` / `TypeCastException` / `OutOfMemoryException` / `ThreadStartException` / `InvalidOperationException` / `BorrowConflictException` / `StackOverflowException` are 0.1 built-in exception class names; they are all `const class` and implement `Exception`. `StackOverflowException` is thrown by the entry software check of the managed task stack when the stack is exhausted (build 961) and can be caught by `try/catch`. `BorrowConflictException` indicates a conflict between an active borrow guard of a layout-mutable container and **structural modification** (reallocation/slot destruction or move/insertion or removal); reading/writing element values is shallow aliasing and does not throw this exception; details of messages/additional fields are defined by StdLibSPEC. The old name `WeakExpiredError` has been removed: weak reference upgrade failure is a normal absence and always goes through `Option`, not throwing an exception (S08.3.R02, 06 S06.4.R03); the language provides no built-in name `WeakExpiredException`.
5. A user `std.debug.assert` failure throws `AssertionException` (a `const class : Exception` implemented by `std.debug`, catchable, does not abort); runtime internal invariant corruption/UB/runtime corruption → terminate/abort (S14.5.R01); ordinary exceptions MUST NOT be used to mask UB (see `appendix/ub.md`).

### S14.3.R02 Allocation failure

1. Failure of Mulan allocator (`mu_*`, `new`, Box/Vector, RC/String allocation) throws `OutOfMemoryException` (implementing `Exception`) and MUST NOT abort without diagnosis.
2. C allocators (`cstd.malloc`, etc.) remain able to return null; C APIs do not throw Mulan exceptions.
3. Allocation failure inside `noexcept` functions, destructors, or during stack unwinding → terminate (MUST NOT throw again during unwinding).
4. Construction of the allocation failure exception MUST NOT allocate again; the runtime MUST use pre-allocated/static exception objects or an equivalent mechanism.
5. Low-level allocation APIs that need "failure rather than exception" are provided by the library (for example a `try_alloc` returning null); the language does not force all library APIs to throw.

---

## 5. Lifetime and exception safety

### S14.4.R01 Destructors and unwinding

1. Stack unwinding runs destructors for local variables/fields in reverse scope order; class RC release follows 08.
2. Destructors are implicitly `noexcept`; an exception escaping from a destructor → terminate.
3. Constructor throws: already-constructed fields are destroyed in reverse order; the object itself is incomplete and the user destructor is not called.
4. copy/move ctor/assign may throw; containers/generics MUST provide basic exception safety, and documented strong guarantees are declared separately.
5. Move hooks may throw; containers may use `noexcept` move or copy fallback; specific container policies are defined by StdLibSPEC.
6. Manual lifecycle hooks (07 S07.2.R05) no longer require being "infallible"; destructors MUST still be noexcept.

### S14.4.R02 Exception safety levels

1. **nothrow**: promises not to throw (destructors/`noexcept`).
2. **strong**: on failure the object retains its original value (documented operations).
3. **basic**: on failure the object is valid but its value is unspecified; MUST NOT leak/double-free.
4. Container operations without a declared strong guarantee provide at least basic; specific APIs are marked in StdLibSPEC.

---

## 6. terminate / abort

### S14.5.R01 Reserved termination paths

1. **terminate**: a language-level fatal event, used for paths that cannot safely continue:
   - an exception escaping a `noexcept` function;
   - a destructor throwing an exception;
   - an exception crossing an untranslated C ABI;
   - an unhandled task/fiber boundary that cannot be aggregated;
   - runtime internal invariant corruption;
   - the terminate handler itself failing.
   terminate may run a handler/record diagnostics, but the handler MUST NOT return; the default action is usually abort; it cannot be caught by ordinary `catch`, and stack unwinding/destructors/cleanup are not guaranteed.
2. **abort**: a process-level immediate termination action, used when the program cannot manage itself:
   - UB/unsafe contract violation;
   - double free/use-after-free/double destroy;
   - stack overflow, hardware fault, illegal instruction;
   - runtime metadata corruption (RC count underflow/borrow flag corruption, etc.);
   - OOM with emergency memory unavailable;
   - external C abort/signal/SEH/longjmp;
   - explicit unsafe abort.
   abort does not unwind, does not run destructors, does not clean up, and does not run the terminate handler.
3. Runtime safety checks (out-of-bounds/null/division-by-zero/type/borrow conflict, etc.) throw concrete `Exception`s and MUST NOT abort.
4. `std.debug.assert` is an always-on builtin that automatically attaches the call-site file/line; failure throws `AssertionException` (`Exception`, catchable by `catch (Exception)` or a concrete class, does not abort); `debug_assert` is a narrow builtin of std.debug: debug check only; in release the call/arguments/default message are not evaluated at all; argument side effects are the user's responsibility, and the compiler does neither purity/side-effect checks nor reports errors; failure of `assert`/`debug_assert` inside `noexcept`/destructors causing an exception escape terminates per the ordinary exception escape rule; runtime internal invariant corruption/UB goes through the terminate/abort of S14.5.R01.
5. An uncaught `Exception` reaching the top level: the startup boundary records diagnostics (at least the exception's dynamic type; runtime checks carry context messages such as index/length/operation, and if the exception class has a readable `message` it is output as well), runs the specified cleanup, and returns a non-zero exit code; if there is no recoverable boundary, it terminates. It MUST NOT be silently swallowed.
6. `catch (Exception)` does not catch terminate/abort; they are not exception objects.

---

## 7. Cross-task / thread

### S14.6.R01 task boundaries
1. Exceptions thrown by a `para` section / `FiberGroup.spawn` are caught at the task boundary; a task MUST NOT let an exception cross the scheduler stack.
2. At `para` join:
   - if there is exactly one exception, rethrow it with its original dynamic type;
   - if there are multiple, rethrow the first in section/input order (a deterministic order); sections SHOULD catch the errors they need themselves.
   `FiberGroup.join()` returns `FiberGroupError`, aggregating subtask exceptions/expected errors, and does not rethrow directly to the caller. Exception-record reference handoff is covered in item 8.
3. All exception rethrows preserve the original dynamic type and object; all exceptions come from the single `Exception` root, and the old twin-sibling split is no longer retained.
4. Expected failures can still use explicit `Result` outputs/channels; exceptions do not replace `Result`.
5. `para`/FiberGroup tasks MUST NOT be detached; 0.1 provides no safe `std.thread` detach; destroying an unjoined `Thread` → terminate (diagnostic), and it MUST NOT silently run in the background.
6. The `std.thread` entry point only accepts `sendable` values/closures; `join()` returns `Result<R, JoinError>`; an uncaught `Exception` inside a thread is caught at the OS thread boundary and returned as an error, and MUST NOT terminate the whole process; creation failure throws `ThreadStartException`/returns `Result`. Exception-record handoff at the thread boundary is as in item 8.
7. Cancellation is not an exception; exceptions thrown during cancellation are handled per the rules above; fatal paths that cannot continue terminate, and UB/runtime corruption aborts.
8. **Cross-task handoff is a one-time reference transfer**: when the task boundary catches an exception, it transfers the exception object as a single reference into the join result; after the boundary the original task MUST NOT access that exception object again; the joiner becomes the sole holder in the parent task and rethrows. The transfer is completed by the task → guaranteed visible by the join HB edge (16 S16.3.R02.11); atomic RC is not required, nor does this change the `sendable` predicate of the exception payload. The payload's field types are not required to be `sendable`; field objects' lifetimes transfer with the payload as a whole, and the capture/spawn rules of 16 S16.1.R06 and the channel rules of S16.4 guarantee that the same object will not be handed to other tasks through source-level entry points again. `FiberGroupError`/`JoinError` hold aggregated exception records and release them on their own destruction; they are not `sendable` and MUST NOT be handed to other tasks through capture/spawn/channel.

### S14.6.R02 Unit-level state, initialization/cleanup and App initialization

1. Unit top-level state is split into three categories (15 S15.3.R04, S15.7): simple unit `const` (compile-time manifest constant), complex unit `const` (read-only object initialized at runtime), and explicit `unsafe` unit variables (bare declaration zero-initialized POD, or runtime-initialized object with an explicit initializer); there MUST NOT be any other implicitly runtime-initialized non-const top-level variables.
2. Initializers of runtime-initialized unit objects (complex unit `const` and `unsafe` unit variables with initializers) run in the startup sequence (before `main`, single-threaded); an uncaught `Exception` from an initializer is diagnosed at the startup boundary, already-initialized units are cleaned up in reverse order (partial state of the currently failing unit is not guaranteed to be cleaned up), and the process exits non-zero. The initialization path MUST NOT create threads/tasks/`para` (15 S15.7.R01).
3. On normal exit, initialized runtime-initialized unit objects are cleaned up in reverse order (reverse unit initialization order, reverse declaration order within a unit); cleanup MUST be noexcept, and an exception during cleanup → terminate; `abort`/`_exit`/UB do not clean up (15 S15.7.R01).
4. Process-level mutable state is recommended to be created by `main` as an App/Context; construction/`init` failure propagates as an ordinary `Exception`, is recorded at the startup boundary and returns a non-zero exit code.
5. A bare-declared `unsafe` unit variable is zero-initialized; its resources are managed by explicit `main`/unsafe code, access is inside `unsafe`, and it does not participate in automatic init/cleanup. An `unsafe` unit variable with a runtime initializer is constructed/cleaned up by the compiler per 15 S15.7.R01; access is likewise inside `unsafe`.
6. Construction/destruction of C/CRT/C++ static objects and initialization/cleanup of runtime-initialized unit objects are in the same LIFO order (15 S15.7.R01.5); exceptions MUST NOT cross the C ABI.
7. App/Context `deinit`/destruction MUST be noexcept; an exception during cleanup → terminate.

---

## 8. FFI / ABI

### S14.7.R01 C ABI boundary

1. Exceptions MUST NOT cross `extern "C"`/C callback boundaries; a boundary function MUST `catch (Exception)` (translate to an error code/termination) or be declared `noexcept`, otherwise terminate. Catching the two roots separately is no longer required.
2. C ABI errors use error codes/error structs; `Exception`/`Result` MUST NOT be passed directly to C.
3. Mulan internal exceptions use the target platform's C++ ABI (Itanium/MSVC) unwind tables; the specific ABI layout is defined by 17.
4. Whether external C++ exceptions can be caught by Mulan is implementation-defined; 0.1 only guarantees Mulan-to-Mulan exceptions; cross-language exceptions MUST go through explicit wrapping/error codes.
5. A freestanding target that does not support unwind MUST explicitly disable exceptions (compile error) or provide a platform-equivalent implementation; it MUST NOT silently change semantics.

---

## 9. Examples

```mu
const class MyException : Exception {
public:
    const String msg;
    MyException(String m) : msg(move m) { }
}

void may_fail(int x) {
    if x < 0 { throw new MyException("negative"); }
}

try {
    may_fail(-1);
} catch (MyException e) {
    // exact MyException
} catch (Exception e) {
    // any other exception (runtime or application)
}
```

```mu
// Expected failure stays Result; E uses the *Error naming convention.
struct ParseError { public int offset; }
Result<int, ParseError> parse(String s) { ... }

// Runtime safety failure throws an Exception subclass, catchable if desired
try {
    int v = arr[i];   // IndexException on failure
} catch (IndexException e) {
    ...
} catch (Exception e) {
    ...
}
```

---

## 10. Rationale (informative)

- **catch is a filter**: the value of the exception mechanism is "errors automatically propagate across the stack, and callers only handle what they can handle"; forcing exhaustive catch turns every intermediate layer into an error classifier, the same disease as `Result` polluting intermediate signatures.
- **catch-rethrow cost**: `throw;` does not copy the object, but adds one handler search/two-phase unwind; Mulan exceptions are class handles, and catch binding also involves retain/release. Cleanup via RAII's exception-unwind cleanup path is cheaper and covers all exit paths.
- **Single Exception root**: the mechanism and value model only have two kinds: `Result` value errors (`*Error`) and `Exception` thrown objects. The distinction between system/runtime and application exceptions can be expressed by optional sub-interfaces such as `SystemException`/`AppException`; `catch (Exception)` catches both categories, so libraries needing application isolation must define and catch their own sub-interfaces rather than rely on a language-level twin root.
- **Exceptions are immutable**: a concrete exception MUST be a `const class` (11 S11.4.R03); after construction fields are read-only, public methods are const, and other instances of the same class cannot modify it through parameters either. Exception objects use non-atomic RC; same-task propagation needs no atomic RC; cross-task is guaranteed by the task boundary's one-time reference transfer + join HB, with no shared exception records (decision 108/109).
- **No stack trace by default**: per-frame capture can be an order of magnitude more expensive than the exception object itself; `source_location` is cheap enough, and stack trace is explicit opt-in.
- **sealed is not used for catch**: sealed serves `match` exhaustiveness; partial handling in catch is by design, not a defect.

---

## 11. Open questions

1. Per-target details of the exception ABI (Itanium/MSVC/freestanding, DSO boundaries, unwind tables) are frozen by 17; the language semantics do not change.
2. StdLibSPEC conventions for optional classification sub-interfaces (e.g. `SystemException`/`AppException`); user exceptions are not forced to implement any classification sub-interface.
3. The FiberGroup multi-exception aggregation API is defined by StdLibSPEC; `join()` aggregates as `FiberGroupError`, and all exceptions share the Exception root.
4. Interoperability boundary for external C++ exceptions (only Mulan-to-Mulan is guaranteed).
5. The standard API for `source_location` / optional stack trace is defined by StdLibSPEC; the language only specifies that capture is off by default.
6. Whether the suppressible warning for catch-only-rethrow is on by default (a style diagnostic, does not affect semantics).
