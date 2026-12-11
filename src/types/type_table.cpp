// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      TypeTable construction, queries, and conversion rules
// not:       composite type construction (type_table_construct.cpp)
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
  // Top-level const is dropped on copy for value types. A class/interface handle's const is
  // a view-level qualifier, not a const value: widening it to a mutable view implicitly
  // would bypass the readonly rule (11 S11.1.R02.4).
  if (is_const(from) && unqualified(from) == to &&
      !is_class(to) && !is_interface_value(to)) {
    return true;
  }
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
