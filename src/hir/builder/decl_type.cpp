// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      enum, union, variant, struct, and interface declarations
// not:       function and value declarations
// pass:      sema → hir
// concept:   type declarations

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
#include "config/compiler_limits.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

void HirBuilder::declare_enums() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::EnumDecl* declaration : programs_[unit]->enums) {
      const std::string name(interner_.view(declaration->name));
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      bool duplicate = false;
      if (const auto found = type_symbols_.find(declaration->name);
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_) duplicate = true;
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName, "duplicate type '" + name + "'");
        continue;
      }
      TypeId underlying = types_.int_type();
      if (declaration->underlying != nullptr) {
        if (declaration->underlying->is_const) {
          error(declaration->underlying->span, DiagId::SemaTypeMismatch,
                "an enum underlying type cannot be 'const'");
        } else {
          const TypeId candidate = lower_type(*declaration->underlying);
          if (!types_.is_error(candidate)) {
            switch (types_.kind(candidate)) {
              case TypeKind::Byte:
              case TypeKind::Char:
              case TypeKind::Short:
              case TypeKind::UShort:
              case TypeKind::Int:
              case TypeKind::UInt:
              case TypeKind::Long:
              case TypeKind::ULong: underlying = candidate; break;
              case TypeKind::USize:
              case TypeKind::ISize:
                error(declaration->underlying->span, DiagId::SemaUnsupported,
                      "'" + type_name(candidate) +
                          "' cannot be an enum underlying type; its layout depends on the target");
                break;
              default:
                error(declaration->underlying->span, DiagId::SemaTypeMismatch,
                      "an enum underlying type must be one of byte, char, short, ushort, "
                      "int, uint, long, ulong");
                break;
            }
          }
        }
      }
      std::unordered_set<std::string> seen;
      std::vector<std::pair<std::string, std::int64_t>> variants;
      for (const ast::EnumVariantDecl& variant : declaration->variants) {
        const std::string variant_name(interner_.view(variant.name));
        if (!seen.insert(variant_name).second) {
          error(variant.span, DiagId::SemaDuplicateName,
                "duplicate enum variant '" + variant_name + "' in '" + name + "'");
          continue;
        }
        variants.emplace_back(variant_name, 0);
      }
      const TypeId type = types_.enum_type(type_key(current_unit_, name, visibility), name,
                                           variants, underlying, declaration->span);
      type_symbols_[declaration->name].push_back({type, current_unit_, visibility});
      type_decl_units_[type.value()] = current_unit_;
      pending_enums_[type.value()] = PendingEnum{declaration, current_unit_};
    }
  }
}

void HirBuilder::ensure_enum_variants(TypeId type) {
  const TypeId base = types_.unqualified(type);
  if (!types_.valid(base) || !types_.is_enum(base)) return;
  const auto found = pending_enums_.find(base.value());
  if (found == pending_enums_.end()) return;
  if (!resolving_enums_.insert(base.value()).second) {
    const PendingEnum& pending = found->second;
    if (pending.declaration != nullptr) {
      error(pending.declaration->span, DiagId::SemaNotConstant,
            "circular enum value definition");
      manifest_error_reported_ = true;
    }
    return;
  }
  const PendingEnum pending = found->second;
  const std::uint32_t saved_unit = current_unit_;
  const bool saved_error = manifest_error_reported_;
  current_unit_ = pending.unit;
  const TypeId underlying = types_.enum_underlying(base);
  const std::uint64_t bits = types_.info(underlying).bits;
  const bool signed_underlying = types_.is_signed_integer(underlying);
  const std::string underlying_name = type_name(underlying);
  bool eval_error = false;
  const auto fits_underlying = [&](const ManifestConstant& constant,
                                   std::int64_t& out) -> bool {
    if (constant.kind != ManifestConstant::Kind::Integer) return false;
    int src_bits = constant.bits;
    if (src_bits <= 0 || src_bits > 64) src_bits = 64;
    const bool src_unsigned = constant.is_unsigned;
    const auto unsigned_source = [&]() -> std::uint64_t {
      if (src_bits >= 64) return static_cast<std::uint64_t>(constant.integer);
      return static_cast<std::uint64_t>(constant.integer) &
             ((std::uint64_t{1} << src_bits) - 1);
    };
    if (!signed_underlying) {
      std::uint64_t value = 0;
      if (src_unsigned) {
        value = unsigned_source();
      } else {
        if (constant.integer < 0) return false;
        value = static_cast<std::uint64_t>(constant.integer);
      }
      const std::uint64_t max_value =
          bits >= 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << bits) - 1);
      if (value > max_value) return false;
      out = static_cast<std::int64_t>(value);
      return true;
    }
    if (src_unsigned) {
      const std::uint64_t value = unsigned_source();
      if (bits < 64) {
        if (value > (std::uint64_t{1} << (bits - 1)) - 1) return false;
        out = static_cast<std::int64_t>(value);
        return true;
      }
      if (value > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return false;
      }
      out = static_cast<std::int64_t>(value);
      return true;
    }
    if (bits < 64) {
      const std::int64_t min_value = -(std::int64_t{1} << (bits - 1));
      const std::int64_t max_value = (std::int64_t{1} << (bits - 1)) - 1;
      if (constant.integer < min_value || constant.integer > max_value) return false;
    }
    out = constant.integer;
    return true;
  };
  std::vector<std::pair<std::string, std::int64_t>> variants;
  active_enum_scopes_.emplace_back(base, std::unordered_map<std::string, std::int64_t>{});
  std::unordered_set<std::string> seen;
  bool next_valid = true;
  std::int64_t next_value = 0;
  for (const ast::EnumVariantDecl& variant : pending.declaration->variants) {
    const std::string variant_name(interner_.view(variant.name));
    if (!seen.insert(variant_name).second) continue;
    std::int64_t value = 0;
    if (variant.value_expr != nullptr) {
      manifest_error_reported_ = false;
      const auto constant = eval_manifest(*variant.value_expr);
      bool failed = false;
      if (!constant.has_value() || constant->kind != ManifestConstant::Kind::Integer) {
        const Span diag_span =
            variant.value_expr != nullptr ? variant.value_expr->span : variant.span;
        if (!manifest_error_reported_) {
          manifest_error_reported_ = true;
          error(diag_span, DiagId::SemaNotConstant,
                "enum value must be an integer constant expression");
        }
        failed = true;
      } else if (!fits_underlying(*constant, value)) {
        const Span diag_span =
            variant.value_expr != nullptr ? variant.value_expr->span : variant.span;
        error(diag_span, DiagId::EnumValue,
              "enum value is outside the '" + underlying_name + "' range");
        failed = true;
      }
      if (failed) {
        eval_error = true;
        value = 0;
      }
    } else if (!next_valid) {
      error(variant.span, DiagId::EnumValue,
            "enum value is outside the '" + underlying_name + "' range");
      eval_error = true;
      value = 0;
    } else {
      value = next_value;
    }
    variants.emplace_back(variant_name, value);
    active_enum_scopes_.back().second.emplace(variant_name, value);
    const auto advance = [&](std::int64_t current) -> bool {
      if (!signed_underlying) {
        const std::uint64_t unsigned_value =
            bits >= 64 ? static_cast<std::uint64_t>(current)
                       : (static_cast<std::uint64_t>(current) &
                          ((std::uint64_t{1} << bits) - 1));
        const std::uint64_t max_value =
            bits >= 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << bits) - 1);
        if (unsigned_value == max_value) return false;
        next_value = static_cast<std::int64_t>(unsigned_value + 1);
        return true;
      }
      const std::int64_t max_value =
          bits >= 64 ? std::numeric_limits<std::int64_t>::max()
                     : ((std::int64_t{1} << (bits - 1)) - 1);
      if (current == max_value) return false;
      next_value = current + 1;
      return true;
    };
    next_valid = advance(value);
  }
  active_enum_scopes_.pop_back();
  types_.set_enum_variants(base, variants);
  pending_enums_.erase(base.value());
  resolving_enums_.erase(base.value());
  current_unit_ = saved_unit;
  manifest_error_reported_ = saved_error || eval_error;
}

void HirBuilder::complete_pending_enums() {
  const bool saved_error = manifest_error_reported_;
  while (!pending_enums_.empty()) {
    const std::uint32_t key = pending_enums_.begin()->first;
    ensure_enum_variants(TypeId{key});
    if (pending_enums_.contains(key)) pending_enums_.erase(key);
  }
  manifest_error_reported_ = saved_error;
}

void HirBuilder::check_union_zero_hints() {
  for (const PendingUnionZeroHint& item : pending_union_zero_hints_) {
    bool any_zero_valid = false;
    for (const StructField& field : types_.info(item.type).fields) {
      std::unordered_set<std::uint32_t> zero_seen;
      if (zero_representation_valid(field.type, zero_seen)) {
        any_zero_valid = true;
        break;
      }
    }
    if (!any_zero_valid) {
      hint(item.span, DiagId::HintUnionNoZeroValue,
           "union '" + std::string(types_.name(item.type)) +
               "' has no member whose all-zero representation is valid; '{}' / 'U()' is "
               "still constructible, but reading any member requires 'unsafe'");
    }
  }
  pending_union_zero_hints_.clear();
}

bool HirBuilder::storage_type_complete(TypeId type) const {
  if (types_.is_const(type)) return storage_type_complete(types_.unqualified(type));
  switch (types_.kind(type)) {
    case TypeKind::Array: return storage_type_complete(types_.info(type).element);
    case TypeKind::Struct:
    case TypeKind::Union:
    case TypeKind::Variant: return types_.is_complete(type);
    default: return true;
  }
}

std::optional<HirBuilder::ResolvedLayout> HirBuilder::resolve_layout(
    const ast::LayoutSpec& layout, Span span) {
  ResolvedLayout resolved;
  resolved.packed = layout.packed;
  resolved.align = layout.align;
  if (layout.align_expr == nullptr) return resolved;
  // The parser folds literal/constant modifiers up front; only deferred forms (value params,
  // `sizeof`, generic instances) reach this point.
  if (resolved.align != 0) return resolved;
  manifest_error_reported_ = false;
  const auto constant = eval_manifest(*layout.align_expr);
  if (!constant.has_value() || constant->kind != ManifestConstant::Kind::Integer ||
      constant->integer <= 0) {
    if (!manifest_error_reported_) {
      error(span, DiagId::AlignConst,
            "'align(N)' requires a positive integer constant expression");
    }
    manifest_error_reported_ = false;
    return std::nullopt;
  }
  if (static_cast<std::uint64_t>(constant->integer) > 0xFFFFFFFFull) {
    error(span, DiagId::AlignRange, "'align(N)' is out of range");
    return std::nullopt;
  }
  resolved.align = static_cast<std::uint32_t>(constant->integer);
  return resolved;
}

bool HirBuilder::validate_layout(const std::vector<StructFieldSpec>& fields,
                                 ResolvedLayout layout, Span span) {
  if (layout.align == 0) return true;
  const std::uint32_t value = layout.align;
  if (value > 65536) {
    error(span, DiagId::AlignRange, "'align(N)' is out of range");
    return false;
  }
  if (value == 0 || (value & (value - 1)) != 0) {
    error(span, DiagId::AlignPow2, "'align(N)' must be a power of two");
    return false;
  }
  if (!layout.packed) {
    std::uint32_t natural = 1;
    for (const StructFieldSpec& field : fields) {
      natural = std::max(natural, types_.info(field.type).align);
    }
    if (value < natural) {
      error(span, DiagId::AlignNatural,
            "'align(N)' must not be smaller than the natural alignment");
      return false;
    }
  }
  return true;
}

bool HirBuilder::packed_safe(TypeId type) const {
  return packed_safe_impl(type, /*allow_explicit_align=*/false);
}

bool HirBuilder::union_member_safe(TypeId type) const {
  return packed_safe_impl(type, /*allow_explicit_align=*/true);
}

bool HirBuilder::packed_safe_impl(TypeId type, bool allow_explicit_align) const {
  if (!types_.valid(type)) return false;
  type = types_.unqualified(type);
  if (types_.is_elements(type)) return false;
  switch (types_.kind(type)) {
    case TypeKind::Error:
    case TypeKind::Void:
    case TypeKind::Null:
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
    case TypeKind::Enum:
    case TypeKind::Pointer:
    case TypeKind::FunctionPointer:
    case TypeKind::TypeInfo: return true;
    case TypeKind::Array:
      return packed_safe_impl(types_.info(type).element, allow_explicit_align);
    case TypeKind::Struct:
    case TypeKind::Union: {
      if (!types_.is_complete(type)) return false;
      const TypeInfo& info = types_.info(type);
      if (info.kind == TypeKind::Union && info.is_unsafe_union) return false;
      // Over-aligned POD is fine for a non-packed union: the union adopts the alignment
      // instead of packing the field.
      if (!allow_explicit_align && info.explicit_align && info.align > 1) return false;
      // Managed fields (RC/class/interface/delegate/weak) or user lifecycle hooks make the
      // aggregate unsafe to pack.
      if (types_.needs_lifecycle(type)) return false;
      if (dtor_ids_.contains(type.value()) || copy_ctor_ids_.contains(type.value()) ||
          move_ctor_ids_.contains(type.value()) ||
          copy_assign_ids_.contains(type.value()) ||
          move_assign_ids_.contains(type.value())) {
        return false;
      }
      for (const StructField& field : types_.info(type).fields) {
        if (!packed_safe_impl(field.type, allow_explicit_align)) return false;
      }
      return true;
    }
    default: return false;
  }
}

void HirBuilder::validate_packed_fields(const std::vector<StructFieldSpec>& fields,
                                        bool packed, bool is_union, Span span) {
  if (!packed && !is_union) return;
  const bool union_pod_only = is_union && !packed;
  for (const StructFieldSpec& field : fields) {
    const bool safe = union_pod_only ? union_member_safe(field.type) : packed_safe(field.type);
    if (safe) continue;
    const std::string type_name(types_.name(types_.unqualified(field.type)));
    if (is_union) {
      error(span, DiagId::SemaTypeMismatch,
            "union member '" + field.name + "' has a " +
                (union_pod_only ? "non-POD" : "non-packed-safe") + " type '" + type_name +
                "'");
    } else {
      error(span, DiagId::PackedFieldUnsafe,
            "packed field '" + field.name + "' has a non-packed-safe type '" + type_name +
                "'");
    }
  }
}

void HirBuilder::validate_pending_packed_fields() {
  for (; validated_packed_checks_ < pending_packed_checks_.size();
       ++validated_packed_checks_) {
    const PendingPackedCheck& check = pending_packed_checks_[validated_packed_checks_];
    const TypeInfo& info = types_.info(check.type);
    if (info.kind == TypeKind::Union && info.is_unsafe_union) continue;
    std::vector<StructFieldSpec> fields;
    fields.reserve(info.fields.size());
    for (const StructField& field : info.fields) {
      fields.push_back({field.name, field.type, field.is_private, field.is_weak,
                        field.is_const});
    }
    validate_packed_fields(fields, check.packed, check.is_union, check.span);
  }
}

std::optional<std::uint32_t> HirBuilder::variant_alt(TypeId type,
                                                    std::string_view name) const {
  if (!types_.is_variant(type)) return std::nullopt;
  const TypeInfo& info = types_.info(type);
  for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
    if (info.alternatives[i].name == name) {
      return static_cast<std::uint32_t>(i);
    }
  }
  return std::nullopt;
}

bool HirBuilder::is_throwable(TypeId type) const {
  if (!types_.is_class(type)) return false;
  // Decision 109/164: concrete exceptions are `const class`; built-in exception classes are marked
  // const by the type table. A non-const class may still conform, but cannot be thrown.
  if (!types_.is_const_decl(type)) return false;
  return class_conforms(type, types_.exception_interface_type());
}

bool HirBuilder::requires_unsafe_read(TypeId type) const {
  switch (types_.kind(type)) {
    case TypeKind::Bool:
    case TypeKind::Enum:
    case TypeKind::Pointer:
    case TypeKind::FunctionPointer:
    case TypeKind::Null: return true;
    case TypeKind::Array: return requires_unsafe_read(types_.info(type).element);
    case TypeKind::Struct:
    case TypeKind::Union:
      for (const StructField& field : types_.info(type).fields) {
        if (requires_unsafe_read(field.type)) return true;
      }
      return false;
    default: return false;
  }
}

void HirBuilder::check_union_field_read(const hir::HirPlace& place, Span span) {
  TypeId type = current_->locals[place.local.value()].type;
  for (const hir::HirProjection& projection : place.projections) {
    if (projection.kind == hir::HirProjection::Kind::Index ||
        projection.kind == hir::HirProjection::Kind::PtrIndex) {
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::Deref) {
      if (!types_.is_class(type)) type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::VariantTag) {
      type = types_.int_type();
    } else if (projection.kind == hir::HirProjection::Kind::VariantPayload) {
      const TypeInfo& info = types_.info(type);
      type = projection.field < info.alternatives.size() &&
                     projection.payload_index <
                         info.alternatives[projection.field].payload.size()
                 ? info.alternatives[projection.field].payload[projection.payload_index]
                 : types_.error_type();
    } else {
      if (types_.kind(type) == TypeKind::Union) {
        const TypeInfo& info = types_.info(type);
        if (projection.field < info.fields.size() && unsafe_depth_ == 0 &&
            (info.is_unsafe_union ||
             requires_unsafe_read(info.fields[projection.field].type))) {
          error(span, DiagId::UnionReadUnsafe,
                info.is_unsafe_union
                    ? "reading an unsafe union member requires an 'unsafe' block"
                    : "reading this union member requires an 'unsafe' block");
        }
      }
      const TypeInfo& info = types_.info(type);
      type = projection.field < info.fields.size() ? info.fields[projection.field].type
                                                    : types_.error_type();
    }
  }
}

void HirBuilder::check_union_field_write(const hir::HirPlace& place, Span span) {
  if (unsafe_depth_ > 0) return;
  TypeId type = current_->locals[place.local.value()].type;
  for (const hir::HirProjection& projection : place.projections) {
    if (projection.kind == hir::HirProjection::Kind::Index ||
        projection.kind == hir::HirProjection::Kind::PtrIndex) {
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::Deref) {
      if (!types_.is_class(type)) type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::VariantTag) {
      type = types_.int_type();
    } else if (projection.kind == hir::HirProjection::Kind::VariantPayload) {
      const TypeInfo& info = types_.info(type);
      type = projection.field < info.alternatives.size() &&
                     projection.payload_index <
                         info.alternatives[projection.field].payload.size()
                 ? info.alternatives[projection.field].payload[projection.payload_index]
                 : types_.error_type();
    } else {
      if (types_.kind(type) == TypeKind::Union && types_.info(type).is_unsafe_union &&
          projection.field < types_.info(type).fields.size()) {
        error(span, DiagId::UnionReadUnsafe,
              "writing an unsafe union member requires an 'unsafe' block");
        return;
      }
      const TypeInfo& info = types_.info(type);
      type = projection.field < info.fields.size() ? info.fields[projection.field].type
                                                    : types_.error_type();
    }
  }
}

void HirBuilder::declare_union_names() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::UnionDecl* declaration : programs_[unit]->unions) {
      const std::string name(interner_.view(declaration->name));
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      if (name == "Elements") {
        error(declaration->span, DiagId::SemaDuplicateName,
              "'Elements' is a built-in type name and cannot be redeclared");
        continue;
      }
      if (!declaration->type_params.empty()) {
        const auto has_local_overload = [&](const auto& map) {
          const auto found = map.find(name);
          if (found == map.end()) return false;
          for (const auto& existing : found->second) {
            if (existing.unit == current_unit_) return true;
          }
          return false;
        };
        if (has_local_overload(generic_decls_) ||
            has_local_overload(generic_variant_decls_) ||
            has_local_overload(generic_interfaces_)) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "duplicate generic type '" + name + "'");
          continue;
        }
        auto& overloads = generic_union_decls_[name];
        bool bad_shape = false;
        bool duplicate = false;
        std::uint32_t local_ordinal = 0;
        for (const GenericUnionDecl& existing : overloads) {
          if (existing.unit != current_unit_) continue;
          if (existing.declaration->type_params.size() != declaration->type_params.size() ||
              !same_value_param_shape(existing.declaration->value_params,
                                      declaration->value_params)) {
            bad_shape = true;
          }
          if (same_constraint_list(existing.declaration->type_constraints,
                                   declaration->type_constraints)) {
            duplicate = true;
          }
          local_ordinal += 1;
        }
        if (bad_shape) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "generic type overloads of '" + name +
                    "' must have the same declaration kind and arity in one unit");
          continue;
        }
        if (duplicate) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "duplicate generic type '" + name + "'");
          continue;
        }
        overloads.push_back(GenericUnionDecl{declaration, current_unit_, local_ordinal});
        continue;
      }
      bool duplicate = false;
      if (const auto found = type_symbols_.find(declaration->name);
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_) duplicate = true;
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName, "duplicate type '" + name + "'");
        continue;
      }
      const TypeId type =
          types_.declare_union(type_key(current_unit_, name, visibility), name);
      type_symbols_[declaration->name].push_back({type, current_unit_, visibility});
      type_decl_units_[type.value()] = current_unit_;
      pending_unions_.push_back({declaration, current_unit_, type});
    }
  }
}

void HirBuilder::complete_union_body(const PendingUnion& entry) {
  const ast::UnionDecl* declaration = entry.declaration;
  current_unit_ = entry.unit;
  const std::string name(interner_.view(declaration->name));
  std::vector<StructFieldSpec> fields;
  std::vector<PromotedField> promoted;
  std::unordered_map<std::string, bool> seen;
  for (const ast::FieldDecl& field : declaration->fields) {
    if (field.is_anonymous_union) {
      const auto index = static_cast<std::uint32_t>(fields.size());
      std::vector<PromotedField> nested;
      const TypeId anon = build_anonymous_union_type(field, name + ".$anon", nested);
      fields.push_back({"$anon$" + std::to_string(index), anon, field.is_private, false,
                        false});
      for (PromotedField& entry : nested) {
        entry.path.insert(entry.path.begin(), index);
        promoted.push_back(std::move(entry));
      }
      continue;
    }
    if (!field.name.valid()) continue;
    const std::string field_name(interner_.view(field.name));
    if (!seen.emplace(field_name, true).second) {
      error(field.span, DiagId::SemaDuplicateName,
            "duplicate union member '" + field_name + "' in '" + name + "'");
      continue;
    }
    TypeId type = field.type != nullptr ? lower_type(*field.type) : types_.error_type();
    if (types_.is_const(type)) {
      // A union reinterprets one storage; a const member cannot keep its invariant when
      // another member writes the shared bytes (03 S03.4.R02.5).
      error(field.span, DiagId::SemaUnsupported,
            "union member '" + field_name + "' cannot be const");
      type = types_.unqualified(type);
    }
    if (types_.is_void(type)) {
      error(field.span, DiagId::SemaVoidValue, "union member cannot have type 'void'");
      type = types_.error_type();
    }
    if (types_.is_elements(type)) {
      error(field.span, DiagId::SemaTypeMismatch,
            "'Elements<T>' is a borrowed view and cannot be stored in a field");
      type = types_.error_type();
    }
    if (!types_.is_error(type) && type_contains_sync_guard(type)) {
      error(field.span, DiagId::SyncGuardEscape,
            "a sync guard cannot be stored in a field");
      type = types_.error_type();
    }
    if (!storage_type_complete(type)) {
      error(field.span, DiagId::SemaTypeMismatch,
            "union member '" + field_name + "' has incomplete type '" +
                std::string(types_.name(types_.unqualified(type))) + "'");
      type = types_.error_type();
    }
    fields.push_back({field_name, type, field.is_private, false, field.is_const});
  }
  std::uint32_t field_depth = 0;
  for (const StructFieldSpec& field : fields) {
    field_depth = std::max(field_depth, types_.value_depth(field.type));
  }
  if (field_depth + 1 > kMaxTypeValueDepth) {
    error(declaration->span, DiagId::LimitExceeded,
          "type nesting exceeds the " + std::to_string(kMaxTypeValueDepth) +
              "-level limit");
    fields.clear();
    promoted.clear();
  }
  ResolvedLayout layout;
  layout.packed = declaration->layout.packed;
  if (const auto resolved = resolve_layout(declaration->layout, declaration->span);
      resolved.has_value()) {
    layout = *resolved;
  }
  validate_layout(fields, layout, declaration->span);
  register_promoted_fields(entry.type, fields, std::move(promoted), name, declaration->span);
  if (!declaration->is_unsafe) {
    pending_packed_checks_.push_back({entry.type, declaration->span, layout.packed, true});
  }
  types_.complete_union(entry.type, fields, layout.packed, layout.align,
                        declaration->is_unsafe);
  if (!fields.empty() && !declaration->is_unsafe) {
    pending_union_zero_hints_.push_back({entry.type, declaration->span});
  }
  if (!types_.layout_valid(entry.type)) {
    error(declaration->span, DiagId::SemaTypeMismatch,
          "union layout exceeds the supported size representation");
  }
}

void HirBuilder::declare_variant_names() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::VariantDecl* declaration : programs_[unit]->variants) {
      const std::string name(interner_.view(declaration->name));
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      if (!declaration->type_params.empty()) {
        const auto has_local_overload = [&](const auto& map) {
          const auto found = map.find(name);
          if (found == map.end()) return false;
          for (const auto& existing : found->second) {
            if (existing.unit == current_unit_) return true;
          }
          return false;
        };
        if (has_local_overload(generic_decls_) ||
            has_local_overload(generic_union_decls_) ||
            has_local_overload(generic_interfaces_)) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "duplicate generic type '" + name + "'");
          continue;
        }
        auto& overloads = generic_variant_decls_[name];
        bool bad_shape = false;
        bool duplicate = false;
        std::uint32_t local_ordinal = 0;
        for (const GenericVariantDecl& existing : overloads) {
          if (existing.unit != current_unit_) continue;
          if (existing.declaration->type_params.size() != declaration->type_params.size()) {
            bad_shape = true;
          }
          if (same_constraint_list(existing.declaration->type_constraints,
                                   declaration->type_constraints)) {
            duplicate = true;
          }
          local_ordinal += 1;
        }
        if (bad_shape) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "generic type overloads of '" + name +
                    "' must have the same declaration kind and arity in one unit");
          continue;
        }
        if (duplicate) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "duplicate generic type '" + name + "'");
          continue;
        }
        overloads.push_back(
            GenericVariantDecl{declaration, current_unit_, local_ordinal});
        continue;
      }
      bool duplicate = false;
      if (const auto found = type_symbols_.find(declaration->name);
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_) duplicate = true;
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName, "duplicate type '" + name + "'");
        continue;
      }
      // Register the variant name now so struct/class fields (and signatures) can name it;
      // the payload layout completes with the other aggregates in declare_struct_bodies.
      const TypeId type =
          types_.declare_variant(type_key(current_unit_, name, visibility), name);
      type_symbols_[declaration->name].push_back({type, current_unit_, visibility});
      type_decl_units_[type.value()] = current_unit_;
      pending_variants_.push_back({declaration, current_unit_, type});
    }
  }
}

void HirBuilder::complete_variant_body(const PendingVariant& entry) {
  const ast::VariantDecl* declaration = entry.declaration;
  current_unit_ = entry.unit;
  const std::string name(interner_.view(declaration->name));
  std::vector<VariantAlt> alternatives;
  std::unordered_map<std::string, bool> seen;
  for (const ast::VariantAltDecl& alt : declaration->alternatives) {
    const std::string alt_name(interner_.view(alt.name));
    if (!seen.emplace(alt_name, true).second) {
      error(alt.span, DiagId::SemaDuplicateName,
            "duplicate alternative '" + alt_name + "' in '" + name + "'");
      continue;
    }
    VariantAlt lowered;
    lowered.name = alt_name;
    for (const ast::TypeExpr* payload : alt.payload) {
      TypeId type = payload != nullptr ? lower_type(*payload) : types_.error_type();
      if (types_.is_void(type)) {
        error(alt.span, DiagId::SemaVoidValue, "variant payload cannot have type 'void'");
        type = types_.error_type();
      }
      if (types_.is_elements(type)) {
        error(alt.span, DiagId::SemaTypeMismatch,
              "'Elements<T>' is a borrowed view and cannot be a variant payload");
        type = types_.error_type();
      }
      if (!types_.is_error(type) && type_contains_sync_guard(type)) {
        error(alt.span, DiagId::SyncGuardEscape,
              "a sync guard cannot be stored in a variant payload");
        type = types_.error_type();
      }
      if (!storage_type_complete(type)) {
        error(alt.span, DiagId::SemaTypeMismatch,
              "variant payload has incomplete type '" +
                  std::string(types_.name(types_.unqualified(type))) + "'");
        type = types_.error_type();
      }
      lowered.payload.push_back(type);
    }
    alternatives.push_back(std::move(lowered));
  }
  if (alternatives.size() < 2) {
    error(declaration->span, DiagId::SemaTypeMismatch,
          "a variant needs at least two alternatives");
  }
  std::uint32_t payload_depth = 0;
  for (const VariantAlt& alt : alternatives) {
    for (TypeId payload : alt.payload) {
      payload_depth = std::max(payload_depth, types_.value_depth(payload));
    }
  }
  if (payload_depth + 1 > kMaxTypeValueDepth) {
    error(declaration->span, DiagId::LimitExceeded,
          "type nesting exceeds the " + std::to_string(kMaxTypeValueDepth) +
              "-level limit");
    for (VariantAlt& alt : alternatives) alt.payload.clear();
  }
  types_.complete_variant(entry.type, alternatives);
  if (!types_.layout_valid(entry.type)) {
    error(declaration->span, DiagId::SemaTypeMismatch,
          "variant payload layout exceeds the supported offset or size representation");
  }
}

void HirBuilder::declare_interfaces() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::InterfaceDecl* declaration : programs_[unit]->interfaces) {
    const std::string name(interner_.view(declaration->name));
    const ast::Visibility visibility = effective_visibility(declaration->visibility);
    for (const ast::InterfaceMethodDecl& method : declaration->methods) {
      (void)validate_default_arguments(method.params, false, method.span);
      if (!declaration->type_params.empty() && method.is_static && method.is_operator) {
        bool has_self = false;
        for (const ast::Param& param : method.params) {
          if (param.type != nullptr && param.type->kind == ast::NodeKind::NamedType &&
              interner_.view(static_cast<const ast::NamedType&>(*param.type).name) ==
                  "Self") {
            has_self = true;
          }
        }
        if (!has_self) {
          error(method.span, DiagId::SemaTypeMismatch,
                "a static interface operator must take at least one Self operand");
        }
      }
    }
    if (!declaration->type_params.empty()) {
      const auto has_local_overload = [&](const auto& map) {
        const auto found = map.find(name);
        if (found == map.end()) return false;
        for (const auto& existing : found->second) {
          if (existing.unit == current_unit_) return true;
        }
        return false;
      };
      if (has_local_overload(generic_decls_) ||
          has_local_overload(generic_variant_decls_) ||
          has_local_overload(generic_union_decls_)) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate generic interface '" + name + "'");
        continue;
      }
      auto& overloads = generic_interfaces_[name];
      bool bad_shape = false;
      bool duplicate = false;
      std::uint32_t local_ordinal = 0;
      for (const GenericInterfaceDecl& existing : overloads) {
        if (existing.unit != current_unit_) continue;
        if (existing.declaration->type_params.size() != declaration->type_params.size() ||
            !same_value_param_shape(existing.declaration->value_params,
                                    declaration->value_params)) {
          bad_shape = true;
        }
        if (same_constraint_list(existing.declaration->type_constraints,
                                 declaration->type_constraints)) {
          duplicate = true;
        }
        local_ordinal += 1;
      }
      if (bad_shape) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "generic interface overloads of '" + name +
                  "' must have the same declaration kind and arity in one unit");
        continue;
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate generic interface '" + name + "'");
        continue;
      }
      overloads.push_back(GenericInterfaceDecl{
          declaration, current_unit_, local_ordinal});
      continue;
    }
    bool duplicate = false;
    if (const auto found = type_symbols_.find(declaration->name);
        found != type_symbols_.end()) {
      for (const TypeSymbol& symbol : found->second) {
        if (symbol.unit == current_unit_) duplicate = true;
      }
    }
    if (duplicate) {
      error(declaration->span, DiagId::SemaDuplicateName, "duplicate type '" + name + "'");
      continue;
    }
    const TypeId type =
        types_.interface_type(type_key(current_unit_, name, visibility), name);
    if (name == "IFormattable" && programs_[current_unit_] != nullptr &&
        programs_[current_unit_]->unit_name == "std.core.fmt") {
      formattable_interface_ = type;
    }
    type_symbols_[declaration->name].push_back({type, current_unit_, visibility});
    type_decl_units_[type.value()] = current_unit_;
    interface_decl_by_type_[type.value()] = {declaration, current_unit_};
    interface_decls_.emplace(name, std::pair<const ast::InterfaceDecl*, std::uint32_t>{
                                       declaration, current_unit_});
    all_interfaces_.emplace_back(type, declaration);
    if (declaration->is_sealed) sealed_interfaces_.insert(type.value());
    }
  }

  for (const auto& [interface_type, declaration] : all_interfaces_) {
    const std::uint32_t saved_unit = current_unit_;
    const auto owner = interface_decls_.find(std::string(interner_.view(declaration->name)));
    if (owner == interface_decls_.end()) {
      current_unit_ = saved_unit;
      continue;
    }
    current_unit_ = owner->second.second;
    std::vector<TypeId> supers;
    for (const ast::TypeExpr* super : declaration->supers) {
      TypeId lowered = super != nullptr ? types_.unqualified(lower_type(*super))
                                        : types_.error_type();
      if (types_.is_error(lowered)) continue;
      if (types_.is_dynamic_interface(lowered)) lowered = types_.info(lowered).element;
      if (!types_.is_interface(lowered)) {
        error(super->span, DiagId::SemaTypeMismatch,
              "an interface can only inherit from interfaces");
        continue;
      }
      supers.push_back(lowered);
    }
    // A sealed interface's direct sub-interfaces must be sealed (S09.3.R01.6).
    for (TypeId super : supers) {
      if (sealed_interfaces_.contains(super.value()) && !declaration->is_sealed) {
        error(declaration->span, DiagId::SemaUnsupported,
              "a sub-interface of a sealed interface must be sealed");
      }
    }
    interface_supers_[interface_type.value()] = std::move(supers);
    current_unit_ = saved_unit;
  }
  validate_interface_hierarchy();
}

void HirBuilder::validate_interface_hierarchy() {
  // Bound interface inheritance depth before any transitive walk: longest paths are
  // computed by Kahn's algorithm, so nodes on or below a cycle stay at pending > 0.
  {
    std::unordered_map<std::uint32_t, std::size_t> pending;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> children;
    for (const auto& [node, supers] : interface_supers_) pending[node] = 0;
    for (const auto& [node, supers] : interface_supers_) {
      for (TypeId super : supers) {
        if (pending.find(super.value()) == pending.end()) continue;
        children[super.value()].push_back(node);
        ++pending[node];
      }
    }
    std::vector<std::uint32_t> ready;
    for (const auto& [node, count] : pending) {
      if (count == 0) ready.push_back(node);
    }
    std::unordered_map<std::uint32_t, std::uint32_t> depth;
    for (std::size_t i = 0; i < ready.size(); ++i) {
      const std::uint32_t node = ready[i];
      std::uint32_t d = 0;
      const auto found = interface_supers_.find(node);
      if (found != interface_supers_.end()) {
        for (TypeId super : found->second) {
          const auto super_depth = depth.find(super.value());
          if (super_depth != depth.end()) {
            d = std::max(d, super_depth->second + 1);
          }
        }
      }
      if (d > kMaxInterfaceDepth) d = kMaxInterfaceDepth;
      depth[node] = d;
      for (std::uint32_t child : children[node]) {
        if (--pending[child] == 0) ready.push_back(child);
      }
    }
    bool reported = false;
    const auto report_limit = [&](std::uint32_t node) {
      if (reported) return;
      Span span{};
      if (const auto found = interface_decl_by_type_.find(node);
          found != interface_decl_by_type_.end() && found->second.first != nullptr) {
        span = found->second.first->span;
      }
      error(span, DiagId::LimitExceeded,
            "interface inheritance exceeds the " + std::to_string(kMaxInterfaceDepth) +
                "-level limit");
      reported = true;
    };
    for (const auto& [node, d] : depth) {
      if (d >= kMaxInterfaceDepth) report_limit(node);
    }
    for (auto& [node, supers] : interface_supers_) {
      const auto found = depth.find(node);
      if (found != depth.end() && found->second >= kMaxInterfaceDepth) supers.clear();
    }
    std::size_t remaining = 0;
    for (const auto& [node, supers] : interface_supers_) {
      if (!depth.contains(node)) ++remaining;
    }
    if (remaining > kMaxInterfaceDepth) {
      for (const auto& [node, supers] : interface_supers_) {
        if (!depth.contains(node)) report_limit(node);
      }
      for (auto& [node, supers] : interface_supers_) {
        if (!depth.contains(node)) supers.clear();
      }
    }
  }
  const bool saved_allow_self = allow_self_in_types_;
  allow_self_in_types_ = true;
  for (const auto& [interface_type, declaration] : all_interfaces_) {
    std::vector<TypeId> supers;
    collect_supers(interface_type, supers);
    if (std::find(supers.begin(), supers.end(), interface_type) != supers.end()) {
      error(declaration->span, DiagId::SemaUnsupported,
            "interface '" + std::string(interner_.view(declaration->name)) +
                "' has a circular inheritance chain");
      continue;
    }
    // Multi-inheritance conflicts among inherited methods remain errors even when the
    // child interface declares no method of its own (S09.4.R13.5/.7).
    {
      std::vector<const InterfaceSig*> inherited_methods;
      for (TypeId super : supers) {
        const std::vector<InterfaceSig>* signatures = interface_signatures(super);
        if (signatures == nullptr) continue;
        for (const InterfaceSig& signature : *signatures) {
          if (signature.is_static) continue;
          if (std::find(inherited_methods.begin(), inherited_methods.end(),
                        &signature) != inherited_methods.end()) {
            continue;
          }
          inherited_methods.push_back(&signature);
        }
      }
      for (std::size_t i = 0; i < inherited_methods.size(); ++i) {
        int non_virtual = 0;
        int virtual_count = 0;
        std::vector<const ast::InterfaceMethodDecl*> seen_decls;
        for (std::size_t j = 0; j < inherited_methods.size(); ++j) {
          const InterfaceSig* other = inherited_methods[j];
          if (!same_interface_signature(*inherited_methods[i], *other)) continue;
          if (std::find(seen_decls.begin(), seen_decls.end(), other->declaration) !=
              seen_decls.end()) {
            continue;
          }
          seen_decls.push_back(other->declaration);
          if (other->is_virtual) ++virtual_count;
          else ++non_virtual;
        }
        if (non_virtual >= 2) {
          // A child interface may resolve the conflict by declaring its own bodied
          // non-virtual default method with the same signature (S09.4.R13.5).
          bool resolved_by_child = false;
          if (const std::vector<InterfaceSig>* own =
                  interface_signatures(interface_type);
              own != nullptr) {
            for (const ast::InterfaceMethodDecl& method : declaration->methods) {
              if (method.is_static || method.is_virtual || method.is_override ||
                  method.body == nullptr) {
                continue;
              }
              for (const InterfaceSig& signature : *own) {
                if (signature.declaration == &method &&
                    same_interface_signature(signature, *inherited_methods[i])) {
                  resolved_by_child = true;
                  break;
                }
              }
              if (resolved_by_child) break;
            }
          }
          if (!resolved_by_child) {
            error(declaration->span, DiagId::IfaceMultiUnresolved,
                  "conflicting non-virtual interface methods require explicit resolution");
            break;
          }
        }
        if (non_virtual >= 1 && virtual_count >= 1) {
          error(declaration->span, DiagId::IfaceMixedRequiresOverride,
                "mixed virtual/non-virtual inherited methods require 'override'");
          break;
        }
      }
    }
    const std::vector<InterfaceSig>* own_signatures = interface_signatures(interface_type);
    const auto signature_of =
        [&](const ast::InterfaceMethodDecl& method) -> const InterfaceSig* {
      if (own_signatures == nullptr) return nullptr;
      for (const InterfaceSig& signature : *own_signatures) {
        if (signature.declaration == &method) return &signature;
      }
      return nullptr;
    };
    for (const ast::InterfaceMethodDecl& method : declaration->methods) {
      if (method.is_static) {
        if (method.is_virtual || method.is_override || method.is_final) {
          error(method.span, DiagId::SemaUnsupported,
                "a static interface member cannot be virtual, override, or final");
        }
        if (method.is_operator && method.body != nullptr) {
          error(method.span, DiagId::SemaUnsupported,
                "a static interface operator cannot have a default body");
        }
        if (method.is_operator) {
          bool has_self = false;
          for (const ast::Param& param : method.params) {
            if (param.type != nullptr &&
                param.type->kind == ast::NodeKind::NamedType &&
                interner_.view(static_cast<const ast::NamedType&>(*param.type).name) ==
                    "Self") {
              has_self = true;
            }
          }
          if (!has_self) {
            error(method.span, DiagId::SemaTypeMismatch,
                  "a static interface operator must take at least one Self operand");
          }
        }
      }
      if (method.is_final && !method.is_override) {
        error(method.span, DiagId::FinalOutsideIfaceOverride,
              "'final' requires 'override' on an interface method");
      }
      if (method.is_final && method.body == nullptr) {
        error(method.span, DiagId::IfaceFinalNoBody,
              "'final override' requires a default method body");
      }
      const InterfaceSig* own_signature = signature_of(method);
      const InterfaceSig* inherited = nullptr;
      for (TypeId super : supers) {
        const std::vector<InterfaceSig>* signatures = interface_signatures(super);
        if (signatures == nullptr) continue;
        for (const InterfaceSig& signature : *signatures) {
          const bool same = own_signature != nullptr
                                ? same_interface_signature(*own_signature, signature)
                                : signature.name == method.name;
          if (same) {
            inherited = &signature;
            break;
          }
        }
        if (inherited != nullptr) break;
      }
      if (method.is_override) {
        if (inherited == nullptr) {
          error(method.span, DiagId::IfaceOverrideInvalid,
                "'override' has no matching inherited interface method");
        } else if (inherited->is_final) {
          error(method.span, DiagId::IfaceOverrideFinal,
                "cannot override a 'final' interface method");
        } else if (!inherited->is_virtual) {
          error(method.span, DiagId::IfaceOverrideNonvirtual,
                "cannot override a non-virtual interface method");
        }
      } else if (inherited != nullptr) {
        if (inherited->is_virtual) {
          bool has_non_virtual = false;
          for (TypeId super : supers) {
            const std::vector<InterfaceSig>* signatures = interface_signatures(super);
            if (signatures == nullptr) continue;
            for (const InterfaceSig& signature : *signatures) {
              if (signature.name == method.name && !signature.is_virtual) {
                has_non_virtual = true;
              }
            }
          }
          error(method.span,
                has_non_virtual ? DiagId::IfaceMixedRequiresOverride
                                : DiagId::IfaceOverrideInvalid,
                has_non_virtual
                    ? "mixed virtual/non-virtual inherited methods require 'override'"
                    : "redeclaring an inherited interface method requires 'override'");
        } else if (!method.is_static && !inherited->is_static) {
          if (supers.size() <= 1) {
            error(method.span, DiagId::IfaceSingleRedeclare,
                  "a single-inheritance interface cannot redeclare a non-virtual method");
          } else if (method.body == nullptr) {
            // A bodyless declaration defaults to virtual and cannot serve as a
            // non-virtual resolution.
            error(method.span, DiagId::IfaceMultiUnresolved,
                  "conflicting non-virtual interface methods require a bodied default method");
          }
          // A bodied non-virtual default method resolves the multi-inheritance conflict
          // (S09.4.R13.5).
        }
        // A static member may be redeclared by a child interface as an explicit
        // default resolution (decision 86).
      }
    }
  }
  allow_self_in_types_ = saved_allow_self;
}

void HirBuilder::collect_supers(TypeId interface_type, std::vector<TypeId>& out) const {
  const auto found = interface_supers_.find(interface_type.value());
  if (found == interface_supers_.end()) return;
  // Iterative preorder traversal (the graph can be deep; no C++ stack recursion).
  std::vector<TypeId> stack;
  for (auto it = found->second.rbegin(); it != found->second.rend(); ++it) {
    stack.push_back(*it);
  }
  while (!stack.empty()) {
    const TypeId super = stack.back();
    stack.pop_back();
    if (std::find(out.begin(), out.end(), super) != out.end()) continue;
    out.push_back(super);
    const auto next = interface_supers_.find(super.value());
    if (next == interface_supers_.end()) continue;
    for (auto it = next->second.rbegin(); it != next->second.rend(); ++it) {
      stack.push_back(*it);
    }
  }
}

void HirBuilder::declare_struct_names() {
  pending_aggregates_.clear();
  // Register every named aggregate as an incomplete placeholder so fields/payloads can
  // reference the enclosing type (or a later sibling) through pointers/weak/dynamic arrays.
  // Bodies are laid out in declare_struct_bodies() after variants are declared.
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::StructDecl* declaration : programs_[unit]->structs) {
      check_const_decl(*declaration);
      const std::string name(interner_.view(declaration->name));
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      if (!declaration->type_params.empty()) {
        const auto has_local_overload = [&](const auto& map) {
          const auto found = map.find(name);
          if (found == map.end()) return false;
          for (const auto& existing : found->second) {
            if (existing.unit == current_unit_) return true;
          }
          return false;
        };
        if (has_local_overload(generic_variant_decls_) ||
            has_local_overload(generic_union_decls_) ||
            has_local_overload(generic_interfaces_)) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "duplicate generic type '" + name + "'");
          continue;
        }
        auto& overloads = generic_decls_[name];
        bool bad_shape = false;
        bool duplicate = false;
        std::uint32_t local_ordinal = 0;
        for (const GenericDecl& existing : overloads) {
          if (existing.unit != current_unit_) continue;
          if (existing.declaration->type_params.size() != declaration->type_params.size() ||
              !same_value_param_shape(existing.declaration->value_params,
                                      declaration->value_params)) {
            bad_shape = true;
          }
          if (same_constraint_list(existing.declaration->type_constraints,
                                   declaration->type_constraints)) {
            duplicate = true;
          }
          local_ordinal += 1;
        }
        if (bad_shape) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "generic type overloads of '" + name +
                    "' must have the same declaration kind and arity in one unit");
          continue;
        }
        if (duplicate) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "duplicate generic type '" + name + "'");
          continue;
        }
        overloads.push_back(GenericDecl{declaration, current_unit_, local_ordinal});
        continue;
      }
      bool duplicate = false;
      if (const auto found = type_symbols_.find(declaration->name);
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_) duplicate = true;
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName, "duplicate type '" + name + "'");
        continue;
      }
      const TypeId type = types_.declare_aggregate_type(
          type_key(current_unit_, name, visibility), name, declaration->is_class);
      if (name == "String") {
        if (string_type_.valid()) {
          error(declaration->span, DiagId::SemaDuplicateName,
                "'String' is provided by the prelude and cannot be redeclared");
          continue;
        }
        string_type_ = type;
        string_decl_span_ = declaration->span;
      }
      type_symbols_[declaration->name].push_back({type, current_unit_, visibility});
      type_decl_units_[type.value()] = current_unit_;
      pending_aggregates_.push_back({declaration, current_unit_, type});
    }
  }
}

void HirBuilder::check_const_decl(const ast::StructDecl& declaration) {
  if (!declaration.is_const_decl) return;
  if (declaration.is_shared) {
    error(declaration.span, DiagId::SemaConstClassMember,
          "'const shared class' is not supported in 0.1");
    return;
  }
  if (!declaration.promotes.empty()) {
    error(declaration.span, DiagId::SemaConstClassMember,
          "'promote' is not allowed in a const class/struct in 0.1; it exposes a "
          "potentially mutable public surface");
  }
  for (const ast::FieldDecl& field : declaration.fields) {
    if (!field.is_private && !field.is_const) {
      error(field.span, DiagId::SemaConstClassMember,
            "a public instance field of a const " +
                std::string(declaration.is_class ? "class" : "struct") +
                " must be 'const'");
    }
  }
  for (const ast::FuncDecl* method : declaration.methods) {
    if (method == nullptr || method->is_private || method->is_static_method) continue;
    const bool lifecycle =
        method->is_constructor || method->is_destructor || method->is_copy_constructor ||
        method->is_move_constructor || method->is_copy_assignment ||
        method->is_move_assignment;
    if (!lifecycle && !method->is_const_method) {
      error(method->span, DiagId::SemaConstClassMember,
            "a public instance method of a const " +
                std::string(declaration.is_class ? "class" : "struct") +
                " must be declared 'const' (constructors, destructors, and lifecycle "
                "hooks are exempt)");
    }
  }
}

void HirBuilder::complete_struct_body(const PendingAggregate& entry) {
  const ast::StructDecl* declaration = entry.declaration;
  current_unit_ = entry.unit;
  const std::string name(interner_.view(declaration->name));
  if (declaration->is_class && declaration->is_shared) {
    shared_classes_[entry.type.value()] = SharedClassState{};
  }
  std::vector<StructFieldSpec> fields;
  std::vector<PromotedField> promoted;
  std::unordered_map<std::string, bool> seen;
  for (const ast::FieldDecl& field : declaration->fields) {
    if (field.is_anonymous_union) {
      const auto index = static_cast<std::uint32_t>(fields.size());
      std::vector<PromotedField> nested;
      const TypeId anon = build_anonymous_union_type(field, name + ".$anon", nested);
      fields.push_back({"$anon$" + std::to_string(index), anon, field.is_private, false,
                        false});
      for (PromotedField& entry : nested) {
        entry.path.insert(entry.path.begin(), index);
        promoted.push_back(std::move(entry));
      }
      continue;
    }
    if (!field.name.valid()) continue;
    const std::string field_name(interner_.view(field.name));
    if (!seen.emplace(field_name, true).second) {
      error(field.span, DiagId::SemaDuplicateName,
            "duplicate field '" + field_name + "' in '" + name + "'");
      continue;
    }
    TypeId type = field.type != nullptr ? lower_type(*field.type) : types_.error_type();
    if (field.default_init != nullptr && !field.is_const) {
      error(field.span, DiagId::SemaUnsupported,
            "a default member initializer is only allowed on const fields");
    }
    if (types_.is_void(type)) {
      error(field.span, DiagId::SemaVoidValue, "struct field cannot have type 'void'");
      type = types_.error_type();
    }
    if (types_.is_elements(type)) {
      error(field.span, DiagId::SemaTypeMismatch,
            "'Elements<T>' is a borrowed view and cannot be stored in a field");
      type = types_.error_type();
    }
    if (!types_.is_error(type) && type_contains_sync_guard(type)) {
      error(field.span, DiagId::SyncGuardEscape,
            "a sync guard cannot be stored in a field");
      type = types_.error_type();
    }
    if (types_.is_weak(type) && !declaration->is_class) {
      error(field.span, DiagId::SemaTypeMismatch,
            "weak fields are only allowed on classes");
    }
    if (!storage_type_complete(type)) {
      error(field.span, DiagId::SemaTypeMismatch,
            "field '" + field_name + "' has incomplete type '" +
                std::string(types_.name(types_.unqualified(type))) + "'");
      type = types_.error_type();
    }
    if (declaration->is_class && declaration->is_shared) {
      if (!field.is_private && !field.is_const) {
        error(field.span, DiagId::SemaUnsupported,
              "mutable fields of a shared class must be private");
      }
      if (types_.is_weak(type) && types_.is_shared_class(types_.info(type).element)) {
        error(field.span, DiagId::SemaUnsupported,
              "shared class weak references are not supported in 0.1");
      }
      if (!field.is_private) {
        shared_classes_[entry.type.value()].public_fields.push_back(
            SharedClassState::PublicFieldCheck{type, field.span, field.is_const});
      }
    }
    fields.push_back({field_name, type, field.is_private, false, field.is_const});
  }
  std::uint32_t field_depth = 0;
  for (const StructFieldSpec& field : fields) {
    field_depth = std::max(field_depth, types_.value_depth(field.type));
  }
  if (field_depth + 1 > kMaxTypeValueDepth) {
    error(declaration->span, DiagId::LimitExceeded,
          "type nesting exceeds the " + std::to_string(kMaxTypeValueDepth) +
              "-level limit");
    fields.clear();
    promoted.clear();
  }
  ResolvedLayout layout;
  layout.packed = declaration->layout.packed;
  if (const auto resolved = resolve_layout(declaration->layout, declaration->span);
      resolved.has_value()) {
    layout = *resolved;
  }
  validate_layout(fields, layout, declaration->span);
  register_promoted_fields(entry.type, fields, std::move(promoted), name, declaration->span);
  if (!declaration->is_class && layout.packed) {
    pending_packed_checks_.push_back({entry.type, declaration->span, true, false});
  }
  if (declaration->is_class) {
    types_.complete_class(entry.type, fields, declaration->is_shared);
  } else {
    types_.complete_struct(entry.type, fields, layout.packed, layout.align,
                           declaration->is_nocopy, declaration->is_nomove);
  }
  if (!types_.layout_valid(entry.type)) {
    error(declaration->span, DiagId::SemaTypeMismatch,
          "class or struct layout exceeds the supported offset or size representation");
  }
  if (declaration->is_const_decl) types_.mark_const_decl(entry.type);
  declared_structs_.emplace_back(entry.type, declaration);
}

bool HirBuilder::type_expr_layout_ready(const ast::TypeExpr* type,
                                        const std::unordered_set<std::uint32_t>& pending) {
  return type_expr_layout_ready(type, pending, 0);
}

bool HirBuilder::type_expr_layout_ready(
    const ast::TypeExpr* type, const std::unordered_set<std::uint32_t>& pending,
    int depth) {
  if (type == nullptr || depth > 16) return true;
  switch (type->kind) {
    case ast::NodeKind::NamedType: {
      const auto& named = static_cast<const ast::NamedType&>(*type);
      const std::string name(interner_.view(named.name));
      if (const auto resolved = peek_type(name); resolved.has_value()) {
        if (pending.contains(resolved->value())) return false;
        return storage_type_complete(*resolved);
      }
      // An alias keeps its target expression; a parameterized alias cannot be resolved
      // without instantiation and is left to completion.
      if (const auto found = aliases_.find(name); found != aliases_.end()) {
        for (const AliasSymbol& alias : found->second) {
          if (alias.declaration == nullptr || alias.declaration->target == nullptr) {
            continue;
          }
          if (!alias.declaration->type_params.empty()) continue;
          if (!can_see(alias.unit, alias.visibility)) continue;
          return type_expr_layout_ready(alias.declaration->target, pending, depth + 1);
        }
      }
      return true;
    }
    case ast::NodeKind::PointerType: return true;
    case ast::NodeKind::ArrayType:
      return type_expr_layout_ready(
          static_cast<const ast::ArrayType&>(*type).element, pending, depth + 1);
    case ast::NodeKind::GenericType: {
      for (const ast::TypeExpr* argument :
           static_cast<const ast::GenericType&>(*type).args) {
        if (!type_expr_layout_ready(argument, pending, depth + 1)) return false;
      }
      return true;
    }
    default: return true;
  }
}

bool HirBuilder::aggregate_layout_ready(
    const std::vector<const ast::TypeExpr*>& types,
    const std::unordered_set<std::uint32_t>& pending) {
  for (const ast::TypeExpr* type : types) {
    if (!type_expr_layout_ready(type, pending)) return false;
  }
  return true;
}

void HirBuilder::declare_struct_bodies() {
  // Aggregates are completed in dependency order (source order within a unit breaks ties):
  // a variant may name a struct declared later in the same unit, and a struct may name a
  // variant. Each pass completes every declaration whose stored types are laid out already;
  // a remaining cycle falls through to normal completion so its diagnostic names the
  // incomplete dependency.
  struct Work {
    std::uint32_t unit = 0;
    std::uint32_t begin = 0;
    int kind = 0;  // 0 struct/class, 1 union, 2 variant
    std::size_t index = 0;
  };
  std::vector<Work> work;
  work.reserve(pending_aggregates_.size() + pending_unions_.size() +
               pending_variants_.size());
  for (std::size_t i = 0; i < pending_aggregates_.size(); ++i) {
    if (pending_aggregates_[i].declaration == nullptr) continue;
    work.push_back({pending_aggregates_[i].unit,
                    pending_aggregates_[i].declaration->span.begin, 0, i});
  }
  for (std::size_t i = 0; i < pending_unions_.size(); ++i) {
    if (pending_unions_[i].declaration == nullptr) continue;
    work.push_back({pending_unions_[i].unit,
                    pending_unions_[i].declaration->span.begin, 1, i});
  }
  for (std::size_t i = 0; i < pending_variants_.size(); ++i) {
    if (pending_variants_[i].declaration == nullptr) continue;
    work.push_back({pending_variants_[i].unit,
                    pending_variants_[i].declaration->span.begin, 2, i});
  }
  std::sort(work.begin(), work.end(), [](const Work& lhs, const Work& rhs) {
    if (lhs.unit != rhs.unit) return lhs.unit < rhs.unit;
    if (lhs.begin != rhs.begin) return lhs.begin < rhs.begin;
    return lhs.kind < rhs.kind;
  });
  const auto stored_types = [&](const Work& item) {
    std::vector<const ast::TypeExpr*> types;
    if (item.kind == 0) {
      for (const ast::FieldDecl& field :
           pending_aggregates_[item.index].declaration->fields) {
        types.push_back(field.type);
      }
    } else if (item.kind == 1) {
      for (const ast::FieldDecl& field :
           pending_unions_[item.index].declaration->fields) {
        types.push_back(field.type);
      }
    } else {
      for (const ast::VariantAltDecl& alt :
           pending_variants_[item.index].declaration->alternatives) {
        for (const ast::TypeExpr* payload : alt.payload) types.push_back(payload);
      }
    }
    return types;
  };
  const auto type_of = [&](const Work& item) {
    if (item.kind == 0) return pending_aggregates_[item.index].type;
    if (item.kind == 1) return pending_unions_[item.index].type;
    return pending_variants_[item.index].type;
  };
  std::unordered_set<std::uint32_t> incomplete;
  for (const Work& item : work) incomplete.insert(type_of(item).value());
  std::vector<bool> done(work.size(), false);
  const auto complete = [&](const Work& item) {
    if (item.kind == 0) {
      complete_struct_body(pending_aggregates_[item.index]);
    } else if (item.kind == 1) {
      complete_union_body(pending_unions_[item.index]);
    } else {
      complete_variant_body(pending_variants_[item.index]);
    }
  };
  bool progress = true;
  while (progress) {
    progress = false;
    for (std::size_t i = 0; i < work.size(); ++i) {
      if (done[i]) continue;
      const Work& item = work[i];
      current_unit_ = item.unit;
      if (!aggregate_layout_ready(stored_types(item), incomplete)) continue;
      complete(item);
      incomplete.erase(type_of(item).value());
      done[i] = true;
      progress = true;
    }
  }
  for (std::size_t i = 0; i < work.size(); ++i) {
    if (done[i]) continue;
    complete(work[i]);
  }
  pending_aggregates_.clear();
  pending_unions_.clear();
  pending_variants_.clear();
}

void HirBuilder::complete_prelude_string_body() {
  if (!string_type_.valid()) return;
  // Find String's declaration and complete only the helper aggregates/unions referenced
  // by its fields (e.g. the private StringHeap helper), recursively. Interfaces/variants
  // and unrelated user aggregates have not been declared yet at this pass.
  const ast::StructDecl* string_decl = nullptr;
  for (PendingAggregate& entry : pending_aggregates_) {
    if (entry.type == string_type_ && entry.declaration != nullptr) {
      string_decl = entry.declaration;
      break;
    }
  }
  if (string_decl == nullptr) return;

  std::unordered_set<std::string> wanted;
  const std::function<void(const ast::TypeExpr*)> collect_type =
      [&](const ast::TypeExpr* type) {
        if (type == nullptr) return;
        switch (type->kind) {
          case ast::NodeKind::NamedType: {
            const auto& named = static_cast<const ast::NamedType&>(*type);
            if (!named.builtin) wanted.insert(std::string(interner_.view(named.name)));
            return;
          }
          case ast::NodeKind::GenericType: {
            const auto& generic = static_cast<const ast::GenericType&>(*type);
            wanted.insert(std::string(interner_.view(generic.name)));
            for (const ast::TypeExpr* arg : generic.args) collect_type(arg);
            return;
          }
          case ast::NodeKind::PointerType:
            collect_type(static_cast<const ast::PointerType&>(*type).element);
            return;
          case ast::NodeKind::ArrayType:
            collect_type(static_cast<const ast::ArrayType&>(*type).element);
            return;
          case ast::NodeKind::FunctionType: {
            const auto& function = static_cast<const ast::FunctionType&>(*type);
            for (const ast::TypeExpr* param : function.params) collect_type(param);
            collect_type(function.return_type);
            return;
          }
          default: return;
        }
      };
  const std::function<void(const std::vector<ast::FieldDecl>&)> collect_fields =
      [&](const std::vector<ast::FieldDecl>& fields) {
        for (const ast::FieldDecl& field : fields) {
          if (field.is_anonymous_union) {
            collect_fields(field.anonymous_members);
          } else {
            collect_type(field.type);
          }
        }
      };
  collect_fields(string_decl->fields);
  // Helper aggregates can reference further helper aggregates (String -> StringHeap ->
  // StringBuffer); close `wanted` transitively before ordering completion.
  bool wanted_changed = true;
  while (wanted_changed) {
    wanted_changed = false;
    for (PendingAggregate& entry : pending_aggregates_) {
      if (entry.declaration == nullptr || entry.type == string_type_) continue;
      const std::string name(interner_.view(entry.declaration->name));
      if (!wanted.contains(name)) continue;
      const std::size_t before = wanted.size();
      collect_fields(entry.declaration->fields);
      if (wanted.size() != before) wanted_changed = true;
    }
    for (PendingUnion& entry : pending_unions_) {
      if (entry.declaration == nullptr) continue;
      const std::string name(interner_.view(entry.declaration->name));
      if (!wanted.contains(name)) continue;
      const std::size_t before = wanted.size();
      collect_fields(entry.declaration->fields);
      if (wanted.size() != before) wanted_changed = true;
    }
  }

  bool progress = true;
  while (progress) {
    progress = false;
    for (PendingAggregate& entry : pending_aggregates_) {
      if (entry.declaration == nullptr || entry.type == string_type_) continue;
      const std::string name(interner_.view(entry.declaration->name));
      if (!wanted.contains(name)) continue;
      std::vector<const ast::TypeExpr*> types;
      const std::function<void(const std::vector<ast::FieldDecl>&)> collect_deps =
          [&](const std::vector<ast::FieldDecl>& fields) {
            for (const ast::FieldDecl& field : fields) {
              if (field.is_anonymous_union) collect_deps(field.anonymous_members);
              else if (field.type != nullptr) types.push_back(field.type);
            }
          };
      collect_deps(entry.declaration->fields);
      std::function<bool(const ast::TypeExpr*)> dep_ready;
      dep_ready = [&](const ast::TypeExpr* type) -> bool {
        if (type == nullptr) return true;
        switch (type->kind) {
          case ast::NodeKind::NamedType: {
            const auto& named = static_cast<const ast::NamedType&>(*type);
            if (named.builtin) return true;
            const std::string dep(interner_.view(named.name));
            if (dep == "String") return false;
            for (const PendingAggregate& other : pending_aggregates_) {
              if (other.declaration != nullptr && other.type != string_type_ &&
                  interner_.view(other.declaration->name) == dep) {
                return false;
              }
            }
            for (const PendingUnion& other : pending_unions_) {
              if (other.declaration != nullptr &&
                  interner_.view(other.declaration->name) == dep) {
                return false;
              }
            }
            return true;
          }
          case ast::NodeKind::PointerType:
            return dep_ready(static_cast<const ast::PointerType&>(*type).element);
          case ast::NodeKind::ArrayType:
            return dep_ready(static_cast<const ast::ArrayType&>(*type).element);
          case ast::NodeKind::GenericType: {
            const auto& generic = static_cast<const ast::GenericType&>(*type);
            for (const ast::TypeExpr* arg : generic.args) {
              if (!dep_ready(arg)) return false;
            }
            return true;
          }
          default: return true;
        }
      };
      const bool ready = std::all_of(types.begin(), types.end(), dep_ready);
      if (!ready) continue;
      complete_struct_body(entry);
      entry.declaration = nullptr;
      wanted.erase(name);
      progress = true;
    }
    for (PendingUnion& entry : pending_unions_) {
      if (entry.declaration == nullptr) continue;
      const std::string name(interner_.view(entry.declaration->name));
      if (!wanted.contains(name)) continue;
      complete_union_body(entry);
      entry.declaration = nullptr;
      wanted.erase(name);
      progress = true;
    }
  }
  for (PendingAggregate& entry : pending_aggregates_) {
    if (entry.type != string_type_ || entry.declaration == nullptr) continue;
    complete_struct_body(entry);
    entry.declaration = nullptr;
    return;
  }
}
}  // namespace muc
