// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      statement lowering
// not:       for-in and match lowering (see for.cpp and match.cpp)
// pass:      sema → hir
// concept:   statement lowering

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

HirStmtId HirBuilder::build_block(const ast::BlockStmt& block) {
  hir::HirBlock lowered;
  build_block_into(block, lowered);
  return unit_.add_stmt(block.span, std::move(lowered));
}

void HirBuilder::build_block_into(const ast::BlockStmt& block, hir::HirBlock& out) {
  auto saved_scope = scope_;
  scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
  scope_declared_.push_back({});
  const std::size_t saved_borrows = active_local_borrows_.size();
  ++block_depth_;
  for (const ast::Stmt* statement : block.stmts) {
    const HirStmtId id = build_stmt(*statement);
    if (id.valid()) out.stmts.push_back(id);
  }
  --block_depth_;
  active_local_borrows_.resize(saved_borrows);
  scope_marks_.pop_back();
  scope_declared_.pop_back();
  scope_ = std::move(saved_scope);
}

HirStmtId HirBuilder::build_stmt(const ast::Stmt& statement) {
  // Generic instantiation may have reallocated the function table since the previous statement.
  if (current_func_id_.valid()) current_ = &unit_.function(current_func_id_);
  auto saved = std::move(pending_stmts_);
  pending_stmts_.clear();
  const bool prior_terminated = flow_terminated_;
  const HirStmtId id = build_stmt_impl(statement);
  if (prior_terminated || ast_stmt_diverges(statement, false)) flow_terminated_ = true;
  auto local = std::move(pending_stmts_);
  pending_stmts_ = std::move(saved);
  if (local.empty()) return id;
  // Pending materialization plus the statement is sequencing, not a scope: as a group its
  // temporaries belong to the enclosing scope and drop at the enclosing scope's end.
  hir::HirStmtGroup group;
  group.stmts = std::move(local);
  if (id.valid()) group.stmts.push_back(id);
  return unit_.add_stmt(statement.span, std::move(group));
}

void HirBuilder::check_local_initialized(LocalId local, Span span) {
  if (initialized_locals_.contains(local.value())) return;
  const hir::HirFunction& function = unit_.function(current_func_id_);
  if (local.value() >= function.locals.size()) return;
  error(span, DiagId::SemaMissingInitializer,
        "local variable '" + std::string(interner_.view(function.locals[local.value()].name)) +
            "' is used before it is initialized");
}

void HirBuilder::check_const_field_write(const hir::HirPlace& place, Span span) {
  if (place.projections.empty()) return;
  const hir::HirFunction& function = unit_.function(current_func_id_);
  if (!place.local.valid() || place.local.value() >= function.locals.size()) return;
  TypeId current = function.locals[place.local.value()].type;
  for (const hir::HirProjection& projection : place.projections) {
    if (projection.kind == hir::HirProjection::Kind::Deref) {
      if (types_.is_pointer(current)) current = types_.info(current).element;
      continue;
    }
    if (projection.kind == hir::HirProjection::Kind::Field) {
      if (types_.is_const(current)) {
        error(span, DiagId::SemaConstAssignment,
              "cannot write through a const view");
        return;
      }
      const TypeKind kind = types_.kind(current);
      if (kind != TypeKind::Struct && kind != TypeKind::Class && kind != TypeKind::Union) {
        return;
      }
      const TypeInfo& info = types_.info(current);
      if (projection.field >= info.fields.size()) return;
      const StructField& field = info.fields[projection.field];
      if (field.is_const) {
        error(span, DiagId::SemaConstAssignment,
              "cannot assign to const field '" + field.name + "'");
        return;
      }
      current = field.type;
      continue;
    }
    if (projection.kind == hir::HirProjection::Kind::Index ||
        projection.kind == hir::HirProjection::Kind::PtrIndex) {
      if (types_.is_const(current)) {
        error(span, DiagId::SemaConstAssignment,
              "cannot write through a const view");
        return;
      }
      if (types_.is_pointer(current) || types_.kind(current) == TypeKind::Array ||
          types_.kind(current) == TypeKind::DynamicArray) {
        current = types_.info(current).element;
        continue;
      }
      return;
    }
    return;
  }
}

HirStmtId HirBuilder::build_local_declaration(TypeId type, bool is_const,
                                            InternedString name,
                                            const ast::Expr* init_expr, Span span,
                                            HirExprId prebuilt_init, bool is_ref,
                                            const ast::Expr* guard_expr) {
  const std::string name_text(interner_.view(name));
  if (const auto existing = find_local(name); existing.has_value()) {
    // Shadowing an outer binding is legal; reusing a name in the same scope is not.
    if (scope_declared_.empty() || scope_declared_.back().contains(name)) {
      error(span, DiagId::SemaDuplicateName,
            "duplicate local variable '" + name_text + "'");
    }
  }
  if (is_ref) {
    const TypeId pointer_type =
        types_.pointer_to(is_const ? types_.const_type(type) : type);
    if (types_.is_void(type)) {
      error(span, DiagId::SemaVoidValue, "a ref binding cannot refer to 'void'");
      type = types_.error_type();
    }
    HirExprId pointer_init;
    LocalId root{};
    if (init_expr == nullptr && !prebuilt_init.valid()) {
      error(span, DiagId::SemaMissingInitializer,
            "ref binding '" + name_text + "' must be initialized");
    } else if (prebuilt_init.valid()) {
      pointer_init = prebuilt_init;
    } else if (place_capable_expr(*init_expr)) {
      std::optional<hir::HirPlace> place;
      bool via_ref_operator = false;
      if (init_expr->kind == ast::NodeKind::Index) {
        bool handled = false;
        place = resolve_ref_assignment_place(*init_expr, span, &handled, !is_const);
        via_ref_operator = handled;
      }
      if (!via_ref_operator) place = resolve_place(*init_expr);
      if (!place.has_value()) {
        if (!via_ref_operator) {
          error(span, DiagId::SemaTypeMismatch,
                "a ref binding initializer must be an addressable place or a ref-returning call");
        }
      } else {
        const TypeId referent = place_type(*place);
        if (!types_.is_error(referent) &&
            types_.unqualified(referent) != types_.unqualified(type)) {
          error(span, DiagId::SemaTypeMismatch,
                "ref binding type does not match the bound place");
        } else if (!is_const && (place_is_const(*place) || types_.is_const(referent))) {
          error(span, DiagId::SemaConstAssignment,
                "cannot bind a mutable ref to a readonly location");
        } else if (!types_.is_error(referent)) {
          require_aligned_place(*place, types_.unqualified(type), span, "ref binding");
          if (via_ref_operator) {
            const std::optional<LocalId> call_root =
                ref_call_root(*init_expr, nullptr, span);
            if (call_root.has_value()) {
              root = *call_root;
            } else {
              error(span, DiagId::SemaUnsupported,
                    "a ref binding requires a named root place");
            }
          } else {
            root = effective_ref_root(place->local);
          }
          if (root.valid()) {
            const std::string root_name(
                interner_.view(current_->locals[root.value()].name));
            if (!root_name.empty() && root_name.front() == '$' &&
                root_name.rfind("$unitobj", 0) != 0) {
              error(span, DiagId::SemaUnsupported,
                    "a ref binding must name a local place, not a temporary");
              root = LocalId{};
            } else {
              check_local_borrow_borrow(root, is_const, span);
            }
          }
        }
        pointer_init = unit_.add_expr(pointer_type, span, hir::HirAddressOf{*place});
      }
    } else if (init_expr->kind == ast::NodeKind::Call) {
      pointer_init = build_expr(*init_expr, TypeId{}, /*want_ref_pointer=*/true);
      if (pointer_init.valid()) {
        const TypeId pointer_expr_type = unit_.expr(pointer_init).type;
        if (!types_.is_pointer(pointer_expr_type)) {
          error(span, DiagId::SemaTypeMismatch,
                "a ref binding initializer must be an addressable place or a ref-returning call");
        } else {
          const TypeId referent = types_.info(pointer_expr_type).element;
          if (!types_.is_error(referent) &&
              types_.unqualified(referent) != types_.unqualified(type)) {
            error(span, DiagId::SemaTypeMismatch,
                  "ref binding type does not match the ref-returning call result");
          }
          const hir::HirExpr& pointer_expr = unit_.expr(pointer_init);
          if (const auto* call = std::get_if<hir::HirCall>(&pointer_expr.data)) {
            const hir::HirFunction& function = unit_.function(call->callee);
            if (!function.returns_ref) {
              error(span, DiagId::SemaTypeMismatch,
                    "the call does not return a ref");
            } else if (!is_const && function.returns_const_ref) {
              error(span, DiagId::SemaConstAssignment,
                    "cannot bind a mutable ref to a const ref result");
            }
          } else {
            error(span, DiagId::SemaUnsupported,
                  "local ref bindings require a direct ref-returning call");
          }
          const std::optional<LocalId> call_root =
              ref_call_root(*init_expr, &pointer_expr, span);
          if (!call_root.has_value()) {
            error(span, DiagId::SemaUnsupported,
                  "a ref binding requires a named root place");
          } else {
            root = *call_root;
            const std::string root_name(
                interner_.view(current_->locals[root.value()].name));
            if (!root_name.empty() && root_name.front() == '$' &&
                root_name.rfind("$unitobj", 0) != 0) {
              error(span, DiagId::SemaUnsupported,
                    "a ref binding must name a local place, not a temporary");
              root = LocalId{};
            } else {
              check_local_borrow_borrow(root, is_const, span);
            }
          }
        }
      }
    } else {
      error(span, DiagId::SemaTypeMismatch,
            "a ref binding initializer must be an addressable place or a ref-returning call");
    }
    if (!pointer_init.valid()) pointer_init = zero_expr(pointer_type, span);
    std::vector<HirStmtId> grouped;
    HirExprId ref_init_expr = pointer_init;
    if (root.valid()) {
      const TypeId root_type = types_.unqualified(current_->locals[root.value()].type);
      if (!types_.is_error(root_type) &&
          (is_borrow_guarded(root_type) || types_.is_class(root_type) ||
           types_.is_dynamic_array(root_type))) {
        // Evaluate the initializer (which may call a method on the root) before taking the
        // borrow guard, then keep the pointer in a hidden temporary for the binding.
        const LocalId pointer_temp = add_local(
            interner_.intern("$refptr" + std::to_string(match_counter_++)), pointer_type,
            false, false, span, false);
        grouped.push_back(unit_.add_stmt(
            span, hir::HirLocalDecl{pointer_temp, pointer_init}));
        ref_init_expr = unit_.add_expr(
            pointer_type, span, hir::HirPlaceRead{hir::HirPlace{pointer_temp, {}}});
        if (is_borrow_guarded(root_type)) {
          const InternedString method_name =
              interner_.intern(is_const ? "acquire_read" : "acquire_write");
          const auto acquire_method = find_method(root_type, method_name);
          if (!acquire_method.has_value()) {
            error(span, DiagId::SemaTypeMismatch,
                  "guarded container is missing '" +
                      std::string(interner_.view(method_name)) + "'");
          } else {
            const TypeId guard_type = unit_.function(*acquire_method).return_type;
            if (types_.is_void(guard_type) || types_.is_error(guard_type)) {
              error(span, DiagId::SemaTypeMismatch,
                    "guarded container acquire method has no guard type");
            } else {
              const HirExprId guard_receiver =
                  types_.is_class(root_type)
                      ? unit_.add_expr(root_type, span,
                                       hir::HirPlaceRead{hir::HirPlace{root, {}}})
                      : unit_.add_expr(types_.pointer_to(root_type), span,
                                       hir::HirAddressOf{hir::HirPlace{root, {}}});
              std::vector<HirExprId> acquire_args{guard_receiver};
              note_call_arguments(*acquire_method, 0, acquire_args, span);
              const HirExprId acquire_call = unit_.add_expr(
                  guard_type, span, hir::HirCall{*acquire_method, std::move(acquire_args)});
              const LocalId guard = add_local(
                  interner_.intern("$borrow" + std::to_string(match_counter_++)),
                  guard_type, false, false, span, false);
              grouped.push_back(unit_.add_stmt(
                  span, hir::HirLocalDecl{guard, acquire_call}));
            }
          }
        } else if (types_.is_class(root_type)) {
          const LocalId guard = add_local(
              interner_.intern("$borrow" + std::to_string(match_counter_++)), root_type,
              false, false, span, false);
          const HirStmtId declare = unit_.add_stmt(
              span, hir::HirLocalDecl{guard, zero_expr(root_type, span)});
          const HirStmtId acquire = unit_.add_stmt(
              span, hir::HirBorrowAcquire{guard, hir::HirPlace{root, {}}});
          grouped.push_back(declare);
          grouped.push_back(acquire);
        } else {
          // Fixed-storage dynamic array: keep a handle copy alive; no borrow count.
          const LocalId guard = add_local(
              interner_.intern("$borrow" + std::to_string(match_counter_++)), root_type,
              false, false, span, false);
          const HirExprId root_value = unit_.add_expr(
              root_type, span, hir::HirPlaceRead{hir::HirPlace{root, {}}});
          grouped.push_back(unit_.add_stmt(
              span, hir::HirLocalDecl{guard, root_value}));
        }
      }
    }
    const LocalId local = add_local(name, pointer_type, false, is_const, span, true);
    if (root.valid()) {
      local_ref_roots_[local.value()] = root;
      active_local_borrows_.push_back({local, root, is_const});
    }
    const HirStmtId declaration =
        unit_.add_stmt(span, hir::HirLocalDecl{local, ref_init_expr});
    if (grouped.empty()) return declaration;
    grouped.push_back(declaration);
    return unit_.add_stmt(span, hir::HirStmtGroup{std::move(grouped)});
  }
  const ast::Expr* root_expr = guard_expr != nullptr ? guard_expr : init_expr;
  HirExprId init = prebuilt_init;
  bool has_initializer = init.valid() || init_expr != nullptr;
  if (!init.valid()) {
    if (init_expr != nullptr) {
      init = build_expr(*init_expr, type);
    }
    if (!init.valid()) {
      // S07.3.R01: every local must be initialized with `=`; there is no zero-argument
      // constructor exception for bare declarations such as `S s;`.
      error(span, DiagId::SemaMissingInitializer,
            "local variable '" + name_text + "' must be initialized");
      init = default_value(type, span);
    }
  }
  if (types_.is_void(type)) {
    error(span, DiagId::SemaVoidValue, "local variable cannot have type 'void'");
    type = types_.error_type();
  }
  {
    const TypeId check_type = types_.unqualified(type);
    if (!types_.is_error(check_type) &&
        (types_.kind(check_type) == TypeKind::Array ||
         types_.is_dynamic_array(check_type))) {
      check_guard_storage_type(type, span, "an array");
    }
  }
  const LocalId local = add_local(name, type, false, is_const, span);
  bind_declared_guard(local, type, root_expr, span);
  if (!has_initializer) initialized_locals_.erase(local.value());
  merge_origins(local, expr_origins(init));
  const bool from_lvalue = init.valid() && is_place_value(init);
  if (types_.is_union(type) && from_lvalue && union_has_lifecycle_members(type)) {
    error(span, DiagId::SemaUnsupported,
          "a union with hook-bearing members cannot be initialized from another value; "
          "use a pointer or construct it in place");
  }
  if ((types_.is_struct(type) || types_.is_variant(type) ||
       types_.kind(type) == TypeKind::Array ||
       (types_.is_union(type) && !union_has_lifecycle_members(type))) &&
      from_lvalue && !move_exprs_.contains(init.value())) {
    std::unordered_set<std::uint32_t> copy_seen;
    if (!type_copyable(type, copy_seen)) {
      error(span, DiagId::SemaUnsupported, "cannot copy a value of a move-only type");
    } else {
      check_large_array_copy(type, span);
    }
  }
  if ((types_.is_struct(type) || types_.is_variant(type) ||
       types_.kind(type) == TypeKind::Array) &&
      from_lvalue && unit_.expr(init).type == type) {
    if (const auto hook = hook_for(type, move_exprs_.contains(init.value()), false)) {
      const hir::HirPlace destination{local, {}};
      const HirExprId slot = unit_.add_expr(
          types_.pointer_to(types_.unqualified(type)), span,
          hir::HirAddressOf{destination});
      const HirExprId argument = ref_argument(init, *hook, span);
      const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                            hir::HirCall{*hook, {slot, argument}});
      note_call_arguments(*hook, 0, {slot, argument}, span);
      hir::HirStmtGroup init_block;
      init_block.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{local, zero_expr(type, span)}));
      init_block.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
      return unit_.add_stmt(span, std::move(init_block));
    }
  }
  // A derived-lifecycle aggregate has no hook to materialize the move, so carry the
  // transfer explicitly: MIR stores the bytes, skips the retain, and zeroes the source
  // (S07.4.R02.1). Manual-lifecycle types returned above through their move constructor.
  if (init.valid() && move_exprs_.contains(init.value()) &&
      (types_.is_struct(type) || types_.is_variant(type) ||
       types_.is_union(type) || types_.kind(type) == TypeKind::Array)) {
    if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(init).data)) {
      const hir::HirPlace moved_place = read->place;
      unit_.expr(init).data = hir::HirMove{moved_place};
    }
  }
  note_delegate_local_init(local, init);
  return unit_.add_stmt(span, hir::HirLocalDecl{local, init});
}

std::optional<LocalId> HirBuilder::ref_call_root(const ast::Expr& init,
                                                 const hir::HirExpr* pointer,
                                                 Span span) {
  (void)span;
  auto root_of = [&](const ast::Expr& expr, auto&& self) -> std::optional<LocalId> {
    switch (expr.kind) {
      case ast::NodeKind::Paren:
        return self(*static_cast<const ast::ParenExpr&>(expr).inner, self);
      case ast::NodeKind::Identifier: {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
        const auto local = find_local(identifier.name);
        if (local.has_value()) return effective_ref_root(*local);
        if (current_this_.valid() && types_.valid(current_method_owner_)) {
          const TypeId owner = types_.unqualified(current_method_owner_);
          if (types_.is_struct(owner) || types_.is_class(owner)) {
            const TypeInfo& info = types_.info(owner);
            for (const StructField& field : info.fields) {
              if (field.name == interner_.view(identifier.name)) {
                return effective_ref_root(current_this_);
              }
            }
          }
        }
        return std::nullopt;
      }
      case ast::NodeKind::This:
        if (!current_this_.valid()) return std::nullopt;
        return effective_ref_root(current_this_);
      case ast::NodeKind::Field: {
        const auto& field = static_cast<const ast::FieldExpr&>(expr);
        if (field.base == nullptr) return std::nullopt;
        return self(*field.base, self);
      }
      case ast::NodeKind::Index: {
        const auto& index = static_cast<const ast::IndexExpr&>(expr);
        if (index.base == nullptr) return std::nullopt;
        return self(*index.base, self);
      }
      case ast::NodeKind::Unary: {
        const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
        if (unary.op != UnaryOp::Deref || unary.operand == nullptr) return std::nullopt;
        return self(*unary.operand, self);
      }
      default: return std::nullopt;
    }
  };
  if (init.kind == ast::NodeKind::Call) {
    const auto& call_expr = static_cast<const ast::CallExpr&>(init);
    if (call_expr.callee != nullptr && call_expr.callee->kind == ast::NodeKind::Field) {
      const auto& member = static_cast<const ast::FieldExpr&>(*call_expr.callee);
      if (member.base != nullptr) {
        if (auto receiver_root = root_of(*member.base, root_of)) return receiver_root;
      }
    }
  }
  if (init.kind == ast::NodeKind::Index || init.kind == ast::NodeKind::Field) {
    // An overloaded operator[]/field ref initializer borrows from its receiver root.
    if (auto receiver_root = root_of(init, root_of)) return receiver_root;
  }
  const auto* call = pointer != nullptr ? std::get_if<hir::HirCall>(&pointer->data)
                                        : nullptr;
  if (call == nullptr) return std::nullopt;
  const hir::HirFunction& function = unit_.function(call->callee);
  if (!function.returns_ref) return std::nullopt;
  int ref_params = 0;
  std::size_t ref_index = 0;
  for (std::size_t i = 0; i < function.params.size(); ++i) {
    const hir::HirLocal& parameter = function.locals[function.params[i].value()];
    if (parameter.mode == hir::ParamMode::Ref ||
        parameter.mode == hir::ParamMode::ConstRef) {
      ++ref_params;
      ref_index = i;
    }
  }
  if (ref_params != 1 || ref_index >= call->args.size()) return std::nullopt;
  const hir::HirExpr& argument = unit_.expr(call->args[ref_index]);
  if (const auto* address = std::get_if<hir::HirAddressOf>(&argument.data)) {
    return effective_ref_root(address->place.local);
  }
  if (const auto* address = std::get_if<hir::HirAddressOfRead>(&argument.data)) {
    return effective_ref_root(address->place.local);
  }
  return std::nullopt;
}

HirStmtId HirBuilder::build_stmt_impl(const ast::Stmt& statement) {
  switch (statement.kind) {
    case ast::NodeKind::Block: {
      return build_block(static_cast<const ast::BlockStmt&>(statement));
    }
    case ast::NodeKind::EmptyStmt: return {};
    case ast::NodeKind::Return: {
      const auto& ret = static_cast<const ast::ReturnStmt&>(statement);
      if (current_is_destructor()) {
        error(ret.span, DiagId::SemaUnsupported,
              "`return` is not allowed in a destructor");
        return {};
      }
      if (para_section_depth_ > 0) {
        error(ret.span, DiagId::SemaParaControl,
              "`return` cannot leave a 'para' section");
        return {};
      }
      flow_terminated_ = true;
      if (current_->returns_ref) {
        HirExprId address;
        if (ret.value == nullptr) {
          error(ret.span, DiagId::SemaReturnType,
                "a ref-returning function must return a place");
        } else if (!place_capable_expr(*ret.value) &&
                   ret.value->kind == ast::NodeKind::Call) {
          // A ref-returning call can be forwarded when its borrow root is `this` (method)
          // or the unique ref/const ref parameter (free function).
          HirExprId pointer = build_expr(*ret.value, TypeId{}, /*want_ref_pointer=*/true);
          if (pointer.valid()) {
            const TypeId pointer_type = unit_.expr(pointer).type;
            if (!types_.is_pointer(pointer_type)) {
              error(ret.span, DiagId::SemaTypeMismatch,
                    "a ref return must name an addressable place");
            } else {
              const TypeId referent = types_.info(pointer_type).element;
              const hir::HirExpr& pointer_expr = unit_.expr(pointer);
              const auto* call = std::get_if<hir::HirCall>(&pointer_expr.data);
              if (call == nullptr || !unit_.function(call->callee).returns_ref) {
                error(ret.span, DiagId::SemaTypeMismatch,
                      "a ref return must name an addressable place");
              } else if (!types_.is_pointer(current_->return_type) ||
                         types_.unqualified(referent) !=
                             types_.unqualified(types_.info(current_->return_type).element)) {
                error(ret.span, DiagId::SemaTypeMismatch,
                      "ref return type does not match the ref-returning call result");
              } else if (const auto root = ref_call_root(*ret.value, &pointer_expr, ret.span);
                         !root.has_value()) {
                error(ret.span, DiagId::SemaUnsupported,
                      "a ref return requires a named root place");
              } else if (current_this_.valid() && *root != current_this_) {
                error(ret.span, DiagId::RefReturnRoot,
                      "a method ref return must borrow 'this'");
              } else {
                address = pointer;
              }
            }
          }
        } else if (!place_capable_expr(*ret.value)) {
          error(ret.span, DiagId::SemaTypeMismatch,
                "a ref return must name an addressable place");
        } else if (ret.value->kind == ast::NodeKind::Identifier &&
                   !find_local(static_cast<const ast::IdentifierExpr&>(*ret.value).name) &&
                   find_extern_var(
                       static_cast<const ast::IdentifierExpr&>(*ret.value).name,
                       ret.span)
                       .has_value()) {
          error(ret.span, DiagId::SemaUnsupported,
                "a ref return cannot borrow a global variable");
        } else if (build_global_place(*ret.value, ret.span).has_value()) {
          error(ret.span, DiagId::SemaUnsupported,
                "a ref return cannot borrow a global variable");
        } else if (std::optional<hir::HirPlace> place = resolve_place(*ret.value)) {
          check_moved_place(*place, ret.span);
          note_shared_ref_escape(*place, ret.span);
          if (unsafe_depth_ == 0 && place->local.valid() &&
              checked_ref_bindings_.contains(place->local.value())) {
            error(ret.span, DiagId::VariantPayloadRefEscape,
                  "returning a variant payload ref requires an 'unsafe' block");
          }
          bool rooted = false;
          bool readonly_root = false;
          const bool is_method = current_this_.valid();
          if (is_method) {
            rooted = place->local == current_this_;
            readonly_root = current_method_is_const_;
          } else {
            LocalId ref_param{};
            int ref_params = 0;
            for (LocalId param : current_->params) {
              const hir::ParamMode mode = current_->locals[param.value()].mode;
              if (mode == hir::ParamMode::Ref || mode == hir::ParamMode::ConstRef) {
                ++ref_params;
                ref_param = param;
                readonly_root = mode == hir::ParamMode::ConstRef;
              }
            }
            rooted = ref_params == 1 && place->local == ref_param;
            if (!rooted) {
              if (ref_params == 0) {
                error(ret.span, DiagId::RefReturnNoRoot,
                      "a ref-returning function needs one ref or const ref parameter as root");
              } else if (ref_params > 1) {
                error(ret.span, DiagId::RefReturnMultiRoot,
                      "a ref-returning function has multiple ref parameters; root is ambiguous");
              } else {
                error(ret.span, DiagId::RefReturnRoot,
                      "a ref return must borrow the unique ref parameter");
              }
            }
          }
          if (is_method && !rooted && place->local.valid() &&
              place->local.value() < current_->locals.size()) {
            const hir::HirLocal& root_local = current_->locals[place->local.value()];
            if (root_local.mode == hir::ParamMode::Ref ||
                root_local.mode == hir::ParamMode::ConstRef) {
              error(ret.span, DiagId::RefReturnFromParamInMethod,
                    "a method ref return cannot point to a ref parameter");
            } else {
              error(ret.span, DiagId::RefReturnRoot,
                    "a method ref return must borrow 'this'");
            }
          }
          if (current_->returns_ref && !current_->returns_const_ref) {
            check_const_object_write(*place, ret.span);
          }
          if (!rooted) {
            // The specific root diagnostic was reported above; leave the return value
            // as the error handle so later passes do not add cascaded mismatches.
          } else if (readonly_root && !current_->returns_const_ref) {
            // S11.2.R? / S06.7: a readonly root cannot yield a mutable borrow.
            error(ret.span, DiagId::SemaConstAssignment,
                  "cannot return a mutable ref to a readonly (const) location");
          } else if (!types_.is_pointer(current_->return_type) ||
                     place_type(*place) != types_.info(current_->return_type).element) {
            error(ret.span, DiagId::SemaTypeMismatch,
                  "ref return type does not match the returned place");
          } else {
            address = unit_.add_expr(current_->return_type, ret.span,
                                     hir::HirAddressOf{*place});
          }
        }
        return unit_.add_stmt(ret.span, hir::HirReturn{address});
      }
      const TypeId expected = current_->return_type;
      HirExprId value;
      if (ret.value != nullptr) {
        if (types_.is_void(expected)) {
          (void)build_expr(*ret.value, TypeId{});
          error(ret.span, DiagId::SemaReturnType, "void function cannot return a value");
        } else {
          // A bare local or by-value parameter of a move-only type is move-eligible on
          // return (S06.1.R03.3): no explicit `move` is required, but `(x)` suppresses it.
          HirExprId raw;
          bool implicit_move = false;
          if (ret.value->kind == ast::NodeKind::Identifier) {
            const auto& identifier = static_cast<const ast::IdentifierExpr&>(*ret.value);
            if (const auto local = find_local(identifier.name); local.has_value() &&
                local->value() < current_->locals.size()) {
              const hir::HirLocal& source = current_->locals[local->value()];
              const TypeId source_type = types_.unqualified(source.type);
              std::unordered_set<std::uint32_t> copy_seen;
              std::unordered_set<std::uint32_t> move_seen;
              const bool source_const = source.is_const || types_.is_const(source.type);
              if (source_const && source_type == types_.unqualified(expected) &&
                  types_.is_struct(source_type) && !type_copyable(source_type, copy_seen)) {
                // A const source cannot be moved; report the copy error here so the
                // const-place read does not reach the verifier.
                error(ret.span, DiagId::SemaUnsupported,
                      "cannot copy a value of a nocopy type by return (source is const)");
                raw = make_error(ret.span);
                implicit_move = true;
              } else if (!source.is_ref && !source_const &&
                         source_type == types_.unqualified(expected) &&
                         types_.is_struct(source_type) &&
                         !type_copyable(source_type, copy_seen) &&
                         type_movable(source_type, move_seen)) {
                if (const auto place = resolve_place(*ret.value);
                    place.has_value() && place->projections.empty()) {
                  check_local_borrow_move(*place, ret.span);
                  mark_place_moved(place_key(*place));
                  raw = unit_.add_expr(source_type, ret.value->span,
                                       hir::HirPlaceRead{*place});
                  move_exprs_.insert(raw.value());
                  implicit_move = true;
                }
              }
            }
          }
          if (!implicit_move) raw = build_expr(*ret.value, expected);
          if ((types_.is_struct(expected) ||
               types_.kind(expected) == TypeKind::Array) &&
              is_place_value(raw) &&
              !move_exprs_.contains(raw.value())) {
            std::unordered_set<std::uint32_t> return_copy_seen;
            if (!type_copyable(expected, return_copy_seen)) {
              std::unordered_set<std::uint32_t> seen;
              if (!type_movable(expected, seen)) {
                error(ret.span, DiagId::SemaUnsupported,
                      "cannot copy or move a value of a move-only type by return");
              } else {
                error(ret.span, DiagId::SemaUnsupported,
                      "cannot copy a value of a move-only type by return");
              }
            } else {
              check_large_array_copy(expected, ret.span);
            }
          }
          value = materialize_copy(raw, ret.span);
          // A derived-lifecycle aggregate has no hook to hold the move; mark the transfer
          // so MIR returns it without a retain and leaves the source as a zeroed shell.
          if (value.valid() && move_exprs_.contains(value.value()) &&
              (types_.is_struct(unit_.expr(value).type) ||
               types_.is_variant(unit_.expr(value).type) ||
               types_.is_union(unit_.expr(value).type) ||
               types_.kind(unit_.expr(value).type) == TypeKind::Array)) {
            if (auto* read =
                    std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
              const hir::HirPlace moved_place = read->place;
              unit_.expr(value).data = hir::HirMove{moved_place};
            }
          }
        }
      } else if (!types_.is_void(expected) && !types_.is_error(expected)) {
        error(ret.span, DiagId::SemaReturnType, "non-void function must return a value");
      }
      if (types_.is_union(expected) && union_has_lifecycle_members(expected)) {
        error(ret.span, DiagId::SemaUnsupported,
              "a union with hook-bearing members cannot be returned by value; return a "
              "pointer or a reference");
      }
      if (value.valid() &&
          (types_.is_class(unit_.expr(value).type) ||
           types_.is_interface_value(unit_.expr(value).type) ||
           types_.is_delegate(unit_.expr(value).type) ||
           types_.is_dynamic_array(unit_.expr(value).type) ||
           types_.is_weak(unit_.expr(value).type)) &&
          std::holds_alternative<hir::HirMove>(unit_.expr(value).data)) {
        const TypeId type = unit_.expr(value).type;
        const LocalId temp = add_local(interner_.intern("$move_ret"), type, false,
                                       false, ret.span, false);
        pending_stmts_.push_back(unit_.add_stmt(
            ret.span, hir::HirLocalDecl{temp, value}));
        value = unit_.add_expr(type, ret.span,
                               hir::HirPlaceRead{hir::HirPlace{temp, {}}});
      }
      const EscapeOrigins returned = expr_origins(value);
      if (returned.frame) {
        error(ret.span, DiagId::BorrowEscape,
              "a ref capture of a function-local cannot escape by return");
      }
      check_guard_return_root(expected, ret.value, ret.span);
      note_escape(returned);
      return unit_.add_stmt(ret.span, hir::HirReturn{value});
    }
    case ast::NodeKind::ExprStmt: {
      const auto& expr_stmt = static_cast<const ast::ExprStmt&>(statement);
      if (expr_stmt.expr != nullptr && expr_stmt.expr->kind == ast::NodeKind::Call) {
        const auto& call = static_cast<const ast::CallExpr&>(*expr_stmt.expr);
        if (const auto kind = builtin_call_kind(call); kind.has_value()) {
          if (*kind == BuiltinKind::DestroyAt) {
            return build_builtin_destroy_at(call, expr_stmt.span);
          }
          if (*kind == BuiltinKind::ConstructAt) {
            const HirExprId value = build_builtin_construct_at(call, expr_stmt.span);
            return unit_.add_stmt(expr_stmt.span, hir::HirExprStmt{value});
          }
          if (*kind == BuiltinKind::ArrayFromBlock) {
            const HirExprId value = build_builtin_array_from_block(call, expr_stmt.span);
            return unit_.add_stmt(expr_stmt.span, hir::HirExprStmt{value});
          }
          if (*kind == BuiltinKind::TaskGroupSpawn) {
            const HirExprId value = build_builtin_task_group_spawn(call, expr_stmt.span);
            return unit_.add_stmt(expr_stmt.span, hir::HirExprStmt{value});
          }
          if (*kind == BuiltinKind::ThreadSpawnRaw) {
            const HirExprId value = build_builtin_thread_spawn_raw(call, expr_stmt.span);
            return unit_.add_stmt(expr_stmt.span, hir::HirExprStmt{value});
          }
          if (*kind == BuiltinKind::FiberSpawnRaw) {
            const HirExprId value = build_builtin_fiber_spawn_raw(call, expr_stmt.span);
            return unit_.add_stmt(expr_stmt.span, hir::HirExprStmt{value});
          }
          if (*kind == BuiltinKind::FiberBlockingSpawnRaw) {
            const HirExprId value =
                build_builtin_fiber_blocking_spawn_raw(call, expr_stmt.span);
            return unit_.add_stmt(expr_stmt.span, hir::HirExprStmt{value});
          }
          if (*kind != BuiltinKind::Assert && *kind != BuiltinKind::DebugAssert) {
            const HirExprId value = build_builtin_atomic(call, *kind, expr_stmt.span);
            return unit_.add_stmt(expr_stmt.span, hir::HirExprStmt{value});
          }
          return build_builtin_assert(call, *kind, expr_stmt.span);
        }
      }
      const HirExprId expr = build_expr(*expr_stmt.expr, TypeId{});
      return unit_.add_stmt(expr_stmt.span, hir::HirExprStmt{expr});
    }
    case ast::NodeKind::IfStmt: {
      const auto& if_statement = static_cast<const ast::IfStmt&>(statement);
      if (if_statement.condition != nullptr &&
          if_statement.condition->kind == ast::NodeKind::Is &&
          !static_cast<const ast::IsExpr&>(*if_statement.condition).bindings.empty()) {
        return build_is_pattern_if(if_statement);
      }
      auto saved_outer_pending = std::move(pending_stmts_);
      pending_stmts_.clear();
      HirExprId condition = build_expr(*if_statement.condition, types_.bool_type());
      std::vector<HirStmtId> condition_pending = std::move(pending_stmts_);
      pending_stmts_ = std::move(saved_outer_pending);
      if (!types_.is_bool(unit_.expr(condition).type) &&
          !types_.is_error(unit_.expr(condition).type)) {
        error(if_statement.condition->span, DiagId::SemaTypeMismatch,
              "'if' condition must be bool");
      }
      const auto initial_moved = moved_places_;
      const auto initial_init = initialized_locals_;
      ++control_depth_;
      flow_terminated_ = false;
      initialized_locals_ = initial_init;
      const HirStmtId then_branch =
          if_statement.then_branch ? build_block(*if_statement.then_branch) : HirStmtId{};
      --control_depth_;
      auto then_moved = std::move(moved_places_);
      const bool then_terminated = flow_terminated_;
      auto then_init = std::move(initialized_locals_);
      moved_places_ = initial_moved;
      HirStmtId else_branch;
      std::unordered_set<std::string> else_moved = initial_moved;
      initialized_locals_ = initial_init;
      flow_terminated_ = false;
      if (if_statement.else_branch != nullptr) {
        ++control_depth_;
        else_branch = build_stmt(*if_statement.else_branch);
        --control_depth_;
        else_moved = std::move(moved_places_);
      }
      const bool else_terminated = flow_terminated_;
      auto else_init = std::move(initialized_locals_);
      if (then_terminated && else_terminated) {
        flow_terminated_ = true;
        initialized_locals_ = std::move(then_init);
      } else if (then_terminated) {
        flow_terminated_ = false;
        initialized_locals_ = std::move(else_init);
      } else if (else_terminated) {
        flow_terminated_ = false;
        initialized_locals_ = std::move(then_init);
      } else {
        flow_terminated_ = false;
        initialized_locals_.clear();
        for (const std::uint32_t id : then_init) {
          if (else_init.contains(id)) initialized_locals_.insert(id);
        }
      }
      // Strict (Rust-like) over reachable paths: a value moved on any path that reaches
      // code after the `if` counts as moved (S07.4.R02.4). A branch that terminates does
      // not reach the join, so its moves do not poison the other branch.
      if (then_terminated && else_terminated) {
        moved_places_.clear();
      } else if (then_terminated) {
        moved_places_ = std::move(else_moved);
      } else if (else_terminated) {
        moved_places_ = std::move(then_moved);
      } else {
        moved_places_ = std::move(then_moved);
        moved_places_.insert(else_moved.begin(), else_moved.end());
      }
      if (condition_pending.empty() || !types_.is_bool(unit_.expr(condition).type)) {
        for (HirStmtId pending : condition_pending) pending_stmts_.push_back(pending);
        return unit_.add_stmt(if_statement.span,
                              hir::HirIf{condition, then_branch, else_branch});
      }
      // Temporaries materialized while evaluating the condition belong to the condition
      // full-expression: evaluate it into a hidden bool in an inner block so they are
      // released before either branch runs.
      const LocalId cond_local = add_local(
          interner_.intern("$cond" + std::to_string(match_counter_++)),
          types_.bool_type(), false, false, if_statement.span, false);
      hir::HirBlock condition_block;
      condition_block.stmts = std::move(condition_pending);
      condition_block.stmts.push_back(unit_.add_stmt(
          if_statement.span,
          hir::HirAssign{hir::HirPlace{cond_local, {}}, condition}));
      const HirStmtId condition_stmt =
          unit_.add_stmt(if_statement.condition->span, std::move(condition_block));
      const HirExprId condition_read = unit_.add_expr(
          types_.bool_type(), if_statement.condition->span,
          hir::HirPlaceRead{hir::HirPlace{cond_local, {}}});
      hir::HirBlock outer;
      outer.stmts.push_back(condition_stmt);
      outer.stmts.push_back(unit_.add_stmt(
          if_statement.span,
          hir::HirIf{condition_read, then_branch, else_branch}));
      return unit_.add_stmt(if_statement.span, std::move(outer));
    }
    case ast::NodeKind::WhileStmt: {
      const auto& while_statement = static_cast<const ast::WhileStmt&>(statement);
      const auto saved_pending = std::move(pending_stmts_);
      pending_stmts_.clear();
      const HirExprId condition = build_expr(*while_statement.condition, types_.bool_type());
      std::vector<HirStmtId> condition_pending = std::move(pending_stmts_);
      pending_stmts_ = std::move(saved_pending);
      if (!types_.is_bool(unit_.expr(condition).type) &&
          !types_.is_error(unit_.expr(condition).type)) {
        error(while_statement.condition->span, DiagId::SemaTypeMismatch,
              "'while' condition must be bool");
      }
      auto initial_init = initialized_locals_;
      const bool initial_term = flow_terminated_;
      HirStmtId body;
      ++loop_depth_;
      ++control_depth_;
      ++move_barrier_depth_;
      flow_terminated_ = false;
      if (while_statement.body) body = build_block(*while_statement.body);
      --move_barrier_depth_;
      --control_depth_;
      --loop_depth_;
      initialized_locals_ = std::move(initial_init);
      flow_terminated_ = initial_term;
      if (condition_pending.empty()) {
        return unit_.add_stmt(while_statement.span, hir::HirWhile{condition, body});
      }
      // Materialized parts of the condition belong at the loop head: re-run them before
      // every test, then break when the (now fully evaluated) condition is false. An
      // inner block scopes condition temporaries to that test so they are released before
      // the body runs.
      hir::HirBlock test_block;
      test_block.stmts = std::move(condition_pending);
      const HirExprId not_condition = unit_.add_expr(
          types_.bool_type(), while_statement.span,
          hir::HirUnary{UnaryOp::LogicalNot, condition});
      const HirStmtId break_stmt =
          unit_.add_stmt(while_statement.span, hir::HirBreak{});
      const HirStmtId break_block =
          unit_.add_stmt(while_statement.span, hir::HirBlock{{break_stmt}});
      test_block.stmts.push_back(unit_.add_stmt(
          while_statement.span, hir::HirIf{not_condition, break_block, HirStmtId{}}));
      const HirStmtId test_stmt =
          unit_.add_stmt(while_statement.span, std::move(test_block));
      std::vector<HirStmtId> loop_statements;
      loop_statements.push_back(test_stmt);
      if (body.valid()) loop_statements.push_back(body);
      const HirStmtId loop_body = unit_.add_stmt(
          while_statement.span, hir::HirBlock{std::move(loop_statements)});
      const HirExprId always = unit_.add_expr(
          types_.bool_type(), while_statement.span, hir::HirBoolLiteral{true});
      return unit_.add_stmt(while_statement.span, hir::HirWhile{always, loop_body});
    }
    case ast::NodeKind::ForStmt: {
      const auto& for_statement = static_cast<const ast::ForStmt&>(statement);
      auto saved_scope = scope_;
      scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
      scope_declared_.push_back({});
      const bool initial_term = flow_terminated_;
      HirStmtId init;
      if (for_statement.init != nullptr) init = build_stmt(*for_statement.init);
      auto after_init = initialized_locals_;
      flow_terminated_ = false;
      HirExprId condition;
      std::vector<HirStmtId> condition_pending;
      if (for_statement.condition != nullptr) {
        const auto saved_pending = std::move(pending_stmts_);
        pending_stmts_.clear();
        condition = build_expr(*for_statement.condition, types_.bool_type());
        condition_pending = std::move(pending_stmts_);
        pending_stmts_ = std::move(saved_pending);
        if (!types_.is_bool(unit_.expr(condition).type) &&
            !types_.is_error(unit_.expr(condition).type)) {
          error(for_statement.condition->span, DiagId::SemaTypeMismatch,
                "'for' condition must be bool");
        }
      }
      HirStmtId step;
      HirStmtId body;
      ++loop_depth_;
      ++control_depth_;
      ++move_barrier_depth_;
      if (for_statement.step != nullptr) step = build_stmt(*for_statement.step);
      if (for_statement.body != nullptr) body = build_block(*for_statement.body);
      --move_barrier_depth_;
      --control_depth_;
      --loop_depth_;
      scope_marks_.pop_back();
  scope_declared_.pop_back();
  scope_ = std::move(saved_scope);
      initialized_locals_ = std::move(after_init);
      flow_terminated_ = initial_term;
      if (!condition_pending.empty()) {
        hir::HirBlock test_block;
        test_block.stmts = std::move(condition_pending);
        const HirExprId not_condition = unit_.add_expr(
            types_.bool_type(), for_statement.span,
            hir::HirUnary{UnaryOp::LogicalNot, condition});
        const HirStmtId break_stmt =
            unit_.add_stmt(for_statement.span, hir::HirBreak{});
        const HirStmtId break_block =
            unit_.add_stmt(for_statement.span, hir::HirBlock{{break_stmt}});
        test_block.stmts.push_back(unit_.add_stmt(
            for_statement.span, hir::HirIf{not_condition, break_block, HirStmtId{}}));
        const HirStmtId test_stmt =
            unit_.add_stmt(for_statement.span, std::move(test_block));
        std::vector<HirStmtId> loop_statements;
        loop_statements.push_back(test_stmt);
        if (body.valid()) loop_statements.push_back(body);
        const HirStmtId loop_body = unit_.add_stmt(
            for_statement.span, hir::HirBlock{std::move(loop_statements)});
        condition = unit_.add_expr(
            types_.bool_type(), for_statement.span, hir::HirBoolLiteral{true});
        return unit_.add_stmt(for_statement.span,
                              hir::HirFor{init, condition, step, loop_body});
      }
      return unit_.add_stmt(for_statement.span,
                            hir::HirFor{init, condition, step, body});
    }
    case ast::NodeKind::BreakStmt: {
      flow_terminated_ = true;
      if (!para_loop_floors_.empty() && loop_depth_ == para_loop_floors_.back()) {
        error(statement.span, DiagId::SemaParaControl,
              "'break' cannot leave a 'para' section");
      } else if (loop_depth_ == 0) {
        error(statement.span, DiagId::SemaLoopControl, "'break' outside a loop");
      }
      return unit_.add_stmt(statement.span, hir::HirBreak{});
    }
    case ast::NodeKind::ContinueStmt: {
      flow_terminated_ = true;
      if (!para_loop_floors_.empty() && loop_depth_ == para_loop_floors_.back()) {
        error(statement.span, DiagId::SemaParaControl,
              "'continue' cannot leave a 'para' section");
      } else if (loop_depth_ == 0) {
        error(statement.span, DiagId::SemaLoopControl, "'continue' outside a loop");
      }
      return unit_.add_stmt(statement.span, hir::HirContinue{});
    }
    case ast::NodeKind::MatchStmt: {
      auto saved_init = initialized_locals_;
      const bool saved_term = flow_terminated_;
      const auto& match_statement = static_cast<const ast::MatchStmt&>(statement);
      const HirStmtId result =
          build_match(match_statement.scrutinee, match_statement.arms, match_statement.span);
      initialized_locals_ = std::move(saved_init);
      const auto branch_returns = [&](const ast::Stmt* stmt, const auto& self) -> bool {
        if (stmt == nullptr) return false;
        if (stmt->kind == ast::NodeKind::Return ||
            stmt->kind == ast::NodeKind::ThrowStmt) {
          return true;
        }
        if (stmt->kind == ast::NodeKind::Block) {
          const auto& block = static_cast<const ast::BlockStmt&>(*stmt);
          return !block.stmts.empty() && self(block.stmts.back(), self);
        }
        return false;
      };
      bool has_else = false;
      bool all_arms_terminate = !match_statement.arms.empty();
      for (const ast::MatchArmAst& arm : match_statement.arms) {
        if (arm.pattern == nullptr) has_else = true;
        const ast::Stmt* arm_body =
            arm.body != nullptr ? static_cast<const ast::Stmt*>(arm.body) : arm.single;
        if (!branch_returns(arm_body, branch_returns)) all_arms_terminate = false;
      }
      flow_terminated_ = saved_term || (has_else && all_arms_terminate);
      return result;
    }
    case ast::NodeKind::ForInStmt: {
      const auto& for_in = static_cast<const ast::ForInStmt&>(statement);
      if (for_in.is_para && for_in.para_value != nullptr) {
        const HirExprId value =
            build_parallel_para_for_expression(for_in, TypeId{}, statement.span);
        return unit_.add_stmt(statement.span, hir::HirExprStmt{value});
      }
      if (!for_in.is_para || !parallel_para_enabled()) {
        const HirStmtId result = build_for_in(for_in);
        if (for_in.is_para && result.valid()) parallel_stmts_.insert(result.value());
        return result;
      }
      if (single_threaded_) {
        error(statement.span, DiagId::SemaUnsupported,
              "'para for' is not available in single-threaded builds");
      }
      if (lock_depth_ > 0) {
        error(statement.span, DiagId::SemaUnsupported,
              "'para for' is not allowed inside 'lock'");
      }
      const LocalId list = add_local(
          interner_.intern("$para_for_list" + std::to_string(match_counter_++)),
          types_.pointer_to(types_.byte_type()), false, false, statement.span, false);
      ParaForContext context;
      context.list = list;
      context.loop = &for_in;
      para_for_ctx_ = std::move(context);
      const HirStmtId loop = build_for_in(for_in);
      para_for_ctx_.reset();
      if (!loop.valid()) return {};
      hir::HirBlock wrapper;
      wrapper.stmts.push_back(
          unit_.add_stmt(statement.span, hir::HirTaskListCreate{list}));
      wrapper.stmts.push_back(loop);
      wrapper.stmts.push_back(
          unit_.add_stmt(statement.span, hir::HirTaskListJoin{list}));
      const HirStmtId result = unit_.add_stmt(statement.span, std::move(wrapper));
      if (result.valid()) parallel_stmts_.insert(result.value());
      return result;
    }
    case ast::NodeKind::ThrowStmt: {
      const auto& thrown = static_cast<const ast::ThrowStmt&>(statement);
      flow_terminated_ = true;
      if (comptime_build_ != nullptr &&
          comptime_build_->exception_mode == ExceptionMode::None) {
        error(thrown.span, DiagId::EhDisabled,
              "'throw' is used but exceptions are disabled");
      }
      if (thrown.rethrow) {
        if (catch_depth_ == 0) {
          error(thrown.span, DiagId::SemaUnsupported,
                "'throw;' is only valid inside a catch block");
        }
        hir::HirThrow result{HirExprId{}, true, LocalId{}, LocalId{}};
        if (!catch_scopes_.empty()) {
          // Rethrow the exact captured handle and tag; this stays correct even if a nested
          // catch overwrites the runtime globals. Interface catches work because the raw
          // handle is captured alongside the dynamic binding.
          const CatchScope& scope = catch_scopes_.back();
          result.value_binding = scope.value;
          result.tag_binding = scope.tag;
        }
        return unit_.add_stmt(thrown.span, result);
      }
      const bool null_literal =
          thrown.value != nullptr && thrown.value->kind == ast::NodeKind::NullLiteral;
      if (null_literal) {
        error(thrown.span, DiagId::SemaThrowNull,
              "'throw null' is not allowed; throw a concrete error object");
      }
      const HirExprId value = build_expr(*thrown.value, TypeId{});
      const TypeId type = unit_.expr(value).type;
      const TypeId base = types_.unqualified(type);
      if (!null_literal) {
        if (!types_.is_class(base) && !types_.is_error(base) &&
            !types_.is_dynamic_interface(base)) {
          error(thrown.span, DiagId::SemaTypeMismatch,
                "thrown values must be class handles or dynamic interface values");
        } else if (types_.is_class(base) && types_.is_shared_class(base)) {
          // Exception objects keep the immutable class model (14 S14.1.R02); the exception
          // runtime releases the payload through the non-atomic class hook, so a shared
          // class payload would corrupt its atomic count and skip the gate/destructor.
          error(thrown.span, DiagId::SemaUnsupported,
                "a shared class cannot be thrown in 0.1");
        } else if (types_.is_class(base) &&
                   !class_conforms(base, types_.exception_interface_type())) {
          error(thrown.span, DiagId::ThrowNotThrowable,
                "thrown class must implement Exception");
        } else if (types_.is_class(base) && !types_.is_const_decl(base)) {
          error(thrown.span, DiagId::SemaThrowableNotConst,
                "a concrete exception must be declared as a 'const class'");
        }
      }
      return unit_.add_stmt(thrown.span, hir::HirThrow{value, false, LocalId{}, LocalId{}});
    }
    case ast::NodeKind::ParaStmt: {
      const auto& para = static_cast<const ast::ParaStmt&>(statement);
      if (lock_depth_ > 0) {
        error(statement.span, DiagId::SemaUnsupported,
              "'para' is not allowed inside 'lock'");
      }
      if (single_threaded_) {
        error(statement.span, DiagId::SemaUnsupported,
              "'para' is not available in single-threaded builds");
      }
      if (parallel_para_enabled()) {
        const HirStmtId result = build_parallel_para_statement(para, statement.span);
        if (result.valid()) parallel_stmts_.insert(result.value());
        return result;
      }
      hir::HirPara lowered;
      for (const ast::BlockStmt* section : para.sections) {
        std::unordered_set<std::uint32_t> captures;
        active_captures_ = &captures;
        capture_boundary_ = current_->locals.size();
        captured_this_ = false;
        para_loop_floors_.push_back(loop_depth_);
        ++para_section_depth_;
        lowered.sections.push_back(section != nullptr ? build_block(*section)
                                                      : HirStmtId{});
        --para_section_depth_;
        para_loop_floors_.pop_back();
        check_para_captures(statement.span);
      }
      const HirStmtId result = unit_.add_stmt(statement.span, std::move(lowered));
      if (result.valid()) parallel_stmts_.insert(result.value());
      return result;
    }
    case ast::NodeKind::TryStmt: {

      auto initial_init = initialized_locals_;

      const bool initial_term = flow_terminated_;

      const auto& try_stmt = static_cast<const ast::TryStmt&>(statement);
      if (comptime_build_ != nullptr &&
          comptime_build_->exception_mode == ExceptionMode::None) {
        error(statement.span, DiagId::EhDisabled,
              "'try' is used but exceptions are disabled");
      }

      hir::HirTry lowered;

      std::vector<TypeId> caught_types;

      // Lower catch types first: exhaustiveness decides whether exceptions can leave the

      // try, which the moved-ref guard needs before building the body.

      for (const ast::CatchClause& clause : try_stmt.catches) {

        TypeId type =
            clause.type != nullptr ? types_.unqualified(lower_type(*clause.type))
                                   : types_.error_type();
        if (types_.is_dynamic_interface(type)) type = types_.info(type).element;

        if (!types_.is_class(type) && !types_.is_interface(type) &&
            !types_.is_error(type)) {

          error(clause.span, DiagId::CatchTargetInvalid,

                "catch requires a class or interface type");

        } else if (types_.is_class(type) &&
                   !class_conforms(type, types_.exception_interface_type())) {
          error(clause.span, DiagId::CatchTargetInvalid,
                "catch class must implement Exception");
        } else if (types_.is_class(type) && !types_.is_const_decl(type)) {
          error(clause.span, DiagId::SemaThrowableNotConst,
                "a catch class must be a 'const class' exception");
        } else if (types_.is_class(type) && !is_throwable(type)) {

          error(clause.span, DiagId::CatchTargetInvalid,

                "catch class must implement Exception");

        }

        for (TypeId previous : caught_types) {

          if (previous == type) {

            error(clause.span, DiagId::CatchUnreachable,

                  "duplicate catch type");

          } else if (types_.is_class(type) && types_.is_interface(previous) &&

                     class_conforms(type, previous)) {

            error(clause.span, DiagId::CatchUnreachable,

                  "catch is unreachable: an earlier catch already handles this type");

          }

        }

        caught_types.push_back(type);

      }

      bool exhaustive = false;
      for (TypeId type : caught_types) {
        if (type == types_.exception_interface_type()) exhaustive = true;
      }

      ++control_depth_;

      ++move_barrier_depth_;

      if (exhaustive) ++exhaustive_try_depth_;

      lowered.body = try_stmt.body != nullptr ? build_block(*try_stmt.body) : HirStmtId{};

      if (exhaustive) --exhaustive_try_depth_;

      --move_barrier_depth_;

      --control_depth_;

      const auto body_moved = moved_places_;

      std::vector<std::unordered_set<std::string>> catch_moved;

      for (std::size_t i = 0; i < try_stmt.catches.size(); ++i) {

        const ast::CatchClause& clause = try_stmt.catches[i];

        if (clause.body != nullptr && clause.body->stmts.size() == 1 &&
            clause.body->stmts[0] != nullptr &&
            clause.body->stmts[0]->kind == ast::NodeKind::ThrowStmt &&
            static_cast<const ast::ThrowStmt*>(clause.body->stmts[0])->rethrow) {
          hint(clause.span, DiagId::WarnCatchRethrowOnly,
               "catch clause only rethrows; consider removing it");
        }

        const TypeId type = i < caught_types.size() ? caught_types[i]

                                                    : types_.error_type();

        initialized_locals_ = initial_init;

        const bool dynamic_binding = types_.is_interface(type);

        const TypeId binding_type =

            dynamic_binding ? types_.dynamic_interface_type(type) : type;

        // The catch binding and hidden exception locals live in the clause's own scope
        // (05 S05.2.R04.5) so the name neither shadows outer locals nor leaks past the catch.
        auto saved_scope = scope_;

        scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));

        scope_declared_.push_back({});

        const LocalId binding =

            add_local(clause.name, binding_type, false, false, clause.span);

        const LocalId exception_value = add_local(
            interner_.intern("$exc_value" + std::to_string(match_counter_++)),
            types_.pointer_to(types_.byte_type()), false, false, clause.span);

        const LocalId exception_tag = add_local(
            interner_.intern("$exc_tag" + std::to_string(match_counter_++)),
            types_.ulong_type(), false, false, clause.span);

        scope_[clause.name] = binding;

        moved_places_ = body_moved;

        ++catch_depth_;

        ++control_depth_;

        ++move_barrier_depth_;

        catch_scopes_.push_back({type, binding, exception_value, exception_tag,
                                 dynamic_binding});

        const HirStmtId body =

            clause.body != nullptr ? build_block(*clause.body) : HirStmtId{};

        catch_scopes_.pop_back();

        --move_barrier_depth_;

        --control_depth_;

        --catch_depth_;

        scope_marks_.pop_back();

        scope_declared_.pop_back();

        scope_ = std::move(saved_scope);

        catch_moved.push_back(std::move(moved_places_));

        lowered.catches.push_back(
            {type, binding, body, dynamic_binding, exception_value, exception_tag});

      }

      // Strict: both the normal body exit and every catch exit may leave values moved.

      moved_places_ = body_moved;

      for (const auto& state : catch_moved) {

        moved_places_.insert(state.begin(), state.end());

      }

      initialized_locals_ = std::move(initial_init);

      flow_terminated_ = initial_term;

      return unit_.add_stmt(try_stmt.span, std::move(lowered));

    }
    case ast::NodeKind::LockStmt: {
      const auto& lock_statement = static_cast<const ast::LockStmt&>(statement);
      if (current_is_lambda_) {
        error(statement.span, DiagId::SemaUnsupported,
              "'lock' is not allowed inside a lambda or delegate");
        return {};
      }
      if (para_section_depth_ > 0) {
        error(statement.span, DiagId::SemaUnsupported,
              "'lock' is not allowed inside a 'para' section");
        return {};
      }
      if (current_ == nullptr || current_->is_extension) {
        error(statement.span, DiagId::SemaUnsupported,
              "'lock' is not allowed in an extension method");
        return {};
      }
      if (current_->is_static_method || !current_this_.valid()) {
        error(statement.span, DiagId::SemaUnsupported,
              "'lock' requires a shared class instance method");
        return {};
      }
      if (current_->is_destructor) {
        error(statement.span, DiagId::SemaUnsupported,
              "'lock' is not allowed in a destructor");
        return {};
      }
      if (!types_.is_shared_class(current_method_owner_)) {
        error(statement.span, DiagId::SemaUnsupported,
              "'lock' requires a shared class instance method");
        return {};
      }
      const TypeId guard_type = types_.pointer_to(types_.byte_type());
      const LocalId guard{static_cast<std::uint32_t>(current_->locals.size())};
      current_->locals.push_back(
          {interner_.intern("$lock" + std::to_string(guard.value())), guard_type, false,
           false, statement.span, false});
      ++lock_depth_;
      HirStmtId body;
      if (lock_statement.body != nullptr) body = build_block(*lock_statement.body);
      --lock_depth_;
      return unit_.add_stmt(statement.span, hir::HirLock{guard, current_this_, body});
    }
    case ast::NodeKind::UnsafeStmt: {
      const auto& unsafe_statement = static_cast<const ast::UnsafeStmt&>(statement);
      if (!unsafe_statement.has_safety_comment) {
        error(statement.span, DiagId::UnsafeSafetyCommentMissing,
              "unsafe block requires a non-empty '// SAFETY:' comment");
      } else if (unsafe_statement.safety_comment_empty) {
        error(statement.span, DiagId::UnsafeSafetyCommentEmpty,
              "unsafe block's '// SAFETY:' comment must state why the preconditions hold");
      }
      if (unsafe_statement.body == nullptr || unsafe_statement.body->stmts.empty()) {
        hint(statement.span, DiagId::UnsafeUnused,
             "unsafe block contains no operations requiring unsafe");
      }
      HirStmtId body;
      ++unsafe_depth_;
      if (unsafe_statement.body != nullptr) body = build_block(*unsafe_statement.body);
      --unsafe_depth_;
      return unit_.add_stmt(
          statement.span,
          hir::HirUnsafeBlock{body, unsafe_statement.has_safety_comment});
    }
    case ast::NodeKind::AssignStmt: {
      return build_assignment(static_cast<const ast::AssignStmt&>(statement));
    }
    case ast::NodeKind::DeclStmt: {
      const auto& decl = static_cast<const ast::DeclStmt&>(statement);
      if (decl.is_auto) {
        if (decl.init == nullptr) {
          error(decl.span, DiagId::SemaMissingInitializer,
                "'auto' requires an initializer");
          return {};
        }
        const HirExprId init = build_expr(*decl.init, TypeId{});
        const TypeId type = unit_.expr(init).type;
        if (types_.is_error(type)) return {};
        // `auto` needs one concrete type: `null` is a literal, not a type (S02.3.R08).
        if (types_.is_null(type)) {
          error(decl.span, DiagId::SemaUnknownType, "cannot infer a type from 'null'");
          return {};
        }
        if (types_.is_void(type)) {
          error(decl.span, DiagId::SemaUnknownType, "cannot infer a type from a void value");
          return {};
        }
        return build_local_declaration(type, decl.is_const, decl.name, nullptr,
                                       decl.span, init, false, decl.init);
      }
      const TypeId type =
          decl.type != nullptr ? lower_type(*decl.type) : types_.error_type();
      std::vector<HirStmtId> declarations;
      const HirStmtId first = build_local_declaration(
          type, decl.is_const, decl.name, decl.init, decl.span, {}, decl.is_ref);
      if (first.valid()) declarations.push_back(first);
      for (const auto& [extra_name, extra_init] : decl.extra_declarators) {
        const HirStmtId extra = build_local_declaration(
            type, decl.is_const, extra_name, extra_init, decl.span, {}, decl.is_ref);
        if (extra.valid()) declarations.push_back(extra);
      }
      if (declarations.size() == 1) return declarations.front();
      return unit_.add_stmt(decl.span, hir::HirStmtGroup{std::move(declarations)});
    }
    default:
      error(statement.span, DiagId::SemaUnsupported, "this statement is not implemented yet");
      return {};
  }
}
}  // namespace muc
