# 04 Expressions

Status: draft (core operators/precedence/evaluation order/conversions added; match expressions, full constant expressions and some builtin details still to be refined)
Depends: 01 Lexical, 02 Types, 03 Aggregate, 07 Struct & value, 08 Class, 09 Interfaces, 10 Generics, 11 Const, 13 Memory, 14 Errors
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S04.1.R01 ...

> This chapter defines the syntactic categories of expressions, precedence/associativity, evaluation order, operator semantics, construction/conversions, and builtin operations.

---

## 1. Scope

This chapter specifies:

- primary/postfix/unary/binary expressions and block-style `if` expressions;
- operator precedence, associativity, short-circuiting, and evaluation order;
- arithmetic/bitwise/comparison/logical/`if` expressions;
- member access, calls, indexing, `as`/`is`/`?`;
- construction expressions, `new`, `sizeof`/`alignof`/`offsetof`;
- exceptional/error behavior of expressions (consistent with 14).

This chapter does not specify:

- complete rules for functions/methods/lambdas/delegates (06);
- statements/control flow (05);
- the complete set of constant expressions (02/18);
- the `operator[]` protocol (06).

---

## 2. Primary expressions

### S04.1.R01 primary

1. Identifiers/paths: local variables, parameters, unit-level symbols, `this`/`Self` (per 05/06).
2. Literals: integer/float/character/byte/string/C string/raw/block/f-string (01/02).
3. `null`.
4. Parenthesized expression `(expr)`: grouping only; does not change the value category.
5. Construction expressions: `T(...)` / `T(name = expr, ...)` / `T()`; `T` MUST be a **named value type name / alias / generic type parameter / builtin scalar name** (struct/union/alias/scalar, etc.), and cannot be a function value; inline compound type spellings are not supported (`int[10]()` / `int[]()` / `int*()` are not syntax). Scalars/enums support only the zero-argument default construction `T()`; scalar conversion construction such as `int(expr)` is not added (conversions use literals/`as`). A class cannot be written as `C(...)`/`C()`, only `new C(...)`/`new C` (07 S07.2.R03). For default value rules of `T()`, see S04.1.R02.5 and 07 S07.3.R03.
6. Variant construction: `V.Alt(...)`/`V.Alt`; when the target type is known, a bare alternative can be used (03-aggregate.md); the default value is written only as `V()` (`V{}`/`{}` are not variant initialization).
7. `new C(...)` / `new C` (class); `new T[n]` (one-dimensional RC array), `new T[n0][n1]...` (RC array whose element is static `T[n1]...`); semantics in 03/07/08/13.
8. `match` expressions (05); `para` expressions (16 S16.2.R01.5 / S16.2.R02.4); block-style `if` expressions (S04.1.R04) and `unsafe` value blocks (05 S05.6.R02.6) are not general expressions and are legal only in their respective whitelisted positions; `try`/`throw`/`lock` are not expressions.
9. `sizeof`/`alignof`/`offsetof` are builtin primaries (this section).
10. Array literals `[...]`: self-typed static array expressions, default type `T[N]`; element inference, range fill, default fill, and target type adaptation are in 02 S02.2.R09.
11. Aggregate initialization `{...}`: has no type of its own and can only be used for struct/union according to the expected type; positional/named, nesting, omitted fields, and anonymous union flattened-name rules are in S04.1.R03, 03, 07.
12. Lambda expressions begin with the hard keyword `lambda` (`lambda (params) => ...` / `lambda [captures](params) => ...`); `delegate` remains a type keyword (06 S06.4.R03).

### S04.1.R02 Construction expressions and call disambiguation

1. `Name(...)`: if `Name` resolves to a value type name (struct/union/enum/alias/generic type parameter/scalar) → construction expression; if it resolves to a function/function value → call; ambiguity is a compile error. Scalars/enums support only the zero-argument default construction `T()`; scalar conversion construction expressions such as `int(expr)` are not added (conversions use literals/`as`). When `Name` is a class type name, `Name(...)` is a compile error: class objects can only be created by `new C(...)`/`new C` (07 S07.2.R03).
2. Named arguments are used only in construction expressions: names in struct aggregate initialization are field names, and names in constructors (`S(...)`/`new C(...)`/`new C(name = ...)`) are constructor parameter names (07/08). Ordinary function/method/function-value/builtin calls MUST NOT use named arguments (06 S06.1.R02).
3. Positional arguments and named arguments MUST NOT be mixed; **named arguments of a construction expression MUST cover all fields/constructor parameters and MUST NOT be omitted** (struct construction covers all fields; union construction has exactly one member: `U(name = expr)`, 03 S03.4.R02); unions also allow positional construction `U(expr)` (selects the first declared member) and brace forms `{ expr }` / `{ name = expr }`; duplicates/unknown/missing are errors.
4. Constructor overloads are selected by the named parameter set; multiple candidates matching equally are ambiguous (06 S06.3.R01).
5. `T()` default construction: produces a default value for all value types satisfying `is_value(T)`: scalar 0/false, enum first declared member, pointer/function pointer/delegate `null`, struct field by field in declaration order (explicit > default member initializer > `Field()`; a const field without a default makes the construction unusable), union all-zero bytes, variant first alternative, static array element by element, `String` is `""`. **Any user-declared constructor (including `implicit`, copy/move) suppresses the implicit default `T()`**; when a user constructor overload callable with zero arguments exists, `T()` uses that overload. The default value of a dynamic array/class/interface is `null` (not `T()`); a class has no `C()`, and zero-argument construction is written `new C`; `T{}` is not an expression.
6. Value category/copy/move of construction expressions follow 03/07/08/13; `new` returns a class handle/dynamic array handle.

### S04.1.R03 Array literals and aggregate initialization

1. `[...]` is an array literal expression; type and element inference, range fill, default fill, and target type adaptation follow 02 S02.2.R09; it is valid without relying on an expected type (`auto a = [1, 2]` infers `int[2]`), while `[]` itself has no type and is legal only under an expected type.
2. `{...}` is an aggregate initialization expression with no type of its own and can appear only where the expected type is struct/union; field rules for `{}` / `{ expr }` / `{ name = expr }` follow 03 (union, anonymous union) and 07 S07.3.R04 (struct). `{...}` is not used for arrays (use `[...]`), variants (use `V()`/`V.Alt`), or classes (use `new`/`null`); `T{}` is not syntax. A standalone `{ statement* }` in statement position is a block statement, not aggregate initialization (05 S05.1.R01.7); a `{` after `:` in a `match` arm is always a block arm; to use `{...}` as an arm value, write `({...})` or a construction expression `T(...)`/`T()` (05 S05.3.R01.14).
3. Struct `{...}`:
   - Positional and named forms MUST NOT be mixed; named fields may be in any order, but initialization and default member initializers are evaluated in declaration order; duplicate/unknown fields are errors;
   - Omitted fields are filled by "explicit > default member initializer > recursive default `Field()`"; a const field with no default that is not given is an error;
   - Nested `{ field = { ... } }` is supported; dotted paths `{ field.sub = ... }` are not supported; anonymous union flattened-name rules follow 03 S03.4.R05.4;
   - A struct with a user constructor (including `implicit`) MUST NOT use `{...}`.
4. The named construction form `T(name = expr, ...)` differs from brace named form `{ name = expr, ... }`: the former (R02.3) MUST cover all fields/parameters and MUST NOT omit any; the latter (struct aggregate) may omit fields and fills them by the default rules.
5. `[...]` and `{...}` can be used in declaration initialization, assignment, arguments, returns, and field/element initialization, etc., at positions with an expected type (or where `[...]` can establish its own type); aggregate initialization `{...}` in a `match` arm follows S05.3.R01.14: add parentheses or use a construction expression.

### S04.1.R04 Block-style `if` expressions

1. Form: `if cond { ... } else { ... }`, chainable as `else if cond2 { ... } else { ... }`; `cond` MUST be `bool` or an `is` pattern condition (02 S02.3.R03.3, 05 S05.2.R05; binding forms in .3); each branch body MUST be a `{ statement* }` block; the expression form MUST have a final `else { ... }` branch, and a missing `else` is a parse error. `if` expressions share the prefix with `if` statements and are distinguished by context and position whitelist (05 S05.2.R01).
2. **Position whitelist** (only these positions may use a block-style `if` as an expression):
   - Local declaration initializer: `T x = if ...;`, `const T x = ...;`, `auto x = ...;`, `const auto x = ...;` (not `ref`/`const ref` bindings);
   - Right-hand side of simple assignment `=` (the left-hand side may be a local, field, or subscript; not compound assignment);
   - The operand of `return`;
   - The last top-level value statement of an expression-position block (`match` expression arm, `para`/`para for` expression section/body, `if` expression branch, `unsafe` value block; see 05 S05.1.R04 / 16 S16.2).
   Block-style `if` expressions MUST NOT appear in any other position, including but not limited to: operands of binary/unary operators, operands of member/indexing/conversion/`?`, call arguments, `if`/`while`/`match` conditions or scrutinee, array/aggregate/construction elements, the operand of `throw`, the right-hand side of compound assignment, parenthesized subexpressions, `ref`/`const ref` initializers, f-string interpolation, lambda expression bodies, unit-level initializers, and default member initializers. An illegal position reports `E_IF_EXPR_CONTEXT`. To use it in such positions, first assign to a local variable and then reference that.
3. **Branch evaluation**: only the condition and the selected branch are evaluated; unselected branches are not evaluated (but are still statically checked). A branch block introduces a new lexical scope; evaluation proceeds in statement order, and locals are destroyed in reverse declaration order when leaving the block; `return`/`throw`/`break`/`continue`/`?` inside a block leave per the outer semantics and destroy as usual. The condition of an `if` expression supports `is` pattern binding: `if v is Alt { ... }`, `if v is Alt(x, ...) { ... }`, `if o is C c { ... }` can be written (and likewise for each level of an `else if` chain); the binding is visible only within the corresponding then branch and released when that branch ends, and is not visible in `else` or subsequent `else if` branches; a binding `is` MUST be the entire condition (it cannot be combined with `and`/`or`/`not`/parentheses, see 05 S05.2.R05). Ordinary `is` boolean tests without binding remain available.
4. **Branch value and common type**: branch blocks follow 05 S05.1.R04/R05: a non-diverging branch MUST produce a value through its last top-level non-`void` value statement; a definitely diverging branch (05 S05.1.R05) produces no value and may omit the value statement. All value-producing branches take a unique common type per 02 S02.3.R10; diverging branches do not participate in the common type computation. When only one branch produces a value, the result type is determined by that branch (then converted per the expected type); at least one branch MUST produce a value—if all branches definitely diverge, the expression is bottom and MUST have a known expected type (local declaration type, assignment left-hand type, `return` return type, etc.), otherwise the type cannot be inferred and it is a compile error. If a branch is not a value statement and is not definitely diverging, report `E_IF_EXPR_NO_VALUE`.
5. **Result and ownership**: the result is always a prvalue, not an lvalue; the result cannot be assigned to or have its address taken. The result type is narrowed/converted per the expected type; branch values are copied/moved out per 07/08/13, and branch locals are destroyed first in reverse order. Move/initialization state is merged over reachable paths: a definitely diverging branch does not rejoin at the merge point, so its internal moves/initializations do not pollute other branches; moves in other branches merge by strict union.
6. The block-style `if` expression replaces the old `a if c else b` infix conditional expression; the language no longer retains an infix conditional expression, and there is no second spelling of conditional expressions. Nested conditionals are expressed via an `if` expression inside a branch block, an `else if` chain, or by first binding a local.

---

## 3. Postfix / unary

### S04.2.R01 postfix

1. Calls `f(args...)`; argument evaluation/passing per 06. Ordinary calls MUST NOT use named arguments (06 S06.1.R02).
2. Members `x.m` / `x->m`; `->` is used only on raw pointers, means `(*x).m`, and is unsafe as a whole (02); `this` is a reference (ref for struct, handle for class), and `this->` cannot be used; member access/calls are written `this.f` / `this.f()`.
3. Subscripts `a[i]` / `a[i,j]` / `a[i,j,k]`; builtin array/`operator[]` rules in 02/09.
4. `expr as T`: explicit conversion; failure/bounds per 02/14.
5. `expr?`: Result/Option early return (S04.5.R03).
6. Postfix chains associate left to right; `a.b[c].d()` is equivalent to `((a.b)[c]).d()`.

### S04.2.R02 prefix

1. `-` / `+`: numeric unary; for user types, look up member `operator-`/`operator+` per 06 S06.2.R03.
2. `~`: integer bitwise complement; not allowed for `bool` (use `not`).
3. `not`: logical negation, `bool` only; low precedence, see S04.3.R01.
4. `&`: address-of; forming a pointer with `&` is safe; dereferencing/pointer arithmetic/reading and writing through a pointer are unsafe (00/02).
5. `*`: pointer dereference; unsafe (00/02).
6. `move expr`: move semantics; allowed only in the positions specified in 04; moved-from rules per 07 S07.4.R02.
7. `new`: per S04.1.R01/R02.

### S04.2.R03 User operator invocation

1. Operator precedence/associativity is determined only by S04.3.R01; user operators introduce no new precedence or associativity rules.
2. When the receiver (the sole operand of a unary operator, or the left operand of a binary operator) has static type struct/class or is a generic parameter with an operator bound, look up member operators per 06 S06.2.R03; the parameter is the right operand.
3. No matching declaration is a compile error, with no fallback to a named method; multiple matching candidates are an ambiguity error; no user-defined conversions are performed.
4. Builtin type combinations (including pointers/enums) use builtin semantics and do not look up user operators; a mix of user and builtin types matches only when the user type is the receiver.
5. The result of comparison operators MUST be `bool` and cannot be chained; comparisons and compound assignments are derived per 06 S06.2.R03.15–18 (`!=` from `==`, `>` from `<`, `<=`/`>=` from `<` and `==`, `op=` from `op`; `==` is not derived from `<`), with explicit declarations taking precedence.
6. An operator body is an ordinary method body: evaluation order per S04.4.R01; exception/borrow/`const` rules per 06/07/11.

---

## 4. Precedence and associativity

### S04.3.R01 Precedence table

High → low:

| Level | Operators | Associativity |
|---|---|---|
| 1 | postfix `()` `[]` `.` `->` `as` `?` | left |
| 2 | prefix `- + ~ & * move new` | prefix |
| 3 | `* / %` | left |
| 4 | `+ -` | left |
| 5 | `<< >>` | left |
| 6 | `&` (bitwise and) | left |
| 7 | `^` | left |
| 8 | `\|` | left |
| 9 | `< <= > >=` / `is` | left (comparisons cannot be chained) |
| 10 | `== !=` | left |
| 11 | `not` | prefix, low precedence |
| 12 | `and` | left |
| 13 | `or` | left |
| — | block-style `if` expression (S04.1.R04, not a general expression, does not participate in precedence) | — |
| — | assignment/compound/`++`/`--` | statements, not expressions (05) |

Notes:

- Bitwise operators bind tighter than comparisons (avoiding C's `a & b == 0` pitfall).
- `not` binds only tighter than `and`/`or`: `not a == b` = `not (a == b)`; `not a and b` = `(not a) and b`.
- Comparisons cannot be chained: `a < b < c` is an error; write `a < b and b < c`.
- Assignment, compound assignment, `++`/`--` (prefix/postfix) can only be statements (05), not embedded in expressions.
- No comma operator, `**`, `!` logical negation (use `not`), or exponentiation operator is provided.
- `as` is postfix and binds tighter than arithmetic; `is` is at the comparison level.
- Block-style `if` expressions are allowed only in the whitelisted positions of S04.1.R04.2 and do not participate in operator precedence; the old infix conditional expression has been removed.

---

## 5. Evaluation order and effects

### S04.4.R01 Order

1. Except for short-circuiting/`if` expressions/unevaluated contexts, operands are evaluated **left to right**:
   - Call: callee, then arguments left to right;
   - `a op b`: a, then b;
   - Indexing/member: receiver first, then the index;
   - Assignment statement: LHS place first, then RHS, then store (05).
2. `and`/`or` short-circuit: if the left operand determines the result, the right operand is not evaluated.
3. An `if` expression evaluates only the condition and the selected branch; unselected branches are not evaluated.
4. `sizeof(expr)`/`alignof(expr)`/`offsetof` do not run side effects of `expr` (unevaluated context).
5. Operands MUST NOT depend on an undefined evaluation order; implementations MUST follow the above order.
6. Exceptions/errors propagate in evaluation order; if an earlier operand has thrown an exception, later operands are not evaluated.

### S04.4.R02 Value categories

1. An expression produces prvalue (value), lvalue (place), or ref (borrow); the specifics are per 02/07/08/06.
2. Assignment/address-of/`ref` binding requires an lvalue/ref; a prvalue cannot be assigned to or have its address taken.
3. The result of an `if` expression is not an lvalue; assigning to or taking the address of the result is an error.
4. A function call/construction returns a prvalue; `new` returns a handle value; `this` is a ref (10).
5. Copy/move/retain per 03/07/08/13.

---

## 6. Arithmetic / bitwise

### S04.5.R01 Arithmetic

1. Integer types follow the widths/signedness in 02; operands of numeric binary arithmetic take the common type per 02 S02.3.R10 (no C-style small integer promotion), and the result type is that common type. The result of `byte + byte` is `byte`, with unsigned overflow wrapping at 8 bits.
2. **Signed integer overflow and illegal shifts** (negative/≥ bit width) are handled per build mode: debug builds check by default and throw `ArithmeticException` (`Exception`, 14); release builds default to two's-complement wrapping/masking to the bit width (performance first). **Integer division by zero and `MIN / -1` throw `ArithmeticException` in all builds**, unaffected by overflow checks. Neither mode produces UB; programs MUST NOT rely on the checking result of any particular mode.
3. **Unsigned integers** wrap modulo 2^N (C semantics); unsigned division by zero still throws `ArithmeticException`.
4. `%`: the sign of an integer remainder follows the dividend; floating-point `%` is C `fmod` (sign follows the dividend).
5. Floating point follows IEEE-754; division by zero yields ±inf/NaN and does not throw; NaN comparisons follow IEEE.
6. `<<`: unsigned shifts left with wrapping; signed left shift checks overflow in debug and wraps in release; an illegal shift count throws `ArithmeticException` in debug and masks to the operand bit width in release.
7. `>>`: signed performs arithmetic right shift; unsigned performs logical right shift; an illegal count throws `ArithmeticException` in debug and masks to the operand bit width in release.
8. Pointer arithmetic is allowed only within an array/object; out-of-bounds/cross-object is UB/unsafe (ub.md UB-03); pointer comparisons per 02.
9. No exponentiation operator is provided; use a library function when needed.

### S04.5.R02 Comparison/logical
1. Comparisons return `bool`; they cannot be chained; different enums cannot be compared; an enum and an integer cannot be compared implicitly (02).
2. `and`/`or` accept only `bool` and short-circuit; the result is `bool`.
3. `not` accepts only `bool`.
4. `==`/`!=`: numeric/boolean/enum/pointer/handle follow 02/07/08/09; operands of a numeric comparison take their common type per 02 S02.3.R10; the default `==` for a `class` compares object pointers (identity); `struct` `==` compares contents, but the language does not generate it automatically, so a static `operator==` MUST be declared explicitly (06 S06.2.R03); `!=` is derived from `==` when undeclared; `==` is not derived from `<` (it MUST be declared explicitly or a built-in comparison is used); user declarations take precedence over built-in comparisons.
5. `is` is used on class handles and `I` left operands (10); it returns bool, does not evaluate twice, and does not throw; null → false.
6. The condition of a block-style `if` expression MUST be `bool` (including the boolean result of an `is` test or binding test; binding see S04.1.R04.3, 05 S05.2.R05); only one branch is evaluated; branch values and the common type rule see S04.1.R04 and 02 S02.3.R10; no common type is an error; the result is a prvalue.

### S04.5.R03 `?` early return

1. `expr?` is **only allowed** when the type of `expr` is `Result<T,E>` or `Option<T>`; using it on a nullable class/interface, an ordinary type, an exception class handle/`I`, a pointer, etc. is a compile error.
2. The return type of the current function/method MUST be:
   - `Result<U,E>` with `expr` being `Result<T,E>`, with an **exactly identical** error type; or
   - `Option<U>` with `expr` being `Option<T>`.
3. `Result`: `Ok(v)` → `v`; `Err(e)` → immediately `return Err(e)`; no wrapping and no error-type conversion.
4. `Option`: `Some(v)` → `v`; `None` → immediately `return None`; it cannot be used in a function returning `Result`, and vice versa.
5. No implicit error conversion is provided (no `From`/auto trait): when error types differ, `map_err` or `match` MUST be used; conversion between `Option`/`Result` MUST also be explicit.
6. `?` does not catch or convert exceptions; exceptions still go through throw/catch; an exception object (a class handle/`I` of `Exception`) cannot be an operand of `?`.
7. It can only appear in the body of a function/method whose return type matches; it is prohibited in `para` sections, destructors, `noexcept` special contexts, and lambdas/delegates whose return type cannot be determined (16).
8. Evaluation order: `expr` is evaluated first, then the early return is decided; an early return performs normal scope cleanup/destruction.
9. `?` is syntactic sugar for Result/Option, not a null operator and not an exception converter.

## 7. Conversions / builtins

### S04.6.R01 `as` / `is`

1. `as` performs only the explicit conversions allowed by 02/09; a type mismatch throws `TypeCastException`, while numeric/value-range overflow throws the corresponding specific exception such as `ArithmeticException`/`IndexException` (14).
2. `as` to/from pointers and integers follows 02; the pointer path is unsafe.
3. `as` does not perform user-defined conversions or implicit construction; user conversions require an explicit function/`clone`, or a constructor declared `implicit` used in an implicit conversion context (04 S04.6.R04, 07 S07.2.R08).
4. Dynamic interface/class rules for `is` / `as` see 05:
   - `is`/`as` on a class handle check the exact class type; there is no base/derived conversion;
   - `as` throws `TypeCastException` on a non-null mismatch; null → null;
   - `is` performs a dynamic type test on a class/interface; null → false, and it does not throw.
5. Precedence/associativity of `as` follow S04.3.R01; it does not change how many times an operand is evaluated.
6. Removing const with `as` is unsafe; adding const / const downcast follows 11-const.md.
7. The binding form of `is` is only allowed in an `if` condition (S05.2.R05): `v is Alt(x...)` / `o is C c`; as an ordinary expression it MUST NOT carry a binding.

### S04.6.R02 `sizeof` / `alignof` / `offsetof`

1. `sizeof(T)` / `sizeof(expr)`: size in bytes (`isize`); `sizeof(expr)` does not run expr; types follow 02/07/08/17.
2. `alignof(T)` / `alignof(expr)`: alignment (`isize`); does not run expr.
3. `offsetof(T, field)`: field offset in bytes (`isize`); `T` is a C ABI/POD struct/union; an invalid field or a non-POD type is a compile error.
4. `sizeof` for a dynamic array/class/interface/RC is an implementation-defined value of the handle/object layout; no C ABI is promised.
5. `sizeof`/`alignof`/`offsetof` are compile-time constant expressions (02).
6. **ZST** (00 decision 107): `sizeof(Empty) = 0`, and `alignof(Empty) = 1` when no explicit `align(N)` is given; all-ZST aggregates likewise have 0/1; with an explicit `align(N)`, `alignof = N` while `sizeof` remains 0 (00 decision 125); `sizeof(Empty[N]) = 0` (`N > 0`). `offsetof` on a ZST field returns the actual offset; the address of a ZST field may equal that of another field and MUST NOT be used for identity.

### S04.6.R03 `length`
1. The built-in `length()` of a dynamic array/static array follows 02: it returns the outermost length; for a static array it is a compile-time constant, and for an RC array it is the run-time length. Inner lengths are part of the static type and are not queried through `length`.
2. `length()` on a user container is an ordinary method; it is not synthesized implicitly.
3. `length` does not modify the sequence; a `const` view can call it.

---

### S04.6.R04 `implicit` conversion constructors

1. Only a struct or class single-argument constructor marked `implicit` at its declaration (07 S07.2.R08) can introduce a user-defined implicit conversion; ordinary constructors do not convert implicitly. A class's `implicit` constructor is used only for implicit conversions and does not change the rule that explicit construction must write `new C(...)`.
2. Rules: at most one user-defined conversion; the source expression first matches the constructor parameter type through built-in implicit conversions, then the `implicit` constructor is called; matching rank: exact > built-in conversion > `implicit` construction; multiple viable candidates of the same rank are an ambiguity; consecutive user conversions (`S → T → U`) are prohibited; a struct result is constructed once in place, and a class result is equivalent to `new C(arg)` allocating and constructing a new object, neither doing an extra copy/move; exceptions propagate as in ordinary construction.
3. Allowed contexts: `T x = expr;` initialization (T is a struct or class), function/method/constructor/`new` arguments, `return expr;`, and aggregate field/array literal element initialization. Excluded: assignment statements `x = expr;`, operator resolution (06 S06.2.R03.5), generic constraint satisfaction (10 exact match), `as`, interface conformance, and `auto` deduction.
4. A `const ref` parameter accepts lvalues, prvalues, and `move x` per 06 S06.1.R02/S06.3.R01.3. A raw prvalue, or an argument that requires an `implicit` construction conversion to `T`, is materialized into a full-expression temporary place and then bound to that `const ref` (lifetime until the end of the full expression; rebuilt on each evaluation in a loop condition, and the condition temporary is destroyed before entering the branch/loop body); `move x` bound to `const ref` does not move the source. `ref` still accepts only mutable lvalues.
5. Existing explicit prohibitions remain unchanged (unless the declaration is explicitly marked `implicit`): `String` does not convert implicitly from a C pointer, `Option`/`Result` do not convert errors implicitly, and user types do not convert implicitly to `I`.

### S04.6.R05 `typeof` and `type_info`

1. `typeof(T)` / `typeof(expr)` is a built-in primary expression returning a `type_info` value for the operand's **static type**; `expr` is not evaluated (unevaluated context, like `sizeof`); `typeof(void)` is a compile error.
2. `type_info` is a built-in read-only value type (a single-word type id; `sizeof(type_info)` equals the pointer width); its default/zero value denotes the null type (`id() == 0`, `name() == "null"`, size 0, align 1). `typeof(null)` is valid and normalizes to the same reserved null-type id 0 (equal to the default `type_info()`); `typeof(void)` is a compile error.
3. `type_info` provides read-only members: `name() -> String` (canonical display name), `size() -> isize`, `align() -> isize`, `id() -> ulong`; `==`/`!=` compare type identity; no field/method reflection is provided.
4. On an interface value, `v.type_info()` returns the concrete class's `type_info` at run time (from the interface value's class tag; 0.1 has no class inheritance, so this is the exact class); a null interface value returns the null type (id 0). Class/struct/array values use `typeof` for their static type.
5. Descriptors are emitted on demand only for referenced types and for classes that can enter interface values; `id()` is an identity within one whole-program build/version, not a stable ABI across separate compilation or compiler versions; `type_info` MUST NOT cross the C ABI.
6. `typeof` is currently evaluated only in expression position and is not available in `#if`/`#assert`; `where` remains reserved, `typeof` MUST NOT be used as an identifier, and `type_info` is a built-in type name that users MUST NOT shadow.

## 8. Calls / construction / new

### S04.7.R01 Calls

1. `f(args...)`: resolves a function/method/delegate/function value per 09; arguments are evaluated left to right.
2. `x.m(args...)`: method call; `this` binding follows 03/06; `const`/`ref` receivers follow 03/06.
3. `x->m`: dereference the pointer first (unsafe), then member access.
4. `operator[]` and other user operator calls follow 02/06 S06.2.R03; writing goes through a `ref` return or explicit assignment.
5. Calling a null class/interface/function/delegate throws `NullReferenceException`; calling a null C function pointer is unsafe/UB (03/09/06/14).

### S04.7.R02 Construction/new

1. `T(...)` constructs a struct/union/alias/generic value type (constructor or aggregate); enum/scalars support only the zero-argument `T()` default value; a class object can only be created with `new C(...)`/`new C` and returns a handle; `new T[n]` returns `T[]`, and `new T[n0][n1]...` returns `T[][n1]...` (`n1...` MUST be compile-time constants).
2. Construction/allocation failure throws `OutOfMemoryException` (18); it does not silently abort.
3. `new` initialization/zero initialization/array element construction follow 04/07; `new C` and `new C()` are equivalent.
4. `T()` is the default construction of a value type (default value table see S04.1.R02.5 / 07 S07.3.R03); aggregate initialization `{}` / `{...}` is only for struct/union (S04.1.R03); arrays use `[...]`; `T{}` is not a general expression; a class has no `C()`, so write `null` for a zero value and `new C` for zero-argument construction; declaration initialization writes only `T x = expr;` / `auto x = expr;`, and there is no `T x(...)` direct-initialization declaration.
5. Evaluation/copy/move of construction expressions follow 03/07/08/13; no implicit boxing is allowed (a struct cannot convert to an interface).

---

## 9. Interactions

- **07/08/13**: construction/copy/move/drop, class handle/RC, `new`, lifetime.
- **03-aggregate.md**: variant construction/alternative patterns/layout.
- **09**: `is`/`as`/`I`.
- **10**: generic calls/construction inference/predicates.
- **05**: statements, `if` expression positions/divergence rules (S05.1.R04/R05, S05.2.R01), `?` early return, assignment/increment.
- **06**: functions/methods/function values/lambda/delegate.
- **14**: exceptions/`Exception`/`Result`/`?`/throw/catch.
- **16**: `para`/`para for` expressions (the value is taken from the last value statement, S05.1.R04); `?` is prohibited in sections.
- **17**: `sizeof`/`offsetof`/C ABI layout; `extern` calls.

---

## 10. Open questions

1. The full set of `match` expressions and variant patterns (03-aggregate.md/05); constant patterns see 08.
2. Interaction of `sizeof(expr)` with overloading/constant expressions; currently in the unevaluated C++ style.
3. The subset of expressions allowed in f-string interpolation (already limited in 01, refined in 04/06).
4. Legality/diagnostic details of `move` in complex expressions (07/08/13/05).
