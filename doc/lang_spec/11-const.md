# 11 Const

Status: draft (complete const semantics; const fields/methods/overload/ABI/generics/exception boundaries added)
Depends: 02 Types, 03 Aggregate, 07 Struct & value, 08 Class, 09 Interfaces, 10 Generics, 13 Memory, 14 Errors, 16 Concurrency, 17 FFI/ABI
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S11.1.R01 ...

> This is a cross-chapter chapter with its own independent number 11; complete const semantics are collected here, and 02/03/05/09/13 keep only the necessary references.

---

## 1. Scope

This chapter specifies:

- `const` as a type qualifier (top-level/low-level);
- const objects/views/pointers/arrays/String;
- const fields, const methods/`this`, construction/default initialization;
- const with overload/symbol signatures/interface/generics;
- const with C ABI/packed/align;
- `as` removing const;
- const with `nocopy`/`nomove`/copy/move/exceptions;
- const with `dynamic I`.

This chapter does not specify:

- the const API of each library type (StdLibSPEC);
- `constexpr`/`consteval`/`constinit` (not provided in 0.1);
- the complete set of manifest constants/constant expressions (02/18).

---

## 2. Basic type rules

### S11.1.R01 const belongs to the type

1. `const T` and `T` are different types; `const` is a cv qualifier.
2. Levels:
   - `const T x`: the object is read-only (top-level);
   - `const T* p`: the pointee is read-only (low-level);
   - `T* const p`: the pointer is read-only (top-level);
   - `const T* const p`: both.
3. Repeated const collapses: `const const T` ≡ `const T`.
4. Top-level const is dropped on copy/assignment; low-level const is preserved and participates in the type/symbol signature.
5. `T** → const T**` has no implicit conversion; `as` may force it, and it is a safe pointer-value conversion (02 S02.5.R01.5); removing const (`const T** → T**`) is unsafe (S11.6.R01); writing to an object that was originally read-only is unsafe/UB.
6. const does not change layout/alignment/ABI.
7. In general const is **not** a compile-time constant; only unit-level `const` + simple built-in scalar + constant expression is a manifest constant (02 S02.5.R06). `constexpr` is not in 0.1.
8. The literal type of `c"..."` / `c"""..."""` is `const char*` (a read-only view); it may implicitly add low-level const to be passed to a `const char*` parameter, but cannot implicitly convert to `char*` (explicit `as` removing const is in S11.6; writing to read-only literal storage is UB).

### S11.1.R02 const objects/views

1. A const object MUST be initialized; it MUST NOT be reassigned afterwards. Local declarations use `const T x = expr;` / `const auto x = expr;` (bare declaration `const T x;` or direct-initialization declaration `const T x(...)` is not allowed; the initializer may be an ordinary expression or an `unsafe` value block at a whitelist position, 05 S05.1.R02/S05.6.R02.6); initialization/zero-initialization rules for unit-level `unsafe` variables are in 15 S15.7.R02.
2. Local/field const and complex-type global const MAY be initialized with runtime expressions; they are not `constexpr`. A complex-type unit `const` is a runtime-initialized read-only object; initialization/cleanup are in 15 S15.7.R01; a simple built-in scalar unit `const` is still a compile-time manifest constant. A non-rebindable complex unit `const` whose type provides a library-level `const` synchronization/sharing API MAY safely call its `const` synchronization methods/API across tasks (16 S16.5.R01).
3. Through a const struct object, fields/elements MUST NOT be written; only const methods may be called.
4. A const class/interface handle protects only the current view, not the object identity; another non-const alias may still modify the object. A const handle **cannot implicitly convert to a non-const handle** (that would bypass the current view's read-only constraint); an explicit conversion path is required: `as` removing const on a class handle is **unsafe but legal** (it MUST be inside an `unsafe` block; 2026-12-13 decision 102, superseding the "not allowed" part of decision 98); explicit `as` on `const dynamic I` follows 04/09.
5. `const T*`/`const T[]`/`const T[][N]` are read-only views; the view itself may be rebound (unless top-level const).
6. `const T[N]` elements are read-only; `const T[]` indexing returns `const T`; `IConstIndex`/`IIndex` conformance for static/dynamic arrays provides only the read-only interface (02/10).
7. const is not a "deeply immutable" promise: aliasing/interior mutability may still exist.
8. **Cross-task capability of `const T`**: when T is a `shared class`, `const T` across threads requires `const_shareable(T)` (08 S08.3.R05), not merely ARC. `const_shareable` requires all fields to be shareable and const methods to read only `const` fields (or the class is already `shareable`); another non-const alias may still modify the object in its original task, so const methods reading mutable fields MUST be protected by the `shareable` lock rules. When `const T` is a field, shareability is determined by `const_shareable(T)`.

---

## 3. const fields

### S11.2.R01 const fields enter 0.1

1. `const T x;` is a **per-instance read-only field**: it cannot be directly assigned after construction, but occupies layout and participates in initialization.
2. A const field may be initialized by:
   - a constructor member initializer list `S(...) : x(v) { }`;
   - aggregate initialization (struct without a user ctor; `{...}`);
   - a const field default member initializer `const T x = expr;` (only const fields may have a default member initializer);
   - default construction `T()` of a struct without a user ctor (which applies the default member initializer if present; otherwise a const field without a default value makes default construction unavailable).
   The priority is uniformly: **explicit initialization (constructor initializer list / `{...}`) > default member initializer > field type default value `T()`**.
3. Every constructor MUST initialize all const fields that have no default value; omission is a compile error.
4. Non-const fields MUST NOT have default member initializers (to avoid implicit defaults interacting with aggregate/copy/move; see 03/07/08/13).
5. const fields do not affect layout/alignment/C ABI; they are orthogonal to `packed`/`align`.
6. Union members MUST NOT be declared const (a union has no per-member construction/destruction and stays POD).
7. A const field's default initializer may reference `this`/other already-initialized fields/constants; it MUST NOT reference constructor parameters or fields not yet initialized; evaluation order follows the constructor initializer list/declaration order (07/08).
8. A struct with default member initializers but no user ctor may synthesize zero-arg/default values and **participates in aggregate initialization** `{...}`: explicitly given fields override default initializers, and omitted fields are filled in per "explicit > default member initializer > recursive default `Field()`" (07 S07.3.R04, 04 S04.1.R03). A const field without a default value MUST still be covered by a user ctor/aggregate, otherwise `T()`/omitting that field reports an error.

### S11.2.R02 Copy/move/assignment of const fields

1. const fields do not prevent copy/move construction; copy/move ctors may initialize const fields.
2. **A const field cannot be assigned field by field**; therefore:
   - the compiler-generated copy/move assignment for a non-manual type containing const fields uses "whole-object rebuild" (destroy + copy/move construct) semantics; self-assignment is safe;
   - it does not guarantee strong exception safety, at least basic (18); an exception during rebuild propagates per 10;
   - for manual lifecycle types the user `operator=` is responsible; const fields MUST be handled via rebuild/initialization.
3. `nocopy`/`nomove` still follow 03/10; const does not change copyable/movable.
4. If a const field's type is `nocopy`/`nomove`, capability is still inferred per field capability; a non-copyable/movable field makes the whole type accordingly non-copyable/movable.
5. A const field's default initializer does not change the field value source for copy/move (copy/move uses the source object's value).

---

## 4. const methods / this

### S11.3.R01 const methods

1. Form: `ret name(params) const { ... }`; `this` is a `const Self` view.
2. A const method:
   - may read fields/elements;
   - MUST NOT write fields/elements through `this`/a const view;
   - MUST NOT call non-const methods through a const view (it may call non-const methods on a separate non-const object);
   - may call other const methods.
3. 0.1 does not support same-name const/non-const method overloading; one name has only one signature. Operators follow 06 S06.2.R03: unary/binary/comparison MUST be const, compound assignment MUST be non-const; the dual view of `[]` is the only protocol allowed to have same-symbol const/non-const coexistence.
4. const is part of a method's signature; constructors/destructors cannot be const.
5. A const method cannot return a mutable `ref T`; it may return `const ref T`/a value.
6. A const method may read non-const fields; a const method of a `shared class` reading non-const fields still requires gate/locking (08 S08.3.R05); const does not equal thread safety.
7. A const method does not change the object identity; `const` on class/interface is a view layer.
8. A const (read-only) method may coexist with borrowing/iteration: calling a const method of a sequence/object inside a `for-in` loop body or `match` arm is safe; non-const/structural-modification methods conflict (compile error for the same handle; another alias is caught by runtime version/tag checks) (00 decision 63).
9. Field member promotion (`promote`, 03 S03.2.R03.9): constness is computed over the **desugared field path** — `c.m(...)` is equivalent to `c.f.m(...)`, `c.f` on a const wrapper is a const view, so only the field's `const` methods may be called; promoted members on a `const` field are read-only (no writing fields/elements through a promoted name); `ref`/`const ref` returns of promoted methods determine root and mutability via that field path (no mutable `ref` under a const view, S11.3.R01.5, S11.3.R03.2). `move` methods are not promoted (03 S03.2.R03.4); to move out of a field, write `(move c.f).m(...)`.
10. **Synchronization library type exception**: the synchronization-state operations of library synchronization/atomic types (`Mutex`/`SpinLock`/`RwLock`/`Condvar`/`Semaphore`/`Barrier`/`Once`/`Atomic`/`Channel`, `ConcurrentMap`/`ConcurrentSet`/`ConcurrentStack` and the `Arc`/`WeakArc` control blocks) are `const` methods; their interior mutability and the contract of handing out exclusive `ref T` to the payload via guard/non-escaping delegate are in 16 S16.1.R06.6; this is a **library type contract**, not a language-level interior-mutability concept, and `const` methods of ordinary user types remain subject to items 1–9 of this rule.

### S11.3.R02 const and interface

1. Interface methods may declare `const`; implementing methods MUST match constness (09/10).
2. `const dynamic I` allows only const method calls; non-const methods require a non-const view.
3. A const method of an interface does not change the RC/identity of `dynamic I`; it is only a call constraint.
4. Default method constness follows the interface declaration; implementers follow 05/10.
5. 0.1 does not support overloading on const; when read-only/mutable versions are needed, use two interfaces (such as `IConstIndex`/`IIndex`), different method names, or the operator rules of 06 S06.2.R03.
6. `const` does not change the interface value's layout/itable; it only affects the callable set.

### S11.3.R03 const and `ref`/`move`
1. `ref T` cannot bind a const object; `const ref T` may bind const or mutable.
2. The mutability of a `ref` return is constrained by the receiver's constness (S11.3.R01.5).
3. `move const T`/`const move T` is an error; a const object cannot be moved, only copied.
4. `move` parameters/returns do not preserve const; the move target is a non-const value.
5. `weak const T`/`const weak T` is an error; a weak reference itself cannot provide a const view (07/08/13).
6. A `move` receiver is mutually exclusive with `const`; a move method's receiver is the owning value and does not preserve const.

---

## 5. const and functions

### S11.4.R01 Function signatures

1. Top-level const parameters are ignored in function signatures: `f(const int)` ≡ `f(int)`.
2. Low-level const is part of the signature; 0.1 does not do same-name overloading (exceptions: operators and the `[]` protocol, see 06 S06.2.R03).
3. The const method qualifier is part of the signature; 0.1 does not do same-name const/non-const overloading (exceptions: operators and the `[]` protocol).
4. Top-level const in the return type is ignored (`const int f()` ≡ `int f()`); low-level const (`const T*`/`const ref T`) is preserved.
5. Low-level const and the const method qualifier participate in function signature/symbol distinction (symbol naming in `design_spec/compiler-architecture.md` §11.1); ABI layout does not change (17).
6. Function value/delegate const parameters/returns match by type; anonymous function types cannot add const (S11.5.R01).

### S11.4.R02 const and generics

1. `const T` may be used as a type argument/field/parameter; const is a type qualifier and introduces no new instantiation rules.
2. Generic constraints/interface matching are performed on the const type; `T: I` and `const T: I` do not automatically interchange; explicit const methods/views are needed.
3. Predicates such as `is_pod`/`copyable`/`movable` apply the underlying type's capability to const types; const does not change copy/move capability, but a const object cannot be moved.
4. `sizeof`/`alignof` are the same for a const type and its underlying type.
5. A const generic value parameter (`const N: isize`) is unrelated to the const type qualifier; do not confuse them.

### S11.4.R03 const class / const struct

1. `const class C { ... }` / `const struct S { ... }` is a declaration-level modifier; `const` is allowed only on `class`/`struct`, and MUST NOT be used on enum/union/variant/interface. 0.1 does not provide `const shared class`; 0.1's const class/struct does not allow `promote` (it could expose a mutable public surface).
2. Public instance fields MUST be `const`; public instance methods MUST be `const`. Constructors, destructors, copy/move/whole-assignment lifecycle hooks are not subject to "MUST be const".
3. After construction completes, instance fields are read-only: any write to a C/S instance field MUST be done through `this` within a construction context. The construction context includes constructors, destructors, lifecycle hooks, and private non-const helpers they call on `this`.
4. In a const instance method, all objects of the same class (`this`, `ref C`/`C` parameters, local variables, instances obtained from fields) are const views: fields MUST NOT be written and non-const methods MUST NOT be called; `ref`/`const ref` bindings are non-rebindable, and writes to objects of the same class are still forbidden by the const view (local ref binding per 06 S06.7.R03).
5. Static methods of `const class/struct` likewise treat any object of the same class as a const view: they MUST NOT write fields or call non-const methods; a static factory creates new objects through a constructor.
6. During construction/destruction/lifecycle only `this` is mutable; other objects of the same class (`ref C other`, `C other`, instances obtained from fields) are const views.
7. A private non-const helper may write `this`, but can be reached only from construction/destruction/lifecycle or a private non-const helper of the same class with `this` as receiver; public methods are all const, static methods cannot write objects of the same class, and objects of the same class are read-only in const methods, so the public API cannot call them after construction. 0.1 does not need an `init` keyword.
8. `is_const(T)` is true if and only if T is declared as `const class`/`const struct`; it is a declaration-level predicate, not structural inference; a `const T` view retains the underlying T's `is_const`. It is false for interface, `dynamic I`, pointer, array, scalar, union, variant.
9. `is_const` is shallow: when a field is a class handle/pointer, the pointee may still be modified; it is not a deeply-immutable, `sendable`/`shareable`, or thread-safety predicate.
10. The layout/ABI, `packed`/`align(N)`, and copyable/movable capability of const class/struct are unchanged; `is_const` does not change these capabilities.
11. `unsafe` may break field read-only; `is_const` is a safe-code guarantee. Copy/move/whole assignment in construction/destruction/lifecycle rebuilds/replaces by value and is an allowed lifecycle exception.

---

## 6. const and ABI / storage

### S11.5.R01 Anonymous function types/function values

1. Anonymous function types cannot add `const`; when a read-only function value is needed use `type F = ...; const F f = ...;`.
2. Top-level const on a function pointer means the variable is read-only; low-level const (pointing to const returns/parameters) follows the function type.
3. A `const` function value cannot be reassigned; calling does not change constness.

### S11.5.R02 C ABI / packed / storage

1. const does not change layout/alignment/C ABI; const fields of a C ABI struct still follow layout.
2. Top-level const is ignored in C ABI signatures; low-level const pointers follow C const pointer rules (17).
3. `packed`/`align(N)` are orthogonal to const; const does not change alignment/offset; layout rules in 02 S02.6.
4. When a unit-level `const` binding is in read-only storage (when the initializer can be placed statically), writing through `as` is UB (11/14, ub.md UB-10).
5. const is not an optimization promise; the compiler may optimize per aliasing/synchronization rules, but MUST NOT change observable semantics.
6. Const view capability of `shared class` is in 08 S08.3.R05; const does not change the object's RC atomicity/gate layout, nor does it turn `const` into deep immutability. 0.1 does not provide `shared struct`/`shared I`.

---

## 7. Removing const / UB

### S11.6.R01 `as` removing const

1. `const_cast` is not provided; use explicit `as` to remove const (unsafe).
2. Casts such as `const T* → T*`, `const T[] → T[]`, `const T[N] → T[N]` and multilevel pointer const removal (e.g. `const T** → T**`) are unsafe; adding const (e.g. `T** → const T**`) is safe (02 S02.5.R01.5); writing to the original const object is UB (ub.md UB-10). `const ref T` is a binding mode, not a type that can be `as`-cast; a mutable `ref` cannot be obtained directly via `as`; an explicit unsafe pointer path is required and one must ensure read-only objects are not written.
3. `const C as C` (class handle, same class) removing const is unsafe but legal; it MUST be inside an `unsafe` block. Implicit widening is still forbidden (S11.1.R02.4, 09 S09.5.R06.5).
4. `as` MUST NOT turn read-only storage into writable; writing to read-only storage is UB/a platform fault (ub.md UB-10).
5. Removing const does not change layout/ABI; it only changes access permission.
6. Safe code MUST NOT rely on writes after removing const; the safe wrapper is responsible for validation/isolation.

---

## 8. const and lifetime/exceptions

### S11.7.R01 Construction/destruction/exceptions

1. const fields are initialized during construction in initializer-list/declaration order; if construction throws, already-constructed fields are destroyed in reverse per 10/07/08/13.
2. const fields are destroyed like ordinary fields; const does not affect destruction.
3. Exceptions in const methods/lambdas follow 10; `noexcept` rules are unchanged.
4. The copy/move assignment rebuild semantics of a type containing const fields guarantee at least basic exception safety (S11.2.R02).
5. Exceptions in default member initializers propagate in construction initialization order; uninitialized fields MUST NOT be relied on.

---

## 9. Interactions

- **02**: const type/pointer/array basics; const array IIndex*.
- **07/08**: fields/construction/initializer list/default member init/const methods.
- **07/08/13**: copy/move/drop/RC/lifetime; const does not change layout.
- **09**: interface const methods/`dynamic I`.
- **10**: generics/const type arguments/predicates.
- **04/05**: expressions/statements; `as`/`move`/`for const ref`.
- **06**: methods/symbol signatures/function values/`ref` returns.
- **14**: exceptions/`noexcept`/UB boundaries of `as` removing const.
- **08/16**: `const_shareable`, `const T` cross-task views for `shared class`; unit globals.
- **17**: C ABI/const signatures/packed/align.

---

## 10. Open questions

1. Final diagnostic details for const field default initializers and aggregate initialization.
2. The const method API of `const` with `String`/library containers/`Result` (StdLibSPEC).
3. The concrete platform strategy for placing const objects in read-only sections (implementation-defined; semantics settled).
4. Cross diagnostics of const with `sendable`/`shareable`/`const_shareable` need refinement; field-level read/write-set relaxation for `const_shareable` (const methods lock when reading mutable fields, all writers also lock) is pending evaluation.
