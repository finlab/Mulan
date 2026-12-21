// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      minimal `String` declaration for unit tests that bypass the unit loader
// not:       the standard library implementation or the prelude loader
// pass:      tests
// concept:   String prelude contract

#pragma once

#include <string_view>

namespace muctest {

// The `String` type lives in the core prelude (`std.core.string`); HIR/codegen unit tests
// parse a single program without the loader, so tests that mention it get this minimal
// declaration with the compiler-facing contract. Method bodies only need to type-check.
inline constexpr std::string_view kStringPrelude = R"MU(
struct String {
    char[] owner;
    char* data;
    isize len;
    static String __from_static(const char* bytes, isize count) { return {}; }
    static String __format_int(long value, int base, bool uppercase, isize width,
                               bool zero_pad, bool left_align) { return {}; }
    static String __format_uint(ulong value, int base, bool uppercase, isize width,
                                bool zero_pad, bool left_align) { return {}; }
    static String __format_float(double value, char format, int precision,
                                 isize width, bool zero_pad, bool left_align) { return {}; }
    static String __format_float32(double value, char format, int precision,
                                   isize width, bool zero_pad, bool left_align) { return {}; }
    static String __repeat(String s, isize count) { return {}; }
    static String __pad(String value, isize width, char fill, int align) {
        return value;
    }
    isize length() const { return len; }
    isize __message_len() const { return len; }
    char* __message_data() const { return data; }
    bool is_empty() const { return len == 0; }
    byte operator[](isize index) const { return 0 as byte; }
    /// # Safety
    /// The caller guarantees the index is in range.
    unsafe byte at(isize index) const { return 0 as byte; }
    int codepoint_at(isize index) const { return 0; }
    char* cstr() const { return null; }
    String concat(String other) const { return {}; }
    static String operator+(String a, String b) { return {}; }
    static bool operator==(String a, String b) { return false; }
    static bool operator<(String a, String b) { return false; }
}
)MU";

inline bool needs_string_prelude(std::string_view text) {
  return text.find("String") != std::string_view::npos ||
         text.find("f\"") != std::string_view::npos;
}

}  // namespace muctest
