# Compiler audit — Round 3/10 (landed subset)

This note records which findings from the round-3 audit branch apply to the current tree,
what was changed, and what was already addressed by earlier work. It replaces the branch
description in #46, which claimed all 21 corrections and had not been built.

## Landed in this change

| # | Area | Correction |
|---:|---|---|
| 1 | Unsigned decimal formatting | `String.__format_uint` formats decimal through `%llu`; f-string lowering selects the helper from the operand's signedness. Hex and octal stay on the shared bit-preserving path. |
| 2 | F-string lexing | The lexer tracks interpolation depth, nested quotes (including triple quotes), raw strings and both comment forms, so a nested literal no longer terminates the formatted string. |
| 5 | Static array layout | `lower_type_impl` rejects an array whose element bits times the length overflow the 64-bit layout size. |
| 6 | Enum evaluation | The implicit next-enumerator counter saturates at `INT64_MAX` instead of overflowing while the out-of-range diagnostic is produced. |
| 7 | Array range-fill evaluation | The distance is computed in unsigned arithmetic, the remaining capacity is checked first, and the inclusive loop terminates on the end value instead of computing `end + 1`. |
| 8-10 | Range-for induction | The loop step block stops before the induction update or the synthetic index counter would wrap. The guard sits in the step block, so it also runs after `continue`. |
| 11-12 | Range steps | A negative step on an unsigned range and a step outside the bound type's representable limits are rejected. |
| 13 | Target integer semantics | `TypeTable` carries `TargetInfo.char_signed` and reports plain `char` with the target's signedness. |
| 14-19 | Imported constants | Boolean and integer operands are no longer mixed: logical operators require booleans, equality requires matching operand kinds, and arithmetic, bitwise, shift and ordered comparisons reject booleans. |
| 20 | Float-to-integer constants | The bound check uses the exact half-open interval `[-2^63, 2^63)`. |
| 21 | Diagnostic caret alignment | Display width decodes UTF-8 code points: combining marks are zero-width, East Asian wide/full-width characters and emoji are two cells, everything else is one. |

## Already present on `main`

- Pointer, static-array and dynamic-array types live in separate interning maps, so the
  reported `pointer_to(T)` / `array_of(T, 0)` and dynamic/static key collisions cannot occur.
- Callable interning now uses kind-tagged string keys (this change), removing the
  remaining hash-collision window between function pointers and delegates.

## Regression coverage

- `tests/unit/fixtures/ulong_string_format.mu` (`cli_build_run_ulong_string_format`).
- `tests/unit/lexer_test.cpp`, `tests/unit/parser_test.cpp`: nested literal and triple-quoted
  literal inside an interpolation.
- `tests/unit/type_table_test.cpp`: per-target plain-`char` signedness.
- `tests/unit/hir_test.cpp`: array-layout overflow, enum counter, range-fill capacity,
  unsigned negative step and out-of-range step.
- `tests/unit/loader_test.cpp`: mixed bool/integer constant operators, accepted pure-bool
  operators, float constants at and below the int64 bound.
- `tests/unit/fixtures/range_forin.mu`: ranges ending at the signed maximum, an overflowing
  step, and the `continue` path.

## Verification

514/514 unit tests and 305/305 CTest pass on the landed tree (build 710).
