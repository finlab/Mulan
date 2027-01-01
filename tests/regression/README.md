# Regression corpus

This directory holds the language regression corpus ported from the phase 0
suite (`draft-validation-b306` tag), rewritten to the current specification.

- `cases/` — `.mu` programs compiled and run by `muc`.
- `expected/` — expected stdout, plus optional `@exit <code>`, `@ <args>`, and
  `@requires <feature>` marker lines. Use `@exit abort` for a runtime abort on the
  host platform. `@requires` skips the case unless the host target supports the
  named feature (for example `@requires parallel-para` on targets that use the
  sequential `para` lowering).
- `run.py` — runner; compares program stdout and exit code.

Run all cases directly, through CTest, or filter by name:

```powershell
python tests/regression/run.py
python tests/regression/run.py --filter bitwise -v
ctest --test-dir build -R regression --output-on-failure
```

## Ported families

Expressions and literals (`arith`, `bitwise`, `bool_ops`, `deep_parens`,
`numeric_literals`, `int_suffix`, `int_min_literal`), floating point
(`floatlit`, `float32_literal`, `float_arith`), characters and Unicode
(`char_bytes`, `unicode_escape`, `literals`), integer widths and shifts
(`unsigned_wrap`, `unsigned_range`, `shift_unsigned`), enums (`enum_cmp`),
pointers (`addr_rules`), and `main` arguments (`main_args`).

Later batches added struct value semantics and member operators (`struct_value`,
`struct_methods`, `member_op`), raw pointer helpers and allocation (`ptr`,
`arrow_basic`), static/dynamic rectangles and jagged arrays (`multidim`),
runtime safety errors (`bounds_error`, `null_reference`, `numeric_edge_check`,
`div_zero_check`), variants (`variant_match`), unit features (`use_list`,
`utf8_bom`, `global_unit_precedence`, `stringiter`, `member_visibility`),
unary operators (`op_neg`), interface defaults (`struct_iface_default`,
`struct_iface_default_xunit`), a linked list of self-referential class handles
with weak links (`class_list_node`), and `#if` inside bodies (`if_ctor_body`).

A third batch covers aggregate/variant recursion (`rec_indirect_ok`,
`generic_recursive`, `generic_selfref`), generic variants and weak fields
(`sum_basic`, `sum_generic`, `generic_sum_switch`, `generic_weak`), constructor
prologue order (`ctor_prologue_order`), ref returns (`ref_return`), and cross-unit
`export` ABI (`export_basic`, `export_abi_mutual`, `diamond_default`,
`iface_diamond_default`, `class_eqmix`, `weak_upgrade_match`).

A fourth batch covers arrays without decay (`arrays`), a grab-bag of enum,
`sizeof`, pointer arithmetic and `while true` (`extras`), unit-name shadowing
(`unit_name_var`), uncaught exceptions (`exception_uncaught`), variant
assignment/self-assignment (`sum_assign_release`, `sum_match`), and ref
parameter slots (`ref_param_write`, `ref_slot_ub`, `move_assign_prvalue`).

A fifth batch covers interface temporaries and exceptions (`is_rvalue_release`,
`class_iface_return`, `iface_return_paths`, `exception_owner`, `return_lifetime`)
and generic-instance lifecycle hooks (`generic_instance_hooks`).

A promote batch covers field member promotion (`promote_*`): default public methods,
`all` fields, outer-member shadowing (own/interface winners with the field path still
reachable), class/interface fields, pointer fields (`unsafe promote *p`, safe call sites
without an enclosing `unsafe` block, null checks), wrapper bodies using the
field path instead of promoted names, generic per-instantiation resolution,
function-valued fields, ref returns, const receivers, and the
declaration/instantiation diagnostics.

A zero-sized-type batch covers empty structs (`empty_struct`, `empty_struct_array`,
`empty_struct_class`, `empty_struct_union`, `empty_struct_mem`, `empty_struct_ffi_ptr`)
and their must-fail cases (`empty_struct_align`, `empty_struct_export`,
`empty_struct_ffi_global`, `empty_struct_ffi_nested`, `empty_struct_ffi_value`,
`empty_struct_local`, `empty_struct_ptrdiff`): size 0 / align 1, all-ZST
aggregates, zero-stride arrays, pointer-offset no-ops, all-ZST unions, variant
payloads, class fields, `std.mem` canonical pointers, recursive C ABI rejection,
and the `p - q` diagnostic.

A raw-object batch covers `construct_at<T[N]>` unwind cleanup
(`construct_at_array_unwind`): a throwing element constructor destroys the
constructed prefix for flat and nested static arrays, leaving the storage in the
unconstructed state. Over-aligned raw storage (`alloc_aligned`) checks that
`alloc_object<T>`/`alloc_object_array<T>` honour `alignof(T) > 16` and that the
aligned allocator family rejects a non-power-of-two alignment. A borrow-guard
batch covers borrowed for-in over custom containers (`custom_for_ref_unsafe`,
plus the must-fail `custom_for_ref_no_guard` / `custom_cursor_ref_no_guard`):
safe borrowed iteration requires a guard, value iteration does not.

## Adaptation rules

Only cases that are still valid under the current spec and are not already
covered by `tests/unit/fixtures` are ported here. Adaptations applied during
the port:

- `use std.cstdio` → `use cstd.stdio` (and the other `std.*` → `cstd.*`
  renames);
- extern calls are wrapped in `unsafe { ... }` with a `// SAFETY:` comment;
- string literals passed to C APIs use the `c"..."` form;
- locals are initialized (the current spec requires a definite initializer);
- user binary operators are `static` with two explicit parameters;
- unary operators stay member declarations (`int operator-() const`);
- `catch (T)` binds a name: `catch (T e)`;
- `use` may name several units in one statement (`use a, b,;`);
- member visibility uses the `public`/`private` prefix or section labels;
- enum and match patterns are qualified (`Color.Red`);
- signed/unsigned and integer/float mixes use explicit `as` or suffixed
  literals.

Features removed from the current spec (implicit array-to-pointer decay,
contracts, `finally`, slices, unit runtime initialization) are not ported.
`promote` was restored by decision 104 and is covered by the promote batch.
Cases blocked by current compiler gaps are tracked separately.
