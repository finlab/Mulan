# Compiler audit — Round 8/10 (landed)

This round hardens `String.char_at` against malformed UTF-8.

## Landed

| # | Area | Correction |
|---:|---|---|
| 1 | `String.char_at` accepted malformed UTF-8 | `String.from_bytes` intentionally permits arbitrary bytes, but `char_at` inferred a width from any high-bit lead byte and masked continuation bytes without validating them, so overlong encodings, isolated continuation bytes, surrogate encodings, out-of-range code points and malformed tails could be returned as scalar values. The accessor now checks legal lead-byte ranges, every continuation byte, the E0/ED/F0/F4 boundary constraints and truncation before decoding; every invalid sequence throws `IndexError`. |

## Regression coverage

`tests/unit/fixtures/string_char_at.mu` (run by `cli_build_run_string_char_at`) now also
covers an invalid lead byte, an invalid continuation, an overlong sequence, a surrogate and a
code point above U+10FFFF, alongside the existing ASCII/two-byte/three-byte cases.

## Verification

519/519 unit tests and 305/305 CTest pass on the landed tree (build 713).
