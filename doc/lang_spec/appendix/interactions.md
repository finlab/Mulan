# Appendix: Feature interactions

Status: draft (0.1 cross-chapter interaction summary)  
Depends: 00–19  
Normative: no new rules

> This matrix aggregates cross-chapter conclusions scattered across the `Interactions` sections of each chapter into a single index.
> **On conflict, the in-chapter rules prevail**; fix this table immediately. No new semantics are defined here.
> For UB, always see [`ub.md`](./ub.md); this table only references it.

---

## 1. Reading guide

- The "Authority" column gives chapter/rule IDs; entries without a rule ID refer to that chapter's body text.
- `SU.*` / `UB-xx` are appendix-internal IDs and do not enter `rule-map.csv`.
- Order for adding an interaction: first change the normative rules in the relevant chapters, then add this table and conformance tests.

---

## 2. Types, values, and conversions

| Interaction | Conclusion | Authority |
|---|---|---|
| `const` × types | `const` is a type qualifier; top-level `const` is ignored in values/signatures, low-level is preserved and participates in mangling; when both appear, write `const ref` | 02 S02.5、11 S11.1.R01 |
| `const` × methods/overloads | `const` is part of the signature; 0.1 does not support overloading by `const` (except the `[]` dual view); interfaces match exactly by constness | 11 S11.3.R01/R02、06 S06.2.R01 |
| `const` × fields | A `const` field cannot be assigned after construction; copy/move assignment rebuilds non-manual types as a whole, and for manual types the user's `operator=` is responsible | 11 S11.2.R01/R02、07 |
| `const` × generics | constness follows the type argument; predicates are evaluated on the substituted type; a const generic argument is an `isize` value | 11 S11.4.R02、10 S10.6 |
| `const` × C ABI | Top-level `const` does not change the C ABI; low-level `const` participates in the signature; writing to read-only storage after casting away `const` is UB-10 | 11 S11.5.R02、17、ub.md UB-10 |
| Common type | `if` expressions, expression-form `match`, numeric binary arithmetic/comparison, and range bounds synthesize a single type per S02.3.R10; definitely diverging branches/arms/sections do not participate; no user conversions, boxing, or lossy narrowing are introduced | 02 S02.3.R10、04 S04.1.R04、05 S05.1.R05 |
| Block value × expression position | In an expression-position block, the top-level last statement MUST be a non-`void` value statement (`if` branch, `match` arm, `para` section/body, `unsafe` value block), unless the block definitely diverges (05 S05.1.R05); in statement position the value is discarded; a trailing `;` before `}` MAY be omitted and does not change value semantics | 05 S05.1.R04/R05、S05.3.R01、S05.6.R02、16 S16.2 |
| `if` expression × position | Valid only in a local declaration initializer (non-`ref`), the right-hand side of a simple assignment `=`, a `return` operand, or a value statement at the end of a value block; other positions report `E_IF_EXPR_CONTEXT`; an `else` is required; the condition supports `is` bindings (a binding is visible only in the corresponding then branch and MUST be the entire condition); branch values follow the common type, and definitely diverging branches do not participate | 04 S04.1.R04、05 S05.1.R05、S05.2.R05 |
| `match` arm × aggregate initialization | In an expression `match`, `{` after `:` is always a block arm; aggregate initialization requires `({...})` or the constructor expression `T(...)`/`T()` | 05 S05.3.R01.14、04 S04.1.R03.2 |
| `unsafe` value block × context | Valid only in a local declaration initializer (non-`ref` binding), the right-hand side of a simple assignment `=`, or a `return` operand; other positions, nesting, or parenthesization report an error; no `give` keyword is introduced | 05 S05.6.R02.6–8、00 decision 131 |
| Arrays | Static arrays do not decay; `T[]` is reference storage; one-dimensional static arrays support `for-in` (intrinsic `IIndex`); multidimensional arrays have no row view | 02 S02.2、10 |
| enum / union | The enum underlying integer is optional (default `int`) and enums have no payload; an enum has only the compiler-built-in `IFormattable`, which `extend` MAY override via `to_string()`; a union is a C-compatible POD with no active-member tracking; neither participates in user-declared conformance | 03 S03.3/S03.4、decision 166 |
| `null` | `null` for class/interface/function/delegate is a normal value; dereferencing throws `NullReferenceException`; calling through a null C pointer is UB-15 | 02、06、08 S08.2.R02、17 |
| `promote` × member names | Only widens the call/access surface; own members, interface methods, and flattened members win on name collision (not promoted); duplicate providers across promote clauses and wrapper extensions report `E_PROMOTE_CONFLICT` | 03 S03.2.R03.5 |
| `promote` × const | constness is computed on the desugared field path; a `const` wrapper can only call `const` methods of the field | 03 S03.2.R03.6、11 S11.3.R01 |
| `promote` × generics | Resolved per instantiation; a field of a type parameter uses the instantiated type's own members; scalar instances have an empty set | 03 S03.2.R03.9、10 S10.5.R07 |
| `promote` × pointers | MUST use `unsafe promote *p`; null → `NullReferenceException`; dangling/mistyped/misaligned → UB-11 | 03 S03.2.R03.10、ub.md UB-11 |
| `promote` × interface | Does not satisfy conformance, does not enter the itable/`I`, and does not participate in generic bounds | 03 S03.2.R03.8、09 S09.4.R01/R13 |
| `promote` × extension methods | Extension methods are not promoted; extension names declared on the wrapper MUST NOT overlap with promoted names | 03 S03.2.R03.4/.5、12 S12.4.R04/R05 |

---

## 3. Construction, lifetime, and borrowing

| Interaction | Conclusion | Authority |
|---|---|---|
| class construction | A class object comes only from `new C(...)`/`new C` (`new C` is equivalent to `new C()`)/`null`/copying or moving an existing handle; `C(...)`/`C()`/`C{}` are not construction expressions; `T()` applies only to value types | 04 S04.1.R02、07 S07.2.R03、08 S08.2.R02 |
| struct construction/aggregates | `S(...)`/`S()`, `{}`/`{...}` aggregates (available without a user ctor, positional or named; named fields may be in any order, omitted fields are filled by default priority), `[...]` array literals; named `T(name = ...)` MUST cover all fields/parameters; the direct-initialization declaration `T a(...)` is removed | 04 S04.1.R03、07 S07.3.R01/R04、03 S03.4.R02 |
| Initialization defaults | Locals MUST use `T x = expr;` / `auto x = expr;`; bare `T a;` is entirely forbidden; `T()` default values (first enum member, null pointer/delegate, `String` `""`, zero bytes for union, first alternative for variant, per-field defaults for struct); a user ctor suppresses the implicit default; `{}` is only for struct/union, arrays use `[...]`, classes use `null`/`new` | 00 decision 110、07 S07.3.R01–R04、02 S02.2.R09/R10 |
| `implicit` conversion constructors | Hard keyword; only single-parameter struct constructors (`S s` / `const ref S s`); at most one user conversion, exact > builtin > implicit, ambiguity is an error; allowed contexts see 04; assignment/operators/generic bounds/`as`/`auto` do not use implicit conversion | 00 decision 111、07 S07.2.R08、04 S04.6.R04、06 S06.3.R01 |
| `Elements<T>` list view | Compiler-built-in read-only borrowed view `{ptr,len}`; implicit view conversion from `T[N]`/`T[]`/`[...]`; containers use `implicit Vector(Elements<T>)`; `for-in` / `length()` / read-only `[]`; non-escaping, not C ABI, does not cross tasks | 00 decision 112、02 S02.2.R10、16/17 |
| lambda syntax | All lambdas begin with the hard keyword `lambda` (`lambda [x](...) => ...`); `delegate` remains a type keyword; `[` in expression position only begins an array literal | 00 decision 113、06 S06.4.R03、grammar |
| Named arguments | Only for construction expressions; forbidden in ordinary function/method/function-value/builtin calls; constructor overloads are selected by the set of names | 04 S04.1.R02、06 S06.1.R02/S06.3.R01 |
| copy/move/drop | Full set of manual hooks; moved-from is determined only by control-flow merging; containers/arrays invoke `T` hooks | 07 S07.2.R05、S07.4.R02 |
| `const` fields × assignment | Non-manual types are rebuilt as a whole; manual types are handled by `operator=`; self-assignment is safe | 11 S11.2.R02、07 |
| `ref` borrowing | Safe borrow; local non-escaping + root liveness/stability checks; no retain; the root MUST NOT be moved/dropped/reallocated while borrowed | 06 S06.7.R02 |
| Borrow returns | For methods the root is fixed to `this`; for free functions the root is fixed to the sole `ref`/`const ref` parameter; value parameters/locals/temporaries/globals/heap fields cannot be roots; at the call site it is treated as a scoped value | 06 S06.7.R01/R02 |
| `ref` × variant/match | The binding MUST NOT escape the arm or outlive the variant | 03 S03.5.R05/R06、06 S06.7.R02 |
| `ref` × `para for` | 0.1 does not provide `para for ref`; mutable parallel writes use shared containers/synchronization types or `unsafe` | 00 decision 34、16 S16.2.R02 |
| Box/Rc/Arc/Weak | Pure library; `Box` unique/move-only; `Rc` non-atomic; `Arc` atomic; `Weak` non-owning, `upgrade` returns `Option` | 13 S13.2 |
| class RC/weak | Copying a handle retains, moving transfers; destruction when RC reaches zero; weak references do not extend lifetime | 08 S08.3、13 |
| String | Value type; layout/SSO is defined by `std.core.string` (currently 24-byte SSO); parallel build is a Send/Shareable candidate, `is_single_threaded` may lower it to non-atomic | 13 S13.4.R02、16 |

---

## 4. Errors, exceptions, and UB

| Interaction | Conclusion | Authority |
|---|---|---|
| safe failure classification | Only a compile-time error, a catchable `Exception`, or an explicit `unsafe` contract; there is no "safe + documented convention = UB" | ub.md SU.1.R01 |
| UB convergence | All UB is centralized in `appendix/ub.md` (currently UB-01..UB-19); chapters only reference "unsafe only" | ub.md |
| Runtime checks | Out-of-bounds/null/arithmetic failure/`as` failure/allocation failure/thread creation failure/iteration modification throws the corresponding built-in `*Exception` class (all implement the single `Exception` root) | 14 S14.3.R01、ub.md §3 |
| throw/catch | Single `Exception` root; `catch` matches exact class/interface; no exhaustiveness check; no `catch(...)` | 14 S14.1 |
| `noexcept` / destructors / C ABI | Exception escaping → terminate; MUST NOT cross the C ABI; `abort` is for UB/unrecoverable cases | 14 S14.2/S14.4/S14.5/S14.7、ub.md §4 |
| `for-in` × modification | Fixed-storage sequences (`T[N]`/`T[]`/`Elements<T>`) have no guard and iterate over the snapshot taken at start; for layout-mutable containers (`Vector`, etc.), structural modification throws `BorrowConflictException`, while element reads/writes are allowed (shallow aliasing); custom containers MUST implement `std.borrow.IBorrowGuarded<G>` or use `unsafe`; raw iteration is UB-12 | 05 S05.2.R04、lib_spec `borrow-api.md` |
| `as` cast away `const` | Writing a read-only object/storage is UB-10; a safe wrapper MUST NOT rely on it | 11 S11.6.R01 |
| raw memory/alloc | Precondition violations, double free, reading unconstructed storage, and raw element writes are UB-04/05/06/14/16 respectively | 13 S13.3、02 S02.4 |
| data race | UB-07; safe code MUST be rejected by the compiler; FFI/external-thread responsibility lies at the `unsafe` boundary | 16 S16.1.R01、S16.3.R01 |
| FFI boundary violation | UB-09/UB-15; an exception crossing C is terminate (not UB) | 17、14 S14.7、ub.md §4 |
| null dereference | class/interface/function/delegate → `NullReferenceException`; null C pointer → UB-15 | 08 S08.2.R02、06、17 |

---

## 5. Concurrency, modules, compile time, and ABI

| Interaction | Conclusion | Authority |
|---|---|---|
| `para` | Fixed section/`para for`; implicit join; exceptions are caught at the boundary and rethrown at join; no detached | 16 S16.2、14 S14.6 |
| Channel/FiberGroup | Library types; sendable messages; HB is established by send/receive and join; the group does not escape | 16 S16.4/S16.6 |
| unit state | Simple const (manifest) + compile-time static data (constant arrays/`embed`) + runtime-initialized unit objects (complex const and `unsafe` variables with initializers, C LIFO) + bare-declared `unsafe` variables (zero-initialized); application-level mutable state is explicitly initialized via App/Context | 15 S15.7 |
| unit globals/TLS | Simple const has no storage; runtime-initialized unit objects are initialized before `main` and cleaned up in reverse order on exit; complex unit const is read-only, and a const binding with synchronization capability can safely call const synchronization APIs across tasks; accessing `unsafe` unit variables MUST be unsafe; OS TLS is not exposed | 16 S16.5、15 |
| `#if` × use | `#if` branch selection completes before name/use resolution; a unit MUST NOT be enclosed in `#if` | 15、18 |
| target/define | Target/build constants are manifest constants; a define MUST NOT override them; user defines do not change the target | 18 S18.5 |
| evidence/visibility | Members have only public/private; top level has internal/private/public; evidence MUST be within the visibility closure; sealed interfaces are bounded by the library | 15 S15.3/S15.4/S15.6、09/12 |
| class × interface/default | A class implements interfaces independently; default conflicts require an explicit implementation | 08 S08.2.R05、09 |
| shared class × const | `const T` across tasks requires `const_shareable(T)`; `const` is a view, not deep immutability | 08 S08.3.R05、11 S11.1.R02.8 |
| shared class × para | `this` MAY be captured but requires `shareable`/`const_shareable`; a section MUST NOT access mutable fields directly | 16 S16.2.R01.9、08 S08.3.R05 |
| shared class × interface | The `I` RC follows the concrete class along the atomic path, but `I` itself does not cross tasks; there is no `shared I` | 09 S09.5.R05/R08、08 S08.3.R04 |
| sealed interface × match | Implementers of a sealed interface are in the same library; sealed families support exhaustive `match`; `open` requires `else` | 09 S09.3、05 |
| generics × interface | Generic classes only implement interfaces; layout-independent recursive instantiation is allowed; ABI is guaranteed only within the same build | 10、08 S08.2.R05 |
| const × interface | const methods match interface constness; for read-only/mutable versions use two interfaces or different method names, not overload by `const` | 11 S11.3.R02、08 S08.2.R05 |
| C ABI × layout | Only C-compatible POD/scalars/pointers/enum/union/static arrays enter the C ABI; class/interface/RC/variant do not; packed/align per 02 S02.6 | 17 S17.1/S17.2、02 S02.6 |
| C ABI × ownership | Allocator families are independent; Mulan-managed objects MUST NOT cross C; use opaque `void*` + a lifetime protocol | 17 S17.5、13、00 |
| C ABI × threads/atomics | C atomics/threads can only be mapped through `unsafe`; external threads require explicit synchronization to establish HB | 17 S17.6、16 S16.3.R04 |
| class × ABI | class/interface layout/itable/descriptor is internal ABI, not C ABI | 08、17 S17.2.R03 |
| lexing × syntax | Contextual keywords: `with`/`type`/`sealed`/`open`/`align`/`step`/`delegate`/`lock`/`promote`/`all`/`nocopy`/`nomove`; the rest are hard keywords | 01 S01.3、18 |
| conformance × rules | Every normative rule has a rule-map row; diagnostic IDs are stable; tests are named by rule ID | 19 S19.1/S19.3 |

---

## 6. Maintenance

1. For new interactions, change the chapter rules first, then update this table; on conflict the chapters prevail.
2. Register new UB in `ub.md` first, then reference it in this table.
3. This table does not replace conformance tests; every conclusion must still land in `tests/spec/Sxx.y.Rzz_*`.
4. See `grammar.ebnf` for the complete EBNF (draft, maintained in sync with the chapters).
