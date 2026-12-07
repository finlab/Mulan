# Compiler audit — Round 4/10 (landed subset)

This note records what was landed from the round-4 branch. The branch itself could not be
merged: its "rebase" commits reproduced an older type-table design (`composites_`) and
rewrote line endings across the touched files.

## Landed

| # | Area | Correction |
|---:|---|---|
| 1 | Class object field offsets | Class objects validate field alignment and offset addition before storing a 32-bit offset; a field that cannot be placed invalidates the layout instead of publishing a truncated offset. |
| 2 | Class object size and borrow header | The borrow-word offset, the final byte count and the bit conversion are checked in both the immediate and the forward-declared completion path. |
| 3 | Variant payload offsets | Every aligned payload offset is checked against the 32-bit offset representation before narrowing. |
| 4 | Variant payload size | Payload-size addition, alignment and bit conversion are checked; a nested payload whose own layout is invalid propagates the invalidity. |

HIR reports an invalid class, struct, union or variant layout at the declaration site and at
generic instantiation, using `TypeTable::layout_valid`.

## Adaptation

The branch required completion (`is_complete`) for every field type. That is wrong for the
current type table: builtin scalars never set `is_complete`, and arrays of scalars never
become complete. The landed check therefore requires completion only for value-shaped
aggregates (struct, union, variant) and a non-zero width for arrays; class handles, pointers
and scalars are accepted because their width is already known.

## Regression coverage

- `types.class_object_layout_rejects_offsets_and_sizes_that_do_not_fit` covers the immediate
  and forward-declared class paths with a 4 GiB field.
- `types.variant_payload_layout_rejects_truncated_offsets` covers a payload offset beyond
  `uint32_t` and checks that the variant is left invalid with zero size.

## Verification

516/516 unit tests and 305/305 CTest pass on the landed tree (build 711).
