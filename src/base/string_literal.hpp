// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      string-literal decoding shared by directive and comptime evaluators
// not:       lexing or diagnostics
// pass:      base onwards
// concept:   string literal value

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace muc {

// `source` is the full token text including prefix and delimiters. Returns the decoded
// UTF-8 bytes, or nullopt for a malformed literal or invalid escape.
[[nodiscard]] inline std::optional<std::string> decode_string_literal(std::string_view source) {
  const std::size_t quote = source.find('"');
  if (quote == std::string_view::npos) return std::nullopt;
  const char prefix = quote == 1 ? source[0] : '\0';
  if (prefix == 'f') return std::nullopt;
  const bool raw = prefix == 'r';
  const bool byte_or_c = prefix == 'b' || prefix == 'c';
  const bool block = source.compare(quote, 3, "\"\"\"") == 0;
  const std::size_t open = quote + (block ? 3 : 1);
  const std::size_t close = block ? 3 : 1;
  if (source.size() < open + close) return std::nullopt;
  if (raw) {
    return std::string(source.substr(open, source.size() - open - close));
  }
  const auto hex_value = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::string decoded;
  for (std::size_t i = open; i + close < source.size(); ++i) {
    const char current = source[i];
    if (current != '\\') {
      decoded += current;
      continue;
    }
    if (i + 1 >= source.size()) return std::nullopt;
    const char escaped = source[++i];
    switch (escaped) {
      case 'n': decoded += '\n'; break;
      case 't': decoded += '\t'; break;
      case 'r': decoded += '\r'; break;
      case 'v': decoded += '\v'; break;
      case 'f': decoded += '\f'; break;
      case '0': decoded += '\0'; break;
      case '\\': decoded += '\\'; break;
      case '"': decoded += '"'; break;
      case '\'': decoded += '\''; break;
      case 'x': {
        if (i + 2 >= source.size()) return std::nullopt;
        const int high = hex_value(source[i + 1]);
        const int low = hex_value(source[i + 2]);
        if (high < 0 || low < 0) return std::nullopt;
        const int value = high * 16 + low;
        if (prefix == '\0' && value > 0x7F) return std::nullopt;
        decoded += static_cast<char>(value);
        i += 2;
        break;
      }
      case 'u': {
        if (i + 1 >= source.size() || source[i + 1] != '{') return std::nullopt;
        std::size_t j = i + 2;
        std::uint32_t scalar = 0;
        std::size_t digits = 0;
        while (j < source.size() && source[j] != '}') {
          const int digit = hex_value(source[j]);
          if (digit < 0 || digits == 6) return std::nullopt;
          scalar = scalar * 16 + static_cast<std::uint32_t>(digit);
          ++digits;
          ++j;
        }
        if (j >= source.size() || digits == 0 || scalar > 0x10FFFF ||
            (scalar >= 0xD800 && scalar <= 0xDFFF)) {
          return std::nullopt;
        }
        if (scalar < 0x80) {
          decoded += static_cast<char>(scalar);
        } else if (scalar < 0x800) {
          decoded += static_cast<char>(0xC0 | (scalar >> 6));
          decoded += static_cast<char>(0x80 | (scalar & 0x3F));
        } else if (scalar < 0x10000) {
          decoded += static_cast<char>(0xE0 | (scalar >> 12));
          decoded += static_cast<char>(0x80 | ((scalar >> 6) & 0x3F));
          decoded += static_cast<char>(0x80 | (scalar & 0x3F));
        } else {
          decoded += static_cast<char>(0xF0 | (scalar >> 18));
          decoded += static_cast<char>(0x80 | ((scalar >> 12) & 0x3F));
          decoded += static_cast<char>(0x80 | ((scalar >> 6) & 0x3F));
          decoded += static_cast<char>(0x80 | (scalar & 0x3F));
        }
        i = j;
        break;
      }
      default: return std::nullopt;
    }
  }
  (void)byte_or_c;
  return decoded;
}

}  // namespace muc
