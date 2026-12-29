# 10 Generics

Status: draft  
Depends: 02 Types, 03 Aggregate, 07 Struct & value, 08 Class, 09 Interfaces, 11 Const, 12 Extension, 13 Memory
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S10.1.R01 ...

> This chapter defines type parameters, constraints, type argument inference, monomorphization, generic interface values, and generic interfaces.
> Implementation strategy (monomorphization, generic HIR/`.mulib`, instance caching, and symbol naming) is in `design_spec/generics-implementation.md`.
> Differences from the old implementation: constraints become **explicit declaration of conformance**, compile-time predicates are added, and inference is extended to constructors/`new`; 0.1 does not do class inheritance, and generic polymorphism is expressed through interface/constraints.

---

## 1. Scope

This chapter specifies:

- generic declarations: `struct` / `class` / `interface` / `variant` / free functions / methods / `extend`;
- method-level generics, generic type aliases;
- const generics (`isize` value parameters);
- constraints: nominal conformance, concrete type sets, compile-time predicates, `&` / `|` / `()` logical expressions;
- type argument inference: free functions, methods, constructors, `new`, expected type;
- monomorphization, instance caching, recursion/depth limits, whole-program visibility;
- generic interfaces as value types, itables generated per instantiation;

This chapter does not specify:

- specialization;
- generic `extern` / cross-library precompiled generics;
- other value types for const generics / const functions / default value parameters (later);
- complete operator rules (04), C ABI (17).

Feature alignment with mainstream languages is in §14.1; when 0.1 does not do a feature, a design reason MUST be given, and "the old implementation did not have it" is not a reason.

---

## 2. Terminology

| Term | Meaning |
|---|---|
| type parameter | type variable `T` at the declaration site |
| method type parameter | type parameter declared by the method itself (`U map<U>(...)`) |
| type alias | transparent alias of the form `type Name<T> = TypeExpr;` |
| type argument | concrete type bound at the use site |
| constraint | condition a type parameter must satisfy |
| conformance | a type explicitly declares that it satisfies some interface (`:` at the declaration site or `extend T with I;`) |
| predicate | compile-time boolean discrimination function (`copyable(T)`, etc.) |
| witness | synthetic type representing the set of constraint members when checking a generic body at the definition site |
| instantiation | ordinary declaration generated from a template + type arguments |
| monomorphization | generating one instance per type argument combination |
| expected type | type required at the use position, used to fill in unbound type parameters |

---

## 3. Syntax

### S10.3.R01 Generic declarations

1. Type parameters are written after the name, and the parameter list contains only names: `<T>`, `<T, U>`; const value parameters are written `<N: isize>` (S10.3.R10). Type parameters no longer accept inline constraints `<T: constraint>`; the old syntax is a hard error (`E_SEMA_UNSUPPORTED`) and MUST be rewritten as a `where` clause (S10.3.R02).

   ```mu
   struct Vec<T> { T[] data; }
   class Box<T> { T v; }
   interface ISeq<T> { isize length() const; T at(isize i) const; }
   variant Option<T> { None; Some T; }
   T max2<T>(T a, T b) where T: IOrder { ... }
   class Mapper { U map<U>(U x) where U: copyable(U) { ... } }   // method-level generic
   struct Matrix<T, R: isize, C: isize> { T[R][C] data; }
   ```

2. Multiple type parameters are separated by commas: `struct Pair<K, V> { ... }`; when mixed with value parameters, value parameters still carry `: isize`: `struct Array<T, N: isize> where T: copyable(T) { ... }`.
3. Type parameters are used as type names **inside the declaration body**: fields, parameters, return types, local variables, `sizeof`/`alignof`, `new`, nested types.
4. A type parameter can reference other type parameters in the same declaration (`T: I<U>`); the order of sibling constraints does not affect resolution.
5. Type parameters are valid only inside the declaration body/constraints and do not leak outside; method-level type parameters are valid only inside the method signature/body.
6. Type parameters can appear on type declarations, free functions, methods, and `extend`.
7. Method-level generic methods of an interface are only statically callable and do not enter the itable (S10.7.R02).
8. Generic constructors (a constructor declaring its own type parameters) are not in 0.1; use type parameters or a static factory function.
9. **Storability precondition**: every type parameter implicitly satisfies `is_value(T) | is_reference(T)` (storable types, S10.6.R03). `void` and `Elements<T>` are not storable types and cannot be type arguments (whether written explicitly, obtained by inference, or obtained through alias expansion—all are rejected, even if the parameter has no `where` constraint); therefore a constraint need not additionally write `is_value(T) | is_reference(T)` (writing it is still legal and always true).

### S10.3.R02 Constraint syntax

1. Constraints are all written in `where` clauses, with entries separated by commas: `where T: constraint, U: constraint`. The left side of each entry MUST be the name of a type parameter declared by this declaration (or an outer one that the method can constrain); an unknown name is a compile error.
2. Position of the `where` clause:
   - struct / class / interface: written after the declaration's conformance / super-interface list and before `{`;
   - union / variant: written before `{`;
   - type alias: written before `=`;
   - free function / method: written after the parameter list and modifiers (`const` / `noexcept` / `move`) and before `{` or `;`;
   - constructor: written after the parameter list and modifiers (`noexcept`) and before the member initializer list or `{`; it can only constrain outer type parameters (constructors do not declare their own type parameters; see S10.3.R05.6).
3. Atoms of a constraint can be:
   - an interface or an interface instantiation (`I`, `I<int>`);
   - a concrete type (`int`, `Point`);
   - a compile-time predicate call (`copyable(T)`, `movable(T)`, `has_default(T)`, `is_pod(T)`, `is_value(T)`, `is_reference(T)`, `is_class(T)`).
4. Combinations are logical expressions:
   - `A & B`: conjunction;
   - `A | B`: disjunction;
   - `( ... )`: grouping;
   - `&` has higher precedence than `|`, and parentheses override precedence;
   - example: `where T: (IAdd & IOrder) | INumber`.
5. Constraints can be written on struct / class / interface / variant / union / type alias / free function / method / `extend` method / constructor. A type parameter name in a method's (including constructor's) `where` first matches the method's own type parameters; otherwise it matches a type parameter of the outer type/interface/`extend` target (outer constraints, see S10.3.R05.4).
6. An interface in a constraint can carry type arguments; concrete types can be enumerated: `where T: int | long`.
7. 0.1 does not support negative constraints (`!I`); overloading by constraint (S10.3.R11) is not specialization, see that section.
8. `sendable(T)` / `shareable(T)` / `const_shareable(T)` are defined by 16 (not expanded in this chapter; the old draft name `syncable` has been unified as `shareable`).

### S10.3.R03 Use syntax
1. Type positions MUST spell out all type arguments (fields, parameters, return types, local variable declarations, type alias targets):

   ```mu
   struct Holder {
       Vec<int> v;             // field type position
       Box<Vec<int>> nested;   // `>>` is treated as two `>`
   }
   Array<int, 4> a = {};      // const value argument
   ```

2. Expression-level generic entities can omit type arguments and infer them:

   ```mu
   int n = max2<int>(1, 2);   // all explicit
   int m = max2(1, 2);        // inferred from arguments
   auto p = Pair(3, 9);       // generic construction: K,V inferred from arguments
   Box<int> b = new Box(7);   // T inferred from arguments/target
   auto r = mapper.map(1);    // method-level generic: U inferred from arguments
   ```

3. `name<...>(` in an expression first attempts to parse as a generic call/generic construction/generic method call; it holds only when parsing succeeds and `(` immediately follows, otherwise it falls back to a comparison expression (`a < b`).
4. Generic functions can be qualified by unit: `std.mem.copy(dst, src)` (the target unit MUST have been directly `use`d; trailing-segment/alias qualification follows 15 S15.3.R03); when two visible templates have the same name, an unqualified call is ambiguous.
5. `auto` is only for local variables and MUST have an initializer; it is not part of generic argument inference.
6. A generic type alias is treated at the use site as the expanded type; the alias itself produces no instance or value construction.

### S10.3.R04 Type parameter scope

1. Type parameters are visible inside the declaration body, constraints, and default method bodies (interface).
2. Method-level type parameters are visible in the method signature, method body, and the method's constraints, and can reference type parameters of the outer type.
3. Type parameters with the same name MUST NOT be repeated in the same parameter list.
4. Type parameters MUST NOT shadow type parameters of an outer declaration or visible type names; the diagnostic names the conflict.
5. Type parameters do not exist as values; their address cannot be taken, and they cannot appear in run-time type tests.
6. Const value parameters are visible in the same generic declaration and can participate in constant expressions; they cannot be used as run-time values.
7. `#if` conditions MUST NOT reference type parameters or const value parameters; `#if` MUST NOT appear in generic parameter lists/type positions (18 S18.4.R02) and only uses unit-level constants; for differences, use complete declarations selected per arm.

### S10.3.R05 Method-level generics

1. Methods of struct / class / interface can declare their own type parameters after the name: `U map<U>(...)`.
2. Methods in `extend` can also have method-level type parameters.
3. Constraints on method-level type parameters are written in the method's `where` clause; inference, monomorphization, and recursion limits are the same as for free functions. A method `where` can also constrain type parameters of the outer type/interface/`extend` target (for example `Vector<T>.clone() const where T: copyable(T)`); such outer constraints are checked at the call site against the receiver's actual type arguments, and if unsatisfied a diagnostic is reported at the call site without instantiating/building that method body. Outer constraints on constructors work the same way: they are checked at the construction call and at implicit conversion call sites against the target's actual type arguments; if unsatisfied a diagnostic is reported (naming the unsatisfied `where`), and that constructor does not participate in implicit conversion and its body is not built.
4. Method-level generic methods in an interface are only statically callable: they do not enter the itable, and calling through `dynamic I` is a compile error (S10.7.R02).
5. Method-level type parameters MUST NOT have the same name as the type declaration's type parameters or shadow outer parameters.
6. Constructors do not support independent method-level type parameters (S10.3.R01.8); when needed, use a static factory method (static methods can use the outer type's type parameters). A constructor can write a `where` clause constraining outer type parameters (see S10.3.R02.2).
7. Operator methods MUST NOT declare method-level type parameters (including type parameters and const value parameters); the operand type is determined by the concrete type, type-level generic, or interface.
8. struct/class static methods can declare method-level type parameters (2026-12-07); interface static methods are likewise supported (including generic default bodies, 09 S09.3.R02.10). Static methods still have no `this`, use static dispatch, do not enter the itable, and do not support `dynamic I`; a non-overloaded static method without method-level type parameters can be used as a function value (06 S06.2.R04.4), but a method-level generic static method cannot be used directly as a function value; constructors, operators, and lifecycle hooks still do not support method-level type parameters.
9. Static members of an interface (09 S09.3.R02.10) are used only for static conformance/generic constraints and static calls through concrete types: when `T: I`, they can be used as `T.static_method(...)` / `T op ...`; during monomorphization they are replaced by the concrete type and static members are resolved directly; static members do not enter the itable and are not called through `dynamic I`; resolution and explicit qualification are in 09 S09.4.R13.11.

### S10.3.R06 Generic type aliases

1. Form: `type Name<T, ...> = TypeExpr;`, declared at unit top level.
2. A type alias is **transparent**: `Name<int>` is completely identical to the expanded type and produces no new nominal type, layout, or ABI.
3. Type parameter constraints are written in a `where` clause (`type Name<T> where T: constraint = TypeExpr;`); value parameters can only be `isize` and have no constraints; the alias body can reference other aliases, built-in types, generic instantiations, function types, `dynamic I`, and arrays.
4. Aliases cannot be used as value constructors; they have no fields/methods/`new` and cannot declare conformance.
5. At the use site, aliases are expanded first, then type checking, constraint checking, and inference pattern matching are performed.
6. Recursive aliases (direct or indirect) are a compile error; the expansion depth limit is 256 levels (consistent with generic instantiation), and exceeding it reports the same diagnostic.
7. Aliases cannot be partially applied (`Name` as a higher-kinded type is not supported); all type parameters MUST be given.
8. Alias visibility follows 11's unit rules.

### S10.3.R11 Constraint overloading (generic types, generic functions and methods)

1. **where is not part of the signature/ABI**: `where` does not participate in function/method parameter signatures, function types, exported symbol names, or the C ABI; it determines whether a candidate is viable and the selection order among same-signature candidates.
2. **Generic type overloading**: within the same unit, multiple generic types with the same name, same declaration kind (struct/class/interface/variant/union each form their own group; the same name MUST NOT be used across kinds), same number of parameters, and the same type/value parameter shape can be declared, distinguished by different `where` constraints. Declarations are ordered by source order; during instantiation the first declaration whose constraints are satisfied is selected.
3. Two declarations in the same unit with the same name, same kind, same shape, and exactly identical `where` constraint text are a duplicate declaration error; generic types with the same name across units do not constitute overloading (duplicate declaration error). If no constraint is satisfied, instantiation reports a constraint error.
4. Each overload's instance type identity/mangling includes the overload index; different overloads instantiate to different nominal types. Self-referential type names in an overload's declaration body resolve to the outer overload declaration currently being instantiated.
5. **Function/method overloading**: generic functions/methods with the same name and different parameter signatures follow 06 S06.3's overload ordering, and are filtered by `where` at the candidate viability stage (candidates whose constraints are unsatisfied are not viable).
6. Same-name functions/methods with the same parameter signature (ignoring `where`) and different `where` form an ordered group: the first candidate whose constraints are satisfied is selected in source declaration order; a declaration without `where` serves as a fallback and is used only when no constrained candidate is viable (even if it is declared before the constrained candidates). Two declarations with the same signature and exactly identical `where` text are a duplicate declaration error.
7. The ordered group rule above applies to free generic functions, method-level generic methods, methods with outer type parameter constraints, interface default methods, and interface/ordinary `extend` methods; extension methods with the same name across units are still handled by 12's ambiguity rules and are not ordered by source order.
8. Outer constraints on interface default methods (constraining the interface's type parameters) are checked when a concrete type implements the interface and calls the method, against the interface's actual type arguments; outer constraints on extension methods (constraining the `extend` target's type parameters) are checked against the receiver's actual type arguments.
9. **`extend` target of a generic type overload**: in `extend G<T, ...>`, the target name can be a generic overload group in the same unit; an `extend` declaration does not select or bind one overload by `where`, but applies to every instance produced by **all overloads** of that name (12 S12.4.R06.1). The extension method's own outer constraints are checked at the call site per item 8 and do not participate in overload selection; an `extend` block has no declaration-level `where`, and constraints can only be written on individual methods (12 S12.3.R02).

### S10.3.R07 REMOVED (default type arguments)
0.1 does not provide default type arguments; type positions MUST spell out all type arguments. The rule content has been deleted, and the ID is not reused.

### S10.3.R10 const generics

1. Value parameters are written `<N: isize>`; N is a compile-time `isize` constant, not a type; it can be mixed with type parameters: `Array<T, N: isize>`.
2. Value arguments MUST be constant expressions of type `isize` (02 S02.5.R07): literals, manifest constants, builtin constants, value parameters, `+ - * / %`, parentheses, `sizeof`/`alignof`/`offsetof`, `as`, `get_define_int` (requires `as isize`).
3. Value parameters can appear in array lengths, `sizeof`/`alignof`, and other constant expressions; they cannot be used as run-time values (cannot be assigned/passed to run-time parameters).
4. Array length expressions MUST evaluate to `> 0`; `T[0]`, negative values, overflow, and division by zero are compile errors.
5. Other integer manifest constants/builtin constants used as value arguments require `as isize` (or being declared directly as `isize`); there is no implicit conversion. `target_pointer_bits` is `isize` and can be used directly; `get_define_int` returns `long` and requires `as isize`.
6. Value parameters can appear on type declarations, interfaces, variants, free functions, methods, type aliases, and `extend` type parameters; 0.1 does not provide default value parameters.
7. Inference: N is inferred from a `T[N]` parameter/expected type (static array length); in other cases it is explicit.
8. The monomorphization key includes the `isize` value; canonical name `Array<int, 4>`; recursion/depth limit 256; symbol naming is in `design_spec/generics-implementation.md`.
9. Value parameters do not enter the run-time ABI; the instantiated type is an ordinary type.
10. 0.1 does not do: other value types (`usize`/`bool`/`char`), const functions/loops/conditions/block-style `if` expressions, type-level comparisons/assertions, default value parameters.
11. const value parameters MUST NOT appear in `#if` conditions; `#if` is not a per-instantiation specialization mechanism (18).

---

## 4. Type inference

### S10.4.R01 Inference sources and priority

1. Inference sources in priority order:
   1. explicitly written prefix type arguments;
   2. argument types (free function, method, construction arguments);
   3. expected type (initialization, assignment, `return`, call argument, `if` expression, aggregate field, variant payload, array literal/`Elements<T>` element, const binding, type alias target, inside generic bodies, across units);
   4. receiver type (method).
2. **Arguments first**: the expected type only fills parameters not determined by arguments; when the target conflicts with an argument, the argument is not overwritten. Source priority is preserved during inference: higher-priority evidence can overwrite a binding previously given by a lower-priority source; the same priority giving different bindings is an inference error; a different binding from a lower priority neither overwrites nor reports an inference conflict, and the conversion check at that expression position reports the type mismatch.
3. A target whose shape does not match is ignored (for example, when the target is a convertible type, interface, or parent type, it cannot be used to select an instance).
4. An internal contradiction in the target (the same parameter required to be two different types) is a compile error.
5. Inference cannot rely solely on a function's return type, field type, or name; there MUST be an argument or expected type.
6. A static array's const value parameter is bound by `T[N]` pattern matching/expected type; the value MUST be `> 0`.
7. The expected type can be a **partially instantiated type** (undetermined type parameters as inference holes, such as `delegate (int) => Option<?U>` / `Result<?U, E>`); constraints produced when a lambda body unifies with the expected delegate shape belong to the outer call's argument evidence.
8. After inference completes, constraints are checked (nominal conformance + predicates).

### S10.4.R02 Inference positions
1. Inference applies to:
   - free function calls;
   - generic method calls `x.map(1)`, `x.map<U>(1)`;
   - generic struct value construction `Pair(3, 9)`;
   - generic class construction `new Box(7)`;
   - inferring const value parameter N from a `T[N]` parameter/expected type;
   - expression results with an expected type (the positions listed in S10.4.R01 clause 3).
2. 0.1 does **not** infer:
   - bare type annotations (`Box b = ...`): type positions must write all arguments, or use `auto`;
   - generic arguments in field/parameter/return types;
   - the generic target of `is` / `as` (must be explicit);
   - generic function values (`auto f = max2;`);
   - a constructor's own method-level type parameters (do not exist in 0.1);
   - const value arguments from non-array-length sources (must be explicit).
3. Generic construction disambiguation:
   - `Pair(3, 9)` is treated as construction when `Pair` resolves to a generic type and there is no function candidate with the same name;
   - if a function and a generic type with the same name are both visible, report ambiguity and require explicit type arguments or a unit qualifier;
   - in `new Box(7)`, `Box` must be a type; the argument infers T;
   - explicitly instantiated generic struct construction follows the same rules as ordinary structs: positional `B<int>(expr, ...)`, named `B<int>(field = expr, ...)` (must cover all fields), zero value `B<int>()`; with a user constructor, constructor parameter names are used; without a constructor, aggregate field names are used (04 S04.1.R02.3).
4. Generic methods and same-name overloading:
   - `x.map(1)` looks up `map` only in the member set; there are no extension methods.
   - Non-generic candidates with the same name take precedence; generic candidates bind type parameters by inferring the pattern of S10.4.R02, are eliminated by the constraints of S10.3, and if still not unique → ambiguity (06 S06.3.R01).
   - Method-level type arguments follow the partial-explicit rules of S10.4.R05.
5. Type aliases are expanded before inference; an alias's type parameters do not participate in call-site inference (the alias must be complete or is expanded).
6. A construction/call with no arguments, no expected type, and no way to infer is a compile error.

### S10.4.R03 Inference matching pattern
1. The argument type is structurally matched against the declared parameter **pattern**:
   - bare `T`: binds the argument type itself; top-level `const` is stripped;
   - `T*`, `T[N]`, `T[]`/`T[][N]`: bind the element type; dimensions must agree; static array lengths do not participate in **type parameter** inference; binding of an explicit `isize` value parameter `N` is described in .4;
   - generic patterns `Vec<T>`, `Box<Vec<T>>`: match the same template instance and bind by type argument;
   - `ref T` / `const ref T`: binds the referent type;
   - function/delegate types `(T) => R` / `delegate (ref T1, const ref T2) => R`: match by parameter pattern (by value/`ref`/`const ref`), parameter types, and return type; if the patterns don't agree, nothing is bound.
2. Static array decay to `T*` and the `T[N] → T[]` conversion still occur per 02 rules; inference uses only the matched element type.
3. Each type parameter is bound at its first occurrence; later occurrences must agree, otherwise an error is reported.
4. Static array patterns `T[N]` / `T[R][C]`: bind type parameters and bind `isize` value parameters from the argument array length; the length must be `> 0`. Only a bare value parameter in the array length can be inferred; an arithmetic expression present requires explicit arguments.
5. Non-static-array contexts cannot infer const value parameters from values; they must be explicit.
6. No implicit type conversions are performed to make a pattern match; a pattern mismatch is an inference failure.
7. Matching/unification may act on partial expected types containing undetermined parameter holes: concrete structures are unified recursively by pointer/array/generic instance/delegate shape, and holes are bound to concrete types provided by the argument, the lambda body, or the expected type.

### S10.4.R04 Deferred arguments and failure
1. Arguments that require a parameter type to be valid (bare alternatives `Some(3)`/`Ok(3)`/`None`, `null`, empty aggregate `{}`, empty array `[]`, ranges, etc.) have checking/lowering **deferred** while the parameter type is undetermined.
2. Lambda arguments are built according to the parameter's partial delegate/function type: the parameter type/pattern is unified with the expected type, and the expected return type (which may contain holes) enters the lambda body (used directly for an expression body; each `return` of a block body is checked/unified against it); constraints produced by body expressions and generic calls nested in them bind the outer call's undetermined parameters. Body/argument expressions that still require a concrete target type in order to be determined are deferred until after solving.
3. Deferred arguments/subexpressions are checked against the concrete parameter after solving, and are processed in source evaluation order; if their parameter still depends on unbound parameters, they remain deferred.
4. Later arguments or the expected type can bind previously undetermined parameters; results from higher-priority sources overriding lower-priority bindings take effect on the final types after solving.
5. Inference variables are compiler-internal temporary representations at a call site: after solving, all affected HIR types are replaced with concrete types, then instantiation/checking runs; they MUST NOT appear in final HIR, MIR, ABI, or debug output (the HIR verifier rejects any leaked inference variable). Bindings from lower-priority sources (expected type/receiver) remain overridable tentative bindings until solving of the root call completes; nested generic calls MUST NOT prematurely freeze the outer tentative types or rewrite outer-level expressions; equality relationships between type parameters remain as a constraint chain and are published only once at the end. After solving, semantic checks that depend on concrete types are redone (copy/move, layout, conversions, constraints, hook selection, etc.); constraints containing inference variables are deferred until the final type arguments have been substituted and then checked.
6. A diagnostic for inference failure MUST state the reason: two same-priority sources giving different types for the same parameter, shape mismatch, no argument/target to determine it, the deferred argument's own failure reason; an unbound type parameter is reported only once with a hint to write the full type arguments, and derived errors MUST NOT cascade into `unknown type` / internal errors.

### S10.4.R05 Partial explicit and disambiguation
1. Only prefix type arguments MAY be written: `max2<int>(...)`, `x.map<U>(...)`; explicit positions are treated as concrete types, not rebound and not inferred again.
   Value parameters can likewise be given integer constant arguments explicitly (`sum<3>(...)`, `b.width<4>()`); positions correspond one-to-one to the type/value parameters in the declaration.
2. A fully explicit list is used as-is; no inference is performed.
3. Parsing of `name<...>(` follows S10.3.R03.3; if parsing fails, it falls back to a comparison expression.
4. An unqualified call to visible templates with the same name is ambiguous; a unit qualifier can disambiguate.
5. `>>` in type arguments is split into two `>`.
6. Unbound type parameters must be written in full; 0.1 has no default type arguments.

### S10.4.R06 Constraint checking timing
1. Inferred type arguments (including method-level ones) are checked against constraints before instantiation using evidence visible in the current unit: nominal conformance, concrete type sets, predicates; each satisfied conformance obligation resolves to a unique **witness** (an own conformance/intrinsic, or a concrete `extend D with I` declaration, or a `D: J` declaration inherited through an interface), and it is collected into this instantiation's witness set.
2. If one obligation has multiple visible witnesses (duplicate evidence, a direct conformance coexisting with an inherited one, etc.), report an error per 12 S12.4.R03 / 15 S15.6; choosing the nearest is not allowed; only a unique witness can enter the instance key.
3. Generic body checking at the definition is described in S10.6.R06; at instantiation it is checked again against the concrete types; method-level generic constraints are checked at each call's instantiation.
4. An error for a constraint/predicate failure points to the call site and includes the instantiation chain.
5. `--strict` may warn about generics that are never instantiated (body unchecked). (Proposal: `--strict` is not yet implemented, S00.3.R02; the CLI does not provide this switch.)

---

## 5. Instantiation

### S10.5.R01 Monomorphization

1. Each combination of type arguments generates one ordinary declaration; an instance has no "generic" runtime representation.
2. Instantiation products follow the same rules as handwritten declarations (layout, construction/destruction, interfaces, ABI behavior all agree).
3. Method-level generics generate ordinary methods per `(method, type/value arguments)`; const generics generate value instances per `(template, type args, value args)`; type aliases produce no instances (transparent expansion).
4. Under the 0.1 source model, a generic definition must be visible at the point of instantiation; implementation strategy and precompilation/cross-library schemes are in `design_spec/generics-implementation.md`.
5. Cross-library precompiled generics are not a 0.1 commitment; the 2026-12-10 direction of generic HIR templates + `.mulib` is deferred, see `design_spec/generics-implementation.md`.

### S10.5.R02 Laziness, caching, and canonical names

1. Instances are created on demand; the same `(template, type args, value args, witness set)` reuses one instance; a method instance's key includes the method identifier. The witness set contains only the evidence actually used to satisfy the constraints in this instantiation (excluding evidence visible in the current unit but unrelated), traversed in the canonical order of the template's constraints, deduplicated, and sorted; witnesses for the nested type arguments' own generic constraints are included recursively (subject to the 256-level instantiation depth limit).
2. Canonical identity of a witness: an own conformance/prelude intrinsic is fixed with the type declaration's identity (it may be marked fixed); an `extend D with I` witness = declaring unit's full name + canonical declaration identity/ordinal + canonical name of `(D,I)`; when satisfied via interface inheritance, record the `D: J` witness actually used + the static inheritance relationship.
3. Canonical names are used for `same_type` and symbol names: `Vec<int>`, `Array<int, 4>`, `Vec<Vec<int>>` (one space after a comma); the witness set is not spliced into user-visible canonical names, only into instance keys and symbols.
4. Instances with the same `(template, type args, value args)` but different witnesses are different identities/symbols; identical witnesses reuse the same instance/symbol across units. The implementation-side caching and symbol mangling scheme is in `design_spec/generics-implementation.md`.
5. Type aliases are expanded first, then the instance key is formed from the underlying type; the alias itself produces no instance.
6. When the same generic sees different evidence in two units, one can instantiate and the other reports "evidence not visible" at the call/instantiation point; this is the expected per-unit visibility check; all successfully instantiated instances carry the actual witness identity.

### S10.5.R03 Recursive instantiation and depth limit
1. Recursive instantiation is allowed through **layout-independent indirection**: raw pointers, RC/dynamic array handles, or generic types whose layout does not depend on the recursive argument (such as `Box<T>`, whose fields only use `T*`/handles). Type layout is computed using the indirection's fixed size/alignment without needing to complete the recursive argument. For example, `struct Node { Box<Node> next; }` and `struct Node { Option<Box<Node>> next; }` are allowed; `struct Node { Option<Node> next; }` is not allowed (recursive by value).
2. Construction/destruction/methods that need a complete `T` are instantiated on demand after the wrapper type is complete; a method body may recursively call a method of the same instance (runtime recursion/stack overflow is not a compile error).
3. Recursion by value (layout depends on `T`, e.g. `W<W<...>>` for `struct W<T> { T v; }`, or `struct Node { Option<Node> next; }`) remains a `recursive generic instantiation` error.
4. Endlessly producing new instances (e.g. `Deep<Box<T>>` expanding layer by layer, `Array<T, N+1>` growing layer by layer) is caught by the nesting depth limit (0.1 uses 256 levels); recursive indirection does not re-expand the same instance.
5. Diagnostics include the instantiation chain and distinguish "recursion by value" from "depth limit exceeded".

### S10.5.R04 Generic interface values
1. `dynamic I<int>` is a value type; each instantiation has its own unique instance identity (descriptor/itable; see `design_spec/runtime-abi.md` §14).
2. Dispatch tables of interfaces from different instantiations do not affect each other (`I<int>` and `I<String>` method dispatch do not overwrite each other).
3. A class can implement multiple instantiations of a generic interface; a struct only satisfies statically, produces no interface value, and is not boxed.
4. A generic interface can inherit a generic interface: `interface IList<T> : ISeq<T>`.
5. A generic method of an interface (method-level type parameters) does not enter the itable; it can only be called statically (S10.7.R02).

### S10.5.R06 Modifiers and layout
1. `nocopy` / `nomove` / `align(N)` / `packed` are evaluated per instance; instances retain the modifiers. The `N` of `packed`/`align(N)` may use a const generic value parameter; layout and `packed_safe(T)` field restrictions are checked after instantiation (02 S02.6).
2. Predicates (`is_pod`, etc.) are evaluated on the instance using the concrete type.
3. A generic declaration itself cannot be `export`; whether an instantiated concrete type can cross the C ABI is determined by the rules of 13.
4. Generic instances do not produce a stable cross-compilation-version ABI.

### S10.5.R07 Field promotion (`promote`) and instantiation

> For the complete rules see 03 S03.2.R03 (the generics clause is R03.12); this section only specifies the resolution point and diagnostic location under generics.

1. The promoted set of a generic container/generic field is resolved **per instantiation**: each instantiation of `W<T>` independently computes the base, whitelist, and claim (03 S03.2.R03.3–7); diagnostics name the instantiated type (e.g. `W<int>`) and list candidate sources per 03 S03.2.R03.7.
2. When the field type is a type parameter (`struct W<T> { T v; promote v; }`), the method/field set comes from the members **declared by the instantiated type itself** (same as ordinary field promotion); constraints neither provide nor restrict the member set. When instantiated with a type that has no promotable members (e.g. `int`), the set is empty — the declaration is allowed (proposal: the `--strict` warning is not yet implemented, S00.3.R02; same as S10.6.R06.4).
3. A missing name in the whitelist/claim is an error per instantiation (`E_PROMOTE_CONFLICT` / `E_SEMA_UNKNOWN_NAME`); `-name` is a no-op on instantiations lacking that name and reports no error, otherwise one declaration could not cover all instances.
4. For promoted methods/fields, `this` and `Self` are the **field type**, not the wrapper (03 S03.2.R03.9/R03.12); at instantiation the field type is substituted with this instance's type arguments, and the wrapper type does not participate in `Self` substitution.
5. Promoted names do not participate in constraint satisfaction or `dynamic I` conversion: whether a generic argument satisfies `T: I` still follows 10 S10.6.R01, looking only at own conformance and visible evidence (03 S03.2.R03.11).

---

## 6. Constraint semantics

### S10.6.R01 nominal conformance

1. `T: I` holds if and only if:
   - own conformance: `struct S : I` / `class C : I` at the type declaration, or a prelude built-in (S10.6.R07);
   - or there exists **visible** `extend T with I<Name = Type>;` evidence (`12-extension.md`).
2. There is no structural/duck typing/implicit conformance.
3. Both structs and classes can satisfy an interface; a struct only satisfies statically, a class can also be used as `dynamic I`.
4. When declaring conformance, method shapes are checked; default methods are materialized per implementing type.
5. Conformance that is undeclared or whose evidence is not visible cannot be used as an argument for `T: I`, nor converted to `dynamic I`.
6. If `J : I`, a visible J conformance also provides I's conformance (transitivity of interface inheritance).
7. Own conformance is globally visible; retroactive conformance evidence is visible per `use`/effective visibility and is not transitive (12 S12.3.R04/S12.3.R05, 15 S15.6); type visibility does not imply evidence visibility.
8. Generic bounds are checked at the **use/instantiation point** against visible evidence, resolving a unique witness for each obligation to form the witness set; monomorphized code is generated where the evidence is visible. Multiple visible witnesses are an ambiguity/duplicate error; choosing the nearest is not allowed.
9. Instance identity includes the witness set per S10.5.R02: instances with the same template/type args/value args but different witnesses are different identities/symbols; the same witness is reused across units. Instance caches and precompiled module metadata (if precompilation is implemented) must include the witness set (implementation see `design_spec/generics-implementation.md`; 0.1 source model see S10.5.R01.4/5). The restriction "evidence must be visible in the generic definition's unit" is rejected (it would forbid the legitimate use of library generics + user types/evidence).

### S10.6.R02 Type sets and member sets

1. Each constraint atom defines a type set and an available member set:

   | atom | type set | member set |
   |---|---|---|
   | concrete type `int` / `Point` | single element | the type's public members and builtin operations |
   | `struct S` | single element | fields + methods |
   | `class C` | single element | public fields + methods |
   | `interface I` | types declared to satisfy I (open) | I's methods (including default methods) |
   | predicate `P(T)` | types satisfying P (filter) | adds no members; unlocks capabilities |

2. Combination rules (the dual rules inherited from the old design):

   ```text
   T: A & B  →  type set = A ∩ B (narrower)  →  available members = A ∪ B (richer)
   T: A | B  →  type set = A ∪ B (wider)     →  available members = A ∩ B (poorer)
   ```

3. Constraints are logical expressions: `(...)` grouping, `&` binds tighter than `|`. Type sets/member sets are computed recursively by structure:
   - `&`: intersection of type sets, union of member sets;
   - `|`: union of type sets, intersection of member sets.
4. Open branches do not enumerate implementers; the member set is determined only by declared signatures.
5. Exact matching: constraint checking performs no implicit conversions.
6. Predicates only filter the type set and add capabilities; they add no members: the members of `T: I & is_pod(T)` still come from I.

### S10.6.R03 Compile-time predicates
1. 0.1 predicate set:
   | Predicate | True if and only if | Unlocks |
   |---|---|---|
   | `copyable(T)` | The copy operation of T is legal: `y = x` / pass-by-value compiles (regardless of shallow/deep or cost). Manual-lifetime types MUST have a copy ctor and not be `nocopy`; ordinary types derive it from their fields; `void` is false (`Elements<T>` as a borrowed view MAY be passed/bound by value, so copyable remains true) | Copy, assignment, pass-by-value/storage |
   | `movable(T)` | The move operation of T is legal: `move x` / by-value transfer / ownership transfer compiles. Manual-lifetime types MUST have a move ctor + move assignment and not be `nomove`; ordinary types derive it from their fields; `nocopy` does not affect movable; class/interface handles and dynamic array handles are movable; `void` and `Elements<T>` are false; `nocopy nomove` types are not movable | `move` expressions, ownership transfer, moved-from state |
   | `nothrow_moveable(T)` | T's move ctor + move assignment (when applicable) are both `noexcept`, including allocation failure not throwing; POD/scalar/handle true; manual hooks MUST be explicitly `noexcept`; anything that may throw → false | safe `take(move T)`, container relocation optimization |
   | `nothrow_default(T)` | Default/zero-value construction does not throw (including allocation failure); requires `has_default(T)`; POD/scalar true; class `new T`/default construction that may allocate → false | safe `take_or_default(ref T)` |
   | `nothrow_assignable(T)` | The copy/move assignment used by `replace` does not throw (including allocation failure); POD/handle true; manual hooks MUST be explicitly `noexcept` | safe `replace(ref T, T)` |
   | `has_default(T)` | A value type (scalar/pointer/enum/struct/union/static array/variant) can be default-constructed: a struct with no user ctor requires all fields to be default-constructible and to have no "const field without a default value"; any user-declared ctor (including `implicit`/copy/move) suppresses the implicit default, and it is true only when there is a user constructor overload callable with zero arguments; enum is always true (first member); union is always true (zero value via `{}`/`U()`); variant is true when its first alternative can be default/zero-value constructed; a class is true when it has a zero-argument/synthesized zero-argument constructor (using zero-argument `new T`); interface false; `Elements<T>` false | Value type `T()` (default-value rules in 07 S07.3.R03); class zero-argument `new T` (does not provide `T()`) |
   | `is_pod(T)` | T is a C-compatible POD: no RC, no user lifetime hook (copy/move ctor/assign/dtor), no `T[]`/`String`/class/interface/variant payload; a union is POD when all its members are POD and it has no hook; variant itself is also not POD (tag/union are not C ABI) | C ABI, `sizeof`/`alignof`, memcpy semantics; implies `is_value & copyable & has_default` |
   | `packed_safe(T)` | T can be a field of a packed struct/union (02 S02.6.R03.2): scalar/enum/pointer, POD aggregate, static array; no RC/cleanup/hook, and no explicit `align(N)>1` (packed context) | Member constraints for packed fields/generic containers |
   | `union_member_safe(T)` | T can be a member of a non-packed union (02 S02.6.R03.2, 03 S03.4.R02.1): on top of `packed_safe`, allows POD members with explicit `align(N)>1`; packed unions still accept only `packed_safe` | Member constraints for unions/generic unions |
   | `is_value(T)` | Value storage: scalar, pointer, enum, struct (including `String`, `Box`, `Rc`, `Arc`, `Weak`, `WeakArc`), union, static array, variant | Inline storage, array elements, pass-by-value; a union's `T()` yields the zero value |
   | `is_reference(T)` | Reference storage: class, `dynamic I`, dynamic array `T[]` | Shared/RC storage, reference semantics; weak/new/interface conversion are provided by `is_class` |
   | `is_class(T)` | T is a class | `new T(...)`, weak, identity, interface value conversion; implies `is_reference` |
   | `is_const(T)` | T is declared as `const class` / `const struct` (11 S11.4.R03); a declaration-level predicate, with no structural inference; a `const T` view inherits the underlying T | Recognize declaration-level immutable types; does not mean deep immutability, `sendable`/`shareable`, or thread safety |
   | `sendable(T)` | T's ownership/destruction can be safely transferred across tasks/threads (full structural inference and library type rules in 16 S16.1.R08: scalar/POD/static array/struct-variant with all fields, shareable shared class, conditional library types, parallel String) | Cross-task/thread entry points, channel send, container constraints |
   | `shareable(T)` | T can be safely shared by multiple tasks/threads; structural inference as in 16 S16.1.R08; ordinary class/dynamic array/interface/delegate/Rc/Weak are false; shared class per 08 S08.3.R05 | Read-only sharing/library synchronization type payloads; mutable sharing still goes through locks/gates |
   | `const_shareable(T)` | A `const T` view can be safely shared across tasks/threads; shared class is inferred by 08 S08.3.R05, the rest follow the underlying type | `const T` fields/arguments across entry points and shared class const views |
   | `atomic_scalar(T)` | T is a 1/2/4/8-byte integer (`byte`/`char`/`short`/`ushort`/`int`/`uint`/`long`/`ulong`), `bool`, or a raw pointer type (`T*`/`void*`); enum, function pointer, delegate, floating point, aggregate, class/interface/container are false (16 S16.1.R05, `std.atomic`) | `T` constraint of `Atomic<T>`; `atomic_load/store/swap/compare_exchange*` |
   | `atomic_integer(T)` | T is one of the 8 integer types above (`bool`/pointer/enum are false); implies `atomic_scalar(T)` | `fetch_add`/`fetch_sub`/`fetch_and`/`fetch_or`/`fetch_xor` (`Atomic<T>` and atomic primitives) |

    Note: A dynamic array `T[]` is reference storage; `String` is implemented as a struct and is value storage. Zero-argument construction for `T: has_default(T)`: value types use `T()` to produce the default value (default value table in 07 S07.3.R03: scalar 0/false, enum first member, pointer/function pointer/delegate null, union zero bytes, variant first alternative, static array element-by-element default, `String` as `""`; struct field by field in declaration order, explicit > default member initializer > `Field()`); any user-declared constructor (including `implicit`/copy/move) suppresses the implicit default, and `T()` is usable only when a user constructor overload callable with zero arguments exists; for a struct, the implicit default is unavailable (predicate false) when a field cannot be default-constructed or there is a const field without a default value; a class is allocated and zero-argument constructed with `new T` (false without a usable zero-argument/synthesized zero-argument constructor); interfaces are not allowed. Writing `T()` in a generic body requires `T` to be a value type (`is_value(T)`), and writing `new T` requires `is_class(T)`; `has_default(T)` alone does not unlock the other spelling; default construction is written `T t = T();` / `auto t = T();` (no direct-initialization declaration `T t()`). `Elements<T>` is a built-in read-only list view (02 S02.2.R10), not a value/reference storage type: `is_value(Elements<T>)`/`is_reference(Elements<T>)` are false, `movable(Elements<T>)` is also false (a view has no ownership to transfer; likewise `void`), but a borrowed view MAY be passed/bound by value (`copyable(Elements<T>)` is true), and it cannot be held as a field/return value, only used as a parameter/local borrow/loop source. `void` and `Elements<T>` are not storable types and cannot be generic type arguments; every type parameter implicitly satisfies `is_value(T) | is_reference(T)` (S10.3.R01.9), so that disjunction need not be written again in constraints. The copy/move/dtor hooks of manual-lifetime types (07 S07.2.R05) participate in the predicates: `copyable` requires a copy ctor and not `nocopy`; `movable` requires a move ctor + move assignment and not `nomove`; any lifecycle hook makes `is_pod` false; generic containers MUST call T's hooks at instantiation. `copyable` and `movable` are independent: `nocopy` affects only copy, `nomove` affects only move; both are false for `nocopy nomove` types. A `variant`'s copyable/movable/sendable/shareable are inferred structurally from its payload; `is_pod` is always false (not C ABI, see 03-aggregate.md). `nothrow_moveable` / `nothrow_default` / `nothrow_assignable` are preconditions for safe `std.mem.take`/`take_or_default`/`replace`; if any may throw (including OOM) it is false, and one switches to `unsafe` or a type-specific API. `is_pod` implies `nothrow_moveable & nothrow_default & nothrow_assignable`. `packed_safe` / `union_member_safe` are layout/member eligibility criteria, usable in generic constraints and `#if`; they do not establish conformance, nor do they change the validity stratification of union reads (03 S03.4.R02). `has_default(U)` being always true only means zero-initialization via `{}` / `U()` is a legal construction, and does **not** mean zero bytes are valid for a given member; reads still follow the validity stratification of 03 S03.4.R02.2 (may require `unsafe`). `is_const(T)` is a declaration-level, shallow-semantics predicate: it only means T is publicly declared as `const class/struct`; when a field is a class handle/pointer, the pointee can still be modified; it is not `sendable`/`shareable`. `implicit` conversion constructors do not change the above predicates; `implicit` conversions do not participate in generic constraint satisfaction (constraint checking remains exact-match and does not invoke implicit construction).

2. Predicates are **compile-time** boolean atoms; they are evaluated after type substitution and have no runtime cost.
3. Predicates can be used in constraints, `#if`, and `std.comptime`; they cannot be called as runtime functions.
4. Predicates do not establish conformance and cannot substitute for `T: I`.
5. `&` means all hold, `|` means any holds; for `|`, the capability set is the intersection.
6. A constraint consisting only of predicates (such as `T: is_pod(T)`) unlocks only that predicate's capabilities and provides no field/method members.
7. Implications between predicates can be used for capability inference: `is_pod ⇒ is_value & copyable & has_default & nothrow_moveable & nothrow_default & nothrow_assignable`; `is_class ⇒ is_reference`; `is_reference ⇒ copyable`. The reverse does not hold.
8. `sendable(T)` / `shareable(T)` / `const_shareable(T)` are defined by 16 (the old draft name `syncable` is uniformly `shareable`); `sendable(T)` means **ownership/destruction can be safely transferred across tasks**, independent of copy/move; **sending by value** additionally requires `copyable(T) | movable(T)` (see 16 for details). For `is_reference` on `dynamic I` / `T[]`, its capability boundary (weak/new only for `is_class`) is in Open questions. `atomic_scalar(T)` / `atomic_integer(T)` only filter the set of types and do not establish conformance; `atomic_integer ⇒ atomic_scalar`, and no other predicates (`sendable`/`is_pod`/`copyable`, etc.) change because of them.

### S10.6.R04 Default methods and conformance

1. I's default methods are materialized per T once a built-in conformance or visible retroactive evidence is established; T need not implement the default methods itself.
2. A generic body with `T: I` can call I's default methods; the constraint guarantees that T has a visible conformance to I.
3. Structural satisfaction does not exist; default methods are not automatically attached to types that have not declared conformance by "shape matching".

### S10.6.R05 Exact matching

1. Constraint checking requires the signature of an interface member to match the implementation exactly: name, parameter types, return type, `const`, receiver form.
2. No implicit conversions and no return-type covariance.
3. Operator members are checked per the arity, receiver const, and return rules of 06 S06.2.R03; the receiver is implicit.
4. Diagnostics MUST state which member is missing / which signature does not match.

### S10.6.R06 Witness checking at the definition site

1. A constrained type parameter is checked at the definition site using a witness:
   - the witness carries the member set and capability set computed from the constraint expression;
   - a generic body can use only the members/capabilities provided by the witness;
   - accessing a field, writing through a read-only subscript, or calling an undeclared method is reported as an error at the definition site.
2. Predicates provide capability sets; a generic body can use only operations permitted by those capabilities.
3. Constraint expressions (including `&` / `|` / parentheses) all compute member sets and capability sets, so all can be witness-checked; only unconstrained parameters remain checked at instantiation.
4. `--strict` warns about generics that are never instantiated; unchecked templates may be silently wrong. (Proposal: `--strict` is not yet implemented, S00.3.R02; the CLI does not provide the switch.)
5. At instantiation, a second check is still performed against the concrete type; errors include the instantiation chain.
6. Definition-site checking is the guarantee that "it holds for all T satisfying the constraint"; this is a mandatory requirement of 0.1 (not an optional optimization).
7. Constraints on method-level type parameters are likewise checked at the method definition site; at call instantiation, they are checked again against the concrete arguments.

### S10.6.R07 Built-in type conformance

1. Conformance of built-in scalars, static arrays, dynamic arrays, etc. with standard interfaces is a **compiler intrinsic**, provided by the compiler/preloaded declarations; it cannot be expressed in user source with generic `extend<T>` (12 S12.3.R01).
2. The compiler checks the built-in members and semantics corresponding to these intrinsics: arithmetic, comparison, subscript, `length`. A static array's `IConstIndex`/`IIndex` conformance is a static intrinsic: `length()` is a compile-time dimension, zero runtime/zero header; it produces no `dynamic I`/boxing and does not change C layout/ABI.
3. Built-in integers/`bool`/enum and `String`'s `IEqual`/`IHash` (`std.interfaces` / `std.hash`) as well as `IFormattable` (`std.core.fmt`) are compiler intrinsics (`String` provides the corresponding member methods; scalars materialize to built-in comparison/hash writes in generic bodies); other library types declare conformance in their own unit; generic library types write `: I<...>` at the type declaration rather than using generic `extend`.
4. Built-in conformance is intrinsic/global evidence with zero cost; it produces no boxing or runtime lookup.
5. Users MAY declare a retroactive conformance from a **concrete** built-in type to a local interface when evidence visibility permits (`12-extension.md`); they cannot write a generic blanket extension.
### S10.6.R08 Constraint failure diagnostics

1. An unsatisfied constraint is reported as a compile error at the definition site (witness check) or instantiation site (argument check); MUST NOT fall back at runtime.
2. Diagnostics MUST point out: the constraint expression, the concrete type/type parameter, the missing interface/member/evidence, and the visibility reason.
3. When predicates such as `copyable`/`movable`/`sendable`/`shareable`/`const_shareable`/`is_pod` are false, an error is likewise reported at instantiation; no implicit boxing/conversion.
4. If the same constraint can be satisfied by multiple visible evidences but is ambiguous, that is a compile error; "pick the nearest" is not allowed.
5. Constraint failure does not produce a runtime `Exception`/`Result` fallback; it is a compile-time contract.

### S10.7.R01 Substitution

1. `Self` is valid only inside an interface and denotes the final implementer type.
2. When checking `T: I`, `Self` in I is substituted with T.
3. When declaring an implementer `struct S : I` / `class C : I`, `Self` is substituted with S/C; the implementer writes its own type.
4. The type of `this` in a default method body is `Self`.
5. `Self` MUST NOT appear in type declarations, generic constraints, or expression type names outside interfaces.

### S10.7.R02 Per-member object safety

1. Method signatures containing `Self`, and methods whose default method body needs the concrete implementer, are **static-only members**; they do not enter the itable.
2. Members with method-level type parameters are also **static-only members**; they can only be called statically through a concrete type.
3. Other members are dynamically dispatchable members; the method set of `dynamic I` is a subset of them.
4. Calling a static-only member through `dynamic I` is a compile error; other members of the same interface can still be dispatched.
5. Any interface can serve as `dynamic I`; when all members are static-only it can still be used as a value (identity/null), with no callable methods.
6. See 09 S09.4.R08 for detailed rules.

### S10.7.R03 Nesting of `Self`
1. `Self` can appear in type arguments, arrays, pointers, `Option`/`Result`, `ref`, and function/delegate types (`Option<Self>`, `Self[]`, `Self*`, `I<Self>`, `Result<Self, E>`).
2. Members containing nested `Self` are static-only members; other members are unaffected.
3. `Self` MUST NOT appear in interface inheritance lists, an interface's own type parameter constraints, or type-level declarations; `dynamic Self` is not allowed.
4. During monomorphization, `Self` is recursively substituted with the implementer type; the instantiated product is an ordinary method.
5. When a default method body uses a nested `Self` (local, return, argument passing), that member is static-only.
6. Constraints on method-level type parameters MAY use `Self`; that member is static-only.

---

## 8. Generic interfaces and values

### S10.8.R01 Instantiation

1. Each instantiation of a generic interface is an independent type: `I<int>`, `I<String>`, `Fixed<int, 4>`.
2. Conformance is checked per instantiation; type arguments and const value arguments are both part of the instantiation (`C : I<int>`, `C : Fixed<int, 4>`); different instances are different conformances.
3. A generic type may declare `struct Box<T> : I<T>`, checked for each T.
4. Default methods are materialized per instantiation.

### S10.8.R02 Dynamic values

1. After a class implements `I<int>` / `Fixed<int, 4>`, a unit where the evidence is visible can convert it to the corresponding `dynamic I<int>` / `dynamic Fixed<int, 4>`; structs do not box.
2. The itable of `dynamic I<int>` is generated per instantiation (including value arguments); slots are numbered by concrete signature.
3. The itables of `I<int>` and `I<String>` coexist and do not overwrite each other.
4. The RC, null, and identity rules for interface values are the same as in 05.

### S10.8.R03 `is` / `as`
1. The `is`/`as` target of a generic interface/class MUST write out all type arguments and const value arguments (0.1 does not do target inference).
2. Each monomorphized instance (class/interface) has a unique instance identity (descriptor/itable); `is`/`as` compare instance identity, O(1).
3. At runtime, type arguments need not be reified per instance; the instance identity is already encoded in the descriptor.
4. Interface inheritance: `dynamic IList<int>` can be checked/converted to `dynamic ISeq<int>` along the inheritance relation.
5. Unbound type parameters cannot be `is`/`as` targets.
6. The same instance across units has the same identity (shared descriptor/itable).
7. `as` failure throws `TypeCastException` (`Exception`); null passes through, and the left-operand capability rules are the same as in 05.

### S10.8.R04 Variance
1. Generic instances are **invariant** by default: `I<int>` and `I<long>` have no subtype relation; value arguments 4 and 5 are also different instances.
2. Relations produced by interface inheritance are preserved: `IList<int> : ISeq<int>`, `dynamic IList<int>` → `dynamic ISeq<int>`.
3. Monomorphization introduces no covariance/contravariance; when a different instance is needed, convert/reimplement explicitly.


### S10.11.R01 Generic ABI and export

1. A generic declaration itself cannot be `export`ed; there is no concrete C ABI symbol.
2. Generic methods likewise cannot be `export`ed; type aliases produce no ABI entity.
3. Generic `extern` declarations are not allowed; C ABI accepts only concrete types.
4. Instantiated types/methods are ordinary entities; const generic value arguments do not enter the runtime ABI; whether they can cross C ABI is determined by 13 according to their concrete shape (POD/layout/alignment).
5. 0.1 does not promise generic ABI across compiler versions or across precompiled libraries.
6. In the 0.1 source model, generic definitions MUST be visible at the instantiation point; precompilation is deferred, see `design_spec/generics-implementation.md`.

---

## 10. Errors and UB

Compile errors MUST be reported:
- Inability to infer type arguments, conflict with partially explicit arguments, shape mismatch;
- Constraint failure: missing conformance, false predicate, missing member/signature mismatch;
- Definition-site witness check failure;
- By-value recursive instantiation / depth limit exceeded; recursive instantiation across a layout-independent indirection layer is allowed (S10.5.R03);
- Specialization, generic `extern`;
- `class D<T> : Base<T>`;
- Generic declaration `export`;
- Calling non-dispatchable members through `dynamic I`;
- Bare type annotation omitting arguments (not supported in 0.1).

Run time:

- Generic instantiation introduces no additional run-time failure modes;
- No conversion/boxing failure caused by type erasure;
- An instantiated type follows the UB rules of its members.

---

## 11. Examples

### 13.1 Generic types and functions

```mu
struct Vec<T> {
    T[] data;
    isize length() const { return data.length(); }
}

T max2<T>(T a, T b) where T: IOrder {
    return if a > b { a } else { b };
}

Vec<int> v = {};
int m = max2(1, 2);
```

### 13.2 Inference

```mu
struct Pair<K, V> { K key; V val; }

auto p = Pair(3, "x");              // K=int, V=String
Pair<int, String> q = Pair(3, "x"); // target type participates
Box<int> b = new Box(7);            // T inferred from argument/target
auto b2 = new Box(7);               // T inferred from argument
```

`Box b = new Box(7);` is an error in 0.1 (a bare type annotation does not infer); write `auto` or `Box<int>`.

### 13.3 Constraints and predicates

```mu
void sort<T>(T[] a) where T: IOrder & copyable(T) { ... }
T dup<T>(T x) where T: copyable(T) { return x; }
T make<T>() where T: is_value(T) & has_default(T) { return T(); }
void c_pass<T>(T x) where T: is_pod(T) { ... }
T node<T>() where T: is_class(T) & has_default(T) { return new T; }
```

### 13.4 Nominal conformance

```mu
struct Money : IAdd, IOrder {
    long cents;
    Money add(Money other) const { ... }
    bool less(Money other) const { ... }
}

T sum<T>(T[] a) where T: IAdd & has_default(T) {
    T total = T();
    for ref x in a { total = total.add(x); }
    return total;
}
```

`Money` MUST explicitly write `: IAdd, IOrder`; shape matching is not enough.

### 13.5 Generic interface values

```mu
interface ISeq<T> { isize length() const; T at(isize i) const; }

class IntSeq : ISeq<int> {
    isize length() const { ... }
    int at(isize i) const { ... }
}

dynamic ISeq<int> s = new IntSeq();
int n = s.length();
```


```mu
struct Box<T> : IBox<T> { ... }   // conformance is written at the type declaration

interface IAlgo<T> : ISeq<T> { ... } // interface inheritance is written at the declaration
```

### 13.7 Method-level generics

```mu
class Mapper {
    U map<U>(U x) { return x; }
    U map<U, V>(U x, V y) where V: IAdd { ... }
}

auto m = new Mapper(...);
int n = m.map(1);            // U = int
long l = m.map<long>(1);     // explicit
```

### 13.8 Generic type aliases

```mu
type Pair<T> = Box<T>;
type Callback<T> = (T) => void;

Pair<int> p = new Box(1);    // completely identical to Box<int>
```

### 13.9 Nested `Self`

```mu
interface IClone {
    Option<Self> maybe_clone() const;
    Self[] clone_all() const;
}

// dynamic IClone is legal; maybe_clone / clone_all are static-only members
```

### 13.10 Generic constraint example

```mu
// Associated types were removed from 0.1 (2026-11-27); use type parameters to express the same protocol.
interface ICursor<T> {
    Option<T> next();
}

class IntIter : ICursor<int> {
    Option<int> next() { return None; }
}

Option<int> first_int<T>(T it) where T: ICursor<int> {
    return it.next();
}
```

### 13.11 const generics and manifest constants

```mu
const isize Rows = 4;
const isize Cols = Rows * 2;

struct Matrix<T, R: isize, C: isize> {
    T[R][C] data;
}

Matrix<int, Rows, Cols> m = {};

T first<T, N: isize>(T[N] a) {
    return a[0];
}
// first([1, 2, 3]) infers N = 3
```

---

## 12. Open questions (this chapter)

### 14.1 Feature alignment with mainstream languages

| Feature | Mainstream languages | 0.1 status |
|---|---|---|
| Type parameters (types/functions/interfaces/variants) | All | Supported |
| Constraints + logical expressions + predicates | Rust/C#/Swift | Supported |
| Inference (call/construction/`new`/expected type) | Most | Supported (except bare type annotations) |
| Generic interface values / dynamic dispatch | Java/C#/Rust | Supported (`dynamic I<T>`) |
| Retroactive conformance | Rust/C# (impl) | Supported (evidence by use) |
| Method-level generics | Java/C#/Rust/Swift/Kotlin | Supported (static-only in interfaces) |
| Generic type aliases | Rust/C#/Kotlin/TS/Swift | Supported |
| Default type arguments | C++/TypeScript | Not in 0.1 (type positions MUST be complete) |
| const generics / value-level type parameters | C++/Rust/Swift | Supported (`isize` value parameters) |
| Variance annotations | C#/Kotlin | Not in 0.1 (monomorphization + interface) |
| Specialization | C++/Rust nightly | Not in 0.1 |
| Higher-kinded types / variadic generics | Scala/Haskell/C++ | Not in 0.1 |

### 14.2 Specific questions

1. Capability boundaries of `is_reference` for `dynamic I` and `T[]` (weak/new only for `is_class`).
2. Action determination and diagnostic details for `copyable` / `movable` (RC fields / `nocopy` / `nomove` / manual hooks).
3. Capability intersection semantics of predicates in `|` (current definition: `|` takes the intersection).
4. Whether bare type annotation inference (`Box b = ...`) will be added in a later version.
5. Other value types for const generics (`usize`/`bool`/`char`), const functions/conditions, value parameter defaults, zero length.
6. Warning level of `--strict` for uninstantiated generics (proposal: `--strict` is not yet implemented, S00.3.R02).
7. Module rules for signature closure/type visibility and evidence visibility (19).

---

## 13. Rationale (informative)

- **Monomorphization**: instances are ordinary declarations; layout/drop/ABI reuse the ordinary type path; trading space for time fits the goals of no GC + C ABI (implementation details in `design_spec/generics-implementation.md`).
- **Explicit conformance**: `T: I` MUST be able to see the declaration source, making signatures self-explanatory; built-in types are declared explicitly through the prelude, avoiding hidden tables.
- **Predicates rather than marker interfaces**: capabilities such as `copyable`/`is_pod` are not member contracts; expressing them as compile-time boolean predicates is more direct and avoids creating an empty interface for each capability.
- **Constraints are logical expressions**: `&` / `|` / parentheses combine according to set algebra; `&` narrows the type set and adds capabilities, while `|` widens the type set but exposes only common members; consistent with the old design and `int | long` usage.
- **Inference scope is bounded**: constructor/`new`/expected-type positions can infer; bare type annotations and `is`/`as` targets are explicit, avoiding bidirectional checking and ambiguity.
- **Whole-program generic visibility**: 0.1 keeps the source model; generic definitions MUST be visible at the instantiation point (S10.5.R01.4); cross-library precompiled generics are not a 0.1 commitment; the 2026-12-10 direction of generic HIR templates + `.mulib` is deferred (see `design_spec/generics-implementation.md`).
- **No class inheritance**: 0.1 does not do generic class inheritance; generic polymorphism/capabilities are expressed through interface constraints, concrete type sets, and compile-time predicates.
- **Interface division of labor**: all polymorphism goes through interfaces; class inheritance is not provided, avoiding generic base class instantiation/layout/member lookup complexity.
- **Method-level generics**: monomorphized per method + arguments; generic methods of an interface do not enter the itable, preserving per-member object safety; constructors introduce no independent type parameters.
- **Generic type aliases**: transparently expanded, producing no new type/ABI; inference and matching operate on the expanded type.
- **No default type arguments**: type positions MUST spell out all type arguments, avoiding different bindings for the same argument between type positions and call-site inference; when omitting arguments, use a static factory/explicit `auto`.
- **Type visibility ≠ evidence visibility**: a public signature can bring a type name to indirect users, but evidence for retroactive conformance still requires explicitly `use`-ing the unit that declares it; built-in `:` conformance becomes visible with the type.
- **manifest constants**: unit-level `const` + simple built-in scalars + constant expressions → one kind of compile-time constant; there are also builtin/enum variant/string literal constants (02/18). No general `constexpr`; shares the evaluator with array lengths/`#if`/const generics.
- **const generics**: only `isize` value parameters are supported; array length `> 0`; monomorphized by value; other value types/const functions are left for later.
- **Constructors introduce no independent type parameters**: resolution of `new` and the class type arguments stays unique; when extra type parameters are needed, use a static factory function.
- **Operators introduce no method-level generics**: operand types are determined by the concrete type/type-level generics/interfaces; avoids inference dead ends without explicit type arguments and interface signature mismatches.
