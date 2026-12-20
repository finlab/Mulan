# unicodegen — `std.unicode` property tables

Generates `libs/std/unicode/properties.bin`, embedded by `libs/std/unicode.mu`
through the language `embed(...)` builtin.

- Source database: Unicode 15.0.0 (the UCD exposed by Python 3.12's built-in
  `unicodedata`; the script refuses to run against a different version).
- Output: category ranges (`start`, category id) and non-zero canonical
  combining-class ranges (`start`, `end`, ccc), little-endian.
- Category id order is shared with `GeneralCategory` in `libs/std/unicode.mu`
  and `CATEGORIES` in `gen_unicode.py`; keep them in sync.
- Regenerate with `python tools/unicodegen/gen_unicode.py`; verify the
  committed file with `--check` (prints the SHA-256 digest).
