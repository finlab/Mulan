// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      lowering for placement initialization of runtime unit objects
// not:       expression/statement lowering or scope drops (mir_lower_stmt.cpp)
// pass:      lower
// concept:   MIR lowering

#include "mir/mir_lower.hpp"

#include <cassert>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace muc {

void MirLowering::lower_init_place(const hir::HirInitPlace& data, Span span) {
  TypeId place_type = types_.error_type();
  mir::Place destination = lower_place(data.place, &place_type, span);
  const TypeId type = place_type;
  const hir::HirExpr& init_expr = hir_.expr(data.init);

  const auto emit_fresh_store = [&](const mir::Place& place, mir::Operand value,
                                    bool moves) {
    mir::AssignStmt store;
    store.place = place;
    store.rvalue = std::move(value);
    store.moves = moves;
    store.fresh = true;
    emit(mir::Stmt{span, std::move(store)});
  };

  const bool aggregate_move =
      (types_.is_struct(init_expr.type) &&
       !hir_.destructors.contains(types_.unqualified(init_expr.type).value())) ||
      types_.is_variant(init_expr.type) || types_.is_union(init_expr.type) ||
      types_.kind(init_expr.type) == TypeKind::Array;
  if (const auto* move = std::get_if<hir::HirMove>(&init_expr.data);
      move != nullptr && (managed_value(init_expr.type) || aggregate_move)) {
    TypeId source_type = types_.error_type();
    mir::Place source = lower_place(move->place, &source_type, span);
    emit_fresh_store(destination, mir::Operand{init_expr.type, source}, true);
    if (aggregate_move) {
      mir::AssignStmt zero;
      zero.place = std::move(source);
      zero.rvalue = mir::ZeroRvalue{source_type};
      zero.moves = types_.is_variant(init_expr.type);
      emit(mir::Stmt{span, std::move(zero)});
    } else {
      mir::ClearStmt clear;
      clear.place = std::move(source);
      clear.type = source_type;
      emit(mir::Stmt{span, std::move(clear)});
    }
    return;
  }

  if (std::holds_alternative<hir::HirZero>(init_expr.data)) {
    mir::AssignStmt zero;
    zero.place = destination;
    zero.rvalue = mir::ZeroRvalue{type};
    zero.fresh = true;
    emit(mir::Stmt{span, std::move(zero)});
    return;
  }

  if (const auto* literal = std::get_if<hir::HirStructLiteral>(&init_expr.data)) {
    mir::AssignStmt zero;
    zero.place = destination;
    zero.rvalue = mir::ZeroRvalue{type};
    zero.fresh = true;
    emit(mir::Stmt{span, std::move(zero)});
    if (literal->self.valid()) {
      mir::AssignStmt bind_self;
      bind_self.place = mir::Place{MirLocalId{literal->self.value()}, {}};
      bind_self.rvalue = mir::AddressRvalue{destination};
      emit(mir::Stmt{span, std::move(bind_self)});
    }
    for (std::size_t i = 0; i < literal->fields.size(); ++i) {
      mir::Place place = destination;
      place.projections.push_back(mir::Projection{
          mir::Projection::Kind::Field, MirLocalId{},
          static_cast<std::uint32_t>(i)});
      const bool moving =
          std::holds_alternative<hir::HirMove>(hir_.expr(literal->fields[i]).data);
      mir::Operand value = lower_expr(literal->fields[i]);
      if (emit_hook_construct(place, value, value.type, moving, span)) continue;
      emit_fresh_store(place, std::move(value), false);
    }
    return;
  }

  if (const auto* literal = std::get_if<hir::HirArrayLiteral>(&init_expr.data)) {
    mir::AssignStmt zero;
    zero.place = destination;
    zero.rvalue = mir::ZeroRvalue{type};
    zero.fresh = true;
    emit(mir::Stmt{span, std::move(zero)});
    for (std::size_t i = 0; i < literal->elements.size(); ++i) {
      const MirLocalId index = new_temp(types_.isize_type());
      mir::AssignStmt store_index;
      store_index.place = mir::Place{index, {}};
      store_index.rvalue =
          mir::Operand{types_.isize_type(), mir::IntConstant{static_cast<std::uint64_t>(i)}};
      emit(mir::Stmt{span, std::move(store_index)});
      mir::Place place = destination;
      place.projections.push_back(
          mir::Projection{mir::Projection::Kind::Index, index});
      const bool moving =
          std::holds_alternative<hir::HirMove>(hir_.expr(literal->elements[i]).data);
      mir::Operand value = lower_expr(literal->elements[i]);
      if (emit_hook_construct(place, value, value.type, moving, span)) continue;
      emit_fresh_store(place, std::move(value), false);
    }
    return;
  }

  if (const auto* construct = std::get_if<hir::HirConstruct>(&init_expr.data);
      construct != nullptr && !types_.is_class(init_expr.type)) {
    {
      mir::AssignStmt zero;
      zero.place = destination;
      zero.rvalue = mir::ZeroRvalue{type};
      zero.fresh = true;
      emit(mir::Stmt{span, std::move(zero)});
    }
    const TypeId pointer_type = types_.pointer_to(type);
    const MirLocalId this_pointer = new_temp(pointer_type);
    mir::AssignStmt address;
    address.place = mir::Place{this_pointer, {}};
    address.rvalue = mir::AddressRvalue{destination};
    emit(mir::Stmt{span, std::move(address)});

    std::vector<mir::Operand> args;
    args.reserve(construct->args.size() + 1);
    args.push_back(copy_of(this_pointer, pointer_type));
    std::vector<std::pair<mir::Place, TypeId>> move_sources;
    std::vector<mir::Operand> retain_before_call;
    const hir::HirFunction& ctor_function = hir_.function(construct->ctor);
    for (std::size_t index = 0; index < construct->args.size(); ++index) {
      HirExprId arg = construct->args[index];
      const hir::HirLocal* parameter =
          index + 1 < ctor_function.params.size()
              ? &ctor_function.locals[ctor_function.params[index + 1].value()]
              : nullptr;
      if (const auto* move = std::get_if<hir::HirMove>(&hir_.expr(arg).data)) {
        TypeId source_type = types_.error_type();
        mir::Place source = lower_place(move->place, &source_type, span);
        args.push_back(mir::Operand{hir_.expr(arg).type, source});
        move_sources.emplace_back(std::move(source), source_type);
      } else {
        mir::Operand operand = lower_expr(arg);
        if (prepare_owned_aggregate_argument(parameter, operand, move_sources)) {
          retain_before_call.push_back(
              mir::Operand{operand.type, *std::get_if<mir::Place>(&operand.value)});
        }
        args.push_back(std::move(operand));
      }
    }
    for (const mir::Operand& value : retain_before_call) {
      emit(mir::Stmt{span, mir::RetainStmt{value}});
    }
    mir::CallStmt call;
    call.callee = construct->ctor;
    call.args = std::move(args);
    emit(mir::Stmt{span, std::move(call)});
    for (auto& [source, source_type] : move_sources) {
      mir::AssignStmt clear;
      clear.place = std::move(source);
      clear.rvalue = mir::ZeroRvalue{source_type};
      emit(mir::Stmt{span, std::move(clear)});
    }
    return;
  }

  mir::Operand init = lower_expr(data.init);
  if (std::holds_alternative<mir::VoidValue>(init.value)) {
    internal("unit object initialized with a void value");
  }
  const bool managed = managed_value(init_expr.type) ||
                       types_.is_variant(init_expr.type) ||
                       (types_.kind(init_expr.type) == TypeKind::Array &&
                        contains_user_destructor(init_expr.type));
  if (managed) {
    if (const auto* source_place = std::get_if<mir::Place>(&init.value);
        source_place != nullptr && source_place->projections.empty() &&
        function_->locals[source_place->local.value()].is_temp) {
      mir::Place source = *source_place;
      emit_fresh_store(destination, mir::Operand{init_expr.type, source}, true);
      const TypeId source_type = function_->locals[source.local.value()].type;
      if (types_.is_variant(source_type)) {
        mir::AssignStmt zero;
        zero.place = source;
        zero.rvalue = mir::ZeroRvalue{source_type};
        zero.moves = true;
        emit(mir::Stmt{span, std::move(zero)});
        function_->locals[source.local.value()].is_transferred = true;
      } else {
        mir::ClearStmt clear;
        clear.place = source;
        clear.type = source_type;
        emit(mir::Stmt{span, std::move(clear)});
      }
      return;
    }
  }
  if (types_.is_struct(init_expr.type) && contains_user_destructor(init_expr.type)) {
    if (const auto* source_place = std::get_if<mir::Place>(&init.value);
        source_place != nullptr && source_place->projections.empty() &&
        function_->locals[source_place->local.value()].is_temp) {
      // A returned manual-lifecycle value moves through the user move hook; an in-place
      // prvalue construction is elided instead (S07.4.R02.9).
      if (std::holds_alternative<hir::HirCall>(init_expr.data) &&
          emit_hook_construct(destination, init, init_expr.type, true, span,
                              /*allow_temp=*/true)) {
        return;
      }
      mir::Place source = *source_place;
      emit_fresh_store(destination, mir::Operand{init_expr.type, source}, true);
      const TypeId source_type = function_->locals[source.local.value()].type;
      mir::AssignStmt zero;
      zero.place = source;
      zero.rvalue = mir::ZeroRvalue{source_type};
      emit(mir::Stmt{span, std::move(zero)});
      function_->locals[source_place->local.value()].is_transferred = true;
      return;
    }
  }
  emit_fresh_store(destination, std::move(init), false);
}

}  // namespace muc
