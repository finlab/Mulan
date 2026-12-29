# 08 Class

Status: draft (class identity/RC/weak; `shared class` ARC/gate/capabilities; no class inheritance in 0.1; promote see 03 S03.2.R03)
Depends: 02 Types, 03 Aggregate, 07 Struct & value, 09 Interfaces, 11 Const, 13 Memory, 16 Concurrency
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S08.2.R01 ...

> This chapter defines the reference semantics of `class`: identity, RC/weak, nullability, and the ARC/gate mechanism of `shared class`.
> 0.1 **does not support class inheritance**: a class can only implement interfaces; it cannot be inherited from and has no base class.
> The declaration/field baseline is in 03; construction/destruction/copy/move rules are in 07; concurrency capabilities/entry points of `shared class` are in 16; class-specific rules are in this chapter.

---

## 1. Scope

This chapter specifies:

- class identity/equality, nullability;
- RC/weak for class objects;
- atomic RC, gate slot, `lock`, and `shareable`/`const_shareable` capabilities of `shared class`;
- the explicit absence of class inheritance; a class only implements interfaces;
- interaction of class with interface/default method.

This chapter does not specify:

- struct value semantics (07);
- interface default methods/dynamic I (09);
- generic constraints (10);
- C ABI/layout details (17).

---

## 2. Class semantics

### S08.2.R01 Identity and equality

1. `==` on `class` is identity comparison by default (compares object pointers); it cannot be overloaded as value equality.
2. Multiple class handles (and interface views) of the same object have identity equality when they point to the same object; comparison does not change dynamic type/RC.
3. `==` on `struct` compares contents, but the language does not generate it automatically: when value equality is needed, the type explicitly declares a static `operator==` (04 S04.5.R02.4, 06 S06.2.R03.11); `!=` may be derived from `==`.
4. `struct` is not required to have default value equality; `class` is not required to have value equality.
5. `null` comparison belongs to class/interface references; struct has no null.
6. Field member promotion (`promote`, 03 S03.2.R03) does not change class identity/RC/weak: `c.m(...)` desugars to `c.f.m(...)`; the class field is a handle, and the call acts on the field object through that handle; the promoted surface does not create a new object, does not add retain/release, and does not change nullability. Promoted names do not satisfy interface conformance, do not participate in `override` (S07.2.R07.5), and do not add symbols/vtable/itable, nor change class layout or descriptor (S08.3.R01.1, 03 S03.2.R03.11). `c.m` is likewise not a function value (06 S06.2.R01.8).

### S08.2.R02 Nullability

1. `class` / interface references **allow null by default**; `null` can be assigned and compared.
2. `struct` has no null.
3. Dereferencing a null class/interface reference MUST be checked in safe code; failure throws `NullReferenceException` (`Exception`) rather than producing UB; it can be explicitly `catch (Exception)`.
4. When explicit absence handling is needed, use `Option<C>`; weak reference reads/`w.upgrade()` always return `Option<C>` (`Some(strong handle)`/`None`); null is only used as handle representation/internal weak storage.
5. A compile option is provided for **stricter non-null checking/analysis**; that option cannot disable null checks or turn safe code into UB.
6. class/interface local variables MUST be initialized with `=`:`C c = null;` / `C c = new C;` / `C c = new C(...);` / `C c = existing;` / `C c = move existing;`; `new C` and `new C()` are equivalent; there is no implicit null, and the initializer cannot be omitted (bare `C c;` is `E_SEMA_MISSING_INITIALIZER`); the `C()` and `C{}` construction spellings are forbidden. An `implicit` class constructor does not change the explicit spelling: it only creates a new object as `new C(arg)` at an implicit conversion point (07 S07.2.R08, 04 S04.6.R04).
7. 0.1 **does not provide non-null types** (no `C!`/`NonNull<C>`/`dynamic I!`); `C`/`dynamic I`/function values/delegates can all be null; absence is handled with `if`/`match`/`Option`, or a runtime `NullReferenceException`.
8. Field member promotion (`promote`, 03 S03.2.R03.9) does not change the null rules in this section: when a class/interface field is null, a promoted call/field access throws `NullReferenceException`; promote adds no non-null guarantee to fields and does not bypass null checks in safe code.

### S08.2.R05 No class inheritance

1. 0.1 **does not support class inheritance**: a `class` cannot declare a base class. After `:` in `class C : I1, I2`, only interfaces may be listed; a class base class is a compile error.
2. All classes are closed types: there is no `final` / `sealed` / `open` class, no `virtual` / `override` / `abstract` / `super`, no base class construction/destruction chain, no derived class layout, and no class subtyping.
3. Dynamic polymorphism of a class is only through interfaces: a class explicitly implements interfaces; a `dynamic I` view dispatches according to interface conformance. Class member methods are not override targets.
4. `is` / `as` on a class handle only checks the exact class type; there is no class upcast/downcast. Interface conversions still follow 09.
5. Member visibility is only `public` / `private`; `protected` is no longer provided (there are no subclasses). Top-level `internal` remains library-visible.
6. A class cannot be inherited from and cannot inherit from another class; all classes are closed types.
7. A class has no base class subobject or inherited descriptor/vtable; its layout is only the object header + fields of this class (17 S17.2.R03, internal layout see `design_spec/runtime-abi.md` §14).
8. **Promoted methods are not inheritance**: field member promotion (03 S03.2.R03) is only the desugared call surface `c.m(...)` → `c.f.m(...)`; it produces no subtype/is-a relationship, introduces no base class, `override` target, or descriptor chain; `c` remains a `C` handle, and the receiver of `c.m` is the object `c.f` (S08.2.R01.6).

## 3. Reference counting and weak (class)

### S08.3.R01 Class object layout and RC

1. Class objects are allocated by the compiler and have no base class subobject; fields are stored in declaration order. The concrete layout of the object header/descriptor/itable see `design_spec/runtime-abi.md` §14.
   - `rc` follows 13 S13.2.R00: ordinary class is `non_atomic + sentinel`, `shared class` is `atomic + none` (weak is not used in 0.1);
   - The gate slot of `shared class` is lazily allocated: no mutex is allocated without `lock` (S08.3.R04);
2. A new object has strong RC = 1.
3. Copying a handle → RC +1; overwriting/leaving scope/null → RC -1.
4. Strong RC reaching zero → run this class's destructor, destroy fields in reverse order, then free memory; there is no base class destructor chain.
5. Ordinary `class` uses **non-atomic** RC; `shared class` uses **atomic** strong RC (weak references are not provided in this round, S08.3.R04). Sharing an ordinary class across threads still uses library-level `Arc`/synchronization types.
6. An ordinary class is not Send/Shareable and cannot cross task/thread; ARC of a `shared class` handle only guarantees copy/release safety, and whether it can cross tasks is determined by `shareable`/`const_shareable` (S08.3.R05).
7. `dynamic I` is a local view, not Send/Shareable; a `dynamic I` constructed from a `shared class` has its RC follow the concrete class's atomic path, but `dynamic I` itself still cannot cross tasks. 0.1 does not provide `shared I`; an interface value crossing tasks needs `as C` to return to the concrete shared class.
8. Memory order/atomic order details of RC are frozen by 13/16.
9. `as`/`is` class matching is exact-type; interface matching follows itable. There is no base descriptor chain/this adjustment.
10. Exception objects are `const class` (11 S11.4.R03); they have no gate; in 0.1, exception objects are ordinary classes (non-shared) using non-atomic RC.

### S08.3.R02 weak

1. `weak` is only used for class fields (or the `Weak<T>` library type, see S13.2.R04).
2. weak does not increment strong RC; an explicit weak read/upgrade returns `Option<C>` (target alive `Some(strong handle)`, otherwise `None`).
3. When the target is destroyed, weak is automatically cleared/set to null; the weak registry is maintained by the runtime.
4. weak cannot be used for interfaces (0.1); `weak const` is an error.
5. A weak field cannot `swap`; concrete restrictions see 03/07/08/13 later.
6. Cycles are not collected; they MUST be broken manually with weak. A leak is not UB.
7. weak for a class uses a non-atomic count; it is only for single-threaded use.
8. In 0.1 the object header uses `[strong:u32 | weak:u32]` (the same 64-bit word, per 13 S13.2.R00); strong/weak retain overflow → terminate/abort, no silent wraparound.
9. When strong reaches zero, the user destructor and field drops run; per S13.2.R00 the implicit weak sentinel is released; memory is kept alive by the weak count and freed only when `weak == 0`. Explicit weak read/upgrade returns `None` when strong is 0, never dangling.
10. A new object has `strong = 1`, `weak = 1` (implicit weak sentinel, S13.2.R00); the weak registry clears weak fields on destruction; the control block of the library type `Weak<T>` follows 13 S13.2.R04.
11. Explicit weak read/upgrade returns `None` (`Option<C>`) after the target is destroyed; `[weak x]` captures a weak reference; calling the lambda does not automatically upgrade and does not throw, and the body explicitly calls `x.upgrade()` to handle `Option` (06 S06.4.R03, 14).
12. Initialization/assignment of a weak field accepts a strong class handle (weak_retain) or `null` (clears the internal weak slot, meaning unchanged); the old value is `weak_release`; on class destruction the field is `weak_release`; copying/moving a weak handle only adjusts the weak count; external reads/upgrades always return `Option<C>`.
13. `w.upgrade()` returns `Option<C>`: `Some(strong handle)` if the target is alive, `None` if destroyed; explicit upgrade does not throw.
14. **weak of `shared class` is not supported in this round**: weak fields/weak references of shared class are unavailable; the race between the weak registry writing the weak slot and reading under the gate lock on target destruction is pending design. The `Weak<T>`/`WeakArc<T>` library types are unaffected.

### S08.3.R03 Threads
1. Ordinary `class` / `Rc` uses non-atomic RC and MUST NOT cross task/thread; `T[]` always uses non-atomic RC and is not Send/Shareable (13 S13.4.R01.6); the library owner of `String` uses atomic ARC in parallel builds and can cross threads; an `is_single_threaded` build may downgrade String to non-atomic (decision 80). The one-time reference transfer of a task-boundary exception record is an exception: it is accessed by the joining party only after the original task finishes, not concurrent sharing (14 S14.6.R01.8).
2. `Arc` uses atomic RC; cross-thread capability of `Arc<T>` follows 16 S16.1.R07/R08.
3. `shared class` uses atomic RC; handle copy/release may happen on any task; the last strong release runs the destructor on the task releasing it, and the destructor must be thread-agnostic.
4. Concurrent access capability of `shared class` fields/methods is determined by `shareable`/`const_shareable` (S08.3.R05); when neither holds, it is ARC-only and can only be used within a single task. `dynamic I` does not gain cross-task capability because the concrete class is a shared class.
5. Concurrent sharing of non-atomic objects is a data race/UB; 16 MUST reject known cross-thread paths at compile time.
6. The compiler may optimize away atomic operations when it can prove the object is thread-local; otherwise it keeps them atomic; the atomic RC/gate of `shared class` MUST NOT change observable semantics due to optimization.

---


### S08.3.R04 `shared class` declaration and object layout

1. `shared class C { ... }` is a class declaration with the `shared` modifier; `shared` is only allowed on class, not on struct/interface/enum/union. 0.1 does not provide `shared struct`, `shared I`, `unsafe shared`.
2. `shared class` uses atomic strong RC (weak is not provided in this round); the object header contains a lazy gate slot; concrete internal layout see `design_spec/runtime-abi.md` §14.
3. When the class body has no `lock` at all, the gate slot stays null and **no mutex is allocated**; the runtime gate is allocated only at the first `lock`. The gate's lifetime matches the object; on object destruction, if the gate is non-null it is destroyed.
4. Atomic RC follows 13 S13.2.R00 (`atomic`: retain Relaxed, release Release; final strong release AcqRel/acquire; strong counter overflow terminate). 0.1 does not provide weak fields/weak references of shared class (S08.3.R02.14); the weak count is unused.
5. ARC of `shared class` only guarantees handle copy/release safety across tasks; whether the object can cross tasks is determined by `shareable`/`const_shareable` (S08.3.R05). When neither holds, it is **ARC-only**: safe code can only use it within a single task.
6. When `dynamic I` is constructed from a shared class, its RC follows the concrete class's atomic path; `dynamic I` itself is still not Send/Shareable. 0.1 has no `shared I`; an interface value crossing tasks needs `as C` to return to the concrete shared class.
7. Construction/destruction of `shared class` must be able to run on any task; publishing `this` during construction makes `shareable=false` (direct forms are found by checking; indirect publication via FFI/unsafe is the author's responsibility). Field accesses in construction/destruction do not require `lock`; ordinary methods they call are still checked by ordinary method rules.
8. `shared class` is still not C ABI; the object header, descriptor, and gate slot layout are implementation-defined Mulan internal ABI (17 S17.2.R03, `design_spec/runtime-abi.md` §14).

### S08.3.R05 `shareable` / `const_shareable` capabilities

1. `shareable(C)` holds if and only if:
   - `C` is a `shared class`;
   - all fields (including private) have type `sendable & shareable`; a `const T` field is judged by `const_shareable(T)`;
   - public fields are `const` and of shareable type; all mutable fields are private;
   - all methods accessing mutable fields are inside `lock{}`, and the base expression of mutable field access is syntactically `this`;
   - no `ref`/`const ref`/raw pointer (`&` of a mutable field) to a mutable field escapes from `lock{}`, and no `move`/`take(move ...)` moves a mutable field out;
   - the constructor does not publish `this`;
   - generic arguments satisfy the above conditions.
   > Note: a shared class that only satisfies `const_shareable` must be written as `const T` when used as a field; a non-const `T` field requires `shareable(T)`.
2. `const_shareable(C)` holds if and only if `shareable(C)`, or:
   - all fields (including private) have type `sendable & shareable`; a `const T` field is judged by `const_shareable(T)`;
   - public fields are `const` and of shareable type; all mutable fields are private;
   - every `const` method only reads `const` fields and reads no mutable field; it returns no `ref`/`const ref` to a mutable field and forms no raw pointer to a mutable field;
   - the constructor does not publish `this`;
   - generic arguments satisfy the above conditions.
3. `sendable(C) = shareable(C)` (a class handle is copyable, and a copy may be retained after sending); `sendable(const C) = shareable(const C) = const_shareable(C)`.
4. `shareable(C) ⇒ const_shareable(C)`; when neither holds the object is ARC-only and cannot cross tasks.
5. Capability determination does not vary with `is_single_threaded`; the build only affects code generation of atomics/gate.
6. Capability inference failure is not a declaration error (except the public field/mutable field rules): a non-shareable private field, `other.field`, `self = this`, ref escape, constructor publishing `this`, const method reading a mutable field—all merely lower the corresponding capability to false. Diagnostics MUST give the failure reason chain (which field/method/access caused it).
7. A public mutable field is a hard error; a public field of non-shareable type is a hard error. ARC-only classes should put non-shareable fields in private.
8. Capability of a generic `shared class G<T>` is inferred per instantiation; when a public field uses unconstrained `T`: non-const `T` requires `T: sendable & shareable`, `const T` requires `T: const_shareable` (or errors per instantiation).

### S08.3.R06 `lock` statement and gate

1. `lock` is a contextual keyword: only in statement position `lock { ... }` does it apply; member names such as `Mutex::lock()` remain ordinary identifiers.
2. `lock{}` is only allowed in instance method bodies of a shared class: const methods may use it, constructors may use it; destructors, static, extension methods, interface default methods, lambdas, delegates, and `para` sections may not.
3. `lock{}` only locks `this`; there is no `lock(this)`/`lock(other)`/external lock object.
4. The gate is reentrant per **task**: the owner records task id + recursion count; nested `lock` in the same task only increments the count; when another task waits, it parks the task and does not occupy a carrier.
5. `return`/`break`/`continue`/`throw` leaving `lock` automatically releases it (including exception unwinding paths); only the outermost exit releases.
6. No yielding is allowed inside `lock` for now: directly writing `para`/`FiberGroup.spawn`/`std.thread.spawn` is a compile error; blocking calls follow the contract (debug builds check `lock_depth > 0` at scheduling yield points → terminate; release does not check).
7. The gate is allocated on first entry to `lock`; allocation failure throws `OutOfMemoryException`; a `lock` in a `noexcept` method that encounters OOM terminates. If the class body has no `lock`, the gate is never allocated.
8. Lock ordering/deadlock is a safety error, not UB; the compiler does not perform static lock-order checking.

### S08.3.R07 `const class`

1. `const class C { ... }` is a declaration-level read-only class; full semantics see 11 S11.4.R03.
2. Public instance fields MUST be `const`; public instance methods MUST be `const`; constructors/destructors/copy/move/whole-assignment lifecycle hooks are exceptions.
3. After construction, instance fields are read-only (including private ones and same-class objects obtained via `ref`/parameters); during construction/destruction/lifecycle only `this` is mutable, and private non-const helpers may be called to write `this`.
4. const methods and static methods treat any same-class object as a const view: no field writes, no calls to non-const methods; static factories create new objects with constructors.
5. `is_const(C)` is true; it is a declaration-level, shallow predicate and does not mean `sendable`/`shareable` or deep immutability.
6. 0.1 does not provide `const shared class`; `const class` is an ordinary class (non-atomic RC).

---

## 4. Storage mode differences (struct/class differences)

| Dimension | `struct` | `class` |
|---|---|---|
| Storage | inline | handle + heap |
| Copy | field-wise value copy | handle retain |
| Move | field-wise move | handle transfer |
| Field borrow | `ref s.field` borrows the field storage | `ref c.field` borrows object storage; during the borrow the handle MUST NOT move/drop/reassign; MUST NOT simultaneously `ref c`/`move c` (06 S06.7.R02.9) |
| Construction | `S(...)` / `S()` / `{...}` aggregate (`S s = {...}`) | `new C(...)` / `new C` / `null` (no `C()`, `C{}`) |
| Identity | none | yes |
| `==` | explicit value equality required | identity by default |
| null | none | nullable/`Option` (07/08/13/09) |
| weak | unsupported | supported (class field) |
| Destruction timing | scope exit | RC reaches zero |
| Interfaces | static conformance | dynamic interface value |
| Inheritance | unsupported | **unsupported** (can only implement interfaces) |
| C ABI | yes (POD) | no |
| Dynamic dispatch | none | only through interfaces |
| Array element | inline/POD | handle |
| Default visibility | public | public |
> These differences come from storage mode, not from two separate object models.
>
> Both `struct` and `class` support static methods (`static ret name(...)`); a static method has no `this`,
> is called as `Type.method(...)`, cannot be called on an instance, and does not enter an interface/itable. For the full rules see 06 S06.2.R04.
> 0.1 provides no static data members or companion objects; type-level read-only values use a unit `const`, and runtime state uses an explicit `App`/`Context`.
>
> `shared class` is a declaration form of class: identity/RC/weak/interface semantics are the same as an ordinary class, but RC is atomic, the object header has one extra gate slot, and fields/methods are constrained by the `shareable`/`const_shareable` capabilities (S08.3.R04–R06); it is not another storage mode.

---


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
shared class Counter {
private:
    int n;                       // mutable fields MUST be private
public:
    const String name;           // public fields MUST be const + shareable
    void inc() { lock { n += 1; } }
    int get() const { lock { return n; } }
}
// Counter's RC is atomic; when there is no lock no gate is allocated; when there is a lock it is allocated on first entry.
// shareable(Counter) depends on field/method checks; const_shareable looks only at const methods.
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
MoveOnly b = move a;   // source object is zeroed
```

---


## 6. Open questions

1. Precompiled/DSO metadata for class descriptor/itable (17).
2. Weak references to `shared class` (interaction between the weak registry and the gate when the target is destroyed).
3. Whether `const_shareable` should be relaxed to field-level read/write-set analysis (a const method may lock-read mutable fields, and all writers also lock).
4. Support for shared class/gate on freestanding targets (spin gate or compile-time rejection).
5. Interaction of OOM on the first gate allocation with `noexcept`; whether to preallocate at `new` instead.
6. `shared I` and static capability carrying of interface values across tasks (not done in this round).

## 7. Rationale (informative)

- class is a reference type: identity, RC, weak; 0.1 does not do class inheritance, and struct value semantics are in 07.
- The declaration/field baseline is in 03, construction/destruction/copy/move are in 07, and class adds only reference semantics in 08; class dynamic polymorphism goes only through interfaces.
- `shared class` is an opt-in ARC mechanism, not the default: an ordinary class is still non-atomic and pays no gate/atomic cost; `shareable`/`const_shareable` are compiler-derived capabilities, not established by declaration alone.
- The gate slot is fixed and lazily allocated on `lock`: layout is stable (adding/removing a `lock` in a private method does not change the object size), and ARC-only objects without `lock` do not allocate a mutex.
