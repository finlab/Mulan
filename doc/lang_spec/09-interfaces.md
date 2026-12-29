# 09 Interfaces

Status: draft (`dynamic I` core; sealed interface and member-level visibility (no internal) added; `shared I` not provided in 0.1; the RC of `dynamic I` from a `shared class` goes through the atomic path)
Depends: 02 Types, 03 Aggregate, 07 Struct & value, 08 Class, 10 Generics, 11 Const, 12 Extension
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S09.1.R01 ...

> This chapter defines nominal interfaces, static conformance, default methods, interface inheritance, dynamic interface values `dynamic I`, object safety, and conversions.
> For the complete rules of retroactive conformance via `extend D with I;`, see `12-extension.md`; this chapter defines only interface semantics.

---

## 1. Scope

This chapter specifies:

- interface declarations, members, and method signatures;
- nominal conformance (static conformance);
- default methods and interface inheritance;
- the meaning and restrictions of `Self` in interfaces;
- the syntax, object model, nullability, RC, and identity of `dynamic I`;
- per-member object safety rules;
- downcasts with `is` / `as`;
- boundaries with C ABI, concurrency, const, and extension.

This chapter does not specify:

- generic parameters, bounds, and monomorphization details (10);
- expression/statement/call syntax (04/05/06);
- the error model and the `Exception` interface API (14);
- the complete visibility/import rules (15);
- `sendable`/`shareable`/thread boundaries (16);
- C ABI/layout details (17);
- the complete rules of retroactive conformance via `extend D with I;` (12-extension.md).

---

## 2. Terminology

| Term | Meaning |
|---|---|
| interface | a named, nominal method contract; has no fields |
| static conformance | a type satisfies an interface at compile time; produces no interface value |
| dynamic interface value | a `dynamic I` value; stores an object pointer and an interface table |
| dynamic-capable | the property that a member of an interface can enter the `dynamic I` itable; determined per member |
| dispatchable member | a method callable through `dynamic I`; its signature contains no `Self`, and its default body does not depend on the implementer |
| static-only member | a method that does not enter the itable and can only be called statically through a concrete type |
| default method | a method with a body inside an interface |
| interface inheritance | `interface J : I`; J's method set includes I's |
| receiver | the implicit `this` in a method call |
| `Self` | within an interface, refers to the eventual implementing type |

Terms are entered in `appendix/glossary.md`.

---

## 3. Syntax

### S09.3.R01 Interface declaration

1. Interface declaration forms:

  ```text
  interface Name [<T, ...>] [: Super, ...] { ...members... }
  sealed interface Name [<T, ...>] [: Super, ...] { ...members... }
  ```

2. An interface is a top-level declaration and may have `internal` (library, default) / `private` (unit) / `public` (outside library) visibility (complete rules in 11); modifier order is `[private|internal|public] [sealed|open] interface`, with `open` by default.
3. An interface body may contain instance methods/default methods and **static methods / static binary operator declarations**; it MUST NOT contain fields, constructors/destructors, nested types, static fields/static constants. Static members are used only for static conformance, generic bounds, and static calls through a concrete type; they do not enter the itable.
4. An interface may have type parameters and const value parameters; methods may also have method-level type parameters; generic interface methods can only be called statically (S09.4.R08).
5. Interfaces are nominal: conformance can only be declared explicitly and MUST NOT be inferred from method shapes.
6. **sealed interface**:
   - Interfaces are `open` by default; implementers of a `sealed interface` and its direct child interfaces can only be in the same library (a top-level directory under the search root);
   - Direct child interfaces of a sealed interface MUST be `sealed`; class / struct implementers MUST be in the same library as the interface;
   - Struct implementers do not produce `dynamic I` values, so the runtime family of `match`/catch includes only class implementers; struct implementers can still be used in static bounds/generics;
   - The compiler enumerates the sealed family; no `permits` is written; it is used for `match` exhaustiveness, not for exhaustive catch;
   - The sole exception root `Exception` remains `open`, otherwise users cannot define exceptions;
   - No `final interface` is provided.

### S09.3.R02 Members

1. A bodyless method: `[virtual] ret name(params) const?;`; **virtual by default**.
2. A default method (with a body): `[virtual] ret name(params) const? { ... }`; **non-virtual by default**, overridable only with explicit `virtual`.
3. A child interface writes `override` for a virtual method: `override ret name(params) const? ...`; `final override ret ...` means the method becomes non-virtual from that interface onward.
4. `final` can only appear together with `override`, and a final override MUST have a default method body; a `final` method MUST NOT be overridden by subsequent child interfaces.
5. The receiver is implicit; member declarations MUST NOT write a receiver parameter (there is no such form as `Self c`).
6. An interface may declare operator members (06 S06.2.R03): **binary operators MUST be static**; unary/compound assignment/`[]` may be instance members. The same operator may have multiple signatures (overloaded by parameter type); the implementing type MUST provide a matching declaration for each. Operators are used only for static conformance/generic bounds; `dynamic I` values do not use operator syntax.
7. `Self` may appear in parameters, return types, and default method bodies; see S09.4.R07 for the rules.
8. Interface members are always public; no member-level visibility section is provided inside an interface body (`public:`/`private:`/`internal:` are all errors).
9. 0.1 no longer uses the `abstract` concept/keyword; "bodyless" is what the interface requires of implementations, and such methods are virtual by default.
10. **Static members**:
    - Forms: `static ret name(params);` or `static ret name(params) { ... }` (default implementation); only methods are allowed, not static fields/constants.
    - In 0.1, static members **do not overload**: within the same interface, static members with the same name have only one signature (overloading of instance members is covered in item 11).
    - MUST NOT have `const`/`virtual`/`override`/`final`; static unary/compound assignment/`[]`/`=` are not allowed. Static operators can only be binary arithmetic/bit/shift/comparison, with exactly two parameters, at least one of which is `Self`; comparisons return `bool`; static operators remain declaration-only and do not provide a default body.
    - Static members do not enter the itable; `dynamic I` values cannot call static members; there is no `virtual`/`override`/`final`; a static member with the same signature in the implementing type overrides the default body at compile time; static members are not function values (06 S06.2.R04.4).
    - `Self` in a static signature is replaced by the eventual implementing type; static members of the implementing type MUST be public.
    - A bodyless static member is a pure requirement, and the implementing type MUST provide a static member with the same signature; a member with a default body may be omitted, or overridden by a member with the same signature in the implementing type.
    - Static members are inherited together under interface inheritance; a child interface may declare a static default body with the same signature as an explicit resolution. Lookup, ambiguity, and explicit qualification for `T.f()` / `I.f()` uniformly follow S09.4.R13 (including the static member clauses); no derived-first or declaration-order-first rule applies.
    - Static methods may declare method-level type parameters (`static U make<U>(...)`), with the same rules as instance/struct static methods: the parameters are valid in the signature/body/bounds, may reference enclosing interface type parameters, and MUST NOT shadow them; generic default bodies are monomorphized per call and support `T.f<U>()` and `I<...>.f<U>()`. Support for using `Self` in the signature/body of method-level generic default bodies is pending.
11. **Overloading**: interface instance methods/default methods may be overloaded by parameter types and patterns (06 S06.3.R01). Each signature is an independent member with an independent itable slot; the implementing type MUST provide a matching declaration for each; `override` / `final override` match by signature (an override with the same signature overrides all visible parent methods); `dynamic I` calls select from the interface's candidate set according to argument types/patterns; an overloaded name cannot be used as a function value. 0.1 does not provide overloading distinguished solely by return type, `noexcept`, or `const`.

### S09.3.R03 Conformance declaration
1. A struct / class declares the interfaces it satisfies at its declaration (with type arguments and const value arguments):

  ```text
  struct S [: I1, I2] { ... }
  class C : I1<int>, Fixed<int, 4> { ... }
  ```

2. The `:` list of a `class` / `struct` may contain only interface names or interface instantiations; no class base class may appear.
3. 0.1 does not support class inheritance; neither class nor struct can be inherited or used as a base class.
4. Only struct / class declarations declare conformance; enum / union / variant MUST NOT declare it (0.1).
5. Besides `:` in a type declaration, 0.1 also provides the standalone conformance declaration `extend T with I;` (see `12-extension.md`); it only declares the conformance relation and adds no methods.
6. Each type independently declares its own conformance; there is no derived-class inheritance.

### S09.3.R04 Interface inheritance

1. Form: `interface J [<T, ...>] : I1, I2 { ... }`.
2. Inheriting multiple interfaces is allowed.
3. J's method set = its own methods + inherited methods, distinguished **by the identity of the declaring interface**:
   - A bodyless method is virtual by default and can be overridden by a child interface; one `override` overrides all visible virtual parent methods with the same signature;
   - A `final override` makes the method non-virtual from that child interface onward; subsequent child interfaces MUST NOT override it;
   - A default method with a body is non-virtual by default; only explicit `virtual` makes it overridable;
   - Non-virtual methods **do not merge and do not override**;
   - Under single inheritance, a child interface MUST NOT redeclare a non-virtual method with the same signature;
   - Under multiple inheritance, a conflict among non-virtual methods with the same signature MUST be resolved by an explicit declaration in the child interface (S09.4.R13);
   - Without `override`/a resolution declaration, multiple methods with the same name remain independent, and calls MUST be explicitly qualified.
4. `Self` always refers to the eventual implementer; interface inheritance MUST NOT rebind `Self` to another type.
5. `J : I` establishes an interface subtype relation: `dynamic J` can implicitly convert to `dynamic I`.
6. `virtual`/`override`/`final` can only be used on interface methods; class methods have no override semantics (08).

### S09.3.R05 Dynamic interface type

1. The type of a dynamic interface value is written `dynamic I` or `dynamic I<Args>`.
2. `dynamic` can only be combined with an interface; `dynamic C` (class) is an error.
3. `dynamic I` is a value type (two words) and may be null.
4. `dynamic` is a hard keyword.
5. `dynamic I` is a local view, not Send/Shareable; cross-task sharing/thread safety awaits redesign. 0.1 does not provide `shared I`; the RC of a `dynamic I` constructed from a `shared class` goes through the atomic path, but the static type still carries no cross-task capability. The one-shot transfer of exception records at task boundaries (14 S14.6.R01.8) does not make `dynamic I` Send/Shareable.
6. `I` alone is not a runtime storage type: write arrays as `dynamic I[]`, not `I[]`.
7. `dynamic I` may be null; null has no object and does not involve RC; `Option<dynamic I>` is legal.

### S09.3.R06 Visibility
1. The interface declaration itself may have `internal` (library, default) / `private` (unit) / `public` (outside library) visibility; the defaults and cross-unit/library rules are defined by 11.
2. Interface members are always public, with no per-member visibility; member-level `private`/`internal` declarations are errors.
3. Implementing members MUST satisfy the visibility requirements of S09.4.R08.

### S09.3.R07 Extension declarations
1. The sole form of retroactive conformance is `extend D with I1, I2;`; it retroactively adds conformance only to an existing struct/class.
2. Extension methods in `extend D { ... }` do not change conformance and cannot be used by interface bounds, `dynamic I`, or
   `match` families; 0.1 does not provide the `extend I with J;` interface mixin.
3. 0.1 allows **interface extension methods** of the form `extend I { ... }` / `extend I<T, ...> { ... }`: they are statically dispatched, non-contract extensions (not interface members, do not enter the itable, cannot be called through `dynamic I`, and do not change conformance; see 12 S12.4.R08).
4. See `12-extension.md` for details.

---

## 4. Static semantics

### S09.4.R01 Nominal conformance

1. A type satisfies an interface if and only if its own conformance (declared `: I` at the declaration, or built into the prelude) is visible, or there is visible `extend T with I;` evidence (`12-extension.md`).
2. There is no structural conformance, duck typing, or implicit conformance.
3. Conformance may be at the level of generic instantiation: `Box<int> : I<int>` and `Box<long> : I<long>` are distinct relations.
4. A conformance that is not declared or whose evidence is not visible MUST NOT be assigned to `dynamic I` and MUST NOT be passed as an argument to `T: I`.
5. Owned conformance is globally visible; evidence for retroactive conformance is visible per `use` and is not transitive; type visibility does not imply evidence visibility (`12-extension.md`).
6. Interface conformance is distinguished only by type arguments/const value arguments.
7. **Promoted methods do not satisfy an interface**: members produced by `promote` (03 S03.2.R03) only add call/access surface and are not the type's own implementation methods; conformance for `: I` / `extend T with I` MUST be implemented by the type's own members (or materialized by default methods per S09.4.R03), and promoted names cannot act as implementations of any interface method.

### S09.4.R02 Exact method signature matching

1. For every **bodyless** method of an interface (virtual by default, including inherited ones), the implementing type MUST provide a public member satisfying:
   - the same name;
   - the same parameter types (after substituting type parameters);
   - the same return type;
   - the same `const` qualification;
   - the same `noexcept` qualification;
   - the receiver is determined by the implementing type; the signature does not include a receiver parameter.
2. Bodyless methods are virtual by default; a member with the same signature in the implementing type is an override, and dynamic calls go to the most-derived override (unless the chain has a `final override`).
3. A default method with a body that is non-virtual does not require the implementing type to provide a member; a member with the same name in the implementing type does not override it (S09.4.R03/R13).
4. A default method with a body that is explicitly `virtual` can be overridden by a member with the same signature in the implementing type.
5. A `final override` method MUST have a default body; its implementation no longer permits subsequent overrides.
6. A single implementing member can satisfy bodyless methods with the same signature in multiple interfaces; this does not constitute implicit call selection, and calls still follow S09.4.R13.
7. No covariant/contravariant return types; signatures MUST NOT be "made to fit" with implicit conversions; a single signature MUST NOT be replaced by multiple methods with the same name.
8. Default parameter values do not change the signature; matching is performed on the complete parameter list.
9. A type having a method with the same name but a different signature does not constitute conformance; the diagnostic identifies the expected signature and the actual candidates.
10. `Self` in a signature is substituted with the implementing type during conformance checking.
11. For `const class` / `const struct` (11 S11.4.R03), public instance methods MUST be `const`, so such a type cannot implement an interface that requires non-const instance methods; conformance reports an error based on `const` signature matching, and const methods must be provided at the type declaration or a mutable type used instead.

### S09.4.R03 Default methods

1. A default method has a body; it is **non-virtual** by default unless explicitly `virtual`.
2. A non-virtual default method belongs to the interface that declares it:
   - A method with the same name in the implementing type or a child interface **does not override** it;
   - Calls through that interface use that interface's default body;
   - Under single inheritance, a child interface MUST NOT redeclare a non-virtual method with the same signature;
   - Under multiple inheritance, when multiple non-virtual default bodies conflict, the child interface MUST declare its own method with the same name as a **default method (with a body)** for non-virtual resolution (S09.4.R13); a bodyless declaration is virtual by default and cannot serve as non-virtual resolution;
   - When parent default body behavior is needed, explicitly call `I.foo(receiver, ...)`.
3. A virtual default method can be overridden by a child interface, or overridden by a member with the same signature in the implementing type; dynamic calls go to the most-derived override.
4. A `final override` default method MUST have a method body; from that child interface onward the method becomes non-virtual and MUST NOT be overridden later.
5. Default methods are materialized by the identity of the declaring interface; `Self` remains the eventual implementer.
6. A default method body may call interface methods; virtual methods dispatch by override, and non-virtual methods bind by the declaring interface.
7. **No implicit selection**: when multiple different default bodies, multiple non-virtual methods with the same name, or multiple un-overridden virtual methods are visible simultaneously, handle them per S09.4.R13 (single inheritance forbids redeclaration; multiple inheritance requires explicit resolution; mixed cases require override or explicit calls).
8. No "more-derived interface automatically wins" rule is provided; only an explicit `override` changes the dispatch of a virtual method.
9. Default methods MUST NOT introduce fields; interfaces have no fields anyway.
10. 0.1 **does not provide** `I.super.method(...)`; to reuse a default implementation, explicitly call `I.foo(receiver, ...)` or extract a helper function.

### S09.4.R04 const matching

1. A `const` method of an interface MUST be implemented by a `const` member.
2. A non-`const` method of an interface MUST be implemented by a non-`const` member.
3. 0.1 does not support const overloading; when a mutable version is needed, use a separate interface (the `IConstIndex` / `IIndex` pattern).
4. Built-in arrays are an exception as compiler intrinsics: the compiler synthesizes both a read-only and a mutable `operator[]` view; this does not relax the matching rules for user types.
5. The convention for built-in arrays in 02 S02.2.R04.12 is consistent with this rule: built-in arrays have two views synthesized by the compiler, while user types match exactly.

### S09.4.R05 Visibility of implementing members

1. A member satisfying a required method of a public interface MUST be public.
2. A member satisfying a required method of an internal interface (library-visible) MUST be public (if the type itself is internal, the effective visibility of a public member = library).
3. A `private` member MUST NOT satisfy any interface method.
4. A member satisfying a required method of a private interface (unit-visible) MUST be public; the interface type itself cannot cross units, so no boundary is crossed.
5. Effective visibility is bounded by the implementing type's visibility and the unit gate ceiling (15 S15.4.R03); when a public type in a public unit implements an internal interface, its public members become part of that type's public API, so it is recommended to use an internal/private unit or keep the type internal.
6. See 11 for the complete visibility rules.

### S09.4.R06 Generics

1. An interface may have type parameters and const value parameters; each instantiation is an independent type.
2. A type may satisfy multiple instantiations: `C : I<int>, I<String>`, `C : Fixed<int, 4>, Fixed<int, 8>`.
3. A generic type may declare conformance for all parameters: `struct Box<T> : I<T>`.
4. Interface methods may have method-level type parameters; such methods are static-only members (S09.4.R08).
6. See 06 for the complete rules of bounds and compile-time predicates.
### S09.4.R07 `Self`
1. `Self` is valid only inside an interface and denotes the final implementing type.
2. `Self` MAY appear in method parameters, return types, default method bodies, and local type annotations.
3. `Self` MUST NOT appear in type declarations, generic constraints, or expression type names outside an interface.
4. During conformance checking and monomorphization, `Self` is substituted with the concrete implementing type.
5. In a default method body, `this` has type `Self`.
6. Interface inheritance does not rebind `Self`; `Self` in both parent and child interfaces denotes the final implementer.
7. `Self` MAY be nested in type arguments, arrays, pointers, `Option`/`Result`, `ref`, and function/delegate types.
8. `Self` MUST NOT appear in the interface inheritance list, the interface's own type parameter constraints, or type-level declarations; constraints of method-level type parameters MAY use `Self` (that member is static-only). `dynamic Self` is not allowed.
9. During monomorphization, `Self` is substituted recursively with the implementer type.
10. Members containing `Self` (at any depth) are handled per S09.4.R08.

### S09.4.R08 Dynamically dispatchable members (object safety)
1. Interface members fall into two categories: **dynamically dispatchable** and **static-only**.
2. A method member is static-only if and only if:
  - its parameter or return types contain `Self` (including indirect occurrences such as `Option<Self>`, `Self[]`, `Self*`, `Result<Self, E>`); or
  - it is a default method whose body requires the concrete implementer type (for example returning `this`, passing `this` to a `Self` parameter, using a `Self`-typed operator on the receiver, declaring a `Self[]` / `Option<Self>` local); or
  - it has method-level type parameters (generic interface methods can only be called statically on a concrete type).
3. Other members are dynamically dispatchable; they enter the itable of `dynamic I`.
4. Any interface can be used as `dynamic I`; its set of callable methods = the dynamically dispatchable members of I and its parent interfaces.
6. Calling a static-only member through `dynamic I` is a compile error; the diagnostic names the member and suggests calling it on the concrete type.
7. Interface inheritance does not change the dynamic dispatchability of parent members; a derived interface MAY add new dynamically dispatchable members.
8. A default method body that only calls interface methods (without treating `this` as the concrete implementer) is still dynamically dispatchable.
9. An interface MAY have no dynamically dispatchable members; in that case `dynamic I` is still usable as a value (identity/null), but has no callable methods.
10. This chapter uses "dynamically dispatchable member / static-only member" as normative terms; diagnostics MAY say "not dispatchable through dynamic I".
11. **`ref`/`const ref` returns**: a member MAY declare a `ref`/`const ref` return; static conformance/generic (monomorphized) calls are checked by the static borrow rules of 06 S06.7 and are safe; for a method ref return the root is fixed to `this`, and ref parameters do not escape; a return with multiple roots is a compile error. When such a member is called via `dynamic I` dispatch, the caller cannot see the implementation's root/owner, so the call **MUST be inside `unsafe`** (or first `as` to the concrete type and then call statically); `ref`/`const ref` **parameters** are not subject to this restriction and are safe per the static borrow rules.

### S09.4.R09 Conversion to dynamic interface values

1. If class `C` satisfies `I` (it has its own conformance or visible `extend C with I;` evidence), then a `C` handle MAY implicitly convert to `dynamic I`.
2. If `IA : IB`, then `dynamic IA` MAY implicitly convert to `dynamic IB`.
3. `null` MAY be assigned to any `dynamic I`.
4. A struct **MUST NOT** convert to `dynamic I`; 0.1 provides no implicit boxing.
5. `dynamic I` MUST NOT implicitly convert to a class or to another unrelated interface; `as` MUST be used (S09.5.R06).
6. In 0.1, `dynamic I` itself does not serve as a satisfier of `T: I`; write `T: I` for generic parameters.
7. For the RC semantics of conversion see S09.5.R05; classes use non-atomic RC, and `dynamic I` makes no cross-task promise.

### S09.4.R10 Generic constraints

1. A constraint is written `T: C`; `C` is a logical expression whose atoms may be an interface (possibly with type arguments and const value arguments), a concrete type, or a compile-time predicate, and which may be grouped with `()`; combination rules are in 10 S10.6.R02.
2. At instantiation, `T` MUST satisfy constraint `C`: an interface requires its own conformance or visible `extend T with I;` evidence; a concrete type requires an exact match; a predicate requires being true at compile time.
3. Generic code MAY only use the members/capabilities provided by the constraints; after monomorphization these are static calls.
4. If `J : I`, then `T: J` implies `T: I`.
6. `T: dynamic I` is not a valid constraint; write `T: I` and express capabilities with `sendable`/`shareable` predicates.
7. Constraints may contain compile-time predicates (10 S10.6.R03); predicates are not conformance.

### S09.4.R11 Class implementing interfaces (no inheritance)

1. The `:` list of `class C : I1, I2` / `struct S : I1, I2` may only contain interfaces; there is no class base class.
2. 0.1 does not support class inheritance: a class cannot be inherited from and cannot be a base class; there are no derived classes, base class members, class upcast/downcast, or override.
3. Each class / struct independently declares its own conformance; there is no "inheriting the base class's conformance" or "a derived class overriding an interface method".
4. **sealed interface**: `extend T with SealedI` is legal only when T and SealedI are declared in the same library; otherwise it is a compile error. Classes / structs do not need `final`/`sealed`; implementers of a sealed family cannot be extended through cross-library evidence.
5. Interface default/virtual conflicts do not automatically let class members win: unqualified calls resolve per S09.4.R13; multiple candidates without a unique override/member are a compile error.
6. Class construction/destruction/interface method rules are in 08; class members have no `virtual`/`override`/`super`; virtual/override of interface methods is in 09.
7. **Promoted members do not count as implemented methods**: members produced by `promote` (03 S03.2.R03) are not the class/struct's own methods, do not satisfy the exact signature match of S09.4.R02, do not enter the conformance of `: I1, I2`, do not participate in `override`/`virtual`, and do not enter the itable; every implemented method required by the `:` list must be declared by the type itself.
8. Diagnostics only need to distinguish "an interface cannot be a class base class", "a class cannot be inherited from", and "sealed is same-library only".

### S09.4.R12 No structural satisfaction, no implicit boxing
1. No structural/implicit conformance is provided.
2. A struct is not implicitly boxed into an interface value or a class.
3. No implicit interface → interface downcast is provided.
4. `extend T with I;` (retroactive conformance) is available in 0.1; its evidence is visible per `use`, rules see `12-extension.md`.
5. Members produced by `promote` likewise do not constitute structural satisfaction: promoted names do not enter the type's implemented method set, and can neither satisfy `: I` nor satisfy the member requirements of `extend T with I;` (03 S03.2.R03.11, S09.4.R01.7).

---

### S09.4.R13 Interface member conflicts and explicit calls

> Unified principle (shared by instance methods and static members): unqualified access on a concrete type
> searches in a fixed layer order—the type's own members first, then visible interface members; multiple
> distinct candidates in the same layer are ambiguous and MUST be explicitly qualified with `I.`; no
> implicit selection by inheritance derivation order, declaration order, or "nearest". Explicit
> qualification `I.m(...)` searches and binds only within `I`'s declared/inherited members and does not cross
> to sibling interfaces. The difference between the two is only in syntax and dispatch: instance methods
> take a receiver, and virtual methods still dynamically dispatch to the most-derived override; static
> members take no receiver, have no virtual/override/itable, and are bound purely at compile time
> (item 11).

1. **No implicit selection**: when multiple visible interface methods on the same receiver have the same name and signature, an unqualified call `obj.foo(...)` is a compile error; the interface MUST be selected explicitly with `I.foo(receiver, ...)`.
2. `I.foo(receiver, args...)` is an interface-qualified call:
   - `I` MUST be a visible interface;
   - `receiver` MUST satisfy `I`;
   - lookup is only within `I`'s declared/inherited methods, not implicitly crossing to other sibling interfaces;
   - a non-virtual method binds to `I`'s declaration; a virtual method still dynamically dispatches to the most-derived override;
   - inside the method body of an implementing type/interface, when `this` is the receiver it MAY be omitted: `I.foo(args...)`.
3. `d.foo(...)` on a concrete type `D`:
   - if `D` has a member of the same name, call that member (not interface selection);
   - otherwise, if there is exactly one visible interface candidate, call it;
   - otherwise it is a compile error and explicit qualification is required.
   - **Interface methods take precedence over promoted**: a promoted name having the same name as `D`'s own member or as an interface method implemented by `D` is a declaration error (`E_PROMOTE_CONFLICT`, 03 S03.2.R03.7), so in a legal program the two never become candidates at the same time; an interface method is never preempted or shadowed by the existence of a same-named promoted name.
   - promoted (03 S03.2.R03) hits the member call surface only when there is neither `D`'s own member nor a visible interface candidate; promoted does not participate in `dynamic I` / itable resolution (S09.5.R03.8).
4. **Single inheritance** (`J` has only one direct parent interface):
   - a non-virtual parent method with the same name cannot be redeclared: a child interface declaring a same-signature non-virtual method is an error (`E_IFACE_SINGLE_REDECLARE`);
   - the child interface directly inherits that sole method, and `foo` in `T:J` resolves to it;
   - a bodyless parent method is virtual by default and a child interface MAY `override` it; a bodied default method MAY be overridden only when the parent declares `virtual`;
   - after `final override` the method becomes non-virtual; subsequent child interfaces MUST NOT override it.
5. **Multiple inheritance + non-virtual conflicts**:
   - when two or more direct parent interfaces expose the same-signature non-virtual method, the child interface **MUST explicitly resolve** it (otherwise `E_IFACE_MULTI_UNRESOLVED`);
   - if same-signature virtual methods also exist, resolve the virtual side with `override` per item 7 while keeping the non-virtual side explicit; no separate non-virtual declaration is required;
   - if all are non-virtual, the child interface MUST declare a same-named **default method (with a body)** as the non-virtual resolution; a bodyless declaration is virtual by default and cannot serve as a non-virtual resolution;
   - this declaration is a new method of J, not an override; unqualified `J.foo`/`T:J` uses it;
   - parent interface methods are still called explicitly via `I1.foo(receiver)`/`I2.foo(receiver)`;
   - implicit selection by parent interface order, declaration order, or "more derived" is not allowed.
6. **virtual**:
   - bodyless methods are virtual by default; a bodied default method must be explicitly `virtual` to be overridable; a child interface overrides it with `override`, and the signature MUST match exactly;
   - one `override` overrides all visible same-signature virtual parent methods;
   - `final override` MUST have a default body and makes the method non-virtual from that child interface onward; a later `override` is an error (`E_IFACE_OVERRIDE_FINAL`);
   - without `override`, multiple virtual methods are each retained; an unqualified call is ambiguous, `.foo` on `T:J` is unavailable, and `V1.foo(receiver)`/`V2.foo(receiver)` MUST be used explicitly;
   - an `override` with no matching virtual parent method is an error (`E_IFACE_OVERRIDE_INVALID`);
   - `final` MAY only appear together with `override`; `final` without a method body is an error (`E_IFACE_FINAL_NO_BODY`).
7. **mixed virtual/non-virtual**:
   - as long as at least one same-signature parent method is virtual (including bodyless-default-virtual), the child interface's declaration of `foo` MUST be `override`;
   - a plain non-virtual declaration MUST NOT be used to "resolve" a mixed conflict (`E_IFACE_MIXED_REQUIRES_OVERRIDE`);
   - `override` resolves only the virtual side; non-virtual parent methods remain independent and MUST be called explicitly with `I.foo(receiver)`;
   - if the child interface does not override, an unqualified call/`T:J.foo` is ambiguous and explicit qualification is required.
8. `extend D with I, J;` only establishes conformance, adds no methods, and changes no conflicts:
   - `D`'s own same-named member is a `D` member, not an interface resolution;
   - conflicts among multiple parent interfaces are still handled per items 4–7;
   - to get a stable method set for a composed interface, first declare an explicitly resolved interface J, then `extend D with J`.
9. `i.foo(...)` on a `dynamic I` value uses static `I` as the lookup origin; if `I` itself inherits multiple same-named methods that are neither overridden nor resolved, explicit qualification is still required per item 1.
10. Conflicts are never "resolved by nearest" at run time; diagnostics MUST point out the candidate interface/declaration at compile time.
11. **static members**:
   - `T.f()` (`T` a concrete struct/class): `T`'s own same-signature static member takes precedence; if absent, the static default body of a visible interface is used; a bodyless member with no implementing member is a compile error (conformance check).
   - if multiple visible interfaces provide different default bodies for the same signature and `T` provides no member → `T.f()` is ambiguous; once `T` provides a same-signature member it is resolved; explicit qualification `I.f(...)` (the static form of item 2) selects the interface default body.
   - a child interface MAY declare a same-signature static default body as an explicit resolution (applies to both single and multiple inheritance): the child interface's default body replaces the inherited same-signature default body and becomes the resolution result in that subtree; static members have no non-virtual/virtual distinction, so the single-inheritance ban on redeclaration in item 4 does not apply.
   - `I.f(...)` (including `I<...>.f<U>()`) is an interface-qualified static call: `I` MUST be a visible interface; lookup is only within `I`'s declared/inherited static members; the default body is called only when it does not depend on `Self` (a default body depending on `Self` can only be monomorphized via concrete `T.f()`); a bodyless member has no callable default body, so `I.f(...)` is a compile error.
   - static members do not enter the itable and do not participate in `dynamic I` dispatch; `Self` substitution and generic monomorphization in static default bodies follow S09.4.R07 and S09.3.R02.10.

## 5. Runtime semantics

### S09.5.R01 Representation

1. `dynamic I` is a value type representing the combination of an object pointer and a `(C, I)` dispatch table; for the concrete internal layout see `design_spec/runtime-abi.md` §14.
2. The object points to a class instance; a null interface value represents a null value.
3. The layout is implementation-defined, not C ABI; it is stable within a single build.
4. A null value is determined by the object pointer being null.
5. Each monomorphized instance has a unique descriptor/itable; the same instance is shared across units.

### S09.5.R02 Construction of dynamic values

1. Converting a class handle `C` to `dynamic I` does not allocate an object; it only takes the object pointer and the itable of `(C, I)`.
2. A conversion produces one reference: when copying from an existing handle, RC +1; when converting from a `move`d handle, ownership is transferred and the source is set to null.
3. Converting `null` to `dynamic I` yields null.
4. An upcast `dynamic IA` → `dynamic IB` keeps the object pointer and switches to B's itable; reference semantics follow the copy/move rules.

### S09.5.R03 Dispatch
1. Calling `x.m(args)` on `dynamic I`: if `x` is null, throw `NullReferenceException` (`Exception`).
2. The call selects the implementation from the `(C, I)` dynamic dispatch table and invokes it with the object pointer as receiver; see `design_spec/runtime-abi.md` §14 for the slot layout.
3. A bodyless virtual method has no default version and the implementing type MUST provide a concrete member; for a bodied virtual default method, if the implementing type/child interface does not override it, the dispatch target is the nearest available default version; for `final override` the dispatch target is the final body; a non-virtual default method always dispatches to the default body of the declaring interface.
4. Calls to interface methods inside a default method body likewise go through dynamic dispatch (in the dynamic value case).
5. Static satisfaction of a struct produces no dynamic dispatch table; calls resolve directly after monomorphization.
6. If a member is a static-only member (S09.4.R08), calling it through `dynamic I` is a compile error and no dynamic dispatch occurs.
7. Calling a dynamic member that returns `ref`/`const ref` is an `unsafe` operation (S09.4.R08.11); the `unsafe` caller MUST ensure the root/owner of the returned reference lives long enough and is not replaced (dangling/replacement are ub.md UB-01/UB-13). Safe code must first `as` to the concrete type or use an interface that does not return ref.
8. **Promoted members do not enter the itable**: `promote` (03 S03.2.R03.11) adds no itable slots; calling `x.m(...)` through `dynamic I` searches only `I`'s own dynamically dispatchable members and never hits a promoted name on the object type. To call a promoted member you must first `as` to the concrete type, then resolve statically on the concrete type per S09.4.R13.

### S09.5.R04 identity and equality

1. For the same static `dynamic I` type, `==` / `!=` compare object identity (the object pointer).
2. `null == null` is true; `null == non-null` is false.
3. Values of different interface types are not compared directly; first upcast to a common parent interface.
4. No value equality, ordering, or hashing is provided; define them explicitly in a type/library when needed.
5. `is` / `as` see S09.5.R09.

### S09.5.R05 Copy and release

1. Copying a `dynamic I` value = retain the object; null is a no-op.
2. Releasing = release the object; null is a no-op.
3. A regular class uses non-atomic RC; a `shared class` uses atomic RC. The RC of `dynamic I` follows the concrete class: an interface value constructed from a shared class takes the atomic path for RC, but `dynamic I` itself still makes no cross-task promise; 0.1 has no `shared I`.
4. Interface values as fields, array elements, or `Option` payloads follow the copy/release rules of 04.
5. A class handle or interface value produced by `as` is a new owned value; on assignment/storage it retains as per copy (unless it is moved).
6. An upcast of `dynamic I` only changes the static interface view, not the object/RC; the itable selects the concrete class's itable.

### S09.5.R06 `is` / `as`

1. `x is C`:
  - The left operand may be a class handle or `dynamic I`;
  - null returns false;
  - For non-null, returns true when the dynamic type is exactly C; there is no class subclassing.
2. `x is J`:
  - null returns false;
  - For non-null, returns true when the object nominally implements J (including inheritance).
3. `x as C`:
  - null → null;
  - Dynamic type exactly C → returns the C handle (without copying the object; retain as needed);
  - Any other type → throws `TypeCastException` (`Exception`);
  - When the left operand is `dynamic I`, C MUST be a class;
  - There is no class upcast/downcast; conversion between classes is only possible through an interface view.
4. `x as J`:
  - null → null;
  - Object implements J → returns a `dynamic J` interface view;
  - Otherwise → throws `TypeCastException` (`Exception`).
5. `const`: A `const Base` handle MAY be `as const Derived`; removing const with `as` (`const C as C`) is **unsafe but legal**, MUST be inside an `unsafe` block, and writing to the original read-only object is UB (11 S11.6.R01, 2026-12-13 decision 102).
6. `as` does not consume the source value; the source value is still released at scope end per the RC rules.
7. In 0.1, the left operand of `is` / `as` may be a class handle or `dynamic I`; use with any other type is a compile error.
8. `as` MUST NOT target a struct; `dynamic I` can only be `as` a class or another interface.
9. The identity of a generic instance is determined by the instance descriptor/itable; `is` / `as` compare instance identity (O(1)).
10. The runtime does not need per-instance reification of type arguments; instance identity is already encoded in the descriptor (see `design_spec/runtime-abi.md` §14).
11. Interface inheritance: the `IList<int> : ISeq<int>` relationship is checkable; `dynamic IList<int>` can be `as ISeq<int>`.
12. A generic target of `is` / `as` MUST spell out all type arguments; an unbound type parameter cannot be a target.
13. The same instance across units has the same identity (shared descriptor/itable).

### S09.5.R07 null
1. `dynamic I` can be null; null is a normal value, not UB.
2. Calling a method on null → throws `NullReferenceException` (`Exception`).
3. `null is X` is false; `null as X` is null.
4. `Option<dynamic I>` is legal; `Some(null)` is prohibited: constructing with a statically known null is a compile error, and a dynamic null throws `NullReferenceException` at the construction point (14 S14.1.R01).
5. Whenever "missing/optional" semantics are needed, always use `Option`; null only represents a `dynamic I` handle not pointing to an object, and is not used to express missing in APIs (14 S14.1.R01).

### S09.5.R08 Threads and atomicity

1. Ordinary classes use non-atomic RC; `shared class` uses atomic RC. The RC of `dynamic I` follows the concrete class, so an interface value constructed from a shared class has atomic RC, but `dynamic I` itself is still not a cross-task shared view.
2. 0.1 does not provide `shared I`; the static type of `dynamic I` does not carry cross-task capability. A cross-task interface value needs to be `as` back to the concrete shared class first, then used per `shareable(C)`/`const_shareable(C)`.
3. `dynamic I` MUST NOT cross tasks/threads; when cross-task data is needed, use values/`Result`/library-level concurrency tools/`shareable` shared class handles.

### S09.5.R09 Default method dispatch

1. Methods without a body are virtual by default; virtual default methods/bodyless methods are materialized per the most-derived override; when an implementing type/sub-interface provides an override with the same signature, the dispatch target is the override.
2. Non-virtual default methods are materialized per the declaring interface; a same-named method in an implementing type/sub-interface is not an override, and the dispatch target remains the default body of the declaring interface.
3. `final override` default methods are materialized per the final version; subsequent sub-interfaces MUST NOT override them, and the dispatch target is the final body.
4. When a default method body on a dynamic value calls an interface method, virtual methods use dynamic dispatch and non-virtual methods bind per the declaring interface.
5. Under static conformance (struct or monomorphized class), virtual methods use the monomorphized override and non-virtual methods resolve directly per the declaring interface.
6. If an unqualified call matches multiple methods, an ambiguity error is reported at compile time per S09.4.R13, with no runtime "nearest match" selection.

---

## 6. Interactions

- **02 Types**: `dynamic I` is a value type; interface method signatures use 02's type rules; `is`/`as` belong to expression semantics (07/08/13).
- **07/08 Struct/Class**: structs use static conformance; classes use static + dynamic; classes / structs only implement interfaces, with no class inheritance.
- **07/08/13 Memory**: retain/release of interface values; class object header; weak is not used for interfaces (0.1); copying of `Option<dynamic I>`.
- **10 Generics**: `T: C` constraints; nominal conformance; compile-time predicates; monomorphization; interface generic instantiation.
- **04/05**: `is` / `as` expressions; `match` type patterns are left to 08.
- **06 Functions**: call resolution, `const` methods, `ref` parameters/returns, operator overloading (06 S06.2.R03).
- **14 Errors**: single `Exception` root interface, `Result<T, E>` (value errors named with `*Error`), `?`, `must_use`; error type erasure.
- **15 Modules**: visibility of interface/implementation members; import visibility of A/C extensions; evidence for B is visible per `use`; signature closures do not carry evidence.
- **16 Concurrency**: `sendable`/`shareable` and atomicity propagation for interface values.
- **17 FFI/ABI**: interface values MUST NOT cross the C ABI; `dynamic I` has no C layout guarantee.
- **12-extension.md**: `extend D with I;` is the only rule for retroactive conformance.

---

## 7. Errors and UB

The following cases MUST be reported as compile errors:

- undeclared conformance, missing required methods, signatures not matching exactly;
- const qualification mismatch;
- visibility not satisfied (e.g. a private implementation of a public method);
- a class / struct name appearing after `:`;
- implicit conversion from struct to `dynamic I`;
- calling a static-only member through `dynamic I`;
- in `I.foo(receiver)`, the receiver does not satisfy I or I is not visible;
- `Self` appearing outside an interface or in an illegal position;
- conflicting interface methods with the same name and an unqualified call (`obj.foo()`), or `override` with no matching virtual method;
- the left operand of `is` / `as` is not `dynamic I`;
- `as` to a struct;
- `extend` violations (illegal target / duplicate evidence / mismatched members, see `12-extension.md`).

Runtime behavior:

- null call → throws `NullReferenceException` (`Exception`);
- `as` type mismatch → throws `TypeCastException` (`Exception`);
- `as` encountering null → returns null, does not throw;
- the above exceptions in safe code can be caught by `catch (Exception)` and are not UB;
- `Some(null)` is no longer a permitted meaningless state: prohibited per 14 S14.1.R01 (static null is a compile error; dynamic null throws `NullReferenceException` at the construction point).

---

## 8. ABI and layout

1. `dynamic I` is a value type, its internal layout is implementation-defined; it MUST NOT cross the C ABI.
2. `dynamic I` MUST NOT be used as an `extern` parameter/return value, nor be `export`ed.
3. The layout of the class object header, descriptor, and interface itable is an implementation-defined Mulan internal ABI (see `design_spec/runtime-abi.md` §14); capability flags are a runtime image, not the source of capability; atomic RC/gate slots of shared classes see 08 S08.3.R04, 17 S17.2.R03.
4. A struct containing a `dynamic I` field is not POD and MUST NOT cross the C ABI.
5. 0.1 does not promise a stable interface table ABI across compiler versions/across compilation units.
6. For the complete list of C ABI prohibitions, see 13.

---

## 9. Examples

### 9.1 Static interfaces and `Self`

```mu
interface IEqual {
  bool equals(Self other) const;
  bool not_equals(Self other) const { return not equals(other); }
}

struct Point : IEqual {
  int x, y;
  bool equals(Point other) const { return x == other.x and y == other.y; }
}

bool all_equal<T>(T a, T b) where T: IEqual {
  return a.equals(b);
}
```

The signatures of `equals` and `not_equals` contain `Self`, so they are static-only members; `IEqual` can still be used as `dynamic IEqual`, but they cannot be called through an interface value.

### 9.2 Dynamic interfaces

```mu
interface IErr {
  String message() const;
}

class IoFailure : IErr {
  public String path;
  public String message() const { return "io failure"; }
}

dynamic IErr e = new IoFailure("/tmp/x");
if e is IoFailure {
  IoFailure f = e as IoFailure;
  ...
}
```

`IErr` has no `Self` and can be used as `dynamic IErr`. The example deliberately avoids using `Exception` as the interface name: `Exception` is the single preset exception root interface and cannot be redeclared by users; `Error` is no longer a built-in exception root and is by convention left to the value error type name of Result.

### 9.3 Interface inheritance

```mu
interface IOrd : IEqual {
  int compare(Self other) const;
}

// dynamic IOrd is legal, but compare/equals are static-only members and cannot be called through an interface value
```

### 9.4 null

```mu
dynamic IErr missing = null;
if missing != null {
  String s = missing.message();
}
```

### 9.5 Retroactive conformance

```mu
interface ICursor<T> {
  Option<T> next();
}

interface IRefCursor<T> {
  bool next();
  ref T current();
}

interface IConstRefCursor<T> {
  bool next();
  const ref T current();
}

interface IAlgo<T> : ICursor<T> {
  void each(...) { ... }
}

class Cursor<T> : IAlgo<T> { ... }   // the type implements IAlgo<T>/ICursor<T> at its declaration

// No interface mixin / extend<T> is used.
```

0.1 does not support `extend<T>` or `extend I with J` interface mixins.

### 9.6 Per-member object safety

```mu
interface INode {
  String name() const;
  bool same(Self other) const;
}

dynamic INode n = ...;
String s = n.name();   // OK: name is a dispatchable member
bool b = n.same(n);    // compile error: same is a static-only member
```

---

## 10. Open questions (chapter)

1. Exact layout and slot numbering of itable / descriptor (design in `design_spec/runtime-abi.md` §14).
2. The view semantics of `const dynamic I` are already given by `11-const.md` S11.3.R02; what remains are concrete library/diagnostic details.
3. Layout/conversion details of `dynamic I` (16); across threads only `sendable` values are allowed, and class/interface are not sendable. The RC of a `dynamic I` constructed from a shared class is atomic, but `dynamic I` itself is still not sendable; `shared I` is not provided in 0.1, and a cross-task interface value needs to be `as` back to the concrete shared class.
4. The boundary between language and library layer constraints for `Option<dynamic I>` and `Some(null)`.
5. `S09.4.R13` already defines conflicts/explicit calls; diagnostic details of explicit interface calls remain open (AST/desugar implementation see `design_spec/compiler-architecture.md`).
6. Dynamic `ref`/`const ref` returns from interfaces are decided as `unsafe` (S09.4.R08.11, S09.5.R03.7); for static `ref` returns pointing to internal storage, owner propagation see 06 S06.7.R01.7/R02.10; the method root is this, parameters do not escape; multiple roots are a compile error.
7. Whether `dynamic I` should satisfy the `T: I` constraint (currently no in 0.1).
8. Interaction of `extend` evidence with dynamic interfaces (12-extension.md).
9. Conformance of enum / union (not done in 0.1).
10. The precise criterion for a default method body "needing the concrete implementer type" (06 S09.4.R08).
11. Evidence visibility and duplicate declarations of `extend T with I;` (12-extension.md).
13. Whether to add `I.super.method(...)` in a later version to call an overridden default implementation; 0.1 explicitly does not provide it (S09.4.R03.9).

---

## 11. Rationale (informative)

- **nominal interface**: dynamic dispatch needs a stable method set and itable; structural conformance would make ABI and behavior hard to reason about; explicit declarations also let both AI and humans locate the contract.
- **Two uses: static conformance + dynamic values**: structs need zero overhead; classes need identity/weak/heterogeneous collections; both share the same interface declarations, avoiding two object models.
- **Per-member object safety**: members containing `Self` cannot construct parameter/return slots after type erasure, so they do not enter the itable; other members of the same interface can still be dynamically dispatched. Default method bodies that need the concrete implementer are likewise only materialized, not placed in the itable.
- **Explicit `dynamic I`**: no implicit boxing, no implicit dynamization; callers can see where type erasure and RC operations happen.
- **`dynamic I` is a local dynamic interface view**: 0.1 does not provide `shared I`; the RC of a `dynamic I` constructed from a `shared class` takes the atomic path, but `dynamic I` itself still does not cross tasks; a cross-task interface value needs to be `as` back to the concrete shared class.
- **References are nullable by default**: consistent with class handles; null dereference throws `NullReferenceException` (`Exception`), which can be explicitly caught; use `Option` when explicit missing handling is needed.
- **Failure division of `is`/`as`**: null is a normal value and `as` passes it through; type mismatch throws `TypeCastException` (`Exception`). Recoverable type checks use `is`.
- **`extend` only does conformance**: adds no methods and does not change itable generation rules; visible evidence satisfies the constraint.
- **No class inheritance + interface division of labor**: 0.1 does not do class inheritance; all polymorphism goes through interfaces, avoiding the complexity of fragile base classes, member lookup, and class subtype conversion.
- **sealed interface**: use library boundaries to confine implementers to a family the compiler can enumerate, serving `match` exhaustiveness; do not write `permits`; not used for exhaustive catch.
