// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      member-initializer and constructor prologue lowering
// not:       expression/statement lowering
// pass:      sema → hir
// concept:   member initializers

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

std::vector<HirStmtId> HirBuilder::build_member_initializers(const ast::FuncDecl* function,
                                                                 TypeId owner,
                                                                 bool synthesized) {
  std::vector<HirStmtId> result;
  // A synthesized zero-argument constructor has no AST function; body-only entries (such
  // as materialized interface defaults) pass a null function too, so the flag is explicit.
  if (!synthesized &&
      (function == nullptr || !function->is_constructor ||
       function->is_copy_constructor || function->is_move_constructor)) {
    return result;
  }
  if (!owner.valid() || (!types_.is_struct(owner) && !types_.is_class(owner))) {
    return result;
  }
  if (!current_this_.valid()) return result;
  // Builders invoked while lowering field initializers materialize temporaries into
  // `pending_stmts_`; collect them into `result` ahead of the statement that reads them.
  struct PendingGuard {
    std::vector<HirStmtId>& pending;
    std::vector<HirStmtId> saved;
    explicit PendingGuard(std::vector<HirStmtId>& p)
        : pending(p), saved(std::move(p)) {
      pending.clear();
    }
    ~PendingGuard() { pending = std::move(saved); }
  } pending_guard{pending_stmts_};
  const auto flush_pending = [&]() {
    if (pending_stmts_.empty()) return;
    result.insert(result.end(), pending_stmts_.begin(), pending_stmts_.end());
    pending_stmts_.clear();
  };
  const std::vector<StructField> fields = types_.info(owner).fields;
  const ast::StructDecl* declaration = nullptr;
  for (const auto& [type, decl] : declared_structs_) {
    if (type == owner) {
      declaration = decl;
      break;
    }
  }
  if (declaration == nullptr) {
    if (const auto found = generic_instance_decls_.find(owner.value());
        found != generic_instance_decls_.end()) {
      declaration = found->second;
    }
  }
  std::unordered_map<std::string_view, const ast::FieldDecl*> field_decls;
  if (declaration != nullptr) {
    for (const ast::FieldDecl& field : declaration->fields) {
      if (field.name.valid()) field_decls.emplace(interner_.view(field.name), &field);
    }
  }
  std::unordered_map<std::string_view, const ast::Expr*> explicit_inits;
  if (!synthesized) {
    for (const ast::MemberInit& init : function->member_inits) {
      const std::string_view name = interner_.view(init.name);
      if (!explicit_inits.emplace(name, init.value).second) {
        error(init.span, DiagId::SemaDuplicateName,
              "duplicate constructor initializer for '" + std::string(name) + "'");
      }
    }
    // S07.2.R03.4: every entry names a field (or the type for delegation).
    const std::string_view owner_name =
        declaration != nullptr ? interner_.view(declaration->name)
                               : types_.name(owner);
    bool has_delegation = false;
    for (const ast::MemberInit& init : function->member_inits) {
      const std::string_view name = interner_.view(init.name);
      if (name == owner_name || name == types_.name(owner)) {
        has_delegation = true;
        continue;
      }
      bool is_field = false;
      for (const StructField& field : fields) {
        if (field.name == std::string(name)) {
          is_field = true;
          break;
        }
      }
      if (!is_field) {
        error(init.span, DiagId::SemaUnknownName,
              "constructor initializer names an unknown field '" +
                  std::string(name) + "'");
      }
    }
    if (has_delegation && function->member_inits.size() > 1) {
      error(function->member_inits.front().span, DiagId::SemaUnsupported,
            "a delegating constructor cannot initialize fields");
    }
  }
  // `T(...) : T(args)` delegates to another constructor: run it instead of field initializers.
  if (!synthesized && declaration != nullptr) {
    const std::string_view owner_name = interner_.view(declaration->name);
    for (const ast::MemberInit& init : function->member_inits) {
      if (interner_.view(init.name) != owner_name) continue;
      std::vector<ast::Expr*> args = init.args;
      if (args.empty() && init.value != nullptr) args.push_back(init.value);
      const std::optional<FuncId> target =
          select_constructor(owner, args, {}, false, init.span);
      if (!target.has_value()) return result;
      {
        std::unordered_set<std::uint32_t> chain;
        std::uint32_t cursor = target->value();
        while (chain.insert(cursor).second) {
          if (cursor == current_func_id_.value()) {
            error(init.span, DiagId::SemaUnsupported,
                  "circular constructor delegation");
            return result;
          }
          const auto next = ctor_delegate_targets_.find(cursor);
          if (next == ctor_delegate_targets_.end()) break;
          cursor = next->second;
        }
        ctor_delegate_targets_[current_func_id_.value()] = target->value();
      }
      const hir::HirFunction& function_target = unit_.function(*target);
      std::vector<HirExprId> call_args;
      const TypeId this_type = current_->locals[current_this_.value()].type;
      call_args.push_back(unit_.add_expr(
          this_type, init.span, hir::HirPlaceRead{hir::HirPlace{current_this_, {}}}));
      for (std::size_t i = 0; i < args.size(); ++i) {
        const TypeId expected_arg =
            i + 1 < function_target.params.size()
                ? function_target.locals[function_target.params[i + 1].value()].type
                : types_.error_type();
        call_args.push_back(build_expr(*args[i], expected_arg));
      }
      note_call_arguments(*target, 1, call_args, init.span);
      const HirExprId call = unit_.add_expr(
          types_.void_type(), init.span, hir::HirCall{*target, std::move(call_args)});
      const HirStmtId delegated =
          unit_.add_stmt(init.span, hir::HirExprStmt{call});
      // After a completed delegation every field is constructed (by the target).
      unit_.constructed_field_marks[unit_.stmt(delegated).id.value()] =
          hir::kAllFieldsConstructed;
      flush_pending();
      result.push_back(delegated);
      return result;
    }
  }
  for (std::size_t i = 0; i < fields.size(); ++i) {
    const StructField& field = fields[i];
    const std::string_view name = field.name;
    const ast::Expr* value_expr = nullptr;
    bool explicit_empty = false;
    bool from_default_init = false;
    if (const auto it = explicit_inits.find(name); it != explicit_inits.end()) {
      value_expr = it->second;
      explicit_empty = value_expr == nullptr;
    } else if (const auto it = field_decls.find(name); it != field_decls.end()) {
      value_expr = it->second->default_init;
      from_default_init = value_expr != nullptr;
    }
    HirExprId value;
    Span value_span = function != nullptr
                          ? function->span
                          : declaration != nullptr ? declaration->span : Span{};
    const hir::HirPlace field_place{
        current_this_,
        {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0},
         hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{},
                            static_cast<std::uint32_t>(i)}}};
    bool constructed = false;
    if (explicit_empty) {
      // C++ spelling `field()`: zero-argument in-place construction.
      if (const auto ctor = default_constructor_for(field.type, value_span);
          ctor.has_value()) {
        const HirExprId slot = unit_.add_expr(types_.pointer_to(field.type), value_span,
                                              hir::HirAddressOf{field_place});
        const HirExprId call = unit_.add_expr(
            types_.void_type(), value_span, hir::HirCall{*ctor, {slot}});
        note_call_arguments(*ctor, 0, {slot}, value_span);
        const HirStmtId statement =
            unit_.add_stmt(value_span, hir::HirExprStmt{call});
        unit_.constructed_field_marks[unit_.stmt(statement).id.value()] =
            static_cast<std::uint32_t>(i);
        flush_pending();
        result.push_back(statement);
        continue;
      }
      error(value_span, DiagId::SemaArgumentCount,
            "field '" + field.name + "' has no zero-argument constructor");
      continue;
    }
    if (value_expr != nullptr) {
      value_span = value_expr->span;
      if (from_default_init) {
        check_default_member_initializer_order(declaration, i, *value_expr);
      }
      // S07.2.R04: an initializer-list entry directly initializes the field; for a struct
      // field with a constructor this is an in-place constructor call, not an assignment.
      if (types_.is_struct(field.type)) {
        const auto argument_type = guess_expr_type(*value_expr);
        if (argument_type.has_value() && *argument_type != field.type &&
            !types_.implicitly_convertible(*argument_type, field.type)) {
          if (const auto found = ctor_lists_.find(field.type.value());
              found != ctor_lists_.end()) {
            for (FuncId candidate : found->second) {
              const hir::HirFunction& constructor = unit_.function(candidate);
              if (constructor.params.size() != 2) continue;
              const hir::HirLocal& parameter =
                  constructor.locals[constructor.params[1].value()];
              const TypeId parameter_type =
                  parameter.is_ref && types_.is_pointer(parameter.type)
                      ? types_.info(parameter.type).element
                      : parameter.type;
              if (!types_.implicitly_convertible(*argument_type, parameter_type)) {
                continue;
              }
              const HirExprId slot = unit_.add_expr(types_.pointer_to(field.type),
                                                    value_span,
                                                    hir::HirAddressOf{field_place});
              const HirExprId argument = materialize_copy(
                  build_expr(*value_expr, parameter_type), value_span);
              const HirExprId call = unit_.add_expr(
                  types_.void_type(), value_span,
                  hir::HirCall{candidate, {slot, argument}});
              note_call_arguments(candidate, 0, {slot, argument}, value_span);
              const HirStmtId statement =
                  unit_.add_stmt(value_span, hir::HirExprStmt{call});
              unit_.constructed_field_marks[unit_.stmt(statement).id.value()] =
                  static_cast<std::uint32_t>(i);
              flush_pending();
              result.push_back(statement);
              constructed = true;
              break;
            }
          }
        }
      }
      if (!constructed) {
        value = build_expr(*value_expr, field.type);
        if (!value.valid()) continue;
      }
    } else {
      if (field.is_const) {
        error(value_span,
              synthesized ? DiagId::SynthConstField : DiagId::SemaMissingInitializer,
              "const field '" + field.name + "' must be initialized");
        continue;
      }
      // C++ default member construction: a field whose type has a zero-argument constructor
      // is constructed in place instead of being zeroed.
      if (const auto field_ctor = default_constructor_for(field.type, value_span);
          field_ctor.has_value()) {
        const HirExprId slot = unit_.add_expr(types_.pointer_to(field.type), value_span,
                                              hir::HirAddressOf{field_place});
        const HirExprId call = unit_.add_expr(
            types_.void_type(), value_span, hir::HirCall{*field_ctor, {slot}});
        note_call_arguments(*field_ctor, 0, {slot}, value_span);
        const HirStmtId statement =
            unit_.add_stmt(value_span, hir::HirExprStmt{call});
        unit_.constructed_field_marks[unit_.stmt(statement).id.value()] =
            static_cast<std::uint32_t>(i);
        flush_pending();
        result.push_back(statement);
        continue;
      }
      value = zero_expr(field.type, value_span);
      if (!value.valid()) continue;
    }
    if (constructed) continue;
    const TypeId field_base = types_.unqualified(field.type);
    if (types_.is_struct(field_base) &&
        types_.unqualified(unit_.expr(value).type) == field_base) {
      const bool moving = move_exprs_.contains(value.value());
      if (const auto hook = hook_for(field_base, moving, false)) {
        const HirExprId slot = unit_.add_expr(types_.pointer_to(field_base), value_span,
                                              hir::HirAddressOf{field_place});
        const HirExprId argument = ref_argument(value, *hook, value_span);
        const HirExprId call = unit_.add_expr(
            types_.void_type(), value_span, hir::HirCall{*hook, {slot, argument}});
        note_call_arguments(*hook, 0, {slot, argument}, value_span);
        const HirStmtId statement =
            unit_.add_stmt(value_span, hir::HirExprStmt{call});
        unit_.constructed_field_marks[unit_.stmt(statement).id.value()] =
            static_cast<std::uint32_t>(i);
        flush_pending();
        result.push_back(statement);
        continue;
      }
    }
    flush_pending();
    result.push_back(unit_.add_stmt(value_span, hir::HirAssign{field_place, value}));
  }
  return result;
}
}  // namespace muc
