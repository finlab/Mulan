# 06 Functions

Status: draft (functions/methods/operator overloading/function values/delegate/lambda/capture)
Depends: 01 Lexical, 02 Types, 03 Aggregate, 04 Expressions, 05 Control flow, 07 Struct & value, 08 Class, 09 Interfaces, 10 Generics, 11 Const, 13 Memory, 14 Errors, 16 Concurrency, 17 FFI/ABI
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S06.1.R01 ...

> This chapter defines function/method declarations, parameters/returns, constructor overloading, operator overloading, function values, lambda/delegate, capture, `noexcept`, `main`, and interaction with extern/export.

---

## 1. Scope

This chapter specifies:

- Function/method declarations and calls;
- Parameter modes (by value/`ref`/`const ref`/`move`) and returns;
- Function/method/constructor overloading, operator overloading (member form, including `operator[]`);
- Function types, function values, lambda, delegate, capture lists;
- `noexcept`, exception specifications;
- Boundaries of `main`, extern/export, and variadic;
- The call surface of generic functions/methods/inference.

This chapter does not specify:

- Expression precedence/evaluation order (04);
- Statements/control flow (05);
- Generic declaration/constraints/monomorphization details (10);
- Complete C ABI layout/import/export rules (17).

---

## 2. Declarations

### S06.1.R01 Function declarations/definitions

1. Form: `ret name(params) { body }`; the return type MUST be written; write `void` when there is no return value.
2. A function body is a block (05); a function definition cannot be nested inside another function body.
3. Forward calls within the same unit are allowed (call before definition); recursion is allowed.
4. A non-overloaded function name in value position denotes a function value (S06.4.R02); an overloaded name cannot be used directly as a value; `&f` is an error.
5. `extern`/`export` C ABI rules are in 17; `extern` does not participate in overloading.
6. A function definition MAY have `noexcept`; `noexcept` is part of the function type (S06.5.R01).
7. Functions MAY be generic/method-level generic (10); constraints are checked at instantiation; a generic function name cannot be used directly as a function value (S06.4.R02).
8. A function MAY declare the `unsafe` modifier: `unsafe ret name(params)` (likewise for methods, positioned before the return type). `unsafe` is part of the function type, and calls MUST occur in `unsafe`; the declaration MUST have a `/// # Safety` doc comment stating the caller's preconditions. An `unsafe fn` body MUST still use an explicit `unsafe` block and `// SAFETY:` comment for each hazard point; `unsafe fn` is not a blanket exemption.

### S06.1.R02 Parameters

1. Each parameter writes the complete `T name`; C-style shared type declarations are not accepted (`int a, b` is an error).
2. Parameter modes: **by value (one value) is the default; when a reference is needed it MUST be written explicitly**:
   - `T name`: the parameter is **one value**. An lvalue argument → copy; a prvalue argument → constructed directly in the parameter position (that value never existed as a separate object); a `move x` argument → moved in. The function drops this parameter value on all exit paths (including exceptions); copying an lvalue argument MUST NOT be implemented as a move (S07.4.R02.9).
   - `ref T name`: a **mutable reference** to the caller's object. The caller MUST be an addressable variable. The function may read/write/replace the referenced object; it does not copy or drop it. Inside the function the object may be moved out of, but it MUST be re-initialized before all return paths; on return the referenced object MUST be initialized and MUST NOT be left in the moved-from state.
   - `const ref T name`: a **read-only reference** to the caller's object; MUST NOT move out of or write to it. Accepts addressable lvalues (mutable or const), arbitrary prvalues (literals, construction/call results, block values, etc.), and `move x` move-out requests; a prvalue or an argument requiring an `implicit` constructor conversion is materialized into a hidden temporary place and bound, with lifetime to the end of the full expression (rebuilt on each evaluation in a loop condition; condition temporaries are dropped before entering the branch/loop body; exceptions drop according to normal unwinding). Binding `move x` to a `const ref` is an unconsumed move-out request: no move occurs, the source remains valid and still readable; the `move x` expression itself MUST still be a legal move-out request (non-const, movable, 07 S07.4.R02).
   - `move T name`: a **reference (rvalue reference) to the caller's object; the function may move out of it**. No copy, no drop; the call site MUST pass a temporary value or `move x`; after the call the argument is in the moved-from state (handle set to `null`), and the caller drops it once as usual.
3. Parameters are mutable local bindings by default (reassignable); `const T name` MAY declare a read-only parameter (11-const.md); `const ref` is itself read-only. A by-value parameter is one value, dropped by the function on exit; it is two separate values from the caller's lvalue object (copied at the call).
4. A parameter cannot be declared as a storable `ref` inside a function body; `ref` is only a binding mode (02/05).
5. Mulan varargs are not provided; C varargs are `extern` only (17). Default parameters follow the restricted rules of S06.1.R04. Ordinary function/method/function value/builtin calls **MUST NOT use named arguments** (compile error); named arguments are only used in constructor expressions (04 S04.1.R02).
6. Parameter evaluation is left to right (04/07/08/13); `ref`/`const ref`/`move` parameters do not copy or retain; by-value parameters follow the copy/move rules of clause 2.
7. For a `move` parameter's argument: a handle-type source is set to `null`, a value-type source enters the moved-from state; the source is dropped once as usual by the caller (clause 2). Passing `move x` to a non-consuming `const ref` parameter does not move; the source remains valid; only the selected consuming path (`move T` parameter, by-value move, etc.) actually moves out.
8. `move T name` is for ordinary functions/methods; 0.1 does not allow interface members, lambda, or function values to use `move` parameters (indirect call sites cannot express move-out); `extern`/`export` C ABI also does not accept `move` parameters. `ref` / `const ref` MAY be used for ordinary functions, methods, lambda, and function-type parameters (see S06.4.R01; `extern`/`export` still prohibited). For complete rules see clause 2 and 07 S07.4.R02.

### S06.1.R03 Returns
1. All paths of a non-`void` function MUST `return`/`throw`; falling off the end is a compile error; `main` is the exception (S06.6.R01).
2. The expr in `return expr;` can convert to the return type; `void` uses `return;`.
3. Returning `ref T` / `const ref T` is a borrow return; MUST NOT return local/temporary/destroyed storage; roots/lifetimes follow 02 and S06.7.
4. Returning class/interface/dynamic array follows the retain/transfer rules of 07/08/13; constructor return values follow 03.
5. An exception escaping a `noexcept` function before it returns → terminate (14).
6. **Returning**: in `return e;`, if `e` is a value → that value becomes the return value; if `e` is a reference to a local value (a bare local variable or a by-value parameter) → copy-return, source remains valid; when the type is **not copyable but movable** and the source is not `const`, the language specifies move-return and marks the source as moved from (07 S07.4.R02). `return (x);` is treated as a copy; `return move x;` is an explicit move. Copyable types remain copied; `nocopy nomove` reports an error. "Copy" here is semantic copying: copy MUST NOT be replaced by move (07 S07.4.R02.9).

### S06.1.R04 Default parameters

1. Default parameters are only allowed on **trailing by-value parameters**:

   ```mu
   void f(int a, String b = "x", bool c = false);
   ```

   `T a = ... , T b` is not allowed; no parameter without a default may follow a parameter with a default.
2. The default value MUST be a **compile-time constant expression** (02/18): literals, manifest/builtin constant, enum variant, `null`, `sizeof`/`alignof`/`offsetof`, etc.; MUST NOT reference `this`, other parameters, runtime variables, `new`, or calls (except builtin comptime).
3. Only `T name` / `const T name` by-value parameters MAY carry default values; `ref`/`const ref`/`move` parameters MUST NOT have default values. Default parameters also apply to generic functions and generic methods (including interface extension methods); the default expression is a compile-time constant and is filled in at the call site.
4. Default parameters are not allowed in the following positions:
   - constructor;
   - interface member, `override`, `final override`;
   - lambda/delegate;
   - `extern`/`export`;
   - user-declared builtin.
5. Default parameters **are not part of the function type/signature/ABI**; function values, delegate, and function pointer calls MUST provide all arguments.
6. Trailing arguments can only be omitted through a **direct named call**; default values are filled in statically at the call site, creating no overloads, not changing function selection, and producing no runtime branch.
7. A builtin declaration MAY use default parameters; its behavior is defined by the compiler builtin contract (e.g. `std.debug.assert`/`debug_assert`); the default value MUST still be a constant.
8. Default parameters do not change `noexcept`/`const`/receiver/return type.

---

## 3. Methods / operators

### S06.2.R01 Methods

1. Method declaration: `ret name(params) const? noexcept? move? { ... }`; modifier order `[public|private] ret name(...)`; 0.1 has no class inheritance, and class methods have no `virtual`/`override`/`final` (for interface methods' `virtual`/`override`/`final override` see 09); `this` is the implicit receiver; `this` cannot be rebound/address-taken.
2. `this`: in ordinary methods and `const` methods, for struct it is `ref` (borrow reference), for class it is a handle; in a `const` method `this` is read-only. In a `move` method `this` is a reference to the call-site value (temporary or `move` argument); the method body may move out of its fields or the whole value, and after the call the source is in the moved-from state and is still dropped as usual. In all positions (including extension methods and promote desugaring paths), `this` is a reference, not a raw pointer; member access/calls are written `this.f` / `this.f()`, not `this->` (04 S04.2.R01.2).
3. All class/struct methods are statically dispatched; dynamic dispatch is only through interface / `dynamic I` (09).
4. Methods may overload by parameter type/mode (S06.3.R01); `const`/`noexcept` are part of the signature, but 0.1 does not provide overloading distinguished only by `const` or only by `noexcept`; constructors/destructors cannot be `const`; for complete const field/method/interface rules see `11-const.md`.
5. Class methods do not participate in overriding; interface implementation methods MUST match the signature; default methods follow 09/10.
6. All class methods MUST have a body; a bodyless method is a compile error; 0.1 has no abstract class.
7. There is no class inheritance, base-class construction, or `super`.
8. Instance methods are not function values; `obj.m` cannot be used as a delegate/function value (S06.4.R02; for static methods as values see S06.2.R04.4).
9. Field member promotion (`promote`) see 03 S03.2.R03; the promoted surface only adds call/access entry points, and is not a method declaration or function value (it does not change clause 8). The promoted set is not transitive: `move` methods are not promoted (03 S03.2.R03.4); extension methods are not promoted, nor do they enter the promoted set via promote (12 S12.4.R04/R05).
10. Member-level `internal`/`protected` does not exist (top-level internal is library visibility); method visibility is only public/private.
11. Call rules for a `move` receiver:
   - copyable receiver lvalue: copies by default, source retained; writing `(move value).method(...)` moves out, source enters the moved-from state;
   - move-only receiver lvalue: MUST write `(move value).method(...)`, otherwise compile error;
   - temporary receiver: constructed directly in the receiver position (does not call the move hook);
   - a `move` method requires the receiver type to be `movable`; a `nomove` type cannot declare a `move` method;
   - a copyable receiver may be called through a `const` view (copies the source, does not modify the source); a move-only `const` receiver is rejected;
   - `move` and `const` are mutually exclusive; only struct/variant value methods (including interface extension methods instantiated with value type `Self`, 12 S12.4.R08); MUST NOT be used for static/constructor/destructor/lifecycle hook/operators, MUST NOT return `ref`/`const ref`, and MUST NOT be dispatched through `dynamic I`.
12. `move` is part of the method signature (together with the receiver mode); 0.1 does not allow overloading methods of the same name by receiver mode alone.
13. Resolution of promoted methods follows 03 S03.2.R03: `w.m(args)` is equivalent to `w.f.m(args)`, and the receiver is the field object, not the wrapper; the order of unqualified calls is own methods → interface methods (09 S09.4.R13.3) → promoted methods → extension methods (type extensions and interface extensions, 12 S12.4.R05.2/R08). Promoted methods do not participate in `override`/`virtual`/conformance, are not used as interface method implementations, and do not enter the itable (03 S03.2.R03.11, 09).

### S06.2.R02 Construction/destruction/lifecycle

1. Constructors/destructors follow 03/07/08/13; the complete rule set for manual hooks follows 07 S07.2.R05.
2. Constructors may throw exceptions; already-constructed fields unwind and drop (14).
3. Destructors are implicitly `noexcept`; an escaping exception → terminate.
4. Copy/move hooks may throw; containers are at least basic exception safe (14).
5. Class construction/destruction is driven by new/RC; struct is by value/scope.

### S06.2.R03 Operator overloading

1. **Binary arithmetic/bit/shift/comparison operators can only be declared as static operators** (S06.2.R05); unary, compound assignment, `[]`, and `=` lifecycle hooks are declared as member operators. Free-function operators do not exist. `operator` is a contextual keyword.
2. Fixed shapes:
   - Binary `+ - * / % & | ^ << >> == != < <= > >=`: `static R operator+(T left, U right)`, exactly two parameters, at least one parameter is the declaring type;
   - Unary `+ - ~`: `R operator+() const`, etc.; no parameters;
   - Compound assignment `+= -= *= /= %= &= |= ^= <<= >>=`: `void operator+=(const ref T other)` or by value `void operator+=(T other)` (clause 9), etc.; non-`const` receiver; returns `void`;
   - Subscript `[]`: per S02.2.R05's 1–3 operands and the `const`/`ref` dual-view protocol (built-in array/string indexing
     is `isize`; user types may declare arbitrary key/operand types).
3. `=` is not a general operator: `operator=` is only used for the struct copy/move lifecycle hooks of 07 S07.2.R05; class handle assignment is built-in rebinding. `++`/`--`, `()`, conversion operators, `new`/`delete`, comma, `and`/`or`/`not`, unary `&`/`*` MUST NOT be overloaded.
4. The same symbol may have multiple **static binary** declarations (overloaded by `(left,right)` parameter types); member unary/compound assignment/`[]` follow their own signature rules; ordinary methods overload per S06.3.R01.
5. Binary resolution: collect the static operators of both operand types, match by `(left,right)` (exact/built-in implicit conversion, no user-defined conversion); a unique match is used, multiple are ambiguous, no match falls back to built-in semantics/error. For member compound assignment, member operators are checked first.
6. In `a op b`, at least one operand is a struct/class or a generic parameter with an operator constraint; when both operands are built-in types, built-in semantics are used. A user static operator has at least one parameter of the declaring type, so it will not hijack unrelated built-in operations.
7. `const` requirements: unary operators MUST be `const` methods; compound assignment MUST be a non-`const` method; static binary operators have no `const`; `[]` uses the dual-view protocol.
8. Comparison operators MUST return `bool`; other binary operators return any non-`void` type; compound assignment returns `void`. The return type does not participate in candidate selection.
9. Static binary operator parameters are by value or `const ref`; unary has no parameters; compound assignment has one parameter, by value or `const ref`. `ref`/`move` parameters MUST NOT be used.
10. Evaluation order: binary is left then right (04 S04.4.R01); member compound assignment is receiver then argument; an operator body is an ordinary method/static method body, and `this`, exceptions, borrows, and visibility rules are the same as ordinary methods/static methods.
11. For struct, `==` compares contents, but is not auto-generated: declare a static operator explicitly when needed (04 S04.5.R02.4). A class handle without declared static `operator==`/`!=` compares the object pointer (identity); value-equality overloading is prohibited when both operands of class are the same class.
12. An interface may declare operator members for generic constraints: binary operators MUST be static (09 S09.3.R02.10); unary/compound assignment/`[]` may be instance members. Operators are not dynamically dispatched: `dynamic I` values do not use operator syntax.
13. Operators MUST NOT declare method-level type parameters (10 S10.3.R05.7); they may be members of type-level generics.
14. Operator semantics of built-in types/pointers/enums/arrays cannot be redefined by users; a user static operator MUST have at least one parameter of the declaring type.
15. **Comparison derivation**: `==` **MUST be declared explicitly** (not derived from `<`; for default comparison of built-in types/class handles see 04/07/08/09). The remaining comparison operators, when not declared explicitly, are derived from the primary operator (the required primary operator MUST have a matching declaration):
    - `a != b` ⇒ `not (a == b)`;
    - `a > b` ⇒ `b < a`;
    - `a <= b` ⇒ `a < b or a == b`;
    - `a >= b` ⇒ `b < a or a == b`.
    `<=`/`>=` are defined using `<` and `==` rather than the inverse `not (b < a)`/`not (a < b)`, so they still give correct results on partial orders (incomparable≠equal) and unordered/IEEE NaN types. Derivation uses the same static lookup as ordinary binary expressions (either the left or right operand type may provide the primary operator); a derived comparison evaluates each operand only once and preserves left-to-right evaluation order (04 S04.4.R01).
16. **Compound assignment derivation**: check member `op=` first; when not declared explicitly, `a op= b` ⇒ `a = a op b`, where `op` is looked up as a static binary operator and the return type must be assignable back to the left operand type. An explicit member `op=` takes priority, for in-place modification/avoiding copies/special semantics.
17. **Explicit override and semantic responsibility**: explicit declarations take priority — `!=`/`>`/`<=`/`>=`/`op=` may be declared explicitly to express domain semantics (such as IEEE NaN, partial orders, identity comparison, in-place optimization) or performance needs. Derivation only defines structural equivalence: when not declared explicitly, the derived operator's result is obtained by evaluating the primary operator expression and agrees with the primary operator by default; the semantics of an explicit declaration are the author's responsibility — as with any hand-written operator, the compiler does not judge the semantic consistency of an operator body (undecidable). Derivation uses the same static lookup; cross-type static operators may participate in derivation.
18. **Operands are not automatically swapped**: `a op b` does not automatically become `b op a` due to the commutativity of `+`/`*` or the type of either operand. The derivation of `>` to `b < a` is a normatively defined comparison derivation, not a general swap.

### S06.2.R04 Static methods
1. Declaration form: `[public|private] static ret name(params) [noexcept] { body }`, inside a `struct` / `class` body; `static` is a hard keyword.
2. A static method has no implicit `this`; using `this` in the method body is a compile error. A static method MUST NOT be declared `const`; `noexcept` is allowed. Member `unsafe` (instance/static) supports `unsafe ret name(...)` / `static unsafe ret name(...)`, and calls MUST be inside an `unsafe` block; the method declaration only establishes a call contract, while the method body is still safe code, and unsafe operations still require explicit `unsafe {}` + `// SAFETY:` (decision 82).
3. MUST NOT declare static data members, static constructors/destructors, or static copy/move hooks; for static binary operators see S06.2.R05; no companion object is provided.
4. Call form: `Type.method(args)`; for generic types write `Type<Args>.method(args)`. Prefix determination and lookup order follow 15 S15.5.R04 (when `Type` resolves to a struct/class type it is treated as a static method); resolution of interface static members follows 09 S09.4.R13.11. A static method cannot be called through an instance. `Type.method` / `Type<Args>.method` in **value position** is a function value when all of the following conditions hold (S06.4.R02): the type is a struct/class, the name has only one static method declaration (not overloaded), there are no method-level type parameters (the enclosing type's type parameters are already fixed by the concrete type), and there are no `move` parameters; its function type / fn→delegate implicit conversion / assignment / argument passing / comparison and other rules are exactly the same as for free functions (a private method used as a value can still only be accessed inside the declaring type). Overloaded static methods, method-level generic static methods, and static methods with `move` parameters cannot be function values. Interface static members (including `I.f`) are not function values and can only be invoked statically per 09. `Type<Args>.method` uses the concrete static method after instantiation.
5. Static methods use static dispatch, do not enter the itable, and do not participate in `dynamic I` dynamic dispatch; they can satisfy an interface's static member requirements (matched at compile time per 09 static conformance) but do not thereby gain dynamic dispatch; they MUST NOT be called through `dynamic I`.
6. An `extend` block MUST NOT declare static methods.
7. Within the same type, a static method and an instance method MUST NOT share a name; static methods MAY be overloaded by parameter type/pattern (S06.3.R01).
8. Static methods MAY access the private members of their own type and MAY construct instances via `new C(...)` / `S(...)`.
9. Generics: static methods MAY use the type parameters declared by the enclosing type (such as `T` in `Vector<T>`); struct/class static methods MAY declare method-level type parameters (`static T make<T>(T v)`, 2026-12-07). Interface static methods likewise support method-level type parameters and generic default bodies (09 S09.3.R02.10). Method-level parameters have the same scope/constraints/inference as instance methods.
10. `Self` is valid only inside an interface; a static method's return type writes the concrete type name.
11. C ABI: static methods do not participate in `export`; when a C export is needed, wrap them in a free function.
12. Default parameters: static methods MAY have trailing default parameters; a static call has no receiver parameter, so arguments start from the first parameter.
13. No static data members and no companion object are provided: for type-level read-only values use unit-level `const`, for runtime state use an explicit `App`/`Context`; when a passable factory/strategy object is needed, use a normal `class` + interface instance.

### S06.2.R05 Static binary operators

1. Declaration form: `[public|private] static R operator+(T left, U right) [noexcept] { body }`, inside a `struct`/`class` body; `static` is a hard keyword.
2. Only binary arithmetic/bit/shift/comparison operators are allowed (`+ - * / % & | ^ << >> == != < <= > >=`); exactly two parameters.
3. At least one parameter (its type after removing `const ref`) MUST equal the declaring type; otherwise it is a compile error.
4. There is no `this`; `const` is not allowed; parameters are by value or `const ref`, and MUST NOT be `ref`/`move`; comparisons return `bool`, others return non-`void`.
5. MUST NOT have method-level type parameters; the enclosing generic type's type parameters MAY be used.
6. For a class, `==`/`!=` with both parameters being the same class is forbidden (to preserve identity); other binary operators are not subject to this restriction.
7. MUST NOT declare static unary, compound assignment, `[]`, `=`, `++`/`--`, or conversion operators.
8. **Member binary operators are no longer allowed**; the parser emits a migration diagnostic requiring the two-parameter static form.
9. Lookup: `a op b` collects only static operators of the two operand types `a`/`b` and matches them by the `(a,b)` parameters; a unique match is used, multiple matches are ambiguous, and no match falls back to built-in semantics/error.
10. Static operators participate in comparison/compound assignment derivation (S06.2.R03.15–18); an explicit declaration takes precedence.
11. Static operators MAY appear in an interface (09 S09.3.R02.10) and are used only for conformance/generic constraints and do not enter the itable; `extend` MUST NOT declare static operators; static operators do not participate in `dynamic I` dispatch and do not export to the C ABI.

---

## 4. Calls and constructors

### S06.3.R01 Overloads and call resolution

1. **Ordinary functions, methods, static methods, and constructors can all be overloaded**: declarations with the same name are allowed in the same scope/same type, distinguished by parameter list (type + pattern). Return type, `noexcept`, and `where` do not participate in the signature; declarations differing only in return type are a duplicate-declaration error. `extern`/`export` and `main` do not participate in overloading. Generic declarations with the same name and signature (ignoring `where`) but differing `where` form an ordered group: select the first candidate in source order whose constraints are satisfied, with the declaration lacking `where` acting as the fallback (even if declared earlier); declarations with the same signature and the same `where` are a duplicate-declaration error; candidates with different parameter signatures are still ranked by the conversions in this section, and `where` is used only to eliminate infeasible candidates (see 10 S10.3.R11 in detail).
2. Candidate set: declarations with the same name that are visible at the current position (declarations in the same unit, plus declarations in other units visible via `use`; a same-signature function in this unit shadows an imported same-signature function, while same-name functions with different signatures together form the candidate set, 15 S15.5.R02.3; a unit-qualified name — a full name, a trailing contiguous segment, or a `use ... as` alias, resolved strictly and uniquely per 15 S15.3.R03 — uses only the target unit's declarations), matching argument count (filled in by default parameters). Argument types match by built-in conversions (exact preferred over widening); **no user-defined conversion is performed unless a candidate parameter can be bound through an `implicit` converting constructor** (04 S04.6.R04, 07 S07.2.R08): `implicit` candidates are considered only when there is no exact/built-in feasible candidate, with at most one user conversion; multiple feasible same-rank candidates → ambiguous. Generic candidates are filtered by inference and constraints (S06.6.R03). When the same-name candidates include both non-generic and generic declarations, **non-generic takes precedence**: as long as one non-generic candidate can bind the arguments, generic candidates are not considered; only when no non-generic candidate can bind are generic candidates used; generic candidates are eliminated by constraints, and if still not unique → ambiguous.
3. **Parameter patterns participate in resolution** (per C++ overload resolution rules; feasibility per S06.1.R02: `ref T` binds only mutable lvalues; `const ref T` binds mutable/const lvalues, any prvalue, and `move x`, and accepts arguments convertible by an `implicit` constructor (materialized as a full-expression temporary place); by-value `T` accepts any value category; `move T` accepts only prvalues or `move x`):
   - Mutable lvalue: `ref T` is preferred over `const ref T`; by-value `T` with `ref T`/`const ref T` are both exact matches, with no implicit priority → ambiguous;
   - const lvalue: `const ref T` is feasible; by-value `T` with `const ref T` are both exact matches → ambiguous;
   - prvalue: `move T` is preferred over `const ref T`; by-value `T` with `move T`, and by-value `T` with `const ref T` are both exact matches → ambiguous;
   - `move x` (xvalue): `move T` is preferred over `const ref T`; by-value `T` with `move T`, and by-value `T` with `const ref T` are both exact matches → ambiguous;
   - Candidates infeasible for a different value category are eliminated directly; tie-breaking between reference patterns follows only the C++ reference binding rules (`ref` over `const ref`, `move` over `const ref`), with no ranking between by-value and any reference pattern.
4. Selection: rank by C++ conversion sequences (exact match > built-in conversion; within the same conversion rank use the reference binding tie-break from item 3; ambiguities arise when by-value and a reference pattern are both exact matches); multiple candidates requiring a built-in conversion and not eliminated by an exact candidate → ambiguous; when there is no exact/built-in feasible candidate, `implicit` converting-constructor candidates are ranked by the same rules (the source type first converts by a built-in conversion to the constructor parameter type), and multiple feasible same-rank candidates → ambiguous; a unique candidate is used.
5. Default parameters and named arguments: default parameters are filled in statically at the call site and do not change the signature/ABI; multiple candidates that become feasible via filling in → ambiguous. Named arguments are used only for construction expressions (04 S04.1.R02).
6. `extern` C functions do not participate in overloading; `main` does not either. **Within the same unit**, the same name MUST NOT be declared as both `extern` and an ordinary function (an `extern` and an ordinary declaration in the same unit are still a duplicate-declaration error). Different units MAY share a name (for example `std.math.sqrt` wrapping `cstd.math.sqrt`): when calling by an unqualified name, **a visible non-`extern` declaration (ordinary function or generic function) takes precedence and shadows the same-name `extern` declaration**; `extern` can still be called through its unit-qualified name (such as `cstd.math.sqrt`), or by its original name when only that `extern` is visible. Type inference/overload parameter guessing likewise prefers visible non-`extern` declarations, and does not fall back to a same-name `extern` when a visible generic exists.
7. Function value/delegate context matches by unique signature; an overloaded name cannot be used directly as a function value (S06.4.R02).
8. Constructor overloads MAY be selected by named arguments: the set of argument names MUST match a candidate's set of parameter names, and mismatching candidates are eliminated; the remaining candidates are narrowed to a unique one by the argument-type selection rules; multiple equally matching candidates are ambiguous (04 S04.1.R02).
9. The 1–3 operand forms of `operator[]` are part of the `[]` protocol (indexing built-in arrays/strings takes `isize`;
   user types MAY declare arbitrary parameter types, per S02.2.R05); overloading of other operators is in S06.2.R03 and does not participate in ordinary
   function overload resolution.

---



## 5. Function types / values / lambdas

### S06.4.R01 Function types

1. A function type is written `(T1, ref T2, const ref T3) => R`; each parameter may carry a pattern `ref` / `const ref` (by value by default), and parameters have no names; `()` has no parameters; the return may be `void`. `move` parameters do not apply to function types (an indirect call site cannot express moving out).
2. Parameter patterns are part of function type identity: `(T) => R`, `(ref T) => R`, and `(const ref T) => R` are mutually distinct (overloading, assignment, generic inference pattern matching, mangling/diagnostics all distinguish them); a named function or lambda in value position produces a function type using its declared parameter patterns, and a `(const ref T) => R` type can be assigned from a function, lambda, or capturing delegate with a `const ref T` parameter.
3. Calling a function-type value/delegate applies the argument rules of S06.1.R02 per the declared parameter patterns: `ref` requires a mutable lvalue; `const ref` accepts an addressable lvalue, any prvalue, and `move x` (read-only binding; a prvalue materializes as a full-expression temporary); by-value parameters follow the by-value rules; borrowing does not copy/retain, and the callee MUST NOT let the borrow escape.
4. A function type is a **single-word pointer value**, with `sizeof`/`alignof` = pointer size; C ABI function pointers (`unsafe (...)`) allow only by-value parameters, and function types with `ref`/`const ref` patterns are Mulan ABI function values that MUST NOT be used in `extern`/`export` or as C ABI parameters/returns (17); Mulan function-type values MAY be assigned/passed/returned/compared for same type.
5. `=>` has low precedence and is right-associative; function types may appear in parameters/fields/generic arguments/`as`/`sizeof`/`type` aliases; block/unit-level declarations require `auto` or a `type` alias.
6. A delegate type is written `delegate (T1, const ref T2) => R`; it is a two-word `{code, env}` value whose environment is an RC object; it MUST NOT be used in `extern`/`export` C ABI.
7. `fn → delegate` is implicit (env=null) and requires parameter types and patterns to match exactly; `delegate → fn` is an error; `null` can be assigned to both.
8. `noexcept` on function types/delegates is part of the type; a mismatch is a compile error (14).
9. `unsafe` is also part of the function type: `unsafe (T1, T2) => R` / `unsafe delegate (T1) => R`; calling such a value MUST be inside `unsafe`; an `unsafe` function value cannot be assigned to a non-`unsafe` type.
10. A null call in Mulan throws `NullReferenceException` (14); calling a null C function pointer is unsafe/UB (17, ub.md UB-15).

### S06.4.R02 Function values

1. A non-overloaded named function name in value position is a function value; a non-overloaded, non-method-level-generic struct/class static method `Type.method` / `Type<Args>.method` without `move` parameters is likewise a function value in value position (S06.2.R04.4). An overloaded name cannot be used directly as a function value (use a lambda or an explicit wrapper when needed); `&f` is an error.
2. Function values support assignment/arguments/returns/fields/arrays/unit variables/`==`/`!=`/`null`/calls.
3. There is no conversion between function types (even if parameters/returns can convert implicitly); function values ↔ `void*` requires explicit/unsafe (17).
4. A generic function cannot be used directly as a value; a method-level generic static method likewise cannot be used directly as a value; use a non-generic wrapper/lambda.
5. An instance method is not a value; for a stateful callback use a class/interface or a capturing delegate.
6. `extern`/`export` functions are function values; but they cannot be used as a value when the C ABI aggregate convention does not match (17).

### S06.4.R03 lambda / delegate / capture
1. **All lambda expressions start with the hard keyword `lambda`** (00 decision 113). Non-capturing lambda: `lambda (T1 a, T2 b) => expr` / `lambda (const ref T1 a) => { ... }`; parameters may carry the same `ref`/`const ref` patterns as function declarations (`move` is still not allowed); the type is inferred from itself as a function type carrying these patterns; no external locals/`this` are captured.
2. Capturing lambda: the capture list precedes the parameters, e.g. `lambda [x, ref y, weak z, this] (int a) => ...`; every outer variable MUST be captured explicitly, and implicit capture is an error.
3. `[x]`: a copyable value is copied by value into the synthesized environment; a non-copyable but movable value is transferred by move (the source enters moved-from and can be captured only once; `const`/ref binding/alias capture cannot perform a move capture, and `nocopy nomove` is rejected); RC handles retain; the captured copy belongs to the synthesized environment and is mutable inside the lambda: assignments/modifications to `x` update only the environment copy and persist across subsequent calls, **without writing back to the outer variable** (the outer variable keeps its original value); copies of the same delegate share that environment; when a nested lambda captures an outer lambda's captured variable by value, it copies the current environment copy value. `std.sync` guard types cannot be captured (`E_SYNC_GUARD_ESCAPE`). `[this]` (struct) is likewise copied into the environment, with field modifications persisted in the environment copy and not changing the original struct; a class `[this]` captures the handle and points to the same object. `[ref x]`: stores an address (escaping borrow; only escapable types are allowed); `[weak x]`: class handles only, captures a weak reference and does not retain; `[this]`: class handle or struct copy; `[ref this]`: struct address (rejected for class). `[ref x]` is a stored borrow: allowed only when the compiler can prove the delegate does not escape the root lifetime of `x`; when it cannot prove this, it MUST be captured explicitly inside `unsafe` with the author guaranteeing correctness (S06.7.R02, ub.md UB-13).
4. A capturing delegate is of type `delegate`; the environment is a synthesized class/RC; copy/move/destruction follow 07/08/13; `[weak]` does not retain. `[weak x]` calls **do not auto-upgrade**: inside the body `x` is a weak reference value, and explicitly calling `x.upgrade() -> Option<C>` yields a temporary strong handle; if the target has been destroyed it returns `None`, without throwing an exception or performing an implicit upgrade; the delegate's signature/return type remain unchanged. Explicit weak reads/`Weak<T>::upgrade()` likewise return `Option` (absence is a normal state; `WeakExpiredError` has been removed).
5. Returning `[ref ...]` that captures frame-owned storage is an error; caller-owned storage (`ref` parameters/`for ref`/struct `this`) is also subject to the root check of S06.7.R02 and is rejected when it cannot be proved; bypassing with `unsafe` is UB-13.
6. Each loop iteration's `[x]` is a new copy; `[ref x]` shares the same variable (the classic loop closure risk, documented).
7. Immediately invoking a lambda `(lambda [x](...)=>...)(args)` can construct the environment on the stack; a non-capturing lambda is a hidden private function with zero allocation.
8. A lambda/delegate body follows 08/14; exceptions follow 14; `noexcept` may be per function type/declaration (S06.5.R01).
9. `para`/FiberGroup: a section/task may capture a delegate by value; `[ref]`/`[this]` capture restrictions inside a section follow 16; cross-task capture/sharing follows 16's thread-safety redesign.
10. The capture list can name only locals of the immediately enclosing function/method; outer variables must be captured first; duplicate captures/non-locals/contradictory modifiers are errors.
11. `delegate` is a function value type name (`delegate (T1,T2) => R`), not a lambda introducer; a lambda expression has no `delegate` prefix.
12. **Bidirectional expectations and generic inference**: when a lambda appears in a context with an expected delegate/function type (including a partially instantiated generic parameter type such as `delegate (int) => Option<?U>`), the expected type determines parameter pattern/type checking and the return expectation: an expression body is built against the expected return type, and each `return` in a block body is checked/unified against the expected return type; without an expected type, bottom-up inference from the body is maintained. Type constraints produced by expressions in the lambda body and nested generic calls can bind the type parameters of the enclosing generic function/method (S10.4.R04).

---

## 6. noexcept / exceptions

### S06.5.R01 noexcept

1. `noexcept` may modify functions/methods/hooks/lambdas; `noexcept(expr)` is not provided.
2. Syntax:
   - Function/method: after the parameter list and before the function body, `ret f(params) noexcept { ... }`;
   - Function type: `(T1, T2) => R noexcept`;
   - Delegate type: `delegate (T1, T2) => R noexcept`;
   - Lambda: `lambda [x](T a) noexcept => ...` (after the parameter list, before `=>`).
3. `noexcept` is part of the function type; function values/delegates/interface method matching MUST be consistent.
4. An exception escaping a `noexcept` function → terminate (14); it may be caught inside the function body.
5. Destructors are implicitly noexcept; copy/move hooks may throw; containers provide basic exception safety (14).
6. `throw` in lambdas/delegates follows 14; rules for terminate/catching across C boundaries/thread boundaries are in 14/17.

---

## 7. main / extern / export / variadic

### S06.6.R01 main

1. `int main()` or `int main(int argc, char** argv)`; the return value is the process exit code; falling off the end is equivalent to `return 0;`.
2. `argc >= 1`; `argv[argc] == null`; `argv` is a C pointer array and does not carry RC.
3. An uncaught exception in `main` → top-level diagnostic + terminate (14); `main` catching `Exception` may return an exit code normally.
4. `main` does not participate in overloading; a unit can contain only one `main` definition, and a duplicate definition is a compile error; the C startup contract is in 17.

### S06.6.R02 extern/export
1. `extern`/`export` per 13; `extern` does not participate in overloading; `export` uses the exact C symbol name and has no overloading.
2. `extern` parameters/returns MUST be C-compatible; `ref`/delegate/class/interface/String/`T[]`/Result/Exception are forbidden.
3. `export` function exceptions MUST NOT escape; the function body MUST translate `catch (Exception)` into a C error return or declare `noexcept`.
4. variadic only for `extern`; C default argument promotions/UB rules per 13; Mulan does not define user varargs.

### S06.6.R03 Generic functions
1. Generic functions/methods per 10; constraints checked at instantiation; monomorphization.
2. Method-level generics per 10; generic function values cannot be used directly (S06.4.R02).
3. Inference for generic functions/constructors is completed at the call site; failure/ambiguity is a compile error.
4. Capture/capability of generic task bodies in `para`/FiberGroup per 16.

---

## 8. ref returns / lifetime

### S06.7.R01 Borrowed return

1. `ref T f()` / `const ref T f()` returns a borrow of storage the caller already holds; it does not own and does not retain.
2. The root of a returned ref follows S06.7.R01.7: a method can only root at `this`; a free function can only root at its unique `ref`/`const ref` parameter; value parameters, locals, temporaries, and global/heap fields cannot serve as the return root.
3. A borrowed return can be read/written or chained directly, and can also initialize a local `ref`/`const ref` binding (S06.7.R03); the binding root MUST resolve to a named place; it MUST NOT outlive the root's lifetime.
4. A `const` method cannot return a mutable `ref`; it can only use `const ref`.
5. Borrows of dynamic/class objects and RC do not extend lifetime; `ref` itself does not retain (00/07/08/13). In safe code, the compiler MUST reject continued use of a borrow after the root is destroyed/moved/reallocated; bypassing via `unsafe`/FFI is UB (S06.7.R02, ub.md UB-13).
6. `ref`/`const ref` returns of interface methods: static conformance/generic calls are safe per this chapter's rules; `dynamic I` dispatched calls MUST occur inside `unsafe` (09 S09.4.R08.11, S09.5.R03.7), and the caller is responsible for the root/owner; dangling/replacement is UB-01/UB-13.
7. **Root rules for static ref returns**:
   - When a **method** returns `ref`/`const ref`, the root is **fixed to `this`**; `ref`/`const ref` parameters are **non-escaping borrows**: they can be read/written and pass large objects without copying, but cannot be the source of a returned ref and cannot be stored/captured/escaped; a method returning a ref to a parameter's field is a compile error.
   - When a **free function** returns `ref`/`const ref`, the root MUST be the **unique `ref`/`const ref` parameter**; multiple or no ref parameters is a compile error; value parameters are not roots.
   - A `move` parameter is not a root; a method/function returning ref MUST NOT have a `move` parameter.
   - The call site acquires a borrow guard on the **root expression** (if the root is a layout-variable container: a type implementing `std.borrow.IBorrowGuarded<G>` via `acquire_read/acquire_write`, or a non-protocol class object's class-header borrow word), covering the full expression/chain of that ref; the guard is acquired after the call, to avoid blocking the ref-producing method itself. When the root is a value place/fixed-storage array (`T[N]`/`T[]`), compile-time borrow checking and handle keep-alive cover it, with no runtime guard.
8. **Storage boundaries for safe ref returns**: a returned ref can only point to **private field storage** owned by the root (including fixed-array elements/immutable String contents); an independently aliasable inner container MUST have its own guard or use `unsafe`; borrowable containers MUST NOT have public mutable struct fields (00 decision 64/65). Element refs of reallocatable containers are protected by the root guard; **structural modification** is checked and throws `BorrowConflictException`; element reads/writes are shallow aliasing and are not checked.
9. **borrow-only method classification**: `const` methods and element access (`operator[]`, `at`, a cursor's `iterator()/next()/current()`) do not check guards; other non-const methods of non-protocol classes and `ref`/`move` free functions are treated as structural modification and check the guard at entry; `const ref` free functions are allowed read-only; structural modification of `IBorrowManaged` types is checked by library entry points, not inserted automatically by the compiler. borrow-only is determined by interface/role/signature; the call site does not infer whether an arbitrary non-const method is structurally modifying.

### S06.7.R02 Borrow lifetime and root checking

1. Every `ref`/`const ref` borrow has a **root**: the owning storage of the borrowed place (local, field/element, `ref` parameter, `this`, unit/heap object, `for`/`match` binding, etc.).
2. A borrow can only appear in parameter binding, `for ref`/`const ref` binding, `match` binding, temporaries during a call, borrowed returns, and local `ref`/`const ref` bindings (S06.7.R03); a local ref is not a storable type (02/06).
3. A borrow MUST NOT escape the root's lifetime; the compiler performs **non-escape checking**: if a borrow may outlive its root, that is a compile error.
4. While a borrow is alive, the root MUST NOT be moved, dropped, reassigned, or undergo storage reallocation/release; the compiler performs **root stability checking** and rejects (compile error) when it cannot prove this.
5. For class/interface/RC/dynamic array/String, **the handle borrow itself does not retain**; a valid borrow requires the root's owning handle to remain alive during the borrow. **Borrowing its internal storage (class member/array element/String content) is the exception**: the borrow holds the owning handle of that storage until the borrow ends (see item 10; implementation strategy in `design_spec/compiler-architecture.md` §14). Fixed-storage arrays (`T[N]`/`T[]`) only need to hold the array handle for keep-alive, with no runtime borrow count; in safe code, "destroy the object, then use the borrow" MUST be rejected by the compiler; bypassing via `unsafe`/FFI is UB (ub.md UB-13).
6. The root of a borrowed return is determined per S06.7.R01.7: methods fix `this`, free functions fix the unique `ref`/`const ref` parameter; the call site treats the returned borrow as a scoped value constrained by that root.
7. 0.1 adopts **simplified borrow checking matched to the restricted borrow surface** (sufficient to guarantee no UB in safe regions; not a Rust-style full borrow checker, 00 decision 59), and does not introduce Rust-style lifetime parameters. `ref` is the only mutable borrow; `const ref` is a shared read-only borrow. The root of a method ref return is fixed to `this`; the root of a free-function ref return is fixed to the unique `ref`/`const ref` parameter; multiple roots/ambiguity/no root is a compile error. Large object parameters can be passed by `ref`/`const ref` without copying, but MUST NOT escape. APIs needing more complex lifetimes/multi-root borrows/self-reference do not use value types; they use class or unsafe (00 decision 57).
8. By default, `ref` MUST NOT leave the argument moved-from at return time; when consumption is needed, use a `move T` parameter and write `move x` at the call site. After a `move` call, the caller's place is moved-from (null for handle types), **including on exceptional exit**; subsequent use is rejected by moved-from checking. When the compiler cannot apply this effect on exceptional paths, the call requires `noexcept`/`unsafe`.
9. **Class handle and member borrows are mutually exclusive**: `ref c.field`/`const ref c.field` is a borrow of the object storage held by `c`. While the borrow is alive, `c` MUST NOT be moved/dropped/reassigned/set to `null`, nor may there be another `ref c` or a conflicting member borrow on the same place tree; the borrow keeps the object alive through `c`'s root. Method calls on the same handle while the borrow is alive are treated as object access: `const` methods (read-only) may safely coexist; standard borrow-only methods (`operator[]`/cursor) may coexist; non-const/writing/structurally-modifying methods conflict with the borrow; modifications across aliases are intercepted by runtime active borrow count/tag checking.
10. **Root retention for nested storage**: when borrowing class fields/array elements/String contents, the borrow holds the owning handle/value of that storage until the borrow ends. For fixed-length `T[]`/static arrays, holding the array handle suffices (no guard); element refs of reallocatable containers (`Vector` etc.) MUST hold a container guard (obtaining a read/write guard via the `std.borrow.IBorrowGuarded<G>` protocol); the structural modification entry checks `borrow_count` and throws `BorrowConflictException`; version is debug/diagnostic only. Custom containers that do not provide a guard need `unsafe`.
11. **0.1 borrow form restrictions**: no reference fields, Rust-style lifetimes, or multi-root borrowed returns; local `ref`/`const ref` bindings are limited to the restricted forms of S06.7.R03. If it cannot be proved, it is rejected.

### S06.7.R03 Local `ref`/`const ref` bindings

1. Declaration form: `ref T r = init;` / `const ref T r = init;` (multiple declarations of the same type may be comma-separated in the same declaration; `auto` MUST NOT be used); initialization is mandatory at declaration; `r` cannot be retargeted, and `r = x` writes the referent; `const ref` is a read-only view (writes are forbidden by const rules).
2. The initializer `init` MUST be: an addressable named place (local variable, field, static/dynamic array element, `ref` parameter, `this`, etc.), or a direct ref-returning call/ref-returning `operator[]` whose root resolves to a named place (the method root is the receiver, the free-function root is the unique `ref`/`const ref` parameter); no temporary lifetime extension is performed; literals/temporaries/ordinary expressions/calls whose root is a temporary are compile errors. The type MUST match the referent; a mutable `ref` cannot bind a const/read-only place or a `const ref` return.
3. **Lexical scope**: the binding is valid from the declaration point to the end of its enclosing lexical block (0.1 does not do NLL); on block exit (including `return`/`break`/`continue`/`throw`/exception unwinding), the binding becomes invalid and the hidden root retention token is released; the root MUST be declared before the binding and its lifetime MUST cover the binding.
4. **Root freezing/mutual exclusion of aliasing**: while the binding is alive, the root MUST NOT be moved/dropped/reassigned/mutably written/mutably borrowed again; when a mutable `ref` binding exists, the root also MUST NOT be read directly; direct method calls on the root are treated as potentially modifying and conflict with any active binding. Multiple `const ref` bindings may coexist and share read-only access; `const ref` is a shallow read-only view, other aliases writing elements are permitted and visible; passing `ref`/`const ref` parameters is only allowed as a call-duration reborrow through an existing ref binding, and no new aliasing binding may be established from the root.
5. **Root retention**: when the root is a class handle/dynamic array element/field borrow, the root is kept alive within the binding scope: dynamic arrays/fixed arrays only hold a handle copy for keep-alive (no borrow count); when the root is a `std.borrow.IBorrowGuarded<G>` container, `acquire_read()`/`acquire_write()` is called according to the binding's read-only/mutable status to obtain a guard value, which is released by destruction on scope exit/exception unwinding; non-protocol classes use a hidden class-header borrow guard (guard mechanism in `design_spec/runtime-abi.md` §5); value places/static arrays are covered by compile-time root freezing; safe borrowing of independently aliasable containers still requires a container guard, otherwise `unsafe`.
6. **Non-escaping**: a local ref binding cannot be the source of a `ref` return, cannot be captured into a lambda/delegate (`[r]`/`[ref r]` are both wrong), cannot be stored in fields/arrays/aggregates, and cannot cross tasks; a local ref is not a storable type (cannot be written as a field type/generic argument/array element type). It may be passed as an argument to `ref`/`const ref` parameters (the callee is non-escaping; the scope is call-duration only).

### S06.7.R04 Fiber suspension points and borrow lifetime

1. **yield/suspend is not scope exit**: a stackful fiber's stack has a stable address for the task's lifetime; carrier migration only switches SP/context and does not move constructed stack frames; while suspended, locals on the stack, `ref`/`const ref`, guards, and hidden root retention tokens remain alive with unchanged addresses and remain valid after resume. Destruction happens as usual when leaving scope via normal return/exception unwinding.
2. Static borrow rules are unchanged before and after suspension; `ref`/`const ref`/guards still cannot be sent or captured across tasks. If the storage a `ref` points to during suspension is reachable by other tasks, it MUST be `shareable`/`const_shareable` read-only shared, or protected by a lock/gate held by the current task, or the type itself has `shareable=false` (no safe aliasing); non-atomic runtime borrow guard state is inferred `shareable=false` per 16 S16.1.R08, and borrow state on shared objects MUST be atomic or gate-protected.
3. `MutexGuard`/`RwLockGuard` across yield is memory-safe: the lock remains held, and other tasks' lock requests park/block the task without occupying the carrier; the result may be deadlock, and per 16 S16.1.R07.5 deadlock is a logic error, not UB; `Condvar::wait` is an explicit exception: it atomically releases the lock and suspends, then reacquires the lock on wakeup and returns a new guard.
4. `lock{}` on `shared class` retains the no-yield contract (08 S08.3.R06.6: direct `para`/spawn is a compile error; blocking calls follow the contract, the debug scheduler yield point with `lock_depth > 0` terminates, release does not check); the difference from an explicit guard is the critical-section contract, not memory safety.

## 9. Interactions

- **02/07/08/13**: parameters/returns/construction/copy/move/borrow/destruction.
- **09**: interface methods, const members, dynamic dispatch, default methods.
- **10**: generics/constraints/inference/monomorphization/method-level generics.
- **04/05**: expressions/statements/scope.
- **14**: exceptions/`noexcept`/throw/catch/terminate.
- **16**: sendable/shareable of function values/delegates; para/task capture; `this` restrictions.
- **17**: extern/export/C ABI/function pointers/varargs.
- **12-extension.md**: `extend D with I;` retroactive conformance.
- **11-const.md**: const methods/parameters/returns.

---

## 10. Open questions

1. Escape analysis for `ref` returns and cross-unit/precompiled-module boundaries.
2. Details of generic function value/function type inference (function values themselves are already decided).
