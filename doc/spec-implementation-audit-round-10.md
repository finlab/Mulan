# Compiler audit — Round 10/10 (landed)

This round hardens the String formatting helpers used by f-string lowering.

## Landed

| # | Area | Correction |
|---:|---|---|
| 1 | Float format-string injection | `String.__format_float` inserted its public `format` character directly into the C `snprintf` format string. It now accepts only the documented conversions (`f/F/e/E/g/G`) and throws `InvalidOperationError` for anything else, so a specifier such as `%n` cannot reach the variadic call. |
| 2 | Formatting width and precision bounds | `__format_int` and `__format_uint` reject a width above `INT_MAX - 64`; `__format_float` rejects precision below `-1` or above `INT_MAX - 64`, and the same width bound. The helpers throw `OutOfMemoryError` before computing the format buffer or allocation size. |

## Regression coverage

`tests/regression/cases/string_api.mu` rejects an invalid float format character (`'n'`), an
oversized integer width and an oversized float precision, all before `snprintf` is called.

## Adaptation

`__format_uint` (the unsigned decimal path added in round 3) mirrors the integer width guard;
it is not covered by the branch, which predates that helper.

## Verification

519/519 unit tests and 305/305 CTest pass on the landed tree (build 715).
