// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      call argument ownership handoff for by-value aggregate parameters
// not:       call lowering itself (mir_lower_expr*.cpp, mir_lower_init.cpp)
// pass:      lower
// concept:   MIR lowering

#include "mir/mir_lower.hpp"

#include <algorithm>
#include <utility>

namespace muc {

bool MirLowering::prepare_owned_aggregate_argument(
    const hir::HirLocal* parameter, mir::Operand& operand,
    ArgumentTransfers& transfers) {
  if (parameter == nullptr || parameter->is_ref ||
      (parameter->mode != hir::ParamMode::Value &&
       parameter->mode != hir::ParamMode::Const)) {
    return false;
  }
  const TypeId type = types_.unqualified(parameter->type);
  const TypeKind kind = types_.kind(type);
  if (!types_.is_struct(type) && !types_.is_union(type) && !types_.is_variant(type) &&
      kind != TypeKind::Array) {
    return false;
  }
  // Manual-lifecycle aggregates move through their hooks; the caller materializes a
  // `$hook` temporary and transfers it separately. Arrays have no hooks of their own:
  // an array of hook-bearing elements is transferred like a managed aggregate, and the
  // callee drops the parameter through the array destructor walk.
  if (kind == TypeKind::Array) {
    if (!managed_value(type) && !contains_user_destructor(type)) return false;
  } else if (types_.is_variant(type)) {
    // A variant with a managed or destructible payload transfers/copies like a managed
    // aggregate: the callee drops its by-value parameter.
    if (!release_needed(type)) return false;
  } else if (!managed_value(type) || contains_user_destructor(type)) {
    return false;
  }
  auto* place = std::get_if<mir::Place>(&operand.value);
  if (place == nullptr || !place->local.valid() ||
      place->local.value() >= function_->locals.size()) {
    return false;
  }
  mir::MirLocal& source = function_->locals[place->local.value()];
  // A projected place (array element, field) is an lvalue: the call site retains it.
  if (!place->projections.empty() || !source.is_temp) return true;
  transfer_argument_temporary(transfers, *place, source.type);
  return false;
}

void MirLowering::transfer_argument_temporary(ArgumentTransfers& transfers,
                                              const mir::Place& place, TypeId type) {
  if (!place.local.valid() || place.local.value() >= function_->locals.size()) return;
  transfers.temporaries.push_back(place.local);
  transfers.sources.emplace_back(place, type);
}

void MirLowering::commit_argument_transfers(ArgumentTransfers& transfers) {
  for (MirLocalId local : transfers.temporaries) {
    if (!local.valid() || local.value() >= function_->locals.size()) continue;
    const std::uint32_t id = local.value();
    statement_temps_.erase(
        std::remove_if(statement_temps_.begin(), statement_temps_.end(),
                       [id](MirLocalId candidate) { return candidate.value() == id; }),
        statement_temps_.end());
    function_->locals[id].is_transferred = true;
  }
  transfers.temporaries.clear();
}

void MirLowering::mark_moved_from_transferred(const mir::Place& source,
                                              TypeId source_type) {
  if (!source.projections.empty() || !source.local.valid() ||
      source.local.value() >= function_->locals.size()) {
    return;
  }
  const TypeId base = types_.unqualified(source_type);
  const bool variant_shell = types_.is_variant(base);
  const bool destructible_array =
      types_.kind(base) == TypeKind::Array && contains_user_destructor(base);
  if (!variant_shell && !destructible_array) return;
  function_->locals[source.local.value()].is_transferred = true;
}

void MirLowering::clear_moved_sources(ArgumentTransfers& transfers, Span span) {
  for (auto& [source, source_type] : transfers.sources) {
    mark_moved_from_transferred(source, source_type);
    mir::AssignStmt clear;
    clear.place = std::move(source);
    clear.rvalue = mir::ZeroRvalue{source_type};
    emit(mir::Stmt{span, std::move(clear)});
  }
  transfers.sources.clear();
}

}  // namespace muc
