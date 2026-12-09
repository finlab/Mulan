// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      derived lifecycle operations for no-hook aggregates (07 S07.4.R07)
// not:       declared hooks, type layout, or statement lowering
// pass:      sema → hir
// concept:   aggregate value semantics

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include "base/string_interner.hpp"

namespace muc {

bool HirBuilder::member_hooks_needed(TypeId type, bool is_move, bool assignment) const {
  std::unordered_set<std::uint32_t> seen;
  const std::function<bool(TypeId)> scan = [&](TypeId current) -> bool {
    if (!types_.valid(current) || types_.is_error(current)) return false;
    if (!seen.insert(current.value()).second) return false;
    switch (types_.kind(current)) {
      case TypeKind::Struct: {
        if (type_has_declared_hooks(current)) {
          // The container either calls this type's own hook or cannot derive the operation.
          return declared_hook_for(current, is_move, assignment).has_value();
        }
        for (const StructField& field : types_.info(current).fields) {
          if (scan(field.type)) return true;
        }
        return false;
      }
      case TypeKind::Union:
        for (const StructField& field : types_.info(current).fields) {
          if (scan(field.type)) return true;
        }
        return false;
      case TypeKind::Variant:
        for (const VariantAlt& alternative : types_.info(current).alternatives) {
          for (TypeId payload : alternative.payload) {
            if (scan(payload)) return true;
          }
        }
        return false;
      case TypeKind::Array: return scan(types_.info(current).element);
      default: return false;
    }
  };
  return scan(type);
}

bool HirBuilder::derived_hook_supported(TypeId type, bool is_move,
                                        bool assignment) const {
  if (!types_.valid(type) || !types_.is_struct(type)) return false;
  if (type_has_declared_hooks(type)) return false;
  // A plain aggregate keeps the byte-copy fast path; synthesis is only needed when a
  // member declares the corresponding hook.
  if (!member_hooks_needed(type, is_move, assignment)) return false;
  if (is_move) {
    if (types_.info(type).is_nomove) return false;
  } else if (types_.info(type).is_nocopy) {
    return false;
  }
  std::unordered_set<std::uint32_t> seen;
  const std::function<bool(TypeId)> check = [&](TypeId current) -> bool {
    if (!types_.valid(current) || types_.is_error(current)) return true;
    if (!seen.insert(current.value()).second) return true;
    for (const StructField& field : types_.info(current).fields) {
      const TypeId field_type = field.type;
      if (!member_hooks_needed(field_type, is_move, assignment)) continue;
      if (types_.is_struct(field_type)) {
        if (type_has_declared_hooks(field_type)) {
          // The member's own hook is called directly; the trait checks guarantee it exists.
          if (declared_hook_for(field_type, is_move, assignment).has_value()) continue;
          return false;
        }
        if (check(field_type)) continue;
      }
      // Hook-bearing array/union/variant members need their own derived operation.
      return false;
    }
    return true;
  };
  return check(type);
}

FuncId HirBuilder::synthesize_derived_hook(TypeId type, bool is_move, bool assignment) {
  auto& cache = assignment ? (is_move ? derived_move_assign_ids_ : derived_copy_assign_ids_)
                           : (is_move ? derived_move_ctor_ids_ : derived_copy_ctor_ids_);
  if (const auto found = cache.find(type.value()); found != cache.end()) {
    return found->second;
  }
  const std::uint32_t key = type.value() * 8 + (is_move ? 2 : 0) + (assignment ? 1 : 0);
  const bool guard = synthesizing_derived_hooks_.insert(key).second;
  if (!guard) {
    return FuncId{};
  }

  Span span{};
  for (const auto& [declared_type, declaration] : declared_structs_) {
    if (declared_type == type && declaration != nullptr) {
      span = declaration->span;
      break;
    }
  }
  if (!span.valid()) {
    if (const auto found = generic_instance_decls_.find(type.value());
        found != generic_instance_decls_.end() && found->second != nullptr) {
      span = found->second->span;
    }
  }
  if (!span.valid()) {
    // A synthesized generic instance may have no direct declaration; any source span is
    // valid for its synthesized locals.
    for (const ast::Program* program : programs_) {
      if (!program->functions.empty()) {
        span = program->functions.front()->span;
      } else if (!program->structs.empty()) {
        span = program->structs.front()->span;
      }
      if (span.valid()) break;
    }
  }
  const std::string name = std::string(types_.name(type)) +
                           (assignment ? (is_move ? ".__move_assign" : ".__copy_assign")
                                       : (is_move ? ".__move_ctor" : ".__copy_ctor"));
  hir::HirFunction lowered;
  lowered.name = interner_.intern(name);
  lowered.return_type = types_.void_type();
  lowered.is_class_method = false;
  lowered.is_constructor = !assignment;
  if (!assignment) lowered.constructor_owner = type;
  const LocalId this_local{0};
  const LocalId source_local{1};
  lowered.locals.push_back({interner_.intern("this"), types_.pointer_to(type), true,
                            false, span, false});
  lowered.locals.push_back({interner_.intern("o"), types_.pointer_to(type), true,
                            !is_move, span, true,
                            is_move ? hir::ParamMode::Move : hir::ParamMode::ConstRef});
  lowered.params.push_back(this_local);
  lowered.params.push_back(source_local);
  const FuncId id = unit_.add_function(std::move(lowered));
  if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
  cache[type.value()] = id;
  if (!assignment) constructor_functions_.insert(id.value());

  const std::uint32_t saved_unit = current_unit_;
  const FuncId saved_function = current_func_id_;
  const LocalId saved_this = current_this_;
  const TypeId saved_owner = current_method_owner_;
  const bool saved_const = current_method_is_const_;
  const bool saved_static = current_method_is_static_;
  const auto saved_scope = scope_;
  const auto saved_initialized = initialized_locals_;

  current_func_id_ = id;
  current_ = &unit_.function(id);
  current_this_ = this_local;
  current_method_owner_ = type;
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  scope_.clear();
  scope_[interner_.intern("this")] = this_local;
  initialized_locals_.clear();
  initialized_locals_.insert(this_local.value());

  const auto address_place = [](LocalId local) {
    return hir::HirPlace{
        local, {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
  };
  std::vector<HirStmtId> statements;
  const TypeInfo& info = types_.info(type);
  for (std::size_t i = 0; i < info.fields.size(); ++i) {
    const TypeId field_type = info.fields[i].type;
    hir::HirPlace destination = address_place(this_local);
    destination.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::Field, HirExprId{}, static_cast<std::uint32_t>(i)});
    hir::HirPlace source = address_place(source_local);
    source.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::Field, HirExprId{}, static_cast<std::uint32_t>(i)});
    const auto read_source = [&]() {
      return unit_.add_expr(field_type, span, hir::HirPlaceRead{source});
    };
    if (member_hooks_needed(field_type, is_move, assignment)) {
      const std::optional<FuncId> field_hook =
          hook_for(field_type, is_move, assignment);
      if (!field_hook.has_value()) continue;  // rejected by the trait checks
      const HirExprId slot = unit_.add_expr(types_.pointer_to(field_type), span,
                                            hir::HirAddressOf{destination});
      const HirExprId argument = ref_argument(read_source(), *field_hook, span);
      const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                            hir::HirCall{*field_hook, {slot, argument}});
      const HirStmtId statement =
          unit_.add_stmt(span, hir::HirExprStmt{call});
      if (!assignment) {
        // A throwing member hook unwinds: the constructor cleanup drops only fields whose
        // copy completed (S07.2.R04.3).
        unit_.constructed_field_marks[unit_.stmt(statement).id.value()] =
            static_cast<std::uint32_t>(i);
      }
      statements.push_back(statement);
      continue;
    }
    if (is_move) {
      const HirExprId moved = unit_.add_expr(field_type, span, hir::HirMove{source});
      statements.push_back(unit_.add_stmt(span, hir::HirAssign{destination, moved}));
    } else {
      statements.push_back(unit_.add_stmt(span, hir::HirAssign{destination, read_source()}));
    }
  }
  hir::HirBlock body;
  body.stmts = std::move(statements);
  unit_.function(id).body = unit_.add_stmt(span, std::move(body));

  current_unit_ = saved_unit;
  current_func_id_ = saved_function;
  current_ = saved_function.valid() ? &unit_.function(saved_function) : nullptr;
  current_this_ = saved_this;
  current_method_owner_ = saved_owner;
  current_method_is_const_ = saved_const;
  current_method_is_static_ = saved_static;
  scope_ = saved_scope;
  initialized_locals_ = saved_initialized;
  synthesizing_derived_hooks_.erase(key);
  return id;
}
}  // namespace muc
