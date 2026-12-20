# localegen — `std.locale` tables

Generates the binary tables embedded by the `std.locale` units through the
language `embed(...)` builtin.

- Sources: Unicode 15.0.0 `PropList.txt` (for `Soft_Dotted`) and CLDR 42.0
  (`common/uca/allkeys_CLDR.txt`, `common/uca/FractionalUCA_SHORT.txt`, and
  `common/collation/*.xml`), matching Unicode 15.0.0.
- `gen_locale_case.py` → `libs/std/locale/case.bin` (embedded by
  `libs/std/locale.mu`): `Soft_Dotted` inclusive ranges used by the
  Lithuanian `After_Soft_Dotted` rule. Input is
  `tools/localegen/ucd/soft-dotted-15.0.0.txt` (extracted from Unicode 15.0.0
  `PropList.txt`, sha256 `e05c0a28…6540bfd`; format `u32 count` + `(u32 start,
  u32 end)`).
- `gen_locale_collate.py` → `libs/std/locale/collate.bin` (embedded by
  `libs/std/locale/collate.mu`): CLDR 42 root collation table plus compiled
  default locale collation tailorings. Input is the pinned extract
  `tools/localegen/cldr/collation-42.txt` (header records source checksums for
  `allkeys_CLDR.txt`, `FractionalUCA_SHORT.txt`, `PropList.txt`, and each
  locale XML file). The generator implements an offline compiler for CLDR
  tailoring rules: NFD-normalized reset/relation strings, `<` / `<<` / `<<<`
  / `<<<<` / `=` chains, `[before N]` resets, starred/range abbreviations,
  contraction/expansion keys, `/` extension strings, `[import locale]`,
  `[reorder ...]`, `[suppressContractions ...]`, and logical reset positions
  `[last tertiary ignorable]` / `[last secondary ignorable]`. Rational
  insertion weights are mapped deterministically to fixed-point weights
  (scale 16384) relative to the integer CLDR root weights, and reorder
  directives are represented by per-locale primary group remap tables.
- Locale coverage (default collation of CLDR 42): `de`, `fr`, `es`, `pt`,
  `it`, `nl`, `sv`, `fi`, `nb`/`nn`/`no` (Norwegian via `no`), `is`, `pl`,
  `cs`, `sk`, `hu`, `hr`, `sr`, `sr-Latn`, `sl`, `bs`, `tr`, `az`, `lt`, `lv`,
  `et`, `ru`, `uk`, `be`, `bg`, `mk`, `ar`, `fa`, `ur`, `hi`, `bn`, `ta`,
  `te`, `gu`, `kn`, `ml`, `mr`, `pa`, `th`, `vi`, `id`, `ms`, `fil`, `gl`,
  `cy`, `ga`.
  CJK tailored collations (Chinese pinyin/stroke/zhuyin/big5, Japanese
  standard/kana/unihan, Korean) and Danish `[caseFirst upper]` are not in this
  table yet; those locales fall back to the CLDR root order. Alternate
  collation types (for example German `phonebook`) are also not included yet.
- Verification: the Mulan implementation was compared with ICU4J 72.1
  (`Collator`, CLDR 42, tertiary strength, canonical decomposition) on
  hand-written locale vocabularies for 27 languages and on seeded random
  mixed-script/combining-mark strings for every covered locale, in both
  non-ignorable and shifted alternate modes; all comparisons matched. The
  `std_locale_collate` regression test covers representative orderings for
  European, Turkic/Baltic, Cyrillic, Arabic/Persian/Urdu, Indic, Thai, and
  reordered-script locales.
- Regenerate with `python tools/localegen/gen_locale_case.py` /
  `python tools/localegen/gen_locale_collate.py`; verify the committed files
  with `--check` (prints the SHA-256 digest).
