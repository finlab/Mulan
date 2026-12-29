# 05 Control flow

Status: draft (blocks/declarations/control flow/for/match/exceptions/para filled in; match type patterns/sealed exhaustiveness added; nested patterns and labeled break to be refined)
Depends: 01 Lexical, 02 Types, 03 Aggregate, 04 Expressions, 06 Functions, 07 Struct & value, 08 Class, 09 Interfaces, 10 Generics, 14 Errors, 16 Concurrency
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S05.1.R01 ...

> This chapter defines blocks/scopes, declaration statements, control flow, match, exception statements, `para`/`unsafe` statements, and scope cleanup.

---

## 1. Scope

This chapter specifies:

- blocks, scopes, declaration statements, expression statements;
- `if`/`while`/`for`/`for-in`/`match`;
- `break`/`continue`/`return`;
- `throw`/`try`/`catch` (semantics see 14);
- `?` early return;
- `para`/`para for`/`unsafe` statements; `lock{}` statement (semantics/legal positions see 08 S08.3.R06);
- local variable lifetimes, drop/exception unwind order.

This chapter does not specify:

- expression precedence/evaluation order (04);
- functions/methods/overloading/lambda (06);
- full concurrency semantics of `para`/FiberGroup (16);
- unit-level const/unsafe state and App/Context (15).

---

## 2. Blocks / declarations

### S05.1.R01 Blocks and scopes

1. `{ statement* }` is a block; a block introduces a new lexical scope; an empty block is legal.
2. A standalone `;` empty statement is not allowed (compile error); an empty clause in a `for` head is not an empty statement.
3. A local variable enters scope at its declaration; when leaving the block/function/loop body it is dropped in reverse declaration order.
4. When `break`/`continue`/`return`/`throw` leaves a scope, drops are run for constructed local variables (exceptions per 14).
5. Declaring a local with the same name twice in the same scope is an error; an inner block MAY shadow an outer name (producing a diagnosable shadow warning, if enabled).
6. No `goto`/`do-while` is provided; for an infinite loop use `while true { ... }` + `break`; for early exit use `return`/`throw`/splitting into functions.
7. A standalone block `{ statement* }` MAY be used as a statement: entering the block establishes a new scope, and leaving it drops in reverse declaration order, used to limit the lifetime of local variables; an empty block is legal. A block statement is not an expression and cannot appear where a value is required (a `{...}` in expression position is still struct/union aggregate initialization, 04 S04.1.R03; the `unsafe` value form per S05.6.R02).

### S05.1.R02 Declaration statements

1. Forms: `T name = expr;`, `auto name = expr;`, `const T name = expr;`, `ref T name = expr;`, `const ref T name = expr;`; local variables MUST be initialized at declaration, and no uninit local is provided. A normal value initializer MAY be an expression or an `unsafe` value block in a whitelisted position (S05.6.R02.6); a `ref`/`const ref` binding initializer MUST NOT be an `unsafe` value block.
2. `auto` infers from the initializer (including the block value of an `unsafe` value block); inference failure/non-uniqueness is a compile error; `auto` MUST NOT be used for fields/parameters/return types, nor combined with `ref`/`const ref` binding prefixes.
3. `ref T`/`const ref T` local declarations are restricted reference bindings (06 S06.7.R03): `ref` is still a binding mode rather than a storable type, and cannot be part of a field/array element/generic type argument/type alias; the initialization root MUST resolve to a named place or a ref-returning call, and the root is frozen for the binding's lifetime according to the lexical block scope; `r = x` writes the referent rather than changing the target. See S06.7.R03 for details.
4. A `const` local is a read-only binding; it cannot be assigned after initialization; its type/const semantics per `11-const.md`/02.
5. `move expr` initialization/assignment per 04; moved-from state per 04.
6. Local struct/class/array initialization per 03/07/08/13; a class handle MUST be explicitly initialized (`null`/`new`/existing).
7. A declaration statement is not an expression; it cannot appear in the condition of `if`/`while` or the condition of a block-style `if` expression.

### S05.1.R03 Expression statements
1. Allowed: function/method calls, assignment, compound assignment, `++`/`--` (prefix or postfix, as standalone statements), `throw` (14).
2. Assignment/compound assignment/`++`/`--` are **not expressions**; both `++i`/`--i` and `i++`/`i--` are statements only, and cannot be embedded in other expressions or used as function arguments; the two forms have the same semantics (`+= 1`/`-= 1`), with no difference in return value.
3. `a = b`: struct uses copy/move lifecycle hooks (07), class handle uses built-in rebinding; compound assignment `a op= b` for built-in types follows the built-in semantics of 04, and for user types preferentially calls the member `operator op=`, and when not declared derives from `a op b` per 06 S06.2.R03.16 (returning `void`); `++`/`--` remain built-in statements and do not participate in overloading. Compound assignment on built-in types requires the right operand to safely convert to the left value's type per 02 S02.3.R07 (MUST NOT implicitly widen the lvalue), with operations per 04 S04.5.
4. Other expressions without side effects used as statements are errors/warnings (diagnosed by the compiler); `expr;` only allows calls/assignments/`throw`/`?` etc. with side effects. The final value statement of an expression-position block (S05.1.R04) is exempt from this diagnostic because its value is consumed by the block.
5. `?` MAY be used as an expression statement for early return; it MAY also be part of a larger expression (04/14).

### S05.1.R04 Block values, value statements, and trailing semicolons

1. Statements fall into two categories: simple statements (declaration, expression statement, assignment/compound assignment, `++`/`--`, `return`, `break`, `continue`, `throw`) end with `;`; compound statements (`if`, `while`, `for`, `for-in`, `match`, `unsafe`, `lock`, `try`, `para`, block statement) end with `}`, without `;`. A standalone `;` empty statement is still forbidden (S05.1.R01.2).
2. In a block `{ ... }`, **the last simple statement immediately before `}` MAY omit `;`**; `{ a = 3 }` and `{ a = 3; }` are equivalent. Non-final simple statements MUST have `;`; mixing with/without `;` on the last statement in a block does not change semantics. The three clauses of a `for` head do not apply (syntax per S05.2.R03). This rule applies to all blocks (function bodies, control-flow bodies, `match` arm blocks, `unsafe` blocks, `para` sections, `catch` blocks, standalone blocks, etc.).
3. **Value statement**: if the top-level last statement of a block is an expression statement (whose expression is not `void`), it is called a value statement; its value is the block's value. The value is first copied/moved out per 07/08/13, then locals in the block are dropped in reverse declaration order; if evaluation throws, locals drop normally through unwinding.
4. A block in **expression position** (`if` expression branch, `match` expression arm, `para`/`para for` expression section/body, `unsafe` value block) MUST end with the following value statement: a single-statement arm must itself be a non-`void` expression statement; the last top-level statement of a block arm/section/branch/`unsafe` value block MUST be a non-`void` value statement. Whether the last statement has `;` does not change value semantics; if the block is empty, or the last statement is a declaration/assignment/`++`/`--`/`void` call/control statement/block statement/`return`/`throw`/`break`/`continue`, the block in expression position is a compile error. Earlier statements in an expression-position block MAY include diverging paths such as `return`/`throw`/`break`/`continue`/`?` (dropped as usual on exit). **Exception (definite divergence)**: if the whole block definitely diverges per S05.1.R05, then the block produces no value and no trailing value statement is required; non-diverging blocks still MUST end with the following value statement.
5. A block in **statement position** is `void`: the value of the last value statement is discarded; a pure expression statement is still diagnosed/rejected per S05.1.R03.4. Only the last value statement of an expression-position block is exempt from the no-side-effect diagnostic.
6. Only `if` expressions, `match` expressions, `para`/`para for` expressions, and `unsafe` value blocks (whitelist per S05.6.R02) have block values; ordinary blocks are not expressions, nor are `while`/`try`/`lock`; `{ ... }` block expressions are not generalized (04 S04.1.R01.8). `{...}` in expression position is still aggregate initialization (04 S04.1.R03); `match` arm disambiguation see S05.3.R01.

### S05.1.R05 Definitely diverging

1. **Definition**: if evaluating a statement, branch, or expression-position block cannot complete normally and continue to the code after it (necessarily leaving the current expression evaluation or function via `return`/`throw`/`break`/`continue`), it is said to **definitely diverge**. The determination is conservative and statically decidable; the rules are as follows:
   - `return`, `throw`, `break`, `continue` statements definitely diverge directly (`break`/`continue` bind to the nearest enclosing loop; illegal control flow in a `para` section is still an error per 16);
   - if any top-level statement in a block/statement group definitely diverges, the block/group definitely diverges (subsequent statements are considered unreachable);
   - a statement `if` definitely diverges only if there is an `else` and both `then` and `else` branches definitely diverge; `else if` recursively applies the same rule;
   - a statement `match` definitely diverges only if all arm bodies definitely diverge and it is exhaustive per S05.3 (exhaustiveness check failure is reported separately); a `match` expression definitely diverges only if all arms definitely diverge;
   - `try` definitely diverges only if the body and every catch body definitely diverge (at least one catch);
   - `while true { ... }` and `for (;;) { ... }` definitely diverge only if there is no reachable `break` bound to that loop in the loop body (`break` inside a nested loop does not count); other loops with possibly-false conditions and `for-in`/`para for` that may execute zero times do not definitely diverge;
   - an `if` expression definitely diverges only if both the `then` and `else` chains definitely diverge; an `unsafe` value block/`unsafe` statement and a `lock` statement definitely diverge as a whole when their body definitely diverges; a `para` expression definitely diverges when any section definitely diverges (exceptions are rethrown at join, no value is produced);
   - `?` is not treated as definite divergence (the success path continues); ordinary function calls, library traps, runtime exceptions (not explicit `throw`), and `break`/`continue` absorbed by an inner loop also do not constitute definite divergence.
2. **Unified value-block rule**: `if` expression branches, `match` expression arms, `para`/`para for` expression sections/bodies, and `unsafe` value blocks uniformly apply this rule:
   - if a value block definitely diverges, it produces no value, does not require a trailing value statement, and does not error for "missing non-`void` value statement" (the missing-value branch diagnostics `E_MATCH_ARM_NO_VALUE`/`E_UNSAFE_VALUE_MISSING`/`E_IF_EXPR_NO_VALUE`/`E_PARA_SECTION_TYPE`/`E_PARA_FOR_RESULT` are no longer used);
   - if a value block does not definitely diverge, it still MUST end with a non-`void` value statement per S05.1.R04.4;
   - common type computation (02 S02.3.R10) ignores definitely diverging arms/sections/branches: all non-diverging values participate in the common type; at least one non-diverging value provides the result type. If all value blocks definitely diverge, the whole expression is bottom, legal only in contexts with a known expected type (04 S04.1.R04.5; the respective position rules for `if` expressions, `match` expressions, `para` expressions, and `unsafe` value blocks are unchanged); otherwise failure to infer a type is a compile error;
   - diverging paths still drop locals per scope rules; diverging branches do not return to the join point, and their move/initialization state does not pollute other reachable branches (the strict merge of S07.4.R02.4 merges only reachable paths).

---

## 3. if / while / for

### S05.2.R01 if / else

1. `if cond { ... } else if cond2 { ... } else { ... }`; the condition MUST be `bool` (no integer truthiness).
2. Branch bodies MUST use blocks `{ ... }`; no single-statement unparenthesized body is provided.
3. Condition parentheses are optional; in `if (a or b) and c { ... }` the parentheses merely group.
4. `else if` is equivalent to nested `if`; 0.1 does not introduce a separate `elif` keyword.
5. Conditions cannot declare variables/assign (declaration/assignment are statements); conditions are read-only.
6. A block-style `if` expression (`if cond { ... } else { ... }` as a value) is legal only in whitelisted positions of 04 S04.1.R04; a statement-position `if` is still a statement with `void` branches. Branch values, common type, and definite divergence rules of `if` expressions see S05.1.R04/R05.

### S05.2.R02 while

1. `while cond { ... }`; condition `bool`; block required.
2. `break` exits; `continue` jumps to the condition check.
3. `while true { ... }` (and `for (;;)`) is an infinite loop; if the loop has no reachable `break`/`return`/`throw`, the loop is considered non-returning (the function does not return); this satisfies the return analysis of S05.4.R01.1 (`int f() { while true {} }` is legal).

### S05.2.R03 C-style for
1. `for (init; cond; step) { ... }`; parentheses required; all three clauses may be omitted.
2. `init` is one declaration or one expression statement; `cond` is a `bool` expression; `step` is one expression statement (assignment/`++`/`--`/call).
3. `init`/`cond`/`step`/body share one scope; variables declared in `init` are dropped when the loop exits.
4. `continue` executes step then checks cond; `break` exits the loop.
5. No comma operator is provided; multiple init variables use a declaration list: `for (int a = 1, b = n; ...)`. The declaration list form is `T a = e1, b = e2;`; all declarators share the base type `T`, and each declarator MUST have an initializer; pointer/array suffix ambiguities like `T* a, b` are not supported (separate declarations are needed).
6. `for (;;)` is an infinite loop; there MUST be a reachable exit or the function does not return.

### S05.2.R04 for-in
1. Forms:
   - `for x in seq { ... }` (value binding, copies/owns by default);
   - `for ref x in seq { ... }` (mutable borrow);
   - `for const ref x in seq { ... }` (read-only borrow);
   - `for move x in seq { ... }` (move-consuming binding: requires the element type to be `movable`, and the sequence not to be `const` or a read-only view; ranges, temporary/owned sequences, and mutable lvalue containers are all allowed; range elements are fresh values and behave like `for x`; container/array members are moved out one by one, and source elements enter the moved-from state, see item 19);
   - `for i, x in seq { ... }` (with index/ordinal).
2. `seq` is evaluated only once; the length/element view is fixed at the start of the loop.
3. **Structural modification during iteration**:
   - Fixed-storage sequences (static arrays `T[N]`, dynamic arrays `T[]`, `Elements<T>`): element slot addresses are stable, and no runtime guard is set; the loop iterates over the snapshot (handle/length) taken at the start, and rebinding the source handle or writing elements through an alias during the loop is allowed and does not throw `BorrowConflictException` (`Exception`, 14).
   - Layout-mutable containers (`Vector` and other types implementing `std.borrow.IBorrowGuarded<G>`): the loop obtains a read/write guard through the protocol (item 11); structural modification during the loop (adding/removing elements, changing capacity/owner buffer, clearing/moving slots such that elements are destroyed) MUST throw `BorrowConflictException` and MUST NOT cause UB; element reads/writes are not structural modification, are not checked, and do not throw.
   - Non-protocol class containers keep using the class-header borrow guard (items 12/16); when custom struct containers/cursors do not implement the guard protocol, `for ref`/`const ref` MUST be `unsafe` (`E_CUSTOM_FOR_REF_UNSAFE`); a safe API plus a documentation convention MUST NOT be used to leave modification as UB.
   - Iterating through unsafe/raw views (pointers, raw storage) and performing structural modification is UB (ub.md UB-12).
   - The loop body MAY call `const` methods of the sequence (read-only); non-const/structural-modification methods of a non-protocol class conflict with the iteration borrow (a compile error for the same handle; another alias is caught by the runtime class-header check); structural modification of protocol containers is checked and caught by the container's structural-modification entry points (item 12).
4. A value binding `x` is an owned local per iteration; class/interface elements retain/release; a `move` binding `x` is likewise an owned local newly created per iteration: each iteration move-constructs from the source element (manual-lifecycle types call the move ctor; handles/dynamic arrays/variants transfer according to move rules and set the source to null; ordinary scalars/PODs are copied and then the source is zeroed), and it is dropped once when the loop body ends (including `continue`/`break`/`return`/`throw`); a `ref` binding binds to element storage (writing the handle slot of class/interface/String performs retain/release per 07/08/13); `const ref` is read-only — a **shallow read-only binding**: writing through the binding is forbidden, writing elements through other aliases is allowed and `x` can observe the new value, and the compiler MUST NOT assume the value is unchanged on that basis; a const sequence allows only `const ref`.
5. The loop body is an independent block scope: local variables declared in the body are dropped when each iteration's block exits and do not leak to the outer scope; they MAY shadow an outer binding of the same name, and sibling loops MAY reuse the same name (S05.1.R01.5). `break` exits; `continue` proceeds to the next iteration; `return`/`throw` drop according to scope.
6. Built-in sequences: half-open range `a..b`, closed range `a..=b`; optional `step` (a non-zero compile-time constant); dynamic arrays/library containers per 02/06; static arrays `T[N]`, `T[2][N]` also support `for-in` (iterating the outermost level, via the intrinsic `IIndex`, see 02/10). Range bounds are each inferred and then take a common integer type per 02 S02.3.R10; the loop variable and `step` use that type, and `step` MUST be a non-zero compile-time constant safely convertible to that type. Incompatible bounds (such as `int`/`uint`) are a compile error.
7. When the element is a static array (a row of `T[2][N]`, an element of `T[][N]`), a value binding `for row in ...` copies that row (02 S02.2.R06.2; a compile error when the element is not copyable); to avoid copying, write `for const ref row in ...`; to modify, write `for ref row in ...`. Static arrays still do not implicitly decay; `for ref` requires the array to be an lvalue/addressable.
   A value binding copies the element (S05.2.R04.4); when the element is a move-only type, a value binding is a compile error, and `for ref` / `for const ref` or `for move` MUST be used.
8. When `seq` is used with `for ref`/`const ref`, it MUST be an addressable variable/member chain; a temporary/pure expression is an error. Cursor protocol exception: a temporary cursor expression (such as `v.items()`/`v.items_mut()`) is materialized into a hidden local variable scoped to the loop, whose lifetime covers the entire loop and which is dropped when the loop exits, so `for ref`/`for const ref` MAY iterate over a temporary cursor directly; the safety requirement follows item 11: a cursor implementing `IConstRefCursor<T>`/`IRefCursor<T>` is regarded as carrying its own guard and MAY be used safely directly; a struct cursor that does not declare the protocol still requires `unsafe`.
9. `i` is a read-only ordinal/index of type `isize`; the range follows 06/04; in `for i, x`, `i` does not participate in element copying.
10. User containers: the index form requires `length()` + `operator[]`; the dual-view overload of `operator[]` is selected by the receiver's constness (the const view uses only the const overload and reports `const view cannot call a non-const operator[]`; a mutable receiver prefers the mutable overload, falling back to the const overload when absent, consistent with `c[i]`); `for ref`/`for move` still require the selected overload to return a mutable `ref`; `for const ref` allows a const-view value-returning `operator[]` (materializing a temporary element per iteration and binding it to a const ref whose lifetime extends to the end of that iteration); the value cursor form requires `iterator()` (optional) and `next() -> Option<T>`; the borrow/move-out cursor form requires `bool next()` + `current() -> ref T` (`const ref` is used for read-only iteration).
11. **Guard protocol for layout-mutable containers (`std.borrow`)**: containers that can reallocate or that cause slot destruction/movement (`Vector`, etc.) implement `std.borrow.IBorrowGuarded<G>`:
    - `G acquire_read() const`: acquires a shared read guard; throws `BorrowConflictException` if a write guard already exists; multiple read guards MAY coexist;
    - `G acquire_write()`: acquires an exclusive write guard; throws `BorrowConflictException` if any read/write guard exists;
    - `G` is a guard value with a destructor (copying increments the count or is forbidden, move transfers, drop releases); the guard holds the state handle that keeps the storage alive, and does not cross tasks/threads.
    - `for const ref x in c` calls `c.acquire_read()` before the loop; `for ref`/`for move` calls `c.acquire_write()`; the returned guard local variable covers the entire loop and is dropped to release on all exit paths (including `break`/`return`/`throw`). When the root of a local `ref`/`const ref` binding is a protocol container, the guard is likewise obtained through the protocol according to whether the binding is read-only or mutable.
    - `IBorrowManaged`-marked types manage guards themselves: the compiler does not insert automatic class-header borrow checks at their method entries, and does not insert a class-header guard for them on `for ref`/`const ref`.
    - Cursor protocol: implementing `IRefCursor<T>`/`IConstRefCursor<T>` is a contract (the cursor keeps the storage pointed to by `current()` alive and carries the required guard); the compiler no longer requires `unsafe` for such struct cursors, while struct cursors/containers that do not declare the protocol still report `E_CUSTOM_FOR_REF_UNSAFE`.
    - Fixed-storage sequences (`T[N]`, `T[]`, `Elements<T>`) do not implement the guard protocol and do not need a guard.
12. **Structural modification check**: guards only prevent layout/slot invalidation. A **structural-modification entry point** of a protocol container (add/remove, reallocation, capacity change, clearing, causing slot destruction/movement/reordering) checks active guard count > 0 → throws `BorrowConflictException` (before modification, without changing storage); element reads/writes (`operator[]`, `at`, writable `current()`) do not check guards and do not throw; `const` methods are not checked. Non-protocol class containers keep using the class-header borrow word: checked at the entry of non-const methods and of `ref`/`move` free functions; public field writes follow 03; `const`/borrow-only methods are exempt.
13. **Value iteration**: `for x`/`for move x` (value cursor) does not expose element storage and does not require a guard. If the cursor internally holds an element ref/pointer, it MUST guard itself, otherwise `unsafe` is required.
14. **Lazy cursor across expressions**: when a cursor chain is created outside `for-in` and consumed later, the guard is carried by a guard-carrying cursor implementing the cursor protocol; a custom cursor that cannot be verified MUST be `unsafe`.
15. `unsafe`/raw views/FFI do not check the borrow count; modification falls under UB-12.
16. **Element access and borrow-only methods**: element reads/writes and `const` methods do not check guards (shallow aliasing; no `BorrowConflictException`). No automatic class-header check is inserted for any method of protocol containers (`IBorrowManaged`); structural modification is checked by library entry points; `operator[]` of non-protocol classes, cursor `iterator()/next()/current()`, and construction/destruction keep the borrow-only exemption. The borrow-only role is determined by the interface/signature; call sites do not infer whether an arbitrary non-const method performs structural modification.
17. **Non-interface ref-returning methods**: any non-const method/function returning `ref` is **not** borrow-only; calling it under an existing guard of a non-protocol class conflicts; it MAY be called when no guard is active, and after the ref is returned the call site obtains a guard on the root. When a custom accessor that only lends access is needed, 0.1 uses standard interfaces/`unsafe`, and a `borrow` modifier may be added later.

18. **Guard model**:
    - A protocol guard is a value of type `G`: acquisition (`acquire_*`) checks for conflicts and increments the state count (read/write counts are only used for the API mutual-exclusion policy at acquisition, e.g. `items()` may coexist and `items_mut()` is exclusive); drop releases the count and the kept state handle; release is noexcept; underflow is runtime corruption → terminate/abort.
    - Guard counts are checked only by structural-modification entry points; the release fast path performs no per-access version check, and `version` is only for debug/diagnostics/custom/unsafe use.
    - `for ref`/`const ref`/`move`/local ref bindings obtain a guard once through the protocol; cursor guards follow copy (+1/count-retaining semantics per implementation)/move (transfer)/drop (-1).
    - The class-header borrow word is kept only for class objects that are not `IBorrowManaged` (and their `for ref`/`const ref` and local ref bindings); dynamic arrays and fixed-storage arrays have no borrow word/no guard.
    - All aliases MUST share the same guard state; otherwise they MUST NOT serve as a safe container.

19. **Sequence state after `for move`**:
    - Container length, capacity, and slot numbering are unchanged; no positional deletion or shrinking is forced; only the current element is moved out per iteration.
    - A moved-out slot is retained in the moved-out state: ordinary scalars/PODs (including hookless struct/union and static array elements) are zeroed by the compiler; class/interface/delegate/dynamic array/`Weak`/variant handles transfer per move rules and set the source to null; elements declaring manual move hooks have their source state decided by the hook, but MUST remain droppable (07 S07.4.R02). Container elements do not participate in the static moved-from tracking of local variables; reading a moved-out slot yields the deterministic zero/null/hook-defined representation described above, not UB.
    - The container still drops each slot exactly once (including moved-out elements); reassigning a slot restores it to a valid value (07 S07.4.R02.4), and the container remains usable.
    - On early exit (`break`/`return`/`throw`), elements of completed iterations are in the moved-out state and elements not yet iterated keep their original values; exceptions unwind per 14, and the container is still dropped once as usual.
    - Custom containers/ref cursors under `for move` require `operator[]`/`current()` to return a writable `ref`; the `for move` of a value cursor (`Option<T> next()`) moves out from the returned `Option` payload; a `const` sequence, a read-only view (such as `Elements<T>`), and an element type not satisfying `movable` are all compile errors. Ranges and temporary/owned sequences do not produce source slots and can simply be read by value.

---

## 4. match

### S05.3.R01 match statement/expression

1. `match expr { arm+ }`; every arm has the uniform syntax `pattern [if guard] : arm_body`: `arm_body` is a block `{ statement* }` or a single statement (a simple statement ends with `;`; a compound statement ends with `}`); `match` statements and `match` expressions share this arm syntax, and the context determines whether a value is required (S05.1.R04). The scrutinee is evaluated only once. The arm list may be conditionally included on arm boundaries by 18's `#if`, but it MUST enclose one or more complete arms (18 S18.4.R01/R02.8).
2. No fallthrough; after matching an arm, its body executes and the match exits.
3. An `else` arm is optional and MUST be last; `_` and `else` are equivalent, both being catch-all wildcards, and can appear only as the last arm; `else` and `_` MUST NOT appear together.
4. Patterns:
   - Constants: integer/char/bool/enum;
   - Ranges: `a..b` / `a..=b`;
   - Variant/enum: alternative patterns and bindings per `03-aggregate.md`; the `ref`/`const ref` of a variant payload is a safe scoped binding: it MAY be used within the safe range recognized by the compiler (direct reads/writes inside a match arm, with the active tag/version checked on each use, throwing `BorrowConflictException` on failure); returning/storing/escaping/passing to a ref-returning function MUST be `unsafe` (03 S03.5.R05/R06, 00 decision 61);
   - **Type patterns**: `Type name` / `Type _`, where `Type` is a class/interface; a class pattern matches the exact class, and an interface pattern matches implementers; binds a handle/`dynamic I`;
   - **`null` pattern**: matches an empty class/interface handle;
   - **or-pattern**: multiple alternatives joined with `|`; each alternative MUST bind the same names, order, and binding modes, and the corresponding payload/types MUST be the same; duplicate alternatives within the same arm are an error;
   - `else`/`_` wildcard.
5. The guard `if cond` is evaluated after pattern matching; if the guard fails, subsequent arms continue to be tried.
6. Exhaustiveness:
   - Enums/variants MUST be exhaustive or have an `else`;
   - sealed interface: all visible implementers are covered → no `else` is needed; otherwise an `else` is required; struct implementers of a sealed interface do not produce `dynamic I` and are not counted in the runtime family;
   - **The scrutinee's static type is class C**: a `C c` pattern covers non-null C (classes have no subclasses); `null` still needs a separate arm or `else`;
   - open/non-sealed interfaces, integers/booleans: an `else` or a provably exhaustive set is required (0.1 constant patterns do not include strings);
   - `null` is not a variant of a sealed interface family and needs a separate `null` arm or `else`;
   - a sealed family containing non-public variants requires `else` outside the library;
   - **Arms with a guard are not counted toward exhaustiveness**; to omit `else`, the arms covering the variants MUST have no guard;
   - otherwise it is a compile error.
7. A type pattern binding is a handle/view, not an object copy; it is retained on escape and released per scope; no field destructuring is performed. A class pattern covers only the exact class; an interface pattern covers implementers; a sealed interface covers the entire implementer family; duplicate/unreachable arms are diagnosed. A constant/range pattern that is empty or overlaps a preceding guard-free arm is an unreachable arm (compile error).
8. Binding capability/const follows the scrutinee:
   - A class pattern on a class scrutinee binds a class handle, and an interface pattern binds `dynamic I`;
   - A type pattern on a `const` scrutinee binds a const view, and const cannot be removed through the pattern;
   - A `dynamic I` binding binds `dynamic I`.
9. `match move` is only for move-only payloads of variants (0.1 does not define struct patterns); class/interface handles are copyable, and `match` on a class/interface does not perform move consumption; using `match move` on a class/interface is a compile error.
10. **Expression form**: every arm MUST produce a value or definitely diverge (S05.1.R05), and the values of all value-producing arms MUST have a common type (02 S02.3.R10); no common type, or any non-diverging arm that produces no value, is a compile error (`E_MATCH_ARM_NO_VALUE`); a definitely diverging arm produces no value, does not participate in common-type computation, and does not require a final value statement. A non-diverging single-statement arm MUST be a value statement (a non-`void` expression statement); the final top-level statement of a non-diverging block arm MUST be a value statement (S05.1.R04); non-value statements (assignment, declaration, `void` call, control statement, etc.) produce an error in a non-diverging expression arm. In the **statement form**, each arm is `void`: a block or a single statement is allowed, the final expression value is discarded, pure expression statements are still diagnosed/errored per S05.1.R03.4, and no common type is required.
11. `match` is not `switch`; no fallthrough/`break` is provided; `switch` is not a 0.1 feature, and the compiler may give migration diagnostics for old code, but `switch` may still be used as an ordinary identifier (01).
12. A `match` arm body is a block or a single statement; locals may be declared within an arm and are dropped on leaving the arm; the `;` of a simple statement at the end of a block may be omitted (S05.1.R04).
13. `match` performs only constant/variant/type dispatch; it does not perform variant→type `is` binding; catch does not require exhaustiveness (14).
14. **Disambiguating `{` after an arm colon**: a `{` immediately following the `:` of a `match` arm is always parsed as a block arm; in an expression match, when a struct/union aggregate initialization `{...}` is needed as the arm value, write the parenthesized form `({...})` (still a single expression statement ending with `;`) or the constructor expression `T(...)`/`T()` (04 S04.1.R03.2). An empty block arm `{}` in expression position errors for lacking a value statement; `U()` provides the union zero value.
15. An arm of an expression-form `match` may definitely diverge (e.g. a single-statement `return`/`throw`/`break`/`continue`, or a diverging block arm body), in which case no value statement is required (S05.1.R05); a non-diverging arm that needs an early exit writes it in the leading statements of a block arm and retains a value statement at the end (S05.1.R04.4).
16. `const` methods of the scrutinee may be called within an arm (read-only); non-const/structural-modification methods conflict with the payload ref/binding (a compile error for the same handle; another alias is caught by the variant tag check or container version).

### S05.2.R05 `is` patterns (conditional test and binding)
1. `if v is Alt { ... }` tests whether the variant's active alternative is `Alt`; otherwise control goes to `else`.
2. `if v is Alt(x, ...) { ... }` tests and binds the payload: bindings correspond positionally to payload slots and their count MUST equal the number of payloads; bindings are visible only inside the then branch and are copied by value (including retain/release for RC payloads).
3. `if o is C c { ... }` tests a class/interface value and binds a narrowed view: when `C` is a class, `c` is a class handle view; when `C` is an interface, `c` is an interface view; null does not match.
4. Bindings are legal only in the condition of an **`if` statement and block-style `if` expression**, and MUST be the entire condition (they cannot be combined into a larger expression with `and`/`or`/`not`/parentheses; see 04 S04.1.R04.3, S04.5.R02); `is` with a binding in a `while` condition or an ordinary expression is a compile error. Bindings are visible only inside the then branch of the corresponding `if`/`if` expression (not in the `else` or the condition/branch of a following `else if`), and in an `if` expression they are released at the end of the then branch; branch type inference sees the binding types.
5. `is` patterns have no exhaustiveness requirement (that is the job of `match`); `is` and `match` are complementary: use `is` for a single-alternative/type condition test, and `match` for multi-way exhaustive dispatch; do not provide a second exhaustive spelling for the same set of alternatives.
6. The semantics of `is` tests on classes/interfaces follow S04.6.R01.4 (exact class; interface by conformance; null → false).

```mu
sealed interface Shape { ... }
class Circle : Shape { double r; ... }
class Square : Shape { double side; ... }

Shape s = ...;
match s {
    null:      { ... }
    Circle c:  { handle(c.r); ... }
    Square q:  { handle(q.side); ... }
}
// Shape sealed + Circle/Square cover → no else needed; null is a separate arm.
```

---

## 5. return / break / continue

### S05.4.R01 return

1. A non-`void` function MUST have a return value; all paths MUST return or throw (main is an exception, S06.6.R01; an infinite loop with no reachable exit counts as not returning, see S05.2.R02.3, S05.2.R03.6).
2. `return;` is only for `void`; the expr of `return expr;` MUST be convertible to the return type; the operand MAY be an `unsafe` value block in an allowlisted position (S05.6.R02.6).
3. `return` drops local variables when leaving a scope; exception unwinding follows 14.
4. `return` MAY return a `ref` (06 S06.7.R01); a returned borrow MUST NOT outlive its root lifetime (S06.7.R02).
5. `return` is not allowed to jump out of a `para` section (16).

### S05.4.R02 break / continue

1. `break`/`continue` bind only to the innermost loop (`while`/C-style for/for-in).
2. `match` has no `break` of its own; `break` inside a match arm binds to the enclosing loop.
3. `continue` in a C-style for executes the step; in a while it jumps to the condition; in for-in it proceeds to the next iteration.
4. 0.1 does not provide labeled break/continue; nested loops require an explicit flag/function/early return (may be proposed later).
5. `break`/`continue` are not allowed to jump out of a `para` section (16).

---

## 6. Exceptions / `?`

### S05.5.R01 throw / try / catch

1. `throw expr;` / `throw;` follow 14; the exception type MUST be the Exception branch of an immutable class.
2. `try { ... } catch (T e) { ... } ...`; catch targets/order follow 14; 0.1 does not provide `catch (...)`; no `finally`; cleanup uses RAII.
3. `try` MUST have at least one catch; `throw;` MAY be used inside a catch block; exceptions unwind drops when leaving a scope.
4. `throw` is a statement, not an expression; it cannot be used in the branch value position or condition of an `if` expression; it MAY be used inside functions/methods/lambdas (as a statement it may appear on preceding/diverging paths of a value block).
5. An exception escaping a destructor/`noexcept` → terminate (14); catch/terminate at the C ABI boundary (17).

### S05.5.R02 `?` early return

1. `expr?` is an expression (07/08/13); it is only allowed inside functions/methods returning Result/Option; forbidden in sections (16).
2. Unwrap/early return of `Result`/`Option` follows 04 S04.5.R03; the error value is returned as-is.
3. `?` is not an exception; it does not catch/convert errors; it does not change evaluation order.
4. `?` MUST NOT be used in a destructor/`noexcept` or with an incompatible return type; checked at compile time.

---

## 7. para / unsafe

### S05.6.R01 para / para for

1. `para { { ... } { ... } }` and `para for ...` follow 16 S16.2; a section is a block but not an ordinary function; it cannot jump out with `return`/`break`/`continue`; it may be used as a statement or expression (expression form see 16 S16.2.R01.5/R02.4).
2. `para` may be a statement or an expression; `?` is forbidden inside a section (16); exceptions are caught at the task boundary and rethrown on join.
3. A `thread` language section does not exist; manual threads use the `std.thread` library.

> `lock{}` is a statement inside a shared class instance method; it only locks `this`; for legal positions, task reentrancy, cleanup, and no-yield rules see 08 S08.3.R06. This chapter does not redefine them.

### S05.6.R02 unsafe
1. `unsafe { ... }` grants the unsafe capability (00/17); hazardous operations such as dereference/pointer arithmetic/reading and writing through pointers/`extern`/`unsafe fn` calls/raw allocation/FFI MUST be inside it; forming/storing/comparing/taking the address of pointer values is safe. Every `unsafe` block (statement form and value form) MUST be preceded by a non-empty `// SAFETY:` (SS.1.R07).
2. `unsafe` does not change the boundaries of safe code; after leaving the block, unsafe values (`T*`, etc.) cannot appear in safe operations.
3. `unsafe` does not suppress exceptions/checks (array indexing is always checked; 02).
4. An `unsafe` block MUST NOT change scope drop/exception unwinding semantics; exceptions may pass through an `unsafe` block (14).
5. `unsafe` does not make UB legal; for the consequences of violating contracts in `unsafe`/FFI see `appendix/ub.md`.
6. **Value form and allowlisted positions**: `unsafe { ... }` may be a statement, and may also be a value form in the following **allowlisted positions** (not a general expression, 04 S04.1.R01.8):
   - local declaration initializer: `T x = unsafe { ... };`, `const T x = ...;`, `auto x = ...;` (`ref`/`const ref` binding initializers are not allowed);
   - right-hand side of a simple assignment `=` (the lvalue may be a local/field/index; compound assignment is excluded);
   - operand of `return`.
   A value form MUST NOT appear in any other position, including: operands of binary/unary operators, member/index/`as`/call arguments, `if` expression/condition, `match` scrutinee, array/aggregate/constructor elements, `throw` operand, right-hand side of compound assignment, parenthesized subexpressions; it MUST NOT be nested inside another `unsafe` block; a unit-level `unsafe` variable initializer is not part of the local declaration allowlist.
7. **Value rules**: the value form follows S05.1.R04: the last statement at the top level of the block MUST be a non-`void` value statement (an expression statement; a trailing `;` before `}` may be omitted), whose value is the block value, with the type checked/`auto` inferred according to its position; the value is first copied/moved out, and then locals inside the block are dropped in reverse declaration order. Preceding statements may contain diverging paths such as `return`/`throw`/`break`/`continue`/`?` (`return` leaves the enclosing function, `throw` unwinds by exception, `break`/`continue` bind to the nearest enclosing loop, `?` returns early per 04/14; drops happen as usual on exit). If the whole block is definitely diverging per S05.1.R05, it produces no value and requires no trailing value statement (an expected type is still needed to determine the result type, otherwise inference fails); a non-diverging block MUST still have a trailing value statement — an empty block, or one whose last statement is a declaration/assignment/`void` call/control statement/block statement, etc., is a compile error (`E_UNSAFE_VALUE_MISSING`).
8. The value form only affects the production of the block value; the scope of the unsafe capability remains limited to that block, and the value itself does not carry the capability. Drops/exception unwinding of locals inside a value block follow S05.1.R01/R04 and 14; the rules for the statement form `unsafe { ... }` are unchanged (the final expression value is discarded; a pure expression statement is diagnosed per S05.1.R03.4).

---

## 8. Scope / cleanup / units

### S05.7.R01 Drops and exit

1. Local variables are dropped in reverse declaration order: normal block exit, `return`, `break`/`continue`, exception unwinding.
2. Class handle release follows RC; `T[]`/String/Box/Rc/Arc follow 04.
3. `abort`/terminate do not run stack drops; exception unwinding does (14/07/08/13).
4. Function parameters are local owning/borrowing bindings; `const ref`/`ref` do not own; a `move` parameter transfers ownership (07/08/13/06).
5. Unit-level state follows 15 S15.7: a simple const is a compile-time manifest constant (no storage/initialization/cleanup); compile-time static data constants (constant arrays/`embed`) have no runtime initialization/cleanup; complex unit consts and `unsafe` unit variables with initializers are runtime-initialized unit objects (single-threaded initialization before `main`, reverse-order cleanup on exit); a bare `unsafe` unit variable declaration is zero-initialized with no automatic cleanup; statement-level locals do not participate.

---

## 9. Interactions

- **04**: expressions, precedence, evaluation order, `?`/`as`/`is`.
- **03-aggregate.md**: variant patterns/bindings/exhaustiveness/construction.
- **06**: functions/methods/overloading/function values/lambdas.
- **14**: throw/try/catch/Exception/terminate.
- **16**: para/para for/exception capture/`?` prohibition.
- **15**: unit const/unsafe state; locals do not participate.
- **07/08/13**: local drops/RC/move.
- **17**: unsafe/extern/C ABI.

---

## 10. Open questions

1. Details of variant patterns/bindings/exhaustiveness are in `03-aggregate.md`; type patterns/sealed coverage algorithms and nested patterns, and unified diagnostics for `_`/`else`, still need refinement.
2. Diagnostic for for-in range `step`/user cursors; implementation cost of structural modification detection for built-in containers and which standard containers provide the guarantee (StdLibSPEC); StdLib API for custom containers `BorrowGuard`/guarded cursor is TBD.
3. Details of the intersection of `unsafe` blocks and `para` sections for exceptions/cleanup.
4. Diagnostic strategy and warning levels for declaration statements/expression statements.
