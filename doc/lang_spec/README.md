# Mulan 0.1 Spec Workspace

This directory is the **private draft workspace** for the Mulan 0.1 language specification. The spec is maintained per chapter in separate files, discussed and reviewed block by block. **It is not frozen before 0.1 release**: it continues to be refined and improved during compiler/library implementation; the freeze gate is completed before release.

Design principles: **completeness, efficiency, simplicity, coherence** (see `00-scope.md` S00.2.R04). Tensions are weighed in this order; coherence is also a freeze gate—no unresolved contradictions may remain.

**Directory boundary**: this directory contains only the **language specification** (syntax, static/runtime semantics, UB, user-visible C ABI/layout contracts, diagnostic rules, and conformance requirements). Compiler implementation strategy/internal ABI/symbol mangling/implementation status/test mapping belong to `../design_spec/`; discussion records belong to the repository root `../../discuss/`.

---

## 1. Language and Release Strategy

- **Private workspace (this directory)**: the spec text is written in **Chinese** to make author reading and discussion easier.
- **After finalization**: translate to English and place in the public repository (`D:\dev\Mulan\docs\spec\` or the final chosen location).
- **Code, keywords, type names, syntax tokens, error codes** stay in English and are not translated:
  - `struct`, `class`, `interface`, `Result`, `Option`, `panic`, `unit`, `use`
  - parentheses, operators, EBNF production names
- **Terms are annotated with English on first occurrence**, e.g.: 值类型 (value type), 引用类型 (reference type), 存储模式 (storage mode).
- **Rule IDs are not translated or changed**: the Chinese and English versions MUST use the same set of rule IDs.
- **The Chinese version is the working source**; the English version is the release translation. Modify the Chinese version first, then sync the English version, to avoid the two specs evolving separately.
- When publishing English publicly, state the corresponding spec version / freeze date; do not maintain two "current versions".

---

## 2. Directory Structure

```text
doc/lang_spec/               # language spec (English release)
  README.md                  # index, conventions, process
  00-scope.md                # goals, non-goals, terminology, normative words, exemplar
  safety.md                  # safety contract overview (cross-chapter, unnumbered)
  01-lexical.md              # lexical, token, literal, keyword, comment
  02-types.md                # primitive types, type kinds, conversion, mutability
  03-aggregate.md            # enum / union / POD struct / variant
  04-expressions.md          # expressions, operators, precedence, evaluation order
  05-control-flow.md         # control flow, scope, match
  06-functions.md            # functions, methods, overloading, lambda/delegate
  07-struct-value.md         # struct value semantics, construct/destruct, copy/move/drop
  08-class.md                # class identity/RC/weak; shared class ARC/gate/capabilities; no class inheritance; promote see 03
  09-interfaces.md           # nominal interface, default methods, dynamic I, sealed interface
  10-generics.md             # generics, constraints/predicates, inference, monomorphization, aliases
  11-const.md                # complete const semantics
  12-extension.md            # extend D with I; retroactive conformance
  13-memory.md               # Box/Rc/Arc/Weak, allocator, dynamic array/String
  14-errors.md               # Result/Option, ?, Exception, throw/catch/noexcept
  15-modules.md              # unit/use/visibility/signature closure/evidence/initialization and cleanup order
  16-concurrency.md          # para/channel/task/memory model, std.atomic, std.sync
  17-ffi-abi.md              # C ABI, layout, export, unsafe/C boundary
  18-comptime.md             # #if/#error/#warning/#hint/#assert, target constants, define table
  19-conformance.md          # diagnostics, examples, conformance test mapping
  conformance/
    rule-map.csv             # rule title / mapping → status/tests/notes (machine-readable authoritative list; size is given by the check script output)
  appendix/
    grammar.ebnf             # lexical + declaration/expression/statement/pattern/directive draft EBNF
    ub.md                    # centralized list of UB
    glossary.md              # bilingual glossary
    interactions.md          # feature interaction matrix
```

Consistency check: `python -I tools/check-conformance.py --check` (checks that rule titles, `rule-map.csv`, rule references, predicate tables, and retired terms agree).

---

## 3. Normative Words

The Chinese text uses fixed normative verbs, mapped to RFC 2119 style in English translation:

| Chinese | English | Strength |
|---|---|---|
| 必须 | MUST | required |
| 不得 | MUST NOT | prohibited |
| 应当 | SHOULD | recommended, justified exceptions allowed |
| 不应当 | SHOULD NOT | not recommended, justified exceptions allowed |
| 可以 | MAY | optional |
| 未定义行为 | undefined behavior (UB) | the language guarantees nothing |
| 实现定义 | implementation-defined | the implementation MUST choose and document |
| 未指定 | unspecified | the implementation MAY choose freely within allowed bounds |

- "必须/不得" is used only in normative text;
- rationale, history, and examples go in **Rationale (informative)** or explanatory blocks;
- do not use "maybe/perhaps/later" as a normative rule; unresolved items go in `Open questions`.

---

## 4. Rule IDs and Cross-references

Every normative rule has a stable ID:

```text
S<chapter>.<section>.R<nn>
e.g.: S03.2.R01
```

- once assigned, **never renumbered**;
- when a rule is deleted, mark it `REMOVED` and do not reuse the ID;
- tests, discussions, implementations, and PRs reference rule IDs, not line numbers;
- cross-chapter references write `see S03.2.R01`, not "as above/below/previously stated";
- the English translation keeps the same IDs.

Conformance test naming:

```text
tests/spec/S03.2.R01_<short-name>.mu
```

Every normative rule has at least one positive example and one negative example (where applicable).

---

## 5. Chapter Template

```md
# 03 Aggregate types

Status: draft | review | frozen
Depends: 02 Types, 05 Control flow, 07 Struct & value
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S03.1.R01 ...

## 1. Scope
What this chapter defines and does not define.

## 2. Terminology
Chapter terms; reference appendix/glossary.md.

## 3. Syntax
Reference productions in appendix/grammar.ebnf; do not duplicate the whole grammar.

## 4. Static semantics
Type rules, constraints, checking rules.

## 5. Runtime semantics
Initialization, copy, move, destruction, evaluation order, error paths.

## 6. Interactions
Interaction with interfaces / generics / errors / memory / concurrency / ABI.

## 7. Errors and UB
Error behavior, panic/abort, undefined behavior.

## 8. ABI and layout
If this chapter involves layout/C ABI.

## 9. Examples
Positive/negative examples; annotated with conformance test IDs.

## 10. Open questions
List only genuinely unresolved items; open questions within the 0.1 scope must be cleared or explicitly deferred.

## Rationale (informative)
Why it is designed this way; not part of the normative text.
```

---

## 6. Definition of Done per Block

A block of spec is complete only when it satisfies at least:

- [ ] Scope is clear
- [ ] Terms are defined and entered into the glossary
- [ ] Normative rules with stable IDs exist
- [ ] Syntax has EBNF productions (where applicable)
- [ ] Static semantics/type rules are clearly written
- [ ] Runtime semantics/evaluation order are clearly written
- [ ] Errors/UB/ABI are clearly written (where applicable)
- [ ] Interactions with related chapters are entered into interactions.md
- [ ] Positive/negative examples are complete
- [ ] Every rule has a conformance test or an explicit test plan
- [ ] No unresolved questions within the 0.1 scope
- [ ] No vague "superseded/maybe later" paragraphs
- [ ] Passed AI/human red-team review

---

## 7. Chapter Status and Freeze Gate

Statuses:

- `planned`: only title/scope
- `draft`: being written
- `review`: content complete, awaiting cross-review
- `frozen`: frozen for 0.1, changes require a proposal

**Freeze gate before 0.1 release (not an implementation-start gate; revisions may continue during implementation):**

1. Status is `frozen` or `review` with explicit exemption;
2. No open questions in any 0.1 chapter;
3. No contradictions between chapters;
4. Glossary is complete;
5. EBNF covers all syntax;
6. Evaluation order, initialization, drop, error paths, memory model, ABI, and UB are all defined;
7. Interactions matrix is complete;
8. Conformance suite covers every rule;
9. Examples can be verified by the grammar/reference implementation;
10. At least one independent implementation check (reference interpreter / second implementation / rigorous red team).

The spec may be refined/optimized during implementation; after freezing before 0.1 release, only spec bugs are fixed, no features are added.

---

## 8. Translation Process (after finalization)

1. Mark the Chinese version `frozen` and freeze rule IDs;
2. Lock the English terms in the glossary;
3. Use AI for the first translation round, explicitly stating "do not translate code/IDs/keywords";
4. Human review: terminology, normativity, examples, cross-references;
5. Generate a Chinese-English rule ID correspondence check to ensure one-to-one mapping;
6. Publish the English version to the public workspace;
7. Later changes to the Chinese version must first update the English translation, or mark "English version lags behind".

---

## 9. Current Decisions and Discussion Records

- Error model decision: Result + ?, drop exceptions in 0.1 (`discuss/2026-11-21-error-model-decision.md`)
- Design conclusion: remove class inheritance, unify struct/class model (`discuss/2026-11-21-record-model-and-no-inheritance.md`)
- Compile-time configuration, allocator, and unsafe decisions (`discuss/2026-11-23-comptime-config-defines.md`)
- C++ exception model (0.1) (`discuss/2026-11-25-exception-model.md`)
- Complete const semantics (`discuss/2026-11-25-const.md`)
- Variant / Match (`discuss/2026-11-25-variant.md`)
- FFI / ABI decisions (`discuss/2026-11-25-ffi-abi.md`)
- 07/08/09 additional chapters (`discuss/2026-11-25-expressions-statements-functions.md`)
- class construction and named arguments (implemented) (`discuss/2026-11-26-class-construction-named-args.md`)
- safe UB convergence (implemented) (`discuss/2026-11-26-safe-ub.md`)
- common type (`discuss/2026-11-26-common-type.md`)
- Remove class inheritance (2026-11-27) (`discuss/2026-11-27-no-class-inheritance.md`)
- Restore promote (2026-12-13, decision 104; supersedes the removal conclusion of 2026-11-27) (`discuss/2026-12-13-reintroduce-promote.md`)
- Restore shared class (2026-12-13, decision 106; partially supersedes the removal conclusion of 2026-11-27) (`discuss/2026-12-13-shared-class-restore.md`)
- Allow empty struct / ZST (2026-12-14, decision 107; supersedes the ban in decision 92) (`discuss/2026-12-14-empty-struct-zst.md`)
- Remove shared types (2026-11-27; partially superseded by the 2026-12-13 restoration) (`discuss/2026-11-27-remove-shared-types.md`)
- Extension methods (keep `extend D { ... }`; implemented 2026-12-01, confirmed kept 2026-12-17) (`discuss/2026-12-01-extension-methods-plan.md`)
- Remove associated types/ordinary overloading/operator overloading (2026-11-27; operator overloading partially restored 2026-11-30) (`discuss/2026-11-27-remove-associated-overloads-operators.md`)
- Restore operator overloading (2026-11-30) (`discuss/2026-11-30-restore-operator-overloading.md`)
- Operator derivation rule correction (2026-12-17, decision 134) (`discuss/2026-12-17-operator-derivation.md`)
- Safety mechanism as its own chapter (2026-11-27) (`discuss/2026-11-27-safety-chapter.md`)
- abort / terminate / exception severity (2026-11-27) (`discuss/2026-11-27-abort-terminate-severity.md`)
- Safety framework implementation and spec sync (2026-11-28) (`discuss/2026-11-28-safety-framework-sync.md`)
- unsafe moves closer to Rust (2026-11-28) (`discuss/2026-11-28-unsafe-rust-like.md`)
- safe / debug four quadrants (2026-11-28) (`discuss/2026-11-28-debug-safety-quadrants.md`)
- Interface method conflicts and explicit calls (2026-11-28) (`discuss/2026-11-28-interface-dispatch.md`)
- Unified interface member resolution and keeping static interface default methods (2026-12-17, decision 133) (`discuss/2026-12-17-interface-member-resolution.md`)
- Non-null types, `?` and dual exception roots (2026-11-28) (`discuss/2026-11-28-nullability-error-model.md`)
- ref return roots: this-only methods + non-escaping parameters (2026-11-28) (`discuss/2026-11-28-ref-root-nonescape.md`)
- Restricted default parameters and debug builtins (2026-11-28) (`discuss/2026-11-28-default-params.md`)
- BorrowGuard: count gating + version diagnostics (2026-11-28) (`discuss/2026-11-28-borrow-guard-count.md`)
- std.rc / std.sync / std.channel / std.thread / std.fiber API design (`lib_spec/sync-api.md`)
- std.debug API design (assert/debug_assert/stack trace) (`lib_spec/debug-api.md`)
- Compiler architecture (high-level design) (`design_spec/compiler-architecture.md`)
- Safety parity with Rust: item-by-item judgments and items to decide (`discuss/2026-11-26-safety-parity.md`)
- Mulan borrow checker design draft (`discuss/2026-11-26-borrow-checker.md`)
- BorrowGuard / guarded cursor minimal API (`discuss/2026-11-26-borrow-guard-api.md`)
- BorrowGuard / guarded cursor scheme v1 (`discuss/2026-11-26-borrow-guard-scheme.md`)
- `para` vs `FiberGroup`: positioning and async/await alternative (`discuss/2026-11-26-para-vs-taskgroup.md`)
- Full discussion record (`discuss/2026-11-21-mulan-language-design-discussion.md`)

---

## 10. Current Chapter Status

| Chapter | File | Status |
|---|---|---|
| 00 Scope | `00-scope.md` | review (0.1 goals/non-goals/decisions) |
| Safety | `safety.md` | draft (safe/unsafe boundary, failure classification, memory/concurrency/FFI safety contract) |
| 01 Lexical | `01-lexical.md` | draft (token/literal/f-string/keyword; `align` contextual) |
| 02 Types | `02-types.md` | review (scalar/pointer/array/const basics/`packed`/`align(N)`) |
| 03 Aggregate | `03-aggregate.md` | draft (POD struct / enum / union / variant / `promote`) |
| 04 Expressions | `04-expressions.md` | draft (operators/precedence/evaluation/construction) |
| 05 Control flow | `05-control-flow.md` | draft (block/if/while/for/match/exception/para/unsafe) |
| 06 Functions | `06-functions.md` | draft (functions/methods/constructor overloading/operator overloading/lambda/delegate/capture/noexcept/restricted default parameters) |
| 07 Struct & value | `07-struct-value.md` | draft (struct methods/construction/destruction/copy/move/drop) |
| 08 Class | `08-class.md` | draft (identity/RC/weak; **shared class ARC/gate/capabilities; no class inheritance; promote see 03**) |
| 09 Interfaces | `09-interfaces.md` | draft (interface/default methods/dynamic I/sealed interface) |
| 10 Generics | `10-generics.md` | draft (generics/constraints/inference/monomorphization/aliases) |
| 11 Const | `11-const.md` | draft (const fields/methods/ABI/generics/UB boundary) |
| 12 Extension | `12-extension.md` | draft (`extend D with I;` retroactive conformance + `extend D { ... }` extension methods) |
| 13 Memory | `13-memory.md` | draft (Box/Rc/Arc/Weak/String/allocator) |
| 14 Errors | `14-errors.md` | draft (Result/Option/Exception/throw/catch/noexcept) |
| 15 Modules | `15-modules.md` | draft (library/unit/use/visibility; unit const and unsafe variables; App/Context) |
| 16 Concurrency | `16-concurrency.md` | draft (para/FiberGroup/std.thread, sendable/shareable/const_shareable, shared class gate, Arc/Mutex/Channel) |
| 17 FFI/ABI | `17-ffi-abi.md` | draft (C ABI/layout/extern/export/EH boundary) |
| 18 Comptime | `18-comptime.md` | draft (#if/#error/#warning/#hint/#assert/target/define) |
| 19 Conformance | `19-conformance.md` | draft (mapping format/diagnostic catalog/conformance levels; mapping status and audit tracking see `../design_spec/test-matrix.md` §10) |
| Appendix | `appendix/` | partial (glossary + ub + interactions; grammar.ebnf has draft syntax added) |
