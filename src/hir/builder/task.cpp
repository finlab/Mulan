// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      std.task / std.thread spawn wrappers, builtins, and callable validation
// not:       the std.task / std.thread library bodies or runtime scheduler
// pass:      sema → hir
// concept:   task and thread entry lowering

#include "hir/hir_builder.hpp"

#include "base/string_interner.hpp"
#include "hir/builder/detail.hpp"

#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace muc {

using namespace hir_detail;

namespace {

bool task_call_has_value_arguments(const ast::CallExpr& call) {
  for (const ast::Expr* value : call.value_args) {
    if (value != nullptr) return true;
  }
  return false;
}

}  // namespace

HirBuilder::TaskWrapper HirBuilder::lift_task_wrapper(TypeId delegate_type,
                                                     TypeId result_type, bool has_result,
                                                     Span span) {
  // Snapshot the enclosing function builder: the wrapper is a separate HIR function.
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
  auto* const saved_active_captures = active_captures_;
  const std::size_t saved_capture_boundary = capture_boundary_;
  const bool saved_captured_this = captured_this_;
  auto saved_para_for = std::move(para_for_ctx_);
  para_for_ctx_.reset();

  const std::uint64_t entry_index = match_counter_++;
  std::vector<StructFieldSpec> fields;
  fields.push_back({"$rc", types_.long_type(), false});
  fields.push_back({"$drop", types_.pointer_to(types_.byte_type()), false});
  fields.push_back({"$body", delegate_type, false});
  TypeId result_ptr_type{};
  if (has_result) {
    result_ptr_type = types_.pointer_to(result_type);
    fields.push_back({"$result", result_ptr_type, false});
  }
  const std::string env_name = "_mulan_task_env_" + std::to_string(entry_index);
  const TypeId env_type = types_.struct_type(env_name, env_name + " env", fields);

  hir::HirFunction lifted;
  lifted.name = interner_.intern("_mulan_task_entry_" + std::to_string(entry_index));
  lifted.return_type = types_.void_type();
  lifted.is_unsafe = false;
  const LocalId env_param{0};
  lifted.locals.push_back({interner_.intern("$env"), types_.pointer_to(env_type), true,
                           false, span, false});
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
  para_section_depth_ = 0;
  para_loop_floors_.clear();
  lock_depth_ = 0;
  active_local_borrows_.clear();
  local_ref_roots_.clear();
  resolve_place_depth_ = 0;
  exhaustive_try_depth_ = 0;
  catch_depth_ = 0;
  catch_scopes_.clear();
  allow_moved_place_ = false;
  active_captures_ = nullptr;
  captured_this_ = false;
  current_func_id_ = id;
  current_ = &unit_.function(id);
  current_this_ = LocalId{};
  current_method_owner_ = TypeId{};
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  current_is_lambda_ = false;
  current_receiver_by_value_ = false;
  initialized_locals_.insert(env_param.value());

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

  std::vector<HirStmtId> prologue;
  LocalId result_local{};
  if (has_result) {
    result_local = add_local(interner_.intern("$result"), result_ptr_type, false, false,
                             span, false);
    prologue.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{result_local, env_field_read(3, result_ptr_type)}));
  }

  std::vector<HirStmtId> body_stmts;
  const HirExprId callee = env_field_read(2, delegate_type);
  const TypeId call_type = types_.info(delegate_type).element;
  const HirExprId call =
      unit_.add_expr(call_type, span, hir::HirIndirectCall{callee, {}});
  if (!has_result) {
    body_stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
  } else {
    const hir::HirPlace destination{
        result_local,
        {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0}}};
    const TypeId result_base = types_.unqualified(result_type);
    std::optional<FuncId> result_hook;
    if (types_.is_struct(result_base) || types_.is_variant(result_base) ||
        types_.kind(result_base) == TypeKind::Array) {
      result_hook = hook_for(result_base, true, false);
      if (!result_hook.has_value()) {
        result_hook = hook_for(result_base, false, false);
      }
    }
    body_stmts.push_back(
        unit_.add_stmt(span, hir::HirZeroPlace{destination, result_type}));
    if (result_hook.has_value()) {
      const HirExprId slot = unit_.add_expr(
          types_.pointer_to(result_base), span, hir::HirAddressOf{destination});
      const std::size_t pending_before = pending_stmts_.size();
      const HirExprId argument = ref_argument(call, *result_hook, span);
      std::vector<HirStmtId> materialized(
          pending_stmts_.begin() + static_cast<std::ptrdiff_t>(pending_before),
          pending_stmts_.end());
      pending_stmts_.resize(pending_before);
      for (HirStmtId materialized_stmt : materialized) {
        body_stmts.push_back(materialized_stmt);
      }
      const HirExprId hook_call = unit_.add_expr(
          types_.void_type(), span, hir::HirCall{*result_hook, {slot, argument}});
      note_call_arguments(*result_hook, 0, {slot, argument}, span);
      body_stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{hook_call}));
    } else {
      body_stmts.push_back(
          unit_.add_stmt(span, hir::HirAssign{destination, call}));
    }
  }
  const HirStmtId body_block =
      unit_.add_stmt(span, hir::HirBlock{std::move(body_stmts)});
  HirStmtId wrapped = body_block;
  if (comptime_build_ != nullptr &&
      comptime_build_->exception_mode != ExceptionMode::None) {
    std::vector<hir::HirCatch> catches;
    const auto make_catch = [&](TypeId interface_type) {
      const TypeId dynamic_type = types_.dynamic_interface_type(interface_type);
      const LocalId binding = add_local(
          interner_.intern("$task_exc_" + std::to_string(match_counter_++)),
          dynamic_type, false, false, span, false);
      const LocalId exception_value = add_local(
          interner_.intern("$task_exc_value_" + std::to_string(match_counter_++)),
          types_.pointer_to(types_.byte_type()), false, false, span, false);
      const LocalId exception_tag = add_local(
          interner_.intern("$task_exc_tag_" + std::to_string(match_counter_++)),
          types_.ulong_type(), false, false, span, false);
      const HirStmtId capture =
          unit_.add_stmt(span, hir::HirTaskBoundaryCapture{binding});
      return hir::HirCatch{interface_type, binding, capture, true, exception_value,
                           exception_tag};
    };
    catches.push_back(make_catch(types_.exception_interface_type()));
    wrapped = unit_.add_stmt(span, hir::HirTry{body_block, std::move(catches)});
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
  return TaskWrapper{id, env_type};
}

HirExprId HirBuilder::build_builtin_task_group_spawn(const ast::CallExpr& call, Span span) {
  if (single_threaded_) {
    error(span, DiagId::SemaUnsupported,
          "'std.task' is not available in single-threaded builds");
    return make_error(span);
  }
  if (call.args.size() != 2 || task_call_has_value_arguments(call)) {
    error(span, DiagId::SemaArgumentCount,
          "'__task_group_spawn' expects (byte* list, delegate body)");
    return make_error(span);
  }
  for (InternedString name : call.arg_names) {
    if (name.valid()) {
      error(span, DiagId::SemaUnsupported,
            "'__task_group_spawn' does not take named arguments");
      return make_error(span);
    }
  }
  if (!call.type_args.empty()) {
    error(span, DiagId::SemaTypeMismatch, "'__task_group_spawn' is not generic");
    return make_error(span);
  }
  const TypeId byte_pointer = types_.pointer_to(types_.byte_type());
  const HirExprId list_value = build_expr(*call.args[0], byte_pointer);
  if (!list_value.valid() || types_.is_error(unit_.expr(list_value).type)) {
    return make_error(span);
  }
  if (types_.unqualified(unit_.expr(list_value).type) != byte_pointer) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch,
          "'__task_group_spawn' requires a 'byte*' task list handle");
    return make_error(span);
  }
  const TypeId delegate_type =
      types_.delegate_type({}, types_.void_type(), false, false);
  const HirExprId body_value = build_expr(*call.args[1], delegate_type);
  if (!body_value.valid() || types_.is_error(unit_.expr(body_value).type)) {
    return make_error(span);
  }
  const TypeId actual_body = types_.unqualified(unit_.expr(body_value).type);
  if (!types_.is_delegate(actual_body)) {
    error(call.args[1]->span, DiagId::SemaTypeMismatch,
          "'__task_group_spawn' requires a '() => void' delegate");
    return make_error(span);
  }

  const LocalId list_local =
      add_local(interner_.intern("$task_list_" + std::to_string(match_counter_++)),
                byte_pointer, false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{list_local, list_value}));
  const LocalId body_local =
      add_local(interner_.intern("$task_body_" + std::to_string(match_counter_++)),
                delegate_type, false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{body_local, body_value}));

  const TaskWrapper wrapper = lift_task_wrapper(delegate_type, TypeId{}, false, span);
  const HirExprId body_read = unit_.add_expr(
      delegate_type, span, hir::HirPlaceRead{hir::HirPlace{body_local, {}}});
  const LocalId entry_local =
      add_local(interner_.intern("$task_entry_" + std::to_string(match_counter_++)),
                delegate_type, false, false, span, false);
  hir::HirMakeCapturingDelegate make{wrapper.function, wrapper.env_type,
                                     {body_read}, false};
  make.capture_moves = {false};
  make.capture_hooks = {FuncId{}};
  const HirExprId make_expr =
      unit_.add_expr(delegate_type, span, std::move(make));
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{entry_local, make_expr}));
  const LocalId result_local = add_local(
      interner_.intern("$task_group_spawned_" + std::to_string(match_counter_++)),
      types_.bool_type(), false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(
      span, hir::HirLocalDecl{result_local, zero_expr(types_.bool_type(), span)}));
  pending_stmts_.push_back(unit_.add_stmt(
      span, hir::HirTaskListSpawn{list_local, entry_local, result_local}));
  return unit_.add_expr(types_.bool_type(), span,
                        hir::HirPlaceRead{hir::HirPlace{result_local, {}}});
}

HirExprId HirBuilder::build_builtin_thread_spawn_raw(const ast::CallExpr& call, Span span) {
  if (single_threaded_) {
    error(span, DiagId::SemaUnsupported,
          "'std.thread' is not available in single-threaded builds");
    return make_error(span);
  }
  if (call.args.size() != 2 || task_call_has_value_arguments(call)) {
    error(span, DiagId::SemaArgumentCount,
          "'__thread_spawn_raw' expects (delegate body, T* result)");
    return make_error(span);
  }
  for (InternedString name : call.arg_names) {
    if (name.valid()) {
      error(span, DiagId::SemaUnsupported,
            "'__thread_spawn_raw' does not take named arguments");
      return make_error(span);
    }
  }
  TypeId result_type{};
  if (!call.type_args.empty()) {
    if (call.type_args.size() != 1 || call.type_args[0] == nullptr) {
      error(span, DiagId::SemaArgumentCount,
            "'__thread_spawn_raw' takes exactly one type argument");
      return make_error(span);
    }
    result_type = lower_type(*call.type_args[0]);
  }
  if (!types_.valid(result_type) || types_.is_error(result_type)) {
    error(span, DiagId::SemaTypeMismatch, "'__thread_spawn_raw' requires a result type");
    return make_error(span);
  }
  if (types_.is_void(result_type) || types_.is_elements(result_type)) {
    error(span, DiagId::SemaUnsupported,
          "'__thread_spawn_raw' requires a non-void result type");
    return make_error(span);
  }
  const TypeId pointer_type = types_.pointer_to(result_type);
  const TypeId delegate_type =
      types_.delegate_type({}, result_type, false, false);
  const HirExprId body_value = build_expr(*call.args[0], delegate_type);
  if (!body_value.valid() || types_.is_error(unit_.expr(body_value).type)) {
    return make_error(span);
  }
  if (!types_.is_delegate(types_.unqualified(unit_.expr(body_value).type))) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch,
          "'__thread_spawn_raw' requires a delegate returning T");
    return make_error(span);
  }
  const HirExprId result_value = build_expr(*call.args[1], pointer_type);
  if (!result_value.valid() || types_.is_error(unit_.expr(result_value).type)) {
    return make_error(span);
  }
  if (types_.unqualified(unit_.expr(result_value).type) != pointer_type) {
    error(call.args[1]->span, DiagId::SemaTypeMismatch,
          "'__thread_spawn_raw' result slot type mismatch");
    return make_error(span);
  }

  const LocalId body_local =
      add_local(interner_.intern("$thread_body_" + std::to_string(match_counter_++)),
                delegate_type, false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{body_local, body_value}));
  const LocalId result_local =
      add_local(interner_.intern("$thread_result_" + std::to_string(match_counter_++)),
                pointer_type, false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{result_local, result_value}));

  const TaskWrapper wrapper = lift_task_wrapper(delegate_type, result_type, true, span);
  const HirExprId body_read = unit_.add_expr(
      delegate_type, span, hir::HirPlaceRead{hir::HirPlace{body_local, {}}});
  const HirExprId result_read = unit_.add_expr(
      pointer_type, span, hir::HirPlaceRead{hir::HirPlace{result_local, {}}});
  const LocalId entry_local =
      add_local(interner_.intern("$thread_entry_" + std::to_string(match_counter_++)),
                delegate_type, false, false, span, false);
  hir::HirMakeCapturingDelegate make{wrapper.function, wrapper.env_type,
                                     {body_read, result_read}, false};
  make.capture_moves = {false, false};
  make.capture_hooks = {FuncId{}, FuncId{}};
  const HirExprId make_expr =
      unit_.add_expr(delegate_type, span, std::move(make));
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{entry_local, make_expr}));

  const TypeId handle_type = types_.pointer_to(types_.byte_type());
  const LocalId handle_local =
      add_local(interner_.intern("$thread_handle_" + std::to_string(match_counter_++)),
                handle_type, false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(
      span, hir::HirLocalDecl{handle_local, zero_expr(handle_type, span)}));
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirThreadSpawn{entry_local, handle_local}));
  return unit_.add_expr(handle_type, span,
                        hir::HirPlaceRead{hir::HirPlace{handle_local, {}}});
}

HirExprId HirBuilder::build_builtin_fiber_spawn_raw(const ast::CallExpr& call, Span span) {
  if (single_threaded_) {
    error(span, DiagId::SemaUnsupported,
          "'std.fiber' is not available in single-threaded builds");
    return make_error(span);
  }
  if (call.args.size() != 3 || task_call_has_value_arguments(call)) {
    error(span, DiagId::SemaArgumentCount,
          "'__fiber_spawn_raw' expects (delegate body, T* result, isize stack_bytes)");
    return make_error(span);
  }
  for (InternedString name : call.arg_names) {
    if (name.valid()) {
      error(span, DiagId::SemaUnsupported,
            "'__fiber_spawn_raw' does not take named arguments");
      return make_error(span);
    }
  }
  TypeId result_type{};
  if (!call.type_args.empty()) {
    if (call.type_args.size() != 1 || call.type_args[0] == nullptr) {
      error(span, DiagId::SemaArgumentCount,
            "'__fiber_spawn_raw' takes exactly one type argument");
      return make_error(span);
    }
    result_type = lower_type(*call.type_args[0]);
  }
  if (!types_.valid(result_type) || types_.is_error(result_type)) {
    error(span, DiagId::SemaTypeMismatch, "'__fiber_spawn_raw' requires a result type");
    return make_error(span);
  }
  if (types_.is_void(result_type) || types_.is_elements(result_type)) {
    error(span, DiagId::SemaUnsupported,
          "'__fiber_spawn_raw' requires a non-void result type");
    return make_error(span);
  }
  const TypeId pointer_type = types_.pointer_to(result_type);
  const TypeId delegate_type = types_.delegate_type({}, result_type, false, false);
  const HirExprId body_value = build_expr(*call.args[0], delegate_type);
  if (!body_value.valid() || types_.is_error(unit_.expr(body_value).type)) {
    return make_error(span);
  }
  if (!types_.is_delegate(types_.unqualified(unit_.expr(body_value).type))) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch,
          "'__fiber_spawn_raw' requires a delegate returning T");
    return make_error(span);
  }
  const HirExprId result_value = build_expr(*call.args[1], pointer_type);
  if (!result_value.valid() || types_.is_error(unit_.expr(result_value).type)) {
    return make_error(span);
  }
  if (types_.unqualified(unit_.expr(result_value).type) != pointer_type) {
    error(call.args[1]->span, DiagId::SemaTypeMismatch,
          "'__fiber_spawn_raw' result slot type mismatch");
    return make_error(span);
  }
  const TypeId isize_type = types_.isize_type();
  const HirExprId stack_value = build_expr(*call.args[2], isize_type);
  if (!stack_value.valid() || types_.is_error(unit_.expr(stack_value).type)) {
    return make_error(span);
  }
  if (types_.unqualified(unit_.expr(stack_value).type) != isize_type) {
    error(call.args[2]->span, DiagId::SemaTypeMismatch,
          "'__fiber_spawn_raw' stack size must be isize");
    return make_error(span);
  }

  const LocalId body_local =
      add_local(interner_.intern("$fiber_body_" + std::to_string(match_counter_++)),
                delegate_type, false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{body_local, body_value}));
  const LocalId result_local =
      add_local(interner_.intern("$fiber_result_" + std::to_string(match_counter_++)),
                pointer_type, false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{result_local, result_value}));
  const LocalId stack_local =
      add_local(interner_.intern("$fiber_stack_" + std::to_string(match_counter_++)),
                isize_type, false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{stack_local, stack_value}));

  const TaskWrapper wrapper = lift_task_wrapper(delegate_type, result_type, true, span);
  const HirExprId body_read = unit_.add_expr(
      delegate_type, span, hir::HirPlaceRead{hir::HirPlace{body_local, {}}});
  const HirExprId result_read = unit_.add_expr(
      pointer_type, span, hir::HirPlaceRead{hir::HirPlace{result_local, {}}});
  const LocalId entry_local =
      add_local(interner_.intern("$fiber_entry_" + std::to_string(match_counter_++)),
                delegate_type, false, false, span, false);
  hir::HirMakeCapturingDelegate make{wrapper.function, wrapper.env_type,
                                     {body_read, result_read}, false};
  make.capture_moves = {false, false};
  make.capture_hooks = {FuncId{}, FuncId{}};
  const HirExprId make_expr =
      unit_.add_expr(delegate_type, span, std::move(make));
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{entry_local, make_expr}));

  const TypeId handle_type = types_.pointer_to(types_.byte_type());
  const LocalId handle_local =
      add_local(interner_.intern("$fiber_handle_" + std::to_string(match_counter_++)),
                handle_type, false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(
      span, hir::HirLocalDecl{handle_local, zero_expr(handle_type, span)}));
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirTaskSpawn{entry_local, handle_local, stack_local}));
  return unit_.add_expr(handle_type, span,
                        hir::HirPlaceRead{hir::HirPlace{handle_local, {}}});
}

HirExprId HirBuilder::build_builtin_fiber_blocking_spawn_raw(const ast::CallExpr& call,
                                                               Span span) {
  if (single_threaded_) {
    error(span, DiagId::SemaUnsupported,
          "'std.fiber' is not available in single-threaded builds");
    return make_error(span);
  }
  if (call.args.size() != 2 || task_call_has_value_arguments(call)) {
    error(span, DiagId::SemaArgumentCount,
          "'__fiber_blocking_spawn_raw' expects (delegate body, T* result)");
    return make_error(span);
  }
  for (InternedString name : call.arg_names) {
    if (name.valid()) {
      error(span, DiagId::SemaUnsupported,
            "'__fiber_blocking_spawn_raw' does not take named arguments");
      return make_error(span);
    }
  }
  TypeId result_type{};
  if (!call.type_args.empty()) {
    if (call.type_args.size() != 1 || call.type_args[0] == nullptr) {
      error(span, DiagId::SemaArgumentCount,
            "'__fiber_blocking_spawn_raw' takes exactly one type argument");
      return make_error(span);
    }
    result_type = lower_type(*call.type_args[0]);
  }
  if (!types_.valid(result_type) || types_.is_error(result_type)) {
    error(span, DiagId::SemaTypeMismatch,
          "'__fiber_blocking_spawn_raw' requires a result type");
    return make_error(span);
  }
  if (types_.is_void(result_type) || types_.is_elements(result_type)) {
    error(span, DiagId::SemaUnsupported,
          "'__fiber_blocking_spawn_raw' requires a non-void result type");
    return make_error(span);
  }
  const TypeId pointer_type = types_.pointer_to(result_type);
  const TypeId delegate_type = types_.delegate_type({}, result_type, false, false);
  const HirExprId body_value = build_expr(*call.args[0], delegate_type);
  if (!body_value.valid() || types_.is_error(unit_.expr(body_value).type)) {
    return make_error(span);
  }
  if (!types_.is_delegate(types_.unqualified(unit_.expr(body_value).type))) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch,
          "'__fiber_blocking_spawn_raw' requires a delegate returning T");
    return make_error(span);
  }
  const HirExprId result_value = build_expr(*call.args[1], pointer_type);
  if (!result_value.valid() || types_.is_error(unit_.expr(result_value).type)) {
    return make_error(span);
  }
  if (types_.unqualified(unit_.expr(result_value).type) != pointer_type) {
    error(call.args[1]->span, DiagId::SemaTypeMismatch,
          "'__fiber_blocking_spawn_raw' result slot type mismatch");
    return make_error(span);
  }
  const LocalId body_local =
      add_local(interner_.intern("$blocking_body_" + std::to_string(match_counter_++)),
                delegate_type, false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{body_local, body_value}));
  const LocalId result_local =
      add_local(interner_.intern("$blocking_result_" + std::to_string(match_counter_++)),
                pointer_type, false, false, span, false);
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{result_local, result_value}));

  const TaskWrapper wrapper = lift_task_wrapper(delegate_type, result_type, true, span);
  const HirExprId body_read = unit_.add_expr(
      delegate_type, span, hir::HirPlaceRead{hir::HirPlace{body_local, {}}});
  const HirExprId result_read = unit_.add_expr(
      pointer_type, span, hir::HirPlaceRead{hir::HirPlace{result_local, {}}});
  const LocalId entry_local =
      add_local(interner_.intern("$blocking_entry_" + std::to_string(match_counter_++)),
                delegate_type, false, false, span, false);
  hir::HirMakeCapturingDelegate make{wrapper.function, wrapper.env_type,
                                     {body_read, result_read}, false};
  make.capture_moves = {false, false};
  make.capture_hooks = {FuncId{}, FuncId{}};
  const HirExprId make_expr = unit_.add_expr(delegate_type, span, std::move(make));
  pending_stmts_.push_back(
      unit_.add_stmt(span, hir::HirLocalDecl{entry_local, make_expr}));

  const TypeId handle_type = types_.pointer_to(types_.byte_type());
  const LocalId handle_local =
      add_local(interner_.intern("$blocking_handle_" + std::to_string(match_counter_++)),
                handle_type, false, false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(
      span, hir::HirLocalDecl{handle_local, zero_expr(handle_type, span)}));
  pending_stmts_.push_back(unit_.add_stmt(
      span, hir::HirThreadSpawn{entry_local, handle_local, true}));
  return unit_.add_expr(handle_type, span,
                        hir::HirPlaceRead{hir::HirPlace{handle_local, {}}});
}

bool HirBuilder::delegate_expr_sendable(HirExprId expression) const {
  if (!expression.valid()) return false;
  const hir::HirExpr& expr = unit_.expr(expression);
  if (std::holds_alternative<hir::HirFunctionValue>(expr.data) ||
      std::holds_alternative<hir::HirMakeDelegate>(expr.data)) {
    return true;
  }
  if (std::holds_alternative<hir::HirMakeCapturingDelegate>(expr.data)) {
    const auto found = safe_delegate_exprs_.find(expression.value());
    return found != safe_delegate_exprs_.end() && found->second;
  }
  if (const auto* convert = std::get_if<hir::HirConvert>(&expr.data)) {
    return delegate_expr_sendable(convert->value);
  }
  const auto local_key = [&](LocalId local) {
    return (static_cast<std::uint64_t>(current_func_id_.value()) << 32) |
           local.value();
  };
  if (const auto* read = std::get_if<hir::HirPlaceRead>(&expr.data)) {
    if (!read->place.projections.empty()) return false;
    const auto found = safe_delegate_locals_.find(local_key(read->place.local));
    return found != safe_delegate_locals_.end() && found->second;
  }
  if (const auto* move = std::get_if<hir::HirMove>(&expr.data)) {
    if (!move->place.projections.empty()) return false;
    const auto found = safe_delegate_locals_.find(local_key(move->place.local));
    return found != safe_delegate_locals_.end() && found->second;
  }
  return false;
}

void HirBuilder::note_delegate_local_init(LocalId local, HirExprId init) {
  if (!local.valid() || current_ == nullptr ||
      local.value() >= current_->locals.size()) {
    return;
  }
  if (!types_.is_delegate(types_.unqualified(current_->locals[local.value()].type))) {
    return;
  }
  const std::uint64_t key =
      (static_cast<std::uint64_t>(current_func_id_.value()) << 32) | local.value();
  safe_delegate_locals_[key] = delegate_expr_sendable(init);
}

bool HirBuilder::is_std_thread_spawn_generic(const GenericFuncDecl* declaration) const {
  if (declaration == nullptr || declaration->declaration == nullptr) return false;
  if (declaration->unit >= programs_.size() || programs_[declaration->unit] == nullptr) {
    return false;
  }
  const std::string& unit_name = programs_[declaration->unit]->unit_name;
  const std::string_view name = interner_.view(declaration->declaration->name);
  if (unit_name == "std.thread") return name == "spawn";
  // std.fiber.spawn / blocking / parallel_map place the body on tasks; their lambda
  // captures must satisfy the same sendable rule as para / FiberGroup / std.thread.
  // Internal std.fiber helpers forward a caller-provided delegate through spawn; that
  // forwarding call is trusted and the rule applies at the user's entry call.
  if (unit_name == "std.fiber") {
    if (current_unit_ == declaration->unit) return false;
    return name == "spawn" || name == "blocking" || name == "parallel_map";
  }
  return false;
}

void HirBuilder::validate_spawn_callable_capture(TypeId type, InternedString name,
                                                 bool is_ref, bool is_this, bool is_weak,
                                                 Span span) {
  const std::string label = std::string(interner_.view(name));
  if (is_ref) {
    error(span, DiagId::SemaUnsupported,
          "a task callable cannot capture a ref binding '" + label + "'");
    return;
  }
  if (is_this) {
    const TypeId base = types_.unqualified(type);
    if (!types_.is_shared_class(base)) {
      error(span, DiagId::ThreadCaptureNotSendable,
            "a task callable cannot capture 'this'");
      return;
    }
    const bool ok = types_.is_const(type) ? shared_class_const_shareable(base)
                                          : shared_class_shareable(base);
    if (!ok) {
      error(span, DiagId::ThreadCaptureNotSendable,
            "a task callable cannot capture a 'this' that is not shareable");
    }
    return;
  }
  if (is_weak) {
    error(span, DiagId::SemaUnsupported,
          "a task callable cannot use a weak capture '" + label + "'");
    return;
  }
  std::unordered_set<std::uint32_t> sendable_seen;
  if (!type_sendable(type, sendable_seen)) {
    std::string message = "task callable capture '" + label + "' must be sendable";
    const TypeId base = types_.unqualified(type);
    if (types_.is_shared_class(base)) {
      message = "task callable capture '" + label + "' is not " +
                (types_.is_const(type) ? std::string("const_shareable")
                                       : std::string("shareable")) +
                " (shared class '" + std::string(types_.name(base)) + "')";
    }
    const std::string type_label = type_name(base);
    if (type_label.size() >= 5 &&
        type_label.compare(type_label.size() - 5, 5, "Guard") == 0) {
      error(span, DiagId::SyncGuardEscape, message);
    } else {
      error(span, DiagId::ThreadCaptureNotSendable, message);
    }
    return;
  }
  std::unordered_set<std::uint32_t> copy_seen;
  const bool copyable = type_copyable(type, copy_seen);
  std::unordered_set<std::uint32_t> move_seen;
  const bool movable = type_movable(type, move_seen);
  if (!copyable && !movable) {
    error(span, DiagId::SemaUnsupported,
          "task callable capture '" + label + "' must be copyable or movable");
  }
}

}  // namespace muc
