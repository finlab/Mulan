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
- `gen_normalize.py` → `libs/std/unicode/normalize.bin` (embedded by
  `libs/std/unicode/normalize.mu`): fully recursive canonical (NFD) and
  compatibility (NFKD) decomposition tables (Hangul syllables are algorithmic
  and excluded), canonical composition pairs `(starter, second) -> composite`
  derived from two-code-point canonical decompositions that `NFC(a + b)` maps
  back to the composite (so Full_Composition_Exclusion entries are omitted),
  and Quick_Check No/Maybe ranges for NFC/NFD/NFKC/NFKD. No is
  `not is_normalized(form, chr(cp))`; Maybe (NFC/NFKC) is the composition
  second-element set plus the Hangul V/T jamo ranges. Tables were cross-checked
  against Unicode 15.0.0 `DerivedNormalizationProps.txt` (sha256
  `d5687a48…12a29`), and the Mulan implementation was verified against all
  19,069 unique rows of `NormalizationTest.txt` (sha256 `fb9ac8cc…d57f326`).
- `gen_segment.py` → `libs/std/unicode/segment.bin` (embedded by
  `libs/std/unicode/segment.mu`): Grapheme_Cluster_Break, Word_Break, and
  Sentence_Break range tables plus `Extended_Pictographic` ranges for UAX #29
  segmentation. Python's built-in `unicodedata` does not expose break properties,
  so the generator reads the compact pinned extract
  `tools/unicodegen/ucd/segmentation-15.0.0.txt` (ranges from Unicode 15.0.0
  `GraphemeBreakProperty.txt`, `WordBreakProperty.txt`,
  `SentenceBreakProperty.txt`, and `emoji-data.txt`; source SHA-256 checksums
  are recorded in that file's header). The Mulan implementation was verified
  against all rows of Unicode 15.0.0 `GraphemeBreakTest.txt` (602),
  `WordBreakTest.txt` (1,823), and `SentenceBreakTest.txt` (502).
- `gen_line_break.py` → `libs/std/unicode/line_break.bin` (embedded by
  `libs/std/unicode/line_break.mu`): resolved Line_Break property ranges with
  LB1 applied (`AI`/`SG`/`XX` -> `AL`, `SA` -> `CM` for `Mn`/`Mc` else `AL`,
  `CJ` -> `NS`), plus flag bits for `Extended_Pictographic & Cn` (LB30b) and
  `East_Asian_Width` F/W/H on `OP`/`CP` (LB30). Input is the compact pinned
  extract `tools/unicodegen/ucd/linebreak-15.0.0.txt` (from Unicode 15.0.0
  `LineBreak.txt`, checksum in its header); General_Category and
  East_Asian_Width come from Python's UCD 15.0.0 database; Extended_Pictographic
  comes from the pinned segmentation extract. The implementation uses the UAX
  #14 Example 7 regular-expression number tailoring (the one used by the official
  `LineBreakTest.txt`) and passed all 7,654 test rows.
- `gen_bidi.py` → `libs/std/unicode/bidi.bin` (embedded by
  `libs/std/unicode/bidi.mu`): Bidi_Class ranges, paired-bracket mappings with
  canonical-equivalence keys, and Bidi_Mirroring_Glyph pairs. Input is the
  compact pinned extract `tools/unicodegen/ucd/bidi-15.0.0.txt` (resolved
  Bidi_Class ranges from Unicode 15.0.0 `DerivedBidiClass.txt` including
  `@missing` defaults, plus `BidiBrackets.txt` and `BidiMirroring.txt`; source
  checksums in its header). The implementation passed all 91,707 rows of
  `BidiCharacterTest.txt` and all 490,846 rows (770,241 direction checks) of
  `BidiTest.txt` (classes mapped to non-bracket representative code points).
- `gen_collate.py` → `libs/std/unicode/collate.bin` (embedded by
  `libs/std/unicode/collate.mu`): DUCET single-code-point entries, 2/3-code-point
  contraction entries, a collation-element pool (primary plus packed
  secondary/tertiary/variable weights), Siniform implicit-weight assigned ranges
  from the `@implicitweights` directives (unassigned code points excluded using
  Python's UCD 15.0.0 general category), and core/other Han Unified_Ideograph
  ranges from `PropList.txt`. Input is the pinned extract
  `tools/unicodegen/ucd/collate-15.0.0.txt` (Unicode 15.0.0
  `allkeys-15.0.0.txt` entries/directives and `PropList.txt` ranges; source
  SHA-256 checksums in its header). The implementation passed all 180,079 valid
  rows (30 surrogate rows filtered) of `CollationTest_NON_IGNORABLE.txt` and all
  196,413 valid rows of `CollationTest_SHIFTED.txt` at identical strength.
- Regenerate with `python tools/unicodegen/gen_unicode.py` /
  `python tools/unicodegen/gen_case.py` /
  `python tools/unicodegen/gen_normalize.py` /
  `python tools/unicodegen/gen_segment.py` /
  `python tools/unicodegen/gen_line_break.py` /
  `python tools/unicodegen/gen_bidi.py` /
  `python tools/unicodegen/gen_collate.py`; verify the committed files with
  `--check` (prints the SHA-256 digest).
