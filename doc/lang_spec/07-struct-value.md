# 07 Struct & value types

Status: draft (struct methods/construction/destruction/copy/move; shared class declarations see 08)
Depends: 02 Types, 03 Aggregate, 09 Interfaces, 10 Generics, 11 Const, 13 Memory
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S07.2.R01 ...

> This chapter defines member semantics, initialization, copy/move/destruction, and value semantics of `struct`.
> Declaration/field baseline is in 03; `class`-specific identity/RC is in 08; `class` reuses this chapter's shared member rules.

---

## 1. Scope

This chapter specifies:

- `struct` methods, visibility, construction/destruction;
- copy/move/destruction, manual lifecycle hooks, clone;
- local initialization, aggregate initialization, zero initialization;
- interaction of value types with interface/generic;

This chapter does not specify:

- `class` identity/RC/weak (08);
- `class` object layout/descriptor (08/17);
- interface default methods (09)/generic bounds (10);
- memory library types Box/Rc/Arc/String (13).

---

## 2. Struct members and lifecycle

### S07.2.R01 Methods

1. A method is declared as `ret name(params) { ... }`; methods MAY be overloaded by parameter types/patterns (06 S06.3.R01); 0.1 does not overload by return type/`noexcept`/`const`.
2. `struct` / `class` methods are always statically dispatched; there is no `virtual`/`override`/`abstract`.
3. Dynamic polymorphism is only through interface values / `dynamic I`.
4. `const` methods:
   - In `ret f() const`, `this` is a `const` view;
   - Fields MUST NOT be modified and non-const methods MUST NOT be called through a const `this`;
   - `struct` / `class` share this rule; full const/overload/interface rules are in `11-const.md`.
5. Constructors and destructors MUST NOT be declared `const`.
6. All `struct` / `class` methods MUST have a body; a bodyless method is a compile error. 0.1 has no abstract class.
7. No `virtual`/`override`/`final` method modifiers are provided; interface dispatch is done by the itable.
8. `struct` also supports static methods (`static ret name(...)`); there is no implicit `this`, and calls are written `Struct.method(...)`; full rules are in 06 S06.2.R04. No static data members/companion objects are provided.
9. Field member promotion (`promote`) follows 03 S03.2.R03: `s.m(...)` is equivalent to `s.f.m(...)`, and `this` is the field object rather than the wrapper. A promoted method is not a `struct` method (it does not enter the method set, does not change layout), and does not participate in conformance (S07.2.R07.5); `const` rules follow 11 S11.3, and generics resolve by instantiation (03 S03.2.R03.12, 10); `move` methods are not promoted (03 S03.2.R03.4).

### S07.2.R02 Visibility

1. **Member visibility: `public` / `private`**; no member-level `internal` or `protected` is provided.
2. `struct` and `class` members are **public by default** (C compatibility takes priority); `private` is an explicit opt-in.
3. Semantics:
   - `private`: accessible only to the type that declares it itself;
   - `public`: visible across units (subject to the type's own visibility cap).
4. A type body MAY use `public:` / `private:` sections; there is no member-level `internal:`/`protected:` section. Subsequent members inherit the section default.
5. Interface members are always public; visibility rules for implementing an interface are in 09 S09.4.R09.
6. **Effective member visibility** = min(member visibility, type visibility, the gate of the type's unit): public members on an internal/private type/unit do not leak beyond their effective visibility range.
7. **Top-level declaration visibility** (types/functions/unit-level variables/extension/evidence): `internal` (library, **default**) / `private` (unit) / `public` (outside the library); see 15 S15.4.R03.
8. Other rules for cross-unit/library access are in 15 Modules.

### S07.2.R03 Construction
1. `struct` construction expressions: `S(...)` / `S()`; `S()` is default construction, default value rules are in S07.3.R03 (a user constructor suppresses the implicit default, see R03.8).
2. `class` construction: `new C(...)` / `new C`; `new C` is equivalent to `new C()`; there is no `C(...)`/`C()` construction expression — a class type name cannot be the type of a construction expression (04 S04.1.R02).
3. Construction parameter rules and overloading are defined by 06 S06.1.R02 / S06.3; named arguments are only used for construction expressions (04 S04.1.R02). A `struct` copy/move constructor signature is `S(const ref S other)` / `S(move S other)`; declaring either triggers manual lifecycle (S07.2.R05). User-declared `implicit` conversion constructors are in S07.2.R08. `class` has no user copy/move constructors; handle copying is retain, and moving is transfer.
4. Constructors support **member initializer lists**:
   ```mu
   S(int a, int b) : x(a), y(b), p() { ... }
   ```
   `field()` is the spelling for in-place zero-argument construction (C++ form); writing `field()` for a field with no zero-argument constructor is a compile error.
5. The initializer list runs before the function body; fields are initialized in **declaration order**, not in the order written in the list.
6. After the initializer list, `this` points to an object whose fields are initialized; `this` and fields can be safely used in the function body.
7. Fields not appearing in the initializer list: if the field has a default member initializer, that is applied first; otherwise the field type's default value `Field()` is used (a user/implicit zero-argument constructor or the value type's default value); a `const` field with neither a default initializer nor a default value is a compile error (11-const.md S11.2.R01).
8. A local variable MUST be initialized at declaration with `=` (`T x = expr;` / `auto x = expr;`); **any bare declaration `T a;` is an error** (including `C c;` / `Point p;` / `S s;` (even with a zero-argument ctor) / `T[N] a;` / `T[] s;` / `Empty e;`). A struct has an **implicit default constructor** when it has no user constructors and all fields are default-constructible (see R03.8); a user-declared constructor of any kind (including `implicit`, copy/move) suppresses it. The implementation/rules synthesize it only when fields need construction; POD structs and empty structs do not thereby gain the bare-declaration spelling.
9. A `class` / interface handle MUST be written as `C c = null;` / `C c = new C(...);` / `C c = new C;` / an existing handle (copy or `move`); there is no implicit null.
10. When a struct has no zero-argument constructor, it MUST be written as `S s = S();` / `S s = S(...);` or aggregate initialization `S s = {...}` (only without user ctors); when a zero-argument callable constructor exists (including the implicit default), `S s = S();` MAY be written; `S s;` MUST NOT be written.
11. No flow-sensitive definite-initialization analysis is performed; "declarations must be initialized" guarantees there are no uninitialized locals.
12. A `class` object is zeroed first upon `new`, then the initializer list/constructor body runs; the concrete layout/RC is defined by 04.
13. `this` MUST NOT be published during construction.
14. **Empty struct / ZST** (00 Decision 107): an empty struct is a POD; `Empty()`, `Empty e = {};` (struct aggregate), `Empty e = Empty();` are all legal; there are no fields to construct. A bare `Empty e;` always reports `E_SEMA_MISSING_INITIALIZER`; an empty struct MAY have user constructors; with a user zero-argument constructor, write `Empty e = Empty();`, and bare declarations are still forbidden.
15. **`const struct`** (00 Decision 109): fields MAY be written during construction (constructors/initializer lists/copy/move hooks), and private non-const helpers MAY be called to write `this`; after construction completes, all instance fields are read-only, and public instance methods MUST be const. Detailed rules are in 11 S11.4.R03.

### S07.2.R04 Destruction
1. Each type has at most one destructor: `~Name()`; no parameters, no return type, cannot be overloaded.
2. The destructor runs when the object's lifetime ends:
   - `struct`: scope exit;
   - `class`: strong RC drops to zero.
3. Destruction order:
   - First the user destructor body runs;
   - Then fields are released in **reverse declaration order**;
   - A class object's memory is released last.
4. Destruction is not called manually; the class descriptor calls this class's destructor, with no base-class chain.
5. Destructors are implicitly `noexcept`; exceptions MUST NOT escape (escaping → terminate); they MUST NOT be called manually. `return` MUST NOT be used inside a destructor body (field release runs automatically after the function body, and an early return would skip those releases).
6. Setting a class handle to `null` only decrements the reference count and does not directly call the destructor.
7. **Destructor visibility**: it MAY be `public` / `private`; at run time it is always called through the class descriptor and does not depend on source-code visibility; a private destructor does not prevent RC release, but forbids explicit calls from source code.
8. **ZST** (00 Decision 107): an empty struct's destructor has no fields to release; a user destructor body still runs once. Destruction of an empty struct is a no-op (when there is no user destructor) and produces no extra cleanup.

### S07.2.R05 Copy, move, and manual lifecycle

1. A `struct` by default (with no lifecycle hooks) derives copy/move/destruction field by field; when a member declares a manual hook, the derived operation calls that member's corresponding hook (S07.4.R07). `clone()` is still an explicit deep copy (S07.2.R06). Copying a `class` handle is retain, and moving is handle transfer; `class` does not derive field-level copy/move.
2. If a struct declares any of the following hooks, the struct enters **manual lifecycle mode**:
   - copy constructor: `S(const ref S other)`
   - copy assignment: `void operator=(const ref S other)`
   - move constructor: `S(move S other)`
   - move assignment: `void operator=(move S other)`
   - destructor: `~S()`
3. Manual mode requires the user to supply the full set:
   - copy ctor + copy assignment are required, unless `nocopy` is declared;
   - move ctor + move assignment are required, unless `nomove` is declared;
   - a destructor is required;
   - missing an unexempted hook → compile error; declaring a hook exempted by `nocopy` / `nomove` → compile error;
   - no move→copy fallback is provided; no hook is derived automatically.
4. An ordinary struct (no hooks) still derives field by field; `nocopy` / `nomove` MAY be used on an ordinary struct to delete the corresponding operation; copying a `class` handle is still retain and moving is handle transfer; `class` cannot declare copy/move hooks, but MAY have a user destructor (S07.2.R03/R04); there is no base-class destructor chain.
5. Manual hook rules:
   - copy/move hooks MAY throw exceptions (e.g. `OutOfMemoryException` on allocation failure) and MAY declare `noexcept`; destructors are implicitly noexcept, and an escaping exception → terminate; a fallible deep copy MAY still use `clone()`; safe `std.mem.take`/`take_or_default`/`replace` require `nothrow_moveable`/`nothrow_default`/`nothrow_assignable` (10), otherwise only `unsafe`/type-specific APIs can be used;
   - a copy/move ctor zero-initializes non-const fields first, then the function body assigns them; const fields MUST be initialized in the initializer list or use a default initializer and cannot be assigned by the function body; in a copy/move ctor, const fields MUST reflect the source value (11-const.md S11.2.R02.5);
   - the copy/move assignment function body is fully responsible; self-assignment is handled by the author; when const fields are present, the whole object MUST be rebuilt or const fields handled explicitly;
   - after the destructor body runs, fields are automatically destructed in reverse declaration order; authors MUST NOT manually destruct fields;
   - the move ctor is responsible for leaving the source object in a destructible state; tracking of the moved-from state is in S07.4.R02;
   - `operator=` returns `void`; chained assignment is not supported;
   - hooks are only for structs; manual-mode types are not POD and do not enter the C ABI.
6. Generics/containers/arrays MUST call T's hooks when copying, moving, or destructing T; `copyable(T)` / `is_pod(T)` / `has_default(T)` are determined by hooks (10).
7. Copy/move assignment with `const` fields follows `11-const.md` S11.2.R02: non-manual types are rebuilt as a whole; manual types are the user's `operator=` responsibility.
8. `clone()` is still an ordinary user function and does not participate in implicit copying; manual types MAY provide clone for a fallible deep copy.
9. Migration: a type that only writes a destructor now triggers manual mode; it MUST add a move ctor/assign, or declare `nocopy nomove`, etc.
10. **ZST** (00 Decision 107): an empty struct has no fields, and the derived copy/move/assign/dtor are no-ops; user hooks and `nocopy`/`nomove` still take effect per this section's rules. After moving an empty struct, the source is still in the language state of moved-from, but this cannot be observed at the byte level; reassignment restores usability.

### S07.2.R06 Explicit clone
1. `clone` is an **ordinary user function/method**, not a language built-in operation, and does not participate in implicit copying.
2. The language does not require a type to have `clone`, nor does it call it automatically.
3. `clone` MAY return:
   - `T` (cannot fail);
   - `Result<T, E>` (fallible; propagating with `?` is encouraged);
   - `Option<T>` (absent/not copyable).
4. `clone` SHOULD NOT abort for convenience; recoverable failures should return `Result`/`Option` for the caller to handle with `?`/`match`.
5. Copying a class handle is not clone; when a deep copy of a class object is needed, explicitly provide a `clone` method.
6. For move-only types, `clone` is the explicit entry point for copying the resource (if the type provides it).

### S07.2.R07 Interfaces and generics
1. Both `struct` and `class` can declare that they implement an interface:
   - `struct` satisfies statically and produces no interface value;
   - `class` implements dynamically and can be used as a `dynamic I` value.
2. The concrete rules are in 09 Interfaces.
3. Each class independently declares interface conformance; no derived class inherits conformance.
4. Generic parameters can be bounded by `T: I` and compile-time predicates (10 S10.6.R03); 0.1 does not add storage-mode/class bound atoms.
5. Field member promotion (`promote`, 03 S03.2.R03) does not satisfy an interface: promoted methods/fields do not enter conformance (`: I` / `extend T with I`), do not enter itable/`dynamic I` dispatch, do not participate in generic bound satisfaction, and do not enter the extension method candidate set (03 S03.2.R03.11). Fields of generic `struct`/`class` resolve the promoted set **per instantiation** (03 S03.2.R03.12, 10), and diagnostics name the instantiated type.

### S07.2.R08 `implicit` conversion constructors

1. `implicit` is a hard keyword; it is only allowed to declare a single-parameter constructor inside a struct or class body:
   ```mu
   struct T {
       implicit T(S s) { ... }
       implicit T(const ref S s) { ... }
   }
   class C {
       implicit C(Elements<int> xs) { ... }
   }
   ```
   The parameter can only be by-value `S s` or `const ref S s`, and MUST NOT be `ref`/`move`; there can be only one parameter; union/variant MUST NOT declare `implicit`. An `implicit` constructor is still an ordinary constructor: for structs, explicitly writing `T(s)` is always a legal call; for classes, the explicit construction spelling is still only `new C(...)` (`C(...)`/`C{}` are still errors), and a class's `implicit` constructor allocates and constructs a new object with `new C(arg)` semantics only at implicit conversion points (allocation failure throws `OutOfMemoryException`; construction exceptions propagate as usual).
2. One struct or class MAY declare multiple `implicit` constructors (distinguished by source parameter type); duplicate declaration with the same parameter type (after removing `const ref`) is a declaration error; at a conversion point the candidate MUST be uniquely determined, otherwise it is an ambiguity error (04 S04.6.R04, 06 S06.3.R01).
3. Any user constructor (including `implicit`, copy/move) suppresses the implicit default constructor (R03.8): for a struct it suppresses the implicit default `T()`, and for a class it suppresses the synthesized zero-argument constructor (zero-argument `new C` is only available when another zero-argument constructor overload exists); a struct with an `implicit` ctor has a user constructor and cannot use `{...}` aggregate initialization.
4. Conversion rules:
   - At most one user-defined conversion; chained user conversions `S → T → U` are forbidden;
   - The source expression first matches the constructor parameter type via built-in implicit conversion, then the `implicit` constructor is called; ranking: exact match > built-in conversion > `implicit` construction; multiple feasible candidates of the same rank → ambiguity;
   - A `const ref` parameter accepts lvalues, prvalues, and `move x` per 06 S06.1.R02; an argument (lvalue or prvalue) convertible via `implicit` construction is materialized into a full-expression temporary place and then bound to that `const ref` (`move x` bound to `const ref` does not move the source);
   - The conversion construction completes in one step without extra copy/move (`nomove` targets are usable; struct is constructed in place, class is equivalent to `new C(arg)`: the result is a newly allocated RC=1 object handle, and the temporary is held/released per class handle rules); exceptions during construction propagate normally.
5. Allowed contexts: `T x = expr;` (T may be a struct or class type), function/method/constructor/`new` arguments, `return expr;`, aggregate field/named initialization values, array literal element initialization. Excluded: assignment statements `x = expr;`, operator resolution (06 S06.2.R03.5), generic bound satisfaction (10 exact match), `as`, interface conformance, `auto` deduction.
6. Existing explicit prohibitions are unchanged (unless a specific type declaration explicitly marks `implicit`): `String` does not implicitly convert from a C pointer, `Option`/`Result` do not implicitly convert on error, and user types do not implicitly convert to `dynamic I`.

## 3. Initialization

### S07.3.R01 Local declarations MUST be initialized
1. A local variable MUST be initialized at declaration with `=`; there are only two forms (likewise for `const`):
   - `T name = expr;` / `const T name = expr;`;
   - `auto name = expr;` / `const auto name = expr;`.
   The direct-initialization declaration syntax `T name(...)` / `T name()` is not provided (construction is always written as a `T(...)` / `T()` expression); neither is the bare declaration `T name;`.
2. The following are legal:
   ```mu
   int x = 0;
   int y = f();
   Point p = {};
   Point q = Point(1, 2);
   int[4] a = [];
   int[4] b = [1, 2];
   T[] s = [];
   T[] t = null;
   C c = null;
   C d = new C(...);
   ```
3. The following are errors (all report `E_SEMA_MISSING_INITIALIZER`, unless marked as a syntax error):
   ```mu
   int x;          // no initializer
   Point p;        // POD with no constructor
   C c;            // class handle uninitialized
   int[4] a;       // static array uninitialized
   T[] s;          // dynamic array handle uninitialized
   S s;            // error even if S has a zero-parameter constructor
   Empty e;        // ZST is also an error
   S s();          // no direct-initialization declaration syntax (parsed as a function declaration or reported as an error)
   ```
4. **No zero-parameter-constructor exception**: even if the struct has a user-declared or implicit zero-parameter constructor, `S s = S();` or `S s = ...;` MUST be written; `S s;` is always an error.
5. No flow-sensitive definite-initialization analysis is performed; every local is either initialized within its scope or unusable.
6. The moved-out state is still tracked separately: after a move the variable cannot be read / have a reference taken / be moved out again until it is reassigned. Control-flow merge: a variable is considered moved-out only if all reachable paths move it; when some paths move it, it is treated as not moved out; reassignment restores usability.
7. Escape hatch: only explicit operations under `unsafe` can bypass this rule; reading an uninitialized value is UB (ub.md UB-06). 0.1 does not provide local `uninit`; when uninitialized storage is needed, use `std.mem.alloc_object` / raw allocation + `construct_at`.
8. **Empty struct** (00 decision 107): `Empty e;` is always an error; write `Empty e = {};` (struct aggregate) / `Empty e = Empty();` / aggregate initialization. An empty struct has no fields to construct and does not trigger implicit zero-parameter constructor synthesis.
9. `auto`: `auto x = expr;` infers from the expression type (does not trigger an `implicit` conversion: when `implicit T(S)` exists, `auto x = s;` is still `S`); `auto a = [1, 2, 3]` infers `int[3]`; `auto a = {}` / `auto a = null` have no expected type and are errors.

### S07.3.R02 Constructors and field initialization

1. When a constructor runs, the object storage is **zeroed first**, then field initialization / the initializer list and the function body execute in declaration order; when a field's type has a zero-parameter constructor and it is not explicitly initialized in the initializer list, that constructor is called (C++ default member construction).
2. A field that is neither initialized nor assigned in the initializer list / function body: if it has a zero-parameter constructor it has already been initialized by the constructor call, otherwise it keeps its zero value/default; therefore after a constructor returns normally, all of `this`'s fields are initialized.
3. `new C(...)`:
   - allocate the object;
   - zero the storage;
   - RC = 1;
   - execute the constructor.
4. `S(...)` construction of a `struct` likewise zeroes the fields first and then executes the constructor; a POD local with no constructor cannot be declared with `S s;` (S07.3.R01); in raw storage / field semantics, unconstructed storage is treated as uninitialized.
5. `S s = {}` / `S s = { ... }` follow aggregate initialization rules (only for structs with no user constructor; types with a user ctor, including `implicit`, can only use `S(...)` / `S()`); omitted fields are filled per "explicit > default member initializer > recursive default `Field()`"; a const field with no default that is not supplied is an error.
6. Failure to allocate a class object → throws `OutOfMemoryException` (`Exception`); it is not null, and not an undiagnosed abort.
7. There is no base-class construction; the construction order is this class's fields in declaration order → this class's constructor body.
8. **Implicit/synthesized zero-parameter constructor**: when a struct/class has no user constructor there is an implicit default constructor/default value: default member initializers are applied in declaration order, field types that are default-constructible take their default value `Field()`, a const field with no default → compile error; the remaining fields are zero values. If the user declares any constructor (including `implicit`, copy/move; even if all require parameters), it suppresses the implicit default constructor, and then `T()`/`new C` are usable only when a user constructor overload callable with zero arguments exists; the implicit default holds only when all fields are default-constructible (otherwise `has_default` is false and `T()` reports an error). When a class has no user constructor, `new C`/`new C()` use that synthesized zero-parameter constructor. POD structs and empty structs do not thereby acquire the bare declaration spelling `S s;` (S07.3.R01); see S07.3.R03 for `T()` semantics.
9. `this` MUST NOT be published during construction.
10. **ZST** (00 decision 107): an empty struct has no fields; construction executes only the user constructor body (if any) and writes no bytes. `Empty()` / `Empty e = {};` (struct aggregate) / `Empty e = Empty();` produce a zero-sized value; copy/move construction has no fields to copy.

### S07.3.R03 zero initialization
1. unit-level static storage is zero-initialized first (15 Modules); runtime-initialized unit objects (complex unit consts and `unsafe` unit variables with initializers) are then constructed/cleaned up per 15 S15.7.R01; a bare-declared `unsafe` unit variable stays zero-initialized and has no runtime initializer (15 S15.7.R02).
2. The object storage of `new C` is zero-initialized; elements of `new C[n]` are zero-initialized/default-constructed.
3. The class/struct constructor zeroes the fields before running.
4. Local variable declarations are **not automatically zero-initialized**; but locals MUST be initialized: `int x = 0;` / `Point p = {};` / `Point p = Point();` / `C c = null;`. All bare declarations `T a;` are errors.
5. `T[N] a;` is not zero initialization; `T[N] a = [];` or `[e...]` initialization MUST be written; `T[] s;` is an error, write `T[] s = null;` or `T[] s = [];`.
6. Default value table (`T()` for `is_value(T)`; `T` is limited to named types/aliases/generic parameters/builtin scalar names):
   - scalar: 0 / false / 0.0;
   - enum: the first declared member (03 S03.3.R04);
   - pointer / function pointer / delegate: `null`;
   - struct (no user ctor): in declaration order, explicit > default member initializer > recursive default `Field()`; a const field with no default makes construction unavailable;
   - union: all-zero bytes (reads are layered by validity);
   - variant: the first alternative per the default rules;
   - static array: element-wise default values;
   - `String`: `""` (internal pointer null, len 0);
   - dynamic array / class / interface: default value `null` (not `T()`; a class zero-parameter construction is written `new C`);
   - `{}` is only for struct/union aggregate initialization; arrays use `[...]`; an empty dynamic array uses `[]`; zero-filling is not implicit in every context; `T{}` is not an expression.
7. The `T` of `T()` does not accept inline composite types (`int[10]()` / `int[]()` / `int*()`); concrete array defaults are written `int[10] a = [];` / `int[] a = null;`; generic `T()` holds per the table above when instantiated as an array/pointer or other defaultable type.

### S07.3.R04 Initialization of aggregates and arrays
1. Because locals must be initialized at declaration, **no flow-sensitive definite-initialization analysis is performed**.
2. struct:
   - no user ctor: `S s = {};` / `{...}` aggregate initialization (positional or named, rules in 03/04 S04.1.R03) / `S(...)` / `S()` initialize all fields;
   - user ctor (including `implicit`): only `S(...)` / `S()` / copy initialization with implicit;
   - a type with no zero-parameter constructor and not writable as an aggregate must receive a complete initialization at declaration.
3. static array:
   - MUST be initialized with `T[N] a = [];` or `[e...]` (`[...]` see 02 S02.2.R09); missing elements are filled with default values; `..`/`..=` range fill is supported;
   - MUST NOT declare `T[N] a;` and then fill it element by element to "initialize later";
   - `= []` first and then element-wise assignment is legal.
4. dynamic array:
   - `new T[n]` initializes elements per the element type's default value/constructor; `new T[n][N]` returns `T[][N]`, and `N` must be a compile-time constant;
   - `T[] s = [];` (empty, non-null) / `T[] s = [e...];` (exact length) / `T[] s = null;`; `T[][N] s = [];` is empty;
   - MUST NOT write `T[] s;`.
5. **Static arrays copy by value** (2026-12-12): when the element type is copyable, `T[N] b = a;`, `b = a`, passing as a by-value parameter, and returning by value are all legal and copy element-wise; when the element is not copyable it is a compile error. Aggregates containing a static array field copy per the field copy rules (S07.4.R01; when the element is not copyable, that field is not copyable). The elements of `T[][N]` are static arrays; `for row in ...` value binding copies the row, so use `for const ref row` to avoid the copy. For bulk or overlapping copies use `std.mem.copy_static(dst, src)`.
6. class handle:
   - `C c = null;` / `C c = new C;` / `C c = new C(...);` / an existing handle (copy or `move`);
   - MUST NOT write `C c;`, MUST NOT write `C()`, MUST NOT write `C{}`; `new C` and `new C()` are equivalent.
7. Fields/elements are the responsibility of construction/initialization; after a constructor returns, all fields of `this` are initialized (04.2.R02).
8. `unsafe` + `std.mem` raw allocation / `construct_at` is the only "allocate first, fill later" escape hatch; reading before writing is UB (ub.md UB-06). 0.1 does not provide local `uninit`.
9. **ZST** (00 decision 107): the aggregate/zero value of an empty struct is `{}` / `Empty()`; `Empty[4] a = [];` is legal and all-default, `sizeof(a) == 0`, element addresses are identical but indexing still performs bounds checks. `new Empty[n]` retains the length `n`, with a 0-byte element data area.

---


## 4. Copy / Move / Destruct

### S07.4.R01 copyability / Manual lifecycle

1. A struct **with no lifecycle hook**: copyability is derived from the fields:
   - all fields copyable (including fields that declare a copy hook) → copyable;
   - static array field → copies per element when the element is copyable (02 S02.2.R06.2); if the element is not copyable, the field is not copyable;
   - RC handle field → copy the handle + retain;
   - `Box<T>` / move-only field → the type is move-only;
   - `nocopy` → copying forbidden; `nomove` → moving forbidden.
   - Copying proceeds member by member per S07.4.R07: when a member has a copy hook it is called, managed fields are retained, and the rest are copied byte-wise.
2. A struct **with any hook**: enters manual lifecycle (07 S07.2.R05); copy/move/assignment/dtor are determined by the user hooks and not derived from fields. `nocopy` / `nomove` only exempt the corresponding hooks.
3. Copying a class handle = retain; the class object itself is not copied; a class cannot declare copy/move hooks but may have a user destructor (S07.2.R03/R04; no base classes/inheritance).
4. Copying a non-manual `struct` = field-level copy; when a member has a copy hook it is called (S07.4.R07), RC fields are retained, and class fields retain the handle.
5. `copyable` / `movable` are orthogonal: `nocopy` and `nomove` may appear individually or together; `copyable + nomove` (copy-only) is legal, meaning copyable but not consumable, and the value never enters the moved-from state.

### S07.4.R02 move

1. A struct with no lifecycle hook: move is derived by the compiler:
   - a member with no manual move hook: move bytes; managed handles transfer per type rules;
   - a member with a manual move hook: call that member's move constructor, and the source member stays in the moved-from state defined by the hook (no extra zeroing);
   - the remaining members are zeroed / set to `null`;
   - the source object's destructor runs once as usual, destroying the above state.
2. Manual lifecycle types: move calls the user move ctor / move assignment; the compiler does not copy bytes or zero anything; the source state is defined by the hook and MUST remain destructible; moved-from state tracking follows item 4.
3. Moving a class handle: transfers the handle, the source becomes null; RC is unchanged.
4. After a move the variable enters the moved-from state; before reassignment, reading / taking a reference / moving out again is a compile error. Control-flow merging uses **strict (may-moved) semantics**: if any path moves the value, after the merge it is considered possibly moved-out and MUST be reassigned before use; reading after a move on only some paths is a compile error. Reassignment restores usability (S07.3.R01.6).
5. Move does not perform atomic operations; moving/reading/writing a slot shared across threads is a data race (16 S16.3.R01.5, ub.md UB-07).
6. `nomove` types forbid move; `nocopy` types can still move (with hooks, per 03's exemption rules). `nomove` forbids any storage-level transfer, including NRVO on a constructed source, RC transfer, container relocation, temporary transfer, and `move` receivers; pure in-place construction (the source object never existed independently) is not a move and is still allowed.
7. An ordinary `ref` can be moved out of internally, but it MUST be reinitialized before **every return/throw path**, and MUST NOT leave the moved-out state behind (otherwise a compile error). To consume the caller's value declare `move T` and write `move x` at the call site; after a `move` call the caller's place is moved-from (a handle type is `null`), **including when the callee exits by throwing**. When the compiler cannot apply that effect on the exception path, the call requires `noexcept`/`unsafe`. While an ordinary `ref` is in the moved-out state, calling a function/allocation that may throw (constructor, `new T[n]`, non-`noexcept` call) is likewise a compile error, unless the operation is inside `unsafe`, or inside a try body whose **catch `Exception` covers all exceptions that the function may throw** (no exception escapes the function; the catch block must still obey reinit).
8. A move through a **non-constant index/pointer index** (`move a[i]`) is an unsafe operation: it is a compile error in safe code and MUST be performed inside an `unsafe` block; the author is responsible for guaranteeing that the element is unique and not continuing to be read through other aliases. Constant indices and whole-value moves are still tracked via the static moved-out state.
9. **Copy MUST NOT degrade to move**: a copy operation (by-value argument passing, return, assignment, container copy) MUST NOT call a move hook, MUST NOT zero the source or mark the source moved-out. The only thing allowed to skip a copy is **elision**: the target object is constructed directly in its final location, the source object never existed as an independent object, and no user hook is skipped. For a copyable type, `return x;` keeps copying; only `return move x;` moves.
10. The `move x` expression itself performs no action; it only designates `x` as a value that may be moved out of; the move happens at initialization, argument passing, return, or assignment. When `move x` is passed to a non-consuming `const ref` parameter no move occurs and the source stays valid and readable; only the selected consuming path (`move T` parameter, by-value move, etc.) actually moves out.
11. A moved value still exists and is destroyed once as usual; a moved-out source MUST NOT be read, have a reference taken, or be moved out again before reassignment. For manual types the compiler does not zero the source after the move completes; the source state is determined by the move hook, but it MUST be destructible (S07.2.R05.5). Under `for move`, the source state of container/array elements does not participate in the local moved-from static tracking and is handled per the definite representation of 05 S05.2.R04.19.
12. The rules in this section are **semantics**, not optimization advice: the compiler MUST NOT change which hooks execute, the number and order of destructor calls, or the source state in the name of reducing copies. Optimizations may only eliminate unobservable work on top of this (in-place construction where the source never existed, paired reference counting), and must provide evidence (`design_spec/performance-discipline.md`).

### S07.4.R03 assignment
1. Assignment of a `struct` with no lifecycle hook proceeds field by field:
   - retain/copy the new value;
   - release the old value;
   - self-assignment safe.
2. Manual lifecycle types: assignment calls the user copy/move `operator=`; the compiler does not do automatic field assignment; self-assignment is handled by the author.
3. Class assignment rebinds the handle:
   - new target +1;
   - old target -1;
   - self-assignment safe.
4. A prvalue RHS is not copied extra: at initialization it is constructed directly in the target location; at assignment a move assignment (movable) or copy assignment (`nomove`) is chosen per the type's capability, and MUST NOT call a move hook on a `nomove` type or zero a temporary.
5. Manual types typically write `operator=` with copy-and-swap or an equivalent safe ordering; non-manual types follow field order.

### S07.4.R04 Destruct

1. struct: on scope exit, and for `return`/`break`/`continue`, per the cleanup graph.
2. class: when the strong RC reaches zero.
3. Order:
   - user destructor body;
   - fields released in **reverse declaration order**;
   - the class object's memory is freed last.
4. Destructors are implicitly `noexcept`; exception escape → terminate; cannot be called manually.
5. Setting a class handle to `null` only decrements RC and does not directly call the destructor.
6. Destructors are not called manually; the class descriptor calls this class's destructor, with no base-class chain.
7. Hookless aggregates are destroyed member by member in reverse declaration order; when a member itself declares a manual destructor, its destructor is called (S07.4.R07). Moved-out values are destroyed once as usual.
8. Exception unwinding runs stack destructors in reverse scope order; only terminate/abort/UB does not run stack destructors, with resources reclaimed by the OS.

### S07.4.R05 Partial construction / failure
1. Before a constructor returns normally, the object is not externally visible.
2. If a constructor throws → already-constructed fields are destroyed in reverse order, the object's user destructor is not called, and no observable object is left behind; the exception propagates per 10.
3. If a constructor throws → already-constructed fields are destroyed in reverse order; the object's memory is freed.
4. terminate/abort in a constructor → stack destructors do not run, resources are reclaimed by the OS.
5. If a constructor fails through a `Result`/`Option` factory pattern, the factory is responsible for resource cleanup; the object itself is not constructed.

---


### S07.4.R06 Safety boundary of manual hooks

1. copy/move ctor/assign/dtor are safe declarations; any raw pointer/FFI/raw storage/`unsafe` operation inside a hook body MUST be within a lexical `unsafe` block; there is no implicit unsafe.
2. Hooks must obey the construction/move/destruction contract: fields are zero-initialized then assigned, all fields are initialized, the source object remains destructible after a move, fields are automatically destroyed after the destructor body, and fields MUST NOT be destroyed manually. The compiler is responsible for these checks.
3. If a hook body contains no `unsafe` and only calls safe APIs, then a logic error in the hook MUST NOT produce UB; possible outcomes are resource leaks, wrong logical state, deadlocks, OOM/stack overflow, or terminate (e.g. a destructor throwing).
4. A hook containing `unsafe` is a **safe abstraction boundary**: the author must guarantee that safe callers cannot trigger UB; the hook requires audit/conformance; callers do not need to write extra unsafe.
5. If the author cannot guarantee that boundary, the hook/type MUST NOT be exposed as a safe API; bugs in unsafe code are library implementation errors, not a license for UB in safe user code.

### S07.4.R07 Member hooks of hookless aggregates (decided: A)

1. Copy, move, and drop of hookless aggregates (struct / union / variant) are derived member-wise and call the manual hooks declared by members (2026-12-09 decision A, C++-style implicit member operations). The aggregate itself is still not a manual lifecycle type and does not require a full set of hooks.
2. **Copy**: if a member has a copy constructor → call it; if a member is RC/handle → copy the handle + retain; if a member is a hookless aggregate → recurse; POD → byte-wise copy. Copyability is recursively derived from members: if a member is not copyable, the aggregate is not copyable, unless the aggregate declares its own copy hook.
3. **Move**: if a member has a move constructor → call it, and the source member remains in the moved-from state defined by the hook; otherwise follow S07.4.R02.1 (byte move + zero the source). The source aggregate is still dropped once as usual.
4. **Drop**: if a member has a destructor → call it; managed member → release; hookless aggregate → recurse; POD → no-op. A variant drops only the current payload.
5. **Assignment**: if a member has a copy/move assignment → call the corresponding hook; managed member → release the old value + retain the new value; otherwise assign field by field.
6. This rule supersedes the earlier restriction "field tree contains user destructor → derived copy unavailable" (S07.4.R01.1): an aggregate containing manual-hook members is copyable/movable under the above rules, provided the members have the corresponding capability.
7. **union neither derives member hooks nor permits hook members (2026-12-11 revision, 00 decision 91)**: union members MUST be `packed_safe`/POD (02 S02.6.R03, 03 S03.4.R02.1); types with manual hooks (copy/move ctor/assign, destructor) or managed fields MUST NOT be union members—a union has no tag, cannot determine the active member, and cannot run the corresponding hook. The original 2026-12-10 reference-only exception is withdrawn; for tagged lifetime use `variant`, or manage it yourself with an explicit `{ tag; union { raw bytes } }` + `unsafe`. A POD union retains C-style value semantics (copyable/pass-by-value).

## 5. Examples

```mu
struct Point {
    int x, y;
    int length_sq() const { return x * x + y * y; }
}

Point p = {1, 2};
Point q = p;          // value copy
```

```mu
class File {
public:
    int fd;
    File(int f) { fd = f; }
    ~File() { close(fd); }
}

File f = new File(3);  // handle
File g = f;            // retain same object
```

```mu
struct Buffer {
    byte[] data;       // RC handle field
}

Buffer a = { ... };
Buffer b = a;          // field-wise copy; data handle retained
```

```mu
struct MoveOnly {
    Box<int> p;
    // move-only because Box is move-only
}

MoveOnly a = ...;
MoveOnly b = move a;   // source object zeroed
```

---


## 6. Open questions

1. The boundary between struct hooks and shared rules of class.
2. Copy-and-swap / partial-construction cleanup details for manual lifecycle hooks (17).
3. const/RC interaction of `String`/containers as struct fields (15/17).

## 7. Rationale (informative)

- struct is a value type: copy/move/drop are derived from fields; class RC/identity is in 08.
- Declaration/field baseline is placed in 03 to avoid repeating aggregate and full value semantics.
