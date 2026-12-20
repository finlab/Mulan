# unicodegen — `std.unicode` tables

Generates the binary tables embedded by the `std.unicode` units through the
language `embed(...)` builtin.

- Source database: Unicode 15.0.0 (the UCD exposed by Python 3.12's built-in
  `unicodedata`; both scripts refuse to run against a different version).
- `gen_unicode.py` → `libs/std/unicode/properties.bin` (embedded by
  `libs/std/unicode.mu`): category ranges (`start`, category id) and non-zero
  canonical combining-class ranges (`start`, `end`, ccc), little-endian.
  Category id order is shared with `GeneralCategory` in `libs/std/unicode.mu`
  and `CATEGORIES` in `gen_unicode.py`; keep them in sync.
- `gen_case.py` → `libs/std/unicode/case.bin` (embedded by
  `libs/std/unicode/case.mu`): simple and full case-mapping tables for lower,
  upper, title, and case folding, plus `Cased` and `Case_Ignorable` ranges used
  by the Final_Sigma rule. Full mappings and full case folding come from
  Python's `str.upper/lower/title/casefold` (UnicodeData simple mappings
  overridden by unconditional SpecialCasing entries; locale-tailored
  tr/az/lt entries and Turkic folding are excluded). Simple mappings follow
  the UnicodeData simple-mapping columns; the small differences from deriving
  them from the full mappings are pinned in `gen_case.py` (U+0130 simple
  lower, 27 Greek ypogegrammeni simple upper, 28 CaseFolding status-S simple
  fold entries). `Cased` is `islower/isupper/istitle` per character;
  `Case_Ignorable` is category Mn/Me/Cf/Lm/Sk plus 17 Word_Break
  MidLetter/MidNumLet/Single_Quote characters. The generated tables were
  cross-checked against Unicode 15.0.0 UCD files (`UnicodeData.txt`
  sha256 `806e9aed…376a73`, `SpecialCasing.txt` `78b29c64…d710f494`,
  `CaseFolding.txt` `cdd49e55…4808a56f7`, `DerivedCoreProperties.txt`
  `d367290b…83e05628d`).
- Regenerate with `python tools/unicodegen/gen_unicode.py` /
  `python tools/unicodegen/gen_case.py`; verify the committed files with
  `--check` (prints the SHA-256 digest).
