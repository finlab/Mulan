// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      type traits used by constraints and interfaces
// not:       type construction or layout
// pass:      sema → hir
// concept:   type traits

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

bool HirBuilder::type_copyable(TypeId type,
                               std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_const(type)) return type_copyable(types_.unqualified(type), seen);
  if (types_.is_void(type)) return false;
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      if (types_.info(type).is_nocopy) return false;
      bool has_dtor = dtor_ids_.contains(type.value());
      bool has_copy = copy_ctor_ids_.contains(type.value());
      bool has_move = move_ctor_ids_.contains(type.value());
      bool has_copy_assign = copy_assign_ids_.contains(type.value());
      bool has_move_assign = move_assign_ids_.contains(type.value());
      if (!has_dtor && !has_copy && !has_move && !has_copy_assign && !has_move_assign) {
        // Declaration-phase instantiation (for example a field type) may run before the
        // hook tables are populated: inspect the declaration's own lifecycle methods.
        if (const ast::StructDecl* declaration = find_struct_declaration(type);
            declaration != nullptr) {
          if (declaration->is_nocopy) return false;
          for (const ast::FuncDecl* method : declaration->methods) {
            if (method == nullptr) continue;
            has_dtor = has_dtor || method->is_destructor;
            has_copy = has_copy || method->is_copy_constructor;
            has_move = has_move || method->is_move_constructor;
            has_copy_assign = has_copy_assign || method->is_copy_assignment;
            has_move_assign = has_move_assign || method->is_move_assignment;
          }
        }
      }
      if (has_dtor || has_copy || has_move || has_copy_assign || has_move_assign) {
        return has_copy;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!field_copyable(field.type, seen)) return false;
      }
      // A member that declares hooks still copies through the derived operation
      // (S07.4.R07.2); a member shape the derived operation cannot handle yet makes the
      // whole aggregate non-copyable here instead of byte-copying it.
      if (member_hooks_needed(type, false, false) &&
          !derived_hook_supported(type, false, false)) {
        return false;
      }
      return true;
    }
    case TypeKind::Union:
      // Unsafe unions are raw storage with no automatic lifecycle; copying one bitwise in
      // safe code would duplicate RC handles. Manual-lifecycle containers own them.
      if (types_.info(type).is_unsafe_union) return false;
      // Defensive: decision 91 rejects such members at declaration; keep derived
      // operations off an erroneous union during error recovery.
      if (union_has_lifecycle_members(type)) return false;
      for (const StructField& field : types_.info(type).fields) {
        if (!field_copyable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!field_copyable(payload, seen)) return false;
        }
      }
      // A hook-bearing payload copies through the derived tag-dispatch copy operation
      // (S07.4.R07.2); reject a payload shape that is not derived yet.
      if (member_hooks_needed(type, false, false) &&
          !derived_hook_supported(type, false, false)) {
        return false;
      }
      return true;
    // S02.2.R06.2: a static array is copyable when its element type is copyable.
    case TypeKind::Array: return type_copyable(types_.info(type).element, seen);
    default: return true;
  }
}

bool HirBuilder::field_copyable(TypeId type,
                                std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.kind(type) == TypeKind::Array) {
    return field_copyable(types_.info(type).element, seen);
  }
  return type_copyable(type, seen);
}

bool HirBuilder::type_has_user_destructor(
    TypeId type, std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return false;
  if (!seen.insert(type.value()).second) return false;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      if (dtor_ids_.contains(type.value())) return true;
      for (const StructField& field : types_.info(type).fields) {
        if (type_has_user_destructor(field.type, seen)) return true;
      }
      return false;
    }
    case TypeKind::Union:
      if (types_.info(type).is_unsafe_union) return false;
      for (const StructField& field : types_.info(type).fields) {
        if (type_has_user_destructor(field.type, seen)) return true;
      }
      return false;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (type_has_user_destructor(payload, seen)) return true;
        }
      }
      return false;
    case TypeKind::Array:
      return type_has_user_destructor(types_.info(type).element, seen);
    default: return false;
  }
}

bool HirBuilder::type_movable(TypeId type,
                              std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_void(type)) return false;
  if (types_.is_elements(type)) return false;
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      if (types_.info(type).is_nomove) return false;
      bool has_dtor = dtor_ids_.contains(type.value());
      bool has_copy = copy_ctor_ids_.contains(type.value());
      bool has_move = move_ctor_ids_.contains(type.value());
      bool has_copy_assign = copy_assign_ids_.contains(type.value());
      bool has_move_assign = move_assign_ids_.contains(type.value());
      if (!has_dtor && !has_copy && !has_move && !has_copy_assign && !has_move_assign) {
        // Declaration-phase instantiation (for example a field type) may run before the
        // hook tables are populated: inspect the declaration's own lifecycle methods.
        if (const ast::StructDecl* declaration = find_struct_declaration(type);
            declaration != nullptr) {
          if (declaration->is_nomove) return false;
          for (const ast::FuncDecl* method : declaration->methods) {
            if (method == nullptr) continue;
            has_dtor = has_dtor || method->is_destructor;
            has_copy = has_copy || method->is_copy_constructor;
            has_move = has_move || method->is_move_constructor;
            has_copy_assign = has_copy_assign || method->is_copy_assignment;
            has_move_assign = has_move_assign || method->is_move_assignment;
          }
        }
      }
      if (has_dtor || has_copy || has_move || has_copy_assign || has_move_assign) {
        return has_move;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_movable(field.type, seen)) return false;
      }
      // Moving through a derived operation calls member move hooks (S07.4.R07.3); reject a
      // member shape the derived operation cannot handle instead of bit-transferring it.
      if (member_hooks_needed(type, true, false) &&
          !derived_hook_supported(type, true, false)) {
        return false;
      }
      return true;
    }
    case TypeKind::Union:
      if (types_.info(type).is_unsafe_union) return false;
      // Defensive guard for erroneous unions (decision 91 rejects such members).
      if (union_has_lifecycle_members(type)) return false;
      for (const StructField& field : types_.info(type).fields) {
        if (!type_movable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!type_movable(payload, seen)) return false;
        }
      }
      if (member_hooks_needed(type, true, false) &&
          !derived_hook_supported(type, true, false)) {
        return false;
      }
      return true;
    case TypeKind::Array: return type_movable(types_.info(type).element, seen);
    default: return true;
  }
}

bool HirBuilder::type_has_default(TypeId type,
                                  std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_void(type)) return false;
  if (types_.is_elements(type)) return false;
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      if (types_.info(type).is_elements) return false;
      if (const auto ctors = ctor_lists_.find(type.value()); ctors != ctor_lists_.end()) {
        for (FuncId ctor : ctors->second) {
          if (unit_.function(ctor).params.size() == 1) return true;
        }
        return false;
      }
      const bool manual = dtor_ids_.contains(type.value()) ||
                          copy_ctor_ids_.contains(type.value()) ||
                          move_ctor_ids_.contains(type.value()) ||
                          copy_assign_ids_.contains(type.value()) ||
                          move_assign_ids_.contains(type.value());
      if (manual) return false;
      for (const StructField& field : types_.info(type).fields) {
        if (!type_has_default(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Class: {
      const auto ctors = ctor_lists_.find(type.value());
      if (ctors == ctor_lists_.end()) return false;
      for (FuncId ctor : ctors->second) {
        if (unit_.function(ctor).params.size() == 1) return true;
      }
      return false;
    }
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::Weak: return false;
    case TypeKind::Union: return true;
    case TypeKind::Variant: {
      const auto& alternatives = types_.info(type).alternatives;
      if (alternatives.empty()) return true;
      for (TypeId payload : alternatives.front().payload) {
        if (!type_has_default_value(payload, seen)) return false;
      }
      return true;
    }
    case TypeKind::Array: return type_has_default(types_.info(type).element, seen);
    default: return true;
  }
}

bool HirBuilder::type_has_default_value(TypeId type,
                                        std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_void(type)) return false;
  if (types_.is_elements(type)) return false;
  if (types_.is_const(type)) {
    return type_has_default_value(types_.unqualified(type), seen);
  }
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Class:
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::Weak: return true;
    case TypeKind::Struct: {
      if (types_.info(type).is_elements) return false;
      if (const auto ctors = ctor_lists_.find(type.value());
          ctors != ctor_lists_.end()) {
        for (FuncId ctor : ctors->second) {
          if (unit_.function(ctor).params.size() == 1) return true;
        }
        return false;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_has_default_value(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Variant: {
      const auto& alternatives = types_.info(type).alternatives;
      if (alternatives.empty()) return true;
      for (TypeId payload : alternatives.front().payload) {
        if (!type_has_default_value(payload, seen)) return false;
      }
      return true;
    }
    case TypeKind::Array:
      return type_has_default_value(types_.info(type).element, seen);
    default: return type_has_default(type, seen);
  }
}

bool HirBuilder::type_is_pod(TypeId type,
                             std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_const(type)) return type_is_pod(types_.unqualified(type), seen);
  if (types_.is_void(type)) return false;
  if (is_string_type(type)) return false;
  if (types_.is_elements(type)) return false;
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      if (types_.info(type).is_nocopy || types_.info(type).is_nomove) return false;
      if (dtor_ids_.contains(type.value()) || copy_ctor_ids_.contains(type.value()) ||
          move_ctor_ids_.contains(type.value()) ||
          copy_assign_ids_.contains(type.value()) ||
          move_assign_ids_.contains(type.value())) {
        return false;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_is_pod(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Union:
      if (types_.info(type).is_unsafe_union) return false;
      for (const StructField& field : types_.info(type).fields) {
        if (!type_is_pod(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Array: return type_is_pod(types_.info(type).element, seen);
    case TypeKind::Enum:
    case TypeKind::Bool:
    case TypeKind::Byte:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::UShort:
    case TypeKind::Int:
    case TypeKind::UInt:
    case TypeKind::Long:
    case TypeKind::ULong:
    case TypeKind::Float:
    case TypeKind::Double:
    case TypeKind::USize:
    case TypeKind::ISize:
    case TypeKind::Pointer:
    case TypeKind::FunctionPointer:
    case TypeKind::TypeInfo: return true;
    default: return false;
  }
}

bool HirBuilder::zero_representation_valid(
    TypeId type, std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  type = types_.unqualified(type);
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Enum: {
      for (const EnumVariant& variant : types_.info(type).variants) {
        if (variant.value == 0) return true;
      }
      return false;
    }
    case TypeKind::Array:
      return zero_representation_valid(types_.info(type).element, seen);
    case TypeKind::Struct: {
      for (const StructField& field : types_.info(type).fields) {
        if (!zero_representation_valid(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Union: {
      // A union is zero-valid when at least one member accepts the all-zero bytes.
      for (const StructField& field : types_.info(type).fields) {
        if (zero_representation_valid(field.type, seen)) return true;
      }
      return false;
    }
    case TypeKind::Bool:
    case TypeKind::Byte:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::UShort:
    case TypeKind::Int:
    case TypeKind::UInt:
    case TypeKind::Long:
    case TypeKind::ULong:
    case TypeKind::Float:
    case TypeKind::Double:
    case TypeKind::USize:
    case TypeKind::ISize:
    case TypeKind::Pointer:
    case TypeKind::FunctionPointer:
    case TypeKind::TypeInfo: return true;
    default: return false;
  }
}

bool HirBuilder::type_nothrow_moveable(
    TypeId type, std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  {
    std::unordered_set<std::uint32_t> movable_seen;
    if (!type_movable(type, movable_seen)) return false;
  }
  {
    std::unordered_set<std::uint32_t> pod_seen;
    if (type_is_pod(type, pod_seen)) return true;
  }
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      const bool manual = dtor_ids_.contains(type.value()) ||
                          copy_ctor_ids_.contains(type.value()) ||
                          move_ctor_ids_.contains(type.value()) ||
                          copy_assign_ids_.contains(type.value()) ||
                          move_assign_ids_.contains(type.value());
      if (manual) {
        const auto move = move_ctor_ids_.find(type.value());
        const auto assign = move_assign_ids_.find(type.value());
        return move != move_ctor_ids_.end() && assign != move_assign_ids_.end() &&
               unit_.function(move->second).is_noexcept &&
               unit_.function(assign->second).is_noexcept;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_nothrow_moveable(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (!type_nothrow_moveable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!type_nothrow_moveable(payload, seen)) return false;
        }
      }
      return true;
    case TypeKind::Array: return type_nothrow_moveable(types_.info(type).element, seen);
    default: return true;
  }
}

bool HirBuilder::type_nothrow_default(
    TypeId type, std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  {
    std::unordered_set<std::uint32_t> default_seen;
    if (!type_has_default(type, default_seen)) return false;
  }
  {
    std::unordered_set<std::uint32_t> pod_seen;
    if (type_is_pod(type, pod_seen)) return true;
  }
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      const bool manual = dtor_ids_.contains(type.value()) ||
                          copy_ctor_ids_.contains(type.value()) ||
                          move_ctor_ids_.contains(type.value()) ||
                          copy_assign_ids_.contains(type.value()) ||
                          move_assign_ids_.contains(type.value());
      if (manual) {
        const auto ctors = ctor_lists_.find(type.value());
        if (ctors == ctor_lists_.end()) return false;
        for (FuncId ctor : ctors->second) {
          if (unit_.function(ctor).params.size() == 1) {
            return unit_.function(ctor).is_noexcept;
          }
        }
        return false;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!type_nothrow_default(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Class: return false;
    case TypeKind::Variant: {
      const auto& alternatives = types_.info(type).alternatives;
      if (alternatives.empty()) return true;
      for (TypeId payload : alternatives.front().payload) {
        if (!type_nothrow_default(payload, seen)) return false;
      }
      return true;
    }
    case TypeKind::Array: return type_nothrow_default(types_.info(type).element, seen);
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::Weak: return false;
    default: return true;
  }
}

bool HirBuilder::type_nothrow_assignable(
    TypeId type, std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  {
    std::unordered_set<std::uint32_t> pod_seen;
    if (type_is_pod(type, pod_seen)) return true;
  }
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      const bool manual = dtor_ids_.contains(type.value()) ||
                          copy_ctor_ids_.contains(type.value()) ||
                          move_ctor_ids_.contains(type.value()) ||
                          copy_assign_ids_.contains(type.value()) ||
                          move_assign_ids_.contains(type.value());
      if (manual) {
        const auto copy = copy_assign_ids_.find(type.value());
        const auto move = move_assign_ids_.find(type.value());
        if (copy == copy_assign_ids_.end() || move == move_assign_ids_.end()) {
          return false;
        }
        return unit_.function(copy->second).is_noexcept &&
               unit_.function(move->second).is_noexcept;
      }
      // `replace` moves out and move-assigns the slot; a derived `nomove` struct has no
      // move assignment (S10.6.R03), so the predicate is false instead of vacuously true.
      if (types_.info(type).is_nomove) return false;
      for (const StructField& field : types_.info(type).fields) {
        if (!type_nothrow_assignable(field.type, seen)) return false;
      }
      return true;
    }
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (!type_nothrow_assignable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!type_nothrow_assignable(payload, seen)) return false;
        }
      }
      return true;
    case TypeKind::Array: return type_nothrow_assignable(types_.info(type).element, seen);
    default: return true;
  }
}

bool HirBuilder::type_mentions_self_impl(
    TypeId type, std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return false;
  if (type == types_.self_type()) return true;
  if (types_.is_const(type)) {
    return type_mentions_self_impl(types_.unqualified(type), seen);
  }
  if (!seen.insert(type.value()).second) return false;
  const TypeKind kind = types_.kind(type);
  if (types_.is_pointer(type) || types_.is_dynamic_array(type) || types_.is_weak(type) ||
      types_.is_elements(type) || kind == TypeKind::Array) {
    return type_mentions_self_impl(types_.info(type).element, seen);
  }
  if (kind == TypeKind::FunctionPointer || kind == TypeKind::Delegate) {
    if (type_mentions_self_impl(types_.info(type).element, seen)) return true;
    for (const StructField& field : types_.info(type).fields) {
      if (type_mentions_self_impl(field.type, seen)) return true;
    }
    return false;
  }
  const auto instance = generic_instance_args_.find(type.value());
  if (instance != generic_instance_args_.end()) {
    for (TypeId argument : instance->second.type_arguments) {
      if (type_mentions_self_impl(argument, seen)) return true;
    }
  }
  switch (kind) {
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (type_mentions_self_impl(payload, seen)) return true;
        }
      }
      return false;
    case TypeKind::Struct:
    case TypeKind::Union:
    case TypeKind::Class:
      for (const StructField& field : types_.info(type).fields) {
        if (type_mentions_self_impl(field.type, seen)) return true;
      }
      return false;
    default: return false;
  }
}

bool HirBuilder::type_mentions_self(TypeId type) const {
  std::unordered_set<std::uint32_t> seen;
  return type_mentions_self_impl(type, seen);
}

TypeId HirBuilder::substitute_self_type(TypeId type, TypeId concrete) {
  if (!types_.valid(type) || types_.is_error(type)) return type;
  if (type == types_.self_type()) return concrete;
  if (types_.is_const(type)) {
    const TypeId base = types_.unqualified(type);
    const TypeId substituted = substitute_self_type(base, concrete);
    return substituted == base ? type : types_.const_type(substituted);
  }
  const TypeKind kind = types_.kind(type);
  if (kind == TypeKind::Pointer) {
    const TypeId element = types_.info(type).element;
    const TypeId substituted = substitute_self_type(element, concrete);
    return substituted == element ? type : types_.pointer_to(substituted);
  }
  if (kind == TypeKind::DynamicArray) {
    const TypeId element = types_.info(type).element;
    const TypeId substituted = substitute_self_type(element, concrete);
    return substituted == element ? type : types_.dynamic_array_of(substituted);
  }
  if (kind == TypeKind::Array) {
    const TypeId element = types_.info(type).element;
    const TypeId substituted = substitute_self_type(element, concrete);
    return substituted == element ? type
                                  : types_.array_of(substituted, types_.info(type).length);
  }
  if (types_.is_elements(type)) {
    const TypeId element = types_.info(type).element;
    const TypeId substituted = substitute_self_type(element, concrete);
    return substituted == element ? type : types_.elements_type(substituted);
  }
  if (types_.is_weak(type)) {
    const TypeId element = types_.info(type).element;
    const TypeId substituted = substitute_self_type(element, concrete);
    return substituted == element ? type : types_.weak_to(substituted);
  }
  if (kind == TypeKind::FunctionPointer || kind == TypeKind::Delegate) {
    const TypeInfo& info = types_.info(type);
    bool changed = false;
    std::vector<TypeId> params;
    params.reserve(info.fields.size());
    for (const StructField& field : info.fields) {
      const TypeId substituted = substitute_self_type(field.type, concrete);
      changed = changed || substituted != field.type;
      params.push_back(substituted);
    }
    const TypeId return_type = substitute_self_type(info.element, concrete);
    changed = changed || return_type != info.element;
    if (!changed) return type;
    if (kind == TypeKind::FunctionPointer) {
      return types_.function_pointer_type(params, return_type, info.is_unsafe,
                                          info.is_noexcept, info.param_modes);
    }
    return types_.delegate_type(params, return_type, info.is_unsafe, info.is_noexcept,
                                info.param_modes);
  }
  const auto instance = generic_instance_args_.find(type.value());
  if (instance == generic_instance_args_.end()) return type;
  const std::string name = instance->second.name;
  const std::vector<std::int64_t> value_arguments = instance->second.value_arguments;
  bool changed = false;
  std::vector<TypeId> arguments;
  arguments.reserve(instance->second.type_arguments.size());
  for (TypeId argument : instance->second.type_arguments) {
    const TypeId substituted = substitute_self_type(argument, concrete);
    changed = changed || substituted != argument;
    arguments.push_back(substituted);
  }
  if (!changed) return type;
  if (name == "Option" && kind == TypeKind::Variant && arguments.size() == 1) {
    return option_variant_type(arguments[0], Span{});
  }
  if (name == "Result" && kind == TypeKind::Variant && arguments.size() == 2) {
    return result_variant_type(arguments[0], arguments[1], Span{});
  }
  if (types_.is_interface(type)) {
    const auto declaration = interface_instance_decls_.find(type.value());
    if (declaration != interface_instance_decls_.end()) {
      return instantiate_interface(declaration->second.first, declaration->second.second,
                                   arguments, value_arguments,
                                   declaration->second.first->span);
    }
    return type;
  }
  if (kind == TypeKind::Variant) {
    const auto declaration = preferred_generic_variants(name);
    if (!declaration.empty()) {
      return instantiate_generic_variant(
          select_generic_variant(declaration, arguments, Span{}), arguments, Span{});
    }
  } else if (kind == TypeKind::Union) {
    const auto declaration = preferred_generic_unions(name);
    if (!declaration.empty()) {
      return instantiate_generic_union(
          select_generic_union(declaration, arguments, value_arguments, Span{}),
          arguments, value_arguments, Span{});
    }
  } else {
    const auto declaration = preferred_generic_classes(name);
    if (!declaration.empty()) {
      return instantiate_generic_class(
          select_generic_class(declaration, arguments, value_arguments, Span{}),
          arguments, value_arguments, Span{});
    }
  }
  return type;
}

TypeId HirBuilder::option_variant_type(TypeId element, Span span) {
  if (!type_is_storable(element)) {
    error(span, DiagId::SemaTypeMismatch,
          not_storable_type_argument_message(type_name(element)));
    return types_.error_type();
  }
  std::vector<VariantAlt> alternatives;
  alternatives.push_back({"None", {}, {}});
  alternatives.push_back({"Some", {element}, {}});
  const std::string key = "Option<" + std::to_string(element.value()) + ">";
  const std::string display = "Option<" + type_name(element) + ">";
  const TypeId instance =
      types_.is_nullable_niche(element)
          ? types_.niche_variant_type(key, display, alternatives, element)
          : types_.variant_type(key, display, alternatives);
  generic_instance_args_[instance.value()] = {"Option", {element}, {}};
  if (!type_mentions_self(element)) {
    declare_builtin_extension_methods("Option", {element}, instance);
  }
  return instance;
}

bool HirBuilder::validate_niche_option_some(TypeId variant_type,
                                            std::uint32_t alternative,
                                            const std::vector<HirExprId>& args,
                                            Span span) {
  if (!types_.is_niche_variant(variant_type)) return true;
  const TypeInfo& info = types_.info(variant_type);
  if (alternative >= info.alternatives.size() || args.empty()) return true;
  if (info.alternatives[alternative].name != "Some") return true;
  HirExprId value = args[0];
  while (value.valid()) {
    const hir::HirExpr& expr = unit_.expr(value);
    if (const auto* convert = std::get_if<hir::HirConvert>(&expr.data)) {
      value = convert->value;
    } else if (const auto* cast = std::get_if<hir::HirCast>(&expr.data)) {
      value = cast->value;
    } else {
      break;
    }
  }
  if (!value.valid()) return true;
  if (std::holds_alternative<hir::HirNullLiteral>(unit_.expr(value).data)) {
    error(span, DiagId::SemaTypeMismatch,
          "Option<nullable>.Some(null) is not allowed; use None");
    return false;
  }
  return true;
}

TypeId HirBuilder::result_variant_type(TypeId ok, TypeId err, Span span) {
  if (!type_is_storable(ok)) {
    error(span, DiagId::SemaTypeMismatch,
          not_storable_type_argument_message(type_name(ok)));
    return types_.error_type();
  }
  if (!type_is_storable(err)) {
    error(span, DiagId::SemaTypeMismatch,
          not_storable_type_argument_message(type_name(err)));
    return types_.error_type();
  }
  std::vector<VariantAlt> alternatives;
  alternatives.push_back({"Ok", {ok}, {}});
  alternatives.push_back({"Err", {err}, {}});
  const TypeId instance = types_.variant_type(
      "Result<" + std::to_string(ok.value()) + "," + std::to_string(err.value()) + ">",
      "Result<" + type_name(ok) + ", " + type_name(err) + ">", alternatives);
  generic_instance_args_[instance.value()] = {"Result", {ok, err}, {}};
  if (!type_mentions_self(ok) && !type_mentions_self(err)) {
    declare_builtin_extension_methods("Result", {ok, err}, instance);
  }
  return instance;
}

void HirBuilder::check_para_place_use(const hir::HirPlace& place, Span span,
                                      const char* action) {
  if (active_captures_ == nullptr) return;
  if (!place.local.valid() || place.local.value() >= capture_boundary_) return;
  error(span, DiagId::SemaParaControl,
        std::string("'para' section cannot ") + action + " an enclosing local");
}

void HirBuilder::check_para_captures(Span span) {
  PendingParaCapture pending;
  pending.span = span;
  if (active_captures_ != nullptr) {
    for (std::uint32_t value : *active_captures_) {
      if (value >= current_->locals.size()) continue;
      pending.local_types.push_back(current_->locals[value].type);
      pending.local_names.push_back(current_->locals[value].name);
      pending.local_is_ref.push_back(current_->locals[value].is_ref);
    }
  }
  pending.captured_this = captured_this_;
  if (captured_this_ && current_this_.valid() &&
      current_this_.value() < current_->locals.size()) {
    pending.this_type = current_->locals[current_this_.value()].type;
  }
  if (!pending.local_types.empty() || pending.captured_this) {
    pending_para_captures_.push_back(std::move(pending));
  }
  active_captures_ = nullptr;
  captured_this_ = false;
}

void HirBuilder::validate_para_captures() {
  for (const PendingParaCapture& pending : pending_para_captures_) {
    for (std::size_t i = 0; i < pending.local_types.size(); ++i) {
      const TypeId type = pending.local_types[i];
      const InternedString name = pending.local_names[i];
      if (type_contains_sync_guard(type)) {
        error(pending.span, DiagId::SyncGuardEscape,
              "'para' cannot capture sync guard '" +
                  std::string(interner_.view(name)) + "'");
      }
      std::unordered_set<std::uint32_t> sendable_seen;
      if (!type_sendable(type, sendable_seen)) {
        const TypeId base = types_.unqualified(type);
        std::string message =
            "'para' capture '" + std::string(interner_.view(name)) + "'";
        if (types_.is_shared_class(base)) {
          message += types_.is_const(type)
                         ? " is not const_shareable (shared class '"
                         : " is not shareable (shared class '";
          message += std::string(types_.name(base)) + "')";
        } else {
          message += " must be sendable";
        }
        const std::string type_label = type_name(base);
        if (type_label.size() >= 5 &&
            type_label.compare(type_label.size() - 5, 5, "Guard") == 0) {
          error(pending.span, DiagId::SyncGuardEscape, message);
        } else {
          error(pending.span, DiagId::ThreadCaptureNotSendable, message);
        }
      }
      if (i < pending.local_is_ref.size() && pending.local_is_ref[i]) {
        error(pending.span, DiagId::SemaUnsupported,
              "'para' cannot capture a ref binding '" +
                  std::string(interner_.view(name)) + "'");
        continue;
      }
      std::unordered_set<std::uint32_t> copy_seen;
      const bool copyable = type_copyable(type, copy_seen);
      std::unordered_set<std::uint32_t> move_seen;
      const bool movable = type_movable(type, move_seen);
      if (!copyable && !movable) {
        error(pending.span, DiagId::SemaUnsupported,
              "'para' capture '" + std::string(interner_.view(name)) +
                  "' must be copyable or movable");
      }
    }
    if (pending.captured_this) {
      const TypeId base = types_.unqualified(pending.this_type);
      if (!types_.is_shared_class(base)) {
        error(pending.span, DiagId::ThreadCaptureNotSendable,
              "'para' cannot capture 'this'");
      } else if (types_.is_const(pending.this_type) &&
                 !shared_class_const_shareable(base)) {
        error(pending.span, DiagId::ThreadCaptureNotSendable,
              "'para' cannot capture a const 'this' that is not const_shareable");
      } else if (!types_.is_const(pending.this_type) &&
                 !shared_class_shareable(base)) {
        error(pending.span, DiagId::ThreadCaptureNotSendable,
              "'para' cannot capture a 'this' that is not shareable");
      }
    }
  }
  pending_para_captures_.clear();
}

bool HirBuilder::type_contains_safe_function_pointer(TypeId type) const {
  if (!types_.valid(type) || types_.is_error(type)) return false;
  type = types_.unqualified(type);
  if (types_.kind(type) == TypeKind::FunctionPointer) {
    return !types_.info(type).is_unsafe;
  }
  switch (types_.kind(type)) {
    case TypeKind::Array:
      return type_contains_safe_function_pointer(types_.info(type).element);
    case TypeKind::Struct:
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (type_contains_safe_function_pointer(field.type)) return true;
      }
      return false;
    default: return false;
  }
}

bool HirBuilder::const_qualifier_removed(TypeId from, TypeId to) const {
  if (types_.is_const(from) && !types_.is_const(to)) return true;
  const TypeId from_base = types_.unqualified(from);
  const TypeId to_base = types_.unqualified(to);
  if (from_base == to_base) return false;
  if (types_.is_pointer(from_base) && types_.is_pointer(to_base)) {
    return const_qualifier_removed(types_.info(from_base).element,
                                   types_.info(to_base).element);
  }
  if (types_.is_dynamic_array(from_base) && types_.is_dynamic_array(to_base)) {
    return const_qualifier_removed(types_.info(from_base).element,
                                   types_.info(to_base).element);
  }
  if (types_.kind(from_base) == TypeKind::Array &&
      types_.kind(to_base) == TypeKind::Array &&
      types_.info(from_base).length == types_.info(to_base).length) {
    return const_qualifier_removed(types_.info(from_base).element,
                                   types_.info(to_base).element);
  }
  return false;
}

bool HirBuilder::cast_removes_const(TypeId from, TypeId to) const {
  const TypeId from_base = types_.unqualified(from);
  if (types_.is_const(from) && !types_.is_const(to) &&
      (types_.is_pointer(from_base) || types_.is_dynamic_array(from_base) ||
       types_.kind(from_base) == TypeKind::Array)) {
    return true;
  }
  const TypeId to_base = types_.unqualified(to);
  if (types_.is_pointer(from_base) && types_.is_pointer(to_base)) {
    return const_qualifier_removed(types_.info(from_base).element,
                                   types_.info(to_base).element);
  }
  if (types_.is_dynamic_array(from_base) && types_.is_dynamic_array(to_base)) {
    return const_qualifier_removed(types_.info(from_base).element,
                                   types_.info(to_base).element);
  }
  if (types_.kind(from_base) == TypeKind::Array &&
      types_.kind(to_base) == TypeKind::Array &&
      types_.info(from_base).length == types_.info(to_base).length) {
    return const_qualifier_removed(types_.info(from_base).element,
                                   types_.info(to_base).element);
  }
  return false;
}

bool HirBuilder::c_abi_compatible(TypeId type) const {
  if (is_string_type(type)) return false;  // S13.4.R02.7 / S17
  if (types_.is_elements(type)) return false;
  if (types_.is_const(type)) return c_abi_compatible(types_.unqualified(type));
  switch (types_.kind(type)) {
    case TypeKind::Bool:
    case TypeKind::Byte:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::UShort:
    case TypeKind::Int:
    case TypeKind::UInt:
    case TypeKind::Long:
    case TypeKind::ULong:
    case TypeKind::Float:
    case TypeKind::Double:
    case TypeKind::USize:
    case TypeKind::ISize:
    case TypeKind::Pointer:
    case TypeKind::Enum: return true;
    // C ABI function pointers are always the `unsafe (...)` form (S17.3.R01.8);
    // a safe function pointer uses the Mulan ABI. C function types carry values only.
    case TypeKind::FunctionPointer: {
      const TypeInfo& info = types_.info(type);
      if (!info.is_unsafe) return false;
      for (CallableParamMode mode : info.param_modes) {
        if (mode != CallableParamMode::Value) return false;
      }
      return true;
    }
    // `void` returns are C-compatible; void parameters are rejected by the parameter checks.
    case TypeKind::Void: return true;
    case TypeKind::Array:
      if (types_.info(type).bits == 0) return false;
      return c_abi_compatible(types_.info(type).element);
    case TypeKind::Struct: {
      // C ABI structs are POD: no managed fields, no manual lifecycle hooks
      // (S17.2.R01.1); constructors/methods do not change the layout.
      // A zero-sized struct (empty or all-ZST fields) is not a portable C ABI value
      // (C++ size 1 vs GNU C size 0), so reject it recursively (00 decision 107).
      if (types_.info(type).bits == 0) return false;
      if (unit_.destructors.contains(type.value())) return false;
      if (type_has_declared_hooks(type)) return false;
      for (const StructField& field : types_.info(type).fields) {
        if (!c_abi_compatible(field.type)) return false;
      }
      return true;
    }
    case TypeKind::Union: {
      if (types_.info(type).bits == 0) return false;
      for (const StructField& field : types_.info(type).fields) {
        if (!c_abi_compatible(field.type)) return false;
      }
      return true;
    }
    default: return false;
  }
}

bool HirBuilder::type_sendable(TypeId type,
                               std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_void(type)) return false;
  if (types_.is_elements(type)) return false;
  if (types_.is_const(type)) {
    const TypeId base = types_.unqualified(type);
    if (types_.is_shared_class(base) && !is_std_declared_shared_class(base)) {
      return shared_class_const_shareable(base);
    }
    return type_sendable(base, seen);
  }
  // S13.4.R02.5: the parallel-build owner is an atomic ARC; the single-thread build may
  // use a non-atomic owner, so String is not Send there.
  if (is_string_type(type)) return !single_threaded_;
  if (!seen.insert(type.value()).second) return true;
  // Library-declared capabilities (16 S16.1.R08.4): structural derivation would treat
  // raw pointers and atomic words as sendable/shareable, so these types are explicit.
  // Box<T> is a pure library struct with a T* field but follows T's capabilities.
  if (const auto arg = std_generic_type_argument(type, "std.core.utils", "Box")) {
    return type_sendable(*arg, seen);
  }
  if (is_std_type(type, "std.rc", "Rc") || is_std_type(type, "std.rc", "Weak")) return false;
  if (const auto arg = std_generic_type_argument(type, "std.rc", "Arc")) {
    return type_sendable(*arg, seen) && type_shareable(*arg, seen);
  }
  if (const auto arg = std_generic_type_argument(type, "std.rc", "WeakArc")) {
    return type_sendable(*arg, seen) && type_shareable(*arg, seen);
  }
  if (is_std_type(type, "std.atomic", "Atomic")) return true;
  if (const auto arg = std_generic_type_argument(type, "std.sync", "Mutex")) {
    return type_sendable(*arg, seen);
  }
  if (const auto arg = std_generic_type_argument(type, "std.sync", "SpinLock")) {
    return type_sendable(*arg, seen);
  }
  if (const auto arg = std_generic_type_argument(type, "std.sync", "RwLock")) {
    return type_sendable(*arg, seen) && type_shareable(*arg, seen);
  }
  if (is_std_type(type, "std.sync", "Condvar") || is_std_type(type, "std.sync", "Once") ||
      is_std_type(type, "std.sync", "Barrier") ||
      is_std_type(type, "std.sync", "Semaphore")) {
    return true;
  }
  if (std_generic_type_argument(type, "std.sync", "MutexGuard") ||
      std_generic_type_argument(type, "std.sync", "SpinLockGuard") ||
      std_generic_type_argument(type, "std.sync", "RwLockReadGuard") ||
      std_generic_type_argument(type, "std.sync", "RwLockWriteGuard")) {
    return false;
  }
  if (const auto arg = std_generic_type_argument(type, "std.channel", "Channel")) {
    return type_sendable(*arg, seen);
  }
  if (const auto args =
          std_generic_type_arguments(type, "std.concurrent", "ConcurrentMap")) {
    return args->size() == 2 && type_sendable((*args)[0], seen) &&
           type_sendable((*args)[1], seen);
  }
  if (const auto arg = std_generic_type_argument(type, "std.concurrent", "ConcurrentSet")) {
    return type_sendable(*arg, seen);
  }
  if (const auto arg =
          std_generic_type_argument(type, "std.concurrent", "ConcurrentStack")) {
    return type_sendable(*arg, seen);
  }
  if (is_std_type(type, "std.fiber", "CancellationToken")) return true;
  if (is_std_type(type, "std.thread", "Thread")) return false;
  switch (types_.kind(type)) {
    case TypeKind::Struct:
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (!type_sendable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!type_sendable(payload, seen)) return false;
        }
      }
      return true;
    case TypeKind::Array: return type_sendable(types_.info(type).element, seen);
    case TypeKind::Class:
      return types_.is_shared_class(type) && shared_class_shareable(type);
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::DynamicArray:
    case TypeKind::Weak:
    case TypeKind::Delegate: return false;
    default: return true;
  }
}

bool HirBuilder::type_shareable(TypeId type,
                                std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || types_.is_error(type)) return true;
  if (types_.is_void(type)) return false;
  if (types_.is_elements(type)) return false;
  if (types_.is_const(type)) {
    const TypeId base = types_.unqualified(type);
    if (types_.is_shared_class(base) && !is_std_declared_shared_class(base)) {
      return shared_class_const_shareable(base);
    }
    return type_shareable(base, seen);
  }
  // S13.4.R02.5: the parallel-build owner is an atomic ARC; the single-thread build may
  // use a non-atomic owner, so String is not Send there.
  if (is_string_type(type)) return !single_threaded_;
  if (!seen.insert(type.value()).second) return true;
  // Library-declared capabilities (16 S16.1.R08.4).
  if (const auto arg = std_generic_type_argument(type, "std.core.utils", "Box")) {
    return type_shareable(*arg, seen);
  }
  if (is_std_type(type, "std.rc", "Rc") || is_std_type(type, "std.rc", "Weak")) return false;
  if (const auto arg = std_generic_type_argument(type, "std.rc", "Arc")) {
    return type_sendable(*arg, seen) && type_shareable(*arg, seen);
  }
  if (const auto arg = std_generic_type_argument(type, "std.rc", "WeakArc")) {
    return type_sendable(*arg, seen) && type_shareable(*arg, seen);
  }
  if (is_std_type(type, "std.atomic", "Atomic")) return true;
  if (const auto arg = std_generic_type_argument(type, "std.sync", "Mutex")) {
    return type_sendable(*arg, seen);
  }
  if (const auto arg = std_generic_type_argument(type, "std.sync", "SpinLock")) {
    return type_sendable(*arg, seen);
  }
  if (const auto arg = std_generic_type_argument(type, "std.sync", "RwLock")) {
    return type_sendable(*arg, seen) && type_shareable(*arg, seen);
  }
  if (is_std_type(type, "std.sync", "Condvar") || is_std_type(type, "std.sync", "Once") ||
      is_std_type(type, "std.sync", "Barrier") ||
      is_std_type(type, "std.sync", "Semaphore")) {
    return true;
  }
  if (std_generic_type_argument(type, "std.sync", "MutexGuard") ||
      std_generic_type_argument(type, "std.sync", "SpinLockGuard") ||
      std_generic_type_argument(type, "std.sync", "RwLockReadGuard") ||
      std_generic_type_argument(type, "std.sync", "RwLockWriteGuard")) {
    return false;
  }
  if (const auto arg = std_generic_type_argument(type, "std.channel", "Channel")) {
    return type_sendable(*arg, seen);
  }
  if (const auto args =
          std_generic_type_arguments(type, "std.concurrent", "ConcurrentMap")) {
    return args->size() == 2 && type_sendable((*args)[0], seen) &&
           type_sendable((*args)[1], seen);
  }
  if (const auto arg = std_generic_type_argument(type, "std.concurrent", "ConcurrentSet")) {
    return type_sendable(*arg, seen);
  }
  if (const auto arg =
          std_generic_type_argument(type, "std.concurrent", "ConcurrentStack")) {
    return type_sendable(*arg, seen);
  }
  if (is_std_type(type, "std.fiber", "CancellationToken")) return true;
  if (is_std_type(type, "std.thread", "Thread")) return false;
  switch (types_.kind(type)) {
    case TypeKind::Struct:
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (!type_shareable(field.type, seen)) return false;
      }
      return true;
    case TypeKind::Variant:
      for (const VariantAlt& alt : types_.info(type).alternatives) {
        for (TypeId payload : alt.payload) {
          if (!type_shareable(payload, seen)) return false;
        }
      }
      return true;
    case TypeKind::Array: return type_shareable(types_.info(type).element, seen);
    case TypeKind::Class:
      return types_.is_shared_class(type) && shared_class_shareable(type);
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::DynamicArray:
    case TypeKind::Weak:
    case TypeKind::Delegate: return false;
    default: return true;
  }
}
}  // namespace muc
