# 02 Types

Status: review (built-in arrays, scalars, pointers, basic `const` rules, `packed`/`align(N)` layout rules; other types are covered by later chapters)
Depends: 01 Lexical  
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S02.1.R01 ...

> This chapter only defines the language's built-in types. Library types such as `Matrix<T>`, `Tensor<T>`, and `Vector<T>` are not covered here.

---

## 1. Scope

This chapter defines:

- primitive scalar types;
- pointers;
- static arrays;
- dynamic RC arrays `T[]` / `T[][N]`;
- type conversions;
- type-related interface contracts;
- the `packed` / `align(N)` layout modifiers and `packed_safe(T)`.

---

## 2. Built-in array types

### S02.2.R01 Type list

1. Static arrays (C storage, value, inline):

   ```text
   T[N]
   T[2][4]        // 2 elements of T[4]
   ```

2. RC dynamic arrays (one-dimensional, automatically managed; elements may be static arrays):

   ```text
   T[]
   T[][N]
   T[][N][M]
   ```

3. Syntax rules:

   - Nested array brackets run left to right, **outermost first**: `T[2][4]` is 2 elements of `T[4]`, and `a[0]` has type `T[4]`.
   - `[]` is allowed only in the **first** position of the suffix sequence: `T[4][]` and `T[][]` are compile errors.
   - `T[m,n]`, `T[,]`, and `T[,,]` have been removed and are no longer supported (2026-12-05 array decision).
   - Jagged arrays (rows of differing lengths) use library containers (such as `Vector<Vector<T>>`), not built-ins.
4. RC arrays have no rank: an RC array is always one-dimensional (the outermost dimension); multiple dimensions are expressed by "elements are static arrays", and rank is not part of the type.
5. `const T[]` / `const T[][N]` are read-only views; their layout is the same as the corresponding mutable types.
6. `Elements<T>` is a built-in read-only list view (not a value type and not an RC reference storage type; used only as a borrowed view); rules are in S02.2.R10.

### S02.2.R02 Representation

1. A dynamic array is an 8-byte handle pointing to an RC header:

   ```text
   T[]      -> { rc; len; data... }
   T[][N]   -> { rc; len; data... }   // data is len elements of T[N]
   ```

2. The header carries no capacity/borrow word; a dynamic array is a fixed-length block (16-byte header, with element data aligned by element alignment after it).
3. Elements are stored contiguously; `data` of `T[][N]` is a `len × N` row-major region; nested static arrays use C's row-major layout, and the memory of `T[2][4]` matches C's `T a[2][4]`.
4. The `const` version uses the same layout as the mutable version; `const` only restricts writes through that view.
5. No static sentinel or extra release checks are introduced; the release path for `T[]` remains minimal.
6. The type of `b"..."` is `const byte[]`, using a normal RC block; it is not NUL-terminated; see 01 Lexical.

### S02.2.R03 Length interface

Built-in arrays provide only single-subscript interfaces; multiple dimensions are expressed layer by layer as "elements are static arrays":

```mu
interface IConstIndex<T> {
    isize length() const;
    T operator[](isize i) const;
}

interface IIndex<T> : IConstIndex<T> {
    ref T operator[](isize i);
}
```

Semantics:

- `length()` returns the **outermost** length: for a static array it is the compile-time constant `N`, and for an RC array it is the run-time length.
- The inner length is the static type's `[N]`, itself a compile-time constant; there is no prefix-style interface such as `length(axis)` / `length(i)` / `length(i,j)`.
- Two-dimensional/three-dimensional indexing interfaces have been removed; library types that need 2D indexing provide their own `operator[](isize, isize)` (not bound to built-in interfaces).
- `T[]` satisfies `IConstIndex<T>` + `IIndex<T>`; `const T[]` satisfies only `IConstIndex<T>`.
- `T[][N]` satisfies `IConstIndex<T[N]>` (mutable also satisfies `IIndex<T[N]>`); `const T[][N]` satisfies only `IConstIndex<T[N]>`.
- Static `T[N]` satisfies `IConstIndex<T>`; static `T[2][N]` satisfies `IConstIndex<T[N]>`; `length()` is a compile-time constant in both cases.
- Static array conformance is a compiler intrinsic/static mechanism: it does not produce `dynamic I`/boxing and does not change C storage/ABI.

### S02.2.R04 Subscript access

1. Each bracket of a built-in array takes only one subscript: `a[i]`, `a[i][j]`; `a[i,j]` is used only for
   `operator[](isize, isize)` provided by library types (such as matrix types), and built-in arrays do not provide it.
2. The subscript type of built-in arrays/dynamic arrays/`Elements`/`String` is `isize`; other **signed integer** types can
   implicitly adapt to `isize`, as long as the value is representable.
3. Unsigned integer subscripts must explicitly use `as isize`; signed types wider than `isize` (such as `long` on a
   32-bit target) must also be explicitly converted.
4. Built-in arrays/dynamic arrays/`Elements`/`String` do not provide subscript overloading by index type; the subscript is uniformly `isize`;
   **user structs/classes** may declare `operator[]` with any key/operand type (such as `K` in `HashMap[K]`),
   resolved per S02.2.R05 (0.1 requires `operator[]` of the same arity to use the same set of parameter types).
5. All built-in array subscripts **always** perform bounds checking; semantics are identical in safe regions and `unsafe` regions.
6. Out-of-bounds throws `IndexException` (`Exception`), which can be explicitly caught by `catch (Exception)`; it MUST NOT produce UB.
7. `at` / `unchecked_at` are not provided as ordinary language APIs.
8. Bounds checks MUST NOT change observable semantics; implementations may perform bounds-check elimination, loop versioning, and similar optimizations (for the performance discipline, see `design_spec/performance-discipline.md`).
9. An `unsafe` region does not change the semantics of `a[i]`; unchecked access must go through an explicit `T*` pointer path (such as `(a as T*)[i]`).
10. A mutable array's subscript returns `ref`: `T[]` returns `ref T`, `T[][N]` returns `ref T[N]`, and `a[i]` of a static `T[2][N]` returns `ref T[N]`; it is readable and writable.
11. A `const` view's subscript returns `const`: read-only, not assignable; the compiler may eliminate unnecessary copies (by reference/scalarization).
12. `operator[]` of a read-only view corresponds to `T operator[] const` in the `IConstIndex` interface; for built-in arrays the compiler synthesizes both read-only and mutable views, and user types must match the interface's `const` qualification exactly (09 S09.4.R04).
13. Dispatching `operator[]`'s `ref` return through `dynamic IIndex` is `unsafe` (09 S09.4.R08.11); static `T: IIndex`/concrete-type calls are safe per 06 S06.7's static rules.

### S02.2.R05 operator[] protocol

1. `operator[]` supports 1–3 operands; built-in arrays/dynamic arrays/`Elements`/`String` provide only a single subscript whose
   index is `isize`; library types (struct/class) may declare keys/indices of any parameter type, for example:

   ```mu
   const T operator[](isize i) const;
   ref T operator[](isize i);
   const T operator[](isize i, isize j) const;   // library type
   ref V operator[](K key);                       // map-style key access
   ```

2. `operator[]` is member-only.
3. Resolve by arity: `a[i]` / `a[i,j]` / `a[i,j,k]`; arguments of user types are constructed as expected by parameter types and participate in
   overload/dual-view (`const`) selection; in 0.1, `operator[]` candidates of the same type and same arity must share the same set of
   parameter types (dual views may differ only by receiver `const` and return type).
4. `operator[]=` is not provided; writing goes through `ref T operator[]`.
5. User types may provide the protocol form at the same arity; interface contracts use an implicit receiver (`this`). Interface
   `IConstIndex`/`IIndex` subscript protocols are still fixed to `isize`; `[]` dispatch on `dynamic I` also requires
   an `isize` parameter.
6. Built-in `T[]` / `T[][N]` / static `T[N]` / `T[2][N]` are implemented by compiler-provided intrinsics and satisfy the corresponding interfaces; built-in arrays do not synthesize multi-subscript operators.

### S02.2.R06 Static arrays

1. `T[N]` is a static one-dimensional array; `T[2][4]` is a nested static array (2 elements of `T[4]`); these are C storage, not RC dynamic arrays.
2. **Value semantics copy by value** (2026-12-12): when the element type is copyable, `T[N]` can be copied as a whole, assigned as a whole, passed by value, and returned by value; `T[2][4] b = a;` copies all elements. When the element type is non-copyable (`nocopy`, 07 S07.2.R05), the array is also non-copyable, which is a compile error. Allowing copies does not mean passing large arrays by value is recommended: when a single by-value copy exceeds 256 bytes, the compiler emits a `#hint` (not an error); for bulk or overlapping copies, use `std.mem.copy_static(dst, src)` to express intent.
3. Static arrays do not implicitly convert to `T*`. Explicit forms:

   - `a as T*` → pointer to the first element (C's `T*`);
   - `a as T[4]*` → pointer to the first row (C's `T (*)[4]`);
   - `&a` → `T[2][4]*` (points to the whole array, C's `T (*)[2][4]`).

   `&a[0]` is not provided as an alternative form for converting the whole array to a pointer; `&a[i]` is only taking the address of an element, and its rules are defined separately in 13/04.
4. `a[i]` is an lvalue/`ref` of the element `T[4]`, not a by-value row view; `a[i][j]` reads and writes an element.
5. `for row in grid` performs **value binding** on a static row and copies that row per R06.2 (valid when elements are copyable); to avoid copying write `for const ref row in grid`, and to modify write `for ref row in grid`.
6. Subscript access on static arrays **always** performs bounds checking; `unsafe` does not change the semantics of `a[i]`.
7. For unchecked access, conversion to `T*` is required, followed by pointer indexing in `unsafe`.
8. Static arrays strictly use C's row-major / stride layout; there is no extra header or padding.
9. `sizeof(T[2][4])` equals `2 * 4 * sizeof(T)` per C rules (including C's alignment requirements).
10. `N` must be a compile-time constant expression (S02.5.R07) of type `isize`; its evaluation must be `> 0`; `T[0]`, negative values, overflow, and division by zero are errors.
11. An `isize` value parameter of a const generic may be used as a length (10 S10.3.R10); other integer manifest constants need `as isize`.
12. Static arrays satisfy the corresponding `IConstIndex`/`IIndex` (compiler intrinsic/static, zero cost); they do not implicitly decay, do not produce an RC header, and do not change the C ABI; the `const` version has only the read-only interface.
13. `new` only creates RC objects (class or RC array) and does not return a raw pointer; for raw memory objects use `std.mem.alloc_object<T>()` / `free_object<T>(p)` (`T` may be an array type such as `T[2][4]`), see 13.

### S02.2.R07 `const` arrays

1. `const T[]` / `const T[][N]` / `const T[N]` / `const T[2][4]` are all read-only views/read-only values with the same layout as their mutable versions.
2. Through a const view, elements MUST NOT be written, and subscripts returning `ref T` MUST NOT be called; the read-only subscript returns `const T`.
3. `const` is shallow read-only: if another mutable alias exists, the object may still be written.
4. `const` does not change `sizeof`/alignment/ABI.

### S02.2.R08 Empty value/length

1. A dynamic array handle may be empty (null/empty): null is the missing/uninitialized state; an empty array is a valid non-null handle with length 0.
2. The valid subscript set of an empty array is empty; any subscript access is out of bounds.
3. `b""` is a compile error: an empty b literal has no meaning; for an empty byte sequence use an empty array value/`[]` or the corresponding library API.
4. **Zero-length dynamic arrays are allowed** (2026-12-12). An empty `T[]` is a valid handle: `length()` is 0, `ptr()` points to the canonical empty header (non-null, no element buffer allocated), and it is observably distinguishable from a null handle (uninitialized/missing). Calling `length()`/`ptr()`/subscript on a null `T[]` throws `NullReferenceException` (`Exception`, 14), not UB. Representation details are in 13 S13.2.
5. The default value of a dynamic array is `null`; a non-null empty array comes from the `[]` literal (`int[] a = [];`, `int[] a = [1, 2];`).

### S02.2.R09 Array literal `[...]`

1. `[...]` is a **self-typed array literal expression**, with a default type of static array `T[N]`; the element type is inferred from element expressions:
   - Unsuffixed integer literals use the default type of 01 S01.4.R03 (`int` if representable, otherwise `long`); suffixed literals are fixed by their suffix;
   - Floating-point literals default to `double`; the `f` suffix gives `float`; character/byte/boolean/string literals use their own types;
   - When multiple element types differ, the common type is computed per 02 S02.3.R10; an error is reported if there is no common type;
   - Nested literals are inferred recursively: `[[1, 2], [3, 4]]` has type `int[2][2]`;
   - `[]` itself has no type and may be used only when the expected type can be determined (static array, dynamic array, or `Elements<T>`); `auto a = []` is an error.
2. Space/expected type:
   - Expected static array `T[N]`: initialized by element position, with elements adapted to the expected element type (literals per 01 S01.4.R03; other elements per implicit conversion rules); when the count is short, the remaining elements are **filled with default values** (`int[10] a = [1];` → `[1, 0, 0, …]`, `int[10] a = [];` → all defaults), and an excessive count is an error; if the element type has no default value and filling is needed, it is an error; nesting follows the same rules recursively;
   - Expected dynamic array `T[]`: allocate an RC dynamic array with the actual element count (`[]` is a non-null handle of length 0); no default filling is done;
   - Expected `Elements<T>`: elements are materialized on the stack and a borrowed view is returned (see S02.2.R10); the length equals the actual element count, and **no static array filling** is done; `[]` is an empty view;
   - Expected other types are matched per general implicit construction rules (such as `implicit Vector(Elements<T>)`, see 07 S07.2.R08); the default type of an array literal is a static array, handled by conversion to its expected type/built-in view.
3. **range fill**: a literal element may be `a..b` (half-open `[a, b)`) or `a..=b` (closed `[a, b]`):
   - Bounds must be integer compile-time constants; the element count after expansion is determined at compile time;
   - When `a > b` it is empty (consistent with for-in range), with no descending countdown;
   - Negative bounds are allowed, with representability checked against the element type (a negative value for an unsigned element is an error);
   - May be mixed and nested with ordinary elements; the remainder of a static array is filled with defaults, and exceeding the length is an error; an element count exceeding implementation limits/not representable is an error;
   - Dynamic arrays allow the same (`int[] a = [1..5]` has length 4); `Elements<T>` likewise materializes the expanded elements.
4. `[...]` is a primary expression and may be used in any expression position: arguments, returns, assignments, aggregate fields, nested arrays, etc.; postfix subscripts/member access work per array rules.
5. **No new implicit conversions are added between static and dynamic arrays**, and no new implicit array-to-pointer decay is added (pointers still require explicit `as` per S02.4.R06). Ordinary array values do not undergo implicit array conversions due to different lengths or element types; element-level conversion occurs only when a literal adapts to an expected type or in a user-declared `implicit` construction.
6. `[...]` replaces the old array `{}` initialization form; `int[3] a = {}` and `int[] a = {}` are syntax/type errors (`{}` is used only for struct/union, see 04 S04.1.R03).

### S02.2.R10 `Elements<T>` built-in read-only list view

1. `Elements<T>` is a compiler built-in read-only list view type (name per 01 S01.3.R02; users MUST NOT shadow it); its layout is `{ptr, len}`, two machine words, read-only, borrowed, zero-allocation.
2. Not a value type: no `T()` default construction, no `null`, cannot be declared bare as `Elements<T> e;`, cannot be assigned/swapped as a whole; element types are fixed, `Elements<int>` does not implicitly convert to `Elements<long>` (no covariance/variance).
3. Read-only access: no `for ref`, no element writes, does not satisfy `IIndex`; element values are read as `T` values/`const ref T`.
4. Built-in implicit view conversion (borrowing, not allocation, and not a static/dynamic array conversion):
   - Static array `T[N]` / `const T[N]` → `Elements<T>`;
   - Dynamic array `T[]` / `const T[]` → `Elements<T>`; converting a null dynamic array throws `NullReferenceException` (consistent with other array operations);
   - Array literal `[...]` → `Elements<T>`: elements are materialized on the stack, and the temporary storage lives until the end of the current full expression; the length equals the literal's actual element count (including range expansion), with no static array default filling; `[]` converts to an empty view with `len == 0`;
   - `String` does not automatically convert to `Elements` (an explicit byte API is needed).
5. Operations:
   - for-in: `for x in e` (by value), `for const ref x in e`, `for i, x in e` (with index); `for ref x in e` is a compile error;
   - `e.length()` returns an `isize` length; `e[i]` returns a read-only element (satisfies the read-only part of `IIndex<T>`, out-of-bounds throws `IndexException`);
   - No mutable view/mutable subscript is provided.
6. Lifetime/escaping: `Elements<T>` is a non-escaping borrowed view, usable only as a parameter, local variable/temporary, or loop source; it is not a storable type (`is_value(Elements<T>)`/`is_reference(Elements<T>)` are false) and cannot be a generic type argument (10 S10.3.R01); it MUST NOT be stored in struct/class fields, MUST NOT be returned, MUST NOT be captured into a lambda/delegate, MUST NOT be passed across tasks, and MUST NOT be used in `extern`/`export` C ABI. Local bindings follow existing borrow/non-escaping rules; a literal-materialized view cannot escape the current full expression.
7. User containers receive the view via a constructor, such as `implicit Vector(Elements<T> xs)` (07 S07.2.R08); `Vector<int> v = [1, 2, 3];` works through "literal → `Elements<int>` built-in view + one `implicit` construction".

---

## 3. Scalar types

### S02.3.R01 Integer types

1. Fixed-width integer types:

| Type | Width | Signed |
|---|---|---|
| `byte` | 8 | unsigned (0..255) |
| `char` | 8 | **signed** (-128..127, matching C) |
| `short` | 16 | signed |
| `ushort` | 16 | unsigned |
| `int` | 32 | signed |
| `uint` | 32 | unsigned |
| `long` | 64 | signed |
| `ulong` | 64 | unsigned |

2. `long` / `ulong` are always 64-bit; they do not vary by platform. Width differences from C's `long` are handled by `std.ctypes`'s `c_long`.
3. 0.1 introduces no aliases such as `i8`/`u8`/`i32`/`u64`; nor does it provide `ubyte`/`uchar`.
4. 0.1 introduces no `decimal`, `wchar`, or half-precision/128-bit integers; if needed, they are implemented by libraries.

### S02.3.R02 Pointer-width integers

1. The width of `usize` / `isize` equals the target platform's pointer width.
2. `isize` is signed; `usize` is unsigned.
3. `isize` is the default type for lengths, subscripts, and offsets; `usize` is mainly used for C-oriented size/address arithmetic.
4. `isize` is not guaranteed to have the same width as `long`; only that `isize` is the target pointer width.
5. Sign conversions between `usize` ↔ `isize` MUST use explicit `as`; implicit conversions are not allowed.
6. Conversions between `usize`/`isize` and fixed-width integers follow S02.3.R07's value-range rules: integers of the same signedness and no wider than the pointer width may implicitly convert to `isize` (equal width is also allowed; an unsigned source must be strictly narrower), so on 64-bit `long` ↔ `isize` and `ulong` ↔ `usize` convert implicitly in both directions; the reverse direction (narrower target) and value-losing directions MUST use explicit `as`. Subscript contexts have additional dedicated constraints (S02.2.R04.2).
7. C ABI: `usize` corresponds to `c_size`, and `isize` corresponds to `c_ptrdiff`; for the specific mapping see 17-ffi-abi.

### S02.3.R03 bool
1. `bool` can only take the values `true` / `false`.
2. `bool` does not participate in integer/floating-point conversions; `bool` MUST NOT be implicitly or `as`-converted to/from integers.
3. Conditions of `if` statements/`if` expressions/`while`/`and`/`or`/`not` MUST be `bool`; there is no integer truthiness.
4. The storage size of `bool` is 1 byte, with values 0/1.
5. C ABI: `bool` corresponds to C's `_Bool`/`stdbool.h`'s `bool` (1 byte, 0/1). Windows `BOOL`/other int boolean types use `c_int` and MUST NOT be impersonated with `bool`.

### S02.3.R04 char and byte

1. `char` is **signed 8-bit**, consistent with C's `char`; `byte` is **unsigned 8-bit**.
2. The value of `char`/`byte` is a bit pattern; `'\xE4'` as `char` is -28, as `byte` is 228.
3. There MUST NOT be implicit conversion between `char` and `byte`; use `as` when needed (the bit pattern is preserved).
4. `char` is not a Unicode scalar; Unicode text uses `String`.
5. The type of a character literal is `char`; see 01 Lexical.
6. C ABI: `char` corresponds to `c_char` (signed char), `byte` corresponds to `c_ubyte`/`uint8_t`.
7. Byte access to strings/`String` uses `byte`; C strings use `char*`/`const char*`: the `c"..."` literal has type `const char*` (read-only), writable C buffers use `char*`; between the two only the implicit conversion that adds low-level const is allowed, removing const requires an explicit `as` (11 S11.6).

### S02.3.R05 Floating-point types

1. `float` is 32-bit IEEE-754 single precision; `double` is 64-bit IEEE-754 double precision.
2. Floating-point literals default to `double`; the `f`/`F` suffix denotes `float`; see 01.
3. `float → double` can be converted implicitly; `double → float` MUST use explicit `as`.
4. Integer → floating-point can be converted implicitly (by value range, may lose precision); floating-point → integer MUST use explicit `as` (may lose precision/range, see 8.2 UB rules).
5. 0.1 does not introduce `decimal`, half-precision, or extended-precision types.

### S02.3.R06 void

1. `void` has no value.
2. `void` can only appear as a function return type or as the base type of `void*`; it MUST NOT be used as a generic type argument (10 S10.3.R01).
3. Declaring `void` variables, fields, parameters, or array elements is prohibited.
4. `sizeof(void)` / `alignof(void)` is an error.

### S02.3.R07 Implicit conversions and numeric as

1. **Implicit numeric conversions are decided by value range**: when the target type can represent every value of the source type, the conversion is implicit and safe:
   - Same-sign integers: `bits(S) ≤ bits(T)`;
   - Unsigned integer → signed integer: `bits(S) < bits(T)`;
   - Signed integer → unsigned integer: never implicit;
   - Integer → floating-point: implicit (by value range; may lose precision, see 4);
   - `float → double`: implicit; `double → float`: never implicit.
   `isize`/`usize` participate in the criterion according to the target platform's pointer width (S02.3.R02).
2. **Equal value range**: integers of the same signedness and width can be implicitly converted to each other (e.g. on 64-bit, `long` ↔ `isize`, `ulong` ↔ `usize`). `long`/`ulong` have no wider fixed-width integer target, but are mutually convertible with pointer integers of equal width.
3. The following MUST use explicit `as`:
   - any narrowing (the target cannot represent all values of the source);
   - signed → unsigned;
   - unsigned → signed of the same or narrower width;
   - `double → float`;
   - floating-point → integer;
   - pointer ↔ integer; conversion between pointer types (see 4).
   `char ↔ byte` is same-width signed ↔ unsigned and MUST be explicit.
4. **Integer → floating-point (implicit or `as`)**: rounds according to IEEE-754 (usually nearest-even), may lose precision; MUST NOT be UB.
5. **Floating-point → integer `as`**: truncates toward zero; NaN or out-of-range values throw `ArithmeticException` (`Exception`) in safe code; constant expressions report an error at compile time. MUST NOT produce UB.
6. **double → float `as`**: rounds according to IEEE-754; overflow is ±inf; NaN remains NaN.
7. `bool` does not participate in any of the above numeric conversions.
8. Contextual adaptation rules for literals are in 01; conversions between variables/expressions follow this section.
9. Pointer/`const` conversions see S02.4 / S02.5; enum/struct/class conversions see later chapters.

### S02.3.R08 null

1. `null` is a literal, not a type.
2. `null` can be assigned to pointers, function pointers, delegates, class/interface handles, and dynamic arrays `T[]` (the default value of these types is `null`); `null` is not a value of `String` (default value `""`), struct, union, variant, enum, scalar, or static array.
3. `null` is not integer `0` and MUST NOT be used for scalar/aggregate zero initialization.
4. `null` cannot be assigned to `Elements<T>` (the read-only view has no null state; an empty view is obtained from `[]` or an empty array conversion).
5. The nullable types listed in item 2 all use null as the niche representation of `None` in `Option<T>`; `Some(null)` is prohibited; rules and layout see 14 S14.1.R01.5.

### S02.3.R09 sizeof / alignof / offsetof

1. `sizeof(T)` / `alignof(T)` / `offsetof(...)` are compile-time builtins returning `isize`.
2. `sizeof(void)` / `alignof(void)` is an error.
3. They are constant expressions (S02.5.R07) and can appear in array lengths, const generic arguments, and `#if`.
4. `sizeof(T[N]) = N * sizeof(T)`; static arrays have `N > 0`; alignment follows S02.2.R06. `sizeof(T)` can be 0 (ZST, 00 decision 107); in that case `sizeof(T[N]) = 0` and stride is 0.
5. `offsetof` returns a byte offset (`isize`); packed/align rules see 02 S02.6 / 17.
6. C ABI's `size_t` is mapped with `c_size` / `usize`; Mulan language sizes/lengths use `isize`.

### S02.3.R10 Common type

1. The common type is used for block-form `if` expression branches that produce values (04 S04.1.R04), for `match` expression arms that produce values (a single-statement arm's expression or a block arm's final value statement, 05 S05.3.R01.10), for value-producing sections of `para` expressions (final value statement, 16 S16.2.R01.5), as well as for operands of numeric binary arithmetic/comparison (04 S04.5.R01/R02) and range bounds (05 S05.2.R04.6); other contexts do not perform common type inference. Value block branches/arms/sections that definitely diverge do not produce values and do not participate in the common type (05 S05.1.R05).
2. Before computation, literals undergo contextual adaptation per 01; top-level `const` is stripped (value semantics), low-level `const` is retained and unioned.
3. When the two types are the same, the common type is that type.
4. **Numeric**: compute the value-range join per S02.3.R07: when exactly one direction admits implicit conversion, the common type is the conversion target; when both directions are possible (equal value ranges), `isize`/`usize` is preferred (e.g. `long` and `isize` → `isize`); when neither direction works (e.g. `int`/`uint`, `byte`/`char`), there is no common type and an explicit `as` MUST be used. `int` and `double` are compatible (`int → double`), and the common type is `double`. `bool` has a common type only with `bool`.
5. **Pointer/function values**: `T*` and `const T*` → `const T*`; `null` and any pointer/function pointer/delegate → that pointer/function pointer/delegate type; other differing pointees (including `void*`) have no common type and an explicit `as` MUST be used (unsafe).
6. **class/interface**:
   - Two different class handles have no common type (there is no class inheritance/upcast);
   - a class handle and a `dynamic I` it can implicitly convert to → that interface value (09 S09.4.R09);
   - `dynamic IA` and `dynamic IB` with `IA : IB` → `dynamic IB`;
   - `null` and a class/interface handle → that handle/interface type; `null` and a pointer/function pointer/delegate → that type (see item 5); `null` and `null` → no common type.
7. **Value types** (struct/variant/enum/static array): only the same type (const-compatible) has a common type; there is no implicit promotion, boxing, field merging, or user-defined conversion. Mixed elements of an array literal first compute the element common type per S02.2.R09 to get the array type; `Elements<T>` does not participate in the common type and is not covariant; static/dynamic arrays do not convert to each other.
8. `void` does not participate in the common type; non-diverging value branches/arms/sections of `if` expressions, expression-form `match`, and `para` expressions MUST NOT be `void` (05 S05.1.R05); definitely diverging branches/arms/sections produce no value and are not subject to this rule; statement-form `match` does not require a common type.
9. Absence of a common type is a compile error (the diagnostic gives the two types); the common type does not introduce implicit boxing or lossy narrowing.
10. The result is a prvalue; only the selected branch/matching arm is evaluated; copy/move/retain follow 07/08/09/13.

---

## 4. Pointer types

### S02.4.R01 Types and values

1. Pointer types are written `T*`; `void*` is an untyped pointer; `T**` is valid.
2. The pointer width equals the target platform's `usize`; `sizeof(T*) == sizeof(void*)`.
3. Pointers can be `null`; `null` can be assigned to any `T*` / `void*`; **pointer assignment, copying, and comparison (including `p == null`/`p == q`) are safe operations**.
4. `null` is not integer `0`.
5. Pointer values can be **created, stored, passed, returned, compared, and converted** in safe code; they carry no validity guarantee. The actual "explosion points" that may trigger UB are listed in S02.4.R03 and MUST be inside `unsafe`.
6. `T*` carries no length, ownership, or lifetime information.
7. `T*` / `void*` are ABI-compatible with C pointers; `extern` calls are still unsafe (17).
8. The function pointer type `(T) => R` is a separate type, see 06; do not treat it as `T*`.
9. RC types such as `T[]` / `T[][N]` / `String` MUST NOT cross the C ABI; across C use `T*` + length or `void*`.

### S02.4.R02 Raw pointer values and explosion points

1. The raw pointer **value itself is inert**: forming a pointer (`&`, `ptr()`, `as`), storing, copying, comparing, passing as an argument, returning, and placing it in a field are all safe; these operations do not prove that the pointer is valid.
2. Only "explosion points" require `unsafe`:
   - dereferencing `*p`, indexing `p[i]`, member access `p->f`;
   - pointer arithmetic `p + n` / `p - n` / `p - q` / `++` / `--`;
   - reading/writing an object through a pointer (including retain/release/destruction of non-trivial elements);
   - calling `unsafe` functions, `extern` functions, C callbacks/function pointers;
   - accessing `unsafe` unit variables;
   - `std.mem` raw allocation/free, `construct_at`/`destroy_at`, unconstructed storage;
   - unchecked views, operations depending on alignment/provenance/length.
3. `unsafe` does not make UB legal; it only means the caller/author MUST satisfy the contract (alignment, length, liveness, ownership, provenance, synchronization, etc.).
4. An `unsafe` function is for APIs where "the caller MUST satisfy memory-safety preconditions"; the call site MUST be inside `unsafe` and carry a `// SAFETY:` comment.
5. A safe function MAY accept/store/compare/return raw pointers; if the function performs explosion points internally, they MUST be inside the smallest possible `unsafe` block with a SAFETY comment, or the function is declared as `unsafe fn` to hand the precondition to the caller.
6. An `unsafe` block MUST be as small as possible, enclosing only the explosion points; safe operations go outside the block.

### S02.4.R03 Unsafe pointer operations

The following operations MUST be inside `unsafe`:

1. `*p` dereference, `p[i]` indexing, `p->f` member access;
2. `p + n` / `p - n` / `p - q` / `p++` / `p--`;
3. reading/writing an object through a pointer; writing a non-trivial element may bypass retain/release/destruction (UB-14);
4. calling `unsafe` functions, `extern` functions, C callbacks/function pointers;
5. accessing `unsafe` unit variables;
6. `mu_alloc`/`mu_free`/`construct_at`/`destroy_at`/unconstructed storage;
7. unchecked views, `packed` unaligned access, accesses depending on provenance/length/alignment;
8. any assumption that "the pointer is still valid/length is correct/aligned/not freed/provenance is unchanged".

**The following are not explosion points and do not need unsafe**:

- declaring, initializing, assigning, copying, and storing pointer variables/fields/elements;
- `p == null` / `p != null` / `p == q` / `p < q` (relational comparison is safe; results for different allocations are unspecified, but not UB);
- `&x` address-of;
- `T* → void*`, `T* → const T*`, `void* → T*`, `T* → U*`, pointer ↔ integer;
- passing/returning a pointer from a safe API (without dereferencing).

### S02.4.R04 Pointer arithmetic

1. The unit of pointer arithmetic is `sizeof(T)`.
2. `void*` MUST NOT participate in arithmetic.
3. `p + n` / `p - n` MUST stay within the same allocation or one-past-end; going beyond is UB (ub.md UB-03).
4. A one-past-end pointer can be compared/computed, but MUST NOT be dereferenced.
5. `p - q` requires the same allocation; the result is `isize`.
6. Pointer arithmetic, `p[i]`, and `p->f` are all unsafe.
7. `++`/`--` on a pointer, when used as a statement, also counts as pointer arithmetic → unsafe.
8. **ZST pointee** (`sizeof(T) == 0`, 00 decision 107): `p + n` / `p - n` / `++` / `--` / `p[i]` are no-ops and the result remains `p`; they are still unsafe. Zero-size access does not require an allocation, but the pointer MUST be non-null and aligned to `T`; null dereference is still UB.
9. `p - q` when `sizeof(T) == 0` is the compile error `E_SEMA_ZST_POINTER_DIFF`; the element distance is undefined and it does not return 0. When a distance is needed, use an index/length or a byte pointer.
10. Addresses of different ZST objects can be the same; `p == q` only means the addresses are equal, not object identity. ZST addresses MUST NOT be used as unique identifiers.

### S02.4.R05 Alignment and provenance

1. Dereferencing requires the pointer to be aligned to `T`'s natural alignment; unaligned access is UB (ub.md UB-02).
2. `packed` fields/unaligned addresses MUST NOT be dereferenced through ordinary pointers; explicit byte operations/unsafe are needed.
3. Pointer → integer and integer → pointer `as` are safe **value conversions**; however, they lose provenance, reconstructing a pointer and dereferencing it is unsafe, and it is not guaranteed to remain dereferenceable after a round-trip.
4. No implicit reinterpret of pointers; `T* → U*` MUST use explicit `as` (a safe conversion); dereferencing is still unsafe, and the caller is responsible for alignment/validity/provenance.
5. Dereferencing a pointer reconstructed from an integer is only possibly legal if it is indeed equal to the original valid pointer; the language does not check provenance (violation is ub.md UB-01).

### S02.4.R06 Arrays and pointers

1. `T[N]` **does not implicitly decay** to `T*`; the whole-array conversion can only be written `a as T*`, and it is a safe pointer formation that carries no length.
2. `a as T*` only produces a pointer to the first element; accessing elements through it is unsafe.
3. `&a[i]` is taking the address of an element (via checked indexing), not a whole-array conversion; `&` is safe, and dereferencing the result is unsafe.
4. `ptr()` on `T[]` / `T[][N]` is a **safe call** (returns `T*` / `T[N]*`); **all element types are allowed** (including class/interface/`String`/`T[]`/user-destructible elements):
   - `T[]` → `T*`
   - `T[][N]` → `T[N]*`
   - `const T[]` → `const T*`
   - empty handle → `null`
   - After the array is freed/grown, the pointer may dangle; dereferencing is unsafe.
   - Writing non-trivial elements through the pointer bypasses retain/release/destruction; the caller bears full responsibility (ub.md UB-14).
5. Passing a static array to C ABI uses `a as T*` / `a as T[N]*` (safe pointer formation), or `&a` to take a pointer to the whole array; the `extern` call itself is unsafe, and if no length is passed the C contract bears responsibility.
6. No "pointer + implicit length" type is provided; the length MUST be carried by the caller/library type.
7. `ptr()` does not transfer ownership, does not carry a length, and does not guarantee the array stays alive while the pointer is in use; dereferencing is an unsafe contract.

### S02.4.R07 Address-of

1. `&` is only legal on addressable objects/fields/elements; temporaries and moved-from values are not addressable.
2. `&` is **safe pointer formation**, for all objects/fields, including POD, `String`, RC handles, class/interface handles, class/interface members, dynamic array elements, and structs with RC/destructible fields.
3. `&` does not retain RC, does not extend lifetime, and does not update the owner's moved/destroyed state; the pointer becomes invalid after the object is moved/dropped or the array grows/is freed; dereferencing is unsafe.
4. `&handle` is the address of the handle slot, not the address of the class object; `&obj.field` is the address of the field within the object. Both require holding a strong reference and respecting identity/RC, and MUST NOT enter the C ABI.
5. `construct_at` / `destroy_at` acting on a pointer to a live safe owner may cause double-free/leaks; the caller MUST ensure exclusive storage or update the owner itself (unsafe contract, ub.md UB-16).
6. Safe code is still recommended to use `ref`, `std.mem.take_or_default(ref T)`, and `std.mem.replace(ref T, T)` to express borrowing/replacement; `&` only forms a pointer and does not provide borrow checking.

### S02.4.R08 Safe API rules

1. Safe functions/APIs MAY accept, store, return, and compare raw pointers; a pointer value itself does not constitute UB.
2. If an API requires the caller to guarantee "pointer valid/length correct/aligned/live/synchronized" to avoid UB, that API MUST be an `unsafe` function; the call site MUST be inside `unsafe` with a SAFETY comment.
3. A safe wrapper MAY use `unsafe` pointer operations internally, but it MUST maintain all preconditions itself and write `// SAFETY:` before the `unsafe` block; callers do not need extra unsafe.
4. Raw `extern` calls are always unsafe; the safe wrapper is responsible for validation and error conversion.
5. A safe API MUST NOT claim that a returned pointer can be safely dereferenced; dereferencing always requires unsafe, except for opaque handles.
6. Safe types MAY own private pointer fields; construction/destruction/field access inside the type use unsafe + SAFETY comments, and the type author is responsible for invariants.

### S02.4.R09 Examples

```mu
int x = 1;
int* p = &x;                 // safe: pointer formation
bool n = p == null;          // safe: comparison
// SAFETY: p points to x, which is still alive in the current scope; alignment satisfies int
int y = 0;
unsafe { y = *p; }

// SAFETY: same allocation, and x is still alive
int z = 0;
unsafe { z = p[0]; }
```

```mu
int[4] a = {1,2,3,4};
int* q = a as int*;           // safe: form pointer to the first element
// SAFETY: q points to the 4 initialized elements of a, index 2 is in bounds
int v = 0;
unsafe { v = q[2]; }
```

```mu
// safe wrapper: internal explosion point + SAFETY promise
int first_or(ref int[] xs, int fallback) {
    if (xs.length() == 0) { return fallback; }
    int* p = xs.ptr();        // safe: pointer formation
    // SAFETY: length > 0, ptr() points to an initialized first element; xs stays alive during the call.
    int result = 0;
    unsafe { result = *p; }
    return result;
}
```

## 5. const qualifier

### S02.5.R01 const belongs to the type

1. `const T` and `T` are different types; `const` is a cv qualifier.
2. `const` can appear at different levels:
   - `const T x`: the object is read-only (top-level const);
   - `const T* p`: the pointee is read-only (low-level const);
   - `T* const p`: the pointer itself is read-only (top-level const);
   - `const T* const p`: both.
3. Repeated `const` collapses: `const const T` ≡ `const T`.
4. Top-level const is discarded on copy/assignment; low-level const is retained and participates in the type.
5. `T** → const T**` has no implicit conversion; `as` can force it (a safe pointer value conversion); removing const (`const T** → T**`) is unsafe (11 S11.6.R01); writing to an originally read-only object is unsafe/UB.

### S02.5.R02 const objects and const views
1. A `const` object MUST be initialized; it MUST NOT be reassigned afterward.
2. Local/field `const` and global `const` of complex types may be initialized with a runtime expression; they are not manifest constants (S02.5.R06) and are not `constexpr`. A complex-type unit `const` is a runtime-initialized read-only object; see 15 S15.7.R01 for initialization/cleanup. A unit `const` of a simple built-in scalar type is still a compile-time manifest constant (its initializer MUST be a constant expression). A non-rebindable complex unit `const` with a library-layer `const` synchronization/sharing API may safely call its `const` synchronization methods across tasks (16 S16.5.R01).
3. Through a `const` object, fields/elements MUST NOT be written; only const methods may be called (07/08/09).
4. `const T*` / `const T[]` / `const T[][N]` are read-only views; the view itself can be rebound (unless top-level const).
5. The elements of `const T[N]` are read-only; indexing `const T[]` returns `const T`.
6. The read-only view of `const C` (class handle) / `const dynamic I` protects only the current access path, not the object identity; another non-const alias can still modify it.

### S02.5.R03 Prohibitions

1. No `const_cast` is provided; removing const with an explicit `as` is unsafe, and writing to an originally read-only object is UB (ub.md UB-10).
2. No `mutable` is provided.
3. No `volatile` is provided.
4. `const` as a declaration-level modifier is only allowed on `class` / `struct` (`const class C` / `const struct S`; see 11 S11.4.R03 for the full rules); it MUST NOT be used on enum/union/variant/interface or `shared class`.
5. Anonymous function types cannot take `const`; name one with `type` when needed.

### S02.5.R04 const and layout/ABI

1. `const` does not change layout, alignment, or the C ABI.
2. `const` is not an optimization promise; unit-level const may be placed in read-only storage, but writing to it via `as` is UB (ub.md UB-10).
3. Top-level const is ignored in function signatures; low-level const is part of the signature (symbol naming see `design_spec/compiler-architecture.md` §11.1; 06/17).

### S02.5.R05 const fields/methods

Full rules for `const` fields, const methods, default member initializers, constructor initializer lists, etc. are in `11-const.md` (S11.2/S11.3/S11.7); this chapter only specifies the basic rules for type qualifiers.

### S02.5.R06 manifest constants (user-declared compile-time constants)

1. A unit-level declaration `const T name = expr;`, where `T` is a simple built-in scalar type and `expr` is a constant expression (S02.5.R07) → **manifest constant**; evaluated at compile time.
2. Simple built-in scalars: `bool`, `byte`, `char`, `short`, `ushort`, `int`, `uint`, `long`, `ulong`, `usize`, `isize`, `float`, `double`.
3. The initializer of a unit `const` of a simple built-in scalar type MUST be a constant expression; otherwise it is a compile error. Such manifest constants do not participate in runtime initialization/cleanup.
4. A manifest constant is immutable, has no address, and cannot be addressed; it does not participate in the runtime initialization/cleanup of 11. It may appear in runtime expressions: references fold to a value at compile time and **produce no runtime object**.
5. Local `const`, `const` fields, and unit `const` of non-simple types (enum/struct/class/array/variant/union/`String`/pointer/function pointer/delegate, etc.) are not manifest constants; they are read-only objects and follow ordinary initialization rules; for runtime initialization/cleanup of complex-type unit `const`, see 15 S15.7.R01, and they MUST NOT be used where a compile-time constant is required.
6. A manifest constant may reference other manifest constants; a dependency cycle or undefined dependency is a compile error.
7. Visibility/import follow 15; a public manifest constant may be used in constant expressions of other units (must be visible).
8. Manifest constants may be used in: array lengths, const generic arguments, `#if`, `std.comptime` queries, other manifest initializers, and runtime expressions.
9. A `float` / `double` manifest may participate in float constant expressions, but cannot directly be an array length/const generic value; an explicit `as` is required and must pass the compile-time range check.
10. A manifest constant is just one kind of compile-time constant; for built-in constants, enum variant constants, and string literal constants, see S02.5.R08/R09 and 14.
11. A unit-level `const auto name = expr;` infers its type from the initializer: a simple built-in scalar constant is still a manifest constant; a static-array constant array literal / `embed` infers a static data constant (see 15 S15.3.R04); it is an error if neither a scalar nor a static array can be inferred.

### S02.5.R07 Constant expressions

1. A constant expression can only be composed of the following:
   - Literals (integer, floating-point, `char`, `bool`; ordinary/raw/block string literals in a constant expression form string literal constants, see S02.5.R09);
   - Manifest constants, built-in constants, payload-free enum variant references `E.V`;
   - Value parameters of const generics (inside the generic body);
   - String literal constants (produced by ordinary/raw/block string literals or `get_define_string`; S02.5.R09);
   - `sizeof` / `alignof` / `offsetof`;
   - Unary `-` (numeric) and `not` (bool);
   - Binary `+ - * / %` (numeric; `%` integers only), comparisons `== != < <= > >=`, `and` / `or`;
   - Comparisons of string literal constants `== != < <= > >=` (in UTF-8 byte order, see S02.5.R09);
   - Compile-time predicates (10 S10.5: `is_pod`/`copyable`/`movable`/`sendable`/`shareable`, etc.) are evaluable only in `#if` conditions; they are not runtime values.
   - `as` conversions;
   - Calls to built-in comptime functions defined in 14 (`is_defined` / `get_define_int` / `get_define_string`);
   - `embed("path")` (the compile-time file embedding builtin, see the item below; result type `const byte[N]`, N is the byte count of the non-empty file);
   - Parentheses.
2. A constant expression MUST NOT contain function calls (except built-in comptime functions in 18 S18.5.R10 and `embed`), `new`, indexing, field access, block-style `if` expressions, control flow, or any runtime variable; `E.V` is an enum variant reference, not instance field access.
3. String literal constants MUST NOT participate in arithmetic, concatenation, indexing, `.length()`, or other methods; they cannot be array lengths, const generic values, or manifest constants.
4. In a constant expression, `get_define_string` is valid only as an operand of a string comparison; it does not produce a runtime `String` (S02.5.R09).
5. Evaluation is performed at compile time; integer overflow, division by zero, invalid conversions (NaN/out-of-range float→int), and invalid UTF-8 strings are compile errors.
6. Operand types follow the conversion rules of 02; no implicit narrowing is introduced; `as` follows S02.3.R07.
7. The result type of `sizeof` / `alignof` / `offsetof` is `isize`.
8. 0.1 does not implement user const functions, loops, conditional/block-style `if` expressions, or type-level comparisons/assertions; string comparison only performs byte-order comparison of literals/define queries, not version/numeric parsing. These are left to 14 or later versions.
9. `#if` conditions use the same constant expressions (18); the condition MUST be `bool`.
10. **`embed("path")`** is a compiler builtin value constructor, not a user function and not a preprocessor directive:
    - It accepts only a single ordinary or raw string literal path (no runtime `String`, interpolation, or non-literal path is supported); relative paths are resolved relative to the directory of **the source file declaring the expression**;
    - The file MUST exist, be readable, and be non-empty; a read failure / empty file / invalid path is a compile error;
    - The result type is `const byte[N]`, where N is the file byte count and is known at compile time; the raw file bytes are read, with no encoding conversion or NUL termination;
    - It may be used as the initializer of a unit-level static data constant (`const byte[N]` or `const auto`), or as an expression inside a function (the compiler generates an internal read-only data reference); a length mismatch with the expected type is a type error.
11. **Static data constant arrays**: For a static array `T[N]` (elements are integers/floating-point/bool/char/enum or nested static arrays) in a unit-level `const T[N]`/`const auto` or `unsafe T[N]` initializer, if the initializer is a constant array literal (may include range fill) or `embed`, it is evaluated at compile time as constant data and a static storage byte initializer is generated (see 15 S15.3.R04); missing elements are zero-filled with the element default value. They are not scalar manifest constants and cannot be used directly in `#if`/array lengths/const generic arguments.

### S02.5.R08 Kinds of compile-time constants and runtime use

1. Compile-time constants include: manifest constants, built-in constants (18), payload-free enum variant constants, string literal constants (S02.5.R09), const generic value parameters, and the results of `sizeof`/`alignof`/`offsetof`.
2. Except for const generic value parameters, which have additional restrictions from 06, all compile-time constants may appear in runtime expressions; references fold to a value at compile time and produce no runtime object, storage, or table lookup.
3. Built-in constants are provided by the compiler (18 S18.5.R10); manifest constants are declared by the user; both have no address and cannot be addressed.
4. An enum variant constant has the type of that enum; `==`/`!=` within the same enum are constant expressions; arithmetic/ordering/`as` to an integer on enum values are not constant expressions unless a later enum chapter explicitly allows them.
5. A string literal constant is a compile-time text value, not the runtime `String` type; it is materialized as a `String` only when used at runtime (S02.5.R09).
6. A const generic value parameter is a constant expression only within its generic body; the scope of its runtime use is defined by 10 S10.3.R10.
7. Compile-time static data constants (static-array constant array literals / `embed`) have static storage and an address, and are not scalar manifest constants; they can be read and indexed directly at runtime, but MUST NOT be used in `#if`, array lengths, const generic arguments, or other manifest initializers (see 15 S15.3.R04).

### S02.5.R09 String literal constants

1. In a constant expression/`#if`, an ordinary / raw / block `String` literal denotes a **string literal constant**: a UTF-8 byte sequence; it is not the runtime `String` type and has neither the layout, RC, nor methods of `String`.
2. `get_define_string(name)` produces a string literal constant in a constant expression; in a runtime expression it returns a runtime `String` (18).
3. String literal constants can only be compared with `==` / `!=` / `<` / `<=` / `>` / `>=`, yielding `bool`; comparison is in UTF-8 byte order, case-sensitive, performs no Unicode normalization, and does not interpret versions/numbers.
4. Both operands MUST be string literal constants; comparing a string with a number/bool/enum is an error.
5. String literal constants MUST NOT participate in arithmetic, concatenation, indexing, `.length()`, or other methods; they cannot be array lengths, const generic values, or manifest constants.
6. `c"..."` / `b"..."` / f-strings are not string literal constants; use the corresponding type when a C string or byte sequence is needed.
7. At runtime: an ordinary string literal has type `String` (01); `get_define_string` returns `String`; a string literal constant itself does not create a compile-time `String` object, and it is initialized only at runtime.
8. String values MUST be valid UTF-8; a define value that is not valid UTF-8 is a compile error.

---

## 6. Layout modifiers (`packed` / `align(N)`)

### S02.6.R01 Declaration position and targets

1. Form: `packed struct/union`, `align(N) struct/union`; the two can be combined in any order:
   `packed align(8) struct M { ... }` and `align(8) packed struct M { ... }` are equivalent.
2. **Only ordinary `struct` / `union` are allowed**. Layout modifiers on `class`, `interface`, `enum`, `variant`, or `extend` are compile errors. An anonymous union declaration (`packed union { ... };` / `align(N) union { ... };`) may also carry modifiers, which apply to the hidden union type itself (03 S03.4.R05).
3. `packed` is a hard keyword; `align` is a contextual keyword only at type-declaration modifier positions, before `align(` (01 S01.3.R04); elsewhere it remains an ordinary identifier.
4. At most one `packed` and one `align(N)` per declaration; duplicates are compile errors.
5. `N` MUST be a compile-time integer constant expression that evaluates to:
   - a positive integer, a power of two, ≤ 65536;
   - when not `packed`, it MUST NOT be less than the natural alignment of the struct/union (the maximum natural alignment of its fields);
   - when `packed`, any valid power of two may be used (including below the natural alignment).
6. Layout modifiers belong to the type declaration, not a type constructor: the same name cannot be declared both packed and non-packed; they do not change type identity, only layout (symbol naming see `design_spec/compiler-architecture.md` §11.1).
7. For generic structs/unions, `packed`/`align(N)` are evaluated per instantiation; `N` may use const generic value parameters/`sizeof`/`alignof`; field restrictions (R03) are checked against the concrete field types after instantiation.
8. Layout modifiers MUST NOT be written on fields/locals/type aliases/`extend`; `align` is not allowed as a field-level modifier (field alignment is determined by the field type and the type-level `align`).

### S02.6.R02 Layout rules

1. **Ordinary struct/union**: fields in declaration order, natural alignment, C padding; all union members at offset 0.
2. **`packed` struct**: fields placed with alignment 1; no internal padding, no trailing padding; `sizeof` = sum of field sizes; `alignof` = 1 (unless also `align(N)`).
   - **`packed` union**: all members at offset 0; `sizeof` = size of the largest member; `alignof` = 1 (unless `align(N)`); members are checked with packed_safe.
3. **`packed align(N)`**: fields are still tightly packed (alignment 1); overall `alignof` = `N`; `sizeof` is padded to a multiple of `N`; `N` may be lower than the natural alignment of fields.
4. **`align(N)` non-packed**: field offsets keep natural alignment; overall `alignof` = `N`; `sizeof` is padded to a multiple of `N`; `N` MUST NOT be lower than the natural alignment.
5. **Nesting/arrays**:
   - Field offsets are placed according to the outer rule; a `packed` outer type places the field base at alignment 1 and does not rewrite the field's own internal layout;
   - A field of an `align(N)` type is aligned to `N`; a `packed` field is aligned to 1;
   - The stride of a static array `T[N]` = `sizeof(T)`; the stride of a packed element is the `sizeof` after packing;
   - A dynamic array `T[]` cannot be a packed field (R03).
6. `sizeof` / `alignof` / `offsetof` MUST reflect the actual layout described above; `alignof(const T)` = `alignof(T)`.
7. `packed` / `align(N)` do not change field semantics, construction/destruction order, or RC/ownership; they only change layout; `const` fields and layout modifiers are orthogonal (11-const.md S11.5.R02).
8. A field of an `align(N)` type is aligned to N in an ordinary outer type and affects the outer `alignof`; a `packed` outer type may override field placement alignment to 1, but cannot take a type with explicit `align(N) > 1` as a packed field (R03).

### S02.6.R03 `packed_safe(T)` and packed fields

1. Field types of a packed struct/union MUST satisfy **`packed_safe(T)`**; failure is a compile error (checked after instantiation for generics).
2. Derivation of `packed_safe(T)`:
   - Scalars (integers/floating-point/`bool`/`char`/`byte`), enums, pointers/function pointers: true;
   - Static array `T[N]`: `packed_safe(T)`;
   - Ordinary struct/union: all fields are `packed_safe`, and there is no user destructor/manual lifetime, no RC/fields requiring cleanup, no explicit `align(N)>1`; true;
   - `T[]`, `String`, `Box`/`Rc`/`Arc`/`Weak`/`WeakArc`, `class`/interface/`dynamic I`, `variant`, `Atomic`/`Mutex`/`SpinLock`/concurrent containers, any synchronization/RC type requiring alignment guarantees, any type with `align(N)>1`: false;
   - Other library types: derived from their fields; false when it cannot be proven, conservatively rejected.
   - **Members of a non-packed union** are checked with `union_member_safe(T)`: the same as `packed_safe`, except that member types with explicit `align(N) > 1` are allowed — the union adopts the member's alignment (03 S03.4.R03.5) and does not pack the member down, so it does not pose a packed unaligned-access risk. A `packed` union still uses only `packed_safe`, and explicitly aligned members are rejected.
3. Packed fields may be read/written, copied, and compared by value; the compiler generates unaligned load/store for field access, and safe code does not produce UB because of this.
4. **Taking address/`ref`**:
   - `&packed_field` is safe pointer formation; the resulting pointer may be unaligned, and dereferencing an unaligned address is unsafe/UB (02 S02.4.R05, ub.md UB-02);
   - Binding `ref` / `const ref` to a packed field is allowed only when `alignof(field_type) == 1`; otherwise it is a compile error (`ref` is a safe borrow and cannot promise unalignment);
   - A method returning a `ref` to a packed field follows the preceding item as well.
5. The `this` of a `packed` struct is an align-1 ref; field access is handled by the compiler and does not require `this` to be naturally aligned; `&this` is safe pointer formation, and dereferencing is still checked for alignment hazards.
6. Packed fields are copied/moved by value when passed as function arguments/returned; the address of an unaligned field MUST NOT be passed as a C ABI pointer (the unsafe boundary is the author's responsibility).
7. `const` fields/default member initializers/construction/destruction rules for `packed` fields are unchanged; RC/cleanup types are rejected by R03.1.
8. `packed_safe(T)` only determines whether a field can be packed; it does not change the validity rules for union reads (03 S03.4.R02): reading a `bool`/enum/pointer member of a packed union still requires `unsafe`.

### S02.6.R04 Results of `alignof` / `sizeof` / `offsetof`

1. `alignof(packed S)` = 1; `alignof(packed align(N) S)` = N; `alignof(align(N) S)` = N.
2. `sizeof(packed S)` = sum of field sizes (for a union, the largest member); no trailing padding; `sizeof(packed align(N) S)` is padded to a multiple of N.
3. `sizeof(align(N) S)` is padded to a multiple of N; field offsets keep natural alignment; `offsetof` returns the actual offset.
4. The stride of a static array element uses `sizeof(T)`; `sizeof(T[N])` = N × stride (no extra padding). A ZST element has stride 0.
5. `alignof` / `sizeof` / `offsetof` are compile-time constants (02 S02.3.R09, 07, 14) and do not run expressions; `offsetof` of packed fields is observable.
6. These results are computed from the actual layout of the target; for cross-C ABI tests see 17/19.
7. **Zero-sized aggregates** (00 decision 107/125): `sizeof = 0` for a struct with no fields / a struct with all-ZST fields / a union with all-ZST members; when `align(N)` is not explicit, `alignof = 1`, and `packed` is likewise 0/1. Field offsets may coincide. Explicit `align(N)` is legal: `sizeof` remains 0, `alignof = N`; a static array `T[N]` still has stride 0 and its alignment is the element alignment (`alignof = N`); `packed_safe` still rejects explicit `align(N)>1` types (R03); ZSTs still do not enter the C ABI (17).

### S02.6.R05 Interaction with generics / C ABI / other features
1. Layout modifiers on generic struct/union are evaluated per instantiation; `packed_safe` is checked after instantiation; `sizeof`/`alignof` follow the instantiation result.
2. `packed`/`align(N)` MAY coexist with `const` fields, methods, operators, and static interface conformance; they do not change member semantics.
3. `packed`/`align(N)` apply only to struct/union; forbidden on class/interface/enum/variant/extend types (R01.2).
4. C ABI struct/union MAY use `packed`/`align(N)`; layout follows the target C ABI (C packed / alignas semantics); MUST NOT have bit-fields; see 17 S17.2.R01 for C ABI field restrictions.
5. `packed`/`align(N)` are not type constructors: the same type MUST NOT have both a packed and a non-packed version; a type alias only inherits the underlying type's layout.
6. Precompiled/cross-DSO: layout modifiers enter the target ABI; incompatible layout versions are handled by the ABI rules in 13.

### S02.6.R06 Diagnostics

1. Layout modifiers on illegal targets (class/interface/enum/variant/extend); duplicate modifiers; `align` in a non-contextual position.
2. `align(N)`: not a compile-time constant, not a positive integer, not a power of two, >65536, not packed and < natural alignment.
3. A packed field does not satisfy `packed_safe`: `T[]`, `String`, RC/cleanup, class/interface/variant/sync types/explicit align>1.
4. `ref`/`const ref` bound to a packed field not align1; unaligned dereference after taking the address of a `packed` field (unsafe/UB diagnostics/documentation).
5. Diagnostics MUST give the actual offset/align and the expected value; generic diagnostics note the instantiated type.
6. Explicit `align(N)` on a zero-size struct/union is legal (including generic/anonymous union instances): `alignof = N`, `sizeof = 0`, no error (00 decision 125).

---

## 7. Types owned by other chapters

The following types are not expanded in this chapter:

- function types / delegate / lambda (06);
- `dynamic I` / interface values / object safety (09);
- `struct` / `class` / `enum` / `union` / `variant` (03/07/08/09);
- generic types and constraints (10);
- full conversion table, C ABI, function pointer ABI (17);
- library types such as `String` / `bytes` / `Array` / `Vector` / `Matrix` / `Tensor`.

---

## 8. Deferred and open items

The built-in array, scalar, pointer, and const basic rules in this chapter have no open questions of their own.

The following details are owned by later chapters and are not reopened in this chapter:

1. Function type / delegate / lambda ABI (06/17).
2. `dynamic I` / interface values / object safety (09).
3. Fields, methods, construction/destruction of `struct` / `class` / `enum` / `union` / `variant` (03/07/08/09).
4. `const` fields, const methods, default member initializers (03/07/08/06).
5. Generic types, nominal conformance, and compile-time predicates (10).
6. Full C ABI mapping, `export`, function pointer ABI, platform differences (17).
7. Library types such as `String` / `bytes` / `Array` / `Vector` / `Matrix` / `Tensor`.
8. Extensions to string literal constants (f-string constant folding, `c`/`b` string comparison) are deferred; 0.1 has only plain/raw/block `String` literals (S02.5.R09).
9. The set of builtin comptime functions is defined by 18 S18.5.R10; this chapter adds no other builtins.

---

## 9. Rationale (informative)

- **`T[]` stays an 8-byte RC handle**: no owner field/static sentinel is introduced, avoiding a check on every release; `String`'s layout is defined by the `std.core.string` library (the current implementation uses SSO) to serve substrings, and does not occupy the array representation.
- **RC arrays are one-dimensional only**: multiple dimensions are expressed by "the element is a static array" (`T[][N]`); rank/2D/3D built-in types are removed, avoiding duplicating a set of layout, interface, and release paths for every rank; fully dynamic matrices are delegated to library types.
- **`T[2][4]` outer-first, consistent with C++**: `a[0]` is `T[4]`, with the same layout as C's `T a[2][4]`; `[]` appears only on the first suffix, avoiding ambiguous spellings like `T[4][]` ("static outer + RC inner").
- **Unified `length()`**: only the outermost length; inner lengths are part of the static type (compile-time constants), so no `length(axis)`/prefix-style interface is needed.
- **Indexing uniformly uses `isize`**: `isize` is a signed integer of platform pointer width; other signed integers adapt implicitly, unsigned/wider types convert explicitly, avoiding a matrix of index overloads. The indexing rule (S02.2.R04.2) is narrower than the general value-range rule (S02.3.R07): `byte` still needs `as isize` in index position.
- **const indexing returns `const T`**: the read path's type is clearly non-writable; implementations MAY use a reference/scalarized form, avoiding adding `ref` syntax burden for small types; the compiler is responsible for eliminating unnecessary copies.
- **Safe by default**: all array indexing is always checked; `unsafe` does not change indexing semantics, and unchecked access can only go through explicit `T*`; performance is delegated to bounds-check elimination rather than making unchecked the default.
- **Static arrays do not implicitly decay**: avoiding C-style implicit pointer conversion and hidden semantics; C interop explicitly writes `as T*` / `as T[N]*` / `&a`.
- **Static arrays are values and can be copied as a whole** (2026-12-12 decision 99): when the element is copyable, `T[2][4] b = a;`, whole-array assignment, and pass-by-value/return all copy element-wise and call element hooks; when the element is not copyable, the array is not copyable either. To avoid the implicit copy cost of large arrays, a single by-value copy exceeding 256 bytes emits `#hint` (not an error); bulk or overlapping copies use `std.mem.copy_static`.
- **Static nested arrays keep C layout**: strict row-major/stride, no header/padding, `sizeof` follows C rules; this guarantees `extern`/C ABI interop. RC arrays have a header, so they never cross C.
- **Jagged arrays are implemented by the library**: `[]` only on the outermost level means there is no built-in "array of arrays"; `Vector<Vector<T>>` expresses jagged arrays, and matrices/tensors are provided by library types with `operator[](isize, isize)`.
- **Empty b literal is meaningless**: `b""` is an error, and empty byte sequences use an empty array/`[]`; avoiding introducing a special representation for empty literals.
- **C-style fixed-width scalars**: `byte`/`char`/`short`/`int`/`long` etc. match the literal suffixes in 01; `long` is always 64-bit, and C's `long` differences are handled by ctypes.
- **`char` is consistent with C**: signed 8-bit; Unicode text goes through `String`, and `char` is not made to carry Unicode scalars.
- **`isize` as length/index**: `usize` is only used for C-facing sizes; avoiding `-1` wraparound for empty lengths and a matrix of index overloads.
- **Implicit conversion is by value range, not by "widening"**: implicit only when the target can represent all values of the source (same sign `bits(S) ≤ bits(T)`, unsigned → signed strictly wider, integer → floating-point by value range); narrowing, signed → unsigned, and floating-point → integer all use explicit `as`. Equal value ranges (64-bit `long` ↔ `isize`) convert to each other, rather than being rejected for "not widening".
- **Pointer values are inert; only the explosive points are unsafe**: forming/storing/comparing/passing/converting a pointer is safe; dereferencing, pointer arithmetic, reading/writing through a pointer, FFI/unsafe calls etc. require unsafe; safe wrappers are responsible for validating contracts.
- **const is a type qualifier**: top-level/low-level stratification; does not change layout/ABI; no `const_cast`/`mutable`/`volatile` is provided; removing const uses `as` and is unsafe.
- **ABI primitive types follow C alignment**: `bool` = `_Bool` 1 byte, `char` = `c_char`, `byte` = `c_ubyte`, pointers = C pointers; Windows `BOOL` uses `c_int`.
- **usize/isize participate in implicit conversion by value range**: the C ABI uses `c_size`/`c_ptrdiff`; narrow integers can implicitly convert to `isize`, same-width `long`/`isize` convert to each other, narrower targets still use explicit `as` — avoiding silent truncation on 32/64-bit targets.
- **float→int out-of-range throws `ArithmeticException`**: safe code cannot have UB; NaN/out-of-range is a runtime error that can be explicitly caught; constant expressions report an error at compile time.
- **Address-of is safe pointer formation**: `&` is safe for POD, `String`, RC handles, class/interface handles/members, and dynamic array elements; only dereferencing is unsafe. `&` does not retain RC and does not extend lifetime; the pointer becomes invalid after move/drop/growth/free.
- **ptr() is a safe call; only dereferencing is unsafe**: it forms `T*`; writing through the pointer to a non-trivial element bypasses RC/destruction and is the caller's responsibility; it carries no length/ownership.
