# 19 Conformance

Status: draft (spec mapping format, diagnostic catalog, and conformance levels; mapping status and audit tracking are in `spec/design_spec/test-matrix.md`)
Depends: 00–18, appendix/grammar.ebnf, appendix/ub.md
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S19.1.R01 ...

> This chapter defines the mapping contract from normative rules to compiler tests/diagnostics/acceptance programs. It adds no language semantics; on conflict, the normative text of 00–18 prevails.
> Purpose: every normative rule can be traced to at least one test or an explicit `planned` marker; a `frozen` version MUST NOT have unexplained `planned` entries. Test names, implementation progress, and audit status are maintained in `spec/design_spec/test-matrix.md`, not written into the normative text.

---

## 1. Scope

This chapter specifies:

- the mapping format and coverage requirements from rule IDs to tests/diagnostics/acceptance programs;
- test categories;
- the diagnostic catalog (diagnostic ID/rule/severity/message elements/tests);
- conformance levels and the platform matrix;
- conformance requirements before freezing.

This chapter does not specify:

- the concrete test-framework implementation (the compiler repository's `tests/run_tests.py` prevails);
- performance benchmarks (`bench/`);
- standard library API tests (StdLibSPEC/library tests).

### S19.1.R01 Authoritative inventory

1. The **machine-readable per-rule inventory** is in `spec/lang_spec/conformance/rule-map.csv`, columns:
   `rule_id, chapter, title, status, tests, notes`.
2. The tables in this chapter are summary/explanation; on conflict with the CSV, the CSV's `rule_id/status/tests` prevails, but the semantics are governed by the corresponding chapter.
3. `tools/check-conformance.py --check` MUST pass:
   - every `### Sxx.y.Rzz` rule heading has exactly one row;
   - there are no unknown/duplicate `rule_id`s;
   - `status` ∈ `covered` / `partial` / `planned` / `informative`;
   - `covered`/`partial` MUST have `tests`;
   - non-`informative` MUST have `notes`.
4. Adding or removing rule headings MUST keep the CSV in sync; run the checking script in CI/before commits.

### S19.1.R02 Scale and status queries

1. Rule-heading counts, mapping-row counts, and status distribution are not written into the normative text; the live output of `python -I tools/check-conformance.py` prevails.
2. Historical snapshots, per-rule test mappings, and audit tracking are recorded in `spec/design_spec/test-matrix.md` §10.
3. When adding/removing rule headings, `rule-map.csv` MUST be updated and the checking script re-run.

---

## 2. Test categories

The mapping from normative rules to tests uses the following categories:

- `run`: compile, run, assert on stdout/exit code;
- `must-fail`: MUST fail to compile; diagnostic text/rule ID match;
- `check`: static check/diagnostic snapshot, without running;
- `IR`: backend/IR structure assertions (devirt, layout, exception-handling structure, etc.);
- `ABI`: C ABI/layout/symbols/calling convention;
- `probe`: one-off validation program, not included in the regression suite.

- A rule MAY map to multiple categories; at least one.
- Test names use `snake_case`, corresponding to the rule topic; cross-chapter rules use `<chapter>_<topic>`.
- Negative tests MUST assert the "specific error", not merely "failure": error code/rule ID/key message.
- Diagnostic text may evolve; tests match stable IDs/rule IDs first, then key fragments.
- The test directory layout, how tests run, and coverage status are determined by the compiler repository/toolchain and recorded in `spec/design_spec/test-matrix.md`.

---

## 3. Mapping format

Each rule occupies one row in the mapping table:

```text
rule_id | status | tests | notes
```

- `rule_id`: the `Sxx.y.Rzz` in the specification.
- `status`:
  - `covered`: covered by at least one test;
  - `partial`: covers main paths, boundaries/diagnostics still to be added;
  - `planned`: test not yet implemented, MUST be cleared to zero before freezing;
  - `informative`: rationale/example, no test needed.
- `tests`: comma-separated test names/paths; write `—` when none.
- `notes`: covered boundaries, known gaps, platform conditions.

### S19.2.R01 Coverage requirements

1. Every normative rule MUST have one of `covered`/`partial`/`planned`; it MUST NOT be left empty.
2. A `frozen` chapter MUST NOT contain `planned`; `partial` MUST list gaps and tracking items.
3. Semantic rules (types/control flow/lifetime/concurrency) MUST have `run` or `must-fail`; pure ABI rules need at least `abi`/`ir`.
4. Diagnostic rules MUST have `must-fail`/`check`; message elements may evolve, but rule IDs/error categories are stable.
5. Cross-chapter interactions (e.g. interface×const, sealed interface×generics, exceptions×task) MUST have dedicated combination tests, not just single-chapter tests.
6. Features not included in 0.1 (class inheritance, `non-sealed`, `permits`, etc.) MUST have `must-fail` migration diagnostics.

---

## 4. Diagnostic catalog

### S19.3.R01 Format

Each diagnostic is registered as:

```text
diag_id | rule_id | severity | category | message_key | tests
```

- `diag_id`: stable diagnostic ID (e.g. `E_CLASS_BASE`); the compiler implementation may additionally have a numeric code.
- `severity`: `error` / `warning` / `note`; a suppressible warning MUST be marked.
- `category`: lexical/type/visibility/class/interface/lifetime/concurrency/ABI/migration.
- `message_key`: message elements (not the full wording); wording may be localized/evolve.
- Migration diagnostics MUST give old-form→new-form suggestions.

### S19.3.R02 First-batch diagnostics for new features
| diag_id | rule_id | severity | category | message_key | tests |
|---|---|---|---|---|---|
| `E_SYNTH_CONST_FIELD` | S07.3.R02.8 | error | type | synthetic constructor cannot initialize non-default const field | `class_synth_ctor` |
| `E_STRUCT_BODYLESS` | S07.2.R01.6 | error | type | class/struct method must have a body | `struct_bodyless` |
| `E_CLASS_BASE` | S08.2.R05.1 | error | class | class declaration cannot name a base class; after `:` only interfaces may be listed | `class_base_forbidden` |
| `E_CLASS_INHERIT` | S08.2.R05.2 | error | class | 0.1 does not support class inheritance | `class_inherit_forbidden` |
| `E_CLASS_LEGACY_MODIFIER` | S08.2.R05.2 | error | migration | `final`/`sealed`/`open`/`virtual`/`override`/`abstract`/`super`/`protected` class syntax has been removed | `class_legacy_modifier` |
| `E_CLASS_CTOR_SYNTAX` | S07.2.R03.2 | error | type | class can only be constructed with new; `C(...)`/`C()` is illegal | `class_ctor_syntax` |
| `E_NAMED_ARG_NON_CTOR` | S06.1.R02.5 | error | type | ordinary function/method/function value/builtin calls do not accept named arguments | `named_arg_non_ctor` |
| `E_NAMED_ARG_MISMATCH` | S04.1.R02.3 | error | type | named argument missing/duplicated/unknown or mixed with positional arguments | `named_arg_mismatch` |
| `E_BORROW_ESCAPE` | S06.7.R02.3 | error | lifetime | borrow escapes the lifetime of its root | `borrow_escape_local` |
| `E_BORROW_ROOT_MOVED` | S06.7.R02.4 | error | lifetime | root is moved/dropped/reallocated while a borrow is alive | `borrow_root_moved` |
| `E_NO_COMMON_TYPE` | S02.3.R10 | error | type | `if` expression/`match` arms have no common type; reports both types | `common_type_mismatch` |
| `E_IF_EXPR_CONTEXT` | S04.1.R04.2 | error | syntax/type | block-style `if` expression not in a whitelisted position (initializer/right-hand side of simple assignment/`return`/final value statement of a value block) | `if_expr_context` |
| `E_IF_EXPR_NO_VALUE` | S04.1.R04.4 / S05.1.R04.4 | error | type | non-diverging `if` expression arm lacks a non-`void` value statement | `if_expr_no_value` |
| `E_ENUM_VALUE` | S03.3.R01.2/R02.3 | error | type | enum explicit/implicit value out of underlying type range; `int as E` safe runtime out-of-range throws `TypeCastException` | `enum_value_range` |
| `E_UNION_READ_UNSAFE` | S03.4.R02.2 | error | type | safe code reads a union's bool/enum/pointer member | `union_read_unsafe` |
| `E_REF_LEFT_MOVED` | S06.1.R02.2 | error | lifetime | ordinary `ref` parameter still moved-from at return; use `move T` and write `move x` at the call site | `ref_left_moved` |
| `E_BORROW_HANDLE_MEMBER` | S06.7.R02.9 | error | lifetime | class handle and one of its members are borrowed at the same time | `borrow_handle_member` |
| `E_DYNAMIC_REF_SAFE` | S09.4.R08.11 | error | lifetime | `dynamic I` dispatching a `ref` return must be in `unsafe` | `dynamic_ref_unsafe` |
| `E_VARIANT_PAYLOAD_REF_ESCAPE` | S03.5.R05.2 | error | lifetime | variant payload ref returned/stored/escaped/passed to a ref-returning function; requires `unsafe` | `variant_payload_ref_escape` |
| `E_CUSTOM_FOR_REF_UNSAFE` | S05.2.R04.11 | error | lifetime | custom container `for ref`/`const ref` has no borrow guard; requires `unsafe` | `custom_for_ref_unsafe` |
| `E_REF_RETURN_FROM_PARAM_IN_METHOD` | S06.7.R01.7 | error | lifetime | method returns a ref pointing to a ref/const ref parameter (parameters do not escape in a method) | `ref_return_from_param_in_method` |
| `E_REF_RETURN_MULTI_ROOT` | S06.7.R01.7 | error | lifetime | free function returning ref has multiple ref/const ref parameters | `ref_return_multi_root` |
| `E_REF_RETURN_NO_ROOT` | S06.7.R01.7 | error | lifetime | free function returning ref has no ref/const ref parameter | `ref_return_no_root` |
| `E_REF_RETURN_MOVE_REF` | S06.7.R01.7 | error | lifetime | method/function returning ref contains a move parameter | `ref_return_move_ref` |
| `E_REF_RETURN_ROOT` | S06.7.R01.7 | error | lifetime | method ref return root is not `this`; free function ref return is not the unique ref parameter | `ref_return_root` |
| `E_REF_RETURN_ALIASABLE` | S06.7.R01.8 | error | lifetime | safe ref return points to independent aliasable inner storage; requires guard/`unsafe` | `ref_return_aliasable` |
| `E_NOTHROW_REQUIRED` | S13.3.R04.5 | error | type | safe `take`/`take_or_default`/`replace` require nothrow hooks | `nothrow_required` |
| `E_PARA_SECTION_TYPE` | S16.2.R01.5 | error | type | non-diverging section of a `para` expression has final statement that is not a non-`void` value statement/no common type | `para_section_type` |
| `E_SEMA_PARA_CONTROL` | S16.2.R01.3 | error | control flow | `return` inside a `para` section, or `break`/`continue` jumping out of a section | `para_return`/`para_break`/`para_continue` |
| `E_PARA_FOR_RESULT` | S16.2.R02.4 | error | type | non-diverging body of a `para for` expression has final statement that is not a non-`void` value statement | `para_for_result` |
| `E_MATCH_ARM_NO_VALUE` | S05.3.R01.10/15 | error | type | non-diverging arm of a `match` expression has no value statement/final statement is not a non-`void` value statement/no common type | `match_arm_no_value` |
| `E_UNSAFE_VALUE_CONTEXT` | S05.6.R02.6 | error | safety | `unsafe` value block not in a whitelisted position (initializer/right-hand side of simple assignment/`return`) or nested/parenthesized | `unsafe_value_context` |
| `E_UNSAFE_VALUE_MISSING` | S05.6.R02.7 / S05.1.R04.4 | error | safety | non-diverging `unsafe` value block lacks a non-`void` value statement at the end | `unsafe_value_missing` |
| `E_MEMBER_INTERNAL` | S07.2.R02.1 | error | migration | member-level internal has been removed; use private or an internal type | `member_internal_migration` |
| `E_INTERNAL_CROSS_LIBRARY` | S15.4.R03.1 | error | visibility | internal top-level declarations cannot cross libraries | `internal_cross_library` |
| `E_SIGNATURE_VISIBILITY_LEAK` | S15.4.R03.6 | error | visibility | signature type visibility is lower than the declaration's effective visibility | `signature_internal_leak` |
| `E_SEALED_IFACE_EVIDENCE` | S09.4.R11.4 | error | interface | sealed interface cannot be implemented via cross-library evidence | `sealed_iface_evidence` |
| `E_EXTEND_ORPHAN` | S12.3.R05.1 | error | extension | `extend D with I` not declared in the owning library of the target type or interface | `extend_orphan_cross_library` |
| `E_UNIT_FILE_OUTSIDE_LIBRARY` | S15.3.R01.2 | error | library | unit/entry file must be inside the library top-level directory | `unit_file_outside_library` |
| `E_FLAT_UNIT_FILE` | S15.3.R01.2 | error | library | flat dotted file names/directory names are not allowed | `flat_unit_file_rejected` |
| `E_UNIT_HEADER_NAME_MISMATCH` | S15.3.R01.3 | error | library | unit header name does not equal the file name stem | `unit_name_mismatch` |
| `E_UNIT_NAME_INVALID` | S15.3.R01.3 | error | library | unit header name is not a valid identifier/stem | `unit_name_invalid` |
| `E_UNIT_DUPLICATE` | S15.3.R01.5 | error | library | different search roots provide the same full unit name | `unit_duplicate` |
| `E_UNIT_VISIBILITY_USE` | S15.3.R02.3 | error | library | gate of the target unit does not allow the use (private/cross-library internal) | `use_private_unit_rejected`, `use_internal_cross_library_rejected` |
| `E_USE_RELATIVE_ESCAPE` | S15.3.R02.1 | error | library | relative use crosses the library root | `use_relative_escape` |
| `E_SYNC_PAYLOAD_NOT_SENDABLE` | S16.1.R07.1/4 | error | concurrency | payload of `Mutex<T>`/`RwLock<T>`/`Channel<T>`/`Arc<T>` is not `sendable` (class/array/interface, etc.) | `sync_payload_not_sendable` |
| `E_THREAD_CAPTURE_NOT_SENDABLE` | S16.1.R06.2/3/4 | error | concurrency | capture/send across task/thread is not `sendable`; includes ref/this/raw/class/Rc/array/interface | `thread_capture_not_sendable` |
| `E_SHARE_MUTABLE_NOT_SYNC` | S16.1.R06.5 / S16.1.R07.4 | error | concurrency | directly sharing mutable class/array/interface; requires Arc/Mutex/Channel/actor | `share_mutable_not_sync` |
| `E_SYNC_GUARD_ESCAPE` | S16.1.R07.5 | error | concurrency | `MutexGuard`/`RwLockGuard` stored or sent across scopes/tasks | `sync_guard_escape` |
| `E_THREAD_JOIN_REQUIRED` | S16.6.R02.6 | error | concurrency | `Thread` destructed without join; 0.1 does not allow safe detach | `thread_join_required` |
| `E_UNSAFE_SAFETY_COMMENT_MISSING` | SS.1.R07.2 | error | safety | `unsafe` block lacks a preceding `// SAFETY:` comment | `unsafe_safety_comment_missing` |
| `E_UNSAFE_SAFETY_COMMENT_EMPTY` | SS.1.R07.2 | error | safety | `// SAFETY:` comment is empty/has no substantive reason | `unsafe_safety_comment_empty` |
| `E_UNSAFE_FN_SAFETY_DOC_MISSING` | SS.1.R07.3 | error | safety | `unsafe fn` declaration lacks `/// # Safety` documentation | `unsafe_fn_safety_doc_missing` |
| `E_POINTER_EXPLOSION_UNSAFE` | S02.4.R03 | error | type | dereference/pointer arithmetic/read-write through pointers and other explosive points not inside `unsafe` | `pointer_explosion_unsafe` |
| `E_SEMA_ZST_POINTER_DIFF` | S02.4.R04.9 | error | type | `p - q` on ZST pointers; element distance is undefined, use index/length instead | `empty_struct_ptrdiff` |
| `E_UNSAFE_UNUSED` | SS.1.R07.1 | warning | safety | `unsafe` block has no explosive point; narrow or remove it | `unsafe_unused` |
| `E_IFACE_OVERRIDE_FINAL` | S09.4.R13.6 | error | interface | attempts to override a method already sealed by `final override` | `iface_override_final` |
| `E_IFACE_FINAL_NO_BODY` | S09.4.R13.6 | error | interface | `final override` has no default method body | `iface_final_no_body` |
| `E_FINAL_OUTSIDE_IFACE_OVERRIDE` | S09.3.R02.4 | error | interface | `final` does not appear together with `override`/appears on a class member | `final_outside_iface_override` |
| `E_THROW_NULL` | S14.1.R04.2 | error | exception | `throw null` literal; a dynamic null throws NullReferenceException at the throw point | `throw_null` |
| `E_CATCH_ALL_REMOVED` | S14.1.R03.4 | error | exception | 0.1 does not provide `catch (...)`; use `catch (Exception)` or a concrete class/interface | `catch_all_removed` |
| `E_THROWABLE_REMOVED` | S14.1.R02.5 / S14.1.R03.4 | error | migration | the `Throwable` source interface has been removed | `throwable_removed` |
| `E_CATCH_TARGET_INVALID` | S14.1.R03.6 | error | exception | catch class does not implement Exception, or the interface cannot be implemented by an exception | `catch_target_invalid` |
| `E_THROW_NOT_THROWABLE` | S14.1.R04.1 | error | exception | dynamic type of throw does not implement Exception | `throw_not_throwable` |
| `E_IFACE_SINGLE_REDECLARE` | S09.4.R13.4 | error | interface | single-inheritance sub-interface redeclares a non-virtual method with the same signature | `iface_single_redeclare` |
| `E_IFACE_MULTI_UNRESOLVED` | S09.4.R13.5 | error | interface | multiple-inheritance non-virtual same-signature conflict not explicitly resolved in the sub-interface | `iface_multi_unresolved` |
| `E_IFACE_MIXED_REQUIRES_OVERRIDE` | S09.4.R13.7 | error | interface | mixed virtual/non-virtual conflict resolved with an ordinary declaration instead of override | `iface_mixed_requires_override` |
| `E_IFACE_OVERRIDE_INVALID` | S09.4.R13.5 | error | interface | `override` has no matching virtual parent method/signature mismatch | `iface_override_invalid` |
| `E_IFACE_OVERRIDE_NONVIRTUAL` | S09.4.R13.4 | error | interface | `override` written on a non-virtual method | `iface_override_nonvirtual` |
| `E_IFACE_EXPLICIT_CALL_TARGET` | S09.4.R13.2 | error | interface | receiver of `I.foo(receiver)` does not satisfy I/I is not visible | `iface_explicit_call_target` |
| `E_UNSAFE_UNIT_VAR_MISSING` | S15.7.R02.1 | error | migration | top-level non-const variables must be declared `unsafe` | `unsafe_unit_var_missing` |
| `E_UNSAFE_UNIT_VAR_TYPE` | S15.7.R02.3 | error | type | bare declaration of an unsafe unit variable contains RC/class/interface/String/dynamic array/cleanup (non-trivial types require an explicit initializer) | `unsafe_unit_var_type` |
| `E_UNSAFE_UNIT_VAR_ACCESS` | S15.7.R02.4 | error | type | read/write/ref access to an unsafe unit variable must be inside unsafe; taking its address to form a pointer in safe code is allowed | `unsafe_unit_var_access` |
| `E_UNIT_INIT_POSITION` | S15.7.R01.2 | error | library | runtime-initialized unit object declared before all selected uses or interleaved with uses | `unit_init_position` |
| `E_UNIT_INIT_FORWARD_DEPENDENCY` | S15.7.R01.2 | error | library | initializer of a runtime-initialized unit object forward-depends on a runtime object declared later in the same unit (including through reachable functions/methods) | `unit_init_forward_dependency` |
| `E_UNIT_INIT_PARALLEL` | S15.7.R01.4 | error | library | initialization path statically reaches thread/task/`para` creation | `unit_init_parallel` |
| `E_USE_FILESYSTEM_PATH` | S15.3.R02.1 | error | library | use does not allow `/`, `\\`, `.mu`, or `./`/`../` | `use_filesystem_path_rejected` |
| `E_LAYOUT_TARGET` | S02.6.R01.2 | error | layout | layout modifiers can only be applied to struct/union | `layout_target_rejected` |
| `E_LAYOUT_DUPLICATE` | S02.6.R01.4 | error | layout | duplicate packed/align(N) | `layout_duplicate` |
| `E_ALIGN_CONST` | S02.6.R01.5 | error | layout | align(N) is not a compile-time integer | `align_not_const` |
| `E_ALIGN_POW2` | S02.6.R01.5 | error | layout | align(N) is not a power of 2 | `align_not_pow2` |
| `E_ALIGN_RANGE` | S02.6.R01.5 | error | layout | align(N) is out of range | `align_range` |
| `E_ALIGN_NATURAL` | S02.6.R01.5 | error | layout | non-packed align(N) is smaller than natural alignment | `align_below_natural` |
| `E_PACKED_FIELD_UNSAFE` | S02.6.R03.1 | error | layout | packed field does not satisfy packed_safe | `packed_field_unsafe` |
| `E_PACKED_REF` | S02.6.R03.4 | error | layout | ref binds to a packed field with align != 1 | `packed_ref_unaligned` |
| `E_ASSERT_FALSE` | S18.3.R05 | error | compile-time | #assert condition is false | `directive_assert_false` |
| `E_DIRECTIVE_MESSAGE` | S18.3.R04/R05 | error | compile-time | diagnostic directive message is not a string literal | `directive_message_invalid` |
| `W_DIRECTIVE_WARNING` | S18.3.R04 | warning | compile-time | selected #warning | `directive_warning` |
| `N_DIRECTIVE_HINT` | S18.3.R04 | note | compile-time | selected #hint | `directive_hint` |
| `E_IFACE_IMPL_VISIBILITY` | S09.4.R05 | error | interface | interface implementation member has insufficient visibility | `iface_impl_visibility` |
| `E_CONST_CLASS_MEMBER` | S11.4.R03.2 | error | error | public instance fields/methods of a const class/struct must be const | `const_class_public_member` |
| `E_CONST_CLASS_MUTATION` | S11.4.R03.3–7 | error | error | const method/static/constructor writes an object of the same class, or calls a non-const method of the same class | `const_class_mutation` |
| `E_THROWABLE_NOT_CONST` | S14.1.R02.2 | error | error | concrete exceptions must be declared const class | `throwable_not_const` |
| `E_CATCH_UNREACHABLE` | S14.1.R03.9 | error | error | catch order unreachable/duplicate | `catch_unreachable` |
| `E_MATCH_SEALED_INEXHAUSTIVE` | S05.3.R01.6 | error | match | sealed interface not exhaustive and no else | `match_sealed_inexhaustive` |
| `E_MATCH_OPEN_NO_ELSE` | S05.3.R01.6 | error | match | open type requires else | `match_open_no_else` |
| `E_MATCH_NULL_MISSING` | S05.3.R01.6 | error | match | nullable scrutinee requires null/else | `match_null_missing` |
| `E_MATCH_ARM_POSITION` | S05.3.R01.3 | error | match | `else` / `_` fallback arm is not last | `match_else_not_last`, `match_underscore_not_last` |
| `E_RECURSIVE_TYPE_ALIAS` | S10.3.R06.6 | error | generics | directly or indirectly recursive type alias | `type_alias_recursive_unused`, `type_alias_circular` |
| `E_LAMBDA_CAPTURE_MISSING` | S06.4.R03.2 | error | function | lambda body references an uncaptured outer local variable | `lambda_uncaptured_local` |
| `W_CATCH_RETHROW_ONLY` | S14.2.R01.8 | warning | style | catch only rethrows | `catch_rethrow_only` |
| `E_ASSERT_BUILTIN_SIGNATURE` | S18.5.R12.1 | error | compiler | std.debug.assert/debug_assert signature or default value does not match | `assert_builtin_signature` |
| `E_ASSERT_AS_VALUE` | S18.5.R12.1 | error | compiler | using assert/debug_assert as a function value/taking its address/redefining it | `assert_as_value` |
| `E_DEFAULT_PARAM_NON_TRAILING` | S06.1.R04.1 | error | function | non-default parameters follow a default parameter | `default_param_non_trailing` |
| `E_DEFAULT_PARAM_NON_CONST` | S06.1.R04.2 | error | function | default value is not a compile-time constant/references this/parameter/runtime value | `default_param_non_const` |
| `E_DEFAULT_PARAM_KIND` | S06.1.R04.3 | error | function | ref/const ref/move parameter has a default value | `default_param_kind` |
| `E_DEFAULT_PARAM_CONTEXT` | S06.1.R04.4 | error | function | constructor/interface/override/lambda/extern/export/user builtin uses default parameters | `default_param_context` |
| `E_QUESTION_ON_NON_RESULT` | S04.5.R03.1 | error | expression | `?` applied to a non-Result/Option | `question_on_non_result` |
| `E_QUESTION_ERROR_MISMATCH` | S04.5.R03.2 | error | expression | Result error type does not match the current return type | `question_error_mismatch` |
| `E_QUESTION_OPTION_IN_RESULT` | S04.5.R03.4 | error | expression | Option `?` appears in a function returning Result | `question_option_in_result` |
| `E_QUESTION_RESULT_IN_OPTION` | S04.5.R03.4 | error | expression | Result `?` appears in a function returning Option | `question_result_in_option` |
| `E_QUESTION_OUTSIDE_RESULT_FN` | S04.5.R03.7 | error | expression | current function does not return Result/Option | `question_outside_result_fn` |

- `W_*` are suppressible warnings; they MUST NOT be upgraded to errors to change semantics.
- Migration diagnostics MUST include an example of the new spelling.

### S19.3.R03 Base pipeline and general diagnostics

The following IDs are registered by the compiler diagnostic registry for lexing/parsing/semantics/migration and the compilation pipeline;
together with the first batch of feature diagnostics in S19.3.R02 they form the current complete compiler diagnostic catalog.
| diag_id | rule_id | severity | category | message_key | tests |
|---|---|---|---|---|---|
| `E_INVALID_TARGET` | — | error | Compiler | invalid target triple | — |
| `E_UNSUPPORTED_TARGET` | — | error | Compiler | unsupported target | — |
| `E_EH_DISABLED` | — | error | Compiler | exceptions are disabled for this target | — |
| `E_C_ABI_TYPE` | — | error | ABI/Target | type is not C ABI compatible | — |
| `E_ATOMIC_UNSUPPORTED` | — | error | ABI/Target | atomic width is not supported on this target | — |
| `E_DSO_BOUNDARY` | — | error | ABI/Target | operation crosses a dynamic library boundary | — |
| `E_DEBUG_ASSERT_IN_NOEXCEPT` | — | error | Compiler | 'debug_assert' is not allowed in a 'noexcept' function | — |
| `E_SOURCE_NOT_FOUND` | — | error | Source | source file not found | — |
| `E_SOURCE_IO` | — | error | Source | cannot read source file | — |
| `E_INTERNAL` | — | error | Compiler | internal compiler error | — |
| `E_LEX_INVALID_CHARACTER` | — | error | Lexing | invalid character in source | — |
| `E_LEX_UNTERMINATED_COMMENT` | — | error | Lexing | unterminated block comment | — |
| `E_LEX_UNTERMINATED_LITERAL` | — | error | Lexing | unterminated literal | — |
| `E_LEX_INVALID_NUMBER` | — | error | Lexing | invalid number literal | — |
| `E_LEX_INVALID_ESCAPE` | — | error | Lexing | invalid escape sequence | — |
| `E_LEX_INVALID_LITERAL` | — | error | Lexing | invalid literal | — |
| `E_LEX_INVALID_ENCODING` | — | error | Lexing | source is not valid UTF-8 | — |
| `E_PARSE_EXPECTED_TOKEN` | — | error | Syntax | unexpected token | — |
| `E_PARSE_UNEXPECTED_TOKEN` | — | error | Syntax | unexpected token | — |
| `E_PARSE_NESTING_TOO_DEEP` | — | error | Syntax | nesting exceeds the 48-level limit | — |
| `E_SEMA_UNKNOWN_NAME` | — | error | Semantics | unknown name | — |
| `E_SEMA_DUPLICATE_NAME` | — | error | Semantics | duplicate declaration | — |
| `E_SEMA_AMBIGUOUS` | S09.4.R13.1/3 | error | Semantics | ambiguous lookup/overload/conversion/operator call | — |
| `E_SEMA_UNKNOWN_TYPE` | — | error | Semantics | unknown type | — |
| `E_SEMA_TYPE_MISMATCH` | — | error | Semantics | type mismatch | — |
| `E_SEMA_INVALID_OPERAND` | — | error | Semantics | invalid operand type | — |
| `E_SEMA_ARGUMENT_COUNT` | — | error | Semantics | wrong number of arguments | — |
| `E_SEMA_UNSUPPORTED` | — | error | Semantics | not supported yet | — |
| `E_SEMA_RETURN_TYPE` | — | error | Semantics | return type mismatch | — |
| `E_SEMA_MISSING_INITIALIZER` | — | error | Semantics | missing initializer | — |
| `E_SEMA_LITERAL_RANGE` | — | error | Semantics | integer literal is out of range | — |
| `E_SEMA_NOT_CONSTANT` | — | error | Semantics | expected a constant expression | — |
| `E_SEMA_VOID_VALUE` | — | error | Semantics | void cannot be used here | — |
| `E_SEMA_CONST_ASSIGNMENT` | — | error | Semantics | cannot assign to a const local | — |
| `E_SEMA_LOOP_CONTROL` | — | error | Semantics | loop control outside a loop | — |
| `E_SEMA_UNSAFE_REQUIRED` | — | error | Semantics | operation requires an unsafe block | — |
| `E_SEMA_NON_EXHAUSTIVE` | — | error | Semantics | match is not exhaustive | — |
| `E_SEMA_CONST_METHOD` | — | error | Semantics | const method cannot modify the receiver | — |
| `E_SEMA_PRIVATE_ACCESS` | — | error | Semantics | cannot access a private member | — |
| `E_PROMOTE_TARGET` | — | error | Migration | invalid promote declaration | — |
| `E_PROMOTE_POINTER_SAFE` | — | error | Migration | a pointer field requires 'unsafe promote *p' | — |
| `E_PROMOTE_UNSAFE_NON_POINTER` | — | error | Migration | 'unsafe promote' requires a pointer field | — |
| `E_PROMOTE_NO_EFFECT` | — | error | Migration | promote declaration promotes no member | — |
| `E_PROMOTE_CONFLICT` | — | error | Migration | promote name conflict | — |
| `E_PROMOTE_SAFETY_DOC_MISSING` | — | error | Migration | 'unsafe promote *p' requires a '/// # Safety' doc comment | — |
| `E_DIRECTIVE` | — | error | Compile-time | invalid directive | — |
| `E_MEM_INTRINSIC` | — | error | Compiler | invalid memory intrinsic call | — |
| `H_LARGE_ARRAY_COPY` | — | hint | Hint | copying a large static array | — |
| `H_UNION_NO_ZERO_VALUE` | — | hint | Hint | union has no valid zero-valued member representation | — |

---

## 5. Conformance levels and platform matrix

1. **Language core**: all normative rules in 00–18; every target MUST pass the same set of semantic tests (identical output/diagnostics).
2. **Platforms**:
   - Windows x64 (MSVC EH/COFF);
   - Linux x64 (Itanium EH/ELF);
   - macOS (Itanium/compact unwind);
   - freestanding (disabled per 10/13 or platform-equivalent implementation).
3. **ABI**: C ABI/layout/calling-convention tests run per target; Mulan's internal class/interface ABI is only guaranteed within the same build/same runtime.
4. **Libraries**: StdLibSPEC API/behavior tests are independent; language conformance does not vouch for library behavior.
5. **Tooling**: migration diagnostics (old `as` null, member `internal`, no final/sealed) are part of compiler conformance; wording may evolve, diagnostic IDs are stable.
6. Rules not supported by a platform MUST be explicitly marked `unsupported` in 13 and MUST NOT be silently skipped; `unsupported` does not count as `planned`, but there MUST be documentation/tests proving compile-time rejection or defined behavior.

---

## 6. Pre-freeze conformance requirements

1. A `frozen` section MUST NOT contain `planned`; `partial` MUST list the gaps and tracking items.
2. Adding or removing rule headings MUST be synchronized with `rule-map.csv` and pass `python -I tools/check-conformance.py --check`.
3. The diagnostic catalog MUST cover new features and migration diagnostics in 00–18; diagnostic IDs are stable and wording may be localized.
4. Every UB entry in `appendix/ub.md` MUST have a mapping to a test or to "the safe path is rejected by the compiler"; safe failures map only to `Exception`.
5. Legacy test families MUST be mapped to a rule_id item by item.

See `spec/design_spec/test-matrix.md` §10 for the actual check status, per-rule test names, legacy mapping progress, and audit process.

---

## 7. Open questions

1. Should binary tests for precompiled modules/sealed metadata enter 0.1 conformance?
2. Should performance benchmarks (EH/RC/class layout) be a conformance gate, or a separate non-blocking bench?
3. Diagnostic ID stability/localization strategy: stable IDs, translatable wording; needs alignment with toolchain/LSP.
4. Freeze criteria for `partial`: is every rule required to have at least one positive + one boundary test; currently only non-empty tests are required.
5. Should `rule-map.csv` be a release artifact (shipped with the spec version), and should the English version share the same rule_id/status?
