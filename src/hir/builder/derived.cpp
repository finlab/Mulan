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
  if (!types_.valid(type)) return false;
  const TypeKind kind = types_.kind(type);
  if (kind != TypeKind::Struct && kind != TypeKind::Variant) return false;
  // Variant assignment needs to destroy the old active payload before copying the new
  // one; that path is not derived yet.
  if (kind == TypeKind::Variant && assignment) return false;
  if (type_has_declared_hooks(type)) return false;
  // A plain aggregate keeps the byte-copy fast path; synthesis is only needed when a
  // member declares the corresponding hook.
  if (!member_hooks_needed(type, is_move, assignment)) return false;
  if (types_.info(type).is_nomove && is_move) return false;
  if (types_.info(type).is_nocopy && !is_move) return false;

  std::unordered_set<std::uint32_t> seen;
  const std::function<bool(TypeId)> supports = [&](TypeId current) -> bool {
    if (!types_.valid(current) || types_.is_error(current)) return true;
    if (!seen.insert(current.value()).second) return true;
    const TypeKind current_kind = types_.kind(current);
    if (current_kind == TypeKind::Struct) {
      if (type_has_declared_hooks(current)) {
        return declared_hook_for(current, is_move, assignment).has_value();
      }
      for (const StructField& field : types_.info(current).fields) {
        if (!member_hooks_needed(field.type, is_move, assignment)) continue;
        if (!supports(field.type)) return false;
      }
      return true;
    }
    if (current_kind == TypeKind::Variant) {
      for (const VariantAlt& alternative : types_.info(current).alternatives) {
        for (TypeId payload : alternative.payload) {
          if (!member_hooks_needed(payload, is_move, assignment)) continue;
          if (!supports(payload)) return false;
        }
      }
      return true;
    }
    // Hook-bearing array/union members need their own derived operation.
    return false;
  };
  return supports(type);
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
  const auto field_place = [](hir::HirPlace base, std::uint32_t index) {
    base.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::Field, HirExprId{}, index});
    return base;
  };
  const auto payload_place = [](hir::HirPlace base, std::uint32_t alternative,
                                std::uint32_t slot) {
    base.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::VariantPayload, HirExprId{}, alternative, slot});
    return base;
  };
  const auto tag_place = [](hir::HirPlace base) {
    base.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::VariantTag, HirExprId{}, 0});
    return base;
  };
  // Emits one member copy/move through its hook when it declares one; returns false when
  // the member has no hook and the caller must copy the storage.
  const auto hook_copy_member = [&](const hir::HirPlace& destination,
                                    const hir::HirPlace& source, TypeId member_type,
                                    std::vector<HirStmtId>& out) -> bool {
    if (!member_hooks_needed(member_type, is_move, assignment)) return false;
    const std::optional<FuncId> member_hook = hook_for(member_type, is_move, assignment);
    if (!member_hook.has_value()) return true;  // rejected by the trait checks
    const HirExprId read = unit_.add_expr(member_type, span, hir::HirPlaceRead{source});
    const HirExprId slot = unit_.add_expr(types_.pointer_to(member_type), span,
                                          hir::HirAddressOf{destination});
    const HirExprId argument = ref_argument(read, *member_hook, span);
    const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                          hir::HirCall{*member_hook, {slot, argument}});
    out.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
    return true;
  };
  const auto copy_member = [&](const hir::HirPlace& destination,
                               const hir::HirPlace& source, TypeId member_type,
                               std::vector<HirStmtId>& out) {
    if (hook_copy_member(destination, source, member_type, out)) return;
    if (is_move) {
      const HirExprId moved = unit_.add_expr(member_type, span, hir::HirMove{source});
      out.push_back(unit_.add_stmt(span, hir::HirAssign{destination, moved}));
    } else {
      const HirExprId read = unit_.add_expr(member_type, span, hir::HirPlaceRead{source});
      out.push_back(unit_.add_stmt(span, hir::HirAssign{destination, read}));
    }
  };

  std::vector<HirStmtId> statements;
  const TypeInfo& info = types_.info(type);
  const hir::HirPlace destination_base = address_place(this_local);
  const hir::HirPlace source_base = address_place(source_local);
  if (types_.is_struct(type)) {
    for (std::size_t i = 0; i < info.fields.size(); ++i) {
      copy_member(field_place(destination_base, static_cast<std::uint32_t>(i)),
                  field_place(source_base, static_cast<std::uint32_t>(i)),
                  info.fields[i].type, statements);
    }
  } else {
    // Variant: copy the source tag, then copy the payload of the active alternative.
    const HirExprId source_tag = unit_.add_expr(
        types_.int_type(), span, hir::HirPlaceRead{tag_place(source_base)});
    statements.push_back(unit_.add_stmt(
        span, hir::HirAssign{tag_place(destination_base), source_tag}));
    const auto condition_for = [&](std::uint32_t alternative) {
      const HirExprId tag = unit_.add_expr(
          types_.int_type(), span, hir::HirPlaceRead{tag_place(source_base)});
      const HirExprId constant =
          unit_.add_expr(types_.int_type(), span, hir::HirIntLiteral{alternative});
      return unit_.add_expr(types_.bool_type(), span,
                            hir::HirBinary{BinaryOp::Equal, tag, constant});
    };
    HirStmtId chain = unit_.add_stmt(span, hir::HirBlock{});
    for (std::size_t alt = info.alternatives.size(); alt-- > 0;) {
      std::vector<HirStmtId> copies;
      for (std::size_t slot = 0; slot < info.alternatives[alt].payload.size(); ++slot) {
        copy_member(payload_place(destination_base, static_cast<std::uint32_t>(alt),
                                  static_cast<std::uint32_t>(slot)),
                    payload_place(source_base, static_cast<std::uint32_t>(alt),
                                  static_cast<std::uint32_t>(slot)),
                    info.alternatives[alt].payload[slot], copies);
      }
      hir::HirBlock body_block;
      body_block.stmts = std::move(copies);
      const HirStmtId body = unit_.add_stmt(span, std::move(body_block));
      chain = unit_.add_stmt(
          span, hir::HirIf{condition_for(static_cast<std::uint32_t>(alt)), body, chain});
    }
    statements.push_back(chain);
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
