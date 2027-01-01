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
  TypeInfo error_info;
  error_info.kind = TypeKind::Error;
  error_info.name = "<error>";
  types_.push_back(std::move(error_info));
  // Scalar widths/signedness come from config/builtin_layout.hpp so the directive evaluator
  // and the type table share one definition.
  const auto add_builtin = [&](TypeKind kind, std::string_view name) {
    const auto layout =
        builtin_layout(name, target.pointer_bits, target.pointer_align, true);
    assert(layout.has_value());
    const BuiltinLayout value = layout.value_or(BuiltinLayout{});
    TypeInfo info;
    info.kind = kind;
    info.bits = value.bits;
    info.align = value.align;
    info.name = std::string(name);
    types_.push_back(std::move(info));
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
  TypeInfo self_info;
  self_info.kind = TypeKind::Self;
  self_info.name = "Self";
  types_.push_back(std::move(self_info));
  type_info_ = TypeId{static_cast<std::uint32_t>(types_.size())};
  TypeInfo type_info;
  type_info.kind = TypeKind::TypeInfo;
  type_info.name = "type_info";
  type_info.bits = pointer_bits_;
  type_info.align = pointer_align_;
  types_.push_back(std::move(type_info));
  // The single exception root and the language-provided concrete exception classes.
  exception_interface_ = interface_type("Exception", "Exception");
  index_exception_ = class_type("IndexException", {});
  key_exception_ = class_type("KeyException", {});
  null_reference_exception_ = class_type("NullReferenceException", {});
  type_cast_exception_ = class_type("TypeCastException", {});
  borrow_conflict_exception_ = class_type("BorrowConflictException", {});
  weak_exception_ = class_type("WeakExpiredException", {});
  invalid_operation_exception_ = class_type("InvalidOperationException", {});
  arithmetic_exception_ = class_type("ArithmeticException", {});
  out_of_memory_exception_ = class_type("OutOfMemoryException", {});
  thread_start_exception_ = class_type("ThreadStartException", {});
  stack_overflow_exception_ = class_type("StackOverflowException", {});
  // Built-in concrete exceptions are const throwables (decisions 109/164).
  for (TypeId exception :
       {index_exception_, key_exception_, null_reference_exception_, type_cast_exception_,
        borrow_conflict_exception_, weak_exception_, invalid_operation_exception_,
        arithmetic_exception_, out_of_memory_exception_, thread_start_exception_,
        stack_overflow_exception_}) {
    mark_const_decl(exception);
  }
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

void TypeTable::mark_contains_infer(TypeId id) const {
  if (valid(id)) types_[id.value()].contains_infer = true;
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
  wrapper.contains_infer = contains_infer(base);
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
      const bool overflowed =
          element.bits != 0 && type.length != 0 &&
          element.bits > std::numeric_limits<std::uint64_t>::max() / type.length;
      if (overflowed) {
        type.bits = 0;
        type.layout_valid = false;
      } else {
        type.bits = element.bits * type.length;
        type.align = element.align;
        type.is_complete = true;
        type.value_depth = element.value_depth + 1;
      }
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

TypeId TypeTable::enum_underlying(TypeId id) const {
  const TypeId base = unqualified(id);
  if (!valid(base) || kind(base) != TypeKind::Enum) return base;
  const TypeId underlying = types_[base.value()].underlying;
  return underlying.valid() ? underlying : int_type();
}

bool TypeTable::is_signed_enum(TypeId id) const {
  const TypeId base = unqualified(id);
  if (!valid(base) || kind(base) != TypeKind::Enum) return false;
  return is_signed_integer(enum_underlying(base));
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
  // `const T` is a view over the same storage; lifecycle follows the underlying type.
  if (is_const(id)) return needs_lifecycle(unqualified(id), visiting);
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
  } else if (!(k == TypeKind::Union && info(id).is_unsafe_union)) {
    // An unsafe union is raw storage: the compiler does not track an active member and
    // never auto-retains/releases/derives lifecycle for its fields.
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
                        is_weak(to) || is_dynamic_array(to) || is_class(to) ||
                        is_interface_value(to))) {
    return true;
  }
  if (is_class(from) && is_weak(to)) return info(to).element == from;

  // Numeric widening initializes a fresh value, including a const-qualified target (R1).
  to = unqualified(to);
  const TypeKind from_kind = kind(from);
  const TypeKind to_kind = kind(to);
  // Any integer widens to a floating-point type by value range, accepting precision loss.
  if (is_integer(from) && is_float(to)) return true;
  if (is_float(from)) {
    // float → double is the only implicit floating-point widening; double → float and
    // float → integer are never implicit.
    return from_kind == TypeKind::Float && to_kind == TypeKind::Double;
  }
  if (!is_integer(from) || !is_integer(to)) return false;
  // Integer → integer is decided by value range: same signedness requires S ≤ T; an
  // unsigned source needs a strictly wider signed target; signed → unsigned never.
  const std::uint64_t from_bits = info(from).bits;
  const std::uint64_t to_bits = info(to).bits;
  const bool from_signed = is_signed_integer(from);
  const bool to_signed = is_signed_integer(to);
  if (from_signed == to_signed) return from_bits <= to_bits;
  if (!from_signed && to_signed) return from_bits < to_bits;
  return false;
}

TypeId TypeTable::common_numeric_type(TypeId a, TypeId b) const {
  a = unqualified(a);
  b = unqualified(b);
  if (!valid(a) || !valid(b)) return {};
  if (a == b) return a;
  if (!is_numeric(a) || !is_numeric(b)) return {};
  const bool a_to_b = implicitly_convertible(a, b);
  const bool b_to_a = implicitly_convertible(b, a);
  if (a_to_b && b_to_a) {
    // Equal value range: prefer the pointer-width form when one side is isize/usize (R2).
    if (kind(a) == TypeKind::ISize || kind(a) == TypeKind::USize) return a;
    if (kind(b) == TypeKind::ISize || kind(b) == TypeKind::USize) return b;
    return a;
  }
  if (b_to_a) return a;  // a represents every b value: a is the wider side.
  if (a_to_b) return b;  // b represents every a value: b is the wider side.
  return {};  // both directions unsafe: incompatible (int ↔ uint, long ↔ ulong)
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
  if (is_dynamic_array(from) && is_dynamic_array(to) &&
      unqualified(info(from).element) == unqualified(info(to).element)) {
    return true;
  }
  if (kind(from) == TypeKind::Array && kind(to) == TypeKind::Array &&
      info(from).length == info(to).length &&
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

bool TypeTable::integer_value_fits(TypeId id, std::int64_t value) const {
  const TypeId base = unqualified(id);
  if (!valid(base) || !is_integer(base)) return false;
  const TypeInfo& type = info(base);
  if (is_signed_integer(base)) {
    if (type.bits >= 64) return true;
    const std::int64_t low = -(std::int64_t{1} << (type.bits - 1));
    const std::int64_t high = (std::int64_t{1} << (type.bits - 1)) - 1;
    return value >= low && value <= high;
  }
  if (value < 0) return false;
  if (type.bits >= 64) return true;
  return static_cast<std::uint64_t>(value) <= (std::uint64_t{1} << type.bits) - 1;
}
}  // namespace muc
