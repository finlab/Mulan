# 13 Memory & ownership

Status: draft (Box/Rc/Arc/Weak, raw allocation, dynamic array/String)
Depends: 02 Types, 03 Aggregate, 07 Struct & value, 08 Class, 11 Const, 16 Concurrency
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S13.2.R01 ...

> This chapter defines the language-visible ownership rules for `Box<T>` / `Rc<T>` / `Arc<T>` / `Weak<T>` / `WeakArc<T>`, raw allocation, dynamic arrays, and `String`.
> Object-level drop/RC is in 07/08; unit-level const/unsafe state is in 15; C ABI is in 17.

---

## 1. Scope

This chapter specifies:

- `Box<T>` / `Rc<T>` / `Arc<T>` / `Weak<T>` / `WeakArc<T>`;
- the `std.mem` allocator family, raw allocation, memory intrinsics;
- the RC/ownership semantics of dynamic arrays/`String`;
- the boundaries with const/concurrency/FFI.

This chapter does not specify:

- struct construction/destruction/copy/move (07);
- class RC/weak (08); atomic RC/gate slot/weak restrictions of `shared class` (08);
- unit-level const/unsafe state (15);
- C ABI details (17);
- StdLib API (StdLibSPEC).

---

## 2. Box / Rc / Arc / Weak

### S13.2.R00 Reference-counting header (RC header) contract

1. All reference-counted objects share one set of RC header semantics; the parameters are `CounterMode = atomic | non_atomic`, `WeakMode = sentinel | none`, plus kind-specific extended header fields + payload destroy/release hooks. The types in 08/13/16 only choose the parameters and describe their extensions; they no longer each write their own counting/release text.
2. Counter width: 32 bits each for strong/weak; overflow of either counter terminates/aborts and does not silently wrap.
3. `CounterMode`:
   - `non_atomic`: ordinary load/store, used only for single-threaded objects or non-shared objects;
   - `atomic`: retain Relaxed, release Release; the last strong release needs Acquire/AcqRel (or an acquire fence after a successful Release); Weak upgrade is a CAS loop (load strong Relaxed; if 0 return failure; CAS `s → s+1` with Acquire on success and Relaxed on failure; strong MUST NOT be resurrected from 0); weak release Release;
   - The compiler MAY downgrade atomic operations only when it proves thread-local/no cross-thread escape (16), and MUST NOT "upgrade" at object runtime.
4. `WeakMode = sentinel` (the strong group holds an implicit weak sentinel): creation sets `strong=1, weak=1`; strong copy does `strong++`; the last strong release → calls the payload destroy hook → `weak--` (releases the sentinel) → if `weak==0` frees the control block; `downgrade()` does `weak++`; Weak copy does `weak++`, move transfers, drop does `weak--`; `weak==0` frees the control block. `upgrade` succeeds when `strong>0` by retaining a strong reference, otherwise fails and returns `Option::None` (absence is a normal state, not an exception); a live Weak handle is non-null and points to the control block; an empty Weak/`Weak::new` is not provided.
5. `WeakMode = none`: no weak counter/sentinel; the last strong release calls the payload destroy hook and then directly frees the control block; weak references are not provided.
6. Extended header fields come after the counting header; payload destroy/release hooks MUST be noexcept (failure terminates); allocation failure throws `OutOfMemoryException`; the control block address is stable while alive.
7. Mapping:
   - Ordinary `class`: `non_atomic + sentinel`; header extends with `class_desc`, identity/itable, fields; weak registry auto-nulling is in 08; `shared class`: `atomic + none` (0.1 weak not supported) + `class_desc` + gate* + fields (08);
   - `Rc<T>`: `non_atomic + sentinel`; `Arc<T>`: `atomic + sentinel`; `Weak<T>`/`WeakArc<T>` follow the corresponding mode (S13.2.R02–R04);
   - `T[]` / `T[][N]`: `WeakMode=none`, `CounterMode=non_atomic` (always non-atomic RC, never ARC; not Send/Shareable), header extends with `len` (no borrow word, `{rc, len}`, element data follows a 16-byte header aligned to the element); String owner: a shared class `StringBuffer` holds the byte buffer (shared class `atomic + none`; single-threaded builds MAY downgrade to `non_atomic`);
   - `Box<T>` has no RC header (unique ownership, S13.2.R01).
8. Runtime non-atomic reference guards/borrow_count are header features/library metadata: types containing such state derive `shareable=false` per 16 S16.1.R08. Fixed-storage arrays `T[]`/`T[N]` contain no borrow state; guard counts in layout-mutable containers (e.g. `VectorState`) are ordinary (non-shared) fields.

### S13.2.R01 Box<T>

1. `Box<T>` is a standard library type, **implemented entirely in the library**; it is not a keyword/builtin, and the language has no special handling for it.
2. Unique ownership, move-only; layout is one pointer; no RC; non-null while live; moved-from is unusable; optional values use `Option<Box<T>>`.
3. The library implementation uses the `std.mem` object storage primitives `alloc_object`/`free_object`/`construct_at`/`destroy_at` (ZSTs allocate nothing, special alignment is handled by `std.mem`); allocation failure throws `OutOfMemoryException` (`Exception`, consistent with `new` and all managed allocation). Declarations are in `std.core.utils` (implicit prelude); layout/API in `spec/lib_spec/box-api.md`.
4. Used for recursive types, large objects, unique heap ownership, and sole ownership of trait/interface objects. Recursive `Box<Node>` is supported by the layout-agnostic indirection rule of 10 S10.5.R03.
5. 0.1 provides `promote` in the language (03 S03.2.R03), but **Box's library API still uses explicit accessors** (`spec/lib_spec/box-api.md`): safe accessors such as `value() const -> const ref T`, `with<R>(delegate (ref T) => R)`, `borrow() -> ref T`, and `get() -> T*` and `into_inner()` used per contract; Box's `T*` field MAY have library authors choose `unsafe promote *p`, but the StdLib API is not changed this time; there is no auto-deref, and `T`'s members are not copied onto Box's member surface. Layout/API is frozen by StdLibSPEC.
6. `Box<T>` cannot be copied; `Box<T>` cannot be treated as a class handle (no identity/RC/interface); MUST NOT cross C ABI.
7. **Capabilities**: `sendable(Box<T>)` if and only if `sendable(T)`; `shareable(Box<T>)` if and only if `shareable(T)`. Moving a Box transfers ownership; a copy of a Box does not exist. `shareable(Box<T>)` only describes a read-only shared view: multiple tasks obtain `const ref Box<T>` through a shared carrier holding that Box (such as the `const ref Box<T>` returned by `Arc<Box<T>>::value()` or an `RwLock<Box<T>>` read guard), and then read through Box's `const` accessors (returning `const ref T`/`const T*`); it does not produce a second owner, and transfer across entry points can still only be move (`sendable`); mutable access requires an exclusive `ref Box<T>` (e.g. an `RwLock` write guard) or goes through a synchronization type.

### S13.2.R02 Rc<T>

1. `Rc<T>` is a standard library type, implemented purely in the library, not a compiler special case; it uses manual lifecycle hooks to define copy=retain, move=transfer, assignment=retain/release, dtor=release; the counting header is `non_atomic + sentinel` per S13.2.R00.
2. `Rc<T>` uses **non-atomic** reference counting; it is only for single-threaded use.
3. `Rc<T>` is not Send/Shareable; it cannot cross task/thread.
4. `Rc<T>` provides no class identity/dynamic interface value; it is a shared value.
5. Cycles in `Rc<T>` are not collected; `Weak<T>` is needed to break them.
6. Division of labor between `Rc<T>` and class:
   - class: identity + RC + weak + interface value;
   - Rc: shared value, without emphasis on identity/polymorphism.
7. Layout/API is frozen by StdLibSPEC; accessing contents MUST be explicit (`value()` read-only view / `with`); `Rc<T>::value() const -> const ref T` (root = this). Box accessors are const-correct: `const` methods return only `const ref T`/`const T*`, and mutable accessors (`with(ref T)` etc.) MUST be non-const methods of `ref Box<T>`; Box has no interior mutability. The library API provides no member forwarding (language `promote` does not change this API); it does not enter C ABI.

### S13.2.R03 Arc<T>
1. `Arc<T>` is a standard library type in `std.rc`, implemented purely in the library, not a compiler special case; it uses manual lifecycle hooks to define copy=retain, move=transfer, assignment=retain/release, dtor=release; the counting header is `atomic + sentinel` per S13.2.R00, and atomic counters come from `std.atomic`.
2. `Arc<T>` uses **atomic** reference counting; it is used for cross-task/thread sharing.
3. `Arc<T>` is a Shareable candidate; T must still satisfy the field/Sync rules of 16.
4. Cycles in `Arc<T>` are not collected; `WeakArc<T>` is needed to break them.
5. `Arc<T>` provides no class identity/interface value.
6. Layout/API is frozen by StdLibSPEC; accessing contents MUST be explicit (`value()` read-only view / `with`); `Arc<T>::value() const -> const ref T` (root = this; read-only, does not provide mutable `ref T`); the library API provides no member forwarding (language `promote` does not change this API); it does not enter C ABI.

### S13.2.R04 Weak<T> / WeakArc<T>
1. `Weak<T>` / `WeakArc<T>` are standard library types in `std.rc`, implemented purely in the library, corresponding to `Rc<T>` / `Arc<T>`; they are non-owning handles, do not increment the strong counter, and do not extend `T`'s lifetime.
2. After the target is destroyed the Weak remains valid (the control block is still held by the weak counter), but `upgrade()` returns `None`; no dangling is produced.
3. **Control block and counting**: the `Rc<T>` / `Arc<T>` handle points to `T`, and the control block header precedes `T` (internal layout in `design_spec/runtime-abi.md` §14); counting/release/upgrade follow S13.2.R00 `sentinel` (creation sets `strong=1, weak=1`, the strong group holds an implicit weak sentinel; the last strong destroys `T` then releases the sentinel, weak==0 frees the control block; overflow terminates).
4. **Lifecycle hooks**: `Weak` / `WeakArc` use manual lifecycle hooks — copy=weak++, move=transfer, copy assignment=retain/release, move assignment=transfer/release, dtor=weak--; they are copyable/movable, not `nocopy`. The strong hooks of `Rc`/`Arc` are in S13.2.R02/R07/08. Allocation failure throws `OutOfMemoryException`; it does not enter C ABI.
5. **downgrade**: `Rc<T>::downgrade() const -> Weak<T>` / `Arc<T>::downgrade() const -> WeakArc<T>`; `weak++` (according to the non_atomic/atomic policy of S13.2.R00).
6. **upgrade**: `Weak<T>::upgrade() const -> Option<Rc<T>>` / `WeakArc<T>::upgrade() const -> Option<Arc<T>>`: when `strong > 0` it succeeds by retaining a strong reference (Arc uses CAS with Acquire on success/Relaxed on failure, never resurrecting from 0), otherwise returns `None`; upgrade failure is a normal `None`, not an abort; a successfully returned handle guarantees the target is alive.
7. **Nullability**: live handles of `Weak<T>` / `WeakArc<T>` are non-null and point to a valid control block; absence/optional values use `Option<Weak<T>>`; an empty Weak / `Weak::new` is not provided.
8. 0.1 counter width: 32 bits each for strong/weak (`Rc` non-atomic, `Arc` atomic); overflow of either counter terminates/aborts and does not silently wrap.
9. **No member forwarding**: Weak's library API does no member forwarding, and SHOULD NOT declare `unsafe promote *p` (the target may already be dead); access is only through `Rc`/`Arc`'s explicit accessors after `upgrade()`.
10. **Threads**: `Weak<T>` (Rc) is non-atomic, single-threaded, not `sendable`/`shareable`; `WeakArc<T>` has an atomic weak counter, and its cross-thread capabilities follow the `sendable`/`shareable` rules of 16.
11. Layout/API (counter width, header layout, optional counts methods) is frozen by StdLibSPEC; the control block is kept alive by the weak sentinel, and cycles are not automatically collected.
12. **Empty handles**: `Rc`/`Arc`/`Weak`/`WeakArc` handles may be null (for example copied from a moved-out slot); on an empty handle `strong_count()`/`weak_count()` return 0, `downgrade()` returns an empty `Weak`/`WeakArc`, `upgrade()` returns `None`, and `value()` throws `InvalidOperationException`.

---


## 3. Raw allocation (unsafe)

### S13.3.R01 Mulan allocator family (std.mem)

1. `std.mem` provides the following `unsafe builtin`s:
   - `mu_alloc(bytes: isize) -> void*`
   - `mu_realloc(p: void*, bytes: isize) -> void*`
   - `mu_free(p: void*)`
   - `alloc_aligned(bytes: isize, align: isize) -> void*`
   - `free_aligned(p: void*)`
2. **Allocation failure throws `OutOfMemoryException`** (does not return null; the C allocator may still return null); `mu_free(null)` / `free_aligned(null)` are no-ops; double free/use-after-free/reading uninitialized memory are UB (ub.md UB-05/UB-06).
3. Negative size/overflow/illegal `align` on the raw `mu_*` are unsafe precondition violations (ub.md UB-04); size computation failure in high-level `new`/Box/Vector SHOULD throw the corresponding specific exception (e.g. `ArithmeticException`/`OutOfMemoryException`). `align` MUST be a power of two.
4. `mu_free` frees only blocks from `mu_alloc` / `mu_realloc`; `free_aligned` frees only `alloc_aligned`; `mu_realloc` is not used on aligned blocks. All three go to the compiler runtime allocator's release entry; callers must still use them paired with the allocation API (the API contract is not relaxed by sharing the release entry).
5. **Allocator families are separate**: `std.mem` uses the compiler runtime allocator; `cstd` (C allocator) is a separate C interoperability family and does not guarantee the same heap; free/realloc across families is UB/not allowed (ub.md UB-04). C interoperability MUST use cstd/C modules' own allocator API, or copy/explicit ownership protocols (00 S00.2.R04). Memory across DLLs is freed by the module that allocated it through an exported free/destroy; MUST NOT perform bare free across modules.
6. `new` / class RC / `Rc` / `Arc` / dynamic arrays / String use the Mulan runtime allocator; `std.mem`'s `mu_alloc`/`alloc_aligned`/`alloc_object*` also uniformly use the same runtime allocator (raw storage uses the non-zeroing runtime entry, language `new` uses the zeroing entry), and no longer call libc/C allocator; Box / Vector, if provided, also use the same family; users MUST NOT free these managed objects with cstd's free, and MUST NOT free C `malloc` blocks with `mu_free`.

### S13.3.R02 Alignment

1. `mu_alloc` is at least 16-byte aligned; this is a lower bound.
2. Over-aligned types (align > 16) use `alloc_aligned` / `free_aligned`; the two functions MUST be used in pairs.
3. Dynamic array elements are allocated with the element's natural alignment: the allocator is at least 16-byte aligned, over-aligned elements follow the element alignment (implemented equivalently to `alloc_aligned`/`free_aligned`), and allocation failure throws `OutOfMemoryException` (14 S14.3.R02); the element data offset is rounded up to the element alignment (after at least a 16-byte header `{rc, len}`); class objects are allocated by the compiler with the object's alignment (internal header layout in `design_spec/runtime-abi.md` §14).

### S13.3.R03 REMOVED (uninit new)
`uninit` has been removed from 0.1; the corresponding capability is provided by `std.mem`'s object storage API (S13.3.R05).

### S13.3.R04 Memory intrinsics (std.mem)
1. `construct_at<T>(p: T*) -> T*`: default-constructs T in uninitialized, correctly aligned raw storage (value types require `has_default(T)`; handle slots are written null); `construct_at<T>(p, move value: T) -> T*`: move/copy-constructs T from the given value; does not allocate; unsafe.
2. `destroy_at<T>(p: T*)`: only runs destruction/release of managed contents, does not free the storage; unsafe; double destroy/destroy before construct are UB (ub.md UB-05/UB-06).
3. They support **value types** `T` (struct, static array, scalar, `String`, etc.) as well as **handle/reference storage slots** (class/interface/`I` handle, dynamic array `T[]`, delegate, `Weak<T>`); `void` and `Elements<T>` are compile errors. The default `construct_at<T>(p)` on a handle slot writes null; `construct_at<T>(p, move value)` copies/moves the handle (copy retains, move transfers and zeroes the source); `destroy_at<T>(p)` releases the handle (RC/owner/env/weak release) and zeroes the slot. Raw class objects (class instances without RC) remain outside 0.1 support; class instances use `new C(...)`.
4. They are `std.mem` unsafe builtins; they do not update any safe owner's state; the caller MUST guarantee the lifetime and exclusivity of the storage/owner. When construction in `construct_at` throws, the target storage returns to the unconstructed state (the caller is responsible for freeing the storage); default construction of static arrays proceeds element by element. The default-construction form first zero-initializes the target storage before running default construction, ensuring a constructor assigning managed fields does not read/release uninitialized old values (raw storage may come from `alloc_object*`, which does not guarantee zeroing).
5. `take` / `take_or_default` / `replace` are ordinary library functions in `std.mem`, not builtins; the **safe versions require nothrow hooks**:
   - `take<T>(move T) where T: nothrow_moveable(T) -> T`: consumes; the call site writes `take(move slot)`; the caller place becomes moved-from on **all exit paths** (including exceptions) (null for handle types); subsequent use/move is a compile error;
   - `take_or_default<T>(ref T) where T: has_default(T) & nothrow_default(T) & nothrow_moveable(T) -> T`: moves out the old value then fills back `T()`; the caller remains initialized; if any construction may throw there is no safe version;
   - `replace<T>(ref T, T) where T: nothrow_assignable(T)`: writes a new value; the caller remains initialized; if assignment may throw there is no safe version.
   Ordinary `ref` parameters MUST NOT be left moved-from on return; internal move-out in an implementation MUST be re-initialized on all paths before returning (checked by the compiler). When the predicates are not satisfied, only `unsafe` or library type-specific/`try_*` APIs may be used; the language does not guarantee the referent state of these APIs.
6. Taking `&` of a live safe owner and then calling `destroy_at` / `construct_at` may double-free/leak; the caller is responsible (02 S02.4.R07, ub.md UB-16).
7. **ZST** (00 decision 107): when `sizeof(T) == 0`, `construct_at` / `destroy_at` do not access memory, but the pointer MUST be non-null and aligned to `T`; allocation is not required. User constructor/destructor bodies still execute; managed field cleanup in `destroy_at` is per field (no fields means empty).
### S13.3.R05 Object storage allocation

1. `alloc_object<T>() -> T*`: allocates raw storage for one `T`, with size `sizeof(T)` and alignment satisfying `alignof(T)` (the 0.1 implementation goes through `mu_alloc`, at least 16-byte aligned; over-aligned types require `alloc_aligned`); does not construct and does not zero-initialize; returns null on failure (the caller checks, unsafe); `T` may be a value type (including static arrays, such as `T[2][4]`) or a handle/reference storage type (class/interface/`I`/`T[]`/delegate/`Weak<T>`), in which case a handle slot is stored; `void`/`Elements<T>` are not storable types.
2. `free_object<T>(T* p)`: frees the storage from `alloc_object<T>`, **does not run destructors** (C `free` semantics); the caller is responsible for destroying managed contents beforehand; double free/use-after-free is UB (ub.md UB-05/UB-06); unsafe.
3. `alloc_object_array<T>(n: isize) -> T*`: allocates raw storage for n `T`s; `n < 0` or overflow of `n * sizeof(T)` is an unsafe precondition violation (ub.md UB-04); the implementation throws `ArithmeticException`/`OutOfMemoryException` and MUST NOT silently produce a wrong size; `n == 0` returns null; does not construct; unsafe.
4. `free_object_array<T>(T* p, n: isize)`: frees the storage from `alloc_object_array` (does not run destructors, see item 2); `free_object_array(null, 0)` is a no-op; unsafe.
5. **Construction/destruction wrappers** (ordinary library functions, not builtins):
   - `new_object<T>() where T: is_value(T) & has_default(T) -> T*`: allocates and default-constructs one `T`; throws `OutOfMemoryException` on failure; if construction throws, frees the storage and rethrows.
   - `delete_object<T>(T* p) where T: is_value(T)`: destroys a non-null object and frees its storage; `null` is a no-op.
   - `new_object_array<T: is_value(T) & has_default(T)>(n: isize) -> T*`: allocates and default-constructs n `T`s; `n < 0` throws `InvalidOperationException`; `n == 0` returns null; if a construction throws, destroys the constructed elements, frees the storage, and rethrows.
   - `delete_object_array<T: is_value(T)>(T* p, n: isize)`: destroys n elements and frees the storage; `null` is a no-op.
6. These are ordinary `std.mem` library functions (based on the allocator family + `construct_at` / `destroy_at`), not builtins; `alloc_object*`/`free_object*` manage storage only, and when managed objects need destruction, use `construct_at`/`destroy_at` explicitly (or the `new_object`/`delete_object` wrappers).
7. No uninit version of managed `T[]` is provided: when a managed array is needed, use `new T[n]` (zero-initialized) or have a container construct over raw storage; `alloc_object_array` returns a raw `T*` and carries no length/bounds. Raw class objects (class instances without RC) are out of scope for 0.1; class instances use `new C(...)`; when `T` in `alloc_object_array<T>` is a handle, handle slots are allocated, and references still need to be established and released in those slots via `construct_at`/`destroy_at`.
8. **ZSTs** (00 decision 107): when `sizeof(T) == 0`, `alloc_object<T>()` and `alloc_object_array<T>(n)` (`n > 0`) return a non-null canonical pointer aligned to `alignof(T)`, without calling `mu_alloc`; `free_object<T>` / `free_object_array<T>` are no-ops for ZSTs (MUST NOT `mu_free` the canonical pointer); `alloc_object_array<T>(0)` still returns null. The number of construction/destruction loop iterations and the number of user hook side effects in `new_object*` / `delete_object*` are unchanged.

---


## 4. Dynamic arrays / String

### S13.4.R01 Dynamic arrays

1. `T[]` / `T[][N]` is an 8-byte RC handle with header `{rc, len}` (the RC header follows S13.2.R00, `WeakMode=none` + extended `len`, no borrow word), with no capacity; RC arrays are always one-dimensional, and the elements of `T[][N]` are static arrays `T[N]`. Zero length is allowed: an empty array's handle is non-null, `len` is 0, and there is no element buffer (it may be implemented as a shared canonical empty header), which is distinguished from a null handle; accessing a null `T[]` throws `NullReferenceException` (02 S02.2.R08.4).
2. Copying a handle = retain; when the last handle is released, elements are released one by one and the storage is freed with the Mulan runtime allocator (std.mem family). When elements are static arrays, they are destructed leaf by leaf (including nested static arrays).
3. When elements are class/interface, they are retained/released one by one.
4. `ptr()` is a safe call (returns `T*` / `T[N]*`); all element types are allowed; dereferencing/reading or writing through the pointer is unsafe.
5. `b"..."` is a `const byte[]` of an ordinary RC block; each evaluation allocates; it is not NUL-terminated; `b""` is an error.
6. `T[]` / `T[][N]` are not Send/Shareable and cannot cross tasks/threads; `CounterMode` is fixed at `non_atomic` (it always uses RC, never ARC).
7. Sharing across threads requires an `Arc` wrapper/atomic container or transferring via a channel; a non-atomic array handle cannot be copied directly out of an `Arc` to another thread.
8. The root of an element `ref`/`const ref` is the array handle or a container guard; fixed-storage `T[]` has no runtime guard: element addresses are stable, and holding the array handle during the borrow is enough to keep it alive; `for ref`/`const ref` takes a snapshot of the handle/length at the start, rebinding the source handle or aliasing writes to elements during the loop is allowed (shallow aliasing), and `BorrowConflictException` is not thrown. Element refs into reallocating containers (`Vector` etc.) MUST hold a container read/write guard (`std.borrow.IBorrowGuarded<G>`); structural modification is checked and throws `BorrowConflictException`; custom containers that do not provide a guard require `unsafe`/version (06 S06.7.R02.10).
9. A `T[]` handle is produced only by an array literal, `new T[n]`, or `std.mem`'s internal adoption path (taking over constructed storage according to the block layout); **no general cast from `void*`/`T*` to `T[]` is provided**. `ptr()` returns a pointer to the element data area and cannot be used to recover or construct an array handle.

### S13.4.R02 String

1. `String` is a standard-library immutable UTF-8 value type, declared as `const struct String` (11 S11.4.R03); the language depends only on its behavior, not on its layout.
2. **The layout is defined by the library**: `String`'s fields/representation are defined entirely by `std.core.string` and are not a language ABI; the compiler does not depend on the layout. The implicit prelude is a fixed set of units (currently `std.core.string`, `std.core.fmt`, `std.core.utils`); each unit automatically sees `String` and its core methods, the `IFormattable` formatting contract, the `Option`/`Result` helpers of `std.core.utils`, `Void`, and `Box<T>`. The current implementation uses a 24-byte SSO (`{isize meta; unsafe union { byte[16] inline_buf; byte* static_data; StringHeap heap; }}`): short strings (≤16 bytes) are stored inline in the String object, while long strings are owned by a `StringBuffer` shared class that holds a `byte[]` owner byte buffer and stores the `data` pointer; static-literal long views reference static bytes. String data uniformly uses `byte` (unsigned 8-bit) in the library implementation and public byte APIs; `char` appears only at C ABI boundaries (`cstr`, `c"..."`, `extern`, and compiler literal contract entry points). All fields are private; `String` itself implements manual copy/move/assign/dtor hooks to manage the owner handle in the `unsafe union`; `String()` is the empty string (length 0, no owner, no allocation, default value `""`). Inline substrings are copied as new values, heap/static substrings share the backing; changing the layout threshold/representation affects only `std.core.string` and does not change the visible semantics.
3. Copy: when an owner is present, retain through the `StringBuffer` shared-class handle (atomic ARC in parallel builds; may be lowered to `non_atomic` in single-threaded builds); static views copy `data`/`len` directly; move is O(1). Substring: heap/static backing is shared in O(1), inline backing is copied as a new string; no dangling is produced.
4. Lifetime is defined by the library's fields/manual hooks; owner count overflow terminates (unrecoverable); String is immutable, no growth/in-place modification is provided, and construction uses a separate builder/byte buffer.
5. `String`'s Send/Shareable: the `StringBuffer` owner of a multithreaded build is Send/Shareable when using atomic ARC and may be copied/shared across tasks/threads; `is_single_threaded` builds may lower shared-class RC to non-atomic (a whole-program promise; in this case String is not Send).
6. `String` does not implicitly convert from a C pointer; use `c"..."`/cstr at the C boundary; `const byte[]` and `String` do not implicitly convert to each other.
7. `String` does not enter the C ABI; construction/core access/substring are defined by `std.core.string`, high-level methods and free helpers/`StringBuilder` are provided by an explicit `use std.string` (table-free ASCII/UTF-8 utilities are in `std.string.ascii`/`std.string.utf8`). The compiler retains only the type identity, literal factory, f-string formatting semantics, and the uncaught-exception message contract (`String.__message_len`/`__message_data`, layout-independent, no allocation).
8. **Literals**: `""` has the library type `String` (not `const char*`); the compiler hands the static bytes + length to the library factory `String.__from_static(const char* bytes, isize count)` to construct a static view, without needing to know the layout; `c"..."` is still `const char*`. Literals allocate nothing; unit-level `const String` is a complex unit const, initialized/cleaned up at run time per 15 S15.7.R01 (a literal initializer may directly form a static view). f-string format specifications are parsed by the compiler: String/integer/`char`/bool/float go through built-in fast paths such as `String.__format_int` / `String.__format_float` / `String.__format_float32` / `String.__pad`; enum displays the declared member name by default (explicit numeric formatting requires `as` to the underlying integer), variant recursively formats the payload as `Type.Alt(...)`, fixed/dynamic arrays display `[a, b, ...]`, `void*` displays only the address, `char*`/`const char*` constructs a String from the content before NUL; enum/variant default lowering and `parse` are generated on demand and appear only at actual call sites (see decision 166). struct/class are required to implement the `String to_string() const` member method of `std.core.fmt.IFormattable`; enum/variant explicitly override via a visible `to_string()` extension, and an explicit override does not require the payload to be formattable. All forms are then subjected to the generic fill/align/width layout. The formatting algorithm is part of the library implementation; the contract is in lib_spec `format-api.md`. Runtime byte construction: `String.from_bytes(const byte[]) -> Result<String, Utf8Error>` validates UTF-8 (`Utf8Error.byte_offset` is the offset of the first invalid byte); `unsafe String.from_bytes_unchecked(const byte[])` skips validation, and the caller guarantees it is used only as valid UTF-8 afterward.
9. `String` is immutable; the root of a `const ref` to String content/bytes is the String owner; the owner is kept alive during the borrow; no mutable element `ref` is provided.
10. **0.1 does not provide StringView** (00 decision 68): whole-string borrowing uses `const ref String`; substrings share the owner for heap/static backing (O(1)) and copy to a new string for inline backing (S13.4.R02.2); the C boundary uses cstr/`const char*` + length. Zero-copy views for parsing/tokenizing are left until after profiling: a library-level **owning** StringView (owner + offset/len, storable, one retain on copy) is preferred; zero RC requires a scoped borrowed view wired into the borrow guard/root rules; a bare `{ptr,len}` value is only allowed under `unsafe`.
11. Byte access is provided by `std.core.string`: `s[i]` is a checked access, the index/offset is `isize`, it returns `byte`, and out of bounds throws `IndexException`; `unsafe { s.at(i) }` is an unchecked access for which the caller guarantees `0 <= i < s.length()`, release builds insert no check (debug builds retain the check), and violating it is UB (ub.md UB-01). `String` is immutable, so `s[i]` cannot be an assignment target. `substr(offset, count)` uses a byte offset/byte count and requires `0 <= offset`, `count >= 0`, `offset + count <= length()`, and both ends on UTF-8 character boundaries, otherwise it throws `IndexException`. The codepoint view is an explicit table-free operation: `codepoint_at(index)`, `codepoint_count()`, `codepoints()` (`index` is a codepoint ordinal, O(n)); byte offsets/counts and codepoint indices MUST NOT be mixed. The remaining high-level methods and free helpers are in `std.string`, and pure byte algorithms are in `std.string.ascii`/`std.string.utf8`.

### S13.4.R03 Materializing compile-time string constants into String
1. `String` literals and `get_define_string(...)` are string literal constants in constant expressions/`#if` (02 S02.5.R06); they do not construct a runtime `String` object.
2. At run time, `get_define_string(...)` returns a `String`; the compiler may implement it with a static/immortal literal or ordinary construction, after which the copy/free rules of S13.4.R02 apply.
3. When the define does not exist, an empty `String` is returned; the compiler does not promise how an empty string is allocated/shared.
4. At compile time, only string literal constant comparison is allowed; a runtime `String` MUST NOT be placed in a constant expression.

---


## 5. Open questions (this chapter)

1. The exact layout, API, nullability, and C ABI prohibition rules of `Box<T>` / `Rc<T>` / `Arc<T>` / `Weak<T>` / `WeakArc<T>`.
2. Optional counts API for Weak, control-block header layout, and Arc memory-order details (16).
3. Final naming/boundaries of the `std.mem` object storage API; whether to add a managed uninit array after benchmarking (currently only raw `T*` is provided).
4. copy-and-swap/partial-construction cleanup details for manual lifecycle hooks, and exemption diagnostics for `nocopy` / `nomove`.
5. Cycles of `Rc`/`Arc`/`Weak`, weak-count concurrent release, and memory order (16); class weak registry separately. Weak references of shared classes are not provided in 0.1; pending design of the interaction between the weak registry and the gate (08 S08.3.R02.14).
6. `String` layout is settled (decision 136/build 846): currently 24-byte SSO, with the long-string owner held by the `StringBuffer` shared class (S13.4.R02); the layout/threshold is defined by `std.core.string`, and its relationship with `bytes`/`const byte[]` follows 02/13.
7. `StringView` has been decided not to be provided in 0.1 (decision 68); if profiling shows parsing/tokenizing is a hot spot, evaluate a library-level owning view or a scoped borrowed view again. The Arc/Array API for `T[]` across threads; the Send boundary of String under `is_single_threaded` builds (StdLib/16).
8. The lifetime of C/DSO resources is the responsibility of FFI/the platform; runtime-initialized unit objects perform ordered cleanup per 15 S15.7.R01 (C/DSO resources still follow the FFI contract).
9. Whether `swap` enters 0.1; how to work around RC/weak restrictions.
10. The complete API/layout of `Box<T>` (StdLibSPEC), safe access forms; implementation details of recursive instantiation are in `design_spec/generics-implementation.md`.
11. The runtime implementation of `std.mem` / the C allocator (`design_spec/runtime-abi.md` §4) and future proposals for custom allocators.
12. Library design for `try_*` recoverable allocation APIs (core Mulan allocation throws `OutOfMemoryException`; the C allocator returns null; `try_*` is a library option).

---


## 6. Rationale (informative)

- **Locals must be initialized**: the user writes `int x = foo();` / `int x = 0;` at the definition; this avoids flow-sensitive definite-init analysis and the inaccessibility of local static arrays, while guaranteeing no uninitialized reads.
- **Zeroing before construction**: guarantees `this` safety and safe field destruction, and gives unlisted fields a definite zero value.
- **Field derivation is the default, manual lifecycle is opt-in**: ordinary structs still use field derivation + `clone()`, avoiding imposing the rule of three on ordinary users; once a low-level library declares any lifecycle hook, the author is responsible for the full set of copy/move/assignment/dtor (07 S07.2.R05).
- **class = identity + RC + weak + interface; Box/Rc/Arc = orthogonal ownership tools**: avoids making class carry all heap values.
- **Single-threaded defaults to non-atomic**: `Rc`/ordinary `class`/`T[]` do not pay the atomic cost for cross-thread races that do not exist (`T[]` is always non-atomic and does not use ARC); cross-thread use explicitly uses `Arc`. `String` is the exception: the library owner uses atomic ARC in multithreaded builds, making String automatically cross-thread; single-threaded builds may lower it to non-atomic (decision 80).
- **Compiler automatic atomic elision is only an optimization**: atomic operations may be lowered only when thread-local/no cross-thread escape is proven; otherwise they remain atomic; atomicity is not "upgraded" at run time per object.
- **Weak is a non-owning handle**: the sentinel pattern of S13.2.R00 keeps the control block alive until all weak references are released, avoiding a race in which the last strong/weak reference is released concurrently; a failed `upgrade` returns `None`, the library API does no member forwarding and SHOULD NOT declare `unsafe promote *p`; `Arc` uses CAS to prevent the strong count from reviving from 0.
- **No cycle collector**: cycles leak, which is safe but requires a weak/ID design; automatic reclamation is not promised.
- **Raw allocation is unsafe and split by family**: `mu_*` pairs only with std.mem, the C allocator pairs only with cstd/C modules; they are not crossed; C interop goes through explicit boundaries.
