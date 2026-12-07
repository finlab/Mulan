# Compiler audit — Round 9/10 (landed)

This round hardens `String` ownership and length arithmetic.

## Landed

| # | Area | Correction |
|---:|---|---|
| 1 | Static/owned constructors | `__from_static` documents its buffer contract and is `unsafe`; it rejects a negative count and a null buffer with a non-zero count. `__from_owned` rejects a negative count or one past the owner's length. |
| 2 | `cstr` allocation | Rejects a negative length and the `isize` maximum before computing `len + 1`, then allocates from the checked value. |
| 3 | `split` counter | Rejects a part count that would overflow `isize`. |
| 4 | `operator+` | Checks both lengths and the addition before allocating and copying, and stores the checked total. |
| 5 | `StringBuilder::reserve` | Checks `used + extra` and grows capacity with a loop that stops at the representable maximum instead of doubling blindly. |

The compiler-generated string literal path still calls `__from_static`; the unsafe marker is
the documented contract for its immortal buffer, and literal lowering is unaffected.

## Regression coverage

`tests/regression/cases/string_api.mu` extends with the oversized/growing cases where they are
observable from Mulan code; the arithmetic guards that cannot be reached from a well-typed
program are exercised by construction of the library paths.

## Verification

519/519 unit tests and 305/305 CTest pass on the landed tree (build 714).
