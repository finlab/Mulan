// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      anonymous union synthesis and promoted member lookup
// not:       ordinary struct/union field lowering
// pass:      sema → hir
// concept:   anonymous unions

#include "hir/hir_builder.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"
#include "config/compiler_limits.hpp"
#include "hir/builder/detail.hpp"

namespace muc {

TypeId HirBuilder::build_anonymous_union_type(const ast::FieldDecl& declaration,
                                              std::string_view display,
                                              std::vector<PromotedField>& promoted) {
  const std::string key = "$anon$" + std::to_string(anonymous_union_counter_++);
  const TypeId type = types_.declare_union(key, std::string(display));
  std::vector<StructFieldSpec> fields;
  std::unordered_map<std::string, bool> seen;
  for (const ast::FieldDecl& member : declaration.anonymous_members) {
    if (member.is_anonymous_union) {
      const auto index = static_cast<std::uint32_t>(fields.size());
      std::vector<PromotedField> nested;
      const TypeId nested_type = build_anonymous_union_type(member, display, nested);
      fields.push_back({"$anon$" + std::to_string(index), nested_type, false, false, false});
      for (PromotedField& entry : nested) {
        if (!seen.emplace(entry.name, true).second) {
          error(member.span, DiagId::SemaDuplicateName,
                "duplicate union member '" + entry.name + "'");
          continue;
        }
        entry.path.insert(entry.path.begin(), index);
        promoted.push_back(std::move(entry));
      }
      continue;
    }
    if (!member.name.valid() || member.type == nullptr) continue;
    const std::string member_name(interner_.view(member.name));
    if (!seen.emplace(member_name, true).second) {
      error(member.span, DiagId::SemaDuplicateName,
            "duplicate union member '" + member_name + "'");
      continue;
    }
    TypeId member_type = lower_type(*member.type);
    if (types_.is_const(member_type)) {
      error(member.span, DiagId::SemaUnsupported,
            "union member '" + member_name + "' cannot be const");
      member_type = types_.unqualified(member_type);
    }
    if (types_.is_void(member_type)) {
      error(member.span, DiagId::SemaVoidValue, "union member cannot have type 'void'");
      member_type = types_.error_type();
    }
    if (types_.is_elements(member_type)) {
      error(member.span, DiagId::SemaTypeMismatch,
            "'Elements<T>' is a borrowed view and cannot be stored in a field");
      member_type = types_.error_type();
    }
    if (!storage_type_complete(member_type)) {
      error(member.span, DiagId::SemaTypeMismatch,
            "union member '" + member_name + "' has incomplete type '" +
                std::string(types_.name(types_.unqualified(member_type))) + "'");
      member_type = types_.error_type();
    }
    const auto index = static_cast<std::uint32_t>(fields.size());
    fields.push_back({member_name, member_type, member.is_private, false, member.is_const});
    promoted.push_back({member_name, {index}, member_type, member.is_private});
  }
  ResolvedLayout layout;
  layout.packed = declaration.layout.packed;
  if (const auto resolved = resolve_layout(declaration.layout, declaration.span);
      resolved.has_value()) {
    layout = *resolved;
  }
  std::uint32_t field_depth = 0;
  for (const StructFieldSpec& field : fields) {
    field_depth = std::max(field_depth, types_.value_depth(field.type));
  }
  if (field_depth + 1 > kMaxTypeValueDepth) {
    error(declaration.span, DiagId::LimitExceeded,
          "type nesting exceeds the " + std::to_string(kMaxTypeValueDepth) +
              "-level limit");
    fields.clear();
    promoted.clear();
  }
  validate_layout(fields, layout, declaration.span);
  if (!declaration.is_unsafe_union) {
    validate_packed_fields(fields, layout.packed, /*is_union=*/true, declaration.span);
  }
  types_.complete_union(type, fields, layout.packed, layout.align,
                        declaration.is_unsafe_union);
  if (!types_.layout_valid(type)) {
    error(declaration.span, DiagId::SemaTypeMismatch,
          "union layout exceeds the supported size representation");
  }
  promoted_fields_[type.value()] = promoted;
  return type;
}

void HirBuilder::register_promoted_fields(TypeId container,
                                          const std::vector<StructFieldSpec>& fields,
                                          std::vector<PromotedField> promoted,
                                          std::string_view name, Span span) {
  if (promoted.empty()) return;
  std::unordered_map<std::string, bool> taken;
  for (const StructFieldSpec& field : fields) {
    if (field.name.rfind("$anon$", 0) == 0) continue;
    taken.emplace(field.name, true);
  }
  std::vector<PromotedField> unique;
  unique.reserve(promoted.size());
  for (PromotedField& entry : promoted) {
    if (!taken.emplace(entry.name, true).second) {
      error(span, DiagId::SemaDuplicateName,
            "anonymous union member '" + entry.name + "' conflicts with another member of '" +
                std::string(name) + "'");
      continue;
    }
    unique.push_back(std::move(entry));
  }
  promoted_fields_[container.value()] = std::move(unique);
}

std::optional<HirBuilder::PromotedField> HirBuilder::find_promoted_field(
    TypeId type, std::string_view name) const {
  type = types_.unqualified(type);
  const auto found = promoted_fields_.find(type.value());
  if (found == promoted_fields_.end()) return std::nullopt;
  for (const PromotedField& field : found->second) {
    if (field.name == name) return field;
  }
  return std::nullopt;
}

std::optional<std::uint64_t> HirBuilder::promoted_field_offset(
    TypeId container, const PromotedField& promoted) const {
  std::uint64_t offset = 0;
  TypeId current = container;
  for (const std::uint32_t index : promoted.path) {
    if (!types_.valid(current)) return std::nullopt;
    const TypeInfo& info = types_.info(current);
    if (index >= info.fields.size()) return std::nullopt;
    offset += info.fields[index].offset;
    current = info.fields[index].type;
  }
  return offset;
}

void HirBuilder::append_promoted_field(hir::HirPlace& place, TypeId container,
                                       const PromotedField& promoted, Span span) {
  if (promoted.is_private && current_method_owner_ != types_.unqualified(container)) {
    error(span, DiagId::SemaPrivateAccess,
          "field '" + promoted.name + "' of '" +
              std::string(types_.name(types_.unqualified(container))) + "' is private");
  }
  for (const std::uint32_t index : promoted.path) {
    place.projections.push_back(
        hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{}, index});
  }
}

}  // namespace muc
