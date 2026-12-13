// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      layout helpers shared by the TypeTable implementation files
// not:       TypeTable methods (see types/type_table.hpp)
// pass:      types (support)
// concept:   type-table internals

#pragma once

#include <cstdint>
#include <initializer_list>
#include <limits>
#include <vector>

#include "types/type_table.hpp"

namespace muc {
namespace type_table_detail {

inline bool one_of(TypeId id, std::initializer_list<TypeId> options) {
  for (TypeId option : options) {
    if (id == option) return true;
  }
  return false;
}
inline bool checked_add_layout(std::uint64_t a, std::uint64_t b, std::uint64_t& out) {
  if (b > std::numeric_limits<std::uint64_t>::max() - a) return false;
  out = a + b;
  return true;
}
inline bool checked_align_layout(std::uint64_t value, std::uint32_t align, std::uint64_t& out) {
  if (align == 0) return false;
  const std::uint64_t remainder = value % align;
  if (remainder == 0) {
    out = value;
    return true;
  }
  return checked_add_layout(value, align - remainder, out);
}
inline std::uint64_t layout_bytes_for_bits(std::uint64_t bits) { return (bits + 7) / 8; }
// Computes a struct layout with checked arithmetic. Returns false when an offset or the
// final size cannot be represented; the caller must leave the type invalid then.
inline bool storage_layout_ready(const TypeInfo& type);
inline bool compute_struct_layout(const TypeTable& types,
                           const std::vector<StructFieldSpec>& fields, bool packed,
                           std::uint32_t explicit_align, std::vector<StructField>& out,
                           std::uint64_t& bits, std::uint32_t& align_out) {
  out.clear();
  std::uint64_t offset = 0;
  std::uint32_t natural_align = 1;
  for (const StructFieldSpec& spec : fields) {
    const TypeInfo& field = types.info(spec.type);
    if (!field.layout_valid || !storage_layout_ready(field)) return false;
    const std::uint32_t field_align = field.align == 0 ? 1 : field.align;
    const std::uint32_t placement = packed ? 1 : field_align;
    if (!checked_align_layout(offset, placement, offset) ||
        offset > std::numeric_limits<std::uint32_t>::max()) {
      return false;
    }
    out.push_back({spec.name, spec.type, static_cast<std::uint32_t>(offset),
                   spec.is_private, spec.is_weak, spec.is_const});
    if (!checked_add_layout(offset, layout_bytes_for_bits(field.bits), offset)) return false;
    if (field_align > natural_align) natural_align = field_align;
  }
  const std::uint32_t align =
      explicit_align != 0 ? explicit_align : (packed ? 1 : natural_align);
  if (!checked_align_layout(offset, align, offset) ||
      offset > std::numeric_limits<std::uint64_t>::max() / 8) {
    return false;
  }
  bits = offset * 8;
  align_out = align;
  return true;
}
// Computes a union layout with checked arithmetic; returns false like the struct helper.
inline bool compute_union_layout(const TypeTable& types,
                          const std::vector<StructFieldSpec>& fields, bool packed,
                          std::uint32_t explicit_align, std::vector<StructField>& out,
                          std::uint64_t& bits, std::uint32_t& align_out) {
  out.clear();
  std::uint64_t max_size = 0;
  std::uint32_t natural_align = 1;
  for (const StructFieldSpec& spec : fields) {
    const TypeInfo& field = types.info(spec.type);
    if (!field.layout_valid || !storage_layout_ready(field)) return false;
    out.push_back({spec.name, spec.type, 0, spec.is_private, spec.is_weak, spec.is_const});
    max_size = std::max(max_size, layout_bytes_for_bits(field.bits));
    natural_align = std::max(natural_align, field.align == 0 ? 1u : field.align);
  }
  const std::uint32_t align =
      explicit_align != 0 ? explicit_align : (packed ? 1 : natural_align);
  if (!checked_align_layout(max_size, align, max_size) ||
      max_size > std::numeric_limits<std::uint64_t>::max() / 8) {
    return false;
  }
  bits = max_size * 8;
  align_out = align;
  return true;
}
// Builtin scalars and handles have a known width even though only aggregates set
// is_complete, so require completion only for value-shaped aggregates. A static array is
// ready when its element layout is known even if the total size is zero (ZST element).
inline bool storage_layout_ready(const TypeInfo& type) {
  switch (type.kind) {
    case TypeKind::Struct:
    case TypeKind::Union:
    case TypeKind::Variant: return type.is_complete;
    case TypeKind::Array: return type.layout_valid && type.is_complete;
    default: return true;
  }
}

}  // namespace type_table_detail
}  // namespace muc
