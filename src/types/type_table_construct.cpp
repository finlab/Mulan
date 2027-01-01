// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      composite type construction and interning
// not:       conversion and layout queries (type_table.cpp)
// pass:      types onwards
// concept:   type

#include "types/type_table.hpp"
#include "types/type_table_detail.hpp"

#include <algorithm>
#include <cassert>
#include <limits>
#include <utility>

#include "config/builtin_layout.hpp"

namespace muc {

using namespace type_table_detail;

std::optional<TypeId> TypeTable::builtin_from(std::string_view name) const {
  for (std::size_t i = 0; i <= static_cast<std::size_t>(TypeKind::Null); ++i) {
    if (types_[i].name == name) return TypeId{static_cast<std::uint32_t>(i)};
  }
  if (type_info_.valid() && name == "type_info") return type_info_;
  return std::nullopt;
}

TypeId TypeTable::infer_var(std::string display_name) const {
  TypeInfo info;
  info.kind = TypeKind::Inference;
  info.name = std::move(display_name);
  info.bits = 0;
  info.align = 1;
  info.layout_valid = false;
  info.is_complete = false;
  info.contains_infer = true;
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  return id;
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
  info.contains_infer = contains_infer(element);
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
  info.contains_infer = contains_infer(element);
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
  info.value_depth = layout.value_depth + 1;
  // A class handle has a known width even while its object fields are being declared.
  info.contains_infer = contains_infer(element);
  info.is_complete =
      !info.contains_infer && !overflowed &&
      (layout.is_complete || layout.kind == TypeKind::Class);
  if (info.contains_infer) {
    info.layout_valid = false;
    info.bits = 0;
    info.align = 1;
  }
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
  info.contains_infer = contains_infer(element);
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  dynamic_array_types_.emplace(element.value(), id);
  return id;
}

TypeId TypeTable::elements_type(TypeId element) const {
  if (auto found = elements_types_.find(element.value()); found != elements_types_.end()) {
    return found->second;
  }
  TypeInfo info;
  info.kind = TypeKind::Struct;
  info.is_elements = true;
  info.element = element;
  info.name = "Elements<" + std::string(types_[element.value()].name) + ">";
  info.contains_infer = contains_infer(element);
  const std::vector<StructFieldSpec> fields{
      {"$data", pointer_to(element), true, false, false},
      {"$len", isize_type(), true, false, false}};
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  info.layout_valid =
      compute_struct_layout(*this, fields, false, 0, info.fields, bits, align);
  if (info.layout_valid) {
    info.bits = bits;
    info.align = align;
    info.is_complete = true;
    info.value_depth = 1;
  } else {
    info.fields.clear();
    info.bits = 0;
    info.is_complete = false;
  }
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  elements_types_.emplace(element.value(), id);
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
  std::uint32_t field_depth = 0;
  for (const StructFieldSpec& spec : fields) {
    field_depth = std::max(field_depth, this->info(spec.type).value_depth);
  }
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  info.layout_valid =
      compute_struct_layout(*this, fields, packed, explicit_align, info.fields, bits, align);
  if (info.layout_valid) {
    info.bits = bits;
    info.align = align;
    info.is_complete = true;
    info.value_depth = field_depth + 1;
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
                               bool packed, std::uint32_t explicit_align,
                               bool is_unsafe) const {
  TypeInfo& info = types_[id.value()];
  if (info.is_complete) return;
  info.kind = TypeKind::Union;
  info.is_unsafe_union = is_unsafe;
  info.packed = packed;
  info.explicit_align = explicit_align != 0;
  info.fields.clear();
  bool has_infer = false;
  for (const StructFieldSpec& spec : fields) {
    has_infer = has_infer || contains_infer(spec.type);
  }
  std::uint32_t field_depth = 0;
  for (const StructFieldSpec& spec : fields) {
    field_depth = std::max(field_depth, this->info(spec.type).value_depth);
  }
  if (has_infer) {
    info.contains_infer = true;
    info.layout_valid = false;
    info.is_complete = false;
    info.bits = 0;
    info.align = 1;
    info.value_depth = field_depth + 1;
    for (const StructFieldSpec& spec : fields) {
      info.fields.push_back({spec.name, spec.type, 0, spec.is_private, spec.is_weak,
                             spec.is_const});
    }
    return;
  }
  info.contains_infer = false;
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  info.layout_valid =
      compute_union_layout(*this, fields, packed, explicit_align, info.fields, bits, align);
  if (info.layout_valid) {
    info.bits = bits;
    info.align = align;
    info.value_depth = field_depth + 1;
  } else {
    info.fields.clear();
    info.bits = 0;
    info.align = 1;
    info.value_depth = 0;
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
  std::uint32_t field_depth = 0;
  for (const StructFieldSpec& spec : fields) {
    field_depth = std::max(field_depth, this->info(spec.type).value_depth);
  }
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  info.layout_valid =
      compute_union_layout(*this, fields, packed, explicit_align, info.fields, bits, align);
  if (info.layout_valid) {
    info.bits = bits;
    info.align = align;
    info.value_depth = field_depth + 1;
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
    std::string name, const std::vector<std::pair<std::string, std::int64_t>>& variants,
    TypeId underlying) const {
  return enum_type(name, name, variants, underlying);
}

TypeId TypeTable::enum_type(
    std::string key, std::string display_name,
    const std::vector<std::pair<std::string, std::int64_t>>& variants) const {
  return enum_type(std::move(key), std::move(display_name), variants, int_type());
}

TypeId TypeTable::enum_type(
    std::string key, std::string display_name,
    const std::vector<std::pair<std::string, std::int64_t>>& variants,
    TypeId underlying) const {
  return enum_type(std::move(key), std::move(display_name), variants, underlying, Span{});
}

TypeId TypeTable::enum_type(
    std::string key, std::string display_name,
    const std::vector<std::pair<std::string, std::int64_t>>& variants,
    TypeId underlying, Span decl_span) const {
  const auto found = named_types_.find(key);
  if (found != named_types_.end()) return found->second;

  const auto is_underlying = [&](TypeId id) {
    switch (kind(id)) {
      case TypeKind::Byte:
      case TypeKind::Char:
      case TypeKind::Short:
      case TypeKind::UShort:
      case TypeKind::Int:
      case TypeKind::UInt:
      case TypeKind::Long:
      case TypeKind::ULong: return true;
      default: return false;
    }
  };
  const TypeId base = is_underlying(underlying) ? unqualified(underlying) : int_type();
  const TypeInfo& layout = this->info(base);

  TypeInfo info;
  info.kind = TypeKind::Enum;
  info.name = display_name;
  info.underlying = base;
  info.decl_span = decl_span;
  info.bits = layout.bits;
  info.align = layout.align;
  info.variants.reserve(variants.size());
  for (const auto& [variant_name, value] : variants) {
    info.variants.push_back({variant_name, value});
  }

  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  named_types_.emplace(std::move(key), id);
  return id;
}

void TypeTable::set_enum_variants(
    TypeId id, const std::vector<std::pair<std::string, std::int64_t>>& variants) const {
  const TypeId base = unqualified(id);
  if (!valid(base) || kind(base) != TypeKind::Enum) return;
  TypeInfo& info = types_[base.value()];
  info.variants.clear();
  info.variants.reserve(variants.size());
  for (const auto& [variant_name, value] : variants) {
    info.variants.push_back({variant_name, value});
  }
}

TypeId TypeTable::function_pointer_type(const std::vector<TypeId>& params,
                                           TypeId return_type, bool is_unsafe,
                                           bool is_noexcept,
                                           const std::vector<CallableParamMode>& param_modes) const {
  std::vector<CallableParamMode> modes(param_modes.begin(), param_modes.end());
  if (modes.size() != params.size()) modes.resize(params.size(), CallableParamMode::Value);
  std::string key = "function-pointer:" + std::to_string(return_type.value()) + ":" +
                    (is_unsafe ? "1" : "0") + ":" + (is_noexcept ? "1" : "0") + ":" +
                    std::to_string(params.size());
  for (std::size_t i = 0; i < params.size(); ++i) {
    key += ":" + std::to_string(params[i].value()) + ":" +
           std::to_string(static_cast<int>(modes[i]));
  }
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
  info.param_modes = std::move(modes);
  info.contains_infer = contains_infer(return_type);
  for (TypeId param : params) {
    info.fields.push_back({std::string(), param, 0, false});
    info.contains_infer = info.contains_infer || contains_infer(param);
  }
  const TypeId id{static_cast<std::uint32_t>(types_.size())};
  types_.push_back(std::move(info));
  callable_types_.emplace(key, id);
  return id;
}

TypeId TypeTable::delegate_type(const std::vector<TypeId>& params, TypeId return_type,
                                bool is_unsafe, bool is_noexcept,
                                const std::vector<CallableParamMode>& param_modes) const {
  std::vector<CallableParamMode> modes(param_modes.begin(), param_modes.end());
  if (modes.size() != params.size()) modes.resize(params.size(), CallableParamMode::Value);
  std::string key = "delegate:" + std::to_string(return_type.value()) + ":" +
                    (is_unsafe ? "1" : "0") + ":" + (is_noexcept ? "1" : "0") + ":" +
                    std::to_string(params.size());
  for (std::size_t i = 0; i < params.size(); ++i) {
    key += ":" + std::to_string(params[i].value()) + ":" +
           std::to_string(static_cast<int>(modes[i]));
  }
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
  info.param_modes = std::move(modes);
  info.contains_infer = contains_infer(return_type);
  for (TypeId param : params) {
    info.fields.push_back({std::string(), param, 0, false});
    info.contains_infer = info.contains_infer || contains_infer(param);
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
  info.name = std::string(types_[interface_type.value()].name);
  info.element = interface_type;
  info.contains_infer = contains_infer(interface_type);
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
  // Heap object: { strong/weak/borrow header: 16 bytes, fields... }; the TypeId itself is
  // the pointer handle. `class_type` creates ordinary classes only.
  info.borrow_bits = 32;
  info.borrow_offset = 8;
  info.gate_offset = 0;
  std::uint64_t offset = 16;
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
       offset > std::numeric_limits<std::uint32_t>::max() ||
       offset > std::numeric_limits<std::uint32_t>::max() / 8u)) {
    valid_layout = false;
  }
  if (valid_layout) final_bits = offset * 8;
  info.layout_valid = valid_layout;
  if (valid_layout) {
    info.object_bits = static_cast<std::uint32_t>(final_bits);
    info.object_align = object_align;
  } else {
    info.fields.clear();
    info.object_bits = 0;
    info.borrow_offset = 0;
    info.gate_offset = 0;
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
    // Handle layout: the heap object starts with a 16-byte header; fields follow.
    info.bits = pointer_bits_;
    info.align = pointer_align_;
    info.object_bits = 16 * 8;
    info.object_align = pointer_align_;
    info.borrow_bits = 32;
    info.borrow_offset = 8;
    info.gate_offset = 0;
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
  bool has_infer = false;
  std::uint32_t field_depth = 0;
  for (const StructFieldSpec& spec : fields) {
    has_infer = has_infer || contains_infer(spec.type);
    field_depth = std::max(field_depth, this->info(spec.type).value_depth);
  }
  if (has_infer) {
    info.contains_infer = true;
    info.layout_valid = false;
    info.is_complete = false;
    info.bits = 0;
    info.align = 1;
    info.value_depth = field_depth + 1;
    for (const StructFieldSpec& spec : fields) {
      info.fields.push_back({spec.name, spec.type, 0, spec.is_private, spec.is_weak,
                             spec.is_const});
    }
    return;
  }
  info.contains_infer = false;
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  info.layout_valid =
      compute_struct_layout(*this, fields, packed, explicit_align, info.fields, bits, align);
  if (info.layout_valid) {
    info.bits = bits;
    info.align = align;
    info.value_depth = field_depth + 1;
  } else {
    info.fields.clear();
    info.bits = 0;
    info.align = 1;
    info.value_depth = 0;
  }
  info.is_complete = info.layout_valid;
}

void TypeTable::complete_class(TypeId id, const std::vector<StructFieldSpec>& fields,
                               bool is_shared) const {
  TypeInfo& info = types_[id.value()];
  info.kind = TypeKind::Class;
  info.fields.clear();
  info.is_shared = is_shared;
  bool has_infer = false;
  for (const StructFieldSpec& spec : fields) {
    has_infer = has_infer || contains_infer(spec.type);
  }
  if (has_infer) {
    info.contains_infer = true;
    info.layout_valid = false;
    info.is_complete = false;
    info.bits = pointer_bits_;
    info.align = pointer_align_;
    info.object_bits = 0;
    info.object_align = pointer_align_;
    info.borrow_bits = 32;
    info.borrow_offset = is_shared ? 4 : 8;
    info.gate_offset = is_shared ? 8 : 0;
    for (const StructFieldSpec& spec : fields) {
      info.fields.push_back({spec.name, spec.type, 0, spec.is_private, spec.is_weak,
                             spec.is_const});
    }
    return;
  }
  info.contains_infer = false;
  info.borrow_bits = 32;
  // Header: [strong:u32 | weak:u32 | borrow:u32 | flags:u32] for a normal class, or
  // [strong:u32 | borrow:u32 | gate:u64] for a shared class. Fields start at offset 16.
  info.borrow_offset = is_shared ? 4 : 8;
  info.gate_offset = is_shared ? 8 : 0;
  std::uint64_t offset = 16;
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
       offset > std::numeric_limits<std::uint32_t>::max() ||
       offset > std::numeric_limits<std::uint32_t>::max() / 8u)) {
    valid_layout = false;
  }
  if (valid_layout) final_bits = offset * 8;
  info.layout_valid = valid_layout;
  if (valid_layout) {
    info.object_bits = static_cast<std::uint32_t>(final_bits);
    info.object_align = object_align;
  } else {
    info.fields.clear();
    info.object_bits = 0;
    info.borrow_offset = 0;
    info.gate_offset = 0;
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
  bool has_infer = false;
  std::uint32_t payload_depth = 0;
  for (const VariantAlt& alt : alternatives) {
    for (TypeId payload : alt.payload) {
      if (contains_infer(payload)) has_infer = true;
      payload_depth = std::max(payload_depth, this->info(payload).value_depth);
    }
  }
  if (has_infer) {
    info.contains_infer = true;
    info.alternatives = alternatives;
    for (VariantAlt& alt : info.alternatives) {
      alt.payload_offsets.assign(alt.payload.size(), 0);
    }
    info.layout_valid = false;
    info.is_complete = false;
    info.bits = 0;
    info.align = 1;
    info.payload_offset = 0;
    info.value_depth = payload_depth + 1;
    return;
  }
  info.contains_infer = false;
  std::uint64_t max_payload_size = 0;
  std::uint32_t max_payload_align = 1;
  bool valid_layout = true;
  bool payload_pending = false;
  for (const VariantAlt& alt : alternatives) {
    VariantAlt lowered = alt;
    std::uint64_t offset = 0;
    std::uint32_t align = 1;
    lowered.payload_offsets.clear();
    for (TypeId payload : alt.payload) {
      const TypeInfo& type = this->info(payload);
      if (!type.layout_valid || !storage_layout_ready(type)) {
        payload_pending = true;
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
    info.value_depth = payload_depth + 1;
  } else if (payload_pending) {
    // A payload aggregate is declared but not laid out yet (for example a Result/Option
    // instantiated from an interface method signature before aggregate bodies complete).
    // Keep the alternatives so uses that only need the alternative list work, and let
    // refresh_incomplete_variants complete the layout once the payloads are ready.
    info.alternatives = alternatives;
    for (VariantAlt& alt : info.alternatives) {
      alt.payload_offsets.assign(alt.payload.size(), 0);
    }
    info.payload_offset = 0;
    info.bits = 0;
    info.value_depth = payload_depth + 1;
  } else {
    info.value_depth = 0;
    info.alternatives.clear();
    info.payload_offset = 0;
    info.bits = 0;
  }
  info.is_complete = valid_layout;
}

void TypeTable::refresh_incomplete_variants() const {
  for (std::size_t i = 0; i < types_.size(); ++i) {
    TypeInfo& info = types_[i];
    if (info.kind != TypeKind::Variant || info.is_complete || info.contains_infer) continue;
    if (info.alternatives.empty()) continue;
    const std::vector<VariantAlt> alternatives = info.alternatives;
    complete_variant(TypeId{static_cast<std::uint32_t>(i)}, alternatives);
  }
}

TypeId TypeTable::variant_type(std::string key, std::string display_name,
                                const std::vector<VariantAlt>& alternatives) const {
  if (const auto found = named_types_.find(key); found != named_types_.end()) {
    const TypeId existing = found->second;
    // A variant first requested before its payload aggregates were laid out is cached
    // incomplete with no alternatives; complete it again once the payloads are ready.
    if (!types_[existing.value()].is_complete &&
        !types_[existing.value()].contains_infer) {
      complete_variant(existing, alternatives);
    }
    return existing;
  }
  const TypeId id = declare_variant(key, display_name);
  complete_variant(id, alternatives);
  return id;
}

bool TypeTable::is_nullable_niche(TypeId id) const {
  if (!valid(id)) return false;
  const TypeId base = unqualified(id);
  switch (kind(base)) {
    case TypeKind::Class:
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::FunctionPointer:
    case TypeKind::Delegate:
    case TypeKind::DynamicArray:
    case TypeKind::Pointer: return true;
    default: return false;
  }
}

TypeId TypeTable::niche_variant_type(std::string key, std::string display_name,
                                     const std::vector<VariantAlt>& alternatives,
                                     TypeId element) const {
  if (const auto found = named_types_.find(key); found != named_types_.end()) {
    return found->second;
  }
  const TypeId id = declare_variant(key, display_name);
  TypeInfo& info = types_[id.value()];
  info.kind = TypeKind::Variant;
  info.alternatives = alternatives;
  for (VariantAlt& alt : info.alternatives) {
    alt.payload_offsets.assign(alt.payload.size(), 0);
  }
  const TypeInfo& payload = this->info(element);
  info.is_niche_variant = true;
  info.element = element;
  info.payload_offset = 0;
  info.contains_infer = contains_infer(element) || payload.contains_infer;
  info.layout_valid = !info.contains_infer && payload.layout_valid;
  info.bits = info.contains_infer ? 0 : payload.bits;
  info.align = payload.align;
  info.is_complete = info.layout_valid;
  return id;
}
}  // namespace muc
