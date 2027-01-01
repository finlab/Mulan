// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      place resolution and projection building
// not:       assignment lowering
// pass:      sema → hir
// concept:   place resolution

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

TypeId HirBuilder::place_type(const hir::HirPlace& place) {
  if (!place.local.valid() || place.local.value() >= current_->locals.size()) {
    return types_.error_type();
  }
  TypeId type = current_->locals[place.local.value()].type;
  for (const hir::HirProjection& projection : place.projections) {
    if (projection.kind == hir::HirProjection::Kind::Index) {
      if (types_.kind(type) != TypeKind::Array &&
          !types_.is_dynamic_array(type) && !types_.is_elements(type)) {
        return types_.error_type();
      }
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::Deref ||
               projection.kind == hir::HirProjection::Kind::PtrIndex) {
      if (types_.is_class(type) && projection.kind == hir::HirProjection::Kind::Deref) {
        continue;
      }
      if (!types_.is_pointer(type)) return types_.error_type();
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::VariantTag) {
      if (types_.kind(type) != TypeKind::Variant) return types_.error_type();
      type = types_.int_type();
    } else if (projection.kind == hir::HirProjection::Kind::VariantPayload) {
      if (types_.kind(type) != TypeKind::Variant) return types_.error_type();
      const TypeInfo& info = types_.info(type);
      if (projection.field >= info.alternatives.size() ||
          projection.payload_index >= info.alternatives[projection.field].payload.size()) {
        return types_.error_type();
      }
      type = info.alternatives[projection.field].payload[projection.payload_index];
    } else {
      const TypeKind kind = types_.kind(type);
      if (kind != TypeKind::Struct && kind != TypeKind::Union && kind != TypeKind::Class) {
        return types_.error_type();
      }
      const TypeInfo& info = types_.info(type);
      if (projection.field >= info.fields.size()) return types_.error_type();
      type = info.fields[projection.field].type;
    }
  }
  return type;
}

bool HirBuilder::guess_place_is_const(const ast::Expr& expr, std::size_t depth) {
  if (depth >= max_nesting_) return false;
  switch (expr.kind) {
    case ast::NodeKind::Paren:
      return guess_place_is_const(*static_cast<const ast::ParenExpr&>(expr).inner,
                                  depth + 1);
    case ast::NodeKind::This:
      return current_method_is_const_;
    case ast::NodeKind::Identifier: {
      const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
      if (const auto local = find_local(identifier.name); local.has_value()) {
        const hir::HirLocal& info = current_->locals[local->value()];
        return info.is_const || types_.is_const(info.type);
      }
      if (current_this_.valid() &&
          (types_.is_struct(current_method_owner_) ||
           types_.is_class(current_method_owner_))) {
        if (current_method_is_const_) return true;
        const TypeInfo& info = types_.info(current_method_owner_);
        for (const StructField& field : info.fields) {
          if (field.name == interner_.view(identifier.name)) {
            return types_.is_const(field.type);
          }
        }
      }
      return false;
    }
    case ast::NodeKind::Field: {
      const auto& field = static_cast<const ast::FieldExpr&>(expr);
      if (guess_place_is_const(*field.base, depth + 1)) return true;
      const auto base_type = infer_expr_type(*field.base);
      if (!base_type.has_value()) return false;
      const TypeId base = types_.unqualified(*base_type);
      const TypeKind kind = types_.kind(base);
      if (kind != TypeKind::Struct && kind != TypeKind::Class &&
          kind != TypeKind::Union) {
        return false;
      }
      const TypeInfo& info = types_.info(base);
      for (const StructField& candidate : info.fields) {
        if (candidate.name == interner_.view(field.field)) {
          return types_.is_const(candidate.type);
        }
      }
      if (const auto promoted = find_promoted_field(base, interner_.view(field.field));
          promoted.has_value()) {
        return types_.is_const(promoted->type);
      }
      return false;
    }
    case ast::NodeKind::Index: {
      const auto& index_expr = static_cast<const ast::IndexExpr&>(expr);
      if (guess_place_is_const(*index_expr.base, depth + 1)) return true;
      const auto base_type = infer_expr_type(*index_expr.base);
      if (!base_type.has_value()) return false;
      TypeId type = types_.unqualified(*base_type);
      const std::size_t count = 1 + index_expr.extra_indices.size();
      for (std::size_t i = 0; i < count; ++i) {
        if (!types_.is_pointer(type) && !types_.is_dynamic_array(type) &&
            types_.kind(type) != TypeKind::Array && !types_.is_elements(type)) {
          return false;
        }
        const bool element_view = types_.is_elements(type);
        type = types_.info(type).element;
        if (element_view || types_.is_const(type)) return true;
      }
      return false;
    }
    case ast::NodeKind::Unary: {
      const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
      if (unary.op != ast::UnaryOp::Deref) return false;
      if (guess_place_is_const(*unary.operand, depth + 1)) return true;
      const auto operand_type = infer_expr_type(*unary.operand);
      if (!operand_type.has_value()) return false;
      if (types_.is_pointer(*operand_type) ||
          types_.kind(*operand_type) == TypeKind::Array) {
        return types_.is_const(types_.info(*operand_type).element);
      }
      return false;
    }
    default: return false;
  }
}

bool HirBuilder::place_is_const(const hir::HirPlace& place) {
  if (!place.local.valid() || place.local.value() >= current_->locals.size()) {
    return false;
  }
  const hir::HirLocal& local = current_->locals[place.local.value()];
  TypeId type = local.type;
  bool is_const = local.is_const || types_.is_const(type);
  // A `ref`/`const ref` local stores the referent behind an internal pointer. Its first
  // dereference is the binding, not a pointer field: `local.is_const` already describes the
  // referent, so the pointer-deref rule must not overwrite it.
  bool first_binding_deref = local.is_ref;
  for (const hir::HirProjection& projection : place.projections) {
    switch (projection.kind) {
      case hir::HirProjection::Kind::Index: {
        const bool element_view = types_.is_elements(type);
        if (types_.kind(type) != TypeKind::Array && !types_.is_dynamic_array(type) &&
            !element_view) {
          return is_const;
        }
        type = types_.info(type).element;
        is_const = is_const || element_view || types_.is_const(type);
        break;
      }
      case hir::HirProjection::Kind::Deref: {
        if (types_.is_class(type)) break;  // class handle deref keeps the handle constness
        if (!types_.is_pointer(type)) return is_const;
        type = types_.info(type).element;
        if (first_binding_deref) {
          first_binding_deref = false;
          break;
        }
        // A const pointer value does not make its pointee const; only `const T*` does.
        is_const = types_.is_const(type);
        break;
      }
      case hir::HirProjection::Kind::PtrIndex: {
        if (!types_.is_pointer(type)) return is_const;
        type = types_.info(type).element;
        is_const = types_.is_const(type);
        break;
      }
      case hir::HirProjection::Kind::VariantTag: {
        type = types_.int_type();
        is_const = false;
        break;
      }
      case hir::HirProjection::Kind::VariantPayload: {
        if (types_.kind(type) != TypeKind::Variant) return is_const;
        const TypeInfo& info = types_.info(type);
        if (projection.field >= info.alternatives.size() ||
            projection.payload_index >=
                info.alternatives[projection.field].payload.size()) {
          return is_const;
        }
        type = info.alternatives[projection.field].payload[projection.payload_index];
        is_const = is_const || types_.is_const(type);
        break;
      }
      case hir::HirProjection::Kind::Field: {
        const TypeKind kind = types_.kind(type);
        if (kind != TypeKind::Struct && kind != TypeKind::Union &&
            kind != TypeKind::Class) {
          return is_const;
        }
        const TypeInfo& info = types_.info(type);
        if (projection.field >= info.fields.size()) return is_const;
        type = info.fields[projection.field].type;
        is_const = is_const || types_.is_const(type);
        break;
      }
    }
  }
  return is_const;
}

bool HirBuilder::is_const_object_type(TypeId type) const {
  return types_.is_const_decl(types_.unqualified(type));
}

bool HirBuilder::is_this_object_place(const hir::HirPlace& place) const {
  if (!current_this_.valid() || place.local != current_this_) return false;
  for (const hir::HirProjection& projection : place.projections) {
    if (projection.kind != hir::HirProjection::Kind::Deref) return false;
  }
  return true;
}

bool HirBuilder::place_writes_const_object(const hir::HirPlace& place,
                                           hir::HirPlace* object) const {
  if (!place.local.valid() || place.local.value() >= current_->locals.size()) {
    return false;
  }
  TypeId type = current_->locals[place.local.value()].type;
  hir::HirPlace prefix{place.local, {}};
  for (const hir::HirProjection& projection : place.projections) {
    switch (projection.kind) {
      case hir::HirProjection::Kind::Field: {
        const TypeKind kind = types_.kind(type);
        if (kind != TypeKind::Struct && kind != TypeKind::Union &&
            kind != TypeKind::Class) {
          return false;
        }
        if (is_const_object_type(type)) {
          if (object != nullptr) *object = prefix;
          return true;
        }
        const TypeInfo& info = types_.info(type);
        if (projection.field >= info.fields.size()) return false;
        type = info.fields[projection.field].type;
        break;
      }
      case hir::HirProjection::Kind::Index:
        if (types_.kind(type) != TypeKind::Array && !types_.is_dynamic_array(type) &&
            !types_.is_elements(type)) {
          return false;
        }
        type = types_.info(type).element;
        break;
      case hir::HirProjection::Kind::Deref:
        if (types_.is_class(type)) break;  // class handle deref keeps the handle type
        if (!types_.is_pointer(type)) return false;
        type = types_.info(type).element;
        break;
      case hir::HirProjection::Kind::PtrIndex:
        if (!types_.is_pointer(type)) return false;
        type = types_.info(type).element;
        break;
      case hir::HirProjection::Kind::VariantTag:
        type = types_.int_type();
        break;
      case hir::HirProjection::Kind::VariantPayload: {
        if (types_.kind(type) != TypeKind::Variant) return false;
        const TypeInfo& info = types_.info(type);
        if (projection.field >= info.alternatives.size() ||
            projection.payload_index >=
                info.alternatives[projection.field].payload.size()) {
          return false;
        }
        type = info.alternatives[projection.field].payload[projection.payload_index];
        break;
      }
    }
    prefix.projections.push_back(projection);
  }
  return false;
}

void HirBuilder::check_const_object_write(const hir::HirPlace& place, Span span) {
  if (unsafe_depth_ > 0) return;
  hir::HirPlace object;
  if (!place_writes_const_object(place, &object)) return;
  const bool mutable_this =
      !current_method_is_const_ && !current_method_is_static_ && is_this_object_place(object);
  if (mutable_this) return;
  // The existing const-method check owns the diagnostic for writes through `this`.
  if (current_method_is_const_ && is_this_object_place(object)) return;
  error(span, DiagId::SemaConstClassMutation,
        "a const class/struct instance is read-only after construction; only 'this' may be "
        "written from its constructor or lifecycle code");
}

void HirBuilder::check_const_object_call(TypeId receiver_type, const hir::HirPlace& receiver,
                                         bool callee_is_const, Span span) {
  if (unsafe_depth_ > 0 || callee_is_const) return;
  if (!is_const_object_type(receiver_type)) return;
  const bool mutable_this =
      !current_method_is_const_ && !current_method_is_static_ && is_this_object_place(receiver);
  if (mutable_this) return;
  // The existing const-method check owns the diagnostic for calls through `this`.
  if (current_method_is_const_ && is_this_object_place(receiver)) return;
  error(span, DiagId::SemaConstClassMutation,
        "cannot call a non-const method on a const class/struct instance after construction");
}

HirExprId HirBuilder::build_index(const ast::Expr& index, Span span) {
  HirExprId value = build_expr(index, TypeId{});
  const TypeId raw = unit_.expr(value).type;
  const TypeId type = types_.unqualified(raw);
  const TypeId isize = types_.isize_type();
  if (type == isize || types_.is_error(type)) {
    // A const view of a signed scalar carries the same value; index positions need the
    // plain type for the HIR verifier.
    return raw == type ? value
                       : unit_.add_expr(isize, unit_.expr(value).span,
                                        hir::HirCast{value});
  }
  // S02.2.R04.2 with S02.3.R07: any signed integer whose value set fits isize may index,
  // including an equal-width spelling such as `long` on a 64-bit target. HIR records an
  // explicit cast so the verifier does not have to special-case index contexts.
  if (types_.is_signed_integer(type) &&
      types_.info(type).bits <= types_.info(isize).bits) {
    return unit_.add_expr(isize, unit_.expr(value).span, hir::HirCast{value});
  }
  error(span, DiagId::SemaTypeMismatch,
        "array index must be isize or a signed integer that fits isize; use 'as isize'");
  return value;
}

std::optional<hir::HirPlace> HirBuilder::materialize_place(const ast::Expr& target) {
  bool enum_member_value = false;
  const ast::Expr* target_inner = &target;
  while (target_inner->kind == ast::NodeKind::Paren) {
    target_inner = static_cast<const ast::ParenExpr&>(*target_inner).inner;
  }
  if (target_inner->kind == ast::NodeKind::Field) {
    const auto& field = static_cast<const ast::FieldExpr&>(*target_inner);
    if (!field.arrow && field.base != nullptr &&
        field.base->kind == ast::NodeKind::Identifier) {
      const auto& base_name = static_cast<const ast::IdentifierExpr&>(*field.base).name;
      if (const auto type = peek_type(interner_.view(base_name));
          type.has_value() && types_.is_enum(*type)) {
        for (const EnumVariant& variant : types_.info(*type).variants) {
          if (variant.name == interner_.view(field.field)) {
            enum_member_value = true;
            break;
          }
        }
      }
    }
  }
  if (!enum_member_value && place_capable_expr(target)) {
    const std::size_t errors_before = diag_.error_count();
    if (auto place = resolve_place(target); place.has_value()) return place;
    if (diag_.error_count() > errors_before) return std::nullopt;
  }
  HirExprId value = build_expr(target, TypeId{});
  const TypeId type = unit_.expr(value).type;
  if (types_.is_void(type)) {
    error(target.span, DiagId::SemaVoidValue,
          "cannot use a 'void' value as a member base or place");
    return std::nullopt;
  }
  if (types_.is_error(type)) return std::nullopt;
  const LocalId temp =
      add_local(interner_.intern("$tmp"), type, false, false, target.span, false);
  merge_origins(temp, expr_origins(value));
  if (move_exprs_.contains(value.value())) {
    // The materialized place takes the value over; keep the move so the source is
    // left as a zeroed shell instead of being copied and double-owned.
    if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
      const hir::HirPlace moved_place = read->place;
      unit_.expr(value).data = hir::HirMove{moved_place};
    }
  }
  pending_stmts_.push_back(
      unit_.add_stmt(target.span, hir::HirAssign{hir::HirPlace{temp, {}}, value}));
  return hir::HirPlace{temp, {}};
}

bool HirBuilder::flatten_field_chain(const ast::Expr& expr,
                                     std::vector<InternedString>& names) {
  std::vector<InternedString> reversed;
  const ast::Expr* cursor = &expr;
  while (cursor->kind == ast::NodeKind::Field) {
    const auto& field = static_cast<const ast::FieldExpr&>(*cursor);
    if (field.arrow || field.base == nullptr) return false;
    reversed.push_back(field.field);
    cursor = field.base;
  }
  if (cursor->kind != ast::NodeKind::Identifier) return false;
  names.push_back(static_cast<const ast::IdentifierExpr&>(*cursor).name);
  for (auto it = reversed.rbegin(); it != reversed.rend(); ++it) names.push_back(*it);
  return names.size() >= 2;
}

std::optional<HirBuilder::QualifiedName> HirBuilder::split_qualified_name(
    const ast::Expr& expr, Span span, bool report) {
  std::vector<InternedString> names;
  if (!flatten_field_chain(expr, names)) return std::nullopt;
  if (find_local(names[0]) ||
      find_extern_var(names[0], span, false).has_value()) {
    return std::nullopt;
  }
  std::optional<UnitPrefixResolution> missing;
  std::string missing_prefix;
  for (std::size_t len = names.size() - 1; len >= 1; --len) {
    std::string prefix(interner_.view(names[0]));
    for (std::size_t i = 1; i < len; ++i) {
      prefix += ".";
      prefix += interner_.view(names[i]);
    }
    UnitPrefixResolution resolved = resolve_unit_prefix(prefix);
    if (resolved.status == UnitPrefixResolution::Status::Found) {
      QualifiedName result;
      result.unit = resolved.unit;
      result.unit_name = std::move(resolved.full_name);
      result.trailing.assign(names.begin() + static_cast<std::ptrdiff_t>(len),
                             names.end());
      return result;
    }
    if (resolved.status == UnitPrefixResolution::Status::Ambiguous ||
        resolved.status == UnitPrefixResolution::Status::Private) {
      if (report) report_unit_prefix_error(resolved, prefix, span);
      return std::nullopt;
    }
    if (resolved.status == UnitPrefixResolution::Status::NotImported &&
        !missing.has_value()) {
      missing = std::move(resolved);
      missing_prefix = std::move(prefix);
    }
  }
  if (missing.has_value() && report) {
    report_unit_prefix_error(*missing, missing_prefix, span);
  }
  return std::nullopt;
}

std::optional<hir::HirPlace> HirBuilder::build_global_place(
    const ast::Expr& target, Span span) {
  std::vector<const ast::Expr*> path;
  const ast::Expr* cursor = &target;
  while (true) {
    if (cursor->kind == ast::NodeKind::Field) {
      const auto& field = static_cast<const ast::FieldExpr&>(*cursor);
      if (field.arrow || field.base == nullptr) return std::nullopt;
      path.push_back(cursor);
      cursor = field.base;
      continue;
    }
    if (cursor->kind == ast::NodeKind::Index) {
      const auto& index = static_cast<const ast::IndexExpr&>(*cursor);
      if (index.base == nullptr || !index.extra_indices.empty()) return std::nullopt;
      path.push_back(cursor);
      cursor = index.base;
      continue;
    }
    break;
  }
  if (cursor->kind != ast::NodeKind::Identifier || path.empty()) return std::nullopt;
  const auto& identifier = static_cast<const ast::IdentifierExpr&>(*cursor);
  if (find_local(identifier.name)) return std::nullopt;

  // A qualified global (`unit.var`, `a.b.var`) names its unit through the innermost field
  // nodes; the unit must be imported (S15.3.R03.3/S15.3.R04).
  std::vector<const ast::Expr*> inner_fields;
  for (auto it = path.rbegin(); it != path.rend() && (*it)->kind == ast::NodeKind::Field;
       ++it) {
    inner_fields.push_back(*it);
  }
  InternedString var_name = identifier.name;
  std::optional<ExternVarRef> external;
  std::size_t consumed = 0;
  std::optional<UnitPrefixResolution> missing;
  std::string missing_prefix;
  for (std::size_t len = inner_fields.size(); len >= 1; --len) {
    std::string prefix(interner_.view(identifier.name));
    for (std::size_t i = 0; i + 1 < len; ++i) {
      prefix += ".";
      prefix +=
          interner_.view(static_cast<const ast::FieldExpr&>(*inner_fields[i]).field);
    }
    UnitPrefixResolution resolved = resolve_unit_prefix(prefix);
    if (resolved.status == UnitPrefixResolution::Status::Found) {
      const InternedString candidate =
          static_cast<const ast::FieldExpr&>(*inner_fields[len - 1]).field;
      const auto ref = find_extern_var_in_unit(resolved.unit, candidate);
      if (ref.has_value()) {
        var_name = ref->symbol;
        external = *ref;
        consumed = len;
        break;
      }
      continue;
    }
    if (resolved.status == UnitPrefixResolution::Status::Ambiguous ||
        resolved.status == UnitPrefixResolution::Status::Private) {
      report_unit_prefix_error(resolved, prefix, span);
      return std::nullopt;
    }
    if (resolved.status == UnitPrefixResolution::Status::NotImported &&
        !missing.has_value()) {
      missing = std::move(resolved);
      missing_prefix = std::move(prefix);
    }
  }
  if (!external.has_value() && missing.has_value()) {
    report_unit_prefix_error(*missing, missing_prefix, span);
    return std::nullopt;
  }
  if (!external.has_value()) {
    if (const auto ref = find_extern_var(identifier.name, span);
        ref.has_value()) {
      var_name = ref->symbol;
      external = *ref;
    }
  }
  if (!external.has_value()) return std::nullopt;
  const bool const_object_view =
      external->is_runtime_object && external->is_const_object;
  if (unsafe_depth_ == 0 && !const_object_view) {
    error(span, DiagId::UnsafeUnitVarAccess,
          "accessing a global variable's members requires an 'unsafe' block");
  }
  const TypeId base_type = const_object_view ? types_.const_type(external->type)
                                             : external->type;
  const TypeId pointer_type = types_.pointer_to(base_type);
  const HirExprId address = unit_.add_expr(
      pointer_type, span, hir::HirGlobalAddress{var_name, base_type});
  const LocalId temp = add_local(interner_.intern("$global$" + std::to_string(match_counter_++)),
                                 pointer_type, false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{temp, address}));
  hir::HirPlace place{
      temp, {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
  for (std::size_t i = path.size() - consumed; i > 0; --i) {
    const ast::Expr* node = path[i - 1];
    const TypeId current = place_type(place);
    if (node->kind == ast::NodeKind::Field) {
      const auto& field = static_cast<const ast::FieldExpr&>(*node);
      if (types_.kind(current) == TypeKind::Class) {
        // Class handles access their heap object through an implicit, checked deref.
        place.projections.push_back(
            hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
      }
      if (types_.kind(current) != TypeKind::Struct &&
          types_.kind(current) != TypeKind::Union &&
          types_.kind(current) != TypeKind::Class) {
        error(node->span, DiagId::SemaTypeMismatch,
              "field access requires a struct, union, or class");
        return std::nullopt;
      }
      const TypeInfo& info = types_.info(current);
      std::optional<std::uint32_t> field_index;
      for (std::size_t i = 0; i < info.fields.size(); ++i) {
        if (info.fields[i].name == interner_.view(field.field)) {
          field_index = static_cast<std::uint32_t>(i);
          break;
        }
      }
      if (!field_index.has_value()) {
        if (const auto promoted = find_promoted_field(current, interner_.view(field.field));
            promoted.has_value()) {
          append_promoted_field(place, current, *promoted, node->span);
          continue;
        }
        if (const auto promote = find_promote_member(current, interner_.view(field.field));
            promote.has_value() && promote->is_field) {
          if (!promoted_member_visible(*promote)) {
            error(node->span, DiagId::SemaUnknownName,
                  "promoted field '" + std::string(interner_.view(field.field)) +
                      "' is not visible: the field type '" +
                      std::string(types_.name(promote->source_type)) +
                      "' is not visible from this unit");
            return std::nullopt;
          }
          append_promote_member_place(place, current, *promote, node->span);
          continue;
        }
        error(node->span, DiagId::SemaUnknownName,
              "type '" + type_name(current) + "' has no field '" +
                  std::string(interner_.view(field.field)) + "'");
        return std::nullopt;
      }
      place.projections.push_back(hir::HirProjection{
          hir::HirProjection::Kind::Field, HirExprId{}, *field_index});
      continue;
    }
    const auto& index = static_cast<const ast::IndexExpr&>(*node);
    if (types_.is_pointer(current)) {
      if (const_object_view && unsafe_depth_ == 0) {
        error(node->span, DiagId::PointerExplosionUnsafe,
              "indexing a pointer requires an 'unsafe' block");
      }
      place.projections.push_back(hir::HirProjection{
          hir::HirProjection::Kind::PtrIndex, build_index(*index.index, node->span), 0});
    } else if (types_.kind(current) == TypeKind::Array ||
               types_.is_dynamic_array(current) || types_.is_elements(current)) {
      place.projections.push_back(hir::HirProjection{
          hir::HirProjection::Kind::Index, build_index(*index.index, node->span), 0});
    } else {
      // A user `operator[]` on a global struct/class: let expression resolution handle it.
      return std::nullopt;
    }
  }
  return place;
}

std::optional<hir::HirPlace> HirBuilder::resolve_place(const ast::Expr& target,
                                                       bool suppress_unknown) {
  if (resolve_place_depth_ >= static_cast<int>(max_nesting_)) {
    if (!place_depth_reported_) {
      error(target.span, DiagId::SemaUnsupported,
            "expression nesting exceeds the " + std::to_string(max_nesting_) +
                "-level limit");
      place_depth_reported_ = true;
    }
    return std::nullopt;
  }
  ++resolve_place_depth_;
  std::optional<hir::HirPlace> place = resolve_place_impl(target, suppress_unknown);
  --resolve_place_depth_;
  if (resolve_place_depth_ == 0 && place.has_value()) {
    check_local_borrow_access(*place, target.span, false);
  }
  return place;
}

std::optional<hir::HirPlace> HirBuilder::resolve_place_impl(const ast::Expr& target,
                                                            bool suppress_unknown) {
  if (target.kind == ast::NodeKind::Paren) {
    return resolve_place(*static_cast<const ast::ParenExpr&>(target).inner,
                         suppress_unknown);
  }
  if (target.kind == ast::NodeKind::Field || target.kind == ast::NodeKind::Index) {
    // A unit-qualified value (`u1.cs`, `(u1.cs)`, `lib.u1.gs[i]`) is a place rooted at its
    // unit-level object; resolve it before the generic member path treats `u1` as a name.
    if (split_qualified_name(target, target.span, false).has_value()) {
      if (auto global = build_global_place(target, target.span); global.has_value()) {
        return global;
      }
    }
  }
  if (target.kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(target);
    const auto local = find_local(identifier.name);
    if (local) {
      if (const auto checked = checked_ref_bindings_.find(local->value());
          checked != checked_ref_bindings_.end()) {
        // Scoped payload refs re-check the active tag at every use (S03.5.R05/R06).
        pending_stmts_.push_back(unit_.add_stmt(
            target.span,
            hir::HirTagCheck{checked->second.first, checked->second.second}));
      }
      if (current_->locals[local->value()].is_ref) {
        return hir::HirPlace{
            *local, {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
      }
      return hir::HirPlace{*local, {}};
    }
    // Implicit `this.field` inside a struct or class method.
    if (current_this_.valid() && (types_.is_struct(current_method_owner_) ||
                                  types_.is_class(current_method_owner_))) {
      if (active_captures_ != nullptr) captured_this_ = true;
      const TypeInfo& info = types_.info(current_method_owner_);
      for (std::size_t i = 0; i < info.fields.size(); ++i) {
        if (info.fields[i].name == interner_.view(identifier.name)) {
          hir::HirPlace base_place{
              current_this_,
              {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
          note_shared_field_access(current_method_owner_, static_cast<std::uint32_t>(i),
                                   base_place, target.span);
          return hir::HirPlace{
              current_this_,
              {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0},
               hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{},
                                  static_cast<std::uint32_t>(i)}}};
        }
      }
      if (const auto promoted =
              find_promoted_field(current_method_owner_, interner_.view(identifier.name));
          promoted.has_value()) {
        hir::HirPlace place{
            current_this_,
            {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
        append_promoted_field(place, current_method_owner_, *promoted, target.span);
        return place;
      }
      // Promoted names are not members of the wrapper inside its own bodies (03
      // S03.2.R03.9): write the field path (`a.v` / `p->v`) instead of a bare name.
    }
    if (const auto external = find_extern_var(identifier.name, target.span);
        external.has_value()) {
      return build_unit_object_place(*external, target.span, "access");
    }
    bool visible_constant = false;
    if (const auto found = manifest_symbols_.find(identifier.name);
        found != manifest_symbols_.end()) {
      for (const ManifestSymbol& symbol : found->second) {
        if (can_see(symbol.unit, symbol.visibility)) visible_constant = true;
      }
    }
    if (visible_constant) {
      // The value path reports ambiguity; a failed quiet lookup means the name was already
      // diagnosed, so stop instead of recursing through `build_expr`.
      if (!find_manifest(identifier.name, target.span, false).has_value()) {
        return std::nullopt;
      }
      const HirExprId value = build_expr(target, TypeId{});
      const TypeId type = unit_.expr(value).type;
      const LocalId temp = add_local(
          interner_.intern("$const" + std::to_string(match_counter_++)), type, false,
          true, target.span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(target.span, hir::HirLocalDecl{temp, value}));
      return hir::HirPlace{temp, {}};
    }
    bool enclosing_local = false;
    for (auto scope = lambda_enclosing_scopes_.rbegin();
         scope != lambda_enclosing_scopes_.rend(); ++scope) {
      if (scope->contains(identifier.name)) {
        enclosing_local = true;
        break;
      }
    }
    if (current_is_lambda_ && enclosing_local) {
      error(target.span, DiagId::LambdaCaptureMissing,
            "variable '" + std::string(interner_.view(identifier.name)) +
                "' is not captured; add it to the lambda capture list");
    } else if (!suppress_unknown) {
      error(target.span, DiagId::SemaUnknownName,
            "unknown name '" + std::string(interner_.view(identifier.name)) + "'");
    }
    return std::nullopt;
  }
  if (target.kind == ast::NodeKind::This) {
    if (!current_this_.valid()) {
      error(target.span, DiagId::SemaUnsupported,
            current_method_is_static_ ? "'this' is not available in a static method"
                                      : "'this' is only valid in methods");
      return std::nullopt;
    }
    if (active_captures_ != nullptr) captured_this_ = true;
    if (current_this_.value() < current_->locals.size() &&
        (types_.is_class(current_->locals[current_this_.value()].type) ||
         types_.is_weak(current_->locals[current_this_.value()].type))) {
      return hir::HirPlace{current_this_, {}};
    }
    return hir::HirPlace{current_this_,
                         {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
  }
  if (target.kind == ast::NodeKind::Unary) {
    const auto& unary = static_cast<const ast::UnaryExpr&>(target);
    if (unary.op != UnaryOp::Deref) {
      error(target.span, DiagId::SemaUnsupported,
            "this unary expression is not a valid assignment target");
      return std::nullopt;
    }
    // The synthesized `*p` of an `unsafe promote` pointer receiver is safe by the author
    // assertion (03 S03.2.R03.13); the expression builder applies the same exemption.
    if (unsafe_depth_ == 0 && !unary.is_promoted_deref) {
      error(target.span, DiagId::PointerExplosionUnsafe,
            "dereferencing a pointer requires an 'unsafe' block");
    }
    // `*this` is the receiver value: `this.field`/`this[i]` already dereference the
    // receiver pointer, so an explicit deref adds no projection.
    if (unary.operand->kind == ast::NodeKind::This && current_this_.valid() &&
        current_this_.value() < current_->locals.size() &&
        types_.is_pointer(current_->locals[current_this_.value()].type)) {
      return hir::HirPlace{current_this_,
                           {hir::HirProjection{hir::HirProjection::Kind::Deref,
                                               HirExprId{}, 0}}};
    }
    std::optional<hir::HirPlace> pointer;
    if (place_capable_expr(*unary.operand)) {
      pointer = resolve_place(*unary.operand, suppress_unknown);
    }
    if (!pointer) {
      // An rvalue pointer (`*(&p)`, `*f()`): materialize it into a temporary place.
      const HirExprId value = build_expr(*unary.operand, TypeId{});
      if (!value.valid()) return std::nullopt;
      const TypeId pointer_type = unit_.expr(value).type;
      if (!types_.is_pointer(pointer_type) &&
          types_.kind(pointer_type) != TypeKind::Array) {
        error(target.span, DiagId::SemaTypeMismatch, "'*' requires a pointer operand");
        return std::nullopt;
      }
      const LocalId temp = add_local(
          interner_.intern("$tmp_deref" + std::to_string(match_counter_++)),
          pointer_type, false, true, target.span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(target.span, hir::HirLocalDecl{temp, value}));
      pointer = hir::HirPlace{temp, {}};
    }
    const TypeId pointer_type = place_type(*pointer);
    if (!types_.is_pointer(pointer_type)) {
      error(target.span, DiagId::SemaTypeMismatch, "'*' requires a pointer operand");
      return std::nullopt;
    }
    pointer->projections.push_back(
        hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
    pointer->projections.back().trusted = unary.is_promoted_deref;
    return pointer;
  }
  if (target.kind == ast::NodeKind::Index) {
    const auto& index = static_cast<const ast::IndexExpr&>(target);
    std::optional<hir::HirPlace> base;
    if (place_capable_expr(*index.base)) {
      base = resolve_place(*index.base, suppress_unknown);
    }
    if (!base) {
      // `(new T[n])[i]` and similar rvalue bases: materialize the value into a statement
      // temporary so the subscript has a place to project from.
      const HirExprId value = build_expr(*index.base, TypeId{});
      if (!value.valid()) return std::nullopt;
      const TypeId base_type = unit_.expr(value).type;
      if (types_.is_error(base_type)) return std::nullopt;
      if (!types_.is_dynamic_array(base_type) && types_.kind(base_type) != TypeKind::Array &&
          !types_.is_elements(base_type) && !types_.is_pointer(base_type)) {
        error(target.span, DiagId::SemaTypeMismatch,
              "indexing a value that is neither an array nor a pointer");
        return std::nullopt;
      }
      const LocalId temp = add_local(
          interner_.intern("$tmp_index" + std::to_string(match_counter_++)), base_type,
          false, false, target.span, false);
      pending_stmts_.push_back(unit_.add_stmt(
          target.span,
          hir::HirLocalDecl{temp, materialize_copy(value, target.span)}));
      base = hir::HirPlace{temp, {}};
    }
    // Built-in arrays take exactly one subscript per bracket (`a[i][j]`); multiple
    // subscripts in one bracket are reserved for a user `operator[](isize, isize)`.
    if (!index.extra_indices.empty()) {
      error(target.span, DiagId::SemaUnsupported,
            "built-in arrays take one subscript per bracket; write 'a[i][j]'");
      return std::nullopt;
    }
    const auto append_index = [&](const ast::Expr& subscript,
                                  std::optional<hir::HirPlace>& place) -> bool {
      const TypeId current = place_type(*place);
      if (is_string_type(current)) {
        error(target.span, DiagId::SemaConstAssignment,
              "String is immutable; its bytes cannot be assigned");
        return false;
      }
      if (types_.kind(current) == TypeKind::Array ||
          types_.is_dynamic_array(current) || types_.is_elements(current)) {
        place->projections.push_back(hir::HirProjection{
            hir::HirProjection::Kind::Index, build_index(subscript, target.span), 0});
        return true;
      }
      if (types_.is_pointer(current)) {
        if (unsafe_depth_ == 0) {
          error(target.span, DiagId::PointerExplosionUnsafe,
                "indexing a pointer requires an 'unsafe' block");
        }
        place->projections.push_back(hir::HirProjection{
            hir::HirProjection::Kind::PtrIndex, build_index(subscript, target.span), 0});
        return true;
      }
      if (types_.is_error(current)) return false;
      error(target.span, DiagId::SemaTypeMismatch,
            "indexing a value that is neither an array nor a pointer");
      return false;
    };
    if (!append_index(*index.index, base)) return std::nullopt;
    return base;
  }
  if (target.kind == ast::NodeKind::Field) {
    const auto& field = static_cast<const ast::FieldExpr&>(target);
    // `Color.Red` as a place: an enum member is a constant, not storage. Resolve the
    // qualifier as a type before the generic "unknown name" path reports the base.
    if (!field.arrow && field.base != nullptr &&
        field.base->kind == ast::NodeKind::Identifier) {
      const auto& base_name = static_cast<const ast::IdentifierExpr&>(*field.base).name;
      if (const auto type = peek_type(interner_.view(base_name));
          type.has_value() && types_.is_enum(*type)) {
        for (const EnumVariant& variant : types_.info(*type).variants) {
          if (variant.name == interner_.view(field.field)) {
            error(target.span, DiagId::SemaConstAssignment,
                  "enum member '" + std::string(interner_.view(field.field)) +
                      "' is a constant; it cannot be assigned or addressed");
            return std::nullopt;
          }
        }
      }
    }
    std::optional<hir::HirPlace> base;
    TypeId struct_type = types_.error_type();
    if (field.arrow) {
      hir::HirPlace pointer_place;
      TypeId pointer_type = types_.error_type();
      if (field.base->kind == ast::NodeKind::This) {
        if (!current_this_.valid()) {
          error(target.span, DiagId::SemaUnsupported,
                current_method_is_static_ ? "'this' is not available in a static method"
                                          : "'this' is only valid in methods");
          return std::nullopt;
        }
        pointer_place = hir::HirPlace{current_this_, {}};
        pointer_type = current_->locals[current_this_.value()].type;
      } else {
        std::optional<hir::HirPlace> resolved = materialize_place(*field.base);
        if (!resolved) return std::nullopt;
        pointer_place = *resolved;
        pointer_type = place_type(pointer_place);
      }
      if (!types_.is_pointer(pointer_type)) {
        error(target.span, DiagId::SemaTypeMismatch, "'->' requires a pointer on the left");
        return std::nullopt;
      }
      // `->` dereferences a raw pointer. The method receiver (`this->…`) is the one safe
      // pointer here; every other pointer dereference needs an `unsafe` block.
      if (field.base->kind != ast::NodeKind::This && unsafe_depth_ == 0) {
        error(target.span, DiagId::PointerExplosionUnsafe,
              "dereferencing a pointer with '->' requires an 'unsafe' block");
      }
      struct_type = types_.info(pointer_type).element;
      if (!types_.is_struct(struct_type) && !types_.is_union(struct_type)) {
        error(target.span, DiagId::SemaTypeMismatch,
              "'->' requires a pointer to a struct or union");
        return std::nullopt;
      }
      pointer_place.projections.push_back(
          hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
      base = pointer_place;
    } else {
      if (field.base->kind == ast::NodeKind::Call ||
          field.base->kind == ast::NodeKind::Index) {
        bool ref_handled = false;
        base = resolve_ref_assignment_place(*field.base, target.span,
                                            &ref_handled, false);
        if (!base.has_value() && ref_handled) return std::nullopt;
      }
      if (!base.has_value()) base = materialize_place(*field.base);
      if (!base) return std::nullopt;
      struct_type = place_type(*base);
      const TypeKind base_kind = types_.kind(struct_type);
      if (base_kind == TypeKind::Class) {
        // Class handles access their heap object through an implicit, checked deref.
        base->projections.push_back(
            hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
      } else if (base_kind != TypeKind::Struct && base_kind != TypeKind::Union) {
        if (base_kind != TypeKind::Error) {
          error(target.span, DiagId::SemaTypeMismatch,
                "field access on a value that is not a struct, union, or class");
        }
        return std::nullopt;
      }
    }

    const TypeInfo& info = types_.info(struct_type);
    std::optional<std::uint32_t> index;
    for (std::size_t i = 0; i < info.fields.size(); ++i) {
      if (info.fields[i].name == interner_.view(field.field)) {
        index = static_cast<std::uint32_t>(i);
        break;
      }
    }
    if (!index) {
      if (const auto promoted = find_promoted_field(struct_type, interner_.view(field.field));
          promoted.has_value()) {
        append_promoted_field(*base, struct_type, *promoted, target.span);
        return base;
      }
      // `this.v` does not reach the promoted surface inside the declaring type: promoted
      // names are not members of the wrapper (03 S03.2.R03.9). `this.a.v` still resolves
      // because its receiver is the field `a`, not `this`.
      if (const auto promote = find_promote_member(struct_type, interner_.view(field.field));
          !is_this_expr(field.base) && promote.has_value() && promote->is_field) {
        if (!promoted_member_visible(*promote)) {
          error(target.span, DiagId::SemaUnknownName,
                "promoted field '" + std::string(interner_.view(field.field)) +
                    "' is not visible: the field type '" +
                    std::string(types_.name(promote->source_type)) +
                    "' is not visible from this unit");
          return std::nullopt;
        }
        append_promote_member_place(*base, struct_type, *promote, target.span);
        return base;
      }
      error(target.span, DiagId::SemaUnknownName,
            "struct '" + std::string(types_.name(struct_type)) + "' has no field '" +
                std::string(interner_.view(field.field)) + "'");
      return std::nullopt;
    }
    if (info.fields[*index].is_private && current_method_owner_ != struct_type &&
        !field.is_promote_source) {
      error(target.span, DiagId::SemaPrivateAccess,
            "field '" + std::string(interner_.view(field.field)) + "' of '" +
                std::string(types_.name(struct_type)) + "' is private");
    }
    note_shared_field_access(struct_type, *index, *base, target.span);
    base->projections.push_back(hir::HirProjection{hir::HirProjection::Kind::Field,
                                                   HirExprId{}, *index});
    return base;
  }
  error(target.span, DiagId::SemaUnsupported, "this place expression is not implemented yet");
  return std::nullopt;
}

hir::HirPlace HirBuilder::compound_write_place(hir::HirPlace* place, Span span) {
  hir::HirPlace write = *place;
  const auto materialize = [&](HirExprId& read_index, HirExprId& write_index) {
    if (!read_index.valid()) return;
    const TypeId index_type = unit_.expr(read_index).type;
    const LocalId temp =
        add_local(interner_.intern("$idx"), index_type, false, false, span, false);
    pending_stmts_.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{temp, {}}, read_index}));
    const auto read = [&]() {
      return unit_.add_expr(index_type, span,
                            hir::HirPlaceRead{hir::HirPlace{temp, {}}});
    };
    read_index = read();
    write_index = read();
  };
  for (std::size_t i = 0; i < place->projections.size(); ++i) {
    hir::HirProjection& projection = place->projections[i];
    if (projection.kind != hir::HirProjection::Kind::Index &&
        projection.kind != hir::HirProjection::Kind::PtrIndex) {
      continue;
    }
    materialize(projection.index, write.projections[i].index);
  }
  return write;
}
}  // namespace muc
