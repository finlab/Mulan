# 17 FFI / ABI

Status: draft (draft for C ABI/layout/exception boundary; class has no inheritance layout/descriptor/sealed interface metadata; per-platform exception ABI and DSO details to be frozen in 17)
Depends: 00 Scope, 02 Types, 03 Aggregate, 07 Struct & value, 08 Class, 09 Interfaces, 10 Generics, 13 Memory, 14 Errors, 15 Modules, 16 Concurrency
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S17.1.R01 ...

> This chapter defines `extern`/`export`, C ABI layout, function pointers/callbacks, exception boundaries, ownership/allocators, C threads, and ABI stability.

---

## 1. Scope

This chapter specifies:

- C ABI types/layout/calling conventions;
- the visible surface of `extern` imports and `export` exports;
- function pointers, C callbacks, variadic functions;
- Mulan internal use of the C++ exception ABI and the C boundary;
- FFI ownership, allocator families, unsafe boundaries;
- the relationship between C threads/external runtimes and Mulan tasks;
- ABI version/precompiled module constraints.

This chapter does not specify:

- the internal layout of class/interface/RC/String (implementation-defined, not C ABI);
- concrete C headers/StdLib binding APIs (StdLibSPEC);
- interoperation with external C++ classes/templates/exceptions (0.1 only uses explicit C wrappers).

---

## 2. C ABI surface

### S17.1.R01 `extern` imports

1. `extern` declarations link according to the **C ABI**: exact C symbol name, platform default C calling convention, no name mangling.
2. `extern` MUST NOT participate in overload resolution; MUST NOT use generics/default arguments/`ref`/`const ref`/`move`/delegate/closure.
3. `extern` parameter/return types MUST satisfy this chapter's C-compatible types; otherwise it is a compile error.
4. Calling an `extern` function/reading an `extern` variable is always **unsafe**; pointer, length, and ownership of arguments are governed by the C contract (violation is ub.md UB-09).
5. `extern` variables are external storage; taking an address to form a pointer is safe; reading/writing/dereferencing is unsafe (00), and they do not participate in Mulan RC/initialization/cleanup.
6. `extern` variadics (C varargs) are only allowed in `extern` declarations; calling them is unsafe; Mulan does not perform C varargs type checking.

### S17.1.R02 `export` exports

1. `export` functions/variables are exported according to the C ABI: exact symbol name, platform C calling convention, no mangling, no overloading.
2. `export` function parameter/return types MUST be C-compatible; MUST NOT export class/interface/`dynamic I`/Result/Option/Exception/String/`T[]`/`Elements<T>`/RC/wrapper.
3. Static methods do not participate in `export`; when a C ABI export is needed, write a free function wrapping the static method.
4. An `export` function MUST NOT let a Mulan exception cross the C ABI: the function body MUST `catch (Exception)` and translate it to a C error code/error struct, or declare `noexcept`; escape → terminate.
5. An `export` function can be called by C and also by Mulan; calls from Mulan are still treated as a C ABI/unsafe boundary for pointer arguments.
6. `export` variables are C ABI storage; they do not participate in Mulan unit runtime initialization/cleanup order (MUST NOT rely on Mulan RC/complex unit const/initialization order of `unsafe` unit variables with initializers); initialization across C is governed by the C contract.
7. The visibility/symbol table rules for `export` are defined by the linker/platform; 0.1 does not guarantee C++ name mangling/exception ABI compatibility across compiler versions, only C ABI layout.

### S17.1.R03 C-compatible types
1. Allowed:
   - scalars (C mapping see 02/this section);
   - `T*` / `void*` (C pointers; unsafe);
   - fixed arrays `T[N]`, nested static arrays `T[2][4]` (C layout; pass using `as T*` or `as T[N]*`);
   - C-compatible `struct`/`union`/`enum`;
   - C function pointers (no captures).
2. Disallowed:
   - `class`/interface/`dynamic I`;
   - `String`/`T[]`/dynamic multi-dimensional arrays/`Box`/`Rc`/`Arc`/`Weak`/`WeakArc`;
   - `Elements<T>` (read-only borrowed view, cannot be passed across the C ABI);
   - `Result`/`Option`/`Exception`/`variant`;
   - delegate/closure/function values;
   - zero-sized types (struct/union/array with `sizeof(T) == 0`, and types recursively containing zero-sized fields/elements) passed by value as parameters, return values, or extern variables; `T*` is allowed (00 Decision 107);
   - struct/union containing any of the above fields (recursively disallowed).
3. Strings across C use `c"..."`/`cstr`/`byte*` + length; MUST NOT pass Mulan `String`.
4. Dynamic sequences across C use `T* + isize` or C's own struct; MUST NOT pass `T[]`.
5. Errors across C use error codes/C error structs; MUST NOT pass `Result`/Exception.

---

## 3. Layout

### S17.2.R01 struct/union/enum

1. C-compatible `struct`: fields in declaration order, natural alignment, C padding; methods/constructors/destructors do not change the layout, but types with manual lifecycle hooks are not POD and MUST NOT cross the C ABI.
2. C-compatible `union`: all members at offset 0, `sizeof` = max member size rounded up to max alignment; members MUST be POD; types with cleanup/RC are disallowed.
3. C-compatible `enum`: underlying type is `int` or the integer type explicitly specified by `enum E : T`; enum constants are integers; MUST NOT use a payload-carrying variant as a C enum.
4. The layout, target, `N` constraints, and `packed_safe(T)` field restrictions of `packed`/`align(N)` follow 02 S02.6; `packed` has no internal/trailing padding, `align(N)` raises the overall alignment; bit-fields are not allowed; the unaligned access/address-taking/`ref` boundary of `packed` fields follows 02 S02.6.R03.
5. A C ABI struct MUST NOT contain `class`/interface/`String`/`T[]`/dynamic array/`variant`/RC/wrapper/`Result`/Exception fields (recursively); it also MUST NOT recursively contain zero-sized fields/elements (00 Decision 107).
6. The C ABI layout of a `struct` is its field layout; methods/interface implementations do not produce C symbols/vtables.
7. `sizeof`/`alignof`/`offsetof` MUST reflect the actual C layout; cross-language tests are provided by 19/toolchain.
8. `const` does not change layout/ABI; `packed`/`align` do not change field semantics, only layout constraints.
9. ABI coercion of aggregates passed by value (≤8 bytes as an integer of the same size, larger by reference/`sret`) also applies to **variadic
   arguments**; scalar variadic arguments still follow default promotion (`float`→`double`, small integers promoted).
10. **`promote` has no effect on the ABI** (03 S03.2.R03): promote only adds call/access surface, does not change layout,
    `sizeof`/`alignof`/`offsetof`, produces no exported symbols, vtable, or itable, and does not change `has_default`/
    aggregate initialization/constructor initializer lists; promoted members do not enter the C ABI. A wrapper whose fields are all C ABI-compatible types
    is still C ABI-compatible whether or not `promote` is added; promoted members (the fields' own methods/fields) do not by themselves constitute
    the wrapper's C ABI surface.

### S17.2.R02 Scalar mapping

1. `bool` ↔ C `_Bool`/`stdbool.h bool`: 1 byte, 0/1; Windows `BOOL` uses `c_int`.
2. `char` ↔ `c_char` (signed char); `byte` ↔ `c_ubyte`/`uint8_t`.
3. `usize` ↔ `c_size`; `isize` ↔ `c_ptrdiff`; pointer width follows the target.
4. Fixed-width integers map to the target C types; `long` is always 64-bit, C `long` differences are handled by cstd.
5. Floating point follows the target C `float`/`double`; NaN/rounding follow IEEE-754.
6. Enums map by the width/signedness of the underlying integer type: default `int` corresponds to C `int`; `enum E : T` corresponds to a C integer type of the same width and signedness as `T` (e.g. `byte` ↔ `uint8_t`). The C-side declaration MUST use the matching integer type (or an `enum` consistent with the target C ABI); variadic arguments follow C default promotion (promoted to `int` when the underlying type is smaller than `int`).
7. `T*`/`void*` are ABI-compatible with C pointers; `T*` carries no length/ownership/RC.
8. Pointer provenance/aliasing/alignment follow C/LLVM; Mulan safe code verifies through safe wrappers.

### S17.2.R03 Mulan class layout (not C ABI)

1. class/interface/itable/descriptor layout is the **Mulan internal ABI**, not the C ABI, and is not promised stable across compiler versions; see `design_spec/runtime-abi.md` §14 for the internal layout design.
2. 0.1 does not support class inheritance: no base subobject, base descriptor, vtable inheritance, or class upcast/downcast.
3. class methods dispatch statically; interface itables dispatch via the `dynamic I` view; there are no virtual method tables.
4. The interface itable is produced by this class's conformance; default methods follow 09; a `dynamic I` value is still an object pointer + `(C,I)` dispatch table (internal layout see `design_spec/runtime-abi.md` §14).
5. class matching for `is`/`as` is exact-type matching; interface matching follows the itable; there is no base descriptor chain.
6. `sealed`/`open` are only used for interface family boundaries; classes have no final/sealed/open/protected modifiers.
7. Construction/destruction is driven by the descriptor's destroy/ctor metadata; there is no base-class construction/destruction chain.
8. Exception objects (immutable) have no gate; a `shared class` has a null gate when it has no `lock`, and allocates the gate on first entry when it has `lock`; the atomic RC/gate semantics of `shared class` see 08 S08.3.R04.
9. The above layouts MUST NOT be passed across the C ABI; the C side can only use an opaque `void*` + lifetime protocol, and both sides MUST use the same Mulan runtime/ABI.

### S17.3.R01 Function pointers and callbacks

1. A C ABI function pointer type can only represent a capture-free `extern`/`export` signature, with only by-value parameters (MUST NOT carry `ref`/`const ref`/`move` modes); it MUST NOT represent a delegate/closure/method value.
2. Function pointers can be null; calling a null/mismatched signature is UB/unsafe contract violation (ub.md UB-15).
3. Userdata passed to a C callback is `void*`; the Mulan side MUST convert it using unsafe and guarantee its lifetime.
4. A C callback MUST NOT let a Mulan exception escape; the boundary MUST `catch (Exception)` and translate it to an error return, or terminate.
5. A C callback can be invoked on any C thread; it MUST NOT assume a Mulan task/task-local context; see S17.6.
6. An `export` function can be a C callback target; its signature MUST be C-compatible.
7. A variadic function can only be declared via `extern`; the C calling convention/target ABI is defined by the platform; Mulan does not do varargs overloading/generics.
8. A function pointer type pointing to an `extern`/`export` function is a **C ABI function pointer** (unsafe): indirect calls require
   `unsafe`, and pass arguments according to S17.2's aggregate coercion (including variadic arguments); safe function pointers to ordinary Mulan functions/callbacks
   keep the Mulan ABI and do not do C coercion.

---

## 5. Exceptions / ABI

### S17.4.R01 Mulan internal exception ABI

1. Mulan-to-Mulan exceptions use the **target platform's native EH** (Itanium or MSVC); **no custom unwinder, and SjLj is not the default**. Implementation mechanisms such as wrappers/landing pads/per-platform matrices see `design_spec/runtime-abi.md` §15 and `design_spec/target-info.md` §5.
2. Mulan catch does not depend on C++ RTTI/class inheritance: matching is by Mulan exception type (Exception branch, class/interface matching).
3. Exceptions propagate only within the **same exception ABI/runtime**; DSO boundaries MUST use a compatible EH ABI, otherwise the boundary catches/terminates or uses C error codes.
4. An exception escaping a `noexcept` function/destructor → terminate; an exception escaping the C ABI boundary → terminate.
5. hardware/SEH exceptions (access violation, etc.) do not automatically become Mulan `Exception`; safe checks use Mulan's checked `Exception`, while UB/hardware exceptions still terminate/abort.
6. For freestanding/no-unwind targets: exceptions MUST be disabled at compile time (compile error) or an explicit platform-equivalent implementation must be provided; MUST NOT silently change `throw` semantics.
7. Overhead: table-based EH has near-zero runtime overhead when nothing is thrown; code/metadata size increases; the throwing path depends on the platform unwinder/exception object allocation. MUST NOT use setjmp/SjLj as the default implementation.

### S17.4.R02 C/C++ boundary

1. Exceptions MUST NOT cross `extern "C"`/C callback/C function pointer boundaries; boundary functions MUST `catch (Exception)` and translate, or declare `noexcept`.
2. External C++ exceptions MUST NOT be caught by Mulan (0.1 only guarantees Mulan-to-Mulan); C++ code MUST provide an `extern "C"` wrapper/error code. Mulan internal wrapper types are not `std::exception`; C++ code MUST NOT rely on/catch/rethrow them.
3. Mulan exceptions also MUST NOT cross external C++ frames; crossing C++ frames is an unsupported boundary and MUST be caught/terminate at the C ABI shim.
4. Exceptions from C++ static initialization/atexit are handled by the C++ runtime and MUST NOT cross the Mulan/C ABI boundary.
5. C ABI functions MUST NOT return `Result`/Exception; errors are passed via error codes/C error structs.
6. C ABI functions MUST NOT depend on the internal layout of Mulan exception wrappers/exception objects; `Exception` does not enter the C ABI.

---

## 6. Ownership / allocators

### S17.5.R01 Ownership

1. Pointers across C carry no Mulan RC/lifetime/ownership; whoever allocates frees, or it is defined by the C contract (violation is ub.md UB-09).
2. Mulan `std.mem` is independent of C allocator families (00/07/08/13); MUST NOT use `mu_free` to free C allocations, and MUST NOT use C `free` to free Mulan-managed objects (ub.md UB-04).
3. class/interface/RC objects MUST NOT cross the C ABI; when passing is needed, use an opaque `void*` + C-side lifetime protocol/callback.
4. A C callback MUST NOT retain Mulan stack `ref`/pointers beyond the call; for long-term storage, copy into C-managed memory/explicit ownership (ub.md UB-09/UB-13).
5. `String`/`T[]` MUST be converted to C strings/pointer+length or copied before crossing C; MUST NOT pass RC headers.

---

## 7. C threads / tasks

### S17.6.R01 External threads

1. A thread created by C is a foreign thread and does not automatically obtain Mulan task/task-local semantics; HB can only be established through explicit Mutex/Atomic/channel (if supported by the library); violation is UB (ub.md UB-07/UB-09).
2. C TLS (errno/locale, etc.) is carrier-local, not task-local; read/copy immediately after the FFI returns (16, ub.md UB-09).
3. Exceptions in a C callback MUST NOT propagate to Mulan/C; the boundary catches/terminates.
4. A Mulan `std.thread` OS thread can call C; its Mulan exceptions MUST NOT cross the C boundary, and the thread boundary follows 14 S14.6.
5. Mulan `FiberGroup`/`para` MUST NOT hand task handles/exception objects directly to C; when C interaction is needed, use C ABI wrappers/error codes.

---

## 8. ABI stability

### S17.7.R01 Version and visibility

1. C ABI struct/union/enum layout is determined by the target ABI + this chapter's rules; C++ name mangling/exception ABI is not guaranteed across compiler versions, only C layout/calling convention.
2. Only `export` symbols enter the externally visible surface; ordinary Mulan symbols are not exported; class/interface/itable/RC are internal layout and are not promised stable.
3. Precompiled Mulan modules MUST use the same target/ABI/exception ABI; incompatible ones are rejected at compile/link time, and MUST NOT be mixed silently.
4. `export` names MUST be unique; MUST NOT rely on overloading/mangling; C headers/bindings are generated by StdLibSPEC/tools.
5. The internal layout of Mulan exception objects/interface descriptors/itables is not C ABI; C code MUST NOT rely on it.
6. Cross-DSO C ABI struct layout follows the target ABI; Mulan internal objects MUST NOT be passed across DSOs as opaque pointers unless both sides use the same runtime/ABI.
7. **sealed interface metadata**: 0.1 whole-program source compilation does not need to export the sealed interface family; future precompiled libraries/modules need to write the implementer list into module metadata so consumers can perform exhaustiveness checking and reject out-of-library implementations. Source still does not write `permits`.
8. **Versioning**: adding an implementer to a sealed interface family changes exhaustiveness; the source model recompiles consumers; binary consumers need a fallback (unknown variant throws `MatchException`/`Exception`) or an ABI version bump, as determined by the future precompiled module specification.
9. class/interface layout, itables, and descriptors belong to the Mulan internal ABI; changing field/itable layout is ABI-breaking, and 0.1 relies on whole-program source recompilation.

---

## 9. Unsafe boundary and errors

### S17.8.R01 FFI safety

1. `extern` calls, C callbacks, function pointer calls, reading/writing/dereferencing through C pointers, and C global reads/writes are unsafe explosion points; forming/storing/comparing C pointer values is safe.
2. The safe wrapper is responsible for: null/length/alignment/ownership/error-code validation; inside the wrapper, use the minimal `unsafe` only at explosion points, and write `// SAFETY:` to explain the preconditions.
3. C error codes/C error structs MUST be converted to Mulan `Result`/`Exception` (per 14); MUST NOT silently abort on system errors.
4. Exceptions/errors from C callbacks MUST be handled at the boundary; MUST NOT let C++ exceptions cross C; MUST NOT let Mulan Exception cross C.
5. The author is responsible for FFI data races/lifetime errors; HB in the memory model can only be established by explicit synchronization/atomic (ub.md UB-07/UB-09).
6. `longjmp`, external C++ EH, or SEH MUST NOT cross Mulan stack frames (it would skip destructors/break invariants); this is UB (unsafe/FFI only, ub.md UB-18). A safe wrapper MUST convert using a C ABI wrapper/catch.
7. An FFI API that requires the caller to guarantee pointer/length/ownership MUST be declared as `unsafe fn` with `/// # Safety`; call sites write `// SAFETY:`. An API that only forms/stores C pointers may be safe.

---

## 10. Open questions

1. Native EH platform matrix and test automation (see `design_spec/target-info.md` §5, `design_spec/test-matrix.md`).
2. C++ interop: 0.1 only guarantees C ABI + Mulan-to-Mulan; whether C++ exception wrappers/RAII bridges are provided as a later library/tool (currently not entering the language ABI).
3. `export` header generation, default symbol visibility, Windows `__declspec(dllexport)` policy.
4. Cross-language offsetof/sizeof test suite for `packed`/`align` (see `design_spec/test-matrix.md`).
5. Whether the Mulan-side `va_list` construction/reading API for varargs enters 0.1; currently only extern calls are allowed.
6. Freestanding target exception support matrix (see `design_spec/target-info.md` §5).
7. Sealed interface metadata format, binary fallback (`MatchException`), and ABI version policy for precompiled Mulan modules.
8. Stability and versioning rules for class/interface internal ABI (itable/descriptor) across DSOs (see `design_spec/runtime-abi.md` §14); 0.1 relies on whole-program source recompilation.
