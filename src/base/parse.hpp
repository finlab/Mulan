// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      parsing of toolchain define values
// not:       directive evaluation or user source literals
// pass:      base onwards
// concept:   define value syntax

#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace muc {

// S18.5.R08: a define parsed as a `long` must be a complete integer literal
// (optional sign, decimal/0x/0b, in long range); anything else is a value error.
[[nodiscard]] inline std::optional<std::int64_t> parse_define_long(std::string_view text) {
  std::size_t i = 0;
  bool negative = false;
  if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
    negative = text[i] == '-';
    ++i;
  }
  unsigned base = 10;
  if (i + 1 < text.size() && text[i] == '0' && (text[i + 1] == 'x' || text[i + 1] == 'X')) {
    base = 16;
    i += 2;
  } else if (i + 1 < text.size() && text[i] == '0' &&
             (text[i + 1] == 'b' || text[i + 1] == 'B')) {
    base = 2;
    i += 2;
  } else if (i + 1 < text.size() && text[i] == '0') {
    // S18.5.R08.4 with S01.4.R01.3: a leading zero followed by another decimal digit
    // is an octal spelling, which this grammar rejects rather than reading as decimal.
    return std::nullopt;
  }
  if (i >= text.size()) return std::nullopt;
  std::uint64_t magnitude = 0;
  for (; i < text.size(); ++i) {
    const char ch = text[i];
    unsigned digit = 0;
    if (ch >= '0' && ch <= '9') {
      digit = static_cast<unsigned>(ch - '0');
    } else if (ch >= 'a' && ch <= 'f') {
      digit = static_cast<unsigned>(ch - 'a' + 10);
    } else if (ch >= 'A' && ch <= 'F') {
      digit = static_cast<unsigned>(ch - 'A' + 10);
    } else {
      return std::nullopt;
    }
    if (digit >= base) return std::nullopt;
    if (magnitude > (std::numeric_limits<std::uint64_t>::max() - digit) / base) {
      return std::nullopt;
    }
    magnitude = magnitude * base + digit;
  }
  const std::uint64_t limit =
      negative ? static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1
               : static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
  if (magnitude > limit) return std::nullopt;
  if (negative) {
    return magnitude == limit ? std::numeric_limits<std::int64_t>::min()
                              : -static_cast<std::int64_t>(magnitude);
  }
  return static_cast<std::int64_t>(magnitude);
}

}  // namespace muc
