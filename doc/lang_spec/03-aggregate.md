# 03 Aggregate types

Status: draft (POD struct / enum / union / variant; shared class declarations see 08)
Depends: 01 Lexical, 02 Types, 07 Struct & value, 08 Class, 10 Generics
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S03.2.R01 ...

> This chapter defines aggregate types: POD `struct`, `enum`, `union`, `variant`.
> The full value semantics/methods/lifecycle of `struct` are in 07; `class` is in 08; the entry point of the `variant` `match` statement is in 05.

---

## 1. Scope

This chapter specifies:

- The declaration and field syntax baseline for `struct` / `class`;
- `enum` (no payload) and `union` (C-compatible POD);
- The declaration, layout, value semantics, construction, and patterns of `variant`;
- The layout of aggregate types and its interaction with `packed`/`align(N)` (02 S02.6).

This chapter does not specify:

- Methods/construction/destruction/copy/move/drop of `struct` (07);
- identity/RC/weak of `class` (08);
- Interface/generic constraints (09/10);
- Control flow of the `match` statement (05).

---

## 2. Declarations and fields

### S03.2.R01 Declarations and members

1. Both `struct Name { ... }` and `class Name { ... }` declare a type with fields and methods. `shared class Name { ... }` is a class declaration with the `shared` modifier; `shared` is only allowed on class, not on struct/interface/enum/union; for semantics see 08 S08.3.R04–R06. `const struct Name { ... }` / `const class Name { ... }` declare a declaration-level read-only type; `const` is only allowed on struct/class, and public instance fields/methods MUST be const; for semantics see 11 S11.4.R03 and 08 S08.3.R07. 0.1 does not provide `const shared class`.
2. Both share the same set of member rules:
   - Field declarations;
   - Method declarations;
   - Construction/destruction;
   - Visibility;
   - `const` methods;
   - Generic parameters;
   - Interface implementation declarations (09);
   - operator declarations (06).
3. **Neither class nor struct supports inheritance**: after the `:` in `class C : I1, I2` only interfaces MAY be listed; a class base class cannot be written; `class` cannot be inherited, and neither can `struct`.
4. class has no `virtual`/`override`/`abstract`/`super`; dynamic polymorphism is only through interface / `dynamic I`.
5. `this`:
   - `this` in a `struct` is a `ref` (borrowed reference) to the current object;
   - `this` in a `class` is the handle of the current object.
   Neither can be rebound; `this` is a reference in all positions, not a raw pointer.
6. Capability modifiers `nocopy` / `nomove` are only used on struct, written before the `struct` keyword (`nocopy struct S`, `nocopy nomove struct S`; 01 S01.3); for semantics see 07 S07.2.R05.
7. A field name cannot be duplicated within a type; a method and a field cannot have the same name.
8. **Empty struct / ZST** (2026-12-14 decision 107, superseding the prohibition of decision 92): a non-`class` empty `struct` is a legal value type; a struct with no fields or whose fields are all ZSTs is itself a ZST, with `sizeof = 0`, `alignof = 1` (`packed` is likewise 0/1). Addresses of distinct ZST fields/objects MAY be the same; pointer equality MUST NOT be used to judge identity. A `class` MAY be empty: its value is a handle, not a zero-sized object. C opaque handles are represented by a struct with one placeholder byte, used as a pointer; for C ABI by-value restrictions see 17 S17.1.R03.2. Explicit `align(N)` is legal on zero-sized struct/union: `sizeof = 0`, `alignof = N` (00 decision 125).
9. **Member positions do not declare named nested types**: `struct`/`class`/`union` cannot declare **named** nested types in their member list; named types always go in unit scope. An anonymous union is the only exception (03 S03.4.R05); its members are flattened into the outer aggregate.

### S03.2.R02 Fields

1. Fields are stored in declaration order; the default layout rules are in 02 S02.6 / 04 / 13. `struct`/`union` MAY use `packed`/`align(N)`; `class` does not allow layout modifiers (02 S02.6.R01).
2. `struct` fields are inlined in the value; `class` fields are in the heap object.
3. A field MAY be:
   - Scalar, pointer, enum;
   - Static array, dynamic array;
   - Nested `struct` / `class`;
   - Library value types such as `String`;
   - Interface values (09).
4. Field initialization is handled by the construction/initialization rules (07/08/13); const fields/default member initializers follow `11-const.md` S11.2 (only const fields MAY have a default initializer).
5. `const` fields enter 0.1; for complete rules on constructor initialization lists/aggregates/default initialization/copy and move assignment/ABI see `11-const.md`.
6. Field rules for `shared class` are additionally in 08 S08.3.R05: mutable fields MUST be private, public fields MUST be `const` and of a shareable type; a private non-shareable field degrades the class to ARC-only, and is not a declaration error.

### S03.2.R03 Field member promotion (`promote`)

> 2026-12-13 decision 104 restored and tightened it; 2026-12-14 decision 105 revised the pointer spelling and in-body visibility. `promote` only adds call/access surface; it adds no fields or methods and does not change layout, ABI, identity, or conformance.

1. **Syntax**: `promote` is a contextual keyword at the start of a member declaration, optionally preceded by `unsafe`:
   ```mu
   promote f;                       // public instance methods of f
   promote all f;                   // methods + public fields
   promote f{a, b};                 // absolute whitelist
   promote all f{+a, -b};           // incremental (add/remove relative to base)
   promote f{=this.a, -b, +c};      // incremental + claim
   promote f{this.a, b, g.c};       // absolute + claim
   unsafe promote *p;               // pointer field: promote members of the pointee
   ```
   - `promote` MUST be written in a public section; `promote` in `private:` is an error. It has no `public`/`internal`/`private` modifier and is inherently public.
   - `all` is contextual only in `promote all`; `promote all;` (field named `all`) and `promote all f;` are distinguished by two tokens. For a pointer target write `unsafe promote all *p` (`all` before `*`).
   - `*` is the promote target marker: it is only allowed, and MUST be used, on a pointer field, indicating that **pointee** members are promoted; it cannot be used on a non-pointer field. `promote p` / `unsafe promote p` (with `p` a pointer) are both errors—the pointer itself cannot be promoted directly.
   - The target MUST be a field declared in the same type; the field itself MAY be `private`. A field has at most one `promote`; duplicates are an error; an empty `{}` list is an error.
2. **Field types**:
   - Non-pointer: `struct`, `class`, interface value (including `dynamic I`);
   - Pointer: `T*`, where `T` is `struct`/`class`/interface; `unsafe promote *p` MUST be written (both `*` and `unsafe` are required);
   - Scalar, enum, array, union, variant, function value/function pointer, `Elements<T>` are not promotable;
   - Using `*` or `unsafe` on a non-pointer field is an error; a pointer field missing `*` or `unsafe` is an error; an `unsafe promote *p` declaration MUST have a `/// # Safety` or `// SAFETY:` explaining the author's assertion.
3. **base set**: considers only members **declared by the field type itself**.
   - `promote f;` = public instance methods of the field type: non-static, non-constructor/destructor, non-operator, non-lifecycle hook, non-`move` receiver, non-private; whole names (overloads of the same name together, including generic methods).
   - `promote all f;` = the above methods + public instance fields of the field type; flattened members of anonymous unions in the field type do not count as "fields declared by itself" and are not promoted with `all`. Function-value fields count as fields.
   - interface field (`dynamic I`): base = instance methods of the interface (including default/virtual methods); static methods/operators do not count; interfaces have no fields.
4. **Not transitive**: does not promote members obtained by the field type's own `promote`, interface default methods (unless the field type itself is an interface value), extension methods, static methods, operators, constructors/destructors, lifecycle hooks, or `move` methods.
5. **absolute whitelist**: in `promote f{ items };` the list is an exact set and does not automatically include base methods:
   - `name`: binds to the unique public member `name` (method or field) in this clause's field type; method overloads at that name go together.
   - `this.name`: claims it as the wrapper's own member/interface method; does not promote that name.
   - `field.name`: claims it as member `name` of this clause's field; `field` MUST be this clause's field (see item 8, A).
   - An absolute list with only own claims and no promoted members (e.g. `promote a{this.f};`) is the error `E_PROMOTE_NO_EFFECT`.
   - Each name MAY appear only once.
6. **incremental add/remove**: the presence of `all`, `+`, `-`, or `=` makes it incremental; a bare name is not allowed:
   - `+name`: adds member `name` of this clause's field to base; non-existent/private/already in base is an error.
   - `-name`: removes `name` from this clause's result; non-existent on a concrete type is an error; missing instantiation on a generic is a no-op; when the name is not in base but the field type has it, it counts as an explicit exclusion (no-op).
   - `=this.name`: claims it as the wrapper's own member/interface method; it MUST exist; the name is excluded from this clause's base/result.
   - `=field.name`: claims it as member `name` of this clause's field; it MUST exist; `field` MUST be this clause's field (A); if not in base it is added.
   - The same name MAY appear only once within one `{}`; `+`/`-`/`=`/bare cannot be combined for the same name.
   - `all` + an absolute list is an error.
7. **Global resolution**: all `promote` clauses of a type are resolved together.
   - For each name, collect providers (base, `+`, bare absolute, `=field.name`) and claims (`this.name`, `field.name`).
   - Each name has at most one claim; multiple claims are an error.
   - With a `this` claim: the name MUST exist on the wrapper itself/interface; all promoted providers are excluded; another clause providing the name explicitly (absolute entry or `+`) is an error; an implicit base provider MAY be silently excluded.
   - With a `field` claim: the field type MUST have that name; the wrapper's own members/interface MUST NOT have that name; the claim wins and other providers are excluded; an explicit provider in another clause is an error; an implicit base MAY be silently excluded.
   - With no claim: 0 providers means not promoted; 1 provider is promoted; 2+ providers are an error.
   - The final promoted names MUST be **strictly disjoint** from the wrapper's own fields/methods (including private, static), interface methods (including default methods), flattened members of anonymous unions, and extension method names declared on the wrapper (any extension declaration, regardless of whether it is visible to the current unit). own/interface conflicts are resolved with `this.name` or `-name`; promoted-source conflicts are resolved with `field.name` or `-name`; extension-name conflicts can only be resolved with `-name`/by not listing it in an absolute list (an extension is not own/interface and cannot be claimed); an extension declaration with the same name as a promoted name is still a declaration error (12 S12.4.R05).
   - Diagnostics are reported at the declaration site (concrete type) or instantiation site (generic), and list the candidate sources.
8. **Claim position (A)**:
   - `field.name` / `=field.name` MUST be written in `promote field{}`; referencing other fields in a clause of a different field is not allowed.
   - `this.name` / `=this.name` MAY be written in any relevant `promote` clause.
9. **Semantics**:
   - `w.m(args)` is equivalent to `w.f.m(args)`; for a pointer field, equivalent to `(*w.p).m(args)`, with a null check. `this` is the field object, not the wrapper.
   - `w.x` (`all`/whitelist fields) is equivalent to `w.f.x`; for a pointer field, equivalent to `(*w.p).x` (dereference the pointer first, then access per the pointee's field/handle rules).
   - **Inside the bodies of methods of the declaring type itself and its extensions, promoted names do not participate in member resolution**: inside the wrapper one cannot write `this.m(...)` / bare `m(...)` / `this.x` / bare `x`; the ordinary field path `w.f.m(...)` form MUST be written, i.e. `a.m(...)`, `p->m(...)`, `a.x`, `p->x` (pointer paths still require `unsafe` per ordinary pointer rules). The promoted call/access surface takes effect only for **external receivers**. `Self` inside a promoted method is still the field type.
   - `const`: a `const` wrapper can only call the field's `const` methods; `const` fields/views follow `11-const.md`.
   - Borrows/roots/lifetimes are computed per the desugared field path (the root of a ref return is `w.f`, not `w`).
   - A class/interface field that is null → `NullReferenceException`; a pointer field that is null → `NullReferenceException`; dangling/wrong-type/misaligned pointer → UB-11.
   - `move` methods are not promoted; to move out of a field write `(move w.f).m(...)`. Operators are not promoted; `w + x`, `w[i]` do not use promoted operators.
10. **Visibility and metadata**:
    - The effective visibility of a promoted member = min(effective visibility of the wrapper type/unit, effective visibility of the promoted member).
    - Cross-unit calls require the field type and member to be visible at the call site; module metadata MUST carry the `promote` declarations (15 S15.4/S15.6).
11. **Does not participate in**: conformance of `: I` / `extend T with I`, itable / `dynamic I` dispatch, `override` / `virtual`, `is` / `as`, generic constraint satisfaction, extension method candidate sets; adds no symbols/vtable/itable, and does not change layout/sizeof/alignof/offsetof/has_default/aggregate initialization/constructor initialization lists/C ABI.
12. **Generics**: generic containers/generic fields resolve the promoted set per instantiation; diagnostics name the instantiated type. When the field type is a type parameter, it resolves per the members **declared by the instantiated type itself** (same as ordinary promotion of methods/fields); constraints do not additionally provide or restrict the member set; instantiating with a type that has no promotable members (such as `int`) yields an empty set, which is allowed (proposal: `--strict` warning not yet implemented, S00.3.R02). Thus `Box<Node>` can see `Node`'s own methods, while `Box<int>` is empty. A missing whitelist/claim name is an error at instantiation; `-name` is a no-op on a missing instantiation. `Self` is the field type, not the wrapper.
13. **Pointers and UB**: a pointer field MUST use `unsafe promote *p`; the author asserts that the pointer points to a live, aligned, correctly typed object on every promoted access; null is checked at run time and throws `NullReferenceException`; dangling/wrong type/misaligned → UB-11 (`appendix/ub.md`). `*` only promotes the pointee; the pointer itself can never be promoted; the call site is safe; this is the restricted reversal of decision 54(c), limited to `promote` pointer fields. `Weak<T>` SHOULD NOT declare `unsafe promote *p` (library convention).
14. **Terminology**: members of an anonymous union are called **flattened members** (S03.4.R05); what `promote` produces is a **promoted method / promoted field**. The two are not conflated.


## 3. enum (no payload)

### S03.3.R01 enum declarations

1. Forms: `enum E { A, B = 3, C }` or `enum E : T { ... }`; 0.1 supports only **payload-free enums**. `T` is the underlying integer type, defaulting to `int` when omitted; `byte`/`char`/`short`/`ushort`/`int`/`uint`/`long`/`ulong` are allowed (as well as type aliases resolving to these integer scalars); `char` is always a signed 8-bit under Mulan semantics (02 S02.3.R04). `isize`/`usize` (platform-dependent width), other non-integer types, and `const` qualification are compile errors.
2. Variant names are constants in the enum scope; implicit values increment from 0; an explicit `= const-int` overrides; duplicate names are an error; duplicate values are allowed but `match` is by name. Explicit initial values are evaluated as compile-time constant expressions and MAY contain `sizeof`/`alignof`/`offsetof`, constant arithmetic/conversions, and references to visible unit consts and enum variants (including `E.A`); a non-integer constant or non-constant is a compile error (`E_SEMA_NOT_CONSTANT` / `E_SEMA_INVALID_OPERAND`). Every explicit value and implicitly incremented value MUST be within the value range of the underlying type; out of range (including when there is no usable successor value) is a compile error (`E_SEMA_LITERAL_RANGE`); `ulong` is checked against the unsigned 64-bit value range, `18446744073709551615ul` is legal and `-1` is out of range.
3. enum does not allow user-declared member methods, explicit conformance, inheritance, payload, `packed`/`align(N)`; the compiler provides a built-in `IFormattable` conformance for enum, and provides default `to_string()` and static `parse(String) -> Option<E>` as needed (rules in lib_spec `format-api.md`, decision 166). An enum MAY use a visible `extend E { String to_string() const ... }` to override the default text; that override is an explicit choice for built-in formatting and does not change the declared-name syntax of parse.

### S03.3.R02 enum layout and constants

1. `sizeof(E) == sizeof(T)`, `alignof(E) == alignof(T)`; layout and signedness are determined by the underlying type `T`; C ABI uses the underlying `T` (17).
2. An enum variant constant MAY be used in constant expressions, `#if`, array lengths, const generic arguments (02).
3. Different enums cannot be compared/mixed; an enum and an integer are not implicitly compared; comparison of the same enum (including relational/ordering) follows the signedness of the underlying type; `E as integer` is explicitly allowed, and the extension follows the underlying signedness for sign/zero extension; **`integer as E` in safe code MUST check the value range**: not within the enum's value range → throws `TypeCastException` (`Exception`, 14); an unchecked path is only provided in `unsafe` by the library/an explicit cast (ub.md UB-17).

### S03.3.R03 enum and match
1. An enum pattern in `match` uses `E.V`; covering all variants is exhaustive; `else` is optional.
2. No payload; values cannot be bound; guards do not change exhaustiveness (05).
3. enum does not participate in user-declared conformance (only the compiler's built-in `IFormattable`); a C ABI enum MUST NOT be used as a payload-carrying variant.

### S03.3.R04 enum default value
1. `E()` is the default construction expression of an enum, producing the enum's first declared member (in declaration order, even if its explicit value is not 0); `E()` is not a function call and does not produce a value outside the `enum`.
2. enum has no user constructors, and `E()` is always available; `enum` is not initialized with `{}` (`{}` is only used for struct/union, 04 S04.1.R03); `has_default(E)` is true; local variables MUST still be initialized with `=` (`E e = E();` / `E e = E.A;`).
3. The enum default value is guaranteed to be a legal member (it will not produce a bit pattern with no corresponding member); the bit-pattern conversion rules for `int as E` are unchanged (R02.3).

## 4. union (C-compatible POD)

> **Positioning (2026-12-11 decision 89)**: union is a **C representation type**, providing only field layout, member views, POD value semantics,
> and C ABI. Behavior, lifecycle, member visibility, and sum-type dispatch belong to `variant` / `struct` / `class`:
> when a tagged union is needed use `variant` (03 S03.5); when a precisely laid out tagged representation is needed use an explicit
> `{ tag; union { ... } }` struct, and maintain the tag invariant with `unsafe`.

### S03.4.R01 union declarations

1. Form: `union U { int i; float f; byte[8] raw; }`; `unsafe union U { ... }` is the explicit unsafe form that allows managed (RC/hook-bearing) members (R02.1).
2. A union MUST have at least one member; an empty union is a compile error (use `struct` for an empty marker type). A member MAY be a ZST; an all-ZST union has size 0 / default align 1; explicit `align(N)` is legal (00 decision 125).
3. All members of a union have offset 0; `sizeof` = the largest member size rounded up to the maximum alignment; `alignof` = the maximum natural alignment of the members. ZST members do not add size or alignment.
4. `packed`/`align(N)` are allowed (02 S02.6); bit-fields MUST NOT be present. `align(N)` on a zero-sized union is legal (00 decision 125).
5. A non-`packed` union MAY hold POD members with explicit `align(N) > 1`: the union adopts that alignment (R03.5); members of a `packed` union MUST still be `packed_safe`, so explicitly aligned members are rejected.

### S03.4.R02 Union fields and initialization

1. In 0.1 a plain union only allows `union_member_safe`/POD fields: scalars, enums, pointers, static arrays, POD struct/union; it does not allow `T[]`, `String`, `Box`/`Rc`/`Arc`/`Weak`, class/interface, `variant`, RC/cleanup, synchronization types, or any type containing manual lifecycle hooks (copy/move ctor/assign, dtor). A POD ZST (an empty struct without hooks) MAY be a member; it contributes no size/alignment. For a non-`packed` union, `union_member_safe` permits explicit `align(N) > 1` POD members on top of `packed_safe` (R01.5, 02 S02.6.R03.2); a `packed` union still accepts only `packed_safe`. A plain union has no active member tracking and cannot determine which hook to call; use `variant` when tagged lifetime is needed (07 S07.4.R07.7, 00 decision 91).
   - **`unsafe union`**: when the declaration header writes `unsafe union U { ... }` (anonymous form `unsafe union { ... };`), members of any complete, non-`void`, non-`const`, non-`Elements` type are allowed (including `T[]`, class/interface/delegate/weak, structs with RC or manual hooks, etc.). An `unsafe union` is still raw storage: it has no active member tracking and does not automatically call members' construction/drop/RC/derived hooks; the entire `unsafe union` type is not copyable/movable (it cannot be bit-copied by safe code), an aggregate containing it cannot use derived lifetime, and its owner (such as `String`) must declare complete manual copy/move/assign/dtor hooks and maintain the active member invariant. Reading or writing a member of an `unsafe union` (including nested fields) MUST be inside `unsafe`; before switching the active member, the author is responsible for cleaning up the old member (or zeroing the shared storage); writing the wrong member / failing to clean up is UB. `U()` / `{}` for an `unsafe union` zero-initializes the entire storage (the raw storage state is legal); the remaining restrictions are the same as for a plain union (R02.4, R02.6, R02.8).
2. A union has no active member tracking; reading a member other than the last one written follows C value representation semantics, but **safe reads are layered by validity**:
   - Only member types for which "every bit pattern is a valid value" MAY be read safely: integers, floating point, `char`/`byte`, static arrays of these, and POD struct/union composed of these;
   - Reads of `bool`, enum, pointer, and function pointer members MUST be `unsafe` (they may produce an invalid bool/enum or an invalid pointer; violating this is ub.md UB-17).
3. Initialization selects one member and zero-initializes the remaining bytes:
   - The positional form `{ expr }` selects the **first declared member** (C semantics);
   - The named form `{ name = expr }` selects that member;
   - The two forms MUST NOT be mixed, and at most one member may be initialized;
   - `{}` is the zero value: the entire storage bytes are zero, and reads still follow the validity layering of R02.2;
   - `U()` is likewise the zero value (a union is a value type; `U()` is not a constructor call and is equivalent to `{}`);
   - The construction expressions `U(expr)` / `U(name = expr)` correspond one-to-one with the brace forms of the same name (positional selects the first member, named selects the specified member), likewise at most one member, no mixing, and the remaining bytes are zeroed; the named form MUST cover exactly one member (04 S04.1.R02.3); they are value type construction expressions, not constructor calls (R02.4).
4. A union does not declare methods/constructors/destructors/conformance/inheritance/operators; `U(...)` is only a value type construction expression, not a constructor declaration. The `: I` clause in the declaration header is a compile error (a union cannot inherit from or implement an interface); a union cannot be `extend`ed (12). Union members cannot carry default member initializers (`int i = 5;` is a compile error): a union has no constructor to run it, and member initialization happens at the construction expression, the brace form, or the use site (11 S11.2.R01.4).
5. Members are always public: `public:`/`private:` visibility sections are not allowed inside a union body; a union type declaration does not accept `nocopy`/`nomove` (struct only, 00 decision 11). A union has no methods to protect invariants, so visibility control is not usable on a union. After an anonymous union is flattened, the **effective visibility** of the flattened members is determined by the enclosing section (R05.2); "always public" applies only when the standalone union itself has no section.
6. A member type cannot carry `const`: `const` only restricts writes through that member, but writing another member changes the shared bytes, so the const invariant does not hold on a union; an error is reported at declaration time.
7. **Member access**: `u.m` and the pointer form `p->m` both follow C member semantics (all members have offset 0); `p->m` is equivalent to `(*p).m`, where pointer dereference requires `unsafe` (04 S04.2.R01.2, S04.7.R01.3). The validity rules for member reads (R02.2) apply to all read forms: direct field access, indexing, `for` iteration, `move`, and compound assignment.
8. **Boundaries of `has_default(U)`**: `has_default(U)` for a union is always true, meaning only that zero-initialization via `{}` / `U()` is a legal construction; it does **not** mean that zero bytes are a legal representation for some member. `U()` for `union U { E e; }` (where E has no 0 enum value) is still a valid object, but reading `e` MUST be `unsafe` (R02.2), and the result may be an invalid enum value. Default construction/zero-initialization MUST NOT therefore be treated as "some member is initialized".

### S03.4.R03 Union restrictions
1. `packed`/`align(N)` are allowed on plain unions.
2. `offsetof(U, member) == 0`; C ABI follows 17; a union is not a tagged union.
3. Copy/move of a plain union is a POD copy; it produces no RC/drop. An `unsafe union` is not copyable/movable (`copyable`/`movable` are false) and produces no automatic RC/drop; its lifetime is the responsibility of the owner's manual hooks.
4. A union is a POD representation type; capability modifiers (`nocopy`/`nomove`) and member visibility do not apply (R02.5).
5. **Over-aligned members**: a non-`packed` union MAY have one or more member types with explicit `align(N) > 1`; all members still have offset 0, `alignof(U)` = the maximum of the member alignments (including explicit alignment), and `sizeof(U)` is rounded to that alignment. A `packed` union does not get this relaxation: explicitly aligned members are not `packed_safe` (02 S02.6.R03.2).

### S03.4.R04 Generic union

1. Form: `union U<T> { T value; }`; the declaration/instantiation rules for type parameters, `<N: isize>` value parameters, and bounds are the same as for struct (10 S10.3, S10.5).
2. Instantiating `U<int>` **re-checks** `packed_safe` (R02.1) and layout (R01.3, R01.4) after substituting field types with the arguments; failure is a compile error.
3. The length of a static array in a field may use value parameters: `union Bytes<N: isize> { byte[N] raw; }`.
4. `packed`/`align(N)` are evaluated per instantiation (02 S02.6.R01.7); `#if` `sizeof`/`alignof` support union templates with only type parameters (18).
5. Self-reference is allowed only through pointers/handles; recursive instantiation by value is a compile error (10 S10.5).

### S03.4.R05 Anonymous union

1. **Form**: write `union { ... };` or `unsafe union { ... };` in the member list of a `struct` or `union` (`union` directly followed by `{`, with no name). `packed`/`align(N)` may be written before the declaration (the same as for a plain union, 02 S02.6; generic instances are evaluated per instantiation), and they modify the layout of the hidden union type itself. An anonymous union MUST have at least one member; an empty anonymous union is a compile error. The member list syntax/restrictions of a plain/unsafe anonymous union are the same as those of a plain/unsafe named union (R02); member-level `public`/`private`, visibility sections, methods, constructors/dtors, and operators are still rejected. Flattened members of an anonymous `unsafe union` inherit the enclosing visibility; reading/writing flattened members likewise requires `unsafe`.
2. **Flattening**: the members of an anonymous union become **flattened members** of the enclosing aggregate and resolve like ordinary fields:
   - `s.x` read/write, `s.x = v`, `s.x[i]`, `&s.x`, `p->x`, and implicit `this.x` inside method bodies;
   - `offsetof(S, x)` and `sizeof`/`alignof` overload resolution follow the flattened member type;
   - A flattened member's `is_private` inherits the visibility of the section in which the anonymous union is declared.
3. **Layout**: an anonymous union is a hidden field of the enclosing aggregate (its name cannot be written), occupies its position in the member list, and is laid out according to the ordinary field alignment/offset rules; C ABI is consistent with the isomorphic C declaration. When an anonymous union is a member of a union, it shares offset 0 with the other members.
4. **Initialization**: the hidden field is an ordinary field, and `S s = { { 1 } };` gives this anonymous union a nested union initialization positionally; `{}` zero-initializes the whole aggregate. The enclosing `{...}` may also initialize that anonymous union using a flattened member name (`S s = { x = 1 };`): naming a flattened member is equivalent to initializing the corresponding hidden union with that member as the active member and zeroing the remaining bytes; at most one member of the same anonymous union may be named; a nested positional initialization and a flattened-name initialization MUST NOT both be used for that hidden union; different anonymous unions may each name one member; flattened names of nested anonymous unions select the corresponding hidden union path using the outermost name. Dot paths (such as the initialization form `s.x.y = 1`) are not supported.
5. **Conflicts**: a flattened name being the same as an existing enclosing field name, or as another flattened name, is a compile error (`E_SEMA_DUPLICATE_NAME`). A flattened name having the same name as a method is likewise a compile error, handled according to the ordinary field-method rules (S03.2.R01.6); extension methods declared via `extend` are checked the same way, as are generic instances.
6. **Nesting and generics**: an anonymous union may itself contain another anonymous union, whose members are flattened layer by layer; they are allowed inside a generic `struct`/`union`, and field types are substituted per instantiation before re-checking the POD/layout rules of R02.1.
7. **Forbidden positions**: a `class` cannot contain an anonymous union (use `variant` or a named field); a **named** nested union type cannot be declared in a member position (`union Inner { ... };` is a compile error, with rules consistent with named nested struct/class, see S03.2.R01.8). The reason is that members of a named nested union cannot be flattened, so it offers no expressive power beyond an anonymous union; put the needed type at unit scope, and use an anonymous union when flattened members are needed. Unit-scope anonymous unions (a global anonymous union object with no member name) are not supported in 0.1; use a named global union variable.
8. **Constructors**: a `struct` containing an anonymous union may declare constructors. The constructor prologue first zeroes the entire object per 07 S07.3.R02.1, so the hidden union becomes the zero value; the initializer list cannot name the hidden union or flattened members (the hidden field has no writable name); the constructor body may assign through flattened member names (`x = ...` / `this.x = ...`), and each write is handled according to that member's validity rules. Aggregate initialization `S s = { { ... } }` still initializes the hidden union in positional form; it may also use a flattened member name for named initialization per R05.4 (the constructor initializer list still cannot).

## 5. Variant (tagged union)

### 5.1 Scope

This chapter specifies:

- `variant` declarations, alternatives, generic variants;
- Value semantics/copy/move/drop/RC payload;
- Construction/target type inference;
- `match` variant patterns/exhaustiveness/binding/move/ref;
- Layout/sizeof/alignof/ABI prohibition;
- Interactions with const/generics/concurrency/errors.

This chapter does not specify:

- The constant/enum/range/class type/`null` patterns of `match` (05);
- The concrete library API of `Option`/`Result` (StdLibSPEC);
- C ABI tagged struct bindings (17; variant does not enter C ABI).

---

### 5.2 Declaration

### S03.5.R01 Declaration

```mu
variant Value {
    Int int;
    Pair int, int;
    Text String;
    None;
}
```

1. `variant Name { Alt T; Pair T, U; None; ... }`; at least 2 alternatives; each alternative ends with `;`.
2. Alternative names are unique within the variant; they cannot conflict with other names in the same variant.
3. A payload is 0..n types, types only, with no field names; a unit alternative has no payload.
4. A variant with a single alternative is not allowed; one payload alternative + an empty alternative is legal.
5. A variant is a **value type**, not a class/interface; it has no identity/RC handle/user-declared member methods/explicit conformance; the compiler builds in an `IFormattable` conformance for it and provides a default `to_string()` on demand (decision 166).
6. Variants may be generic: `variant Option<T> { None; Some T; }`; each instantiation is a distinct type/layout.
7. A variant cannot declare methods, fields, constructors/destructors, operators, or layout modifiers (`packed`/`align`); it cannot serve as an interface implementer.
    Extension methods are attached through `extend V { ... }` (generic variants also support `extend V<T>`) (12); they are not members and do not change the layout or explicit conformance; a visible `String to_string() const` extension overrides the default formatting, and after overriding, payloads are not required to satisfy `IFormattable`.
8. Recursion is possible only through layout-independent indirection such as `Box`/references/dynamic arrays/class; checked according to the recursive instantiation rules of 10.
9. `variant` is not a C ABI type; it MUST NOT be used in `extern`/`export` (17).

---

### 5.3 Value semantics / layout

### S03.5.R02 Layout

1. The representation is conceptually `{ tag: int; payload: union of alternatives }`; the payload area is aligned by the largest payload, and all alternatives start at the same offset.
2. `tag` is an integer; the first alternative has tag 0; subsequent ones increase (the implementation may encode it differently, but `sizeof`/`alignof` MUST be consistent).
3. The payload layout follows the corresponding types; the variant as a whole is rounded to the maximum alignment; fields are not reordered.
4. The layout is implementation-defined (not C ABI), but stable within the same target/compiler version; `sizeof`/`alignof` are observable.
5. A `variant` is not POD/C ABI; even if all payloads are POD, it carries tag/union semantics and cannot cross C ABI.
6. `const variant` is a read-only view; it does not change the layout; `match` reads the tag/payload according to const rules.

### S03.5.R03 Value semantics
1. Assignment/passing arguments/returning copies the variant value; copy/move operates only on the active payload.
2. When the active payload is an RC handle/String/array/struct, retain/release follows 07/08/13; overwriting/leaving scope releases the active payload, and other alternatives are not dropped.
3. copyable: a variant is copyable when all payloads are copyable; otherwise it is not copyable.
4. movable: a variant is movable when all payloads are movable; otherwise it cannot be moved.
5. When at least one payload is `nocopy nomove`, the variant is neither copyable nor movable, handled according to the capability rules of 10; such payloads cannot be safely placed in a variant (compile error), except through `Box`/indirection.
6. A `nocopy` but movable payload → the variant is move-only; `nomove` but copyable → the variant is copy-only; payloads that are both copyable and movable work normally.
7. Value equality: 0.1 **does not automatically generate** `variant ==/!=`; when needed, it is implemented by user functions/libraries via `match`. `is` is not a general test for a variant (use `match` for variants; the interface rules for `is` are in 05).
8. A `variant`'s `copyable/movable/sendable/shareable` are derived structurally from the payloads (10/16); `is_pod` is false (not C ABI).
9. A `variant`'s default value = the first alternative, with the payload initialized by zero value/default rules; locals MUST be explicitly initialized (`V v = V.First;` / `V v = V();`); no uninitialized variant is provided; `{}` is not used for variants (04 S04.1.R03).

---

### 5.4 Construction

### S03.5.R04 Construction
1. With payload: `V.Alt(values...)`; the payload count/type MUST match.
2. Unit alternative: `V.Alt` (no parentheses).
3. A bare alternative is allowed when the target type is known (or is a partial expected variant type with undetermined type parameter holes, S10.4.R01): `V v = Some(3);` / `return None;` / `f(Some(3))` / `Option<int> o = if cond { Some(1) } else { None };`; an unknown or ambiguous target type is a compile error. A variant with a single type parameter is also allowed without a target type if the payload can uniquely determine all type parameters (e.g., bare `Some(x)` infers `Option<payload>`); `Ok`/`Err`/`None` cannot alone determine all type parameters and require an expected type or another source of inference.
4. At construction, the payload is copied/moved per 07/08/13:
   - A copyable payload may be copied;
   - A move-only payload requires `Some(move x)` or a prvalue;
   - A `nocopy nomove` payload cannot be placed in a variant (except through indirection).
5. Target type inference follows 10 (including partially instantiated expected types and inference holes); for a generic variant write `Option<int>.Some(3)` or a bare `Some(3)` with a known target type.
6. Default value: `V()` constructs the zero value of the first alternative (`V{}` is not a legal expression, and `{}` is not used for variants); if the first payload cannot be zero-value-constructed, another alternative MUST be constructed explicitly (or the type provides no default value).
7. A construction failure (payload construction throws an exception) propagates per 14; the variant is not constructed/dropped as incomplete.

---

### 5.5 Match
### S03.5.R05 Patterns
1. `match v { Alt: { ... } Alt(a,b): { ... } ... }`; each arm is an alternative pattern + optional guard + body (05).
2. Payload patterns:
   - `Alt` matches a unit alternative;
   - `Alt(a,b)` binds payload by position (count MUST match; copied by value);
   - `Alt(move a)` moves the binding in `match move v`;
   - `Alt(ref a)` / `Alt(const ref a)` are **scoped payload refs**: allowed in safe code, but only for direct use inside the match arm; the compiler checks the current active alternative/tag on each use, and if it differs from when the binding was established → throws `BorrowConflictException` (`Exception`). Returning/storing/escaping/passing to a function that may return a ref MUST be `unsafe` (`E_VARIANT_PAYLOAD_REF_ESCAPE`); the `unsafe` path does not check, and use after the tag changes is ub.md UB-19;
   - Inside an arm, `const` methods of the scrutinee MAY be called (read-only); non-const methods/structural modifications conflict with payload refs (compile error for the same handle; another alias is caught by the tag check);
   - Nested patterns/`_` inside the payload MAY recurse (per the general patterns in 05).
3. `match move v` consumes the scrutinee and allows move-only payloads to be moved out; ordinary `match v` copies/borrows the payload, subject to payload copyable/ref rules; `match move` MUST NOT use `ref`/`const ref` payload bindings. The scrutinee is evaluated only once; pattern bindings are not re-evaluated.
4. A guard `if cond` is evaluated after pattern matching; failure continues to subsequent arms. The guard and body share the binding lifetime: a binding moved in the guard is unavailable in the body; the scrutinee of `match move` is already consumed before the guard; the guard MUST NOT invalidate bindings through other aliases (per 06 S06.7.R02).
5. Arms match in order; duplicate/unreachable alternatives are not allowed; exhaustiveness requires covering all alternatives or using `else`/`_`.
6. An arm body is a block or a single statement (unified syntax, 05 S05.3.R01): statement form MAY be `void`; expression form requires a single-statement arm to be a value statement, and a block arm's last top-level statement to be a value statement; bindings are valid only within the arm; leaving the arm releases/destroys bindings.
7. `match` is the only way to dispatch on a variant; `switch` is not provided; `is` does not provide general pattern binding on variants (`is` in 09 is for class/interface).
8. `match` constant patterns for enum/int/bool/range, class/interface type patterns, and `null` patterns are in 05; variant patterns cannot be mixed with constant/type patterns on the same scrutinee type.

### S03.5.R06 Exhaustiveness / bindings
1. Enums/variants MUST be exhaustive; `else`/`_` MAY serve as a fallback.
2. A duplicate alternative/`else` followed by more arms is an error; unreachable arms SHOULD be diagnosed.
3. Bindings are by value/move; scoped payload refs have a runtime tag check:
   - Value bindings copy the active payload (copyable); value/move bindings of `match move` move the active payload;
   - `ref`/`const ref` payload bindings are scoped: safe code MAY read/write directly inside the arm; each use performs a tag/version check and throws `BorrowConflictException` on failure; returning/storing/escaping/passing to a ref-returning function requires `unsafe` (`E_VARIANT_PAYLOAD_REF_ESCAPE`); `unsafe` bypasses the check, and use after the tag changes is UB-19;
   - Bindings MUST NOT escape the arm or outlive the variant (per the borrow lifetime rules of 06 S06.7.R02);
   - The borrow is valid during the guard; on guard failure bindings are released per scope and are not moved to subsequent arms;
   - Inside an arm, `const` methods MAY be called safely; non-const methods conflict with payload refs.
4. All arms of a `match` expression MUST have a common type (02 S02.3.R10); in statement form each arm MAY be void (05).
5. Exceptions thrown inside `match` follow 14; already-bound payloads/locals are destroyed per scope.

---

### 5.6 Interactions

- **02/07/08/13**: payload layout, copy/move/drop, const, arrays.
- **09**: variants do not implement interface; `dynamic I` is separate.
- **10**: generic variants, recursive instantiation, copyable/movable/sendable/shareable.
- **04/05**: match expressions/statements, patterns, and evaluation.
- **14**: exceptions in construction/matching; error values of `Result` MAY use variants, but the concrete exception being `throw`n MUST be an immutable class (14).
- **16**: a variant is an ordinary value; sendable/shareable follow the payload; para capture follows 16.
- **17**: variants do not enter the C ABI; the C side uses an explicit `{tag; union}` struct.

---

### 5.7 Open questions

1. Whether `==/!=` for `variant` is auto-generated in 0.1 (currently not; users/libraries use `match`).
2. Full syntax/diagnostics for nested variant patterns (unified with the general patterns in 08).
3. `Option`/`Result` are language built-in variants (the compiler provides the types, layout, `?`, and default-value semantics); helpers are provided by the standard library implicit prelude `std.core.utils` (`spec/lib_spec/option-result-api.md`; the old `std.option`/`std.result` are empty compatibility shells). The alternative order of `Option<T>` is `None`, `Some T` (`None`/tag 0 is the default value; `Some(null)` is forbidden); `Option`'s null niche representation for nullable types follows 14 S14.1.R01.5 / decision 118.
4. API/layout details of variants and `const` (11-const.md/07/08).
5. Full rules for target-type inference/ambiguity diagnostics of `variant` (10).
