# Compiler audit — Round 5/10 (landed subset)

This note records what was landed from the round-5 branch. The branch is based on an older
`main` and rewrote line endings, so only the layout checks were ported.

## Landed

| # | Area | Correction |
|---:|---|---|
| 1 | Nested static-array size | `array_of` checks element bits times length before interning; an overflow publishes a zero-sized, invalid array instead of a wrapped type. |
| 2 | Struct field offsets and final size | Immediate structs and forward-declared struct completion use checked alignment/addition, validate every stored 32-bit offset, and check the final byte-to-bit conversion. |
| 3 | Union size and nested member validity | Unions use checked size/alignment arithmetic and reject a member whose own layout is invalid; an invalid union stays incomplete with zero size. |

The struct and union layout math is shared through `compute_struct_layout` and
`compute_union_layout`, which also reject fields that are themselves invalid or not
value-complete.

## Regression coverage

- `types.static_array_element_size_overflow_is_rejected`
- `types.struct_field_start_beyond_uint32_is_rejected` (immediate and placeholder paths)
- `types.union_with_invalid_nested_array_is_rejected`

## Verification

519/519 unit tests and 305/305 CTest pass on the landed tree (build 712).
