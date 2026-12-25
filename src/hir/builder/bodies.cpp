// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      function-body building, control-flow facts, locals, and moved-place tracking
// not:       declaration passes and expression/statement node lowering
// pass:      sema → hir
// concept:   function bodies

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

void HirBuilder::synthesize_default_constructors() {
  for (const auto& [type, declaration] : declared_structs_) {
    if (ctor_lists_.contains(type.value())) continue;
    if (copy_ctor_ids_.contains(type.value()) || move_ctor_ids_.contains(type.value())) {
      // Any user constructor, including copy/move, suppresses the implicit default.
      continue;
    }
    bool has_default = false;
    bool missing_const = false;
    for (const ast::FieldDecl& field : declaration->fields) {
      if (!field.name.valid()) continue;
      if (field.default_init != nullptr) {
        has_default = true;
      } else if (field.is_const) {
        missing_const = true;
      }
    }
    // A const field without a default has no zero-argument constructor; the error is
    // reported at the construction site.
    if (missing_const) continue;
    if (types_.is_struct(type) && !has_default) continue;
    (void)ensure_default_constructor(type, declaration->span);
  }
}

void HirBuilder::build_bodies() {
  // Hooks, destructors, and conformance slots are reached through HirUnit tables during MIR
  // lowering, not through HIR expression references, so a body scan cannot discover them.
  // Generic instances created while building other lazy bodies add new hooks; check the
  // tables dynamically instead of snapshotting them before the loop.
  const auto is_forced_eager = [&](FuncId id) {
    if (lazy_bodies_units_.empty()) return true;
    for (const auto& entry : dtor_ids_) {
      if (entry.second == id) return true;
    }
    for (const auto& entry : copy_ctor_ids_) {
      if (entry.second == id) return true;
    }
    for (const auto& entry : move_ctor_ids_) {
      if (entry.second == id) return true;
    }
    for (const auto& entry : copy_assign_ids_) {
      if (entry.second == id) return true;
    }
    for (const auto& entry : move_assign_ids_) {
      if (entry.second == id) return true;
    }
    for (const hir::HirUnit::Conformance& conformance : unit_.conformances) {
      for (FuncId method : conformance.methods) {
        if (method == id) return true;
      }
    }
    // Codegen's uncaught-exception reporter calls these String contract methods directly;
    // that call is invisible to HIR body reference scanning, so keep their bodies eager.
    const std::string_view name = interner_.view(unit_.function(id).name);
    return name == "String.__message_data" || name == "String.__message_len";
  };
  const auto is_lazy = [&](const BodyEntry& entry) {
    return entry.kind == BodyEntry::Kind::Ast && !lazy_bodies_units_.empty() &&
           std::find(lazy_bodies_units_.begin(), lazy_bodies_units_.end(), entry.unit) !=
               lazy_bodies_units_.end() &&
           !is_forced_eager(entry.id) &&
           !unit_.function(entry.id).is_export;
  };

  std::unordered_set<std::uint32_t> built;
  std::unordered_set<std::uint32_t> referenced;
  std::unordered_set<std::uint32_t> scanned;
  const auto scan_function = [&](FuncId id) {
    if (!id.valid()) return;
    const hir::HirFunction& function = unit_.function(id);
    if (!function.body.valid()) return;
    if (!scanned.insert(id.value()).second) return;
    collect_function_references(unit_, function, referenced);
  };
  // Bodies are appended while building (generic instantiations), so the entry is copied
  // before `build_function_body` can reallocate `bodies_`.
  const auto build_and_scan = [&](const BodyEntry& entry) {
    build_function_body(entry);
    built.insert(entry.id.value());
    scan_function(entry.id);
  };

  for (std::size_t i = 0; i < bodies_.size(); ++i) {
    const BodyEntry entry = bodies_[i];
    if (!is_lazy(entry)) build_and_scan(entry);
  }
  // Synthesized bodies (default constructors) are built inline and never queued.
  for (std::size_t i = 0; i < unit_.function_count(); ++i) {
    scan_function(FuncId{static_cast<std::uint32_t>(i)});
  }
  // Build lazy bodies to a fixpoint: one lazy body may reference another.
  bool progress = true;
  while (progress) {
    progress = false;
    for (std::size_t i = 0; i < bodies_.size(); ++i) {
      const BodyEntry entry = bodies_[i];
      if (built.contains(entry.id.value())) continue;
      // Newly appended bodies from non-lazy units are always built; lazy bodies wait
      // until an eager body references them.
      if (is_lazy(entry) && !referenced.contains(entry.id.value())) continue;
      build_and_scan(entry);
      progress = true;
    }
    for (std::size_t i = 0; i < unit_.function_count(); ++i) {
      scan_function(FuncId{static_cast<std::uint32_t>(i)});
    }
  }
}

void HirBuilder::build_function_body(const BodyEntry& entry) {
  if (entry.kind == BodyEntry::Kind::UnitInit) {
    build_unit_init_body(entry);
    return;
  }
  if (entry.kind == BodyEntry::Kind::UnitCleanup) {
    build_unit_cleanup_body(entry);
    return;
  }
  // Building the body may append generic instantiations and reallocate both the function
  // table and the body queue, so snapshot everything needed first.
  const FuncId entry_id = entry.id;
  const ast::BlockStmt* entry_body =
      entry.body != nullptr ? entry.body
                            : (entry.function != nullptr ? entry.function->body : nullptr);
  const std::uint32_t entry_unit = entry.unit;
  const TypeId entry_owner = entry.owner;
  const LocalId entry_this = entry.this_local;
  const bool entry_const = entry.is_const_method;
  const auto entry_bindings = entry.bindings;
  const auto entry_value_bindings = entry.value_bindings;

  current_func_id_ = entry_id;
  current_ = &unit_.function(entry_id);
  current_unit_ = entry_unit;
  current_receiver_by_value_ = current_->is_move_method;
  current_instance_notes_ = entry.instance_notes;
  current_method_owner_ = entry_owner;
  const auto saved_type_override = current_generic_type_override_;
  if (entry_owner.valid()) {
    if (const auto origin = generic_type_origins_.find(entry_owner.value());
        origin != generic_type_origins_.end()) {
      current_generic_type_override_ = origin->second;
    }
  }
  current_this_ = entry_this;
  current_method_is_const_ = entry_const;
  current_method_is_static_ = entry.is_static_method;
  current_is_lambda_ = false;
  lock_depth_ = 0;
  // Local ids are per function, so origins must not survive into the next body.
  origins_.clear();
  moved_places_.clear();
  active_local_borrows_.clear();
  local_ref_roots_.clear();
  resolve_place_depth_ = 0;
  initialized_locals_.clear();
  flow_terminated_ = false;
  for (LocalId param : current_->params) initialized_locals_.insert(param.value());
  if (current_this_.valid()) initialized_locals_.insert(current_this_.value());
  local_control_depth_.clear();
  local_block_depth_.clear();
  block_depth_ = 0;
  control_depth_ = 0;
  move_barrier_depth_ = 0;
  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  const bool saved_generic_body = building_generic_body_;
  building_generic_body_ = !entry_bindings.empty() || !entry_value_bindings.empty();
  const auto saved_consumer = conformance_consumer_override_;
  if (entry.consumer_unit.has_value()) {
    conformance_consumer_override_ = entry.consumer_unit;
  }
  for (const auto& [param, argument] : entry_bindings) {
    type_bindings_[param] = argument;
  }
  for (const auto& [param, value] : entry_value_bindings) {
    value_bindings_[param] = value;
  }
  scope_.clear();
  for (LocalId local_id : current_->params) {
    const hir::HirLocal& local = current_->locals[local_id.value()];
    scope_.emplace(local.name, local_id);
  }
  seed_parameter_origins();
  std::vector<HirStmtId> member_inits =
      build_member_initializers(entry.function, entry.owner);
  HirStmtId body = entry_body != nullptr ? build_block(*entry_body) : HirStmtId{};
  if (!member_inits.empty()) {
    hir::HirBlock wrapper;
    wrapper.stmts = std::move(member_inits);
    if (body.valid()) wrapper.stmts.push_back(body);
    const Span wrapper_span =
        entry.function != nullptr ? entry.function->span : entry_body->span;
    body = unit_.add_stmt(wrapper_span, std::move(wrapper));
  }
  // Generic instantiation may have appended functions and reallocated the vector.
  current_ = &unit_.function(entry_id);
  current_->body = body;
  if (body.valid() && !always_returns(body)) {
    // The fall-through path also has to satisfy the `ref` reinitialization contract.
    check_ref_params_reinitialized(unit_.stmt(body).span);
  }
  if (!types_.is_void(current_->return_type) && !types_.is_error(current_->return_type) &&
      !always_returns(current_->body)) {
    error(unit_.stmt(current_->body).span, DiagId::SemaReturnType,
          "not all paths return a value");
  }
  current_ = nullptr;
  current_func_id_ = FuncId{};
  current_method_owner_ = TypeId{};
  current_this_ = LocalId{};
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
  building_generic_body_ = saved_generic_body;
  conformance_consumer_override_ = saved_consumer;
  current_receiver_by_value_ = false;
  current_instance_notes_.clear();
  current_generic_type_override_ = saved_type_override;
}

bool HirBuilder::always_returns(HirStmtId id) const {
  if (!id.valid()) return false;
  const hir::HirStmt& statement = unit_.stmt(id);
  return std::visit(
      [&](const auto& data) -> bool {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, hir::HirBlock> ||
                      std::is_same_v<T, hir::HirStmtGroup>) {
          for (HirStmtId child : data.stmts) {
            if (always_returns(child)) return true;
          }
          return false;
        } else if constexpr (std::is_same_v<T, hir::HirReturn>) {
          return true;
        } else if constexpr (std::is_same_v<T, hir::HirIf>) {
          return data.else_branch.valid() && always_returns(data.then_branch) &&
                 always_returns(data.else_branch);
        } else if constexpr (std::is_same_v<T, hir::HirFor>) {
          // `for (;;)` never falls through unless a break at this level can exit it.
          return !data.condition.valid() && !loop_has_break(data.body);
        } else if constexpr (std::is_same_v<T, hir::HirUnsafeBlock>) {
          return always_returns(data.body);
        } else if constexpr (std::is_same_v<T, hir::HirLock>) {
          return always_returns(data.body);
        } else if constexpr (std::is_same_v<T, hir::HirUnreachable>) {
          return true;
        } else if constexpr (std::is_same_v<T, hir::HirThrow>) {
          return true;
        } else if constexpr (std::is_same_v<T, hir::HirTry>) {
          if (!always_returns(data.body)) return false;
          for (const hir::HirCatch& clause : data.catches) {
            if (!always_returns(clause.body)) return false;
          }
          return !data.catches.empty();
        } else {
          return false;
        }
      },
      statement.data);
}

bool HirBuilder::loop_has_break(HirStmtId id) const {
  if (!id.valid()) return false;
  const hir::HirStmt& statement = unit_.stmt(id);
  return std::visit(
      [&](const auto& data) -> bool {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, hir::HirBlock> ||
                      std::is_same_v<T, hir::HirStmtGroup>) {
          for (HirStmtId child : data.stmts) {
            if (loop_has_break(child)) return true;
          }
          return false;
        } else if constexpr (std::is_same_v<T, hir::HirPara>) {
          for (HirStmtId section : data.sections) {
            if (loop_has_break(section)) return true;
          }
          return false;
        } else if constexpr (std::is_same_v<T, hir::HirBreak>) {
          return true;
        } else if constexpr (std::is_same_v<T, hir::HirIf>) {
          return loop_has_break(data.then_branch) || loop_has_break(data.else_branch);
        } else if constexpr (std::is_same_v<T, hir::HirUnsafeBlock>) {
          return loop_has_break(data.body);
        } else if constexpr (std::is_same_v<T, hir::HirLock>) {
          return loop_has_break(data.body);
        } else if constexpr (std::is_same_v<T, hir::HirTry>) {
          if (loop_has_break(data.body)) return true;
          for (const hir::HirCatch& clause : data.catches) {
            if (loop_has_break(clause.body)) return true;
          }
          return false;
        } else if constexpr (std::is_same_v<T, hir::HirWhile> ||
                             std::is_same_v<T, hir::HirFor>) {
          // A break inside a nested loop binds to that loop.
          return false;
        } else {
          return false;
        }
      },
      statement.data);
}

LocalId HirBuilder::add_local(InternedString name, TypeId type, bool is_param, bool is_const,
                              Span span, bool is_ref) {
  check_shadowing_identifier(name, span, "a local variable");
  const LocalId id{static_cast<std::uint32_t>(current_->locals.size())};
  current_->locals.push_back({name, type, is_param, is_const, span, is_ref});
  scope_[name] = id;
  if (!scope_declared_.empty()) scope_declared_.back().insert(name);
  local_control_depth_[id.value()] = control_depth_;
  local_block_depth_[id.value()] = block_depth_;
  initialized_locals_.insert(id.value());
  return id;
}

bool HirBuilder::constant_index_value(HirExprId id, std::uint64_t& out) const {
  const hir::HirExpr& expr = unit_.expr(id);
  if (const auto* literal = std::get_if<hir::HirIntLiteral>(&expr.data)) {
    out = literal->value;
    return true;
  }
  if (const auto* cast = std::get_if<hir::HirCast>(&expr.data)) {
    return constant_index_value(cast->value, out);
  }
  if (const auto* convert = std::get_if<hir::HirConvert>(&expr.data)) {
    return constant_index_value(convert->value, out);
  }
  return false;
}

bool HirBuilder::place_has_dynamic_projection(const hir::HirPlace& place) const {
  // A `ref` parameter's leading Deref is fixed to the caller's object (S07.4.R02.7);
  // moving out of it is checked by the reinitialization rule instead.
  std::size_t begin = 0;
  if (current_ != nullptr && place.local.value() < current_->locals.size() &&
      current_->locals[place.local.value()].is_ref && !place.projections.empty() &&
      place.projections.front().kind == hir::HirProjection::Kind::Deref) {
    begin = 1;
  }
  for (std::size_t i = begin; i < place.projections.size(); ++i) {
    const hir::HirProjection& projection = place.projections[i];
    if (projection.kind == hir::HirProjection::Kind::Field) continue;
    if (projection.kind == hir::HirProjection::Kind::Index ||
        projection.kind == hir::HirProjection::Kind::PtrIndex) {
      std::uint64_t index = 0;
      if (!constant_index_value(projection.index, index)) return true;
      continue;
    }
    return true;  // Deref / variant projections are never statically addressable.
  }
  return false;
}

std::string HirBuilder::place_key(const hir::HirPlace& place) const {
  std::string key = std::to_string(place.local.value());
  // A ref parameter's leading Deref is bound to the caller's object; the projections
  // after it identify the referent's fields, so moving `o.a` must not mark all of `o`.
  std::size_t begin = 0;
  if (current_ != nullptr && place.local.valid() &&
      place.local.value() < current_->locals.size() &&
      current_->locals[place.local.value()].is_ref && !place.projections.empty() &&
      place.projections.front().kind == hir::HirProjection::Kind::Deref) {
    begin = 1;
  }
  for (std::size_t i = begin; i < place.projections.size(); ++i) {
    const hir::HirProjection& projection = place.projections[i];
    if (projection.kind == hir::HirProjection::Kind::Field) {
      key += "." + std::to_string(projection.field);
      continue;
    }
    if (projection.kind == hir::HirProjection::Kind::Index ||
        projection.kind == hir::HirProjection::Kind::PtrIndex) {
      std::uint64_t index = 0;
      if (!constant_index_value(projection.index, index)) {
        return std::to_string(place.local.value());
      }
      key += ".i" + std::to_string(index);
      continue;
    }
    return std::to_string(place.local.value());
  }
  return key;
}

bool HirBuilder::place_is_moved(const std::string& key) const {
  for (const std::string& moved : moved_places_) {
    if (moved == key) return true;
    if (key.size() > moved.size() && key.compare(0, moved.size(), moved) == 0 &&
        key[moved.size()] == '.') {
      return true;
    }
    if (moved.size() > key.size() && moved.compare(0, key.size(), key) == 0 &&
        moved[key.size()] == '.') {
      return true;
    }
  }
  return false;
}

void HirBuilder::mark_place_moved(const std::string& key) {
  for (auto it = moved_places_.begin(); it != moved_places_.end();) {
    if (it->size() > key.size() && it->compare(0, key.size(), key) == 0 &&
        (*it)[key.size()] == '.') {
      it = moved_places_.erase(it);
    } else {
      ++it;
    }
  }
  moved_places_.insert(key);
}

void HirBuilder::clear_moved_place(const std::string& key) {
  for (auto it = moved_places_.begin(); it != moved_places_.end();) {
    if (*it == key ||
        (it->size() > key.size() && it->compare(0, key.size(), key) == 0 &&
         (*it)[key.size()] == '.')) {
      it = moved_places_.erase(it);
    } else {
      ++it;
    }
  }
}

void HirBuilder::check_moved_place(const hir::HirPlace& place, Span span) {
  if (allow_moved_place_) return;
  if (!place_is_moved(place_key(place))) return;
  const hir::HirLocal& local = current_->locals[place.local.value()];
  error(span, DiagId::SemaUnsupported,
        "use of moved value '" + std::string(interner_.view(local.name)) + "'");
}

LocalId HirBuilder::effective_ref_root(LocalId local) const {
  LocalId current = local;
  for (int hops = 0; hops < 64; ++hops) {
    const auto found = local_ref_roots_.find(current.value());
    if (found == local_ref_roots_.end() || found->second == current) break;
    current = found->second;
  }
  return current;
}

void HirBuilder::check_local_borrow_access(const hir::HirPlace& place, Span span,
                                           bool write) {
  if (current_ == nullptr || !place.local.valid() ||
      place.local.value() >= current_->locals.size()) {
    return;
  }
  // Access through a ref binding itself is the intended use of that binding.
  for (const LocalBorrow& borrow : active_local_borrows_) {
    if (borrow.is_guard || borrow.disabled) continue;
    if (borrow.ref_local == place.local) return;
  }
  const LocalId root = effective_ref_root(place.local);
  for (const LocalBorrow& borrow : active_local_borrows_) {
    if (borrow.is_guard || borrow.disabled) continue;
    if (borrow.root_local != root) continue;
    if (!write && borrow.is_const) continue;  // shared read alongside a const borrow
    const std::string root_name(
        interner_.view(current_->locals[root.value()].name));
    const std::string ref_name(
        interner_.view(current_->locals[borrow.ref_local.value()].name));
    error(span, DiagId::BorrowRootMoved,
          write ? "cannot modify '" + root_name + "' while it is borrowed by '" + ref_name + "'"
                : "cannot use '" + root_name + "' while it is mutably borrowed by '" +
                      ref_name + "'");
    return;
  }
}

void HirBuilder::check_local_borrow_move(const hir::HirPlace& place, Span span) {
  if (current_ == nullptr || !place.local.valid() ||
      place.local.value() >= current_->locals.size()) {
    return;
  }
  check_guard_root_stable(place, span, "move");
  const LocalId root = effective_ref_root(place.local);
  for (const LocalBorrow& borrow : active_local_borrows_) {
    if (borrow.is_guard || borrow.disabled) continue;
    if (borrow.root_local != root) continue;
    const std::string root_name(
        interner_.view(current_->locals[root.value()].name));
    const std::string ref_name(
        interner_.view(current_->locals[borrow.ref_local.value()].name));
    error(span, DiagId::BorrowRootMoved,
          "cannot move '" + root_name + "' while it is borrowed by '" + ref_name + "'");
    return;
  }
}

void HirBuilder::check_local_borrow_borrow(LocalId root, bool is_const, Span span) {
  if (current_ == nullptr || !root.valid() || root.value() >= current_->locals.size()) {
    return;
  }
  if (!is_const) {
    check_guard_root_stable(hir::HirPlace{root, {}}, span, "borrow");
  }
  for (const LocalBorrow& borrow : active_local_borrows_) {
    if (borrow.is_guard || borrow.disabled) continue;
    if (borrow.root_local != root) continue;
    if (is_const && borrow.is_const) continue;
    const std::string root_name(
        interner_.view(current_->locals[root.value()].name));
    const std::string ref_name(
        interner_.view(current_->locals[borrow.ref_local.value()].name));
    const TypeId root_type = types_.unqualified(current_->locals[root.value()].type);
    if (types_.is_class(root_type)) {
      error(span, DiagId::BorrowHandleMember,
            "cannot borrow class handle '" + root_name +
                "' and its member while borrowed by '" + ref_name + "'");
    } else {
      error(span, DiagId::BorrowRootMoved,
            "cannot borrow '" + root_name + "' while it is borrowed by '" + ref_name + "'");
    }
    return;
  }
}

void HirBuilder::check_ref_params_reinitialized(Span span) {
  if (current_ == nullptr) return;
  for (LocalId param : current_->params) {
    const hir::HirLocal& local = current_->locals[param.value()];
    if (!local.is_ref || local.mode != hir::ParamMode::Ref) continue;
    const std::string key = std::to_string(param.value());
    if (!place_is_moved(key)) continue;
    error(span, DiagId::RefLeftMoved,
          "'ref' parameter '" + std::string(interner_.view(local.name)) +
              "' must be reinitialized before returning");
  }
}

bool HirBuilder::function_may_throw(FuncId callee) const {
  // Constructors allocate the object, which can fail with OutOfMemoryException even when the
  // constructor itself is noexcept.
  if (constructor_functions_.contains(callee.value())) return true;
  const hir::HirFunction& function = unit_.function(callee);
  return !(function.is_noexcept || function.is_extern || function.is_export);
}

void HirBuilder::check_ref_params_before_throw(Span span, bool may_throw) {
  if (!may_throw || unsafe_depth_ > 0 || current_ == nullptr) return;
  // Exceptions raised inside a try that catches Exception cannot escape
  // this function through that call.
  if (exhaustive_try_depth_ > 0) return;
  for (LocalId param : current_->params) {
    const hir::HirLocal& local = current_->locals[param.value()];
    if (!local.is_ref || local.mode != hir::ParamMode::Ref) continue;
    const std::string key = std::to_string(param.value());
    if (!place_is_moved(key)) continue;
    error(span, DiagId::RefLeftMoved,
          "potentially throwing operation while 'ref' parameter '" +
              std::string(interner_.view(local.name)) +
              "' is moved; reinitialize it first or use 'unsafe'");
    return;
  }
}

std::optional<LocalId> HirBuilder::find_local(InternedString name) const {
  const auto found = scope_.find(name);
  if (found == scope_.end()) return std::nullopt;
  if (active_captures_ != nullptr && found->second.value() < capture_boundary_) {
    active_captures_->insert(found->second.value());
  }
  return found->second;
}
}  // namespace muc
