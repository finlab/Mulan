// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      parallel `para` / `para for` section lifting and task spawn/join lowering
// not:       runtime scheduler or gate implementation
// pass:      sema → hir
// concept:   parallel expression lowering

#include "hir/hir_builder.hpp"

#include "base/string_interner.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace muc {

using namespace hir_detail;

bool HirBuilder::parallel_para_enabled() const {
  if (comptime_target_ == nullptr) return false;
  return comptime_target_->supports_task_runtime();
}

std::optional<HirBuilder::ParaLiftedSection> HirBuilder::lift_para_section(
    const ast::BlockStmt* block, const ast::Expr* value, TypeId expected, Span span,
    const std::vector<ParaExtraCapture>& extras, bool para_for_result,
    bool task_boundary, bool force_expression) {
  const bool expression_form = value != nullptr || para_for_result || force_expression;
  const bool section_diverges =
      (block != nullptr && ast_block_diverges(*block, false)) ||
      (value != nullptr && ast_expr_diverges(*value));
  if (expression_form && section_diverges &&
      (!expected.valid() || types_.is_error(expected) || types_.is_void(expected))) {
    error(span, DiagId::SemaTypeMismatch,
          "cannot infer the type of a diverging value block");
    return std::nullopt;
  }
  // Snapshot the outer function context before creating the lifted function (adding a
  // function may reallocate the function table).
  const FuncId saved_func = current_func_id_;
  const LocalId saved_this = current_this_;
  const TypeId saved_owner = current_method_owner_;
  const bool saved_const_method = current_method_is_const_;
  const bool saved_static_method = current_method_is_static_;
  const bool saved_is_lambda = current_is_lambda_;
  const bool saved_receiver_by_value = current_receiver_by_value_;
  const int saved_lock_depth = lock_depth_;
  auto saved_scope = std::move(scope_);
  auto saved_scope_marks = std::move(scope_marks_);
  auto saved_scope_declared = std::move(scope_declared_);
  auto saved_pending = std::move(pending_stmts_);
  auto saved_origins = std::move(origins_);
  auto saved_moved = std::move(moved_places_);
  auto saved_initialized = std::move(initialized_locals_);
  const bool saved_flow = flow_terminated_;
  auto saved_control_depths = std::move(local_control_depth_);
  auto saved_block_depths = std::move(local_block_depth_);
  const int saved_block_depth = block_depth_;
  const std::uint32_t saved_control_depth = control_depth_;
  const int saved_move_barrier = move_barrier_depth_;
  const int saved_loop_depth = loop_depth_;
  const int saved_para_depth = para_section_depth_;
  auto saved_para_floors = std::move(para_loop_floors_);
  auto saved_borrows = std::move(active_local_borrows_);
  auto saved_ref_roots = std::move(local_ref_roots_);
  const int saved_resolve_depth = resolve_place_depth_;
  const int saved_exhaustive_try_depth = exhaustive_try_depth_;
  const int saved_catch_depth = catch_depth_;
  auto saved_catch_scopes = std::move(catch_scopes_);
  const bool saved_allow_moved = allow_moved_place_;
  const bool saved_function_unsafe = current_ != nullptr && current_->is_unsafe;
  auto* const saved_active_captures = active_captures_;
  const std::size_t saved_capture_boundary = capture_boundary_;
  const bool saved_captured_this = captured_this_;
  auto saved_para_for = std::move(para_for_ctx_);
  para_for_ctx_.reset();

  // Snapshot outer locals referenced from the visible scope and `this`.
  struct OuterLocal {
    InternedString name;
    LocalId id;
    TypeId type;
    bool is_const = false;
    bool is_ref = false;
  };
  const hir::HirFunction* outer_function = saved_func.valid()
                                               ? &unit_.function(saved_func)
                                               : current_;
  std::vector<OuterLocal> outer_locals;
  outer_locals.reserve(saved_scope.size() + 1);
  for (const auto& [name, id] : saved_scope) {
    if (outer_function == nullptr || id.value() >= outer_function->locals.size()) continue;
    const hir::HirLocal& local = outer_function->locals[id.value()];
    outer_locals.push_back({name, id, local.type, local.is_const, local.is_ref});
  }
  std::sort(outer_locals.begin(), outer_locals.end(),
            [](const OuterLocal& a, const OuterLocal& b) {
              return a.id.value() < b.id.value();
            });
  std::optional<OuterLocal> outer_this;
  if (saved_this.valid() && outer_function != nullptr &&
      saved_this.value() < outer_function->locals.size()) {
    const hir::HirLocal& local = outer_function->locals[saved_this.value()];
    outer_this = OuterLocal{local.name, saved_this, local.type, local.is_const, local.is_ref};
  }

  const std::string function_name =
      "_mulan_para_" + std::to_string(match_counter_++);
  hir::HirFunction lifted;
  lifted.name = interner_.intern(function_name);
  lifted.return_type = types_.void_type();
  lifted.is_unsafe = saved_function_unsafe || unsafe_depth_ > 0;
  const LocalId env_param{0};
  lifted.locals.push_back({interner_.intern("$env"),
                           types_.pointer_to(types_.byte_type()), true, false, span, false});
  lifted.params.push_back(env_param);

  const FuncId id = unit_.add_function(std::move(lifted));

  scope_.clear();
  scope_marks_.clear();
  scope_declared_.clear();
  pending_stmts_.clear();
  origins_.clear();
  moved_places_.clear();
  initialized_locals_.clear();
  flow_terminated_ = false;
  local_control_depth_.clear();
  local_block_depth_.clear();
  block_depth_ = 0;
  control_depth_ = 0;
  move_barrier_depth_ = 0;
  loop_depth_ = 0;
  para_section_depth_ = 1;
  para_loop_floors_.clear();
  para_loop_floors_.push_back(0);
  lock_depth_ = 0;
  active_local_borrows_.clear();
  local_ref_roots_.clear();
  resolve_place_depth_ = 0;
  exhaustive_try_depth_ = 0;
  catch_depth_ = 0;
  catch_scopes_.clear();
  allow_moved_place_ = false;
  current_func_id_ = id;
  current_ = &unit_.function(id);
  current_this_ = LocalId{};
  current_method_owner_ = saved_owner;
  current_method_is_const_ = saved_const_method;
  current_method_is_static_ = saved_static_method;
  current_is_lambda_ = false;
  current_receiver_by_value_ = false;
  initialized_locals_.insert(env_param.value());

  std::unordered_map<std::uint32_t, ParaCaptureSource> placeholder_sources;
  const auto is_extra_name = [&](InternedString name) {
    for (const ParaExtraCapture& extra : extras) {
      if (extra.name == name) return true;
    }
    return false;
  };
  for (const OuterLocal& outer : outer_locals) {
    if (outer.id == saved_this) continue;
    if (is_extra_name(outer.name)) continue;
    const LocalId placeholder = add_local(outer.name, outer.type, false, outer.is_const,
                                          span, outer.is_ref);
    placeholder_sources[placeholder.value()] =
        ParaCaptureSource{ParaCaptureSource::Kind::Outer, outer.id};
  }
  for (std::size_t i = 0; i < extras.size(); ++i) {
    const ParaExtraCapture& extra = extras[i];
    const LocalId placeholder = add_local(extra.name, extra.type, false, extra.is_const,
                                          span, extra.is_ref);
    placeholder_sources[placeholder.value()] = ParaCaptureSource{
        i == 0 ? ParaCaptureSource::Kind::LoopValue
               : ParaCaptureSource::Kind::LoopIndex,
        LocalId{}};
  }
  LocalId this_placeholder{};
  if (outer_this.has_value()) {
    this_placeholder = add_local(interner_.intern("$this"), outer_this->type, false,
                                 outer_this->is_const, span, outer_this->is_ref);
    placeholder_sources[this_placeholder.value()] =
        ParaCaptureSource{ParaCaptureSource::Kind::Outer, outer_this->id};
    current_this_ = this_placeholder;
  }

  std::unordered_set<std::uint32_t> captures;
  active_captures_ = &captures;
  capture_boundary_ = current_->locals.size();
  captured_this_ = false;

  HirStmtId section_stmt{};
  std::vector<HirStmtId> section_prefix;
  HirExprId section_value{};
  TypeId result_type{};
  if (block != nullptr && value != nullptr) {
    auto saved_block_scope = scope_;
    const std::size_t saved_block_borrows = active_local_borrows_.size();
    scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
    scope_declared_.push_back({});
    for (const ast::Stmt* statement : block->stmts) {
      const HirStmtId lowered = build_stmt(*statement);
      if (lowered.valid()) section_prefix.push_back(lowered);
    }
    section_value = build_expr(*value, expected);
    if (section_value.valid()) result_type = unit_.expr(section_value).type;
    active_local_borrows_.resize(saved_block_borrows);
    scope_marks_.pop_back();
    scope_declared_.pop_back();
    scope_ = std::move(saved_block_scope);
  } else if (block != nullptr) {
    section_stmt = build_block(*block);
    if (expression_form) result_type = types_.unqualified(expected);
  } else if (value != nullptr) {
    section_value = build_expr(*value, expected);
    if (section_value.valid()) result_type = unit_.expr(section_value).type;
  } else {
    error(span, DiagId::SemaUnsupported, "empty 'para' section");
  }
  if (section_value.valid()) {
    const TypeId raw = unit_.expr(section_value).type;
    result_type = types_.unqualified(raw);
    if (result_type != raw && !types_.is_error(result_type)) {
      section_value = coerce(section_value, result_type, span);
    }
  } else if (expression_form && section_diverges && block != nullptr &&
             value != nullptr) {
    result_type = types_.unqualified(expected);
  }
  const auto pending_from_section = std::move(pending_stmts_);
  pending_stmts_.clear();

  const std::vector<std::uint32_t> captured_placeholders(captures.begin(), captures.end());
  const bool captured_this = captured_this_;
  // Record the capture types/names for the later shared/sendable validation pass.
  check_para_captures(span);

  std::vector<std::uint32_t> ordered = captured_placeholders;
  std::sort(ordered.begin(), ordered.end());
  if (captured_this && this_placeholder.valid()) {
    if (std::find(ordered.begin(), ordered.end(), this_placeholder.value()) == ordered.end()) {
      ordered.push_back(this_placeholder.value());
    }
  }

  ParaLiftedSection result;
  result.function = id;
  result.result_type = result_type;
  std::vector<LocalId> captured_locals;
  captured_locals.reserve(ordered.size());
  for (std::uint32_t value_id : ordered) {
    const auto found = placeholder_sources.find(value_id);
    if (found == placeholder_sources.end()) continue;
    captured_locals.push_back(LocalId{value_id});
    result.capture_sources.push_back(found->second);
  }

  if (expression_form && !section_diverges &&
      (types_.is_void(result_type) || types_.is_error(result_type))) {
    if (!types_.is_error(result_type)) {
      error(span,
            para_for_result ? DiagId::SemaParaForResult : DiagId::SemaParaSectionType,
            para_for_result ? "'para for' expression body must produce a value"
                            : "each 'para' expression section must produce a value");
    }
  }

  std::vector<StructFieldSpec> fields;
  fields.push_back({"$rc", types_.long_type(), false});
  fields.push_back({"$drop", types_.pointer_to(types_.byte_type()), false});
  for (LocalId local : captured_locals) {
    const hir::HirLocal& info = current_->locals[local.value()];
    fields.push_back({std::string(interner_.view(info.name)), info.type, false});
  }
  LocalId result_local{};
  if (expression_form) {
    result_local = add_local(interner_.intern("$result"), types_.pointer_to(result_type),
                             false, false, span, false);
    fields.push_back({"$result", types_.pointer_to(result_type), false});
    result.has_result_pointer = true;
  }
  const std::string env_name =
      "_mulan_para_env_" + std::to_string(match_counter_++);
  const TypeId env_type = types_.struct_type(env_name, env_name + " env", fields);
  result.env_type = env_type;
  unit_.function(id).locals[env_param.value()].type = types_.pointer_to(env_type);

  std::vector<HirStmtId> prologue;
  const auto env_place_for = [&](std::uint32_t field_index) {
    return hir::HirPlace{
        env_param,
        {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0},
         hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{}, field_index}}};
  };
  const auto env_field_read = [&](std::uint32_t field_index, TypeId field_type) {
    return unit_.add_expr(field_type, span,
                          hir::HirPlaceRead{env_place_for(field_index)});
  };
  // Transfer one env field into the lifted local. Manual hooks are called explicitly so
  // the env field and the local never both own the same resources; derived aggregates and
  // handles move by storage transfer (MIR clears the source field).
  const auto init_capture_local = [&](LocalId local, TypeId type,
                                      const hir::HirPlace& env_place,
                                      bool is_ref) -> HirStmtId {
    if (is_ref) {
      const HirExprId field_value =
          unit_.add_expr(type, span, hir::HirPlaceRead{env_place});
      return unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{local, {}}, field_value});
    }
    const TypeId base = types_.unqualified(type);
    std::unordered_set<std::uint32_t> copy_seen;
    const bool copyable = type_copyable(type, copy_seen);
    std::unordered_set<std::uint32_t> move_seen;
    const bool movable = type_movable(type, move_seen);
    const bool aggregate =
        types_.is_struct(base) || types_.is_variant(base) || types_.is_union(base) ||
        types_.kind(base) == TypeKind::Array;
    const auto call_hook = [&](FuncId hook) -> HirStmtId {
      const HirExprId slot = unit_.add_expr(types_.pointer_to(type), span,
                                            hir::HirAddressOf{hir::HirPlace{local, {}}});
      const HirExprId source =
          unit_.add_expr(type, span, hir::HirPlaceRead{env_place});
      const HirExprId argument = ref_argument(source, hook, span);
      const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                            hir::HirCall{hook, {slot, argument}});
      note_call_arguments(hook, 0, {slot, argument}, span);
      hir::HirStmtGroup group;
      group.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{local, zero_expr(type, span)}));
      group.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      return unit_.add_stmt(span, std::move(group));
    };
    if (aggregate || types_.needs_lifecycle(base)) {
      if (movable) {
        if (const auto hook = hook_for(base, true, false); hook.has_value()) {
          return call_hook(*hook);
        }
        const HirExprId moved = unit_.add_expr(type, span, hir::HirMove{env_place});
        return unit_.add_stmt(span, hir::HirLocalDecl{local, moved});
      }
      if (copyable && aggregate) {
        if (const auto hook = hook_for(base, false, false); hook.has_value()) {
          return call_hook(*hook);
        }
      }
    }
    const HirExprId read = unit_.add_expr(type, span, hir::HirPlaceRead{env_place});
    return unit_.add_stmt(span, hir::HirLocalDecl{local, read});
  };
  for (std::size_t i = 0; i < captured_locals.size(); ++i) {
    const LocalId local = captured_locals[i];
    const TypeId type = current_->locals[local.value()].type;
    const bool is_ref = current_->locals[local.value()].is_ref;
    prologue.push_back(init_capture_local(
        local, type, env_place_for(static_cast<std::uint32_t>(i + 2)), is_ref));
  }
  if (expression_form) {
    const HirExprId result_pointer = env_field_read(
        static_cast<std::uint32_t>(captured_locals.size() + 2),
        types_.pointer_to(result_type));
    prologue.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{result_local, result_pointer}));
  }

  hir::HirBlock section_body;
  if (block != nullptr && value != nullptr) {
    for (HirStmtId prefix : section_prefix) section_body.stmts.push_back(prefix);
  } else if (section_stmt.valid()) {
    section_body.stmts.push_back(section_stmt);
  }
  for (HirStmtId pending : pending_from_section) section_body.stmts.push_back(pending);
  if (value != nullptr && section_diverges && section_value.valid() &&
      !types_.is_error(unit_.expr(section_value).type)) {
    section_body.stmts.push_back(unit_.add_stmt(
        value->span, hir::HirExprStmt{section_value}));
  }
  if (value != nullptr && !section_diverges) {
    hir::HirPlace result_place{
        result_local,
        {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0, 0, true}}};
    const TypeId result_base = types_.unqualified(result_type);
    const bool hookable_result =
        types_.is_struct(result_base) || types_.is_variant(result_base) ||
        types_.kind(result_base) == TypeKind::Array;
    std::optional<FuncId> result_hook;
    if (hookable_result) {
      result_hook = hook_for(result_base, true, false);
      if (!result_hook.has_value()) {
        result_hook = hook_for(result_base, false, false);
      }
    }
    if (result_hook.has_value()) {
      // The result slot is fresh zeroed array storage: construct the section value into it
      // through its move/copy constructor so the section's local does not also release the
      // same payload. Temporaries materialized by `ref_argument` belong in the section body.
      const HirExprId slot = unit_.add_expr(
          types_.pointer_to(result_base), span, hir::HirAddressOf{result_place});
      const std::size_t pending_before = pending_stmts_.size();
      const HirExprId argument = ref_argument(section_value, *result_hook, span);
      std::vector<HirStmtId> materialized;
      if (pending_stmts_.size() > pending_before) {
        materialized.assign(
            pending_stmts_.begin() + static_cast<std::ptrdiff_t>(pending_before),
            pending_stmts_.end());
        pending_stmts_.resize(pending_before);
      }
      for (const HirStmtId stmt : materialized) section_body.stmts.push_back(stmt);
      const HirExprId call = unit_.add_expr(
          types_.void_type(), span, hir::HirCall{*result_hook, {slot, argument}});
      note_call_arguments(*result_hook, 0, {slot, argument}, span);
      section_body.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
    } else {
      section_body.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{result_place, section_value}));
    }
  }
  const HirStmtId section_block =
      unit_.add_stmt(span, std::move(section_body));

  HirStmtId wrapped = section_block;
  if (task_boundary && comptime_build_ != nullptr &&
      comptime_build_->exception_mode != ExceptionMode::None) {
    std::vector<hir::HirCatch> catches;
    const auto make_catch = [&](TypeId interface_type) {
      const TypeId dynamic_type = types_.dynamic_interface_type(interface_type);
      const LocalId binding = add_local(
          interner_.intern("$para_exc_" + std::to_string(match_counter_++)),
          dynamic_type, false, false, span, false);
      const LocalId exception_value = add_local(
          interner_.intern("$para_exc_value_" + std::to_string(match_counter_++)),
          types_.pointer_to(types_.byte_type()), false, false, span, false);
      const LocalId exception_tag = add_local(
          interner_.intern("$para_exc_tag_" + std::to_string(match_counter_++)),
          types_.ulong_type(), false, false, span, false);
      const HirStmtId capture = unit_.add_stmt(
          span, hir::HirTaskBoundaryCapture{binding});
      return hir::HirCatch{interface_type, binding, capture, true,
                           exception_value, exception_tag};
    };
    catches.push_back(make_catch(types_.exception_interface_type()));
    wrapped = unit_.add_stmt(
        span, hir::HirTry{section_block, std::move(catches)});
  }

  hir::HirBlock function_body;
  function_body.stmts = std::move(prologue);
  if (wrapped.valid()) function_body.stmts.push_back(wrapped);
  unit_.function(id).body = unit_.add_stmt(span, std::move(function_body));
  unit_.function(id).return_type = types_.void_type();

  // Restore the enclosing function builder state.
  current_func_id_ = saved_func;
  current_ = saved_func.valid() ? &unit_.function(saved_func) : nullptr;
  current_this_ = saved_this;
  current_method_owner_ = saved_owner;
  current_method_is_const_ = saved_const_method;
  current_method_is_static_ = saved_static_method;
  current_is_lambda_ = saved_is_lambda;
  current_receiver_by_value_ = saved_receiver_by_value;
  lock_depth_ = saved_lock_depth;
  scope_ = std::move(saved_scope);
  scope_marks_ = std::move(saved_scope_marks);
  scope_declared_ = std::move(saved_scope_declared);
  pending_stmts_ = std::move(saved_pending);
  origins_ = std::move(saved_origins);
  moved_places_ = std::move(saved_moved);
  initialized_locals_ = std::move(saved_initialized);
  flow_terminated_ = saved_flow;
  local_control_depth_ = std::move(saved_control_depths);
  local_block_depth_ = std::move(saved_block_depths);
  block_depth_ = saved_block_depth;
  control_depth_ = saved_control_depth;
  move_barrier_depth_ = saved_move_barrier;
  loop_depth_ = saved_loop_depth;
  para_section_depth_ = saved_para_depth;
  para_loop_floors_ = std::move(saved_para_floors);
  active_local_borrows_ = std::move(saved_borrows);
  local_ref_roots_ = std::move(saved_ref_roots);
  resolve_place_depth_ = saved_resolve_depth;
  exhaustive_try_depth_ = saved_exhaustive_try_depth;
  catch_depth_ = saved_catch_depth;
  catch_scopes_ = std::move(saved_catch_scopes);
  allow_moved_place_ = saved_allow_moved;
  active_captures_ = saved_active_captures;
  capture_boundary_ = saved_capture_boundary;
  captured_this_ = saved_captured_this;
  para_for_ctx_ = std::move(saved_para_for);
  return result;
}

void HirBuilder::append_para_capture(ParaCaptureList& out, LocalId local, Span span) {
  const TypeId type = current_->locals[local.value()].type;
  const bool is_ref = current_->locals[local.value()].is_ref;
  std::unordered_set<std::uint32_t> copy_seen;
  const bool copyable = type_copyable(type, copy_seen);
  std::unordered_set<std::uint32_t> move_seen;
  const bool movable = type_movable(type, move_seen);
  const bool moving = !copyable && movable && !is_ref;
  FuncId hook{};
  const TypeId base = types_.unqualified(type);
  if (types_.is_struct(base) || types_.is_variant(base) ||
      types_.kind(base) == TypeKind::Array) {
    if (const auto found = hook_for(base, moving, false); found.has_value()) {
      hook = *found;
    }
  }
  HirExprId value;
  bool actually_moving = moving;
  if (moving) {
    const hir::HirPlace place{local, {}};
    if (types_.is_const(type) || place_is_const(place)) {
      error(span, DiagId::SemaConstAssignment, "cannot move a const value");
      actually_moving = false;
    } else {
      check_moved_place(place, span);
      check_local_borrow_move(place, span);
      mark_place_moved(place_key(place));
      value = unit_.add_expr(type, span, hir::HirMove{place});
    }
  }
  if (!actually_moving) {
    value = unit_.add_expr(type, span, hir::HirPlaceRead{hir::HirPlace{local, {}}});
  }
  out.values.push_back(value);
  out.moves.push_back(actually_moving);
  out.hooks.push_back(hook);
}

HirBuilder::ParaCaptureList HirBuilder::para_capture_values(
    const ParaLiftedSection& section, Span span) {
  ParaCaptureList captures;
  captures.values.reserve(section.capture_sources.size());
  for (const ParaCaptureSource& source : section.capture_sources) {
    if (source.kind != ParaCaptureSource::Kind::Outer) continue;
    if (active_captures_ != nullptr &&
        source.outer.value() < capture_boundary_) {
      active_captures_->insert(source.outer.value());
    }
    append_para_capture(captures, source.outer, span);
  }
  return captures;
}

LocalId HirBuilder::add_para_delegate(const ParaLiftedSection& section,
                                      ParaCaptureList captures, Span span) {
  const TypeId delegate_type =
      types_.delegate_type({}, types_.void_type(), false, false);
  const LocalId delegate = add_local(
      interner_.intern("$para_delegate" + std::to_string(match_counter_++)),
      delegate_type, false, false, span, false);
  hir::HirMakeCapturingDelegate make{section.function, section.env_type,
                                     std::move(captures.values), false};
  make.capture_moves = std::move(captures.moves);
  make.capture_hooks = std::move(captures.hooks);
  const HirExprId make_expr =
      unit_.add_expr(delegate_type, span, std::move(make));
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{delegate, make_expr}));
  return delegate;
}

LocalId HirBuilder::add_para_handle(Span span) {
  const TypeId pointer_type = types_.pointer_to(types_.byte_type());
  const LocalId handle = add_local(
      interner_.intern("$para_task" + std::to_string(match_counter_++)),
      pointer_type, false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(
      span, hir::HirLocalDecl{handle, zero_expr(pointer_type, span)}));
  return handle;
}

HirStmtId HirBuilder::build_parallel_para_statement(const ast::ParaStmt& para, Span span) {
  struct Item {
    ParaLiftedSection section;
    LocalId delegate;
  };
  std::vector<Item> items;
  items.reserve(para.sections.size());
  for (const ast::BlockStmt* block : para.sections) {
    const auto lifted = lift_para_section(block, nullptr, TypeId{}, span);
    if (!lifted.has_value()) return {};
    ParaCaptureList captures = para_capture_values(*lifted, span);
    const LocalId delegate = add_para_delegate(*lifted, std::move(captures), span);
    items.push_back(Item{*lifted, delegate});
  }
  const LocalId list = add_para_handle(span);
  hir::HirBlock body;
  body.stmts = std::move(pending_stmts_);
  pending_stmts_.clear();
  body.stmts.push_back(unit_.add_stmt(span, hir::HirTaskListCreate{list}));
  for (const Item& item : items) {
    body.stmts.push_back(unit_.add_stmt(
        span, hir::HirTaskListSpawn{list, item.delegate, LocalId{}}));
  }
  // Join all sections before rethrowing: the runtime transfers the first exception in
  // section order and releases the remaining records.
  body.stmts.push_back(unit_.add_stmt(span, hir::HirTaskListJoin{list}));
  return unit_.add_stmt(span, std::move(body));
}

bool HirBuilder::para_section_diverges(const ast::ParaSectionAst& section) const {
  return (section.body != nullptr && ast_block_diverges(*section.body, false)) ||
         (section.value != nullptr && ast_expr_diverges(*section.value));
}

bool HirBuilder::resolve_para_expression_element(const ast::ParaExpr& para,
                                                 TypeId expected, Span span,
                                                 ParaElementResolution& out) {
  out = ParaElementResolution{};
  TypeId expected_element{};
  if (types_.valid(expected) && !types_.is_error(expected)) {
    const TypeId base = types_.unqualified(expected);
    if (types_.kind(base) == TypeKind::Array) {
      const TypeId candidate = types_.unqualified(types_.info(base).element);
      if (types_.valid(candidate) && !types_.is_void(candidate) &&
          !types_.is_error(candidate)) {
        expected_element = candidate;
      }
    }
  }
  bool any_non_diverging = false;
  for (const ast::ParaSectionAst& section : para.sections) {
    if (!para_section_diverges(section)) {
      any_non_diverging = true;
      break;
    }
  }
  if (!any_non_diverging) {
    if (!expected_element.valid()) {
      error(span, DiagId::SemaTypeMismatch,
            "cannot infer the element type of a diverging 'para' expression");
      return false;
    }
    out.element = expected_element;
    return true;
  }
  for (const ast::ParaSectionAst& section : para.sections) {
    if (!para_section_diverges(section) && section.value == nullptr) {
      error(section.span, DiagId::SemaParaSectionType,
            "each 'para' expression section must end with a non-void expression statement");
      return false;
    }
  }
  if (expected_element.valid()) {
    out.element = expected_element;
    return true;
  }
  TypeId element{};
  bool element_known = false;
  for (const ast::ParaSectionAst& section : para.sections) {
    if (para_section_diverges(section)) continue;
    const auto inferred = infer_para_section_value_type(section, TypeId{});
    if (!inferred.has_value() || types_.is_error(*inferred)) continue;
    const TypeId type = types_.unqualified(*inferred);
    if (types_.is_void(type)) {
      error(section.value != nullptr ? section.value->span : section.span,
            DiagId::SemaParaSectionType,
            "each 'para' expression section must produce a value");
      return false;
    }
    if (!element_known) {
      element = type;
      element_known = true;
      continue;
    }
    const auto joined = infer_common_type(element, type);
    if (!joined.has_value()) {
      error(section.span, DiagId::SemaParaSectionType,
            "'para' expression sections have no common type: '" + type_name(element) +
                "' and '" + type_name(type) + "'");
      return false;
    }
    element = types_.unqualified(*joined);
  }
  if (element_known) {
    if (types_.is_null(element)) {
      error(span, DiagId::SemaParaSectionType,
            "each 'para' expression section must produce a value with a common type");
      return false;
    }
    out.element = element;
    return true;
  }
  return true;
}

HirExprId HirBuilder::build_parallel_para_expression(const ast::ParaExpr& para,
                                                     TypeId expected, Span span) {
  struct Item {
    ParaLiftedSection section;
    LocalId delegate;
    LocalId result_slot;
  };
  ParaElementResolution resolution;
  if (!resolve_para_expression_element(para, expected, span, resolution)) return {};
  TypeId element = resolution.element;
  bool element_known = element.valid();
  std::vector<Item> items;
  items.reserve(para.sections.size());
  for (std::size_t i = 0; i < para.sections.size(); ++i) {
    const ast::ParaSectionAst& section = para.sections[i];
    const ast::BlockStmt* section_body = section.body;
    const ast::Expr* section_expr = section.value;
    const bool diverges = para_section_diverges(section);
    if (diverges && !element_known) {
      error(section.span, DiagId::SemaTypeMismatch,
            "cannot infer the element type of a diverging 'para' expression section");
      return {};
    }
    const TypeId section_expected = element_known ? element : TypeId{};
    const auto lifted =
        lift_para_section(section_body, section_expr, section_expected, span, {}, false,
                          true, diverges);
    if (!lifted.has_value()) return {};
    if (!element_known) {
      element = types_.unqualified(lifted->result_type);
      if (types_.is_void(element) || types_.is_error(element) || types_.is_null(element)) {
        if (!types_.is_error(element)) {
          error(section.span, DiagId::SemaParaSectionType,
                "each 'para' expression section must produce a value");
        }
        return {};
      }
      element_known = true;
    } else if (!diverges) {
      const TypeId section_type = types_.unqualified(lifted->result_type);
      if (section_type != element) {
        if (!types_.is_void(section_type)) {
          error(section.span, DiagId::SemaParaSectionType,
                "'para' expression section value type '" + type_name(section_type) +
                    "' does not match the common element type '" + type_name(element) + "'");
        }
        return {};
      }
    }
    // Allocate the parent-visible result slot, then extend the capture list with a pointer
    // to it so the lifted section can store its value into the parent's storage.
    const LocalId slot = add_local(
        interner_.intern("$para_result" + std::to_string(match_counter_++)),
        element, false, false, span, false);
    pending_stmts_.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{slot, zero_expr(element, span)}));
    ParaCaptureList captures = para_capture_values(*lifted, span);
    captures.values.push_back(unit_.add_expr(
        types_.pointer_to(element), span, hir::HirAddressOf{hir::HirPlace{slot, {}}}));
    captures.moves.push_back(false);
    captures.hooks.push_back(FuncId{});
    const LocalId delegate = add_para_delegate(*lifted, std::move(captures), span);
    items.push_back(Item{*lifted, delegate, slot});
  }
  const LocalId list = add_para_handle(span);
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirTaskListCreate{list}));
  for (const Item& item : items) {
    pending_stmts_.push_back(
        unit_.add_stmt(span, hir::HirTaskListSpawn{list, item.delegate, LocalId{}}));
  }
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirTaskListJoin{list}));
  std::vector<HirExprId> values;
  values.reserve(items.size());
  const TypeId element_base = types_.unqualified(element);
  const bool aggregate_value =
      types_.is_struct(element_base) || types_.is_variant(element_base) ||
      types_.is_union(element_base) || types_.kind(element_base) == TypeKind::Array;
  for (const Item& item : items) {
    // Aggregate value results move out of the owned result slots into the returned array;
    // handles are copied through the ordinary retain path.
    if (aggregate_value) {
      values.push_back(unit_.add_expr(
          element, span, hir::HirMove{hir::HirPlace{item.result_slot, {}}}));
    } else {
      values.push_back(unit_.add_expr(
          element, span, hir::HirPlaceRead{hir::HirPlace{item.result_slot, {}}}));
    }
  }
  const TypeId array_type = types_.array_of(element, items.size());
  return coerce(unit_.add_expr(array_type, span, hir::HirArrayLiteral{std::move(values)}),
                expected, span);
}

HirExprId HirBuilder::make_para_for_new_array(HirExprId length, Span span) {
  if (!para_for_ctx_.has_value() || !para_for_ctx_->element_type.valid()) {
    return make_error(span);
  }
  const TypeId element = para_for_ctx_->element_type;
  TypeId leaf = element;
  std::uint64_t static_count = 1;
  while (types_.kind(leaf) == TypeKind::Array) {
    static_count *= types_.info(leaf).length;
    leaf = types_.info(leaf).element;
  }
  return unit_.add_expr(
      para_for_ctx_->result_type, span,
      hir::HirNewArray{element, length, leaf, static_count, FuncId{}});
}

HirStmtId HirBuilder::para_for_alloc_statement(HirExprId length, Span span) {
  if (!para_for_ctx_.has_value() || !para_for_ctx_->result_local.valid()) return {};
  const HirExprId allocation = make_para_for_new_array(length, span);
  return unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{para_for_ctx_->result_local, {}}, allocation});
}

std::vector<HirStmtId> HirBuilder::para_for_length_setup(
    std::uint64_t constant_length, bool has_constant_length, LocalId length_local,
    HirExprId stride, bool has_step, Span span, HirExprId& out_length,
    LocalId& out_stride_local) {
  out_stride_local = LocalId{};
  const TypeId isize = types_.isize_type();
  const auto integer = [&](std::uint64_t value) {
    return unit_.add_expr(isize, span, hir::HirIntLiteral{value});
  };
  const auto read = [&](LocalId local) {
    return unit_.add_expr(isize, span, hir::HirPlaceRead{hir::HirPlace{local, {}}});
  };
  const auto make_length = [&]() {
    return has_constant_length ? integer(constant_length) : read(length_local);
  };
  std::vector<HirStmtId> setup;
  if (!has_step) {
    out_length = make_length();
    return setup;
  }
  const LocalId stride_local = add_local(
      interner_.intern("$para_stride" + std::to_string(match_counter_++)),
      isize, false, false, span, false);
  const LocalId count_local = add_local(
      interner_.intern("$para_count" + std::to_string(match_counter_++)),
      isize, false, false, span, false);
  setup.push_back(unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{stride_local, {}}, stride}));
  out_stride_local = stride_local;
  setup.push_back(unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{count_local, {}}, integer(0)}));
  const TypeId bool_type = types_.bool_type();
  const HirExprId positive = unit_.add_expr(
      bool_type, span, hir::HirBinary{BinaryOp::Greater, make_length(), integer(0)});
  const HirExprId stride_positive = unit_.add_expr(
      bool_type, span,
      hir::HirBinary{BinaryOp::Greater, read(stride_local), integer(0)});
  const HirExprId guarded = unit_.add_expr(
      bool_type, span,
      hir::HirBinary{BinaryOp::LogicalAnd, positive, stride_positive});
  const HirExprId one_less = unit_.add_expr(
      isize, span, hir::HirBinary{BinaryOp::Subtract, make_length(), integer(1)});
  const HirExprId quotient = unit_.add_expr(
      isize, span,
      hir::HirBinary{BinaryOp::Divide, one_less, read(stride_local)});
  const HirExprId count = unit_.add_expr(
      isize, span, hir::HirBinary{BinaryOp::Add, quotient, integer(1)});
  const HirStmtId compute = unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{count_local, {}}, count});
  setup.push_back(unit_.add_stmt(span, hir::HirIf{guarded, compute, HirStmtId{}}));
  out_length = read(count_local);
  return setup;
}

HirExprId HirBuilder::build_parallel_para_for_expression(const ast::ForInStmt& loop,
                                                         TypeId expected, Span span) {
  if (loop.by_reference) {
    error(span, DiagId::SemaUnsupported,
          "'para for' does not support ref bindings; use a value or 'move' binding");
    return make_error(span);
  }
  const bool body_diverges =
      (loop.body != nullptr && ast_block_diverges(*loop.body, false)) ||
      (loop.para_value != nullptr && ast_expr_diverges(*loop.para_value));
  if (loop.para_value == nullptr && !body_diverges) {
    error(span, DiagId::SemaParaForResult,
          "'para for' expression body must produce a value");
    return make_error(span);
  }
  if (single_threaded_) {
    error(span, DiagId::SemaUnsupported,
          "'para for' is not available in single-threaded builds");
  }
  if (lock_depth_ > 0) {
    error(span, DiagId::SemaUnsupported,
          "'para for' is not allowed inside 'lock'");
  }
  TypeId expected_element{};
  if (types_.valid(expected) && !types_.is_error(expected)) {
    const TypeId base = types_.unqualified(expected);
    if (types_.is_dynamic_array(base)) expected_element = types_.info(base).element;
  }
  if (body_diverges &&
      (!expected_element.valid() || types_.is_void(expected_element) ||
       types_.is_error(expected_element))) {
    error(span, DiagId::SemaTypeMismatch,
          "cannot infer the element type of a diverging 'para for' expression");
    return make_error(span);
  }
  const bool parallel = parallel_para_enabled();
  LocalId list;
  if (parallel) {
    list = add_local(
        interner_.intern("$para_for_list" + std::to_string(match_counter_++)),
        types_.pointer_to(types_.byte_type()), false, false, span, false);
  }
  auto saved_context = std::move(para_for_ctx_);
  ParaForContext context;
  context.list = list;
  context.loop = &loop;
  context.value_form = true;
  context.parallel = parallel;
  context.expected_element = expected_element;
  para_for_ctx_ = std::move(context);
  const HirStmtId loop_stmt = build_for_in(loop);
  ParaForContext finished;
  if (para_for_ctx_.has_value()) finished = std::move(*para_for_ctx_);
  para_for_ctx_ = std::move(saved_context);
  if (!loop_stmt.valid() || !finished.result_local.valid()) return make_error(span);
  const bool uses_task_list = finished.parallel;
  hir::HirBlock wrapper;
  if (uses_task_list) {
    wrapper.stmts.push_back(unit_.add_stmt(span, hir::HirTaskListCreate{list}));
  }
  wrapper.stmts.push_back(loop_stmt);
  if (uses_task_list) {
    wrapper.stmts.push_back(unit_.add_stmt(span, hir::HirTaskListJoin{list}));
  }
  pending_stmts_.push_back(unit_.add_stmt(span, std::move(wrapper)));
  const HirExprId value = unit_.add_expr(
      finished.result_type, span,
      hir::HirPlaceRead{hir::HirPlace{finished.result_local, {}}});
  const HirExprId result = coerce(value, expected, span);
  if (result.valid()) parallel_exprs_.insert(result.value());
  return result;
}


void HirBuilder::build_para_for_body(const ast::ForInStmt& for_in, LocalId value_local,
                                     LocalId index_local, Span span,
                                     hir::HirBlock& body_block) {
  if (!para_for_ctx_.has_value()) return;
  ParaForContext& context = *para_for_ctx_;
  if (!context.lifted.has_value()) {
    std::vector<ParaExtraCapture> extras;
    const hir::HirLocal& value_info = current_->locals[value_local.value()];
    extras.push_back(ParaExtraCapture{for_in.value_name, value_info.type,
                                      value_info.is_const, value_info.is_ref});
    if (index_local.valid()) {
      const hir::HirLocal& index_info = current_->locals[index_local.value()];
      extras.push_back(ParaExtraCapture{for_in.index_name, index_info.type,
                                        index_info.is_const, index_info.is_ref});
    }
    if (context.value_form) {
      const bool body_diverges =
          (for_in.body != nullptr && ast_block_diverges(*for_in.body, false)) ||
          (for_in.para_value != nullptr && ast_expr_diverges(*for_in.para_value));
      if (for_in.para_value == nullptr && !body_diverges) {
        error(span, DiagId::SemaParaForResult,
              "'para for' expression body must produce a value");
        return;
      }
      if (body_diverges &&
          (!context.expected_element.valid() ||
           types_.is_void(context.expected_element) ||
           types_.is_error(context.expected_element))) {
        error(span, DiagId::SemaTypeMismatch,
              "cannot infer the element type of a diverging 'para for' expression");
        return;
      }
      context.lifted = lift_para_section(for_in.body, for_in.para_value,
                                         context.expected_element, span, extras, true,
                                         context.parallel, body_diverges);
      if (!context.lifted.has_value()) return;
      const TypeId element = context.lifted->result_type;
      if (types_.is_void(element) || types_.is_error(element)) {
        if (!types_.is_error(element)) {
          error(span, DiagId::SemaParaForResult,
                "'para for' expression body must produce a value");
        }
        return;
      }
      context.element_type = element;
      context.result_type = types_.dynamic_array_of(element);
      context.result_local = add_local(
          interner_.intern("$para_for_result" + std::to_string(match_counter_++)),
          context.result_type, false, false, span, false);
      pending_stmts_.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{context.result_local,
                                  zero_expr(context.result_type, span)}));
      context.position_local = add_local(
          interner_.intern("$para_for_pos" + std::to_string(match_counter_++)),
          types_.isize_type(), false, false, span, false);
      pending_stmts_.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{context.position_local,
                                  zero_expr(types_.isize_type(), span)}));
      if (context.append_result) {
        const TypeId isize = types_.isize_type();
        const HirExprId empty_length = unit_.add_expr(
            isize, span, hir::HirIntLiteral{0});
        const HirExprId empty_array = make_para_for_new_array(empty_length, span);
        pending_stmts_.push_back(unit_.add_stmt(
            span, hir::HirAssign{hir::HirPlace{context.result_local, {}}, empty_array}));
      }
    } else {
      context.lifted = lift_para_section(for_in.body, nullptr, TypeId{}, span, extras,
                                         false, context.parallel);
      if (!context.lifted.has_value()) return;
    }
  }
  const ParaLiftedSection& section = *context.lifted;
  ParaCaptureList captures;
  captures.values.reserve(section.capture_sources.size() + 1);
  captures.moves.reserve(section.capture_sources.size() + 1);
  captures.hooks.reserve(section.capture_sources.size() + 1);
  for (const ParaCaptureSource& source : section.capture_sources) {
    LocalId local = source.outer;
    if (source.kind == ParaCaptureSource::Kind::LoopValue) {
      local = value_local;
    } else if (source.kind == ParaCaptureSource::Kind::LoopIndex) {
      if (!index_local.valid()) {
        error(span, DiagId::SemaUnsupported,
              "'para for' body uses an index binding that is not declared");
        return;
      }
      local = index_local;
    }
    if (active_captures_ != nullptr && local.value() < capture_boundary_) {
      active_captures_->insert(local.value());
    }
    if (source.kind == ParaCaptureSource::Kind::Outer) {
      const TypeId type = current_->locals[local.value()].type;
      std::unordered_set<std::uint32_t> copy_seen;
      if (!type_copyable(type, copy_seen)) {
        error(span, DiagId::SemaUnsupported,
              "'para for' cannot capture non-copyable outer value '" +
                  std::string(interner_.view(current_->locals[local.value()].name)) +
                  "' (captured once per element)");
        captures.values.push_back(unit_.add_expr(
            type, span, hir::HirPlaceRead{hir::HirPlace{local, {}}}));
        captures.moves.push_back(false);
        captures.hooks.push_back(FuncId{});
        continue;
      }
    }
    append_para_capture(captures, local, span);
  }
  LocalId item_local;
  if (context.value_form) {
    if (!context.result_local.valid()) return;
    if (context.append_result) {
      item_local = add_local(
          interner_.intern("$para_for_item" + std::to_string(match_counter_++)),
          context.element_type, false, false, span, false);
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{item_local, zero_expr(context.element_type, span)}));
      captures.values.push_back(unit_.add_expr(
          types_.pointer_to(context.element_type), span,
          hir::HirAddressOf{hir::HirPlace{item_local, {}}}));
      captures.moves.push_back(false);
      captures.hooks.push_back(FuncId{});
    } else {
      const TypeId isize = types_.isize_type();
      const HirExprId position = unit_.add_expr(
          isize, span, hir::HirPlaceRead{hir::HirPlace{context.position_local, {}}});
      const hir::HirPlace element_place{
          context.result_local,
          {hir::HirProjection{hir::HirProjection::Kind::Index, position, 0}}};
      captures.values.push_back(unit_.add_expr(
          types_.pointer_to(context.element_type), span, hir::HirAddressOf{element_place}));
      captures.moves.push_back(false);
      captures.hooks.push_back(FuncId{});
    }
  }
  const TypeId delegate_type =
      types_.delegate_type({}, types_.void_type(), false, false);
  const LocalId delegate = add_local(
      interner_.intern("$para_for_delegate" + std::to_string(match_counter_++)),
      delegate_type, false, false, span, false);
  hir::HirMakeCapturingDelegate make{section.function, section.env_type,
                                     std::move(captures.values), false};
  make.capture_moves = std::move(captures.moves);
  make.capture_hooks = std::move(captures.hooks);
  const HirExprId make_expr = unit_.add_expr(delegate_type, span, std::move(make));
  body_block.stmts.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{delegate, make_expr}));
  if (!context.value_form || context.parallel) {
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirTaskListSpawn{context.list, delegate, LocalId{}}));
  } else {
    const HirExprId callee = unit_.add_expr(
        delegate_type, span, hir::HirPlaceRead{hir::HirPlace{delegate, {}}});
    const HirExprId call = unit_.add_expr(
        types_.void_type(), span, hir::HirIndirectCall{callee, {}});
    body_block.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
    if (context.append_result) {
      const TypeId isize = types_.isize_type();
      const TypeId element = context.element_type;
      const TypeId array_type = context.result_type;
      const auto read_position = [&]() {
        return unit_.add_expr(
            isize, span, hir::HirPlaceRead{hir::HirPlace{context.position_local, {}}});
      };
      const auto read_isize = [&](LocalId local) {
        return unit_.add_expr(
            isize, span, hir::HirPlaceRead{hir::HirPlace{local, {}}});
      };
      const auto isize_literal = [&](std::uint64_t value) {
        return unit_.add_expr(isize, span, hir::HirIntLiteral{value});
      };
      const LocalId grown = add_local(
          interner_.intern("$para_for_grown" + std::to_string(match_counter_++)),
          array_type, false, false, span, false);
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{grown, zero_expr(array_type, span)}));
      const HirExprId new_length = unit_.add_expr(
          isize, span,
          hir::HirBinary{BinaryOp::Add, read_position(), isize_literal(1)});
      const HirExprId grown_value = make_para_for_new_array(new_length, span);
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{grown, {}}, grown_value}));
      // Move existing elements into the new array, then append this iteration's value.
      const LocalId copy_index = add_local(
          interner_.intern("$para_for_copy" + std::to_string(match_counter_++)),
          isize, false, false, span, false);
      const HirStmtId copy_init = unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{copy_index, {}}, isize_literal(0)});
      const HirExprId copy_condition = unit_.add_expr(
          types_.bool_type(), span,
          hir::HirBinary{BinaryOp::Less, read_isize(copy_index), read_position()});
      const HirExprId copy_next = unit_.add_expr(
          isize, span,
          hir::HirBinary{BinaryOp::Add, read_isize(copy_index), isize_literal(1)});
      const HirStmtId copy_step = unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{copy_index, {}}, copy_next});
      const HirExprId destination_index = read_isize(copy_index);
      const HirExprId source_index = read_isize(copy_index);
      const hir::HirPlace copy_destination{
          grown, {hir::HirProjection{hir::HirProjection::Kind::Index,
                                     destination_index, 0}}};
      const hir::HirPlace copy_source{
          context.result_local, {hir::HirProjection{hir::HirProjection::Kind::Index,
                                                    source_index, 0}}};
      const HirExprId moved_element =
          unit_.add_expr(element, span, hir::HirMove{copy_source});
      hir::HirBlock copy_body;
      copy_body.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{copy_destination, moved_element}));
      const HirStmtId copy_body_stmt = unit_.add_stmt(span, std::move(copy_body));
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirFor{copy_init, copy_condition, copy_step, copy_body_stmt}));
      const HirExprId append_index = read_position();
      const hir::HirPlace append_place{
          grown, {hir::HirProjection{hir::HirProjection::Kind::Index, append_index, 0}}};
      const HirExprId appended =
          unit_.add_expr(element, span, hir::HirMove{hir::HirPlace{item_local, {}}});
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{append_place, appended}));
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirRelease{hir::HirPlace{context.result_local, {}}}));
      const HirExprId moved_array = unit_.add_expr(
          array_type, span, hir::HirMove{hir::HirPlace{grown, {}}});
      body_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{context.result_local, {}}, moved_array}));
    }
  }
  if (context.value_form) {
    const TypeId isize = types_.isize_type();
    const HirExprId current_position = unit_.add_expr(
        isize, span, hir::HirPlaceRead{hir::HirPlace{context.position_local, {}}});
    const HirExprId next_position = unit_.add_expr(
        isize, span,
        hir::HirBinary{BinaryOp::Add, current_position,
                       unit_.add_expr(isize, span, hir::HirIntLiteral{1})});
    body_block.stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{context.position_local, {}}, next_position}));
  }
}

}  // namespace muc
