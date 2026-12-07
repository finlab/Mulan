// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      builtin type spellings and their scalar storage width/signedness
// not:       user-defined layout (types/type_table) or target parsing (config/target_info)
// pass:      config onwards
// concept:   builtin type

#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace muc {

struct BuiltinLayout {
  std::uint32_t bits = 0;
  std::uint32_t align = 1;
  bool is_unsigned = false;
};

// `pointer_bits`/`pointer_align` supply `usize`/`isize`; `char_signed` decides `char`.
// Returns nullopt for non-builtin spellings (user types, `String`, ...).
[[nodiscard]] inline std::optional<BuiltinLayout> builtin_layout(
    std::string_view name, std::uint32_t pointer_bits, std::uint32_t pointer_align,
    bool char_signed) {
  if (name == "void") return BuiltinLayout{0, 1, false};
  if (name == "bool") return BuiltinLayout{8, 1, false};
  if (name == "byte") return BuiltinLayout{8, 1, true};
  if (name == "char") return BuiltinLayout{8, 1, !char_signed};
  if (name == "short") return BuiltinLayout{16, 2, false};
  if (name == "ushort") return BuiltinLayout{16, 2, true};
  if (name == "int") return BuiltinLayout{32, 4, false};
  if (name == "uint") return BuiltinLayout{32, 4, true};
  if (name == "long") return BuiltinLayout{64, 8, false};
  if (name == "ulong") return BuiltinLayout{64, 8, true};
  if (name == "float") return BuiltinLayout{32, 4, false};
  if (name == "double") return BuiltinLayout{64, 8, false};
  if (name == "usize") return BuiltinLayout{pointer_bits, pointer_align, true};
  if (name == "isize") return BuiltinLayout{pointer_bits, pointer_align, false};
  if (name == "null") return BuiltinLayout{0, 1, false};
  return std::nullopt;
}

}  // namespace muc