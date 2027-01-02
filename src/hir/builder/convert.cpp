// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      implicit conversion and default-value synthesis
// not:       argument passing and reference handling
// pass:      sema → hir
// concept:   expression conversion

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

HirExprId HirBuilder::make_error(Span span) {
  return unit_.add_expr(types_.error_type(), span, hir::HirError{});
}

const ast::StructDecl* HirBuilder::find_struct_declaration(TypeId type) const {
  for (const auto& [declared_type, declaration] : declared_structs_) {
    if (declared_type == type) return declaration;
  }
  if (const auto found = generic_instance_decls_.find(type.value());
      found != generic_instance_decls_.end()) {
    return found->second;
  }
  return nullptr;
}

HirExprId HirBuilder::default_field_value(TypeId type, Span span) {
  return default_value(type, span);
}

bool HirBuilder::default_value_is_zero(TypeId type) {
  const TypeId base = types_.unqualified(type);
  switch (types_.kind(base)) {
    case TypeKind::Bool:
    case TypeKind::Pointer:
    case TypeKind::Class:
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::FunctionPointer:
    case TypeKind::Delegate:
    case TypeKind::DynamicArray:
    case TypeKind::Weak:
    case TypeKind::Null:
    case TypeKind::Union:
      return true;
    case TypeKind::Enum: {
      const auto& variants = types_.info(base).variants;
      return variants.empty() || variants.front().value == 0;
    }
    case TypeKind::Array:
      return default_value_is_zero(types_.info(base).element);
    default:
      // Integer, float, and any other type whose default_value falls back to zero_expr.
      // Structs (user/default field initializers) and variants stay conservative.
      return types_.is_integer(base) || types_.is_float(base);
  }
}

void HirBuilder::check_default_member_initializer_order(
    const ast::StructDecl* declaration, std::size_t field_index,
    const ast::Expr& value_expr) {
  if (declaration == nullptr) return;
  const auto is_later_field = [&](InternedString name) -> bool {
    if (!name.valid()) return false;
    const std::string_view view = interner_.view(name);
    for (std::size_t i = 0; i < declaration->fields.size(); ++i) {
      const ast::FieldDecl& candidate = declaration->fields[i];
      if (!candidate.name.valid()) continue;
      if (interner_.view(candidate.name) == view) return i >= field_index;
    }
    return false;
  };
  const auto unwrap_this = [](const ast::Expr* expr) {
    while (expr != nullptr && expr->kind == ast::NodeKind::Paren) {
      expr = static_cast<const ast::ParenExpr*>(expr)->inner;
    }
    return expr;
  };
  std::function<void(const ast::BlockStmt*)> walk_block;
  std::function<void(const ast::Stmt*)> walk_stmt;
  std::function<void(const ast::Expr*)> walk = [&](const ast::Expr* expr) {
    if (expr == nullptr) return;
    switch (expr->kind) {
      case ast::NodeKind::Identifier: {
        const auto& id = static_cast<const ast::IdentifierExpr&>(*expr);
        if (is_later_field(id.name)) {
          error(expr->span, DiagId::SemaUnknownName,
                "field '" + std::string(interner_.view(id.name)) +
                    "' cannot be used before it is initialized in a default member "
                    "initializer");
        }
        return;
      }
      case ast::NodeKind::Paren:
        walk(static_cast<const ast::ParenExpr&>(*expr).inner);
        return;
      case ast::NodeKind::Unary:
        walk(static_cast<const ast::UnaryExpr&>(*expr).operand);
        return;
      case ast::NodeKind::Binary: {
        const auto& binary = static_cast<const ast::BinaryExpr&>(*expr);
        walk(binary.lhs);
        walk(binary.rhs);
        return;
      }
      case ast::NodeKind::IfExpr: {
        const auto& if_expr = static_cast<const ast::IfExpr&>(*expr);
        walk(if_expr.condition);
        walk_block(if_expr.then_branch);
        if (if_expr.else_if != nullptr) {
          walk(static_cast<const ast::Expr*>(if_expr.else_if));
        } else {
          walk_block(if_expr.else_branch);
        }
        return;
      }
      case ast::NodeKind::Call: {
        const auto& call = static_cast<const ast::CallExpr&>(*expr);
        walk(call.callee);
        for (const ast::Expr* arg : call.args) walk(arg);
        for (const ast::Expr* arg : call.value_args) walk(arg);
        return;
      }
      case ast::NodeKind::Field: {
        const auto& field = static_cast<const ast::FieldExpr&>(*expr);
        const ast::Expr* base = unwrap_this(field.base);
        if (base != nullptr && base->kind == ast::NodeKind::This) {
          if (is_later_field(field.field)) {
            error(expr->span, DiagId::SemaUnknownName,
                  "field '" + std::string(interner_.view(field.field)) +
                      "' cannot be used before it is initialized in a default member "
                      "initializer");
          }
          return;
        }
        walk(field.base);
        return;
      }
      case ast::NodeKind::Index: {
        const auto& index = static_cast<const ast::IndexExpr&>(*expr);
        walk(index.base);
        walk(index.index);
        for (const ast::Expr* extra : index.extra_indices) walk(extra);
        return;
      }
      case ast::NodeKind::Cast:
        walk(static_cast<const ast::CastExpr&>(*expr).value);
        return;
      case ast::NodeKind::Is:
        walk(static_cast<const ast::IsExpr&>(*expr).value);
        return;
      case ast::NodeKind::Question:
        walk(static_cast<const ast::QuestionExpr&>(*expr).value);
        return;
      case ast::NodeKind::ArrayLiteral: {
        const auto& array = static_cast<const ast::ArrayLiteralExpr&>(*expr);
        for (const ast::Expr* element : array.elements) walk(element);
        return;
      }
      case ast::NodeKind::NamedInit:
        walk(static_cast<const ast::NamedInitExpr&>(*expr).value);
        return;
      case ast::NodeKind::SizeofExpr:
        return;
      default:
        return;
    }
  };
  walk_stmt = [&](const ast::Stmt* stmt) {
    if (stmt == nullptr) return;
    switch (stmt->kind) {
      case ast::NodeKind::Block:
        walk_block(static_cast<const ast::BlockStmt*>(stmt));
        return;
      case ast::NodeKind::ExprStmt:
        walk(static_cast<const ast::ExprStmt*>(stmt)->expr);
        return;
      case ast::NodeKind::DeclStmt: {
        const auto& decl = static_cast<const ast::DeclStmt&>(*stmt);
        walk(decl.init);
        for (const auto& [name, extra] : decl.extra_declarators) {
          (void)name;
          walk(extra);
        }
        return;
      }
      case ast::NodeKind::AssignStmt: {
        const auto& assign = static_cast<const ast::AssignStmt&>(*stmt);
        walk(assign.target);
        walk(assign.value);
        return;
      }
      case ast::NodeKind::Return:
        walk(static_cast<const ast::ReturnStmt&>(*stmt).value);
        return;
      case ast::NodeKind::ThrowStmt:
        walk(static_cast<const ast::ThrowStmt&>(*stmt).value);
        return;
      case ast::NodeKind::IfStmt: {
        const auto& if_stmt = static_cast<const ast::IfStmt&>(*stmt);
        walk(if_stmt.condition);
        walk_block(if_stmt.then_branch);
        walk_stmt(if_stmt.else_branch);
        return;
      }
      case ast::NodeKind::WhileStmt: {
        const auto& while_stmt = static_cast<const ast::WhileStmt&>(*stmt);
        walk(while_stmt.condition);
        walk_block(while_stmt.body);
        return;
      }
      case ast::NodeKind::ForStmt: {
        const auto& for_stmt = static_cast<const ast::ForStmt&>(*stmt);
        walk_stmt(for_stmt.init);
        walk(for_stmt.condition);
        walk_stmt(for_stmt.step);
        walk_block(for_stmt.body);
        return;
      }
      case ast::NodeKind::MatchStmt: {
        const auto& match_stmt = static_cast<const ast::MatchStmt&>(*stmt);
        walk(match_stmt.scrutinee);
        for (const ast::MatchArmAst& arm : match_stmt.arms) {
          walk(arm.guard);
          walk_stmt(arm.body != nullptr ? static_cast<const ast::Stmt*>(arm.body)
                                        : arm.single);
        }
        return;
      }
      case ast::NodeKind::UnsafeStmt:
        walk_block(static_cast<const ast::UnsafeStmt&>(*stmt).body);
        return;
      case ast::NodeKind::LockStmt:
        walk_block(static_cast<const ast::LockStmt&>(*stmt).body);
        return;
      case ast::NodeKind::TryStmt: {
        const auto& try_stmt = static_cast<const ast::TryStmt&>(*stmt);
        walk_block(try_stmt.body);
        for (const ast::CatchClause& clause : try_stmt.catches) {
          walk_block(clause.body);
        }
        return;
      }
      default:
        return;
    }
  };
  walk_block = [&](const ast::BlockStmt* block) {
    if (block == nullptr) return;
    for (const ast::Stmt* stmt : block->stmts) walk_stmt(stmt);
  };
  walk(&value_expr);
}

HirExprId HirBuilder::build_default_member_initializer(
    const ast::StructDecl* declaration, TypeId owner, const ast::FieldDecl& field,
    TypeId field_type, LocalId literal_this) {
  const std::uint32_t saved_unit = current_unit_;
  const TypeId saved_owner = current_method_owner_;
  const auto saved_type_bindings = type_bindings_;
  const auto saved_value_bindings = value_bindings_;
  const LocalId saved_this = current_this_;
  const FuncId saved_function = current_func_id_;
  const bool saved_method_const = current_method_is_const_;
  const bool saved_method_static = current_method_is_static_;
  if (declaration != nullptr) {
    for (std::size_t u = 0; u < programs_.size(); ++u) {
      for (const ast::StructDecl* candidate : programs_[u]->structs) {
        if (candidate == declaration) {
          current_unit_ = static_cast<std::uint32_t>(u);
          break;
        }
      }
    }
  }
  const TypeId owner_base = types_.unqualified(owner);
  if (owner_base.valid()) {
    if (const auto bindings =
            generic_instance_type_bindings_.find(owner_base.value());
        bindings != generic_instance_type_bindings_.end()) {
      for (const auto& [name, type] : bindings->second) type_bindings_[name] = type;
    }
    if (const auto bindings =
            generic_instance_value_bindings_.find(owner_base.value());
        bindings != generic_instance_value_bindings_.end()) {
      for (const auto& [name, value] : bindings->second) value_bindings_[name] = value;
    }
  }
  current_method_owner_ = owner_base;
  if (current_ != nullptr && types_.is_struct(owner_base) &&
      !types_.is_const(owner_base)) {
    if (literal_this.valid()) {
      // The aggregate literal binds this local to the real destination before fields.
      current_this_ = literal_this;
    } else {
      const std::string suffix = std::to_string(match_counter_++);
      const LocalId self = add_local(interner_.intern("$dmi_self" + suffix), owner_base,
                                     false, false, field.span);
      pending_stmts_.push_back(unit_.add_stmt(
          field.span, hir::HirLocalDecl{self, zero_expr(owner_base, field.span)}));
      const TypeId this_type = types_.pointer_to(owner_base);
      const LocalId this_local = add_local(interner_.intern("$dmi_this" + suffix), this_type,
                                           false, false, field.span);
      const HirExprId address = unit_.add_expr(
          this_type, field.span, hir::HirAddressOf{hir::HirPlace{self, {}}});
      pending_stmts_.push_back(
          unit_.add_stmt(field.span, hir::HirLocalDecl{this_local, address}));
      current_this_ = this_local;
    }
  } else {
    current_this_ = LocalId{};
  }
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  const HirExprId value = build_expr(*field.default_init, field_type);
  current_unit_ = saved_unit;
  current_method_owner_ = saved_owner;
  type_bindings_ = saved_type_bindings;
  value_bindings_ = saved_value_bindings;
  current_this_ = saved_this;
  current_func_id_ = saved_function;
  current_method_is_const_ = saved_method_const;
  current_method_is_static_ = saved_method_static;
  return value;
}

bool HirBuilder::static_array_element_count(TypeId type, std::uint64_t limit,
                                            std::uint64_t& total) const {
  std::uint64_t product = 1;
  TypeId current = types_.unqualified(type);
  while (types_.valid(current) && types_.kind(current) == TypeKind::Array) {
    const std::uint64_t length = types_.info(current).length;
    if (length == 0) {
      total = 0;
      return true;
    }
    if (product > limit / length) return false;
    product *= length;
    current = types_.unqualified(types_.info(current).element);
  }
  total = product;
  return true;
}

HirExprId HirBuilder::default_value(TypeId type, Span span) {
  if (!types_.valid(type) || types_.is_error(type)) return make_error(span);
  const TypeId base = types_.unqualified(type);
  if (types_.is_elements(base)) {
    error(span, DiagId::SemaTypeMismatch,
          "'Elements<T>' is a read-only view and has no default value");
    return make_error(span);
  }
  if (const auto ctor = default_constructor_for(base, span); ctor.has_value()) {
    return unit_.add_expr(base, span, hir::HirConstruct{*ctor, {}});
  }
  switch (types_.kind(base)) {
    case TypeKind::Enum: {
      const auto& variants = types_.info(base).variants;
      const std::uint64_t value =
          variants.empty() ? 0 : static_cast<std::uint64_t>(variants.front().value);
      return unit_.add_expr(base, span, hir::HirIntLiteral{value});
    }
    case TypeKind::Union: return zero_expr(base, span);
    case TypeKind::Variant: {
      std::unordered_set<std::uint32_t> seen;
      if (!type_has_default_value(base, seen)) {
        error(span, DiagId::SemaMissingInitializer,
              "variant '" + type_name(base) + "' has no default value");
        return make_error(span);
      }
      std::vector<HirExprId> args;
      for (TypeId payload : types_.info(base).alternatives.front().payload) {
        args.push_back(default_value(payload, span));
      }
      return unit_.add_expr(base, span, hir::HirVariantConstruct{0, std::move(args)});
    }
    case TypeKind::Array: {
      const auto& array = types_.info(base);
      if (default_value_is_zero(array.element)) {
        // All-zero default: one zero value instead of an element literal (a large buffer
        // such as byte[65535] must not expand 65535 temporaries into the MIR/IR).
        return zero_expr(base, span);
      }
      std::uint64_t total_elements = 0;
      if (!static_array_element_count(base, kMaxExpandedArrayElements,
                                      total_elements)) {
        error(span, DiagId::SemaTypeMismatch,
              "array default initialization exceeds the element expansion limit");
        return make_error(span);
      }
      std::vector<HirExprId> elements;
      elements.reserve(static_cast<std::size_t>(array.length));
      for (std::uint64_t i = 0; i < array.length; ++i) {
        elements.push_back(default_value(array.element, span));
      }
      return unit_.add_expr(base, span, hir::HirArrayLiteral{std::move(elements)});
    }
    case TypeKind::Struct: {
      if (has_user_constructor(base)) {
        error(span, DiagId::SemaMissingInitializer,
              "type '" + type_name(base) + "' has no default value");
        return make_error(span);
      }
      if (dtor_ids_.contains(base.value())) return zero_expr(base, span);
      const TypeInfo& info = types_.info(base);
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
      std::vector<HirExprId> fields;
      fields.reserve(info.fields.size());
      for (std::size_t i = 0; i < info.fields.size(); ++i) {
        const StructField& field = info.fields[i];
        const ast::FieldDecl* field_decl = nullptr;
        if (declaration != nullptr && i < declaration->fields.size()) {
          field_decl = &declaration->fields[i];
        }
        if (field_decl != nullptr && field_decl->default_init != nullptr) {
          fields.push_back(build_default_member_initializer(
              declaration, base, *field_decl, field.type, ensure_literal_self()));
        } else {
          if (field.is_const) {
            error(span, DiagId::SemaMissingInitializer,
                  "const field '" + field.name + "' must be initialized");
          }
          fields.push_back(default_value(field.type, span));
        }
      }
      hir::HirStructLiteral literal{std::move(fields)};
      literal.self = literal_self;
      return unit_.add_expr(base, span, std::move(literal));
    }
    default: return zero_expr(base, span);
  }
}

HirExprId HirBuilder::zero_expr(TypeId type, Span span) {
  if (types_.valid(type) && types_.kind(type) == TypeKind::Struct) {
    if (dtor_ids_.contains(type.value())) {
      // A manually managed struct's fields are the destructor's responsibility; zeroing the
      // whole value avoids field-wise releases running on an uninitialized temporary.
      return unit_.add_expr(type, span, hir::HirZero{});
    }
    const TypeInfo& info = types_.info(type);
    std::vector<HirExprId> fields;
    fields.reserve(info.fields.size());
    for (const StructField& field : info.fields) {
      fields.push_back(zero_expr(field.type, span));
    }
    return unit_.add_expr(type, span, hir::HirStructLiteral{std::move(fields)});
  }
  return unit_.add_expr(type, span, hir::HirZero{});
}

bool HirBuilder::can_convert_to_elements(TypeId source, TypeId target) const {
  if (!types_.valid(source) || !types_.valid(target)) return false;
  const TypeId target_base = types_.unqualified(target);
  if (!types_.is_elements(target_base)) return false;
  const TypeId source_base = types_.unqualified(source);
  TypeId source_element{};
  if (types_.kind(source_base) == TypeKind::Array ||
      types_.is_dynamic_array(source_base)) {
    source_element = types_.info(source_base).element;
  } else if (types_.is_elements(source_base)) {
    source_element = types_.info(source_base).element;
  } else {
    return false;
  }
  const TypeId target_element = types_.info(target_base).element;
  return types_.unqualified(source_element) == types_.unqualified(target_element);
}

HirExprId HirBuilder::build_elements_view_conversion(HirExprId value, TypeId target,
                                                     Span span) {
  const TypeId target_base = types_.unqualified(target);
  const TypeId element = types_.info(target_base).element;
  const TypeId pointer_type = types_.pointer_to(element);
  const TypeId source_type = unit_.expr(value).type;
  const TypeId source_base = types_.unqualified(source_type);
  const TypeId isize = types_.isize_type();
  const auto* existing_read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data);
  if (types_.kind(source_base) == TypeKind::Array) {
    const std::uint64_t count = types_.info(source_base).length;
    HirExprId data{};
    if (existing_read != nullptr) {
      hir::HirPlace place = existing_read->place;
      if (count == 0) {
        data = unit_.add_expr(pointer_type, span, hir::HirNullLiteral{});
      } else {
        const HirExprId zero_index =
            unit_.add_expr(isize, span, hir::HirIntLiteral{0});
        place.projections.push_back(
            hir::HirProjection{hir::HirProjection::Kind::Index, zero_index, 0});
        data = unit_.add_expr(pointer_type, span, hir::HirAddressOfRead{value, place});
      }
    } else {
      const LocalId temp = add_local(
          interner_.intern("$elemtemp" + std::to_string(match_counter_++)), source_type,
          false, false, span, false);
      pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
      if (count == 0) {
        data = unit_.add_expr(pointer_type, span, hir::HirNullLiteral{});
      } else {
        const HirExprId zero_index =
            unit_.add_expr(isize, span, hir::HirIntLiteral{0});
        hir::HirPlace place{
            temp,
            {hir::HirProjection{hir::HirProjection::Kind::Index, zero_index, 0}}};
        data = unit_.add_expr(pointer_type, span, hir::HirAddressOf{place});
      }
    }
    const HirExprId length =
        unit_.add_expr(isize, span, hir::HirIntLiteral{count});
    return unit_.add_expr(
        target, span,
        hir::HirStructLiteral{std::vector<HirExprId>{data, length}});
  }
  if (types_.is_dynamic_array(source_base)) {
    hir::HirPlace place{};
    HirExprId source_for_data{};
    HirExprId source_for_length{};
    if (existing_read != nullptr) {
      place = existing_read->place;
      source_for_data = value;
      source_for_length = unit_.add_expr(source_type, span,
                                         hir::HirPlaceRead{place});
    } else {
      const LocalId temp = add_local(
          interner_.intern("$elemtemp" + std::to_string(match_counter_++)), source_type,
          false, false, span, false);
      pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
      place = hir::HirPlace{temp, {}};
      source_for_data = unit_.add_expr(source_type, span, hir::HirPlaceRead{place});
      source_for_length = unit_.add_expr(source_type, span,
                                         hir::HirPlaceRead{place});
    }
    const HirExprId data =
        unit_.add_expr(pointer_type, span, hir::HirArrayData{source_for_data});
    const HirExprId length =
        unit_.add_expr(isize, span, hir::HirDynamicLength{source_for_length});
    return unit_.add_expr(
        target, span,
        hir::HirStructLiteral{std::vector<HirExprId>{data, length}});
  }
  if (types_.is_elements(source_base)) return value;
  error(span, DiagId::SemaTypeMismatch,
        "cannot convert '" + type_name(source_type) + "' to '" + type_name(target) + "'");
  return make_error(span);
}

bool HirBuilder::can_implicitly_convert(TypeId from, TypeId to) const {
  if (!types_.valid(from) || !types_.valid(to)) return false;
  if (from == to) return true;
  if (types_.implicitly_convertible(from, to)) return true;
  const TypeId source_base = types_.unqualified(from);
  const TypeId target_base = types_.unqualified(to);
  if (types_.is_class(source_base) && types_.is_interface_value(target_base)) {
    const TypeId interface_type = types_.is_dynamic_interface(target_base)
                                      ? types_.info(target_base).element
                                      : target_base;
    if (types_.is_interface(interface_type) &&
        class_conforms(source_base, interface_type)) {
      return true;
    }
  }
  if (types_.is_elements(to) && can_convert_to_elements(from, to)) return true;
  const TypeId target = types_.unqualified(to);
  if ((!types_.is_struct(target) && !types_.is_class(target)) ||
      types_.is_elements(target)) {
    return false;
  }
  const auto found = ctor_lists_.find(target.value());
  if (found == ctor_lists_.end()) return false;
  for (FuncId id : found->second) {
    const hir::HirFunction& function = unit_.function(id);
    if (!function.is_implicit || function.params.size() != 2) continue;
    if (const auto visibility = ctor_private_by_id_.find(id.value());
        visibility != ctor_private_by_id_.end() && visibility->second &&
        current_method_owner_ != target) {
      continue;
    }
    // `method_constraints_hold` restores the binding state it touches; this query is const.
    if (!const_cast<HirBuilder*>(this)->method_constraints_hold(id)) continue;
    const hir::HirLocal& param = function.locals[function.params[1].value()];
    const bool by_ref = param.mode == hir::ParamMode::ConstRef;
    if (param.mode != hir::ParamMode::Value && !by_ref) continue;
    const TypeId param_type =
        by_ref && types_.is_pointer(param.type)
            ? types_.info(param.type).element
            : param.type;
    if (types_.implicitly_convertible(from, param_type) ||
        can_convert_to_elements(from, param_type) ||
        types_.unqualified(from) == types_.unqualified(param_type)) {
      return true;
    }
  }
  return false;
}

bool HirBuilder::try_implicit_conversion(HirExprId& value, TypeId expected, Span span) {
  if (!value.valid() || !types_.valid(expected)) return false;
  const TypeId source = unit_.expr(value).type;
  const TypeId target = types_.unqualified(expected);
  if ((!types_.is_struct(target) && !types_.is_class(target)) ||
      types_.is_elements(target)) {
    return false;
  }
  const auto found = ctor_lists_.find(target.value());
  if (found == ctor_lists_.end()) return false;
  struct Candidate {
    FuncId id;
    int rank;
  };
  std::vector<Candidate> viable;
  for (FuncId id : found->second) {
    const hir::HirFunction& function = unit_.function(id);
    if (!function.is_implicit || function.params.size() != 2) continue;
    if (const auto visibility = ctor_private_by_id_.find(id.value());
        visibility != ctor_private_by_id_.end() && visibility->second &&
        current_method_owner_ != target) {
      continue;
    }
    const hir::HirLocal& param = function.locals[function.params[1].value()];
    const bool by_ref = param.mode == hir::ParamMode::ConstRef;
    if (param.mode != hir::ParamMode::Value && !by_ref) continue;
    const TypeId param_type =
        by_ref && types_.is_pointer(param.type)
            ? types_.info(param.type).element
            : param.type;
    int rank = -1;
    if (types_.unqualified(source) == types_.unqualified(param_type)) {
      rank = 0;
    } else if (!by_ref && types_.implicitly_convertible(source, param_type)) {
      rank = 1;
    } else if (can_convert_to_elements(source, param_type)) {
      rank = 1;
    }
    if (rank < 0) continue;
    if (by_ref && rank == 0 && !is_place_value(value) &&
        !can_convert_to_elements(source, param_type)) {
      continue;
    }
    // An implicit constructor whose `where` constraint fails for this target type is not a
    // conversion candidate; remember why so `coerce` can name the unmet constraint.
    std::string unmet;
    if (!method_constraints_hold(id, &unmet)) {
      if (implicit_conversion_unmet_.empty()) {
        implicit_conversion_unmet_ =
            unmet.empty() ? "requires an unsatisfied constraint" : unmet;
      }
      continue;
    }
    viable.push_back({id, rank});
  }
  if (viable.empty()) return false;
  int best = viable.front().rank;
  for (const Candidate& candidate : viable) best = std::min(best, candidate.rank);
  std::vector<Candidate> top;
  for (const Candidate& candidate : viable) {
    if (candidate.rank == best) top.push_back(candidate);
  }
  if (top.size() > 1) {
    error(span, DiagId::SemaAmbiguous,
          "ambiguous implicit conversion to '" + type_name(target) + "'");
    value = make_error(span);
    return true;
  }
  const FuncId ctor = top.front().id;
  const hir::HirFunction& function = unit_.function(ctor);
  const hir::HirLocal& param = function.locals[function.params[1].value()];
  const bool by_ref = param.mode == hir::ParamMode::ConstRef;
  const TypeId param_type =
      by_ref && types_.is_pointer(param.type) ? types_.info(param.type).element
                                              : param.type;
  HirExprId argument = value;
  if (by_ref) {
    const TypeId pointer_type = types_.pointer_to(param_type);
    const TypeId argument_type = unit_.expr(argument).type;
    const bool elements_view = can_convert_to_elements(argument_type, param_type);
    HirExprId source_value = argument;
    if (argument_type == param_type || !elements_view) {
      const auto resolved = value_reference_place(argument, span, &source_value);
      if (!resolved.has_value()) return false;
      argument = unit_.add_expr(pointer_type, span,
                                hir::HirAddressOfRead{source_value, *resolved});
    } else {
      if (unit_.expr(argument).type != param_type) {
        argument = build_elements_view_conversion(argument, param_type, span);
      }
      const LocalId temp = add_local(
          interner_.intern("$implicit_elements" + std::to_string(match_counter_++)),
          param_type, false, false, span, false);
      pending_stmts_.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{temp, argument}));
      argument = unit_.add_expr(pointer_type, span,
                                hir::HirAddressOf{hir::HirPlace{temp, {}}});
    }
  } else {
    if (unit_.expr(argument).type != param_type) {
      if (can_convert_to_elements(unit_.expr(argument).type, param_type)) {
        argument = build_elements_view_conversion(argument, param_type, span);
      } else if (types_.implicitly_convertible(unit_.expr(argument).type, param_type)) {
        argument = unit_.add_expr(param_type, span, hir::HirConvert{argument});
      } else {
        return false;
      }
    }
  }
  value = unit_.add_expr(target, span, hir::HirConstruct{ctor, {argument}});
  return true;
}

bool HirBuilder::convert_to(HirExprId& value, TypeId expected, bool allow_implicit) {
  if (!value.valid() || !expected.valid()) return true;
  const TypeId actual = unit_.expr(value).type;
  if (actual == expected || types_.is_error(actual) || types_.is_error(expected)) return true;
  if (inference_active() &&
      (types_.contains_infer(actual) || types_.contains_infer(expected))) {
    // Constrain unresolved inference variables and defer the concrete conversion check
    // to the post-solve validation pass. A target whose variables are already bound is
    // an ordinary concrete conversion: do not re-bind the variable (a literal or branch
    // adapting to the bound target must not raise a same-priority conflict).
    const TypeId resolved_before_expected = substitute_inference_type(expected);
    const TypeId resolved_before_actual = substitute_inference_type(actual);
    if (!types_.contains_infer(resolved_before_expected) &&
        !types_.contains_infer(resolved_before_actual)) {
      if (resolved_before_expected == resolved_before_actual) return true;
      expected = resolved_before_expected;
      return convert_to(value, expected, allow_implicit);
    }
    if (!unify_inference(expected, actual, inference_evidence_origin_,
                         unit_.expr(value).span)) {
      return false;
    }
    const TypeId resolved_expected = substitute_inference_type(expected);
    const TypeId resolved_actual = substitute_inference_type(actual);
    if (types_.contains_infer(resolved_expected) ||
        types_.contains_infer(resolved_actual)) {
      return true;
    }
    // Function pointer values convert to delegates by wrapping the function entry.
    if (types_.is_delegate(resolved_expected) &&
        types_.is_function_pointer(resolved_actual)) {
      const TypeInfo& source = types_.info(resolved_actual);
      const TypeInfo& target = types_.info(resolved_expected);
      bool same = source.element == target.element &&
                  source.fields.size() == target.fields.size() &&
                  source.is_unsafe == target.is_unsafe &&
                  source.is_noexcept == target.is_noexcept;
      for (std::size_t i = 0; same && i < source.fields.size(); ++i) {
        same = source.fields[i].type == target.fields[i].type;
        const CallableParamMode source_mode =
            i < source.param_modes.size() ? source.param_modes[i] : CallableParamMode::Value;
        const CallableParamMode target_mode =
            i < target.param_modes.size() ? target.param_modes[i] : CallableParamMode::Value;
        same = same && source_mode == target_mode;
      }
      if (!same) return false;
      const auto* function_value =
          std::get_if<hir::HirFunctionValue>(&unit_.expr(value).data);
      if (function_value == nullptr) {
        error(unit_.expr(value).span, DiagId::SemaUnsupported,
              "converting a function pointer to delegate needs a named function");
        return false;
      }
      const Span span = unit_.expr(value).span;
      value = unit_.add_expr(
          resolved_expected, span,
          hir::HirMakeDelegate{value, function_value->function});
      return true;
    }
    if (resolved_expected == resolved_actual) return true;
    // Other concrete conversions continue through the normal rules below.
    expected = resolved_expected;
    return convert_to(value, expected, allow_implicit);
  }
  // A string literal initializes a `char[N]`: copy the bytes, append NUL, zero the rest.
  if (actual == string_type_ && types_.kind(expected) == TypeKind::Array &&
      types_.info(expected).element == types_.char_type()) {
    if (std::get_if<hir::HirStringLiteral>(&unit_.expr(value).data) == nullptr) return false;
    std::string bytes(interner_.view(
        std::get<hir::HirStringLiteral>(unit_.expr(value).data).value));
    const std::uint32_t length = types_.info(expected).length;
    const Span span = unit_.expr(value).span;
    if (bytes.size() >= length) {
      error(span, DiagId::SemaTypeMismatch,
            "string literal of length " + std::to_string(bytes.size()) +
                " does not fit in 'char[" + std::to_string(length) +
                "]' with a terminating NUL");
      return false;
    }
    std::vector<HirExprId> elements;
    elements.reserve(length);
    for (std::uint32_t i = 0; i < length; ++i) {
      const std::uint8_t byte =
          i < bytes.size() ? static_cast<std::uint8_t>(bytes[i]) : std::uint8_t{0};
      elements.push_back(unit_.add_expr(types_.char_type(), span,
                                        hir::HirCharLiteral{byte}));
    }
    hir::HirExpr& node = unit_.expr(value);
    node.type = expected;
    node.data = hir::HirArrayLiteral{std::move(elements)};
    return true;
  }
  if ((types_.is_dynamic_interface(expected) || types_.is_interface(expected)) &&
      (types_.is_dynamic_interface(actual) || types_.is_interface(actual))) {
    // Dropping const from an interface view requires an explicit `as` inside `unsafe`
    // (11 S11.1.R02.4); never widen a `const I` to a mutable `I` implicitly.
    if (types_.is_const(actual) && !types_.is_const(expected)) return false;
    const TypeId target_base = types_.unqualified(expected);
    const TypeId source_base = types_.unqualified(actual);
    const TypeId target = types_.is_dynamic_interface(target_base)
                              ? types_.info(target_base).element
                              : target_base;
    const TypeId source = types_.is_dynamic_interface(source_base)
                              ? types_.info(source_base).element
                              : source_base;
    if (actual == expected) return true;
    std::vector<TypeId> supers;
    collect_supers(source, supers);
    if (source != target &&
        std::find(supers.begin(), supers.end(), target) == supers.end()) {
      return false;
    }
    const Span span = unit_.expr(value).span;
    value = unit_.add_expr(expected, span, hir::HirDynamicUpcast{value, target});
    return true;
  }
  if (types_.is_dynamic_interface(expected) || types_.is_interface(expected)) {
    const TypeId expected_base = types_.unqualified(expected);
    const TypeId interface_type = types_.is_dynamic_interface(expected_base)
                                      ? types_.info(expected_base).element
                                      : expected_base;
    if (!types_.is_class(actual) || !class_conforms(actual, interface_type)) {
      return false;
    }
    const std::vector<InterfaceSig>* signatures =
        dispatchable_signatures(interface_type);
    if (signatures == nullptr) return false;
    const Span span = unit_.expr(value).span;
    std::vector<FuncId> methods;
    for (const InterfaceSig& signature : *signatures) {
      const auto method = find_interface_implementation(actual, signature);
      if (!method.has_value()) return false;
      methods.push_back(*method);
    }
    value = unit_.add_expr(expected, span,
                           hir::HirMakeDynamic{value, std::move(methods)});
    return true;
  }
  if (types_.is_delegate(expected) && types_.is_function_pointer(actual)) {
    const TypeInfo& source = types_.info(actual);
    const TypeInfo& target = types_.info(expected);
    bool same = source.element == target.element &&
                source.fields.size() == target.fields.size() &&
                source.is_unsafe == target.is_unsafe &&
                source.is_noexcept == target.is_noexcept;
    if (!same) return false;
    for (std::size_t i = 0; same && i < source.fields.size(); ++i) {
      same = source.fields[i].type == target.fields[i].type;
      const CallableParamMode source_mode =
          i < source.param_modes.size() ? source.param_modes[i] : CallableParamMode::Value;
      const CallableParamMode target_mode =
          i < target.param_modes.size() ? target.param_modes[i] : CallableParamMode::Value;
      same = same && source_mode == target_mode;
    }
    if (!same) return false;
    const auto* function_value =
        std::get_if<hir::HirFunctionValue>(&unit_.expr(value).data);
    if (function_value == nullptr) {
      error(unit_.expr(value).span, DiagId::SemaUnsupported,
            "converting a function pointer to delegate needs a named function");
      return false;
    }
    const Span span = unit_.expr(value).span;
    value = unit_.add_expr(
        expected, span, hir::HirMakeDelegate{value, function_value->function});
    return true;
  }
  if (types_.implicitly_convertible(actual, expected)) {
    const Span span = unit_.expr(value).span;
    value = unit_.add_expr(expected, span, hir::HirConvert{value});
    return true;
  }
  if (types_.is_elements(expected) && can_convert_to_elements(actual, expected)) {
    const Span span = unit_.expr(value).span;
    value = build_elements_view_conversion(value, expected, span);
    return true;
  }
  if (allow_implicit && try_implicit_conversion(value, expected, unit_.expr(value).span)) {
    return true;
  }
  return false;
}
}  // namespace muc
