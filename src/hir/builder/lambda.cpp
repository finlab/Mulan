// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      lambda lowering
// not:       expression dispatch and borrow-escape analysis
// pass:      sema → hir
// concept:   lambda lowering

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
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

HirExprId HirBuilder::build_lambda_expression(const ast::LambdaExpr& lambda,
                                            TypeId expected) {
  // A bare inference target bound to a concrete delegate/function type supplies the
  // lambda's expected parameter/return shape (for example a bare `None` body).
  expected = resolve_target_expected(expected);
  (void)validate_default_arguments(lambda.params, false, lambda.span);
  const std::string name = "_mulan_lambda_" + std::to_string(lambda_counter_++);
  struct CaptureInfo {
    InternedString name;
    LocalId local;
    TypeId type;
    bool is_ref = false;
    bool is_weak = false;
    bool is_this = false;
    bool struct_this = false;
    bool moving = false;
    EscapeOrigins origins;
  };
  std::vector<CaptureInfo> capture_infos;
  std::unordered_map<std::uint32_t, ast::CaptureMode> seen_captures;
  TypeId env_type{};
  if (!lambda.captures.empty()) {
    std::vector<StructFieldSpec> fields;
    fields.push_back({"$rc", types_.long_type(), false});
    fields.push_back({"$drop", types_.pointer_to(types_.byte_type()), false});
    for (const ast::LambdaCapture& capture : lambda.captures) {
      const bool is_ref = capture.mode == ast::CaptureMode::Ref;
      const bool is_weak = capture.mode == ast::CaptureMode::Weak;
      LocalId local_id{};
      InternedString capture_name = capture.name;
      if (capture.is_this) {
        if (!current_this_.valid()) {
          error(lambda.span, DiagId::SemaUnsupported,
                "'this' can only be captured inside a method");
          continue;
        }
        local_id = current_this_;
        capture_name = interner_.intern("$this");
      } else {
        const auto local = find_local(capture.name);
        if (!local.has_value()) {
          error(lambda.span, DiagId::SemaUnknownName,
                "captured variable '" +
                    std::string(interner_.view(capture.name)) +
                    "' is not in the enclosing scope");
          continue;
        }
        // A moved-from local cannot be captured (it is no longer a value).
        check_moved_place(hir::HirPlace{*local, {}}, lambda.span);
        const hir::HirLocal& captured_local = current_->locals[local->value()];
        if (!capture.is_this && captured_local.is_ref &&
            (!captured_local.capture_env_alias || is_ref || is_weak)) {
          error(lambda.span, DiagId::SemaUnsupported,
                "a ref binding cannot be captured by a lambda");
          continue;
        }
        local_id = *local;
      }
      const bool captures_alias = !capture.is_this &&
          current_->locals[local_id.value()].capture_env_alias;
      const TypeId stored_type = current_->locals[local_id.value()].type;
      const TypeId type = captures_alias && types_.is_pointer(stored_type)
                              ? types_.info(stored_type).element
                              : stored_type;
      // A capture list may name each outer variable once; duplicates and conflicting
      // modifiers are errors (06 S06.4.R03.10).
      if (const auto [previous, inserted] =
              seen_captures.emplace(local_id.value(), capture.mode);
          !inserted) {
        error(lambda.span, DiagId::SemaDuplicateName,
              previous->second == capture.mode
                  ? "duplicate capture of '" +
                        std::string(interner_.view(capture_name)) + "'"
                  : "conflicting capture modifiers for '" +
                        std::string(interner_.view(capture_name)) + "'");
        continue;
      }
      const bool struct_this = capture.is_this && types_.is_pointer(type);
      const TypeId capture_type =
          struct_this ? types_.info(type).element : type;
      if (types_.is_void(capture_type)) {
        error(lambda.span, DiagId::SemaUnsupported,
              "a void value cannot be captured by a lambda");
        continue;
      }
      if (types_.is_elements(capture_type)) {
        error(lambda.span, DiagId::SemaTypeMismatch,
              "'Elements<T>' is a borrowed view and cannot be captured by a lambda");
        continue;
      }
      if (!types_.is_error(capture_type) && type_contains_sync_guard(capture_type)) {
        error(lambda.span, DiagId::SyncGuardEscape,
              "a sync guard cannot be captured by a lambda");
        continue;
      }
      if (capture.is_this && !struct_this && !types_.is_class(capture_type)) {
        error(lambda.span, DiagId::SemaUnsupported,
              "only class or struct 'this' can be captured");
        continue;
      }
      if (is_weak && !types_.is_class(capture_type)) {
        error(lambda.span, DiagId::SemaTypeMismatch,
              "weak capture requires a class handle");
        continue;
      }
      if (is_weak && types_.is_shared_class(capture_type)) {
        // Shared class objects have no weak count (the header word is the gate slot), and
        // their drop path frees at strong == 0, so a weak reference would dangle.
        error(lambda.span, DiagId::SemaUnsupported,
              "weak captures of a shared class are not supported in 0.1");
        continue;
      }
      bool moving = false;
      if (!is_ref && !is_weak) {
        std::unordered_set<std::uint32_t> copy_seen;
        if (!type_copyable(capture_type, copy_seen)) {
          std::unordered_set<std::uint32_t> move_seen;
          const bool movable = type_movable(capture_type, move_seen);
          if (capture.is_this) {
            error(lambda.span, DiagId::SemaUnsupported,
                  "cannot capture a non-copyable value by value: '" +
                      std::string(interner_.view(capture_name)) + "'");
            continue;
          }
          if (!movable) {
            error(lambda.span, DiagId::SemaUnsupported,
                  "cannot capture a non-copyable, non-movable value by value: '" +
                      std::string(interner_.view(capture_name)) + "'");
            continue;
          }
          const hir::HirLocal& source_local = current_->locals[local_id.value()];
          if (source_local.is_const || types_.is_const(source_local.type) ||
              types_.is_const(capture_type)) {
            error(lambda.span, DiagId::SemaConstAssignment,
                  "cannot move a const value into a lambda capture: '" +
                      std::string(interner_.view(capture_name)) + "'");
            continue;
          }
          if (source_local.is_ref || source_local.capture_env_alias) {
            error(lambda.span, DiagId::SemaUnsupported,
                  "cannot move a referenced or previously captured value into a lambda "
                  "capture: '" +
                      std::string(interner_.view(capture_name)) + "'");
            continue;
          }
          check_local_borrow_move(hir::HirPlace{local_id, {}}, lambda.span);
          moving = true;
        }
      }
      const TypeId field_type =
          is_ref ? types_.pointer_to(capture_type)
                 : (is_weak ? types_.weak_to(capture_type) : capture_type);
      // Every ref capture stores an address; a by-value capture of a value that already
      // carries a borrow keeps carrying it. Weak captures own nothing.
      EscapeOrigins origins;
      if (is_ref && !struct_this) {
        origins.frame = true;
        const auto depth = local_block_depth_.find(local_id.value());
        origins.frame_depth = depth == local_block_depth_.end() ? 0 : depth->second;
      } else if (!is_weak) {
        if (const auto found = origins_.find(local_id.value());
            found != origins_.end()) {
          origins = found->second;
        }
      }
      capture_infos.push_back({capture_name, local_id, capture_type, is_ref, is_weak,
                               capture.is_this, struct_this, moving,
                               std::move(origins)});
      fields.push_back({std::string(interner_.view(capture_name)), field_type,
                        false, is_weak});
    }
    env_type = types_.struct_type("_mulan_lambda_env_" + name, name + " env",
                                  fields);
  }
  bool lambda_captures_sendable = true;
  for (const CaptureInfo& capture : capture_infos) {
    if (capture.is_ref || capture.is_weak) {
      lambda_captures_sendable = false;
      continue;
    }
    if (capture.is_this) {
      const TypeId base = types_.unqualified(capture.type);
      if (!types_.is_shared_class(base)) {
        lambda_captures_sendable = false;
        continue;
      }
      const bool ok = types_.is_const(capture.type)
                          ? shared_class_const_shareable(base)
                          : shared_class_shareable(base);
      if (!ok) lambda_captures_sendable = false;
      continue;
    }
    std::unordered_set<std::uint32_t> sendable_seen;
    if (!type_sendable(capture.type, sendable_seen)) lambda_captures_sendable = false;
  }
  const int saved_callable_depth = callable_sendable_depth_;
  if (spawn_callable_check_active()) {
    for (const CaptureInfo& capture : capture_infos) {
      validate_spawn_callable_capture(capture.type, capture.name, capture.is_ref,
                                      capture.is_this, capture.is_weak, lambda.span);
    }
  }
  // Nested lambdas inside the callable body are ordinary single-task lambdas; only the
  // spawn argument itself is subject to the sendable-capture rule. A nested spawn call
  // raises the depth again around its own argument.
  callable_sendable_depth_ = 0;
  TypeId return_hint = types_.error_type();
  if (expected.valid() && !types_.is_error(expected) &&
      (types_.is_delegate(expected) || types_.is_function_pointer(expected))) {
    return_hint = types_.info(expected).element;
  }
  hir::HirFunction lowered;
  lowered.name = interner_.intern(name);
  lowered.return_type = types_.error_type();
  // The body is built in the enclosing lexical context; a lambda written inside an
  // `unsafe` block keeps that authority in its lifted body.
  lowered.is_unsafe = unsafe_depth_ > 0;
  lowered.is_noexcept = lambda.is_noexcept;
  const LocalId env_local{0};
  if (!capture_infos.empty()) {
    lowered.locals.push_back({interner_.intern("$env"), types_.pointer_to(env_type),
                              true, false, lambda.span, false});
    lowered.params.push_back(env_local);
  }
  for (const ast::Param& param : lambda.params) {
    const TypeId type = param.type != nullptr ? lower_type(*param.type)
                                              : types_.error_type();
    if (!param.name.valid()) continue;
    check_shadowing_identifier(param.name, param.span, "a parameter");
    if (param.mode == ast::ParamMode::Move) {
      error(param.span, DiagId::SemaUnsupported,
            "move parameters are not supported on lambdas");
    }
    const bool by_ref = param.mode == ast::ParamMode::Ref ||
                        param.mode == ast::ParamMode::ConstRef;
    const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
    const hir::ParamMode stored_mode =
        by_ref ? param_mode(param.mode) : hir::ParamMode::Value;
    const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
    lowered.locals.push_back({param.name, local_type, true,
                              param_is_const(param.mode), param.span, by_ref,
                              stored_mode});
    lowered.params.push_back(local);
  }
  const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
  if (return_hint.valid() && !types_.is_error(return_hint)) {
    unit_.function(id).return_type = return_hint;
  }

  hir::HirFunction* saved_current = current_;
  const FuncId saved_func = current_func_id_;
  const LocalId saved_this = current_this_;
  const TypeId saved_owner = current_method_owner_;
  auto saved_scope = std::move(scope_);
  auto saved_pending = std::move(pending_stmts_);
  auto saved_origins = std::move(origins_);
  auto saved_moved = std::move(moved_places_);
  auto saved_initialized = std::move(initialized_locals_);
  const bool saved_flow = flow_terminated_;
  const bool saved_is_lambda = current_is_lambda_;
  const int saved_lock_depth = lock_depth_;
  auto saved_depths = std::move(local_control_depth_);
  auto saved_block_depths = std::move(local_block_depth_);
  const int saved_block_depth = block_depth_;
  const std::uint32_t saved_control_depth = control_depth_;
  const int saved_move_barrier = move_barrier_depth_;
  // A lambda body is a separate function: `break`/`continue`/`return` cannot target the
  // enclosing function's loops or a `para` section.
  std::unordered_set<InternedString> enclosing_names;
  enclosing_names.reserve(saved_scope.size());
  for (const auto& [name, local] : saved_scope) {
    (void)local;
    enclosing_names.insert(name);
  }
  lambda_enclosing_scopes_.push_back(std::move(enclosing_names));
  const int saved_loop_depth = loop_depth_;
  const int saved_para_depth = para_section_depth_;
  auto saved_para_floors = std::move(para_loop_floors_);
  scope_.clear();
  pending_stmts_.clear();
  origins_.clear();
  moved_places_.clear();
  auto saved_active_borrows = std::move(active_local_borrows_);
  auto saved_ref_roots = std::move(local_ref_roots_);
  const int saved_resolve_depth = resolve_place_depth_;
  active_local_borrows_.clear();
  local_ref_roots_.clear();
  resolve_place_depth_ = 0;
  local_control_depth_.clear();
  local_block_depth_.clear();
  block_depth_ = 0;
  control_depth_ = 0;
  move_barrier_depth_ = 0;
  loop_depth_ = 0;
  para_section_depth_ = 0;
  para_loop_floors_.clear();
  current_func_id_ = id;
  current_ = &unit_.function(id);
  current_this_ = LocalId{};
  current_method_owner_ = TypeId{};
  current_is_lambda_ = true;
  lock_depth_ = 0;
  initialized_locals_.clear();
  flow_terminated_ = false;
  for (LocalId param : unit_.function(id).params) {
    initialized_locals_.insert(param.value());
    const hir::HirLocal& local = unit_.function(id).locals[param.value()];
    scope_[local.name] = param;
  }
  seed_parameter_origins();

  std::vector<HirStmtId> prologue;
  for (std::size_t i = 0; i < capture_infos.size(); ++i) {
    const CaptureInfo& capture = capture_infos[i];
    const bool struct_this_copy =
        capture.is_this && capture.struct_this && !capture.is_ref;
    hir::HirPlace place{
        env_local,
        {hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0},
         hir::HirProjection{hir::HirProjection::Kind::Field, HirExprId{},
                            static_cast<std::uint32_t>(i + 2)}}};
    if (struct_this_copy) {
      // The environment holds the struct copy; `this` points directly at that field so
      // field mutations persist in the closure copy (the original struct is unchanged).
      const TypeId self_type = types_.pointer_to(capture.type);
      const LocalId self = add_local(interner_.intern("$self"), self_type, false, false,
                                     lambda.span, false);
      merge_origins(self, capture.origins);
      const HirExprId address =
          unit_.add_expr(self_type, lambda.span, hir::HirAddressOf{place});
      prologue.push_back(unit_.add_stmt(
          lambda.span, hir::HirAssign{hir::HirPlace{self, {}}, address}));
      current_this_ = self;
      current_method_owner_ = types_.unqualified(capture.type);
      continue;
    }
    // Ordinary by-value captures alias the environment field: mutating the captured name
    // updates the closure's own copy (persisting across calls) without writing the outer
    // variable. Weak and `[this]` captures keep their dedicated local bindings.
    const bool alias_env = !capture.is_ref && !capture.is_weak && !capture.is_this;
    const TypeId local_type =
        (capture.is_ref || alias_env) ? types_.pointer_to(capture.type)
        : capture.is_weak           ? types_.weak_to(capture.type)
                                    : capture.type;
    // A struct `[ref this]` already stores a pointer; it must not become a ref-to-pointer binding.
    const bool binding_is_ref =
        (capture.is_ref && !capture.struct_this) || alias_env;
    const LocalId copy = add_local(capture.name, local_type, false, false,
                                   lambda.span, binding_is_ref);
    merge_origins(copy, capture.origins);
    if (alias_env) {
      const HirExprId address =
          unit_.add_expr(local_type, lambda.span, hir::HirAddressOf{place});
      prologue.push_back(unit_.add_stmt(
          lambda.span, hir::HirAssign{hir::HirPlace{copy, {}}, address}));
      current_->locals[copy.value()].capture_env_alias = true;
    } else {
      const HirExprId value =
          unit_.add_expr(local_type, lambda.span, hir::HirPlaceRead{place});
      prologue.push_back(unit_.add_stmt(
          lambda.span, hir::HirAssign{hir::HirPlace{copy, {}}, value}));
    }
    if (capture.is_this) {
      current_this_ = copy;
      // Implicit field access resolves against the captured receiver's type.
      current_method_owner_ = types_.unqualified(capture.type);
    }
  }

  TypeId return_type = types_.error_type();
  HirStmtId block_id{};
  if (lambda.body_block != nullptr) {
    block_id = build_block(*lambda.body_block);
    std::vector<HirStmtId> captured = std::move(pending_stmts_);
    pending_stmts_ = std::move(saved_pending);
    if (!captured.empty() || !prologue.empty()) {
      // Expression materialization inside the block belongs inside the lambda body.
      hir::HirBlock wrapper;
      wrapper.stmts = std::move(prologue);
      for (HirStmtId statement : captured) wrapper.stmts.push_back(statement);
      wrapper.stmts.push_back(block_id);
      block_id = unit_.add_stmt(lambda.span, std::move(wrapper));
    }
    const std::optional<TypeId> inferred = statement_return_type(block_id);
    if (!inferred.has_value()) {
      const bool expected_void =
          expected.valid() && !types_.is_error(expected) &&
          (types_.is_delegate(expected) || types_.is_function_pointer(expected)) &&
          types_.is_void(types_.info(expected).element);
      if (expected_void) {
        return_type = types_.void_type();
      } else {
        error(lambda.span, DiagId::SemaUnsupported,
              "a block-bodied lambda must return a value");
      }
    } else {
      return_type = *inferred;
      // S06.1.R03.1 applies to a lambda's inferred type as well: every path must return.
      if (!types_.is_void(return_type) && !always_returns(block_id)) {
        error(lambda.span, DiagId::SemaReturnType, "not all paths return a value");
      }
    }
  } else {
    HirExprId body = build_expr(*lambda.body, return_hint);
    const EscapeOrigins returned = expr_origins(body);
    if (returned.frame) {
      error(lambda.span, DiagId::BorrowEscape,
            "a ref capture of a function-local cannot escape by return");
    }
    note_escape(returned);
    return_type = unit_.expr(body).type;
    if (return_hint.valid() && !types_.is_error(return_hint) &&
        inference_active() &&
        (types_.contains_infer(return_hint) ||
         types_.contains_infer(return_type))) {
      if (!unify_inference(return_hint, return_type, InferenceOrigin::Argument,
                           lambda.span)) {
        error(lambda.span, DiagId::SemaTypeMismatch,
              "lambda return type `" + type_name(return_type) +
                  "` does not match expected `" + type_name(return_hint) + "`");
      }
    }
    check_guard_return_root(return_type, lambda.body, lambda.span);
    const bool void_return = types_.is_void(return_type);
    if (!void_return) {
      const TypeId expected_base = types_.unqualified(return_type);
      if ((types_.is_struct(expected_base) || types_.is_variant(expected_base) ||
           types_.kind(expected_base) == TypeKind::Array) &&
          is_place_value(body) && !move_exprs_.contains(body.value())) {
        std::unordered_set<std::uint32_t> copy_seen;
        if (!type_copyable(return_type, copy_seen)) {
          error(lambda.span, DiagId::SemaUnsupported,
                "cannot copy a value of a move-only type by return");
        } else {
          check_large_array_copy(return_type, lambda.span);
        }
      }
      body = materialize_copy(body, lambda.span);
      body = as_moved_value(body);
    }
    std::vector<HirStmtId> body_stmts = std::move(pending_stmts_);
    pending_stmts_ = std::move(saved_pending);
    body_stmts.insert(body_stmts.begin(), prologue.begin(), prologue.end());
    if (void_return) {
      body_stmts.push_back(unit_.add_stmt(lambda.span, hir::HirExprStmt{body}));
      body_stmts.push_back(unit_.add_stmt(lambda.span, hir::HirReturn{}));
    } else {
      body_stmts.push_back(
          unit_.add_stmt(lambda.span, hir::HirReturn{body}));
    }
    hir::HirBlock block;
    block.stmts = std::move(body_stmts);
    block_id = unit_.add_stmt(lambda.span, std::move(block));
  }

  if (return_hint.valid() && !types_.is_error(return_hint) && inference_active() &&
      (types_.contains_infer(return_hint) || types_.contains_infer(return_type))) {
    if (!unify_inference(return_hint, return_type, InferenceOrigin::Argument,
                         lambda.span)) {
      error(lambda.span, DiagId::SemaTypeMismatch,
            "lambda return type `" + type_name(return_type) +
                "` does not match expected `" + type_name(return_hint) + "`");
    }
  }
  if (inference_active() && types_.contains_infer(return_type)) {
    return_type = substitute_inference_type(return_type);
  }
  if (types_.is_elements(types_.unqualified(return_type))) {
    error(lambda.span, DiagId::SemaTypeMismatch,
          "'Elements<T>' is a borrowed view and cannot be returned");
  }
  unit_.function(id).return_type = return_type;
  unit_.function(id).body = block_id;

  current_ = saved_current;
  current_func_id_ = saved_func;
  current_this_ = saved_this;
  current_method_owner_ = saved_owner;
  current_is_lambda_ = saved_is_lambda;
  lock_depth_ = saved_lock_depth;
  scope_ = std::move(saved_scope);
  origins_ = std::move(saved_origins);
  moved_places_ = std::move(saved_moved);
  active_local_borrows_ = std::move(saved_active_borrows);
  local_ref_roots_ = std::move(saved_ref_roots);
  resolve_place_depth_ = saved_resolve_depth;
  local_control_depth_ = std::move(saved_depths);
  local_block_depth_ = std::move(saved_block_depths);
  block_depth_ = saved_block_depth;
  initialized_locals_ = std::move(saved_initialized);
  flow_terminated_ = saved_flow;
  control_depth_ = saved_control_depth;
  move_barrier_depth_ = saved_move_barrier;
  loop_depth_ = saved_loop_depth;
  para_section_depth_ = saved_para_depth;
  para_loop_floors_ = std::move(saved_para_floors);
  if (saved_func.valid()) current_ = &unit_.function(saved_func);

  std::vector<TypeId> params;
  std::vector<CallableParamMode> param_modes;
  for (LocalId param : unit_.function(id).params) {
    const hir::HirLocal& local = unit_.function(id).locals[param.value()];
    if (local.is_ref && types_.is_pointer(local.type)) {
      params.push_back(types_.info(local.type).element);
      param_modes.push_back(local.mode == hir::ParamMode::Ref
                                ? CallableParamMode::Ref
                                : CallableParamMode::ConstRef);
    } else {
      params.push_back(local.type);
      param_modes.push_back(CallableParamMode::Value);
    }
  }
  if (!capture_infos.empty()) {
    std::vector<TypeId> user_params;
    std::vector<CallableParamMode> user_modes;
    for (std::size_t i = 1; i < params.size(); ++i) {
      user_params.push_back(params[i]);
      user_modes.push_back(param_modes[i]);
    }
    const TypeId delegate_type =
        types_.delegate_type(user_params, return_type, false, lambda.is_noexcept,
                             user_modes);
    std::vector<HirExprId> capture_values;
    for (const CaptureInfo& capture : capture_infos) {
      if (capture.struct_this) {
        hir::HirPlace place{capture.local, {}};
        if (!capture.is_ref) {
          place.projections.push_back(
              hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
        }
        const TypeId value_type =
            capture.is_ref ? types_.pointer_to(capture.type) : capture.type;
        capture_values.push_back(
            unit_.add_expr(value_type, lambda.span,
                           hir::HirPlaceRead{place}));
      } else if (capture.is_ref) {
        const bool outer_is_ref = current_->locals[capture.local.value()].is_ref;
        const TypeId pointer_type = types_.pointer_to(capture.type);
        capture_values.push_back(
            outer_is_ref
                ? unit_.add_expr(pointer_type, lambda.span,
                                 hir::HirPlaceRead{hir::HirPlace{capture.local, {}}})
                : unit_.add_expr(pointer_type, lambda.span,
                                 hir::HirAddressOf{hir::HirPlace{capture.local, {}}}));
      } else {
        hir::HirPlace source{capture.local, {}};
        const hir::HirLocal& outer_local =
            current_->locals[capture.local.value()];
        if (outer_local.is_ref && types_.is_pointer(outer_local.type)) {
          source.projections.push_back(
              hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
        }
        if (capture.moving) {
          check_moved_place(source, lambda.span);
          check_local_borrow_move(source, lambda.span);
          mark_place_moved(place_key(source));
          capture_values.push_back(unit_.add_expr(
              capture.type, lambda.span, hir::HirMove{source}));
        } else {
          capture_values.push_back(unit_.add_expr(
              capture.type, lambda.span, hir::HirPlaceRead{source}));
        }
      }
    }
    bool has_frame_ref = false;
    int frame_depth = 0;
    for (const CaptureInfo& capture : capture_infos) {
      if (capture.origins.frame) {
        has_frame_ref = true;
        frame_depth = std::max(frame_depth, capture.origins.frame_depth);
      }
    }
    // Every capture is described to the environment builder: a by-value capture of an
    // aggregate with lifecycle hooks is constructed through its copy/move hook (a raw byte
    // copy would share managed payloads with the outer variable and double-release them);
    // ref and weak captures carry no hook.
    std::vector<bool> capture_moves;
    std::vector<FuncId> capture_hooks;
    capture_moves.reserve(capture_infos.size());
    capture_hooks.reserve(capture_infos.size());
    for (const CaptureInfo& capture : capture_infos) {
      FuncId hook{};
      const bool by_value = !capture.is_ref && !capture.is_weak;
      const TypeId base = types_.unqualified(capture.type);
      if (by_value && (types_.is_struct(base) || types_.is_variant(base) ||
                       types_.kind(base) == TypeKind::Array)) {
        if (const auto found = hook_for(base, capture.moving, /*assignment=*/false);
            found.has_value()) {
          hook = *found;
        }
      }
      capture_moves.push_back(capture.moving);
      capture_hooks.push_back(hook);
    }
    hir::HirMakeCapturingDelegate make{id, env_type, std::move(capture_values),
                                       has_frame_ref, frame_depth};
    make.capture_moves = std::move(capture_moves);
    make.capture_hooks = std::move(capture_hooks);
    const HirExprId delegate_expr =
        unit_.add_expr(delegate_type, lambda.span, std::move(make));
    safe_delegate_exprs_[delegate_expr.value()] = lambda_captures_sendable;
    const HirExprId finished = coerce(delegate_expr, expected, lambda.span);
    safe_delegate_exprs_[finished.value()] = lambda_captures_sendable;
    callable_sendable_depth_ = saved_callable_depth;
    lambda_enclosing_scopes_.pop_back();
    return finished;
  }
  const TypeId function_type =
      types_.function_pointer_type(params, return_type, false, lambda.is_noexcept,
                                   param_modes);
  HirExprId function_value =
      unit_.add_expr(function_type, lambda.span, hir::HirFunctionValue{id});
  // A non-capturing lambda in a delegate-typed position becomes a delegate directly;
  // when the expected delegate type still contains inference variables the deferred
  // function-pointer-to-delegate conversion would be skipped, leaving a mismatch after
  // the inference variables resolve.
  if (expected.valid() && !types_.is_error(expected) &&
      types_.is_delegate(types_.unqualified(expected))) {
    const TypeId delegate_type = types_.delegate_type(
        params, return_type, false, lambda.is_noexcept, param_modes);
    function_value =
        unit_.add_expr(delegate_type, lambda.span, hir::HirMakeDelegate{function_value, id});
  }
  safe_delegate_exprs_[function_value.value()] = true;
  const HirExprId finished_value = coerce(function_value, expected, lambda.span);
  safe_delegate_exprs_[finished_value.value()] = true;
  callable_sendable_depth_ = saved_callable_depth;
  lambda_enclosing_scopes_.pop_back();
  return finished_value;
}
}  // namespace muc
