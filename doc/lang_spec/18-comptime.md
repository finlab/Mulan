# 18 Comptime

Status: draft (`#if`/`#error`/`#warning`/`#hint`/`#assert`, target constants, user define table)
Depends: 00 Scope, 01 Lexical, 02 Types, 03 Aggregate, 07 Struct & value, 08 Class, 09 Interfaces, 10 Generics, 13 Memory, 15 Modules, 16 Concurrency
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S18.1.R01 ...

> This chapter defines the `#if` / `#error` / `#warning` / `#hint` / `#assert` compile-time directives, directive positions and splicing, condition evaluation, target/build constants, the user define table, and the 0.1 contract for the `std.comptime` / `std.mem` / `std.atomic` builtin families.
> For target CLI see S18.5.R11; the compiler manual only refines default value derivation and diagnostic text.

---

## 1. Scope

This chapter specifies:

- the lexing, syntax, and positions of `#if` / `#elif` / `#else` / `#error` / `#warning` / `#hint` / `#assert`;
- splicing of the selected branch and handling of dead branches;
- the types of conditions, allowed expressions, and their text-order visibility;
- direct evaluation of `sizeof` / `alignof` / `offsetof` in conditions;
- conditional declarations, statements, enum variants, complete `match` arms, and evidence declarations (in 0.1, `#if` is only allowed as line-start directives; expression positions are not supported; visibility modifiers, parameters/signatures, generic parameters, conformance lists, and type positions MUST NOT be conditionalized);
- target / build constants (names, types, runtime visibility);
- the user define table and the three query functions of `std.comptime`;
- compile-time string literal constants and comparison in `#if`;
- the 0.1 contract for the `std.comptime` / `std.mem` / `std.atomic` builtin families;
- interactions with `use` / visibility / evidence in chapter 15.

This chapter does not specify:

- macros, textual substitution, `#include`, `#define`, `#pragma`, `#pack`, `#line`, `#region`;
- user comptime functions / general `constexpr`;
- specific compiler-internal safety switch options, cross-linker/toolchain options (compiler manual);
- other unlisted builtins (follow-up proposals);
- configuration serialization under precompiled modules.

---

## 2. Terminology

| Term | Meaning |
|---|---|
| directive | a compile-time directive starting with `#` at the start of a line |
| arm | one branch of `#if` / `#elif` / `#else` |
| dead arm | an unselected branch |
| splice | elements of the selected arm merged in place into the enclosing syntactic position |
| build config constant | a compile-time constant provided by the compiler according to the target/CLI (target/build constant) |
| define table | the string table of name=value entries passed via CLI `--define` |
| string literal constant | a UTF-8 text value in a constant expression; not a runtime `String` |
| builtin constant | a `builtin const` in `std.comptime` bound by the compiler |
| compile-time evaluable type | a type whose layout/instantiation can be completed at directive evaluation time |
| text-order visibility | a condition can only see declarations/`use` that precede it in text order |

---

## 3. Lexical and syntax

### S18.3.R01 Directive marker

1. `#` can start a directive only at **the start of a line** (the first non-whitespace character).
2. A `#` occurring mid-line is not a directive; inside an expression it is an error.
3. `#` MUST NOT appear inside string / character literals / comments as a directive; a `#` in these positions is ordinary content.
4. Directives produce no runtime tokens; the directives themselves disappear before semantic analysis.

### S18.3.R02 `#if` form

1. Form:

   ```text
   #if <const-bool-expr> { ... }
   #elif <const-bool-expr> { ... }
   #else { ... }
   ```

2. Each arm is delimited by braces; **`#endif` is not needed**; `#elif` / `#else` appear at the start of the line following the previous arm's `}` (`#` MUST be the first non-whitespace character of that line).
3. There may be any number of `#elif` arms and at most one `#else`, which MUST be last.
4. Nested `#if` is allowed; a nested `#if` inside a dead arm is not evaluated (S18.4.R05).
5. Empty arms are allowed; selecting an empty arm is equivalent to splicing no elements at that position (exception: the `match` arm list position MUST contain at least one complete arm, see S18.4.R02.8).
6. Braces only delimit boundaries and **do not create a scope** (S18.4.R04).

### S18.3.R03 `#error`
1. Form: `#error "message"`; a `;` after the string is optional.
2. When selected, compilation fails with that message; inside a dead arm it does not trigger.
3. `#error` MAY appear in any complete-element position where directives are allowed.

### S18.3.R04 `#warning` / `#hint`

1. Form: `#warning "message"` / `#hint "message"`; a `;` after the string is optional.
2. Only the selected arm produces diagnostics:
   - `#warning`: warning, compilation continues; it MAY be suppressed by compiler options or promoted to an error, but the language provides no source-level suppression;
   - `#hint`: note/info, does not increment the warning count and does not affect the exit code; for display by IDEs/tooling.
3. The message MUST be an ordinary string literal (the string literal constants of 02 S02.5.R06 are not used as message expressions); no formatting/macro expansion/splicing.
4. MAY appear in any position where complete elements/directives are allowed; does not trigger inside a dead arm.
5. Produces no runtime tokens, symbols, or branches; like `#if`, it disappears before semantic analysis.

### S18.3.R05 `#assert`
1. Form:

   ```text
   #assert <const-bool-expr> [ : "message" ] ;
   ```

   Both the message and the trailing `;` are optional; when a message is present it is separated by `:`.
2. `const-bool-expr` MUST be foldable to `bool` at directive evaluation time; it may contain `sizeof`/`alignof`/`offsetof`, target constants, define queries, manifest constants, const generic values.
3. Condition false → compilation fails, using the given message or a default message; true → produces no code/symbols.
4. Evaluated only in the selected arm; does not trigger inside a dead arm.
5. MAY appear in any position where complete elements/directives are allowed; does not enter the runtime; unlike `#error`, `#assert` automatically reports the condition text, while `#error` is an explicit failure.
6. No `#else` form of `#assert` is provided; use `#if` when branching is needed.

### S18.3.R06 `unit` declaration
1. A `unit` declaration MUST NOT be wrapped or conditionalized by `#if`; unit identity cannot vary with configuration.
2. `use` MAY appear inside an arm; only the selected `use` exists (S18.4.R04).

### S18.3.R07 Arm content
1. Elements inside an arm MUST be **complete syntactic elements allowed at that position** (declarations, statements, enum variants, complete `match` arms, `use`, `extend`/evidence, etc.); visibility modifiers, parameters/signatures, generic parameter lists, conformance lists, and type positions MUST NOT be conditionalized (S18.4.R02.5–7).
2. The cardinality of an arm MUST match the position: where one element is expected, each arm MUST have exactly one; a list position may have multiple/empty.
3. A complete syntactic element MUST NOT be split across arms or outside arms (e.g. conditionalizing only an operator, the `*` in `T*`, or part of an identifier).

---

## 4. Positions and splicing

### S18.4.R01 Allowed position set

`#if` may appear only in the following **declaration/statement/enum/`match` arm list** complete-element positions; each arm is parsed according to the syntactic category of that position; elements of the selected arm are spliced at that position. Visibility modifiers, parameters/signatures, generic parameter lists, conformance lists, and type positions are not among the allowed positions (S18.4.R02.5–7 is authoritative); for forbidden positions see S18.4.R02.

| Category | Examples |
|---|---|
| Declaration/item sequence | unit top level, struct/class/interface/extension body, fields, methods, const, default methods, `use`, `extend`/evidence |
| Statement/block | function bodies, blocks of `if`/`for`/`match` arms |
| Enum | enum variant lists |
| `match` arm list | inside `match`'s `{ ... }`; `#if` is at an arm boundary and wraps **one or more complete arms** (`pattern [if guard] : arm_body`) |

### S18.4.R02 Forbidden positions

1. `#` MUST NOT be treated as a directive inside tokens / string / character literals / comments.
2. A single syntactic element (an operator, part of a type, part of an identifier, a single token) MUST NOT be split.
3. A `unit` declaration MUST NOT be conditionalized (S18.3.R06).
4. `#` MUST appear at the start of a line (the first non-whitespace character); 0.1 does not support expression positions or mid-line `#if`.
5. **A visibility modifier itself MUST NOT be conditionalized, nor may a modifier be separated from its declaration**: `public`/`internal`/`private` MUST stay with the complete declaration; each arm writes the complete declaration (each with its own visibility); writing `public #if ...` or placing the modifier alone inside an arm is forbidden.
6. **Parameters/signatures MUST NOT be conditionalized**: function parameter lists, generic parameter lists, conformance lists (the interface list after `:`).
7. **Type positions MUST NOT be conditionalized**: field types, parameter/return types, interface inheritance lists, generic arguments, array element types, `I` targets, etc.
8. **A `#if` in a `match` arm list MUST wrap complete arms**: `#if`/`#elif`/`#else` may appear only at arm-list boundaries of `match { ... }`, and each selected arm MUST contain one or more complete arms; patterns, guards, colons, or arm bodies MUST NOT be wrapped or split; an empty selected arm in the match arm list position is a compile error. Inside a guard expression or an arm body, rule 4 (expression positions not supported) and the statement-position rules still apply.

### S18.4.R03 Selection and splicing
1. The first `#elif` arm that holds from top to bottom takes effect; if none holds and there is no `#else` → the position is empty.
2. Elements of the selected arm are **spliced in place** into the enclosing sequence; no block scope is created.
3. Splicing occurs before normal name resolution/type checking; directive nodes do not enter subsequent semantic analysis.

### S18.4.R04 Dead arms
1. A dead arm MUST be **syntax checked**; no semantic checks.
2. A nested `#if` inside a dead arm is not evaluated.
3. Declarations/`use`/manifest constants/evidence inside a dead arm do not exist and do not enter any visibility set.
4. `#error` / `#warning` / `#hint` / `#assert` inside a dead arm do not trigger.

### S18.4.R05 Effects of conditional semantics
1. Declarations, fields, methods, default methods, enum variants, statements, and complete `match` arms may be conditionalized; conditionalized `extend D with I;`/evidence takes effect through arms at the declaration position. Selected arms in a `match` arm list are spliced in their original order; unselected arms do not exist.
2. Conditionalizing conformance/evidence declarations changes `T: I`, `I` conversion, and evidence; only the selected arm is kept (still subject to the orphan rules and sealed constraints of chapter 12).
3. Generic parameter lists/parameter lists/type positions MUST NOT be conditionalized (S18.4.R02), so type arity/identity does not change with `#if`.
4. Conditionalized enum variants compute implicit values according to the order of the selected arms; consistency across configurations is not promised (explicit values are recommended).
5. The public surface of the same unit is not required to be consistent across configurations; cross-configuration consistency may be checked by external tools, but it is not a language obligation and not part of the 0.1 CLI. For unit evaluation determinism and cache keys under the same compilation configuration, see 15 S15.3.R08.

### S18.4.R06 `use` / declarations / evidence
1. A selected `use` takes effect from that position onward; a dead arm's `use` does not exist.
2. A selected declaration/manifest constant is visible by the ordinary rules; a dead arm's does not exist.
3. A selected public declaration/evidence enters the public surface; cross-configuration consistency is not required.
4. Conditionalized `use` is a direct consequence of the text-order exception in chapter 11 (S18.5.R03).

---

## 5. Conditions

### S18.5.R01 Condition types

1. A condition MUST be a compile-time `bool`.
2. A non-`bool` (including integer truthiness, runtime values, or a string literal constant itself) is a compile error and MUST NOT be silently treated as false.
3. The result of a string comparison (S18.5.R09) is `bool` and MAY be used as a condition.

### S18.5.R02 Allowed condition expressions

Conditions use the constant expressions of 02 S02.5.R07 and may contain:

- target / build constants (S18.5.R07);
- manifest constants;
- payload-less enum variant references `E.V`;
- the compile-time predicates of chapter 10 (`copyable(T)` / `is_pod(T)` etc.; they are atoms, not runtime function calls);
- string literal constants (S18.5.R09);
- literals;
- `sizeof` / `alignof` / `offsetof`;
- `is_defined` / `get_define_int` / `get_define_string` (S18.5.R08/R14; `get_define_string` may only be a string comparison operand);
- unary `-` / `not`;
- `+ - * / %`, comparisons, `and` / `or`;
- string comparisons `== != < <= > >=`;
- `as` conversions;
- parentheses.

### S18.5.R03 Text-order visibility
1. A condition may only reference manifest constants, `use`, and type declarations that **precede it in text order**; later declarations are not visible.
2. `use std.comptime;` MUST appear before the first `#if` that uses a target constant, target enum, or define query; otherwise those names are not visible.
3. A conditionalized `use`/declaration exists only inside the selected arm and is visible from that position onward.
4. Normal name resolution/type checking still follows the set semantics of chapter 11; text order only constrains `#if` conditions and conditionalized `use`.
5. `#if` inside function bodies/type bodies also follows text order; a later constant is a forward-reference error.
6. define values come from the compiler CLI and do not participate in text order; however, the function names that read them still require `use std.comptime`.
7. Unit-qualified references in conditions (constants, types inside `sizeof`/`alignof`/`offsetof`/type predicates) resolve by the strict unique definition of 15 S15.3.R03: candidates are the selected `use` preceding the condition in text order (including the implicit prelude) and the `use ... as` aliases they bind; suffix/alias ambiguity or a target unit that was not directly `use`d is a compile error.

### S18.5.R04 Direct `sizeof` / `alignof` / `offsetof`

1. Conditions may directly evaluate `sizeof` / `alignof` / `offsetof`.
2. The type being evaluated must be declared before it in text order and be compile-time evaluable: its own `#if` has been resolved/branch-selected, and its layout/instantiation can be completed at directive evaluation time. Evaluable types include struct/union/enum/variant, `Elements<T>`, delegates and function pointers, pointers/arrays, and their qualified forms.
3. Generic instances (e.g. `sizeof(Box<int>)`, or `sizeof(Box<long, 3>)` with const value arguments) may be evaluated provided the template is already declared and its instantiation does not depend on unselected branches/later declarations or generic parameters.
4. A type currently being defined, a type depending on the current condition, or a layout cycle → compile error.
5. Generic/anonymous union instantiations triggered by a probe count toward forward/cycle detection per S18.6.R02.2: only allowed when the template is already declared and the instantiation does not depend on unselected branches/later declarations or generic parameters; otherwise it is a forward/cycle error. Positive example: `#if sizeof(Anon<int>) == 16 { ... }`, where `Anon` was declared before in text order and its members do not depend on that condition.

### S18.5.R05 Forbidden items — conditions MUST NOT reference:

- runtime values/runtime function calls/`new`/indexing/field access;
- user functions, const functions, macros; only the builtin comptime functions of S18.5.R10 may be called in constant expressions; the compile-time predicates of chapter 10 are atoms, not function calls;
- generic type parameters or const value parameters (`T`, `N: isize`);
- later declarations or declarations inside a dead arm;
- any state that would affect its own evaluation.

String literal constants MUST NOT participate in arithmetic, splicing, indexing, `.length()`, or other methods; `get_define_string` may only be an operand of a string comparison and cannot be a condition by itself. The `name` argument of define MUST be a string literal.

### S18.5.R06 Forward references and cycles

1. A condition depending on a later declaration → forward-reference error.
2. A layout/instantiation that a condition depends on and that in turn depends on that condition → cycle error.
3. The diagnostic MUST point out the dependency chain.

### S18.5.R07 target / build constants
1. The compiler provides the following **builtin constants**; they are compile-time constants declared by `std.comptime` and visible only after `use std.comptime`:

   | Name | Type |
   |---|---|
   | `target_os` | `TargetOS` |
   | `target_arch` | `TargetArch` |
   | `target_abi` | `TargetABI` |
   | `target_pointer_bits` | `isize` |
   | `target_endianness` | `Endianness` |
   | `is_debug_build` | `bool` |
   | `is_single_threaded` | `bool` |

2. Enums:

   ```mu
   public enum TargetOS     { Windows, Linux, MacOS }
   public enum TargetArch   { X86_64, AArch64 }
   public enum TargetABI    { MSVC, UCRT, GNU, Musl, None }
   public enum Endianness   { Little, Big }
   ```

   These target enums are all **payload-less enums**; declaration/member rules are defined by the enum chapter; this section only fixes the members and spellings. Enum values do not promise numeric values/ABI.

3. They are compile-time constants: no storage, not addressable, do not enter layout/ABI; references in runtime expressions fold to values.
4. `target_os` / `target_arch` / `target_abi` / `target_pointer_bits` / `target_endianness` are determined by the compiler according to `--target` (S18.5.R11); internally they are split into independent enums, with no merged platform enum. `--os` / `--platform` are not a 0.1 interface.
5. An unknown target os/arch/abi is a compile error and MUST list the supported values; no member such as `TargetOS.Unknown` is provided. `TargetABI.None` means "no ABI", not unknown.
6. `is_debug_build` / `is_single_threaded` are determined by the build mode; `--debug` sets `is_debug_build = true`, while `-g` only requests debug information and does not change `is_debug_build`. `is_debug_build` does not change safe semantics; it is only used for lowering/logging/debug paths of `std.debug.debug_assert*`; debug-only checks MUST NOT be the only guarantee of memory safety; `is_single_threaded` is a whole-program promise, and when set, the thread/para-related APIs of chapter 16 are compile errors (S16.1.R04).
7. Safety-related switches such as `bounds` / `null_check` are compiler build options/unchecked profile, not a language-visible build config, and not a language directive; the safe contract assumes all checks enabled (00 S00.2.R05.2, safety.md SS.1.R03).
8. `--dump-config` MUST output these constants in the following format; the same target flags MUST reproduce the same values:

   ```text
   target_os = TargetOS.Windows
   target_arch = TargetArch.X86_64
   target_abi = TargetABI.UCRT
   target_pointer_bits = 64
   target_endianness = Endianness.Little
   is_debug_build = false
   is_single_threaded = false
   ```

9. `--define` MUST NOT override these constants; use target options for the target and the corresponding options for build mode. define names and target/build constant names are different namespaces; `--define target_os=...` does not change `target_os`, and the compiler SHOULD reject defines with the same name as a target/build constant to avoid confusion.

### S18.5.R08 User define table
1. The compiler may receive user defines from the CLI: `--define name=value`. Values are stored as strings; `--define name` is equivalent to `name=1`; an empty string value uses `--define name=`.
2. Define names are case-sensitive and MUST match `[A-Za-z_][A-Za-z0-9_.-]*`; values MUST be valid UTF-8 and MUST NOT contain NUL/newline; a define name appearing twice is a compile error (even if the values are identical).
3. `std.comptime` provides three builtin comptime functions:

   ```mu
   public builtin bool   is_defined(String name);
   public builtin long   get_define_int(String name);
   public builtin String get_define_string(String name);
   ```
4. `name` MUST be a string literal. `is_defined` returns whether it was passed; `get_define_int` parses as `long`, absent → 0, present but not a valid long → compile error; `get_define_string` returns the original string, absent → `""`. `get_define_int` accepts only complete integer literals (optional `+`/`-`, decimal/`0x`/`0b`, checked against the `long` range); leading/trailing whitespace, floats, boolean words, octal, or any other extra characters are compile errors.
5. All three functions are available in `#if` and at run time; run-time references fold to values, and there is no runtime define table. `get_define_string` can only be an operand of string comparison in `#if` (S18.5.R09); at run time it returns `String`.
6. `--dump-config` outputs all defines in the format `define.<name> = "<escaped value>"` (see S18.5.R07.8 and S18.5.R11.7/8); no entry file is needed. The same set of `--define` options MUST reproduce the same values.
7. 0.1 provides no user comptime functions, macros, `#define`, or source-level define declarations; CLI defines are the only general input channel.

### S18.5.R09 String literal constants and comparison

1. In `#if` conditions, ordinary / raw / block `String` literals and the result of `get_define_string(...)` are treated as **string literal constants** (02 S02.5.R06): a UTF-8 byte sequence, not a runtime `String`.
2. `==` / `!=` compare byte equality; `<` / `<=` / `>` / `>=` compare in UTF-8 byte lexicographic order; comparison is case-sensitive and performs no Unicode normalization.
3. The result of a string comparison is `bool`, usable as a condition or combined with `and` / `or`; all operands MUST be string literal constants.
4. `get_define_string` cannot stand alone as an `#if` condition; it MUST appear in the comparisons above.
5. String literal constants MUST NOT participate in arithmetic, concatenation, indexing, `.length()`, or other methods; nor can they be array lengths or const generic values.
6. String comparison **does not interpret versions/numbers**; version checks use numeric defines / components (Rationale).
7. At run time: `get_define_string` returns `String`; ordinary string literals are still `String`; no `String` object is constructed at compile time.

### S18.5.R10 The `builtin` declaration family (0.1 contract)

1. `std.comptime` is an ordinary unit provided by the toolchain; its public names become visible only after `use std.comptime;`. It contains:
   - `TargetOS` / `TargetArch` / `TargetABI` / `Endianness`;
   - `target_os` / `target_arch` / `target_abi` / `target_pointer_bits` / `target_endianness` / `is_debug_build` / `is_single_threaded`;
   - `is_defined` / `get_define_int` / `get_define_string`.
2. `std.mem` provides the public builtins of the memory family (semantics in 13 S13.3, S13.3.R04):
   - `mu_alloc` / `mu_realloc` / `mu_free` / `alloc_aligned` / `free_aligned` (unsafe);
   - `construct_at<T>(T*[, move T])` / `destroy_at<T>(T*)` (unsafe; `T` is restricted to value types, class handles are not supported);
   - `take` / `replace` are ordinary library functions of `std.mem` (implemented with `move`), not builtins; they are safe when the moved-from rules are satisfied.
3. `std.atomic` provides the public builtins of the atomic family (semantics in 16 S16.1.R05):
   - `MemoryOrder` is a public enum;
   - `atomic_load` / `atomic_store` / `atomic_fetch_add` / `atomic_fetch_sub` / `atomic_compare_exchange` / `atomic_compare_exchange_weak` / `atomic_fence`, all unsafe;
   - `T` is restricted to 1/2/4/8-byte integers / raw pointers and requires natural alignment; non-atomic memory or unaligned access is UB (ub.md UB-08);
   - `Atomic<T>` is a library type of `std.atomic`; `SpinLock` / `Mutex` / `Condvar` and the like are library types of `std.sync`; none of these are builtins.
4. `builtin` itself does not imply unsafe; each builtin declaration/function is annotated with safety requirements according to its purpose:
   - `sizeof` / `alignof` / `offsetof` and `std.comptime` queries are safe;
   - `mu_*` / `construct_at` / `destroy_at` and `std.atomic` atomic primitives are unsafe;
   - Methods of `Atomic<T>` / `SpinLock` are safe (the type guarantees address/alignment/no movement), but memory ordering remains the caller's responsibility;
   - Subsequent builtins may be safe or unsafe.
5. `builtin` signatures are defined per family:
   - `std.comptime`: scalar/bool/enum; the `String` parameter/return values of `is_defined` / `get_define_int` / `get_define_string` are a narrow 0.1 exception;
   - `std.mem`: pointer/generic/move signatures are allowed, all unsafe;
   - `std.atomic`: `ref`/generic/integer/pointer signatures are allowed, atomic primitives are unsafe;
   - Other families are defined by subsequent proposals.
6. In 0.1, only toolchain-provided `std.*` units may declare `builtin`; user code MUST NOT declare `builtin`.
7. The same builtin name can be declared only once; the type/signature MUST match the compiler table; unknown names or mismatches are compile errors.
8. Builtin declarations produce no symbol, ABI, storage, or address; references fold. Preconditions of unsafe builtins remain the caller's responsibility.
9. This chapter defines the 0.1 builtin family contracts for `std.comptime` / `std.mem` / `std.atomic`; other families MUST be added as subsequent proposals.

### S18.5.R11 target CLI and `--dump-config`
1. 0.1 has only one target selector: `--target <os[-arch[-abi]]>`. `--os` and `--platform` are not 0.1 interfaces.
2. The `--target` value is separated by `-`: `os` is required (`windows` / `linux` / `macos`), while `arch` (`x86_64` / `aarch64`) and `abi` (`msvc` / `ucrt` / `gnu` / `musl` / `none`) are optional; `abi` can only follow `arch` (i.e. only `os` or `os-arch`). The CLI is always lowercase, mapping to `TargetOS` / `TargetArch` / `TargetABI` members.
3. When `arch` / `abi` are omitted, the compiler derives them from the host/default target; the derived result MUST lie within the supported set. When `--target` is not provided, the host target is used. Specific default derivations are listed in the compiler manual.
4. `--target` selects both the platform unit set and the code generation target; platform configuration decomposition is in `design_spec/target-info.md`. Cross-compilation linker/toolchain options are defined by the compiler manual.
5. An unknown/unsupported os/arch/abi or combination is a compile error and MUST list the supported values; it MUST NOT silently fall back.
6. `--debug` sets `is_debug_build = true`; `-g` only requests debug information and does not change `is_debug_build`. `--single-thread` sets `is_single_threaded = true`.
7. `--dump-config` accepts the same `--target` / `--debug` / `--single-thread` / `--define` options as a build; it requires no entry file and outputs one configuration at a time.
8. `--dump-config` first outputs the 7 target/build constants per S18.5.R07.8, then outputs `define.<name> = "<escaped value>"` sorted by define name; internal safety switches are not output. The same set of options MUST reproduce the same output byte for byte.
9. `--configs=all` is not a 0.1 interface; cross-configuration tool checks are defined later.
10. Safety switches such as `bounds` / `null_check` are compiler build configuration (e.g. `--bounds=off` / `--null=off` / `--overflow=off`), not language directives or language-visible constants; language code cannot observe or control them, default builds always enable safe checking, and builds with checks disabled are outside the safe guarantee (00 S00.2.R05.2, safety.md SS.1.R03).

---

### S18.5.R12 `std.debug.assert*` builtin contract

1. `std.debug` provides two compiler-recognized builtins:

   ```mu
   public builtin void assert(bool condition, String message = "");
   public builtin void debug_assert(bool condition, String message = "");
   ```

   The signature/default MUST match exactly; users cannot declare a same-named builtin or function value in their own unit.

2. `assert`:
   - always evaluates condition;
   - false → constructs `AssertionException` and throws it (`Exception`);
   - message omitted/empty string → default `assertion failed at <file>:<line>:<column>`;
   - message non-empty → location first, user message appended as `: <message>`;
   - source is always the call-site `SourceLocation`;
   - unaffected by debug/release; the success path constructs no string/exception.

3. `debug_assert`:
   - when `is_debug_build = true`, behaves like assert, but the default prefix is `debug assertion failed`;
   - in release, **the call, arguments, and default message are not evaluated at all**, producing no call/check/diagnostic;
   - argument side effects are the user's responsibility: the compiler performs no purity/side-effect check and emits no error;
   - cannot serve as a guarantee for memory safety/unsafe preconditions.

4. `SourceLocation`:
   - `file` is the logical unit path (default stable relative path, separator `/`);
   - `line` is 1-based;
   - `column` is a 1-based UTF-8 byte column;
   - points to the call site, not the builtin implementation/inlining point;
   - condition expression text is optional: when the compiler retains the source span it may be appended after the location; not guaranteed in all builds.

5. `AssertionException` is provided by `std.debug` and implements `Exception`; `message` holds the full display text, `source` holds the structured location; a failure can be caught by `catch (Exception)` and does not abort.

6. A failure of `assert`/`debug_assert` in `noexcept`/a destructor → terminate; at an `extern`/`export` C ABI boundary it MUST be caught/translated or terminate; exceptions MUST NOT cross the C ABI.

7. `assert`/`debug_assert` are for run time only; `#assert` remains a compile-time directive (S18.3.R05); the two are not the same mechanism.


## 6. Evaluation

### S18.6.R01 Order

1. The parser only parses and collects all arms (including dead arms) and performs full syntax checking.
2. Directives are evaluated in textual order before full name resolution/type checking; the restricted type resolution/layout/constant evaluation needed to evaluate conditions is performed on demand (S18.6.R02). Selected arms are spliced and directive nodes disappear.
3. `#elif` at the same position is evaluated in order; after the first true, subsequent conditions are no longer evaluated.
4. Target constants are determined by compile options at the start of compilation; the define table is collected once by the CLI; duplicate/illegal defines are reported before evaluation.
5. Builtin comptime calls (`is_defined` / `get_define_int` / `get_define_string`) MUST fold; failure to fold (name not a literal, illegal value) is a compile error.

### S18.6.R02 Layout/instantiation

1. When a condition needs a type layout, it is parsed/computed on demand; the type MUST already be declared and compile-time evaluable.
2. Generic instances are instantiated on demand; directives/constants triggered by instantiation obey the same textual-order/cycle rules.
3. Any cycle/forward dependency is a compile error.

### S18.6.R03 Diagnostic directives
1. `#error` / `#assert` (false) only fail compilation when selected; ignored in dead arms.
2. `#warning` only produces a warning when selected; `#hint` only produces a note/info when selected; ignored in dead arms.
3. Syntax errors in dead arms are still reported (S18.4.R04).
4. Suppression/upgrade of `#warning` is a compiler option and does not change language semantics; `#hint` does not change the compilation result.

### S18.6.R04 Runtime trace
1. After directive selection, no runtime representation, branch, or symbol remains.
2. Declarations/symbols/evidence of dead arms do not enter the IR, public surface, or export surface.
3. Target/builtin constants, define queries, and string comparisons produce no table lookup/branch at run time; references fold to values.
4. `get_define_string` materializes as `String` at run time; no `String` object is constructed at compile time (02 S02.5.R09, 13 S13.4.R03).
5. Defines produce no runtime storage or symbol.

### S18.6.R05 Interaction with evidence
1. Conformance/extension evidence of a selected arm takes effect per 11 visibility; evidence of dead arms does not exist.
2. Conditional conformance retains only the selected arm; `T: I` can differ across configurations.

---

## 7. Interactions

- **00 Scope**: `#if` is an explicit exception to import order/initialization; safety switches are internalized; the compiler passes in deterministic external information (S00.2.R05/R10).
- **01 Lexical**: `#` line-start rule; `#` is not an expression operator; the runtime type of a string literal is `String`, while in constant contexts it is a string literal constant.
- **02 Types**: Conditions use constant expressions (S02.5.R07); enum variants/string literal constants/builtin calls; `sizeof`/`alignof`/`offsetof` return `isize`.
- **07/08/13 Memory**: Run-time `String` materialization of `get_define_string` and copy/release rules (S13.4.R03); `std.mem`'s `mu_*` allocator family, `construct_at` / `destroy_at`, and unsafe capability (S13.3).
- **09 Interfaces**: Conformance lists MUST NOT be conditional (S18.4.R02.6); evidence declarations such as `extend D with I;` may be conditional at the declaration site, and the selected arm determines the evidence.
- **10 Generics**: `#if` conditions MUST NOT reference type parameters/const value parameters; per-instantiation specialization is not possible; generic parameter lists/type positions MUST NOT be conditional (S18.4.R02.6/R02.7); using a numeric define as a const generic value requires `as isize`.
- **15 Modules**: `#if`/conditional `use` are textual-order exceptions; ordinary name resolution remains set semantics; the public surface may differ across configurations; `std.comptime` requires an explicit `use`, and defines are functions; only the `use` of a selected arm enters the initialization dependency, and declarations with runtime initializers MUST follow a selected `use` (15 S15.7).
- **16 Concurrency**: `is_single_threaded` is a whole-program promise; when set, thread/para APIs are compile errors (S16.1.R04); for `std.atomic` atomic primitives/Atomic<T> and `std.sync` SpinLock/platform synchronization objects see S16.1.R05.
- **17 FFI/ABI**: Platform-adapted `extern`/types/constants are usually placed in `#if`; target constants can be used to select an ABI; the C ABI rules are not changed.

---

## 8. Errors

The following MUST be reported as compile errors:

- Condition is not `bool` or contains a runtime value/runtime function call;
- Using a target constant/target enum/define query without first `use std.comptime`;
- Condition references a generic type parameter/const value parameter;
- Forward reference/layout cycle/instantiation cycle;
- `#` not at line start or used as a directive inside an expression/string;
- Arm content is not a complete element at that position, or cardinality does not match;
- Conditional `unit` declaration;
- `#if`/`#elif`/`#else` structural error;
- Selected `#error` or `#assert` whose condition is false;
- `#assert` condition is not compile-time `bool`/cannot fold, or the message is not a string literal;
- `#warning`/`#hint` message is not a string literal;
- Syntax errors in dead arms (still MUST be reported);
- Unknown/unsupported `--target` os/arch/abi or combination, or use of `--os` / `--platform`, or `--define` overriding a target constant;
- Illegal define name, duplicate define, or define value that is not UTF-8/contains NUL/newline;
- The `name` of a define query is not a string literal;
- `get_define_int` evaluating a value that exists but is not a valid long;
- Comparing a string with a numeric/bool/enum value, strings participating in arithmetic/concatenation/indexing/methods, or `get_define_string` standing alone as a condition;
- User code declaring `builtin`, an unknown builtin name, or a builtin type/signature mismatch.

Semantic errors in dead arms are not reported; there is no directive trace at run time; this chapter introduces no UB.

---

## 9. Examples

> Examples uniformly use 0.1 names: `target_os` / `TargetOS.Windows` / `target_pointer_bits` / `is_debug_build`. `use std.comptime;` is required before use.

### 9.1 Platform adaptation

```mu
use std.comptime;

#if target_os == TargetOS.Windows {
    use platform.win32
    extern void* CreateFileW(const ushort* name, uint access, uint share,
                             void* sec, uint disp, uint flags, void* tmpl);
    type File = void*;
}
#elif target_os == TargetOS.Linux {
    use platform.posix
    extern int open(const char* path, int flags, ...);
    type File = int;
}
#else {
    #error "no file backend for this platform"
}
```

### 9.1a Diagnostic directives

```mu
#if target_os == TargetOS.Windows {
    #hint "using the Windows backend"
}
#else {
    #warning "this backend is untested on this target"
}

#assert sizeof(Header) == 16 : "Header layout changed";
#assert alignof(Header) == 8;
```

`#warning` produces a warning (can be suppressed/upgraded by compiler options), `#hint` is a note/info; neither affects the exit code. `#assert` fails compilation when its condition is false.

### 9.2 Expression position (not supported in 0.1)

In 0.1, `#if` MUST be a line-start directive; `#` in expression positions/within a line is not a directive and reports a compile error (S18.3.R01, S18.4.R02.4). When a value needs to be selected by configuration, conditionalize the whole declaration:
```mu
#if is_debug_build {
    int x = compute_debug();
}
#else {
    int x = compute();
}
```

### 9.3 Declaration/enum position (type/parameter/generic parameter/conformance positions forbidden)

Type positions, parameters/signatures, generic parameter lists, and conformance lists **MUST NOT** use `#if`; express differences as complete top-level/member declarations selected by arm:

```mu
#if target_pointer_bits == 64 {
    type word = long;
}
#else {
    type word = int;
}

struct S {
    int n;
#if is_debug_build { int debug_count; }
}

enum E {
    A,
#if is_debug_build { B }
#else { C }
}
```

`public`/`internal`/`private` MUST be written with the complete declaration inside each arm; modifiers MUST NOT be conditionalized separately or split apart (S18.4.R02.5).

### 9.3a Conditionalizing a `match` arm list

`#if` may appear at the arm-list boundary of `match { ... }`, but MUST wrap one or more complete arms; it MUST NOT split a pattern, guard, colon, or arm body:

```mu
match value {
#if feature_x {
    A: handle_a();
    B: handle_b();
}
#else {
    C: handle_c();
}
    else: handle_other();
}
```

### 9.6 Direct `sizeof`

```mu
struct Header { long a; long b; }

#if sizeof(Header) == 16 { ... }
#else { ... }
```

`Header` MUST be declared before the textual order and its layout MUST be evaluable.

### 9.7 User defines

```mu
use std.comptime;

#if is_defined("feature_x") {
    // ...
}

#if get_define_int("level") >= 2 {
    // ...
}

#if get_define_string("mode") == "fast" {
    // ...
}
```

Corresponding command line:

```text
muc build --target windows-x86_64-ucrt --define feature_x=1 --define level=3 --define mode=fast ...
```

### 9.8 Version checks

```mu
use std.comptime;

// The build system passes numeric components; do not compare versions by string order.
#if get_define_int("version_major") > 3
    or (get_define_int("version_major") == 3 and get_define_int("version_minor") >= 2)
{ ... }
```

`"3.12" >= "3.2"` is false under string order; version semantics are carried by numeric values/project encoding.

### 9.9 target CLI and `--dump-config`

```text
muc build --target windows-x86_64-ucrt --debug --define mode=fast app.mu
muc dump-config --target windows-x86_64-ucrt --debug --define mode=fast
```

- `--target` selects both the platform unit set and the target platform; `--os` / `--platform` are not 0.1 interfaces.
- `--debug` sets `is_debug_build = true`; `-g` only generates debug information and does not change it.
- `--dump-config` outputs one configuration at a time and needs no entry file.

---

## 10. Open questions (this chapter)

1. Default inference details when `arch` / `abi` is omitted (compiler manual), and the version policy for future growth of target enumeration members (impact on exhaustive `match`).
2. Future additions of builtins to `std.comptime` (CPU features, compiler version, etc.) and user comptime functions; 0.1 provides only the builtins listed in this chapter.
3. Implicit value rules for conditional enum variants (currently explicit values are recommended).
4. Details of textual order in function bodies/type bodies (whether later unit-level constants are allowed).
5. Instantiation order/caching details for direct `sizeof` of generic instances.
6. The form of future cross-configuration tool checks; define value escaping details.
7. Serialization of conditional public surface/evidence under precompiled modules.
8. Usage-scope policy for `#if` in the standard library (the old design restricted it to the adapt layer).
9. Diagnostic details and warning suppression/upgrade policy for `#error`/`#warning`/`#hint`/`#assert` at all complete-element positions.

---

## 11. Rationale

- **Directives are not a preprocessor**: no macros/text substitution/`#include`; they only select "whether code exists" and do not change token semantics.
- **Diagnostics are also directives**: `#error`/`#warning`/`#hint`/`#assert` take effect only in the selected arm, and dead arms do not trigger; `#warning` can be suppressed/upgraded by compiler options, `#hint` does not change the compilation result, and `#assert` automatically reports compile-time conditions.
- **Layout does not go through directives**: `packed`/`align(N)` are part of the type declaration (02 S02.6), and no `#pack` is provided; layout belongs to the public type contract, so stateful pragmas are not introduced.
- **Splicing does not create scopes**: the selected arm shares the same scope as the outer level, so declarations/variables across arms are naturally visible.
- **Dead arms are only syntax-checked**: this guarantees syntactic completeness while avoiding semantic errors/layout requirements in dead configurations.
- **Textual-order exception**: `#if` must be evaluated before name resolution/layout; it may only see `use`/constants that precede it in textual order, avoiding import cycles and configuration dependency graphs.
- **Direct `sizeof`**: allowed in constant expressions of the new spec; textual order + compile-time evaluable types guarantee bounded evaluation; forward/circular references report errors.
- **Only complete-element positions are allowed**: declarations, statements, enum variants, complete `match` arms, and evidence declarations can be conditional; signatures/types/parameters/generic parameters/conformance lists/visibility modifiers MUST NOT be conditional (S18.4.R02); expression positions are not supported; `#if` inside `match` must wrap one or more complete arms (S18.4.R02.8); only splitting tokens/syntactic elements is forbidden.
- **Cross-configuration public surface consistency is not required**: platform adaptation inherently trims APIs; consistency is a tool check, not a language obligation.
- **`#if` does not do per-instantiation specialization**: generic parameters/value parameters cannot enter conditions; logic that needs selection by type uses interface/`if`/constant static dispatch.
- **typed target constants + generic define table**: target/build facts use typed builtin constants (diagnosable, usable in `#if`, foldable at run time); arbitrary user/build-system information uses the `--define` string table, avoiding adding a language keyword/constant for every feature.
- **Explicit `use std.comptime`**: target constants and define queries are names of an ordinary unit; no implicit namespace is introduced, avoiding conflicts with this unit's constants/`use`.
- **Compile-time values visible at run time**: constants/define queries share names between `#if` and run time; they fold at run time and generate no lookup tables or extra storage.
- **String literal constants are not `String`**: `#if` only needs text comparison, not run-time RC/layout; they materialize as `String` only at run time, avoiding a compile-time dependency on the `String` representation.
- **String comparison is byte order**: `== != < <= > >=` follow UTF-8 byte order, are case-sensitive, and do not do locale/Unicode normalization; it is **not version/numeric comparison**. Version checks use numeric components or project encoding; the language does not build in version semantics.
- **No `version_at_least` builtin**: version format is a domain policy (semver/arbitrary segments/prerelease) and should not enter the language core; `#if` uses numeric defines and run time uses library parsing.
- **Safety switches internalized**: `bounds` / `null_check` etc. exist only as compiler implementation/unchecked profiles; language code cannot see or control them, and safe contracts assume all checks are on, avoiding "safe semantics depending on build switches".
- **Single `--target <os[-arch[-abi]]>`**: one entry point selects both the platform unit set and the target platform; `--os` / `--platform` are removed; internal target field decomposition is in `design_spec/target-info.md`.
- **`--debug` separated from `-g`**: `--debug` means a semantic debug build (`is_debug_build`), while `-g` only generates debug information; a release build with `-g` does not accidentally turn on assertions.
- **Define defaults/duplicate rules**: the default of `get_define_int`/`get_define_string` is 0/`""`; a bare define is `"1"`; duplicate defines report an error, avoiding silent overwrites and non-reproducible builds.
- **Builtins only in toolchain units**: 0.1 does not let users declare `builtin`; it is a compiler contract, not an extension point.
- **builtin ≠ unsafe**: `builtin` only means "the compiler provides the name"; safety requirements follow the declaration/function annotation; `std.mem`'s `mu_*`/`construct_at`/`destroy_at` are unsafe, while `sizeof`/`alignof`/`offsetof` and `std.comptime` queries are safe; future builtins may be safe or unsafe.
- **Allocator families independent**: `std.mem`'s `mu_*` and `cstd`'s C allocator are not guaranteed to share a heap, and cross-free is forbidden; the `mu_` prefix isolates Mulan primitives from C `malloc`/`free` (00 S00.2.R04, 07/08/13 S04.6).
