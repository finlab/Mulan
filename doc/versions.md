# Version history

`VERSION` is the single source of truth for both numbers:

- `version` — milestone version. `0.0.x` milestones do not promise compatibility; `0.1.0` is
  the first complete release.
- `build` — monotonic build counter. It increases when a relatively complete feature or
  logical task is completed and its tests pass. Single-point fixes, local refactors,
  comments, documentation, and configuration changes do not bump it, and a local build
  never does. Builds 308–693 used per-change increments; from build 694 onward the
  logical-task rule applies. One build entry may cover several commits.

Release builds additionally record the version, build ID, commit hash, timestamp, and build
configuration. Release artifacts are immutable.

## 0.0.2

Milestone version set at build 850 (2026-12-18); subsequent builds are recorded under this
section.

## 0.0.1

#### build 308 — 2026-11-29

Start of the 0.1 compiler rewrite.

- New `src/` tree: `base`, `config`, `source`, `diag`.
- `TargetInfo` with the supported Windows/Linux/macOS/freestanding x86_64/aarch64 matrix,
  C layout facts, LLVM data layout strings, EH/CRT/atomic/threading facts.
- Stable diagnostic IDs with text and JSON rendering.
- `muc --version`, `--list-targets`, `--dump-target [TRIPLE]`.
- C++ unit tests wired into CTest.

The phase 0 compiler (build 307) is preserved by the `draft-validation-b306` git tag and is no
longer built.

#### build 309 — 2026-11-29

Add the lexer and parser front end.

- `src/syntax/lex`: hard keywords and punctuators, nested block comments as trivia with
  `// SAFETY:` / `/// # Safety` detection, integer/float/char/string literals (including
  `c`/`b`/`r`/`f` prefixes, block and raw forms), escape validation, UTF-8 validation,
  CRLF/CR normalization, and lexical diagnostics with stable IDs.
- `src/syntax/ast`: source-shaped AST owned by an arena-backed `Program`.
- `src/syntax/parse`: recursive-descent parser for functions, parameters, blocks, local
  declarations, returns, and the full expression precedence table.
- `muc --dump-tokens FILE` and `muc --check FILE`.
- 26 new unit tests (60 total) and two CLI smoke tests.

Not yet supported: `if`/`while`/`for`/`match`/`try` statements, aggregate declarations,
generics, directives, and postfix `?` (ambiguous with `?:` until the errors chapter fixes
the disambiguation rule).

#### build 310 — 2026-11-29

Add the type table and typed HIR.

- `src/types`: canonical `TypeTable` with widths fixed by the language (`long`/`ulong` are
  64-bit regardless of C's `long`), `usize`/`isize` from `TargetInfo`, interned pointer and
  array types, implicit widening per S02.3.R07, and integer range checks.
- `src/hir`: arena-owned typed HIR with stable `HirId`s, a two-pass AST→HIR builder
  (declare functions, then bodies), literal context adaptation, explicit `HirConvert`
  widening, flat local scopes, direct calls, and diagnostics for unknown names/types,
  duplicates, argument counts, return mismatches, missing initializers, and unsupported
  constructs. HIR printer and verifier; verifier failures are internal compiler errors.
- `muc --dump-hir FILE` and `--verify-hir FILE`; `--check` now lowers to HIR and verifies.
- 16 new unit tests (76 total) and two CLI smoke tests.

Not yet lowered: fields/indexing, casts, strings, `if`/loops, aggregates, generics, and
postfix `?`.

#### build 311 — 2026-11-29

Add MIR: CFG lowering, printing, and verification.

- `src/mir`: `MirUnit` with functions, basic blocks, typed operands (place, constant, void
  call result), rvalues (use, unary, binary, cast), statements (assign, call), and
  terminators (goto, branch, return, unreachable).
- HIR→MIR lowering materializes temporaries, turns short-circuit `and`/`or` and `?:` into
  explicit CFG branches, gives calls a destination, and lowers implicit conversions to casts.
- MIR verifier: block/terminator completeness, place/local/type consistency, call
  signatures, return types, and definite initialization over the CFG (params start
  initialized; joins intersect predecessors).
- `muc --dump-mir FILE` and `--verify-mir FILE`; `--check` now runs through MIR verification.
- 11 new unit tests (87 total) and two CLI smoke tests.

Drop/guard/check/EH/unsafe statements are not represented yet; they arrive with the safety
passes.

#### build 312 — 2026-11-29

Add LLVM codegen and the `muc build` driver: the compiler now produces runnable programs for
the supported subset.

- `src/codegen`: MIR → LLVM IR with C by-value ABI, alloca-based locals, integer/float
  operations honoring signedness, comparisons, conversions, calls, and CFG terminators;
  object emission through the target machine.
- Codegen compares `TargetInfo.data_layout` with `TargetMachine::createDataLayout()` and fails
  on mismatch. The host `x86_64-pc-windows-msvc` layout is verified; the other triples' strings
  remain unverified until a target machine is exercised for them.
- `muc --dump-llvm FILE`; `muc build FILE [-o OUT] [--run] [--cc CC]` compiles, links through
  the host C compiler (`MUC_CC`, default `gcc`), and optionally runs the program, propagating
  its exit code.
- 4 new unit tests (91 total) and 2 new CLI tests (12 total), including build + run.
- CMake now requires LLVM >= 17 and a C compiler for linking; MSYS2 prefix probing prefers the
  toolchain that matches the C++ compiler.

Known limits: no optimization pipeline (O0 codegen only), no safety checks/drop/RC/EH yet,
C by-value ABI only, and no cross-target object emission.

#### build 313 — 2026-11-29

Add statement control flow and assignment.

- `if` / `else if` / `else` and `while` statements through every stage.
- Assignment statements, including compound operators (`+=`, `<<=`, ...); the HIR lowers a
  compound assignment to a read-op-write. Assignment targets are locals only for now.
- HIR rejects assignment to a const local, non-bool conditions, and functions with a path
  that falls off the end (conservative rule: a `return`, or an `if/else` whose branches both
  return).
- MIR lowers `if`/`while` to CFG joins and back edges. Definite initialization is a must
  analysis and now starts from the universal set, so loop headers converge correctly.
- 10 new unit tests (101 total) and 1 new CLI test (13 total).

#### build 314 — 2026-11-29

Add explicit `as` conversions.

- `TypeTable::explicitly_convertible`: any numeric↔numeric, pointer↔pointer,
  pointer↔integer, and null→pointer (S02.3.R07).
- HIR `HirCast`; MIR `CastRvalue` carries an `explicit_cast` flag so the verifier can
  distinguish `as` from sema-inserted widening.
- Codegen lowers integer truncation/extension, int↔float, fpext/fptrunc, ptrtoint/inttoptr.
- 5 new unit tests (106 total) and a build-run cast fixture (14 total).
- Open: float→int `as` must become `ArithmeticError` for NaN/out-of-range in safe code; codegen
  currently emits `fptosi/fptoui` directly.

#### build 315 — 2026-11-29

Add C-style `for` loops and `break`/`continue`.

- Parser: `for (init; cond; step) { ... }` with any header part optional, plus `break;` and
  `continue;`.
- HIR keeps `HirFor` intact so `continue` targets the step, not the condition; `break` and
  `continue` outside a loop are rejected.
- MIR lowers `for` to header/body/step/exit blocks and threads break/continue targets through a
  loop stack.
- 5 new unit tests (111 total) and a for/break/continue build-run fixture (15 CLI tests).

#### build 316 — 2026-11-29

Add static arrays, indexing, and always-on bounds checks (the first safety slice).

- Array literals as initializers; HIR places (a local plus index projections); element reads
  and writes. Index context accepts isize and narrower signed integers (S02.2.R04.2).
- MIR emits `CheckBounds` before every projected place use. Codegen lowers it to a signed
  range check that calls `abort()` on failure — a placeholder until the Error runtime lands.
- Codegen addresses places with GEP; array locals are LLVM arrays.
- 5 new unit tests (116 total) and an arrays build-run fixture (16 CLI tests).
- Not yet: array parameters/returns across the ABI, nested array literals, compound assignment
  to elements, for-in, and const arrays.

#### build 317 — 2026-11-29

Add the `sizeof(T)` / `alignof(T)` compile-time builtins.

- Accepted in expression position with a type operand; the result is an `isize` literal
  folded during HIR construction (S02.3.R09), so no MIR or codegen changes are needed.
- `sizeof(void)` / `alignof(void)` are rejected; array and pointer sizes follow the type table.
- 4 new unit tests (120 total) and a sizeof build-run fixture (17 CLI tests).
- Not yet: `sizeof expr`, `offsetof`, and `packed`/`align(N)` layout modifiers.

#### build 318 — 2026-11-29

Add pointers, unsafe blocks, SAFETY comments, and null checks (the safety slice).

- Address-of `&place` is safe pointer formation; deref `*p` requires an `unsafe` block and is
  rejected outside one.
- `unsafe { ... }` must be immediately preceded by a `// SAFETY:` comment (or `/// # Safety`);
  a missing comment is an error.
- MIR gains `AddressRvalue`, `CheckNull`, and deref place projections; codegen loads the
  pointer and lowers `CheckNull` to an aborting guard (placeholder until the Error runtime).
- 5 new unit tests (125 total) and two CLI tests (pointer build-run, null-deref abort).
- Not yet: pointer arithmetic, pointer indexing, assignment through `*p`, MIR `UnsafeOp`
  regions, and real `NullReferenceError` reporting.

#### build 319 — 2026-11-29

Add struct value types: declarations, fields, aggregate literals, field access, and
`sizeof`/`alignof`/`offsetof`.

- `TypeTable` registers named structs with C-style natural layout (field offsets, padded
  size, alignment); struct types lower to LLVM literal structs.
- HIR places gain field projections; aggregate initializers zero-fill omitted fields via a
  new `HirZero`; field reads and assignments go through places.
- MIR adds `Field` projections and `ZeroRvalue`; codegen uses struct GEP and null-value
  constants.
- Fix: internal front-end failures (HIR/MIR verifier) were printed but treated as success;
  they now fail the command. `MUC_DUMP_ON_FAIL=1` dumps MIR when verification fails.
- 6 new unit tests (131 total) and a struct build-run fixture (20 CLI tests).
- Not yet: struct methods/constructors/destructors, copy/drop hooks, `packed`/`align(N)`,
  generic structs, struct ABI across C, and `->` member access.

#### build 320 — 2026-11-29

Add payload-free `enum` types (S03.3).

- `enum E { A, B = 3, C }`: underlying `int`, implicit increments, explicit values, duplicate
  detection, and int32 range checking.
- `E.V` constants are typed enum literals; enums compare with their own type, participate in
  `as int`, and reject arithmetic with integers.
- `int as E` is accepted but not range-checked yet (the spec requires `TypeCastError`); it is
  recorded in the uncertainty log.
- `match` is not implemented yet.
- 5 new unit tests (136 total) and an enum build-run fixture (21 CLI tests).

#### build 321 — 2026-11-29

Add `match` statements over integer, bool, and enum constants.

- `match expr { pattern: { ... } ... }` with integer/bool/char literals, enum `E.V`
  constants, and `_`. The scrutinee is evaluated once into a hidden local, then desugared to
  an if-chain in HIR, so MIR/codegen need no new nodes.
- Enum matches are checked for exhaustiveness; non-enum scrutinees require `_`. Duplicate
  patterns and a non-final `_` are rejected. Exhaustive enum matches synthesize an
  `unreachable` else path.
- 6 new unit tests (142 total) and a match build-run fixture (22 CLI tests).
- Not yet: match expressions, guards, ranges, type/null patterns, and variant payloads.

#### build 322 — 2026-11-29

Add struct methods: `this`, implicit field access, and `p.method()` calls.

- Method declarations inside structs lower to unit functions whose first parameter is
  `this: T*`; `p.method(args)` passes `&p` and is dispatched statically.
- Inside methods, bare field names and `this.field` resolve through a deref+field place;
  assigning fields works the same way.
- Constructors and destructors are parsed far enough to report "not implemented yet".
- 6 new unit tests (147 total) and a method build-run fixture (23 CLI tests).
- Not yet: constructors/destructors, `const` method enforcement, visibility, method calls on
  non-place receivers, and `->` calls.

#### build 323 — 2026-11-29

Add struct constructors and positional aggregate construction.

- `Type(args...)` calls a user constructor when one is declared: the value is built in a
  zero-initialized temporary, `&temp` is passed as `this`, and the constructor body fills
  the fields. Without a constructor, `Type(args...)` is positional aggregate construction
  (missing fields zero-filled).
- HIR `HirConstruct`; MIR lowers it to a zeroed temp, an address operand, and a call.
- Duplicate constructors and argument-count mismatches are rejected.
- 4 new unit tests (151 total) and a constructor build-run fixture (24 CLI tests).
- Not yet: constructor overloads, destructors, and default member initializers.

#### build 324 — 2026-11-29

Add `for-in` over static arrays (by value).

- `for v in a { ... }`, `for i, v in a { ... }`, and an optional `step` stride; the loop
  variable and index are scoped to the body and may be reused by later loops.
- Desugared in HIR to a `HirFor` index loop, so `continue` targets the increment and MIR/
  codegen need no changes.
- Unsuffixed integer literals now adapt to the other operand's integer type in binary
  operators, so `i >= 3` works when `i: isize` (S01.4.R03).
- By-reference bindings (`for ref v in a`) are rejected with "not implemented yet".
- 4 new unit tests (155 total) and a for-in build-run fixture (25 CLI tests).

#### build 325 — 2026-11-29

Enforce `const` methods and support unqualified method calls on `this`.

- A `const` method may not write fields through `this` and may not call a non-const method on
  `this`; both are compile errors.
- `method(args)` inside a method resolves to the method on the current receiver instead of a
  free function.
- 1 new unit test (156 total).

#### build 326 — 2026-11-29

Enforce member visibility inside structs.

- `private:` / `public:` sections apply to the fields, methods, and constructors that follow
  them. Accessing a private field, method, or constructor from outside the owning type is an
  error, including aggregate initializers and positional construction.
- 2 new unit tests (158 total) and a visibility build-run fixture (26 CLI tests).
- Not yet: top-level/unit visibility and `private` access through other instances of the same
  type is intentionally allowed (member privacy is per type).

#### build 327 — 2026-11-29

Add pointer member access, pointer method calls, and pointer indexing.

- `p->field`, `p->method(args)`, and `p[i]` work through deref/pointer-index place
  projections; pointer indexing requires an `unsafe` block.
- Each pointer place use emits a null check; pointer indexing emits no bounds check (the
  caller vouches for it inside `unsafe`).
- The parser now recognizes known user type names, so `P* q` parses as a declaration while
  `a * b` stays a multiplication.
- 5 new unit tests (163 total) and a pointer-access build-run fixture (27 CLI tests).
- Not yet: pointer arithmetic and multi-level pointer dereference through projection chains.

#### build 328 — 2026-11-29

Add dereference assignment and multi-level pointer places.

- `*p = v`, `**pp = v`, and arbitrary deref chains are valid assignment targets inside
  `unsafe`; each deref emits a null check.
- 3 new unit tests (166 total) and a deref-assignment build-run fixture (28 CLI tests).
- Not yet: pointer arithmetic.

#### build 329 — 2026-11-29

Add pointer arithmetic.

- `p + n`, `n + p`, and `p - n` scale by the pointee size via GEP and require `unsafe`; the
  result keeps the pointer type.
- 3 new unit tests (169 total) and a pointer-arithmetic build-run fixture (29 CLI tests).
- Not yet: pointer difference (`p - q`) and comparisons beyond equality.

#### build 330 — 2026-11-29

Add comptime directives.

- `#if` / `#elif` / `#else` / `#endif` splice the token stream before parsing. Conditions are
  constant expressions over bool/int/string literals with arithmetic, comparisons, `and`/`or`/
  `not`, and parentheses.
- `#error`, `#warning`, `#hint`, and `#assert cond [: "message"]` report through the normal
  diagnostic sink from active regions only.
- 7 new unit tests (176 total) and a directives build-run fixture (30 CLI tests).
- Not yet: target/build/user-define query constants in conditions (`target.os`, `build.debug`,
  `std.comptime` predicates), and source maps for the spliced regions.

#### build 331 — 2026-11-29

Add the target/build comptime constants to directive conditions.

- `target_os`, `target_arch`, `target_abi`, `target_pointer_bits`, `target_endianness`,
  `is_debug_build`, and `is_single_threaded` evaluate from `TargetInfo`/`BuildConfig`
  (S18.5.R07); target enums compare as `TargetOS.Windows`, etc., and unknown members are
  rejected.
- 1 new unit test (177 total).
- Not yet: the `use std.comptime` visibility requirement, user defines
  (`is_defined`/`get_define_*`), and `--dump-config`.

#### build 332 — 2026-11-29

Add user defines and `--dump-config`.

- `--define NAME[=VALUE]` is accepted before the command, validates names, rejects reserved
  target/build names and duplicates, and feeds directive conditions.
- `#if` supports `is_defined("X")`, `get_define_int("X")` (missing → 0, invalid → error), and
  `get_define_string("X")` (missing → `""`), including string comparison.
- `--dump-config` prints the target/build constants and `define.NAME = "value"` lines.
- 1 new unit test (178 total) and two CLI tests (32 total).
- Not yet: the `use std.comptime` visibility requirement.

#### build 333 — 2026-11-29

Parse `unit`/`use` declarations and enforce `use std.comptime;` for comptime names.

- Top-level `unit name;` and `use a.b;` are parsed and recorded (multi-file resolution is not
  wired up yet).
- `#if` conditions may only use `target_*`, `is_*`, and the define queries after an active
  `use std.comptime;`; a later or inactive `use` does not count.
- 1 new unit test (179 total).

#### build 334 — 2026-11-29

Load multi-file unit graphs from `use` declarations.

- `use a.b;` maps to `a/b.mu`, searched relative to the using file and then the entry
  directory; the graph is loaded depth-first with canonical-path dedupe and cycle detection.
  `std.comptime` is builtin and has no file.
- Declarations from all units merge into one flat namespace; cross-unit visibility,
  duplicate-name rules, and unit identity are not enforced yet.
- 5 new unit tests (184 total) and a multi-file build-run fixture (33 CLI tests).

#### build 335 — 2026-11-29

Enforce cross-unit visibility and duplicate-name rules.

- Top-level declarations default to `internal`; `private` is unit-local; `public` behaves like
  internal inside the single library. A unit sees its own symbols plus the internal/public
  symbols of units it directly uses.
- Private types register under a mangled key, so same-named private types in different units
  coexist; duplicate internal/public names are errors.
- The loader records use edges and the HIR builder resolves functions/types through the
  per-unit visibility sets.
- 2 new unit tests (186 total) and a visibility build-run fixture (34 CLI tests).
- Not yet: transitive `use` closure, unit-name validation, and unit initialization order.

#### build 336 — 2026-11-29

Add C-compatible union types.

- `union U { int i; float f; }`: every member is at offset 0, `sizeof` is the largest member
  padded to the largest alignment; `sizeof`/`alignof`/`offsetof` work.
- A union initializer sets the first member and zeroes the rest. Reading a member whose type
  has invalid bit patterns (`bool`, enum, pointer, or aggregates containing them) requires
  `unsafe` (S03.4.R02); integers/floats/char/byte arrays are safe.
- Codegen represents unions as byte arrays and sets each local's alignment explicitly.
- 5 new unit tests (191 total) and a union build-run fixture (35 CLI tests).
- Not yet: `packed`/`align(N)` layout modifiers and union C-ABI conformance tests.

#### build 337 — 2026-11-29

Add runtime safety-failure hooks.

- Codegen emits `muc_rt_bounds_fail(index, length, file, line)` and
  `muc_rt_null_fail(file, line)` into the module; a failed check prints a source-located
  message (file:line plus index/length) and terminates instead of calling a bare `abort()`.
- `SourceManager` is passed into codegen for file/line resolution.
- 1 updated unit test (191 total). Termination remains: replacing it with Mulan
  `Error`/exception handling waits on the error model.

#### build 338 — 2026-11-29

Add `packed` / `align(N)` layout modifiers (S02.6).

- `packed`, `align(N)`, and `packed align(N)` on struct/union declarations: packed places
  fields at alignment 1 with no padding; `align(N)` overrides overall alignment and pads
  `sizeof` to a multiple of N. N must be a power of two up to 65536 and, when not packed, at
  least the natural alignment.
- Layout facts flow through `sizeof`/`alignof`/`offsetof`; codegen uses LLVM packed structs,
  byte padding to the reported size, and explicit alloca alignment.
- 5 new unit tests (196 total) and a layout build-run fixture (36 CLI tests).
- Known limitation: over-aligned nested structs are not yet over-aligned inside an enclosing
  LLVM struct (nested layout may differ from the reported facts).

#### build 339 — 2026-11-29

Add variant (tagged union) declarations, layout, and construction.

- `variant V { A; B int; Pair int, int; }`: at least two alternatives; a tag int at offset 0
  plus a payload area shared by all alternatives; `sizeof`/`alignof` reflect the layout and
  per-alternative payload offsets.
- `V.Alt` and `V.Alt(values...)` construct a value; payload count and types are checked.
- Codegen represents variants as byte arrays, with tag stores at offset 0 and payload stores
  at layout-computed offsets.
- 5 new unit tests (201 total) and a variant build-run fixture (37 CLI tests).
- Not yet: `match` over variants (tag/payload patterns and bindings), bare alternative
  inference, copy/drop of non-POD payloads, generic variants, and C-ABI rejection checks.

#### build 340 — 2026-11-29

Replace `?:` with Python-style conditional expressions.

- `a if cond else b` is right associative; the condition parses at the `or` level and the
  else branch is another conditional (nested conditions need parentheses).
- Works in initializers, returns, call arguments, and nested expressions. Match patterns
  stop below the conditional level, so `pattern if guard:` stays unambiguous.
- The `?:` spelling is removed; existing tests were migrated and a parser test plus a
  conditional build-run fixture were added (202 unit tests, 38 CLI tests).

#### build 341 — 2026-11-29

Match variants with tag dispatch and payload bindings.

- `match v { V.Alt: ... V.Alt(x, y): ... }`: alternatives compare the tag; payload bindings
  are copied into arm-scoped locals. Arms must cover every alternative or end with `_`.
- Payload bindings must be plain identifiers (nested patterns are not implemented yet);
  patterns use the qualified `V.Alt` form.
- 4 new unit tests (206 total) and a variant-match build-run fixture (39 CLI tests).
- Not yet: `move`/`ref` payload bindings, guards, nested payload patterns, drop of non-POD
  payloads, and generic variants.

#### build 342 — 2026-11-29

Add heap-allocated classes with methods and constructors.

- `class C { fields; C(...) {...} methods... }`: the `TypeId` is a pointer-sized handle; the
  heap object starts with an i64 reference-count header, fields follow at natural alignment.
  `sizeof(C)` is the handle size.
- Construction allocates with `malloc`, initializes the refcount to one, then calls the
  constructor with the handle as `this`. Missing constructors are rejected.
- Field access on a handle inserts an implicit, null-checked deref; method calls pass the
  handle as `this`; implicit fields resolve in constructors and methods.
- 6 new unit tests (212 total) and a class build-run fixture (40 CLI tests).
- Not yet: automatic retain/release (objects currently leak until process exit), destructors,
  interfaces/`dynamic`, inheritance, and move semantics.

#### build 343 — 2026-11-29

Add automatic class reference counting.

- Objects are allocated zeroed (`calloc`) with the i64 refcount header;
  `muc_rt_retain`/`muc_rt_release` adjust the count and call `free` at zero.
- MIR lowering zero-initializes class locals, retains the RHS and releases the old value on
  class assignments, retains class return values, and releases every class local before each
  return.
- 2 new unit tests (214 total) and a class_rc build-run fixture (41 CLI tests).
- Not yet: releasing class-typed fields when an object is freed, destructors, and full
  ownership rules for parameters and fields.

#### build 344 — 2026-11-29

Add class destructors and recursive field drop.

- `~C() { ... }` is declared inside a class body, takes no parameters, and runs when the
  refcount reaches zero.
- Each class gets a generated `muc_rt_drop_<id>` function: decrement the count, run the user
  destructor at zero, drop class-typed fields, then `free`. Objects are zeroed at allocation,
  so field drops are null-safe.
- 3 new unit tests (217 total) and a class_dtor build-run fixture (42 CLI tests).
- Not yet: struct destructors, copy/move hooks, and drop ordering for mixed field kinds.

#### build 345 — 2026-11-29

Support `++`/`--` statements and compound assignment through fields and derefs.

- Prefix and postfix `++`/`--` parse as assignment statements; the compound operators
  (`+=`, `-=`, `*=`, `/=`, `%=`, `<<=`, `>>=`, `&=`, `|=`, `^=`) now work on struct/union/class
  fields and dereferenced pointers in addition to locals.
- Pointer compound arithmetic (`p += n`, `p -= n`) follows the existing pointer arithmetic path.
- Compound assignment through an array/pointer index is still rejected because the index
  place would be evaluated twice.
- 2 new unit tests (219 total) and an incdec build-run fixture (43 CLI tests).

#### build 346 — 2026-11-29

Add interface declarations and static conformance checks.

- `interface I { ret name(params) const?; ... }` is a top-level declaration; default bodies,
  inheritance, and `dynamic I` are not implemented yet.
- Class/struct declarations may list interfaces after `:`; every interface method must have a
  matching method with the same name, parameter types, return type, and const qualification.
- Interfaces register as types; a non-interface in the conformance list or a missing/mismatched
  method is a compile error.
- 4 new unit tests (222 total) and an interface build-run fixture (44 CLI tests).
- Not yet: `dynamic I` values/vtables, default methods, interface inheritance, `is`/`as`
  downcasts, and cross-unit conformance.

#### build 347 — 2026-11-29

Add `dynamic I` values and virtual dispatch.

- `dynamic I` is a two-pointer value (data handle + itable). A class/struct that declares
  conformance to I converts implicitly; the itable stores the implementing method for each
  interface slot and is emitted as a private constant table.
- Method calls on `dynamic I` load the itable entry and call it with the data handle as `this`.
- Dynamic values currently borrow their object: they do not retain/release it and must not
  outlive the original class handle (RC integration is pending).
- 5 new unit tests (227 total) and a dynamic build-run fixture (45 CLI tests).
- Not yet: interface inheritance, default methods, `is`/`as` downcasts, dynamic-value RC, and
  cross-unit conformance.

#### build 348 — 2026-11-29

Reference-count dynamic interface values.

- Dynamic values retain their data object on construction/copy and release it at scope exit.
  The itable now starts with the concrete class drop function in slot 0 (method slots shift
  by one).
- Release checks for null and dispatches through the itable drop slot, so the correct
  destructor and field drops run.
- 3 new unit tests (230 total) and a dynamic_rc fixture (46 CLI tests).
- Not yet: interface inheritance/default methods, `is`/`as` downcasts, cross-unit conformance;
  struct-to-dynamic values are rejected (they have no drop slot).

#### build 349 — 2026-11-29

Add `throw`, `try`/`catch`, and `throw;` with class exceptions.

- Throwing stores the exception handle and a runtime type tag, then propagates through a
  pending flag: every call site branches to the innermost catch handler or returns a default
  value so callers continue unwinding. The entry point reports an uncaught exception.
- `catch (C e)` matches the exception tag exactly, binds the handle, and clears the pending
  flag for the handler; `throw;` re-retains the exception and propagates it outward.
- 5 new unit tests (235 total) and a try_catch build-run fixture (47 CLI tests).
- Not yet: `Error`/`Exception` root interfaces and interface-based catch, `noexcept`,
  exception-object release on the outermost boundary, and stack-trace metadata.

#### build 350 — 2026-11-29

Raise catchable `IndexError` / `NullReferenceError` instead of terminating.

- The type table provides builtin `IndexError` and `NullReferenceError` classes that user
  code can name in `catch`.
- Bounds and null checks branch to a fail block that raises the builtin error through the
  pending-flag exception path. `muc_rt_bounds_fail`/`muc_rt_null_fail` are no longer called.
- 4 new unit tests (238 total) and a safety_errors build-run fixture (48 CLI tests).
- Not yet: `Error`/`Exception` root interfaces, error detail fields, exception-object release
  at the outermost boundary, and `noexcept`.

#### build 351 — 2026-11-29

Add `for ref` / `for const ref` iteration.

- `for ref x in a` binds a mutable reference to each array element; the binding is a
  per-iteration pointer and name access dereferences it. `for const ref` rejects writes with
  the usual const-assignment diagnostic.
- Reference bindings compose with the existing projections (fields, nested indexing).
- 3 new unit tests (240 total) and a for_ref build-run fixture (49 CLI tests).
- Not yet: user-defined cursors and borrow-conflict checks during iteration.

#### build 352 — 2026-11-29

Add `Error`/`Exception` root interfaces and interface catch.

- Builtin root interfaces `Error` and `Exception`; `IndexError`/`NullReferenceError` conform to
  `Error`, and classes may declare `: Error` or `: Exception`.
- `catch (I e)` binds a `dynamic I` value: matching compares the runtime class tag against the
  conformance table, and the binding builds/reuses a per-(class, interface) itable so
  interface methods dispatch normally inside the handler.
- 3 new unit tests (242 total) and an interface_catch build-run fixture (50 CLI tests).
- Not yet: validating at throw time that the class implements `Error`/`Exception`, interface
  inheritance, and catch-order/unreachable diagnostics.

#### build 353 — 2026-11-29

Validate throwables and diagnose catch order.

- `throw` and class `catch` targets must conform to `Error` or `Exception`.
- Duplicate catch types and clauses that are unreachable because an earlier interface catch
  already matches the class are diagnosed.
- Existing tests and fixtures updated to declare the required conformance.
- 1 new unit test (243 total); all 50 CLI tests pass.
- Not yet: interface inheritance and richer unreachable analysis across overlapping
  interfaces.

#### build 354 — 2026-11-29

Add `is` and `as` for dynamic interface values.

- Dynamic values now carry `{data, itable, class tag}`; `d is C` compares the tag and
  `d as C` returns the class handle or raises the builtin `TypeCastError`.
- Cast results retain the object; `TypeCastError` conforms to `Error` and is catchable.
- 4 new unit tests (246 total) and a dynamic_cast build-run fixture (51 CLI tests).
- Not yet: `is`/`as` for non-dynamic pointers and interfaces, interface inheritance, and
  generic casts.

#### build 355 — 2026-11-29

Add builtin `Option<T>`/`Result<T, E>` and postfix `?`.

- Generic type syntax `Option<T>`/`Result<T, E>` instantiates variant layouts with
  `Some`/`None` and `Ok`/`Err`; bare `Some(x)`, `Ok(x)`, `Err(x)`, and `None` construct from
  the expected type.
- Bare variant patterns in `match` (`Some(x)`, `None`, `Ok(x)`, `Err(y)`) work alongside the
  qualified `V.Alt` form.
- Postfix `?` unwraps `Some`/`Ok` and returns `None`/`Err` from the current function; the
  function must return a compatible `Option`/`Result`.
- 3 new unit tests (249 total) and an option_result build-run fixture (52 CLI tests).
- Not yet: user-defined generics and constraints.

#### build 356 — 2026-11-29

Add `String` literals backed by a builtin class.

- Plain and block string literals are decoded (basic escapes) into a builtin `String` object
  with a refcount header, length, and a pointer to static bytes; RC/copy/drop work like other
  classes.
- Strings currently expose no methods, indexing, prefixes (`c`/`b`/raw/`f`), or interpolation.
- 2 new unit tests (251 total) and a string build-run fixture (53 CLI tests).

#### build 357 — 2026-11-29

Add `extern` C declarations and calls.

- `extern ret name(params);` declares a C-ABI function; scalar/pointer C-compatible types are
  enforced, and calls require an `unsafe` block (with the usual SAFETY comment).
- Extern names are emitted exactly and calls resolve through the normal call path.
- 4 new unit tests (254 total) and an extern build-run fixture (54 CLI tests).
- Not yet: extern variables, varargs, `export`, callbacks/function pointers, and ABI
  layout/exception-boundary rules.

#### build 358 — 2026-11-29

Add `noexcept` functions and methods.

- `noexcept` is recorded on free functions, constructors, methods, and destructors; `throw`
  or `throw;` inside a `noexcept` body is a compile error.
- If an exception still reaches a `noexcept` function's unwind path, it terminates instead of
  propagating.
- 2 new unit tests (256 total) and a noexcept build-run fixture (55 CLI tests).
- Not yet: `noexcept` in overload signatures/callbacks and extern exception-boundary checks.

#### build 359 — 2026-11-29

Add user-defined generic structs (monomorphized).

- `struct Box<T> { T value; }` declares a generic struct; `Box<int>`, `Box<long>`, and
  `Box<Box<int>>` instantiate distinct layouts with field type substitution. Nested generics
  split the `>>` token correctly.
- Generic classes, methods, conformance, and generic functions are rejected for now.
- 3 new unit tests (258 total) and a generic build-run fixture (56 CLI tests).
- Not yet: generic functions/classes/methods and constraints.

#### build 360 — 2026-11-29

Add user-defined generic functions.

- `T max<T>(T a, T b)` declares a generic function; calls infer type arguments from the
  first use of each type parameter and monomorphize one function per distinct binding.
- Generic bodies are type-checked under the inferred bindings; arity mismatches are diagnosed.
- Fixed a pointer-invalidation bug when new functions are appended while a body is being
  built.
- 3 new unit tests (261 total) and a generic_func build-run fixture (57 CLI tests).
- Not yet: explicit type arguments at call sites, constraints, and generic methods/classes.

#### build 361 — 2026-11-29

Add interface inheritance.

- `interface J : I` includes the inherited method set in J's signatures; class conformance must
  implement inherited methods, and conformance records are closed over super interfaces so
  `dynamic I` values and `catch (I e)` work for classes that declare `: J`.
- Interface default methods and `dynamic J` → `dynamic I` upcasts remain unsupported.
- Fixed a use-after-reallocation when a generic instantiation happened while a function body
  was being built (snapshot body-entry ids and declaration pointers).
- 1 new unit test (262 total) and an interface_inherit fixture (58 CLI tests).

#### build 362 — 2026-11-29

Allow cross-unit interface conformance.

- Conformance lookup now uses the global interface declaration table, so a class can
  implement an interface imported through `use`; private interfaces stay invisible and are
  diagnosed.
- Inherited super-interface closure and dynamic/catch conformance work across units.
- 1 new unit test (263 total) and a two-file units_iface fixture (59 CLI tests).
- Not yet: interface default methods, dynamic interface upcasts, and cross-unit duplicate-name
  disambiguation.

#### build 363 — 2026-11-29

Add interface default methods.

- Interface methods may carry bodies. A conforming class that omits the method gets a
  synthesized implementation with `this` typed as the class, so default bodies can call
  implemented interface methods and participate in dynamic dispatch.
- Default-method dispatch across units and inherited interfaces works through the existing
  conformance closure.
- 3 new unit tests (265 total) and an interface_default fixture (60 CLI tests).
- Not yet: explicit `virtual`/`override`/`final`, `Self` typing, and borrow/const restrictions
  in default bodies.

#### build 364 — 2026-11-29

Add dynamic interface upcasts.

- `dynamic J` implicitly converts to `dynamic I` when `J` inherits `I`; the value keeps its
  data handle and class tag and rebuilds the itable for `I` via a runtime table lookup. The
  object is retained.
- 3 new unit tests (267 total) and an interface_upcast fixture (61 CLI tests).
- Not yet: dynamic interface downcasts (`as`/`is` with interface targets),
  `virtual`/`override`/`final`, and `Self` typing.

#### build 365 — 2026-11-29

Add interface targets to dynamic `is`/`as`.

- `d is I` checks the runtime conformance table for the class tag; `d as I` produces a
  `dynamic I` value (data + rebuilt itable + tag) or raises `TypeCastError`.
- 2 new unit tests (268 total) and an interface_downcast fixture (62 CLI tests).
- Not yet: `virtual`/`override`/`final` and `Self` typing.

#### build 366 — 2026-11-29

Add extern global variables.

- `extern T name;` declares a C global; reads and writes require `unsafe` and the type must
  be C-compatible.
- Codegen emits external globals with exact names and loads/stores them.
- 3 new unit tests (271 total) and an extern_var fixture (63 CLI tests).
- Not yet: extern function pointers/varargs, `export`, and concurrency.

#### build 367 — 2026-11-29

Validate interface `virtual`/`override`/`final`.

- Modifiers are parsed onto interface methods; no-body methods are virtual, body methods are
  non-virtual unless explicitly `virtual`.
- `override` must match an inherited virtual method; `final` requires `override` plus a
  default body; overriding a final method is rejected; redeclaring an inherited method without
  `override` is diagnosed.
- Own overrides now replace the inherited signature entry (previously the parent's entry won).
- 2 new unit tests (272 total) and an interface_modifiers fixture (64 CLI tests).
- Not yet: `Self` typing.

#### build 368 — 2026-11-29

Add `export` functions.

- `export ret name(params) noexcept { ... }` marks a function as C-ABI exported with the exact
  symbol name; signatures must be C-compatible and functions must be `noexcept` until
  catch-all boundaries exist.
- Exported functions are callable from Mulan through the normal path and emitted with external
  linkage.
- 3 new unit tests (274 total) and an export fixture (65 CLI tests).
- Not yet: exported variables, C callers exercising exported symbols, varargs, and function
  pointers.

#### build 369 — 2026-11-29

Add `para` fixed sections (sequential bootstrap).

- `para { { stmt* } { stmt* } }` parses, type-checks, and lowers. Sections currently execute
  in order on the calling thread because no task runtime exists yet.
- Capture/sendability checks, the `para` expression form, and `para for` are not implemented.
- 3 new unit tests (276 total) and a para fixture (66 CLI tests).
- Not yet: actual parallel execution and its memory model.

#### build 370 — 2026-11-29

Add user-defined generic methods.

- Methods may declare type parameters; calls infer them from argument types and monomorphize
  per binding, including the receiver ABI (`this` handle for classes, address for structs).
- Empty struct literals now zero-initialize their local.
- 3 new unit tests (278 total) and a generic_method fixture (67 CLI tests).
- Not yet: explicit type arguments, constraints, and generic constructors/classes.

#### build 371 — 2026-11-29

Fold static-array `length()`.

- `array.length()` on `T[N]` (including array parameters) folds to the compile-time length as
  `isize`; arguments are rejected.
- 2 new unit tests (279 total) and an array_length fixture (68 CLI tests).
- Not yet: the rest of the indexing protocol, slices/views, and multi-dimensional length
  queries.

#### build 372 — 2026-11-29

Add `Self` in interfaces.

- Interface signatures and default bodies may use `Self`; static conformance matches it
  against the implementing type, and synthesized defaults substitute the concrete type.
- Interfaces with `Self` members are rejected as dynamic values for now.
- 2 new unit tests (280 total) and a self fixture (69 CLI tests).
- Not yet: `Self`-typed dynamic dispatch and `Self` in generic constraints.

#### build 373 — 2026-11-29

Add generic classes and explicit type arguments.

- `class Box<T>` instantiates fields, constructors, and methods per binding; `Box<int>(5)` uses
  expression-level type arguments (with `>>` splitting for nested generics).
- Generic functions accept explicit type arguments too, e.g. `max<int>(3, 4)`; arity is
  checked.
- 2 new unit tests (281 total) and a generic_class fixture (70 CLI tests).
- Not yet: generic constraints, generic interfaces/conformance, and methods on generic
  structs.

#### build 374 — 2026-11-29

Run struct destructors at function exit.

- Structs may declare `~S()`; every non-parameter struct local of a destructor-bearing type
  is zero-initialized and dropped in reverse declaration order before each return.
- Limitation: drops are function-scoped only (block exits, copies, and moves are not yet
  elaborated).
- 2 new unit tests (282 total) and a struct_dtor fixture (71 CLI tests).

#### build 375 — 2026-11-29

Add interface constraints on generic parameters.

- `T: I` parses on generic functions, structs, classes, and methods; instantiation validates
  that the argument is a class/struct conforming to `I`.
- Constraints are erased after validation (no runtime representation).
- 3 new unit tests (284 total) and a constraint fixture (72 CLI tests).
- Not yet: compound constraints, `Self` constraints, and constraint-driven member resolution.

#### build 376 — 2026-11-30

Add C variadic extern calls.

- `extern` declarations may end with `...`; extra arguments are unchecked and passed with C
  default promotions (float→double, small integers→int).
- Variadic parameters on non-extern functions are rejected.
- 3 new unit tests (287 total) and a varargs fixture (73 CLI tests).
- Not yet: `va_list` access from Mulan, function pointers, and exported variables.

#### build 377 — 2026-11-30

Add C-compatible function pointers.

- `(T1, T2) => R` types are pointer-sized; named functions used in value position produce
  function values; calling a function-pointer local performs a null-checked indirect call.
- Function pointers are accepted in extern signatures; mismatched signatures do not convert.
- 3 new unit tests (289 total) and a fnptr fixture (74 CLI tests).
- Not yet: `unsafe`/`noexcept` function types, function values in fields/returns, and
  delegate/lambdas.

#### build 378 — 2026-11-30

Add `unsafe` and `noexcept` to function types.

- `unsafe (T) => R` and `(T) => R noexcept` are distinct function-pointer types; function values
  carry their function's flags.
- Calling an unsafe function value requires an `unsafe` block; unsafe/noexcept mismatches
  reject assignment.
- 3 new unit tests (290 total) and a fn_type_flags fixture (75 CLI tests).
- Not yet: delegate/lambda types and function values in fields/returns.

#### build 379 — 2026-11-30

Add exported C global variables.

- `export T name;` defines a zero-initialized global with the exact symbol name and a
  C-compatible type; Mulan reads/writes go through the existing unsafe extern-global path.
- Initializers are not supported.
- 3 new unit tests (293 total) and an export_var fixture (76 CLI tests).
- Not yet: initializers, exported arrays, and C callers exercising exported symbols.

#### build 380 — 2026-11-30

Add `String.length()` and `String.is_empty()`.

- Built-in String methods lower directly to the object's byte length; the internal fields stay
  private.
- 2 new unit tests (294 total) and a string_methods fixture (77 CLI tests).
- Not yet: byte indexing (`at`/`char_at`), UTF-8 decoding, concatenation, and interpolation.

#### build 381 — 2026-11-30

Add `String.at(isize)`.

- Bounds-checked byte read from the String's data; an out-of-range index raises `IndexError`
  through the exception path.
- 2 new unit tests (295 total) and a string_at fixture (78 CLI tests).
- Not yet: `char_at` UTF-8 decoding, concatenation, and interpolation.

#### build 382 — 2026-11-30

Add `String.concat(String)`.

- Allocates a fresh zero-terminated byte buffer and copies both operands through a loop runtime
  hook; the result owns one reference.
- 2 new unit tests (296 total) and a string_concat fixture (79 CLI tests).
- Not yet: `char_at` UTF-8 decoding, `operator+`/interpolation, and encoding-aware indexing.

#### build 383 — 2026-11-30

Allow `+` on two String values.

- `a + b` lowers to the same concat operation as `a.concat(b)`.
- 1 new unit test (297 total) and a string_add fixture (80 CLI tests).
- Not yet: `char_at` UTF-8 decoding and interpolation.

#### build 384 — 2026-11-30

Add `String.char_at(isize)`.

- Decodes the requested UTF-8 code point by walking the byte buffer; negative or past-the-end
  indexes raise `IndexError`, and malformed truncation also fails safely.
- 1 new unit test (298 total) and a string_char_at fixture (81 CLI tests).
- Not yet: interpolation and encoding-aware slicing.

#### build 385 — 2026-11-30

Add f-string interpolation.

- `f"..."` parses `{expr}` parts at compile time; String, integer, and bool values are formatted
  and concatenated, and `{{`/`}}` escape braces.
- Integers use a generated `muc_rt_i64_to_string` helper (`snprintf("%lld")`).
- 3 new unit tests (300 total) and an fstring fixture (82 CLI tests).
- Not yet: `{expr:spec}` format specifiers, float/char formatting, and multi-line f-strings.

#### build 386 — 2026-11-30

Allow methods on generic structs.

- Instantiating `Name<T>` specializes each method with the bound type parameters; struct
  receivers use their address as `this`.
- Generic struct constructors/destructors stay rejected (structs have no constructors in 0.1).
- 1 new unit test (301 total) and a generic_struct_method fixture (83 CLI tests).
- Not yet: generic interfaces and compound/`Self` constraints.

#### build 387 — 2026-11-30

Allow literal initializers on exported globals.

- `export T name = literal;` accepts integer/float/bool/char/null literals and emits them as the
  global's constant initializer; non-literal initializers are rejected.
- 2 new unit tests (303 total) and an export_init fixture (84 CLI tests).
- Not yet: general constant expressions, aggregate/array initializers, and initializers for
  non-export globals.

#### build 388 — 2026-11-30

Add generic interfaces.

- `interface Getter<T>` instantiates per argument list; method signatures substitute the bound
  parameters; classes conform to `Getter<int>` and dynamic `Getter<int>` dispatch works.
- Generic interface inheritance is rejected for now; static (non-dynamic) interface values still
  do not dispatch.
- 1 new unit test (304 total) and a generic_interface fixture (85 CLI tests).
- Not yet: generic interface inheritance and static interface dispatch.

#### build 389 — 2026-11-30

Allow field and method access on rvalue receivers.

- Non-place expressions are materialized into a temp local, with setup statements emitted before
  the enclosing statement, so chains like `base().next().get()` work.
- 1 new unit test (305 total) and a chain_call fixture (86 CLI tests).
- Not yet: compound assignment through array indexes and scoped drop elaboration.

#### build 390 — 2026-11-30

Allow compound assignment through array/pointer indexes.

- Index expressions are evaluated once into a temp and referenced by separate read/write nodes,
  keeping HIR a tree and preserving side-effect order.
- 1 new unit test (306 total) and a compound_index fixture (87 CLI tests).
- Not yet: compound assignment through variant payload projections.

#### build 391 — 2026-11-30

Allow function-pointer fields and calls through them.

- `(T) => R` fields in structs/classes can hold function values and be called as `obj.f(args)`;
  struct and class receivers both apply the correct dereference before the field load.
- Function-returning-function declarations still need a type alias at unit scope.
- 1 new unit test (307 total) and a fnptr_field fixture (88 CLI tests).
- Not yet: delegates, lambdas, and function-returning declarations without aliases.

#### build 392 — 2026-11-30

Add the `para` expression form.

- `para { {expr} {expr} }` produces a static array of the section values, in section order;
  sections still execute sequentially until the task runtime lands.
- 2 new unit tests (309 total) and a para_expr fixture (89 CLI tests).
- Not yet: parallel execution, `para for`, and sections with no common type.

#### build 393 — 2026-11-30

Accept the `para for x in <array>` statement form.

- It lowers to the sequential for-in loop until the task runtime lands; captures remain ordinary
  locals for now.
- 1 new unit test (310 total) and a para_for fixture (90 CLI tests).
- Not yet: real parallel execution and the spec's capture-by-value rules.

#### build 394 — 2026-11-30

Add non-capturing lambdas.

- `(T a) => expr` becomes a hidden function and a function value; parameter types are required and
  captures are not allowed yet (outer locals are unknown names).
- 3 new unit tests (312 total) and a lambda fixture (91 CLI tests).
- Not yet: capturing lambdas, `delegate` types, block bodies, and nested capture rules.

#### build 395 — 2026-11-30

Allow block-bodied lambdas.

- `(T a) => { ... return expr; }` builds a hidden function; the return type comes from the first
  `return` found in the block, and a block with no return is rejected.
- 2 new unit tests (314 total) and a lambda_block fixture (92 CLI tests).
- Not yet: capturing lambdas/delegate types and lambdas whose block has no return.

#### build 396 — 2026-11-30

Allow nested aggregate initializers.

- Array/struct literals can nest `{...}` for array fields and array elements; nested literals
  lower to temps with element-wise stores.
- 1 new unit test (315 total) and a nested_init fixture (93 CLI tests).
- Not yet: named constructor/struct arguments and array literals outside initializers.

#### build 397 — 2026-11-30

Allow named arguments in struct/class construction.

- `Point(y = 4, x = 3)` and `Box(h = 5, w = 2)` map arguments by field/parameter name; named and
  positional cannot be mixed and every field/parameter must be covered.
- Named arguments on ordinary functions are rejected.
- 2 new unit tests (316 total) and a named_args fixture (94 CLI tests).
- Not yet: `new C(...)` constructor syntax and overload selection.

#### build 398 — 2026-11-30

Add `new C(...)` class construction.

- `new C(args)` and `new C` map to the class constructor (named arguments supported); value types
  still use `T(...)`/literals, and the older `C(...)` spelling remains accepted.
- 2 new unit tests (318 total) and a new_expr fixture (95 CLI tests).
- Not yet: constructor overload selection and `delegate` construction.

#### build 399 — 2026-11-30

Add integer radix format specifiers to f-strings.

- `{x:x}`, `{x:X}`, and `{x:o}` render integers as lower hex, upper hex, and octal through
  dedicated runtime helpers; other specifiers are rejected.
- 3 new unit tests (320 total) and an fstring_spec fixture (96 CLI tests).
- Not yet: width/alignment/precision and float formatting (`std.fmt` is still unspecified).

#### build 400 — 2026-11-30

Add static interface dispatch.

- Class-to-interface conversion and interface method calls share the `{data, itable, tag}` value
  used by dynamic interfaces; calls go through the itable without a tag check.
- This makes static interfaces 3 words, larger than the planned 2-word layout; recorded as an
  implementation deviation.
- All dynamic-interface tests still pass alongside static dispatch.
- 2 new unit tests (321 total) and a static_interface fixture (97 CLI tests).
- Not yet: interface arrays/slices and `Self`-typed interface members.

#### build 401 — 2026-11-30

Format floating-point values in f-strings.

- Floats default to `%f`; `:f`, `:e`, and `:g` select fixed/exponential/general printf-style
  formatting through generated helpers.
- 2 new unit tests (322 total) and an fstring_float fixture (98 CLI tests).
- Not yet: width/alignment/precision (`std.fmt` is still unspecified).

#### build 402 — 2026-11-30

Allow generic interfaces to inherit from generic interfaces.

- `interface Named<T> : Base<T>` instantiates the parent with the bound arguments and merges its
  signatures into the child; conformance and dynamic dispatch see both method sets.
- 1 new unit test (323 total) and a generic_interface_inherit fixture (99 CLI tests).
- Not yet: interface arrays/slices and `Self`-typed interface members.

#### build 403 — 2026-11-30

Store interface values in static arrays.

- Arrays of interface values are zero-initialized as managed storage, and element access
  dispatches through the stored itable.
- 1 new unit test (324 total) and an interface_array fixture (100 CLI tests).
- Not yet: dynamically sized interface slices and `Self`-typed interface members.

#### build 404 — 2026-11-30

Support compound generic constraints.

- `T: A & B`, `T: A | B`, parentheses, and concrete-type atoms like `T: int | long` parse as a
  constraint expression and are checked by conjunction/disjunction at instantiation; interface
  atoms use conformance.
- 2 new unit tests (325 total) and a compound_constraint fixture (101 CLI tests).
- Not yet: compile-time predicate atoms (`copyable(T)`, `is_class(T)`, ...) and `Self`
  constraints.

#### build 405 — 2026-11-30

Support compile-time predicate constraint atoms.

- `is_class(T)`, `is_value(T)`, `is_reference(T)`, `is_pod(T)`, `copyable(T)`, `movable(T)`,
  `has_default(T)`, `sendable(T)`, and `shareable(T)` atoms are checked during constraint
  evaluation; unknown predicates are diagnosed.
- 2 new unit tests (326 total) and a predicate_constraint fixture (102 CLI tests).
- Not yet: `Self`-typed constraints and predicates that need deeper layout analysis.

#### build 406 — 2026-11-30

Support constructor overloads.

- Multiple constructors with distinct signatures are registered; calls select by arity (and by
  named-argument match), identical signatures are rejected, and ambiguous calls are diagnosed.
- 2 new unit tests (327 total) and a ctor_overload fixture (103 CLI tests).
- Not yet: overload selection by positional argument types when arities collide.

#### build 407 — 2026-11-30

Make `Self`-typed interface members static-only.

- Interface values can be created from implementors even when the interface has `Self` members;
  `Self` members are excluded from the itable, and calling one through an interface value is
  diagnosed as "not dispatchable".
- 2 new unit tests (328 total) and a self_interface_value fixture (104 CLI tests).
- Not yet: deep `Self` detection in nested type arguments and `Self`-returning default methods.

#### build 408 — 2026-11-30

Fold constant expressions in exported global initializers.

- Integer/float/bool/char/null literals, unary `+`/`-`/`~`/`!`, and arithmetic, bitwise, shift,
  and comparison operators are evaluated at compile time for `export` initializers; non-constant
  forms are rejected.
- 1 new unit test (329 total) and a global_const fixture (105 CLI tests).
- Not yet: referencing earlier globals or calling functions inside initializers.

#### build 409 — 2026-11-30

Add non-capturing delegate types.

- `delegate (T) => R` is a two-word value `{code, env}`; function pointers convert implicitly with a null
  env, and calls go through the code word. Captures are not supported yet, so env is always null.
- 2 new unit tests (331 total) and a delegate fixture (106 CLI tests).
- Not yet: capturing lambdas/delegates, delegate equality, and null-delegate checks.

#### build 410 — 2026-11-30

Check null delegates before calls.

- Calling a delegate whose code word is null raises `NullReferenceError` through the existing
  exception path.
- 1 new unit test (332 total) and a delegate_null fixture (107 CLI tests).
- Not yet: delegate equality comparisons and capturing delegates.

#### build 411 — 2026-11-30

Compare delegates with null.

- `d == null` / `d != null` check the code word; comparing two delegates is still rejected.
- 1 new unit test (333 total) and a delegate_eq fixture (108 CLI tests).
- Not yet: capturing delegates and delegate-to-delegate equality.

#### build 412 — 2026-11-30

Compare two delegate values.

- `a == b` / `a != b` compare both the code and environment words; mixed delegate/null still works
  and other comparisons are rejected.
- 1 new unit test (334 total) and a delegate_equals fixture (109 CLI tests).
- Not yet: capturing delegates and delegate ordering.

#### build 413 — 2026-11-30

Detect nested `Self` in interface method signatures.

- Dispatchability now excludes members whose `Self` appears inside pointers, arrays, variants,
  function/delegate types, or struct/class fields (depth-limited), not only directly.
- 334 tests and 109 CLI tests still pass.
- Not yet: `Self`-returning default-method body analysis and capturing delegates.

#### build 414 — 2026-11-30

Call delegates stored in struct/class fields.

- `obj.apply(args)` now accepts delegate-typed fields in addition to function-pointer fields.
- 1 new unit test (335 total) and a delegate_field fixture (110 CLI tests).
- Not yet: capturing delegates and delegate ordering.

#### build 415 — 2026-11-30

Drop struct locals at block exit.

- Struct locals declared inside a block are destroyed when the block completes normally, before
  subsequent statements; function-scope locals still drop on return.
- Known limitation: early return/break/continue from inside a block can skip nested block drops.
- 1 new unit test (336 total) and a block_drop fixture (111 CLI tests).
- Not yet: path-sensitive drop elaboration and copy/move hooks.

#### build 416 — 2026-11-30

Drop nested block locals on early exits.

- `return`, `break`, and `continue` now destroy struct locals from the blocks being left, in
  reverse declaration order; return values are snapshotted before destruction.
- 1 new unit test (337 total) and an early_return_drop fixture (112 CLI tests).
- Not yet: drops on exception unwinding and copy/move hooks.

#### build 417 — 2026-11-30

Support integer width in f-string specs.

- `{x:4}` and `{x:04}` pad decimal integers to a minimum width (space/zero); width can combine
  with `x`/`X`/`o`.
- 1 new unit test (338 total) and an fstring_width fixture (113 CLI tests).
- Not yet: float width/precision and alignment.

#### build 418 — 2026-11-30

Support float width/precision in f-string specs.

- `{x:.2f}`, `{x:8.2f}`, `{x:6e}` build printf-style formats at compile time and render through
  generated String buffers.
- 1 new unit test (339 total) and an fstring_float_spec fixture (114 CLI tests).
- Not yet: fill characters and non-printf format extensions.

#### build 419 — 2026-11-30

Support left/right alignment in f-string specs.

- `{x:<8}` left-aligns and `{x:>8}` right-aligns integers and floats within the width; default
  remains right-aligned.
- 1 new unit test (340 total) and an fstring_align fixture (115 CLI tests).
- Not yet: custom fill characters and centering.

#### build 420 — 2026-11-30

Center f-string fields.

- `{x:^8}` centers integers and floats within the width using a generated padding helper
  (space fill).
- 1 new unit test (341 total) and an fstring_center fixture (116 CLI tests).
- Not yet: custom fill characters.

#### build 421 — 2026-11-30

Support custom fill characters in f-string specs.

- `{x:*<8}`, `{x:*>8}`, and `{x:*^8}` pad with any fill character in addition to the space/zero
  defaults.
- 1 new unit test (342 total) and an fstring_fill fixture (117 CLI tests).
- Not yet: non-printf numeric formatting extensions.

#### build 422 — 2026-11-30

Drop block locals on `throw` paths.

- A `throw` inside a `try` destroys struct locals in the blocks being left before transferring to the
  catch handler.
- 1 new unit test (343 total) and a throw_drop fixture (118 CLI tests).
- Not yet: drops when a call raises an exception, and copy/move hooks.

#### build 423 — 2026-11-30

Drop block locals when a call or safety check raises.

- Exception paths from calls and bounds/null/cast failures now destroy the struct locals of the
  blocks being unwound before transferring to the catch handler.
- Destructor calls themselves suppress further unwind drops, so a throwing destructor cannot
  recurse.
- 1 new unit test (344 total) and a call_throw_drop fixture (119 CLI tests).
- Not yet: copy/move hooks and throwing-destructor termination semantics.

#### build 424 — 2026-11-30

Drop function-scope struct locals when an exception leaves the function.

- When no try handler remains, exception paths now destroy top-level struct locals before unwinding to
  the caller (previously only block-scoped locals were dropped).
- 1 new unit test (345 total) and an unwind_top_drop fixture (120 CLI tests).
- Not yet: copy/move hooks and throwing-destructor termination semantics.

#### build 425 — 2026-11-30

Select constructor overloads by argument type when arities collide.

- When several constructors accept the same number of arguments, literal/local argument types are
  used to disambiguate; still-ambiguous calls are diagnosed.
- 1 new unit test (346 total) and a ctor_typed fixture (121 CLI tests).
- Not yet: type inference for complex argument expressions during overload selection.

#### build 426 — 2026-11-30

Extend constructor overload selection to expression arguments.

- Casts, unary/binary/conditional expressions, `is`, and array/pointer indexing now contribute a
  guessed type when disambiguating same-arity constructors.
- 346 unit tests and 121 CLI tests pass (ctor_typed now includes expression arguments).
- Not yet: field-access and call-return type inference during overload selection.

#### build 427 — 2026-11-30

Extend overload selection to field and call-result arguments.

- Field accesses and direct function-call results now provide a type when disambiguating same-arity
  constructors.
- 346 unit tests and 121 CLI tests pass (ctor_typed now covers field and call arguments).
- Not yet: method-call return types and generic inference during overload selection.

#### build 428 — 2026-11-30

Use method-call return types in overload selection.

- `obj.method()` results now provide a type when disambiguating same-arity constructors.
- 346 unit tests and 121 CLI tests pass (ctor_typed covers method-call arguments).
- Not yet: generic-call inference during overload selection.

#### build 429 — 2026-11-30

Use explicitly instantiated generic-call results in overload selection.

- Calls like `identity<int>(5)` contribute the instantiated return type when disambiguating
  same-arity constructors.
- 346 unit tests and 121 CLI tests pass (ctor_typed covers generic-call arguments).
- Not yet: inferred (non-explicit) generic calls during overload selection.

#### build 430 — 2026-11-30

Infer generic-call results for overload selection.

- Calls like `identity(5)` bind their type parameters from argument types and contribute the
  inferred return type when disambiguating same-arity constructors.
- 346 unit tests and 121 CLI tests pass (ctor_typed covers inferred generic arguments).
- Not yet: nested generic inference beyond direct type-parameter parameters.

#### build 431 — 2026-11-30

Terminate when a destructor lets an exception escape.

- Each struct-destructor call is followed by an uncaught-exception check, so a throwing destructor
  terminates instead of unwinding normally (implicit noexcept).
- 346 unit tests and 121 CLI tests still pass.
- Not yet: copy/move hooks and the remaining capture/`para`/borrow work.

#### build 432 — 2026-11-30

Add dynamic array allocation and length.

- `T[]` types and `new T[n]` allocate an RC block `{rc, d0, data...}`; `.length()` reads `d0`
  at runtime.
- 1 new unit test (347 total) and a dynamic_array fixture (122 CLI tests).
- Not yet: dynamic-array indexing/literals, multi-dimensional arrays, and release.

#### build 433 — 2026-11-30

Add dynamic-array indexing.

- `a[i]` on a `T[]` bounds-checks against the runtime `d0` and accesses `data + i * sizeof(T)`;
  out-of-range indexing raises `IndexError`.
- 1 new unit test (348 total) and the dynamic_array fixture (123 CLI tests) now covers indexing.
- Not yet: dynamic-array literals, multi-dimensional arrays, and release.

#### build 434 — 2026-11-30

Add RC retain/release for dynamic arrays.

- Dynamic-array locals zero-initialize as null; assignment and return retain the block, and
  scope/assignment release frees it when the count reaches zero.
- 347 unit tests and 122 CLI tests pass.
- Not yet: releasing element payloads, dynamic-array literals, and multi-dimensional arrays.

#### build 435 — 2026-11-30

Release class elements when a dynamic array is freed.

- The array release helper loops over the elements and calls the element class drop before freeing the
  block; non-class element payloads are not dropped yet.
- 347 unit tests and 123 CLI tests pass (dynamic_array_class fixture).
- Not yet: non-class element payload release, dynamic-array literals, multi-dimensional arrays.

#### build 436 — 2026-11-30

Iterate dynamic arrays with `for-in`.

- `for x in T[]` reads the runtime length once and uses bounds-checked dynamic indexing; `for ref`
  binds element addresses.
- 1 new unit test (348 total) and a dynamic_array_for fixture (124 CLI tests).
- Not yet: non-class element payload release, dynamic-array literals, multi-dimensional arrays.

#### build 437 — 2026-11-30

Release struct elements with destructors in dynamic arrays.

- A specialized release helper calls the element destructor on each element address before freeing
  the block; class elements still use the handle-dropping path.
- Fixed the return-drop pass indexing past `top_level_locals_` after temporaries were added.
- 348 unit tests and 125 CLI tests pass (dynamic_array_struct fixture).
- Not yet: dynamic-array literals and multi-dimensional arrays.

#### build 438 — 2026-11-30

Use an environment-first delegate calling convention.

- Delegate values carry `{code, env}` and are invoked as `code(env, args)`; named-function conversions
  go through a generated `muc_delegate_thunk_<id>` that drops the env and forwards arguments.
- This is the ABI groundwork for capturing lambdas; captures are not implemented yet.
- 348 unit tests and 125 CLI tests pass.
- Not yet: capture lists and environment synthesis.

#### build 439 — 2026-11-30

Add by-value capturing lambdas.

- `[x](T a) => expr` copies captured value-type locals into a synthesized environment struct; the hidden
  lambda takes the environment as its first parameter and the delegate call passes it.
- Class/interface/delegate captures and `[ref]`/`[weak]`/`[this]` are rejected for now; environments
  are never freed yet.
- 1 new unit test (349 total) and a lambda_capture fixture (126 CLI tests).
- Not yet: class/String captures, capture modes, environment lifetime.

#### build 440 — 2026-11-30

Add a refcount header to capture environments.

- Synthetic lambda environments now begin with a `$rc` field; captures start at field 1 so a delegate
  can later retain/release its environment.
- Delegate retain/release is not wired yet; environments are still leaked.
- 349 unit tests and 126 CLI tests pass.
- Not yet: delegate environment RC, class/String captures, and capture modes.

#### build 441 — 2026-11-30

Manage capture-environment lifetime with delegate reference counting.

- Delegate values zero-initialize, retain their environment on assignment/return, and release it when
  overwritten or leaving scope; named-function delegates carry a null environment and are no-ops.
- Class/String captures and `[ref]`/`[weak]`/`[this]` are still rejected; delegate parameters are not
  retained yet.
- 349 unit tests and 126 CLI tests pass.
- Not yet: class/String captures, capture modes, and parameter retention.

#### build 442 — 2026-11-30

Capture class handles by value in lambdas.

- Capture environments carry `{rc, drop}`; class captures are retained when the environment is built
  and released by a generated environment-drop function when it is freed.
- 1 new unit test (350 total) and a lambda_class_capture fixture (127 CLI tests).
- Not yet: `[ref]`/`[weak]`/`[this]`, delegate captures, and parameter retention.

#### build 443 — 2026-11-30

Support `[ref x]` lambda captures.

- A `ref` capture stores the variable's address in the environment; the hidden lambda binds an
  address-holding local so reads observe later writes.
- 1 new unit test (351 total) and a lambda_ref_capture fixture (128 CLI tests).
- Not yet: escape/lifetime checks for ref captures, `[weak]`/`[this]`, and delegate captures.

#### build 444 — 2026-11-30

Capture class `this` by value in lambdas.

- `[this]` stores the class handle in the environment (retained by it) and rebinds `this` inside the
  hidden lambda.
- 1 new unit test (352 total) and a lambda_this_capture fixture (129 CLI tests).
- Not yet: `[weak]` captures, delegate captures, and ref-capture escape checks.

#### build 445 — 2026-11-30

Capture delegates by value in lambdas.

- A captured delegate retains its own environment; the outer environment's drop releases it when the
  outer delegate is freed.
- 1 new unit test (353 total) and a lambda_delegate_capture fixture (130 CLI tests).
- Not yet: `[weak]` captures and ref-capture escape checks.

#### build 446 — 2026-11-30

Reject returning lambdas that capture frame-local references.

- A direct `return` of a lambda with `[ref x]` where `x` is a frame-local is a compile error;
  ref parameters and ref locals remain allowed.
- 1 new unit test (354 total); CLI tests unchanged at 130.
- Not yet: ref-capture escapes through locals, fields, or globals, and `[weak]` captures.

#### build 447 — 2026-11-30

Reject indirect ref-capture escapes through locals and fields.

- A local initialized or assigned from a frame-ref lambda is tracked, and returning it is rejected;
  storing such a lambda into a field or element is rejected immediately.
- 1 new unit test (355 total); CLI tests unchanged at 130.
- Not yet: escapes through parameters/globals and `[weak]` captures.

#### build 448 — 2026-11-30

Reject ref-capture escapes through parameters, nested captures, and lambda returns.

- A by-value parameter is frame storage, so `[ref x]` of a parameter cannot escape; the taint
  bookkeeping is now per function and restarts for every lambda body.
- Capturing a delegate that already carries a frame borrow taints the new environment, and a
  lambda whose body returns such a capture is rejected.
- Capture bindings are ordinary locals now: they zero-initialize, own their retained reference,
  and release it when the hidden function returns (fixes a crash and a leak when a lambda
  captures another capturing lambda).
- 6 new unit tests (361 total) and 2 CLI fixtures (132 tests).
- Not yet: escapes through aggregate construction and call results, and `[weak]` captures.

#### build 449 — 2026-11-30

Reject ref-capture escapes hidden in aggregates.

- Struct, union, and array literals and variant payloads that carry a frame-ref delegate taint
  the value they build; reading a delegate-carrying projection or element of a tainted local
  keeps the taint, and match bindings and for-in elements propagate it.
- `type_carries_delegate` walks struct/union/class fields, array elements, and variant payloads
  with cycle protection.
- 3 new unit tests (364 total) and 1 CLI fixture (133 tests).
- Not yet: escapes through constructor calls (`new W(f)`, `W(f)`) and other call results.

#### build 450 — 2026-11-30

Track parameter escape effects so borrowed delegates cannot cross call boundaries.

- Each function records which delegate-carrying parameters escape it (returned, stored into
  caller-owned handles/pointers or globals, or forwarded into an escaping position); a
  whole-program fixpoint propagates the effects through direct calls.
- A frame-ref argument passed to an escaping parameter is rejected at the call site; arguments
  to indirect/dynamic calls are rejected because the callee cannot be proven safe. Forwarding a
  borrow through functions that only call it stays allowed.
- Calls and constructors propagate argument origins into their result, so wrapping a borrow in a
  struct/class and returning it is rejected; constructing an object, using it, and dropping it
  in the same frame remains allowed (a constructor's `this` is not caller-owned storage).
- 6 new unit tests (370 total) and 1 CLI fixture (134 tests).
- Not yet: `[weak]` captures.

#### build 451 — 2026-11-30

Call user-defined struct copy/move lifecycle hooks.

- `S(const ref S other)`, `S(move S other)`, `void operator=(const ref S other)`, and
  `void operator=(move S other)` are parsed and registered per struct; hook calls replace raw
  struct copies for local initialization and assignment from an lvalue or a `move` expression.
  `move x` is now lowered as a consuming read at those sites.
- Aggregate literals and other prvalues do not invoke the copy hook. Hook calls go through the
  existing call/exception machinery, so a throwing hook unwinds like any other call.
- 3 new unit tests (373 total) and 1 CLI fixture (135 tests).
- Not yet: hook calls for by-value arguments/returns, source zeroing after move, and full
  manual-lifecycle completeness validation (dtor-only structs remain valid).

#### build 452 — 2026-11-30

Call copy/move hooks for by-value arguments and returns.

- A struct lvalue passed by value (including through an explicit constructor call) or returned by
  value is first copied into a hook-initialized temporary. `move x` in those positions selects the
  move constructor. `materialize_copy` emits the temporary and hook call through the existing
  pending-statement path, so no new HIR/MIR nodes are needed.
- The lifecycle fixture now asserts argument and return hook calls as well; 1 new unit test
  (374 total), 135 CLI/CTests unchanged.
- Not yet: source zeroing after move and full manual-lifecycle completeness validation.

#### build 453 — 2026-11-30

Implement member operator overloading.

- Parse `operator` members for the supported set: unary `+ - ~`, binary `+ - * / % & | ^ << >>`,
  comparisons `== != < <= > >=`, and compound assignments `+= -= *= /= %= &= |= ^= <<= >>=`.
  `operator=` remains reserved for copy/move lifecycle hooks.
- Register operators per owner/symbol (several declarations per symbol allowed) and select them
  with constructor-style argument matching; validated shapes require const receivers for
  unary/binary/comparison operators, non-const receivers for compound assignment, `bool` returns
  for comparisons, and `void` returns for compound assignment.
- Lower operator calls to ordinary method calls. Derived forms are synthesized when not declared:
  `!=` from `==` (or from `<` equivalence), `>`/`<=`/`>=` from `<`, and `op=` from the matching
  binary operator; explicit declarations take precedence and no operand swapping is performed.
- Built-in types (including `String`) keep their existing semantics; only types that declare
  operators enter the user-operator path.
- 5 new unit tests (379 total) and an operator_overload fixture (136 CTests). Build 453.
- Not yet: interface operator declarations, user-defined `operator[]` lowering, dynamic-interface
  operator dispatch, `()`, `++/--`, conversion operators, and free-function operators.

#### build 454 — 2026-11-30

Lower user-defined `operator[]` reads.

- A struct/class index expression with a matching member `operator[]` becomes a normal operator
  call (receiver place/value plus an isize index). The built-in array/pointer paths are unchanged.
- Value-returning `operator[]` works; `ref`-returning views and assignment through a user
  `operator[]` report a dedicated not-implemented diagnostic instead of the old
  "neither an array nor a pointer" error.
- 2 new unit tests (381 total); the operator_overload fixture now covers `b[0]`/`b[1]` (136 CTests).
  Build 454.
- Not yet: ref-returning `operator[]` writes, interface operator declarations and constraints.

#### build 455 — 2026-11-30

Declare operators in interfaces and check static conformance.

- Interface members accept the same operator declarations as struct/class members
  (`Self operator+(const ref Self other) const;` and the rest of the supported set). A symbol may
  appear several times with different parameter types.
- Interface signatures keep operator overloads distinct by parameter/return/const, and struct/class
  conformance matches the implementation by signature (including `Self` substitution) rather than
  by name alone; missing or mismatched operators are reported.
- Default operator method bodies are rejected with a not-implemented diagnostic.
- 2 new unit tests (383 total), 136 CTests unchanged. Build 455.
- Not yet: resolving operator calls on constrained generic type parameters, dynamic-interface
  operator dispatch, default operator bodies.

#### build 456 — 2026-11-30

Allow structs to satisfy interface constraints and operators on constrained generics.

- Constraint satisfaction now accepts struct conformance in addition to class conformance, so
  `T: IAdd` can be satisfied by a struct implementing the interface.
- Instantiating a generic body with a constrained type parameter resolves operator calls through
  the substituted concrete type, including interface-declared operator requirements.
- 1 new unit test (384 total), 136 CTests unchanged. Build 456.
- Not yet: definition-time witness checking for operators, dynamic-interface dispatch, default
  operator bodies.

#### build 457 — 2026-11-30

Support default operator method bodies in interfaces.

- Default operators declared in an interface are synthesized per implementing type and registered
  as operators (not ordinary methods), so `-value` resolves to the inherited default body.
- Synthesized default methods now use the correct receiver type for struct implementers
  (`T*` rather than `T`), fixing struct default-method calls as well.
- 1 new unit test (385 total), 136 CTests unchanged. Build 457.
- Not yet: definition-time witness checking for operators, dynamic-interface operator dispatch,
  ref-returning `operator[]` writes.

#### build 458 — 2026-11-30

Pack strong and weak reference counts into 32-bit halves.

- The class/String object header remains one 64-bit word, now interpreted as
  `[strong:u32 | weak:u32]`; field offsets and object size are unchanged.
- Retain/release and class drop operate on the strong half and preserve the weak half;
  strong overflow aborts instead of wrapping. A zero strong count destroys the object but
  only frees it when the weak half is zero.
- No weak API is exposed yet; all existing allocation paths leave the weak half at zero.
- 385 unit tests and 136 CTests still pass. Build 458.
- Next: weak type, weak retain/release/upgrade hooks, and `[weak x]` capture.

#### build 459 — 2026-11-30

Emit weak reference runtime hooks.

- `muc_rt_weak_retain` increments the weak half (overflow aborts);
  `muc_rt_weak_release` decrements it and frees only when strong is already zero;
  `muc_rt_weak_upgrade` returns null for dead/null targets and otherwise increments the
  strong half before returning the handle.
- 1 new unit test (386 total), 136 CTests unchanged. Build 459.
- Not yet: the `weak T` type and capture syntax; the hooks are not reachable from source yet.

#### build 460 — 2026-11-30

Support `[weak x]` lambda captures and propagate delegate-call exceptions.

- A `[weak x]` capture may only name a class handle. The capture environment stores a weak
  reference (`weak_retain` on construction, `weak_release` on environment drop) and the lambda
  prologue upgrades it before running the body; the temporary strong handle keeps the target alive
  for the body.
- If the target has already been destroyed, the prologue raises the new builtin
  `WeakExpiredError` (`Error` root) instead of silently returning a zero value. The error is
  catchable and reachable through delegate calls, which now perform the normal pending-exception
  check after an indirect call.
- Adds `HirWeakBind` / `MirWeakUpgradeStmt` with printer/verifier/lowering, and marks weak fields
  in synthesized environment structs.
- 2 new unit tests (388 total) and a lambda_weak_capture fixture (137 CTests). Build 460.
- Not yet: `weak T` source type and weak class fields; explicit `Weak<T>` library type.

#### build 461 — 2026-11-30

Support `weak T` class fields and explicit `upgrade()`.

- Add a distinct `TypeKind::Weak` (pointer representation, no deref/arithmetic); `weak T` is
  accepted only for class fields. Strong class handles convert implicitly to weak on
  initialization/assignment; weak fields retain/release through the weak counters on
  assignment and class drop.
- `w.upgrade()` returns `Option<T>`: `None` after the target has been destroyed, `Some(handle)`
  while it is alive. Class handles can be compared with `null` directly.
- Lowering keeps the environment/field weak conversion ownership-free so weak counts stay
  balanced; weak values participate in the normal managed-local RC insertion.
- 1 new unit test (389 total) and a weak_field fixture (138 CTests). Build 461.
- Not yet: explicit `Weak<T>` library type, weak locals/parameters as source-level values,
  atomic/Arc versions.

#### build 462 — 2026-11-30

Make `ref` / `const ref` / `move ref` parameters alias caller storage.

- Free functions and ordinary methods lower reference parameters as pointers to the referent;
  call sites require an addressable lvalue and pass its address. `const ref` parameters are
  read-only (`E_SEMA_CONST_ASSIGNMENT` on writes); non-lvalue arguments are rejected.
- Struct/class receiver method calls and plain calls use a shared `build_argument` helper; the
  parameter mode is preserved in HIR.
- Copy/move lifecycle hooks and overloaded operators keep their value-based lowering for now
  (their `const ref` spellings are validated but not aliased); interfaces/generics are not yet
  mode-aware.
- 2 new unit tests (391 total) and a ref_params fixture (139 CTests). Build 462.
- Not yet: ref parameters in hooks/operators/interfaces/generics, ref returns, moved-from tracking.

#### build 463 — 2026-11-30

Implement ref-returning functions and methods.

- `ref T` / `const ref T` returns lower to pointers; methods can now declare ref returns
  (`ref int get() { return v; }`). Returning a place lowers to its address.
- Calls to ref-returning functions/methods auto-dereference so the call is usable as a value;
  `ref` returns may only borrow `this` (methods) or the unique ref parameter (free functions).
- 2 new unit tests (393 total) and a ref_return fixture (140 CTests). Build 463.
- Not yet: assignment/lvalue use through a ref-returning call, ref-returning `operator[]`,
  interface/generic ref returns.

#### build 464 — 2026-11-30

Support lvalue writes through ref returns.

- `f() = value` writes through a `ref`-returning call; `const ref` returns (and const methods)
  reject the write. Ref-returning `operator[]` now supports both reads (auto-deref) and writes
  through the returned reference; a value-returning `operator[]` is rejected for assignment.
- Add the `returns_const_ref` flag to functions/methods and propagate it through HIR.
- 2 new unit tests (395 total) and a ref_lvalue_write fixture (141 CTests). Build 464.
- Not yet: compound assignment through ref returns, field writes through `f().field`, ref
  parameters in hooks/operators/interfaces/generics, moved-from tracking.

#### build 465 — 2026-11-30

Track moved-from locals after `move`.

- `move x` marks a whole local moved; later reads, field/index access and re-moves are rejected
  until the local is reassigned. Simple assignment (`x = ...`) restores it.
- Moving a variable declared outside the current branch/loop is rejected (conservative rule:
  no branch/loop move propagation yet); locals declared inside the same branch remain movable.
- Moved state is per function (and isolated inside lambdas); `move` from a field/element is
  accepted but not tracked as a partial move yet.
- 1 new unit test (396 total) and a moved_from fixture (142 CTests). Build 465.
- Not yet: partial moves through fields/elements, branch merge intersection, source zeroing for
  moved class handles, use of moved values through aliases.

#### build 466 — 2026-11-30

Merge moved-from state across if/else branches.

- Moves of outer locals are now allowed inside `if`/`else`; after the branch a variable counts as
  moved only when both paths moved it (spec S07.4.R02.4: a partial-path move is treated as not
  moved). Loops, try/catch, and match arms remain conservative barriers (outer moves rejected).
- 396 unit tests and 142 CTests still pass. Build 466.
- Not yet: partial moves through fields/elements, match-arm merge, source zeroing for moved class
  handles.

#### build 467 — 2026-11-30

Track partial moves through fields.

- Moved state is keyed by a place path (`local.field...`); moving `o.a` only blocks reads/writes of
  `o.a` and the whole `o`, while `o.b` remains usable. Assigning the moved field restores that
  path; assigning the whole local clears every path. Index/deref moves conservatively mark the
  whole local.
- 396 unit tests and 143 CTests still pass. Build 467.
- Not yet: match-arm moved-state merge, source zeroing for moved class handles, alias tracking.

#### build 468 — 2026-11-30

Merge moved state across match arms.

- Match arms are now built from the same pre-match moved state and merged by intersection:
  a variable is moved after the match only when every arm moved it. Match is exhaustive, so this
  matches the partial-path rule used for if/else.
- 396 unit tests and 143 CTests still pass. Build 468.
- Not yet: source zeroing for moved class handles, alias tracking.

#### build 469 — 2026-11-30

Zero values for type parameters and null comparisons for class handles.

- `T()` in a generic body lowers to the zero value of the bound type (scalar zero, struct zero,
  class/interface/delegate `null`).
- Class/interface handles accept `null` on assignment and compare with `==`/`!=` against `null`.
- 2 new unit tests (398 total) and a generic_zero fixture (144 CTests). Build 469.
- Not yet: `T{}` aggregate-zero spelling in generic bodies, source zeroing for moved class handles.

#### build 470 — 2026-11-30

Transfer identity handles on `move`.

- `move a` in a local initialization or assignment transfers class/interface/delegate/dynamic-array/
  weak ownership to the destination without an extra retain; the source is cleared to null without
  releasing the old value. MIR gains a `moves` flag on assignments and a `ClearStmt`.
- Struct moves keep using the user move hooks; moving through arguments/returns still uses the
  normal copy path.
- 1 new unit test (399 total) and a class_move fixture (145 CTests). Build 470.
- Not yet: move transfer through arguments/returns, self-move diagnostics, alias tracking.

#### build 471 — 2026-11-30

Complete move transfer for returns and by-value arguments.

- `return move x` and a `move x` passed to a by-value parameter first bind a compiler temporary
  with move transfer (source cleared to null), then take the ordinary return/copy path.
- `x = move x` (and self-move through field paths) reports a dedicated diagnostic.
- 2 new unit tests (401 total); the class_move fixture now also covers return/argument moves
  (145 CTests). Build 471.
- Not yet: alias-based moved reads, hook/operator/interface/generic ref parameters.

#### build 472 — 2026-11-30

Pass ref parameters on lifecycle hooks and operators.

- Copy hooks and operators with `const ref` parameters now lower to pointers; call sites pass the
  address of the already-built place read via a new `HirAddressOfRead` node. Move hooks stay
  by-value. Operator overload matching compares the referent type of ref parameters.
- Interface operators may use ref parameters; ordinary interface methods and generic
  functions/methods with ref parameters report a not-implemented diagnostic instead of silently
  passing by value.
- 1 new unit test (402 total), 145 CTests unchanged. Build 472.
- Not yet: ref parameters in generic functions/methods and ordinary interface methods, alias-based
  moved reads.

#### build 473 — 2026-11-30

Support ref parameters in generic functions and methods.

- Generic function/method instantiation lowers ref parameters as pointers; generic call sites
  resolve the referent type (or infer a type parameter from it) and pass the argument address.
- Removes the previous not-implemented diagnostics for generic ref parameters.
- 1 updated unit test (402 total) and a generic_ref fixture (146 CTests). Build 473.
- Not yet: ref parameters in ordinary interface methods, interface/generic ref returns, alias-based
  moved reads.

#### build 474 — 2026-11-30

Support ref parameters in ordinary interface methods.

- Interface signatures record parameter modes; conformance requires matching modes, and dynamic
  interface calls pass addresses for ref parameters. Synthesized default methods use the same
  pointer modes.
- 1 updated unit test (402 total) and an interface_ref fixture (147 CTests). Build 474.
- Not yet: interface/generic ref returns, alias-based moved reads.

#### build 475 — 2026-11-30

Support ref returns from interface and generic methods.

- Interface method declarations record ref/const ref returns; conformance compares the flags and
  synthesized default methods keep pointer return types. Dynamic interface calls to ref-returning
  methods require `unsafe` and read through the returned pointer; generic calls auto-dereference
  like concrete ref returns.
- 1 new unit test (403 total) and interface_ref_return / generic_ref_return fixtures
  (152 CTests). Build 475.
- Not yet: alias-based moved reads, formal borrow pass.

#### build 476 — 2026-11-30

Use ref-returning calls as assignment places for compound assignments.

- Assignment targets that are ref-returning calls or ref-returning `operator[]` resolve to a
  shared temporary reference place; both `=` and compound assignments (`+=`, ...) go through it.
  This removes the duplicated special-case blocks and also covers `f() =` for indexed calls.
- Const ref returns/const methods still reject writes.
- 1 new unit test (404 total) and a ref_compound fixture (150 CTests). Build 476.
- Not yet: field writes through `f().field`, alias-based moved reads, formal borrow pass.

#### build 477 — 2026-11-30

Write fields through ref-returning calls.

- `f().field = value` and compound variants resolve the ref-returning base to a temporary
  reference place and append the field projection; assignment and compound assignment share the
  same mechanism.
- 1 new unit test (405 total) and a ref_field_write fixture (151 CTests). Build 477.
- Not yet: reads through `f().field`, alias-based moved reads, formal borrow pass.

#### build 478 — 2026-11-30

Read fields through ref-returning calls.

- Field access now resolves a ref-returning call/index base to a temporary reference place in
  read mode (const ref returns are allowed for reads), then appends the field projection.
- The ref_field_write fixture covers reads as well as writes/compound writes; 405 unit tests and
  151 CTests still pass. Build 478.
- Not yet: alias-based moved reads, formal borrow pass.

#### build 479 — 2026-11-30

Track partial moves of constant array elements.

- Moved place keys include constant indices (`local.iN`, unwrapping casts/conversions); moving
  `a[0]` no longer marks the whole array, and reading `a[1]` stays valid while `a[0]` is rejected
  until reassigned. Non-constant indices conservatively mark the whole local.
- 1 new unit test (406 total) and a moved_element fixture (152 CTests). Build 479.
- Not yet: alias-based moved reads, formal borrow pass.

#### build 480 — 2026-11-30

Index dynamic interface values.

- `i[0]` on an interface value dispatches the interface's single-index `operator[]` through the
  itable; value returns read normally, ref returns require `unsafe` and auto-dereference.
  Dynamic interface conversion now resolves operator members as well.
- 1 new unit test (407 total) and an interface_index fixture (153 CTests). Build 480.
- Not yet: writes through dynamic interface subscripts, alias-based moved reads, formal borrow pass.

#### build 481 — 2026-11-30

Write through dynamic interface ref subscripts.

- `i[0] = value` on an interface with a ref-returning operator[] dispatches through the itable and
  stores through the returned pointer; writes require unsafe and const ref subscripts are
  rejected. The ref assignment place resolver now handles interface bases.
- interface_index now covers ref reads and writes; 407 unit tests and 153 CTests pass. Build 481.
- Not yet: alias-based moved reads, formal borrow pass.

#### build 482 — 2026-11-30

Fix dynamic arrays of interface values.

- Interface value types now report a 3-word (data/itable/tag) size and pointer alignment, so
  `I[]` element strides and allocation sizes are correct. Dynamic array release uses a dedicated
  interface hook that destroys each element through its itable.
- 1 new unit test (408 total) and a dynamic_interface_array fixture (154 CTests). Build 482.
- Not yet: alias-based moved reads, formal borrow pass.

#### build 483 — 2026-11-30

Iterate user containers with for-in.

- `for x in c` / `for ref x in c` accept struct/class containers with `length()` and a single-index
  `operator[](isize)`; the length is read once, iteration uses calls, and `for ref` requires a
  ref-returning operator[].
- 1 new unit test (409 total) and a container_forin fixture (155 CTests). Build 483.
- Not yet: cursor-based (`next`/`current`) iteration, alias-based moved reads, formal borrow pass.

#### build 484 — 2026-11-30

Support dynamic array literals.

- `T[] a = { ... }` allocates a new dynamic array and stores each element; element assignment uses
  the normal RC/element-release paths. Empty literals allocate a zero-length array.
- 1 new unit test (410 total) and a dynamic_array_literal fixture (156 CTests). Build 484.
- Not yet: multi-dimensional arrays, cursor-based for-in, alias-based moved reads, formal borrow pass.

#### build 485 — 2026-11-30

Iterate cursor-based containers with for-in.

- `for x in c` accepts the `bool next()` + `T current()` cursor protocol, with an optional
  `iterator()` returning the cursor; `for ref` requires a ref-returning current(). Cursor
  for-in has no index binding.
- 1 new unit test (411 total) and a cursor_forin fixture (157 CTests). Build 485.
- Not yet: multi-dimensional arrays, alias-based moved reads, formal borrow pass.

#### build 486 — 2026-12-01

Compute copyability, movability, and default-construction predicates.

- `copyable(T)` / `movable(T)` / `has_default(T)` constraints now derive from fields, arrays,
  unions, variants and lifecycle hooks instead of returning true; manual structs without the
  matching hook fail the constraint.
- 1 new unit test (412 total) and a predicates fixture (158 CTests). Build 486.
- Not yet: `nocopy`/`nomove` modifiers, sendable/shareable derivation, multi-dimensional arrays,
  alias-based moved reads, formal borrow pass.

#### build 487 — 2026-12-01

Derive the `is_pod` predicate.

- `is_pod(T)` now rejects lifecycle-hook structs, non-POD fields, classes, interfaces, variants,
  dynamic arrays, delegates and weak handles, while keeping enums, numeric types, pointers and
  arrays of PODs true.
- predicates fixture covers `is_pod`; 412 unit tests and 158 CTests pass. Build 487.
- Not yet: `nocopy`/`nomove` modifiers, sendable/shareable derivation, multi-dimensional arrays,
  alias-based moved reads, formal borrow pass.

#### build 488 — 2026-12-01

Require a zero-argument constructor for class default capability.

- `has_default(C)` for a class now requires a declared zero-argument constructor; interfaces
  report false. Structs without lifecycle hooks still derive from fields.
- HIR predicate test extended; 412 unit tests and 158 CTests pass. Build 488.
- Not yet: `nocopy`/`nomove` modifiers, sendable/shareable derivation, multi-dimensional arrays,
  alias-based moved reads, formal borrow pass.

#### build 489 — 2026-12-01

Derive the nothrow predicates and propagate hook noexcept.

- `nothrow_moveable(T)` / `nothrow_default(T)` / `nothrow_assignable(T)` now derive from POD,
  handles, fields and lifecycle hooks; manual hooks must be declared noexcept. Class default
  construction is not nothrow.
- Lifecycle hook methods now carry their declared noexcept into HIR; destructors are implicitly
  noexcept.
- predicates fixture and HIR tests cover the predicates; 412 unit tests and 158 CTests pass.
  Build 489.
- Not yet: `nocopy`/`nomove` modifiers, sendable/shareable derivation, multi-dimensional arrays,
  alias-based moved reads, formal borrow pass.

#### build 490 — 2026-12-01

Align is_value/is_reference with the storage model.

- Dynamic arrays now report is_reference and not is_value; raw and function pointers report
  is_value; class and interface values remain references.
- predicates fixture and HIR tests cover both directions; 412 unit tests and 158 CTests pass.
  Build 490.

#### build 491 — 2026-12-01

Derive sendable and shareable capabilities.

- sendable(T) and shareable(T) now follow the structural rules: scalars, enums, pointers and
  POD fields are both; structs, unions, variants and static arrays recurse into their fields;
  class handles, interface values, dynamic arrays, weak handles and delegates are neither.
- predicates fixture and HIR tests cover both directions; 412 unit tests and 158 CTests pass.
  Build 491.

#### build 492 — 2026-12-01

Support static multi-dimensional array syntax.

- `T[m,n]` / `T[m,n,k]` fold into nested static arrays, and `a[i,j]` / `a[i,j,k]` append the
  matching index projections; bounds checks and nested aggregate initializers continue to work.
  User and interface multi-index `operator[]` calls report a clear unsupported diagnostic.
- 1 new unit test (413 total) and a static_multidim fixture (159 CTests). Build 492.
- Not yet: user/interface multi-index operator[], multi-dimensional dynamic arrays, `nocopy`/
  `nomove` modifiers, alias-based moved reads, formal borrow pass.

#### build 493 — 2026-12-01

Support 1-3 index user and interface operator[].

- `a[i, j]` / `a[i, j, k]` select user and interface operator[] declarations by arity and call
  them with all indices; ref-returning forms still drive assignment places (dynamic dispatch
  remains unsafe). Static arrays keep their nested projection lowering.
- 2 HIR tests extended and a multi_index_operator fixture (160 CTests); 413 unit tests pass.
  Build 493.

#### build 494 — 2026-12-01

Add nocopy/nomove struct modifiers.

- `nocopy struct` / `nomove struct` parse into type flags, feed the copyable/movable/is_pod
  predicates, reject copies in local initialization and assignment for nocopy values, and reject
  `move` on nomove values.
- 1 new unit test (414 total) and a nocopy_nomove fixture (161 CTests). Build 494.
- Not yet: copy/move enforcement across call arguments and returns, `nocopy`/`nomove` hook
  declaration checks, multi-dimensional dynamic arrays, alias-based moved reads, formal borrow
  pass.

#### build 495 — 2026-12-01

Enforce nocopy across arguments and returns.

- Passing a nocopy lvalue by value now requires an explicit move; returning a nocopy lvalue by
  value likewise requires `move`. Temps and moves stay allowed.
- nocopy_nomove fixture and HIR tests cover both directions; 414 unit tests and 161 CTests pass.
  Build 495.

#### build 496 — 2026-12-01

Add unit-level compile-time constants.

- `const T NAME = expr;` declarations evaluate in declaration order into manifest constants,
  work in later constant expressions and static array lengths, and lower to typed literals at
  use sites; duplicates, non-constant initializers and type mismatches are diagnosed.
- 1 new unit test (415 total) and a unit_constants fixture (162 CTests). Build 496.
- Not yet: runtime `unsafe` unit variables, multi-dimensional dynamic arrays, variant payload refs,
  alias-based moved reads, formal borrow pass.

#### build 497 — 2026-12-01

Add zero-initialized unsafe unit variables.

- `unsafe T name;` declarations at unit scope become zero-initialized defined globals; reads and
  writes require an `unsafe` block, only POD types are accepted, initializers are rejected, and
  names are resolved through the existing global read/write paths.
- 1 new unit test (416 total) and a unit_variables fixture (163 CTests). Build 497.
- Not yet: multi-dimensional dynamic arrays, variant payload refs, alias-based moved reads,
  formal borrow pass.

#### build 498 — 2026-12-01

Support variant payload ref and const ref bindings.

- `A(ref x)` / `A(const ref x)` bind the active payload as a scoped reference; writes through
  mutable ref bindings update the original scrutinee, const ref bindings reject writes, and ref
  bindings on non-addressable scrutinees are rejected.
- 1 new unit test (417 total) and a variant_payload_ref fixture (164 CTests). Build 498.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 499 — 2026-12-01

Support range for-in.

- `for x in a..b` and `for x in a..=b` iterate integer ranges with an optional `step`;
  endpoints are evaluated once, bounds share an integer type, and ref bindings are rejected.
- 1 new unit test (418 total) and a range_forin fixture (165 CTests). Build 499.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 500 — 2026-12-01

Allow String literal unit constants.

- `const String S = "..."` is a manifest constant; uses lower to the string literal, and member
  access materializes it into a read-only temporary. Non-literal or mismatched initializers are
  diagnosed.
- unit_constants fixture and HIR tests cover String constants; 418 unit tests and 165 CTests pass.
  Build 500.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 501 — 2026-12-01

Enforce complete manual-lifecycle declarations.

- A struct declaring any copy/move hook or destructor must now provide a destructor plus the copy
  and move hook sets unless it declares `nocopy`/`nomove`; declaring exempted hooks is rejected.
  Destructor-only fixtures and tests were migrated to `nocopy nomove`.
- 1 new unit test (419 total); 165 CTests pass. Build 501.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 502 — 2026-12-01

Support extend conformance declarations.

- `extend D with I1, I2;` adds interfaces to a struct or class; conformance checking, interface
  conversion, itables and dispatch see the extended set. Non-struct/class targets and duplicate
  conformances are diagnosed.
- parser/extend tests and an extend_conformance fixture; 420 unit tests and 166 CTests pass.
  Build 502.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 503 — 2026-12-01

Reject row iteration of static multi-dimensional arrays.

- `for x in m` on a static `T[m,n]` array is now a compile error, matching the spec rule that
  multi-dimensional static arrays have no row views; index-based loops remain available.
- HIR test extended; 420 unit tests and 166 CTests pass. Build 503.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 504 — 2026-12-01

Support nullable interface values.

- `null` converts to interface values; equality compares the data pointer, and interface dispatch
  checks for a null receiver and raises catchable `NullReferenceError`.
- interface_null fixture added; 420 unit tests and 167 CTests pass. Build 504.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 505 — 2026-12-01

Check null receivers on class method calls.

- Direct class method calls now null-check the receiver and raise catchable
  NullReferenceError before entering the method, matching interface dispatch.
- interface_null fixture covers class and interface null calls; 420 unit tests and 167 CTests
  pass. Build 505.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 506 — 2026-12-01

Accept `else:` as a match fallback arm.

- `else:` is parsed as the wildcard arm, equivalent to `_`, for constant and variant matches.
- match fixture exercises it; 420 unit tests and 167 CTests pass. Build 506.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 507 — 2026-12-01

Match class/interface null patterns.

- `match` on class and interface values accepts `null:` arms plus `else:`/`_`; type patterns are
  diagnosed as unsupported for now. Duplicate null/fallback arms are rejected.
- match_null fixture added; 420 unit tests and 168 CTests pass. Build 507.
- Not yet: class/interface type patterns, runtime tag/version checks for escaped payload refs,
  multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 508 — 2026-12-01

Implement byte and raw string literals.

- `b"..."` lowers to a `byte[]` RC block with decoded bytes (empty is rejected); `r"..."` keeps
  backslashes literally as a String. Prefix-aware delimiter handling supports block forms.
- string_prefixes fixture added; 420 unit tests and 169 CTests pass. Build 508.
- Not yet: `c"..."` C strings, class/interface type patterns, runtime tag/version checks for
  escaped payload refs, multi-dimensional dynamic arrays, alias-based moved reads, formal borrow
  pass.

#### build 509 — 2026-12-01

Implement `c"..."` C string literals.

- `c"..."` decodes to a NUL-terminated static C string and evaluates to `char*`; HIR/MIR carry
  a C-string constant and LLVM emits a private global. Non-codegen paths verify the pointer type.
- string_prefixes fixture covers extern `strlen(c"...")`; 420 unit tests and 169 CTests pass.
  Build 509.
- Not yet: class/interface type patterns, runtime tag/version checks for escaped payload refs,
  multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 510 — 2026-12-01

Allow a trailing semicolon on `#assert`.

- `#assert <cond>;` now parses, matching the documented directive form; the existing optional
  message form still works.
- directive test extended; 420 unit tests and 169 CTests pass. Build 510.
- Not yet: class/interface type patterns, runtime tag/version checks for escaped payload refs,
  multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 511 — 2026-12-01

Allow sizeof/alignof/offsetof in unit constants.

- Unit-level const initializers now evaluate `sizeof(T)`, `alignof(T)` and `offsetof(T, field)`
  through the manifest evaluator, so they can size arrays and seed later constants.
- unit_constants fixture extended; 420 unit tests and 169 CTests pass. Build 511.
- Not yet: class/interface type patterns, runtime tag/version checks for escaped payload refs,
  multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 512 — 2026-12-01

Allow null pointer unit constants.

- Unit-level const can now declare pointer/function-pointer/delegate types initialized with
  `null`; non-null initializers are rejected.
- unit_constants fixture extended; 420 unit tests and 169 CTests pass. Build 512.
- Not yet: class/interface type patterns, runtime tag/version checks for escaped payload refs,
  multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 513 — 2026-12-01

Support integer range match patterns.

- `a..b` / `a..=b` arms lower to an if-chain over a materialized scrutinee, with constant and
  fallback arms mixed in; non-integer scrutinees are rejected.
- match_range fixture added; 420 unit tests and 170 CTests pass. Build 513.
- Not yet: class/interface type patterns, match guards, runtime tag/version checks for escaped
  payload refs, multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 514 — 2026-12-01

Add String.cstr.

- `String.cstr()` allocates a NUL-terminated byte copy through a generated runtime helper and
  returns `char*`, enabling C interop without an implicit String conversion.
- string_prefixes fixture covers `strlen(normal.cstr())`; 420 unit tests and 170 CTests pass.
  Build 514.
- Not yet: class/interface type patterns, match guards, runtime tag/version checks for escaped
  payload refs, multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 515 — 2026-12-01

Support match guards for constant and range arms.

- `<pattern> if <bool>` guards lower into the if-chain after pattern matching; guard failure
  continues to later arms. Variant guards remain unsupported.
- match_guard fixture added; 420 unit tests and 171 CTests pass. Build 515.
- Not yet: variant guards, class/interface type patterns, runtime tag/version checks for escaped
  payload refs, multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 516 — 2026-12-01

Support guards on nullable match arms.

- Class/interface null arms and fallback arms accept guards; guarded duplicate null arms are
  allowed, and the scrutinee is materialized so multiple arms can inspect it. Variant guards
  remain unsupported.
- match_null_guard fixture added; 420 unit tests and 172 CTests pass. Build 516.
- Not yet: variant guards, class/interface type patterns, runtime tag/version checks for escaped
  payload refs, multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 517 — 2026-12-01

Support is/as on static interface values.

- `i is C` and `i as C` now work when `i` has a static interface type, using the same dynamic
  tag checks as dynamic interface values; static source interface conformance is checked at
  compile time.
- static_interface_is_as fixture added; 420 unit tests and 173 CTests pass. Build 517.
- Not yet: variant guards, class/interface type patterns, runtime tag/version checks for escaped
  payload refs, multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 518 — 2026-12-01

Support is/as on class handles.

- `c is C` is true exactly when the handle is non-null (classes have no inheritance); unrelated
  class targets are constant false, interface targets use conformance. `c as C` is identity and
  `c as I` upcasts to the interface value.
- class_is_as fixture added; 420 unit tests and 174 CTests pass. Build 518.
- Not yet: variant guards, class/interface type patterns, runtime tag/version checks for escaped
  payload refs, multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 519 — 2026-12-01

Make impossible interface/class `is` checks constant false.

- When the tested class cannot conform to the interface (or is an unrelated class), `is` now
  yields false instead of a compile error, matching exact-class/interface semantics; the value is
  still consumed.
- class_is_as fixture extended; 420 unit tests and 174 CTests pass. Build 519.
- Not yet: variant guards, class/interface type patterns, runtime tag/version checks for escaped
  payload refs, multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 520 — 2026-12-01

Support class/interface match type patterns.

- `Type name` / `Type _` arms bind a handle/view when the scrutinee is non-null and has the exact
  class type (or conforms for interface patterns); null/else arms can be mixed in. Guards on type
  patterns and variant guards remain unsupported.
- match_type_pattern fixture added; 420 unit tests and 175 CTests pass. Build 520.
- Not yet: variant/type-pattern guards, runtime tag/version checks for escaped payload refs,
  multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 521 — 2026-12-01

Require const ref returns from const methods.

- Const struct/class methods and const interface methods now reject mutable `ref` returns;
  `const ref` returns remain valid. Mutable-ref operator fixtures were adjusted to non-const
  methods.
- 1 new unit test (421 total); 175 CTests pass. Build 521.
- Not yet: variant/type-pattern guards, runtime tag/version checks for escaped payload refs,
  multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 522 — 2026-12-01

Support trailing default arguments.

- Free functions and methods accept trailing by-value default arguments; calls fill missing
  arguments statically. Defaults must be compile-time constants and are rejected on constructors,
  interfaces, lambdas, extern/export declarations, generic declarations, ref parameters, and
  non-trailing positions.
- default_params fixture and HIR tests added; 422 unit tests and 176 CTests pass. Build 522.
- Not yet: variant/type-pattern guards, runtime tag/version checks for escaped payload refs,
  multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 523 — 2026-12-01

Add String content equality.

- `==` / `!=` on two String values compare length and bytes through a generated runtime helper;
  mixed String/non-String comparisons stay errors.
- string_equality fixture added; 422 unit tests and 177 CTests pass. Build 523.
- Not yet: variant/type-pattern guards, runtime tag/version checks for escaped payload refs,
  multi-dimensional dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 524 — 2026-12-01

Support guards on class/interface type patterns.

- Nullable matches now lower to a sequential done-flag chain, so type-pattern bindings, guards,
  null arms, and fallbacks can appear in any order; guard failure continues to later arms.
  Variant guards remain unsupported.
- match_type_guard fixture added; 422 unit tests and 178 CTests pass. Build 524.
- Not yet: variant guards, runtime tag/version checks for escaped payload refs, multi-dimensional
  dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 525 — 2026-12-01

Add for-move over arrays.

- `for move x in a` transfers class/interface/delegate/dynamic-array/weak elements out of static
  and dynamic arrays (source slots are cleared); hook-bearing structs, ranges, user containers and
  cursors are rejected for move iteration for now.
- for_move fixture added; 422 unit tests and 179 CTests pass. Build 525.
- Not yet: variant guards, runtime tag/version checks for escaped payload refs, multi-dimensional
  dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 526 — 2026-12-01

Support String +=.

- `s += t` lowers to String concatenation and assignment, complementing the existing binary `+`;
  non-String operands are rejected.
- string_equality fixture extended; 422 unit tests and 179 CTests pass. Build 526.
- Not yet: variant guards, runtime tag/version checks for escaped payload refs, multi-dimensional
  dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 527 — 2026-12-01

Fix range for-in index bindings.

- `for i, x in a..b` now binds `i` as a zero-based isize counter and `x` as the range value,
  matching the sequence index rule; the index is advanced with the step.
- range_forin fixture extended; 422 unit tests and 179 CTests pass. Build 527.
- Not yet: variant guards, runtime tag/version checks for escaped payload refs, multi-dimensional
  dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 528 — 2026-12-01

Allow for-move over user containers.

- `for move x in c` now works when the container's operator[](isize) returns ref; each element is
  moved through the reference and cleared. Hook-bearing struct elements are still rejected.
- for_move fixture extended; 422 unit tests and 179 CTests pass. Build 528.
- Not yet: variant guards, runtime tag/version checks for escaped payload refs, multi-dimensional
  dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 529 — 2026-12-01

Allow for-move over cursors.

- `for move x in cursor` now works when current() returns ref; each element is moved through the
  reference and cleared. Hook-bearing struct elements are still rejected.
- for_move fixture extended; 422 unit tests and 179 CTests pass. Build 529.
- Not yet: variant guards, runtime tag/version checks for escaped payload refs, multi-dimensional
  dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 530 — 2026-12-01

Allow for-move over ranges.

- `for move x in a..b` binds generated values like a value iteration; there is no source storage
  to clear.
- range_forin fixture extended; 422 unit tests and 179 CTests pass. Build 530.
- Not yet: variant guards, runtime tag/version checks for escaped payload refs, multi-dimensional
  dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 531 — 2026-12-01

Add explicit Weak<T> values.

- `Weak<T>` lowers to the existing weak-reference representation (class argument only); locals
  can hold weak handles, be assigned from classes/null, and call `upgrade()`. Null assignments to
  managed locals now release their previous value instead of being treated as zero-init.
- weak_type fixture added; 422 unit tests and 180 CTests pass. Build 531.
- Not yet: variant guards, runtime tag/version checks for escaped payload refs, multi-dimensional
  dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 532 — 2026-12-01

Add lexicographic String ordering.

- `<`, `<=`, `>` and `>=` on String values compare bytes through a generated runtime helper that
  returns -1/0/1 and then applies the signed predicate.
- string_equality fixture extended; 422 unit tests and 180 CTests pass. Build 532.
- Not yet: variant guards, runtime tag/version checks for escaped payload refs, multi-dimensional
  dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 533 — 2026-12-01

Decode byte and Unicode escapes in string literals.

- HIR string decoding now expands `\xNN`, `\u{...}`, rejects unknown escapes, and rejects NUL in
  `c"..."`; the lexer still performs its own range/validity diagnostics.
- string_prefixes fixture extended; 422 unit tests and 180 CTests pass. Build 533.
- Not yet: variant guards, runtime tag/version checks for escaped payload refs, multi-dimensional
  dynamic arrays, alias-based moved reads, formal borrow pass.

#### build 534 — 2026-12-01

Support guards on variant patterns.

- Variant guards lower to a sequential done-flag chain that binds payload values, evaluates the
  guard, and continues to later arms on failure; exhaustive unguarded coverage emits an
  unreachable tail. Ref payload bindings with guards remain unsupported.
- variant_guard fixture added; 422 unit tests and 181 CTests pass. Build 534.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 535 — 2026-12-01

Support ref payload bindings in guarded variant matches.

- Guarded variant arms accept `ref`/`const ref` payload bindings that point at the original
  scrutinee; a matched arm no longer falls into an unreachable tail. Exhaustive guarded matches
  may still need a trailing return for the conservative return-path analysis.
- variant_guard fixture extended; 422 unit tests and 181 CTests pass. Build 535.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 536 — 2026-12-01

Support declaration lists.

- `T a = ..., b = ...;` parses into one declaration with extra declarators; HIR lowers them as a
  flat statement group with no extra lexical scope. `for (int i = 0, j = n; ...)` works; `auto`
  declaration lists are rejected.
- multi_declarators fixture added; 422 unit tests and 182 CTests pass. Build 536.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 537 — 2026-12-01

Allow enum constants as unit-level const values.

- `const Color C = Color.Green;` evaluates enum variant field expressions into manifest integers
  and lowers uses as enum-typed integer literals.
- unit_constants fixture extended; 422 unit tests and 182 CTests pass. Build 537.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 538 — 2026-12-01

Support compound assignment and increments on global scalars.

- `unsafe` unit/extern scalar variables accept `+=`, `-=`, etc. and `++`/`--` by lowering a
  global read, binary operation, and global store; unsafe access rules still apply.
- unit_variables fixture extended; 422 unit tests and 182 CTests pass. Build 538.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 539 — 2026-12-01

Allow pointer arithmetic compound assignment on globals.

- `unsafe` global pointer variables accept `++`/`--` and `+=`/`-=` with integer offsets by
  treating them as pointer arithmetic instead of requiring matching operand types.
- unit_variables fixture extended; 422 unit tests and 182 CTests pass. Build 539.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 540 — 2026-12-01

Support taking the address of unit/extern globals.

- `&global` now lowers to a global-address rvalue and yields a pointer to the variable; the
  resulting pointer can be stored, passed, and dereferenced under normal unsafe rules.
- unit_variables fixture extended; 422 unit tests and 182 CTests pass. Build 540.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 541 — 2026-12-01

Support field/index access on unit/extern globals.

- `g.field`, `g[i]`, and `&g.field` lower through a temporary pointer produced by `&global`, then
  use the normal place machinery for reads, writes, and compound assignment.
- global_members fixture added; 422 unit tests and 183 CTests pass. Build 541.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 542 — 2026-12-01

Allow for-move over hook-bearing struct arrays.

- Array move iteration now calls the element move-assignment hook for structs with lifecycle
  hooks (the loop binding is zero-initialized once and assigned through the hook each iteration).
- for_move_hook fixture added; 422 unit tests and 184 CTests pass. Build 542.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 543 — 2026-12-01

Allow for-move over hook-bearing struct containers and cursors.

- User containers (ref operator[]) and cursors (ref current()) now move hook-bearing struct
  elements through the move-assignment hook, with the loop binding zero-initialized once.
- for_move_hook_containers fixture added; 422 unit tests and 185 CTests pass. Build 543.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.

#### build 544 — 2026-12-01

Move fresh temporaries into managed locals.

- A managed local initialized from a compiler temporary (new/call/literal result) now takes
  ownership with a move and clears the temporary, instead of retaining a second strong reference.
  This fixes delayed class destruction and makes Weak<T>.upgrade see expired targets promptly.
- weak_type fixture extended; 422 unit tests and 185 CTests pass. Build 544.
- Not yet: runtime tag/version checks for escaped payload refs, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.
- Not yet: `nocopy`/`nomove` hook declaration checks, multi-dimensional dynamic arrays,
  alias-based moved reads, formal borrow pass.
- Not yet: multi-dimensional dynamic arrays, `nocopy`/`nomove` modifiers, alias-based moved
  reads, formal borrow pass.
- Not yet: `nocopy`/`nomove` modifiers, multi-dimensional arrays, alias-based moved reads,
  formal borrow pass.
- Not yet: `nocopy`/`nomove` modifiers, sendable/shareable derivation, multi-dimensional arrays,
  alias-based moved reads, formal borrow pass.

#### build 545 — 2026-12-01

Release managed locals at scope end.

- Sequential statement wrappers (pending materialization, hook-initialized declarations, for-in
  counter init/step, range-pattern init) are now statement groups instead of blocks, so the
  temporaries they declare belong to the enclosing scope's lifetime.
- MIR tracks per-function block scopes: class / interface / dynamic-array / delegate / weak
  locals declared in a nested block are released and cleared when that block exits through any
  path (fallthrough, break, continue, return, unwind) and are skipped by the return-time pass.
- Scope-drop emission guards terminated blocks and stale ids; block-scoped struct destructors
  now run at block end instead of leaking to return.
- block_scope_rc fixture added (nested blocks, loop re-entry, break, interface alias, null
  assignment); 186 CTests pass.
- Not yet: variant payload drop/copy, struct fields holding managed handles dropped as a unit,
  BorrowGuard, multi-dimensional dynamic arrays, para fiber runtime, stdlib bootstrap.

#### build 546 — 2026-12-01

Give variant payloads and aggregate values a real lifecycle.

- `TypeTable::needs_lifecycle` is the single recursive predicate for "this value tree owns
  managed handles" (class/interface/weak/delegate/dynamic array; struct fields; variant
  payloads; static array elements). MIR, codegen and the MIR verifier share it.
- MIR treats managed aggregates (variant, struct without a user destructor, static array) as
  managed storage: entry zero-initialization, retain on assign, release of the overwritten
  value, release at return and scope exit, and move as bitwise transfer plus source clear.
  Whole-value retain/release operands that are `null` constants are skipped (a no-op).
- Codegen emits one internal helper per aggregate type (`muc_rt_{retain,release}_value_<id>`):
  variants switch on the i32 tag and touch only the active payload; structs walk managed
  fields; static arrays loop over elements; a struct with a user destructor runs it on release
  and keeps copies bitwise (the user's copy hooks own the deep copy). Flat handle release is a
  single `emit_release_at`, now also used by class field drops (previously class fields of
  dynamic-array/interface/delegate type were never released) and by dynamic array element
  drops of aggregate element type.
- Spill slots for non-place operands are allocated in the entry block so frames stay static
  (an inner-block alloca turns the frame dynamic and pulls in the MSVC-style `__chkstk`
  prologue that MinGW cannot link); interface release diamonds keep the enclosing block's
  reachability intact (no PHI mismatch).
- type_table unit test for the predicate; variant_rc fixture (payload init/reset/overwrite,
  nested Option<Option<C>>, struct field, class field, static array, match value binding);
  187 CTests pass.
- Not yet: BorrowGuard, multi-dimensional dynamic arrays, para fiber runtime, stdlib bootstrap.

#### build 547 — 2026-12-01

Count-based borrow guards for ref iteration.

- Class objects and dynamic arrays gain an active-borrow word (class objects carry it after
  the fields; the dynamic array header is now [rc, len, borrow, data@24]). The new
  `BorrowConflictError` is a builtin raisable and catchable error class.
- `for ref` / `for const ref` over a class or dynamic-array value acquires one guard for the
  loop's scope (retain + count increment) and releases it through the ordinary scope-exit
  paths, so fallthrough, `break`, `continue`, `return` and exception unwinding all balance
  the count. Static arrays, ranges and struct containers need no guard.
- Non-const class methods — except the borrow-only surface (`operator[]`, the
  `iterator`/`next`/`current` cursor protocol) and construction/destruction — and `ref` /
  `move ref` free-function parameters of reference storage check the count on entry and raise
  `BorrowConflictError` before mutating.
- MIR gains BorrowAcquire/BorrowRelease/BorrowCheck statements (codegen, printer, verifier);
  the must-initialization analysis seeds dead blocks with the universal set so unreachable
  step blocks cannot poison joins.
- borrow_guard and borrow_guard_array fixtures; 189 CTests pass.
- Not yet: cursor chains carrying stdlib BorrowGuards, shared-container gates,
  multi-dimensional dynamic arrays, para fiber runtime, stdlib bootstrap.

#### build 548 — 2026-12-01

Multi-dimensional dynamic arrays (`T[,]`, `T[,,]`).

- `dynamic_array_of` takes the rank (1-3, part of the type identity); the type syntax
  accepts `[]`, `[,]` and `[,,]`.
- The dynamic array header is now `{ rc, total, active borrows, d0 .. d(r-1) }`; data starts
  at `24 + 8*rank`. The release hooks take the data offset as an argument, so one
  implementation serves every rank.
- `new T[m]` / `new T[m,n]` / `new T[m,n,k]` allocates a rectangular block (row-major,
  zero-initialized) and stores the dimensions.
- Subscripts take one index per dimension (`a[i,j]`, `a[i,j,k]`) with a per-dimension bounds
  check; row views are rejected (`E_SEMA` "needs n indices"). `length()`, `length(i)` and
  `length(i,j)` implement the prefix-length interface with bounds-checked prefixes.
- `for-in` over rank > 1 dynamic arrays is rejected (no row view), matching static arrays.
- dynamic_multidim fixture; 190 CTests pass.
- Not yet: rank > 3, multi-dim literals, cursor chains carrying stdlib BorrowGuards,
  shared-container gates, para fiber runtime, stdlib bootstrap.

#### build 549 — 2026-12-01

Accept nameless unit headers.

- `unit;`, `public unit;`, `internal unit;` and `private unit;` parse per S15.3.R01.3; the
  unit gate visibility is recorded on the program for loader/HIR enforcement.
- 190 CTests pass.
- Not yet: qualified names (`a.b.T`), unit gate enforcement, `-I` roots with the default
  `libs` library root, stdlib bootstrap.

#### build 550 — 2026-12-01

Library search roots and the first stdlib unit.

- `muc -I DIR` (repeatable, also `-IDIR`) adds library search roots; the default `libs`
  root is always appended. `use a.b` resolves to `<root>/a/b.mu` when it is not found next
  to the using unit or the entry unit (S15.3.R01.6).
- Unit full names are path-derived below the search root they were found in.
- Function declarations reuse an existing module declaration with the same signature, so a
  user `extern void* malloc(usize)` binds to the runtime's `malloc` instead of a uniquified
  `malloc.8`.
- `libs/std/mem.mu` provides `mu_alloc` / `mu_free` (S13.2, allocator family names); the
  stdlib_mem fixture builds and runs through `use std.mem`.
- 191 CTests pass.
- Not yet: qualified names (`a.b.f`), unit gate enforcement, std.string/option/result/fmt.

#### build 551 — 2026-12-01

Unit-qualified names.

- Type positions accept dotted type names (`a.b.T`), and the declaration heuristic recognizes
  `a.b.T x`; the type resolves to a symbol in the named unit (public anywhere, internal only
  within the same library, private units/symbols never) — S15.3.R03.
- Calls resolve `a.b.f(args)` to a visible function in the named unit without a `use`
  re-export; argument building, defaults and returns-ref handling match plain calls.
- Unit full names are always the path below the search root; a header name is only validated
  against the file stem.
- qualified_names fixture (qualified struct type + function calls across units); 192 CTests
  pass.
- Not yet: qualified construction (`a.b.T(...)`), qualified consts/globals, loading units
  referenced only by qualified names (the loader still walks `use` edges), unit gates.

#### build 552 — 2026-12-01

Enforce unit gates.

- `use` rejects private units and internal units from another library (S15.3.R02.3); the
  library of a unit is the first dotted segment of root-based names, and ad-hoc
  single-segment units share the entry directory's library.
- Name resolution applies the same gate: effective visibility is the minimum of the
  declaration, the unit gate, and the library boundary (S15.3.R01.4).
- The loader computes a unit's full name before resolving its dependencies so gate messages
  and checks have it available.
- cli_check_private_unit_rejected and cli_check_internal_unit_cross_library_rejected
  (WILL_FAIL) cover the gates; the loader unit test now declares `public unit`.
- 194 CTests pass.
- Not yet: qualified construction/consts, qualified-name discovery in the loader,
  std.string/option/result/fmt.

#### build 553 — 2026-12-01

Add std.string.

- `libs/std/string.mu` provides byte-oriented helpers over the builtin `String`:
  `starts_with`, `ends_with`, `index_of`, `contains`, `repeat` (S02, lib_spec unit map).
- stdlib_string fixture; 195 CTests pass.
- Not yet: UTF-8 decoding/iteration, `join`/`split` (need collections), qualified
  construction/consts, std.option/result/fmt.

#### build 554 — 2026-12-01

Sealed interfaces.

- `sealed interface` / `open interface` parse (contextual modifiers, `open` is the
  default); a sealed interface's direct sub-interfaces must be sealed and its implementers
  must live in the same library (S09.3.R01.6, S15.3.R07).
- Match exhaustiveness over a sealed interface value enumerates the visible class
  implementers (struct implementers have no dynamic values) plus an explicit `null` arm;
  a `_` arm is still required when the family has non-public implementers. Open interfaces
  keep requiring a `_` arm (S05.3).
- sealed_interface fixture plus must-fail tests for a missing implementer, a missing null
  arm, a non-sealed sub-interface, and a cross-library implementer; 200 CTests pass.
- Not yet: const generic arguments, qualified construction/consts, payload-ref tag checks,
  para capture checks.

#### build 555 — 2026-12-01

Const generic arguments.

- `<N: isize>` declares a compile-time value parameter on structs/classes (S10.3.R10);
  use sites take integer arguments (`Buf<3>`) positionally mixed with type arguments
  (`Pair<T, N>`); value arguments are evaluated through the manifest-constant machinery.
- Instances are keyed by type and value arguments, so `Buf<3>` and `Buf<5>` are distinct
  types with their own layout; field array lengths resolve `N` through the value bindings.
- const_generics fixture (sizes, indexing, mixed parameters); 201 CTests pass.
- Not yet: value parameters on interfaces/functions, value-parameter constraints,
  qualified construction/consts, payload-ref tag checks, para capture checks.

#### build 556 — 2026-12-01

Qualified construction and qualified-name discovery.

- `a.b.T(...)` builds a struct literal from the named unit (visibility and library rules
  match other qualified references); class construction keeps using `new a.b.C(...)`.
- The parser records dotted prefixes from type positions and expression chains; the loader
  treats them as candidate units, so qualified references work without a `use` edge
  (S15.3.R03.3). A prefix that names no file is not an error.
- qualified_no_use fixture (struct construction and call with no `use`); 202 CTests pass.
- Not yet: qualified consts/globals, payload-ref tag checks, para capture checks.

#### build 557 — 2026-12-01

Runtime tag checks for scoped payload refs.

- A `ref`/`const ref` payload binding re-checks the variant's active tag at every use; a
  mismatch (the scrutinee was reassigned through an alias during the arm) raises
  BorrowConflictError (S03.5.R05/R06). Without a tag change the binding stays valid.
- MIR gains TagCheckStmt (codegen, printer, verifier); the HIR builder tracks checked
  bindings per arm and materializes the check ahead of each use.
- variant_payload_tagcheck fixture; 203 CTests pass.
- Not yet: para capture checks, qualified consts/globals.

#### build 558 — 2026-12-01

Compile-time `para` capture checks.

- Captures collected while building each `para` section must be sendable and copyable;
  `this` cannot be captured; single-threaded builds reject `para` (S16). Applies to `para`
  statements and `para` expressions (`para for` still lowers to a sequential for-in and is
  checked with the runtime milestone).
- para_capture_not_sendable and para_capture_this must-fail tests; 205 CTests pass.
- Not yet: the fiber runtime (`para` stays sequential), qualified consts/globals.

#### build 559 — 2026-12-01

Fix the Win64 C ABI for by-value aggregates.

- LLVM's backend lowers raw aggregate IR element-wise (an 8-byte struct goes into two i32
  registers, a 16-byte struct into four), diverging from the MS ABI that MinGW gcc
  implements. The codegen now coerces like clang's frontend: aggregates up to 8 bytes pass
  as an integer of the same size, larger ones by reference (byval parameters, sret returns),
  for `extern`/`export` functions and their call sites.
- C-compatible types now include POD structs, unions, and fixed arrays (S17.1.R03): the
  predicate is one recursive definition (no managed fields, no manual lifecycle hooks);
  `void` returns are accepted for extern declarations.
- `T[N] as T*` array-to-pointer decay is supported for explicit casts (S17.1.R03.1).
- cli_abi_c_structs builds a Mulan object and links it against a C helper to check scalars,
  struct/enum/union by value (both coercion paths), varargs, a C callback through a Mulan
  function pointer, and `export` functions/variables; 206 CTests pass.
- Not yet: aggregate coercion for indirect C function-pointer calls and variadic aggregate
  arguments.

#### build 560 — 2026-12-01

Import cstd: ISO C raw bindings.

- `libs/cstd/stdlib.mu`, `string.mu`, `stdio.mu` and `math.mu` declare the ISO C functions
  and variables with their exact C names and ABI (L1 bindings, call sites stay unsafe).
- cstd_basics fixture (malloc/memset/memcpy/strlen/sqrt/free through `use cstd.*`);
  207 CTests pass.
- Not yet: cstd.stdint typedefs (needs type aliases), cstd.time, aggregate coercion for
  indirect C function-pointer calls.

#### build 561 — 2026-12-01

Restore `is` patterns and unit-scoped generic functions.

- `if v is Some` tests a variant's active alternative; `if v is Some(x) { ... }` also binds
  the payload inside the then-branch; `if o is C c { ... }` tests and binds a class/interface
  view. Bindings are if-condition-only (S05.2).
- Generic functions are unit-scoped: same-name helpers in different units coexist
  (`std.option.unwrap_or` and `std.result.unwrap_or`); calls pick the candidate whose
  variant-shaped first parameter matches the argument (Option vs Result), and generic
  inference binds type parameters inside `Option<T>` / `Result<T, E>` parameters.
- libs/std/option.mu and libs/std/result.mu provide is_some/is_none/unwrap_or and
  is_ok/is_err/unwrap_or; stdlib_option_result and is_pattern fixtures; 209 CTests pass.
- Not yet: `is` bindings in while conditions, `match`-integrated `is` binding.

#### build 562 — 2026-12-01

Add extension methods (`extend T { ... }`) and the stdlib Option/Result method sets.

- `extend T { ... }` attaches methods to a struct, class, user variant, or the builtin
  `Option<T>` / `Result<T, E>`; the conformance form `extend T with I;` is unchanged.
- Extension methods lower to ordinary functions whose first parameter is `this` (the class
  handle for classes, `T*` for value types); `match this` reads the pointed-to value through
  the same implicit dereference as member access. `const` follows member-method rules.
- Builtin generic extensions are monomorphized per concrete instantiation; user generic
  extension targets are rejected for now. Extension methods never become members.
- New builtin error class `InvalidOperationError` (an `Error`), constructible with no
  arguments for library-level failure paths (`Option.unwrap` / `Result.unwrap`).
- libs/std/option.mu and libs/std/result.mu expose is_some/is_none/unwrap_or/unwrap and
  is_ok/is_err/unwrap_or/unwrap as methods; the free functions delegate to them.
- extend_methods and stdlib_option_methods fixtures; 211 CTests pass.
- Not yet: extension methods with their own type parameters, user generic targets,
  extension overloads.

#### build 563 — 2026-12-02

Implement transparent type aliases (`type Name<T, ...> = TypeExpr;`).

- Unit-level `type` declarations parse with generic parameters, constraints, and
  `<N: isize>` value parameters (S10.3.R06); `type` stays a contextual keyword.
- Aliases expand at use sites in type positions, generic arguments, `sizeof`/`alignof`,
  qualified names (`a.b.Alias`), and parameter/field/local types. Expansion binds the
  alias parameters through the existing type/value binding machinery and checks the
  stated constraints; recursion past 256 levels is a compile error.
- Aliases are transparent: no new nominal type, layout, or constructible value; a name
  that collides with a type, another alias, or a builtin type name is rejected.
- New `libs/cstd/stdint.mu` fixed-width ISO C aliases (`int8_t`..`uint64_t`, `intptr_t`,
  `uintptr_t`, `intmax_t`, `uintmax_t`); `int8_t` is `char` (the signed 8-bit primitive).
- type_aliases and cstd_stdint fixtures plus an alias_recursive must-fail test;
  214 CTests pass.
- Follow-up test (2026-12-02): type_alias_dynamic_fn covers `dynamic I` alias targets,
  `dynamic Alias`, aliases of generic interfaces, and function-pointer/delegate aliases;
  215 CTests pass.
- Not yet: aliases as value constructors (intentionally rejected), partial application.

#### build 564 — 2026-12-02

Scope unit-level constants per unit, support qualified const/global access, and require `use`
for every qualified name.

- Unit-level constants now live in a per-unit symbol table (`manifest_symbols_`): the same
  name may be declared in different units, visibility follows the unit gate and `use`
  closure, and an unqualified reference that sees two candidates reports ambiguity. This
  removes the previous cross-unit leak of private constants and the false duplicate error.
- Qualified references now cover constants and unsafe unit variables (`a.b.CONST`,
  `a.b.global` read/write/member/subscript); the target unit must be directly `use`d.
- Qualified type, function, construction, constant, and global lookups all require a direct
  `use` edge; the loader no longer auto-loads units discovered only from qualified
  references (S15.3.R03.3 was rewritten accordingly). A missing `use` is a compile error.
- New fixtures: qualified_const_global, qualified_same_name (success);
  use_private_const, ambiguous_shared, units/no_use (must-fail). 219 CTests pass.
- Not yet: extension methods still ignore the declaring unit's visibility/use edge.

#### build 565 — 2026-12-02

Allow same-named unsafe unit globals in different units.

- Language-level unit variables now get an internal mangled linker name
  (`__mug_u<unit>_<name>`) so two units may each declare `unsafe int counter;`; the
  source name stays the visibility key and qualified access resolves to the defining
  unit's symbol. `extern`/`export` variables keep their exact C symbol names.
- Unqualified lookup reports an ambiguous-global error when two visible units define
  different symbols with the same name; duplicates are only rejected within a unit.
- All global reads/writes/address-of sites now use the resolved linker symbol.
- New fixtures: qualified_same_globals (success) and ambiguous_globals (must-fail);
  221 CTests pass.
- Not yet: extension methods still ignore the declaring unit's use edge.

#### build 566 — 2026-12-02

Gate extension methods behind their declaring unit's `use` edge and keep them out of
conformance.

- Extension methods record their declaring unit; lookup (`obj.m()`, unqualified
  `m()` on `this`, iterator/length protocols, method-type guessing) only sees them when
  that unit is directly used and passes the unit gate/library rules. An invisible
  extension reports `extension method 'm' is not visible; add 'use X;'`.
- Extension methods are never members: interface conformance synthesis, `dynamic I`
  method tables, and default-method synthesis ignore them.
- New ext_units fixtures (visible call, indirect-load must-fail, no-use must-fail) and an
  extend_method_not_conformance must-fail probe; 225 CTests pass.
- Not yet: extension methods still have no per-method visibility (unit gate only).

#### build 567 — 2026-12-02

Allow extension methods to declare their own type parameters.

- `extend T { U map<U>((T) => U f) const { ... } }` parses (type parameters and
  constraints, same syntax as member methods) and resolves through the generic-method
  machinery; the target type's parameters and the method's parameters are both bound.
- Generic inference now descends into function/delegate, pointer, and array types, so
  `Option<U> map<U>((T) => U f)` infers `U` from the function argument.
- Builtin generic extensions register their per-instance parameter bindings; extension
  visibility applies to generic extension methods as well.
- std.option/std.result gain `map` (built on the new inference); extend_methods fixtures
  cover user struct/variant/option cases and invisible generic extensions.
- 227 CTests pass.
- Not yet: user-defined generic extension targets and extension overloads.

#### build 568 — 2026-12-02

Allow extension methods on user-defined generic structs and classes.

- `extend Holder<T> { ... }` records a generic target; each concrete instance
  (`Holder<int>`) monomorphizes the extension methods with the target's type arguments,
  including methods that declare their own type parameters.
- Target validation: the name must be a generic struct/class, the parameter count must
  match, and target parameters must be plain type names; generic targets with value
  parameters or qualified generic names are rejected in 0.1.
- Extension methods registered on generic instances follow the declaring unit's use edge
  and never satisfy members/conformance, as before; class targets receive the handle as
  `this`.
- New fixtures: extend_generic_targets, uge_units (visible + requires-use), and three
  must-fail target-validation probes; 233 CTests pass.
- Not yet: generic targets with value parameters, qualified generic targets, extension
  overloads.

#### build 569 — 2026-12-02

Resolve same-named extension methods by `use` visibility instead of rejecting at
registration.

- Two units may each extend the same target with the same method name (member and
  generic variants alike, including builtin Option/Result instances). Registration
  keeps the first as the primary entry and stores the rest as candidates.
- Call resolution considers only visible candidates: exactly one visible is used, two
  or more is an ambiguous-extension error, none visible reports which unit to import.
  Same-unit duplicate declarations remain compile errors.
- Constructor and operator overload resolution are unchanged.
- Generic method instances include the declaring unit in their cache/mangling key so
  same-named generic extensions never share an instance.
- Build: compile hir_builder.cpp with `-Wa,-mbig-obj` on MinGW; the TU now exceeds
  COFF relocation limits.
- New coex_units fixtures (plain, generic, builtin Option; success and ambiguous cases);
  241 CTests pass.

#### build 570 — 2026-12-02

Support generic type names from other units and qualified generic instances.

- Local declarations of imported generic types parse (`Holder<int> h = ...`): the
  statement heuristic recognizes `<...>` followed by a declarator.
- `a.b.G<int>` resolves through the named unit (which must be directly used) and
  `a.b.G<T>` works as a generic extension target; generic type visibility now follows
  the `use` edge instead of leaking through indirect loads.
- Recursive type aliases are diagnosed at the first revisit instead of exhausting the
  stack on the way to the 256-level limit.
- New generic_units fixtures (imported/qualified names, qualified extension target,
  requires-use must-fail); 243 CTests pass.
- Not yet: explicit method type arguments, value parameters on functions/methods.

#### build 571 — 2026-12-02

Support explicit method type arguments (`x.m<T>(...)`).

- The postfix parser accepts `<...>` between a field/method name and its call, attaching
  the lowered types to the call (S10.4.R05.1).
- `resolve_generic_method` binds prefix explicit type arguments before inference;
  remaining parameters are still inferred. A non-generic method called with type
  arguments is a compile error.
- Works for declared generic methods, extension generic methods, and monomorphized
  builtin extensions (`o.map<int>(f)`).
- explicit_method_type_args fixture plus a non-generic must-fail probe; 245 CTests pass.
- Not yet: value parameters on functions/methods.

#### build 572 — 2026-12-02

Support `<N: isize>` value parameters on free functions and methods.

- `FuncDecl` gains `value_params`; function, struct/class method, and extension method
  headers parse `N: isize` like type declarations do.
- Calls may pass explicit value arguments (`sum<3>(a)`, `b.width<4>()`); value arguments
  are integer constants evaluated through the manifest machinery. `T[N]` parameter
  patterns bind N from the argument's static array length when not explicit.
- Generic instance keys and body bindings include value arguments; bodies see value
  bindings for array lengths/`sizeof`. Using a value parameter as a runtime value remains
  an error (unknown name at instantiation).
- value_params fixture plus a runtime-use must-fail probe; 247 CTests pass.
- Not yet: value parameters on interface methods and generic class declared methods.

#### build 573 — 2026-12-02

Provide the remaining standard error classes and settle the bounds-error name.

- New builtin classes `ArithmeticError`, `OutOfMemoryError`, and `ThreadStartError`
  (each conforms to `Error`, constructible for library failure paths, catchable by name);
  `builtin_errors` fixture exercises construction and catch-by-name for all of them plus
  the bounds `IndexError`.
- Spec: the standard error class is `IndexError` (the compiler's existing raise name);
  every `BoundsError` reference in lang_spec/lib_spec/design_spec now reads `IndexError`.
- 248 CTests pass.

#### build 574 — 2026-12-02

Raise `ArithmeticError` for the spec'd safe-code arithmetic traps.

- New MIR `CheckArithmeticStmt` (operands + fail block) emitted before integer binary
  operations and unary negation; codegen checks:
  - division/remainder by zero, and signed `MIN / -1`;
  - signed add/sub/mul overflow (LLVM `*.with.overflow` intrinsics);
  - shift counts below zero or at/above the width, and signed left-shift overflow;
  - unary negation overflow. Unsigned add/sub/mul still wrap (C semantics).
- Checked operands feed the existing exception machinery, so `catch (ArithmeticError)` and
  `catch (Error)` observe the trap; MIR printer/verifier/predecessor tracking updated.
- arithmetic_checks fixture covers div-zero, add/mul overflow, `MIN / -1`, negation,
  invalid shifts, and unsigned wraparound; 249 CTests pass.
- Not yet: float→int NaN/range checks and OOM/thread traps (runtime-owned).

#### build 575 — 2026-12-02

Trap NaN and out-of-range float-to-integer casts with `ArithmeticError` (S02.5).

- New MIR `CheckFloatToIntStmt` emitted before a float → integer cast; codegen compares
  against NaN, the signed/unsigned lower bound, and the exclusive upper bound
  (`2^(bits-1)` / `2^bits`), so `catch (ArithmeticError)` observes the failure.
- Covers int/uint at all widths and float32/float64 sources; valid boundary values
  (e.g. `2147483647.0 as int`) still convert.
- MIR printer, verifier, and predecessor tracking updated.
- float_to_int_checks fixture; 250 CTests pass.
- Not yet: the same trap for constant-folded expressions (they are rejected as non-constant
  in const contexts) and OOM/thread-start traps (runtime-owned).

#### build 576 — 2026-12-02

Complete the remaining C ABI coercion gaps for indirect and variadic calls.

- Aggregate coercion (≤8 bytes as an integer, larger by reference/sret) now also applies
  to variadic aggregate arguments of extern calls and to indirect calls through C ABI
  function pointers; scalar varargs still get default promotions.
- Function pointer values of `extern`/`export` functions are typed as unsafe (C ABI)
  function pointers, so indirect calls require `unsafe` and use the C ABI; safe
  Mulan-declared function pointers keep the Mulan ABI.
- The C ABI test helper now exercises an indirect callback taking an 8-byte struct,
  an indirect producer returning a 16-byte struct, and a variadic function reading struct
  arguments; export_fn_pointer covers a Mulan-side call through an export function pointer.
- 251 CTests pass.
- Not yet: variadic calls through C function pointers (types do not carry `...`).

#### build 577 — 2026-12-02

Start strict (Rust-like) moved-from tracking.

- `if`/`match` move-state merges now use the union of paths: a value moved on any path is
  possibly moved afterwards, so a later read is an error until it is reinitialized.
- Moving through a dynamic index (`move a[i]`, non-constant) is rejected in safe code and
  requires an `unsafe` block; in `unsafe` the move is allowed and not statically tracked
  (the author owns uniqueness).
- Ordinary `ref` parameters moved out inside a callee must be reinitialized before every
  explicit return/throw and the implicit fall-through, or the call is rejected.
- Unit test updated for strict branch/match semantics; new fixtures cover dynamic-index
  moves, ref reinitialization, and partial-path moves (256 CTests).
- Not yet: lexical borrow sets forbidding moves during borrows, `move ref` call-site
  marking, interprocedural effect summaries (see the L9 design note).

#### build 578 — 2026-12-02

Mark `move ref` arguments moved at the call site.

- Building a `move ref` argument marks the argument place moved (following the same
  "cannot move a variable declared outside a branch or loop" barrier), so using the
  argument afterwards is an error until it is reinitialized (S07.4.R02.7).
- Covers named functions, generic functions, methods, and interface dispatch because
  every by-reference argument goes through the shared argument builder.
- New fixtures move_ref_moved (must-fail) and move_ref_reinit (run); unit coverage
  added to hir.tracks_moved_from_values; 258 CTests pass.
- Not yet: lexical borrow sets forbidding moves while a borrow is live, and
  interprocedural effect summaries.

#### build 579 — 2026-12-02

Branch-local move state for `?:` expressions.

- Each conditional arm now starts from the condition's move state; after the expression the
  arms merge with the strict union. This removes false positives such as
  `f(move a) if c else a.v` while keeping the moved-on-any-path rule.
- conditional_move fixture plus unit coverage (build 579, 259 CTests).
- Not yet: interprocedural effect summaries and implicit-exception paths (see the L9 note).

#### build 580 — 2026-12-02

Reject potentially throwing operations while a `ref` parameter is moved out.

- A non-`noexcept` call (including constructors and interface/indirect calls) or an
  allocation (`new T[n]`, dynamic-array literals, decoded string buffers) while an ordinary
  `ref` parameter is moved-out would unwind with the caller's object left moved; it is now
  a compile error. `noexcept` calls and `unsafe` blocks are exempt (S07.4.R02.7).
- Constructors are always treated as potentially throwing because allocating the object can
  fail even for a noexcept constructor.
- New fixtures move_ref_throws (must-fail) and move_ref_reinit_order (run); unit coverage
  for throwing/non-throwing/reinit ordering (build 580, 261 CTests).
- Approximation: any throw inside a try is treated as escaping for this check (stricter
  than necessary); f-string/string intrinsic allocations remain unchecked.

#### build 581 — 2026-12-02

Relax the moved-ref throwing guard for fully handled try blocks and merge catch exits.

- A try whose catches cover both `Error` and `Exception` roots cannot let exceptions escape
  the function, so potentially throwing operations are allowed while a `ref` parameter is
  moved; catch bodies still have to reinitialize it (checked at return/throw/fall-through).
- All catch arms now start from the try body's exit move state; after the try the union of
  the body and catch states applies (strict).
- catch_move_ref fixture (run), catch_move_ref_partial (must-fail), move_receiver
  (must-fail) added; 264 CTests pass.
- Not yet: exact per-exception-path state (catches start from the body's final state, a
  conservative approximation).

#### build 582 — 2026-12-03

Add static methods.

- `static` is a hard keyword; `struct`/`class` methods can be declared
  `[public|private] static ret name(params) ...` with no implicit `this`.
- Calls use `Type.method(...)`; generic types use `Type<Args>.method(...)`.
  Static methods are static-dispatch only and are not interface or extension members.
- Reject static fields, static constructors/destructors/operators, `const` static
  methods, static interface/extension members, and same-name static/instance methods.
- Static methods can use the owning generic type's parameters; method-level type
  parameters on static methods are deferred.
- New `static_method.mu` fixture (struct/class/generic/private/default args) and nine
  must-fail checks; full CTest 274/274.

#### build 583 — 2026-12-03

Add static binary operators (stage 1: additive).

- Parser/HIR accept `static R operator+(L left, U right)` inside struct/class; exactly
  two parameters, at least one of the declaring type; binary arithmetic/bit/shift/comparison only.
- `a op b` first resolves the existing member operator, then static operators declared on either
  operand type; multiple static matches are an ambiguity error.
- No `this`/`const`; parameters by value or `const ref`; class equality remains identity
  (static `==`/`!=` with both operands of the same class is rejected).
- Member binary operators are retained during migration; static unary/compound/`[]`/`=` and
  static operators in interfaces/extensions are not enabled yet.
- New `static_operator.mu` fixture and six must-fail checks; full CTest 281/281.
- Not yet: static interface members, static-only binary operators, generic static constraints.

#### build 584 — 2026-12-03

Add static interface members (stage 2).

- Interfaces may declare static methods and static binary operators; declarations only
  (no default bodies, no const/virtual/override/final, no static fields/constants).
- Static members are excluded from dispatchable signatures and itables; `dynamic I`
  values cannot call them.
- Conformance requires matching static members with `Self` substituted; `extend T with I`
  validates pre-existing static members but never synthesizes them.
- Generic constraints support `T.create(...)` and `T op ...` for `T: I`; monomorphization
  resolves the concrete static member.
- New `static_interface_members.mu` fixture and four must-fail checks; full CTest 285/285.
- Not yet: static-only binary operators (stage 3), static default methods, static fields.

#### build 585 — 2026-12-03

Make binary operators static-only (stage 3).

- The parser rejects member binary operators and points to the two-parameter static form;
  unary, compound assignment, `[]`, and `=` lifecycle hooks remain members.
- Binary lookup considers static operators from both operand types only; comparison and
  compound-assignment derivation use the same static lookup.
- Migrate `operator_overload` and unit tests to static operators; add
  `member_binary_rejected` and `interface_binary_rejected` must-fails; cover static interface
  inheritance/redeclaration. Full CTest 290/290.
- Not yet: static interface default methods and static operator multi-signature coverage.

#### build 586 — 2026-12-03

Complete static interface operator overloads.

- Generic interface instantiation merges inherited and declared signatures by full signature
  (name, staticness, operator parameters/return/const), preserving multiple static operator
  overloads instead of collapsing them by name.
- Static conformance diagnostics now name the missing required signature.
- Add multi-signature operator fixtures (direct and through generic interface inheritance)
  and a missing-overload must-fail; full CTest 293/293.
- Not yet: static interface default method bodies.

#### build 587 — 2026-12-03

Port the phase 0 regression corpus to the current spec and fix two literal/promotion defects.

- Add `tests/regression/`: a runner plus the first 19 adapted phase-0 cases (expressions,
  literals, floats, chars/unicode, unsigned shifts, enums, pointers, `main` args), wired into
  CTest as `regression`.
- `f`-suffixed floating literals are rounded to f32 in both the HIR builder and the constant
  evaluator, so `const double K = 0.1f` matches runtime widening.
- Variadic calls apply the C default promotion `bool -> int`; `printf("%d", true)` now prints 1.
- Full CTest 294/294.

#### build 588 — 2026-12-03

Use spec brace-delimited `#if` arms.

- Directive splicing accepts `#if cond { ... }` / `#elif cond { ... }` / `#else { ... }`; the arm
  braces delimit regions without creating scope, and `#endif` is rejected.
- Migrate the directive fixtures and unit tests to the brace-arm form.
- Port the `if_config` directive regression case; `if_int_wrap` / `if_long_wrap` remain blocked on
  user constants in directive conditions.
- Full CTest 294/294.

#### build 589 — 2026-12-03

Give blocks and for-init clauses their own local scopes.

- `build_block` and `for` statements save and restore the local name table and track a scope
  mark; reusing a name is only an error within the same scope.
- Shadowing an outer local is now legal, and sibling blocks/loops can reuse names.
- Restore the original variable names in the `for_c_style` and `class_cleanup` regression cases.
- Full CTest 294/294.

#### build 590 — 2026-12-03

Make std.comptime target constants ordinary values.

- `use std.comptime` now exposes `target_os` / `target_arch` / `target_abi` /
  `target_pointer_bits` / `target_endianness` / `is_debug_build` / `is_single_threaded`, and
  the `TargetOS` / `TargetArch` / `TargetABI` / `Endianness` enums, to normal expressions
  (not only `#if`).
- The driver passes the target/build environment to the HIR builder; the constants also work
  as array lengths and in constant contexts.
- Port the `if_target` regression case.
- Full CTest 294/294.

#### build 591 — 2026-12-03

Support value-form `sizeof` / `alignof`.

- Parse `sizeof(expr)`, `sizeof expr`, and `alignof(expr)`: builtin/type-keyword operands
  and generic type operands parse as types; other operands parse as expressions and resolve
  to a type without evaluating the operand.
- Sema resolves bare type names and type aliases in the operand; the result is an `isize`
  constant usable in expressions and constant contexts.
- Port the `sizeof_expr` and `const_array_bound` regression cases.
- Full CTest 294/294.

#### build 592 — 2026-12-03

Implement definite initialization for locals.

- Local declarations without an initializer are allowed; storage is zeroed but the variable
  is tracked as uninitialized until every path reaching a read assigns it.
- Track initialized locals through if/else merges and terminating arms, loops (conservative),
  match/try (conservative), ref out-parameters, and whole-local assignment.
- Reading a possibly-uninitialized local reports E_SEMA_MISSING_INITIALIZER.
- Port uninit_flow and definite_init_terminating_arm regression cases; update the HIR unit test.
- Full CTest 294/294.

#### build 593 — 2026-12-03

Support const fields and constructor member initializers.

- `const T field;` marks a field read-only outside its constructor; writes are rejected with
  E_SEMA_CONST_ASSIGNMENT.
- Parse constructor initializer lists (`: x(a), y(b)`) and default member initializers
  (`T x = expr;`); constructors apply explicit entries in declaration order, then defaults,
  then zero values, before the body.
- Reserve the function table and pass member-initializer inputs by value so generic
  instantiation cannot leave stale element references.
- Port const_field and const_field_default regression cases.
- Full CTest 294/294.

#### build 594 — 2026-12-03

Support match expressions.

- Parse `match expr { pattern: value; ... }` in expression position; arms are
  semicolon-terminated value expressions and may carry guards.
- Lower a match expression through a result temporary and the existing match statement builder,
  so pattern tests, guards, exhaustiveness, and payload bindings are shared with statements.
- Recognize unguarded `true`/`false` arms as exhaustive for bool scrutinees.
- Port the match_const regression case.
- Full CTest 294/294.

#### build 595 — 2026-12-03

Support general const types.

- Add a `const T` type wrapper whose layout/ABI delegates to T; const is erased in MIR, and
  const-only conversions lower to representation-preserving no-ops.
- A leading `const` qualifies the pointee/element for pointer/array types (`const T*` /
  `const T[]`), otherwise the type itself; const return types parse correctly at unit level.
- Writes through const values/views and non-const method calls on const receivers are rejected;
  const methods take a const `this`.
- Port const_return_fn and const_iface_view regression cases.
- Full CTest 294/294.

#### build 596 — 2026-12-03

Support trailing top-level const.

- Parse trailing `const` after a pointer/array type (`T* const p`, `const T* const p`);
  leading and trailing duplicate const both collapse.
- Assignment to a const pointer is rejected; writes through a const pointee remain rejected,
  while writes through a const pointer to a mutable pointee are allowed.
- Port the const_ptr_write regression case.
- Full CTest 294/294.

#### build 597 — 2026-12-03

Accept the long minimum literal.

- `-9223372036854775808` (and the `l`/`L` suffixed form) is accepted when the unary `-`
  applies directly to the 2^63 magnitude; a standalone magnitude remains an error.
- Port the int_min_magnitude regression case.
- Full CTest 294/294.

#### build 598 — 2026-12-03

Distinguish aliased enum variants in match patterns.

- Enum variant patterns are deduplicated by variant name, not underlying value, so
  `enum Flag { A = 1, B = 1 }` matches `Flag.A` before `Flag.B` at runtime (S03.3.R02);
  exhaustiveness still counts both variants.
- Port the enum_alias_match regression case.
- Full CTest 294/294.

#### build 599 — 2026-12-03

Support union named initialization.

- `{ member = value }` selects a union member by name in an aggregate initializer
  (S03.4.R02.3); named initializers are rejected outside union context.
- Restore the named-initializer part of the union_basic regression case.
- Full CTest 294/294.

#### build 600 — 2026-12-03

Iterate temporary containers in for-in.

- When the for-in sequence is not an addressable place, materialize it once into a temporary
  local before iterating (S05.2.R04.2).
- Add forin_temp regression case.
- Full CTest 294/294.

#### build 601 — 2026-12-03

Fix String zero values and infinite-loop return analysis.

- String's zero value is the empty string; struct zero values recursively initialize managed
  fields, so `String s = {}` and structs with String fields zero-init correctly. Restore
  empty_brace to the `{}` form.
- `for (;;)` without a break bound to it no longer needs a trailing return; a break inside a
  nested loop does not count. Port the for_c_style_infinite regression case.
- Full CTest 294/294.

#### build 602 — 2026-12-03

Evaluate user constants in directive conditions and align.

- Directive conditions can reference top-level `const` declarations textually before them;
  integer arithmetic wraps at the declared width (int32 / long64).
- `align(N)` accepts an integer literal or a preceding top-level integer constant.
- Port if_int_wrap and if_long_wrap; restore const_positions' `align(AL)`.
- Full CTest 294/294.

#### build 603 — 2026-12-03

Propagate unmatched exceptions to the enclosing try.

- When no catch in a try matches, the exception continues unwinding to the enclosing try's
  dispatch (or the function's uncaught handler) instead of falling through to the code after
  the try.
- Port the exception_nested regression case.
- Full CTest 294/294.

#### build 604 — 2026-12-03

Release constructed class temporaries at the end of the statement.

- `new C()` used as a by-value argument, a member receiver, or a discarded expression
  statement releases its handle when the enclosing statement completes.
- HIR-materialized temporaries (`$tmp`) are scoped to their statement group instead of the
  enclosing function.
- class_cleanup now checks temporary-argument, temporary-receiver, and discarded-expression
  cleanup.
- Full CTest 294/294.

#### build 605 — 2026-12-03

Support `match move` and fix an orphaned index expression.

- `match move expr` is accepted for both statement and expression forms; the moved
  scrutinee is transferred into the match.
- A value-array `.length()` no longer builds the receiver place first, so index
  expressions like `rows[0]` in a range bound are not orphaned (HIR verifier).
- Port match_move and foronce regression cases.
- Full CTest 294/294.

#### build 606 — 2026-12-03

Support generic variants and cap parser nesting.

- `variant Name<T> { ... }` declarations are instantiated per argument list; construction
  and patterns accept `Name<int>.Alt` / `Name<int>.Alt(x)`, and bare alternatives resolve
  from the expected type. Each instantiation is a distinct type.
- The parser rejects nesting beyond 48 levels (`E_PARSE_NESTING_TOO_DEEP`) and HIR rejects
  expression lowering beyond 48 levels, preventing stack overflow on deep input.
- Port the generic_variant regression case; add parser unit tests for generic variants and
  the nesting limits.
- Full CTest 294/294.

#### build 607 — 2026-12-03

Make the nesting limit configurable and raise its default.

- The parser/HIR nesting limit defaults to 256 (was a fixed 48); `--max-nesting=N`
  (1..512) overrides it for all front-end commands.
- `muc` and `muc_unit_tests` link a 32 MB stack so the default limit is stack-safe;
  510 nested levels parse and over-limit input reports E_PARSE_NESTING_TOO_DEEP.
- Parser unit tests cover 200-level acceptance, over-limit rejection, and a custom limit.
- Full CTest 294/294.

#### build 608 — 2026-12-03

Port more regression cases and fix two HIR lowering bugs.

- Match expressions use the destination's expected type, so bare `Ok`/`Err`/`Some`/`None`
  arms infer without qualifiers.
- Compound assignment through an indexed place materializes the index once for the read and
  the write, fixing `expression referenced twice` for operator-overloaded targets.
- Port const_method, ternary, exception_basic, option_basic, result_basic, fnptr (the
  supported subset), and compound_assign.
- Full CTest 294/294.

#### build 609 — 2026-12-04

Complete function-value support.

- Unit-level `const Op F = func` accepts a function initializer and resolves it at use
  time.
- Function values compare with `==`/`!=`, including against another function.
- Calls through arbitrary function-valued expressions (`ops[0](...)`) lower to indirect
  calls.
- Function pointers cast explicitly with the same representation; such casts emit as
  no-ops instead of leaving the destination uninitialized.
- fnptr now covers the full original case, including qsort callbacks and unit constants.
- Full CTest 294/294.

#### build 610 — 2026-12-04

Support multi-unit regression cases and cross-unit generics.

- `run.py` discovers directory cases (`cases/<name>/<name>.mu` plus sibling units) and
  passes the case directory as an include root.
- Public same-name types in different units are distinct; unqualified lookup prefers the
  current unit and reports ambiguity otherwise.
- Generic calls infer remaining type arguments from the target type and accept partial
  explicit type lists; arguments inside `Option<T>`/`Box<T>` bind from that target.
- Generic function instances are keyed by declaring unit, and qualified generic calls
  (`unit.func<T>(...)`) resolve.
- Port generic_xunit, generic_infer_xunit, and generic_qualified.
- Full CTest 294/294.

#### build 611 — 2026-12-04

Support cross-unit constants in directive conditions.

- The loader pre-loads `use`d units before splicing and exports their public integer/bool
  constants to the directive evaluator; a unit's constants become visible after its `use`
  line.
- Qualified (`iflib.lib.K`) and unqualified (`K`) references resolve; the same name from
  several used units is an ambiguity error.
- A `use` in a dead arm does not join the dependency graph.
- Port if_cross_unit, if_body_cond, if_user_const, if_nested_cond, and if_dead_use.
- Full CTest 294/294.

#### build 612 — 2026-12-04

Support generic interface conformance and cross-unit bounds.

- Generic struct/class instances may implement interfaces; conformance is registered per
  instance and default interface methods are synthesized for the instance.
- Constraints are checked in the unit that declares the generic function, so a caller does
  not need the constraint type to be visible.
- Ref-argument lowering materializes indexed places, avoiding a shared index expression
  between the value and its address (HIR verifier).
- Port generic_iface_xunit and generic_bound_xunit.
- Full CTest 294/294.

#### build 613 — 2026-12-04

Fix imported-type declarators and generic struct constructors.

- The parser receives the type names of used units, so `Val[] xs` / `Val* p` are
  recognized as declarations instead of expressions.
- Generic struct constructors are lowered and registered per instance (destructors remain
  unsupported).
- Full CTest 294/294.

#### build 614 — 2026-12-04

Support generic struct construction and destruction.

- Generic struct constructors and destructors are lowered per instance; the earlier
  conservative rejection is removed.
- `Pair<int, long>(3, 9)` constructs a generic struct through its per-instance
  constructor.
- Port generic_ctor and generic_dtor.
- Full CTest 294/294.

#### build 615 — 2026-12-04

Infer generic struct construction from the target type.

- `Guard<int> g = Guard(5);` resolves the constructor of the expected instance without
  explicit type arguments, including named arguments.
- generic_ctor and generic_dtor exercise the inferred form.
- Full CTest 294/294.

#### build 616 — 2026-12-04

Port delegate regression cases and fix delegate lifetimes/captures.

- Void block-bodied lambdas accept a delegate with a void return.
- Indirect calls release the delegate callee copy after the call and move rvalue callees
  into the call temp, fixing environment/captured-handle leaks.
- `[this]` restores the method owner for implicit field access; struct `[this]` copies the
  receiver and `[ref this]` stores the receiver pointer.
- Ref captures may be stored in local aggregates; only caller-owned storage rejects them.
- Port delegate_basic, delegate_capture, delegate_null_call, delegate_inline,
  delegate_this, delegate_loop, and delegate_weak_self.
- Full CTest 294/294.

#### build 617 — 2026-12-04

Port move regression cases and fix move source states.

- Move construction/assignment hooks zero the source shell after consuming it, preventing
  double frees and preserving `move` semantics.
- Moving a variable declared outside a branch or loop is allowed; the moved-from state is
  tracked as may-moved after the join (S07.4.R02).
- Port move_ctor, move_assign, move_nocopy, move_cleanup_conditional, and
  move_cleanup_nested_scope.
- Full CTest 294/294.

#### build 618 — 2026-12-04

Port more move cases and fix explicit move transfers.

- `return move x` snapshots the value and zeroes the source; returning a compiler
  temporary transfers it instead of destroying it.
- Move-only temporaries passed by value are consumed by the call (source zeroed), and
  `materialize_copy` zeroes the source after a move hook.
- Port move_field_transfer, nocopy_use, and move_return.
- Full CTest 294/294.

#### build 619 — 2026-12-04

Drop by-value struct parameters and port copy cases.

- By-value struct parameters with destructors or managed fields are dropped on every return
  path; lifecycle hook parameters are excluded (their sources stay owned by the caller).
- Copy-construction `$hook` temporaries passed by value are consumed by the call.
- Port copy_assign and copy_param_handover.
- Full CTest 294/294.
- Port exception_cleanup, exception_ctor, exception_subscript, exception_generic, and
  exception_method.

#### build 620 — 2026-12-04

Support delegating constructors and port constructor cases.

- `T(...) : T(args)` now calls the target constructor on the object instead of being
  ignored.
- Port ctor_named_args and ctor_struct_defaults.
- Full CTest 294/294.

#### build 621 — 2026-12-04

Port class cases and fix handle lifetimes/comparisons.

- Class handle call results used as temporaries are released at statement end.
- `==`/`!=` accept class handles and interface values with identity semantics (interface
  codegen already compared data pointers).
- Port class_nested and class_compare_eval.
- Full CTest 294/294.

#### build 622 — 2026-12-04

Drop struct fields after a user destructor and port two value cases.

- Struct destructors now release managed fields in reverse declaration order after the
  user body (S07).
- The zero value of a manually managed struct is a whole zero, so field-wise releases
  never run on an uninitialized temporary.
- Port nocopy_ctorless_expr and move_ctor_rc_field.
- Full CTest 294/294.
- Port string_methods (adapted to the current std.string API).
- Port generic_func, generic_methods, and generic_layout.
- Port generic_struct and sizeof_generic.

#### build 623 — 2026-12-04

Resolve default member initializers for generic instances.

- Generic instances map back to their declaration, so const/default member initializers
  are emitted by the per-instance constructor.
- Port generic_const_member and generic_const_contract.
- Full CTest 294/294.
- Port if_comptime and if_comptime_func (current target constant spellings).

#### build 624 — 2026-12-04

Evaluate floating-point literals in directive conditions.

- `#if` accepts float/double literals; f32 literals round through float before comparison.
- Port if_float32_literal, if_generic_arm, and if_user_const_scope.
- Full CTest 294/294.
- Port option_move and option_nomove.
- Port varargs.
- Port multi_index_op.
- Port stringeq and str_struct.
- Port class_iface_array and class_array_copy.
- Port class_op_result.

#### build 625 — 2026-12-04

Match interface subscript contracts with implicit receivers.

- `operator[](Self, ...)` contracts match a member `operator[](indices...)`; the
  conformance check skips the explicit receiver and only reads operator symbols for
  operators.
- Port class_iface_index.
- Full CTest 294/294.
- Port class_stress1 and class_stress2.
- Port struct_iface_default.

#### build 626 — 2026-12-04

Dereference a value receiver when `this` is used as a value.

- `this` in a value context (notably a `Self`-returning interface default on a struct)
  lowers to the receiver dereference.
- Port iface_default_self.
- Full CTest 294/294.
- Port generic_iface.
- Port contract_iface_default.
- Port iface_ref_subscript and is_iface.
- Port ctor_init_rc_field and ctor_catch_fields.
- Port exception_dtor_call.
- Port generic_class.
- Port generic_issue_regressions.
- Port generic_is.
- Port global_unit_precedence.
- Port generic_sibling_bound.
- Port generic_partial_infer.
- Port generic_capture_lambda.

#### build 627 — 2026-12-04

Infer generic target bindings through const-qualified types.

- Target inference strips a top-level `const` before matching generic instances.
- Port generic_target_more.
- Full CTest 294/294.
- Port generic_iface_self.
- Port generic_arg_target.
- Add a negative corpus runner (`--check` + `@error`) with the first five diagnostic cases.
- Add negative cases argument_count, return_type, break_outside_loop, and void_value.
- Add negative cases continue_outside_loop, const_field_assign, duplicate_const, unknown_type, and unknown_member.
- Add negative case binary_type.

#### build 628 — 2026-12-04

Reject assignments to const value parameters.

- A `const T` value parameter keeps its const qualification on the HIR local.
- Add the const_param_assign negative case.
- Full CTest 294/294.
- Add negative cases private_access, duplicate_field, and missing_interface_member.
- Add negative cases copy_nocopy and move_use_after.
- Add negative cases generic_constraint and ref_local_return.
- Add negative cases ref_param_value, move_twice, duplicate_param, and private_field.

#### build 629 — 2026-12-04

Reject moving from const values.

- `move` rejects const places (const type or const local binding).
- Add the const_move negative case.
- Full CTest 294/294.
- Add negative cases interface_wrong_sig, generic_too_many_args, forin_non_iterable, and index_non_array.
- Port dynarray (current checks; class-element arrays and fixed-to-dynamic conversion are recorded gaps/removed).
- Port explicit_this.

#### build 630 — 2026-12-04

Materialize rvalue array bases for subscripts.

- `(new T[n])[i]` and other rvalue array/pointer bases are materialized into a
  statement temporary before indexing; parenthesized places unwrap.
- Restore the temp-index check in dynarray.
- Full CTest 294/294.

#### build 631 — 2026-12-04

Prefer local variables over same-named units in member access.

- A local variable shadows a unit name in `obj.member` calls.
- Add box.
- Full CTest 294/294.

#### build 632 — 2026-12-04

Release for-in value bindings at loop end.

- The loop binding is declared in the loop block and dropped at block exit, fixing a
  strong-reference leak for class-element arrays.
- Restore the class-element section of dynarray.
- Full CTest 294/294.
- Port dtor_temp_arg.
- Port derive_compare and compound_wrap_uint.
- Port control (else-if spelling; no `elif` keyword in 0.1).
- Port cast_class_interface and deep_recursion.
- Port advanced (pointer difference checks use a byte-difference cast; fixed-to-dynamic conversion removed).

#### build 633 — 2026-12-04

Support pointer subtraction.

- `p2 - p0` yields the element-count difference as isize; HIR/MIR verifiers and
  arithmetic checks account for pointer operands.
- advanced uses the native pointer difference again.
- Full CTest 294/294.

#### build 634 — 2026-12-04

Disambiguate comparison `<` from generic argument lists.

- The generic lookahead stops at tokens that cannot occur inside type arguments
  (`)`, `;`, `{`, `}`, `=`), so a later `operator>` no longer closes an expression
  `<`.
- derive_compare uses inline comparisons again.
- Full CTest 294/294.

#### build 635 — 2026-12-04

Release discarded variant/delegate call results at statement end.

- Variant and delegate call results are statement-scoped temporaries.
- Variant construction releases a freshly constructed managed payload source after
  storing it.
- Returning a variant local transfers ownership; clearing a variant uses a bitwise
  zero store.
- Port discard_expr_cleanup.
- Full CTest 294/294.

#### build 636 — 2026-12-04

Initialize char arrays from string literals.

- `char[N] b = "ab"` fills the bytes, appends NUL, and zeroes the rest.
- Port charpad.
- Full CTest 294/294.
- Port inc and dbgvars.
- Port lambda (void target delegate, pointer casts, qsort callback).
- Port contract_self_nominal and for_ref_member_index.
- Port initlist_class_field.
- Port cursor_basic.
- Add negative cases duplicate_local, non_bool_condition, range_type_mismatch, and void_return_value.
- Add negative cases unknown_method, too_many_initializers, private_ctor, and const_method_write.
- Add negative cases bad_downcast, duplicate_enum, and move_nomove.
- Add negative cases interface_const_mismatch, unknown_unit, and duplicate_variant_alt.
- Port postfix_tail and range_ext (inclusive/step/empty/index; reverse step and array fill recorded as gaps).
- Port ref_param_rc_generic.
- Add negative cases deref_non_pointer and unknown_enum_variant.
- Add negative cases multidim_index_arity, unknown_interface, and array_index_float.
- Add negative cases member_on_non_struct, arrow_non_pointer, and ctor_arg_count.
- Add negative cases while_non_bool, const_array_element_write, and iface_conformance_missing.
- Add negative cases too_many_args, field_init_type, and bitwise_float.
- Add negative cases duplicate_class_field and zero_length_array.
- Add negative cases duplicate_method and iface_missing_method.
- Add negative cases duplicate_interface_method and struct_as_interface.
- Add negative cases enum_from_int and unknown_new_type.
- Add negative cases class_no_ctor, private_field_init, and private_method_call.
- Add negative cases missing_return_method, duplicate_conformance, and use_uninitialized.
- Add negative cases duplicate_const_overload and const_global_write.
- Add negative cases static_op_arity and member_binary_op.
- Add negative cases static_subscript and iface_binary_nonstatic.

#### build 637 — 2026-12-04

Require initializers for const fields in literals.

- Empty/partial struct literals reject const fields without a default member initializer.
- Add the const_field_uninit negative case.
- Full CTest 294/294.
- Add negative cases array_init_too_many, array_init_type, and cast_float_pointer.
- Add negative cases byte_literal_range, float_to_int, and bool_to_int.
- Add negative cases const_string_write and ref_literal_arg.
- Add negative cases lambda_return_type and const_ref_temporary.

#### build 638 — 2026-12-04

Resolve additional discovered issues.

- `&rvalue`, assignment to non-place/call results now report type errors.
- Dotted unit names follow the spec (unit header is the file stem).
- Range for-in supports negative steps; array/struct range-fill expands.
- align(N)/packed field offsets use TypeTable byte offsets for struct and class fields.
- Port layout, layout2, struct_iface_default_xunit and the diagnostic negatives.
- Full CTest 294/294; regression 282/282.

#### build 639 — 2026-12-04

Fix match arm bindings and scope tracking.

- Per-scope declared-name sets allow shadowing after closed scopes and scope match bindings.
- Match scrutinee temporaries are declared in the match block and released on
  continue/break/return.
- Returning block-scoped managed locals transfers ownership before cleanup.
- Port match_jump_cleanup.
- Full CTest 294/294; regression 283/283.

#### build 640 — 2026-12-04

Fix array construction/temporaries and ref-return diagnostics.

- `new S[n]` default-constructs each struct element.
- Fixed-array call-result temporaries are statement-scoped and release managed elements.
- A ref return of a global variable reports an explicit error.
- Port class_array_return, struct_dtor_elem, ref_global_return.
- Full CTest 294/294; regression 286/286.

#### build 641 — 2026-12-04

Support const-ref arguments through address-of views.

- Address-of reads use the place's pointer type and add a representation-preserving
  const view before passing const-ref parameters.
- HIR address-of verification accepts const-qualified pointees.
- Port ref_method.
- Full CTest 294/294; regression 287/287.

#### build 642 — 2026-12-04

Support variant or-patterns.

- `A(x) | B(x)` arms are expanded into one matching arm per alternative, sharing
  the arm body and guard.
- Port match_or.
- Full CTest 294/294; regression 288/288.

#### build 643 — 2026-12-04

Index `this` through the receiver's subscript operator.

- `this[i]` resolves the member `operator[]` in methods and interface defaults.
- Port contract_default_this.
- Full CTest 294/294; regression 289/289.

#### build 644 — 2026-12-04

Release method-container and cursor loop bindings at loop end.

- for-in container/cursor value bindings are declared in the loop block, so their
  managed contents are released at loop end.
- Port cursor_rc_release.
- Full CTest 294/294; regression 290/290.

#### build 645 — 2026-12-04

Use ref-returning calls as method receivers.

- A method call on `expr.method()` where the call returns `ref T` borrows the
  returned place instead of a materialized copy.
- Port generic_ref_ret.
- Full CTest 294/294; regression 291/291.

#### build 646 — 2026-12-04

Register generic-instance member operators for interface conformance.

- Member operators on a generic instance are added to the operator table, and
  explicit `Self` receivers are skipped when matching a member `operator[]`.
- Port generic_struct_iface.
- Full CTest 294/294; regression 292/292.

#### build 647 — 2026-12-04

Release match bindings on normal arm completion and port weak cases.

- Variant match arms clear their bindings after the body, so normal completion releases them.
- Port class_weak and class_weak_clear (weak fields auto-clear on destroy/overwrite).
- Full CTest 294/294; regression 295/295.

#### build 648 — 2026-12-04

Register aggregate placeholders before lowering fields.

- `TypeTable::declare_aggregate_type` / `complete_struct` / `complete_class` split an
  aggregate's registration from its layout, so a struct/class may refer to itself through a
  pointer, a class handle, a `weak` field, or a dynamic-array element.
- `HirBuilder::declare_structs` now declares every named aggregate first and lays out fields
  afterwards; a field that stores an incomplete aggregate by value is a diagnostic instead of
  a zero-sized layout.
- Regression: `arrow_basic` (pointer chains through `->`) and `self_ref_field`
  (`weak Node` / `Link*` self reference).

#### build 649 — 2026-12-04

Accept `use` lists, member visibility prefixes, and unary `~` operators.

- `use a.b, c.d, ...;` accepts a comma list with an optional trailing comma (S15.3.R02.1).
- `public`/`private` prefixes are accepted on individual fields, constructors, destructors,
  methods, and operators; `public:` / `private:` sections keep working.
- A member `operator~()` declaration parses as a unary operator.
- Regression: `use_list`, `op_neg`, `member_visibility`; `struct_iface_default_xunit` now
  implements its interface method with a private method.

#### build 650 — 2026-12-04

Keep match arm bindings scoped to their arm.

- `build_match` captured the scope after `add_local` had already inserted the arm bindings,
  so value/ref bindings stayed visible after the match (and could poison later type
  inference, e.g. a `match` expression used as a variadic argument). The enclosing scope is
  now captured before the bindings are declared.
- Regression: negative `match_binding_scope`; `variant_match` prints an inline match
  expression in a variadic argument.

#### build 651 — 2026-12-04

Lower `weak.upgrade()` directly to an `Option` without extra temporaries.

- New HIR node `HirWeakUpgradeOption`; MIR does the upgrade, branches on null to pick the
  `None`/`Some` tag, and moves the upgraded reference straight into the payload.
- Previously the upgrade was expanded into a temporary plus a conditional over two
  `Option` constructions; the payload retained the upgraded reference one extra time until
  function teardown, so `match w.upgrade()` kept the target alive after the statement.
- Regression: `weak_upgrade_match` (direct `match` on `upgrade()` releases the reference).

#### build 652 — 2026-12-04

Allow implicit interface-to-interface upcasts.

- `dynamic IA` (and a plain interface value) converts to `IB` when `IA` inherits `IB`
  (S09.4.R09.2); the conversion rebuilds the target itable from the runtime tag.
- HIR/MIR verifiers accept interface values (not only `dynamic I`) as the upcast source
  and destination.
- Regression: `class_eqmix` (interface inheritance plus identity comparison).

#### build 653 — 2026-12-04

Synthesize zero-argument constructors with default member initializers.

- A class without a user constructor gets a synthesized zero-argument constructor
  (S07.3.R02.8); a struct with default member initializers gets one too (S11.2.R01.8).
  The body is built in the declaring unit, so default expressions resolve there; generic
  instances synthesize it while their type bindings are active.
- `new C`, `C()` (class), `S()` and a declaration `S s;` use the synthesized constructor;
  a const field without a default reports `E_SEMA_MISSING_INITIALIZER` at the
  construction site.
- `build_member_initializers` takes an explicit `synthesized` flag: body-only entries
  (materialized interface defaults) also pass a null AST function.
- Regression: `ctor_declaration`, `ctor_default_synthesized`; `class_no_ctor` now checks
  that a synthesized constructor rejects arguments.

#### build 654 — 2026-12-04

Materialize a diamond interface's shared default once.

- When a type conforms to two sub-interfaces of one ancestor, the ancestor's default method
  is collected through both paths. The second path now recognises the already-materialized
  method and continues instead of reporting "does not implement interface method".
- Regression: `diamond_default`, `iface_diamond_default`.

#### build 655 — 2026-12-04

Register generic instances before lowering their fields.

- A generic instance is declared as an incomplete aggregate, registered in
  `generic_instances_`/`generic_instance_decls_`, and completed after the fields are lowered.
  `Node<T>* next` (and weak/class-handle/dynamic-array self references) therefore resolve to
  the instance being defined instead of triggering a recursive instantiation.
- `storage_type_complete` is shared by named aggregates and generic instances; a by-value
  field of an incomplete type still reports a diagnostic.
- Regression: `generic_selfref`.

`std.mem` also gains `fill<T>`, `copy<T>`, and `align_up` (library code; no compiler
change): `fill`/`copy` assign element by element so managed elements keep their RC,
copying into a short destination raises `IndexError`, and `align_up` requires a positive
power-of-two alignment. Regression: `mem_helpers`.

#### build 656 — 2026-12-04

Declare struct/class names before variants and placeholder generic variants.

- `declare_struct_names` registers every named aggregate before `declare_variants`, so a
  variant payload can name a class or struct declared later (`variant Holder { Obj Box; }`);
  `declare_struct_bodies` lays the fields out after variants are complete.
- Generic variants register an empty instance before lowering payloads, so
  `variant Tree<T> { Node Tree<T>*; }` resolves the recursive pointer.
- A payload/field that stores an incomplete aggregate by value reports a diagnostic.
- Regression: `rec_indirect_ok`, `generic_recursive`, `sum_basic`.

#### build 657 — 2026-12-04

Bind ref-returning calls as ref arguments.

- `f(obj.at(i))` where the call returns `ref T` now resolves the returned storage as the
  place for a `ref`/`const ref` parameter instead of requiring a syntactic lvalue.
- Regression: `ref_return` (borrowed indexing, borrowed receiver, `for ref`, struct
  elements).

#### build 658 — 2026-12-04

Assign a temporary of a manual-lifecycle struct through its move assignment.

- `dst = Buf(n)` where `Buf` declares assignment hooks previously fell through to a plain
  byte store: the old value was not released and the temporary's storage leaked. A prvalue
  of the destination type is materialized once and assigned from that place, preferring the
  move assignment hook (falling back to copy assignment).
- Regression: `move_assign_prvalue`, `ref_param_write`, `ref_slot_ub` (ref parameter slots,
  `for ref`, move constructor slots).

#### build 659 — 2026-12-04

Release variant-construction temporaries at statement end.

- A `HirVariantConstruct` used as a temporary (assignment RHS, call argument) is registered
  like a call result: released when the statement ends. Previously the temporary kept the
  payload's reference until function teardown, so `h = Holder.Holds(new Obj(2))` left an
  extra reference and a later `h = Holder.Empty` appeared not to release.
- Regression: `sum_assign_release`, `sum_match`.

#### build 660 — 2026-12-04

Release interface and delegate temporaries, and is-bindings, at statement end.

- Expression temporaries produced by dynamic upcast/cast/is, dynamic calls, `MakeDynamic`,
  and make-delegate were only released at function teardown; a call argument or an `is`
  test kept the object alive past the statement. They are now statement temporaries.
- `if x is C c` releases the narrowed binding at branch end; the scrutinee temporary is
  statement-scoped (`$tmp_is...`). `return new C()` converting to an interface now releases
  the construction temporary before the return.
- Regression: `is_rvalue_release`, `class_iface_return`, `iface_return_paths`.

#### build 661 — 2026-12-04

Release a caught exception binding at handler end.

- `catch (E e)` took over the runtime exception reference but the binding was only released
  at function teardown, so a caught object stayed alive after the handler (`out 1`). The
  handler now releases the binding on normal completion.
- Regression: `exception_owner`.

#### build 662 — 2026-12-04

Register generic-instance lifecycle hooks.

- Copy/move constructors and assignment operators declared on a generic type were lowered
  per instance but not added to the hook tables, so `M<int> b = a` used the aggregate copy
  instead of the user hook. Instances now register `copy_ctor_ids_` / `move_ctor_ids_` /
  `copy_assign_ids_` / `move_assign_ids_` like named types.
- Regression: `generic_instance_hooks`.

#### build 663 — 2026-12-04

Release abandoned expression temporaries on exception paths.

- A throwing call abandoned the temporaries already evaluated in the statement (for example
  an earlier argument's handle), leaking them. The exception edge now releases the
  innermost statement's temporaries (all of them when unwinding out of the function); the
  normal statement end still releases on the success path.
- `throw` releases the temporaries of the throwing statement after the runtime has retained
  the exception value.
- A class construction whose constructor (or argument) throws is marked as in progress, so
  its destructor does not run on the exception edge (partial construction). The allocation
  itself is currently left to the process (see TODO).
- Regression: `arg_eval_unwind`; `exception_ctor`/`exception_owner` keep their semantics.

#### build 664 — 2026-12-04

Accept a delegate type in `sizeof`/`alignof`.

- `sizeof(delegate (T) => R)` was parsed as an expression operand and failed on the
  parameter list. A contextual `delegate (…)` operand is now recognized as a type.
- Regression: `sizeof_delegate` (size 16: code + environment pointers).

#### build 665 — 2026-12-04

Direct-initialize member-init fields and destroy nested destructor fields.

- `Pair(int x) : a(x), b(x + 1)` directly initializes a struct field with its constructor
  (in place, `&this.field`) instead of treating the argument as an assignment.
- A struct without a user destructor now destroys fields that have user destructors
  (nested for any depth, reverse declaration order) at scope exit/return; such locals are
  zero-initialized first so every path can drop them safely.
- Regression: `ctor_member_init` (direct init, one construction per field, partial
  construction on throw).

#### build 666 — 2026-12-04

Reject `C(...)` as class construction.

- S04.1.R02.1: class objects are created with `new C` / `new C(...)` only. A class type
  name in a constructor expression is now `E_SEMA_UNSUPPORTED`; language-provided error
  classes keep their internal construction path used by `throw`. Compiler fixtures and unit
  snippets were updated to the `new` spelling.
- Regression: negative `class_construct_expr`.

#### build 667 — 2026-12-05

Clean up after a throwing constructor and protect destructors during unwinding.

- A destructor invoked while an exception is in flight now saves the pending flag, runs with
  it cleared, and restores it on return, so calls inside the destructor body behave normally
  (previously they saw the in-flight exception and the destructor aborted).
- A constructor that throws drops the fields that finished construction (reverse declaration
  order; member-init marks; a completed delegation marks every field), never runs the
  object's own destructor, and zeroes released fields so a delegating constructor's cleanup
  is a no-op. `new C` frees the unconstructed object's storage on the failure edge.
- A local whose initializer throws no longer drops the local being declared (no destructor
  on a never-constructed object).
- Regression: `ctor_throw_cleanup`.

#### build 668 — 2026-12-05

Preserve the in-flight exception across a destructor that catches its own exception.

- A destructor now saves the exception value and tag in addition to the pending flag, runs
  with the flag cleared, and restores the full state on return. A destructor that throws
  and catches its own exception no longer leaves the outer exception's globals pointing at
  the inner object (previously the outer catch rebound a freed exception and corrupted the
  heap), and the exception being unwound still reaches its handler.
- Regression: `exception_dtor_catch`, plus migrated `exception_dtor_call`,
  `exception_maythrow`, `exception_member_op`.

#### build 669 — 2026-12-05

Fix the type of address-of and allow dereferencing an rvalue pointer.

- `guess_expr_type` treated every unary operator as returning its operand's type, so
  `sizeof(&x)` reported the pointee size. `&expr` now yields `T*`, and `not` yields `bool`.
- `*(&p)` (and any deref of an rvalue pointer) can now be used as a place: the pointer is
  materialized into a temporary before the deref projection. `sizeof(*(&p))` and
  `(*(&p)).field` work.
- Regression: `sizeof_operand`.

#### build 670 — 2026-12-05

Allow bare alternative names for every user variant.

- Bare alternative construction was limited to the builtin `Some`/`Ok`/`Err`/`None` names.
  With a known target variant type, any alternative now constructs bare (`V v = A(7);`,
  `return B;`, `f(A(3))`), per S03.4.R02.3. Match-expression arms with a semicolon were
  already supported and now compose with the user variants.
- Regression: `bare_alt_non_generic`.

#### build 671 — 2026-12-05

Mark fields constructed by constructor-body assignments for unwind cleanup.

- Constructor unwind cleanup only dropped fields recorded by the member-initializer list, so
  `this.field = T(...)` followed by a throw leaked the field's destructor. Assignments to a
  field of the object being constructed now set the field's construction flag once the
  assignment completes.
- Regression: `ctor_body_field_cleanup`.

#### build 672 — 2026-12-05

Expose manifest constants from selected `#if` arms to later directives.

- The splicer only recorded `const` declarations at the unit's top brace level, so a constant
  declared inside a selected `#if` arm was invisible to later `#if`/`#elif` conditions. Arm
  top-level declarations are now recorded when the arm is active (dead arms still do not
  leak), including nested arms (S18.4.R05).
- Regression: `if_arm_const`.

#### build 673 — 2026-12-05

Reject `this` assignment and non-returning lambdas.

- `this = ...` is a rebinding of the implicit receiver and is now rejected (S06.2.R01.1).
- A block-bodied lambda whose inferred return type is non-void must return on every path
  (S06.1.R03.1); previously the fall-through path silently produced an arbitrary value.
- Negative regressions: `assign_this`, `lambda_missing_return`.

#### build 674 — 2026-12-05

Reject `auto` inference from `null`.

- `null` is a literal, not a type (S02.3.R08); `auto x = null;` (and a void initializer) is
  now a compile error instead of binding the null type.
- Negative regression: `auto_null`.

#### build 675 — 2026-12-05

Enforce declaration-time initialization and the `main` signature.

- A local declaration must have an initializer or a zero-argument constructor; `int x;`,
  `Point p;`, `Dog d;`, and `T[N] a;` are now errors (S07.3.R01), instead of silently
  borrowing zeroed storage.
- `main` must be `int main()` or `int main(int argc, char** argv)`; other parameter lists
  and non-`int` returns are rejected (S06.6.R01).
- Regression updates: `layout`, `layout2`, `if_body_cond`, `if_nested_cond` now use `= {}`;
  `definite_init_terminating_arm` and `uninit_flow` were removed (flow-sensitive definite
  initialization is not part of the language). New negative cases: `class_local_no_init`,
  `main_bad_signature`, `main_void`.

#### build 676 — 2026-12-05

Validate constructor initializer names, method/field conflicts, alias/type conflicts, and
generic exports.

- A constructor member-init entry must name a field (or the type for delegation); unknown
  names and a delegation combined with field initializers are errors (S07.2.R03.4).
- A method and a field of the same type cannot share a name (S03.2).
- An alias and a type declaration cannot denote the same name in one unit.
- A generic declaration cannot be `export`ed.
- Negative regressions: `ctor_unknown_initializer`, `ctor_delegate_and_field`,
  `method_field_conflict`, `type_alias_conflict`, `generic_export_fn`.
- `exception_dtor_call` dropped the removed `: Exception(message)` spelling.

#### build 677 — 2026-12-05

Reject overflowing and ill-formed constant expressions.

- The constant evaluator performs checked signed arithmetic (negate/add/subtract/multiply,
  division and remainder overflow), rejects negative or ≥64 shift counts, and evaluates
  left shifts on the 64-bit pattern so `1ul << 63` remains valid. A unit-level integer
  constant must fit its declared type (S02.5.R07.5).
- Negative regressions: `const_neg_overflow`, `div_overflow_int`, `shift_count_negative`,
  `shift_count_overflow`.

#### build 678 — 2026-12-05

Complete the move legality checks.

- `move` on a variant/union whose payload is not movable is rejected (movability is derived
  from payloads, S03.5); previously only struct-level `nomove` was checked.
- Capturing a moved-from local in a lambda is rejected as a use of a moved value (S07.3.R01.6).
- Negative regressions: `option_nomove_move`, `lambda_capture_moved`.

#### build 679 — 2026-12-05

Make the for-in index read-only.

- The index bound by `for i, x in seq` is an `isize` read-only ordinal (S05.2.R04.9); assigning
  to it is now a compile error, while a user local that shadows the name in the body stays
  writable. The check is per function so reused LocalIds across bodies do not interfere.
- Negative regression: `forin_idx_const`.

#### build 680 — 2026-12-05

Reject a mutable `ref` return rooted in a readonly location.

- A `ref T` return whose root is a `const ref` parameter (or a `const` method's `this`)
  would hand out a mutable borrow of a readonly location; it is now a compile error
  (S11.2/S06.7), while `const ref T` returns remain valid.
- Negative regression: `ref_return_const`.

#### build 681 — 2026-12-05

Validate manual-lifecycle rules for generic instances.

- Generic instances are created while building bodies, after the earlier lifecycle pass; they
  are now validated too, so a generic `nocopy`/manual-lifecycle struct with a partial or
  contradictory hook set is rejected like a non-generic one.
- `generic_instance_hooks` now declares the full manual-lifecycle hook set the spec requires.
- Negative regression: `generic_nocopy_ctor`.

#### build 682 — 2026-12-05

Fix conditional copies and return values that read through dropped locals.

- `cond ? a : b` for a struct with a user copy constructor bit-copied the branch, so the
  result and the source owned the same allocation (double free). An lvalue branch is now
  materialized through the copy hook; a fresh temporary transfers its bits.
- A return value that reads a field through a by-value struct parameter (or any managed
  local) was evaluated after the local's destructor/release; it is now snapshotted first.
  `return b.p[0]` from a by-value manual-lifecycle parameter and `return c.x` through a
  class local are correct.
- Migrated `copy_positions` and added `return_local_field`.

#### build 683 — 2026-12-05

Add `std.mem.take` / `take_or_default` / `replace`.

- Safe move-out helpers implemented on top of `move ref`/`ref` plus the `nothrow_moveable`,
  `has_default`, `nothrow_default`, and `nothrow_assignable` predicates (S13.3.R04.4);
  returning the old value uses `move` so no extra copy is made.
- Migrated `mem_take` (resource-owning value and scalar cases).

#### build 684 — 2026-12-05

C++ default member construction and the `field()` member-initializer spelling.

- A field whose type has a zero-argument constructor (user, default-member-initializer
  synthesized, or implicit) is now constructed in place when it is not explicitly
  initialized: omitted fields of user constructors, synthesized class constructors,
  aggregate `{}` initializers, and `S s;` declarations.
- A struct with no user constructor has an implicit default constructor when all its fields
  are default-constructible; any user constructor suppresses it (user decision).
- `S(...) : field()` with an empty argument list parses as zero-argument in-place
  construction.
- Regression: `ctor_implicit`, `ctor_member_empty`.

#### build 685 — 2026-12-05

Rethrow the captured exception for `throw;`.

- Every catch captures the raw exception handle and the concrete tag; `throw;` (from a class
  or interface catch) now rethrows that exact pair, so a nested handler that throws and
  catches another exception no longer changes what the outer `throw;` propagates.
- Regression: `rethrow_nested` (concrete, plain, and interface catch).

#### build 686 — 2026-12-05

Scope assignment materialization temporaries to the statement.

- The struct prvalue assignment temp is renamed `$tmp_assign_value` so the statement group
  owns it: its destructor runs at the end of the full expression instead of the enclosing
  block. Block-level declared-local collection no longer double-scopes `$tmp*` group
  temporaries, so they are destroyed exactly once.
- Migrated `ternary_copy` (copy count and live-object count now match the expected
  full-expression behavior).

#### build 687 — 2026-12-05

Rework built-in arrays: nested static arrays plus a one-dimensional RC outer array.

- Type syntax: `T[m,n]`, `T[,]`, and `T[,,]` are removed. `T[2][4]` nests outermost-first
  (two `T[4]` rows); `[]` is only allowed as the first array suffix, so `T[4][]`/`T[][]`
  are errors; an RC array is always one-dimensional and `T[][N]` holds static `T[N]`
  elements.
- `new T[n0][n1]...` returns `T[][n1]...`; `n0` may be a run-time value, the inner
  dimensions must be positive compile-time constants (otherwise error; fully dynamic
  matrices belong to a library type).
- The RC header is back to `{rc, length, borrows}`: rank fields, per-axis lengths, and the
  `length(i)` prefix are gone. Elements are addressed as `i * sizeof(element)`.
- Static arrays follow C value semantics: no whole-array copy, assignment, by-value
  parameter, or by-value return. Initialize with an initializer list, copy with
  `std.mem.copy_static<T, N>`, or assign elements. `for row in grid` over static rows
  requires `for ref row`.
- Built-in subscripts take one index per bracket (`a[i][j]`); `a[i, j]` remains only for a
  library `operator[](isize, isize)`.
- `a as T[N]*` yields the first row, `a as T*` the first element, `&a` is `T[2][4]*`.
- `std.mem.alloc_object<T>`/`free_object<T>` allocate raw objects for any `T`, including
  array types; `std.mem.copy_static<T, N>` copies between static arrays.
- `sizeof(T)` and value parameters (`N: isize`) are usable inside generic bodies.
- A generic ref parameter with a structured type (`ref T[N]`) infers its type and value
  parameters from the argument's place type.
- Lifecycle: static-array leaves with destructors are constructed (default constructor per
  element) and released per leaf: array locals, nested arrays, struct fields, and RC arrays
  (`T[][N]`). Exception edges no longer destroy a local whose declaration has not run yet,
  so an unwind before a later array declaration is well defined.
- Clean build warning cleanup (field initializers, switch coverage, deprecated LLVM calls,
  unused parameters).
- Tests: new `array_rows` and `value_param_expr`; migrated `multidim`, `bounds_error`,
  `empty_brace`, `multi_index_op`, `range_ext`, `class_array_return`, `class_iface_array`;
  new negative cases for the removed and forbidden forms.

#### build 688 — 2026-12-05

Reject non-packed-safe fields and String where a value type is required.

- `packed` struct fields must satisfy `packed_safe(T)` (S02.6.R03): scalars, enums, pointers, static arrays and POD aggregates without lifecycle hooks or managed fields. `T[]`, `String`, class/interface/variant/delegate/weak fields are rejected, including through nested aggregates and generic instances.
- Union members must be packed-safe/POD as well (03 S03.4), packed or not.
- `String == null` / `null == String` is a type error: `String` is a value type, not a nullable handle.
- `match` over a `String` scrutinee is rejected; 05 S05.3 only allows variant/enum/bool/integer/class/interface/null.
- Regression: `packed_string_field`, `packed_class_field`, `packed_rc_struct_field`, `union_string_field`, `string_eq_null`, `match_const_type`.

#### build 689 — 2026-12-05

Complete aggregate bodies in source order and reject over-aligned packed fields.

- Struct, class, and union bodies are completed in declaration order instead of by kind, so `class C { ... } union U { C c; }` and `union V { ... } struct S { V v; }` both resolve. Forward references by value still report an incomplete type.
- `packed_safe(T)` also rejects aggregate field types declared with an explicit `align(N) > 1` (S02.6.R03), tracked by a new `explicit_align` flag in `TypeInfo`.
- Regression: `union_struct_member`, `packed_explicit_align_field`, `union_class_field`, `union_rc_struct_field`.

#### build 690 — 2026-12-05

Reject ref-returned void and const for-ref bindings; diagnose range fill in RC array literals.

- A `ref`/`const ref` return type of `void` is rejected at the declaration (06 S06.1.R03.3).
- `for ref x in seq` over a const sequence is rejected; use `for const ref` (05 S05.2.R04.4).
- A range fill (`{a..b}`) in a dynamic-array literal is a diagnostic instead of an internal error; range fill remains a fixed-size array feature.
- Regression: `readonly_ref_loop`, `ref_return_void`, `init_range_slice`.

#### build 691 — 2026-12-06

Fold `as` conversions in constant expressions and diagnose constant arithmetic errors.

- Constant expressions now fold explicit `as` conversions between numeric types (including enum and integer targets) with the same range checks as runtime (S02.5.R07.5). Invalid conversions (non-finite or out-of-range float to int) report `E_SEMA_LITERAL_RANGE`.
- Division/remainder by zero, signed overflow (including `INT64_MIN / -1` and `% -1`), arithmetic overflow, and invalid shift counts report specific constant-expression diagnostics instead of the generic "must be a compile-time constant".
- The parser and loader evaluators used for array lengths and `#if` no longer perform unchecked signed arithmetic, removing a compiler crash on `INT64_MIN / -1`.
- Regression: `const_cast` (positive), `const_cast_out_of_range`, `const_expr_div_zero`, `rem_overflow_long`; `const_neg_overflow` and `shift_count_negative` now assert `E_SEMA_INVALID_OPERAND`.

#### build 692 — 2026-12-06

Reject circular constants, destructor `return`, reserved identifiers, and tighten duplicate-function diagnostics.

- Unit-level constants now detect dependency cycles before evaluation and report `E_SEMA_NOT_CONSTANT` with a "circular constant definition" message (S02.5.R06.6); cycle members are not evaluated.
- `return` in a destructor is rejected (`E_SEMA_UNSUPPORTED`), matching the implicit field-drop placement after the destructor body (07 S07.2.R04.5).
- `where` and `typeof` are reserved for future extensions and cannot be used as identifiers (`E_SEMA_UNSUPPORTED`, 01 S01.3.R03).
- Duplicate-function diagnostics distinguish `main` overloads and names declared both `extern` and normal.
- Regression: `const_expr_circular`, `struct_dtor_returnstmt`, `reserved_word_where`, `reserved_word_typeof`, `extern_mixed`, `main_overload`.

#### build 693 — 2026-12-06

Generic inference diagnostics, instantiation chains, and the 256-level instantiation limit.

- Inference failures now name the type argument, argument position, actual type, and declared parameter pattern, with a note pointing at the template; conflicting argument bindings and contradictory target types are reported instead of silently keeping the first binding (S10.4.R03/R04).
- Unbound type and value arguments are errors ("write the type argument explicitly"), including partial explicit lists; failed calls bind the missing parameters to the error type so no derived diagnostics follow.
- Diagnostics raised while a generic instance body is checked carry `while instantiating ...` notes (innermost first, capped at 8 frames).
- Type and function/method instantiation is limited to 256 nested instances (S10.5.R03.4). Non-terminating expansions such as `Deep<Box<T>>` previously overflowed the compiler stack on layout; they now report a diagnostic. `generic_fn_chain` is rejected at the 257th instance.
- Unqualified calls to same-name generic functions visible from several units are ambiguous; unit qualification disambiguates (S10.4.R05.4). The Option/Result helper selection by first-argument shape still applies when it identifies exactly one candidate.
- Parser: generic type parameters are recognized in local declarations, so `T[] xs = ...` and `T* p = ...` parse inside generic function/method bodies.
- Guarded arms no longer count toward enum/variant exhaustiveness in either match-lowering path (S05.2.R04.6); `match_guard_not_exhaustive` covers the guarded-variant path.
- Regression: `generic_infer_shape`, `generic_infer_conflict` (argument conflict), `generic_target_conflict`, `generic_partial_uninferable`, `generic_call_no_type_args`, `generic_inst_chain`, `generic_recursive_expand`, `generic_fn_chain`, `generic_infer_ambiguous`; also `match_move_ref`, `match_ref_needs_lvalue`, and `match_guard_not_exhaustive`, 640/640.

#### build 694 — 2026-12-06

Match pattern reachability, or-pattern consistency, and const-ref arguments.

- Constant/range match patterns that are empty or overlap an earlier unguarded arm are rejected as unreachable (`E_SEMA_LITERAL_RANGE` / `E_SEMA_DUPLICATE_NAME`); a guarded range still checks emptiness but does not cover values.
- Or-pattern alternatives must bind the same names in the same order with the same binding modes and matching payload types; duplicate alternatives in one or-pattern are rejected (05 S05.2.R04).
- `match move v` with `ref` payload bindings now reports the specific rule instead of the generic addressable-scrutinee message.
- `ref` arguments now reject const places (`E_SEMA_CONST_ASSIGNMENT`); both a top-level const type (`const P`) and a const local count (S11.3.R03.1). `const ref` still accepts const and mutable.
- Regression: `match_const_empty_range`, `match_const_overlap`, `match_or_type_mismatch`, `match_or_bind_mismatch`; also `generic_arg_no_target`, `generic_target_shape`, `ref_param_const_arg`, and the positive `const_ref_const`, 648/648.

#### build 695 — 2026-12-06

Lazy generic-extension method bodies and move-only Option extraction.

- Extension methods synthesized from a generic target (`extend Option<T>`) now get signatures eagerly but bodies are checked on first call. An unused method no longer rejects the instance for a type argument it cannot support: `Option<move-only>` used with `is_some()` no longer instantiates `unwrap`.
- `std.option` and `std.result` add `take` / `take_or` / `take_map` for consuming extraction and mapping of move-only payloads; their `unwrap_or` moves the fallback internally. `unwrap()` / `map()` remain borrowing methods for copyable payloads.
- Spec 12 S12.4.R06.2 documents the per-call body check.
- Regression: positive `option_take`, `option_take_map`, `result_take`, `result_take_map`; 652/652.

#### build 696 — 2026-12-06

Consuming method receivers (`move`).

- Methods can declare a `move` receiver (`T unwrap() move { ... }`). `this` is an owned value; the call site materializes a temporary. Copyable lvalues are copied (source stays usable), move-only lvalues require `(move value).method(...)`, temporaries are moved. A move method on a copyable receiver can be called through a const view; a move-only const receiver is rejected.
- `move` is mutually exclusive with `const`, allowed only on struct/variant value methods, and rejected on static methods, constructors/destructors, lifecycle hooks, operators, ref returns, and `dynamic I` dispatch. Move methods cannot satisfy interface members.
- `std.option` / `std.result`: `unwrap`, `unwrap_or`, and `map` are consuming `move` methods. The temporary `take` / `take_or` / `take_map` free functions are removed; the free `unwrap_or` consumes its value.
- Spec 00 decision 78, 06 S06.2.R01/R02, 11 S11.3.R03, 12 S12.4.R06 updated.
- Regression: 658/658; `move_receiver` (copy/move/const/temporary), `move_receiver_resource` / `move_receiver_resource_copy` (single drop for a class payload), `option_move_unwrap`, `option_move_map`, `result_move_unwrap`, `result_move_map`; negatives `move_receiver_nocopy`, `move_receiver_const`, `move_receiver_const_method`.

#### build 697 — 2026-12-06

Rust-style integer overflow model.

- Signed overflow and invalid shift counts are checked in debug builds (throw `ArithmeticError`) and wrap/mask in release builds; both modes are defined and neither is UB. Programs must not rely on debug-only checks.
- Integer division by zero and `MIN / -1` always throw `ArithmeticError` in both modes. Unsigned arithmetic keeps modulo wrapping; unsigned division by zero still throws.
- Shift counts are masked to the operand width in codegen, so release shifts are defined even when the count is at or above the width.
- `BuildConfig` gains `overflow_checks` (debug true, release false); `muc build --release` / `--debug` selects the profile.
- Spec 00 decision 79, 04 S04.5.R01, 14 S14.3.R01, safety SS.1.R03, and ub.md updated.
- Regression: `overflow_debug`, `overflow_release`, `division_release`; 661/661.

#### build 698 — 2026-12-06

Render warning/hint directives and enforce the SAFETY lints.

- `muc --check` / `--dump-*` / `build` now print warning and hint diagnostics even when there is no error; previously the driver rendered only when `has_errors()` was true, so `#warning` and `#hint` were silent no-ops.
- `// SAFETY:` is validated for content: a missing comment reports `E_UNSAFE_SAFETY_COMMENT_MISSING`, an empty marker reports `E_UNSAFE_SAFETY_COMMENT_EMPTY` (SS.1.R07.2).
- `unsafe` function declarations require a preceding `/// # Safety` doc comment; otherwise the parser reports `E_UNSAFE_FN_SAFETY_DOC_MISSING` (SS.1.R07.3, 06 S06.1.R08, 17 S17.4.R01).
- The three diagnostic IDs replace `E_SEMA_MISSING_SAFETY` and match the catalog in 19 S19.3.R02.
- Tests: `warning_directive` (CLI warning/hint), regression negatives `unsafe_safety_comment_missing`, `unsafe_safety_comment_empty`, `unsafe_fn_safety_doc_missing`; 664/664 regression and 296/296 CTest.

#### build 699 — 2026-12-06

Evaluate define queries outside `#if`.

- `is_defined`, `get_define_int`, and `get_define_string` are folded at HIR build time in ordinary expressions and unit-level const initializers, using the `--define` table (S18.5.R08). `get_define_int` requires a complete long literal and reports `E_SEMA_INVALID_OPERAND` otherwise; a missing define yields 0 and an empty String.
- The define-name argument must be a plain/raw string literal without escapes; `get_define_string` returns a String literal, so it can initialize a `const String`.
- `parse_define_long` moved from the directive evaluator to `base/parse.hpp` and is shared by the directive and HIR paths.
- Regression: `define_runtime` (const long/String plus runtime `is_defined`/`get_define_int`, 665/665); 427 unit tests and 296 CTest.

#### build 700 — 2026-12-06

Accept the spec build options on every command.

- `--debug`, `--release`, `-g`, and `--single-thread` are parsed once in the driver and shared by `--dump-config` and `build` (S18.5.R11). `-g` requests debug info without changing `is_debug_build`; `--single-thread` is order-independent and sets `BuildConfig::single_thread`.
- `muc --dump-config --release` now reports `is_debug_build = false`; `--single-thread` reports `is_single_threaded = true` and makes `para`/`para for` a compile error (S16.1.R04).
- `--target` remains the only missing selector.
- CTest: `cli_dump_config_release`, `cli_dump_config_single_thread`, `cli_single_thread_rejects_para`; 299/299 CTest and 665/665 regression.

#### build 701 — 2026-12-06

Implement the spec's SSO32 `String` value.

- `String` is now a 32-byte immutable UTF-8 value (S13.4.R02), not a class handle. The first word is `{tag:2, length:62}`; the remaining 24 bytes hold inline bytes for `Small`, a data pointer for `Static` literals, or `{data, atomic owner}` for `Large`. `sizeof(String) == 32`.
- String literals use the static form (no heap allocation and no RC); runtime-built short strings (concat/int/float/pad) use inline storage up to 24 bytes; longer results allocate an 8-byte atomic owner count followed by bytes.
- Copy retains large owners with an atomic increment; small/static copies are plain 32-byte copies. Move is O(1) and resets the source to the empty small value. Drop decrements the atomic owner and frees it at zero. The old class-object header/borrow word no longer exists for `String`.
- `String` is now `sendable`/`shareable` and usable in `para` captures; `null` is no longer convertible to `String` (it is a value type). C ABI remains forbidden.
- Builtin String operations were rewritten against the value: `length`, `at`/`char_at`, `cstr`, `concat`, `+`/`+=`, `==`, lexicographic comparisons, f-string conversions, and padding. Dynamic arrays of String use the struct-element release path, and builtin type names such as `String` now start pointer/array declarators (`String[] parts`).
- Tests: regression `string_sso` (sizeof, inline/large/static, sendable capture, `String[]` elements) and negative `string_null_assign`; 667/667 regression and 299/299 CTest.

#### build 702 — 2026-12-06

String byte access: checked `s[i]`, unchecked `unsafe at`.

- `s[i]` reads one byte with the same bounds semantics as builtin arrays: a negative or past-end `isize` index throws `IndexError`; narrower signed integers and const-qualified `isize` are accepted. `String` is immutable, so `s[i]` is not an assignment target (`E_SEMA_CONST_ASSIGNMENT`).
- `String.at(i)` is now the unchecked escape: it requires an `unsafe` block, keeps the bounds check in debug builds, and performs no check in release builds. Callers guarantee `0 <= i < s.length()`; a violated precondition is UB-01 (S13.4.R02.11).
- Const-qualified `isize` indices were rejected for builtin arrays as well; `build_index` now unqualifies the index type and inserts the `isize` cast (S02.2.R04.2).
- `const String` values were rejected by the HIR verifier when used through builtin methods; the receiver now passes through the no-copy const unqualification, and the local-declaration lowering clears the moved source with its own type instead of the const-qualified initializer type.
- `std.string` switches its internal byte reads to `[]`; the string fixtures use `[]` for checked access.
- Tests: positive `string_index` (checked `[]` errors, unchecked `at`), `const_index`, `const_string`; negatives `string_at_requires_unsafe`, `string_index_assign`; HIR unit coverage for the debug-checked and requires-unsafe paths. Spec 13 S13.4.R02.11.

#### build 703 — 2026-12-07

Implicit move on return for move-only values.

- `return x;` implicitly moves a bare local or by-value parameter when the value type cannot be copied but can be moved and the source is not `const` (06 S06.1.R03.6); the source becomes moved-from and the return path uses the normal move/drop machinery.
- `return (x);` remains a copy (parentheses suppress the implicit move); `return move x;` is unchanged. Copyable types keep copying; a `nocopy nomove` source reports `E_SEMA_UNSUPPORTED` ("cannot copy or move").
- A const move-only source reports the copy error at the return instead of reaching the verifier with a const-qualified place read.
- Tests: positive `implicit_return_move` (local, by-value parameter, explicit move); negatives `implicit_return_const`, `implicit_return_paren`, `implicit_return_ref`, `implicit_return_nomove`; HIR unit `enforces_nocopy_nomove` now accepts `return x` for a movable nocopy type and rejects the const source. 682/682 regression, 494/494 unit.

#### build 704 — 2026-12-07

Member `unsafe` modifiers.

- Instance and static methods accept `unsafe` before the return type (`unsafe T f()` / `static unsafe T f()`). The declaration requires a `/// # Safety` doc comment; calls require an `unsafe` block.
- The modifier is a call-site contract only: the body remains safe code and unsafe operations still need explicit `unsafe { ... }` blocks, so a pure-contract method with no unsafe operations is valid.
- Constructors, destructors, lifecycle hooks, operators, and interface members cannot be unsafe; unsafe methods do not satisfy interface conformance.
- Tests: positive `member_unsafe` (instance/static/const, pure contract, explicit inner block); negatives `member_unsafe_call`, `member_unsafe_no_doc`, `member_unsafe_body`, `member_unsafe_iface`; 687/687 regression. Spec 06 S06.1.R08/S06.2.R04.2, decision 82.

#### build 705 — 2026-12-07

Static methods with method-level type parameters (struct/class, including generic instances).

- A struct/class static method can declare its own type parameters (`static T make<T>(T v)`). They follow the instance-method rules: visible in the signature/body/constraints, may reference outer type parameters, may not shadow them; constraints and inference follow S10.4.R05.
- Generic static methods of a generic type are registered per concrete instance with the outer type bindings; static calls (`Box<int>.convert<long>(...)`) instantiate on demand.
- Static dispatch only: no `this`, no interface conformance, no `dynamic I`, no function values. Constructors, operators, and lifecycle hooks still cannot be generic.
- Tests: `static_generic_method` (inference, explicit type args, constraints, generic outer type) and `static_generic_outer`; 689/689 regression. Spec 06 S06.2.R04.9, 10 S10.3.R05.8, decision 83. Interface static members follow with static interface defaults.

#### build 706 — 2026-12-07

Compiler-assisted `muc test` discovery of `test_*` functions.

- New `muc --list-tests FILE` mode prints the entry unit's public zero-parameter `test_*` free functions as `unit<TAB>name<TAB>void|int`; unsafe and non-public functions are excluded, other return types are an error.
- `muc test` now asks the compiler for those functions first. Each one gets its own generated harness (`unit <harness>; use <unit>; int main() { ... }`) compiled and run in its own process, so `void` failures via exceptions and `int` non-zero returns are reported per test.
- `test_*.mu` files without `test_*` functions keep the existing "program exit 0" behavior; `--filter` matches file paths or `file:test` names; `-j`/`--cc`/defines/include roots/build profile propagate to harnesses.
- Tests: `tests/muc_test/test_functions.mu` (covered by `cli_muc_test`); existing smoke/nested fixtures still pass. Spec lib_spec scope §7, decision 84.

#### build 707 — 2026-12-07

Static interface default methods.

- Interface static methods may have a body; it is the default implementation. A matching public static member on the implementing type overrides it; a bodyless requirement must be provided. No `virtual`/`override`/`final`, no itable, no dynamic dispatch.
- `T.f()` resolves to T's static member, otherwise the interface default; `I.f()` calls the interface default when it does not depend on `Self`; Self-dependent defaults are rejected at `I.f()` and remain usable through a concrete type.
- Different defaults from unrelated interfaces for the same signature make `T.f()` an explicit `E_SEMA_DUPLICATE_NAME` unless T provides its own member; a child interface may redeclare the same static default as an explicit resolution; a derived default wins over its base interface without becoming ambiguous.
- Static operators remain declaration-only. Generic method-level type parameters on interface static members remain with the static-generics follow-up.
- Tests: `static_interface_default` (plain, override, generic type, `I.f()`, child redeclare), negatives `static_interface_default_conflict`, `_missing`, `_self`; 694/694 regression, 494/494 unit, 304/304 CTest. Spec 09 S09.3.R02.10, decision 86.

#### build 708 — 2026-12-07

Interface static methods with method-level type parameters and generic defaults.

- `ast::InterfaceMethodDecl` and `InterfaceSig` carry `type_params`/`type_constraints`/`value_params`; the interface parser accepts `<...>` on static interface methods and creates a scoped method type-parameter environment.
- Static conformance matches generic interface members structurally: method type parameters are compared by position through the AST (including nested generic/pointer/array/function types), so concrete generic static methods satisfy bodyless generic requirements.
- Generic static interface defaults are instantiated per call. `S.make<U>(...)`, `I.make<U>(...)`, `I<int>.make<U>(...)`, and calls through `T: I` constraints all resolve; unrelated multiple generic defaults report `E_SEMA_DUPLICATE_NAME`, a derived interface default wins, and a concrete matching member overrides.
- A synthetic stable `ast::FuncDecl` wraps a generic interface default so the normal generic-method inference/instantiation machinery can be reused. Method-level generic defaults whose signature/body mentions `Self` remain unsupported for now.
- Tests: `interface_static_generic`, `interface_static_generic_default`, negative `interface_static_generic_conflict`; 697/697 regression, 494/494 unit, 304/304 CTest. Spec 09 S09.3.R02.10, decisions 83/86.

#### build 709 — 2026-12-07

Move `String` completely into the standard library (`std.string`) and make it the implicit
prelude type.

- `libs/std/string.mu` declares the private-field v0 value `{char[] owner; char* data;
  isize len}` with `length`/`is_empty`, checked `[]` (throws `IndexError`), unsafe `at`,
  UTF-8 `char_at`, `cstr` (caller-owned `std.mem` block), `from_bytes` (copy), `substr`
  (O(1) shared-owner view), `trim`, `to_ascii_lower`, `split`, `concat`, `+`, `==`, `<`,
  and the compiler-facing `__from_static`/`__format_int`/`__format_float`/`__pad` helpers.
  `StringBuilder` and the byte helpers (`starts_with`/`ends_with`/`index_of`/`contains`/
  `repeat`) live in the same unit.
- The unit loader implicitly adds `use std.string` to every unit (except the prelude and its
  own dependencies); the driver also searches the source `libs` directory so CTest runs from
  the build directory. `libs/std/string.mu` is the prelude (the design permits renaming
  `std.core`).
- Compiler contract: a string literal lowers to static bytes plus `String.__from_static`;
  f-strings parse the format spec and call `String.__format_int`/`__format_float`/`__pad`;
  bool interpolation uses `"true"`/`"false"` literals; `String` concatenation uses the
  library `operator+`. Results are ordinary struct values.
- Removed from the compiler: `TypeTable::is_string`/`string_type`, the HIR String operation
  nodes (concat/at/length/char_at/cstr/equals/compare/int-to-string/float-to-string/pad),
  MIR `MakeString`/`String*`/`PadString`/`IntToString`/`FloatToString` statements, the SSO32
  codegen representation and all `muc_rt_string_*` hooks. `String` identity is a single
  `HirBuilder::string_type_` set by the prelude declaration; `HirStringLiteral` remains only
  as the literal-construction node and carries the factory id.
- Prelude rules: `String` cannot be redeclared; `{}` zero-initializes a struct with private
  fields; the prelude layout is completed before variants so a variant payload can contain a
  `String`; identical `extern` declarations of one C symbol in different units are now one
  symbol (const-insensitive signature comparison), which keeps `cstd.stdlib`/`std.mem`
  bindings compatible.
- Fixed along the way: `*this` is a valid place expression for a value receiver (no double
  dereference); MIR initialization tracking no longer leaks local ids across functions; the
  f-string pad alignment mapping matches the library (0 = left, 1 = right, 2 = center);
  operator lookup retries with the built operand type when `guess_expr_type` cannot type a
  static call on a type name (so `String.from_bytes(raw) == "hi"` works).
- Known limitation: the v0 owner is still a non-atomic `char[]`; the parallel-build ARC owner
  waits for `std.atomic`. The Send/Shareable predicate keeps the parallel-build promise, but
  the runtime is sequential today.
- Tests: `string_layout` replaces `string_sso` (24-byte v0 layout), new `string_api` covers
  substr/split/trim/to_ascii_lower/StringBuilder and the derived comparisons; 698/698
  regression, 494/494 unit, 304/304 CTest. Spec 13 S13.4.R02, decision 80.

#### build 710 — 2026-12-07

Land the still-applicable compiler-audit findings from #44 and #46.

- Verifier hardening: catch types, rethrow bindings, borrow guards, extern stores and
  variant metadata are validated before the HIR verifier indexes them; callee parameter
  ids, aggregate metadata and capturing-delegate environments are validated in MIR.
- Reference counts: strong and weak release trap an underflow instead of wrapping.
- F-strings: a dedicated `String.__format_uint` prints `ulong` decimal values through
  `%llu`, and lowering picks it from the operand's signedness. The lexer tracks
  interpolation depth, nested quotes (including triple quotes), raw strings and comments,
  so a nested literal no longer ends the formatted string.
- Constant evaluation: imported unit constants reject mixed boolean/integer operators;
  float-to-integer conversion uses the half-open `[-2^63, 2^63)` bound; the enum
  next-value counter saturates at `INT64_MAX`; inclusive array range fills check capacity
  and terminate on the end value; nested static-array layouts reject 64-bit size overflow.
- Ranges: unsigned ranges reject negative steps, steps outside the bound type are
  rejected, and the induction update plus the synthetic index counter stop before
  wrapping, including on the `continue` path. The MIR lowering keeps the loop stack
  active while lowering the step block so the guard can break out.
- Targets and diagnostics: `TypeTable` follows `TargetInfo.char_signed` for plain `char`,
  callable types use kind-tagged string keys, and caret alignment measures UTF-8 display
  width (combining marks zero, East Asian wide and emoji two cells).
- Tests: `ulong_string_format` and `cli_build_run_ulong_string_format`; nested-literal
  lexer/parser cases; target char signedness; array layout, enum, range-fill, range-step
  and range-for boundary cases; imported-constant operator cases; float bound cases;
  514/514 unit, 305/305 CTest.

#### build 711 — 2026-12-07

Guard aggregate class and variant layout arithmetic (round 4 of the audit).

- Class objects validate field alignment and offset addition, the borrow-word offset, the
  final byte count and the bit conversion in the immediate and forward-declared completion
  paths. An invalid layout clears the fields instead of publishing truncated offsets.
- Variants validate every aligned payload offset, payload-size addition, alignment and the
  bit conversion; an invalid nested payload propagates.
- HIR reports invalid class, struct, union and variant layouts at declaration and at
  generic instantiation.
- Completion is required only for value-shaped aggregates; builtin scalars and class
  handles keep their known width.
- Tests: class and variant oversized-layout cases; 516/516 unit, 305/305 CTest.
#### build 712 — 2026-12-07

Guard static-array, struct and union layout arithmetic (round 5 of the audit).

- array_of checks element bits times length before interning; overflow publishes an
  invalid zero-sized array instead of a wrapped type.
- Immediate and forward-declared structs use checked field alignment/addition and validate
  every 32-bit field offset and the final byte-to-bit conversion.
- Unions use checked size/alignment arithmetic and reject members whose own layout is
  invalid; invalid unions stay incomplete with zero size.
- Struct and union layout math is shared by compute_struct_layout and
  compute_union_layout.
- Tests: nested static-array overflow, struct offset beyond uint32_t (immediate and
  placeholder), union with an invalid nested array; 519/519 unit, 305/305 CTest.

#### build 713 — 2026-12-07

Reject malformed UTF-8 in String.char_at (round 8 of the audit).

- char_at validates legal lead-byte ranges, every continuation byte, the E0/ED/F0/F4
  boundary constraints and truncation before decoding; malformed sequences throw
  IndexError instead of returning a fabricated code point.
- The string_char_at fixture adds an invalid lead byte, invalid continuation, overlong
  sequence, surrogate and a code point above U+10FFFF.
- Tests: cli_build_run_string_char_at; 519/519 unit, 305/305 CTest.
#### build 714 — 2026-12-07

Harden String ownership and length arithmetic (round 9 of the audit).

- __from_static documents its buffer contract, is static unsafe, and rejects a negative count
  or a null buffer with a non-zero count; __from_owned rejects counts outside the owner.
- cstr rejects negative lengths and the isize maximum before len + 1 and allocation.
- split rejects a part counter that would overflow isize.
- operator+ checks both lengths and the addition before allocating and copying.
- StringBuilder::reserve checks used + extra and grows with a bounded doubling loop.
- Tests: string_api oversized/rejected cases; 519/519 unit, 305/305 CTest.

#### build 715 — 2026-12-07

Validate String formatting inputs and bounds (round 10 of the audit).

- __format_float accepts only the documented f/F/e/E/g/G conversions and throws
  InvalidOperationError otherwise, so a %n-style specifier cannot reach snprintf.
- __format_int and __format_uint reject widths above INT_MAX - 64; __format_float rejects
  precision below -1 or above INT_MAX - 64 and the same width bound.
- string_api rejects an invalid float format, an oversized integer width and an oversized
  float precision before snprintf.
- Tests: string_api; 519/519 unit, 305/305 CTest.

#### build 716 — 2026-12-07

Own by-value reference-storage parameters.

- By-value class/interface/dynamic-array/delegate/weak parameters now own their copy:
  MIR retains them on entry and releases them on every return, including the unwind
  return. `ref`/`const ref`/`move ref` parameters and the implicit class receiver stay
  borrowed.
- `move` on a by-value handle parameter now transfers that owned reference, so returning
  it or storing it in a field no longer leaves a dangling handle after the caller
  releases the argument.
- `this` is excluded from entry retain/exit release; class constructors do not touch the
  receiver's reference count.
- New regression `move_param_owned`: return move from a parameter, temporary argument,
  constructor body and initializer list, multiple returns, a throwing class constructor,
  and exception unwind; 699/699 regression, 519/519 unit, 305/305 CTest.
- Remaining gap: `move T name` parameters on ordinary functions are still lowered as
  by-value copies; call-site ownership transfer is not implemented yet (sound, but not
  the specified move semantics).

#### build 717 — 2026-12-07

Implement call-site ownership transfer for `move T` parameters.

- `move T` is preserved in HIR parameter modes for free functions, methods, generic
  instantiations and constructors; a move parameter skips the entry retain and is
  released by the callee on every exit, including unwind.
- For handle types, MIR transfers an owned reference to a raw callee-owned temporary
  immediately before the call, after all arguments are evaluated. A later argument that
  throws leaves ownership with the caller; the call itself throwing leaves cleanup to the
  callee.
- Constructor arguments now use the shared argument builder, fixing an RC leak where a
  `move` handle argument was passed to a by-value constructor parameter.
- A call site must pass a temporary or an explicit `move` argument. Interface members,
  lambdas, function values and `extern`/`export` functions reject `move` parameters
  because their call path cannot express ownership transfer.
- New regressions: `move_param_transfer`, `ctor_move_arg_owned`, and negative
  `move_param_lvalue`/`_fnval`/`_iface`/`_lambda`; 705/705 regression, 519/519 unit,
  305/305 CTest.
- Remaining: a constructor whose first parameter is `move T` remains reserved for the
  move-constructor hook; move parameters on interface members/lambdas/function values are
  explicit 0.1 limitations.

#### build 718 — 2026-12-07

Harden the MIR verifier safety checks.

- Borrow guard may-analysis with per-edge states: a failing check branches before the rest
  of its block, so fail edges carry the state at that check rather than the block end.
  Detects double acquires and guards still active at a return; releasing an inactive guard
  stays a defined no-op.
- Borrow acquire destinations and release operands must be whole borrow-guard locals of
  reference-storage type.
- Variant tag checks: `TagCheckStmt` alternatives and constant `VariantTag` assignments
  must be within the variant's alternatives.
- Dynamic interface consistency: `MakeDynamicStmt`, `DynamicUpcastStmt` and
  `DynamicCallStmt` require matching interface types (const-qualified views accepted).
- The verifier found a real MIR cleanup bug: an unmatched catch dispatch could jump to the
  function unwind block without releasing an outer borrow guard. `insert_class_rc` now
  emits a null-safe `BorrowReleaseStmt` for every guard local at each return, covering
  bypassed cleanup paths.
- New unit tests: double acquire, unreleased guard, tag alternative range, variant-tag
  constant range, dynamic-call interface mismatch; 524/524 unit, 705/705 regression,
  305/305 CTest.
- Remaining (not representable or still draft): store/load widths, `mem*` length/target
  size, alignment, check-policy and unsafe/debug-only markers; bounds/null dominance needs
  an unsafe-region model.

#### build 719 — 2026-12-07

Add explicit compiler-level check-policy overrides.

- `BuildConfig::checks` now carries `bounds`, `null` and `overflow`. `--bounds=on|off`,
  `--null=on|off` and `--overflow=on|off` override the profile order-independently;
  `--dump-config` reports the effective policy. Turning a check off is an explicit
  unsafe/UB opt-out, not a change to the default safe contract.
- `MirLowering` uses the policy when inserting `CheckBoundsStmt` and `CheckNullStmt`;
  `--overflow=on/off` forces or suppresses signed overflow/shift checks beyond the
  debug/release default. Division and `MIN / -1` remain always checked.
- `muc test` forwards explicit check overrides to each child build.
- New unit tests cover bounds/null check omission; a new CTest covers `--dump-config`
  check reporting; 526/526 unit, 705/705 regression, 306/306 CTest.
- Remaining: per-operation `CheckPolicy`/`UnsafeNoCheck` markers and unsafe-region
  tracking; a global off switch does not distinguish safe from unsafe code.

#### build 720 — 2026-12-07

Wire the release optimization level to LLVM's IR pipeline.

- `codegen_llvm` takes `OptLevel`; `--release` now runs LLVM's new-PM default pipeline
  at O2 before object emission. The module is verified before and after optimization.
- `--dump-llvm --release` shows the optimized IR; a new CTest builds and runs
  `advanced.mu` in release mode (EH, RC, arrays, pointers).
- Remaining release gaps: `-g`/`debug_info` has no DI/DWARF emission, `debug_assertions`
  is still unused, `debug_assert` is not implemented, and `sanitizers` has no CLI/pass.
  `opt` O0/O1/O3 are reachable only through the API for now (release uses O2).

#### build 721 — 2026-12-07

Emit DWARF debug information for `-g`.

- `codegen_llvm` takes `debug_info`; `-g` creates a `DICompileUnit`, per-file `DIFile`,
  per-function `DISubprogram`, and a `DILocation` for each MIR statement. Module flags
  `Debug Info Version` and `Dwarf Version` are set; `DIBuilder` is finalized before
  verification/optimization.
- `--dump-llvm -g` exposes the DI metadata; building with `-g` produces real
  `.debug_line` DWARF (verified with `llvm-dwarfdump --debug-line`). `-g --release`
  marks the compile unit optimized.
- New CLI tests cover `--dump-llvm -g` (`!DICompileUnit`) and a `-g` build/run; 526/526
  unit, 705/705 regression, 309/309 CTest.
- Remaining debug-info gaps: no variable/parameter/type DIE emission (line tables only);
  `debug_assert`/`sanitizers` are still unimplemented.

#### build 722 — 2026-12-07

Build implicit prelude bodies on demand.

- `LoadedUnits` reports the unit resolved as the implicit `std.string` prelude; `HirBuilder`
  takes an optional lazy unit. Bodies of every other unit stay eager, while a prelude body
  is built only when a built body references it. Compiling the prelude itself keeps all
  bodies eager.
- New `hir_references` pass reports the function ids referenced by a built HIR body: direct
  calls, function values, constructors, delegate code words, string-literal factories,
  `new` leaf constructors, and dynamic-interface method tables. `build_bodies` builds the
  eager set, then the lazy set to a fixpoint.
- Lifecycle hooks, destructors, and interface conformance slots stay eager because MIR
  lowering reaches them through `HirUnit` tables rather than HIR expression references.
- New unit tests cover direct-only and transitive lazy bodies; cli_check_prelude keeps the
  prelude compiling eagerly when it is the entry unit (528/528 unit, 705/705 regression,
  310/310 CTest).
- Evidence (baseline commit `9e09c3d9` / build 721, host x86_64 Windows, LLVM 23.1.5,
  mingw GCC 16.1.0; paired alternating runs, medians): hello world build 237.2 ms ->
  99.3 ms in the default profile and 284.7 ms -> 107.4 ms in `--release`; linked release
  `text` 21,088 -> 6,960 bytes. `string_api.mu` 384.0 ms -> 354.6 ms (default) and
  797.3 ms -> 760.4 ms (release), release `text` 82,080 -> 78,112 bytes. Full CTest wall
  time 176.7 s -> 94.0 s (single run per version).

#### build 723 — 2026-12-07

Harden the MIR verifier for bounds/null checks and unsafe provenance.

- `mir::Stmt` and branch/return terminators carry an `unsafe` flag stamped while lowering inside
  `unsafe { }` blocks or unsafe functions; `MirFunction` carries `is_unsafe`.
- `CheckBoundsStmt` records the guarded array place. A new CFG must-analysis (fail edges carry
  the state at the failing check) requires a dominating bounds/null check for every indexed
  access and class-handle dereference in non-unsafe code, with writes to the guarded root or
  index invalidating the check. Static-array indices that are known non-negative constants are
  accepted without a runtime check. `--bounds=off` / `--null=off` disable the requirement.
- Every check's fail block must start with the matching `RaiseExceptionStmt`; a fail edge that
  lands anywhere else is a verifier error.
- Logical receivers (`this`) no longer get a null check on their own dereferences: call sites
  check the receiver. This also removes a null-failure path that entered destructor cleanup and
  dereferenced a null receiver.
- Initialization analysis now checks the index locals of every place projection, including
  write-only destinations (`a[i] = v` with an uninitialized `i`).
- New unit tests cover missing/misplaced checks, wrong fail blocks, unsafe exemptions, wrong
  guarded-array lengths, uninitialized index locals, and the explicit opt-outs. 535/535 unit,
  705/705 regression, 310/310 CTest.
- Remaining P0 verifier work: `mem*` length/overlap/target checks (no buffer-size information in
  MIR), alignment (needs per-operation unsafe classification), per-op `CheckPolicy` /
  `UnsafeNoCheck`, and debug-only markers.

#### build 724 — 2026-12-07

Add C memory-operation and alignment checks to the MIR verifier.

- `mir::CallStmt` carries a `MemIntrinsic` tag (Copy/Move/Fill/Compare), set by lowering for
  extern `memcpy`/`memmove`/`memset`/`memcmp` calls with the expected pointer/integer shape.
- The verifier tracks pointer origins (address-of, casts, copies, constant indices) as a
  must-analysis over the CFG: root local, byte offset, and the addressed capacity. Constant
  lengths are checked against the known destination and source capacity; `memcpy` with the
  same address or overlapping constant ranges is rejected (`memmove` allows overlap); null
  pointers with a nonzero or unknown length are rejected. Unknown origins or lengths are
  skipped.
- `ref` arguments are checked for natural alignment through the same origins; packed fields
  and other unaligned subobjects cannot bind a `ref` in safe code.
- HIR: `->` pointer dereference now requires an `unsafe` block (the method receiver `this->`
  stays safe), matching the pointer-dereference contract.
- HIR: a `ref` argument bound to an under-aligned place reports `E_SEMA_UNSAFE_REQUIRED`;
  an `unsafe` block overrides it.
- New tests cover destination capacity, overlap (memcpy vs memmove), null pointers,
  unknown capacities, arrow-unsafe diagnostics, and ref alignment. 542/542 unit, 705/705
  regression, 310/310 CTest.
- Remaining: mem* violations surface as verifier-internal errors (no user-facing diagnostic
  yet), implicit-receiver alignment is unchecked, and raw-pointer dereference gating in MIR
  waits for a trusted-lowering marker for generated closure/adaptor code.

#### build 725 — 2026-12-07

Close the MIR-verifier P0 gate for the standard-library prerequisite.

- Raw-pointer dereference gating is enabled in MIR: `Deref`/`PtrIndex` on a raw pointer in a
  non-unsafe statement is a verifier error. Ref parameters, method receivers, and
  compiler-managed `$` locals (closure environment, self bindings, generated ref temps) are
  exempt; ref-returning call results and their copies/casts are marked as safe references.
- HIR: method calls through a pointer (`p->m()`) require an `unsafe` block; an implicit
  receiver bound to an under-aligned place (packed fields) reports E_SEMA_UNSAFE_REQUIRED.
- Check statements carry a `CheckPolicy` (AlwaysCheck / DebugOnly / ReleaseElidable /
  UnsafeNoCheck); the verifier validates the value and requires UnsafeNoCheck to appear in an
  unsafe statement. All current lowering uses AlwaysCheck; global `--bounds/--null/--overflow`
  opt-outs still remove the node entirely.
- New tests cover pointer gating, UnsafeNoCheck legality, unaligned receivers, and pointer
  method calls. 546/546 unit, 705/705 regression, 310/310 CTest.
- P0 gate: the ten-item verifier minimum set is implemented. Non-blocking refinements moved
  to the backlog: mem* diagnostics remain verifier-internal errors, per-kind `UnsafeOp`
  metadata is deferred, and debug-only markers wait for `debug_assert`.

#### build 726 — 2026-12-07

Evaluate `sizeof`/`alignof` and `as` in directive conditions.

- `#if`/`#elif`/`#assert` conditions and directive-visible manifest constants now parse
  `sizeof(Type)`/`alignof(Type)` and integer `as` casts; casts are range-checked at the target
  width and reject pointer/float/delegate targets.
- A new `hir/directive_layout` probe resolves same-unit types from the already-spliced prefix:
  scalars, pointers/weak/dynamic handles, fixed arrays, enums, non-generic
  structs/classes/unions, and aliases, with C-style layout and `packed`/`align(N)`. Forward
  by-value fields, generic instances, and imported types are rejected at this point in 0.1.
- Builtin widths and signedness now live in `config/builtin_layout.hpp`, shared by `TypeTable`
  and the directive evaluator; `TypeTable::has_layout` exposes the storage-readiness predicate
  the probe uses.
- HIR constant evaluation folds `sizeof`/`alignof`/`offsetof` inside casts and arithmetic, so
  `const int W = sizeof(P) as int;` is a real unit constant and is visible to later directives.
- Tests: `if_sizeof_const`, `if_const_arm_value`, `if_generic_body` (regression), plus
  directive-evaluator and layout-probe unit tests. 554/554 unit, 708/708 regression,
  310/310 CTest.
- Performance: no generated-code change; directive-time layout only, and the builtin table
  keeps the same widths, so no size or benchmark delta is expected.

#### build 727 — 2026-12-08

Extend directive `sizeof`/`alignof` to array types and same-unit generic instances.

- `DirectiveTypeRef` now carries an ordered declarator list (Pointer / FixedArray(N) /
  DynamicArray) instead of a flat pointer depth, and parses `T[N]`, `T[]`, `T*[N]`, and `T[N]*`
  with the same pending-length folding as `Parser::parse_type`. Array extents are evaluated
  with the directive expression grammar (constants and nested `sizeof` included) and
  range-checked to 1..2^32-1.
- Same-unit generic structs/classes with pure type parameters (no constraints or value
  parameters) are layout-instantiated on demand: template registration, placeholder-before-
  fields for pointer/weak self-references, a TypeId-keyed instance cache, a 256-level depth
  guard, and `layout_valid` checks. Bare template names, arity mismatches, value arguments,
  constrained/value-parameter templates, imported generics, and by-value recursion are
  rejected.
- `DirectiveLayoutResolver` caches one parsed prefix per exact (file, token count, imported
  names) key, so several `sizeof` queries at one declaration boundary share one parse. A
  different prefix end always rebuilds, preserving text-order visibility.
- New tests: `if_sizeof_array`, `if_sizeof_generic_instance` (differential against the HIR
  layout of the same types), `if_sizeof_array_bad`, `if_sizeof_generic_bad`, plus directive,
  layout, and cache unit tests. 567/567 unit, 712/712 regression, 310/310 CTest.
- No generated-code change; directive-time layout only. Imported/unit-qualified types remain
  open (they need a loader import view and HIR visibility/ambiguity parity).

#### build 728 — 2026-12-08

Support `use`-imported public types in directive `sizeof`/`alignof`.

- The loader passes the already-loaded unit ASTs (postorder) to the directive resolver. Each
  unit gets its own layout probe with a public-type export table; a probe resolves its fields
  in its own scope plus its direct imports (unit-qualified names and unambiguous unqualified
  names, including the implicit `std.string` prelude).
- Imported types enter the querying unit's TypeTable as layout-only opaque stand-ins
  (`TypeTable::opaque_type`), so arrays, pointers, and local aggregates containing imported
  fields get the correct size/alignment without sharing cross-unit TypeIds. Private/internal
  types are not exported; ambiguous unqualified names and unknown units return nullopt.
- The prefix cache key now includes the exact imported-unit name list; a changed import view
  rebuilds.
- New tests: `if_sizeof_imported` (unqualified, unit-qualified, enum, class handle, an imported
  field inside a local struct, and the prelude `String`) and `if_sizeof_imported_bad`
  (non-public type, unknown unit). 567/567 unit, 714/714 regression, 310/310 CTest.
- No generated-code change; directive-time layout only. Imported generic instantiations remain
  unsupported: a qualified `dep.Box<int>` query is not routed across units, though an imported
  probe can instantiate its own generics internally.

#### build 729 — 2026-12-08

Instantiate imported generic templates in directive `sizeof`/`alignof`.

- The export table now includes public generic templates. A qualified or unqualified imported
  generic instance is instantiated in the exporting unit's own probe with type arguments
  reduced to their layout facts (bits, alignment, class-ness) and represented as an opaque
  stand-in in the querying unit.
- Local aggregates may contain imported generic instances; nested instances with imported
  arguments (for example `Box<P>` where `P` is imported) work through the same layout
  descriptors.
- Extended `if_sizeof_imported` with `lib.types.Box<int>`, unqualified `Box<long>`,
  `lib.types.Box<P>`, and a local struct containing `Box<int>`, all differential against the
  HIR layout. 567/567 unit, 714/714 regression, 310/310 CTest.
- No generated-code change (directive-time layout only). Generic value parameters, constraints,
  and alias templates remain unsupported at directive time.

#### build 730 — 2026-12-08

Add an explicit `-O0`/`-O1`/`-O2`/`-O3` optimization-level override.

- The driver pre-pass accepts exactly the four levels and records an override applied after
  the build profile and check overrides, so `--release -O3` and `-O3 --release` both end at
  O3; `--release` still defaults to O2. `-O` is codegen-only: it does not change
  `is_debug_build`, `debug_assertions`, or safety checks.
- `muc test` forwards the explicit level to its child builds; `--dump-config` accepts the
  flag without changing the S18.5.R07.8 format. Other `-O*` spellings exit with a usage error.
- Tests: a codegen unit test pins O0 allocas versus O1/O2/O3 promotion; eight CLI CTests
  cover override order, the invalid level, O3 build/run, test forwarding, help, and
  dump-config; regression `opt_levels` forwards `-O3` through the harness. 568/568 unit,
  715/715 regression, 318/318 CTest.
- Default debug/O0 and release/O2 artifacts are unchanged; no L1 performance claim.

#### build 731 — 2026-12-08

Implement `std.debug.assert` and `debug_assert` (S18.5.R12).

- Add contextual `builtin` declarations to the parser and `FuncDecl::is_builtin`.
- New `libs/std/debug.mu`: `SourceLocation`, `AssertionError : Error` with
  `message`/`source`, and the builtin declarations. The compiler validates the exact
  signature/default and that they live in `std.debug`.
- Calls in statement position evaluate the condition; on failure only, they build the full
  message (`prefix: user message`), construct `AssertionError` with the call-site
  `SourceLocation`, and throw it. The success path builds no display string. Both
  `catch (AssertionError)` and `catch (Error)` work, and `assert` remains active in release.
- `debug_assert` uses the `debug assertion failed` prefix in debug builds. In release the
  call is erased: arguments are still type-checked in a never-taken branch but never
  evaluated, and no default message is built.
- Builtin declarations outside std.debug or with a wrong signature report
  E_ASSERT_BUILTIN_SIGNATURE; using assert/debug_assert as a value reports E_ASSERT_AS_VALUE.
  Exceptions escaping a noexcept function or destructor terminate through the existing
  uncaught-exception path.
- Tests: assert_basic/debug_prefix/release/noexcept/dtor plus the two negative cases.
  568/568 unit, 722/722 regression, 318/318 CTest.
- No generated-code change for code that does not use these builtins; the failure path
  allocates only on failure.

#### build 732 — 2026-12-08

Add DWARF variable and type DIEs for `-g`.

- New `src/codegen/debug_info.{hpp,cpp}` builds a TypeId-keyed DIType cache: scalar builtins and
  pointers get real basic/pointer types; composite and handle kinds use name-only
  `DW_TAG_unspecified_type` (or pointer-to-unspecified) as truthful fallbacks.
- Function signatures now carry the return type and source-level parameters (plus the variadic
  marker), and `-g` emits `DILocalVariable` + `dbg.declare` for named, non-temp parameters and
  locals in the entry block. Receivers are marked artificial; compiler `$` locals are skipped.
- Every path is gated on `debug_info`; release/non-`-g` IR is unchanged. Variable locations are
  best-effort at O1-O3; O0 is the correctness contract.
- Tests: codegen unit tests for variable/type metadata and the no-`-g` isolation, `cli_debug_ir`
  (all-of IR metadata checks), and a guarded `cli_debug_dwarf` end-to-end `llvm-dwarfdump`
  check. 570/570 unit, 722/722 regression, 320/320 CTest.
- Performance: release (non-`-g`) generated code and artifacts are unchanged; `-g` grows only
  debug metadata/sections (no L1 size claim recorded).

#### build 733 — 2026-12-08

Extend `-g` DWARF with composite types and per-variable declaration lines.

- `debug_info` now emits `DICompositeType` for structs, unions, enums, arrays, and class object
  layouts (class values are pointers to the object DIE); self/mutual references use forward
  declarations with matching unique identifiers. Members carry size, alignment, and bit
  offsets; packed structs keep their true offsets.
- `MirLocal` carries the HIR declaration `Span`; `DILocalVariable` and `dbg.declare` now use
  the variable's own line/column instead of the function line.
- Still opaque: dynamic arrays, delegates, function pointers, variants, and interfaces
  (pointer/handle representations); `const` wrappers are unwrapped.
- Tests: a codegen composite-metadata test, updated IR/dumper checks for structure members,
  and per-local declaration lines. 571/571 unit, 722/722 regression, 320/320 CTest.
- No generated-code change; only `-g` debug metadata changes.

#### build 734 — 2026-12-08

Finish the DWARF handle/composite pass for `-g`.

- Delegate values emit a two-pointer struct (`code`/`env`); dynamic interface values emit
  `data`/`itable`/`tag`; `const` types emit `DW_TAG_const_type` wrappers instead of being
  unwrapped.
- Dynamic arrays and function pointers remain pointer-to-unspecified (their descriptors are
  runtime-private); variants and static interfaces remain opaque. Lexical block scopes are
  still function-level.
- Tests: a codegen handle-DIE test (delegate + dynamic interface) and a const-wrapper check.
  572/572 unit, 722/722 regression, 320/320 CTest.
- No generated-code change; only `-g` debug metadata changes.


#### build 735 — 2026-12-08

Import the C99 C standard library surface from platform headers.

- `tools/cstdgen/` extracts prototypes with `gcc -aux-info`, lists the C99
  symbols in `manifest.json`, probes macro constants, and merges per-platform
  arms. `defs.mu` owns the C type vocabulary; `std.ctypes` is not used.
- `libs/cstd` now has 16 C99 units plus `cstd.defs`: 322 functions and 131
  constants per platform, generated from UCRT and glibc headers. macOS is an
  explicit `#error` until its arm is generated.
- `va_list`/`v*`, `long double`, `_Complex`, macro-only headers, and `setjmp`
  are excluded and recorded in the per-platform JSON.
- Tests: full CTest 323/323 and regression 722/722 on Windows; a native Linux
  `smoke/linux_smoke.mu` compiles, links, and runs against glibc with LLVM 21.


#### build 736 — 2026-12-08

Add `--target` and make UCRT the Windows target runtime.

- `--target <os>[-<arch>[-<abi>]]` (and full triples) selects the target for
  check/dump commands; `build` stays native-only and rejects a cross OS/arch.
- `--dump-config` and `--dump-target` follow `--target`; `--target windows`
  defaults to UCRT. Both Windows ABI spellings now carry `CrtKind::Ucrt`;
  msvcrt is no longer a supported runtime.
- `host_target()` detects UCRT through `<cstdio>`; a ucrt64 build reports
  `x86_64-pc-windows-ucrt`.
- Guard `DISourceLanguageName` behind LLVM 23 so the compiler also builds with
  LLVM 18/21.
- Tests: unit target-option cases and three CLI target tests. 323/323 CTest
  and 722/722 regression on Windows; the ucrt64 build passes 572/572 unit tests.


#### build 737 — 2026-12-08

Normalize manifest constants and diagnose invisible aliases.

- Unit constants are masked/sign-extended to their declared type width when
  lowered to HIR; fixes width-boundary constants such as
  `const int N = -2147483648`.
- An alias that exists but is not visible now reports `E_SEMA_UNKNOWN_TYPE`
  with the owning unit ("add 'use ...;'") instead of letting an error type
  reach the MIR verifier.
- The direct cross-unit `const`-vs-literal comparison (`EOF == -1`) remains a
  known miscompile and is documented in `tools/cstdgen/README.md`.
- Tests: 323/323 CTest, 722/722 regression.


#### build 738 — 2026-12-08

Honor the optimization level in the target machine and stabilize Windows probes.

- `createTargetMachine` now receives a `CodeGenOptLevel` derived from `OptLevel`.
  Before this, `-O0` still ran the backend at its default O2 and could fold a
  cross-unit constant comparison to the wrong result (`EOF == -1`).
- Windows functions carry `no-stack-arg-probe` until codegen selects the triple
  by linker toolchain: the windows-msvc backend emits `__chkstk`, while MinGW
  provides `___chkstk_ms`. Probes are hardening, not ABI.
- New regression `const_cross_unit` covers EOF-style comparisons.
  323/323 CTest and 723/723 regression.


#### build 739 — 2026-12-08

Select the COFF environment from the linker toolchain.

- Codegen emits `x86_64/aarch64-pc-windows-gnu` objects when the selected linker
  is MinGW-style (gcc/cc/clang), and keeps `windows-msvc`/`ucrt` for
  cl/clang-cl. The MinGW environment resolves stack probes to `___chkstk_ms`;
  the MSVC one to `__chkstk`.
- Remove the temporary `no-stack-arg-probe` workaround; stack-clash probes are
  emitted again (verified with objdump on a large-frame test).
- `TargetInfo` stays the layout/ABI authority; the object environment is a
  driver/codegen concern.
- Tests: 323/323 CTest, 723/723 regression.


#### build 740 — 2026-12-08

Implement one-level signature closure for type names.

- A type directly referenced by a used unit's public signature (functions,
  methods, fields, aliases, extern/export vars) is visible to the consumer
  without a direct `use` on the declaring unit, per S15.4.
- `intmax_t` referenced by `cstd.inttypes` signatures now resolves to the
  `cstd.stdint` alias without `use cstd.stdint;`.
- New regression `signature_closure`. 323/323 CTest, 724/724 regression.


#### build 741 — 2026-12-08

Coerce ≤8-byte integer aggregates for the SysV/AAPCS64 C ABI.

- `c_aggregate` now uses the one-integer form for integer-only aggregates on
  Linux/macOS as well as Windows. This fixes `div_t` returns (and 8-byte
  integer struct parameters) on Linux.
- Float aggregates and aggregate parameters larger than 8 bytes remain
  uncoerced; `cli_abi_c_structs` stays Windows-only until full SysV/AAPCS64
  eightbyte/HFA classification lands.
- New `div_family` regression covers `div`/`ldiv`/`lldiv`/`imaxdiv`.
- Windows: 323/323 CTest, 725/725 regression. Linux: 322/322 CTest,
  725/725 regression.


#### build 742 — 2026-12-08

Complete integer aggregate coercion for SysV/AAPCS64.

- `IntPair` coerces 9–16-byte integer aggregates to `{i64, i64}`, covering
  `Big` structs by value/return and aggregate varargs on Linux/AArch64.
- Unions with an integer member classify INTEGER (SysV) / non-HFA (AAPCS64).
- Float aggregates and aggregate parameters larger than 16 bytes remain
  uncoerced until the full eightbyte/HFA classification lands.
- `cli_abi_c_structs` now runs on Windows and Linux; the Linux probe passes
  the full C interop matrix (structs by value/sret, unions, varargs, callbacks).
- Windows: 323/323 CTest, 725/725 regression. Linux: 323/323 CTest,
  725/725 regression.


#### build 743 — 2026-12-08

Complete SysV x86_64 and AAPCS64 aggregate classification.

- SysV x86_64: eightbyte classification (INTEGER/SSE), including SSE pairs and
  mixed INTEGER/SSE aggregates. Packed/unaligned and >16-byte aggregates stay
  uncoerced for now.
- AAPCS64: HFA detection (1-4 homogeneous floats/doubles) and integer packing
  for non-HFA aggregates up to 16 bytes. HFA lowering verified with `llc`:
  `{float,float}` uses s0/s1, `{double,double}` d0/d1, `{float,float,float}`
  s0/s1/s2; mixed non-HFA uses x0/x1.
- New `float_probe`/`float_helper` C ABI test covers F2/D2/DI/ID/F3 on Linux.
- Windows: 323/323 CTest, 725/725 regression. Linux: 324/324 CTest,
  725/725 regression.


#### build 744 — 2026-12-08

Add memory-class aggregate lowering and call-site ABI attributes.

- SysV x86_64 and AAPCS64 aggregates larger than 16 bytes (and SysV
  packed/unaligned aggregates) use ByRef: byval parameters and sret returns.
- Calls now carry sret/byval attributes. sret selects the hidden-return
  register (x8 on AAPCS64); byval copies a memory-class aggregate to the
  callee's stack slot.
- The float ABI probe gains S3 (three longs, 24 bytes). Linux passes it;
  AAPCS64 lowering is verified with `llc` (stack parameter, x8 sret).
- Windows: 323/323 CTest, 725/725 regression. Linux: 324/324 CTest,
  725/725 regression.


#### build 745 — 2026-12-08

Generate cstd.defs and stdint typedefs from a target probe.

- `gen_defs.py` compiles and runs one C probe on the target and records type
  sizes, alignments, signedness, and `tm`/`lconv` offsets. Hand-written
  platform type arms are gone.
- The stdint fixed/least/fast/intmax/intptr typedefs are generated into a
  fragment; the hand-written stdint manuals are removed.
- `merge.py` combines per-platform defs into the existing `#if` tree. The same
  probe is the macOS/ARM64 generation path for CI.
- Windows: 323/323 CTest, 725/725 regression. Linux: 324/324 CTest,
  725/725 regression.


#### build 746 — 2026-12-08

Add macOS cstd generation and the CI matrix.

- `extract_clang.py` parses clang AST JSON (Apple clang has no `-aux-info`);
  on Linux its extraction matches gcc for every function unit.
- `gen_macos.py` probes the target ABI and generates the macOS units;
  `merge_into_libs.py` installs the generated arm into `libs/cstd` for CI
  testing. Darwin stdio/errno glue is added under `manual/`.
- CI matrix: Windows UCRT64, Linux x64, Linux ARM64, macOS ARM64. The macOS job
  generates cstd, runs CTest/regression, and uploads the `cstd-macos` artifact.
- The committed `libs/cstd` macOS arm remains an explicit `#error` until the
  generated artifact is reviewed and committed.

#### build 747 — 2026-12-08

Commit the macOS `cstd` arms, completing the three-platform C99 surface.

- All 17 units (`cstd.defs` plus 16 headers) now carry Windows, Linux, and
  macOS `#if` arms in `libs/cstd`; the macOS arm comes from the CI-generated
  `cstd-macos-arm64` artifact and was installed with `merge_into_libs.py`.
- Darwin gaps are covered: `wctype` declares the 14 `isw*`/`tow*` functions
  that libSystem exposes as macros (18 total), and `stdlib` includes
  `qsort`/`bsearch`/`atexit` after stripping clang nullability qualifiers.
- Verified with the artifact-producing run: macOS ARM64 322/322 CTest and
  725/725 regression, Linux x64/ARM64 324/324 and 725/725; Windows UCRT64
  323/323 CTest and full regression locally.
- `tools/cstdgen/README.md` records the three-arm status and the remaining
  drift check as the next step.

#### build 748 — 2026-12-08

Split the HIR builder into per-concept translation units. No behavior change.

- `src/hir/hir_builder.cpp` (18.5k lines, ~820 KB) is replaced by
  `src/hir/builder/`: 31 translation units (`driver`, declarations, conformance,
  generics, instantiation, types/traits, statements/places, expressions) plus
  `detail.hpp`/`detail.cpp` for the helpers shared across them.
- The 3k-line `build_nonbinary_expression` switch is now a dispatcher; each
  expression category (literals, names, calls, operators, aggregates) lowers in
  its own file behind a guarded helper.
- Every builder `.cpp` is under 1000 lines (largest: 984). The old
  `-mbig-obj` workaround for COFF section limits is no longer needed.
- Verified with a clean rebuild (zero warnings) and the full suite: 323/323
  CTest.

#### build 749 — 2026-12-08

Split the parser into per-grammar-area translation units. No behavior change.

- `src/syntax/parse/parser.cpp` (3.9k lines) is replaced by `parser.cpp`
  (cursor and entry points), `parser_fstring`, `parser_lookahead`,
  `parser_decl`, `parser_decl_aggregate`, `parser_decl_enum`, `parser_type`,
  `parser_stmt`, `parser_match`, and `parser_expr`. Shared token helpers live
  in `parser_detail.hpp`.
- Every parser `.cpp` is under 1000 lines (largest: 707).
- Verified with 323/323 CTest.

#### build 750 — 2026-12-08

Split MIR lowering into per-area translation units. No behavior change.

- `src/mir/mir_lower.cpp` (2.8k lines) is replaced by `mir_lower.cpp`
  (driver and CFG helpers), `mir_lower_function`, `mir_lower_class_rc`,
  `mir_lower_drop`, `mir_lower_stmt`, `mir_lower_place`, `mir_lower_expr`,
  and `mir_lower_expr_category`. `mir_lower_detail.hpp` holds the shared
  void-operand helper.
- The 1k-line `lower_expr` visitor dispatches seven large categories
  (construct, new-array, call, question, weak upgrade, binary, conditional)
  to out-of-line helpers.
- Every lowering `.cpp` is under 1000 lines (largest: 635).
- Verified with 323/323 CTest.

#### build 751 — 2026-12-08

Split the MIR verifier into per-area translation units. No behavior change.

- `src/mir/mir_verify.cpp` (2.8k lines) now only exposes `verify_mir`; the
  `Verifier` class declarations live in `mir_verify_internal.hpp`, and the
  bodies are split across `mir_verify_core`, `mir_verify_type`,
  `mir_verify_checks`, and `mir_verify_init`.
- The verifier's template helpers stay inline in the internal header; all
  other methods are out-of-line definitions.
- Every verifier `.cpp` is under 1000 lines (largest: 858).
- Verified with 323/323 CTest.

#### build 752 — 2026-12-08

Split LLVM code generation into per-area translation units. No behavior change.

- `src/codegen/llvm_codegen.cpp` (3.3k lines) now only exposes `codegen_llvm`;
  the `Generator` class declarations live in `codegen_internal.hpp`, and the
  bodies are split across `codegen_generator` (setup, debug info, output),
  `codegen_function`, `codegen_runtime`, `codegen_expr`, `codegen_stmt`,
  `codegen_aggregate`, and `codegen_cabi`.
- Nested ABI enums and the `constexpr` classifier stay inline in the internal
  header; all other methods are out-of-line definitions.
- Every codegen `.cpp` is under 1000 lines (largest: 891).
- Verified with 323/323 CTest.

#### build 753 — 2026-12-08

Split the type table implementation. No behavior change.

- `src/types/type_table.cpp` (1k lines) keeps layout queries and conversion
  rules; composite construction and interning move to
  `type_table_construct.cpp`. The layout helpers live inline in
  `type_table_detail.hpp`.
- Both translation units are under 1000 lines (largest: 635).
- Verified with 323/323 CTest.

#### build 754 — 2026-12-08

Split the driver sources. No behavior change.

- `src/main.cpp` keeps the front-end pipeline and CLI dispatch; the process
  helpers (quoting, command execution, path resolution) move to
  `driver_tools.cpp`, and the `muc test` runner moves to
  `driver_test_runner.cpp`. Shared declarations and driver-wide state live in
  `driver_internal.hpp`.
- `main.cpp` drops from 1.2k to 771 lines; every driver `.cpp` is under 1000.
- Verified with 323/323 CTest.

#### build 755 — 2026-12-09

Deduplicate the platform arms in `libs/cstd`. No API or behavior change.

- `merge.py` now splits each platform arm into whole top-level elements
  (declarations, structs, methods) and emits elements identical on all
  platforms once, in the base arm's order. Only genuinely platform-specific
  elements stay in one `#if` group; multi-line constructs are never split.
  Declarations are order-independent in Mulan, so the shared prefix is safe.
- The merge re-evaluates every platform's text from the merged unit and
  refuses to write a unit whose elements do not round-trip (multiset equality,
  since only order may change); `--rewrite-libs` is idempotent.
  `merge_into_libs.py` rebuilds whole units with the macOS arm instead of
  inserting one block.
- `libs/cstd` shrinks from 2024 to 1119 lines (17 units); e.g.
  `string.mu`/`ctype.mu` have no arms at all, while `math.mu` keeps only
  `lrint`/`lround`/`scalbln` in arms (C `long` spelling).
- Every unit type-checks for all three targets; Windows CTest 323/323 passes.

#### build 756 — 2026-12-09

Report mem-intrinsic safety violations as user diagnostics.

- `verify_mir_detailed` keeps the failure category and source span;
  `verify_mir` remains the string-only wrapper used by tests.
- `check_mem_intrinsic` marks null-with-nonzero-length, length-past-the-object,
  memcpy same-address, and memcpy overlap as user violations at the call span;
  shape/type inconsistencies stay internal compiler errors.
- The driver reports them as `E_MEM_INTRINSIC` with a primary span instead of
  "internal error: MIR verifier"; function/block prefixes are not added to
  user messages.
- Unit tests cover the user-failure flag, span, and message. Full CTest
  323/323, regression 727/727.

#### build 757 — 2026-12-09

Release managed struct values at statement end and on nested drops.

- Call results of managed types now include managed structs (`String` and other RC
  structs) as statement temporaries: `take(owned())` inside a loop releases each
  iteration's value at the end of its statement instead of only at function return.
- A returned managed temporary transfers into a snapshot before the statement-end
  release, so `return String.__format_integer(...)` keeps the value alive across the
  return retain (f-string fixtures regressed without this).
- Dropping a manual-lifecycle struct now releases managed struct fields that have no
  user destructor of their own (released as a value), in both the scope drop and the
  constructor-unwind drop.
- `dest = move src` on a field-derived aggregate (struct/variant/union without an
  assignment hook) lowers as a transfer: the bits move, the source is zeroed, and no
  retain is inserted (S07.4.R02.1). A move hook that transfers a managed struct field
  no longer leaks one reference per call, where the callee's by-value shell is never
  dropped.
- Regression `rc_managed_struct_fields` covers the statement temporary, the nested
  field drop, and the move-hook transfer; the live counter must return to zero and
  the case fails on the previous build. Full CTest 323/323, regression 728/728.

#### build 758 — 2026-12-09

Run the destructor of manual-lifecycle expression temporaries.

- A returned manual-lifecycle struct is an expression temporary: it registers for a
  statement-end drop that runs the user destructor and releases the unconsumed fields
  (registration happens after the call, so the exception edge never destroys a value
  that was never constructed). Discarded calls, receiver materializations, and
  temporaries held until the end of a statement now release what they own.
- A whole-local assignment to a `$tmp*` materialization local scopes it to its block,
  and a whole-local assignment marks the local initialized, so receiver temporaries
  drop at block exit instead of leaking their unconsumed fields.
- By-value manual-lifecycle parameters are owned by the callee: a temporary argument
  hands the value over (zeroed after the call, removed from the statement temporaries)
  instead of being released by the caller as well.
- The return-path drop of by-value struct parameters now runs the same walk as a scope
  drop: the user destructor first, then the owned fields, then the storage is zeroed.
- `emit_struct_drop` is indexed by the MIR local (the HIR and MIR indices coincide for
  declared locals).
- `materialize_place` keeps a `move` receiver's move marker: `(move p).method()` moves
  `p` into the receiver temporary (the source is zeroed) instead of copying it and
  double-owning the value; MIR lowers a move assignment of a manual-lifecycle struct
  as a bit transfer plus a zeroed source.
- Regression `manual_temp_lifetime` covers by-value temporary arguments, moved
  arguments, receiver leftovers (temporary and local receivers), and discarded
  temporaries. Full CTest 323/323, regression 729/729.

#### build 759 — 2026-12-09

Drop constructor fields assigned through helper calls.

- The constructor cleanup is created when any field contains a user destructor or is a
  managed struct: a managed struct field (no destructor of its own) is released
  unconditionally by the cleanup block, matching the zeroed-at-entry field storage.
- A `this.field` address handed to a call inside a constructor marks the field
  constructed before the call, so a helper taking `ref` that assigns the field (and
  then throws) still gets the field destructor run on the unwind path. The call's
  receiver argument is excluded: it names the object, it does not construct a field.
- Regression `ctor_ref_field_cleanup` covers the managed struct field and the field
  with a user destructor, both assigned through a `ref` helper before a constructor
  throw (fails on the previous build). Full CTest 323/323, regression 730/730.

#### build 760 — 2026-12-09

Describe function pointers and variants in DWARF.

- A function pointer type is a pointer to a `DW_TAG_subroutine_type` carrying the
  parameter and return types, instead of an opaque pointee.
- A variant is a struct with a `tag` member (32-bit) and a `payload` union holding
  one struct per payload-carrying alternative; each alternative's payload struct
  places its types at the variant's `payload_offsets`. Synthesized DIE names are kept
  alive for DIBuilder finalization.
- The `debug_info` fixture gains a variant and a function-pointer parameter; the
  dwarfdump check asserts the Pick/Pick.Some/union/subroutine DIEs, and a codegen
  unit test covers the IR metadata. Dynamic arrays (runtime descriptor contract) and
  lexical blocks (MIR scope info) remain open.
- Unit tests 576/576, full CTest 323/323, regression 730/730.

#### build 761 — 2026-12-09

Record unsafe-operation kinds and safety notes in MIR.

- `Stmt` and the branch/return terminators carry `UnsafeKind` (pointer access, pointer
  store, move through a pointer, unsafe call, raw storage) classified during lowering
  from the statement shape, plus `has_safety_note` when the operation is covered by an
  enclosing `unsafe { }` block with a `// SAFETY:` comment, or by an unsafe function's
  `/// # Safety` documentation (`HirUnsafeBlock` now carries the comment flag).
- `--dump-mir` annotates unsafe statements and terminators (`unsafe=pointer-access`,
  `safety-note`): an audit trail over the existing `unsafe` flag, which still drives the
  verifier's check exemptions unchanged.
- Unit test `mir.classifies_unsafe_operations` covers pointer read/write/call/return
  classification and the safety note. Unit tests 577/577, CTest 323/323, regression
  731/731.

#### build 762 — 2026-12-09

Transfer whole-local managed values out of returning functions.

- `return local;` for a managed value (String, class handle, dynamic array, delegate,
  weak, managed variant) stores the value into the return slot as a transfer and zeroes
  the local on that path instead of copying (retain) and then dropping the local. A
  by-value managed struct parameter keeps the copy path because it is borrowed from the
  caller.

#### build 818 — 2026-12-15

Add restricted local `ref`/`const ref` bindings (decision 115; C1 prerequisite).

- Syntax/AST/parser: `ref T r = init;` / `const ref T r = init;` local declarations
  (`auto` rejected; optional comma declarators); AST `DeclStmt` carries `is_ref`.
- HIR: root tracking for local ref bindings with lexical-scope root freeze: root cannot be
  moved/dropped/reassigned/mutably written/reborrowed while a binding is active; direct reads
  only with const bindings; method calls on the root conflict with active bindings; multiple
  const ref bindings allowed; alias bindings rejected. Initializers must be a named place or
  a direct ref-returning call with a named root; temporaries and const/non-const mismatches are
  rejected. Class/dynamic-array roots acquire a hidden borrow guard for the binding scope.
  Ref bindings cannot be lambda-captured, returned as ref, moved, stored, or sent across tasks;
  passing to `ref`/`const ref` parameters is allowed as a call-scoped reborrow.
- Tests: new `local_ref` runtime case and negative `local_ref_temporary`, `local_ref_const`,
  `local_ref_conflict`, `local_ref_capture`, `local_ref_move`; removed obsolete `ref_var_decl`
  must-fail. CTest 335/335, unit 618/618, regression 1092/1092.

#### build 819 — 2026-12-15

Implement compile-time predicates in `#if` directive conditions (S10.6.R03.3).

- Directive evaluator: parses `predicate(Type)` calls for the S10.6.R03 predicate set
  (`copyable`, `movable`, `nothrow_moveable`, `nothrow_default`, `nothrow_assignable`,
  `has_default`, `is_pod`, `packed_safe`, `union_member_safe`, `is_value`, `is_reference`,
  `is_class`, `is_const`, `sendable`, `shareable`, `const_shareable`), resolves the type
  through the existing prefix/layout probe, and returns a directive bool.
- HIR directive layout probe: tracks per-type hook facts, constructor/default facts,
  `const class/struct` marker, field default-initializer presence, and trait masks;
  evaluates all predicates for local types, builtin types, imported concrete types, and
  imported generic instances without duplicating a full HIR environment.
- Tests: new `if_predicates` runtime case (POD/union/const/no-copy/generic/String/imported
  traits) and negative `if_predicate_unknown_type`; CTest 335/335, unit 618/618,
  regression 1094/1094.

#### build 820 — 2026-12-15

Allow explicit `align(N)` on zero-sized struct/union aggregates (decision 125).

- Removed the `reject_zero_size_align` rejection (`decl_type.cpp`, `anonymous_union.cpp`,
  `instantiate_type.cpp`, `hir_builder.hpp`): `align(N)` on a ZST now keeps `sizeof == 0`
  and reports `alignof == N`; static arrays keep stride 0 with element alignment N;
  `packed_safe` still rejects explicit `align(N) > 1`; ZSTs remain outside C ABI.
- Tests: replaced the `empty_struct_align` rejection case with positive `zst_align`
  (aligned ZST struct/packed struct/union, holder layout offsets/padding, array sizeof/align,
  `std.mem.alloc_object` canonical pointer alignment); CTest 335/335, unit 618/618,
  regression 1094/1094.

#### build 821 — 2026-12-15

Evaluate enum initializers in HIR manifest evaluation and enable `enum E : ulong` (#268).

- AST/parser: `EnumVariantDecl` stores the explicit initializer expression; the parser keeps
  a folded value for AST-only consumers but no longer rejects expressions it cannot fold.
- HIR: enum types are created with placeholder values in `declare_enums` and completed after
  global constants (`complete_pending_enums` / lazy `ensure_enum_variants`) using the manifest
  evaluator, with cycle detection. Initializers now accept `sizeof`/`alignof`/`offsetof`,
  constant arithmetic/casts, unit constants, and qualified enum references (including nested
  references inside expressions); range checks use the expression width/signedness and
  detect implicit-next overflow per underlying type. Union zero-value hints are emitted after
  enum completion.
- Constant evaluator: nested `E.A` field references resolve inside expressions; direct
  `-9223372036854775808` is accepted; manifest constants carry width/unsignedness;
  `ulong` enum underlying types are allowed and values above `INT64_MAX` are handled
  (`18446744073709551615ul` valid, `-1` rejected).
- Tests: `issue268_enum_const_expr` extended with `sizeof` and qualified enum reference forms;
  new `enum_underlying_ulong` case plus negative `enum_underlying_ulong_next` and
  `enum_underlying_ulong_negative`; updated #268 error expectations. CTest 335/335, unit
  618/618, regression 1096/1096.

#### build 822 — 2026-12-15

Complete nested variant patterns and nested `ref` bindings in guarded match (#281).

- Guarded variant lowering (`build_variant_guarded_match`) now parses recursive payload
  pattern trees, validates nested alternatives/base types, builds nested tag conditions,
  binds nested by-value/ref payloads with full projection paths, and checks exhaustiveness
  recursively across unguarded arm patterns (including partial nested coverage).
- Ref-binding detection scans nested patterns, so guarded and unguarded nested `ref`/
  `const ref` bindings project into the original addressable scrutinee; the unguarded path
  no longer rejects nested ref bindings.
- Tests: new `issue281_guarded_variant` runtime case covering guarded nested bindings,
  three-level guarded patterns, guarded nested `ref` mutation, and unguarded nested ref
  projections. CTest 335/335, unit 618/618, regression 1097/1097.

#### build 823 — 2026-12-15

Phase 0 fiber/task runtime skeleton: single-carrier scheduler, stacks, context switch, trampoline.

- New embedded runtime layout `runtime/task/`: `muc_task.h` public Phase 0 API,
  `muc_context.h` context layout, `muc_task.c` stack allocator/scheduler/trampoline, and
  `muc_context_x86_64.S` context switch assembly.
- Context switch: Windows x64 saves/restores GPR callee-saved registers, XMM6-XMM15, MXCSR
  and x87 control word, and updates TEB StackBase/StackLimit/DeallocationStack on every
  switch; System V x86_64 saves callee-saved GPRs plus MXCSR/x87 control. Initial frames set
  up ABI entry stack alignment (including Windows shadow space).
- Stack allocator: per-task reserve with one guard page, page-rounded usable region,
  default 256 KiB, min 16 KiB, max 1 GiB; Windows uses reserve + commit, POSIX uses
  `mmap` + `mprotect`; tasks are never moved or copied.
- Scheduler/trampoline: single-carrier FIFO cooperative scheduler with spawn/yield/join
  (join from a task blocks on its target and wakes on completion), stable task ids
  (root/main = 1, spawned from 2), opaque `MucTask` handles, one-time boundary exception
  transfer slot via `muc_task_set_exception` consumed by join, stack bounds/remaining
  queries, and `muc_task_stack_check` software overflow diagnostic.
- Tests: `tests/unit/task_runtime_test.cpp` covers spawn/join/ids, round-robin yield order,
  nested spawn/join blocking, boundary exception transfer, stack validation/bounds, and
  monotonic spawn ids (6 new tests). CTest 335/335, unit 624/624, regression 1097/1097;
  clean build zero warnings. x86_64 Windows/System V only; arm64/macOS tests are gated until
  the Phase 3 backends land.

#### build 824 — 2026-12-15

Task runtime Phase 1 runtime core: M:N cooperative carriers, task-aware sync, gate task id.

- Scheduler (`runtime/task/muc_task.c`): configurable carrier count (default hardware
  concurrency; main carrier + worker carriers), intrusive per-carrier ready queues plus a
  global injection queue and cross-carrier work stealing, park/unpark, migration of
  suspended tasks between carriers without copying/moving stacks, condition-variable sleep
  for idle carriers, and deadlock detection on the main join loop. `MucTaskConfig` also sets
  the default stack size. `muc_task_current_carrier_id()` added for diagnostics.
- Cross-thread handoff uses `running_on` + state under the scheduler lock; every context
  switch returns through the current carrier root context, and task TLS reads go through
  non-inlined accessors so a task migrated after a switch never uses a cached TLS block from
  its previous carrier.
- Task-aware sync primitives (`runtime/task/muc_task_sync.h`): mutex, condvar (atomically
  releasing/reacquiring the mutex), semaphore, barrier, once, rwlock. Blocking operations
  park the current task instead of blocking the carrier.
- Shared-class gate (`runtime/sync/muc_gate.c`): optional `MUC_TASK_RUNTIME` path uses
  task identity (`muc_task_current_id`) as gate owner and task-aware mutex/condvar for
  contention; the existing OS-based fallback remains when the task runtime is not linked.
- Tests: task runtime suite now has 9 cases (M:N parallel execution, multi-carrier sync
  park/wake, task-aware gate recursion/contention), 627/627 unit tests pass. Standalone
  `bench/task_runtime_bench.c` measured 100k parked tasks with 4 carriers and 16 KiB stacks:
  486 ms total (sanity run, Windows x64 host).
- Note: compiler `para`/`para for` lowering still uses the sequential bootstrap in this
  build; the parallel lowering is the next Phase 1 step.

#### build 825 — 2026-12-16

Lower `para` / `para for` to the M:N task runtime and embed the task runtime.

- HIR (`src/hir/builder/para.cpp`): lifts each `para` section into a hidden
  `void($env)` function with a capturing-delegate environment, copies/freezes enclosing
  captures (including nested capture tracking and shared-class `this` capture), stores
  expression results through a parent slot pointer, and emits runtime task spawn/join
  operations. `para for` statement form lifts the body once, spawns one task per element
  through a growable task list (array/range/container/cursor paths share the loop hook),
  captures the loop value/index plus outer locals, and joins all tasks after the loop.
- Runtime ABI: added `muc_task_spawn_release`, `MucTaskList` create/spawn/join and the
  task-boundary exception transfer path; `muc_task_runtime` accepts owned delegate
  environments released by the task trampoline, and the task-aware sync primitives remain
  used by compiler-generated capture/exception paths.
- MIR/codegen: new task spawn/join/list statements; exception boundaries capture caught
  Error/Exception payloads via a compiler-generated try/catch in both unwind and pending
  EH modes, and transfer/rethrow the first exception at join. Codegen links the embedded
  task runtime when needed; shared-class gate compiles its task-aware branch when both
  runtimes are linked. Targets without the x86_64 Windows/System V backend keep the
  sequential `para` lowering and do not link the task runtime.
- Tests: new regression cases `para_parallel` (expression/captures/nested/exception),
  `para_for_parallel` (array/range/index/dynamic/empty/shared counter/exception), and
  `para_this_shared` (shared-class method `this` capture); task runtime unit suite adds
  spawn-release/task-list coverage (unit 628/628). Full default/pending regression
  1100/1100 each; CTest 335/335.
- Performance / size evidence: programs without `para` are unaffected (sequential path
  remains byte-compatible at the MIR/codegen layer and no task runtime is linked). The
  standalone runtime benchmark `bench/task_runtime_bench.c` measured 100,000 parked tasks
  with 4 carriers and 16 KiB shallow stacks at ~486 ms total on a Windows x64 host
  (spawn 255 ms, release 63 ms, join 168 ms; single host sanity run, not a paired
  before/after and no linked-size claim). Remaining Phase 1 items: standard sync/channel/
  task library wrappers and `TaskGroup` API, cooperative cancellation, `para for` value
  form, shared-class borrow-word atomicity/debug lock depth and L1 evidence.

#### build 826 — 2026-12-16

Support the expression (value) form of `para for`.

- Parser/AST: added `ParaForExpr` and trailing-expression storage on `ForInStmt`;
  `parse_para_for_body` accepts a final expression without `;` in a `para for` body, in
  both expression position and statement position. A value-form `para for` statement is
  evaluated and its result discarded; an ordinary statement form remains unchanged.
- HIR: expression-form `para for` lifts the body and its trailing value expression in one
  lexical scope, creates a zeroed dynamic array result `T[]`, and writes each element
  through a captured per-iteration result pointer guarded by a parent position counter.
  Result length is preallocated from the static/dynamic array length, container `length()`,
  or range bounds (including inclusive/exclusive and positive/negative step counts).
  Parallel targets spawn one task per element through the existing task list; targets
  without the x86_64 Windows/System V backend invoke the lifted delegate synchronously.
  Added `E_PARA_SECTION_TYPE` and `E_PARA_FOR_RESULT` diagnostics and rejected `para for
  ref` in expression position.
- Tests: new `para_for_expr` runtime case (static/dynamic/container/range/step/index/
  empty/class/shared-class/exception/statement-position value forms), plus negative cases
  `para_for_expr_void` and `para_for_expr_ref`; pending-EH build passes; aarch64 MIR
  fallback verified. Full default/pending regression 1103/1103 each; CTest 335/335;
  unit 628/628.
- Performance / size evidence: programs without the new form emit identical code; the new
  lowering uses the existing task runtime and adds no runtime ABI. No paired L1 benchmark
  or linked-size comparison was run, so no "faster/smaller" claim is made.
- Known limitation: value-form `para for` over a custom `next()/current()` cursor is
  diagnosed as unsupported yet (statement form remains supported).

#### build 827 — 2026-12-16

Complete shared-class runtime follow-ups: borrow-word atomicity and debug no-yield lock depth.

- Task runtime (`runtime/task/muc_task.h`, `muc_task.c`): bump `MUC_TASK_RUNTIME_VERSION`
  to 4; track a per-task/root shared-class `lock_depth` with `muc_task_lock_enter`,
  `muc_task_lock_leave`, and `muc_task_current_lock_depth`. In `MUC_TASK_DEBUG` builds,
  scheduling yield points (`muc_task_yield`, join blocking, sync park, condvar wait)
  terminate when `lock_depth > 0`; release builds omit the check.
- Shared-class gate (`runtime/sync/muc_gate.c`): the task-aware gate updates lock depth
  around acquired `lock{}` sections only in `MUC_TASK_DEBUG` builds. The driver propagates
  `debug_assertions` into message runtime compile flags and cache keys for the embedded
  task and sync runtimes.
- Codegen (`src/codegen/codegen_stmt.cpp`): `BorrowAcquireStmt`/`BorrowReleaseStmt` for
  shared-class objects use atomic RMW add/sub (acq_rel) and `BorrowCheckStmt` uses an
  acquire load; single-thread builds and non-shared/dynamic-array borrow words keep the
  existing non-atomic path.
- Tests: new codegen unit test verifies atomic shared-class borrow IR and the
  single-thread plain path; new task runtime unit test covers lock-depth enter/leave
  accounting (unit 630/630); new regression `shared_lock_no_yield` aborts in the debug
  build with `muc: task runtime: yield inside shared class lock` and returns normally
  under `--release`. CTest 335/335; default/pending regression 1104/1104 each.
- Performance / size evidence: release builds emit no lock-depth calls in the gate and
  no lock-depth checks in the task runtime; shared-class borrow acquire/release change
  from a plain load/store to one atomic RMW (required for correctness, unchanged code
  size class); no L1 benchmark or linked-size comparison was run, so no "faster/smaller"
  claim is made.

#### build 828 — 2026-12-16

Support generic `shared class` declarations and deferred shared-capability constraints.

- HIR type construction (`instantiate_type.cpp`): generic shared class instances now keep
  the shared type flag (`complete_class(..., is_shared)`), reject mutable public fields and
  unsupported shared weak fields, create/record `SharedClassState` public-field checks, and
  populate method metadata (`is_constructor`/`is_destructor`/`method_owner`/`constructor_owner`/
  `is_operator`/`operator_symbol`) so shared field-access analysis and capability derivation
  work for instantiated methods/constructors.
- Constraints (`generic.cpp`, `generic_call.cpp`, `shared_capabilities.cpp`): capability
  queries before capability finalization are optimistic; `sendable`/`shareable`/
  `const_shareable` constraints are recorded with their type/value bindings and re-evaluated
  after `finalize_shared_classes()`, so instances such as `Vec<Cell<int>>` (`T: sendable(T)`)
  accept shareable shared classes while non-shareable shared classes still fail with
  `E_SEMA_TYPE_MISMATCH`.
- Tests: new runtime `shared_generic_class` (generic shared cell captured safely by `para`
  and used as `sendable` generic argument), negative `shared_generic_constraint_rejected` and
  `shared_generic_public_field`; removed old `shared_generic_rejected` negative. CTest
  335/335; unit 630/630; default/pending regression 1106/1106 each.
- Performance / size evidence: generic `shared class` monomorphizes to the existing shared
  class layout/RC/gate code; deferred constraints are compile-time only and add no runtime
  code. No L1 benchmark or linked-size comparison was run, so no "faster/smaller" claim is
  made.

#### build 829 — 2026-12-16

Support the value form of `para for` over custom `next()/current()` cursors.

- HIR (`src/hir/builder/para.cpp`, `for.cpp`): cursor value form lowers sequentially
  (the cursor has no precomputable length), runs the lifted body through the delegate
  synchronously, and maintains a growing `T[]` result: each iteration allocates
  `T[position + 1]`, moves existing elements, appends the current item, releases the old
  array, and stores the new handle. Empty cursors return an empty dynamic array; cursor
  exceptions propagate to the enclosing try/catch without task-boundary capture.
- Task-boundary capture is now omitted for sequential (non-parallel) `para` lowering so
  synchronous delegate calls propagate exceptions normally; task spawns still capture
  boundary exceptions.
- MIR (`src/mir/mir_lower_expr.cpp`): register the indirect-call callee temp in
  `statement_temps_` so an unwind edge from a throwing delegate call releases the
  call-only environment reference (fixes a leaked delegate env on unwinding calls).
- Tests: new runtime `para_for_cursor_expr` (iterator cursor, empty cursor, class-handle
  results, exception cleanup) passes in default/pending EH and verifies MIR for
  aarch64; CTest 335/335; unit 630/630; default regression 1107/1107; pending regression
  1107/1107.
- Performance / size evidence: only cursor value-form lowering changes at compile time;
  existing array/range/container value forms and statement forms are unchanged. Cursor
  append moves the previous elements each iteration (O(n²) copies) and runs sequentially;
  a result-collector ABI for parallel cursor value form is a later optimization. No L1
  benchmark or linked-size comparison was run.

#### build 830 — 2026-12-16

Reserve a per-execution-context task-local slot in the Phase 1 runtime.

- Task runtime (`runtime/task/muc_task.h`, `muc_task.c`): bump
  `MUC_TASK_RUNTIME_VERSION` to 5; add `muc_task_local_get`/`muc_task_local_set`
  backed by a `void*` slot in `MucTask` and the root/main runtime context. Spawned
  tasks start with null (no inheritance), values follow the task across carrier
  migration, and the root/main slot is independent of child tasks. Language-level
  task-local semantics, destructors, and inheritance remain pending per 16 S16.5.R02.
- Tests: task runtime unit suite adds a migration/yield/child-isolation local-slot case
  (unit 631/631); CTest 335/335; default/pending regression 1107/1107 each; Mulan
  build includes no standard-library or compiler changes.
- Performance / size evidence: one pointer field is added to the opaque runtime task
  record and root context; get/set are single pointer accesses with no locking and are
  not called by existing programs. No L1 benchmark or linked-size comparison was run.

#### build 840 — 2026-12-17

Implement runtime initialization and cleanup of unit objects (decisions 128 and 130).

- AST/parser: unit-level `unsafe T x = expr;` stores its initializer; declaration order is
  recorded across unit consts and unsafe variables; the parser tracks the end of the last
  selected `use` in the spliced unit.
- HIR: complex unit const (non-built-in scalar type: pointer, function value, enum,
  aggregate, handle, array, `String`, ...) and explicitly initialized `unsafe` unit variables
  become runtime-initialized unit objects with zero-initialized global storage and generated
  per-unit init/cleanup functions in declaration order; simple built-in scalar consts remain
  manifest constants. Initializers are checked/built as ordinary runtime expressions;
  read/write/`ref` access to `unsafe` unit variables keeps the `unsafe` fence, complex unit
  const is a safe read-only view, and access goes through a generated place so
  RC/retain/release and copy/move hooks apply.
- HIR/MIR: `HirInitPlace` constructs/stores initializers directly into the zeroed unit-object
  destination (constructors, struct/array literals, hook paths, managed temporary moves); a
  `fresh` MIR assignment flag suppresses releasing the uninitialized destination; new
  `unit_init_order`/`entry_main` metadata flows to codegen.
- Codegen: when a program has runtime unit objects, the user entry is renamed and a C `main`
  wrapper runs per-unit initializers in deterministic `use`-graph DFS postorder (dependencies
  before dependents), registers each completed unit's noexcept cleanup with `atexit` (reverse
  unit/declaration order, interleaved with the C/C++ LIFO sequence), then calls user `main`;
  init catches `Error`/`Exception`, reports to stderr, and exits nonzero so completed units
  clean up; task/`para` creation on the init path is rejected statically when reachable and
  aborts at runtime through indirect paths.
- Diagnostics: `E_UNIT_INIT_POSITION`, `E_UNIT_INIT_FORWARD_DEPENDENCY`,
  `E_UNIT_INIT_PARALLEL`; `E_UNSAFE_UNIT_VAR_INIT` retired; `E_UNSAFE_UNIT_VAR_TYPE` is only
  for bare non-POD declarations.
- Tests: unit `hir.lowers_runtime_unit_initializers`; regression `unit_init_basic`,
  `unit_init_order`, `unit_init_cross`, `unit_init_failure`, and negative
  `unit_init_position`/`unit_init_forward_dependency`/`unit_init_parallel`. Unit 634/634,
  regression 1182/1182, CTest 340/340.
- Performance/size: existing programs whose unit state is only simple scalar manifest
  constants or bare POD unsafe variables emit no init/cleanup functions or wrapper `main`;
  programs with runtime unit objects add BSS storage plus one init/cleanup call per object and
  one `atexit` registration per unit (the spec-mandated new behavior). No L1 benchmark or
  linked-size comparison was run, so no faster/smaller claim is made.

#### build 851 — 2026-12-19

Support strict unit-name suffix qualification and `use ... as` aliases (decision 144).

- Names: a unit qualifier prefix may be a full unit name, a trailing run of its segments
  (`string.utf8.f`, `utf8.f`), or an alias bound by `use a.b as x;`. Qualifier resolution is
  strictly unique: candidates are matching aliases plus directly imported units (including
  implicit prelude imports) whose full name ends with the written segments, deduplicated by
  target unit; zero candidates is not found/not imported and two or more is an ambiguity
  error listing the candidate full names. There is no full-name or load-order priority.
- `use` aliases: the existing import set is unchanged (`use a.b as x;` still imports `a.b`'s
  visible declarations) and `x` is only a current-unit qualifier prefix, not exported or
  transitive; duplicate aliases and aliasing `std.comptime` are errors; relative `use` can
  carry an alias.
- Implementation: new `src/source/unit_name.hpp` shared resolver; HIR builder unified all
  qualified lookups (expressions/globals/types/generics/extensions) on it, removed the old
  global short-name registration fallback, and fixed library visibility to use the resolved
  unit's full name (also fixing same-library internal access via a short qualifier).
  Directive constant evaluation and layout probing resolve suffix/alias qualifiers with the
  same rule over the `use` bindings visible in text order at that condition.
- Specs: 00 decision 144; 15 S15.3.R02/R03, 06 S06.3.R01.2, 10 S10.3.R03.4,
  12 §5, 18 S18.5.R03.7, glossary.
- Tests: new regression `unit_qualifier_alias` and negative cases
  `unit_qualifier_ambiguous`, `unit_qualifier_alias_duplicate`,
  `unit_qualifier_alias_ambiguous`, `unit_qualifier_alias_scope`,
  `unit_qualifier_not_imported`; new unit tests
  `loader.records_use_aliases_and_rejects_duplicates` and
  `directives.unit_qualifier_suffix_and_alias_resolve_constants` /
  `directives.unit_qualifier_ambiguity_is_an_error`. Unit 649/649, CTest 340/340, clean
  build zero warnings.
- Performance/size: front-end name-resolution and directive parsing only; emitted IR for
  existing programs is unchanged. Qualified references resolve at compile time with the
  same static dispatch, so no L1 benchmark or linked-size comparison was run and no
  faster/smaller claim is made. The default-initialized `TypeInfo::param_modes` silences a
  missing-field-initializer warning without changing layout or codegen.

#### build 852 — 2026-12-20

Allow non-overloaded, non-generic struct/class static methods as function values (decision 145).

- HIR: `Type.method` / `Type<Args>.method` in value position resolves the unique static
  method of a struct/class and lowers it to the same `fn` function pointer value as a free
  function (`HirFunctionValue` + shared `build_function_value`), so `fn → delegate` implicit
  conversion (env = null), assignment, arguments, returns, fields, arrays, unit variables and
  comparisons work unchanged. Default arguments do not enter the function type; `noexcept`,
  `unsafe`, `ref`/`const ref` parameter modes come from the lowered declaration; `Type<Args>`
  uses the instantiated type's static method.
- Diagnostics: overloaded static methods (including alongside a generic overload) and
  method-level generic static methods report `E_SEMA_UNSUPPORTED`; static methods with `move`
  parameters report `E_SEMA_UNSUPPORTED`; private static methods used as values outside the
  declaring type report `E_SEMA_PRIVATE_ACCESS`; missing names report `E_SEMA_UNKNOWN_NAME`.
  Instance methods (`obj.m`) and interface static members remain non-values.
- Specs: 00 decision 145; 06 S06.2.R01.8, S06.2.R04.4, S06.4.R02.1/R02.4/R02.5;
  10 S10.3.R05.8; 15 S15.5.R04.6; 09 S09.3.R02.10.
- Tests: new regression `static_method_value` (struct/class/generic-instance static methods,
  fn/delegate targets, direct argument conversion, private static method value inside the
  type, `ref` parameter mode, `noexcept`, `unsafe`, default-argument signature) and negative
  cases `static_method_value_overload`, `static_method_value_generic`,
  `static_method_value_private`, `static_method_value_move`, `static_method_value_missing`.
  Targeted run 6/6; full suite results in the commit verification.
- Performance/size: front-end HIR lowering only. A static method value lowers to the same
  function pointer and delegate thunk as the equivalent free function; no new runtime code,
  layout, or ABI change. No L1 benchmark or linked-size comparison was run, so no
  faster/smaller claim is made.

#### build 853 — 2026-12-20

Split table-free ASCII/UTF-8 helpers out of `std.string` and add the byte/codepoint
views of `String`.

- `std.string.ascii` (new unit): free byte predicates/transforms (`is_ascii`, `is_digit`,
  `is_alpha`, `is_alphanumeric`, `is_hex_digit`, `is_whitespace`, `is_upper`, `is_lower`,
  `to_lower`, `to_upper`).
- `std.string.utf8` (new unit): `Codepoint` alias (`int`), `DecodedCodepoint`, `decode_at`,
  `is_char_boundary`, `is_valid`, `encode_into`; table-free and independent of `std.unicode`.
- `String` storage/API now uses `byte` throughout (`inline_buf`, backing buffers, helpers);
  `char` remains only at C ABI boundaries (`cstr`, literals, compiler `__from_static` contract).
  The 24-byte SSO layout is unchanged.
- `std.string`: `char_at` renamed `codepoint_at`; added `codepoint_count`, `codepoints()`
  (`CodepointCursor`), `bytes()` (`ByteCursor`), `is_ascii`, `trim_start`, `trim_end`,
  `to_ascii_upper`; `trim`/`to_ascii_lower`/`to_ascii_upper` delegate to `std.string.ascii`;
  `index_of` returns `Option<isize>` instead of `-1`.
- `std.core.string`: `substr(offset, count)` is a byte offset/count with strict bounds and
  UTF-8 character-boundary checks (`IndexError` otherwise, no clamping); `__from_owned` and
  `StringBuilder` buffers are `byte[]`.
- Specs: `spec/lib_spec/string-api.md`, `scope.md`, `unit-map.md`, `style.md`,
  `implementation-policy.md`, `security.md`, `layers.md`, `lang_spec/zh/13-memory.md`,
  glossary, and `discuss/2026-12-20-std-string-split.md`.
- Tests: updated `string_char_at`, `string_api`, `string_methods`, `stdlib_string`,
  `literals`, `string_layout` and the HIR String prelude stub; new regressions
  `string_tools`, `string_codepoints`. String regression subset 28/28; unit 649/649;
  CTest 340/340; clean build zero warnings.
- Performance/size: ASCII/UTF-8 helpers are inlineable free functions; existing String
  operations call the same byte loops (or `decode_at` for codepoint decoding). `substr`
  adds O(1) boundary checks. No layout/ABI change; no L1 benchmark or linked-size comparison
  was run, so no faster/smaller claim is made.

#### build 854 — 2026-12-20

Validate `String.from_bytes` and fix argument classification / String index expression typing.

- `std.core.string`: `String.from_bytes(byte[]) -> Result<String, Utf8Error>` validates UTF-8
  and returns the first invalid byte offset in `Utf8Error.offset`; new
  `unsafe String.from_bytes_unchecked(byte[])` performs the raw copy. Existing callers/tests
  updated to unwrap or handle the `Result`.
- Compiler: `classify_call_arguments` no longer calls `resolve_place` (which emitted
  `E_SEMA_CONST_ASSIGNMENT` for `String[i]` and leaked subscript HIR expressions for array
  index arguments in qualified calls). Added AST-only `guess_place_is_const` for overload
  ranking and classify `String[i]` as a `byte` prvalue.
- Compiler: `guess_expr_type` now resolves `This`, implicit field identifiers in methods, and
  `String[i] -> byte`; reads of `text[i]`/`this.text[i]` on String fields now lower.
- Specs: `lib_spec/string-api.md`, `lang_spec/zh/13-memory.md`, and the discussion record
  updated for the validated/unchecked constructors and compiler fixes.
- Tests: new `string_qualified_index`, negative `from_bytes_unchecked_unsafe`; updated
  `string_api`, `string_tools`, `const_step3_fixes`, `unit_init_basic`. String subset 29/29;
  unit 649/649; CTest 340/340; clean build zero warnings.
- Performance/size: `from_bytes` adds one linear UTF-8 validation scan before copying;
  `from_bytes_unchecked` keeps the previous raw-copy cost. The compiler fixes affect overload
  classification only (no codegen change). No layout/ABI change; no L1 benchmark or
  linked-size comparison was run.

#### build 855 — 2026-12-20

Adopt the single-method `Option<T> next()` value cursor protocol and add `std.cursors` /
`std.interfaces`.

- Compiler (`src/hir/builder/for.cpp`): value cursors are recognized by `next() -> Option<T>`
  and lowered as a tag-checked loop whose `Some` payload binds the loop variable (`for x`
  reads/copies; `for move x` moves out of the payload, including move-only types); `for ref` /
  `for const ref` require ref cursors (`bool next()` + `current() -> ref/const ref T`);
  `build_for_in` dispatch accepts Option cursors without `current()`.
- New `std.cursors`: `ICursor<T>` (`Option<T> next()`), `IRefCursor<T>` (`bool next(); ref T
  current()`), `IConstRefCursor<T>` (`bool next(); const ref T current()`), and `struct
  Cursor<T>` adapting `delegate () => Option<T>` (copies share the closure environment).
- New `std.interfaces`: `IConstIndex<T>` (read-only `length()` + `operator[]`) and
  `IIndex<T> : IConstIndex<T>` (adds `ref T operator[]`), replacing the old read-only
  `IIndex` / mutable `IMutIndex` naming.
- `std.string`: `ByteCursor` and `CodepointCursor` drop their cached `current_*` fields and
  implement `Option<T> next()`.
- Specs: 00 decision 146, 02/05/06/09/10/11/glossary, rule-map; lib_spec scope/unit-map/style/
  layers/string-api; discussion record `discuss/2026-12-20-cursors-and-index-interfaces.md`.
- Tests: migrated `cursor_basic`, `cursor_rc_release`, `para_for_cursor_expr`, `cursor_forin`,
  `cursor_step_unsupported`, `hir_test`; new `std_cursors`, `cursor_value_move`. Cursor
  subset 7/7; unit 649/649; CTest 340/340; clean build zero warnings.
- Performance/size: value cursors no longer cache a current element; the Option loop adds one
  tag check per iteration compared with the bool+current protocol. `Cursor<T>` adds an indirect
  delegate call only for lambda adapters; concrete cursors (String etc.) remain direct calls.
  No storage layout/ABI change; no L1 benchmark or linked-size comparison was run.

#### build 856 — 2026-12-20

Make by-value lambda capture copies mutable across calls (decision 147).

- Lambda lowering (`src/hir/builder/lambda.cpp`): ordinary `[x]` by-value captures now bind a
  ref alias to the closure environment field instead of copying the field into a per-call local,
  so mutations persist across calls while the outer variable stays unchanged. Struct `[this]`
  points `this` directly at the environment copy (field mutations persist in the closure copy);
  nested lambdas copy the current environment value when capturing an outer capture by value.
  `[ref x]`, weak captures, class `[this]` and non-alias ref-binding capture rules are unchanged.
- `HirLocal` gains `capture_env_alias` to distinguish these environment aliases from user ref
  bindings.
- Specs: 00 decision 147; 06 S06.4.R03.3; discussion record
  `discuss/2026-12-20-lambda-capture-mutation.md`; cursor note updated.
- Tests: new `lambda_capture_mutation` (ordinary capture, struct `[this, by]`, outer unchanged);
  `std_cursors` uses natural `[x]` state capture. Callable call resolution handles ref-local
  captures (`delegate` captured by value and invoked through its env alias). Lambda 16/16,
  delegate 22/22; unit 649/649; CTest 340/340; clean build zero warnings.
- Performance/size: by-value captures no longer copy the captured value into a local temp on
  every call or retain/release a second handle; access goes through the environment field.
  No layout/ABI change for delegates; no L1 benchmark or linked-size comparison was run.

#### build 857 — 2026-12-20

Add `String.lines`, `String.replace` and `last_index_of` to `std.string`.

- `String.lines()` splits byte text on LF or CRLF, strips the CR of a CRLF terminator,
  keeps a lone CR as data, and does not emit an extra empty line for a trailing
  terminator (empty string yields an empty array).
- `String.replace(needle, replacement)` replaces every occurrence of a non-empty needle
  (empty needle throws `InvalidOperationError`), computes the output size with overflow
  checks and builds the resulting byte buffer directly.
- `last_index_of(s, needle) -> Option<isize>` returns the last byte offset; empty needle
  returns `Some(s.length())`, matching `index_of`'s empty-needle `Some(0)`.
- Specs: `lib_spec/string-api.md`, `lib_spec/style.md`, discussion record updated.
- Tests: new regression `string_more` (empty/LF/CRLF/trailing/blank/lone-CR lines, replace
  multibyte/shrink/growth/no-match/empty error, last_index_of cases). Unit 649/649;
  CTest 340/340; clean build zero warnings.
- Performance/size: pure Mulan byte loops; `replace` performs one count scan and one
  write scan, returning a shared copy when no occurrence exists. No layout/ABI change; no
  L1 benchmark or linked-size comparison was run.

#### build 858 — 2026-12-20

Add byte/code-point slicing and padding helpers to `std.string`.

- `left(n)` / `right(n)`: byte slicing; `n` beyond the length returns the whole string,
  negative `n` or cuts inside a UTF-8 sequence throw `IndexError`.
- `codepoint_left(n)` / `codepoint_right(n)`: code-point slicing with the same clamping
  and error rules (malformed input throws `IndexError`).
- `left_pad(width, fill = ' ')` / `right_pad`: byte target width with a single ASCII
  `char` fill (non-ASCII fill throws `InvalidOperationError`); width below the byte length
  returns the string unchanged.
- `codepoint_left_pad(width, fill = 32)` / `codepoint_right_pad`: code-point target width
  with any valid `Codepoint` fill; invalid scalar throws `InvalidOperationError`.
- Specs: `lib_spec/string-api.md`, `lib_spec/style.md`, discussion record updated.
- Tests: new regression `string_slices` (ASCII/multibyte slicing and boundary errors,
  codepoint slicing, byte/codepoint padding, non-ASCII fill rejection, invalid fill).
  Unit 649/649; CTest 340/340; clean build zero warnings.
- Performance/size: slicing returns shared substrings via `substr` (O(1) backing share);
  codepoint slicing scans only to the boundary; padding allocates one exact-size byte
  buffer. No layout/ABI change; no L1 benchmark or linked-size comparison was run.

#### build 859 — 2026-12-20

Make `String.split` / `lines` lazy cursors, add `ICursor.to_array` and `String.join`.

- `std.cursors`: `ICursor<T: has_default(T) & movable(T)>` gains default `to_array()` collecting
  the remaining elements into a dense `T[]` using `match move` (works for nocopy movable
  elements; non-default/non-movable concrete cursors can still use `for move` without conforming).
- `std.string`: `split(separator) -> SplitCursor` and `lines() -> LineCursor` return lazy
  `ICursor<String>` implementations that own copies of their strings; array callers migrate to
  `.to_array()`. `String.join<T: ICursor<String>>(parts)` joins a cursor with the receiver as
  separator.
- Compiler: generic method instantiation now lowers declaration types/constraints/parameters
  in the template's declaring unit instead of the caller's unit, fixing visibility of
  `ICursor` from `std.string.join` for callers that only `use std.string`.
- Tests: `string_more` (split/lines cursors, to_array, join), migrated `string_api`/`sso_string`,
  `cursor_value_move` exercises move-only `to_array`. Unit 649/649; CTest 340/340; clean
  build zero warnings.
- Performance/size: split/lines no longer allocate result arrays or perform a counting pass;
  each cursor owns two retained String handles and yields substring views. `join` builds one
  `StringBuilder`. Compiler change affects declaration lowering context only. No layout/ABI
  change; no L1 benchmark or linked-size comparison was run.

#### build 860 — 2026-12-20

Add `String.split_any` and `String.split_whitespace` cursor methods.

- `split_any(separators) -> SplitAnyCursor`: splits at any Unicode code point present in
  `separators` using code-point decoding/comparison (multibyte separator sets work
  correctly); empty separator set yields the whole string once; consecutive/trailing
  separators produce empty pieces consistent with `split`.
- `split_whitespace() -> SplitWhitespaceCursor`: splits into non-empty fields on runs of
  ASCII whitespace (space, `\t`, `\r`, `\n`, `\v`, `\f`); non-ASCII whitespace stays data.
- Both are concrete cursor structs implementing `ICursor<String>` (no lambda adapter
  allocation/indirection or shared closure state).
- Specs: `lib_spec/string-api.md`, `lib_spec/style.md`, discussion record updated.
- Tests: new regression `string_split_any` (multibyte separator sets, consecutive/trailing/
  empty cases, cursor loop, whitespace collapse, all-whitespace, non-ASCII U+3000).
  Unit 649/649; CTest 340/340; clean build zero warnings.
- Performance/size: lazy single-pass cursors owning String copies; `split_any` compares
  source code points against the separator set (typically tiny), `split_whitespace` scans
  bytes with the ASCII predicate. No layout/ABI change; no L1 benchmark or linked-size
  comparison was run.

#### build 861 — 2026-12-20

Fill out basic String methods and StringBuilder operations.

- `String`: add `center_pad(width, fill = ' ')` (byte width) and
  `codepoint_center_pad(width, fill = 32)` (code-point width), with extra padding on the
  right matching f-string centering; `to_bytes()` copying the byte content;
  `is_blank()` (empty or ASCII whitespace only); `strip_prefix` / `strip_suffix`
  returning `Option<String>`.
- Move the basic String helpers `starts_with`, `ends_with`, `contains`, `index_of`,
  `last_index_of`, `repeat` into `extend String` and remove the free-function spellings;
  update callers/tests to method calls.
- `StringBuilder`: add `capacity()`, `reserve(additional)`, and `truncate(new_length)`;
  fix `with_capacity` losing reserved capacity when returned by value (`return move`).
- Specs: `lib_spec/string-api.md`, `lib_spec/style.md`, discussion record updated.
- Tests: new regression `string_extra` (byte/code-point centering, to_bytes, is_blank,
  strip_prefix/suffix, builder capacity/reserve/truncate); migrated `assert_basic`,
  `assert_debug_prefix`, `string_codepoints`, `string_methods`, `string_more`,
  `string_step2_fixes`, `use_list`, `stdlib_string`. Unit 649/649; CTest 340/340; clean
  build zero warnings.
- Performance/size: `to_bytes` and center padding allocate one exact-size buffer;
  `center_pad` returns a shared copy when no padding is needed. The `with_capacity` fix
  preserves the intended preallocation instead of dropping it on return. No layout/ABI
  change; no L1 benchmark or linked-size comparison was run.

#### build 862 — 2026-12-20

Implement the `std.unicode` property core and generated property table.

- New `libs/std/unicode.mu`: `UNICODE_VERSION_MAJOR/MINOR/PATCH` (15/0/0),
  `UnicodeVersion`/`unicode_version()`, `GeneralCategory` (30 categories),
  `category`, `is_letter`, `is_uppercase`, `is_lowercase`, `is_titlecase`, `is_mark`,
  `is_number`, `is_digit` (Nd), `is_alphanumeric`, `is_punctuation`, `is_symbol`,
  `is_separator`, `is_control`, `is_format`, `is_ascii`, `is_whitespace` (Unicode
  White_Space), and `combining_class`; out-of-range codepoints throw
  `InvalidOperationError`.
- New `libs/std/unicode/properties.bin` (23,535 bytes, sha256
  `1aca72e96f6e5de9f4a5323caa83e2324dd5a68732ed771dc50d9ac69cff9883`) generated by
  `tools/unicodegen/gen_unicode.py` from Unicode 15.0.0 (Python 3.12 `unicodedata`),
  embedded via `embed("unicode/properties.bin")`: category ranges and non-zero
  combining-class ranges.
- Specs: new `lib_spec/unicode-api.md`; updated `unit-map.md`, `scope.md`,
  `lib_spec/README.md`, discussion record `discuss/2026-12-20-std-unicode-core.md`.
- Tests: new regression `std_unicode_props` (version, all 30 categories, predicates,
  White_Space edge cases, combining classes, range errors); generator `--check` passes.
  Unit 649/649; CTest 340/340; clean build zero warnings.
- Performance/size: the embedded table adds ~23 KB of read-only static data only to
  programs that `use std.unicode`; category lookups are a binary search over ~4007
  ranges (12 steps), combining class over ~290 non-zero ranges. `std.string` does not
  pull the table. No L1 benchmark or linked-size comparison was run.

#### build 863 — 2026-12-20

Implement `std.unicode.convert` and fix manual-lifecycle temporaries in aggregate/match paths.

- New `libs/std/unicode/convert.mu`: `Utf16Error { index }` and `Utf32Error { index }`;
  `extend String` encoders `to_utf16()` (`ushort[]` code units), `to_utf32()`
  (`Codepoint[]`), and byte-order forms `to_utf16_le/be()`, `to_utf32_le/be()`;
  free-function decoders `from_utf16(ushort[])`, `from_utf32(Codepoint[])`,
  `from_utf16_le/be(byte[])`, `from_utf32_le/be(byte[])` returning
  `Result<String, Utf16Error|Utf32Error>` with the code-unit index of the first
  ill-formed unit/scalar (truncated trailing bytes at `length / unit_width`);
  validators `is_valid_utf16`, `is_valid_utf32`, and `_le/_be` byte forms.
  No BOM is added or stripped; malformed UTF-8 in a `String` receiver throws `IndexError`.
- Compiler fixes exposed by heap `String` results:
  - Aggregate member initialization (struct/array/union literals and variant payloads)
    now runs copy/move constructor hooks for hook-bearing `String`/struct values and
    transfers temporary manual-lifecycle storage instead of bit-copying and destroying the
    temporary (which freed the shared buffer). Variant payloads now use the same path;
    `emit_hook_construct` passes each operand's actual place pointer type and retypes call
    operands to the unqualified hook pointer.
  - Dynamic array literal elements use the same fresh-initialization helper, running
    copy/move hooks instead of raw `HirAssign`.
  - Variant `match` now moves a moved scrutinee through the derived move hook, binds
    payloads through copy/move hooks (or storage transfer) and releases bindings with
    `HirRelease` instead of zero-assignment (which leaked manual-lifecycle owners);
    `is` bindings/temporaries use the same path.
  - MIR initialization and check-availability dataflow are worklist-based (bitset
    initialization sets) and borrow-guard analysis skips functions without guards, so large
    functions with many match/cleanup blocks verify in linear time.
- Tests: new regression `std_unicode_convert` (empty/ASCII, mixed widths, exact byte
  orders, scalar boundaries, BOM, UTF-16/UTF-32 unit and byte errors with indices,
  malformed UTF-8) and `managed_temp_init` (struct field, dynamic array literal, Result
  payload unwrap/match copy+move, leak checker clean). Unit 649/649; CTest 340/340;
  clean build zero warnings.
- Performance/size: conversion is two-pass (count then exact-size allocate), no Unicode
  tables; byte-order forms wrap the unit encoders. Compiler lowering adds no runtime
  overhead beyond the hooks already required by value semantics; verifier changes only
  affect compile time. No L1 benchmark or linked-size comparison was run.

#### build 864 — 2026-12-20

Implement `std.unicode.case` (locale-independent full case mapping and case folding).

- New `libs/std/unicode/case.mu` bound to embedded `libs/std/unicode/case.bin`
  (151,700 bytes, Unicode 15.0.0, sha256
  `cf07619006095b131900ad7641c73d0258f12ccfee952230f581a20f1515628d`):
  - scalar simple mappings `to_lowercase`, `to_uppercase`, `to_titlecase`, `case_fold`
    (UnicodeData Simple_* and CaseFolding statuses C/S; out-of-range throws
    `InvalidOperationError`);
  - `extend String`: `to_lower()` (full lowercase with the Final_Sigma context rule,
    using `Cased` and `Case_Ignorable`), `to_upper()`, `to_title()` (per-codepoint full
    titlecase, no word segmentation), `case_fold()` (full C+F folding); malformed UTF-8
    in the receiver throws `IndexError`;
  - locale-tailored tr/az/lt SpecialCasing rules and Turkic casefold `T` entries excluded.
- New `tools/unicodegen/gen_case.py` + README update: deterministic generator pinned to
  Python 3.12's UCD 15.0.0 (`str.lower/upper/title/casefold`; simple-mapping exception
  tables pinned from UnicodeData/CaseFolding 15.0.0; `Cased` from
  `islower/isupper/istitle`; `Case_Ignorable` from categories plus 17 Word_Break
  MidLetter/MidNumLet/Single_Quote code points); `--check` verifies the committed binary;
  tables were cross-checked against the official Unicode 15.0.0 UCD files.
- Tests: new regression `std_unicode_case` (scalar simple mappings and range errors,
  full expansions, Final_Sigma contexts including Cased/Case_Ignorable overlaps,
  folding examples, malformed UTF-8, heap output). Unit 649/649; CTest 340/340 (unwind
  and pending); `gen_case.py --check` passes.
- Performance/size: `case.bin` adds ~152 KB of read-only static data only to programs
  that `use std.unicode.case`; string conversions do two passes (size then fill) with
  binary searches over sorted mapping tables and an exact-size output buffer. No
  layout/ABI change; no L1 benchmark or linked-size comparison was run.

#### build 865 — 2026-12-20

Implement `std.unicode.normalize` (NFC / NFD / NFKC / NFKD and quick check).

- New `libs/std/unicode/normalize.mu` with embedded `libs/std/unicode/normalize.bin`
  (126,712 bytes, Unicode 15.0.0, sha256
  `5b0a3175ae8fedb12d56a5182e2c70f0137a9dfcb8a6a5b5958d8c557e595174`):
  - `NormalizationForm { Nfc, Nfd, Nfkc, Nfkd }` and
    `NormalizationQuickCheck { Yes, No, Maybe }`;
  - `extend String`: `normalize(form)`, `is_normalized(form)`, `quick_check(form)`;
    malformed UTF-8 in the receiver throws `IndexError`;
  - recursive canonical/compatibility decomposition tables (Hangul LV/LVT
    algorithmic), canonical ordering via `std.unicode.combining_class`, standard
    canonical composition with blocking and Full_Composition_Exclusion handling,
    quick-check tri-state property ranges.
- New `tools/unicodegen/gen_normalize.py` + README update: deterministic generator
  pinned to Python 3.12's UCD 15.0.0; generated tables verified against
  DerivedNormalizationProps.txt; `--check` passes.
- Tests: new regression `std_unicode_normalize` (canonical/compatibility/Hangul,
  canonical ordering, composition blocking and exclusions, quick check states,
  `is_normalized`, malformed UTF-8). Additionally the implementation passed all
  19,069 unique rows of Unicode 15.0.0 `NormalizationTest.txt` in a temporary
  conformance harness. Unit 649/649; CTest 340/340 (unwind and pending).
- Performance/size: `normalize.bin` adds ~127 KB read-only static data only to
  programs using `std.unicode.normalize` (plus core `properties.bin` for combining
  classes); normalization does count/fill passes with exact-size code-point and
  byte buffers, binary searches for decompositions/compositions/quick-check ranges,
  and insertion-sort canonical ordering. No layout/ABI change; no L1 benchmark or
  linked-size comparison was run.

#### build 866 — 2026-12-20

Implement `std.unicode.segment` (UAX #29 grapheme, word, and sentence segmentation).

- New `libs/std/unicode/segment.mu` with embedded `libs/std/unicode/segment.bin`
  (54,342 bytes, Unicode 15.0.0, sha256
  `384b889dbd128b6b55f4852c83e3086bb1612126da64f4e20db9df7dc8477742`):
  - `extend String`: `graphemes() -> GraphemeCursor`, `words() -> WordCursor`,
    `sentences() -> SentenceCursor`; cursors implement `ICursor<String>`, own a
    source copy, decode once, and yield substrings covering the whole source;
    malformed UTF-8 from an unchecked string throws `IndexError` on cursor
    construction; empty strings yield no segments;
  - Grapheme rules GB1-GB13/GB999 (Extended_Pictographic ZWJ sequences, RI
    pairing, Hangul, Prepend/SpacingMark/Extend); Word rules WB1-WB16/WB999
    (WB4 ignore tokens, WB3c ZWJ x ExtPict, MidLetter/MidNum lookahead,
    ExtendNumLet, RI parity); Sentence rules SB1-SB11/SB998 (SB5 ignore tokens,
    ParaSep breaks, terminal Close*/Sp* context with SB8 lowercase lookahead).
- New `tools/unicodegen/gen_segment.py`; vendored compact source extract
  `tools/unicodegen/ucd/segmentation-15.0.0.txt` (derived from Unicode 15.0.0
  GraphemeBreakProperty/WordBreakProperty/SentenceBreakProperty/emoji-data
  with source SHA-256 checksums in its header); `--check` passes; README
  updated.
- Tests: new regression `std_unicode_segment` (grapheme clusters incl. CRLF,
  combining marks, Hangul, emoji ZWJ, flags; word boundaries; sentence
  boundaries; cursor ownership/lifecycle; malformed UTF-8). The implementation
  passed every row of Unicode 15.0.0 `GraphemeBreakTest.txt` (602),
  `WordBreakTest.txt` (1,823), and `SentenceBreakTest.txt` (502) in a temporary
  conformance harness. Unit 649/649; CTest 340/340 (unwind and pending).
- Performance/size: `segment.bin` adds ~54 KB of read-only static data only to
  programs that `use std.unicode.segment`; cursors decode the source string once
  and find each next boundary by scanning properties with binary-search range
  lookups (word/sentence boundary checks re-scan bounded lookbehind/lookahead
  token context). No layout/ABI change; no L1 benchmark or linked-size comparison
  was run.

#### build 867 — 2026-12-20

Implement `std.unicode.line_break` (UAX #14 line break opportunities).

- New `libs/std/unicode/line_break.mu` with embedded
  `libs/std/unicode/line_break.bin` (22,855 bytes, Unicode 15.0.0, sha256
  `8cdefcc092feac0ca3dfb087629f711d64bd5c87ab6aface290f849f046f0192`):
  - `extend String`: `line_breaks() -> LineBreakCursor`; `LineBreakCursor`
    implements `ICursor<String>`, owns a source copy, and yields consecutive
    chunks split at every allowed UAX #14 break opportunity (mandatory or
    optional), covering the whole source; empty strings yield no segments;
    malformed UTF-8 from an unchecked string throws `IndexError` on cursor
    construction;
  - rules LB4-LB31 with LB1 resolved at table generation time, LB9/LB10
    base+CM/ZWJ tokenization, LB8a ZWJ, LB14-17 `SP*` contexts, LB21a Hebrew
    hyphen, LB30 EAW F/W/H parenthesis exclusion, LB30a RI parity, LB30b emoji
    modifiers (`EB` and `ExtPict & Cn` x `EM`);
  - uses the UAX #14 Example 7 regular-expression number tailoring (the one
    used by the official LineBreakTest): tailored LB25 number rules and
    matching tailored LB13.
- New `tools/unicodegen/gen_line_break.py`; vendored compact source extract
  `tools/unicodegen/ucd/linebreak-15.0.0.txt` (from Unicode 15.0.0
  `LineBreak.txt`, source SHA-256 recorded in its header); generator resolves
  LB1 and packs EAW/ExtPict&Cn flags; `--check` passes; README updated.
- Tests: new regression `std_unicode_line_break` (basic Latin/numbers/parentheses,
  hard breaks LF/CRLF/CR/BK, ZW space break, ZWJ, CJK, RI flags, emoji ZWJ,
  cursor ownership/lifecycle, malformed UTF-8). The implementation passed all
  7,654 rows of Unicode 15.0.0 `LineBreakTest.txt` in a temporary conformance
  harness. Unit 649/649; CTest 340/340 (unwind and pending).
- Performance/size: `line_break.bin` adds ~23 KB read-only static data only to
  programs that `use std.unicode.line_break`; cursors decode and tokenize once,
  then boundary checks use binary-search property lookups with bounded scans
  for SP* / number / RI contexts. No layout/ABI change; no L1 benchmark or
  linked-size comparison was run.

#### build 868 — 2026-12-20

Implement `std.unicode.bidi` (UAX #9 bidirectional algorithm).

- New `libs/std/unicode/bidi.mu` with embedded `libs/std/unicode/bidi.bin`
  (15,891 bytes, Unicode 15.0.0, sha256
  `c89cd77041e22a4e834e52ed8d60409349804d925bd95339ef416f8b763741b9`):
  - `enum BidiClass` (23 UAX #9 classes) and `bidi_class(cp)`;
  - `to_mirrored(cp)` for Bidi_Mirroring_Glyph (rule L4);
  - `enum BidiDirection { Auto, Ltr, Rtl }`; `struct BidiResolution`
    (`paragraph_level`, `levels` with -1 for X9-removed characters,
    `visual_order` input indices);
  - `extend String`: `resolve_bidi(direction = Auto)` and
    `to_visual(direction = Auto)` (reorders per L2, omits X9-removed
    characters, does not mirror); malformed UTF-8 throws `IndexError`;
  - implements P2/P3 (isolate skipping), X1-X10 (embeddings, overrides,
    isolates, overflow counters, FSI first-strong, X9 removal), BD13 isolating
    run sequences, W1-W7, N0 paired brackets (BD16 with 63-element stack and
    canonical-equivalence keys), N1/N2, I1/I2, L1, and L2.
- New `tools/unicodegen/gen_bidi.py`; vendored compact source extract
  `tools/unicodegen/ucd/bidi-15.0.0.txt` (resolved Bidi_Class ranges from
  Unicode 15.0.0 DerivedBidiClass.txt incl. @missing defaults, BidiBrackets.txt,
  BidiMirroring.txt with source checksums); `--check` passes; README updated.
- Tests: new regression `std_unicode_bidi` (all class lookups, mirroring,
  Auto/Ltr/Rtl cases, mixed scripts/numbers, UAX #9 bracket pair example,
  explicit embedding removal, isolates/FSI, empty and malformed input). The
  implementation passed all 91,707 rows of Unicode 15.0.0
  `BidiCharacterTest.txt` and all 490,846 rows / 770,241 direction checks of
  `BidiTest.txt` in temporary file-reading harnesses. Unit 649/649; CTest
  340/340 (unwind and pending).
- Performance/size: `bidi.bin` adds ~16 KB read-only static data only to
  programs that `use std.unicode.bidi`; resolution allocates per-codepoint
  arrays and processes isolating run sequences with binary-search property
  lookups. No layout/ABI change; no L1 benchmark or linked-size comparison was
  run.

#### build 869 — 2026-12-20

Implement `std.unicode.collate` (Unicode Collation Algorithm with DUCET 15.0.0).

- New `libs/std/unicode/collate.mu` with embedded `libs/std/unicode/collate.bin`
  (409,150 bytes, Unicode 15.0.0, sha256
  `fe56d99c4cbfb5d11ca35a1d4cf1b9d7c43ee75707c7e49b21928360f2e52d70`):
  - `enum CollationStrength { Primary, Secondary, Tertiary, Quaternary,
    Identical }` and `enum CollationAlternate { NonIgnorable, Shifted }`;
  - `collate(a, b, strength = Tertiary, alternate = Shifted) -> int` returning
    -1 / 0 / 1; malformed UTF-8 in either argument throws `IndexError`;
  - implements UCA NFD normalization via `std.unicode.normalize`, longest
    contiguous contraction matching (up to 3 code points) with discontiguous
    non-starter lookahead (S2.1.1-S2.1.3), implicit weights for Siniform
    scripts, core/other Han unified ideographs, and other code points,
    non-ignorable and shifted variable weighting, and levels through the
    identical tie-break (S3.10 NFD code-point order).
- New `tools/unicodegen/gen_collate.py`; vendored pinned source extract
  `tools/unicodegen/ucd/collate-15.0.0.txt` (Unicode 15.0.0
  `allkeys-15.0.0.txt` entries and `@implicitweights` directives plus
  `PropList.txt` `Unified_Ideograph` ranges; source SHA-256 checksums in its
  header); `--check` passes; README updated.
- Tests: new regression `std_unicode_collate` (strength levels, canonical
  equivalence, identical tie-break, shifted/non-ignorable variable weighting,
  implicit Han/Siniform/unassigned ordering, empty and malformed input). The
  implementation passed all 180,079 valid rows (30 surrogate rows filtered) of
  Unicode 15.0.0 `CollationTest_NON_IGNORABLE.txt` and all 196,413 valid rows of
  `CollationTest_SHIFTED.txt` at identical strength in a temporary file-reading
  harness. Unit 649/649; CTest 340/340 (unwind and pending).
- Performance/size: `collate.bin` adds ~409 KB read-only static data only to
  programs that `use std.unicode.collate`; comparison builds per-level weight
  arrays with binary-search table lookups. No layout/ABI change; no L1 benchmark
  or linked-size comparison was run.

#### build 870 — 2026-12-20

Implement `std.locale` Phase 1 (explicit locale identity, locale-aware case, CLDR 42
collation tailoring) and fix default-argument resolution across units.

- New `libs/std/locale.mu` with embedded `libs/std/locale/case.bin` (276 bytes,
  Unicode 15.0.0, sha256
  `f4f3c46c02e1307647873a994d726115cbf5bb5c1552217f9aa48d5c515638b0`):
  - `struct LocaleParseError { isize offset; }` and `struct Locale` with
    `invariant()`, `parse(tag)`, `tag()/language()/script()/region()`,
    `is_invariant()`, `parent()` (region → script → `und` fallback), and
    explicit locale-aware `to_lower`/`to_upper`/`to_title`;
  - BCP 47 subset `language[-Script][-Region]` parsing/canonicalization and
    validation; no process-global locale or environment lookup;
  - Turkic `tr`/`az` (`I/ı`, `İ/i`, `Before_Dot`/`Not_Before_Dot`/`After_I`
    rules) and Lithuanian `lt` (`More_Above`, `After_Soft_Dotted`,
    unconditional SpecialCasing) case mappings; generic locales delegate to
    `std.unicode.case`; malformed UTF-8 throws `IndexError`.
- New `libs/std/locale/collate.mu` with embedded
  `libs/std/locale/collate.bin` (469,680 bytes, CLDR 42.0 / Unicode 15.0.0,
  sha256 `f9f8491c2346a5b7dee18946db4ac3c65ed118f95f26ee76bbd3baa0a14c5147`):
  - `extend Locale` with
    `collate(a, b, strength = Tertiary, alternate = Shifted) -> int`;
  - CLDR 42 root collation plus compiled default locale tailorings for 50
    language/script locales (default collation rules: chains, `[before N]`,
    starred/range abbreviations, contractions/expansions, `/` extensions,
    imports, reorder, suppressContractions, logical ignorable resets);
  - fixed-point tailored weights (scale 16384), reorder remaps, longest
    contraction matching up to 8 code points with discontiguous non-starter
    matching, NFD normalization, same strength/variable/identical semantics as
    `std.unicode.collate`; locales without a table use the CLDR root.
- New shared `libs/std/collation.mu` for `CollationStrength` /
  `CollationAlternate`; `std.unicode.collate` now imports them instead of
  defining them locally (keeps locale collation from linking the DUCET table;
  minimal program linked size ~2.01 MB → ~1.50 MB).
- New `tools/localegen/gen_locale_case.py` and `gen_locale_collate.py` with
  pinned extracts `tools/localegen/ucd/soft-dotted-15.0.0.txt` and
  `tools/localegen/cldr/collation-42.txt` (source checksums recorded);
  `--check` passes; README added.
- Compiler fix: default-argument expressions now resolve in the declaring
  unit (`parameter_defaults_` records the unit; `fill_default_arguments` and
  overload ranking use it), so cross-unit imported default types work without
  requiring the caller to import them.
- Tests: new regressions `std_locale`, `std_locale_collate`, and
  `std_locale_collate_defaults`; existing `std_unicode_collate` updated to
  import `std.collation` for option enums. Differential verification against
  ICU4J 72.1 (CLDR 42, tertiary, both alternate modes) passed on hand-written
  vocabularies for 27 languages and on seeded random mixed-script/combining
  strings for every covered locale. Unit 649/649; CTest 340/340 (unwind and
  pending).
- Performance/size: `case.bin` 276 bytes and `collate.bin` 469,680 bytes are
  linked only when `std.locale` / `std.locale.collate` is used; no existing
  program changes. No ABI/layout change; no L1 benchmark was run.

#### build 871 — 2026-12-20

Deep audit of string, Unicode, and locale functionality; fix compiler copy semantics
for dereferenced/converted place values and tighten stdlib edge-case validation.

- Compiler place-value ownership fix: `HirDeref` and const-only `HirConvert` around a
  readable place are now recognized as place values (`HirBuilder::is_place_value` /
  `value_reference_place`) instead of prvalues. Previously `String a = *p;`, `*this`
  copies, by-value arguments, assignment, struct-field initialization, returns,
  conditionals, variant match/assignment, `construct_at`, and implicit const-ref
  conversions could bit-copy a managed value without calling its copy hook, leaving
  two owners of one buffer (use-after-free after one side reassigned). `ref_argument`
  keeps the original converted/dereferenced expression as the ref-arg value, splits
  indexed place expressions with `compound_write_place` on the underlying place, and
  materializes non-place deref pointers into a temporary; HIR verifier accepts a
  const-compatible ref-arg value type. MIR `emit_hook_construct` only treats a whole
  temporary (no projections) as storage to transfer, so `*p` lowered through a
  temporary pointer local still invokes the copy/move hook.
- `std.unicode.normalize`: `quick_check` / `is_normalized` scan the whole receiver even
  after a `No` (Quick_Check=No or combining-order violation), so malformed UTF-8 in
  the tail still throws `IndexError`.
- `std.string`: `codepoint_left_pad` / `codepoint_right_pad` / `codepoint_center_pad`
  validate the fill scalar before the width-no-op check, matching byte pad methods
  and `InvalidOperationError` on invalid fills even when width does not exceed the
  current count.
- `std.unicode`: `is_ascii` checks the scalar domain with `__checked` and throws
  `InvalidOperationError` outside `0..0x10FFFF`, matching the other scalar functions.
- Tests: new regressions `deref_place_copy` (extension `this`, deref locals/assignment/
  arguments/returns, struct field init, implicit const-ref conversion) and
  `deref_variant_copy` (variant copy/assign/match through pointers); updated
  `std_unicode_props`, `std_unicode_normalize`, `string_extra`, `string_slices` for
  the new error paths. Audit differential checks passed: all 1,114,112 scalar
  properties and case mappings vs Unicode/Python, 730 randomized String vectors, 2,948
  codec vectors, official `NormalizationTest.txt` plus 8,035 random normalization /
  Quick_Check vectors vs UCD 15.0.0, malformed-input probe, and locale collation/case
  vs ICU4J 72.1 (CLDR 42). Regression 1342/1342; CTest 340/340; clean build zero
  warnings.
- Performance/size: compiler-only ownership fix plus validation checks in stdlib;
  valid string/unicode programs keep the same runtime behavior; the codepoint pad validation
  adds one fill encode before the no-op return. No ABI/layout change; no L1 benchmark or
  linked-size comparison was run, so no faster/smaller claim is made.

#### build 876 — 2026-12-21

Add the first standard-library collection (`std.vector`) with lazy cursor chains and expose the
compiler fixes needed to support it.

- New flat std units: `libs/std/vector.mu` (`Vector<T>` class handle over `VectorState<T>` raw
  storage, `VectorItemsCursor<T>` / `VectorItemsMutCursor<T>` with manual copy/move/drop guard
  hooks, checked dual-view `operator[]`, `unsafe at`, `push_back`/`pop_back`/`insert_at`/
  `remove_at`/`swap_remove_at`/`remove_value`/`retain`/`split_off`/`truncate`/`clear`/`reserve`/
  `try_reserve`/`shrink_to_fit`/`with_capacity`, `clone`, `to_array`, queries, implicit
  `Elements<T>` construction), `libs/std/algorithm.mu` (cursor terminal extensions `count`, `fold`,
  `for_each`, `any`, `all`, `find_index`), and expanded `libs/std/cursors.mu` (value/ref lazy
  adapters, `extend ICursor<T>` / `extend IConstRefCursor<T>` chain methods, `to_array` on ref
  cursors, unconstrained cursor protocols).
- Borrow guarding: `VectorState<T>` tracks shared/mutable borrow counts; cursors increment on
  copy, transfer on move, release on drop; structural mutation rejects active borrows with
  `BorrowConflictError`; `items()`/`items_mut()` hold the state handle so a cursor can outlive the
  `Vector` handle.
- Compiler: mark `std.cursors`/`std.algorithm`/`std.vector` lazy units by iterating the moved
  `units` vector; build newly instantiated hooks and newly appended non-lazy bodies dynamically
  in `build_bodies`; scope `extend I<T>` target type parameters while parsing extension method
  bodies; transfer `$mhook`/`$hook` by-value argument temporaries in MIR without double-destroy;
  mark moved variant payload arguments as `HirMove` so payload construction invokes element move
  hooks; recognize the `operator[]` spelling as a borrow-only class method.
- Tests: `std_vector_core`, `std_vector_cursors`, `std_vector_lifecycle` (copyable and move-only
  element hook counts, pop/retain/split_off/clone, live count zero), `std_vector_zst`,
  `iface_extend_target_local`, `move_by_value_hooks`, `variant_move_payload_hook`; full
  regression 1372/1372 and CTest 340/340; clean build zero warnings.
- Performance/size: new std units are built lazily on demand, so programs that do not import
  them are unchanged; cursor chains are concrete structs with interface-extension static dispatch
  (no itable changes). Compiler edits are front-end/MIR lowering fixes that preserve existing
  program IR. No L1 benchmark or linked-size comparison was run, so no faster/smaller claim is
  made.

#### build 880 — 2026-12-21

Close the remaining build-876 audit issues across generics, match, diagnostics, stdlib boundaries,
and `std.vector` internals.

- Generics: infer `Elements<T>` from arrays/dynamic arrays/views; infer a bare `Some(x)` from its
  payload type (lambda bodies and inferred-return contexts); pre-bind bare `Some`/`Ok`/`Err`
  payloads in generic calls; support default arguments on generic functions and generic methods
  (including interface extension methods) with call-site filling; report generic types used without
  type arguments as "requires N type argument(s)" (deduplicated per line) instead of unknown type.
- Match/parser: allow bare class/interface type patterns (`B:`) in addition to `B b:`; a bare
  `Some(x)` without target type infers `Option<payload>`; suppress cascaded errors after rejected
  move-receiver interface extensions; fix array literal fill to report a missing default once.
- Diagnostics: f-string formatting skips the `IFormattable` error when the expression type is
  already `<error>`; generic call arity messages account for trailing defaults.
- Codegen/MIR: exclude any aggregate whose tree owns a user destructor from `managed_value` so
  whole-value retain/release does not run alongside destructor-based drops (fixes borrow-count
  imbalance in returned cursor adapters); support returning ref-returning calls rooted at `this`
  (used by `Vector.operator[]`/`at`).
- `std.vector`: hide raw `VectorState` fields behind bounds-checked accessors (`__raw_data` is
  `unsafe`), validate cursor constructor ranges, check `current()` bounds, reject mutable element
  writes while item cursors borrow the state, and throw on borrow-counter underflow; `retain` sets
  capacity to the survivor count.
- Stdlib: `SkipWhile*Cursor` clears its skipping state after inner exhaustion; `append_char`
  validates ASCII; `__format_integer` validates base 8/10/16; `__pad` validates align 0/1/2; add
  `Result.unwrap_err` alias; `String.join` accepts `IConstRefCursor<String>` (with constraint-based
  generic extension overloads); `Locale.has_collation_tailoring()`; document `Result<T, E>()`
  default, `Codepoint` surrogate handling, and byte-offset semantics of `index_of`.
- `std.result`: remove unreachable trailing throws after exhaustive match in `inspect`/`inspect_err`.
- Tests: new runtime cases `issue461_475_stdlib`, `issue477_487_generic_defaults`,
  `issue483_elements_infer`, `issue484_bare_variant_generic`, `issue479_bare_type_pattern`;
  negative cases `generic_missing_type_args`, `vector_state_private`. Full CTest 340/340,
  regression 1404/1404; `muc --version` reports build 880.
- Performance/size: front-end/MIR/stdlib correctness fixes; unaffected programs emit the same
  code except for destructor-carrying aggregate drops (now excluded from whole-value retain/release).
  No L1 benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 879 — 2026-12-21

#### build 881 — 2026-12-21

Unify generic constraints under `where` clauses and add constraint-based overloading (decision 152).

- Syntax/AST: type parameters are bare names `<T, U>`; value parameters keep `<N: isize>`. Inline
  type constraints `<T: constraint>` are a hard error (`E_SEMA_UNSUPPORTED`) with a hint to use a
  `where` clause. `where T: constraint, U: constraint` is accepted on struct/class/interface
  (after conformance/supers, before `{`), union/variant (before `{`), type aliases (before `=`),
  free functions, methods, interface methods and extend methods (after parameters/modifiers,
  before body/`;`). Methods may constrain enclosing type/interface/extension-target type
  parameters (`outer_constraints`).
- HIR: outer constraints are checked against the receiver/interface/extension actual type
  arguments at call sites; failures report `E_SEMA_UNSUPPORTED` at the call and skip building the
  method body. Generic types may overload by `where` within one unit (same declaration kind,
  arity and parameter shape; source-order first matching constraint; duplicate `where` and
  cross-unit names rejected; instance identity includes overload ordinal; self-references resolve
  to the enclosing overload). Same-signature generic functions/methods and outer-constrained
  methods form ordered groups (first constrained match in source order; unconstrained fallback
  last; cross-unit extensions stay ambiguous); different parameter signatures keep existing
  overload ranking with `where` filtering viability. `where` is not part of signatures or ABI.
- Stdlib: migrate all constraints to `where`; annotate `Vector.clone/first/last/find` with
  `T: copyable(T)`, `Vector.to_array` with `T: copyable(T) & (has_default(T) | is_reference(T))`,
  `ICursor.to_array` with `(has_default(T) | is_reference(T)) & movable(T)`, and
  `IConstRefCursor.to_array` with `copyable(T) & (has_default(T) | is_reference(T)) & movable(T)`;
  `std.mem`/`std.fmt`/`std.string` constraints migrated.
- Tests: new runtime case `where_overloads`; negative cases `inline_type_constraint`,
  `where_unknown_param`, `generic_type_overload_duplicate`, `vector_clone_nocopy`,
  `vector_to_array_nodefault`, `cursor_to_array_constraints`, `where_no_matching_overload`.
  Review follow-up fixes: reject duplicate generic-type/generic-method overloads beyond the
  first, support interface-default where overloads, static and extension outer-where overload
  groups, self-reference to the enclosing generic overload, and treat unbound outer constraint
  parameters as unsatisfied. Extended `where_overloads` with interface-default/static/extension
  cases and added `generic_method_overload_duplicate`. Full CTest 340/340, regression
  1414/1414; `muc --version` reports build 881.
- Performance/size: parser/HIR selection changes only; existing programs emit the same code
  (single constrained method resolution adds a compile-time constraint check; unsatisfied
  methods are not built). No L1 benchmark or linked-size comparison was run, so no
  faster/smaller claim is made.

#### build 970 — 2027-01-02

Fix the open build 969 review issue batch (#707–#728).

- HIR/diagnostics: empty aggregate `{}` without an expected type reports
  `E_SEMA_TYPE_MISMATCH` instead of asserting (#707); `const I` no longer converts
  implicitly to mutable `I` (#708); pointer receivers `C*->m()`, `I*->m()`,
  `IG<int>*->m()`, `I**->m()` dereference before reading the handle/interface value
  (#709); generic default arguments validated against the parameter type instead of
  tripping the HIR verifier (#710); generic struct construction accepts const value
  arguments and named initialization, and unit-qualified struct/union named construction
  is accepted (#711, #724); `union type_info` is rejected as a shadowed built-in name
  (#726); multi-inheritance non-virtual interface conflicts are resolved by a child
  bodied default method (#714); `typeof(null)` normalizes to the reserved null id 0
  (#716).
- Codegen/runtime/std: float→int range check truncates before comparing exact bounds so
  `-2^63 as long` and `-2^31.0f as int` are accepted (#712); `ulong` match range coverage
  uses an order-preserving 64-bit key so the full domain and upper-half ranges work
  (#713); f-string center alignment honors `0` fill (#725); `Rc`/`Arc`/`Weak` empty
  handle guards (`strong_count`/`weak_count` 0, `downgrade` empty weak, `value` throws
  `InvalidOperationException`) (#727); multi-byte `LC_NUMERIC` decimal separator is
  normalized to `.` and `parse_float` scans the full separator (#728).
- Directives/types: variant, `Elements<T>`, delegate/function types, generic value
  arguments (`Box<long, 3>`), and cross-unit alias enum underlying types are now
  compile-time evaluable in `#if sizeof`/`alignof` (#719–#723); `type_info` joins the
  POD/packed_safe/union_member_safe trait tables (#718); `sizeof`/`typeof` accept user
  type pointer/array operands `S*`, `S[4]`, aliases and qualified names (#717) and the
  interface value layout is documented as three words (object pointer, itable, class
  tag) with a matching layout assertion (#715).
- Tests: added `issue709_pointer_handle_calls`, `issue711_712_713_batch`,
  `issue714_interface_resolution`, `issue715_716_718_typeinfo`,
  `issue717_sizeof_user_types`, `issue719_722_directives`, `issue723_724_xunit`,
  `issue725_fstring_center_zero`, `issue727_rc_null_handle`, `issue728_locale_float`;
  negative `issue707_empty_brace`, `issue707_empty_brace_compare`,
  `issue708_const_interface`, `issue710_generic_default_arg`,
  `issue726_union_type_info`. Full CTest 349/349.

#### build 969 — 2027-01-02

Remove the `promote` `{...}` selection syntax and let the outer member win on name collisions
(decision 184).

- Syntax: `promote` now only accepts `[unsafe] promote [all] [*] field;`. Writing a `{...}`
  selection (whitelist, incremental `+/-`, `=this.name`/`=field.name` claims) is the error
  `E_PROMOTE_TARGET`; the promoted set is fixed to the base (public instance methods, plus
  public instance fields with `all`).
- Collision rules: when the wrapper's own fields/methods (including private and static),
  interface methods (including defaults), or anonymous-union flattened members share a name
  with a promoted candidate, the outer member wins — that name is not promoted and no error
  is reported; reach the field's version through the field path `w.f.m(...)` / `w.f.x`.
  Two or more promote clauses providing the same name and extensions declared on the wrapper
  still report `E_PROMOTE_CONFLICT` (generic conflicts at instantiation).
- Removed `E_PROMOTE_NO_EFFECT`; decision 105's pointer spelling, in-body invisibility, and
  UB-11 are unchanged.
- Implementation: AST drops `PromoteItem`/selection fields; parser rejects `{`; HIR
  `promote.cpp` builds the base per clause and skips names already declared by the outer
  surface.
- Tests: removed `promote_claims`, `promote_extension_excluded`, `promote_all_absolute`,
  `promote_claim_own`, `promote_claim_this_missing`, `promote_no_effect`,
  `promote_wrong_clause`, `promote_iface_default_conflict`, `promote_own_conflict`; added
  `promote_shadowing`; `promote_empty` now checks rejection of `{`; added unit
  `hir.promote_allows_shadowing_and_rejects_selection`; unit 723/723, full CTest 349/349.
- Performance: no layout/ABI/codegen change; the promoted table only gets smaller.

#### build 968 — 2027-01-02

Add lightweight `typeof` and the `type_info` built-in value type.

- `typeof(T)` / `typeof(expr)` returns a `type_info` value for the operand's static type
  (unevaluated context; `typeof(void)` is a compile error). `type_info` exposes
  `name() -> String`, `size()`/`align() -> isize`, `id() -> ulong`, and `==`/`!=` identity
  comparison; `I.type_info()` returns the runtime concrete class id from an interface value's
  class tag (null interface -> id 0 "null"). No field/method reflection is added.
- Implementation: built-in `TypeKind::TypeInfo` (64-bit id), parser/AST `typeof` sharing the
  `sizeof` type/expr operand check, HIR `HirTypeInfoQuery`/`HirDynamicTypeInfo` lowered to
  `TypeInfoQueryStmt`; codegen emits per-type descriptors (name/len/size/align/id) and an
  id lookup table only for referenced types and interface-reachable classes. `name()` uses
  the existing `String.__from_static` contract.
- Specs: added 04 S04.6.R05, updated 01 lexical reserved-word text, 00 decision 183, grammar,
  rule map, and the English docs.
- Reservations/safety: `type_info` cannot be shadowed by user declarations, `typeof` cannot be
  used as an identifier, and pointer receivers (`p->name()`) follow the ordinary pointer-deref
  `unsafe` rule.
- Tests: added `type_info_basic`, `type_info_unknown_member`, `type_info_shadowed`,
  `typeof_void`; full CTest 349/349.
- Performance: programs that do not use `typeof`/`type_info` generate identical code; descriptor
  metadata is emitted only on use (no L1 benchmark, no faster/smaller claim).

#### build 967 — 2027-01-01

Remove the `dynamic` keyword and make an interface name a direct storage type.

- Lexical/syntax: removed the `dynamic` keyword (`dynamic` is now an ordinary identifier), the
  `dynamic` type prefix, AST/directive `is_dynamic` flags, and the `dynamic` grammar production;
  the old spelling `dynamic I` is rejected with a parse diagnostic.
- Type lowering: a bare interface name (`I`, `I<Args>`, qualified/alias/generic interface) lowers
  to the interface value type (`DynamicInterface`, displayed as the interface name) and is valid in
  all runtime storage positions (locals, parameters, returns, fields, arrays, generic type
  arguments); constraint positions still resolve to the static interface declaration. Only a class
  implementation converts to `I`; structs are not boxed and are rejected.
- Interface-identity positions unwrap the interface value type back to the declaration interface
  (constraints, conformance/inheritance/`extend`, `catch`, `is`/`as`, static method calls); generic
  interface inference propagates `contains_infer` through `DynamicInterface` and unifies/substitutes
  it. The directive layout resolver now registers interface declarations (including generic
  interfaces), so `sizeof(I)`/`alignof(I)`/predicates such as `is_reference(I)` and
  `sizeof(IGetter<int>)` work in `#if`/`#assert`.
- Migrated unit/regression tests, the Chinese and English language specs, library/design specs,
  and the conformance map; added regressions `bare_interface_storage`, `dynamic_identifier`,
  `dynamic_spelling_removed`, and `struct_to_interface_value`. Full CTest 349/349.
- Performance: syntax/type-lowering only; no new runtime or ABI cost (no L1 benchmark, no
  faster/smaller claim).

#### build 966 — 2027-01-01

Fix the open build 965 review issue batch across stack-overflow cleanup, variant
lifecycle, parsing/directives, diagnostics, CLI, and the standard library.

- Task runtime: the software stack check suppresses repeated overflow during catch
  cleanup inside the reserved margin, so catch handlers can run destructors and return
  once (debug/release/unwind/pending). Disabled LLVM tail-call elimination so deep
  recursion raises a catchable `StackOverflowException` instead of exhausting the stack.
- MIR/lifecycle: zeroed variant/array move shells are marked transferred; added
  `stack_overflow_catch_cleanup` regression.
- Front end: UTF-8 BOM stripping, NUL-byte diagnostics, tightened `use` heuristic,
  f-string `\v`/`\f` and triple/raw scan fixes, forward type declarations in a unit,
  generic value-argument parsing, shared string-literal decoding, no small-integer
  promotion in directive/loader evaluation, loader-side layout/sizeof/offsetof/const
  evaluation, default-argument validation/caching, match exhaustiveness for full ranges,
  qualified generic construction/variants, parenthesized enum-member constant receivers
  (`(E.B).method()`), suppressed inference leak diagnostics, and public evidence
  visibility checks.
- Codegen/debug/CLI: pointer-arithmetic sign extension, float-to-int range checks,
  unsafe fn-pointer ABI flag, DWARF niche-variant/global/lambda fixes, UTF-8 Windows
  command lines, Windows exit-code normalization, float division/remainder IEEE behavior.
- Standard library: OOM/null/borrow/overflow guards in `std.core`, `mem`, `rc`, `vector`,
  `deque`, `stack`, `hash_map`, `channel`, `sync`, `concurrent`, `cursors`, `string`,
  `locale`, and `datetime` fixes.
- Tests: added `stack_overflow_catch_cleanup`, `variant_move_shell_no_ghost`, and
  `enum_variant_const_method`; updated lexer/loader/directive unit tests
  and `generic_bound_xunit` visibility expectation. Full CTest 349/349.

#### build 965 — 2026-12-30

Fix the build 964 review issue batch across value lifecycle lowering, diagnostics, CLI,
and the standard library.

- Compiler lifecycle lowering: same-type `as` casts stay place values and run the copy hook;
  aggregate/static-array/const-field literals and variant payloads honor `move` (and ensure
  the derived move hook is synthesized); `if` expression branches move operands, initialize
  and scope result temporaries (fixing class/delegate/Option leaks and managed
  Option/Result verifier ICEs); block-form/match/para result temporaries drop at statement
  end; borrowed `match`/`if is` bindings copy payloads once; guarded match scrutinee copies
  run the copy/move hook; lambda expression bodies move/copy return values for hook types
  and support void expression bodies; parallel `para` aggregate results move out of result
  slots.
- Diagnostics: variadic extern trailing arguments no longer pass the error type as their
  expected type (unknown names/types report normally instead of reaching MIR); compile-time
  `offsetof`/`sizeof` validation matches runtime diagnostics and rejects classes; qualified
  `if v is V.Type(binding)` patterns resolve the variant alternative.
- CLI: Windows command-line arguments are converted from UTF-16 to UTF-8 (non-ASCII source
  paths and `--define` values work); `-o` pointing at an existing directory is rejected.
- Standard library: `std.parse.parse_float` and float formatting normalize the process
  decimal separator so results stay locale-independent; `File.seek` restores the OS
  position on failed End-relative seeks; `BufferedWriter` poisons on pass-through write
  errors and drives `inner.flush()`; `Condvar.wait_timeout` treats a timeout as false
  rather than a signal from another waiter; date pattern formatting/parsing align quoted
  digit literals, extended years next to numeric tokens, `DD` width, and variable-width
  token ambiguity.
- Tests: added regression cases for the lifecycle/CLI/locale/datetime/fs/io/sync fixes and
  diagnostic cases for the rejected constant/variadic forms; updated `std_thread_core`
  Arc strong-count expectation for the now-correct lambda capture copy. Full CTest
  349/349.

#### build 964 — 2026-12-30

Add `Option.expect`, `Result.expect` and `Result.expect_error` with a library exception.

- `libs/std/core/utils.mu`: new `public const class ExpectationException : Exception`
  exposing `const String message`; `Option<T>.expect(String message) move`,
  `Result<T, E>.expect(String message) move`, and `Result<T, E>.expect_error(String message) move`
  return the payload on the expected branch and throw `ExpectationException(message)` otherwise.
  Messages are passed by value (eagerly evaluated); uncaught reports reuse the existing
  `message` field convention (`uncaught ExpectationException: <message>`).
- Tests: regression `option_result_expect` (success paths, failure branches, message contents,
  root-interface catch, f-string message, move-only `Box` payload) and
  `option_result_expect_uncaught` (top-level reporter text).
- Spec: `option-result-api.md`, `errors.md`, `implementation-status.md` updated.

#### build 963 — 2026-12-30

Add the `std.parse` unit and freeze its API contract.

- New `libs/std/parse.mu`: `ParseError` variant (`Syntax(isize)` / `Range(isize)`, with
  `describe()` / `to_string()`), `parse_int(String) -> Result<long, ParseError>` (strict
  decimal signed 64-bit, optional sign, leading zeros allowed, `INT64_MIN`/`INT64_MAX`
  inclusive), `parse_float(String) -> Result<double, ParseError>` (strict decimal grammar,
  rejects `inf`/`nan`/hex/underscores/whitespace, overflow -> `Range`, underflow to 0 -> `Ok`),
  and `parse_bool(String) -> Result<bool, ParseError>` (lowercase `true`/`false` only).
- Integer/bool parsing and float grammar scan are pure Mulan (no `errno`); the 0.1 float
  conversion core wraps `strtod` after the grammar scan and checks finiteness (marked
  `// PERF:`, to be replaced with Eisel-Lemire). The existing `std.fmt` float formatting
  core (already `snprintf` + `strtod` shortest round-trip) is documented with `// PERF:`
  and covered by a new regression case; Ryu replacement and `std.fmt.format` remain open.
- Tests: regression `std_parse` (valid/invalid inputs, boundaries, error variants and
  text) and `std_fmt_float` (shortest round-trip/f-string agreement); both build and run.
- Spec: new `lib_spec/parse-api.md`; `unit-map.md`, `scope.md`, `errors.md`,
  `README.md`, `implementation-status.md` updated.

#### build 962 — 2026-12-29

Task runtime macOS aarch64 backend.

- `runtime/task/muc_task.c`: Linux-only headers and paths gated behind `__linux__`; new
  `__APPLE__` branches for the I/O reactor (`kqueue` + non-blocking pipe wake-up,
  `EVFILT_READ|EV_ADD|EV_ENABLE|EV_ONESHOT` watch fds with the key in `udata`), the wait-word
  block/wake (process-wide mutex + condvar broadcast, since macOS has no futex), root stack
  bounds (`pthread_get_stackaddr_np`/`pthread_get_stacksize_np`) and thread names
  (`pthread_setname_np`). Context switch, altstack SIGSEGV overflow handler, stack allocation
  and suspended-task backtrace reuse the existing aarch64/Linux implementations.
- `src/config/target_info.hpp`: `supports_task_runtime()` now covers aarch64 macOS
  (x86_64 macOS and Windows ARM64 remain unsupported).
- Tests/build: CMake enables the task-runtime unit sources on aarch64/arm64 macOS;
  `tests/regression/run.py` adds `parallel-para` for aarch64 macOS; `target_info` and
  `codegen` unit tests updated for the aarch64-apple-darwin target.
- Verification is limited locally (no macOS host): Windows unit 722/722 and full CTest
  349/349; the Apple branches were syntax-checked on WSL with clang `-D__APPLE__ -U__linux__`
  and stub headers, and `clang -target aarch64-apple-darwin -c muc_context_aarch64.S`
  produces a Mach-O arm64 object exporting `_muc_ctx_switch`/`_muc_ctx_root_init`. Runtime
  behavior on macOS is expected to be validated by the `macos-arm64` CI job.
- CI follow-up fixes (first `macos-arm64`/`linux-arm64` runs with task runtime enabled; unit
  tests passed on macOS arm64 including task runtime tests):
  - `muc_task.c`: Apple arm64 protection faults arrive as SIGBUS — install the same altstack
    stack-fault handler for SIGBUS as for SIGSEGV (demand-commit / overflow diagnostics).
  - `muc_task.c`: `stack_check_margin` only raises the margin to a page when a page is at
    most half the usable stack, so the 16 KiB minimum stack class works on 16 KiB-page macOS
    instead of treating the whole stack as margin.
  - `muc_task.c`: POSIX `os_thread_create` rounds a non-zero requested stack size up to
    `PTHREAD_STACK_MIN` (glibc aarch64 128 KiB) and a page-size multiple, so
    `ThreadOptions.stack_size` (64 KiB in `std_thread_handle`) spawns on aarch64 Linux.
  - `libs/std/{io,fs,time}.mu`: the task-runtime guards now cover the full
    `supports_task_runtime()` set (x86_64 Windows/Linux, aarch64 Linux/macOS), enabling the
    print serialization lock, blocking offload and task-aware sleep on aarch64 Linux/macOS
    (the platform this logic targets already changed in the same build's CMake/feature
    gates).

#### build 961 — 2026-12-29

Task stack overflow now raises a catchable `StackOverflowException` instead of aborting
(software check path).

- New builtin exception `StackOverflowException` (`const class : Exception`), registered like
  the other builtin exceptions (TypeTable / HIR conformance / `peek_type` / reserved names).
- MIR: new `StackCheckStmt { fail }` emitted at function entry by lowering; its fail block
  raises `StackOverflowException` (unwind mode: a plain raise without a landing pad, so
  function frames keep their old size; pending mode: `emit_raise` propagates through the
  pending unwind path). Codegen lowers it to `muc_task_stack_check()` -> branch on failure
  when the target supports the task runtime.
- Runtime: `muc_task_stack_check()` now returns 1 on an exhausted task stack (after the
  demand-commit growth attempt) instead of printing and aborting; the preemption poll moved
  to `muc_task_preempt_poll()` (used by the loop-backedge slow path). `MUC_TASK_RUNTIME_VERSION`
  11. The hardware guard-page / stack-probe fault handlers still abort with
  `muc: task stack overflow (task N)` (single frame larger than the stack, C recursion).
- Tests: unit `mir.lowers_entry_stack_check_with_stack_overflow_raise`; updated MIR unit
  expectations for the new entry statement; regression `task_stack_overflow_recursion` now
  catches `StackOverflowException` and prints `stack overflow caught` (both unwind and
  pending); Windows unit 722/722, full CTest 349/349.

#### build 960 — 2026-12-29

Suspended-task stack traces for the deadlock watchdog and a runtime backtrace API.

- `runtime/task/muc_task.{h,c}`: new `muc_task_suspended_backtrace(task, frames, max)` captures
  up to `max` return addresses from a blocked task's saved context (walking frame pointer /
  PE unwind info); `MUC_TASK_RUNTIME_VERSION` 10 -> 11.
  - Windows x64: rebuilds a CONTEXT from the saved switch frame and unwinds with
    `RtlVirtualUnwind` (MinGW GCC keeps RBP as an SEH frame base, not a classic FP chain).
  - Linux x86_64 / aarch64: walks the frame-pointer chain; the driver compiles the task runtime
    with `-fno-omit-frame-pointer` (generated code already uses `frame-pointer=all`).
- Deadlock watchdog: before aborting it now prints the saved stack (up to 16 frames, raw
  addresses) of every blocked carrier task (up to 16 tasks) and the blocked main root task, as
  `muc: watchdog:   task <id> blocked (N frames): ...`. The runtime keeps an intrusive list of
  live carrier tasks (`live_task_list`) for the dump.
- Tests: unit `task.suspended_task_backtrace_has_frames`; the 61 task-runtime unit tests pass
  on Windows x64, Linux x86_64 (WSL) and aarch64 Linux (qemu). Windows unit 721/721, full
  CTest 349/349. Manual deadlock probe shows per-task frames (e.g. task 2: block_current_locked
  -> muc_task_semaphore_acquire -> muc_task_trampoline).

#### build 959 — 2026-12-29

Add the aarch64 Linux task-runtime backend: context-switch assembly, driver/CMake selection
and `supports_task_runtime()`.

- New `runtime/task/muc_context_aarch64.S`: AAPCS64 context switch (x19–x28, x29/x30, d8–d15,
  FPCR/FPSR; 176-byte frame) and root context init; `muc_ctx_prepare` builds the matching
  initial frame (task entry in the x30 slot).
- `CMakeLists.txt`: embeds the aarch64 assembly as `kTaskContextAarch64Source`; the unit
  tests build with the matching assembly on aarch64 hosts (non-Apple only, as before).
- Driver: `ensure_task_runtime` picks the context source/object and cache key by target arch.
- `TargetInfo::supports_task_runtime()` now also covers aarch64 Linux; aarch64 Windows and
  macOS remain unsupported (macOS has no kqueue/futex backend yet).
  `tests/regression/run.py` treats aarch64 Linux as `parallel-para`.
- Verified with a WSL cross toolchain under qemu-aarch64: the 60 task-runtime unit tests pass
  (one qemu-timing flake: `multiple_carriers_run_in_parallel` saw `saw_other=0` in 1 of 3
  runs), and `task_runtime_bench` 2000 tasks / 16 KiB / 4 carriers completes (spawn 14.2 ms,
  join 12.5 ms). Windows unit 720/720, full CTest 349/349 unchanged.

#### build 958 — 2026-12-29

Emit block-level DWARF lexical scopes so block-local variables are only visible inside their
block and lexical blocks get PC ranges.

- MIR: `MirFunction::scopes` carries the lexical scope tree (`MirScope{parent, span}`); scope 0
  is the function body. Lowering opens a scope for every `HirBlock` other than the function
  body (a `lock{}` body gets one through its block).
- Debug info: `debug_scope_for_span` attributes each statement and local to the innermost
  scope whose span contains it; `create_lexical_scopes` builds one `DILexicalBlock` per scope;
  `DILocation`, `DILocalVariable`, and `dbg.declare` use the block scope instead of the
  subprogram. Top-level locals stay on the subprogram.
- New unit test `codegen.emits_debug_lexical_blocks`; `llvm-dwarfdump` shows the nested
  `DW_TAG_lexical_block` entries with ranges and their variables. Full CTest 349/349
  (unit 720/720).

#### build 957 — 2026-12-29

Describe dynamic-array debug types: `T[]` now maps to a pointer to a `muc_array<T>` header
structure instead of a pointer to an opaque type.

- `codegen/debug_info.cpp`: new `di_array_header()` emits the runtime block header fixed by
  S02.2.R02 / runtime-abi §14: `rc: u64 @0`, `len: u64 @8`, `data: T[unspecified]` at the
  element-aligned offset after the 16-byte header. The flexible array member uses an
  unspecified count (-1), so debuggers can show the length and index the elements.
- New unit test `codegen.emits_debug_dynamic_array_header`; inspected with `llvm-dwarfdump`.
  Full CTest 349/349 (unit 719/719).

#### build 956 — 2026-12-29

Add hard input and recursion boundaries across the compiler so oversized or deeply nested
source is rejected with diagnostics instead of exhausting memory or the C++ stack.

- New `config/compiler_limits.hpp`: per-file source limit 16 MiB, total loaded source 64 MiB,
  2,000,000 tokens per file, 1024 units, default parser/HIR nesting 256 (hard ceiling 512),
  static type value depth 256, interface inheritance depth 256, generic instantiation count
  4096 (in addition to the existing 256 nested-generic limit and 256 alias depth).
- Source/lexer/loader: oversized files are rejected from `file_size` before reading;
  `load_file` tracks total source bytes; the lexer reports `E_LEX_TOO_MANY_TOKENS`; the unit
  loader reports `E_UNIT_LIMIT` once the unit count is exceeded.
- Parser: postfix chains (`->`, `.`, `[]`, `()`, `as`, `?`) and `|` constraint chains count
  against the nesting limit; nested anonymous unions now enter the nesting guard.
- HIR builder: `resolve_place` and `guess_place_is_const` are depth-limited; aggregate
  completion rejects value nesting deeper than 256 (including generic instances) by clearing
  fields so later recursive trait walkers stay shallow; interface inheritance depth is
  checked by a Kahn pass before transitive validation, whose closure walk is now iterative;
  a total generic instantiation budget stops exponentially branching recursive generics.
- MIR verifier: `require_place_checks` walks place prefixes incrementally instead of
  recomputing prefix type/path per projection (long access chains were cubic).
- New diagnostics: `E_SOURCE_TOO_LARGE`, `E_LEX_TOO_MANY_TOKENS`, `E_UNIT_LIMIT`,
  `E_LIMIT_EXCEEDED`. New regression error cases: `expr_chain_too_long`,
  `type_depth_limit`, `iface_depth_limit`, `generic_instantiation_limit`,
  `constraint_or_chain_too_long`; new unit tests for source size, token limit, parser
  postfix/constraint chains, unit limit, and type value depth. Full CTest 349/349 (unit
  718/718, regression 1724/1724).

#### build 955 — 2026-12-29

Follow-up to build 954: the remaining quadratic costs on the same large generated files.

- **MIR lowering scope drops**: `block_scopes_` kept every top-level local (a literal-heavy
  function lifts thousands of them) and every throw point / check failure scanned the whole
  scope, although top-level locals are never dropped by a scope drop (`include_top_level` is
  false everywhere). Top-level locals are now filtered out of the pushed block scope:
  38863 unwind edges on the 15358-line file went from 13.7 s to 0.02 s.
- **Verifier initialization analysis**: `in_sets`/`out_sets` stored a locals-sized bitset per
  block (blocks x locals bits). States are now interned by content, so the many blocks that
  share one initialized set (fail blocks, landing pads) store it once.
- **Verifier check-order kills**: a local whose check-key kill list is large (an array root
  owns every bounds key of its accesses) gets a precomputed kill mask, so a write clears its
  keys with one word-wise and-not instead of one reset per key (2.27 s -> 0.11 s).
- **Tests**: new regression `mir_array_literal_scale` (2000-element array literal + loop;
  build 944 needs 28 s, now instant). Full CTest 349/349 (unit 712/712, regression 1719/1719).
- **Performance/size**: verifier and lowering only, no codegen output change. L1
  `muc --check` on the 15358-line generated file: 15.1 s / 2313 MB -> 4.3 s / 252 MB; the
  392-call generated file: 278 MB -> 100 MB, 1.4 s -> 1.1 s.

#### build 954 — 2026-12-29

Make the MIR verifier's check-order availability analysis linear in blocks and checks.

- **Root cause**: `verify_check_order` stored a full `std::set<CheckKey>` (each key carries
  a `std::string` place path) in `in_sets`/`out_sets`/`edge_states` for every block and
  every statement, all seeded with the universal set. A function with N bounds/null checks
  therefore kept O(N²) string-bearing keys: a generated 15358-line audit file with
  7654-element array literals drove `muc --check` past 96 GB of commit (system froze:
  `dwm.exe` died with STATUS_INSUFFICIENT_RESOURCES), and a 392-call/19283-token file blew
  past 6 GB.
- **Fix**: the availability lattice is a bitset (`CheckKeyBits`) over dense per-function
  key ids with per-local kill lists; TOP is an empty optional, so only states that differ
  from TOP are stored and fail-edge states exist only for statements with fail blocks;
  the dataflow state keeps only facts a later block can consult (locals used outside their
  assigning blocks plus copy chains) while in-block facts are re-derived by
  `verify_block_check_order`; `constants` is a sorted flat vector instead of an RB-tree.
- **Tests**: new regression `mir_check_order_scale` (3000 `s = a[0];` statements).
  Windows full CTest 349/349 (unit 712/712, regression 1718/1718).
- **Performance/size**: verifier-only change (no MIR/codegen output change, so no
  linked-size or runtime benchmark applies). L1 compile-time evidence on the same
  machine: `muc --check` on the 392-call file > 6 GB -> 278 MB in 1.4 s; on the
  15358-line file > 96 GB -> 2.3 GB in 15.1 s (remaining cost is the lowering-side
  cleanup-action collection, unchanged); 600 repeated indexed reads 841 MB -> 15 MB.

#### build 953 — 2026-12-29

Fix actual behavior for reopened #611 and #615 beyond the earlier contract notes.

- **#611 BufferedWriter partial-Err writer**: `flush()` now poisons the buffer when the inner
  `write` returns `Err`, throws, or reports an invalid count, discarding the unconfirmed suffix;
  subsequent `write`/`flush` return the same `IoError` and the destructor does not resend. Added
  the exact `PartialErrWriter` repro (writes 3 bytes then `Err`) to `std_io_edge_cases`, verifying
  retry does not duplicate the prefix (output stays 3 bytes, retry returns the stored error).
- **#615 cancelled stdin read data preservation**: `__std_read` publishes the in-flight read
  job/state in a process-wide handoff cell before waiting. Cancellation leaves it there and the
  next read on the same handle adopts and joins the job, copying its bytes into the caller buffer
  instead of losing input to a detached private buffer. New CTest
  `cli_stdin_cancel_preserves_input` (`tests/unit/fixtures/stdin_cancel.mu` +
  `tests/unit/run_stdin_cancel.py`) cancels a blocked stdin reader and verifies the main task
  receives the later `HELLO` line (len=5).
- **Docs**: `io-api.md` BufferedWriter poisoning contract and implementation-status.
- **Tests**: Windows full CTest 349/349 (unit 712/712, regression 1717/1717); Linux (WSL) full
  CTest 350/350; single-thread `--check` for `std.io` passes.
- **Performance/size**: stdlib-only behavior fixes; no codegen/runtime/ABI change. No L1
  benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 952 — 2026-12-29

Fix issue round #609-#616: pending EH cleanup, append tell / NUL paths, small task stacks, Barrier cancellation.

- **Pending EH (#609, #610)**: pending-mode `throw` / `throw;` now retains and stores the exception
  before scope cleanup, and cleanup suppresses destructor uncaught checks; pending call/raise failure
  paths leave top-level locals and owned parameters to the function-unwind return path (with explicit
  cleanup before `UncaughtCheckStmt` for `main`/`noexcept` boundaries), preventing double destructor
  runs and catch-binding UAF. Tests `eh_pending_throw_catch`, `eh_pending_dtor_once`.
- **std.fs (#612, #613)**: `File.tell()` accounts for buffered append data (file end + `wlen`);
  `File.open` rejects embedded-NUL paths with `InvalidInput` on both Windows and POSIX. Extended
  `std_fs_file`.
- **Task stacks (#614)**: `muc_task_stack_check` scales its margin to
  `min(32 KiB, usable_bytes / 4)` (at least one page), so documented 16 KiB / 24 KiB requests run
  instead of aborting at entry. Extended `std_fiber_stack_bytes` and the
  `spawn_honours_requested_stack_bytes` unit test.
- **Barrier cancellation (#616)**: `Barrier.wait()` withdraws its arrival on cancellation unless the
  generation already advanced, using non-blocking mutex acquisition. New regression
  `cancel_barrier_wait`.
- **Previously fixed in builds 946/947 (#611, #615)**: buffered flush progress retention, `Stdout`
  error latching, and blocking-I/O job-owned buffers with `Canceled` mapping; `IWriter.write` contract
  clarified (`Err` accepts no bytes; accepted prefixes must be reported as `Ok(n)`).
- **Docs**: io-api / fs-api / sync-api / runtime-abi / implementation-status.
- **Test runner**: each regression case now runs in its own `workdir/cases/<name>` directory so
  concurrent `regression` / `regression_pending` suites cannot collide on fixed temp filenames.
- **Tests**: Windows clean build zero warnings, full CTest 348/348 (unit 712/712, regression
  1717/1717); Linux (WSL) full CTest 349/349.
- **Performance/size**: front-end/runtime/std bug fixes; no codegen or ABI layout change. No L1
  benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 951 — 2026-12-29

Allow `const ref T` parameters to bind prvalues and non-consuming `move x` offers.

- **Semantics (S06.1.R02, S06.3.R01, S06.4.R01, S04.6.R04, S07.2.R08, S07.4.R02, decision 180)**:
  `const ref T` accepts mutable/const lvalues, prvalues (literals, call/constructor results,
  block values) and `move x`; prvalues and implicit-conversion arguments materialize a hidden
  `$tmp_ref_arg` place bound until the end of the full expression. `move x` bound to `const ref`
  is an unconsumed move offer: no move happens, the source stays valid; the offer must still be
  a valid move source (non-const, movable). `ref T` still requires a mutable lvalue; local
  `ref`/`const ref` bindings (decision 115) keep rejecting temporaries.
- **Overload resolution**: `const ref` is feasible for prvalues/`move x`; `move T` outranks
  `const ref T`; by-value ties with any reference mode remain ambiguous; implicit conversion
  candidates cover all value categories; generic `const ref T` infers `T` from prvalue/move
  offers; callable/delegate/interface/static-operator/IEqual paths share the rule.
- **Lifetime**: condition materializations in `if`/`while`/`for` are scoped to the condition
  full-expression and rebuilt per loop iteration (the `if` condition is evaluated into a hidden
  `$cond` block before branches run).
- **Tests**: promoted `const_ref_temporary`, `callable_ref_rvalue`, `iequal_rvalue_arg`; added
  `const_ref_prvalue`, `const_ref_lifetime`, `const_ref_stdlib` and negative
  `const_ref_move_const`, `const_ref_move_nomove`, `ref_move_offer`,
  `const_ref_return_temporary`, `overload_prvalue_vs_constref_ambiguous`; updated
  `interface_overload` (`int` literal now selects `const ref int`). Windows clean build zero
  warnings, full CTest 348/348 (unit 712/712, regression 1714/1714); Linux (WSL) full CTest
  349/349; conformance check passes.
- **Performance/size**: front-end/HIR-only change; no runtime, layout, ABI, or codegen change.
  No L1 benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 950 — 2026-12-29

Compute `para` expression element types by S02.3.R10 common type instead of the first
section's type.

- **Common element type**: `para` expression sections now resolve their element type via
  `resolve_para_expression_element` (`para.cpp`), shared by the parallel and sequential
  lowering paths. With an expected array type the expected element type is the target for
  all sections; otherwise non-diverging section value types are inferred with their block
  prefix local declarations (`infer_para_section_value_type`) and joined with
  `infer_common_type`. Diverging sections are ignored; all-diverging expressions require an
  expected element type. Incompatible or missing common types (including values that fail
  to match the resolved target) report `E_PARA_SECTION_TYPE`. When no section type can be
  inferred ahead of lowering, the first non-diverging section is lowered without an
  expected type to discover its type. `infer_common_type` now picks the conversion target
  in the correct direction and handles class/interface compatibility (class to interface
  and interface upcasts).
- **Tests**: new regression `para_common_type` (mixed `int`/`double` -> `double`, expected
  `double[2]` from `int` locals, block-local section inference, diverging section
  exclusion, class/interface common type); new negative `para_section_no_common`
  (inferred and expected-target no-common cases). Windows full CTest 348/348 (unit
  712/712, regression 1706/1706); Linux (WSL) full CTest 349/349.
- **Performance/size**: front-end/HIR-only change; no layout, runtime, or codegen impact.
  No L1 benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 949 — 2026-12-28

Allow `is` pattern bindings in block-style `if` expression conditions.

- **Syntax/semantics (`04 S04.1.R04`, `05 S05.2.R05`)**: an `if` expression condition may be
  `v is Alt`, `v is Alt(x, ...)` or `o is C c` (same binding forms as `if` statements),
  including each condition of an `else if` chain. A binding form must be the whole condition
  (no `and`/`or`/`not`/parenthesized composition); bindings are visible only in the matching
  then branch, are released when that branch ends, and participate in then-branch type
  inference (including `auto` result inference). The `is` boolean test without bindings is
  unchanged.
- **Lowering**: extracted the shared `build_is_pattern_condition` helper from the statement
  `if` lowering in `match_variant.cpp` (condition, then-branch binding declarations, branch
  end releases; variant payload copy/move and class/interface narrowing shared).
  `if_expr.cpp` disables the single-expression fast path for binding conditions and routes
  through the result-temp + `HirIf` branch lowering, placing binding declarations at the
  start of the then block and releases after its value assignment; bindings live in a
  branch-local lexical scope. `infer_expr.cpp` overlays binding types while inferring the
  then branch. The non-if-condition binding diagnostic now says `'if' condition`.
- **Review follow-up**: `expr_origins` now merges `HirConditional` branches and
  `emit_value_into_local` propagates frame-borrow origins into result temporaries;
  `build_is_pattern_condition` also propagates scrutinee/payload origins into its
  temporary and binding locals, and is-pattern binding locals are recorded at the
  then-block lexical depth. Ref-capturing delegates can no longer escape through an `if`
  expression's value or a variant payload binding. Added negative cases
  `if_expr_is_ref_escape`, `if_expr_ref_escape`, `if_expr_is_payload_escape`.
- **Tests**: new regression `if_expr_is` (variant payload single/multiple, `move` scrutinee,
  `auto` inference, `else if` chains, early-return divergence, class narrowing, binding
  release); new negative cases `if_expr_is_scope`, `if_expr_is_nocopy`,
  `if_expr_is_ref_escape`, `if_expr_ref_escape`, `if_expr_is_payload_escape`; existing
  `is_pattern`, `is_iface`, `is_rvalue_release`, `variant_copy_hooks`,
  `variant_move_match`, `issue270_nocopy_is_binding` and related cases retain their output.
  Windows full CTest 348/348 (unit 712/712, regression 1704/1704); Linux (WSL) full CTest
  349/349.
- **Performance/size**: front-end/HIR-only change; programs without condition bindings emit
  unchanged IR, and binding conditions use the existing result-temp + `HirIf` shape. No L1
  benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 948 — 2026-12-28

Block-style `if` expressions replace infix conditional expressions; unified value-block
divergence rule.

- **Syntax (`04 S04.1.R04`)**: `a if c else b` is removed. `if cond { ... } else { ... }`
  (with `else if` chains and multi-statement branches) is the only conditional expression
  form; it is accepted only as a local declaration initializer (not `ref`/`const ref`), a
  simple `=` RHS, a `return` operand, or the final value statement of an expression-position
  block (`if`/`match`/`para`/`unsafe` value blocks). Other positions report
  `E_IF_EXPR_CONTEXT`; `else` is mandatory; the condition must be `bool` and does not accept
  `is` bindings. `if`-expression results are prvalues; only the selected branch is evaluated.
- **Unified divergence (`05 S05.1.R05`)**: a conservative definitely-diverging predicate
  (`return`/`throw`/`break`/`continue`, diverging blocks, two-branch `if`, all-diverging
  `match`/`try`, infinite `while true`/`for (;;)` without reachable `break`, diverging `if`
  expressions, any diverging `para` section, diverging `unsafe` blocks/locks; `?`, calls and
  possibly-zero-trip loops are not divergence) applies uniformly to `if` branches, `match`
  expression arms, `para`/`para for` expression sections/bodies and `unsafe` value blocks.
  Diverging value blocks need no trailing value statement and do not emit missing-value
  diagnostics; common-type joining ignores diverging branches/arms/sections; all-diverging
  expressions are bottom and require a known expected type. Move/initialization merge only
  over reachable branches. Parser/HIR/`infer_expr`/match/para/unsafe builders updated;
  `pending_stmts_` of unselected branches stay branch-local (fixes previous materialization
  hoisting bug; regression `if_expr_pending`).
- **AST/parser**: `ConditionalExpr` replaced by `IfExpr` (`NodeKind::IfExpr`); new
  `parse_if_expression` and `if_expression_ends_block` lookahead; `parse_value_expression`
  accepts `if`; `parse_match_arm_body` accepts single-statement `if` expression arms; new
  diagnostics `E_IF_EXPR_CONTEXT`, `E_IF_EXPR_NO_VALUE`; `src/hir/builder/if_expr.cpp` and
  `divergence.cpp` added.
- **Migration**: all `libs/` and `tests/` uses of the old infix conditional were rewritten;
  non-whitelisted expression positions were hoisted to locals or `if` statements.
- **Tests**: new regressions `if_expression`, `if_expr_pending`, `value_block_divergence`;
  new negative cases `if_expr_context`, `if_expr_no_value`, `if_expr_missing_else`,
  `if_expr_both_diverge_auto`, `if_expr_old_syntax`; `ternary*`, `ternary_copy`,
  `conditional_expected_type`, `copy_positions` retain their prior output. Windows full
  CTest 348/348 (unit 712/712, regression 1698/1698); Linux (WSL) full CTest 349/349.

#### build 947 — 2026-12-28

Second `std.io` / `std.fs` audit fixes: Stdout error latching, offload copy cap,
memmove overlap semantics, `into_inner` ownership move.

- **`Stdout` failure latch (`libs/std/io.mu`)**: a failed `write`/`flush` records the
  `IoError`; subsequent `write`/`flush` return the same error and exit/best-effort flush
  stops retrying the buffer, so retrying a failed write cannot duplicate output. `print`/
  `println` inherit the behavior.
- **Offload copy cap (`io.mu`, `fs.mu`)**: job-owned read/write copies are capped at
  `__OFFLOAD_IO_CHUNK = 65536` bytes per call; large calls use the interfaces' short read/
  write semantics instead of allocating/copying the full count.
- **Overlap-safe memory streams (`io.mu`)**: `SliceReader.read` and `SliceWriter.write` use
  `memmove`; overlapping aliased array windows now copy like memmove (regression expanded
  in `std_io_edge_cases`).
- **`BufferedReader.into_inner` (`io.mu`)**: moves the inner reader out instead of returning
  an alias copy; the wrapper is invalid afterwards.
- **Docs**: fixed `fs-api.md` `tell` contradiction and large-block copy notes; updated
  `io-api.md` allocator wording, overlap semantics, offload copy cap/short I/O notes.
- **Tests**: Windows CTest 348/348; Linux (WSL) CTest 349/349; `std_io_edge_cases`
  includes overlapping SliceReader/SliceWriter cases; `--single-thread` smoke passed.
- Performance/size: release `to_string(42)` control linked size 193,130 -> 192,866 bytes
  (L1 local paired builds); offload copy cap bounds temporary memory for large calls; no
  L1 runtime benchmark was run.

#### build 946 — 2026-12-28

`std.io` / `std.fs` audit fixes: cancellation safety, flush progress, seek overflow, Windows
console UTF-8, EINTR/errno and Windows count clamping.

- **Cancellation-safe offload (`libs/std/io.mu`, `libs/std/fs.mu`)**: blocking read/write
  no longer capture caller pointers. Reads use a refcounted `__OffloadReadState` (job and
  waiter each hold a reference; the job fills its own buffer and releases; a detached job
  after task cancellation frees the state when it completes; the waiter copies only after a
  successful join). Writes copy into a job-owned buffer freed by the job. Cancellation from
  `Fiber.join()` (`InvalidOperationException`) is caught and returned as
  `Err(IoError{Canceled})`; `std.fmt.print`/`println` lock-wait cancellation also returns
  `Canceled`. `fs` open/seek/close became direct syscalls (no offload cancellation ambiguity).
- **Flush progress (`io.mu`, `fs.mu`)**: `BufferedWriter.flush`, `Stdout.flush` and
  `File.__flush_write` loop over `write` and drop the delivered prefix before returning an
  error/WriteZero, so retry/destructor does not resend already-written bytes.
- **Seek overflow (`io.mu`, `fs.mu`)**: `__checked_seek_position` prevents `base + offset`
  overflow; SliceReader/SliceWriter/File seek return `Err(InvalidInput)` instead of
  throwing `ArithmeticException`.
- **Windows console UTF-8 (`io.mu`)**: standard-stream construction on a console handle
  sets console input/output code pages to UTF-8 (65001) and restores saved values at normal
  exit; redirected handles stay raw UTF-8 bytes.
- **EINTR/errno/counts**: POSIX std.io/fs read/write retry EINTR; io errno map adds
  `EAGAIN -> WouldBlock` and `ETIMEDOUT -> TimedOut` (Linux/macOS constants); Windows
  ReadFile/WriteFile DWORD counts clamp instead of truncating.
- **Tests**: new regression `std_io_edge_cases` (partial flush failure does not resend,
  seek overflow returns InvalidInput, `into_inner` drops read-ahead, `GrowableWriter` reuse);
  full CTest Windows 348/348, Linux (WSL) 349/349. Piped-stdin scratch verified
  `stdin().read` cancellation returns `Canceled` with a detached job still blocked (debug
  leak report at exit, but no caller-memory access).
- Performance/size: release `to_string(42)` control linked size 185,095 -> 193,130 bytes
  (L1 local paired builds) from the offload state helpers; offload read/write copy through
  job-owned buffers; no L1 runtime benchmark was run.

#### build 945 — 2026-12-28

Thread-safe `std.fmt.print`/`println` (no changes to `Stdin`/`Stdout`/`Stderr`).

- **`libs/std/fmt.mu`**: `print(const String)`, `println(const String)`, `println()` plus
  generic `print<T>(T)`/`println<T>(T)` (`T: IFormattable`, via `to_string`, formatted
  outside the lock); all return `Result<Void, IoError>`.
- **`libs/std/io.mu`**: `print`/`println` share the process-wide `stdout()` buffered
  `Stdout` object (same buffer, line/block buffering policy and exit flush). Internal
  `__stdout_print_string`/`__stdout_println_string` take one process-wide lock (on x86_64
  Windows/Linux non `--single-thread` builds: `std.atomic` CAS +
  `muc_rt_wait32`/`muc_rt_wake32`, no `std.sync` dependency), lazily create/copy the
  `stdout()` handle under the lock, and write through `Stdout.write_string`/`write_all`
  (blocking writes keep using the offload pool); exceptions unlock before rethrow.
  Single-thread/other targets do not lock. `std.io` now imports `std.atomic` under the same
  condition as `std.fiber`.
- **Compiler**: `std.fmt` added to the lazy std unit list (`src/main.cpp`).
- **Tests**: new regressions `std_fmt_print` (overloads, empty `println`, ignored `Result`s)
  and `std_fmt_print_threads` (4 threads x 10 lines, `@requires parallel-para`); Windows
  CTest 348/348, Linux (WSL) CTest 349/349.
- Performance/size: release `fmt_to_str` control (`use std.fmt; to_string(42)`) linked size
  125,794 -> 185,095 bytes (L1 local paired builds) because `std.fmt` now depends on `std.io`
  as specified by `format-api.md`; callers that do not import `std.fmt` are unchanged (lazy
  unit bodies). No L1 runtime benchmark was run, so no runtime speed claim is made.

#### build 944 — 2026-12-28

Issue round #600–#608 (exception cleanup, diagnostics, concurrency) plus arm64 CI test markers.

- **#605 shared exception cleanup chains (`src/mir/mir_lower*.cpp`)**: landing pads and
  pending failure paths jump to a hash-consed (drop-action, next) chain shared across
  throw points instead of inlining every live local's drop at each call site
  (`collect_temp_release_actions` / `collect_scope_drop_actions` / `cleanup_chain`).
  The 204-statement string-temporary generator compiles in ~1.5 s (was ~9 s) and runs
  without the 2 MB frame / stack overflow; 260 named String locals compile in ~1.4 s and
  run clean (MIR 845k -> 38k lines, ~279k -> ~9.9k allocas). Regressions
  `eh_many_temps_scale`, `eh_many_locals_scale`.
- **#607 argument temporaries on throw (`mir_lower_expr*.cpp`, `mir_lower_call_args.cpp`
  new, `mir_lower_init.cpp`)**: by-value aggregate ownership handoff is queued and
  committed after all arguments are evaluated and the call is emitted
  (`commit_argument_transfers`); constructed struct temporaries are registered as
  statement temporaries once the constructor returned. A throw in a later argument now
  destroys earlier managed/String/struct temporaries in both EH modes. Regression
  `eh_arg_leak`.
- **#608 pending catch binding release (`mir_lower.cpp`, `mir_lower_drop.cpp`)**:
  pending mode pushes catch scopes too; `emit_catch_end` skips `EndCatchStmt` when the
  scope has no unwind exception slot and releases the catch binding on continue, nested
  throw and rethrow exits. Regression `eh_catch_exit_cleanup`.
- **#601 generic exception conformance (`src/hir/builder/instantiate_type.cpp`)**:
  generic class instances append the built-in `Exception` root conformance to
  `unit_.conformances`, so `catch (Exception)` and task-boundary catches match generic
  exception classes. Regressions `exception_generic_root`,
  `exception_generic_interface`, `exception_generic_boundaries`.
- **#600 diagnostics cascade (`src/hir/builder/*`)**: when the expected type is already
  an error type, bare alternatives (`None`, `Err(...)`) no longer emit a secondary
  unknown-name diagnostic; `@error-exact <DIAG> 0` asserts absence in the runner.
  Regressions `type_arg_void_option_bare`, `type_arg_void_result_bare`,
  `type_arg_elements_option_bare`.
- **#602 thread name NUL (`runtime/task/muc_task.c`)**: `apply_thread_name` allocates
  `wide_len + 1` UTF-16 units and terminates the string before
  `SetThreadDescription`. Regression `std_thread_os_name_windows`.
- **#603 cancelled `Thread.join` (`runtime/task/muc_task.c`)**: a cancelled wait no
  longer falls back to the OS `thread_join`; `muc_rt_thread_join` returns
  `MUC_TASK_ERR_BUSY` with the handle kept while the thread is still running (the
  library throws `InvalidOperationException`; retry succeeds). Regression
  `fiber_thread_join_cancel`; unit `cancelled_thread_join_returns_busy_and_keeps_handle`.
- **#604 cancelled `RwLock.write` (`libs/std/sync.mu`)**: an unwind out of a waiting
  writer clears its `__RW_WRITER` bit and rolls back `writers_waiting` (waking the
  state/waiting waiters) before rethrowing. Regression `cancel_rwlock_write`.
- **CI**: `fiber_group_spawn_after_join`, `runtime_deadlock_detected`,
  `std_fiber_stack_bytes` marked `@requires parallel-para` (they need the x86_64 task
  runtime; arm64 jobs skip them); `codegen_test` pending exception-state asserts made
  host-independent (arm64 uses the TLS struct global path). #606 was already fixed by
  build 933 and verified/closed.
- **Tests**: unit 712/712; Windows CTest 348/348 (`regression`, `regression_pending`).
- Performance/size: compile-time and MIR-size reductions above are measured on the
  issue's generated inputs; no L1 runtime benchmark or linked-size comparison was run,
  so no faster/smaller runtime claim is made.

#### build 943 — 2026-12-28

Task-local pending-mode exception state (`--eh=pending`).

- **Runtime (`runtime/task/muc_task.c`, `muc_task.h`)**: new `MucExcState` block
  (`{value, tag, message, message_len, pending}` = `{ptr, i64, ptr, i64, i8}`, size 40,
  layout pinned by static asserts) embedded in every `MucTask` and returned by the new
  accessor `muc_task_exc_state()`; a thread-local fallback covers pre-init and task-less
  threads and is migrated into the root task at runtime init; the blocking-worker root
  reuse resets the block. `MUC_TASK_RUNTIME_VERSION` 9 -> 10, `MUC_RUNTIME_VERSION` 6 -> 7.
- **Codegen (`src/codegen/codegen_exc_state.cpp` new, plus `codegen_runtime.cpp`,
  `codegen_stmt.cpp`, `codegen_eh.cpp`, `codegen_internal.hpp`)**: pending-mode reads and
  writes of the in-flight exception state go through `muc_task_exc_state()` plus
  `muc.exc_state` field GEPs on task-runtime targets (x86_64 Windows/Linux) instead of
  the five module `thread_local` globals (`muc_exc_value/tag/pending/message/message_len`).
  The state is now task-local: a task preempted at a safepoint while an exception is in
  flight (for example at a destructor entry during cleanup) and resumed on another carrier
  keeps its own state instead of leaving `pending = 1` on the old carrier and losing it on
  migration. Other targets (no task runtime) and unwind mode (boundary-reporting fields)
  use a single TLS `muc_exc_state` struct global; semantics unchanged.
- **Tests**: codegen unit tests check `@muc_task_exc_state` and the absence of
  `muc_exc_pending`; `task_runtime_test.cpp` adds
  `task.exc_state_is_task_local_and_survives_yield` (two fibers on two carriers yield
  repeatedly and keep distinct state blocks; the root task's block is untouched). Unit
  711/711; Windows CTest 348/348; pending smoke (`try/catch` + destructor) and
  `--dump-llvm --eh=pending` checked.
- Performance/size: the only unwind-mode output change is replacing five TLS globals with
  one TLS struct (same accesses, no new calls); pending mode (transitional) trades a TLS
  load/store for a `muc_task_exc_state()` call per state access. No L1 benchmark or
  linked-size comparison was run, so no faster/smaller claim is made.

#### build 942 — 2026-12-28

`std.io` and `std.fs` `File` first implementation (`io-api.md` / `fs-api.md`).

- **`libs/std/io.mu` (new)**: `IoError` / `IoErrorKind` (+ `describe`/`to_string`),
  `IReader` / `IWriter` / `ISeek` / `IBufferedReader` with default methods (`read_exact`,
  `read_all`, `write_all`, `write_string`, `flush`, `tell`), `LinesCursor<R>` +
  `extend IBufferedReader.lines()`, `BufferedReader<R>` / `BufferedWriter<W>`, memory
  streams `SliceReader` / `SliceWriter` / `GrowableWriter`, standard streams
  `Stdin` / `Stdout` / `Stderr` with `stdin()` / `stdout()` / `stderr()` (units that also
  `use cstd.stdio` qualify with the unit name to avoid its same-named C wrappers),
  `is_terminal()`, and a unit-cleanup hook that flushes stdout at exit. The shared handles
  are not internally synchronized (no locking; plain non-atomic class RC).
- **`libs/std/fs.mu` (new)**: `FileOpenOptions` (all-const fields + default member
  initializers; `buffer_size` 0 = unbuffered) and the one-stop `File` handle implementing all
  four protocols: default 8 KiB read/write buffers, large-block bypass, automatic read/write
  direction switching, logical `tell`/`seek`, `flush`/`close`, best-effort destructor.
  Windows (`CreateFileW` / `ReadFile` / `WriteFile` / `SetFilePointerEx`) and POSIX
  (`open` / `read` / `write` / `lseek`) backends. On x86_64 Windows/Linux (non
  single-thread builds) blocking calls run on the runtime blocking offload pool; other
  targets call directly.
- **Compiler**: `TypeTable::variant_type` re-completes an existing variant that was cached
  while a payload aggregate was not laid out yet, and `refresh_incomplete_variants()` runs
  after `declare_struct_bodies()` (an interface method returning
  `Result<Option<String>, Struct>` used to cache that Result instance with no alternatives,
  so later `Ok`/`Err` construction failed). `std.io` / `std.fs` added to the lazy std units
  in `src/main.cpp`.
- **Tests**: new regressions `std_io_core`, `std_fs_file`, `std_io_stdout`,
  `iface_result_struct_payload`; full CTest 348/348.

#### build 941 — 2026-12-28

Pending-mode hardening: exception state message save/restore, common call path for drop
destructors, verifier rule.

- **`mir::ExceptionStateStmt` / `RestoreExceptionStateStmt`** now also carry `message` and
  `message_len`; `protect_destructors` (pending mode) saves and restores them together with
  value/tag. Previously a destructor running during pending unwinding that threw and caught
  its own exception left the inner message in the TLS state (a dangling pointer once the
  inner exception was released), so the outer uncaught report printed garbage. Regression
  `dtor_exception_state_message` (`uncaught Outer: outer`, `@exit abort`, both modes).
- **`emit_raw_drop`** now emits the destructor call through `emit()` with `emitting_drop_`
  set (the same gate as `emit_struct_drop`) instead of pushing the statement straight onto
  the block. No behavior change: the destructor is implicitly noexcept, so pending mode
  emits no check and unwind mode no edge; the call stays on the common call path.
- **MIR verifier (pending mode)**: every `CallStmt` / `DynamicCallStmt` / `IndirectCallStmt`
  must be immediately followed in the same block by an `ExceptionPendingStmt`; direct calls
  to noexcept callees are exempt (destructor drops terminate inside themselves). Before the
  rule the full regression corpus showed this holds for all calls except destructor calls.
- **Tests**: unit 710/710; Windows CTest 348/348; Linux (WSL) CTest 349/349.

#### build 940 — 2026-12-28

MIR: drop dead landing-pad blocks after pruning and renumber the rest.

- **`mir_lower_function.cpp` (`compact_dead_landing_pads`, declared in `mir_lower.hpp`)**:
  runs after `prune_trivial_unwind_edges()` in unwind mode. Deletes blocks that no live
  reference targets and that are either a landing pad (first statement is `LandingPadStmt`)
  or an orphaned resume pad (single `ResumeStmt` / `TerminateStmt`). Every `BlockId` field
  is remapped (statement fail / oom / unwind targets, terminator targets, `MirFunction::entry`)
  and surviving blocks are renumbered so `block.id == index` still holds. A dead pad reaches
  its resume target through its goto terminator, so the referenced set is recomputed per
  round until stable (drops the pad and then the resume block behind it).
- **Effect**: MIR no longer carries dead pads (depthbench `chain` is 5 blocks), the O0 LLVM
  IR loses their `unreachable` blocks, and codegen's `live_pad` bookkeeping is vacuous.
- **Tests**: unit 710/710; Windows CTest 348/348; Linux (WSL) CTest 349/349.

#### build 939 — 2026-12-28

Unwind runtime: faster LSDA decoding (`runtime/eh/muc_eh.c`).

- `read_uleb` / `read_sleb`: single-byte fast path (almost every LSDA field is one byte);
  the multi-byte loop only runs when the continuation bit is set.
- `muc_rt_lsda_lookup`: the call-site table is sorted by start address (Itanium ABI;
  verified over the regression corpus on Windows and Linux with a temporary abort check,
  removed again). An entry starting past the lookup IP now ends the search instead of
  scanning the rest of the table; call-site fields in LLVM's usual encodings get in-line
  decoders (uleb128 for GNU/ELF, udata4) instead of the `read_encoded` switch per field.
  Other encodings still go through `read_encoded`.
- Unchanged: `muc_personality` keeps calling the `_Unwind_Get*` entry points (reading
  libgcc's private context layout on ELF is not worth the fragility).
- Tests: unit 710/710; Windows CTest 348/348; Linux (WSL) CTest 349/349.
- Performance/size: no measurable change on depthbench (LSDA lookups are off the hot path
  after builds 937/938: depth 100 11.6 ms before → 11.6 ms after for 20k throws, same-run);
  the fast paths shorten the worst case for functions with many call sites.

#### build 938 — 2026-12-28

Unwind: transfer the thrown temporary's reference instead of retain + cleanup pad.

- **MIR (`mir.hpp`, `mir_lower_stmt.cpp`)**: `ThrowStmt.value_transferred`; a `throw` whose
  value is a class-handle expression temporary (`throw new E()`) marks the temporary
  `is_transferred` and skips the extra retain — the runtime takes over the temporary's
  reference. The throw site then has no statement temporary to release, so its landing pad
  is trivial and `prune_trivial_unwind_edges()` removes the edge (previously the pad ran
  the temp release, which forced a full cleanup-frame install during unwinding). Named
  locals and borrowed references keep retaining as before (only `is_temp && !is_ref &&
  class` is transferred).
- **Codegen (`codegen_stmt.cpp`)**: the class throw emits `emit_retain_handle` only when
  `!data.value_transferred`.
- **Tests**: unit 710/710; Windows CTest 348/348; Linux (WSL) CTest 349/349.
- **Performance/size (depthbench, same-run before → after)**: Windows depth 1 (throw in a
  callee, catch in main) 4.2 µs → 1.7 µs, depth 100 11.4 µs → 8.9 µs (g++ reference
  1.25 µs / 7.1 µs); Linux depth 1 0.85 µs → 0.70 µs, depth 100 8.2 µs → 8.0 µs.

#### build 937 — 2026-12-28

Unwind: drop trivial landing pads so the unwinder skips frames through CFI.

- **MIR lowering (`src/mir/mir_lower_function.cpp`, `mir_lower.hpp`)**: new
  `prune_trivial_unwind_edges()` runs once the function is fully lowered (resume and
  constructor pads filled). An unwind edge is removed when its landing pad only holds
  `LandingPadStmt` + the saved-exception `AssignStmt` and jumps, through empty pass-through
  blocks, to a resume pad that only contains `ResumeStmt`. The call site stays a plain
  `call`: the unwinder skips the frame through CFI instead of installing a landing pad that
  saves the exception and resumes (previously every may-throw call got one, so each
  intermediate frame paid a pad install + `_Unwind_Resume` re-entry during unwinding).
- **Codegen (`codegen_stmt.cpp`)**: unwind mode is selected by `unit_.unwind_exceptions`
  (not `data.unwind.present`); `RaiseExceptionStmt`, `ThrowStmt` and `ThrowTransferredStmt`
  emit a plain call (+ unreachable) when their edge was pruned. Invokes still come from
  `unwind.present`.
- **Codegen (`codegen_function.cpp`)**: landing pads not targeted by any live unwind edge
  are lowered as `unreachable`; functions with no live landing pad no longer get the
  personality attribute, so the unwinder never calls `muc_personality` for their frames.
- **Tests**: unit 710/710; Windows CTest 348/348; Linux (WSL) CTest 349/349.
- **Performance/size (depthbench: recursive `chain(d)` + throw at leaf, 20k throws, -O2)**:
  Windows before → after: depth 100 3.16–3.26 s → 0.35 s (per frame 1.5 µs → 90 ns),
  depth 1 0.19–0.22 s → 0.17 s; Linux depth 100 29.5 µs → 8.2 µs per throw (per frame
  0.29 µs → 74 ns), depth 1 0.95 µs → 0.85 µs. Reference g++ on the same machine:
  7.1 µs at depth 100 (61 ns/frame), 1.05 µs at depth 1.

#### build 936 — 2026-12-27

`std.fiber.spawn` exposes the task stack size.

- **`libs/std/fiber.mu`**: `spawn<T>(delegate () => T body, isize stack_bytes = 0) -> Fiber<T>`
  (trailing default argument); `0`/omitted selects the runtime default stack, otherwise
  `stack_bytes` must be in [16 KiB, 1 GiB] (16384..1073741824); out-of-range values throw
  `InvalidOperationException` before anything is created. `__fiber_spawn_raw<T>` takes a third
  `isize stack_bytes` argument.
- **Compiler**: `HirTaskSpawn.stack_bytes` (isize local), `mir::TaskSpawnStmt.stack_bytes`
  operand, codegen passes it to `muc_task_spawn_release` (was a constant 0); the builtin
  signature check accepts the 3-parameter `__fiber_spawn_raw`; HIR verifier checks the local
  range; MIR init check covers the operand.
- **Tests**: regression `std_fiber_stack_bytes` (omitted / explicit 65536 / out-of-range low
  and high throw `InvalidOperationException`); unit `spawn_honours_requested_stack_bytes`
  (64 KiB size class -> bounds exactly 64 KiB; 1024 -> `MUC_TASK_ERR_STACK_SIZE`).
  Unit 710/710, Windows full CTest 348/348.

#### build 935 — 2026-12-27

Deadlock watchdog: the runtime monitor detects global no-progress and aborts.

- **`runtime/task/muc_task.c`**:
  - `activity_epoch` (bumped on every enqueue / wake / dispatch), `thread_roots_live`
    (live user `std.thread` roots; blocking-pool workers are excluded) and blocking-pool
    `active_jobs` counters feed the deadlock snapshot.
  - monitor deadlock check (period = `MUC_DEADLOCK_MS` / 4, grace `MUC_DEADLOCK_MS`,
    default 1000, `0` disables): candidate = no ready task, no running carrier task, main
    root not READY, no live user thread root, at least one blocked task, no armed timer, no
    reactor waiter (incl. Linux pending keys) and no queued/active blocking job. The
    candidate must persist with the same `activity_epoch` for the grace window; then the
    monitor prints `muc: watchdog: deadlock detected: ... (live tasks: N)` to stderr and
    aborts.
- **Tests**: regression `runtime_deadlock_detected` (`@exit abort`; channel receive with no
  sender aborts after the grace window). Unit 709/709, full Windows CTest 348/348.

#### build 934 — 2026-12-27

Runtime monitor thread: deadline timer service and carrier watchdog.

- **`runtime/task/muc_task.c`**: one low-frequency runtime-owned monitor thread started at
  `muc_task_runtime_init_config` (`MUC_MONITOR=off` disables it; a failed thread creation
  leaves timers carrier-driven as before):
  - advances `timer_advance()` at the earliest armed deadline (woken by timer insert via a
    dirty flag), so timeout/sleep expiry no longer depends on a carrier passing its loop;
  - carrier watchdog: per-carrier `current_task`/`dispatch_ns`/`stall_reported` set on
    dispatch and cleared on switch-out; reports a carrier stuck inside one task longer than
    `MUC_WATCHDOG_MS` (default 1000 ms; 0 disables reporting, the timer service stays) to
    stderr once per stall episode:
    `muc: watchdog: carrier <c> stuck in task <id> for <ms> ms (lock_depth <d>): ...`.
- **`runtime/task/muc_task.h`**: `muc_rt_watchdog_report_count()` diagnostic counter;
  `MUC_TASK_RUNTIME_VERSION` 8 -> 9.
- **Tests**: `task_runtime_test.cpp`
  `watchdog_reports_carrier_stalled_in_non_preemptible_code` (`MUC_WATCHDOG_MS=40`, plain C
  busy loop; exactly one report per episode) and `watchdog_zero_disables_reporting`.
  Unit 709/709, full Windows CTest 348/348.
- Performance/size: one monitor thread (wakes at timer deadlines and at
  watchdog_period = threshold/4, 250 ms by default); dispatch adds one clock read per task
  dispatch, each switch-out clears the carrier bookkeeping.

#### build 933 — 2026-12-27

Resolve `WaitOnAddress`/`WakeByAddressAll` from kernelbase.dll on Windows (OS-thread wait
wake-up latency).

- **`runtime/task/muc_task.c` (`init_wait_address_api`)**: kernel32.dll does not export
  `WaitOnAddress`/`WakeByAddressAll` on current Windows builds (they live in
  kernelbase.dll). The kernel32-only lookup returned NULL, so `wait_word_block` silently
  stayed on the `Sleep(1)` poll fallback: every OS-thread waiter (`std.thread` root task,
  plain OS thread) paid a ~15.6 ms timer tick per hand-off. Now tries kernelbase.dll first
  and falls back to kernel32.dll, resolving both entry points together.
- **Tests**: `task_runtime_test.cpp` `thread_root_wait_wake_round_trip_does_not_poll`
  (200 wait32/wake32 ping-pong rounds between the main root task and a `std.thread` root
  must finish under 100 ms; the poll fallback needs ~3 s and fails the test). Unit
  707/707, full Windows CTest 348/348.
- Performance/size: L1 (same host, Windows 11 x86_64, `--release` build): 200-round
  wait32/wake32 ping-pong 2.5 s -> 0.1 ms; `concurrency_bench` `channel_spsc`
  36.1 s -> 181 ms (build 901 baseline 311 ms). No code-size change.

#### build 932 — 2026-12-27

Fix #596–#599 (debug leak-report ordering, `Fiber<T>` spawn failure check,
`parallel_map` body capture check, `FiberGroup` spawn status/after-join guard).

- **#596** `src/codegen/codegen_runtime.cpp`, `codegen_generator.cpp`: the debug allocator
  registers its leak report eagerly at the start of the entry wrapper, before any unit
  cleanup handler is registered via `atexit`, so LIFO order runs unit cleanup before the
  leak report. `unsafe T g = null/{}/[];` unit objects were already runtime unit objects
  with cleanup; only the report ordering made their release look like a leak.
- **#597** `libs/std/fiber.mu`: `spawn<T>` checks the handle for null and throws
  `FiberLimitException`. `src/mir/mir.hpp`, `mir_lower_stmt.cpp`, `codegen_stmt.cpp`:
  task-spawn failure leaves the handle null and releases the entry environment (matching
  `ThreadSpawnStmt`) instead of raising `OutOfMemoryException` inside the builtin, so the
  library check is reachable.
- **#598** `src/hir/builder/task.cpp`: `std.fiber.parallel_map` joins the call-site
  spawn-capture check (`E_THREAD_CAPTURE_NOT_SENDABLE` for non-sendable lambda captures);
  internal `std.fiber` forwarding remains exempt.
- **#599** `src/hir/{hir.hpp,hir_verify.cpp,hir_printer.cpp}`, `src/mir/{mir.hpp,
  mir_lower_stmt.cpp,mir_verify_init.cpp,mir_printer.cpp}`, `src/codegen/codegen_stmt.cpp`,
  `src/hir/builder/task.cpp`: `__task_group_spawn` returns the runtime spawn status via an
  optional bool destination on task-list spawn (`para`/value-form spawns still raise
  `OutOfMemoryException` on failure), so `FiberGroup.spawn` throws `FiberLimitException`
  when a task cannot start; `FiberGroup.spawn` also rejects a joined group with
  `InvalidOperationException`.
- Tests: regressions `unsafe_unit_null_assign_cleanup`, `fiber_group_spawn_after_join`;
  negative `parallel_map_body_capture_not_sendable`. Unit 706/706, regression 1663/1663,
  CTest 348/348.
- Performance/size: task-spawn failure paths and debug leak-report registration only;
  non-debug code and successful spawn paths are unchanged. No L1 benchmark was run; no
  faster/smaller claim is made.

#### build 931 — 2026-12-27

Implicit storable premise for generic type arguments; drop `is_value | is_reference`
constraints from the standard library.

- 10 S10.3.R01.9: every type parameter implicitly satisfies `is_value(T) | is_reference(T)`;
  `void` and `Elements<T>` are rejected as type arguments (explicit, inferred and alias-expanded,
  even without a `where` clause) with `E_SEMA_TYPE_MISMATCH`
  (`type argument '...' for 'T' is not storable ...`). Constraints no longer need to spell the
  disjunction (it remains valid and true); `is_value`/`is_reference` predicate semantics are
  unchanged.
- HIR: `type_is_storable`; `check_type_constraints` checks every type argument before its
  declared constraint (inference variables defer to `check_deferred_constraints`); generic
  overload selection (`generic_constraints_satisfied`) and overload/return-type viability
  reject non-storable arguments; generic calls/methods stop before lowering the return type
  and body when the check fails (no poisoned instances); overload sets whose generic
  candidates are all rejected by the storable check report the not-storable diagnostic;
  `Option`/`Result`/`Weak` type arguments use the same diagnostic; `Elements<T>` rejects a
  nested view element argument; a failed `TypeName` variant base (`Option<...>.Some`) stops
  instead of re-lowering; type aliases poison non-storable bindings so the alias target does
  not report the same argument again. Builtin `construct_at`/`destroy_at`/`array_from_block`/
  `__thread_spawn_raw`/`__fiber_spawn_raw` keep their local storable checks.
- Stdlib: `Box<T>` and `std.mem.alloc_object*`/`free_object*` drop the `where` clause;
  `Fiber`/`Thread`/`Channel`/`ConcurrentMap`/`ConcurrentSet`/`ConcurrentStack` drop
  `& (is_value(T) | is_reference(T))` and keep only capability constraints.
- Tests: positive `type_arg_storable_constraints`; negative `type_arg_elements_inferred`,
  `type_arg_elements_explicit`, `type_arg_elements_generic_type`, `type_arg_elements_alias`,
  `type_arg_elements_alias_generic`, `type_arg_elements_method`, `type_arg_elements_nested`,
  `type_arg_elements_interface`, `type_arg_elements_overload`,
  `type_arg_elements_return_option`, `type_arg_elements_option_ctor`,
  `type_arg_void_unconstrained`, `type_arg_void_type`, `type_arg_void_result`.
  Unit 706/706, regression 1660/1660, CTest 348/348.
- Performance/size: compile-time constraint checking only; emitted code, layouts, ABI and
  linked size are unchanged. No L1 benchmark was run; no faster/smaller claim is made.

#### build 930 — 2026-12-27

Fix #593–#595 (Windows thread stack_size reserve, fiber spawn/blocking capture
sendable check, join_all/parallel_map cancellation).

- **#593** `runtime/task/muc_task.c` (`os_thread_create` on Windows): pass
  `STACK_SIZE_PARAM_IS_A_RESERVATION` when `stack_size > 0`, so the requested size is the
  stack reserve (matching `pthread_attr_setstacksize` on POSIX). Previously `CreateThread`
  treated it as the initial commit and the stack still grew to the 2 MB PE reserve.
- **#594** `src/hir/builder/task.cpp`: generic calls to `std.fiber.spawn` and
  `std.fiber.blocking` now enable the spawn capture guard like `std.thread.spawn` and
  `FiberGroup.spawn`, so captures must be sendable (`E_THREAD_CAPTURE_NOT_SENDABLE` for
  `int[]`, ordinary class handles, etc.). Internal `std.fiber` forwarding (e.g.
  `parallel_map` passing its caller-provided delegate to `spawn`) is exempt.
- **#595** `libs/std/fiber.mu`: `Fiber<T>::join` waits on the finish word through the wait
  table (`muc_rt_wait_many`) before the runtime join; cancelling a task waiting in
  `join_all` / `parallel_map` now wakes it with `MUC_WAIT_CANCELED` and raises
  `InvalidOperationException` (same as `race` / `timeout`) instead of waiting for the
  target to finish.
- Tests: errors `fiber_spawn_capture_array`, `fiber_blocking_capture_array`; regressions
  `std_thread_stack_size` (Windows), `cancel_join_all_tools`. Windows unit 706/706,
  CTest 348/348; Linux (WSL2) unit 704/704, CTest 349/349.

#### build 929 — 2026-12-27

Fix #589–#592 (big-frame catch/park unwinding, large fixed-array crash, thread id
publication, unsafe unit-variable null/empty-array initializers).

- **#589** `runtime/task/muc_context_x86_64.S`: `muc_ctx_switch` now saves the live TEB
  stack bounds (StackBase/StackLimit/DeallocationStack) into the outgoing context before
  switching. The main root task shares the main OS stack, which grows on demand; the
  StackLimit captured at init went stale after a park/resume, so `RtlUnwindEx` rejected
  valid frames with STATUS_BAD_STACK (big frame + catch + park + throw).
- **#590** `src/hir/builder/convert.cpp`: `default_value` for static arrays with an
  all-zero default element type emits one `HirZero` instead of an element-by-element
  `HirArrayLiteral` (a `byte[65535]` default used to expand 65535 temporaries into the
  MIR/IR and crash LLVM's SelectionDAG). `src/codegen` (`codegen_stmt.cpp` /
  `codegen_expr.cpp`): aggregate assignments and clears at or above 4096 bytes lower to
  `memset`/`memmove` instead of large aggregate SSA load/store (LLVM's SelectionDAG
  crashes on large aggregate loads/stores); new `large_aggregate_bytes` helper.
- **#591** `runtime/task/muc_task.c`: publish `os_thread_id` in `muc_rt_thread_spawn`
  right after creating the OS thread (`GetThreadId` on Windows, the `pthread_create`
  `pthread_t` on POSIX), so `Thread::id()` is valid as soon as spawn returns.
- **#592** `src/hir/builder/globals.cpp`: only attempt the static-data path for scalar and
  static-array types; `unsafe T x = null;` / `= []` for pointers, class handles and
  dynamic arrays now fall through to the runtime-initialized unit object path instead of
  being silently dropped (the declaration disappeared and uses reported unknown name).
- **Pending-mode EH state** `src/codegen/codegen_runtime.cpp`: `muc_exc_value`,
  `muc_exc_tag`, `muc_exc_pending`, `muc_exc_message` and `muc_exc_message_len` are now
  thread-local globals. They were module globals shared by all carrier threads, so
  concurrent throws/catches in pending mode clobbered each other's pending state
  (observed as intermittently uncaught NullReferenceException / OutOfMemoryException in
  `std_b4_tools` / `join_all` on Windows, 7–9% of runs; reproduced at `54e8618b`).
- **Test race** `para_for_move_capture`: the `frees`/`moves` counters use `std.atomic`
  (`atomic_fetch_add`/`atomic_load`); parallel element destructors previously incremented
  plain globals and lost updates.
- Tests: regressions `bigframe_catch_park_throw`, `large_fixed_array_struct`,
  `std_thread_id_immediate`, `unsafe_unit_null_init`; unit
  `thread_id_is_published_before_spawn_returns`. Windows unit 706/706, CTest 348/348;
  Linux (WSL2) unit 704/704, CTest 349/349.
- Performance/size: x86_64 codegen for small aggregates is unchanged; aggregate copies
  ≥ 4096 bytes now call memset/memmove (the same lowering LLVM performs for large
  aggregates); thread spawn adds one atomic store; default zero-init of large arrays uses
  one zero value instead of per-element temporaries. No L1 benchmark was run; no
  faster/smaller claim is made.

#### build 928 — 2026-12-27

Concurrency runtime P2 fixes (#585–#588), non-x86_64 CI fixes, and detached-lifetime test de-flake.

- **#585** `runtime/sync/muc_gate.c`: `gate_lock`/`gate_unlock` now call
  `muc_task_lock_enter`/`muc_task_lock_leave` unconditionally (previously only under
  `MUC_TASK_DEBUG`), so `lock{}` raises `lock_depth` in release builds too and safepoint
  preemption cannot cut a shared-class critical section (matches `SpinLock`).
- **#586** `runtime/task/muc_task.c`: blocking jobs start with cleared per-context state on
  the reused worker root task (task-local slot, cancel/finish flags, lock depth, preemption
  bookkeeping, exception record), so task-local values no longer leak between consecutive
  blocking jobs.
- **#587** `muc_task.c`: detached `std.thread` roots release their boundary exception
  record on both detach paths (thread observes `detached` at exit; `muc_rt_thread_detach`
  after finish) instead of leaking the payload.
- **#588** `muc_task.c`: the blocking pool tracks `queue_length` and grows when queued jobs
  outnumber idle workers, and always signals an idle worker when one exists; a warmed idle
  worker no longer prevents growth for back-to-back jobs (was serializing/deadlocking
  pairs under `MUC_BLOCKING_THREADS`).
- **CI (linux-arm64 link)**: `muc_rt_descriptor_name`/`muc_rt_descriptor_name_len` moved
  from `muc_task.c` into `runtime/task/descriptor_name.c`; embedded as
  `kTaskDescriptorNameSource`, compiled as a task-runtime object for generated programs,
  and compiled unconditionally into `muc_unit_tests` (the exception-runtime unit test
  referenced them on targets without the x86_64 task runtime backend).
- **CI (non-x86_64 builds/CTest)**: added `TargetInfo::supports_task_runtime()`
  (x86_64 Windows/Linux) and unified the three duplicated checks (codegen safepoint
  emission, HIR `para` sequential fallback, driver runtime link / `--eh-runtime-objects`).
  Codegen now emits `muc_task_stack_check` and the loop-backedge poll only when the target
  has the task runtime backend; previously every function referenced the task runtime, so
  every `muc build` on aarch64/macOS failed with "task runtime backend is not implemented".
- **Stdlib**: `std.time.sleep` falls back to `platform_sleep` without a task runtime
  (`is_single_threaded`, non-x86_64, macOS) and the `muc_task_sleep_ns` extern declaration
  is conditional on task-runtime targets (the declaration alone pulled the task runtime
  into every program importing `std.time`). Regression cases that use `std.fiber` /
  `std.thread` now carry `@requires parallel-para` (`std_b4_tools`, `std_fiber_blocking`,
  `std_fiber_detach_lifetime`, `std_fiber_handle`, `std_task_local`, `std_thread_handle`,
  `stdlib_error_format`, `task_large_local_array`, `task_stack_overflow_big_frame`,
  `task_stack_overflow_recursion`).
- **Test de-flake**: `std_fiber_detach_lifetime` sleeps 100 ms before `main` returns; the
  debug-allocator exit leak check raced with detached task/thread teardown still running
  (observed on Linux, also 24/60 without the change at `cc1ab855`).
- Tests: unit `gate_lock_depth_is_tracked_in_release_builds`,
  `gate_lock_blocks_safepoint_preemption`,
  `blocking_pool_grows_when_queued_jobs_exceed_idle_workers`,
  `blocking_jobs_start_with_cleared_task_local`,
  `detached_thread_releases_boundary_exception_before_exit`,
  `detached_thread_releases_boundary_exception_after_finish`,
  `target.task_runtime_support_is_x86_64_windows_or_linux_only`,
  `codegen.task_safepoints_only_on_task_runtime_targets`.
  Windows unit 705/705, CTest 348/348; Linux (WSL2) unit 703/703, CTest 349/349.
- Performance/size: x86_64 codegen is unchanged (safepoint emission identical when the
  task runtime is supported); non-x86_64/macOS output drops the safepoint calls and no
  longer requires the task runtime. `lock{}` enter/exit adds one TLS-relative lock_depth
  increment/decrement in release, and the blocking pool compares a counter. No L1
  benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 927 — 2026-12-26

Linux (WSL2) validation of the concurrency runtime; fix static-TLS inflation from the
Linux alternate signal stack.

- Linux build (WSL2 Ubuntu 26.04, gcc 15.2, LLVM 18.1.8) of the compiler + runtime:
  unit 695/695 and full CTest 349/349 pass, including the epoll + eventfd reactor tests
  (`reactor_wait_wakes_on_completion`, `reactor_wait_times_out`,
  `reactor_wait_only_wakes_matching_key`) and the futex wait paths.
- Fix: `runtime/task/muc_task.c` declared the Linux alternate signal stack as
  `static _Thread_local char g_sig_alt_stack[64 * 1024]`, inflating the executable's
  static TLS block to 64 KiB so every pthread (carrier / std.thread root) carried 64 KiB
  of TLS and `pthread_create` with a 64 KiB stack failed with EINVAL. The stack is now
  heap-allocated (malloc) and TLS only keeps the pointer.
- Windows: unit 697/697, CTest 348/348 still pass.

#### build 926 — 2026-12-26

Concurrency review fixes (decision 173): finish-word wake lock order, result-slot
lifetime on detach/drop, blocking/thread join cleanup.

- **Runtime (`muc_task.c`)**: `after_task_switch` publishes the finish word and calls
  `wake32_locked` while holding only `wait_lock`, then takes the scheduler lock for
  `carrier_after_task_locked` (the old order held the scheduler lock while `wake32_locked`
  nested `timer_lock` and re-locked the scheduler lock: lock-order inversion and
  self-deadlock on POSIX). Blocking worker completion stores `finished` and reads
  `detached` under the scheduler lock, then wakes with `muc_rt_wake32` after unlocking.
  `muc_task_blocking_join` breaks on any non-OK wait (a cancelled waiter no longer spins)
  and returns `MUC_TASK_ERR_BUSY`; NULL exception outputs in `muc_task_blocking_join` /
  `muc_rt_thread_join` release the boundary exception record; untracked blocking jobs
  release the worker root boundary exception instead of leaking it to the next job;
  `reactor_shutdown` tears down under `wait_lock`.
- **Stdlib**: new `__FiberSlot<T>` shared result cell (`std.fiber`) held by both the
  `Fiber<T>`/`Thread<T>` handle object and the spawned body closure, so detach/drop no
  longer frees the result slot while the task may still write it; the last reference
  destroys a constructed result and frees the storage. `spawn`/`blocking`/`thread.spawn`
  wrap the body to store the value into the cell (wrapper channel is a trivial `int`).
  `Condvar::wait_timeout` re-checks the wake sequence even for `timeout <= 0`.
- **Tests**: regression `std_fiber_detach_lifetime` (detach/drop/blocking/thread result
  destroyed once); unit tests `blocking_join_in_canceled_task_returns_busy`,
  `blocking_join_null_exception_out_releases_boundary_exception`,
  `blocking_worker_releases_untracked_job_exception`,
  `thread_join_null_outputs_releases_boundary_exception` (unit 697/697, full Windows CTest
  348/348); scratch C stress harness (7 scenarios) passed.
- **Known**: `blocking_submit` worker-creation failure interleaving can orphan queued jobs
  (recorded in `discuss/2026-12-26-concurrency-review.md`).

#### build 925 — 2026-12-26

Stage A6 follow-up: Windows overlapped I/O submission adapter (decision 172).

- `MucIoCompletion { bytes; error; overlapped }` and
  `muc_rt_io_wait_ex(key, timeout_ns, out)` (zeroes `*out` on entry, fills details only on
  MUC_WAIT_OK); `muc_rt_io_wait` is now a wrapper passing NULL.
- Windows reactor: an overlapped completion that fails (GetQueuedCompletionStatus returns
  FALSE with GetLastError set, e.g. ERROR_OPERATION_ABORTED after CancelIoEx) still
  carries the key and OVERLAPPED pointer and is delivered to the key's waiters with the
  error instead of being dropped; `overlapped == NULL` distinguishes runtime-posted
  packets and dequeue failures.
- New Windows submission adapter: `muc_rt_io_register_handle(handle, key)` associates a
  file/socket/pipe handle with the runtime IOCP under completion key `key`
  (CreateIoCompletionPort); `muc_rt_io_submit(key, overlapped, bytes)` posts a completion
  packet carrying the OVERLAPPED pointer and byte count (PostQueuedCompletionStatus). On
  Linux both return MUC_TASK_ERR_INVALID_ARGUMENT.
- Tests: `reactor_submit_delivers_overlapped_details`,
  `reactor_overlapped_file_io_wakes_waiter_with_details` (temp FILE_FLAG_OVERLAPPED file
  write + read back), `reactor_cancelled_overlapped_reports_aborted_error`
  (ConnectNamedPipe pending + CancelIoEx -> ERROR_OPERATION_ABORTED),
  `reactor_wait_ex_times_out_with_zeroed_details`,
  `reactor_submit_api_validates_arguments` (unit 693/693, full Windows CTest 348/348).
- Known: Linux epoll path still not exercised on this machine; Linux has no overlapped
  submission (uses muc_rt_io_watch_fd / muc_rt_io_complete).

#### build 924 — 2026-12-26

Stage A4: split the single runtime lock into wait_lock / timer_lock / scheduler lock
(decision 171).

- `g_runtime.lock` stays the scheduler lock (ready queues, carrier sleep/idle state, task
  state, counters, task-side sync wait lists). New `g_runtime.wait_lock` protects the
  address wait table, wait-node/link state and the reactor wait lists; new
  `g_runtime.timer_lock` protects the deadline timer queue. Fixed acquisition order:
  `wait_lock -> timer_lock -> lock` (never in reverse).
- `wait_words` registers links, arms the timer and parks the task under the full chain;
  `wait_node_complete_locked` requires wait_lock and takes timer_lock / the scheduler lock
  nested; `timer_advance()` takes its own locks and carrier loops call it (and
  `timer_next_deadline()`) outside the scheduler lock.
- `after_task_switch()`: the trampoline stores `state = DONE` with a release store, the
  carrier reads it with an acquire load and takes wait_lock before the scheduler lock for
  finished tasks (finish-word wake); blocking job completion and thread-root finish
  handling updated (a thread-root finish word has no waiters and is no longer woken).
- Reactor state (`g_reactor.waiters`, pending queue, started/shutdown) moves to wait_lock.
- Tests: unit 688/688 (5 consecutive runs), full Windows CTest 348/348; behaviour
  otherwise unchanged.
- Not done: per-bucket wait-table locking (wait_lock is still a single lock).

#### build 923 — 2026-12-26

Stage B6: task-local context slot exposed through `std.fiber` (decision 170).

- **Stdlib `std.fiber`**: `task_local() -> byte*`, `set_task_local(byte*)` and the
  `nocopy` movable RAII `TaskLocalScope` (restores the previous value on destruction,
  including exception unwinding; moves transfer the restore duty) over the runtime's
  per-context task-local slot.
- **Runtime**: writes made before lazy runtime initialization are kept in a pre-init slot
  and migrated to the main root task's slot on init (previously dropped silently);
  `muc_task.h` slot comment updated.
- **Semantics**: every execution context (`spawn` fiber, `blocking` job, `std.thread`
  root, main root) owns its slot; a spawned task starts null (no inheritance); the value
  follows the task across carrier migration; the slot holds a borrowed pointer (no
  ownership, no destructor at task completion).
- **Tests**: regression `std_task_local` (fiber/blocking/thread isolation, nested scopes,
  exception unwinding, pre-init main value); unit test
  `local_slot_writes_before_init_migrate_to_main_root` (unit 688/688, full Windows CTest
  348/348).

#### build 922 — 2026-12-26

Stage B4: fiber pattern tools, channel select/timeout and condvar wait_timeout (decision 169).

- **Runtime**: `MucTask.finish_word` (0 running, 1 finished) stored at completion and woken
  through a new lock-held `wake32_locked` helper (shared with `muc_rt_wake32`);
  `muc_task_finish_word` / `muc_task_blocking_finish_word` accessors; blocking worker
  completion wakes waiters on `job->finished` and `muc_task_blocking_join` waits without
  the 50 ms poll loop.
- **Stdlib `std.fiber`**: `join_all<T>(Fiber<T>[]) -> Result<T[], JoinError>` returns the
  results in order; `race<T>(Fiber<T>[]) -> Result<T, JoinError>`; `timeout<T>(Fiber<T>,
  Duration) -> Result<Option<T>, JoinError>`; `parallel_map<A, R>(A[], delegate (A) => R)
  -> Result<R[], JoinError>`; internal `Fiber<T>::__finish_word()`.
- **Stdlib `std.channel`**: `Channel::receive_timeout(Duration) -> Result<T,
  TryReceiveError>`; `Selected<T>`, `SelectOutcome<T>`, `select` / `select_timeout` over
  channel arrays (wait_many on each channel's receive wake sequence word);
  `Channel::__receive_word()` and `Condvar::__wake_address()` internal bridges.
- **Stdlib `std.sync`**: `Condvar::wait_timeout(ref MutexGuard<T>, Duration) -> bool`
  (same release/reacquire contract as `wait`, restores the guard in place).
- **Tests**: regression `std_b4_tools` (join_all, race, timeout ok/expired, parallel_map,
  condvar wait_timeout, receive_timeout, select, select closed, select timeout);
  `std_fiber_blocking` gained blocking timeout cases; unit tests
  `finish_word_becomes_one_at_completion` and `blocking_job_finish_word_wakes_waiter`
  (unit 687/687, full Windows CTest 348/348).
- **Known**: cancellation surfaces as `InvalidOperationException` in B4 waits; `select`
  reports a closed channel on every call (callers must remove it from the set); race
  cancels and detaches the losing fibers.

#### build 921 — 2026-12-26

Stage B3: `std.fiber.blocking<T>` on the runtime blocking offload pool (decision 168).

- **Runtime**: blocking job handles: `muc_task_blocking_spawn_handle` (opaque job handle),
  `muc_task_blocking_join` (polls `finished` with a bounded wait32; transfers the boundary
  exception via `MucTaskException`), `muc_task_blocking_is_finished`,
  `muc_task_blocking_detach`; worker moves the worker-root boundary exception into the job
  outcome and frees detached jobs under the runtime lock; `muc_task_blocking_spawn` now
  shares `blocking_submit`.
- **Compiler**: new builtin `__fiber_blocking_spawn_raw<T>(delegate () => T body, T*
  result)` (`BuiltinKind::FiberBlockingSpawnRaw`, std.fiber only);
  `HirThreadSpawn`/`mir::ThreadSpawnStmt` gain a `blocking` flag routing codegen to
  `muc_task_blocking_spawn_handle`.
- **Stdlib (`libs/std/fiber.mu`)**: `Fiber<T>` gains a `__kind` (task handle vs blocking
  job handle) branch in join/is_finished/cancel/detach/destructor; `blocking<T>(delegate
  () => T body) -> Fiber<T>`.
- **Tests**: added regression `std_fiber_blocking` (value, boundary exception, cancel
  no-op, detach, drop); unit 685/685; full Windows CTest 348/348.
- **Known**: blocking jobs are not cancellable; `join` polls completion with a 50 ms
  bounded wait32.

#### build 920 — 2026-12-26

`std.thread.Thread<T>` becomes a class alias handle with `ThreadOptions` (decision 168,
stage B2).

- **Runtime (`runtime/task/muc_task.{h,c}`)**: `MucOsThread` gains
  `detached`/`os_thread_id`/`name`/`stack_size`; `muc_rt_thread_set_spawn_options(name,
  name_len, stack_size)` stores per-thread pending options consumed by the next
  `muc_rt_thread_spawn`; name applied with `SetThreadDescription` (dynamic lookup) /
  `prctl(PR_SET_NAME)`, stack size passed to `CreateThread`/`pthread_attr_setstacksize`;
  added `muc_rt_thread_detach` (thread self-frees at exit or detach frees when already
  finished) and `muc_rt_thread_id_of`.
- **Stdlib (`libs/std/thread.mu`)**: `Thread<T>` is now a `class` alias handle whose last
  alias release detaches when unjoined; added `detach()`, `id()`, `name()`,
  `ThreadOptions{name, stack_size}` and `spawn<T>(options, body)`; `is_finished`/`join`
  unchanged in shape.
- **Tests**: added regression `std_thread_handle`; removed `thread_join_retry` (raw
  `Thread<int>*` alias invalid for a class handle) and added C++ unit
  `thread_self_join_rejected_and_handle_stays_usable` (unit 685/685; full Windows CTest
  348/348).
- **Known**: `muc_rt_thread_set_spawn_options` is consumed by the next thread spawn on the
  same OS thread; `Thread<T>::id()` returns 0 until the spawned thread has started.

#### build 919 — 2026-12-26

`__fiber_spawn_raw<T>` builtin and the `std.fiber.Fiber<T>` class handle (decision 168,
stage B1).

- **Compiler**: new builtin `__fiber_spawn_raw<T>(delegate () => T body, T* result)`
  (`BuiltinKind::FiberSpawnRaw`, allowed only inside `std.fiber`; mirrors
  `__thread_spawn_raw` and emits the existing single-task `HirTaskSpawn` statement);
  wired through `builtins.cpp`, `expr_call.cpp`, `stmt.cpp`, `functions.cpp`.
- **Stdlib (`libs/std/fiber.mu`)**: `class Fiber<T>` alias handle with `join()` ->
  `Result<T, JoinError>` (one-shot; second join or join after detach throws
  `InvalidOperationException`), `cancel()`, `detach()`, `is_finished()`, destructor =
  cancel + detach when the last alias is released; `spawn<T>(delegate () => T body) ->
  Fiber<T>`; `__FiberTaskException` + externs for
  `muc_task_join`/`muc_task_cancel`/`muc_task_is_finished`/`muc_task_detach`.
  Programs importing both `std.fiber` and `std.thread` must qualify `std.thread.spawn`.
- **Tests**: added regression `std_fiber_handle`; existing tests/bench that import both
  units qualify `std.thread.spawn`.
- **Verification**: unit 684/684; full Windows CTest 348/348.
- **Known**: `Fiber<Void>`/void-result spawn is not accepted yet (`__fiber_spawn_raw`
  requires a non-void result type); cancellation is observed at wait points as
  `MUC_WAIT_CANCELED`.

#### build 918 — 2026-12-26

Runtime task-handle support for `Fiber<T>` (decision 168, stage B1 slice 1): cancel,
completion query and detached self-release.

- **Runtime (`runtime/task/muc_task.{h,c}`)**: `MucTask.cancel_flag`/`detached`;
  `muc_task_cancel` stores the cancel flag (Release) and `muc_rt_wake32`s it; `wait_words`
  registers an extra cancel link on the current carrier task's own cancel flag so those
  waits wake with `MUC_WAIT_CANCELED`; added `muc_task_is_finished` and `muc_task_detach`
  (frees immediately when already finished, otherwise `carrier_after_task_locked` hands
  the record back and the carrier disposes stack/exception payload/live count outside the
  lock through `dispose_detached_task`).
- **Tests**: added `cancel_wakes_wait_with_canceled` and
  `detached_task_frees_itself_before_shutdown` (unit 684/684; full Windows CTest 348/348).
- **Not done**: compiler `__fiber_spawn_raw<T>` builtin and the `std.fiber.Fiber<T>`
  class library (next slice).

#### build 917 — 2026-12-26

Stage B naming sweep (decision 168): `std.task` -> `std.fiber`, `FiberGroup`, `Thread<T>`,
`JoinError` moved to `std.fiber`.

- **Stdlib**: renamed `libs/std/task.mu` to `libs/std/fiber.mu`; `TaskGroup` ->
  `FiberGroup`, `TaskGroupError` -> `FiberGroupError`, `TaskLimitException` ->
  `FiberLimitException`; `std.thread.JoinHandle<T>` -> `std.thread.Thread<T>`; `JoinError`
  moved from `std.thread` to `std.fiber` (`std.thread` uses `std.fiber`).
- **Compiler**: `std.task`/`TaskGroup` special cases updated in `hir/builder/expr_call.cpp`,
  `hir/builder/functions.cpp` (unit + path suffix), `hir/builder/traits.cpp` (capability
  overrides), `main.cpp` (lazy unit list); `std.thread` capability override now matches
  `Thread`.
- **Tests/docs**: regression `.mu` files and `bench/concurrency_bench.mu` migrated; spec
  text updated for the renamed identifiers.
- **Verification**: Windows full CTest 348/348 (unit 682/682; regression 1632/1632 in both
  modes).

#### build 916 — 2026-12-26

Futex / WaitOnAddress waiting for OS-thread waiters (decision 167, stage A4 remainder).

- **Runtime (`runtime/task/muc_task.c`)**: `MucWaitNode` loses its per-waiter condition
  variable and gains a 32-bit `futex_word`. `wait_node_complete_locked` bumps the word and
  wakes via `WakeByAddressAll` (Windows, resolved dynamically from kernel32 through
  `GetProcAddress`; `_WIN32_WINNT` raised to 0x0602; no extra import library) or
  `FUTEX_WAKE_PRIVATE` (Linux). `wait_words` and `muc_rt_io_wait` OS-thread paths wait with
  `WaitOnAddress` / `FUTEX_WAIT_PRIVATE` and relock to re-check; the `Sleep(1)` fallback
  covers pre-Win8 systems without WaitOnAddress. Removes the per-wait
  `cond_init`/`cond_destroy` calls.
- **Verification**: unit 682/682; full Windows CTest 348/348; no compiler warnings.
- **Not done**: splitting the scheduler lock (scheduler queue / wait table / timer locks).

#### build 915 — 2026-12-26

I/O reactor core (decision 167, stage A6 core): completion reactor thread unified with the
wait-node/timer machinery.

- **Runtime (`runtime/task/muc_task.{h,c}`)**: added the reactor (`MucReactor` + reactor
  thread; Windows IOCP completion port, Linux epoll loop with eventfd wake-up and a
  pending-key queue) and `muc_rt_io_wait(key, timeout_ns)` / `muc_rt_io_complete(key)`.
  Waiters register on the reactor waiter list (protected by the runtime lock) and are
  resumed via `wait_node_complete_locked`, sharing the deadline timer queue with
  wait32/wait_many (`MUC_WAIT_TIMEOUT` on expiry). Completions wake every waiter of the
  same key; key 0 or a reactor start failure returns `MUC_WAIT_INVALID`. Added Linux
  `muc_rt_io_watch_fd(fd, key)` (EPOLLIN | EPOLLONESHOT, 32-bit key; returns
  `MUC_TASK_ERR_INVALID_ARGUMENT` on Windows). `muc_task_runtime_shutdown` calls
  `reactor_shutdown()` after the blocking pool shutdown.
- **Tests**: added `reactor_io_wait_validates_arguments`, `reactor_wait_wakes_on_completion`,
  `reactor_wait_times_out`, `reactor_wait_only_wakes_matching_key` (unit 682/682; full
  Windows CTest 348/348).
- **Known**: Windows overlapped I/O submission (IOCP association) lands with std.net;
  completions are delivered through `muc_rt_io_complete` for now. Linux epoll path is not
  exercised on the Windows host.

#### build 914 — 2026-12-26

Blocking offload pool (decision 167, stage A5).

- **Runtime (`runtime/task/muc_task.{h,c}`)**: new `MucBlockingEntry` /
  `muc_task_blocking_spawn(entry, argument, release)`. Jobs run on a runtime-owned pool of
  OS threads (each created through `muc_rt_thread_spawn`, hosting its own root task). The
  pool grows on demand up to 64 threads by default (`MUC_BLOCKING_THREADS` overrides,
  1..1024), keeps its own mutex/cond and intrusive job queue, never runs user code under
  the scheduler lock, and calls `release(argument)` once after `entry` returns.
  `muc_task_runtime_shutdown` stops the pool first (joins workers, releases queued jobs);
  submissions during shutdown return `MUC_TASK_ERR_BUSY`.
- **Tests**: added `blocking_pool_runs_job_off_carrier` and
  `blocking_pool_grows_for_parallel_jobs` (unit 678/678; full Windows CTest 348/348).

#### build 913 — 2026-12-26

Targeted carrier wake-ups and carrier-scaled wait-table buckets (decision 167, stage A4).

- **Runtime (`runtime/task/muc_task.c`)**: removed the global `work_cond` broadcast. Each
  carrier owns a condition variable and an intrusive `idle_carriers` list; enqueueing a
  task signals exactly one idle carrier. Root-task readiness wakes carrier 0 specifically;
  shutdown and init failure wake all carriers. Wait-table bucket count is chosen at init
  as next power of two >= carriers * 4 (clamped to 64..1024) with arrays moved into
  `MucRuntime`. Thread-root `join` now blocks on `task->waiters` via
  `block_current_locked`; `run_main_until_done` polls carrier 0's condition variable with
  a 1 ms deadline.
- **Verification**: unit 676/676; full Windows CTest 348/348.
- **L1 data** (build 912 vs 913 back-to-back on the same host, `concurrency_bench`):
  `channel_spsc` 618-623 -> 153-157 ms; `task_spawn_join` 60.1-60.6 -> 14.6-19.5 ms;
  `mutex_contended_4` 866-887 -> 556-586 ms (host load was high during both runs; compare
  relative numbers only).

#### build 912 — 2026-12-26

Cooperative safepoint preemption (decision 167, stage A3): entry/loop-backedge polling, time
slices and spin-lock preemption disable.

- **Runtime (`runtime/task/muc_task.c`)**: `muc_task_stack_check` now also runs the
  preemption poll; `MucTask.slice_start_ns`/`poll_ticks`, `MucRuntime.preempt_quantum_ns`
  (default 10 ms, `MUC_PREEMPT=off/0/false` disables). When the slice expires and
  `lock_depth == 0`, the task is marked READY and switched back to the carrier scheduler
  (enqueued at the tail); dispatch resets slice state. Thread-root tasks and contexts
  without a carrier are not preempted.
- **Stdlib (`libs/std/sync.mu`)**: `SpinLock::lock`/`try_lock` call
  `muc_task_lock_enter`; `SpinLockGuard` release calls `muc_task_lock_leave`, bringing spin
  locks into `lock_depth` (no preemption while held; debug builds abort on yield in a lock
  section).
- **Compiler (`src/codegen/codegen_function.cpp`)**: blocks reachable from entry through
  terminators are computed; edges from reachable blocks to targets with an index <= source
  index mark loop headers (unreachable landingpad/cleanup blocks excluded). Loop headers
  bump a per-invocation i64 alloca counter (mem2reg -> register phi) and call
  `muc_task_stack_check` every 64 backedges; function entries still call it once.
- **Tests**: added `preemption_yields_cpu_bound_task_to_others` (unit 676/676; full Windows
  CTest 348/348).
- **L1 data**: `atomic_fetch_add` 69.5 ms (baseline 70.85 ms; non-volatile counter promotes
  to a register); `spinlock_uncontended` 38.3 -> 54.7 ms (two runtime calls per
  lock/unlock pair).
- **Known**: `--preempt=off` is exposed as the runtime env var `MUC_PREEMPT=off` (no CLI
  plumbing); polling-free C loops are not preemptible.

#### build 911 — 2026-12-26

Stack pool and demand commit for task stacks (decision 167, stage A2).

- **Runtime (`runtime/task/muc_task.c`)**: `MucStack` gains `commit_low`/`pool_class`.
  Stacks keep the full reserved virtual range but commit only the top
  `MUC_STACK_INITIAL_COMMIT_BYTES` (64 KiB); `muc_task_stack_check` commits the next
  `MUC_STACK_GROW_CHUNK_BYTES` chunk while the stack pointer is within 32 KiB of the
  committed low. The Windows VEH commits the faulting page for access violations in the
  reserved-but-uncommitted range when exception dispatch has a page of headroom; Linux
  installs a per-thread alternate stack and SIGSEGV handler that commits uncommitted
  fiber stack pages with `mprotect`. Per-carrier caches hold up to 8 freed stacks of
  each power-of-two size class (16 KiB..1 MiB); `stack_destroy` handles dispatch and
  init-failure paths; shutdown clears pools before releasing the carrier array.
- **Tests**: added `demand_commit_grows_stack_beyond_initial_chunk` and
  `stack_pool_reuses_freed_stacks` (unit 675/675; full Windows CTest 348/348).
- **L1 data**: `task_runtime_bench` 20000 tasks / 256 KiB stacks `commit_per_task_kb`
  256.87 -> 64.90 KB; sequential spawn+join (single carrier, 20k ops, 256 KiB) 4.7 us/op
  -> 0.6 us/op.
- **Known**: C/FFI frames have no entry stack-check hook (fault path only; on Windows an
  access violation with the stack pointer already inside the uncommitted page cannot be
  dispatched); Linux handler is not exercised on the Windows host.

#### build 910 — 2026-12-26

Wait-primitive v2, runtime part (decision 167, stage A1): timed waits, cancellation and
`wait_many`, plus task-aware `std.time.sleep`.

- **Runtime (`runtime/task/muc_task.{h,c}`)**: `muc_rt_wait32` accepts `timeout_ns >= 0`
  (relative nanoseconds; 0 checks once and returns `MUC_WAIT_TIMEOUT`); `MUC_WAIT_INVALID`
  is reserved for null/misaligned arguments. The wait table registers one link per waited
  word on a stack-local waiter node: added `MucWaitWord`,
  `muc_rt_wait_many(words, count, timeout_ns, cancel_word, out_index)` and
  `MUC_WAIT_CANCELED` (a non-zero `cancel_word` observed with acquire loads; cancelers
  store non-zero then call `muc_rt_wake32(cancel_word, -1)`). Deadline timers live on the
  waiter stack in an ordered runtime timer queue; carriers advance expired timers at
  scheduling points and bound their idle condition wait by the nearest deadline
  (OS-thread waiters use a timed condition wait directly). Added `muc_task_sleep_ns`
  (carrier tasks park until the deadline; `std.thread` roots and plain OS threads sleep
  the OS thread). Without preemption (stage A3) a CPU-bound task still delays timers on
  its carrier.
- **Standard library (`libs/std/time.mu`)**: `sleep` calls `muc_task_sleep_ns` in parallel
  builds (`#if is_single_threaded` keeps `platform_sleep`).
- **Tests**: updated `wait32_validates_arguments_and_rechecks_value`; added
  `wait32_timeout_parks_task_and_returns_timeout`, `sleep_parks_task_and_other_tasks_run`,
  `wait_many_returns_woken_word_index`, `wait_many_cancel_word_wakes_with_canceled`.
- **Verification**: Windows full CTest 348/348 (unit 673/673; regression 1632/1632 in both
  unwind and pending modes).
- **Performance/size**: no L1 benchmark or linked-size measurement; no faster/smaller
  claim. The wait path adds one bucket link per waited word and a stack timer node for
  timed waits.

#### build 909 — 2026-12-25

Unify value formatting behind `to_string()` (decision 166).

- **Scalars and enum**: all integer types, `char`, `bool`, `float`, `double`, and `String`
  accept direct `.to_string()`; f-string and `std.fmt.to_string` share the existing
  `std.core.string` numeric helpers. Enum default text is now the declared member name
  (first declaration wins for duplicate values; undeclared values fall back to underlying
  decimal). `E.parse(String) -> Option<E>` accepts exact declared names only (case-sensitive,
  no trimming/flags/numeric forms), returns the value for aliases, and returns `None` for
  unknown text. A visible `extend E { String to_string() const ... }` overrides display
  without changing parse syntax; default enum f-strings no longer format as integers (use an
  explicit cast for numeric specifiers). Default formatting and parse lower on demand at
  call sites only: unused enums emit no formatter functions or tables.
- **Variants**: all variants are intrinsically `IFormattable`; default text is
  `Type.Alt` or `Type.Alt(payload..., ...)` with comma-space separators and recursive
  const-ref payload formatting. Payloads must be formattable at the formatting call site;
  an explicit override takes priority and imposes no payload constraint. Generic extension
  targets now support generic variants, so `TrySendError<T>.to_string()` works without
  `T: IFormattable`. Unknown tags format as `<invalid>`. Variant formatting lowers on demand
  as tag branches and allocates no per-type function or runtime table.
- **Arrays and pointers**: fixed/dynamic arrays format as `[a, b, c]`/`[]` using lazy
  helpers generated per concrete array type (nested arrays call helpers; elements format
  const-ref and require `IFormattable`). `void*`/`const void*` format safely as `0x` plus
  lowercase hex or `null`; other `T*` stay unformattable. `char*`/`const char*` format the
  owned `String` content up to the first NUL, with `null` for null and deterministic
  per-ill-formed-byte U+FFFD replacement for invalid UTF-8 (`String.__from_cstr`); callers
  must guarantee a readable non-null pointer. No implicit unsafe syntax requirement is
  imposed on formatting intrinsics.
- **Standard library / docs**: enum and variant Errors now provide explicit `to_string()`
  extension overrides (`DateTimeParseError`, `LocalDatetimeError`, `TryReceiveError`,
  generic `TrySendError<T>`); retained `describe` entry points delegate to `to_string()`,
  preserving the build 908 text. Updated lib_spec format/errors/style/datetime/timezone/sync
  API, lang_spec 00/03/13/interactions, implementation status, and the value-formatting
  design note.
- **Tests**: added `value_to_string_basic`, `value_to_string_enum`,
  `value_to_string_variant`, `value_to_string_array`, `value_to_string_pointer` and
  negative diagnostics for non-formattable variant payloads, array elements, and non-void
  pointers; migrated enum f-string expectations and extended `stdlib_error_format`.
- **Verification**: Windows clean rebuild (`--clean-first`) succeeded with zero warnings;
  full Windows CTest 348/348 (669/669 unit tests; regression 1625/1625 in both unwind and
  pending modes). WSL Linux full CTest 349/349 (670/670 unit tests; both regression modes).
  Targeted ASan runs passed for all new formatting cases and migrated enum/error cases
  (the pre-existing `directive.cpp` signed-overflow UBSan report in
  `enum_underlying_long_next` is unrelated and remains outside this change).
- **Performance/size**: no faster/smaller claim and no linked-size measurement. Unused
  enum/variant/array types emit no default formatting functions or tables; used enum and
  variant formatting is inlined at call sites, while used arrays emit one helper per
  concrete array type. Pointer/array formatting only runs when called.

#### build 908 — 2026-12-25

Finish the standard-library Error value style and inspection audit (decision 165).

- **Value-error shapes**: public `std` Result-error structs are now immutable
  `const struct` with `const` fields. `DateTimeParseError` is
  `variant { Syntax isize; Range isize; }` (payload is a byte offset);
  `LocalDatetimeError` is `variant { Nonexistent; Ambiguous Timestamp, Timestamp; }`.
  Removed `DateTimeParseErrorKind`, `LocalDatetimeErrorKind`, and the previous
  `kind`/`Option` field combinations; `TrySendError<T>` stays a variant and
  `TryReceiveError` stays an enum. `TimeZoneError` is renamed to
  `TimeZoneParseError`; position fields are `byte_offset` (Utf8/Locale) and
  `unit_index` (Utf16/Utf32). `SendError<T>.value` and every error data field
  remain readable but cannot be assigned after construction.
- **Canonical text**: every public `*Error` now provides deterministic, locale-independent
  `describe()` text derived from typed fields/branches. Struct/class errors (including
  `TaskGroupError`/`JoinError`) implement `IFormattable` with `to_string()` returning
  `describe()`. Non-generic variants expose `describe()` through a public extension;
  enums and generic variants expose a public free `describe(...)` function. No message
  field, field reflection, or error-to-String identity was introduced.
- **Aggregate inspection**: `TaskGroupError` exposes `length()`, `is_empty()`,
  `exception_type_name(index)` (out-of-range throws `IndexException`), `describe()`, and
  `to_string()`; `JoinError` exposes `has_exception()`, `exception_type_name()`,
  `describe()`, and `to_string()`. Both remain non-thrown `Result` error classes owning
  their exception records. 0.1 exposes dynamic type names and counts only; payload and
  original message inspection/full-list access remain out of scope.
- **Runtime/compiler**: added `muc_rt_descriptor_name` and
  `muc_rt_descriptor_name_len` to the always-linked task runtime (also usable from
  pending/none builds) and bumped `MUC_RUNTIME_VERSION` to 6. Fixed LLVM raw storage for
  unions/variants to retain Mulan alignment (`[N x i32]` etc. instead of an align-1 byte
  array), preventing nested variant payload mis-offsets during aggregate copies/returns;
  added `variant_nested_alignment`. Pending EH lowering now also emits the compiler
  descriptor type and resolves catch tags to static descriptors at task boundaries;
  pending task-exception rethrow restores the numeric tag from descriptor field 5. This
  fixes pending-mode aggregate Error type inspection and preserves para/task/thread
  exception propagation; `regression_pending` covers both.
- **Tests/docs**: migrated DateTime pattern/parse, timezone, locale, UTF, and channel
  regressions to the new variant/field names; added `stdlib_error_format`,
  `variant_nested_alignment`, and negative `error_field_immutable`; extended
  `std_task_core`/`std_thread_core` with real exception type-name and description checks.
  Updated lib_spec errors/style/format/datetime/timezone/locale/string/unicode/sync API,
  runtime ABI/implementation status, and added decision 165.
- **Verification**: Windows clean build (`--clean-first`) succeeded with zero warnings;
  full Windows CTest 348/348, unit 669/669, regression 1617/1617 in both unwind and
  pending modes. WSL Linux build and full CTest 349/349 (unit 670/670; regression
  1617/1617 in both modes). Conformance check passed; targeted ASan checks for the
  changed/migrated Error tests passed (the full ASan suite is not claimed; existing
  unrelated stack-probe/enum-overflow cases remain outside this change).
- **Performance/size**: no faster/smaller claim. Error values keep their logical payloads
  and layout sizes; union/variant raw LLVM types keep the same byte size and only regain
  their required alignment; descriptor-name queries are read-only and used by Error
  inspection/formatting, not by hot arithmetic paths.

#### build 907 — 2026-12-25

Unify exception handling under a single `Exception` root (decision 164).

- **Language/compiler**: removed the built-in `Error` exception root interface; `Exception`
  is now the sole throwable root and `Error` is left to the conventional `Result<T, E>`
  value-error type names. Throwable classes remain immutable `const class` values and may
  implement `Exception`, an optional subinterface (such as a library's `AppException`),
  and any other interfaces. Throw/catch validation, export/C boundary checks, task/para/
  unit-init synthetic catches, exhaustive-catch move analysis, and codegen descriptor
  generation now use only `Exception`; the obsolete `E_THROWABLE_BOTH_ROOTS` diagnostic
  was removed. Descriptor flags no longer emit `ERROR` (ABI version 5; bit 1 retired).
  `WeakExpiredException` is not exposed as a built-in name; the internal weak-upgrade
  sentinel is not user-accessible.
- **Built-in and standard-library names**: renamed thrown types to `IndexException`,
  `KeyException`, `NullReferenceException`, `TypeCastException`, `BorrowConflictException`,
  `InvalidOperationException`, `ArithmeticException`, `OutOfMemoryException`,
  `ThreadStartException`, `AssertionException` (`std.debug`), `DateTimeException`
  (`std.datetime`), `RandomException` (`std.random`), and `TaskLimitException` (`std.task`).
  Standard-library `catch (Error)` clauses were folded into `catch (Exception)` and duplicate
  clauses removed. `TaskGroupError`, `JoinError`, and other `Result` error names keep the
  `*Error` suffix and no longer implement or name the old root.
- **Tests/docs**: migrated exception classes, catches, fixtures, expected messages, and
  affected unit snippets. Added `exception_single_root` (optional application subinterface
  plus `Exception` catching a runtime built-in), `legacy_exception_names_removed` (all
  retired thrown names rejected), and `error_root_removed`; `iface_nested_self` covers a
  user `struct Error` as a Result value type. The `catch_move_ref` fixture now checks that
  `catch (Exception)` is exhaustive while a partial concrete catch still requires
  reinitialization. Authoritative specs/design docs were synced with the decision record.
- **Verification**: Windows clean rebuild at build 907 finished with zero warnings; CTest
  348/348 including unit 668/668 and both regression modes. Linux (WSL) rebuild and CTest
  349/349 passed. Conformance rule-map check passes. The ASan/UBSan build passed the new and
  migrated exception cases, `catch_move_ref` CLI checks, and the targeted exception
  regressions; the full ASan unit run has one pre-existing stack-address probe failure
  (`task.stack_size_validation_and_bounds`, caused by ASan fake-stack addresses rather than
  exception handling).
- **Performance/size**: no faster/smaller claim. This is a type/name and validation-model
  migration; generated code keeps the same exception object, non-atomic RC, unwinding, and
  task-boundary one-shot transfer. Descriptor flag emission only drops the retired root bit.

#### build 906 — 2026-12-24

Resolve the build-883 issue batch (#560–#575) and restore CI on current main.

- **Memory/lifetime (`#560`, `#561`, `#562`)**: generated non-entry `main` symbol names now
  live in a named `std::string` covering `llvm::Function::Create`; `DirectiveLayoutResolver::Impl`
  stores `TargetInfo` by value, so the unit test's temporary cannot dangle. AddressSanitizer+
  UBSan Linux builds now use a sanitizer-aware generic-instantiation guard of 64 (normal
  builds stay at 256) so recursive generic input reports `E_SEMA_UNSUPPORTED` instead of
  overflowing an 8 MB stack.
- **Calls and generics (`#563`, `#564`, `#567`, `#569`)**: invalid method arity stops
  `resolve_generic_method` before inference indexes parameters; interface static methods
  (including defaults) get the same argument-count diagnostic; duplicate generic type/value
  parameter names are rejected in declaration order; recursive type aliases are detected
  from the visible alias graph at declaration time, reported as `E_RECURSIVE_TYPE_ALIAS`
  (including unused aliases), and no longer cascade into brace-initializer errors.
- **Diagnostics (`#565`, `#566`, `#570`)**: value-taking long options accept both
  `--opt value` and `--opt=value`, unknown options after single-source commands are named,
  and `build --cc=...` is accepted. Match fallback arms use the spelling written (`else` vs
  `_`) and report `E_MATCH_ARM_POSITION`; lambda bodies that reference an uncaptured
  enclosing local report `E_LAMBDA_CAPTURE_MISSING`.
- **Parser progress (`#576`)**: postfix generic-type reparsing (`Type<...>.member`) is
  allowed at most once per postfix expression, so a malformed chain such as
  `n<>e=t<>.n<>.t` terminates with `E_PARSE_UNEXPECTED_TOKEN` instead of looping forever.
- **Runtime semantics (`#571`, `#572`, `#574`)**: a null `dynamic I` cast with `as` returns
  null for class and interface targets; `[weak x]`/`[weak this]` bind a `Weak<T>` value whose
  `.upgrade()` returns `Option<T>` instead of throwing `WeakExpiredError`, and direct weak
  member access is rejected. An `export` function without `noexcept` is accepted when its
  body is a single boundary `try` that catches both `Error` and `Exception`.
- **Already resolved / not reproducible (`#568`, `#573`, `#575`)**: outer-`where` method
  bodies are already skipped by the current constraint guard (the original reproducer's
  remaining error is a genuine copy of move-only `M` in its constructor); the build-902 task
  list join fixed the `para` exception leak; the Vector API contradiction was already
  removed by `Mulan-Agents` commit `99598ef9`. Added regressions for the valid outer-where
  and three-exception cases. New diagnostics are synced in
  `Mulan-Agents:spec/lang_spec/zh/19-conformance.md`.
- **CI**: `std_math_core` compares `cbrt` with the existing float/double tolerance instead
  of exact equality (glibc returns `3.0000000000000004`); the regression runner's per-case
  compile+run budget is 300 s because the large `std_datetime_pattern_edge` case exceeds
  120 s on shared Ubuntu/Windows runners while passing normally. Concurrency/task-runtime
  positive regressions (19 existing/new cases) now declare `@requires parallel-para`, so
  arm64 Linux and arm64 macOS skip them instead of running the unsupported parallel-lowering
  runtime that x86_64 Windows/Linux provides.
- **Verification**: Windows CTest 348/348 (unit 668/668, regression 1612/1612 in unwind and
  pending modes). Linux rebuild passes `std_math_core`, `std_datetime_pattern_edge` (both
  modes), and the new runtime/negative cases. AddressSanitizer+UBSan Linux: private-main
  `muc test` 3/3, resolver lifetime unit case passes, recursive generic check emits the
  diagnostic without sanitizer errors.
- **Performance/size**: no faster/smaller claim. The symbol-name change only affects
  compile-time lifetime; weak captures now store a `Weak<T>` handle and take the standard
  Option-returning upgrade path; dynamic casts add one null branch.

#### build 905 — 2026-12-24

Concurrency audit follow-up: reference-count overflow aborts, join error handling, and
spec clarifications for the remaining low-risk items.

- **Reference-count overflow (`13 S13.2.R00.2/R04.8`, `std.rc`)**: `Arc`/`WeakArc`/`Rc`/`Weak`
  strong and weak increments now check the 32-bit counter and abort through the new
  compiler-emitted runtime hook `muc_rt_rc_overflow` (`muc: reference count overflow`)
  instead of wrapping. `WeakArc::upgrade` now uses the spec order (Relaxed load,
  Acquire/Relaxed CAS) and aborts when the strong count is at its maximum.
- **Join error handling**: `JoinHandle::join` keeps the OS-thread handle and result slot
  when `muc_rt_thread_join` returns non-OK (for example a self-join attempted from the
  thread itself) and throws `InvalidOperationError`, so a later join from the owning
  thread succeeds. Generated task joins (`TaskJoinStmt`/`TaskListJoinStmt`) now abort with
  `muc: task join failed (status N)` when the runtime reports a non-OK status (defensive
  invariant check; normal schedules never take this path).
- **Spec clarifications**: concurrent container `K::hash` is a const pure function computed
  outside the shard lock for shard selection; `equals` and table access stay under the shard
  lock (`concurrent-api.md` §4, `hash-api.md` §2.2; removed the stale "known deviation"
  pointer). `TaskLimitError` remains a reserved `std.task` error type not thrown in 0.1
  (`sync-api.md` §7). Scheduler fairness is not promised (cooperative scheduling) and the
  shared-class `lock{}` no-yield check stays debug-only (`runtime-abi.md` §8.3). Remaining
  0.2 items (pre-main runtime init, attach_thread, task-local, timers, Atomic wait/notify,
  timeouts, TaskGroup exception list) stay out of 0.1 scope per decision 162.
- **Tests**: new `rc_arc_overflow_abort`, `rc_rc_overflow_abort`,
  `rc_weak_arc_overflow_abort`, `rc_weak_overflow_abort`, `rc_upgrade_overflow_abort`,
  `thread_join_retry`. Regression 1600/1600, CTest 344/344, unit 668/668; clean build zero
  warnings. Overflow aborts were also checked under `--eh=none` and `--release`.

#### build 904 — 2026-12-24

`Box<T>` implementation and `std.core.utils` prelude consolidation.

- **Prelude consolidation**: new `libs/std/core/utils.mu` (`std.core.utils`) contains the
  existing `Option`/`Result` helper extensions, `Void`, and the new `Box<T>`. The old
  `libs/std/option.mu` / `libs/std/result.mu` become empty compatibility units;
  `kPreludeUnitNames` is now `std.core.string`, `std.core.fmt`, `std.core.utils`.
  `std.core.utils` explicitly uses `std.mem`; `kPreludeSupportUnitNames` marks `std.mem` as
  a prelude support unit that does not implicitly import the prelude (cycle-free), and
  `std.mem` bodies are built lazily.
- **Box<T>**: pure library `nocopy struct Box<T> where T: is_value(T) | is_reference(T)`
  with a single `T*` slot, no RC, live non-empty, move-only. API:
  `Box(T value) where T: movable(T)`, move constructor/assignment, destructor,
  `value() const -> const ref T`, `with<R>(delegate (ref T) => R)`, `borrow() -> ref T`,
  `unsafe get() -> T*`, `into_inner() move -> T where T: movable(T)`. Storage uses
  `std.mem` `alloc_object`/`free_object`/`construct_at`/`destroy_at`; OOM raises
  `OutOfMemoryError`; `Box<ZST>` does not allocate; recursive `Box<Node>` /
  `Option<Box<Node>>` layouts work; no `Copy`, default constructor, `replace`/`take`, or
  `Option<Box<T>>` niche in 0.1.
- **Capabilities**: `traits.cpp` recognizes `std.core.utils.Box`:
  `sendable(Box<T>) ⇔ sendable(T)`, `shareable(Box<T>) ⇔ shareable(T)`. Guard-escape
  detection treats `Box<Guard>` as carrying a guard (rejecting local-root escape), while
  `Box<Rc<T>>` is rejected across task/thread captures. `Box<dynamic I>` works.
- **Name resolution for prelude generics**: local declarations shadow prelude/imported
  same-name types; explicit imports shadow the prelude; directive `sizeof` imported-generic
  resolution follows the same non-prelude-over-prelude rule. New
  `src/hir/builder/generic_shadow.cpp` centralizes generic candidate filtering; declaration
  duplicate checks are unit-local for generic overload groups. Existing user `Box` types in
  the regression corpus continue to resolve locally.
- **Tests**: new `box_core` (value/with/borrow/get/into_inner/move assign/ZST/nested/
  recursive/Option<Box> destructor counts), `box_capabilities` (Arc<Box>, Arc<Mutex<Box>>,
  TaskGroup move capture), and negatives `box_copy_rejected`,
  `box_rc_capture_not_sendable`, `box_guard_escape`; new CTest `cli_check_prelude_utils`.
- **Verification**: regression 1594/1594, CTest 344/344, unit 668/668; clean build zero
  warnings.
- **Known limits**: no default `Box<T>()`/in-place delegate constructor (support for
  `nocopy nomove` payloads remains open); `Option<Box<T>>` has no niche optimization;
  existing remaining audit items (Arc/Rc counter overflow, concurrent hash outside shard
  lock, TaskLimitError/join status, runtime lazy init/timers/task-local/attach thread)
  remain unchanged.

#### build 903 — 2026-12-24

Concurrency follow-up: guard root binding/escape enforcement and move-only capture.

- **Guard root binding/escape (`16 S16.1.R07`, `sync-api` §2.1/§4)**:
  - New `src/hir/builder/guard.cpp`: tracks `std.sync` guard locals
    (`MutexGuard`/`SpinLockGuard`/`RwLockReadGuard`/`RwLockWriteGuard`, plus
    `Option`/`Result` wrappers that carry a guard) to their root local through method
    receivers (including borrowed views such as `a.value().lock()` and implicit `this`
    methods), guard helpers returning from a `ref` parameter/`this`, `move` transfers,
    `Option::unwrap`/`Condvar::wait`, and `Option` guard state (`None` placeholders).
  - While a guard is live, its root cannot be moved, reassigned/modified, or mutably
    borrowed (`E_SYNC_GUARD_ESCAPE`); method calls such as `try_lock()` remain allowed
    and `move` transfers the guard binding to the destination.
  - Rejects returning a guard rooted in a function-local, rebinding a guard variable to a
    different root, and storing guards in fields, arrays, variant payloads, or lambda
    captures; `Option<MutexGuard>`/`Option<SpinLockGuard>`/etc. remain supported and keep
    their root. Guard parameters/match bindings stay opaque and can be forwarded
    (`Option::unwrap` etc.).
  - Tests: `guard_root_valid` (positive: ref-param/`this` helpers, guard move, release);
    negatives `guard_root_reassign`, `guard_root_move`, `guard_return_local`,
    `guard_field_store`, `guard_rebind_root`, `guard_lambda_capture`.
- **Move-only spawn capture (`16 S16.1.R06.4`, `06 S06.4.R03`)**:
  - Lambda by-value captures now copy copyable values and move non-copyable movable
    values (`capture_moves` + move hook); moved captures mark the source moved-from,
    reject `const`/ref/alias moves and non-copyable/non-movable values, and work for
    direct lambdas, `TaskGroup.spawn`, `std.thread.spawn`, and delegate variables.
    Values are released exactly once through the environment drop hook.
  - Tests: `spawn_move_capture` (lambda, TaskGroup, thread, delegate variable);
    negative `task_spawn_move_capture_twice`.
- **Specs/docs**: updated lambda capture rules, guard root/escape rules, `sync-api`
  implementation notes, implementation status, test matrix and conformance rule map.
- **Verification**: regression 1589/1589, CTest 343/343, unit 668/668; clean build zero
  warnings.

#### build 902 — 2026-12-24

Concurrency audit fixes (follow-up to build 901).

- `para` / `para for` exception path:
  - `para` fixed-section lowering now uses `HirTaskListCreate/Spawn/Join` instead of
    per-section `HirTaskSpawn/Join`, so every section is joined before the first boundary
    exception is rethrown and remaining records are released by the runtime.
  - `TaskJoinStmt` / `TaskListJoinStmt` allocate the full three-pointer
    `MucTaskException` in the entry block (`entry_alloca`, zeroed) instead of a two-pointer
    alloca in the current block. Fixes an 8-byte stack overwrite when a boundary exception
    carried a `drop` hook and avoids per-iteration stack growth in loops.
  - Runtime `muc_task_join` / `muc_task_list_join` / `muc_task_list_join_all` release
    discarded boundary exception records through their drop hooks outside the scheduler lock
    (including `out_exception == NULL`, extra exceptions, and OOM/error paths); `muc_task_join`
    initializes the `drop` field too.
  - `TaskSpawnStmt` / `TaskListSpawnStmt` release the retained delegate environment on runtime
    spawn failure before raising OOM.
- `std.sync`: `Barrier` serializes generation reset/arrival under an internal `Mutex` plus a
  separate atomic generation wait word, removing the reset/publish race and using an exact
  party count; `RwLock::try_write` returns `None` while a writer is waiting.
- Library class-handle RC atomicity: `Channel<T>`, `ConcurrentMap<K, V>`, `ConcurrentSet<K>`,
  and `ConcurrentStack<T>` are declared `shared class` so handle retain/release uses the
  atomic shared-class RC (ordinary class RC is non-atomic and could race when handles are
  copied/dropped across tasks). Capability overrides keep their sendable/shareable contract,
  including `const` views (`traits.cpp` checks library-declared shared classes before derived
  `shared_class_const_shareable`). No `lock{}` is used; internal synchronization remains
  `Mutex`/`Condvar`; `weak` references to these shared-class handles are not available.
- `std.concurrent`: default shard count uses `clamp(next_pow2(hw_concurrency), 1, 64)` via
  `muc_rt_hardware_concurrency()` (runtime ABI version 8); key `hash` remains computed before
  the shard lock (documented deviation).
- `std.task`: single-threaded builds reject `TaskGroup.spawn` (`E_SEMA_UNSUPPORTED`),
  matching S16.1.R04.2; new CLI CTest `cli_single_thread_task_group_rejected`.
- `runtime/sync/muc_gate.c`: unattached OS threads (`muc_task_current_id() == 0`) calling
  shared-class gate acquire/release abort with a diagnostic instead of aliasing owner 0 with
  the unlocked state.
- Tests: new regressions `para_exception_multi` and `std_sync_barrier_parallel`; new unit
  `join_discard_releases_boundary_exception`; CLI single-thread TaskGroup rejection.
  Regression 1580/1580, CTest 343/343, unit 668/668, clean build zero warnings.
- Known remaining deviations: guard root-binding/escape enforcement, move-only captures into
  TaskGroup/std.thread lambdas, `Arc`/`Rc` count-overflow trap, `TaskLimitError` not thrown
  (OOM path), hash outside the shard lock, task-local/attach/timers/sleep task awareness.

#### build 901 — 2026-12-24

Concurrency close-out (plan S8): thread-root blocking fix, conformance boundary tests,
L1 benchmarks, and docs sync.

- Runtime: `std.thread` root tasks (`tls_carrier == NULL`) now block on stack-local
  condition variables for task-aware mutex/condvar waits (`muc_task_mutex_*`,
  `muc_task_condvar_*`; semaphore/barrier/once/rwlock via `park_current_locked`): new
  `MucTask.thread_root` / `thread_wait_cond` fields, `block_current_locked`, and
  `wake_task_locked`; `muc_task_condvar_wait` handles thread-root waiters too. Fixes
  `shared class` `lock{}` inside `std.thread` (previously aborted with
  `condvar wait outside a task` when contended). Removed the debug no-yield check from
  `block_current_locked` so reentrant same-gate `lock{}` acquisition can wait on the
  internal gate mutex under contention without a false `yield inside shared class lock`
  abort; no-yield is still checked at `muc_task_condvar_wait`, `muc_rt_wait32`, and
  `muc_task_yield` entries.
- Conformance tests (`16-concurrency.md` / `test-matrix.md` unsafe/FFI data-race
  responsibility boundary): new regressions `shared_thread_lock` (shared class gate across
  two `std.thread` roots plus main, reentrant lock), `std_concurrency_context`
  (runtime-initialized main root id 1, task id >= 2, per-thread distinct root ids,
  `muc_task_current()` non-null), `concurrency_unsafe_boundary` (author-synchronized unsafe
  global via atomic primitives across TaskGroup and std.thread, plus an FFI wrapper);
  negatives `para_capture_class_not_sendable`, `thread_spawn_slice_not_sendable`,
  `unsafe_global_safe_access`, `extern_call_safe_rejected`,
  `thread_unsafe_global_safe_access`. New runtime unit
  `thread_roots_block_on_task_mutex_and_condvar`.
- Benchmarks: `bench/concurrency_bench.mu` (atomic uncontended/contended, spinlock/mutex
  uncontended/contended, channel try-pair and SPSC thread pipeline, TaskGroup spawn/join;
  every case verifies an exact checksum), `bench/task_runtime_bench.c` extended with
  committed private KB before/after spawn/join and per-task stack commit, and
  `bench/README.md` documenting build/run contracts. L1 host results recorded in
  `Mulan-Agents:discuss/2026-12-24-concurrency-bench.md` (no faster/smaller claim; linked
  size of the release benchmark is recorded for context only).
- Clean-build warning cleanup: `TypeInfo` default construction for error/builtin/Self rows
  (also restores default `borrow_bits`), explicit `(void)` on diagnostic-only
  `check_type_constraints` calls, unused `variant_base` removal, and `memcpy` transfer for
  the exception drop hook in `muc_rt_exception_release`; `cmake --build --clean-first` now
  emits no warnings.
- Verification: regression 1578/1578, CTest 342/342, unit 667/667; clean build zero
  warnings. Docs synced in `Mulan-Agents`: plan S8 complete, implementation-status,
  test-matrix, rule-map S16 notes, runtime-abi §8.3, unit-map.
- Known limits: runtime initialization stays lazy on first task/wait (main becomes a root
  task once initialized); FFI `attach_thread()` remains a 0.2 API; no TSAN/runtime
  data-race detector; benchmark numbers are host-specific L1 evidence only.

#### build 900 — 2026-12-24

`std.concurrent`: shared container library (plan S7; `Mulan-Agents:spec/lib_spec/concurrent-api.md`,
16 S16.1.R08.4).

- New on-demand std unit `libs/std/concurrent.mu` (registered in `src/main.cpp`):
  - `ConcurrentStack<T> where T: movable(T) & sendable(T)`: mutex-protected
    `GrowableBuffer<T>`; `push`, `pop`, `peek` (`T: copyable`), `with_top<R>` (const ref
    callback under lock via raw top slot), `length`, `is_empty`, `clear`. Element
    destructors run when the last handle drops.
  - `ConcurrentMap<K, V>` with fixed power-of-two sharded tables (each shard a
    `Mutex<__ConcurrentTable<K,V>>`; open-addressed linear probing, load 3/4, backward
    shift deletion, stored 64-bit hash with 0 remapped to 1): `insert`/`insert_new`/
    `get_or_insert`/`remove`/`get` (`V: copyable`)/`contains_key`/`with<R>`/`clear`/
    `for_each`/`length`/`is_empty`, static `with_shards(isize shards)` (power of two >= 1,
    else `InvalidOperationError`) and `with_seed(ulong seed)`; default seed from
    `std.random.random_seed()`; keys use `Hasher.with_seed` + `IHash`/`IEqual`. Shards
    allocate tables lazily; `clear` keeps table storage; destructor releases every shard
    table and the shard cell block. `get_or_insert` calls the factory only on a missing
    key under the shard lock; throwing capacity/key/value hooks keep the table valid.
  - `ConcurrentSet<K>` (same constraints) wraps `ConcurrentMap<K, Void>`: `insert`/`remove`/
    `contains`/`length`/`is_empty`/`clear`/`for_each`, `with_shards`, `with_seed`.
- Compiler capability declaration: `ConcurrentMap<K,V>`, `ConcurrentSet<K>`,
  `ConcurrentStack<T>` are sendable & shareable when their payload/key/value types are
  sendable (`src/hir/builder/std_capabilities.cpp` adds a multi-argument generic lookup used
  by `traits.cpp`).
- Tests: new regressions `std_concurrent_core` (stack/map/set API semantics, seeded and
  sharded constructors, invalid shard count, map/set/stack concurrent TaskGroup workload,
  map `for_each` sum vs stack pop sum) and `std_concurrent_types` (destructor cleanup for
  stack/map, move-only map/stack payloads, backward-shift deletion at scale); negatives
  `concurrent_map_payload_not_sendable`, `concurrent_stack_payload_not_sendable`,
  `concurrent_key_not_hashable` (all `E_SEMA_TYPE_MISMATCH`). Regression 1570/1570, CTest
  342/342, unit 666/666.
- Known limits/implementation notes: default shard count is fixed at 16 (not derived from
  hardware concurrency as spec suggests); key `hash` runs before taking the shard lock
  (equals runs under the lock, hash/equals results remain pure-contract); map/set/stack
  declarations add `(is_value(T) | is_reference(T))` storage constraints (satisfied by
  every sendable payload); callbacks run under the shard/stack lock and must not reenter
  the same container; no `Entry`/compute/update/snapshot/iterator APIs; no L1 benchmark or
  linked-size comparison was run, so no faster/smaller claim is made.

#### build 899 — 2026-12-24

`std.channel`: bounded MPMC message channel (plan S6; `Mulan-Agents:spec/lib_spec/sync-api.md`
§5, 16 S16.4).

- New on-demand std unit `libs/std/channel.mu` (registered in `src/main.cpp`): `Channel<T>`
  (`send`/`try_send`/`receive`/`try_receive`/`close`/`is_closed`/`capacity`/`length`/
  `is_empty`), `SendError<T>`, `TrySendError<T>` (`Full`/`Closed`), `ReceiveError`,
  `TryReceiveError` (`Empty`/`Closed`). Ring storage holds `capacity` raw slots; a `Mutex`
  protects ring state and `Condvar` wait queues implement blocking; raw slots are
  constructed/destroyed through copy/move-ordered helpers (copyable-only, movable-only,
  both and zero-sized payloads supported), and the class destructor drains queued values and
  frees the ring. `close` is idempotent, drains queued messages first, and wakes all waiters
  (blocked senders return `SendError(value)` carrying their payload; blocked receivers drain
  then return `ReceiveError`). `send`/`receive` and snapshot queries are `const`; invalid
  capacity (< 1) throws `InvalidOperationError`.
- Compiler capability declaration (`src/hir/builder/traits.cpp`): `Channel<T>` is sendable
  and shareable when `T: sendable(T)` (and remains non-sendable for non-sendable payloads).
- Runtime wait-table fix in `runtime/task/muc_task.c` (needed for multiple blocking
  primitives): wait nodes now record their exact wait word and `muc_rt_wake32` wakes only
  matching addresses; per-bucket wait lists are doubly linked FIFO queues (O(1) append,
  O(n bucket) scan) so waiter wakeup follows arrival order. New unit
  `wait32_wakes_only_waiters_on_the_same_address` covers same-bucket address isolation.
- Tests: new regressions `std_channel_core` (ring wrap FIFO, error values, close wakeups,
  destructor payload cleanup, main-root blocking receive, bounded 2-producer/2-consumer
  pipeline) and `std_channel_types` (copy-only, move-only, `String`, zero-sized payloads,
  throwing copy hook basic guarantee); negative `channel_payload_not_sendable`
  (`E_SEMA_TYPE_MISMATCH`). Unit 666/666, regression 1565/1565, CTest 342/342.
- Known limits: `Channel<T>` declaration additionally requires
  `is_value(T) | is_reference(T)` for raw ring storage (redundant for every sendable type);
  blocking operations hold the channel mutex while invoking the payload's copy/move hooks
  (a reentrant hook on the same channel would deadlock); no unbounded/floating capacity 0
  rendezvous, `select`, timeout, or iteration. No L1 benchmark or linked-size comparison was
  run, so no faster/smaller claim is made.

#### build 898 — 2026-12-24

`std.task` + `std.thread`: structured M:N task groups and OS-thread handles (plan S5;
`Mulan-Agents:spec/lib_spec/sync-api.md` §6–§7, 16 S16.1.R06/S16.6).

- New on-demand std units `libs/std/task.mu` and `libs/std/thread.mu` (registered in
  `src/main.cpp`):
  - `std.task`: `TaskGroup` (`spawn`/`join`/`cancel`/`token`), `CancellationToken`
    (copyable value handle over `Arc<Atomic<bool>>`), `yield()`, `TaskGroupError` (holds
    and releases aggregated boundary exception records), `TaskLimitError`.
  - `std.thread`: `spawn<T>(delegate () => T body) -> JoinHandle<T>` (with
    `T: sendable & movable & (is_value | is_reference)`), `JoinHandle<T>` (`join` ->
    `Result<T, JoinError>`, `is_finished`, move-only, destructor terminates on unjoined
    handle), `JoinError` (holds/releases one boundary exception record), `ThreadId`
    (value; `==`/`!=`), `current_id()`.
- Compiler support (`src/hir/builder/task.cpp`, HIR/MIR/codegen): callable arguments for
  `TaskGroup.spawn` and `std.thread.spawn` are checked at call sites for sendable captures
  (no ref/weak captures, non-sendable captured values rejected, guards get
  `E_SYNC_GUARD_ESCAPE`, `JoinHandle`/`TaskGroup` rejected as captures); spawn calls lower
  to compiler-generated entry wrappers that invoke the delegate under a task-boundary
  `try/catch` (`Error`/`Exception`) and capture the exception record with its dynamic drop
  hook. New builtins `__task_group_spawn` / `__thread_spawn_raw`, new `HirThreadSpawn` /
  `mir::ThreadSpawnStmt` (calls `muc_rt_thread_spawn`, releases the env on failure).
  `TaskGroup` spawn uses the existing runtime task list; `std.thread` threads execute on
  OS threads. Capability overrides for `CancellationToken` (sendable/shareable) and
  `JoinHandle` (neither).
- Task runtime ABI version 7 (`runtime/task/muc_task.[ch]`): `muc_rt_thread_spawn`,
  `muc_rt_thread_join`, `muc_rt_thread_is_finished`, `muc_rt_thread_current_id`,
  `muc_rt_task_terminate`; each `std.thread` OS thread hosts its own root task (real
  `MucTask`, not enqueued, own context id/stack bounds, participates in join/wait/wake);
  joining a thread waits through the wait table so a joining root task/task parks instead of
  losing a carrier; thread root task joins tasks via OS-condvar wait (no carrier context).
  `muc_task_list_join_all` collects all child exception records; `MucTaskException` gains
  the dynamic `drop` hook, `muc_task_set_exception_drop` / `muc_rt_exception_release`
  release transferred payloads through the dynamic class drop function (TaskGroupError /
  JoinError destructors).
- Codegen: `TaskBoundaryCaptureStmt` passes the dynamic class drop function from the catch
  binding itable; `llvm_codegen` links the task runtime when any `@muc_task_*` /
  `@muc_rt_thread*` / `@muc_rt_task*` symbol is referenced.
- Tests: new regressions `std_task_core` (TaskGroup work, exception aggregation and payload
  release, cancellation token copies, nested groups, `yield`) and `std_thread_core` (value/
  String/Arc results, `ThreadId`, exception payload release, para and condvar inside a
  thread, two OS threads sharing an atomic counter); negative
  `task_spawn_capture_not_sendable`, `task_spawn_ref_capture`,
  `thread_spawn_capture_not_sendable`, `thread_spawn_ref_capture`,
  `thread_spawn_variable_capture_not_sendable`, `taskgroup_escape`, `joinhandle_escape`.
  Runtime unit tests: `thread_spawn_join_hosts_root_task`,
  `thread_join_transfers_boundary_exception_record` (unit 665/665, regression 1562/1562,
  CTest 342/342).
- Known limitations: `spawn` result cannot be `void` (Mulan generic arguments cannot be
  `void`; callers return a value or `Void`); `JoinHandle`/`spawn` constraints include
  `(is_value | is_reference)` for raw result-slot storage; `TaskGroupError`/`JoinError`/
  `TaskLimitError` are library-declared error classes (not in the built-in error type
  table); a copied `TaskGroup` handle aliases the same group (only sendability/escape is
  rejected); task list spawn failure currently surfaces `OutOfMemoryError`; no L1
  benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 897 — 2026-12-24

`std.sync`: blocking synchronization primitives (plan S4; `Mulan-Agents:spec/lib_spec/sync-api.md`
§4, 16 S16.1.R05; runtime-abi §8.3).

- New on-demand std unit `libs/std/sync.mu` (registered in `src/main.cpp` alongside `std.atomic`
  and `std.rc`): `Mutex<T>`/`MutexGuard<T>`, `SpinLock<T>`/`SpinLockGuard<T>`,
  `RwLock<T>`/`RwLockReadGuard<T>`/`RwLockWriteGuard<T>`, `Condvar`, `Once`, `Barrier`,
  `Semaphore`. All state methods are `const` (interior mutability via audited `unsafe`
  atomic helpers); guards are `nocopy` movable with destructor release (including exception
  unwinding) and manual move assignment.
- Blocking primitives use `std.atomic` state words plus the runtime address wait/wake hooks
  (`extern muc_rt_wait32`/`muc_rt_wake32`, timeout `-1`): tasks park a task, plain OS threads
  block the thread; ordinary uncontended lock/unlock paths only touch atomics. `SpinLock` is
  pure `std.atomic` + `spin_hint()` and does not call the wait hook.
- Semantics: `Mutex`/`SpinLock` are exclusive non-recursive non-poisoning locks;
  `RwLock` is write-preferring (waiting writers block new readers), with `try_*` non-blocking
  variants; `Condvar::wait` atomically releases the guard's mutex, waits on a per-condvar
  sequence word (spurious wakeups allowed), then re-acquires and returns the active guard
  (input guard is suspended); `Once` resets state on body exception so later callers retry;
  `Barrier` is reusable across generations; `Semaphore` uses 32-bit count with argument
  validation (`InvalidOperationError` for `count < 0` or above `0x7FFFFFFF`, `ArithmeticError`
  on release overflow). Constraints: `Mutex<T>`/`SpinLock<T>` require
  `T: sendable(T) & movable(T)`; `RwLock<T>` requires
  `T: sendable(T) & shareable(T) & movable(T)`; guards are declared non-sendable/non-shareable
  through the build-896 capability overrides.
- Tests: new regressions `std_sync_core` (single-thread semantics, guard move/exception release,
  `with`, `Once` retry, `Barrier` reuse, `Semaphore` accounting) and `std_sync_parallel`
  (`Arc<Mutex<int>>` contention, condvar handoff/notify_all, `Once`, `Barrier` reuse,
  `Semaphore` exclusion, `RwLock` reader/writer, `SpinLock` across tasks); negative
  `sync_mutex_payload_not_sendable` (`E_SEMA_TYPE_MISMATCH`) and
  `sync_guard_capture_not_sendable` (`E_SEMA_PARA_CONTROL` +
  `E_THREAD_CAPTURE_NOT_SENDABLE`). Full regression 1553/1553, CTest 342/342, unit 663/663.
- Known limitations: `Semaphore` count is capped at 31 bits (spec says `isize` overflow
  threshold); `Mutex`/`SpinLock`/`RwLock` constraints additionally require `T: movable(T)` for
  value construction; block-bodied void lambdas are not expressible in the current language, so
  the spec's `with(lambda (ref T v) => { v += 1; })` example needs a value-returning body.
  No L1 benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 896 — 2026-12-24

`std.rc`: reference-counted ownership library and declared library capabilities (plan S3;
spec `Mulan-Agents:spec/lib_spec/sync-api.md` §3, 13 S13.2).

- `libs/std/rc.mu`: `Arc<T>` / `WeakArc<T>` (atomic counters, `T: sendable & shareable &
  movable`) and `Rc<T>` / `Weak<T>` (plain non-atomic counters, `T: movable`). Each owns a
  generic control block (`strong` + `weak` counts 32-bit unsigned; `weak` includes a token
  held while any strong handle exists, so concurrent last-strong/last-weak drops cannot both
  free the block). Public API: `Arc(T)`/`Rc(T)`, `value() const -> const ref T`,
  `downgrade() const`, `strong_count()`/`weak_count()`, `WeakArc::upgrade()` /
  `Weak<T>::upgrade() -> Option<...>`; copy/move constructors and assignments, destructors;
  manual lifecycle hooks. `Arc` uses Relaxed retain, AcqRel release/upgrade CAS (no
  resurrection from zero); `Rc` uses plain increments/decrements. `std.rc` is loaded on
  demand.
- Compiler capabilities (`src/hir/builder/std_capabilities.cpp`, `traits.cpp`): declared
  library overrides for `Arc`/`WeakArc` (sendable & shareable iff `T: sendable & shareable`),
  `Rc`/`Weak` (never), `Atomic` (always), and the `std.sync` types
  (`Mutex`/`SpinLock`/`RwLock` payload rules, `Condvar`/`Once`/`Barrier`/`Semaphore`
  always, guards never) ahead of the `std.sync` library landing.
- Type name resolution (`src/hir/builder/type.cpp`): a visible generic class named `Weak`
  (from `use std.rc;`) now wins over the built-in class weak-reference form
  `Weak<C>`; without `std.rc` imported the built-in weak reference form is unchanged, so
  existing weak-field tests keep passing.
- Tests: new regression `std_rc_core` (Arc/WeakArc counts, copy/move, downgrade/upgrade,
  stale weak, `Arc<Atomic<int>>` cross-task counter via `para`, nested `Arc<Arc<int>>`,
  Rc/Weak); negative `rc_capture_not_sendable` (`E_THREAD_CAPTURE_NOT_SENDABLE`) and
  `rc_arc_payload_not_shareable` (`E_SEMA_TYPE_MISMATCH`). Full regression 1549/1549, CTest
  342/342; unit count unchanged (663/663 in the standalone runner).
- Known limitation: 32-bit counters do not actively trap overflow in this first landing
  (spec S13.2.R04.8 asks terminate/abort); no L1 benchmark or linked-size comparison was run,
  so no "faster/smaller" claim is made.

#### build 895 — 2026-12-24

Task runtime root task model for the main thread (plan S2b; 16 S16.6.R03; runtime-abi §8.3).

- `runtime/task/muc_task.c`: the main thread now runs the real root task (id 1, `MucTask`
  stored in the runtime) on the main OS stack with `muc_task_current()` non-null and
  `tls_current = &root_task`. The root task is pinned to carrier 0 and never enters a shared
  ready queue: `enqueue_task_locked` leaves it to the carrier-0 dispatcher, which runs queued
  tasks first and then the READY root task.
- Carrier 0 gets a dedicated 64 KiB dispatcher stack (`muc_ctx_prepare` +
  `carrier0_dispatch_entry`); the first time the root task blocks (join/yield/`wait32`/sync
  park) it context-switches to that dispatcher, which accounts for the switched-out root and
  later resumes it via `root_task.context`. Root stack bounds come from the OS (Windows GS
  TEB fields; Linux `pthread_getattr_np`), so `muc_task_current_stack_bounds` and
  `muc_task_current_stack_remaining` now report the root stack as well. Lock depth, local
  slot and gate owner use the root task object through the existing task paths.
- Shutdown accepts the root task as caller and excludes the running root from the
  `running_tasks` check; the dispatcher stack is freed on shutdown and init-failure paths.
  `std.thread`/attached-thread root tasks remain with the `std.thread` slice (S5).
- Tests: updated main-context expectations in `task_runtime_test.cpp`; new unit test
  `root_task_parks_and_resumes_on_wait` (root blocks in `muc_rt_wait32`, a task wakes it on
  the same carrier). Unit 663/663, full CTest 342/342, regression 1546/1546 unchanged; clean
  build adds no new warnings.
- Performance/size: one extra 64 KiB dispatcher stack per runtime (only when the task runtime
  is linked); no change to the existing carrier loop for workers or to task spawn cost. No L1
  benchmark or linked-size comparison was run, so no "faster/smaller" claim is made.

#### build 894 — 2026-12-24

Task runtime address wait/wake hooks (`muc_rt_wait32`/`muc_rt_wake32`; spec
`Mulan-Agents:spec/design_spec/runtime-abi.md` §8.3; plan S2a).

- `runtime/task/muc_task.h` (runtime ABI version 6): `MucWaitStatus`
  (`MUC_WAIT_OK/TIMEOUT/INVALID`) and the two hooks. `timeout_ns < 0` is the only
  supported form in 0.1; `timeout_ns >= 0` returns `MUC_WAIT_INVALID`.
- `runtime/task/muc_task.c`: 64-bucket address wait table protected by the scheduler lock,
  with wait nodes embedded on the waiting task's fiber stack or the waiting OS thread's
  stack. `wait32` validates a non-null 4-byte-aligned address, returns immediately when the
  word differs from `expected`, rechecks under the lock and then parks the task (carrier
  keeps running) or, for a plain OS thread, blocks on a per-waiter condition variable.
  `wake32` unlinks and wakes up to `count` waiters on the address (`count < 0` all,
  `count == 0` no-op), covering task waiters and OS-thread waiters; it does not establish
  happens-before. Lazy `muc_task_runtime_init` when a wait starts outside a task.
- Driver: a module that references `@muc_rt_wait32`/`@muc_rt_wake32` links the task runtime
  object even without `para`/task spawn statements.
- Tests: 4 new unit tests (`wait32_validates_arguments_and_rechecks_value`,
  `wait32_wakes_task_on_other_carrier`, `wait32_wake_count_wakes_one_waiter_at_a_time`,
  `wait32_blocks_and_wakes_os_thread`); unit 662/662, full CTest 342/342, regression
  1546/1546 unchanged. Clean build adds no new warnings (C runtime compiles under the test
  configuration).
- Performance/size: no existing scheduler or sync-primitive path changes; the hooks are only
  referenced by the new wait table. No L1 benchmark or linked-size comparison was run, so no
  "faster/smaller" claim is made.

#### build 893 — 2026-12-24

`std.atomic` and compiler atomic operations (spec: `Mulan-Agents:spec/lib_spec/atomic-api.md`,
16 S16.1.R05; plan: `Mulan-Agents:discuss/2026-12-24-concurrency-implementation-plan.md` S1).

- Predicates: new compile-time predicates `atomic_scalar(T)` (1/2/4/8-byte integer types,
  `bool`, raw pointers) and `atomic_integer(T)` (the eight integer types); evaluated in
  `where` constraints, `#if` (HIR layout and source directive evaluation), and exposed through
  `std.atomic` constraints.
- `libs/std/atomic.mu`: `MemoryOrder` (`Relaxed`/`Acquire`/`Release`/`AcqRel`/`SeqCst`),
  `Atomic<T>` (`nocopy` movable single-field struct, `Atomic(T)` constructor, `const`
  methods `load/store/swap/compare_exchange/fetch_add/sub/and/or/xor`), and compiler builtin
  declarations for the unsafe primitives (`atomic_load/store/swap/fetch_*/compare_exchange/
  compare_exchange_weak/fence`) plus safe `spin_hint()`.
- HIR/MIR: new `HirAtomic` expression and `mir::AtomicStmt`. Atomic primitive calls and
  `Atomic<T>` method calls are recognized by the HIR builder (`src/hir/builder/atomic.cpp`);
  the memory order argument must be a compile-time constant `MemoryOrder` and legal for the
  operation (load: Relaxed/Acquire/SeqCst; store: Relaxed/Release/SeqCst; CAS failure:
  Relaxed/Acquire/SeqCst and not stronger than success; fence: Acquire/Release/AcqRel/SeqCst);
  non-constant or invalid combinations are compile errors (`E_SEMA_NOT_CONSTANT`,
  `E_ATOMIC_UNSUPPORTED`); operand types are checked against `atomic_scalar`/`atomic_integer`;
  CAS `expected` must be a mutable lvalue of `T`; primitive calls require an `unsafe` block.
- Codegen: LLVM atomic load/store (`load atomic`/`store atomic` with the mapped ordering and
  natural alignment), `atomicrmw` (`xchg/add/sub/and/or/xor`), `cmpxchg` (weak for the weak
  primitive; writes the observed value back to `expected`), `fence`, and `spin_hint`
  (`pause` on x86_64, `yield` on AArch64, no-op elsewhere).
- Semantics: `compare_exchange` is strong and returns `bool` (failure writes current value to
  `expected`); `fetch_*` returns the previous value and operates on `atomic_integer` only
  (wrap-around modulo 2^N, no UB); `swap`/C++ ordering rules; `sizeof(Atomic<T>) ==
  sizeof(T)` and natural alignment; `String`-style lazy std-unit loading adds `std.atomic`.
- Tests: new regressions `std_atomic_core` (single-thread semantics, bool/pointer atomics,
  move/struct field, primitive calls incl. weak CAS, cross-task `para` counter and CAS spin
  lock) and `atomic_predicates`; negative `atomic_order_{load,store,cas_failure,cas_strength,
  fence,not_constant,wrong_type}`, `atomic_operand_float`, `atomic_fetch_bool`,
  `atomic_fetch_pointer`, `atomic_primitive_safe`, `atomic_address_const_store`,
  `atomic_cas_expected_non_lvalue`, `atomic_predicate_float`. Full regression 1546/1546,
  CTest 342/342; clean build adds no new warnings.
- Performance/size: existing lowering paths are unchanged; the new MIR/codegen branch emits
  exactly one LLVM atomic instruction per operation. No L1 benchmark or linked-size comparison
  was run, so no "faster/smaller" claim is made.

#### build 892 — 2026-12-24

Hash protocol and `HashMap`/`HashSet` standard library (APIs:
`Mulan-Agents:spec/lib_spec/hash-api.md`, `hash-map-api.md`, `hash-set-api.md`;
implementation: Mulan `libs/std/hash.mu`, `hash_map.mu`, `hash_set.mu`).

- `std.interfaces`: add `IEqual` (`bool equals(const ref Self other) const`).
- `std.hash`: add `IHash` (`void hash(ref Hasher state) const`) and concrete keyed
  `Hasher` implementing SipHash-1-3 with SplitMix64 seed expansion; streaming
  little-endian fixed-width writers (`write_byte/char/bool/short/ushort/int/uint/long/ulong/
  isize/usize`), length-prefixed `write_bytes(const byte[])`, non-mutating `finish() const`.
- `String` (`std.core.string`) gains `equals(const ref String)` and `hash(ref Hasher)`
  members; compiler intrinsic conformance makes `String`, all integer types, `bool`, and
  enums satisfy `IEqual`/`IHash` (floats deliberately excluded). Generic bodies lower
  `equals`/`hash` on builtin receivers to builtin comparison and `std.hash` contract
  helpers; `HashMap`/`HashSet` constraints and `with_seed` use the protocols.
- `std.hash_map`: `HashMap<K,V>` class-handle map with flat open addressing (power-of-two
  capacity, linear probing, load cap 3/4, backward-shift deletion, stored 64-bit hash,
  rehash without re-hashing keys), lazy allocation, default OS-entropy seed via
  `std.random.random_seed()`, deterministic `with_seed`, `insert`/`get`/`contains_key`/
  `[]`/`at`/`remove`/`clear`/`clone`, `Entry<K,V>`, keys/values/entries cursors, borrow
  guard protocol (`IBorrowGuarded`/`IBorrowManaged`), `KeyError` on missing `[]`.
- `std.hash_set`: `HashSet<K>` adapter over `HashMap<K, Void>` with shared table state,
  `insert`/`remove`/`contains`/`clear`/`clone`/`items()` and guard aliases.
- Compiler: builtin `KeyError` class; user struct/class `operator[]` accepts arbitrary key
  operand types (built-in array/String indexing remains `isize`); generic class constraint
  checking resolves in the declaring unit; intrinsic protocol conformance and builtin
  method lowering in `src/hir/builder/std_protocols.cpp`; lazy std-unit list adds
  `std.hash`, `std.hash_map`, `std.hash_set`.
- Tests: new regressions `std_hash_protocol`, `std_hash_map_core`, `std_hash_set_core`;
  negative `hash_float_key`, `hash_nonconforming_key`, `iequal_rvalue_arg`. Full regression
  1530/1530, CTest 342/342; clean build warning count unchanged from build 891.
- Performance/size: no codegen or MIR lowering change for existing programs; new std units
  are built on demand. `HashMap` is new code with no before/after baseline; no L1
  benchmark or linked-size comparison was run, so no "faster/smaller" claim is made.

#### build 891 — 2026-12-23

Overload resolution and type inference redesign (Phase 0–4; design:
`Mulan-Agents:spec/design_spec/overload-resolution.md`, record:
`Mulan-Agents:discuss/2026-12-23-overload-inference-redesign.md`). Language semantics are
unchanged; only the inference/overload algorithm and its implementation structure change.

- Pure recursive type query `infer_expr_type(expr, expected?)`
  (`src/hir/builder/infer_expr.cpp`, `infer_call.cpp`, `infer_generic.cpp`,
  `infer_shared.hpp`): common numeric type for binary operators, conditional/`match` common
  types, expected integer literal adaptation, field/index chains, array literals (expected
  element adaptation and static-array length handling), generic candidate return types with
  `where` filtering, and per-query/per-session memoization (`InferQueryState`). The unsound
  `guess_expr_type` heuristic and its compatibility wrapper are removed; all call sites use
  `infer_expr_type`. `convert_to` treats an already-bound inference target as an ordinary
  concrete conversion, and conditional/`match` lower their resolved expected type into
  branches/arms.
- Shared candidate matching (`src/hir/builder/overload_solver.cpp`, `overload_args.cpp`):
  `match_generic_candidate` performs per-candidate expected-type argument inference, mode/
  conversion quality and `where` filtering, returning bindings that seed
  `resolve_generic_call`/`resolve_generic_method`; `match_arguments_with_expected` /
  `match_concrete_candidate` do per-candidate expected typing for concrete overloads
  (functions, methods, interface signatures, constructors). `match_type_pattern` is one
  structural matcher with Strict (candidate), Expected (result-type backfill) and Loose
  (generic construction) modes, shared by generic matching, expected fill and
  `infer_generic_construction_types`. Two-phase generic argument binding processes
  non-literal evidence before literal adaptation. Unknown argument types rank below exact
  matches. `rank_candidate`, `pick_generic_function` and `generic_candidate_quality` are
  removed.
- Deferred-argument machinery (`DeferredArgument`, deferred build loop, deferred literal
  fallback, `inference_needs_deferred_argument`, `inference_later_nonliteral_evidence`,
  `build_deferred_argument`) is removed; generic arguments are built in source order with
  the candidate-binding-derived expected types.
- File split for the 1000-line convention: `expr_call_name.cpp` → +`expr_call_named.cpp`
  (named-type construction) and `expr_call_generic.cpp` (generic construction lowering);
  `generic.cpp` → +`generic_constraints.cpp`; `symbols.cpp` → +`overload_args.cpp`.
- Tests: new regressions `infer_common_type` (binary/conditional/match common types,
  field/index chains, nested generic calls including `sqrt(abs(-1.5) + 1.0)`),
  `overload_expected_args`, `generic_expected_where`, `infer_expected_args` (lambda,
  empty array and bare `None` expected arguments), `generic_literal_order` (two-phase
  literal binding with where overloads), `infer_interface_overload` (interface method
  overload return types, dynamic-array `.length()`) and `infer_generic_construction`
  (`new Box(7)` generic class inference and bare `Pair(3, 9)` argument-priority
  inference). Full regression 1524/1524, CTest 342/342; clean build keeps the 8
  pre-existing warnings.
- Review follow-up fixes: interface method dispatch inference now uses
  `infer_interface_dispatch_return` (dispatchable signatures, constraints and per-candidate
  expected ranking instead of the first same-named signature); dynamic-array/`Elements`
  `.length()` and dynamic-array `.ptr()` builtin return types are inferred; generic class
  `new` and bare generic struct construction infer from arguments before using the expected
  target (`infer_generic_construction_types` gained a silent `diagnose=false` mode), so
  valid argument-derived instances are selected correctly by outer overloads.
- Performance/size: codegen and MIR are unchanged; only HIR type inference / overload
  selection changed. Stress probe `overload_stress.mu --check` ~68–70 ms (baseline ~85 ms
  at build 890); full CTest ~71 s. No codegen/size L1 benchmark was run, so no
  faster/smaller codegen claim is made.

#### build 890 — 2026-12-23

`std.math` and the minimal `std.random`, plus the cross-unit extern/normal name rule
(architecture: `Mulan-Agents:discuss/2026-12-23-std-math-random.md`, APIs:
`Mulan-Agents:spec/lib_spec/math-api.md` and `random-api.md`, lang spec decision 157).

- `libs/std/math.mu`: scalar `float`/`double` math with IEEE result semantics: no errno, no
  out pointers, domain errors/poles return IEEE NaN/±inf and never throw. `abs`/`min`/`max`/
  `clamp` (minNum NaN handling; `clamp` throws `InvalidOperationError` on NaN bounds or
  `lo > hi`) and `is_nan`/`is_inf`/`is_finite` are Mulan implementations; the rest wraps
  `cstd.math` (libm): `sqrt`, `cbrt`, `pow`, `hypot`, `exp`, `exp2`, `expm1`, `log`, `log2`,
  `log10`, `log1p`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan`, `atan2`, `sinh`, `cosh`,
  `tanh`, `asinh`, `acosh`, `atanh`, `floor`, `ceil`, `trunc`, `round` (half away from zero),
  `fmod`, `remainder`, `copysign`, `nextafter`, `fma`, `ldexp`. Out-param functions return
  named generic structs: `FrexpResult<T>` (`fraction`, `exponent`), `ModfResult<T>`
  (`fraction`, `integral`), `RemquoResult<T>` (`remainder`, `quotient`). Constants `PI`, `E`,
  `TAU`, `SQRT_2`; `infinity()`/`nan()` are functions because constant expressions reject
  division by zero. Each double/float function is a same-named generic `where` overload pair
  (`T f<T>(T x) where T: double` / `where T: float`) so inference works through nested
  calls (`max(0.0f, min(1.0f, v))`). Not included yet: `erf`/`erfc`/`tgamma`/`lgamma`,
  `logb`/`ilogb`, `fdim`/`fmax`/`fmin`, fenv-dependent `rint`/`nearbyint`, checked
  round-to-integer (`lrint`/`llround`), integer `abs`/`wrapping_*`/`saturating_*`.
- `libs/std/random.mu`: `random_seed() -> ulong` from the OS CSPRNG (throws `RandomError`):
  Windows `BCryptGenRandom`, Linux `getrandom` (loops on partial reads), macOS `getentropy`
  (<= 256 byte chunks); no time/address/`rand()` fallback. `Random` is an explicit-state value
  struct (4 × `ulong`): xoshiro256++ core seeded by SplitMix64 (`with_seed` is reproducible
  across platforms; `from_entropy` draws `random_seed()` four times). API: `next_u64`,
  `next_below(bound)` (unbiased rejection sampling; `bound == 0` throws
  `InvalidOperationError`), `next_bool`, `next_f64` (`[0, 1)`, 53 bits). No global mutable
  state; not a CSPRNG. Distributions/shuffle remain planned.
- Compiler (decision 157): S06.3.R01.6 relaxed to reject same-name `extern` and normal
  declarations only within one unit; different units may share a name (`std.math.sqrt`
  wrapping `cstd.math.sqrt`). In unqualified lookup `find_function` hides visible same-named
  externs when a visible Mulan normal/generic declaration exists; externs stay reachable via
  their unit qualifier (`cstd.math.sqrt(x)`, unsafe) or when only the extern is visible.
  `guess_expr_type` now types manifest constants (so `log(E)`/`cos(PI)` infer), prefers
  visible non-extern declarations over externs, and does not fall back to an extern when a
  visible generic of the name shadows it; it no longer guesses from invisible symbols.
- `src/main.cpp`: add `std.math` and `std.random` to the lazily built explicit std units;
  the Windows link line now adds `-lbcrypt` (`bcrypt.lib` with the MSVC linker) for
  `BCryptGenRandom`.
- Tests: new regression `std_math_core` (constants, predicates, `abs` -0.0 normalization,
  `min`/`max` NaN and equal-value rules, `clamp` errors, libm wrappers with exact/tolerance
  checks, `frexp`/`modf`/`remquo` for double and float, `ldexp`/`fma`/`nextafter`),
  `std_random_core` (xoshiro256++ known vectors for seeds 0 and 42, copy keeps identical
  state, distinct seeds differ, `next_f64` first value/range, `next_below` range/bucket
  coverage/`bound == 0` error, `next_bool`, `random_seed`/`from_entropy` draw different
  values), `math_extern_shadow` (unqualified Mulan wrapper wins while `cstd.math.sqrt` still
  reaches the raw C call). Full regression 1517/1517, CTest 342/342; new cases also pass
  with `--release`; clean build adds no warnings.
- Performance/size: codegen and MIR are unchanged; only HIR name lookup/type guessing changed.
  Programs that do not use `std.math`/`std.random` are unaffected (lazy units; the Windows
  `-lbcrypt` import library only pulls the referenced symbol). Math wrappers inline/compile
  to direct libm calls; result structs are first-class LLVM aggregates (registers on SysV,
  sret on Win64, scalarized after inlining). No L1 benchmark was run, so no "faster/smaller"
  claim is made.

#### build 889 — 2026-12-23

`std.deque` / `std.queue`: ring-buffer `Deque<T>` and the shared-state FIFO adapter `Queue<T>`,
plus the short-circuit pending-statement fix (architecture:
`Mulan-Agents:discuss/2026-12-23-std-deque-queue.md`, API:
`Mulan-Agents:spec/lib_spec/deque-api.md` and `queue-api.md`).

- `libs/std/deque.mu`: `Deque<T> where T: movable(T)` is a class handle (copy shares the elements,
  `clone()` copies independently) over a ring block in the shared `DequeState<T>` (class handle,
  `data_ptr/cap/len/head` plus read/mut borrow counts). Logical index i (0 = front) maps to
  physical slot `(head + i) mod cap` with one conditional subtraction, so capacity is not required
  to be a power of two and `with_capacity` allocates the exact slot count. `push_front`/
  `push_back`/`pop_front`/`pop_back` only move `head`/`len` and construct/destroy the end slot;
  they never move other elements. Growth happens only when full: `__reallocate` allocates a fresh
  block through the `std.mem` raw object layer (`alloc_object_array<T>`/`free_object_array<T>`),
  moves the live elements in logical order to slots starting at index 0 (`head = 0`), then
  destroys the old slots and frees the old block; capacity policy matches `Vector` (initial 0,
  first growth at least 4, then doubling). Empty deques keep `head = 0`. API mirrors `Vector`:
  `Deque()`, `implicit Deque(Elements<T>)` (iteration order = logical order, first element is the
  front), `static with_capacity(isize)` (negative throws `InvalidOperationError`),
  `length`/`capacity`/`is_empty`, `reserve`/`try_reserve`/`shrink_to_fit`/`clear`/`truncate`,
  `[]` (checked, logical index), `unsafe at()`, `first`/`last`, `push_back`/`pop_back`/
  `push_front`/`pop_front`, `insert_at`/`remove_at`/`swap_remove_at`, `remove_value`, `retain`,
  `split_off`, `clone`, `to_array`, `index_of`/`last_index_of`/`contains`/`find`, `items()`/
  `items_mut()`. `Deque<T>` implements `IBorrowGuarded<DequeBorrowGuard<T>>`; structural edits
  throw `BorrowConflictError` while a guard/cursor is active. `Deque` is random-access, so
  `for x in d` is a valid index for-in over logical order.
- `DequeItemsCursor<T>` / `DequeItemsMutCursor<T>`: borrowed cursors in logical order (front to
  back) implementing `IConstRefCursor<T>` / `IRefCursor<T>`; they hold the `DequeState<T>` handle
  and a `DequeBorrowGuard<T>` field so derived copy/move/drop maintain the guard count, and read
  slots through the unsafe `state.__raw_slot(logical)` (the guard pins `head` and capacity).
- `libs/std/queue.mu`: `Queue<T> where T: movable(T)` is the restricted FIFO task adapter over
  the ring state shared with `Deque` (holds only a `DequeState<T>` handle, no extra storage):
  `push` = `push_back`, `pop` = `pop_front`, `peek` = `first`. API: `Queue()`, `implicit
  Queue(Elements<T>)`, `static with_capacity(isize)`, `length`/`capacity`/`is_empty`, `clear`,
  `push`, `pop`, `peek` (`where T: copyable(T)`), `clone` (`where T: copyable(T)`), `items()`/
  `items_mut()`. Not random-access: no `[]`/`at()`/capacity controls, `for x in q` is rejected.
  `QueueBorrowGuard<T>` is a transparent alias of `DequeBorrowGuard<T>`; `QueueItemsCursor<T>` /
  `QueueItemsMutCursor<T>` alias the Deque cursors (same storage, same FIFO order).
- Compiler: `build_binary_expression` now collects the right operand's pending materialization
  statements separately for `and`/`or`. When non-empty, the short-circuit is replayed through a
  result temporary (`let $tmp_short_circuit = lhs; if (tmp) [and] / if (not tmp) [or] { <rhs
  pending>; tmp = rhs; }`), so RHS temporaries (for example the `$tmp` of an rvalue receiver such
  as `c.last().unwrap()` or `(move x).unwrap_error()`) are no longer hoisted before the left
  operand or executed on the short path. Regression `short_circuit_pending` (also covers the
  2026-12-19 short-circuit move-receiver TODO item).
- `src/main.cpp`: add `std.deque` and `std.queue` to the lazily built explicit std units.
- Tests: new regression `std_deque_core` (logical order, both-end push/pop, const receivers,
  index for-in and `for ref`, cursors, guard conflicts and cursor copy/move counts, orphan
  cursor, capacity controls, queries, insert/remove/swap-remove and `IndexError` edges,
  wraparound-state indexing/insert/remove/growth/retain, fold), `std_deque_lifecycle`
  (`Tracked`/`MoveOnly` live counts through both ends, growth, insert/remove/retain/split_off/
  clone/clear), `std_deque_handles` (class handle, `int[]`, `String`), `std_deque_zst`; negative
  `deque_clone_nocopy`, `deque_elements_element`, `deque_first_nocopy`,
  `deque_to_array_nodefault`, `deque_state_private`; `std_queue_core` (FIFO order, wraparound,
  growth, cursor alias types, guards, fold), `std_queue_lifecycle`, `std_queue_handles`,
  `std_queue_zst`; negative `queue_clone_nocopy`, `queue_elements_element`,
  `queue_for_in_no_index`, `queue_peek_nocopy`; compiler regression `short_circuit_pending`.
  Full regression 1514/1514, CTest 342/342; the new deque/queue/short-circuit cases also pass
  with `--release`.
- Performance/size: programs that do not use `std.deque`/`std.queue` are unaffected (lazy units,
  same linked code and size; `and`/`or` without RHS pending statements keep the same HIR/MIR
  shape). `push_front`/`push_back`/`pop_front`/`pop_back` are O(1) amortized without moving other
  elements; growth copies in logical order once per doubling like `Vector`. No L1 benchmark was
  run, so no "faster/smaller" claim is made.

#### build 888 — 2026-12-23

`std.stack`: the `Stack<T>` LIFO task adapter plus a generic signature unit fix
(architecture: `Mulan-Agents:discuss/2026-12-23-std-stack.md`, API:
`Mulan-Agents:spec/lib_spec/stack-api.md`).

- `libs/std/stack.mu`: `Stack<T> where T: movable(T)` is a class handle (copy shares the
  elements, `clone()` copies independently) that holds the shared `VectorState<T>` handle,
  so storage, element hooks, growth and borrow counts are the `std.vector` implementation
  with no extra storage object. API: `Stack()`, `implicit Stack(Elements<T>)` (pushes in
  iteration order; last element is the top), `static with_capacity(isize)` (negative throws
  `InvalidOperationError`), `length`/`capacity`/`is_empty`, `clear`, `push`, `pop`,
  `peek` (`where T: copyable(T)`), `clone` (`where T: copyable(T)`), `items()`/`items_mut()`.
  `Stack<T>` implements `IBorrowGuarded<StackBorrowGuard<T>>` where `StackBorrowGuard<T>` is
  a transparent alias of `VectorBorrowGuard<T>` guarding the same state counts; structural
  edits (`push`/`pop`/`clear`) throw `BorrowConflictError` while a guard/cursor is active.
  Per the container action matrix it exposes `capacity()` only (no reserve/shrink/truncate)
  and no `[]`/`at()`; `for x in stack` is rejected, iteration uses the LIFO cursors.
- `StackItemsCursor<T>` / `StackItemsMutCursor<T>`: borrowed cursors in LIFO order (top to
  bottom, the pop order) implementing `IConstRefCursor<T>` / `IRefCursor<T>`; they hold the
  `VectorState<T>` handle and a `VectorBorrowGuard<T>` field so derived copy/move/drop
  maintain the guard count. `current()` before `next()` or past the end throws `IndexError`.
- Compiler: `instantiate_generic_class` now resolves generic class method signatures (return
  and parameter types) and the method duplicate check (`same_method_signature` lowers
  parameter types; same-name `where` overload groups reach it) in the declaring unit's
  imports, matching the build 887 field fix; previously only fields/interfaces switched
  `current_unit_`. Without this, an entry unit that only `use std.stack` failed to
  instantiate `Stack<T>` with `generic type 'VectorState' is not visible; add 'use
  std.vector;'`. New regression `generic_signature_unit` (a public method signature naming a
  generic type from the declaring unit's own imports, plus same-name `where` overloads; plain
  types were already covered by signature closure).
- `src/main.cpp`: add `std.stack` to the lazily built explicit std units.
- Tests: new regression `std_stack_core` (LIFO order, empty stack, `with_capacity` and
  negative capacity, `Elements` order, handle sharing and `clone`, `items`/`items_mut` order
  and writes, const receivers, guard conflicts and cursor-copy counts, `current()` position
  checks, cursor that outlives its `Stack` handle, cursor move guard transfer, `clear` keeps
  capacity, cursor-chain `fold`), `std_stack_lifecycle`
  (`Tracked`/`MoveOnly` live counts through push/pop/peek/clone/growth/clear/cursor),
  `std_stack_handles` (class handle, `int[]`, `String`), `std_stack_zst`; negative
  `stack_elements_element`, `stack_clone_nocopy`, `stack_peek_nocopy`,
  `stack_for_in_no_index`; compiler regression `generic_signature_unit`.
  Regression 1475/1475, unit 654/654; `std_stack_*` also pass with `--release`.
- Performance/size: programs that do not use `std.stack` are unaffected (lazy unit, same
  linked code and size). For users of `std.stack`, `Stack<T>` has the same object layout and
  allocation count as `Vector<T>` (one `VectorState` handle) and shares its storage
  implementation; the added code is the opt-in `stack.mu` bodies actually used. No L1
  benchmark was run, so no "faster/smaller" claim is made.

#### build 887 — 2026-12-22

`std.mem.GrowableBuffer<T>`, unified runtime allocator, and zero-copy `T[]` adoption
(architecture: `Mulan-Agents:discuss/2026-12-22-growable-buffer-runtime-allocator.md`).

- `std.mem`: `mu_alloc`/`mu_free`/`alloc_aligned`/`free_aligned`/`alloc_object*` now use
  the compiler runtime allocator (`muc_rt_alloc_uninit` / `muc_rt_free`) instead of libc
  malloc/free; `alloc_aligned` no longer creates its own preceding-pointer header. New
  runtime hook `muc_rt_alloc_uninit` shares layout/alignment/debug accounting (leak/quarantine)
  with `muc_rt_alloc` but does not zero the payload; language `new` keeps the zeroing entry.
  `cstd.stdlib.malloc/free` remains for C interop; `String.cstr` allocates with C malloc and
  the caller frees with C `free`.
- `std.mem.GrowableBuffer<T>`: move-only (`nocopy`) value struct owning contiguous storage
  (`data_ptr/len/cap`), growth and element lifecycle, without borrow guard; its block reserves
  the `T[]` `{rc, len}` header layout. `into_array() move` writes `rc = 1`/`length` and adopts
  the block through the compiler-internal `std.mem.array_from_block<T>` builtin (no
  source-level `void* as T[]` cast; `cast_ptr_slice` stays rejected). Equality-dependent
  queries remain in `VectorState`.
- `std.vector`: `VectorState<T>` embeds `GrowableBuffer<T>` while retaining
  `read_borrows`/`mut_borrows` guard protocol; public `Vector<T>` API unchanged. Predicates:
  `movable` now returns false for `Elements<T>` (like `void`; `copyable` stays true for borrowed
  view passing), so container constraints simplify to `where T: movable(T)` across
  `GrowableBuffer`, `VectorState`, cursors and guard; negative case
  `predicate_elements_not_movable` added.
- `std.cursors`: the two `to_array` implementations collect through `GrowableBuffer<T>` and
  adopt via `into_array()` (no manual `new T[0]`/doubling/exact-copy); constraints simplify to
  `T: movable(T)` for `ICursor<T>.to_array()` and `T: copyable(T) & movable(T)` for
  `IConstRefCursor<T>.to_array()`, dropping the default-constructor requirement;
  `cursor_to_array_nodefault` covers non-default elements. `StringBuilder` now stores a
  `GrowableBuffer<byte>` instead of manual `byte[]` growth; `GrowableBuffer.append(const T[])`
  has a POD `memcpy` overload and a copyable hook-preserving overload, `append_pod` copies raw
  POD spans, POD growth reallocation and `to_array()` use `memcpy`, and
  `StringBuilder.append(String)` does one bulk copy via `String.__bytes_data()` instead of
  per-byte pushes. New regression: `std_growable_buffer_bulk`.
- Compiler: generic field types instantiate in the declaration's unit (cross-unit generic
  field visibility fix, e.g. `std.mem.GrowableBuffer` in `std.vector`); `array_from_block`
  builtin recognition/validation in HIR/MIR with internal array-adopt cast flag.
- Tests: new regression `std_growable_buffer` (growth/insert/remove/retain/split/clone/
  to_array/into_array, move-only lifecycle, empty buffers); updated `vector_state_private`
  (private field probe), `nested_ctor_throw` (C heap for the deliberate pre-dtor throw leak),
  and `uge_units/ext.mu` (rename shadowed method type parameter per the shadowing rule).
  Full CTest 341/341, regression 1466/1466; key vector/growable cases pass in `--release`.
- Performance/size: allocation path and release header layout changed; no L1 benchmark or
  linked-size before/after was run in this task, so no "faster/smaller" claim is made. Debug
  leak accounting now covers `std.mem`/`Vector` allocations; the release allocator still
  keeps its 8-byte per-block header (tracked as a follow-up TODO).

#### build 886 — 2026-12-22

`std.datetime` pattern text: the numeric CLDR/ICU-style pattern subset for
`parse(text, pattern)` / `to_string(pattern)` on `Date`, `Time`, `DateTime`,
`Timestamp`, and `NanoTimestamp` (spec: `lib_spec/datetime-api.md` "Pattern text").

- Tokens (0.1 numeric subset, locale-independent): `yyyy` (proleptic year; 0000–9999
  four digits, other years signed expanded), `M`/`MM`, `d`/`dd`, `D`/`DD`/`DDD` (day of
  year), `H`/`HH`, `m`/`mm`, `s`/`ss`, `S`…`SSSSSS` (`SSSSSSSSS` for `NanoTimestamp`;
  zero-padded/truncated), `XXX` (Timestamp/NanoTimestamp offset, `+08:00`/`Z`), literals
  `'...'` with `''` escaping; unknown or out-of-subset letters (`yy`, `Y`, `G`, `Q`,
  12-hour/name tokens) are rejected.
- Formatting is lenient: any legal token subset for the receiver is accepted (including
  literal-only, repeated fields, adjacent tokens, and `D` combined with `M`/`d`).
  Parsing is strict: complete fields (`Date`: year + month/day or day-of-year; `Time`:
  hour/minute/second with optional `S`; `DateTime`/`Timestamp`/`NanoTimestamp`: both), no
  variable-width single-letter numeric token adjacent to another numeric token, no `D`
  with `M`/`d`, no repeated field; pattern violations throw `DateTimeError`. Text errors
  keep `Result<_, DateTimeParseError>` (`Syntax`/`Range` + byte offset) with
  full-consumption, non-normalizing parsing.
- `Timestamp`/`NanoTimestamp` patterns do not require an offset: without `XXX` the parsed
  fields are UTC and `to_string(pattern)` renders UTC fields; with `XXX` the parsed offset
  converts to the instant; `Timestamp.to_string(pattern, offset)` renders fields in a
  fixed offset. No system timezone lookup. `NanoTimestamp` has UTC-only
  `to_string(pattern)` in 0.1. Existing ISO overloads are unchanged.
- Implementation: `libs/std/datetime.mu` adds pattern validator/parser/formatter helpers
  (`PatternFields`, `pattern_validate_parse`, `pattern_parse_fields`, `pattern_format`,
  etc.) and the overloads; non-ASCII quoted literals are appended via UTF-8-safe
  substrings because `StringBuilder.append_char` is ASCII-only.
- Tests: new regression cases `std_datetime_pattern` and `std_datetime_pattern_edge`
  (+ expected outputs). They cover numeric fields and fraction widths, quotes/escaped
  quotes/UTF-8 literals (including 4-byte characters), negative/expanded years, fixed
  adjacent tokens, lenient formatting vs strict parse rejections, Timestamp
  UTC/offset/fraction paths and offset-overflow edges, NanoTimestamp 9-digit fractions,
  range/syntax error offsets, malformed-pattern `DateTimeError` cases, the full
  token×repeat-count acceptance matrix, rejection of every unsupported ASCII letter,
  `Date` int32-day / `Timestamp` and `DateTime` i64-µs / `NanoTimestamp` i64-ns boundary
  round trips, and deterministic pseudo-random round trips across several patterns and
  offsets; debug and release pass; Linux target `--check` passes. Existing `std_time`,
  `std_timezone`, `std_datetime*` regressions pass and the `regression`/`regression_pending`
  CTest targets pass. Full CTest 340/341: the only failure is the pre-existing
  `cli_build_run_extend_generic_target_use` (also fails on unmodified HEAD `5e32c077`);
  `muc --version` reports build 886.
- Performance/size (Windows UCRT64, debug `-O0` linked sizes): an ISO-only fixture
  493,115 B before → 493,129 B after (debug line-table delta; pattern methods are not
  linked unless referenced); a fixture calling `Date.parse`/`to_string` with a pattern is
  573,707 B. No L1 runtime claim is made.

#### build 885 — 2026-12-22

Time and datetime standard library: `std.time`, `std.datetime`, full IANA timezone support,
and the C99 `<time.h>` type bridge.

- `libs/std/time.mu`: `Duration` (signed i64 nanoseconds, ±292.47 years; checked
  construction/arithmetic/operators that throw `ArithmeticError` in both debug and release),
  `SteadyTime` (monotonic i64 nanoseconds; `now`, `elapsed`, `duration_since`, ±`Duration`,
  comparisons; not convertible to wall time), and `sleep(Duration)` (non-positive returns;
  0.1 blocks the calling OS thread). Platform backend under `#if`: Windows
  `QueryPerformanceCounter`/`QueryPerformanceFrequency` + `Sleep`; Linux/macOS
  `clock_gettime(CLOCK_MONOTONIC)` + `nanosleep` (with `EINTR` remaining-time retry);
  unknown targets `#error`.
- `libs/std/datetime.mu`: `Timestamp` (i64 µs since Unix epoch, UTC/POSIX no leap seconds),
  `NanoTimestamp` (i64 ns, ±292.47 years), `Date` (int epoch days, ±5.88M years),
  `Time` (i64 µs of day), `DateTime` (i64 µs civil scalar, no timezone), `UtcOffset`
  (±18:00), `Weekday`, `DateTimeError` (`const class : Error`), `DateTimeParseError`
  (`Syntax`/`Range` + byte offset). Pure-Mulan Hinnant civil algorithms; checked i64
  arithmetic and floor division for negative instants; `add_months`/`add_years` clamp to
  month end; `DateTime`/`Timestamp` `+ Duration` round ns to nearest µs (ties away from
  zero); `seconds_to`/`days_to`/`years_to` long-span helpers split days/seconds to avoid
  i64 µs subtraction overflow (`years_to` is the documented 365.2425-day estimate).
  Hand-written strict ISO 8601/RFC 3339 parser/formatter (expanded years, 1–6 µs digits
  for µs types, 1–9 for `NanoTimestamp`, offsets `Z`/`±HH:MM`; non-minute offsets rejected
  in text output); `IFormattable::to_string`; Windows `GetSystemTimePreciseAsFileTime` /
  Linux/macOS `clock_gettime(CLOCK_REALTIME)` wall-clock backends.
- `libs/std/datetime/tz/data.mu` + `libs/std/datetime/tz/tzdata.bin`:
  226,337-byte embedded `MTZ1` table (IANA tzdata 2026b; 341 canonical zones, 257 aliases,
  1,588 types, 16,842 transitions, 341 future rules, 139 Windows keys; sha256
  `a6b9c6d0dc7ad67a158f729430c9371721f63d4b387739198853b0366e0ceae7`).
  `libs/std/datetime/tz.mu`: `TimeZone.parse/local/id/offset_at/is_dst_at`,
  `LocalDatetimeError` (`Nonexistent`/`Ambiguous` with earlier/later candidates),
  `Timestamp.to_datetime_in(zone)` / `to_local_datetime()`,
  `DateTime.to_timestamp_in(zone)` and free `from_local_datetime(dt)`; transition binary
  search, future-rule DST evaluation via `Date` arithmetic, candidate-offset local→instant
  resolution, Windows registry timezone-key → IANA mapping via embedded CLDR 42 table,
  POSIX `TZ`/`/etc/localtime`/`/etc/timezone` with `Etc/UTC` fallback. Extension names use
  the `_in` suffix because Mulan rejects an extension method sharing a name with an
  inherent method (`to_datetime(UtcOffset)`/`to_timestamp(UtcOffset)`); extensions cannot
  add static methods, so the default-zone civil→instant helper is the free function
  `from_local_datetime`.
- `libs/std/datetime/c.mu` (`std.datetime.c`): minimal C99 type bridge (`from_time_t`,
  `to_time_t`, `from_tm`, `to_tm`); no C time-function wrappers, no timezone/normalization
  work; `tm_sec == 60` rejected, `tm_wday`/`tm_yday` recomputed, `tm_isdst = -1`; POSIX
  `tm()` construction avoided via zeroed over-aligned storage because generated
  `cstd.defs.tm` hides its padding field privately.
- `tools/tzgen/`: offline generator (`gen_tzdata.py`) + vendored IANA tzdata 2026b and
  CLDR 42 `windowsZones.xml` + `SHA256SUMS` + README; invokes reference `zic`
  (`zic -b slim`), parses TZif v2/v3/footers into `MTZ1`, emits deterministic bytes,
  self-checks against Python `zoneinfo` (69,690 instants over all canonical zones and
  selected DST/historical cases), and supports `--check` (byte comparison).
- Compiler: `src/main.cpp` adds the new std units to the on-demand (`lazy_bodies_units`)
  list so unreferenced methods are not built/emitted.
- Tests: new regression cases `std_time`, `std_datetime`, `std_datetime_parse`,
  `std_datetime_edge`, `std_datetime_c`, `std_timezone` (+ expected outputs) cover checked
  overflow/rounding boundaries (including `INT64_MIN`/`i64` µs edges, the negative i64
  boundary civil day whose 00:00 lies below `INT64_MIN`, and int32 epoch-day limits),
  calendar/leap/clamp rules, epoch-negative floor behavior, TS/DateTime/offset round
  trips, parse/format accept/reject offsets and offsets at ±18:00, `IFormattable`, long
  spans, `Duration` ± `Timestamp`/`DateTime`, and tz transitions/future rules/DST
  gaps/overlaps/historical seconds offsets/aliases/system local zone. All six pass in
  debug and release; Linux target `muc --check` passes for time/datetime/tz/c test roots.
  New CTest `cli_stdlib_datetime_size_guard` verifies core `std.datetime` binaries do not
  embed `MTZ1` while a `std.datetime.tz` binary does. Full CTest 340/341 — the
  pre-existing failure `cli_build_run_extend_generic_target_use` also fails on unmodified
  HEAD `189e923a` (generic extension type-parameter shadowing diagnostic) and is unrelated.
- Review fixes after the first pass: `civil_to_micros`/`civil_to_nanos` and
  `DateTime(Date, Time)`/`add_days` now accept the partial negative i64 boundary day
  (days `-106751992` µs / `-106752` ns, times from `INT64_MIN` onward) instead of
  rejecting it; `Timestamp.parse`/`DateTime.parse`/`NanoTimestamp.parse` round-trip those
  extrema; tz table header `total_size` field (offset 72) is actually validated;
  POSIX `TimeZone.local()` treats an empty `TZ` as `Etc/UTC` per POSIX.
- Size evidence (Windows UCRT64, `-O0`): hello 79,379 B; a program using only
  `std.datetime` 665,467 B before lazy-unit registration → 429,171 B after, and its
  executable contains no `MTZ1` magic/zone-name table bytes; a program also importing
  `std.datetime.tz` 1,097,888 B → 743,270 B (including the 226,337 B table). Table bytes
  enter only programs that explicitly use `std.datetime.tz`.
- Known limitations: `sleep` blocks the OS thread until runtime timers land; POSIX
  `TimeZone.local()` does not parse POSIX TZ rule strings; `abbreviation_at`,
  `std.datetime.format`, and `ZonedDateTime` are not in 0.1; macOS backend was not
  executable here (no macOS cstd), its clock/tz branches mirror the Linux ones.

#### build 884 — 2026-12-22

Bound release compilation time for oversized single functions.

- MIR verifier: the initialization must-analysis no longer materializes a dense
  `std::vector<bool>` of all locals per basic block (O(blocks*locals) bit tests). Each
  block's verification state now copies the already-computed locals bitset (`InitBits`).
  On the 7,025-case float-format probe (`main`: 28,098 blocks, 119,410 locals), the
  verification init phase drops from ~31 s to ~0.9 s and `--check` from ~35 s to ~6.5 s.
- Codegen: defined functions above 50,000 LLVM IR instructions are marked `optnone` +
  `noinline` before the O1+ pipeline; pass-instrumentation callbacks skip function passes
  on optnone functions (the rest of the module keeps the selected optimization level).
  When such a function is present, object emission also uses `CodeGenOptLevel::None` so
  LLVM's greedy register allocator / machine passes do not run over it. The oversized
  function trades its optimization level for bounded compile time; semantics are unchanged.
- Tests: new unit test `codegen.oversized_function_skips_optimization` (10,000-statement
  `main` at O2 carries `optnone`/`noinline`); existing MIR verifier initialization tests
  cover the bitset state. Full CTest 340/340, unit 654/654; clean build zero warnings;
  `muc --version` reports build 884.
- Performance/size: generated 7,025-case `flt_fmt.mu` (`--release`, one `main`):
  compile time before >10 min (reproduction aborted at 258 s) → after 10.47 s median of
  three wall-clock runs (10.45–10.47 s), L1 same-host measurement; linked executable
  7,991,059 bytes (vs 8,371,173 for `--release -O0`, small functions keep mid-end O2).
  The fixed executable's output matches the pre-existing reference executable
  byte-for-byte. No runtime speed claim is made for the oversized function.

#### build 883 — 2026-12-22

Layered reference guards: fixed-storage arrays carry no guards; layout-mutable containers use
the `std.borrow` protocol (decision 155).

- New `libs/std/borrow.mu` unit: `IBorrowManaged` marker and `IBorrowGuarded<G>`
  (`acquire_read() const` / `acquire_write()` returning a scoped guard value `G`).
- Compiler: recognizes `std.borrow` conformances (`interface_is_std`/`type_conforms_std`/
  `is_borrow_managed`/`is_borrow_guarded` in HIR); skips automatic class-header borrow
  acquisition and entry checks for `IBorrowManaged` types. `for const ref` acquires a read
  guard via `acquire_read()`, `for ref`/`for move` an write guard via `acquire_write()`,
  with the returned guard local destroyed on all loop exits; local `ref`/`const ref` bindings
  with a guarded-container root acquire the corresponding protocol guard. Struct cursors
  implementing `std.cursors.IRefCursor<T>` / `IConstRefCursor<T>` (including generic
  constraints) are accepted for borrowed `for-in` without `unsafe`.
- Fixed-storage `T[]` layout: header `{rc, len}` (16 bytes; element data aligned after 16);
  removed the array borrow word, `for ref` array guard acquisition, and handle-reassignment
  `BorrowCheckStmt`. Dynamic-array ref bindings keep a handle copy (keepalive only);
  `for-in` snapshots handle/length so element writes and source-handle rebinding during the
  loop are allowed (no `BorrowConflictError`). Static arrays/`Elements<T>`/String remain
  unguarded.
- `std.vector`: `Vector<T>` implements `IBorrowGuarded<VectorBorrowGuard<T>>` (guard delegates
  to `VectorState` read/mut counts); `VectorState<T>` implements `IBorrowManaged`; removed
  `__check_element_write` and element-write checks from `operator[]`/`__at_mut`. Element
  reads/writes are shallow aliases and never throw; `for const ref` only forbids writes
  through the binding. Structural mutators keep the existing `__check_mutation` guard checks;
  `items()`/`items_mut()` exclusivity remains at guard acquisition; `find` does not acquire a
  second guard when one is already active.
- Fixes: for-in class-container hidden receiver is now declared in the outer block so
  exception unwind releases it (debug allocator leak in `for-in` + throw); MIR borrow-guard
  verifier seeds every reachable block so guards acquired outside the entry block are
  checked.
- Tests: new `vector_borrow_layers`, `vector_guard_acquire_fail`, `for_in_cursor_protocol`,
  `dynamic_array_no_guard`; updated `for_in_borrow_conflict`, `for_in_temp_cursor_ref`,
  `std_cursors`, `issue461_475_stdlib`; MIR verifier unit cases now use a legacy class
  container. Full CTest 340/340 (regression 1435/1435, pending+unwind), unit 653/653;
  clean build zero warnings; `muc --version` reports build 883.
- Performance/size: no L1 benchmark or linked-size comparison was run. Analysis only:
  fixed-storage arrays lose 8 header bytes (16-byte header, data offset aligned after 16) and
  all array guard checks; `Vector` element reads/writes lose the previous
  `__check_element_write` call and the automatic class-header check on `VectorState`
  methods, while `for-in`/local-ref protocol guards cost O(1) counter updates per loop or
  binding and structural mutators keep their existing O(1) guard check. No "faster/smaller"
  claim is made without L1 evidence.

#### build 882 — 2026-12-21

Bidirectional generic lambda inference (issue #451, decision 154).

- TypeTable/HIR: add builder-local `TypeKind::Inference` variables and `contains_infer`
  propagation for pointers, arrays, dynamic arrays, `Elements`, delegates/function pointers,
  variants, unions, generic structs/classes, and generic interface instances (inference-bearing
  instance shells keep fields/alternatives/declarations without layout or method/body emission
  until substituted). Substitution preserves outer `const`. Inference variables never reach
  final HIR/MIR; the HIR verifier rejects any leaked inference type or local/return type.
- Inference engine (`src/hir/builder/inference.*`): per-call evidence-ranked variable store
  (explicit > argument > expected > receiver), structural unification for pointers, arrays,
  delegates, variants and generic instances, variable-equality links that keep lower-priority
  target bindings tentative until finalization, type substitution, and journaled HIR type-slot
  replacement including expression/local/function types and queued body-entry bindings.
- Generic calls/methods: `resolve_generic_method` now receives the enclosing expected type;
  both function and method resolution build arguments against formal patterns containing
  inference holes, unify lambda/bare-constructor evidence, substitute bindings before
  signature instantiation, and share deferred target-dependent argument handling
  (`null`, `{}`, `[]`, bare `Ok`/`Err`/`None` when the formal type is a bare unresolved
  variable) preserving source evaluation order and pending-statement segments. Nested frames
  keep tentative bindings unresolved and only the root frame publishes final HIR types;
  constraints on inference-bearing arguments are deferred and checked against the substituted
  final type argument. Same-priority conflicts report once; lower-priority expected bindings are
  overridden by argument evidence and surface as ordinary conversion errors.
- Lambda/variant/expressions: expected delegate return types (including holes) drive lambda
  parameter/return checking and expression/block bodies; a bare inference target bound to a
  concrete delegate/function type supplies the lambda shape; bare `Some(x)` infers
  `Option<payload>` when the target is an inference variable; target-dependent expression
  builders resolve already-bound bare-variable targets without collapsing structured holes;
  variant payload checks run after payload substitution; ref/move argument binding and
  conversions unify inference patterns. Unresolved `null` targets are diagnosed instead of
  binding a type parameter to the null type.
- Tests: new regression `generic_inference_lambda`, `inference_deferred_args`,
  `generic_inference_nested`, `generic_inference_generic_types`, negative
  `generic_lambda_unbound`, `generic_inference_target_conflict`,
  `generic_inference_arg_conflict`, `generic_inference_nested_constraint`,
  `generic_inference_target_contradiction`; new unit tests
  `inference.type_table_tracks_inference_leaves`,
  `inference.bindings_respect_origin_priority`, `hir.infers_generic_lambda_return_types`.
  Full CTest 340/340 (regression 1431/1431), unit 653/653; `muc --version` reports build 882.
- Performance/size: lowering-only change; programs without unresolved generic parameters take
  the `contains_infer == false` fast path and emit byte-identical HIR/MIR/code. Inference work
  is a call-local unification/substitution pass; no runtime or stdlib code changes. No L1
  benchmark or linked-size comparison was run, so no faster/smaller claim is made.


Support reference/handle element types in `std.vector`.

- `Vector`/`VectorState`/cursor constraints accept every storable movable type:
  `T: movable(T) & (is_value(T) | is_reference(T))` (value types, class handles, interface/`dynamic I`
  values, dynamic arrays `T[]`, delegates, `Weak<T>`; `void`/`Elements<T>` still rejected).
- `construct_at`/`destroy_at` builtins accept handle slots: default construction writes null; value
  form copies (retains) or moves (transfers and zeroes source) handles; destruction releases the
  handle and clears the slot. `std.mem.alloc_object`/`free_object`/`alloc_object_array`/
  `free_object_array` drop the `is_value(T)` constraint so raw storage can hold handle slots.
- Codegen: dynamic-array release releases lifecycle handle elements through address-based
  release-at-address thunks (also fixing nested dynamic arrays and delegate/weak element leaks), and
  user-destructor struct array elements now go through the full destructor-plus-fields release path.
- Regression: `std_vector_handles` covers class handles (copy/first/find/clone/to_array/pop_back/clear,
  handle lifetime and validity after clear), dynamic-array elements (nested array release), capturing
  delegates (env release), weak handles and `dynamic I` interface values; all live/allocator counts
  return to zero. Full CTest 340/340, regression 1397/1397; `muc --version` reports build 879.
- Performance/size: handle-slot construction/destruction uses existing retain/release/RC paths;
  dynamic-array release adds a per-element release thunk only for lifecycle handle elements. No L1
  benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 878 — 2026-12-21

Close the remaining build-876 diagnostics and lifecycle findings across the compiler, stdlib, and
parser.

- Compiler: interface extension methods in the same `extend` block overload by signature (only
  same-signature duplicates are rejected); private extension visibility reports `E_SEMA_PRIVATE_ACCESS`
  instead of a spurious `use` hint; unit-qualified enum members (`uni.Enum.Member`,
  `std.uni.Enum.Member`) resolve in expressions and match patterns; local `ref`/`const ref` bindings
  accept ref-returning container `operator[]` initializers (rooted at the receiver); `for const ref`
  over a value-returning const `operator[]` binds a per-iteration temporary; for-in reports the
  actual `next()` return type when a cursor returns neither `Option<T>` nor `bool`; match reports one
  primary diagnostic when a non-copyable payload binding fails (error placeholder binding, suppressed
  secondary derived-copy error); `const ref` prvalue overload failures use the same range/addressable
  lvalue diagnostic as direct calls (with a bind-to-local hint);
  MIR initialization/check-availability/borrow-guard convergence budgets scale with block and local
  counts so large valid functions no longer hit a false non-convergence ICE.
- Codegen: aggregate release of a struct with a user destructor now runs the destructor and releases
  its fields (matching local scope drops), and aggregate retain is symmetric with release for
  manual-lifecycle structs; this fixes field leaks via `destroy_at`/containers/variants while keeping
  nested cursor adapters RC-balanced.
- Stdlib: `Vector.try_reserve` returns `false` for negative arguments; `String.repeat` throws
  `IndexError` for negative counts; `String`/`StringBuilder` self move assignment is a no-op;
  `StringBuilder.with_capacity`/`reserve` reject negative arguments with `InvalidOperationError`;
  `Locale.parse` offsets point at the first invalid subtag/trailing dash; grouped `use` items accept
  `as` aliases, reject duplicate items, and malformed multi-segment groups no longer emit a spurious
  `cannot resolve` directive error.
- Tests: new regression cases `issue441_444_stdlib_bounds`, `issue445_ref_binding_operator`,
  `issue446_for_const_ref_value`, `issue448_extension_overload`, `issue450_user_dtor_fields`,
  `issue452_qualified_enum`, `issue455_locale_offsets`, `issue456_group_use_alias`; negative cases
  `cursor_next_result`, `match_nocopy_payload_value`, `grouped_use_duplicate`,
  `private_extend_visibility`; full CTest 340/340, regression 1396/1396; `muc --version` reports
  build 878.
- Performance/size: front-end/MIR/codegen correctness and diagnostic fixes plus stdlib boundary
  checks; generated code for unaffected programs is unchanged except where user-destructor structs
  are released through aggregate release functions. No L1 benchmark or linked-size comparison was
  run, so no faster/smaller claim is made.

#### build 877 — 2026-12-21

Fix ownership, move, and reentrancy gaps in generic calls, variant payloads, match, Option/Result,
and `std.vector`.

- Generic by-value parameters now run the same argument adaptation as non-generic calls:
  copyability check, derived-aggregate move marker, and copy/move-hook materialization
  (`adapt_value_argument` shared by `build_argument` and `coerce_generic_call_args`). Passing a
  move-only lvalue to a generic by-value parameter is now a diagnostic instead of a bit copy.
- Variant payload construction checks copyability for non-move lvalues
  (`build_variant_payload`); `Some(lvalue)` of a move-only payload is a compile error.
- Const-ref arguments materialize a call-lifetime temporary when an `implicit` conversion applies
  (struct and class targets), and overload ranking accepts that conversion instead of reaching the
  HIR verifier with a mismatched address-of type.
- Variant match without by-value payload bindings (tag-only/wildcard/ref patterns, including
  const `is_some`/`is_none`) reads the scrutinee place directly instead of requiring a derived copy;
  short-circuit RHS temporaries are released inside the RHS block.
- Variant assignment from a prvalue uses the derived move constructor when available, enabling
  move-only payload reassignment (`q = Some(owned)`) including field destinations.
- MIR lifecycle fixes: call results of destructible variants/arrays are statement temporaries and
  dropped at statement end; local and compiler-temp transfers move variant/array shells; unwind
  pads drop owned manual-lifecycle parameters; return-path destructor detection recurses through
  variant/array fields; `HirRelease` clears the initialized bit to avoid double drops; indirect
  calls transfer manual-lifecycle temporaries.
- `std.option`/`std.result`: re-wrapped match bindings move their payload back into `Some`/`Ok`/
  `Err` so combinators work with move-only payloads (`option.mu`/`result.mu`).
- `std.vector`: `Vector`/`VectorState` require `T: movable(T) & is_value(T)` (class handles are
  rejected at the type argument with a user-level diagnostic); cursor self-move-assignment keeps
  its borrow guard; `retain` and `find` hold a read guard while predicates run so reentrant
  structural mutation throws `BorrowConflictError` and releases the guard on exceptions.
- Tests: new regression cases `issue429_generic_value_hooks`, `issue430_variant_nocopy_move`,
  `issue431_variant_array_temp_drop`, `issue432_implicit_const_ref`, `issue433_option_nocopy`,
  `issue434_variant_nocopy_assign`, `issue435_cursor_self_move`, `issue436_retain_guard`,
  `issue437_find_guard`; negative cases `generic_nocopy_arg`, `variant_nocopy_payload`,
  `vector_class_element`; `callable_ref_modes` updated to `move payload` for a move-only generic
  by-value argument. Full CTest 340/340, regression 1384/1384; `muc --version` reports build 877.
- Performance/size: front-end/MIR lowering and stdlib lifecycle fixes; generated IR for unaffected
  programs is unchanged apart from the extra read guards in `retain`/`find`. No L1 benchmark or
  linked-size comparison was run, so no faster/smaller claim is made.

#### build 875 — 2026-12-21

Allow interface extension methods (`extend I { ... }` / `extend I<T, ...> { ... }`).

- HIR: `extend` with a non-generic or generic interface target records static-dispatch,
  non-contract extension methods (not part of interface signatures/itable, invisible to
  `dynamic I`, no conformance/layout/ABI change). `Self` and target interface type
  parameters bind to the concrete receiver type and interface instance arguments;
  method-level type parameters and constraints are supported.
- Resolution and instantiation: `resolve_method` / `resolve_generic_method_decl`
  materialize matching interface extensions lazily per `(concrete receiver type, method
  declaration)` on first use, walking visible conformed interfaces and their supers.
  Concrete receiver members (including contract/default methods) shadow extension
  methods; hidden extension units report the missing `use` hint; duplicate declarations
  in one unit, arity mismatches, concrete generic interface instance targets, builtin
  type arguments to generic extension targets, `move` receivers on class receivers, and
  calls through `dynamic I` are rejected. Generic method bodies are instantiated through
  the existing generic method machinery, so `Self`-parameterized struct adapters such as
  `FilterCursor<T, Self>` chain finitely without recursive expansion.
- Tests: new `iface_extend_cursor` (struct cursor adapters `.filter(...).map(...)
  .to_array()`, move-receiver temporary chain, nested adapters, constrained generic
  code), `iface_extend_basic` (non-generic/inherited interfaces, const/class receivers,
  shadowing, `Self` return), `iface_extend_xunit` (cross-unit visibility), and negative
  `iface_extend_duplicate`/`iface_extend_arity`/`iface_extend_concrete_instance`/
  `iface_extend_dynamic`/`iface_extend_move_class`. Full CTest 340/340 and regression
  1364/1364.
- Performance/size: front-end-only; interface extension methods lower to ordinary
  monomorphized functions at call sites, with no itable/codegen/runtime changes. No L1
  benchmark or linked-size comparison was run.

#### build 874 — 2026-12-20

Allow `implicit` conversion constructors on classes.

- HIR: `implicit` single-parameter constructors are accepted on classes as well as
  structs (union/variant still rejected; the parameter must be by value or `const ref`).
  Explicit class construction spelling is unchanged: only `new C(...)` constructs a
  class object; an implicit conversion site allocates and constructs through the
  existing class `HirConstruct` lowering, equivalent to `new C(arg)`.
- Conversion lowering: `can_implicitly_convert` and `try_implicit_conversion` now accept
  class targets, including `Elements<T>` view construction and empty array literals
  (`Vector<int> v = [1, 2, 3];` / `[]`). Private implicit constructors are skipped
  outside the owning type. Assignment, operators, generic constraints, `as`, interface
  conformance, and `auto` remain excluded; class conversion temporaries follow normal
  handle RC cleanup.
- Tests: new `implicit_class` regression (local/argument/return/array/const-ref/int/
  explicit construction, Elements and empty literals, generic class implicit
  constructor, leak check) and negative `implicit_class_assignment` /
  `implicit_class_chain`. Full regression 1356/1356 and CTest 340/340.
- Performance/size: front-end-only; existing programs emit the same IR. An implicit
  class conversion lowers to the same allocation + constructor call as an explicit
  `new C(arg)`. No L1 benchmark or linked-size comparison was run.

#### build 873 — 2026-12-20

Support grouped `use` declarations such as `use std.{vector, map};`.

- Parser: each `use` item may be a unit path (optionally `as alias`) or a grouped
  import `prefix.{seg, ...}` with an optional trailing comma. A group expands to one
  independent import per listed unit, so it can appear in the existing comma-separated
  list (for example `use cstd.stdio, std.{mem, interfaces};`). Leading relative dots
  apply to the prefix, group items must be single unit segments, and a group cannot
  carry an `as` alias.
- Directive splicer: records every expanded unit in text order for later `#if` unit
  constants/type probes and `std.comptime` visibility; group braces are no longer
  mistaken for a top-level content scope.
- Tests: new `use_group` and directory-based `use_group_rel` regressions; negative
  `use_group_alias` and `use_group_empty`. Full regression 1356/1356 and CTest 340/340.
- Performance/size: front-end-only syntax expansion; existing programs emit identical
  tokens/HIR and no runtime or codegen change. No L1 benchmark or linked-size comparison
  was run.

#### build 872 — 2026-12-20

Add the generic typed formatting contract (`std.core.fmt.IFormattable`) and `std.fmt` free
functions, and wire custom types into f-string lowering.

- New prelude unit `libs/std/core/fmt.mu`: `public interface IFormattable { String
  to_string() const; }`; added to the implicit prelude set (`std.core.string`,
  `std.core.fmt`, `std.option`, `std.result`) so every unit can conform without an
  explicit `use`.
- New `libs/std/fmt.mu`: `to_string` free-function overloads for `String`, `bool`, all
  integer types, `char`, `float`, `double`, plus the generic
  `to_string<T: IFormattable>(T value)` entry. Default output matches the existing
  f-string defaults (decimal integers, `true`/`false`, enum underlying integer, `f`
  floating format).
- `libs/std/core/string.mu`: `String.to_string() const` identity copy (heap/static
  backing shared), used as the `String` `IFormattable` witness.
- Compiler: builtin formattable types (`String`, scalars, enum) satisfy
  `IFormattable` through intrinsic conformance; generic constraint checking accepts
  them; a generic body's `value.to_string()` is lowered to builtin formatting only in
  the instantiated-generic context, while ordinary code still rejects method calls on
  scalars. f-string interpolation of a user type checks visible `IFormattable`
  conformance, calls its member `String to_string() const` (address/borrow for lvalue
  values, materialized temporary for rvalues, handle for classes), then applies the
  existing generic fill/align/width layout. Custom-type-specific format specifiers
  remain compile-time errors; missing conformance reports `E_SEMA_UNSUPPORTED` with an
  implementation hint.
- Tests: new `std_fmt` and cross-unit `std_fmt_xunit` regressions, negative
  `fstring_custom_spec_rejected`; existing `issue279_fstring_struct_rejected` continues
  to reject unformattable structs. Full regression and CTest run before commit.
- Performance/size: no L1 benchmark or linked-size comparison was run; builtin f-string
  lowering still uses the existing `String.__format_*` / `__pad` helpers, and
  `std.fmt` functions are linked only when the unit is used. No ABI/layout change.

#### build 850 — 2026-12-18

Align parser and interface lowering with the 0.1 grammar and spec chapters.

- Parser: accept `unsafe delegate (...)` type syntax (06 S06.4.R01.7); split relational
  and equality precedence and reject chained comparisons while allowing parenthesized
  comparisons (04 S04.3.R01); parse interface generic constraints and `<N: isize>` value
  parameters (09 S09.3.R01.4, 10 S10.3.R02/R10); accept `unsafe` methods in interface
  declarations and `extend` bodies (06 S06.1.R01.8, 12 S12.3.R02.2); accept `Self` as a
  primary type-name expression (04 S04.1.R01.1).
- AST/HIR: `InterfaceMethodDecl` and `InterfaceSig` carry `is_unsafe`; conformance and
  static-member matching distinguish unsafe methods, and dynamic/static/extension calls
  require an `unsafe` block. Generic interfaces now instantiate with type constraints and
  const value parameters, check constraints at instantiation, keep value arguments in type
  identity/display, and propagate type/value bindings into synthesized default method
  bodies (including `Self` construction).
- Tests: parser unit tests for unsafe delegate, comparison chaining, interface generic
  constraints/value parameters, interface/extend unsafe methods, and `Self`; HIR unit tests
  for these features; regression cases `iface_generic_value`, `iface_unsafe_methods` and
  negative cases `cmp_chain`, `delegate_unsafe_call`, `iface_generic_constraint`,
  `iface_unsafe_impl_mismatch`. Unit 646/646, regression 1292/1292, CTest 340/340.
- Performance/size: parsing and sema-only changes; existing programs emit the same IR.
  Interface `is_unsafe` and generic value bindings are compile-time metadata. No L1
  benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 849 — 2026-12-18

Finalize `for move` semantics (decision 140; 05 S05.2.R04.1/R04.4/R04.19, 07 S07.4.R02.11).

- `for move x` now requires a movable element type (`type_movable`), rejecting `nomove`
  elements in array, container, and cursor paths.
- The loop variable `x` is a fresh owned local per iteration: lifecycle-hook elements call
  the move constructor into a body-local `x`, handles move into it, and plain scalar/POD
  elements are copied then zeroed at the source. Each iteration destroys `x` on every exit
  path.
- Container source state is defined and implemented: length/slots stay in place; moved-out
  scalar/POD slots are zeroed (including behind cursor/container `ref` returns); handle
  slots become null; hand-written move hooks define their source state. Struct containers
  iterate the original storage instead of a by-value snapshot for move bindings.
- Range `for move` remains allowed and behaves like `for x` (fresh values, no source slot).
- Tests: updated `for_move`, `for_move_hook`, `for_move_hook_containers` (source zero/null
  checks, move-ctor and per-iteration destructor counts); new negative `for_move_nomove`.
  CTest 340/340.
- Performance/size: existing programs not using `for move` are unchanged. `for move`
  bodies add one source-zero store per plain scalar/POD element and declare the binding
  inside the loop body instead of an outer slot; no L1 benchmark or linked-size comparison
  was run, so no faster/smaller claim is made.

#### build 848 — 2026-12-18

Support move-only captures in `para` / `para for` (16 S16.1.R06.4, S16.2.R02.3).

- `validate_para_captures` now requires `sendable & (copyable | movable)` instead of
  `copyable`; ref bindings are rejected, and const move-only sources cannot be moved.
- Capture metadata records per-capture move flags and copy/move constructor hooks. Copyable
  captures use the copy hook when declared (otherwise byte copy + aggregate retain);
  move-only movable captures transfer ownership into the task env and mark the source
  moved-from, so a second capture/use of the same local is a compile error. `para for`
  rejects non-copyable outer captures (one value per element), while `for move` elements
  move into each task env.
- The lifted section prologue transfers env fields into the lifted locals via the move hook
  or MIR storage transfer, and `env_drop` releases every field through the generic
  release path (including derived aggregates and weak-capture flags).
- Tests: positive `para_move_capture`, `para_for_move_capture`; negative
  `para_move_double_capture`, `para_nomove_capture`, `para_ref_capture`,
  `para_for_outer_move_capture`, `para_const_move_capture`. Regression 1283/1283,
  CTest 340/340.
- Performance/size: capture construction and env drop now call existing lifecycle hooks
  where needed; no L1 benchmark or linked-size comparison was run, so no faster/smaller
  claim is made.

#### build 847 — 2026-12-18

Allow `#if` at `match` arm-list boundaries, wrapping one or more complete arms (decision 139).

- Directive splicing tracks active selected arms with empty content and their source spans;
  the match parser rejects an empty selected arm in a match arm list, while empty arms at
  other positions remain allowed by 18 S18.3.R02.5.
- Match arm checks: pattern tokens, guard boundaries, colon and body first token must share
  the arm header's directive arm; a split pattern/guard/colon/arm body is a compilation error
  (18 S18.4.R01/R02.8). Nested conditional statements inside a block arm body remain allowed.
- Statement directive guards now check statement start vs last token (skipping trailing `;`)
  rather than requiring every token in a range to share one arm, so nested conditional match
  expressions inside declarations/returns are accepted while wrapped/split expressions still
  fail.
- Tests: positive `if_match_arms`; negative `if_match_split_pattern`, `if_match_split_guard`,
  `if_match_split_body`, `if_match_empty_arm`; updated `if_dead_valid` to declaration-level
  conditional instead of expression-position `#if`. Unit 637/637, regression 1276/1276,
  CTest 340/340.
- Performance/size: parser-only checks; no codegen/runtime change. No L1 benchmark or
  linked-size comparison was run, so no faster/smaller claim is made.

#### build 846 — 2026-12-18

Sync compiler implementation with the 2026-12-18 spec decisions (decision 138).

- `#if` position checks: spliced tokens record their selected arm; the parser rejects
  conditionalized visibility modifiers, parameter/signature lists, generic parameter lists,
  conformance lists, type positions, expression positions and split function/type/method
  headers (18 S18.4.R02.5–7). New negative regressions `if_split_param`,
  `if_split_generic`, `if_split_conformance`, `if_split_type`, `if_split_visibility`,
  `if_split_expression`, `if_split_expression_mid`, `if_split_function_signature`.
- C++ overload-resolution mode tie-breaks: by-value versus any reference mode is ambiguous
  on an exact match; `ref` beats `const ref`, `move` beats `const ref`; updated
  `generic_overload_same`, `generic_method_overload`, `interface_overload`, and added
  `overload_value_vs_constref_ambiguous`.
- Dynamic arrays always use non-atomic RC; `String` heap owner moved into a private
  `StringBuffer` shared class (atomic ARC in parallel builds) so `T[]` no longer shares the
  atomic array header. Over-aligned dynamic array elements are supported by aligning the
  data offset to the element alignment; `align_heap` and `align_slice_init` are now positive
  cases.
- Loader requires program entry files in a library top-level directory (e.g. `a/main.mu`);
  implicit-root exception kept. `cli_check_prelude` passes `-I libs/std`; new loader unit
  test covers the subdirectory rejection.
- Generic extension methods on generic types are checked at instantiation time
  (S10.6.R06.6 / S12.4.R06.2); `option_nomove` no longer imports `std.option` for its
  unused move helpers.
- `this->` member access is rejected with a diagnostic (`this` is a reference; use
  `this.f`); fixtures updated and new negative `this_arrow`.
- Tests: unit 637/637, regression 1271/1271, CTest 340/340.
- Performance/size: array RC updates are now plain loads/stores; long owned `String` values
  additionally allocate one `StringBuffer` shared-class object. No L1 benchmark or
  linked-size comparison was run, so no faster/smaller claim is made.

#### build 845 — 2026-12-18

Add `unsafe union` and shrink String SSO from 32 to 24 bytes with String-managed lifecycle
hooks (decision 137; revises decision 136).

- `unsafe union` (named and anonymous) may contain managed/RC or hook-bearing members as
  explicit opt-in raw storage: no active-member tracking, no automatic member hooks/RC,
  non-copyable/non-movable as a type, and member read/write/switching require `unsafe`.
  Ordinary `union` stays POD/`union_member_safe` only. An aggregate containing an
  `unsafe union` cannot use derived lifecycle and must declare its own complete manual hooks.
- `std.core.string` `String` layout is now 24 bytes: `{isize meta; unsafe union { char[16]
  inline_buf; char* static_data; StringHeap heap; }}` with private `StringHeap { char[]
  owner; char* data; }`. `String` implements manual copy/move constructors, copy/move
  assignment, and destructor, managing the union's RC owner through ordinary
  `owner = null`/`owner = other`, clearing union bytes before switching representation and
  zeroing moved-from `meta`.
- Compiler/toolchain hooks: manual lifecycle calls for const-qualified struct fields,
  constructor arguments, and conditional-expression temporary transfer; const-qualified
  struct/variant locals now run destructors on return and unwind/resume paths (previously
  skipped, fixed with const-compatible pointer views). HIR/MIR unsafe-union read/write
  checks; ordinary union restrictions unchanged.
- Tests: new regression `sso_string`, `unsafe_union_basic`, and `const_dtor`; negative
  `string_helper_needs_use`, `union_managed_requires_unsafe`, and
  `unsafe_union_access_requires_unsafe`; `string_layout`/`if_sizeof_imported` expect 24
  bytes. Unit 636/636, regression 1242/1242, CTest 340/340; clean build zero warnings.
- Performance/size: `sizeof(String)` shrinks 32 -> 24 bytes (back to the original layout
  size); short-string literals/concatenations/substrings remain inline, long literals stay
  static views and long owned strings keep one RC owner array. No L1 benchmark or
  linked-size comparison was run, so no faster/smaller claim is made beyond the layout
  size itself.

#### build 844 — 2026-12-18

Split the String core into `std.core.string`, implement SSO, and move high-level String API out
of the implicit prelude (decision 136).

- Prelude units are now a fixed core set (`kPreludeUnitNames`, currently `std.core.string`)
  instead of one hardcoded `std.string`; the loader and directive-layout probe import the set
  implicitly and deduplicate `use` edges; lazy body building accepts a set of units, and
  explicitly imported `std.string` is also built on demand.
- `libs/std/core/string.mu` defines `String` and its SSO layout (32 bytes:
  `{char[] owner; isize meta; union { char[16] inline_buf; char* ext; }}`: short strings (<=16 bytes)
  inline, long literals use an immortal static view, long owned strings keep an RC `char[]`
  owner; copy/move/assignment use derived field lifecycle; inline substrings copy, heap/static
  substrings share backing. The compiler-facing contract remains layout-agnostic and now also
  includes `__message_len`/`__message_data` for uncaught-exception reporting.
- `libs/std/string.mu` becomes an explicit `use` unit: `extend String` high-level methods
  (`char_at`/`cstr`/`concat`/`trim`/`to_ascii_lower`/`split`), free helpers
  (`starts_with`/`ends_with`/`index_of`/`contains`/`repeat`), and `StringBuilder`. Core
  statics/layout-dependent primitives (`from_bytes`, `substr`, `__from_owned`) stay in
  `std.core.string`.
- Codegen uncaught-exception message extraction calls the String contract methods instead of
  reading `message` object fields (`data`/`len`); both contract methods stay eager under lazy
  prelude body building.
- Tests: new regression `sso_string` and negative `string_helper_needs_use`; existing tests
  using moved high-level helpers add `use std.string;`; `string_layout` and
  `if_sizeof_imported` update the `sizeof(String)` expectation from 24 to 32; minimal unit-test
  String prelude adds the message-contract methods. Unit 636/636, regression 1238/1238,
  CTest 340/340; clean build zero warnings.
- Performance/size: `sizeof(String)` grows 24 -> 32 bytes; short strings (including short
  literals and small concatenations/substrings) avoid heap allocation, long strings keep the
  previous owner-array behavior, and prelude compilation no longer includes high-level
  methods/free helpers. No L1 benchmark or linked-size comparison was run, so no
  faster/smaller claim is made.

#### build 843 — 2026-12-18

Add compile-time static data constants and the `embed("path")` built-in (decision 135).

- `embed("path")`: compile-time builtin (same family as `sizeof`/`get_define_*`, not a
  preprocessor directive and not a user `constexpr` function). Plain/raw literal path
  resolved relative to the declaring source file; missing/empty/unreadable files are
  compile errors. Yields `const byte[N]` with the file's raw bytes (N compile-time known);
  usable in unit-level static data initializers and in function expressions (internal
  read-only global reference).
- Unit-level `const T[N]` / `const auto` with a constant array literal (including range
  fill) or `embed` initializer become compile-time static data constants: read-only static
  storage initialized at compile time, with address/storage, no runtime unit init/cleanup,
  and no `use`-position or forward-dependency constraints. Non-constant array initializers
  remain runtime-initialized unit objects.
- Unit-level `const auto name = expr;` infers simple-scalar manifest constants or static
  data constants. Unit-level `unsafe T x = expr;` with a constant scalar/static-array
  initializer becomes mutable static data instead of a runtime-initialized unit object;
  non-constant initializers still use the runtime unit-object lifecycle (decision 130).
- HIR/MIR/codegen: `GlobalInitializer`/`MirGlobalInitializer` gain a `Bytes` kind (raw
  object bytes, scalar elements little-endian); `DefinedGlobal` carries `is_const`; codegen
  builds LLVM constants from bytes recursively and emits read-only globals as `constant`.
- Tests: new regression `embed_basic`, `embed_cross`, negative `embed_size_mismatch`,
  `embed_write_const`; updated `unit_init_position`/`unit_init_forward_dependency` to use
  non-constant initializers (constant initializers no longer enter runtime init order);
  new unit tests `hir.lowers_static_unit_data` and `codegen.emits_static_unit_data_global`;
  updated `hir.lowers_runtime_unit_initializers`. Unit 636/636, regression 1236/1236,
  CTest 340/340; clean build zero warnings.
- Performance/size: existing programs are unchanged unless a unit const/var previously
  runtime-initialized from a constant initializer now becomes static data (removes init
  code). Static arrays emit one constant global instead of per-element stores in unit init;
  embedding reads the file once at compile time and emits no runtime decode/allocation. No
  L1 benchmark or linked-size comparison was run, so no faster/smaller claim is made.

#### build 842 — 2026-12-17

Implement the revised operator derivation rules (decision 134) and extend static interface
defaults over retroactive conformance.

- Operator derivation (`src/hir/builder/operator.cpp`): `==` is no longer derived from `<`;
  `!=` derives only from `==`; `<=`/`>=` derive from `<` and `==` (`a < b or a == b`,
  `b < a or a == b`) instead of negating a reversed/ordered `<`; `>` still derives from `<`.
  Derived comparisons evaluate each operand once in left-to-right order (rvalue operands and
  place indices are stabilized before the derived calls). Removed the legacy member-operator
  comparison derivation path.
- Retroactive conformance (`src/hir/builder/conformance.cpp`,
  `src/hir/builder/extension_evidence.cpp`): `extend T with I` accepts static interface
  members with default bodies without requiring a matching member on `T` and synthesizes the
  static defaults for `T`; bodyless static requirements still require a matching
  declaration-site member.
- Tests: new regression `derive_compare_rules` (partial order, NaN-like unordered values,
  single evaluation and left-to-right ordering for rvalue and indexed operands) and negative
  `derive_equal_from_less` / `derive_le_requires_eq`; updated the static-operator unit test
  and `operator_overload` fixture; new positive `extend_static_default`,
  `static_interface_default_multi`, and negative `extend_static_bodyless`. Unit 634/634,
  regression 1232/1232, CTest 340/340.
- Performance/size: front-end lowering only; derived comparisons lower to direct `<`/`==`
  operator calls instead of a negated operator, with temporaries only for non-place operands
  and place indices; no runtime, layout, ABI, or stdlib change. No L1 benchmark or
  linked-size comparison was run, so no faster/smaller claim is made.

#### build 841 — 2026-12-17

Enforce retroactive conformance evidence rules (S12.3.R04/R05, S12.4.R03, S15.6.R02).

- HIR evidence model: `extend D with I` declarations are lowered in their declaring unit
  and recorded as evidence (target, interface, expanded supers, declaring unit, declaration
  visibility, span) instead of raw interface expressions merged into the target type.
  Evidence collection runs at declaration time; declaration-site checks report
  `E_EXTEND_ORPHAN` when neither the target nor the interface belongs to the declaring
  library (generic instances by template library; builtin/prelude types by `std`), and
  `E_SEALED_IFACE_EVIDENCE` for cross-library sealed families. Both diagnostics are emitted
  when both rules are violated. Generic `sealed interface` instances track sealed status and
  family membership; declaration-site and generic-instance conformance share the sealed
  check.
- Evidence visibility: conformance queries (`T: I` constraints, `dynamic I` conversion,
  `is`/`as`/`match`, explicit interface calls, static-default and promoted-member lookups)
  combine intrinsic conformance with evidence visible from the use-site unit under effective
  visibility, library gate, and direct `use` edges (`use` is not transitive). Generic
  constraint checks in call resolution judge evidence visibility at the call site while
  lowering type names in the template's declaration unit. Unsatisfied constraints whose
  matching evidence exists but is hidden add a note naming the declaring unit and whether it
  is private, internal to another library, or requires a direct `use`.
- Duplicates: duplicate evidence in the same unit, evidence duplicating the target's own
  declaration-site conformance, and cross-unit evidence whose visibility domains overlap are
  rejected with `E_SEMA_DUPLICATE_NAME`; disjoint-visibility duplicates remain legal.
  Interface visibility for evidence is checked from the declaring unit. Evidence does not
  synthesize static interface members (S12.3.R02.2).
- Tests: new regression case `extend_evidence_visibility` and negative cases
  `extend_orphan_cross_library`, `extend_orphan_and_sealed`,
  `extend_sealed_cross_library`, `extend_sealed_generic_interface`,
  `extend_orphan_generic_interface`, `extend_sealed_builtin_type`,
  `extend_evidence_private_cross_library`, `extend_evidence_internal_cross_library`,
  `extend_evidence_not_transitive`, `extend_evidence_duplicate_own`,
  `extend_evidence_duplicate_cross`.
- Performance/size: front-end HIR only. Emitted code and runtime behavior for existing
  programs are unchanged; runtime-conformance tables may add entries only for previously
  accepted evidence, which now follow the same member resolution path. No L1 benchmark or
  linked-size comparison was run, so no faster/smaller claim is made.

#### build 839 — 2026-12-17

Implement unified block value rules and `unsafe` value blocks (decision 131).

- Parser: the final simple statement directly before `}` may omit its trailing `;` in every
  block (non-final statements still require `;`; standalone `;` remains an error); `match`
  statement and expression arms share block-or-single-statement syntax, with `:` followed by
  `{` always a block arm; `para` expression sections and `para for` expression bodies parse as
  blocks and take the final value statement; `unsafe { ... }` parses in value-form expression
  context only at the whitelisted positions (local declaration initializer, simple `=`
  assignment RHS, `return` operand), rejecting nested/subexpression/parenthesized uses with
  `E_UNSAFE_VALUE_CONTEXT`.
- AST/HIR/MIR: `UnsafeValueExpr`, unified `MatchArmAst` (`body`/`single`), `ParaSectionAst`;
  value-block lowering keeps the block's lexical scope, evaluates the final value statement
  before drops, and preserves copy/move hook semantics; match block and single-statement arms
  yield values through the same path; `para` sections evaluate preceding statements and the
  tail value in one scope; nested `match`/`para` expressions are accepted as final value
  statements; MIR block-scope collection now walks nested statement groups (so value-block
  result declarations and hook-initialized locals are dropped at the right scope exit).
- Diagnostics: `E_MATCH_ARM_NO_VALUE`, `E_UNSAFE_VALUE_CONTEXT`, `E_UNSAFE_VALUE_MISSING`;
  updated `E_PARA_SECTION_TYPE` / `E_PARA_FOR_RESULT` checks and messages.
- Tests: new positive regression cases `value_blocks`, `value_blocks_more`,
  `value_blocks_extra`, `value_blocks_string`, `value_blocks_dtor`, `value_blocks_tail`;
  obsolete parse-error fixtures `match_mixed_forms` / `match_stmt_no_brace` moved to positive
  cases; new negative cases for unsafe value missing/context/nested, match arm missing value,
  `para` section/`para for` missing value, and non-final missing semicolon; parser unit test
  updated. Unit 633/633, regression 1175/1175, CTest 340/340.
- Performance/size: not affected for existing programs — value-form blocks lower to the same
  HIR statements and MIR operations as the equivalent inline code, unified `match` arm parsing
  preserves the existing HIR for previously valid forms, and no runtime, stdlib, layout, or C
  ABI path changed. No L1 benchmark or linked-size comparison was run, so no faster/smaller
  claim is made.

#### build 838 — 2026-12-17

Fix struct default member initializers to share the class initialization model.

- `HirStructLiteral` carries an optional pointer-to-struct local bound by MIR lowering to the
  literal destination before fields are stored; struct default member initializers read
  earlier fields through it instead of a zeroed temporary `$dmi_self`.
- Brace literals (`{}` / `{ a = 5 }`), aggregate construction (`S(...)`), and default-value
  construction all use the destination binding, so chained const field initializers see
  the real values.
- Default member initializers (struct and class) now reject references to the same or later
  fields with `E_SEMA_UNKNOWN_NAME` (S11.2.R01.7).
- Regressions: `struct_dmi_fields`, `struct_dmi_forward`, `struct_dmi_self`.
- Tests: unit 632/632, regression 1162/1162, CTest 340/340.

#### build 837 — 2026-12-17

Fix review-batch issues for const interface views, dual-view subscripts, class `is`/match
bindings, generic array inference, interface hierarchy conflicts, and instance generic
methods.

- `const I` / `const dynamic I` interface calls now reject non-const methods with
  `E_SEMA_CONST_METHOD`; const receivers indexing only a mutable `operator[]` report
  `E_SEMA_CONST_METHOD` instead of a verifier ICE.
- `operator[]` allows const/mutable dual views and selects the view by receiver constness;
  other operators keep duplicate-signature rejection.
- Class-target `is` bindings (`if c is C x`) are accepted with null/test semantics matching
  plain `is`; class/interface match statements whose arms all return with an `else` are
  recognized as returning on all paths.
- Generic `T[]` inference rejects static-array arguments with a source
  `E_SEMA_TYPE_MISMATCH` instead of producing a verifier ICE.
- Multi-inheritance interfaces with conflicting inherited non-virtual or mixed
  virtual/non-virtual methods report `E_IFACE_MULTI_UNRESOLVED` /
  `E_IFACE_MIXED_REQUIRES_OVERRIDE` even without a child declaration.
- Generic class instance methods may declare method-level type parameters (S10.3.R05),
  registered like static generic methods with outer type bindings.
- Interface `is` binding: if-condition temporaries are released before entering branches,
  removing the 16-byte per-call leak on early `return`/`break`/`throw` from the binding scope.
- Windows SEH unwind: install an unhandled-exception filter that reports the current Mulan
  exception when an unmatched catch resumes past the last frame, so unwind mode prints
  `uncaught <type>[: <message>]` instead of terminating silently. Regression:
  `uncaught_unmatched_catch` (default/pending).
- Tests: unit 632/632, regression 1159/1159, CTest 340/340.

#### build 836 — 2026-12-16

Fix reopened regression issues in uncaught diagnostics, directive constants, declaration-order
bounds, and sibling-bound inference.

- Uncaught exception diagnostics: `RaiseExceptionStmt` carries an optional format/message and
  integer operands; bounds checks report `index N out of bounds for length M`, arithmetic checks
  report the failed operation, and thrown classes with a `message` field (`String` or
  `const char*`) expose it. Unwind runtime (`muc_rt_throw_msg`, `MUC_RUNTIME_VERSION` 4) and
  pending-lowering state both print `uncaught <type>[: <message>]`; `AssertionError` reports
  `assertion failed at <file>:<line>:<column>`. Regressions: `uncaught_bounds_message`,
  `uncaught_arithmetic_message`, `uncaught_user_message`; existing uncaught expectations updated.
- Directive manifest constants: same-unit recording and cross-unit loader export support
  `float`/`double` constants and public enum members (`Color.Red` and `Red`, unit-qualified
  `dep.Color.Red`/`dep.Red`); directive arithmetic handles floating operands. Regressions:
  `if_float_const`, `if_enum_member`, `if_enum_xunit`.
- Declaration-order array bounds: `predeclare_manifest_consts` registers simple built-in scalar
  manifest constants before struct bodies and unit variables lower, so `const int N = ...;`
  can size struct fields and unit-level arrays. Regression: `const_bound_decl`.
- Generic sibling constraints: `infer_constraint_bindings` binds unbound sibling parameters from
  nominal conformance evidence (e.g. `T: IIter<U>` with `It : IIter<int>`) for free functions,
  methods, and type-guessing; generic interface instances record their name/type arguments, and
  `guess_expr_type` no longer lowers return types with unbound parameters. Regression:
  `generic_sibling_bound_param`.
- README: version/build line now references `VERSION` instead of a hand-written stale number.
- Relative `use`: parser accepts `..`/`...` leading dot tokens, directive splicing passes the
  full dotted spelling to the loader, and `resolve_use` handles relative sibling/parent
  resolution and library-root escape checks; short unit-stem qualifiers resolve imported
  relative units. Regressions: `use_relative`, `use_relative_escape`.
- Tests: unit 632/632, regression 1156/1156, CTest 340/340.

#### build 835 — 2026-12-16

Fix static-array default-construction unwind cleanup and generic duplicate-method checks.

- MIR lowering: static-array locals initialized from array literals with destructible leaves
  now track a runtime count of constructed elements. Scope drops, exception landing pads,
  function resume pads, pending-exception checks, return-path drops, and temporary releases
  destroy only elements `0..count-1` (with constant-index guards) and reset the count, so a
  throwing element constructor neither leaks the completed prefix nor destroys
  unconstructed storage in same-function or cross-function unwinding. Regression:
  `array_default_unwind` covers first/second element throws in both boundaries.
- Generic type instantiation: duplicate method detection now uses the same
  `same_method_signature` rule as non-generic declarations (const receiver is not an
  overload dimension), including overload extras and static overloads, and reports
  `E_SEMA_DUPLICATE_NAME` at the duplicated method declaration instead of deferring to
  ambiguous-call diagnostics. Regressions: `generic_duplicate_const_overload`,
  `generic_duplicate_ref_overload`, `generic_duplicate_static_overload`.
- Tests: unit 632/632, regression 1146/1146, CTest 340/340.

#### build 834 — 2026-12-16

Make `c"..."` literal expressions `const char*` (01 S01.7.R01/R06 consistency).

- HIR literal typing (`expr_literal.cpp`, `expr_type.cpp`) now produces pointer-to-const-char
  instead of `char*`; HIR/MIR verifiers require a const-char pointer, and the generated
  `String.__from_static` call operand uses `const char*`.
- Update regression tests that used `c"..."` as `char*` (`empty_struct*` helpers now take
  `const char*`; `step4_fixes` pointer arithmetic keeps `const char*`); add negative case
  `cstr_c_literal_const` for implicit `const char*` to `char*` rejection.
- Spec sync: decision 129, 01 S01.7.R01/R06, 02 S02.3.R04.7, and 11 S11.1.R01 clarify that
  c literals are read-only `const char*`, only add-const pointer conversion is implicit, and
  removing const requires explicit `as` (writing read-only storage is UB).
- Tests: unit 632/632, regression 1142/1142, CTest 340/340.

#### build 833 — 2026-12-16

Preserve C `const` qualifiers in generated `cstd` bindings.

- `tools/cstdgen/extract_gcc.py`: keep `const` when normalizing C types (strip only
  `volatile`/`restrict`/nullability qualifiers); map leading/trailing base `const` to the
  Mulan `const T` base type so `const char *` / `const wchar_t *` become `const char*` /
  `const wchar_t*` in parameters and returns; update the `__compar_fn_t` typedef mapping to
  `(const void*, const void*) => int`. `extract_clang.py` updates the Darwin `strtoul` /
  `wcstoul` special signatures to const inputs.
- `tools/cstdgen/README.md`: document the const preservation rule (and that pointer-level
  const is dropped because Mulan has no separate pointer qualifier).
- Regenerate `libs/cstd`: all 16 units across Windows, Linux, and macOS arms now expose
  const-correct read-only inputs and returns, so `const char*` callers no longer hit
  `E_SEMA_TYPE_MISMATCH` on `fopen`/`printf`/`strlen`/`strchr`/etc.; `char*` and `c"..."`
  callers still convert by the add-const pointer rule.
- Tests: add regression case `cstd_const_args`; `check_drift.py` passes for Windows and
  Linux; cstd smoke check/run passes; CTest 340/340; regression 1141/1141.

#### build 832 — 2026-12-16

Register and emit the complete spec-19 diagnostic catalog.

- Diagnostic registry (`src/diag/diagnostic.{hpp,cpp}`): add all missing spec-19 diagnostic
  IDs (layout, packed fields, named arguments, borrows/ref-return roots, match exhaustiveness,
  interface overrides, error/catch targets, unit constants and unsafe unit variables,
  question expressions, directives, default parameters, concurrency visibility). Remove the
  obsolete `W_WARNING_DIRECTIVE`, `H_HINT_DIRECTIVE`, and `E_ASSERT_FAILED` entries; `#warning`/
  `#hint`/`#assert` now use `W_DIRECTIVE_WARNING`, `N_DIRECTIVE_HINT`, and `E_ASSERT_FALSE`.
- Parser/HIR/loader/directive checks: route the existing failures—and add the missing checks
  for signature visibility leaks, explicit interface call targets, unsafe-block activity,
  catch-rethrow-only warnings, sync guard/payload capabilities, unit path/name/duplicate
  validation, layout alignment validation, and named/default arguments—to the specific IDs.
- Tests: update regression error expectations (52 files) and CLI/unit expectations; add
  loader, directive, and HIR coverage for the rerouted diagnostics. Unit 632/632, regression
  1140/1140, CTest 340/340, clean build zero warnings.
- CI fixes: include the process id in compiler temporary object and `muc test` temporary
  directory names so concurrent parallel builds cannot overwrite each other's objects; sys-
  gate runtime tracks lock depth and provides `muc_task_yield` when the x86_64 task runtime
  is unavailable (shared-class `lock` no-yield debug check now terminates on arm64 and in
  gate-only programs).
- Performance / size evidence: diagnostic-only changes; generated code and runtime are
  unchanged. No L1 benchmark or linked-size comparison was run.

#### build 831 — 2026-12-16

Allocation-failure path raises `OutOfMemoryError` without allocating (14 S14.3.R02.4).

- MIR/lowering: `AllocateStmt` carries an `oom_fail` block (checked by the verifier and
  initialization/borrow analyses); `new C(...)` lowers an `OutOfMemoryError` raise for a
  null `muc_rt_alloc` result, with the unowned destination temp not yet released by cleanup.
- Exception codegen/runtime: compiler-generated `OutOfMemoryError` raises use a module
  static immortal payload object (`__muc_oom_object`, class header flags bit 0 = static)
  and `muc_rt_throw_oom`, whose exception record comes from an 8-slot preallocated pool
  instead of `malloc`. `muc_rt_retain`/`muc_rt_release`/class drop skip static objects;
  `MUC_RUNTIME_VERSION` is bumped to 3. The pending-EH path is unchanged.
- Tests: new codegen unit test checks the `new` null branch, the static OOM payload, and
  `muc_rt_throw_oom`; new regression `oom_preallocated` triggers repeated and rethrown
  allocation failures and verifies `catch (OutOfMemoryError)`/`catch (Error)` in both
  unwind and pending modes. CTest 340/340, unit 632/632; clean build zero warnings.
- Performance / size evidence: the `new` success path adds one null compare and branch;
  existing allocations, object layout, and exception records are unchanged. The static
  OOM object is one 16-byte constant per module and the pool is static runtime storage.
  No L1 benchmark or linked-size comparison was run, so no "faster/smaller" claim is made.

## Performance / size evidence

- build 820: Only compile-time layout checks change; runtime codegen is unaffected (ZST
  loads/stores remain no-ops and canonical pointers retain their existing representation).
  No L1 benchmark or linked-size comparison was run, so no "faster/smaller" claim is made.

- build 819: Directives are evaluated at compile time; predicate queries parse the already
  spliced prefix through the existing layout probe cache and produce no runtime code. No
  L1 benchmark or linked-size comparison was run, so no "faster/smaller" claim is made.

- build 818: Local ref bindings lower to existing pointer-local plus address/deref MIR; non-ref
  code is unchanged (HIR-only borrow checks). Class/dynamic-array roots add one hidden borrow
  guard acquire/release per binding scope only when such a local ref is declared. No L1
  benchmark or linked-size comparison was run, so no "faster/smaller" claim is made.

- Baseline: build 761 / host Windows x86_64 / `--release` / MSYS2 mingw64 g++ + LLVM 23.
- Workload: `bench/return_elision.mu` (30,000,000 iterations, checksum 165000000 in
  both builds).
- Correctness control: full CTest 323/323, regression 731/731 (both builds).

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size (release, workload) | 125,961 B | 125,961 B | 0 | L1 paired builds |
| Linked size (release, hello world) | 123,985 B | 123,985 B | 0 | L1 |
| Workload time (median, 15 interleaved runs) | 98.1 ms | 25.5 ms | −74% | L1 native; before/after ranges disjoint (92.8–108.3 vs 24.3–29.4 ms); batch drift ~±20% |
| Compile time / peak RSS | hello 125 ms, bench 160 ms | unchanged in kind (one predicate added to return lowering; no new pass) | ≈0 | L1, not separately paired |

- What shortened: the two return-copy retain/release pairs per iteration (`substr` and
  the workload function); release IR `muc_rt_retain`/`muc_rt_release` references drop
  from 36 to 18.
- Tradeoff / no-gain note: none; the local is zeroed only on the returning path.

#### build 763 — 2026-12-09

Scan in place in `String.split`.

- `split` called `index_of(substr(at, len - at), separator)` for every candidate position:
  each iteration built a temporary view (owner retain/release) and rescanned through it.
- A private `String.find_in(bytes, count, from, needle)` scans the receiver buffer in place
  with explicit bounds and the same checked needle access; `split` calls it for both the
  counting and the emitting loop.

## Performance / size evidence

- Baseline: build 762 / host Windows x86_64 / `--release` / MSYS2 mingw64 g++ + LLVM 23.
- Workload: `bench/split_hot.mu` (200,000 splits of a 1 KiB, 65-field line; checksum
  13000000 in both builds).
- Correctness control: full CTest 323/323, regression 731/731 (both builds).

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size (release, workload) | 129,748 B | 129,763 B | +15 B | L1 paired builds |
| Workload time (median, 15 interleaved runs) | 676.5 ms | 563.7 ms | −16.7% | L1 native; ranges 670.2–698.6 vs 535.6–569.0 ms |
| Compile time / peak RSS | not separately paired | 184 ms | — | the change adds one small library function |

- What shortened: one temporary `String` view (retain/release) per scan call plus the
  `substr` call overhead; needle comparison still uses the checked subscript.
- Tradeoff / no-gain note: one private unsafe helper with an explicit readable-bytes
  contract. The `const ref` idea from the TODO was unnecessary: by-value `String`
  parameters are already borrowed by the callee.

#### build 764 — 2026-12-09

Atomic reference counts for dynamic arrays (minimal atomic ARC).

- Parallel builds update a dynamic array's 8-byte header count with
  `atomicrmw add i64`; `--single-thread` builds keep plain load/add/store.
- `emit_retain_at` routes dynamic-array retains through `muc_rt_array_retain` instead of
  the class strong/weak hook `muc_rt_retain`, so array retain and release both operate on
  the same i64 counter. Class, weak, and interface counts stay non-atomic (S08.3.R03).
- The array header count backs `String`'s `char[]` owner, so a parallel-build String owner
  is now an atomic ARC (S13.4.R02.5).
- `codegen_llvm` takes a `single_thread` flag; `muc --single-thread` threads it through.
- Unit test asserts `atomicrmw add ptr` is emitted by default and absent under
  `--single-thread`.

## Performance / size evidence

- Baseline: build 763 / host Windows x86_64 / `--release` / MSYS2 mingw64 g++ + LLVM 23.
- Workloads: `bench/return_elision.mu` (30,000,000 iterations, checksum 165000000) and
  `bench/split_hot.mu` (200,000 splits, checksum 13000000); both values are unchanged and
  identical between the two builds.
- Correctness control: full CTest 323/323 (includes the regression suite) with the new
  build; the same compiler built with `--single-thread` isolates the atomic cost.

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size (release, hello world) | 123,985 B | 123,985 B | 0 | L1 paired builds |
| Linked size (release, return_elision) | 125,961 B | 125,449 B | −512 B | L1 paired builds |
| Linked size (release, split_hot) | 129,763 B | 129,722 B | −41 B | L1 paired builds |
| return_elision (median, 21 interleaved runs) | 17.3 ms | 17.2 ms | within noise | L1 native; ranges 16.5–18.5 vs 16.3–19.3 ms |
| split_hot (median, 21 interleaved runs) | 413.4 ms | 414.5 ms | within noise | L1 native; ranges 393.6–492.0 vs 358.0–511.5 ms |
| split_hot atomic vs plain (same build, 21 interleaved) | 414.5 ms | 406.1 ms | +2%, within noise | L1 control (`--single-thread`) |

- What shrank: the old retain hook loaded the `[strong|weak]` word, truncated, added, and
  re-packed it; a direct i64 `lock xadd` needs less IR.
- Cost note: uncontended atomics are not measurably slower here. Parallel builds pay the
  atomic for every dynamic array, not only for Strings; splitting the String owner onto a
  dedicated atomic representation would let plain `T[]` return to non-atomic counting.

#### build 765 — 2026-12-09

Keep the copy path for `nomove` return values.

- The `return local;` whole-local transfer added in build 762 did not check `nomove`;
  a managed struct with derived lifecycle could be storage-transferred (bit move plus a
  zeroed source), skipping the copy path that `nomove` guarantees.
- `MirLowering::contains_nomove` walks struct/union fields, static arrays, and variant
  payloads; the transfer branch now requires `!contains_nomove(value.type)`.
- Regression: `tests/regression/cases/nomove_return_copy.mu` covers the manual-lifecycle
  return copy; `mir.nomove_return_keeps_the_copy_path` asserts the MIR keeps
  `retain fixture_src` for a nomove struct and still transfers a movable one.

## Performance / size evidence

- No codegen change: release binaries for hello world and
  `bench/return_elision.mu` keep their build-764 sizes (123,985 / 125,449 B; only the
  COFF timestamp differs). The predicate is a compile-time type walk that selects the
  copy path only for nomove returns.
- Correctness control: full CTest 323/323, unit tests 579/579.

#### build 766 — 2026-12-09

Enforce `para` section control-flow rules.

- S16.2.R01.3: `return` inside a `para` section is rejected, and `break`/`continue`
  whose loop depth equals the section's entry depth (i.e. would leave the section) are
  rejected. Loops inside a section keep breaking/continuing normally.
- New diagnostic `E_SEMA_PARA_CONTROL` (`SemaParaControl`); conformance table row added.
- A lambda body inside a section resets loop/para state: its `return` stays its own and
  `break`/`continue` cannot bind to an enclosing loop (also fixes the pre-existing
  `loop_depth_` leak across lambda bodies).
- Tests: negative `para_return`/`para_break`/`para_continue`; positive
  `para_section_loop` (inner loops plus a lambda returning inside a section).
- Not covered yet: `para for` is parsed into a sequential for-in loop, so S16.2.R02.2
  cannot attach the same check until the task lowering lands.

## Performance / size evidence

- No runtime change: the checks run only during HIR building; generated code is
  unaffected. Full CTest 323/323, unit tests 579/579.

#### build 767 — 2026-12-09

Reject mutating uses of `para` captures.

- S16.1.R06.2 (captures are by value, no implicit borrow capture): a section cannot
  assign to, take the address of, move, pass by mutable `ref`, or call a non-const method
  on a local declared outside the section. Reads, including const method calls, stay
  legal. Reuses `E_SEMA_PARA_CONTROL`.
- Tests: negatives `para_write_outer` / `para_ref_outer` / `para_addr_outer` /
  `para_captured_method_write`; `para_section_loop` also reads an enclosing local.
- Fixture updates: `tests/unit/fixtures/para.mu` and `hir.lowers_para_sections` wrote
  enclosing locals, which the rule forbids; they now use the expression form and
  section-local values.

## Performance / size evidence

- Checks only: no codegen change. Full CTest 323/323, unit tests 579/579.

#### build 768 — 2026-12-09

Reject over-aligned dynamic array element types.

- S13.3.R02.3: `T[]` elements live after the 24-byte array header, which is at most
  8-byte aligned, so an over-aligned element would be misaligned on the heap. Array type
  lowering now reports `E_SEMA_UNSUPPORTED` when `alignof(T) > 8`, covering both
  `new T[n]` and aggregate initialization of `T[]`.
- Tests: negative `align_heap` / `align_slice_init`.

## Performance / size evidence

- Checks only: no codegen change. Full CTest 323/323, unit tests 579/579.

#### build 769 — 2026-12-09

Fix copy/move semantics for derived aggregates.

- `move x` of a struct/variant/union without lifecycle hooks was lowered as a copy: the
  HIR move marker only selected hooks, so MIR stored a retained copy and the source
  stayed live, double-owning raw resources. HIR now marks the transfer as `HirMove` for
  local declarations, returns, and by-value arguments too; MIR transfers the storage and
  zeroes the source (S07.4.R02.1).
- Derived copyability now respects the field tree (S07.4.R01.1): a no-hook struct or
  union whose fields own a user destructor is move-only; copying it is an error because a
  byte copy would double-own the resource.
- A by-value parameter of a managed struct (no destructor in its tree) is borrowed by
  the callee; a moved argument is now materialized into an owned `$move_arg` temporary so
  the transfer releases exactly once. By-value parameters of structs whose tree owns a
  destructor are dropped by the callee at every return.
- A for-in value binding copies the element (S05.2.R04.4); a move-only element now
  requires `for ref` or `for move` instead of being bit-copied.
- Tests: `move_only_field_transfer` (local/argument/return transfer frees exactly once),
  `move_managed_arg` (borrowed managed parameter); negatives `copy_move_only_aggregate`,
  `copy_dtor_field_aggregate`, `for_value_move_only`.

## Performance / size evidence

- No codegen cost change: the fix changes which lowering a derived-aggregate `move` or a
  by-value parameter picks (transfer plus a zeroed source instead of a copy) and rejects
  unsound copies. Programs that never move derived aggregates emit the same code.
- Full CTest 323/323 (regression 747/747), unit tests 579/579.

#### build 770 — 2026-12-09

Make `move T` parameters and move hooks references to the caller's value.

- `move T` parameters are rvalue references (S06.1.R02.2): HIR stores the parameter as a
  pointer, the call site passes `move x` (or a temporary), and the callee moves out of the
  referenced storage. The caller-owned transfer temporary and the callee-side release are
  gone; the source is owned and destroyed by its caller.
- Move hooks (`S(move S other)`, `void operator=(move S other)`) take `other: S*`.
  `materialize_copy`, assignment, local initialization, and for-in move bindings pass the
  source address. The compiler no longer zeroes the source after the hook; the hook must
  leave it in a destructible moved-from state (S07.4.R02.11).
- `place_key` treats a ref parameter's leading dereference as transparent, so moving one
  field of a referenced object does not mark the whole parameter moved.
- Generic instantiations name lifecycle hooks `.__copy_ctor` / `.__move_ctor` /
  `.__copy_assign` / `.__move_assign`; the previous shared `operator=` name collided once
  both hook signatures became `(T*, T*)`.
- The for-move binding over a static array takes the element address directly instead of
  materializing an index snapshot before the loop index is initialized.
- Tests: new `move_param_reference` (a move hook receives a reference, the source is not
  zeroed and is destroyed exactly once, and a `move` parameter mutates the caller's
  object); `move_ctor`, `move_return`, `move_cleanup_nested_scope`, and
  `move_param_transfer` updated to the reference model.

## Performance / size evidence

- No codegen change. Only functions that declare a `move T` parameter or a manual move
  hook change ABI: the parameter is a pointer instead of a by-value aggregate, so their
  prologue no longer copies it. The standard library declared no `move T` parameters at
  the time (`std.mem.take` used `move ref`), so representative programs were unchanged.
- Full CTest 323/323 (regression 748/748 including the new case), unit tests 579/579.

#### build 771 — 2026-12-09

Remove the `move ref` parameter mode; consuming call sites use `move T` + `move x`.

- `move ref T` was a second spelling for "a reference the callee may move out of"; it
  differed from `move T` only by accepting a plain lvalue without a call-site `move`.
  Since `move T` is itself a reference (build 770), the capability is unchanged, and the
  remaining difference contradicts the explicit-move rule: a reader of `f(x)` could not
  tell that `x` becomes moved-from.
- The parser rejects `move ref` with a diagnostic pointing at `move T` and `move x`;
  `ParamMode::MoveRef` is removed from the AST/HIR enums and all lowering paths.
- `std.mem.take` becomes `take<T>(move T slot)`; call sites write `take(move slot)`.
  `take_or_default` and `replace` keep `ref` because they reinitialize the slot on every
  path.
- Tests: `mem_take` call updated; new `mem_take_move` and negative `move_ref_removed`;
  unit fixtures renamed to `move_param_moved` / `move_param_reinit`.

## Performance / size evidence

- No codegen change: `move ref` and `move` parameters already lowered to the same pointer
  form; only the parser diagnostic and the removed mode branches change. Representative
  programs emit identical code.
- Full CTest 323/323 (regression 750/750), unit tests 579/579.

#### build 772 — 2026-12-09

Free-function overloading.

- Declarations in one unit may share a name when their parameter signatures differ
  (types + modes; top-level `const` normalized); an identical signature is still a
  duplicate. `extern`/`export` and `main` never overload.
- Call sites resolve the overload set by argument type and value category: `move x` and
  prvalues prefer `move T` over by-value; mutable lvalues prefer `ref T` over
  `const ref T`; const lvalues prefer `const ref T`; an lvalue matching both by-value and
  `const ref` is ambiguous. Exact types beat built-in conversions.
- Overloaded declarations get distinct internal symbols (`name#N`); `main`, C symbols and
  debug names are unchanged. An overloaded name cannot be used as a function value.
- Tests: `overload_free`; negatives `overload_ambiguous`, `overload_duplicate`,
  `overload_value`.

## Performance / size evidence

- Compile-time-only change: programs without overloaded declarations keep their symbol
  names and emit identical code; resolution adds no runtime work.
- Full CTest 323/323 (regression 754/754), unit tests 579/579.

#### build 773 — 2026-12-10

Method and static-method overloading.

- Member methods on one type may share a name when their parameter signatures differ
  after the implicit receiver; an identical signature is still a duplicate, and a member
  name cannot be shared with an extension method. Static methods overload the same way;
  static and instance methods still cannot share a name.
- Instance calls, static calls, and unqualified `this` calls resolve member overloads
  with the same type/mode ranking as free functions (receiver skipped). A const view
  filters out candidates that would consume a move-only receiver.
- Overloaded methods reuse the `name#N` internal-symbol pass.
- A child interface may add a static overload of an inherited static member; the old
  "no redeclaration" fixture becomes a positive check.
- Tests: `overload_method`; negatives `overload_method_duplicate`,
  `overload_method_ambiguous`.

## Performance / size evidence

- Compile-time-only: non-overloaded methods keep their symbols and emit identical code.
- Full CTest 323/323 (regression 757/757), unit tests 579/579.

#### build 774 — 2026-12-10

Interface instance-method overloading.

- Interface instance and default methods may share a name when their parameter types and
  modes differ (S09.3.R02.11); each signature is an independent member with its own itable
  slot. Declarations differing only in return type, ref qualifier, or `const` are duplicate
  declarations. Static interface members do not overload in 0.1 and static defaults keep
  resolving by name, reversing the build 773 allowance for child static overloads.
- Conformance is checked per signature: a type must supply a matching member for every
  overload, including overloaded default methods synthesized for the type. Extension
  methods still never satisfy an interface.
- `dynamic I` calls select the signature from argument types and value categories with the
  shared overload ranking; `ref` / `const ref` member overloads get distinct slots.
- `override` / `final override` and inherited-method lookup match by signature, so a child
  interface can override one overload and keep the others.
- Tests: `interface_overload`, `interface_override_overload`; negatives
  `interface_overload_ambiguous`, `interface_overload_missing`,
  `interface_overload_return_only`, `interface_overload_const_only`.
  `cli_check_static_interface_overload` is a negative check again.

## Performance / size evidence

- Compile-time-only: interfaces without overloaded members keep identical tables and
  calls; each overload adds one vtable slot like an ordinary method, with no new runtime
  machinery.
- Full CTest 323/323 (regression 763/763), unit tests 579/579.

#### build 775 — 2026-12-10

Mixed non-generic and generic call candidates.

- A name may carry both ordinary declarations and a generic function/method. Non-generic
  candidates win whenever one can bind the arguments; only when none can does the call
  fall through to generic inference and constraint checking (S06.3.R01).
- The fallback applies to free functions, instance methods, and static methods; it uses
  the shared argument ranking, including default-argument padding, without diagnostics.
  For methods the receiver stays implicit (ranking starts after it).
- A generic resolution failure reports its own diagnostic instead of the non-generic
  argument error, so the message names the actual blocker.
- Unqualified `this.method(...)` calls and generic-generic overloading remain unsupported
  for now.
- Tests: `overload_generic_mix` (free, instance, static, and single-candidate fallbacks).

## Performance / size evidence

- Compile-time-only: calls whose names have no generic declaration skip the extra
  viability check, and resolved calls emit identical code.
- Full CTest 323/323 (regression 764/764), unit tests 579/579.

#### build 776 — 2026-12-10

Default arguments and cross-unit declarations in overload resolution.

- Default arguments participate in candidate filtering: a candidate stays viable for a
  shorter call when every omitted trailing parameter has a default (S06.3.R01.5). Ranking
  covers the provided arguments only; two candidates equally viable after padding are
  ambiguous.
- Visible declarations from different units form one overload set; an identical signature
  across units is still a duplicate declaration. Qualified calls (`a.b.f(...)`) resolve
  overloads inside the named unit and fall back to a qualified generic declaration when no
  non-generic candidate binds.
- Variadic functions rank their fixed parameters only and accept any additional arguments.
- Tests: `overload_default_args`, `overload_xunit`, negative `overload_default_ambiguous`
  and `overload_xunit_duplicate`.

## Performance / size evidence

- Compile-time-only: resolution work is proportional to the number of same-name candidates;
  generated calls are unchanged for programs without overloads.
- Full CTest 323/323 (regression 768/768), unit tests 579/579.

#### build 777 — 2026-12-10

Generic methods in unqualified `this` calls.

- An unqualified `method(...)` inside a method now resolves a same-name generic member
  when no non-generic method on `this` can bind the arguments, and can call a generic
  method that has no non-generic counterpart at all (S06.3.R01).
- The receiver is the current `this` storage; const receivers keep the non-const check,
  and explicit type arguments are honored.
- Tests: `overload_generic_mix` extended with `self_value` / `self_generic` calls.

## Performance / size evidence

- Compile-time-only: a map lookup per unqualified method call; generated code is
  unchanged when no generic method shares the name.
- Full CTest 323/323 (regression 768/768), unit tests 579/579.

#### build 778 — 2026-12-10

Generic function overloading.

- Same-name generic functions may overload by parameter shape, including in one unit;
  type-parameter names are not part of the signature (`f<T>(T)` and `f<U>(U)` are the same
  declaration). Same-kind declarations are still rejected as duplicates.
- A call with several generic candidates is filtered silently before instantiation: each
  candidate binds type parameters structurally from the argument types and explicit type
  arguments, rejects bindings that cannot satisfy the value categories, and drops
  candidates whose fully-bound type arguments violate a constraint. Exactly one survivor
  is instantiated; none or several report no-match/ambiguity.
- Constraint evaluation moved into `evaluate_constraint`, shared by filtering and the
  existing `check_type_constraints` diagnostic path.
- Instantiated generic symbols include a per-declaration ordinal so overloads that bind
  the same type arguments stay distinct.
- Tests: `generic_overload_same`, `generic_overload_xunit`; negative
  `generic_overload_same_duplicate`.

## Performance / size evidence

- Compile-time-only: single-candidate calls take the existing path; only multi-candidate
  calls run the silent filter (one shape match per candidate), and generated code is
  unchanged.
- Full CTest 323/323 (regression 771/771), unit tests 579/579.

#### build 779 — 2026-12-10

Generic method overloading.

- Same-name generic methods of a type may overload by parameter shape and mode; a
  static and an instance generic method still cannot share a name, and a same-signature
  declaration (modulo type-parameter names) is a duplicate.
- Generic-method lookup returns the visible candidates (member overloads plus visible
  extension generics); field, static, and unqualified `this` calls choose between them
  with the same silent filter used for generic functions, then instantiate the survivor.
- Generic-type static generic methods overload the same way when the type is instantiated.
- Instantiated generic-method symbols include a per-declaration ordinal so overloads that
  bind the same type arguments stay distinct.
- `same_generic_signature` moved to the shared builder helpers for free functions,
  methods, and instantiations.
- Tests: `generic_method_overload`; negative `generic_method_overload_duplicate`.

## Performance / size evidence

- Compile-time-only: single-candidate lookups keep the previous path; only overload sets
  run the silent filter, and generated code is unchanged.
- Full CTest 323/323 (regression 773/773), unit tests 579/579.

#### build 780 — 2026-12-10

Aggregate value semantics: by-value parameter ownership and variant payload destruction.

- Variant names are registered before aggregate bodies; struct/class, union, and variant
  bodies then complete in dependency order with a fixpoint, so a variant payload may name
  an aggregate declared later in the unit and a struct may name a variant. A variant is a
  complete storage type once its body is filled.
- A variant destructor destroys only the active payload; payload alternatives whose type
  has a user destructor now take the same release/retain path as managed payloads
  (S07.4.R07.4).
- A by-value aggregate parameter with managed leaves is owned by the callee: the call site
  retains an lvalue argument or transfers a temporary (zeroed after the call), and the
  callee releases the parameter on every exit. Direct calls, constructor calls, dynamic
  calls, and indirect calls all follow this rule; a dynamic call reads the declared
  parameter mode from the interface signature, and a `ref`/`const ref` aggregate stays a
  borrow.
- Assignment into a variant releases the previous payload. A whole static-array assignment
  does not release the destination slot: it is an initialization store whose elements the
  array's scope drop owns once.
- Tests: `value_param_copy`, `variant_payload_dtor`, `dynamic_ref_aggregate_param`.

## Performance / size evidence

- Baseline: build 779 (paired binaries, branch `main`), x86_64-w64-mingw32 / `--release`,
  same toolchain (MSYS2 mingw64 g++, LLVM).
- Workload: `tests/regression/cases/sum_basic.mu` (variants and RC payloads).
- Correctness control: `sum_basic` passed; full CTest 323/323, regression 776/776.

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size (release) | 126371 B | 124793 B | -1578 B (-1.2%) | L1 (paired builds) |
| Workload time (30 runs) | 452 ms | 439 ms | -3% | process-spawn dominated, noise |

- The codegen delta only adds releases for variant alternatives that own user destructors
  and retain/release pairs for by-value managed aggregate parameters; programs without
  those constructs generate identical code.

#### build 781 — 2026-12-10

Derived lifecycle operations for no-hook structs (07 S07.4.R07, decision A).

- A no-hook struct whose member tree declares lifecycle hooks now gets synthesized
  copy/move constructors and copy/move assignment operators that call the member hooks;
  nested no-hook structs recurse. The synthesized operations stay out of the declared-hook
  maps, so the type remains a derived-lifecycle type (no manual-lifecycle validation) while
  MIR sees them as ordinary hooks.
- The synthesized copy/move constructors are constructors: a member hook that throws
  unwinds through the normal constructor cleanup, which drops only the members whose copy
  completed.
- Aggregate literals copy a hook-bearing member from a borrowed place through its hook;
  a temporary keeps the storage-transfer path. Static-array literals follow the same rule.
- Copyability/movability derive from members again (the old "field tree owns a destructor
  makes the aggregate non-copyable" rule is gone). Hook-bearing variant/union members and
  hook-bearing arrays are not derived yet: whole-value copies, by-value arguments, and
  by-value bindings of such types are rejected instead of byte-copied.
- By-value arguments and assignments of variant/union types now check copyability, like
  structs.
- Tests: `derived_member_copy`; negative `derived_copy_array_member`,
  `derived_copy_variant_payload`; the former must-fail `copy_dtor_field_aggregate` is now a
  supported case.

## Performance / size evidence

- Baseline: build 780 (saved binary), same toolchain, `--release`, x86_64-w64-mingw32.
- Workloads: `tests/regression/cases/sum_basic.mu` and a hello-world unit.
- Correctness control: full CTest 323/323, regression 778/778.

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size, sum_basic | 126371 B | 126371 B | 0 | L1 (paired builds) |
| Linked size, hello | 124158 B | 124158 B | 0 | L1 (paired builds) |

- Synthesis only runs for aggregates whose members declare hooks, so programs without such
  types generate identical code. The synthesized members are invoked only in copy/move
  positions that previously did not compile or were byte copies.

#### build 782 — 2026-12-10

Derived variant copy and move operations.

- A variant whose active payload declares lifecycle hooks now gets synthesized copy and move
  constructors: the source tag is copied, then the active alternative's payload slots are
  copied/moved, calling member hooks where declared. The synthesized constructors are
  ordinary constructors and the type remains a derived-lifecycle type.
- Variant copy/move initialization positions use the derived operation: local declarations,
  by-value arguments and returns, aggregate literal members, ternaries, and the scrutinee
  temporary of `match`/`is` (when the scrutinee is addressable).
- Copyability/movability of a variant derive from its payloads again; a payload shape the
  derived operation cannot handle still rejects whole-value copies.
- Assignment into a variant with hook-bearing payloads is rejected: it must destroy the old
  active payload before constructing the new one, which is not derived yet. A `match`/`is`
  on a temporary variant with hook-bearing payloads is likewise rejected until the scrutinee
  can be materialized through the derived operation.
- A fresh temporary that receives a moved non-managed aggregate is not released before the
  move (it has no previous value), fixing the return-snapshot path for variants.
- Tests: `variant_copy_hooks`; negative `derived_variant_hook_assign`; the former negative
  `derived_copy_variant_payload` is now a supported case.

## Performance / size evidence

- Baseline: build 781 (saved binary), same toolchain, `--release`, x86_64-w64-mingw32.
- Workloads: `tests/regression/cases/sum_basic.mu` and a hello-world unit.
- Correctness control: full CTest 323/323, regression 779/779.

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size, sum_basic | 126371 B | 126371 B | 0 | L1 (paired builds) |
| Linked size, hello | 124158 B | 124158 B | 0 | L1 (paired builds) |

- Synthesis runs only for variants whose active payloads declare hooks; programs without such
  types generate identical code.

#### build 783 — 2026-12-10

Derived variant assignment.

- Assignment into a variant with hook-bearing payloads now dispatches on the runtime tags.
  The same alternative assigns each payload slot in place, calling the member assignment
  hooks where declared; a different alternative releases the old active payload and
  copy/move-constructs the new one through the derived constructor (S07.4.R07.5).
- A whole-value move into a compiler-generated variant temporary (and the declaration
  transfer of a constructed variant) no longer releases the zero-initialized destination:
  releasing a zeroed variant would call the first alternative's destructor on zeros.
  Transferred variant shells are zeroed and marked transferred so no cleanup path destroys
  the payload twice.
- `HirRelease` is a compiler-generated statement: it releases a place's value and clears it.
  MIR lowers it to `ReleaseStmt` + `ClearStmt`.
- Moving a variant into itself is rejected.
- Tests: `variant_assign_hooks`; the former negative `derived_variant_hook_assign` is now a
  supported case.

## Performance / size evidence

- Baseline: build 782 (saved binary), same toolchain, `--release`, x86_64-w64-mingw32.
- Workloads: `tests/regression/cases/sum_basic.mu` and a hello-world unit.
- Correctness control: full CTest 323/323, regression 779/779.

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size, sum_basic | 126371 B | 126371 B | 0 | L1 (paired builds) |
| Linked size, hello | 124158 B | 124158 B | 0 | L1 (paired builds) |

- Variant assignment lowering only changes functions that assign hook-bearing variants;
  other programs generate identical code.

#### build 784 — 2026-12-10

Derived operation follow-ups: temporary scrutinees, unwind cleanup, array members.

- `match`/`is` on a temporary hook-bearing variant now transfers the temporary into the
  scrutinee declaration instead of rejecting it; `match move`/`is` on a moved hook-bearing
  variant still requires storing it in a local. A user declaration lowered through a
  statement group stays pending until the group's final statement completes, so a throwing
  hook does not release the zero shell.
- A variant constructor that throws while copying a payload slot unwinds through the
  constructor cleanup: per-slot "constructed" flags drop exactly the slots whose copy
  completed (S07.2.R04.3 applies to variant payloads).
- Hook-bearing static arrays as struct/variant members get derived element-wise
  copy/move/assignment hooks; hook-bearing arrays are no longer rejected. Multi-element
  unwind cleanup for an array member hook that throws is not implemented.
- A zero initializer writes storage directly instead of materializing a zero temporary and
  assigning it (which released the zeroed destination shell).
- Fix a dangling `TypeInfo` reference in synthesis: interning pointer types while iterating
  could reallocate the type table.
- Tests: `variant_temp_match`, `variant_multi_unwind`, `derived_array_member`; the former
  negative `derived_copy_array_member` is now a supported case.

## Performance / size evidence

- Baseline: build 783 (saved binary), same toolchain, `--release`, x86_64-w64-mingw32.
- Workloads: `tests/regression/cases/sum_basic.mu` and a hello-world unit.
- Correctness control: full CTest 323/323, regression 781/781.

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size, sum_basic | 126371 B | 126371 B | 0 | L1 (paired builds) |
| Linked size, hello | 124158 B | 124158 B | 0 | L1 (paired builds) |

- The changes only affect functions that run derived variant/array operations or that throw
  from a variant constructor; other programs generate identical code.

#### build 785 — 2026-12-10

Moved variant scrutinees and array element unwind cleanup.

- `match move v` / `move v is Alt(...)` on a hook-bearing variant now move-constructs the
  scrutinee temporary through the derived move constructor; `v` is marked moved.
- A throwing element hook during a static-array member copy unwinds through per-element
  "constructed" marks: the array constructor cleanup drops exactly the elements whose copy
  completed (S07.2.R04.3 applies to array elements).
- `HirUnit` marks now distinguish struct fields, variant payload slots, and array elements.
- Tests: `variant_move_match`, `array_unwind`.

## Performance / size evidence

- Baseline: build 784 (saved binary), same toolchain, `--release`, x86_64-w64-mingw32.
- Workloads: `tests/regression/cases/sum_basic.mu` and a hello-world unit.
- Correctness control: full CTest 323/323, regression 783/783.

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size, sum_basic | 126371 B | 126371 B | 0 | L1 (paired builds) |
| Linked size, hello | 124158 B | 124158 B | 0 | L1 (paired builds) |

- Only functions that run moved-variant matching or throwing array element hooks change;
  other programs generate identical code.

#### build 786 — 2026-12-10

Union value-semantics decision (A): hook-bearing unions are reference-only.

- Decision A for unions (2026-12-10): a union has no tag, so it does not derive member
  hooks. A union whose member tree declares lifecycle hooks can only be used through
  `ref`/`const ref`/a pointer; copy-initialization, assignment, by-value arguments,
  `move` arguments, and by-value returns report `E_SEMA_UNSUPPORTED`.
- `type_movable` rejects a hook-bearing union; POD unions keep C value semantics.
- The new rule is documented as 07 S07.4.R07.7 (settled, not an implementation note).
- Tests: positive `union_pod_value` (POD unions still copy/pass by value); negative
  `union_hook_by_value`.

## Performance / size evidence

- Baseline: build 785 (saved binary), same toolchain, `--release`, x86_64-w64-mingw32.
- Workloads: `tests/regression/cases/sum_basic.mu` and a hello-world unit.
- Correctness control: full CTest 323/323, regression 785/785.

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size, sum_basic | 126371 B | 126371 B | 0 | L1 (paired builds) |
| Linked size, hello | 124158 B | 124158 B | 0 | L1 (paired builds) |

- Semantic checks only; programs without by-value hook-bearing unions generate identical
  code.

#### build 787 — 2026-12-10

Unified runtime allocator with a debug mode.

- Plan B allocation ABI (runtime-abi.md §4): `muc_rt_alloc(size, align)` returns a zeroed,
  aligned payload and keeps a private header holding the raw `malloc` base;
  `muc_rt_free(ptr)` needs no size or alignment. The compiler no longer calls
  `calloc`/`free` directly for class objects, dynamic arrays, or capturing-delegate
  environments.
- Debug allocator (compiled in when `debug_assertions` is on, i.e. not `--release`): the
  header stores size, alignment, and a magic word; 16-byte `0xFD` redzones surround the
  payload. `muc_rt_free` validates the magic and both redzones, poisons the payload with
  `0xDD`, clears the magic, and aborts with `muc: debug allocator: heap corruption
  detected` on any mismatch. Allocation-size overflow returns null.
- Tests: unit `codegen.debug_allocator_adds_redzones` (debug emits the redzone global,
  release does not; both call `muc_rt_alloc`); regression `debug_allocator_redzone`
  (`@exit abort` on a deliberate out-of-bounds write). Full unit 580/580, regression
  786/786.

## Performance / size evidence

- Baseline: build 786 (saved binary), same toolchain, `--release`, x86_64-w64-mingw32.
- Workloads: `tests/regression/cases/sum_basic.mu` and a 3,000,000-iteration
  allocate/free loop (24-byte dynamic array per iteration, element address published to a
  global so the allocation cannot be optimized away).
- Correctness control: full CTest and regression runs below.

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size, sum_basic (release) | 126371 B | 127119 B | +748 B (+0.6%) | L1 (paired builds) |
| Linked size, alloc loop (release) | 124878 B | 125114 B | +236 B (+0.2%) | L1 (paired builds) |
| 3M allocate/free loop (release) | 0.092 s | 0.092 s | ~0 | L1 (5 runs, median) |
| 3M allocate/free loop (debug allocator) | — | 0.132 s | +43% in debug builds | L1 (5 runs, median) |

- The release allocator adds one header store per allocation and one load per free; the
  zeroing `memset` replaces `calloc`'s zeroing, so the measured loop is unchanged. Debug
  builds pay for redzone fills and checks on every allocation/free.

#### build 788 — 2026-12-10

Debug allocator quarantine and deterministic double-free detection.

- Freed debug payloads no longer return to the C allocator immediately. A 256-slot ring
  retention (atomic index add + atomic exchange per slot) keeps up to the last 256 freed
  headers intact, so a second free finds the cleared magic and reports
  `muc: debug allocator: double free detected` before aborting, instead of reading memory
  the C allocator may already have reused.
- Payloads larger than 4 KiB skip the quarantine and are freed immediately, bounding the
  retained memory at roughly 1 MiB; double-free detection for those is best effort.
- Ring insertion uses atomic RMW so debug programs that allocate on several threads do not
  introduce a data race in the allocator.
- Release builds are unchanged: no quarantine state and identical generated code.

Tests: regression `debug_allocator_double_free` (`@exit abort`, calls the runtime
allocator twice through declared externs); `codegen.debug_allocator_adds_redzones` also
checks the quarantine globals and the `double.free` block. Full unit 580/580, regression
787/787.

## Performance / size evidence

- Baseline: build 787 (saved binary), same toolchain, `--release`, x86_64-w64-mingw32.
- Workloads: `tests/regression/cases/sum_basic.mu` and the 3,000,000-iteration
  allocate/free loop from build 787.
- Correctness control: full CTest and regression runs below.

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size, sum_basic (release) | 127119 B | 127119 B | 0 | L1 (paired builds) |
| Linked size, alloc loop (release) | 125114 B | 125114 B | 0 | L1 (paired builds) |
| 3M allocate/free loop (release) | 0.092 s | 0.086 s | noise | L1 (5 runs, median) |
| 3M allocate/free loop (debug allocator) | 0.132 s | 0.142 s | +8% in debug builds | L1 (5 runs, median) |

- Quarantine state exists only in debug builds; release programs generate byte-identical
  code to build 787. Debug builds pay one atomic add and one atomic exchange per free.

#### build 789 — 2026-12-10

Debug allocator leak accounting, plus the leak it found.

- Debug builds now track live payload bytes and allocation count with atomic RMWs on every
  alloc/free. The first successful allocation registers an `atexit` reporter that prints
  `muc: debug allocator: <bytes> bytes leaked in <n> allocation(s)` when anything is still
  live at process exit. Quarantined blocks are already counted as freed, so the quarantine
  never shows up as a leak.
- The reporter immediately found a real compiler bug: a fresh `new T[n]` used as an element
  of a struct/array literal kept its extra reference forever, because only constructed
  class temporaries were registered for statement-end release. New-array results are now
  statement temporaries too (S07.4 ownership), fixing the leak in e.g.
  `Box b = {new int[4], new C()}`; a declaration that transfers the array clears the slot
  first, so the extra release is a no-op.
- Regression adjustments: the leak accounting exposed two cases. `ref_param_rc_generic`
  now runs leak-free (the bug is fixed), and `generic_recursive` breaks its deliberate
  self-cycle before exit (a cycle is a leak by design, not what the test exercises).
- Reporting hooks (`muc_rt_free` corruption/double-free, bounds, null) now call `fflush`
  before `abort`. `abort` does not flush stdio and `printf` is block-buffered whenever
  stdout is a pipe, so CI lost the abort messages that the regression expectations check.

Tests: regression `debug_allocator_leak` (one leaked 40-byte allocation, exit 0);
`codegen.debug_allocator_adds_redzones` also checks the live counters and the atexit
report function. Full unit 580/580, regression 788/788.

## Performance / size evidence

- Baseline: build 788 (saved binary), same toolchain, `--release`, x86_64-w64-mingw32.
- Workloads: `tests/regression/cases/sum_basic.mu` and the 3,000,000-iteration
  allocate/free loop.

| Metric | Before | After | Delta | Evidence |
|---|---|---|---|---|
| Linked size, sum_basic (release) | 127119 B | 127119 B | 0 | L1 (paired builds) |
| Linked size, alloc loop (release) | 125114 B | 125114 B | 0 | L1 (paired builds) |
| 3M allocate/free loop (release) | 0.086 s | 0.090 s | noise | L1 (5 runs, median) |
| 3M allocate/free loop (debug allocator) | 0.142 s | 0.227 s | +60% in debug builds | L1 (5 runs, median) |
| Debug binary size, alloc loop | 130720 B | 131902 B | +1182 B | L1 (paired builds) |

- The release fix is folded away at O2 (the extra release targets an already-cleared slot),
  so release output is unchanged. Debug builds pay four atomic operations per
  alloc/free pair to keep the counters race-free; that dominates the debug-mode delta.

#### build 790 — 2026-12-10

Per-architecture cstd arms (plan A for the Linux arm64 ABI gap).

- `libs/cstd` now keys arms by `(OS, architecture)`: Windows/X86_64,
  Linux/X86_64, Linux/AArch64, and macOS/AArch64. Units whose architectures
  disagree (`defs`, `fenv`, `limits`, `stdint`, `stdio`, `stdlib`, `locale`,
  `math`, `signal`, `time`, `wchar`, `wctype`, `errno`) grow a nested
  `#if target_arch == TargetArch.X` arm; any other target hits the existing
  `#error "no arm for this target"` instead of silently using an x86_64 ABI.
- AArch64 glibc values now committed: `wchar_t = uint`, `CHAR_MIN/MAX = 0/255`,
  `fenv_t` 8 bytes, `fexcept_t` 4 bytes, `jmp_buf` 312 bytes, and the aarch64
  `FE_*` encodings. The arm was generated by the `linux-arm64` CI runner and
  installed with `merge_into_libs.py --platform linux --arch AArch64`.
- `cstdgen`: `merge.py` models `(OS, arch)` variants, deduplicates shared
  declarations, and evaluates/round-trips both the plain OS arm and the nested
  architecture chain. `check_drift.py` detects the host architecture;
  `merge_into_libs.py` takes `--platform/--arch`; the arm64 CI job no longer
  skips the drift check and uploads its generated arm.
- Verified locally: `muc --check` and `--dump-llvm` for windows-x86_64,
  linux-x86_64, linux-aarch64, and macos-aarch64 (FE_INEXACT 32 vs 16, CHAR_MIN
  -128 vs 0); Windows and Linux x64 drift checks pass. Branch CI run
  48489265159 passed all four jobs, including the arm64 drift check.

## Performance / size evidence

- No compiler or codegen change: the selected source text for the host target is
  unchanged, and CTest 323/323, regression 788/788, unit 580/580 pass. Linked
  sizes of the representative release workloads are byte-identical to build 789.

#### build 791 — 2026-12-10

Table-driven exception runtime foundation (`--eh=unwind`).

- New `runtime/eh/`: the `_Unwind_*`-based runtime and the custom
  `muc_personality` (Itanium ABI), with a two-action LSDA (0 = cleanup,
  non-zero = catch-all), the exception object (`_Unwind_Exception` + type
  descriptor + payload), throw/catch/rethrow entry points, and the type
  descriptor ABI (class catch = pointer equality, interface catch walks the
  conformance closure).
- Windows/MinGW: `muc_personality_seh0` adapts the same personality to SEH
  (`STATUS_GCC_THROW` / `STATUS_GCC_UNWIND`), following the GCC
  `_GCC_specific_handler` protocol.
- The sources are embedded in the compiler and compiled on demand: `muc build
  --eh=unwind` writes them to a content/target/toolchain-keyed cache and links
  the resulting objects. `--eh=pending` remains the default and links nothing.
- Memory management of the payload stays with the module's RC hooks
  (`muc_rt_retain` / `muc_rt_release`), so the runtime does not own class
  layout.
- Verified: hand-written landing-pad IR runs cleanup and catch paths on Linux
  x86_64 and Windows x86_64 through the production runtime; the new unit tests
  cover descriptor matching and LSDA call-site selection. CTest 325/325,
  regression 788/788, unit 584/584.

## Performance / size evidence

- Codegen and lowering are unchanged; `--eh=pending` (the default) links the
  same objects as build 790, so linked size and workload results are identical.
  The unwind runtime is only compiled into binaries that explicitly request
  `--eh=unwind`.

#### build 792 — 2026-12-11

Table-driven unwind MIR (`--eh=unwind`, MIR-only until codegen lands).

- MIR: calls, dynamic calls, indirect calls, `throw`, and safety raises carry an
  `UnwindEdge` to a landing-pad block; new statements `LandingPadStmt`,
  `ResumeStmt`, `EndCatchStmt`, `TerminateStmt`; catch match/bind carry the
  in-flight exception object; `MirUnit::unwind_exceptions` records the mode.
- Lowering: `MirLowering(..., unwind_exceptions)` emits a per-call landing pad
  that runs the same temporary releases and scope drops as the pending model,
  then goes to the enclosing catch dispatch (or the function resume pad).
  Calls inside drop cleanup get a terminate pad. `throw` lowers to the throw
  statement plus an unwind edge and an unreachable terminator; catch clauses
  test/bind through the shared in-flight slot and end with `end_catch`.
  `protect_destructors` and the pending-flag statements are pending-mode only.
- Verifier: unwind targets must be landing pads, landing pads are not normal
  control-flow targets and must open their block, mode gating rejects
  pending statements in unwind units and unwind edges in pending units.
- Codegen does not implement invoke/landingpad yet: units that actually contain
  unwind edges report an explicit error, so only `--dump-mir`/`--verify-mir`
  lower `--eh=unwind` with the table-driven model for now (`muc build
  --eh=unwind` keeps the pending lowering and links the runtime).
- Verified: all 256 unit fixtures and all 356 regression cases verify
  identically in pending and unwind MIR modes; CTest 326/326.

## Performance / size evidence

- The default `--eh=pending` path is unchanged; the `--eh=unwind` build path
  still lowers with the pending model, so no generated code or linked size
  changes. The MIR additions only affect `--dump-mir`/`--verify-mir` with
  `--eh=unwind`.

#### build 793 — 2026-12-11

Table-driven exception codegen: `--eh=unwind` now builds and runs.

- Codegen emits `invoke` for statements with an unwind successor and a fresh
  continuation block for the normal path; landing pads emit `landingpad` with a
  catch-all clause for dispatch pads (non-zero LSDA action) or `cleanup` for
  resume/terminate pads. Functions in unwind units carry the runtime personality
  and the MinGW target requests the SEH exception model.
- Runtime entry points are declared per module (`muc_rt_throw`/`rethrow`/
  `resume`/`uncaught`/`begin_catch`/`end_catch`/`exception_matches`/
  `exception_type`). Type descriptors are emitted once per class/interface with
  the transitive conformance closure and a module-local type tag (used to build
  a dynamic interface value when a catch binds an interface). The runtime ABI
  version is 2 (descriptor gained `tag`).
- `throw`/`throw;` lower to invokes of the runtime; `catch` tests and binds
  through the runtime (class catch is pointer equality, interface catch walks
  the closure, interface bind rebuilds the itable). Safety raises allocate a
  zeroed object of the built-in error class and throw it, so `catch (Error)`
  receives a real handle.
- Each `try` owns an exception slot, so nested handlers and an unmatched inner
  catch cannot clobber the outer exception. Every handler exit (normal, return,
  break, throw, rethrow) ends the catch and releases the binding. The function
  resume pad releases owned parameters and top-level locals, then resumes; a
  `noexcept`/`export` boundary terminates after cleanups, and a throw escaping a
  destructor that runs during cleanup terminates through its terminate pad.
  Boundary termination reports `uncaught exception`, matching the pending mode.
- Fixed while wiring this up: codegen errors during statement lowering were
  silently ignored (`build()` now fails), a `const` aggregate `as` cast reached
  codegen as an unsupported conversion, and the regression runner could hang
  forever when a timed-out built program kept the inherited stdio pipe open
  (timeout now kills the process tree; `run.py --eh` runs the corpus in either
  mode).
- Verified: `python tests/regression/run.py --eh unwind` passes 788/788; the
  default CTest suite passes 326/326. All exception fixtures run in both modes.

## Performance / size evidence

- Linked size (L1, paired builds, MinGW x86_64, `--release`): minimal program
  130670 B pending vs 141080 B unwind (+10410 B: runtime objects, descriptors,
  unwind tables). `--eh=unwind` is opt-in; the default builds the same objects
  as before.
- Non-throwing per-call cost: unwind mode replaces `call` with `invoke`, which
  has no executed instruction on the normal path; the cost is unwind-table
  entries and code size (see the linked-size row). A 20M-call loop benchmark was
  folded away at O2, so it provides no timing signal; the release-size delta for
  the call loop is 124924 B vs 136047 B (+11123 B).
- Locally verified on Windows x86_64 only; Linux/macOS CI remains to confirm the
  Itanium path.

#### build 794 — 2026-12-11

Spec-alignment for throw semantics (S14.1/S14.5).

- `throw null;` is rejected with the dedicated `E_THROW_NULL` diagnostic; a
  nullable handle that evaluates to null at the throw point raises
  `NullReferenceError` through the normal machinery instead of terminating
  (both lowering modes).
- Throwing a `dynamic I` value now checks the runtime type tag at the throw
  point: unwind mode resolves the tag to its descriptor and raises a real
  `TypeCastError` object when the concrete class is not throwable; pending mode
  uses a generated throwable-tag predicate and stores a `TypeCastError` tag
  without admitting the non-throwable object. Both modes carry the dynamic
  tag into catch matching and interface binding.
- `noexcept` functions may use `throw`/`catch` (S14.5); only an exception that
  escapes the boundary terminates, which the earlier boundary pads already
  implement. The old sema rejection is removed and its unit test updated.
- `--eh=none` rejects `throw`/`try` with `E_EH_DISABLED` instead of silently
  lowering with the pending model.
- New regression cases: null-valued throw, noexcept escape termination, dynamic
  interface throw, non-throwable dynamic throw; `throw_null` now expects
  `E_THROW_NULL`. CTest also asserts that `--eh=none` rejects the fixture.
- Verified: CTest 329/329, which now includes the full regression corpus in
  both `--eh=pending` and `--eh=unwind` plus the release throw/catch smoke test.

## Performance / size evidence

- Ordinary programs are unchanged: the tag predicate and descriptor lookup are
  emitted only when a dynamic interface value is thrown or caught. The default
  pending path keeps its previous code and linked size for representative
  workloads; the cases that change previously miscompiled or were rejected.




#### build 795 — 2026-12-11

Table-driven exceptions become the default lowering.

- `BuildConfig::exception_mode` defaults to `Unwind`; `--eh=pending` remains
  available for comparison and will be removed once it has no users. A target
  without an exception ABI falls back to `none`, so `throw`/`try` are rejected
  with `E_EH_DISABLED` rather than emitting tables the platform cannot unwind.
- New driver command `muc --eh-runtime-objects --cc CC` prints the cached
  runtime object paths, so a Mulan object linked into an external C program can
  pull in `muc_rt_*` and the personality. The C ABI test harness uses it.
- CTest now runs the corpus twice: the default (unwind) as `regression` and the
  transitional lowering as `regression_pending`.
- Verified: Windows CTest 329/329 (both corpora plus the C ABI probes); Linux
  x86_64 (WSL, LLVM 21) 792/792 with the default unwind lowering and 792/792
  with `--eh=pending`; release-mode exception semantics subset passes.

## Performance / size evidence

- The default binary now includes the exception runtime: linked size for the
  minimal program grows from 130670 B to 141080 B (+10410 B) on MinGW x86_64.
  The normal path of a potentially-throwing call is still a plain branchless
  call instruction (invoke); the cost is unwind-table metadata.

#### build 796 — 2026-12-11

Union defined as a C representation type.

- Spec: 03 S03.4 states the positioning and three rules: a union needs at
  least one member; braces support positional `{ expr }` (first declared
  member) and named `{ name = expr }` (the named member), never mixed and at
  most one, with `{}` as the zero value; union members are always public and
  the type cannot carry `nocopy`/`nomove`. 04 S04.1.R02.3 and 00 decision 89
  are updated.
- Compiler: empty unions are rejected at declaration; `public:`/`private:`
  sections in a union body are rejected ("members are always public");
  `nocopy`/`nomove` on any non-struct declaration is rejected (previously
  silently ignored on unions, variants, enums, interfaces, functions, and
  globals).
- Fix: `HirUnionLiteral` now carries the selected member index. Named
  initialization of a non-first member previously hit
  `muc: internal error: HIR verifier: union literal: member type mismatch`;
  the verifier and MIR lowering now use the recorded index.
- Tests: positive `union_init` covers positional, named first/non-first, and
  `{}`; negative `union_empty`, `union_private_section`, `union_nocopy`, and
  `union_init_multi`. Verified: CTest 329/329.

## Performance / size evidence

- Not affected: the change only records an existing member selection; positional
  and `{}` initializers still lower to field 0, and no runtime, layout, or
  generated-code shape changed. Linked size and representative workloads are
  unchanged.

#### build 797 — 2026-12-11

Generic unions.

- Parser accepts type parameters, `<N: isize>` value parameters, and
  constraints on unions (`union Slot<T> { ... }`), matching generic structs.
- HIR registers generic union templates and instantiates them on demand:
  arguments are substituted, `packed_safe` and layout are re-checked on the
  instance, value parameters can appear in static array lengths, and instance
  type arguments are recorded for generic-function inference. Self-reference is
  allowed only through pointers; by-value recursion is rejected.
- Directive `sizeof`/`alignof` instantiate pure type-parameter union templates,
  both in the current unit and in imported public units.
- Tests: `generic_union`, `generic_union_xunit`, and an extended
  `if_sizeof_generic_instance`; negative `generic_union_non_pod`,
  `generic_union_constraint`, `generic_union_recursive_value`; parser and HIR
  unit tests. Verified: CTest 329/329.

## Performance / size evidence

- Not affected: generic unions reuse the existing generic-instantiation and
  union layout paths; no runtime, layout, or generated-code shape changed for
  non-generic code, and instances have the same layout as an equivalent
  hand-written union. Linked size and representative workloads are unchanged.

#### build 798 — 2026-12-11

Union const members, inheritance clause, and two safety fixes.

- Reject const members in unions (including through generic instantiation):
  another member writes the shared bytes, so a const invariant cannot hold.
- Reject `union U : I` with a dedicated diagnostic ("cannot inherit or
  implement interfaces") instead of a generic parse error.
- Fix reference-only detection for unions whose member declares only a
  destructor (`nocopy nomove` + `~T`): by-value pass and return now report
  `E_SEMA_UNSUPPORTED` instead of silently copying without running the dtor.
- Fix C ABI coercion temporaries for unions (lowered as `[N x i8]`): carry the
  union's alignment instead of the byte array's default 1, avoiding misaligned
  typed loads/stores in generated IR.
- Tests: `union_const_member`, `union_const_generic`, `union_inherit`,
  `union_hook_dtor_param`, `union_hook_dtor_return`, `union_hook_ref`; parser,
  HIR, and codegen unit tests. Verified: CTest 329/329.

## Performance / size evidence

- Not affected: the change adds diagnostics and corrects alloca alignment
  metadata only; no runtime or layout change. Linked size and representative
  workloads are unchanged.

#### build 799 — 2026-12-11

Zero-size types out, union members strictly POD, Win64 odd-size aggregates.

- Reject empty structs (non-class) at declaration; classes may stay empty. The
  cstd `FILE` binding and its generator now use a one-byte opaque placeholder.
  The ban removes the zero-size type class (`i0`, zero-stride arrays, and the
  GCC C size 0 vs MSVC size 1 ABI mismatch).
- Union members are strictly `packed_safe`/POD: manual-lifecycle hook types are
  rejected at declaration (the reference-only exception is removed).
  `packed_safe` checks for packed structs and all unions are deferred until
  after `declare_functions()`, so hook IDs are registered when the check runs.
- Fix Win64 C ABI coercion: only 1/2/4/8-byte aggregates go in registers;
  3/5/6/7-byte aggregates use a pointer (GCC/MSVC agree). The C ABI probe now
  covers 3- and 5-byte unions in both directions.
- Tests: `empty_struct`, `union_hook_member`, `packed_hook_struct`,
  `packed_hook_union`; updated hook-union cases; extended
  `tests/unit/abi/abi_probe.mu` and `helper.c`. Verified: CTest 329/329.

## Performance / size evidence

- Not affected: the changes are diagnostics plus a C ABI coercion correction
  for 3/5/6/7-byte aggregates. Layout of existing types, generated code for
  ordinary programs, linked size, and representative workloads are unchanged.

#### build 800 — 2026-12-11

Union completeness and anonymous unions.

- Non-packed unions may hold over-aligned POD members: a new
  `union_member_safe` predicate matches `packed_safe` but allows explicit
  `align(N) > 1`, since the union adopts the member's alignment instead of
  packing it. Packed unions still require `packed_safe`.
- Union member forms that are banned by the spec now report targeted
  `E_SEMA_UNSUPPORTED` diagnostics at parse/HIR time: destructor, static or
  unsafe methods, operators, constructors, member-level visibility, and
  `U(...)` construction calls.
- `align(N)` is evaluated with HIR constant evaluation: `LayoutSpec` keeps the
  source expression and `resolve_layout` folds value parameters, `sizeof`, and
  `alignof` per generic instance; invalid values are reported at instantiation.
  The directive layout probe leaves non-evaluable layouts incomplete instead of
  silently using natural alignment.
- Anonymous unions (`union { ... };` in a struct/union): the compiler
  synthesizes a hidden union type and hidden field, records promoted member
  paths, and resolves member access, `->`, implicit `this.x`, `offsetof`,
  ref-return assignment, and expression typing through those paths. Nested and
  generic cases work; classes, unit-scope anonymous unions, and named nested
  union types are rejected.
- Tests: `union_over_align`, `union_method_forms`, `anonymous_union`,
  `anon_union_*`, `if_sizeof_anonymous_union`, extended `generic_layout`;
  parser/HIR unit tests. Verified: full regression 829/829, `muc_unit_tests`
  592/592, CTest 329/329.

## Performance / size evidence

- Not affected: the changes are diagnostics, deferred constant evaluation of
  `align(N)`, and a representation-equivalent lowering for anonymous unions
  (one nested union field with the same C layout). Generated code, linked size,
  and representative workloads are unchanged.

#### build 801 — 2026-12-11

Union member read safety, union pointer access, and promoted members.

- Union member reads now enforce the validity rule on every read-equivalent path,
  not only on identifier/field rvalues: array indexing, `for`-in iteration,
  `move`, compound assignment, method receivers, and function-value member calls
  all report `E_SEMA_UNSAFE_REQUIRED` for `bool`/enum/pointer/function-pointer
  members outside `unsafe`.
- `->` accepts pointers to unions (in addition to structs); union pointer member
  access lowers to `(*p).m` with all members at offset 0. This also fixes an
  internal verifier failure when calling a function-value field through a struct
  pointer (`p->f(...)`).
- Function-value fields of unions and promoted anonymous-union members can be
  called (`u.f(1)`, `s.promoted(1)`), matching struct field behaviour; reading
  the function pointer itself still requires `unsafe`.
- A method (declared or extension) that shares a name with an anonymous union's
  promoted member is rejected with `E_SEMA_DUPLICATE_NAME`, matching ordinary
  field/method conflicts; generic instances apply the same check.
- Tests: `union_arrow`, `union_read_paths`, `union_read_index`,
  `union_read_for`, `union_read_move`, `union_read_compound`,
  `union_read_method`, `union_fnptr_safe`, `anon_union_method_conflict`,
  `anon_union_method_conflict_generic`; extended HIR unit tests for union
  reads, union pointer member access, and promoted/method conflicts.
  Verified: full regression 839/839, `muc_unit_tests` 594/594.

## Performance / size evidence

- Not affected. The new checks run only while building HIR. Union `->` emits the
  same accesses as the existing `(*p).m` form, and function-value calls reuse the
  struct field-call lowering. Linked size and runtime code are unchanged.

#### build 802 — 2026-12-11

Treat unions as value types for zero-value construction.

- `U()` is the union zero value (all storage bytes zero), equivalent to `{}`,
  and `U<T>()` works for generic union instances (`Slot<int>()`). `U()` is a
  zero-value construction, not a constructor call: unions still declare no
  constructors/methods/destructors.
- This makes the direct spelling consistent with `is_value(U)` /
  `has_default(U)` and with generic `T()` instantiated at a union; `U(value)`
  still reports the brace-list diagnostic.
- Spec: 03 S03.4.R02.3, 04 S04.1.R01.5/R02.1/R02.5, 10 S10.6, and decision 96
  record the value-type treatment.
- Tests: `union_zero_value`; extended HIR unit test for `U()` and generic
  union zero values. Verified: full regression 840/840, `muc_unit_tests`
  595/595.

## Performance / size evidence

- Not affected. `U()` lowers to the same zero-value assignment as `{}`; no
  new generated code shapes and no runtime change.

#### build 803 — 2026-12-11

Union value-type construction expressions.

- `U(expr)` initializes the first declared member and `U(name = expr)` the named
  member, mirroring the brace forms; at most one member may be set, named and
  positional arguments cannot be mixed, and the remaining storage bytes are
  zeroed. `U()` remains the zero value.
- Generic union instances support the same forms (`Slot<int>(5)`,
  `Slot<int>(value = 6)`), sharing the struct generic-construction path.
- Unions still declare no constructors: `U(...)` is a value-type construction
  expression, and a constructor declaration in the union body is still rejected.
- The obsolete `union_call` negative test (`U(1)` must fail) is removed.
- Tests: `union_ctor_expr`; negative `union_ctor_multi`, `union_ctor_mixed`,
  `union_ctor_unknown`; extended HIR unit test. Verified: full regression
  843/843, `muc_unit_tests` 596/596.

## Performance / size evidence

- Not affected. Union construction lowers to the same `HirUnionLiteral` used by
  brace initialization; no runtime code or linked size change.

#### build 804 — 2026-12-11

Align generic struct value construction with ordinary structs.

- Explicitly instantiated generic structs support positional construction
  (`Pair<int>(1, 2)`), named construction (`Pair<int>(x = 1, y = 2)`, which
  must cover every field), and zero construction (`Box<int>()`). Previously
  every argument form reported "must declare a constructor before
  construction".
- With a user constructor, named arguments bind constructor parameters; without
  one, they bind aggregate fields. Missing/unknown/mixed arguments are
  diagnosed. Generic class `Name(...)` behaviour is unchanged.
- The aggregate construction logic is shared with ordinary structs via
  `build_struct_aggregate_construction`.
- Spec: 10 S10.4.R02.3.
- Tests: `generic_struct_aggregate`; negative `generic_ctor_missing`,
  `generic_ctor_unknown`, `generic_ctor_mixed`; extended HIR unit test.
  Verified: full regression 847/847, `muc_unit_tests` 597/597.

## Performance / size evidence

- Not affected. Generic struct construction reuses the existing
  `HirStructLiteral` / `HirConstruct` lowering; no new code shapes.

#### build 805 — 2026-12-11

Union diagnostics, anonymous-union layout modifiers, and DWARF.

- A default member initializer on a union or anonymous-union member
  (`int i = 5;`) now reports a targeted `E_SEMA_UNSUPPORTED` instead of a
  generic parse error.
- `{ i = 1, f = 2 }` no longer appends an `E_INTERNAL` after the "at most one
  member" diagnostic; multi-element union initializers stop after the error.
- Anonymous unions accept `packed` and `align(N)` at member position
  (`packed union { ... };`, `align(N) union { ... };`). The modifiers apply to
  the hidden union type and are evaluated per generic instance (value
  parameters and `sizeof`/`alignof`). Layout parsing is shared with top-level
  declarations via `Parser::parse_layout_modifiers`.
- Anonymous unions emit C-compatible DWARF: the hidden field and its union type
  have empty names, so debuggers promote the members instead of showing
  synthetic `$anon$N` / `T.$anon` names.
- `union_reference_only` is renamed to `union_has_lifecycle_members`; its
  comments state that decision 91 rejects such members at declaration and the
  predicate is only a defensive guard for erroneous unions.
- Spec: 02 S02.6.R01.2, 03 S03.4.R02.4/R05.1, decision 93.
- Tests: `anon_union_layout`; negative `anon_union_layout_packed`,
  `union_member_dmi`, `union_init_multi_named`; extended HIR and codegen
  unit tests. Verified: full regression 851/851, `muc_unit_tests` 601/601.

## Performance / size evidence

- Not affected. The changes are diagnostics, layout resolution on hidden types,
  and debug metadata names; generated code and linked size are unchanged.

#### build 806 — 2026-12-12

Syntax-check dead directive arms (18 S18.4.R04.1).

- `splice_directives_with_arms` records every `#if`/`#elif`/`#else` arm
  (chain, ordinal, parent, active, content spans) while splicing;
  `DirectiveForce` can force one arm of a chain to be selected.
- The loader re-splices each dead arm with its ancestor chain forced and runs
  a syntax-only parser into a scratch sink. The live parse is clean, so new
  diagnostics come from content the real configuration dropped. Dead `use`
  lines are not loaded, and `#error` / `#warning` / `#hint` / `#assert` do not
  trigger (empty `on_use`, scratch splice sink). Per-unit deduplication uses
  `(DiagId, file, begin, end, message)`.
- Known limitation: malformed directives inside a dead arm are not merged;
  the pass merges parser syntax diagnostics only.
- Spec: 18 S18.4.R04.1 / R03 / R04.4.
- Tests: directive unit tests `reports_arms_and_forces_a_dead_arm`,
  `forcing_a_nested_dead_arm_keeps_ancestors`; regression `if_dead_syntax`,
  `if_dead_nested`, `if_dead_valid`. Verified: full regression 887/887,
  `muc_unit_tests` 604/604, CTest 329/329.

## Performance / size evidence

- Full corpus regression: 1m28.25s → 1m21.09s (noise; no regression).
  `--check` on directive-heavy units is within the noise interval. Units
  without dead arms pay no extra parse; linked size is unchanged.

#### build 807 — 2026-12-12

Value-range numeric conversions and operator operand conversions.

- `implicitly_convertible` decides numeric conversions by value range:
  same-signedness integers need `bits(S) <= bits(T)`; unsigned → signed
  needs strictly wider; signed → unsigned is never implicit; any integer
  converts to a float; `float → double` is the only implicit float widening.
  `isize`/`usize` use their target pointer width.
- `common_numeric_type` joins two numerics (wider side wins; equal ranges
  prefer the pointer-width form), rejecting `int`/`uint` and `long`/`ulong`.
- Binary arithmetic and comparisons join numeric operands; range `for-in`
  joins both bounds and derives the induction/step type; compound assignment
  converts the right side to the left value type.
- Operator call lowering now materializes implicit conversions for by-value
  parameters in both the static and member operator paths, matching what the
  matcher accepts.
- Removed 79 redundant `as isize` casts from `libs/std` and the test corpus;
  64-bit sentinel constants keep an explicit cast so the width stays stated
  for 32-bit targets.
- Spec: decision 101; 02 S02.3.R02/R05/R07/R10, 04 S04.5.R01/R02,
  05 S05.1.R03/S05.2.R04.6.
- Tests: type-table conversion/join unit tests; regression `numeric_join`
  and the updated operator fixture. Verified: `muc_unit_tests` 606/606,
  CTest 329/329.

#### build 808 — 2026-12-12

Static arrays copy by value (decision 99, S02.2.R06.2).

- `copyable(T[N])` now follows the element type instead of being always false.
  Copy initialization (`T[N] b = a;`), whole assignment (`b = a;`), by-value
  parameters, by-value returns, `for row in ...` bindings, and struct fields of
  static-array type all copy element by element.
- Arrays whose element declares lifecycle hooks use the synthesized derived
  array copy/move operations, matching the existing struct-field path; managed
  elements retain/release through the aggregate RC helpers.
- `extern`/`export` still reject by-value array parameters and returns because
  C has no array values; C ABI structs may contain static arrays (is_pod and
  C ABI qualification unchanged).
- A single by-value copy larger than 256 bytes reports the
  `H_LARGE_ARRAY_COPY` hint (not an error).
- Tests: `hir.lowers_static_array_copies`,
  `hir.lowers_multidimensional_static_arrays`; regression `array_copy`,
  `array_copy_nocopy`, `array_extern_param`; the six old "array cannot be
  copied" error cases were removed. Verified: `muc_unit_tests` 607/607,
  CTest 329/329.
- Spec: 02 S02.2.R06.2/R06.5, 05 S05.2.R04.7, 07 S07.3.R04.5/S07.4.R01,
  00 decision 99 (decisions 42/76 annotated as superseded).

#### build 809 — 2026-12-13

Union delta audit fixes (decision 102 and D1–D7).

- `const C as C` now removes the read-only class-handle view and requires an
  `unsafe` block; `C as const C` remains safe. Safe const stripping reports
  `E_SEMA_UNSAFE_REQUIRED`. Regression `const_as_strip` and
  `const_as_strip_safe`.
- Generic constraints and `#if` recognise `packed_safe(T)` and
  `union_member_safe(T)`; `is_pod(union)` is defined when every member is POD.
  Unit test `hir.accepts_layout_safety_predicates`.
- Unions whose members all reject the all-zero representation get the
  `H_UNION_NO_ZERO_VALUE` hint (the zero value remains constructible).
  Unit test `hir.hints_union_without_zero_value`.
- Anonymous-union constructors are covered by regression `anon_union_ctor`
  (implementation already supported them).
- Spec: decision 102; 09 S09.5.R06.5, 11 S11.1.R02.4/S11.6.R01,
  10 S10.6.R03, 02 S02.6.R03.2, 03 S03.2.R01.8/S03.4.R02/R04/R05,
  18 S18.5.R04, 07 S07.4.R07.7; lib_spec platform-selection/layers/
  compiler-architecture/c-bindings.
- Verified: `muc_unit_tests` 608/608, CTest 329/329.

#### build 810 — 2026-12-13

Raw object layer for value types (struct, static arrays, scalars, String; decision 103).

- `std.mem` adds `construct_at<T>(T*[, move T])` and `destroy_at<T>(T*)` as
  compiler-recognised builtins, plus `alloc_object_array<T>(n)` /
  `free_object_array<T>(p, n)` and the owning helpers
  `new_object<T>()` / `delete_object<T>(p)` /
  `new_object_array<T>(n)` / `delete_object_array<T>(p, n)`.
- `alloc_object*`, `free_object*`, `new_object*`, and `delete_object*` are
  constrained to `is_value(T)`; class/interface handles are rejected. Class
  instances continue to use `new C(...)`.
- Default construction zeroes placement storage directly (`HirZeroPlace`)
  instead of materialising a zero temporary, so constructing managed fields in
  uninitialised raw storage never releases uninitialised bytes. Default arrays
  construct element-wise; `destroy_at` runs the destructor/release path without
  freeing storage.
- `new_object` frees storage when construction throws; `new_object_array`
  destroys already-constructed elements and frees storage on both `Error` and
  `Exception`.
- Tests: regression `raw_object`, `raw_class_alloc`, `raw_class_object`;
  unit 609/609, CTest 329/329.

#### build 811 — 2026-12-13

Restore field member promotion (`promote`; decision 104, 03 S03.2.R03).

- Parser/AST: member declaration `promote [all] field [{...}];` with optional
  `unsafe`; contextual `promote`/`all`; absolute whitelist (`name`, `this.name`,
  `field.name`) and incremental selection (`+name`, `-name`, `=this.name`,
  `=field.name`); duplicate/empty/mode diagnostics.
- Sema/HIR: per-type (and per generic instantiation) promote table; base is the
  field type's own public instance methods (`all` adds public fields); strict
  disjointness against the wrapper's own/interface/anonymous-union-flattened/
  visible-extension names; global provider/claim resolution with explicit
  conflict diagnostics. No layout, `sizeof`/`alignof`/`offsetof`, identity, RC,
  conformance, itable, C ABI or symbol changes.
- Desugaring: `w.m(args)` → `w.f.m(args)` / `(*p).m(args)` and `w.x` → `w.f.x`;
  pointer fields require `unsafe promote` and get the normal null check
  (`NullReferenceError`); invalid/dangling pointers are UB-11. Class and
  interface fields work through their handles; pointer-to-class/interface
  targets are supported. Promotion is non-transitive; interface defaults and
  extensions are not promoted.
- Const: promoted receivers use the field path's const view; nested const
  receivers are checked through a dedicated place-constness query (no change to
  `place_type`). Ref-returning promoted methods work in assignment/compound
  assignment.
- Generics: promoted sets resolve per instantiation; a type-parameter field
  uses the instantiated type's own members; scalar instantiations yield an empty
  set; `-name` is a no-op on instantiations that lack it.
- Tests: regression `promote_*` (16 positive, 26 negative, including overload,
  cross-unit generic, private-field, pointer-receiver arrow, `// SAFETY:`,
  class-wrapper, ref-field, non-promotable field, private/static/extension/
  default-method exclusions, pointer scalar, private-section, and
  generic-extension-conflict cases); full regression 935/935, CTest 329/329;
  clean build zero warnings.
- Spec: decision 104; 00 decisions 22/27/54 amendments; 01/03/06/07/08/09/10/
  11/12/13/15/17/19, appendix grammar/glossary/interactions/ub, design_spec
  compiler-architecture/hir-contracts; lib_spec unchanged (Box/Rc/Arc stay on
  explicit accessors).

#### build 812 — 2026-12-14

Revise promote pointer syntax and wrapper-body visibility (decision 105).

- Syntax: a pointer field is promoted as `unsafe promote *p`; `*` marks the
  pointee and is required for pointer fields, rejected on value fields.
  `promote p` / `unsafe promote p` on a pointer, `promote *p` without
  `unsafe`, and `*`/`unsafe` on a non-pointer are errors.
- Visibility: promoted names are not members of the wrapper inside the
  declaring type's own or extension bodies. `this.m()`, bare `m()`, `this.x`,
  and bare `x` no longer resolve through the promote table; use the field path
  (`a.m()` / `p->m()` / `a.x` / `p->x`, with `unsafe` for raw pointers).
  External receivers keep the promoted surface; `(this)` is treated like
  `this`.
- Also includes the earlier fix that keeps `unsafe promote *p` pointer access
  safe outside an `unsafe` block: HIR/MIR dereference projections carry a
  `trusted` bit set only by promote desugaring, the MIR verifier accepts it,
  and lowering still emits the null check.
- Tests: `promote_pointer_safe`, `promote_pointer_handle_safe` (safe call
  sites, struct/class/interface, null paths); `promote_pointer_no_star`,
  `promote_pointer_no_unsafe`, `promote_star_non_pointer`,
  `promote_this_member`, `promote_bare_member`; field-path positives inside
  wrappers; full regression, CTest 329/329.
- Spec: decision 105; 00 decisions 22/27/54/104, 03 S03.2.R03.1/.2/.9/.13,
  01/13/appendix (grammar, glossary, interactions, ub), 19 conformance and the
  conformance rule map.

#### build 813 — 2026-12-14

Allow zero-sized structs (ZST; decision 107, supersedes decision 92).

- Parser/layout: `struct Empty { }` is accepted; empty and all-ZST aggregates
  have `sizeof = 0` / `alignof = 1`; static arrays of ZST elements are layout
  ready with stride 0; `align(N)` on a zero-sized struct/union is rejected for
  now (`E_SEMA_UNSUPPORTED`).
- Pointers: `p ± n`, `++`/`--`, and `p[i]` are no-ops for zero-sized pointees;
  `p - q` is rejected with `E_SEMA_ZST_POINTER_DIFF`; zero-size access requires
  a non-null aligned pointer but no allocation; distinct ZST objects may share
  addresses.
- C ABI: zero-sized types are recursively rejected by value in `extern`/`export`
  parameters, returns, and extern variables; `T*` remains allowed.
- std.mem: zero-size `alloc_object`/`alloc_object_array` return a canonical
  non-null aligned pointer without allocating; `free_object*` is a no-op;
  `n == 0` still returns null; construct/destroy loops keep hook counts.
- MIR fix: a zero-sized struct literal temporary is zero-initialized, so a class
  whose only field is an empty struct passes the MIR verifier.
- Tests: `empty_struct`, `empty_struct_array`, `empty_struct_class`,
  `empty_struct_union`, `empty_struct_mem`, `empty_struct_ffi_ptr`; must-fail
  `empty_struct_align`/`export`/`ffi_global`/`ffi_nested`/`ffi_value`/`local`/
  `ptrdiff`; unit 613/613, CTest 331/331, regression 968/968; clean build zero
  warnings.
- Spec: decision 107; 00 decision 92 superseded; 02/03/04/07/13/17/19,
  appendix/ub.md, conformance rule map.

#### build 814 — 2026-12-14

Close the build-812 review batch (19 issues: expressions, match, noexcept,
lambdas, f-string, enums, and driver diagnostics).

- Expressions: address-of rejects moved-from places and value-returning calls
  while accepting ref returns; `?` is rejected in `noexcept` functions and
  `para` sections; negative unsuffixed literals adopt a narrower expected
  signed type within range; static-array `move` checks element movability.
- Match: range/guard arms now run overlap, unreachable, and exhaustiveness
  checks (guarded arms do not cover); class scrutinees require a `null` arm or
  `else`; variant value bindings require a copyable payload unless moving;
  nested payload patterns (`Outer.A(Inner.X(x))`) are parsed recursively with
  per-level tag projections and recursive coverage; qualified variant patterns
  compare unqualified type identity (const extension receivers).
- Variant construction: `V()` and declaration block initialization default the
  first alternative with each payload default-initialized; arguments and a
  first payload without a default are rejected. `V{}` as a general expression
  remains rejected per 04; tracked as a spec-spelling decision.
- noexcept: interface methods (bodyless and default) parse and carry noexcept
  through signatures/conformance; lambdas parse `(params) noexcept =>` and
  produce noexcept function/delegate types; fn→delegate conversion compares
  noexcept/unsafe.
- Lambdas: duplicate or conflicting captures are rejected.
- f-string: non-decimal formatting of signed integers uses the source width
  (`int -42` → `ffffffd6`, `08x` works); enum interpolation formats through its
  underlying `int`; user-defined types keep a std.fmt diagnostic.
- Enums: initializers are parsed as const-int expressions (arithmetic, shifts,
  mask, and already-folded unit constants); `sizeof`/qualified enum references
  remain tracked in the TODO.
- Driver: single-source commands reject extra operands; `muc test --filter`
  with no match reports the filter instead of a missing corpus.
- Tests: new `issue259`–`issue281` regression families; CTest 335/335,
  regression 1059/1059; clean build with zero warnings.
- Spec: conformance rule map notes the 0.1 f-string interpolation type set.

#### build 815 — 2026-12-14

Add `const class` / `const struct` and the `is_const(T)` predicate.

- Parser/AST: `const` declaration modifier for class/struct (after layout
  modifiers); `const shared class` and `promote` in a const aggregate are
  rejected in 0.1.
- Type table: declaration-level `is_const` flag; built-in error classes are marked
  const; generic instances inherit the flag.
- Sema: public instance fields and methods of a const aggregate must be const;
  construction/lifecycle code may write `this` and call private non-const
  helpers on `this`; const and static methods treat same-type objects as read-only
  (field writes, mutable ref/move arguments, `for ref`/`for move`, non-const
  method calls, and mutable ref returns are rejected); constructors may only
  mutate `this`.
- Exceptions: a concrete exception must be a `const class`; `AssertionError` and
  the built-in error classes are const; `throw` accepts `const E` handles; the
  pending-mode throw tag is unqualified so const handles match class catch tags.
- Generic constraints: `is_const(T)` is available; it is declaration-level,
  shallow, and not a sendable/shareable/thread-safety predicate.
- Tests: `const_class_basic`, `const_struct_basic`, `const_struct_private`,
  `const_class_*` negative cases, `throwable_not_const`, `is_const_false`, plus
  HIR unit tests; CTest 335/335, unit 616/616, pending/unwind both green.
- `std.string`: `String` is now `public const struct String`; private fields are
  const with default initialization, and every factory/transform uses positional
  aggregate construction instead of post-construction field writes.
  `StringBuilder` remains non-const.
- `std.mem.construct_at` default construction now zeroes raw storage before running
  the constructor, so managed fields cannot release uninitialized garbage.
- Docs: spec 00 decision 109, 03/07/08/09/10/11/13/14/16/19, grammar/glossary,
  `lib_spec/errors.md`. `is_const` in `#if` remains a follow-up.

#### build 816 — 2026-12-15

Implement the initialization-syntax redesign (decisions 110–113).

- Declarations: local bindings require `=` initialization (`T x = expr`, `auto x = expr`);
  bare `T x;` and `T x(...)` direct-initialization declarations are rejected. `T(...)` and
  `T()` remain expressions; `T()` is limited to named types, aliases, type parameters, and
  built-in scalar names.
- Default values: scalar zero/false/0.0, enum first member, pointer/function/delegate null,
  struct field defaults (explicit > default member initializer > `Field()`), union zero bytes,
  variant first alternative, static-array recursive default, `String()` empty, and
  dynamic-array/class/interface `null`. User constructors (including copy/move and `implicit`)
  suppress implicit `T()` and `{...}` aggregate initialization.
- Array literals: `[...]` is self-typed with numeric join and recursive nested inference; `[]`
  is contextual only. Static arrays fill missing elements with defaults (not the last value);
  dynamic arrays allocate the exact length (non-null empty handle). Range fills support
  `..`/`..=`, constant integer bounds, negative bounds, unsigned checks, nesting, mixing,
  empty ranges, and an implementation expansion limit.
- Aggregate `{...}` is restricted to struct/union, supporting named positional-free forms with
  declaration-order evaluation, nested named fields, anonymous-union flattened names, and union
  member selection. `T(name = ...)` named aggregate and constructor calls require full
  coverage; ordinary calls reject named arguments.
- `implicit` conversion constructors: hard keyword, struct-only, single by-value or
  `const ref` parameter, source builtin conversion, exact > builtin > implicit ranking,
  ambiguity/duplicate detection, once-only conversion, and the specified allowed/excluded
  contexts. Constructor overload ranking now honors unsuffixed-literal adaptation.
- `Elements<T>`: built-in read-only borrowed view with `for x`/`for const ref x`/`for i, x`,
  `.length()`, checked read-only `e[i]`, conversions from static/const/dynamic arrays and
  literals (including empty `[]` and range literals), invariant element type, no default/null,
  assignment/swap rejection, and non-escape checks for fields, returns, lambda captures, generic
  storage, arrays, and C ABI signatures.
- Lambda syntax now requires the `lambda` hard keyword; old capture/call forms are rejected
  and `delegate` remains the contextual function-type keyword.
- Built-in `Elements` cannot be shadowed by user declarations (including type parameters,
  fields, parameters, locals, and functions); array literals infer `[]` element types for
  containers with an `implicit` `Elements<T>` constructor.
- Tests: new runtime cases `init_syntax`, `init_order`, `implicit_ctor`, `implicit_ctor_extra`,
  `elements_view`, `elements_more`, `lambda_expr`, and negative cases covering old syntax,
  implicit conversion exclusions/duplicates, Elements escapes/shadowing, named coverage, and
  range limits; unit tests migrated to the new rules. CTest 335/335, unit 616/616, regression
  1077/1077; clean build zero warnings.
- Docs: spec decision 110–113 updates across lexical/type/aggregate/expression/function/
  aggregate/class/interface/generic/const/memory/errors/concurrency/FFI/conformance chapters,
  grammar, glossary, interactions, rule map, and `discuss/2026-12-15-initialization-syntax.md`.

#### build 817 — 2026-12-15

Implement `enum E : T` underlying integer types (decision 114).

- Syntax/AST: `enum E : T { ... }`; optional `T` parsed as a type expression; omitted defaults to
  `int`.
- Types: `TypeInfo::underlying` recorded for enums; `bits`/`align` follow the underlying scalar;
  `enum_underlying()`/`is_signed_enum()`/`integer_value_fits()` added. Allowed: `byte`/`char`/
  `short`/`ushort`/`int`/`uint`/`long` (aliases allowed); `isize`/`usize`, `ulong`, non-integer
  types, and `const` are rejected. `#if`/directive layout mirrors the underlying width.
- HIR: variant values (explicit and implicit next) are range-checked against the underlying type;
  manifest constant unsignedness and constant `as E` checks use the underlying type; f-string
  enum formatting uses the underlying type; array range-fill validates the underlying range.
- Codegen: enum LLVM type uses the underlying width; signedness queries (`Generator::is_signed`,
  comparisons, `as` extensions) follow the underlying type; sub-int enums promote to `int` in C
  variadic calls; DWARF enum base type and `IsUnsigned` follow the underlying type.
- Bug fixes exposed by the work: enum relational comparison now respects signedness (previously
  unsigned for all enums, e.g. `-1 < 0` was false); f-string no longer truncates wide enums to
  `int`; manifest constant evaluation treats unsigned enums as unsigned.
- Tests: new `enum_underlying` runtime case (layout, casts, comparisons, defaults, constants,
  alias, match, runtime cast check, f-string, variadic promotion) with expected output; negative
  cases for range/negative/implicit overflow/long overflow/ulong/isize/const/bool/pointer;
  parser and type-table unit tests; ABI probe extended with a byte-backed enum across C
  (`c_small_next`/`c_small_sum`/`mulan_small_next`). CTest 335/335, unit 618/618, regression
  1087/1087; clean build zero warnings (mingw64). Windows ABI probe passes; Linux/macOS coverage
  via CI.
- Known limitation: `ulong` as underlying is rejected for now because enum initializer folding is
  signed 64-bit; enable together with moving enum initializer evaluation to HIR (#268, TODO).

## Performance / size evidence

- build 817: Not affected for existing programs: enums without `: T` keep `int` (32-bit signed)
  layout, casts, comparisons, and ABI as before; a non-default underlying type uses the same LLVM
  width, sign extension, and C ABI path as the corresponding integer scalar type. No runtime or
  standard-library change; no L1 benchmark or linked-size comparison was run, so no
  "faster/smaller" claim is made.
- build 816: initialization syntax and semantics are front-end/HIR lowering changes; existing
  migrated programs emit the same aggregate/constructor/array-element operations as before.
  Array default fills and range expansion are compile-time, with a bounded expansion limit.
  No L1 benchmark or linked-size comparison was run, so no "faster/smaller" claim is made.
- build 815: `const class/struct` is a compile-time declaration and sema check;
  the pending-mode throw tag is unqualified to the same class id used by catch
  matching, and `String` factories/transformations now use aggregate
  initialization (same stores, no post-construction writes). The default
  `std.mem.construct_at` form zero-fills raw storage before running a default
  constructor; this affects only placement construction / `new_object*` on
  structs with constructors, not ordinary `new`, stack, or String literal paths.
  Linked size is unchanged; no L1 benchmark was run, so no "faster/smaller" claim
  is made.

- build 814: Not affected. Emitted code is structurally the same tag checks and
  payload projections a hand-written nested match would produce; signed
  non-decimal f-string formatting adds a same-width unsigned cast before the
  existing helper call; enum interpolation is an int cast. No runtime, layout,
  or ABI change.

- build 813: Non-ZST paths are unchanged: every new branch is gated by `sizeof(T) == 0` /
  `bits == 0`; the MIR edit only zeroes a zero-sized struct literal temporary.
  ZST values emit no memory traffic, and the existing layout/C ABI checks for
  non-ZST types are untouched. Linked size and representative loads are
  unchanged; no new L1 performance claim is made.

- build 812: Not affected. The conversion nodes lower to the same LLVM casts the
  explicit `as isize` produced, and the operator fix only adds a cast where
  codegen previously left the argument at the wrong width. Linked size and
  representative loads are unchanged.
