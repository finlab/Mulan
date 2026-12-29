# 12 Extension

Status: draft (three forms: `extend D with I1, I2;` retroactive conformance, `extend D { ... }` type extension methods, `extend I { ... }` interface extension methods)
Depends: 03 Aggregate, 07 Struct & value, 08 Class, 09 Interfaces, 10 Generics, 15 Modules
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S12.3.R01 ...

> This chapter defines three extension forms:
>
> 1. `extend D with I1, I2;`: retroactively declares interface conformance for an existing type `D`, adding no methods/fields/operators;
> 2. `extend D { methods }`: attaches **extension methods** to an existing type `D` (they are not members; see S12.4.R04);
> 3. `extend I { methods }` / `extend I<T, ...> { methods }`: attaches **statically dispatched interface extension methods** to an interface (they are not interface members/contracts; see S12.4.R08).
>
> 0.1 **does not provide**: `extend I with J;` interface mixin, extension operators, or declaration-level type parameters (`extend<T>`).

---

## 1. Scope

This chapter specifies:

- the syntax, targets, and visibility of the two `extend` forms;
- the semantics of retroactive conformance in `extend D with I;`: within the visible scope `D` satisfies `I`, with the same constraint effect as writing `D : I` at the type declaration;
- the semantics of extension methods in `extend D { ... }`: receiver, `const`, call resolution, generic instantiation;
- the applicability, lazy instantiation, static dispatch, and visibility of interface extension methods in `extend I { ... }`;
- the boundaries with interface, generics, modules, and ABI.

This chapter does not specify:

- the semantics of interface itself (09);
- method calls/`const` (06);
- the complete rules for visibility and imports (15);
- the details of generic instantiation (10).

---

## 2. Syntax

### S12.3.R01 Conformance declaration form

1. Form:

   ```text
   [private|internal|public] extend D with I1, I2, ... ;
   ```

2. `extend` is a hard keyword; the declaration MUST be at unit top level and MUST NOT appear inside a type body, function body, or interface body.
3. The conformance form has no method bodies, fields, constructors/destructors, operators, or nested declarations.
4. At least one interface follows `with`; each interface MAY carry type arguments.
5. A trailing `;` is required; the declaration has no runtime initialization.

### S12.3.R02 Extension method declaration form

1. Form:

   ```text
   extend D {
       R m(P1, ...) [const] [noexcept] { ... }
       ...
   }
   ```

2. The method body form is the same as for `struct`/`class` member method declarations (06), but only methods are allowed:
   fields, constructors/destructors, copy/move hooks, or operators MUST NOT be declared; **static methods/static operators MUST NOT be declared** (`static` inside an `extend` block is a compile error). If an interface contains bodyless static member requirements, the target type MUST already provide matching static members at its type declaration (members with default bodies need not be provided); `extend` only adds conformance and does not synthesize static members.
3. Extension methods MAY declare their own type parameters and bounds (syntax same as member methods, 06/10); at call sites type arguments are inferred from argument types, including structural inference for `Option<T>`, pointers, arrays, and function/delegate types. The target type's type parameters (S12.4.R06) and the method's own type parameters are both part of the method signature.
4. Extension methods MUST have a method body; a declaration `;` alone is not allowed.
5. The same `extend` block MUST NOT declare duplicate methods with the same name; it also MUST NOT conflict with an existing member method of the same name on the target type (S12.4.R05).
6. Extension methods MUST NOT use `lock{}`; when locking is needed, call a public locking method of the target type. Extension methods can only access public members and cannot change the target layout/gate (08 S08.3.R06).

### S12.3.R03 Target type

1. Conformance form: `D` MUST be a named `struct` or `class`, or a concrete generic instantiation of them;
   built-in scalar/library types MAY also be targets (if the library provides the corresponding type).
2. Extension method form: `D` MAY be a `struct`, `class`, or `variant`, a generic form `G<T, ...>`
   (built-in `Option<T>` / `Result<T, E>`, as well as user-defined generic `struct`/`class`, S12.4.R06),
   or an interface (non-generic `I`, or generic form `I<T, ...>`, S12.4.R08).
3. `D` MUST NOT be `dynamic I`, a bare type parameter, a concrete generic interface instance (such as `extend ICursor<int>`),
   or a target declared by `extend` itself.
4. **The conformance form cannot target an interface**: `extend I with J;` remains a compile error;
   interface inheritance can only be written at the `interface J : I` declaration. Interfaces can only use the
   extension method form `extend I { ... }` / `extend I<T, ...> { ... }` (S12.4.R08).
5. `D` MUST be visible at the declaration site.

### S12.3.R04 Visibility

1. `extend` is a top-level declaration and MAY have `internal` (library, default) / `private` (unit) / `public` (outside library) visibility; defaults and cross-unit/library rules follow 15.
2. The visibility of conformance evidence = declaration visibility + unit gate (effective visibility, 15 S15.4.R03), and it is visible only in the same unit/same library or where the declaring unit is explicitly directly `use`d; `use` is not transitive. 15 S15.6 is the sole authority for evidence visibility; this clause does not restate the formula.
3. Evidence is not propagated through signature closure; only directly visible `use`/same unit can use that conformance (15/19).
4. The visibility of an extension method follows the unit that declares it: code in the same unit or that `use`s that unit can call it.
   The method block provides no member-level visibility modifiers (0.1).

### S12.3.R05 Declaring-library restrictions (orphan rule and sealed)

1. **Orphan rule**: `extend D with I` can only be declared in **the owning library of D** or **the owning library of I**; a declaration in any other library is the compile error `E_EXTEND_ORPHAN`. Ownership is determined by library (top-level directory under the search root, 15 S15.3.R07.1); generic instances (`D` or interface `I`) are determined by the library that defines their template; built-in/prelude types belong to the standard side (`std`), and a user library can still `extend built-in type with local interface` (I belongs to the user library). The extension method form `extend D { ... }` is not conformance/evidence and is not subject to the orphan rule.
2. **sealed family constraint**: if `I` is a `sealed interface` or belongs to a sealed family via interface inheritance, then `extend D with I` is legal only when D and that sealed interface are declared in the same library; otherwise it is the compile error `E_SEALED_IFACE_EVIDENCE`. An instance of a generic sealed interface belongs to its sealed family; when `D` or the sealed interface is a generic instance, it is determined by the template-definition library. The orphan rule and the sealed constraint are independent and both apply (when D is in library A and sealed I is in library B, even though the orphan rule allows declaring in I's owning library, sealed still rejects it); when both are violated, both MUST be reported, and diagnostics MUST distinguish the two.
3. The definition of "sealed interface / sealed family" remains only in 09 (S09.3.R01.6, S09.4.R11.4); library boundaries are defined by 15 S15.3.R07.3; same-library constraints for self-declared conformance (`D : SealedI`) still follow 09/15.

---

## 3. Static semantics

### S12.4.R01 Semantics of retroactive conformance

1. Within the visible scope of `extend D with I1, I2;`, `D` satisfies `I1, I2`, with the same effect as writing `D : I1, I2` at the declaration of `D`:
   - the `T: I` bound accepts `D`;
   - a `D` handle can convert to `dynamic I`;
   - `is`/`as` match by interface conformance;
   - interface type patterns in `match` treat `D` as an implementer;
   - the itable of `dynamic I` uses the existing public methods of `D`.
2. `extend` only establishes conformance and does not add/override/reload members; `D`'s method set, fields, layout, destructor, and identity remain completely unchanged.
3. When the required members/signatures of `I` are not satisfied, the `extend` declaration is a compile error; the error MUST point to the missing member.
4. `extend` cannot change an existing conformance: when `D` already writes `: I` at its declaration, another `extend D with I` is duplicate evidence (S12.4.R03).
5. There is no class inheritance; `extend` does not create class subtypes, member inheritance, or override targets.

### S12.4.R02 Scope and evidence

1. Evidence takes effect from the position of the `extend` declaration within its visible scope; whether code lexically earlier in the same unit sees it follows ordinary declaration visibility rules.
2. Across units: evidence is visible only when the target unit is `use`d and the `extend` is visible; `use` is not transitive, and evidence is not propagated through function signatures/generic instances/return values.
3. `public extend` evidence is visible to other libraries; `internal` only to the same library; `private` only to the unit.
4. Evidence differs for different target/generic instances: `extend Box<int> with I;` does not make `Box<String>` satisfy `I`.
5. Interface inheritance is still determined by `interface J : I`; `extend` does not establish inheritance between interfaces, nor subtyping between types.

### S12.4.R03 Duplication and conflicts

1. There is at most one visible evidence per `(D, I)`; a duplicate `extend D with I` is a compile error.
2. A conformance declared at `D`'s declaration duplicates `extend D with I`; it is a compile error, not silently merged.
3. Different `extend`s declaring different interfaces on the same `D` are allowed; member conflicts are handled by the interface's default method rules (09).
4. When two visible evidences for the same `(D, I)` come from different units and both are visible, it is an ambiguity/duplication error; "nearest wins" is not allowed.
5. Removing/hiding an `extend` (unit not visible) makes code depending on it lose the conformance; this is a compile error, not a runtime fallback.

### S12.4.R04 Extension methods are not members

1. Extension methods do not change `D`'s method set, fields, layout, constructors/destructors, identity, interface conformance, or vtable/itable.
2. Extension methods cannot be used to satisfy interface bounds, cannot be overridden by `override`/`virtual`, do not participate in `match`'s
   implementer family, and do not participate in the C ABI layout.
3. An extension method is semantically equivalent to a free function whose first parameter is `this`; calls are statically resolved.
4. Extension methods can access public members of the target type; implementation details of `D` (such as a builtin variant's payload)
   can only be read through means already provided by the language (`match`).
5. **Extension methods are not promoted**: extension methods are not members of `D`, so they do not enter the base set of 03 S03.2.R03;
   extension methods of a field type do not enter the wrapper via `promote`—the promoted set only looks at the members **declared by** the field type itself
   (03 S03.2.R03.4). Extension methods of the wrapper also do not become members of the field type via `promote`.

### S12.4.R05 Calls and receiver

1. The call form is `receiver.m(args)`; the type of `receiver` determines the target type of candidate extension methods.
2. If `D` itself already has a member method of the same name, the member method is called; an extension method MUST NOT share a name with an existing member (compile error at the declaration).
3. Multiple units may each declare an extension method of the same name on the same target; the method set does not constitute overloading. A call site only looks at **visible**
   candidates: when exactly one is visible it is used; two or more visible is an ambiguity error; when none is visible, the diagnostic reports a missing `use`.
   Duplicate declarations with the same name within the same unit are still a compile error.
4. The representation of receiver `this`:
   - value types such as `struct`/`variant`: `this` is a `ref` to the receiver (borrowed reference; `const ref` for a `const` extension method); `this.f` reads/writes fields, `this.f()`/`this.m()` call methods, `match this` reads by value/reference;
   - `class`: `this` is a class handle (08).
   `this` is a reference in all positions, not a raw pointer; member access/calls are written `this.f` / `this.f()`, not `this->`.
5. A `const` extension method only reads the receiver, with the same rules as `const` member methods (06).
6. The method's own type parameters are inferred at the call site from argument types (including structural inference); bounds are checked per 10, and inference failure or unsatisfied
   bounds are a compile error. Instances are monomorphized by `(target type, method name, type arguments)` and reused.
7. An extension method's own parameter types and return type are resolved per ordinary method rules; `ref`/`const ref` parameters follow 06/07.
8. **No overlap with promoted names**: an extension declaration that shares a name with a promoted member on the receiver type is a declaration error—promoted names MUST be strictly disjoint from
   extension method names (03 S03.2.R03.7); a wrapper author can use `-name` (or omit that name from the absolute list)
   to exclude promoted names, after which the extension declaration is legal; extensions are not own/interface and cannot be suppressed by a `this.name`/`field.name` claim.
   Promoted names do not enter the extension candidate set and do not give extension methods member status (R04.5). The order for unqualified calls is
   own member → interface method → promoted → extension (06 S06.2.R01.13); extension methods do not change priority because an interface method or promoted name of the same name exists.
9. **Promoted names are likewise not exposed inside an extension method body**: `this.f()`, bare `f()`, `this.x`, bare `x` do not resolve through the promoted surface;
   the field path MUST be written (03 S03.2.R03.9). The promoted surface applies only to **external receivers** outside extension methods.

### S12.4.R06 Generic targets and instantiation

1. A generic extension target is written `extend G<T, ...> { ... }`, where `G` is the built-in `Option`/`Result` or a user-defined
   generic `struct`/`class`; target parameters MUST be plain type parameter names, in the same count as the type parameters of `G`.
   When `G` is a generic overload group in the same unit (10 S10.3.R11.2), one `extend G<T, ...>` applies to every instance produced by
   **all overloads** of that name; target resolution does not select or bind an overload by `where`, nor does it require repeating the target declaration's
   bounds. The extension block itself has no declaration-level `where` (S12.3.R02); the method's own outer bounds are checked at the call site via the method's `where`
   (10 S10.3.R05.3, S10.3.R11.8) against the receiver's actual type arguments, and do not participate in overload selection.
2. For each concrete instance that appears (such as `Option<int>`, `Holder<int>`), the extension methods are monomorphized once for that instance;
   methods of different instances do not share layout/signatures. Signatures and method bodies are both checked against the concrete type at instantiation (10 S10.6.R06.6:
   a witness check at the definition plus a second check against the concrete type at instantiation; errors carry the instantiation chain); uncalled methods also error because of that instance's
   type arguments; unconstrained target parameters remain checked at instantiation (10 S10.6.R06.3).
3. The monomorphized result is an ordinary function for that instance; the binding of target type parameters and method type parameters is the same as generic
   instantiation of member methods (10).
4. In 0.1, generic targets do not support value parameters (`Buf<T, N: isize>`), which is a compile error; qualified generic names
   `a.b.G<T>` are allowed (the target unit must already be directly `use`d, and `G` belongs to that unit). A generic interface
   can only be extended in the form `extend I<T, ...>` (S12.4.R08); a concrete instance (such as `extend I<int>`) is a compile error.
5. Extension methods may declare a `move` receiver (`extend Option<T> { T unwrap() move { ... } }`),
   with call rules per 06 S06.2.R01/R02: a copyable lvalue is copied, a move-only lvalue requires `(move value)`,
   and a temporary is constructed directly in the receiver position; a `move` method requires the instance to be `movable`.
6. Promoted names of a generic instance also do not enter the extension candidate set: each instantiation computes its own promoted set
   (10 S10.5.R07, 03 S03.2.R03.12), and the extension method names visible on that instance MUST be disjoint from those names,
   with conflicts reported at that instantiation (03 S03.2.R03.7).

### S12.4.R08 Interface extension methods

1. Declaration form: `[private|internal|public] extend I { ... }` or `extend I<T, ...> { ... }`;
   `I` is an interface (non-generic declaration, or generic interface template). Only instance methods with bodies are allowed:
   fields, constructors/destructors, copy/move hooks, operators, or static members MUST NOT be declared. Each parameter of a
   generic target `I<T, ...>` MUST be a plain type parameter name, with a count matching the interface template (bound in template parameter order); a concrete generic interface
   instance (`extend I<int>`) and an interface template with value parameters are not supported for extension in 0.1.
2. **Non-contract, static dispatch**: interface extension methods are not members of the interface, do not enter the interface signature set or
   itable, cannot be called through `dynamic I`, and do not affect conformance checking or the implementer family of `is`/`as`/`match`;
   implementing types do not need to provide a method for them. Extension methods do not change the target type's layout, ABI, identity,
   or drop.
3. `Self` and interface type parameters: `Self` in the signature and method body refers to the concrete receiver type (the
   struct/class implementing that interface); the target type parameters of `extend I<T, ...>` bind to the arguments of the concrete interface instance.
   Methods MAY declare their own type parameters and constraints (rules same as S12.4.R05.6 / S12.4.R06).
4. Applicability and calls: available for concrete struct/class receivers that statically satisfy `I` (direct conformance, visible `extend T with I` evidence, or via
   interface inheritance); calling on `dynamic I` is an unknown-method error.
   Call resolution priority: the receiver's own members (including implementations of interface contract/default methods on the concrete type) take priority;
   when a member of the same name exists, interface extension methods are not considered; otherwise interface extension methods and type extension methods have equal standing (both are non-member
   extensions): visible candidates undergo overload selection by arguments (duplicate identical signatures still report an error per the rules), and when none is visible, the diagnostic reports a missing `use`
   or private visibility.
5. Visibility: the visibility of the extension declaration + the unit gate determine the visible scope of the extension method (same as S12.3.R04.4); visible only where the declaring
   unit is directly `use`d, and `use` does not propagate. Interface extension methods are not conformance evidence and are not subject to
   the orphan rule for `extend D with I` (but the target interface must be visible at the declaration site according to 15).
6. Lazy instantiation: each `(concrete receiver type, interface extension method)` is monomorphized once the first time that method is resolved for a call,
   and is not eagerly expanded for every implementer. Return/parameter types may reference `Self` and adapter generic types (for example
   `FilterCursor<T, Self>`); nested or recursive adapter chains are expanded only to a finite depth along the actual call chain. Signatures and method bodies
   are checked in the declaring unit with the bound concrete types; method-level generics are instantiated by inference/explicit arguments at the call site.
7. Receiver modes: receiver rules for `const` and `move` are the same as extension methods (S12.4.R05.5 / S12.4.R06.5).
   A `move` receiver is allowed only when the receiver is instantiated as a value type (struct/variant); a class receiver is rejected.
8. Duplication and coexistence: declaring a method with the same signature (identical parameter types/modes) and the same name for the same interface more than once in the same unit is a compile error;
   declarations with the same name but different parameter lists form overloads, selected by the arguments at the call site (duplicate identical signatures still report duplicate); different units MAY
   declare interface extension methods with the same name, handled by visibility and overload/ambiguity rules. Interface extension methods cannot be implemented by `override`/
   `virtual` and do not satisfy interface constraints.
9. Not provided in 0.1: `extend I with J;` interface mixin, adding required (body-less) members to an interface,
   static members/operators in interface extension methods, generic interface extension targets with value parameters.

### S12.4.R07 ABI / Runtime

1. Conformance `extend` does not change `D`'s layout, size, alignment, C ABI, RC, identity, or drop.
2. The itable of `dynamic I` is generated at compile time from `D`'s public methods; `extend` adds no observable behavior beyond runtime method-table entries.
3. Precompiled modules MUST export visible `extend` evidence as module metadata; consumers can only use visible evidence (15/17).
4. Conformance `extend` produces no runtime initialization/cleanup; extension methods produce only ordinary functions.

---

## 4. Errors and UB

Compile errors MUST be reported for:

- `extend I with J;`, extension operators, mixins;
- `extend<T>` or other declaration-level type parameters / generic blanket;
- fields, constructors/destructors, operators, or static members appearing in an extension method block;
- an extension method with the same name as an existing member method of the target, or duplicate declarations with the same signature and name within the same unit (or same interface in the same unit) (different parameter lists may overload); multiple visible same-signature candidates that are ambiguous at the call site;
- the target not being struct/class/variant/interface, or being dynamic I / a bare type parameter / a concrete generic interface instance / a nonexistent type;
- the generic target not being a generic struct/class/interface, the target parameters not being plain type parameter names, a parameter count mismatch, or the target having value parameters;
- an interface extension method declaring a `move` receiver on a class receiver;
- no interface after `with`, or the interface not existing;
- duplicate evidence for the same `(D, I)`;
- `extend D with I` not declared in the owning library of D or I (orphan rule, `E_EXTEND_ORPHAN`);
- cross-library `extend D with SealedI` (sealed family constraint, `E_SEALED_IFACE_EVIDENCE`);
- `D` lacking public members satisfying `I` (conformance form);
- evidence not visible yet using `T: I`/`dynamic I` conversion;
- `extend` not at unit top level.

`extend` itself does not produce UB; invisible evidence is a compile error.

---

## 5. Examples

```mu
struct Point { int x, y; }

interface IShow {
    String show() const;
}

// Point already has show(); retroactively declare that it satisfies IShow
extend Point with IShow;

Point p = {1, 2};
dynamic IShow s = p;      // OK, within the scope where the extend is visible
String t = s.show();
```

```mu
struct Point { int x, y; }

extend Point {
    int sum() const {
        return this.x + this.y;
    }

    void shift(int dx) {
        this.x += dx;
    }
}

Point p = {1, 2};
p.shift(3);
int n = p.sum();          // 6
```

```mu
extend Option<T> {
    bool is_some() const {
        match this {
            Some(_): { return true; }
            None: { return false; }
        }
        return false;
    }
}

Option<int> a = Some(5);
bool b = a.is_some();     // true
```

```mu
interface ISeq<T> {
    Option<T> next();
}

struct FilterSeq<T, C> : ISeq<T> {
    private C inner;
    // ...
    public Option<T> next() { /* ... */ }
}

extend ISeq<T> {
    FilterSeq<T, Self> filter(delegate (const ref T) => bool p) move {
        return FilterSeq<T, Self>(move this, p);
    }
}
```

```mu
// Error: the conformance form cannot target an interface
extend IShow with IOther;   // compile error; interface inheritance is written at the interface declaration
extend IBox<int> { int n() const { return 0; } }   // compile error: concrete generic instance

// Error: a field appears in an extension method block
extend Point { int z; }     // compile error

// Error: D does not implement IShow
struct Empty { byte _; }
extend Empty with IShow;   // compile error: missing show()
```

---

## 6. Open questions (this chapter)

1. The evidence metadata format for `public extend` in precompiled modules.
2. Details of visibility diagnostics for cross-library evidence (aligned with the signature closure/`use` rules of 15).
3. Compile-time caching/deduplication implementation for evidence of generic instances (`Box<int>` vs `Box<T>`).
4. Whether finer-grained disambiguation is allowed when multiple evidences from different libraries are visible at once; 0.1 rejects them as duplicate/ambiguous for now.
5. Follow-up support for qualified names of generic extension targets (`a.b.G<T>`; trailing consecutive segments/aliases per 15 S15.3.R03) and value-parameter targets (including generic interface extension targets).
6. Whether extension methods may overload (same target type, same name, different parameters); 0.1 rejects them as duplicate declarations for now.
7. Whether interface extension methods may be called on `dynamic I` (currently static-only, prohibited); entering the itable requires separate design.

---

## 7. Rationale (informative)

- **Each of the three forms has its own job**: `extend D with I;` expresses only conformance; `extend D { ... }` only adds methods to a type;
  `extend I { ... }` only adds static-dispatch extension methods to an interface. None of the three modifies the type definition or introduces inheritance.
- **Effect equals `: I` at the declaration site**: AI and tools only need to determine whether evidence is visible; visible means the constraint is satisfied, invisible means it is not, with no "nearest wins" override.
- **Extension methods are not members**: this avoids changing layout/ABI/itable, resolves calls statically, and corresponds one-to-one with free functions;
  when the type's semantics really need to change, the type definition should be modified.
- **Interface extensions do not enter the contract**: `extend I<T> { ... }` only produces ordinary functions lazily instantiated per `(concrete receiver type, method)`,
  and does not change the interface member set/itable/`dynamic I`; interface inheritance and mixins can still only be written at the interface declaration.
- **Evidence does not propagate**: consistent with the `use` visibility of 15, avoiding implicit propagation of conformance through signatures.
