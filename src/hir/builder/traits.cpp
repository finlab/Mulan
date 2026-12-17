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
      if (dtor_ids_.contains(type.value()) || copy_ctor_ids_.contains(type.value()) ||
          move_ctor_ids_.contains(type.value()) ||
          copy_assign_ids_.contains(type.value()) ||
          move_assign_ids_.contains(type.value())) {
        return copy_ctor_ids_.contains(type.value());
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
  if (!seen.insert(type.value()).second) return true;
  switch (types_.kind(type)) {
    case TypeKind::Struct: {
      if (types_.info(type).is_nomove) return false;
      if (dtor_ids_.contains(type.value()) || copy_ctor_ids_.contains(type.value()) ||
          move_ctor_ids_.contains(type.value()) ||
          copy_assign_ids_.contains(type.value()) ||
          move_assign_ids_.contains(type.value())) {
        return move_ctor_ids_.contains(type.value());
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
    case TypeKind::FunctionPointer: return true;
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
    case TypeKind::FunctionPointer: return true;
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
      std::unordered_set<std::uint32_t> seen;
      if (!type_copyable(type, seen)) {
        error(pending.span, DiagId::SemaUnsupported,
              "'para' capture '" + std::string(interner_.view(name)) +
                  "' must be copyable");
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
    // a safe function pointer uses the Mulan ABI.
    case TypeKind::FunctionPointer: return types_.info(type).is_unsafe;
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
    if (types_.is_shared_class(base)) return shared_class_const_shareable(base);
    return type_sendable(base, seen);
  }
  // S13.4.R02.5: the parallel-build owner is an atomic ARC; the single-thread build may
  // use a non-atomic owner, so String is not Send there.
  if (is_string_type(type)) return !single_threaded_;
  if (!seen.insert(type.value()).second) return true;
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
    if (types_.is_shared_class(base)) return shared_class_const_shareable(base);
    return type_shareable(base, seen);
  }
  // S13.4.R02.5: the parallel-build owner is an atomic ARC; the single-thread build may
  // use a non-atomic owner, so String is not Send there.
  if (is_string_type(type)) return !single_threaded_;
  if (!seen.insert(type.value()).second) return true;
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
