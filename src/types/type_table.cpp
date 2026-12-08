// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      TypeTable construction, composite interning, and conversion queries
// not:       see types/type_table.hpp
// pass:      types onwards
// concept:   type

#include "types/type_table.hpp"

#include <algorithm>
#include <cassert>
#include <limits>
#include <utility>

#include "config/builtin_layout.hpp"

namespace muc {
namespace {

bool one_of(TypeId id, std::initializer_list<TypeId> options) {
  for (TypeId option : options) {
    if (id == option) return true;
  }
  return false;
}

bool checked_add_layout(std::uint64_t a, std::uint64_t b, std::uint64_t& out) {
  if (b > std::numeric_limits<std::uint64_t>::max() - a) return false;
  out = a + b;
  return true;
}

bool checked_align_layout(std::uint64_t value, std::uint32_t align, std::uint64_t& out) {
  if (align == 0) return false;
  const std::uint64_t remainder = value % align;
  if (remainder == 0) {
    out = value;
    return true;
  }
  return checked_add_layout(value, align - remainder, out);
}

std::uint64_t layout_bytes_for_bits(std::uint64_t bits) { return (bits + 7) / 8; }

// Computes a struct layout with checked arithmetic. Returns false when an offset or the
// final size cannot be represented; the caller must leave the type invalid then.
bool storage_layout_ready(const TypeInfo& type);

bool compute_struct_layout(const TypeTable& types,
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
bool compute_union_layout(const TypeTable& types,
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
// is_complete, so require completion only for value-shaped aggregates.
bool storage_layout_ready(const TypeInfo& type) {
  switch (type.kind) {
    case TypeKind::Struct:
    case TypeKind::Union:
    case TypeKind::Variant: return type.is_complete;
    case TypeKind::Array: return type.bits != 0;
    default: return true;
  }
}

}  // namespace

bool TypeTable::has_layout(TypeId id) const {
  return valid(id) && storage_layout_ready(info(id));
}

TypeTable::TypeTable(const TargetInfo& target)
    : pointer_bits_(target.pointer_bits),
      pointer_align_(target.pointer_align),
      // Mulan `char` is signed 8-bit on every target (S02.4.R01); TargetInfo.char_signed
      // describes the platform C `char` for cstd/FFI, not the language primitive.
      char_signed_(true) {
  types_.push_back({TypeKind::Error, 0, 1, {}, 0, "<error>", {}, {}, false, false, false, {}, 0, 0, 1, false, false});
  // Scalar widths/signedness come from config/builtin_layout.hpp so the directive evaluator
  // and the type table share one definition.
  const auto add_builtin = [&](TypeKind kind, std::string_view name) {
    const auto layout =
        builtin_layout(name, target.pointer_bits, target.pointer_align, true);
    assert(layout.has_value());
    const BuiltinLayout value = layout.value_or(BuiltinLayout{});
    types_.push_back({kind, value.bits, value.align, {}, 0, std::string(name), {}, {}, false,
                      false, false, {}, 0, 0, 1, false, false});
  };
  add_builtin(TypeKind::Void, "void");
  add_builtin(TypeKind::Bool, "bool");
  add_builtin(TypeKind::Byte, "byte");
  add_builtin(TypeKind::Char, "char");
  add_builtin(TypeKind::Short, "short");
  add_builtin(TypeKind::UShort, "ushort");
  add_builtin(TypeKind::Int, "int");
  add_builtin(TypeKind::UInt, "uint");
  add_builtin(TypeKind::Long, "long");
  add_builtin(TypeKind::ULong, "ulong");
  add_builtin(TypeKind::Float, "float");
  add_builtin(TypeKind::Double, "double");
  add_builtin(TypeKind::USize, "usize");
  add_builtin(TypeKind::ISize, "isize");
  add_builtin(TypeKind::Null, "null");
  self_type_ = TypeId{static_cast<std::uint32_t>(types_.size())};
  types_.push_back({TypeKind::Self, 0, 1, {}, 0, "Self", {}, {}, false, false, false, {}, 0, 0, 1, false, false});
  // Language-provided error classes for safety checks; they are catchable by name.
  error_interface_ = interface_type("Error", "Error");
  exception_interface_ = interface_type("Exception", "Exception");
  index_error_ = class_type("IndexError", {});
  null_error_ = class_type("NullReferenceError", {});
  type_cast_error_ = class_type("TypeCastError", {});
  borrow_conflict_error_ = class_type("BorrowConflictError", {});
  weak_error_ = class_type("WeakExpiredError", {});
  invalid_operation_error_ = class_type("InvalidOperationError", {});
  arithmetic_error_ = class_type("ArithmeticError", {});
  out_of_memory_error_ = class_type("OutOfMemoryError", {});
  thread_start_error_ = class_type("ThreadStartError", {});
}

std::optional<TypeId> TypeTable::builtin_from(std::string_view name) const {
  for (std::size_t i = 0; i <= static_cast<std::size_t>(TypeKind::Null); ++i) {
    if (types_[i].name == name) return TypeId{static_cast<std::uint32_t>(i)};
  }
  return std::nullopt;
}

TypeId TypeTable::pointer_to(TypeId element) const {
  if (auto found = pointer_types_.find(element.value()); found != pointer_types_.end()) {
    return found->second;
  }
  TypeInfo info;
  info.kind = TypeKind::Pointer;
  info.bits = pointer_bits_;
  info.align = static_cast<std::uint32_t>(pointer_align_);
  info.element = element;
  info.name = std::string(types_[element.value()].name) + "*";
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  pointer_types_.emplace(element.value(), id);
  return id;
}

TypeId TypeTable::weak_to(TypeId element) const {
  const auto found = weak_types_.find(element.value());
  if (found != weak_types_.end()) return found->second;
  TypeInfo info;
  info.kind = TypeKind::Weak;
  info.bits = pointer_bits_;
  info.align = static_cast<std::uint32_t>(pointer_align_);
  info.element = element;
  info.name = "weak " + types_[element.value()].name;
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  weak_types_.emplace(element.value(), id);
  return id;
}

TypeId TypeTable::array_of(TypeId element, std::uint64_t length) const {
  assert(length <= 0xFFFFFFFFu && "array length is limited to 32 bits");
  const std::uint64_t key = (static_cast<std::uint64_t>(element.value()) << 32) | length;
  if (auto found = array_types_.find(key); found != array_types_.end()) return found->second;
  TypeInfo info;
  info.kind = TypeKind::Array;
  info.element = element;
  info.length = length;
  const TypeInfo& layout = this->info(element);
  const bool overflowed =
      layout.bits != 0 && length != 0 &&
      layout.bits > std::numeric_limits<std::uint64_t>::max() / length;
  info.layout_valid = layout.layout_valid && !overflowed;
  info.bits = overflowed ? 0 : layout.bits * length;
  info.align = layout.align;
  // A class handle has a known width even while its object fields are being declared.
  info.is_complete = !overflowed && (layout.is_complete || layout.kind == TypeKind::Class);
  // Nested arrays read outermost-first: `T[2][4]` is two `T[4]` rows.
  const std::string suffix = "[" + std::to_string(length) + "]";
  const std::string& base = types_[element.value()].name;
  const std::size_t bracket = base.find('[');
  info.name = bracket == std::string::npos
                  ? base + suffix
                  : base.substr(0, bracket) + suffix + base.substr(bracket);
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  array_types_.emplace(key, id);
  return id;
}

TypeId TypeTable::dynamic_array_of(TypeId element) const {
  if (auto found = dynamic_array_types_.find(element.value()); found != dynamic_array_types_.end()) {
    return found->second;
  }
  TypeInfo info;
  info.kind = TypeKind::DynamicArray;
  info.element = element;
  info.bits = pointer_bits_;
  info.align = pointer_align_;
  const std::string& base = types_[element.value()].name;
  const std::size_t bracket = base.find('[');
  const std::string suffix = "[]";
  info.name = bracket == std::string::npos
                  ? base + suffix
                  : base.substr(0, bracket) + suffix + base.substr(bracket);
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  dynamic_array_types_.emplace(element.value(), id);
  return id;
}

TypeId TypeTable::struct_type(std::string name,
                              const std::vector<StructFieldSpec>& fields) const {
  return struct_type(name, name, fields);
}

TypeId TypeTable::struct_type(std::string name, const std::vector<StructFieldSpec>& fields,
                              bool packed, std::uint32_t explicit_align) const {
  return struct_type(name, name, fields, packed, explicit_align);
}

TypeId TypeTable::struct_type(std::string key, std::string display_name,
                              const std::vector<StructFieldSpec>& fields) const {
  return struct_type(std::move(key), std::move(display_name), fields, false, 0);
}

TypeId TypeTable::struct_type(std::string key, std::string display_name,
                              const std::vector<StructFieldSpec>& fields, bool packed,
                              std::uint32_t explicit_align, bool is_nocopy,
                              bool is_nomove) const {
  const auto found = named_types_.find(key);
  if (found != named_types_.end()) return found->second;

  TypeInfo info;
  info.kind = TypeKind::Struct;
  info.name = display_name;
  info.packed = packed;
  info.explicit_align = explicit_align != 0;
  info.is_nocopy = is_nocopy;
  info.is_nomove = is_nomove;
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  info.layout_valid =
      compute_struct_layout(*this, fields, packed, explicit_align, info.fields, bits, align);
  if (info.layout_valid) {
    info.bits = bits;
    info.align = align;
    info.is_complete = true;
  } else {
    info.fields.clear();
    info.bits = 0;
    info.is_complete = false;
  }

  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  named_types_.emplace(std::move(key), id);
  return id;
}

TypeId TypeTable::union_type(std::string name,
                             const std::vector<StructFieldSpec>& fields) const {
  return union_type(name, name, fields);
}

TypeId TypeTable::union_type(std::string name, const std::vector<StructFieldSpec>& fields,
                             bool packed, std::uint32_t explicit_align) const {
  return union_type(name, name, fields, packed, explicit_align);
}

TypeId TypeTable::union_type(std::string key, std::string display_name,
                             const std::vector<StructFieldSpec>& fields) const {
  return union_type(std::move(key), std::move(display_name), fields, false, 0);
}

TypeId TypeTable::declare_union(std::string key, std::string display_name) const {
  const auto found = named_types_.find(key);
  if (found != named_types_.end()) return found->second;

  TypeInfo info;
  info.kind = TypeKind::Union;
  info.name = std::move(display_name);
  info.is_complete = false;
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  named_types_.emplace(std::move(key), id);
  return id;
}

void TypeTable::complete_union(TypeId id, const std::vector<StructFieldSpec>& fields,
                               bool packed, std::uint32_t explicit_align) const {
  TypeInfo& info = types_[id.value()];
  if (info.is_complete) return;
  info.kind = TypeKind::Union;
  info.packed = packed;
  info.explicit_align = explicit_align != 0;
  info.fields.clear();
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  info.layout_valid =
      compute_union_layout(*this, fields, packed, explicit_align, info.fields, bits, align);
  if (info.layout_valid) {
    info.bits = bits;
    info.align = align;
  } else {
    info.fields.clear();
    info.bits = 0;
    info.align = 1;
  }
  info.is_complete = info.layout_valid;
}

TypeId TypeTable::union_type(std::string key, std::string display_name,
                             const std::vector<StructFieldSpec>& fields, bool packed,
                             std::uint32_t explicit_align) const {
  const auto found = named_types_.find(key);
  if (found != named_types_.end()) return found->second;

  TypeInfo info;
  info.kind = TypeKind::Union;
  info.name = display_name;
  info.packed = packed;
  info.explicit_align = explicit_align != 0;
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  info.layout_valid =
      compute_union_layout(*this, fields, packed, explicit_align, info.fields, bits, align);
  if (info.layout_valid) {
    info.bits = bits;
    info.align = align;
  } else {
    info.fields.clear();
    info.bits = 0;
    info.align = 1;
  }
  info.is_complete = info.layout_valid;

  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  named_types_.emplace(std::move(key), id);
  return id;
}

TypeId TypeTable::opaque_type(std::string key, std::string display_name, std::uint64_t bits,
                              std::uint32_t align, bool is_class) const {
  if (const auto found = named_types_.find(key); found != named_types_.end()) {
    return found->second;
  }
  TypeInfo info;
  info.kind = is_class ? TypeKind::Class : TypeKind::Struct;
  info.bits = bits;
  info.align = align == 0 ? 1 : align;
  info.name = std::move(display_name);
  info.is_complete = true;
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  named_types_.emplace(std::move(key), id);
  return id;
}

TypeId TypeTable::enum_type(
    std::string name, const std::vector<std::pair<std::string, std::int64_t>>& variants) const {
  return enum_type(name, name, variants);
}

TypeId TypeTable::enum_type(
    std::string key, std::string display_name,
    const std::vector<std::pair<std::string, std::int64_t>>& variants) const {
  const auto found = named_types_.find(key);
  if (found != named_types_.end()) return found->second;

  TypeInfo info;
  info.kind = TypeKind::Enum;
  info.name = display_name;
  info.bits = 32;  // underlying `int`
  info.align = 4;
  info.variants.reserve(variants.size());
  for (const auto& [variant_name, value] : variants) {
    info.variants.push_back({variant_name, value});
  }

  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  named_types_.emplace(std::move(key), id);
  return id;
}

TypeId TypeTable::function_pointer_type(const std::vector<TypeId>& params,
                                           TypeId return_type, bool is_unsafe,
                                           bool is_noexcept) const {
  std::string key = "function-pointer:" + std::to_string(return_type.value()) + ":" +
                    (is_unsafe ? "1" : "0") + ":" + (is_noexcept ? "1" : "0") + ":" +
                    std::to_string(params.size());
  for (TypeId param : params) key += ":" + std::to_string(param.value());
  if (const auto found = callable_types_.find(key); found != callable_types_.end()) {
    return found->second;
  }
  TypeInfo info;
  info.kind = TypeKind::FunctionPointer;
  info.name = is_unsafe ? "unsafe fn pointer" : "fn pointer";
  info.bits = pointer_bits_;
  info.align = pointer_align_;
  info.element = return_type;
  info.is_unsafe = is_unsafe;
  info.is_noexcept = is_noexcept;
  for (TypeId param : params) {
    info.fields.push_back({std::string(), param, 0, false});
  }
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  callable_types_.emplace(key, id);
  return id;
}

TypeId TypeTable::delegate_type(const std::vector<TypeId>& params, TypeId return_type,
                                bool is_unsafe, bool is_noexcept) const {
  std::string key = "delegate:" + std::to_string(return_type.value()) + ":" +
                    (is_unsafe ? "1" : "0") + ":" + (is_noexcept ? "1" : "0") + ":" +
                    std::to_string(params.size());
  for (TypeId param : params) key += ":" + std::to_string(param.value());
  if (const auto found = callable_types_.find(key); found != callable_types_.end()) {
    return found->second;
  }
  TypeInfo info;
  info.kind = TypeKind::Delegate;
  info.name = "delegate";
  info.bits = pointer_bits_ * 2;
  info.align = pointer_align_;
  info.element = return_type;
  info.is_unsafe = is_unsafe;
  info.is_noexcept = is_noexcept;
  for (TypeId param : params) {
    info.fields.push_back({std::string(), param, 0, false});
  }
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  callable_types_.emplace(key, id);
  return id;
}

TypeId TypeTable::dynamic_interface_type(TypeId interface_type) const {
  const auto found = dynamic_types_.find(interface_type.value());
  if (found != dynamic_types_.end()) return found->second;
  TypeInfo info;
  info.kind = TypeKind::DynamicInterface;
  info.name = "dynamic " + std::string(types_[interface_type.value()].name);
  info.element = interface_type;
  info.bits = pointer_bits_ * 3;  // data, itable, class tag
  info.align = pointer_align_;
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  dynamic_types_.emplace(interface_type.value(), id);
  return id;
}

TypeId TypeTable::interface_type(std::string key, std::string display_name) const {
  const auto found = named_types_.find(key);
  if (found != named_types_.end()) return found->second;
  TypeInfo info;
  info.kind = TypeKind::Interface;
  info.name = display_name;
  info.bits = pointer_bits_ * 3;  // data, itable, class tag
  info.align = static_cast<std::uint32_t>(pointer_align_);
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  named_types_.emplace(std::move(key), id);
  return id;
}

TypeId TypeTable::class_type(std::string name,
                             const std::vector<StructFieldSpec>& fields) const {
  return class_type(name, name, fields);
}

TypeId TypeTable::class_type(std::string key, std::string display_name,
                              const std::vector<StructFieldSpec>& fields) const {
  const auto found = named_types_.find(key);
  if (found != named_types_.end()) return found->second;

  TypeInfo info;
  info.kind = TypeKind::Class;
  info.name = display_name;
  // Heap object: { refcount: i64, fields..., active borrows: i64 }; the TypeId itself is the
  // pointer handle.
  std::uint64_t offset = 8;
  std::uint32_t object_align = pointer_align_;
  bool valid_layout = true;
  for (const StructFieldSpec& spec : fields) {
    const TypeInfo& field = this->info(spec.type);
    if (!field.layout_valid || !storage_layout_ready(field)) {
      valid_layout = false;
      break;
    }
    const std::uint32_t field_align = field.align == 0 ? 1 : field.align;
    if (!checked_align_layout(offset, field_align, offset) ||
        offset > std::numeric_limits<std::uint32_t>::max()) {
      valid_layout = false;
      break;
    }
    info.fields.push_back({spec.name, spec.type, static_cast<std::uint32_t>(offset),
                           spec.is_private, spec.is_weak, spec.is_const});
    if (!checked_add_layout(offset, layout_bytes_for_bits(field.bits), offset)) {
      valid_layout = false;
      break;
    }
    object_align = std::max(object_align, field_align);
  }
  std::uint64_t final_bits = 0;
  if (valid_layout &&
      (!checked_align_layout(offset, object_align, offset) ||
       offset > std::numeric_limits<std::uint32_t>::max())) {
    valid_layout = false;
  }
  if (valid_layout) {
    info.borrow_offset = static_cast<std::uint32_t>(offset);
    if (!checked_add_layout(offset, 8, offset) ||
        !checked_align_layout(offset, object_align, offset) ||
        offset > std::numeric_limits<std::uint32_t>::max() ||
        offset > std::numeric_limits<std::uint32_t>::max() / 8u) {
      valid_layout = false;
    } else {
      final_bits = offset * 8;
    }
  }
  info.layout_valid = valid_layout;
  if (valid_layout) {
    info.object_bits = static_cast<std::uint32_t>(final_bits);
    info.object_align = object_align;
  } else {
    info.fields.clear();
    info.object_bits = 0;
    info.borrow_offset = 0;
  }
  info.bits = pointer_bits_;
  info.align = pointer_align_;
  info.is_complete = valid_layout;

  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  named_types_.emplace(std::move(key), id);
  return id;
}

TypeId TypeTable::declare_aggregate_type(std::string key, std::string display_name,
                                         bool is_class) const {
  const auto found = named_types_.find(key);
  if (found != named_types_.end()) return found->second;

  TypeInfo info;
  info.kind = is_class ? TypeKind::Class : TypeKind::Struct;
  info.name = std::move(display_name);
  info.is_complete = false;
  if (is_class) {
    // Handle layout: the heap object is { refcount: i64, ..., active borrows: i64 }.
    info.bits = pointer_bits_;
    info.align = pointer_align_;
    info.object_bits = 16 * 8;
    info.object_align = pointer_align_;
    info.borrow_offset = 8;
  }
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  named_types_.emplace(std::move(key), id);
  return id;
}

void TypeTable::complete_struct(TypeId id, const std::vector<StructFieldSpec>& fields,
                                bool packed, std::uint32_t explicit_align, bool is_nocopy,
                                bool is_nomove) const {
  TypeInfo& info = types_[id.value()];
  info.kind = TypeKind::Struct;
  info.packed = packed;
  info.explicit_align = explicit_align != 0;
  info.is_nocopy = is_nocopy;
  info.is_nomove = is_nomove;
  info.fields.clear();
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  info.layout_valid =
      compute_struct_layout(*this, fields, packed, explicit_align, info.fields, bits, align);
  if (info.layout_valid) {
    info.bits = bits;
    info.align = align;
  } else {
    info.fields.clear();
    info.bits = 0;
    info.align = 1;
  }
  info.is_complete = info.layout_valid;
}

void TypeTable::complete_class(TypeId id, const std::vector<StructFieldSpec>& fields) const {
  TypeInfo& info = types_[id.value()];
  info.kind = TypeKind::Class;
  info.fields.clear();
  std::uint64_t offset = 8;
  std::uint32_t object_align = pointer_align_;
  bool valid_layout = true;
  for (const StructFieldSpec& spec : fields) {
    const TypeInfo& field = this->info(spec.type);
    if (!field.layout_valid || !storage_layout_ready(field)) {
      valid_layout = false;
      break;
    }
    const std::uint32_t field_align = field.align == 0 ? 1 : field.align;
    if (!checked_align_layout(offset, field_align, offset) ||
        offset > std::numeric_limits<std::uint32_t>::max()) {
      valid_layout = false;
      break;
    }
    info.fields.push_back({spec.name, spec.type, static_cast<std::uint32_t>(offset),
                           spec.is_private, spec.is_weak, spec.is_const});
    if (!checked_add_layout(offset, layout_bytes_for_bits(field.bits), offset)) {
      valid_layout = false;
      break;
    }
    object_align = std::max(object_align, field_align);
  }
  std::uint64_t final_bits = 0;
  if (valid_layout &&
      (!checked_align_layout(offset, object_align, offset) ||
       offset > std::numeric_limits<std::uint32_t>::max())) {
    valid_layout = false;
  }
  if (valid_layout) {
    info.borrow_offset = static_cast<std::uint32_t>(offset);
    if (!checked_add_layout(offset, 8, offset) ||
        !checked_align_layout(offset, object_align, offset) ||
        offset > std::numeric_limits<std::uint32_t>::max() ||
        offset > std::numeric_limits<std::uint32_t>::max() / 8u) {
      valid_layout = false;
    } else {
      final_bits = offset * 8;
    }
  }
  info.layout_valid = valid_layout;
  if (valid_layout) {
    info.object_bits = static_cast<std::uint32_t>(final_bits);
    info.object_align = object_align;
  } else {
    info.fields.clear();
    info.object_bits = 0;
    info.borrow_offset = 0;
  }
  info.bits = pointer_bits_;
  info.align = pointer_align_;
  info.is_complete = valid_layout;
}

TypeId TypeTable::declare_variant(std::string key, std::string display_name) const {
  const auto found = named_types_.find(key);
  if (found != named_types_.end()) return found->second;
  TypeInfo info;
  info.kind = TypeKind::Variant;
  info.name = std::move(display_name);
  info.bits = 32;
  info.align = 4;
  info.is_complete = false;
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  named_types_.emplace(std::move(key), id);
  return id;
}

void TypeTable::complete_variant(TypeId id,
                                 const std::vector<VariantAlt>& alternatives) const {
  TypeInfo& info = types_[id.value()];
  info.kind = TypeKind::Variant;
  info.alternatives.clear();
  std::uint64_t max_payload_size = 0;
  std::uint32_t max_payload_align = 1;
  bool valid_layout = true;
  for (const VariantAlt& alt : alternatives) {
    VariantAlt lowered = alt;
    std::uint64_t offset = 0;
    std::uint32_t align = 1;
    lowered.payload_offsets.clear();
    for (TypeId payload : alt.payload) {
      const TypeInfo& type = this->info(payload);
      if (!type.layout_valid || !storage_layout_ready(type)) {
        valid_layout = false;
        break;
      }
      const std::uint32_t type_align = type.align == 0 ? 1 : type.align;
      if (!checked_align_layout(offset, type_align, offset) ||
          offset > std::numeric_limits<std::uint32_t>::max()) {
        valid_layout = false;
        break;
      }
      lowered.payload_offsets.push_back(static_cast<std::uint32_t>(offset));
      if (!checked_add_layout(offset, layout_bytes_for_bits(type.bits), offset)) {
        valid_layout = false;
        break;
      }
      align = std::max(align, type_align);
    }
    if (!valid_layout) break;
    max_payload_size = std::max(max_payload_size, offset);
    max_payload_align = std::max(max_payload_align, align);
    info.alternatives.push_back(std::move(lowered));
  }
  std::uint64_t payload_offset = 0;
  std::uint64_t size = 0;
  const std::uint32_t align = std::max(4u, max_payload_align);
  if (valid_layout &&
      (!checked_align_layout(4, max_payload_align, payload_offset) ||
       payload_offset > std::numeric_limits<std::uint32_t>::max() ||
       !checked_add_layout(payload_offset, max_payload_size, size) ||
       !checked_align_layout(size, align, size) ||
       size > std::numeric_limits<std::uint64_t>::max() / 8)) {
    valid_layout = false;
  }
  info.layout_valid = valid_layout;
  if (valid_layout) {
    info.payload_offset = static_cast<std::uint32_t>(payload_offset);
    info.bits = size * 8;
    info.align = align;
  } else {
    info.alternatives.clear();
    info.payload_offset = 0;
    info.bits = 0;
  }
  info.is_complete = valid_layout;
}

TypeId TypeTable::variant_type(std::string key, std::string display_name,
                                const std::vector<VariantAlt>& alternatives) const {
  if (const auto found = named_types_.find(key); found != named_types_.end()) {
    return found->second;
  }
  const TypeId id = declare_variant(key, display_name);
  complete_variant(id, alternatives);
  return id;
}

std::optional<TypeId> TypeTable::named_type(std::string_view name) const {
  const auto found = named_types_.find(std::string(name));
  if (found == named_types_.end()) return std::nullopt;
  return found->second;
}

bool TypeTable::const_compatible(TypeId a, TypeId b) const {
  if (a == b) return true;
  if (unqualified(a) == unqualified(b)) return true;
  if (is_pointer(a) && is_pointer(b)) {
    return const_compatible(info(a).element, info(b).element);
  }
  if (kind(a) == TypeKind::DynamicArray && kind(b) == TypeKind::DynamicArray) {
    return const_compatible(info(a).element, info(b).element);
  }
  if (kind(a) == TypeKind::Array && kind(b) == TypeKind::Array &&
      info(a).length == info(b).length) {
    return const_compatible(info(a).element, info(b).element);
  }
  return false;
}

TypeId TypeTable::const_type(TypeId base) const {
  if (is_error(base) || is_const(base)) return base;
  if (const auto found = const_types_.find(base.value()); found != const_types_.end()) {
    return found->second;
  }
  TypeInfo wrapper;
  wrapper.kind = TypeKind::Const;
  wrapper.element = base;
  wrapper.name = "const " + std::string(name(base));
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(wrapper));
  const_types_.emplace(base.value(), id);
  return id;
}

const TypeInfo& TypeTable::info(TypeId id) const {
  assert(id.valid() && id.value() < types_.size());
  TypeInfo& type = types_[id.value()];
  if (type.kind == TypeKind::Const) return info(type.element);
  // An array may be interned while its (possibly nested) element is a forward declaration.
  if (type.kind == TypeKind::Array && !type.is_complete) {
    const TypeInfo& element = info(type.element);
    if (element.is_complete) {
      type.bits = element.bits * type.length;
      type.align = element.align;
      type.is_complete = true;
    }
  }
  return type;
}

std::string_view TypeTable::name(TypeId id) const {
  assert(id.valid() && id.value() < types_.size());
  return types_[id.value()].name;
}

TypeKind TypeTable::kind(TypeId id) const { return info(id).kind; }

bool TypeTable::is_integer(TypeId id) const {
  switch (kind(id)) {
    case TypeKind::Byte:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::UShort:
    case TypeKind::Int:
    case TypeKind::UInt:
    case TypeKind::Long:
    case TypeKind::ULong:
    case TypeKind::USize:
    case TypeKind::ISize: return true;
    default: return false;
  }
}

bool TypeTable::is_signed_integer(TypeId id) const {
  switch (kind(id)) {
    case TypeKind::Char: return char_signed_;
    case TypeKind::Short:
    case TypeKind::Int:
    case TypeKind::Long:
    case TypeKind::ISize: return true;
    default: return false;
  }
}

bool TypeTable::is_float(TypeId id) const {
  return kind(id) == TypeKind::Float || kind(id) == TypeKind::Double;
}


bool TypeTable::needs_lifecycle(TypeId id) const {
  std::vector<std::uint32_t> visiting;
  return needs_lifecycle(id, visiting);
}

bool TypeTable::needs_lifecycle(TypeId id, std::vector<std::uint32_t>& visiting) const {
  if (!valid(id)) return false;
  if (is_class(id) || is_interface_value(id) || is_dynamic_array(id) || is_delegate(id) ||
      is_weak(id)) {
    return true;
  }
  const TypeKind k = kind(id);
  if (k != TypeKind::Array && k != TypeKind::Struct && k != TypeKind::Union &&
      k != TypeKind::Variant) {
    return false;
  }
  // Layout rules forbid value cycles; the guard is defense in depth, not a supported case.
  for (std::uint32_t seen : visiting) {
    if (seen == id.value()) return false;
  }
  visiting.push_back(id.value());
  bool result = false;
  if (k == TypeKind::Array) {
    result = needs_lifecycle(info(id).element, visiting);
  } else if (k == TypeKind::Variant) {
    for (const VariantAlt& alt : info(id).alternatives) {
      for (TypeId payload : alt.payload) {
        if (needs_lifecycle(payload, visiting)) {
          result = true;
          break;
        }
      }
      if (result) break;
    }
  } else {
    for (const StructField& field : info(id).fields) {
      if (needs_lifecycle(field.type, visiting)) {
        result = true;
        break;
      }
    }
  }
  visiting.pop_back();
  return result;
}

bool TypeTable::implicitly_convertible(TypeId from, TypeId to) const {
  if (from == to) return true;
  // An error type silences follow-up diagnostics instead of producing cascades.
  if (is_error(from) || is_error(to)) return true;
  // Top-level const is dropped on copy and may be added on conversion.
  if (is_const(from) && unqualified(from) == to) return true;
  if (is_const(to) && unqualified(to) == from) return true;
  // Pointer/array views may add low-level const, never drop it implicitly.
  if (is_pointer(from) && is_pointer(to)) {
    const TypeId from_element = info(from).element;
    const TypeId to_element = info(to).element;
    if (is_const(to_element) && !is_const(from_element) &&
        unqualified(from_element) == unqualified(to_element)) {
      return true;
    }
  }
  if ((is_dynamic_array(from) && is_dynamic_array(to)) ||
      (kind(from) == TypeKind::Array && kind(to) == TypeKind::Array &&
       info(from).length == info(to).length)) {
    const TypeId from_element = info(from).element;
    const TypeId to_element = info(to).element;
    if (is_const(to_element) && !is_const(from_element) &&
        unqualified(from_element) == unqualified(to_element)) {
      return true;
    }
  }
  if (is_null(from) && (is_pointer(to) || is_function_pointer(to) || is_delegate(to) ||
                        is_weak(to) || is_class(to) || is_interface_value(to))) {
    return true;
  }
  if (is_class(from) && is_weak(to)) return info(to).element == from;

  // Numeric widening initializes a fresh value, including a const-qualified target.
  to = unqualified(to);
  const TypeKind target = kind(to);
  switch (kind(from)) {
    case TypeKind::Float: return target == TypeKind::Double;
    case TypeKind::Byte:
      return one_of(to, {short_type(), ushort_type(), int_type(), uint_type(), long_type(),
                         ulong_type()});
    case TypeKind::Char:
      return one_of(to, {short_type(), int_type(), long_type()});
    case TypeKind::Short: return one_of(to, {int_type(), long_type()});
    case TypeKind::UShort:
      return one_of(to, {int_type(), uint_type(), long_type(), ulong_type()});
    case TypeKind::Int: return target == TypeKind::Long;
    case TypeKind::UInt: return one_of(to, {long_type(), ulong_type()});
    default: return false;
  }
}

bool TypeTable::explicitly_convertible(TypeId from, TypeId to) const {
  if (from == to) return true;
  if (is_error(from) || is_error(to)) return true;
  // `as` may strip const (S11.6.R01; unsafe where it removes low-level const).
  if (is_const(from) && unqualified(from) == to) return true;
  if (is_pointer(from) && is_pointer(to) &&
      unqualified(info(from).element) == unqualified(info(to).element)) {
    return true;
  }
  if (is_null(from)) return is_pointer(to);
  // Function pointers may be reinterpreted explicitly; calling through a mismatched
  // signature is the programmer's responsibility (as with C casts).
  if (is_function_pointer(from) && is_function_pointer(to)) return true;
  if (is_pointer(from)) return is_pointer(to) || is_integer(to);
  if (is_integer(from)) return is_integer(to) || is_float(to) || is_pointer(to) || is_enum(to);
  if (is_float(from)) return is_float(to) || is_integer(to);
  if (is_enum(from)) return is_integer(to);  // `E.V as int`; int→enum is checked at runtime
  // Static arrays decay explicitly to a pointer of any of their array row types: `a as T*`
  // yields the first element and `a as T[N]*` the first row (S17.1.R03.1).
  if (kind(from) == TypeKind::Array) {
    TypeId base = from;
    while (kind(base) == TypeKind::Array) {
      base = info(base).element;
      if (is_pointer(to) && unqualified(info(to).element) == unqualified(base)) {
        return true;
      }
    }
    return false;
  }
  return false;  // bool and aggregates have no `as` conversions in 0.1
}

bool TypeTable::integer_fits(TypeId id, std::uint64_t value) const {
  const TypeInfo& type = info(id);
  if (is_signed_integer(id)) {
    const std::uint64_t max = type.bits >= 64
                                  ? static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())
                                  : (std::uint64_t{1} << (type.bits - 1)) - 1;
    return value <= max;
  }
  const std::uint64_t max = type.bits >= 64 ? std::numeric_limits<std::uint64_t>::max()
                                            : (std::uint64_t{1} << type.bits) - 1;
  return value <= max;
}

}  // namespace muc
