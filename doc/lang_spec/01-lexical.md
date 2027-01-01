# 01 Lexical

Status: draft  
Depends: 00 Scope  
Normative: MUST / MUST NOT / SHOULD / SHOULD NOT / MAY
Rule IDs: S01.1.R01 ...  

> This chapter defines the lexical/syntactic boundaries of source files, tokens, keywords, literals, escapes, and f-strings.
> String format specifiers (such as `>10` in `{x:>10}`) belong to `std.fmt` and are not expanded in this chapter.

---

## 1. Scope

This chapter specifies:

- Source file encoding, line endings, BOM;
- Comments and whitespace;
- Identifiers;
- Keywords and reserved identifiers;
- Integer literals;
- Floating-point literals;
- Character/byte literals;
- Ordinary strings, C strings, byte strings, block strings, raw strings, f-strings;
- Escape sequences;
- Overall classification of tokens.

This chapter does not specify:

- Expression/statement grammar (04/05);
- `String` type layout (02/StdLibSPEC);
- Format specifier grammar (`std.fmt`);
- Semantics of `#if` (18);
- Layout, copying, and mutability of `byte[]` / `const byte[]` (02/04).

---

## 2. Source files

### S01.2.R01 Encoding and extension

1. Source files MUST be UTF-8.
2. The source file extension is `.mu`.
3. A **single UTF-8 BOM** at the start of a source file SHOULD be ignored; a BOM anywhere else is an error.

### S01.2.R02 Line endings

1. The following newline sequences are recognized as line endings: `LF`, `CRLF`, `CR`.
2. The lexical phase normalizes line endings to `LF`; newlines in string values also use `LF`.
3. `U+0000` (NUL) in raw source bytes is an error; NUL in strings can only be produced through escapes.

### S01.2.R03 Identifiers

1. Identifiers MUST match `[A-Za-z_][A-Za-z0-9_]*`.
2. 0.1 does not allow non-ASCII identifiers.
3. Identifiers are case-sensitive.

### S01.2.R04 Comments

1. `//` starts a line comment that extends to the line ending.
2. `/* ... */` is a block comment and **may nest**.
3. An unterminated block comment is an error.
4. Comments produce no tokens; newlines inside comments still count toward line numbering.

### S01.2.R05 Whitespace

1. Spaces, tabs, newlines, and comments serve as separators between tokens.
2. Whitespace has no semantics; indentation has no syntactic meaning.

---

## 3. Key words and reserved identifiers

> Status: **tentative**. The keyword table is shared with the feature chapters; until 02–14 are frozen, hard keywords MUST NOT be added on one's own.
> In principle, 0.1 does not adopt contextual keywords; exceptions: `with` is a connective only in `extend` declarations, `type` only at the start of a unit top-level alias declaration, `sealed`/`open` only in interface modifier position, `align` only in the `align(N)` type layout modifier position and immediately followed by `(`, `promote` only at the start of a struct/class member declaration, `all` only in `promote all`, `lock` only in statement position in a shared class instance method body and followed by `{`, `nocopy`/`nomove` only before a struct declaration; in other positions they are ordinary identifiers. This item still awaits final confirmation.

### S01.3.R01 Core hard keywords (tentative working set)

> This is not a frozen list. Keywords will be finalized based on the actual content of 02–14; this table only records the words needed by the current draft. Subsequent chapters may propose additions or removals, but they MUST update this chapter and assess migration.

```text
unit use public private internal export const static builtin auto noexcept virtual final override
struct class shared interface enum variant extern new weak packed union extend implicit lambda
if else while for in match break continue return try catch throw
true false null as is this Self
void bool byte char short ushort int uint long ulong float double usize isize
and or not
ref move para unsafe
```

Notes:

- `dynamic` is no longer a keyword and may be used as an ordinary identifier; an interface value type is written directly as the interface name (see 09);
- `ref` / `move` are tentative keywords in 0.1; see 07/05 for semantics;
- `para` is a tentative concurrency keyword; see 16 for semantics;
- `shared` is a class declaration modifier (`shared class C { ... }`); see 08 for semantics; it is not used for struct/interface/enum/union, and `shared I` is not provided;
- `lock` is a contextual keyword: it applies only in statement position in a shared class instance method body and when followed by `{` (`lock { ... }`); member names such as `m.lock()` and `Mutex::lock` remain ordinary identifiers; see 08/16 for semantics;
- `nocopy` / `nomove` are contextual keywords: they apply only before a struct declaration (after optional visibility, before layout modifiers) (`nocopy struct S`, `nomove struct S`, `nocopy nomove struct S`); in other positions they are ordinary identifiers; see 07 S07.2.R05 for semantics;
- `try`/`catch`/`throw` are exception control keywords, and `noexcept` is an exception specification/declaration modifier; `finally` is not provided; see 14 for semantics;
- `delegate` is a contextual keyword in type position (`delegate (...) => ...`); in other positions it may be used as an ordinary identifier; it is a function-value type name, not a lambda expression prefix; see 06 for semantics;
- `lambda` is a hard keyword; all lambda expressions start with `lambda` (`lambda (params) => ...`, `lambda [captures](params) => ...`); see 06 S06.4.R03, 00 decision 113;
- `implicit` is a hard keyword, used only for single-parameter conversion constructor declarations of struct/class (`implicit T(S s)` / `implicit T(const ref S s)`); see 07 S07.2.R08, 00 decisions 111/150;
- `step` is a contextual keyword only after a `for-in` range; in other positions it is an ordinary identifier; see 05 for semantics;
- `auto` is used for local type inference (`auto a = f();`); see the declaration chapter for rules;
- `this` is the implicit receiver; `Self` is the implementing type inside an interface (09);
- `static` is used for struct/class member method declarations (06 S06.2.R04) and interface static method/operator declarations (09 S09.3.R02.10); it is not a static data member, and companion objects are not provided; it is not allowed inside `extend` blocks;
- `is` is a dynamic type test (09); `extend` is an extension declaration (12-extension.md);
- `with` is a contextual keyword only in `extend ... with ...`; in other positions it is an ordinary identifier;
- `type` is a contextual keyword only at the start of a unit top-level alias declaration; in other positions it is an ordinary identifier;
- `align` is a contextual keyword only in the `align(N)` type layout modifier position (followed by `(`, and the type declaration is struct/union); in all other positions it is an ordinary identifier (`alignof` is a separate builtin);
- `sealed` / `open` are contextual keywords: they are used only in interface declarations; in other positions they are ordinary identifiers;
- `promote` is a contextual keyword: it applies only at the start of a struct/class member declaration (optionally preceded by `unsafe`, i.e. `unsafe promote *p`); `all` is a contextual keyword only in `promote all`, and `promote all;` (where the field name is `all`) is distinguished as two tokens; in all other positions they are ordinary identifiers; see 03 S03.2.R03 for semantics and syntax;
- `virtual`/`override`/`final` are used only for interface methods (09); classes do not provide `protected`/`virtual`/`override`/`super`/`abstract`/`final` modifiers;
- `Box` / `Rc` / `Weak` / `Result` / `Option` / `String` are library type names, not keywords.

### S01.3.R02 Builtin identifiers (tentative)

The following names MUST NOT be shadowed by user declarations; they may be builtin function/operator names rather than hard keywords:

```text
sizeof alignof offsetof typeof length Elements type_info
copyable movable nothrow_moveable nothrow_default nothrow_assignable
has_default is_pod packed_safe union_member_safe is_value is_reference is_class is_const
sendable shareable const_shareable
```

The latter group consists of compile-time predicates (10 S10.6.R03), used only in constraints, `#if`, and `std.comptime`; they are not keywords. `Elements` is the compiler-builtin read-only list view type name (02 S02.2.R10), `type_info` is the built-in read-only type information value type name (04 S04.6.R05), and `typeof` is a built-in primary expression; users MUST NOT declare a shadowing declaration.

`alloc` / `realloc` / `free` are no longer global builtin identifiers: Mulan allocator primitives are provided by `std.mem` as `mu_alloc` / `mu_realloc` / `mu_free` / `alloc_aligned` / `free_aligned`, and require `use std.mem;`; they are isolated from `cstd`'s `malloc` / `realloc` / `free` (13/18). A `builtin` declaration does not imply unsafe; safety requirements are annotated per declaration/function.

### S01.3.R03 Explicitly not 0.1 keywords

```text
switch del len finally uninit
thread async await spawn
```

These words are not 0.1 keywords; when they appear in older code, the compiler MAY emit migration diagnostics, but MUST NOT treat them as language features.

`where` is likewise not a 0.1 keyword and remains reserved for a future extension; it **cannot be used as an identifier** (in any position). `typeof` is a built-in primary expression (04 S04.6.R05) and likewise **cannot be used as an identifier**; using them in identifier position is a compile error.

### S01.3.R04 Frozen contextual keywords

`align` is no longer a pending keyword: it is frozen as a **contextual keyword**, and applies only in the type layout modifier position `align(N) struct/union` (02 S02.6); in other positions it remains an ordinary identifier. `packed` remains a hard keyword.

1. Changes to the keyword table/contextual rules MUST update this chapter and record migration impact;
2. `alignof` is a separate builtin and is unrelated to `align`.

### S01.3.R05 String prefixes

`c`, `r`, `f`, and `b` are not ordinary identifier prefixes; only when they are **immediately adjacent** to the quotes of a string literal do they act as string literal prefixes:

```text
c"..."   c"""..."""
r"..."   r"""..."""
f"..."   f"""..."""
b"..."   b"""..."""
```

- Combined prefixes are not allowed (such as `fc`, `rf`, `cr`, `br`, `rb`);
- The `r#` / `b#` forms are not provided;
- `#` at the start of a line is used for compile-time directives (`#if`); see 18;
- A `b` string has type `const byte[]`; `c` has type `const char*`; `r`/`f`/ordinary/block strings have type `String`.

---

## 4. Integer literals

### S01.4.R01 Forms

1. Decimal, `0x`/`0X` hexadecimal, and `0b`/`0B` binary are supported.
2. Octal is not supported; `0o` is not a valid prefix.
3. A decimal literal MUST NOT start with `0` followed by a digit (`012` is an error, avoiding C octal ambiguity); a lone `0` is valid.
4. `_` MAY appear between two digits, but MUST NOT appear at the beginning, at the end, after a base prefix, or consecutively.
5. A minus sign is not part of a literal; `-` is a unary operator.

### S01.4.R02 C-style suffixes

1. Suffixes are case-insensitive and MUST use C style:
   - `u` / `U` → `uint`
   - `l` / `L` → `long`
   - `ul` / `uL` / `Ul` / `UL` / `lu` / `lU` / `Lu` / `LU` → `ulong`
2. Suffixes such as `ll`, `ull`, `i32`, and `u64` are not provided.
3. Literals with suffixes do not participate in contextual type adaptation; their type is fixed by the suffix.
4. The range of a suffixed value MUST fit the corresponding type; exceeding the range is a compile error.

### S01.4.R03 Types of unsuffixed literals

1. An unsuffixed integer literal preferentially adapts to the expected integer type if and only if the value is representable;
2. Otherwise, if the value is in the `int` range, it is `int`;
3. Otherwise, if the value is in the `long` range, it is `long`;
4. The upper bound of a literal is `2^63-1`; larger unsigned values MUST be written with `ul`;
5. `-9223372036854775808` (the minimum `long` value) MAY be written as the magnitude `2^63` directly after unary `-`; a standalone `2^63` is an error.

### S01.4.R04 Examples

```mu
0
42
1_000_000
0xFF
0b1010_0111
42u
42L
42ul
0xFFFF_FFFFul
```

---

## 5. Floating-point literals

### S01.5.R01 Forms

1. A floating-point literal MUST be one of the following:
   - `decimal digits . decimal digits [exponent]`
   - `decimal digits exponent`
2. Exponent form: `e`/`E`, optional `+`/`-`, followed by decimal digits.
3. Both sides of the decimal point must have digits: `.5` and `1.` are not valid floating-point literals.
4. `_` between digits is supported; the rules are the same as for integer literals.
5. Hexadecimal floating-point literals and NaN/Inf literals are not supported.

### S01.5.R02 Types and suffixes

1. An unsuffixed floating-point literal defaults to `double`;
2. The suffix `f` / `F` denotes `float`;
3. The `d` / `D` suffixes are not provided;
4. A floating-point literal may adapt to the expected floating-point type (`float`/`double`), but MUST NOT adapt implicitly to an integer type.

### S01.5.R03 Examples

```mu
1.0
1.5e3
1.5e-3
2.0f
1e9
```

---

## 6. Character and byte literals

### S01.6.R01 Forms

1. A character literal is written `'...'`, and its content MUST be exactly one character value or one escape.
2. An empty literal `''`, a multi-character literal `'ab'`, and a raw newline are all errors.
3. `'\xNN'` has exactly two hexadecimal digits and represents one byte value.
4. `'\u{...}'` in this literal accepts only `U+0000..U+00FF` and represents the bit pattern of one byte; a larger code point is an error, with a hint to use a `String` literal.
5. Non-ASCII raw characters (UTF-8 multibyte characters in the source file) MUST NOT appear in character literals; `'中'` is an error.
6. Character literals are not Unicode scalar literals; use `String` for Unicode text.

### S01.6.R02 Types of character literals

1. `char` matches C: **signed 8-bit**; `byte` is unsigned 8-bit.
2. The type of a character literal is `char`; its value is the bit pattern of a single byte (`'\xE4'` → `char` value -28).
3. Multibyte "character" literals are not provided; use string literals when a string is needed.
4. `'\0'` represents the NUL byte and is a valid character literal.

### S01.6.R03 Examples

```mu
'a'
'\n'
'\''
'\\'
'\x41'
'\u{00E4}'   // single-byte bit pattern 0xE4; char value is -28
// '\u{4E2D}' is an error: char is 8-bit; use String for Unicode text
```

---

## 7. String literals

### S01.7.R01 Types of string literals

1. Ordinary strings, block strings, raw strings, and f-strings have type `String` (the standard-library immutable UTF-8 value type; see StdLibSPEC for layout/API).
2. `c"..."` / `c"""..."""` have type `const char*`: a C string pointing to a NUL-terminated read-only byte sequence; usable in `extern`/C ABI. The literal is read-only and may be implicitly passed with low-level const to `const char*`, but MUST NOT be implicitly converted to `char*` (removing const requires an explicit `as`, see 02 S02.4 / 11 S11.6).
3. `b"..."` / `b"""..."""` have type `const byte[]` (a read-only byte sequence; see the array semantics in 02/04 for concrete representation/ownership).
4. No implicit `String → const char*` conversion is provided; for C interoperability, write `c"..."` or `.cstr()`.
5. No implicit `const char* → String` conversion is provided; when a `String` is needed, use a string literal or explicit construction.
6. No implicit conversion between `b"..."` and `String` / `const char*` is provided.
7. In constant expressions / `#if`, ordinary/raw/block `String` literals also denote a **string literal constant** (02 S02.5.R09): a UTF-8 byte sequence, not a runtime `String` object; it is materialized as a `String` only when used at runtime.

### S01.7.R02 String literal forms

| Form | Type | Multiline | Escapes | Interpolation |
|---|---|---|---|---|
| `"..."` | `String` | No | Yes | No |
| `"""..."""` | `String` | Yes | Yes | No |
| `c"..."` | `const char*` | No | Yes | No |
| `c"""..."""` | `const char*` | Yes | Yes | No |
| `b"..."` | `const byte[]` | No | Yes | No |
| `b"""..."""` | `const byte[]` | Yes | Yes | No |
| `r"..."` | `String` | No | No | No |
| `r"""..."""` | `String` | Yes | No | No |
| `f"..."` | `String` | No | Yes | Yes |
| `f"""..."""` | `String` | Yes | Yes | Yes |

### S01.7.R03 Ordinary single-line strings

1. `"..."` MUST NOT contain a raw newline.
2. See S01.8 for escape rules.
3. The string value MUST be valid UTF-8.

### S01.7.R04 Block strings `"""..."""`

1. Block strings allow raw newlines.
2. The terminator is a run of `"""`; a single `"` and `""` may appear in the content.
3. Backslash escapes still apply; use escaped quotes when the content needs to contain `"""`.
4. Following the Python convention: a newline immediately following the opening `"""` **is part of the string content** and is not stripped automatically.
5. No automatic dedent/indentation stripping is performed; use a library function when dedent is needed.
6. Newlines in block string content are `LF` in the current specification (source newlines are already normalized).

### S01.7.R05 Raw strings

1. In `r"..."` / `r"""..."""`, backslashes are ordinary characters and are not processed as escapes.
2. Raw strings MUST still be valid UTF-8 and remain subject to line ending normalization in S01.2.R02.
3. Raw block strings follow the block string rules of S01.7.R04 (including the Python newline convention and terminator), but cannot contain `"""` as content (there is no `r#` escape hatch).
4. Raw strings do not provide interpolation.

### S01.7.R06 C strings `c"..."` / `c"""..."""`

1. `c` strings have type `const char*` and are NUL-terminated; they point to a read-only byte sequence and cannot be implicitly converted to `char*` or written to.
2. `c` strings **MUST NOT** contain NUL (source NUL, `\0`, `\x00`, `\u{0}` are all errors).
3. `c` strings may contain arbitrary non-NUL bytes; `\xNN` may produce non-UTF-8 bytes.
4. `c` strings do not provide interpolation; when formatting is needed before converting to a C string, use a `std.fmt` result followed by `.cstr()`.
5. `c"""..."""` follows the block string rules, but NUL is still forbidden.

### S01.7.R07 NUL and UTF-8 in String

1. `String` is length-based and does not rely on NUL; `\0` / `\u{0}` may produce embedded NUL.
2. The final value of a `String` literal MUST be valid UTF-8.
3. Therefore, `\xNN` is allowed in `String`/`f"..."`/non-raw block strings only when `NN <= 0x7F`; non-ASCII characters MUST use `\u{...}` or UTF-8 characters in the source file.
4. `c` strings are not subject to rule 3, but are subject to the NUL restriction in rule 2.

### S01.7.R08 Adjacent string literals

1. 0.1 does **not** provide C-style adjacent string literal concatenation.
2. When concatenation is needed, use explicit operations from `std.fmt`/`std.string`.

### S01.7.R09 Byte strings `b"..."` / `b"""..."""`

1. `b` strings have type `const byte[]`: a read-only byte sequence; the concrete backing/ownership/lifetime is defined by the array semantics in 02/04.
2. `b` strings **are not NUL-terminated**; NUL is just an ordinary byte. Use `c"..."` for a NUL-terminated C string.
3. **An empty b literal is meaningless**: `b""` (and the equivalent empty block `b""""""`) is a compile error; for an empty byte sequence, use an empty array value/`[]` or the corresponding library API.
4. 2026-11-22 decision: `T[]` is a fixed-layout base RC block, with no static sentinel or extra checks introduced; therefore, `b` literals are represented by an **ordinary RC block** (option B), and each evaluation creates a new `const byte[]` backing.
5. `b` strings process escapes per S01.8; `\xNN` may produce any byte; `\0` may produce a NUL byte.
6. `\u{...}` in a `b` string is encoded as UTF-8 bytes.
7. `b` strings are not required to be valid UTF-8; raw source text is UTF-8 bytes, and escapes may produce arbitrary bytes.
8. `b"""..."""` follows the block string rules of S01.7.R04 (Python newline convention, terminator, no dedent).
9. `b` strings do not provide interpolation; combined prefixes `br"..."` / `rb"..."` are not provided.
10. Copying/lifetime/whether a mutable view is allowed for `const byte[]` follow the array rules in 02/04; `b` literals themselves MUST NOT be written to.

Examples:

```mu
b"\x00\x01\xFF"
b"GET / HTTP/1.1\r\n"
b"""
raw bytes
"""
```

---

## 8. Escape sequences

### S01.8.R01 General escapes

| Escape | Meaning |
|---|---|
| `\\` | backslash |
| `\"` | double quote |
| `\'` | single quote |
| `\n` | LF |
| `\r` | CR |
| `\t` | TAB |
| `\0` | NUL |
### S01.8.R02 Byte escape `\xNN`

1. Exactly two hexadecimal digits; case-insensitive.
2. In `c` strings, any non-NUL byte is allowed.
3. In `b` strings, any byte is allowed (including NUL).
4. In `String` / `f"..."` / non-raw block strings, only `NN <= 0x7F` is allowed; larger values MUST use `\u{...}` or source UTF-8.
5. In character literals, represents a byte value; `char` is a signed 8-bit value consistent with C, and all byte bit patterns are representable (the value may be negative).

### S01.8.R03 Unicode escape `\u{...}`

1. Form: `\u{` + 1–6 hexadecimal digits + `}`.
2. The value MUST be a valid Unicode scalar: `0..=0x10FFFF`, excluding surrogates `0xD800..=0xDFFF`.
3. In `String` / `f"..."` / `b"..."` / `c"..."`, it is encoded as UTF-8 bytes.
4. In `c` strings, the encoded result MUST NOT contain NUL; `\u{0}` is an error.
5. `\u{0}` is allowed in `String` and `b` strings (produces NUL).
6. In character literals, the `char` type is required to represent the scalar; per S01.6, `char` is 8-bit consistent with C, so only values representable as a single byte are accepted.

### S01.8.R04 Other rules

1. An unknown escape is a compile error.
2. A backslash followed by end of line (line continuation) is not a legal escape; use block strings for multiline text.
3. Escapes have no effect in raw strings.

---

## 9. Formatted string literals (f-string)

### S01.9.R01 Form and type

1. The type of `f"..."` / `f"""..."""` is `String`.
2. `f"""..."""` follows the block string rules of S01.7.R04 (Python newline convention, terminator, no dedent), and additionally supports interpolation.
3. f-strings still process escapes per S01.8; `{{` / `}}` represent literal braces.
4. Combined prefixes such as `fc"..."`, `rf"..."`, `fr"..."` are not allowed; use `f"...".cstr()` when a C string is needed.

### S01.9.R02 Interpolation syntax

1. `{expr}` inserts the formatted result of an **ordinary expression**.
2. In `{expr:spec}`, `spec` is the format specifier; its syntax is defined by `std.fmt` and is not expanded in 01.
3. Interpolation expressions are parsed by the normal expression grammar; an interpolation ends at a `}` at **brace depth 0**.
4. Interpolation expressions MUST NOT contain:
   - `new` / heap allocation;
   - **construction expressions** such as struct/class/variant/array (if a call resolves to a type construction, it is also rejected at compile time);
   - `match` expressions;
   - block-form `if` expressions (and their branch blocks);
   - lambda / delegate / anonymous functions;
   - `?` early return or other control-flow special forms.
5. Function calls, field access, subscripting, arithmetic/comparison/logical/bitwise operations, literals, and parentheses are all allowed.
6. `if` expressions are not allowed in interpolations; when a conditional value is needed, first bind a local variable in ordinary code (the old infix conditional expression has been removed).
7. Format specifiers MUST NOT nest `{...}` (0.1 limitation).
8. An unmatched `{` / `}` is a compile error, unless written as `{{` / `}}`.

### S01.9.R03 Compile-time checks and runtime semantics

1. f-strings MUST be parsed/checked at compile time; their formatting call semantics are defined by the formatting contract of `std.fmt` / `std.core.fmt.IFormattable` (lib_spec `format-api.md`).
2. The raw text of an f-string MUST NOT be parsed as a runtime format string.
3. The formatting behavior of interpolated values is determined by the formatting contract of `std.fmt`: built-in types take a built-in fast path; custom types MUST satisfy `IFormattable` (implement the public `String to_string() const` member and declare conformance), otherwise it is a compile error; for custom types, 0.1 accepts only the generic fill/align/width specifiers.
4. f-string errors (unclosed, invalid expression, invalid format specifier) MUST be reported at compile time.

### S01.9.R04 Examples

```mu
String s = f"x={x}, y={y}";
String t = f"""
name: {name}
score: {score}
""";
String u = f"{{literal}} {value}";
```

---

## 10. Boolean and null literals

### S01.10.R01 Boolean and null literals

1. `true` / `false` are `bool` literals.
2. `null` is the empty pointer/nullable reference literal; its assignable targets are defined by 02/04.
3. `null` is not the integer `0`.

---

## 11. Token categories and EBNF

> The full grammar is in `appendix/grammar.ebnf`. This chapter specifies only the lexical layer.

1. Token categories: identifier, keyword, integer, float, char, string, f-string, punctuation, directive-start, EOF.
2. `#` can start a compile-time directive only at the start of a line (the first non-whitespace character); see 18 for details.
3. No whitespace is allowed between the string prefix `c`/`r`/`f`/`b` and the quote.

---

## 12. Diagnostics

A compile error MUST be reported, with a location, for the following cases:

- Invalid UTF-8 / misplaced BOM;
- Unclosed block comment;
- Illegal identifier character;
- Illegal number/suffix/underscore;
- Empty/multi-character literal;
- Unknown escape;
- Illegal `\x`/`\u{}`;
- Unclosed string/block string/f-string;
- NUL in a `c` string;
- Invalid UTF-8 or non-ASCII `\xNN` in `String`;
- Unsupported raw `r#` form (SHOULD suggest using `r"""`).

---

## 13. Open questions

1. The type of `b"..."` is `const byte[]` (`b[]` is a typo); the 2026-11-22 decision is to use an ordinary RC block (option B) without introducing a static sentinel; the empty `b""` literal is a compile error (S01.7.R09.3); allocation failure/copy lifetime follow 02/13.
2. `c"""..."""` is retained (confirmed 2026-11-22); follow-up only needs to confirm the documentation example for C multiline strings.
3. Block strings follow the Python convention: the newline after the opening `"""` is part of the content; confirmed, no longer an open question.
4. `\u{...}` is allowed in `c` strings (except NUL); confirmed.
5. f-string interpolation is limited to ordinary expressions, forbidding `new`, construction expressions, `match`, lambda/delegate, `?`, and other special forms; the precise grammar is verified by 04.
6. Is `#` always an error anywhere other than the start of a line? It is currently treated as "ordinary punctuation/illegal character"; the specifics are defined by 18.
7. The keyword table still awaits freezing by 02–14; the final status of `move`/`para`/`ref` needs confirmation.
8. `align` has been frozen as a contextual keyword (02 S02.6), and `packed` is a hard keyword; `uninit` has been removed from 0.1 (uninitialized storage goes through `std.mem`); `Self` / `this` / `is` / `extend` are confirmed (see 09 / 12-extension.md), and `type` is a contextual keyword for top-level type alias declarations; `unsafe` is listed as a 0.1 keyword, and the specific region semantics are in 17-ffi-abi.
9. Whether source UTF-8 non-ASCII characters are allowed in string literals: allowed in `String`/`b`; allowed in `c` (as bytes); not allowed in `char` (C 8-bit). This item is implemented per the current decision, but the `const byte[]` semantics need confirmation in 02.
10. Adjacent string literal concatenation is currently forbidden; if Python/C-style concatenation is desired later, a separate decision is needed.
11. The final status of `with` / `type` as contextual keywords, and keeping `copyable` / `has_default` / `is_pod` / `is_value` / `is_reference` / `is_class` as builtins without promoting them to keywords.
12. `appendix/grammar.ebnf` has been updated with draft EBNF for declarations/expressions/statements/patterns/directives; still awaiting review: the preprocessing boundary of `#if` branch selection, the lint binding of `unsafe fn`/`SAFETY` comments, the final set of contextual keywords, and disambiguation of `new`/construction/generic arguments.

---

## 14. Rationale (informative)

- **C-style integer suffixes**: consistent with existing Mulan/C user habits; avoids introducing multiple suffix systems.
- **No octal**: eliminates the C `012` ambiguity.
- **`"..."` = String, `c"..."` = const char*, `b"..."` = const byte[]**: the application layer gets value semantics/UTF-8/length; the C ABI keeps zero cost through explicit `c` literals; read-only binary data uses `b`. `b` uses an ordinary RC block, allocated on each evaluation; in hot paths, data should be placed in constants/globals or `c` literals.
- **Block strings `"""`, not `r#`**: avoids visual/lexical confusion with line-start `#if`; `"""` is closer to common multiline string notation.
- **Python-style newlines**: the newline after the opening `"""` is retained, with no automatic dedent; keeps behavior predictable and portable.
- **Raw uses `r"..."` / `r"""..."""`**: no `#` prefix is introduced.
- **`char` is consistent with C**: signed 8-bit, character literals are single-byte; Unicode text uses `String`.
- **f-strings lower to formatting calls**: type-safe, no runtime format string parsing; interpolation is limited to ordinary expressions, avoiding special forms like `new`/construction/`match` that would harm readability and implementation.
- **No adjacent literal concatenation**: reduces implicit behavior; concatenation is done explicitly by the library.
