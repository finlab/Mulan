// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      union and struct aggregate construction expressions
// not:       brace initializers or constructor overload resolution
// pass:      sema → hir
// concept:   aggregate construction

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/string_interner.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

HirExprId HirBuilder::build_union_construction(TypeId type, const ast::CallExpr& call,
                                               Span span) {
  if (call.args.empty()) return zero_expr(type, span);
  if (call.args.size() > 1) {
    error(span, DiagId::SemaTypeMismatch,
          "a union construction may set at most one member");
    return make_error(span);
  }
  const TypeId base = types_.unqualified(type);
  const TypeInfo& info = types_.info(base);
  if (info.fields.empty()) {
    error(span, DiagId::SemaTypeMismatch, "union has no members to initialize");
    return make_error(span);
  }
  const bool named = !call.arg_names.empty() && call.arg_names[0].valid();
  if (!named) {
    if (info.fields[0].is_private && current_method_owner_ != base) {
      error(span, DiagId::SemaPrivateAccess,
            "member '" + info.fields[0].name + "' of '" + info.name + "' is private");
      return make_error(span);
    }
    return unit_.add_expr(
        type, span,
        hir::HirUnionLiteral{0,
                             as_moved_value(build_expr(*call.args[0],
                                                       info.fields[0].type))});
  }
  const std::string_view name = interner_.view(call.arg_names[0]);
  for (std::size_t i = 0; i < info.fields.size(); ++i) {
    if (info.fields[i].name != name) continue;
    if (info.fields[i].is_private && current_method_owner_ != base) {
      error(span, DiagId::SemaPrivateAccess,
            "member '" + std::string(name) + "' of '" + info.name + "' is private");
      return make_error(span);
    }
    return unit_.add_expr(
        type, span,
        hir::HirUnionLiteral{static_cast<std::uint32_t>(i),
                             as_moved_value(build_expr(*call.args[0],
                                                       info.fields[i].type))});
  }
  const auto promoted = find_promoted_field(base, name);
  if (!promoted.has_value() || promoted->path.empty()) {
    error(span, DiagId::SemaUnknownName,
          "union '" + info.name + "' has no member '" + std::string(name) + "'");
    return make_error(span);
  }
  if (promoted->is_private && current_method_owner_ != base) {
    error(span, DiagId::SemaPrivateAccess,
          "member '" + std::string(name) + "' of '" + info.name + "' is private");
    return make_error(span);
  }
  std::vector<TypeId> types_along{base};
  TypeId current = base;
  for (std::size_t k = 0; k < promoted->path.size(); ++k) {
    if (!types_.valid(current)) break;
    const TypeId current_base = types_.unqualified(current);
    if (types_.kind(current_base) != TypeKind::Union &&
        types_.kind(current_base) != TypeKind::Struct) {
      current = types_.error_type();
      break;
    }
    const TypeInfo& current_info = types_.info(current_base);
    if (promoted->path[k] >= current_info.fields.size()) {
      current = types_.error_type();
      break;
    }
    current = current_info.fields[promoted->path[k]].type;
    types_along.push_back(current);
  }
  if (!types_.valid(current) || types_.is_error(current)) {
    error(span, DiagId::SemaUnsupported,
          "cannot resolve anonymous union construction path for '" +
              std::string(name) + "'");
    return make_error(span);
  }
  HirExprId value = as_moved_value(build_expr(*call.args[0], promoted->type));
  for (std::size_t k = promoted->path.size(); k-- > 0;) {
    const TypeId union_type = types_along[k];
    if (types_.kind(types_.unqualified(union_type)) != TypeKind::Union) {
      error(span, DiagId::SemaUnsupported,
            "anonymous union construction path is not a union");
      return make_error(span);
    }
    value = unit_.add_expr(union_type, span,
                           hir::HirUnionLiteral{promoted->path[k], value});
  }
  return value;
}

HirExprId HirBuilder::build_struct_aggregate_construction(TypeId struct_type,
                                                          const ast::CallExpr& call,
                                                          Span span, bool any_named) {
  const TypeId base = types_.unqualified(struct_type);
  const TypeInfo& info = types_.info(base);
  bool ok = true;
  if (call.args.size() > info.fields.size()) {
    error(span, DiagId::SemaArgumentCount,
          "'" + std::string(info.name) + "' has " +
              std::to_string(info.fields.size()) + " field(s), got " +
              std::to_string(call.args.size()) + " value(s)");
    ok = false;
  }
  std::vector<HirExprId> values(info.fields.size());
  if (any_named) {
    struct PendingInit {
      const ast::Expr* expr = nullptr;
      bool promoted = false;
      std::optional<PromotedField> promoted_field;
      Span span{};
    };
    std::vector<PendingInit> pending(info.fields.size());
    std::vector<bool> seen(info.fields.size(), false);
    for (std::size_t i = 0; i < call.args.size(); ++i) {
      if (i >= call.arg_names.size() || !call.arg_names[i].valid()) continue;
      const std::string_view name = interner_.view(call.arg_names[i]);
      std::optional<std::size_t> slot;
      for (std::size_t f = 0; f < info.fields.size(); ++f) {
        if (info.fields[f].name == name) {
          slot = f;
          break;
        }
      }
      if (slot.has_value()) {
        if (seen[*slot]) {
          error(call.args[i]->span, DiagId::NamedArgMismatch,
                "'" + std::string(info.name) + "' has no unique field named '" +
                    std::string(name) + "'");
          ok = false;
          continue;
        }
        if (info.fields[*slot].is_private && current_method_owner_ != base) {
          error(call.args[i]->span, DiagId::SemaPrivateAccess,
                "field '" + info.fields[*slot].name + "' of '" + info.name +
                    "' is private");
          ok = false;
        }
        seen[*slot] = true;
        pending[*slot].expr = call.args[i];
        pending[*slot].span = call.args[i]->span;
        continue;
      }
      const auto promoted = find_promoted_field(base, name);
      if (!promoted.has_value() || promoted->path.empty()) {
        error(call.args[i]->span, DiagId::NamedArgMismatch,
              "'" + std::string(info.name) + "' has no unique field named '" +
                  std::string(name) + "'");
        ok = false;
        continue;
      }
      const std::uint32_t outer = promoted->path.front();
      if (promoted->is_private && current_method_owner_ != base) {
        error(call.args[i]->span, DiagId::SemaPrivateAccess,
              "field '" + std::string(name) + "' of '" + info.name + "' is private");
        if (outer < seen.size()) seen[outer] = true;
        ok = false;
        continue;
      }
      if (promoted->path.size() < 2) {
        error(call.args[i]->span, DiagId::SemaUnknownName,
              "cannot initialize anonymous union member '" + std::string(name) +
                  "' by name");
        ok = false;
        continue;
      }
      if (outer >= seen.size() || seen[outer]) {
        if (outer < seen.size()) {
          error(call.args[i]->span, DiagId::NamedArgMismatch,
                "anonymous union containing '" + std::string(name) +
                    "' is already initialized");
        }
        ok = false;
        continue;
      }
      seen[outer] = true;
      pending[outer].expr = call.args[i];
      pending[outer].promoted = true;
      pending[outer].promoted_field = *promoted;
      pending[outer].span = call.args[i]->span;
    }
    for (std::size_t f = 0; f < info.fields.size(); ++f) {
      if (seen[f]) continue;
      const bool anon = info.fields[f].name.rfind("$anon$", 0) == 0;
      error(span, DiagId::NamedArgMismatch,
            "missing named initializer for " +
                std::string(anon ? "an anonymous union" : "field '" + info.fields[f].name + "'"));
      ok = false;
    }
    if (!ok) return make_error(span);
    // Named aggregate arguments are evaluated in declaration order.
    for (std::size_t f = 0; f < info.fields.size(); ++f) {
      if (!pending[f].promoted) {
        values[f] = as_moved_value(build_expr(*pending[f].expr, info.fields[f].type));
        continue;
      }
      const PromotedField& promoted = *pending[f].promoted_field;
      std::vector<TypeId> types_along{base};
      TypeId current = base;
      for (std::size_t k = 0; k < promoted.path.size(); ++k) {
        if (!types_.valid(current)) break;
        const TypeId current_base = types_.unqualified(current);
        if (types_.kind(current_base) != TypeKind::Union &&
            types_.kind(current_base) != TypeKind::Struct) {
          current = types_.error_type();
          break;
        }
        const TypeInfo& current_info = types_.info(current_base);
        if (promoted.path[k] >= current_info.fields.size()) {
          current = types_.error_type();
          break;
        }
        current = current_info.fields[promoted.path[k]].type;
        types_along.push_back(current);
      }
      if (!types_.valid(current) || types_.is_error(current)) {
        error(pending[f].span, DiagId::SemaUnsupported,
              "cannot resolve anonymous union initializer path for '" +
                  std::string(promoted.name) + "'");
        return make_error(span);
      }
      HirExprId value = as_moved_value(build_expr(*pending[f].expr, promoted.type));
      for (std::size_t k = promoted.path.size(); k-- > 1;) {
        const TypeId union_type = types_along[k];
        if (types_.kind(types_.unqualified(union_type)) != TypeKind::Union) {
          error(pending[f].span, DiagId::SemaUnsupported,
                "anonymous union initializer path is not a union");
          return make_error(span);
        }
        value = unit_.add_expr(
            union_type, pending[f].span,
            hir::HirUnionLiteral{promoted.path[k], value});
      }
      values[f] = value;
    }
    return unit_.add_expr(struct_type, span, hir::HirStructLiteral{std::move(values)});
  }
  const ast::StructDecl* declaration = find_struct_declaration(base);
  LocalId literal_self{};
  const auto ensure_literal_self = [&]() {
    if (!literal_self.valid()) {
      literal_self = add_local(
          interner_.intern("$dmi_self" + std::to_string(match_counter_++)),
          types_.pointer_to(base), false, false, span);
    }
    return literal_self;
  };
  for (std::size_t i = 0; i < info.fields.size(); ++i) {
    if (info.fields[i].is_private && current_method_owner_ != base) {
      error(span, DiagId::SemaPrivateAccess,
            "field '" + info.fields[i].name + "' of '" + info.name + "' is private");
    }
    const TypeId field_type = info.fields[i].type;
    if (i < call.args.size()) {
      values[i] = as_moved_value(build_expr(*call.args[i], field_type));
      continue;
    }
    const ast::FieldDecl* field_decl = nullptr;
    if (declaration != nullptr && i < declaration->fields.size()) {
      field_decl = &declaration->fields[i];
    }
    if (field_decl != nullptr && field_decl->default_init != nullptr) {
      values[i] = build_default_member_initializer(
          declaration, base, *field_decl, field_type, ensure_literal_self());
      continue;
    }
    if (info.fields[i].is_const) {
      error(span, DiagId::SemaMissingInitializer,
            "const field '" + info.fields[i].name + "' must be initialized");
      ok = false;
    }
    values[i] = default_field_value(field_type, span);
  }
  if (!ok) return make_error(span);
  hir::HirStructLiteral literal{std::move(values)};
  literal.self = literal_self;
  return unit_.add_expr(struct_type, span, std::move(literal));
}

}  // namespace muc
