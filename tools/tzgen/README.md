# tzgen — `std.datetime.tz` embedded tzdata table

Offline generator for the `MTZ1` table embedded by
`libs/std/datetime/tz/data.mu` (`std.datetime.tz.data`), as specified in
`Mulan-Agents:spec/lib_spec/timezone-api.md` §3 (format) and §4 (generator).

- `gen_tzdata.py` → `libs/std/datetime/tz/tzdata.bin`
- `tzdata2026b/` — vendored IANA tzdata 2026b source files + `SHA256SUMS`
- `cldr/windowsZones.xml` — vendored CLDR 42 Windows→IANA mapping + `SHA256SUMS`

## Data sources

| Input | Version | Source | SHA-256 |
|---|---|---|---|
| IANA tzdata | 2026b | `https://data.iana.org/time-zones/releases/tzdata2026b.tar.gz` | tarball `114543d9f19a6bfeb5bca43686aea173d38755a3db1f2eec112647ae92c6f544` |
| `tzdata2026b/SHA256SUMS` | — | manifest of the 14 vendored files | `a213423aa879744fb918a0e181de62ea92f0a8d08b53909bd5456bff9b19f747` |
| CLDR `windowsZones.xml` | 42 | `https://raw.githubusercontent.com/unicode-org/cldr/release-42/common/supplemental/windowsZones.xml` | `75fb0a4041124dfe487a39f5e30bd5adb90ed1040b047980db4593722c1d8ee1` |
| `cldr/SHA256SUMS` | — | manifest of the vendored CLDR file | `a65d2fb34c0e5f3f7fbf74d7dbb7401eb8cc20292d139b03f9d257135a3b21a1` |

Vendored tzdata files (extracted unchanged from the tarball above):
`africa`, `antarctica`, `asia`, `australasia`, `backward`, `etcetera`, `europe`,
`factory`, `northamerica`, `southamerica`, `zone.tab`, `zone1970.tab`,
`version`, `LICENSE`. `NEWS`, `Makefile`, `backzone`, `leapseconds`,
`zishrink.awk`, `theory.html` and the other non-zone files of the tarball are
deliberately not vendored. Per-file hashes:

```
c19940072a9e79d57ad844fc9f676f2067e5fada6708f3bf9a1cd4de34c8eeb7  africa
e410ad71c9450828c592d21419301d41ac79ce50159fd0ac2d6c5031cb6bdfe6  antarctica
cd12fe2bd64a02d808fd34abb92f08f19e5da20133a1c6c347d11171c00d9e1c  asia
e60bee81387d105dc2a31eef7defd0d0061322abd65c7a21c3bbcbb96e7c2d6b  australasia
d2f4c8953f204982ddf4dc0c2debf41b2464de376dad7d546d0fc70f889fa706  backward
7281f095b42c13c4ae36b8bcba884e81dbb38127221fc1d9805c4dbf852487db  etcetera
b9c98254bed0773de5b523837cf996f3e88c93258d9c458ce51e69f77929a6c8  europe
ae2ec1d36dabf79a69cb7dd4fb6fd9168d05fc8cfd31aee2dd19e4f18beb9885  factory
30bdcadf734a87b7bfc8a70fa9a76effe149d002da563b945a754f88a2791c57  northamerica
c6e17ee367c6d7c1ab613444641538bca6d11818d46feb96e565e98c45238a2b  southamerica
4d8e389e5f4b0ec0466d5b14f42e5dfb0308c4376165fcf478339afd9ddcb00c  zone.tab
406555546e685b34eb46c24d826b649dd35e9d202f4c13a3c621ff21eddc1583  zone1970.tab
dc8a0d2d1d6363b8ba91eca99ee1cc4a06fda9a1673c42462ef6ddeb6b28806f  version
0613408568889f5739e5ae252b722a2659c02002839ad970a63dc5e9174b27cf  LICENSE
```

Every run verifies all vendored files against their manifests, checks that
`tzdata2026b/version` is `2026b`, and checks the CLDR SHA-256 against the
constant in `gen_tzdata.py`; a mismatch aborts generation.

## Required tools

- **Python 3** (tested with 3.12.8), standard library only for building.
- **`zic` from tzcode 2026b** (the reference compiler) for regeneration only.
  Building or testing Mulan code never needs `zic`. The generator looks for it
  in this order: `--zic PATH`, `$ZIC`, `PATH`, `C:\msys64\usr\bin\zic.exe`,
  `/usr/sbin/zic`, `/usr/bin/zic`; it asserts the `zic --version` string
  contains `2026b` (this tree was generated with `zic (tzcode) 2026b-dirty`
  from MSYS2 UCRT64 at `C:\msys64\usr\bin\zic.exe`). A different tzcode
  release is rejected rather than silently producing different transitions.
- The self-check additionally compares against Python's `zoneinfo` backed by
  the pip `tzdata` package **2026b** (`tzdata.IANA_VERSION == "2026b"` is
  asserted; on POSIX systems a system zoneinfo database is used if the
  package is absent).

## Usage

```text
python tools/tzgen/gen_tzdata.py                  # build and write libs/std/datetime/tz/tzdata.bin
python tools/tzgen/gen_tzdata.py --check          # rebuild in memory, compare committed file; exit 1 on missing/mismatch
python tools/tzgen/gen_tzdata.py --out PATH       # build and write to PATH
python tools/tzgen/gen_tzdata.py --check --out PATH
python tools/tzgen/gen_tzdata.py --zic PATH       # explicit zic binary
```

`--write` is accepted as an explicit form of the default write mode and is
mutually exclusive with `--check`. Generation is deterministic and
idempotent (no timestamps, fixed intern/sort order); repeating the command
produces the same bytes and SHA-256. Each run prints the tzdata version, zic
version, table counts, byte size, SHA-256, and self-check summary. `--check`
exits `0` when identical and `1` when the file is missing or differs (printing
both sizes and SHA-256 digests).

## Table format summary

All integers little-endian, offsets from the start of the file. Layout:
header (80 bytes), zone table (32 B/record), alias table (12 B), type table
(12 B), transition table (10 B), future rule table (32 B), Windows table
(12 B), string pool. The exact field layout is
`timezone-api.md` §3.1–§3.2; the generator packs records without padding and
places tables contiguously in the order above:

```text
zone_table_offset       = 80
alias_table_offset      = zone_table_offset + 32 * zone_count
type_table_offset       = alias_table_offset + 12 * alias_count
transition_table_offset = type_table_offset + 12 * type_count
future_table_offset     = transition_table_offset + 10 * transition_count
windows_table_offset    = future_table_offset + 32 * future_rule_count
string_pool_offset      = windows_table_offset + 12 * windows_count
total_size              = string_pool_offset + string_pool_size
```

Conventions and choices within that format:

- **Sorting**: zones by canonical id bytes, aliases by alias name bytes,
  Windows keys by key bytes; all strictly ascending and unique. No alias name
  equals a zone name. Transition records are grouped per zone in zone-table
  order and strictly ascending in `at_sec`.
- **Slices**: `type_start` / `transition_start` are contiguous across zones
  (`type_start` of the first zone is 0, each next zone continues after the
  previous zone's slice). `initial_type` and transition `type_index` are local
  indices (`0..type_count-1` of that zone).
- **Type records**: copied per zone from the TZif 64-bit block in TZif order
  (type 0 first); no cross-zone deduplication. `abbr_length` is the byte
  length of the NUL-terminated TZif abbreviation (NUL not stored).
- **Initial type**: always local type 0 — TZif's defined type for instants
  before the first transition (zic `-b slim` emits no sentinel transitions
  for 2026b; the generator rejects any transition at `<= -2^59`).
- **Future rules**: exactly one record per zone (`future_rule_count ==
  zone_count`, `future_rule_index == zone index`, never `0xFFFF`). DST zones
  (`has_dst = 1`) store `std_offset` / `dst_offset` as seconds **east** of UTC
  (POSIX footer signs negated, e.g. `EST5` → `-18000`), and the start/end
  `M`-rule fields `(month 1..12, week 1..5, weekday 0=Sunday..6,
  local seconds-of-day)` taken verbatim from the footer (times ≥ 86400 or
  negative are preserved, e.g. `/50`, `/26`, `/-1`). `reserved` bytes of both
  rules and the record trailer are 0. Fixed-footer zones have `has_dst = 0`,
  `std_offset` = footer offset, and `dst_offset = 0` plus all schedule fields
  (months, weeks, weekdays, times) = 0.
- **String pool**: raw UTF-8/ASCII bytes without separators or terminators;
  identical strings are interned once (deduplicated exact strings). Intern
  order (deterministic): version string, zone names, alias names, Windows
  keys, type abbreviations in global type-table order.
- **Version string**: `2026b` from `tzdata2026b/version`, referenced by the
  header's `version_string_offset` / `version_string_length`.
- **Windows table**: `mapZone` elements with `territory="001"` only; `other`
  is the Windows key, `type` is resolved through zone ids and alias chains to
  a canonical zone index. Unresolvable entries are dropped (none in CLDR 42:
  139/139 kept; 8 use alias ids such as `Asia/Calcutta`, `Europe/Kiev`,
  `America/Buenos_Aires` and resolve to canonical zones).

## Conversion pipeline

1. Verify vendored manifests and versions, then parse `Zone` and `Link`
   records from the nine main zone files plus `backward` (`Rule` lines and
   zone continuation lines are skipped; links in `etcetera` are included).
   `backzone` is not used (same as default `zic`). Canonical zones: 341,
   alias names: 257 (no alias chains in 2026b, chains are still resolved and
   cycles rejected). `Etc/UTC` must exist. `zone.tab` / `zone1970.tab` ids
   are validated against the parsed ids.
2. Run `zic -b slim -d <tempdir> <main files> backward` in the vendored
   directory; assert exit 0, no diagnostics, and that the compiled file set
   equals zones ∪ aliases exactly (no `posix/` or `right/` trees).
3. For every canonical zone, parse the TZif v2/v3 file: skip the 32-bit v1
   block, read the 64-bit block (all explicit historical transitions and all
   `ttinfo` records), then parse the footer `\n<POSIX TZ>\n`. Canonical-zone
   TZif versions in 2026b: 2 (334 zones) and 3 (7 zones) — only canonical
   zones are read; over all 598 zic outputs the split is 586/12.
4. Parse each POSIX footer: fixed `<abbr><offset>` or
   `<std><off><dst>[<off>],<start>,<end>` where start/end must both be
   `M<month>.<week>.<weekday>[/<time>]` (`Jn` / `n` forms are rejected with
   an explicit error, as is any trailing text). Time defaults to 02:00:00;
   omitted DST offset defaults to standard + 1 hour (`IST-2IDT` → std +7200,
   dst +10800; `ACST-9:30ACDT` → +34200/+37800). Negative DST
   (`IST-1GMT0,...` for Europe/Dublin) works because offsets are stored
   directly and the start/end instants are computed with `std_offset` and
   `dst_offset` per §3.3.
5. Validate that the TZif type after the last transition (or type 0 when
   there are no transitions) agrees with the footer: for fixed footers the
   offset must equal `std_offset` with `is_dst = 0`; for DST footers the last
   type's offset must be one of `{std_offset, dst_offset}` with the matching
   `is_dst` flag. All 341 zones pass.

## Self-check

Every run validates the produced bytes before writing/comparing:

- An independent reader parses the binary from scratch and verifies magic,
  format version, `total_size`, header reserved field, exact contiguous table
  offsets, table record sizes, reserved bytes, string-pool bounds and
  non-empty strings, ASCII zone/alias/abbr names, strict sorting and
  uniqueness of zones/aliases/Windows keys, alias↔zone collisions, contiguous
  and complete zone type/transition slices, local indices in range,
  transition ordering, future-rule field ranges (plus zeroed schedule fields
  when `has_dst = 0`), version string `2026b`, `Etc/UTC` presence, and
  one-to-one future-rule assignment.
- Semantic comparison against Python `zoneinfo` (pip `tzdata` 2026b):
  for **every canonical zone**, `offset_at` and `is_dst_at` computed with an
  independent implementation of `timezone-api.md` §3.3 are compared at:
  - every explicit transition instant `-1 s`, `+0 s`, `+1 s` (16,842
    transitions across 341 zones);
  - fixed probe instants: 1600-01-01, 1700-06-15, 1800-01-01, 1900-01-01,
    1945-08-15, 1969-12-31, 1970-01-01, 1980-06-15, 2000-02-29, 2023-10-29,
    2026-12-22, 2038-01-19, 2050-06-15, 2099-01-15/04-01/07-01/11-01,
    2100-01-01/03-15/06-15/10-15 (00:00 and 12:00 UTC), plus `-1 s` and
    epoch `0`;
  - future-rule boundaries for years 2026, 2038, 2099 and 2100 at
    `boundary - 1 h`, `- 1 s`, `0`, `+ 1 s`, `+ 1 h` for DST-footer zones.
  Total: **69,690 instant comparisons, 0 mismatches**.
  Sample-zone comparison counts: `America/New_York` 609, `Europe/London` 561,
  `Asia/Shanghai` 131, `Australia/Lord_Howe` 252, `Pacific/Apia` 122,
  `Africa/Monrovia` 53, `Etc/UTC` 44.
- Spot checks that aliases resolve as required (`Asia/Calcutta` →
  `Asia/Kolkata`, `UTC` → `Etc/UTC`, `GMT` → `Etc/GMT`) and that CLDR keys map
  to the expected canonical zones (`UTC` → `Etc/UTC`, `India Standard Time` →
  `Asia/Kolkata`, `China Standard Time` → `Asia/Shanghai`, `Eastern Standard
  Time` → `America/New_York`, `GMT Standard Time` → `Europe/London`,
  `AUS Eastern Standard Time` → `Australia/Sydney`, `Pacific Standard Time`
  → `America/Los_Angeles`).

## Current generated table

- Path: `libs/std/datetime/tz/tzdata.bin`
- Size: **226,337 bytes**
- SHA-256: `a6b9c6d0dc7ad67a158f729430c9371721f63d4b387739198853b0366e0ceae7`
- tzdata version: `2026b`; zic: `zic (tzcode) 2026b-dirty`

| Table | Records | Record bytes | Table bytes |
|---|---:|---:|---:|
| Zones | 341 | 32 | 10,912 |
| Aliases | 257 | 12 | 3,084 |
| Types | 1,588 | 12 | 19,056 |
| Transitions | 16,842 | 10 | 168,420 |
| Future rules | 341 | 32 | 10,912 |
| Windows keys | 139 | 12 | 1,668 |
| Header | 1 | 80 | 80 |
| String pool | — | — | 12,205 |

(Offsets: header 0; zones 80; aliases 10,992; types 14,076; transitions
33,132; future rules 201,552; Windows 212,464; string pool 214,132; end
226,337. `--check` reports the file up to date.)

## Updating tzdata

1. Extract the new release tarball and copy the 14 files plus `LICENSE` into
   `tools/tzgen/tzdata<version>/`, regenerate `SHA256SUMS` (sorted or in the
   generator's `TZDATA_FILES` order; both are accepted), and update
   `TZDATA_VERSION`, `TZDATA_TARBALL_URL`, `TZDATA_TARBALL_SHA256`, the
   vendored file hashes, the CLDR file/hash if it changed, and the recorded
   output hash here and in the generator docstring.
2. Run with a matching tzcode `zic`; the generator will assert footer forms,
   TZif invariants, and that every footer is a fixed offset or `M`-rule form.
