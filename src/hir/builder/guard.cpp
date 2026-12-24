// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      std.sync guard root binding, escape checks, and guard storage restrictions
// not:       guard API implementation (libs/std/sync.mu) or sync runtime
// pass:      sema → hir
// concept:   guard root binding (16 S16.1.R07)

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"

namespace muc {

using namespace hir_detail;

bool HirBuilder::is_sync_guard_type(TypeId type) const {
  if (!types_.valid(type) || types_.is_error(type)) return false;
  if (std_generic_type_argument(type, "std.sync", "MutexGuard")) return true;
  if (std_generic_type_argument(type, "std.sync", "SpinLockGuard")) return true;
  if (std_generic_type_argument(type, "std.sync", "RwLockReadGuard")) return true;
  if (std_generic_type_argument(type, "std.sync", "RwLockWriteGuard")) return true;
  return false;
}

bool HirBuilder::type_contains_sync_guard(TypeId type) const {
  if (!types_.valid(type) || types_.is_error(type)) return false;
  std::vector<TypeId> work;
  work.push_back(type);
  std::unordered_set<std::uint32_t> seen;
  while (!work.empty()) {
    const TypeId current = types_.unqualified(work.back());
    work.pop_back();
    if (!types_.valid(current) || types_.is_error(current)) continue;
    if (is_sync_guard_type(current)) return true;
    if (!seen.insert(current.value()).second) continue;
    if (const auto boxed = std_generic_type_argument(current, "std.core.utils", "Box")) {
      work.push_back(*boxed);
      continue;
    }
    switch (types_.kind(current)) {
      case TypeKind::Struct:
      case TypeKind::Union:
      case TypeKind::Class:
        for (const StructField& field : types_.info(current).fields) {
          work.push_back(field.type);
        }
        break;
      case TypeKind::Variant:
        for (const VariantAlt& alt : types_.info(current).alternatives) {
          for (TypeId payload : alt.payload) work.push_back(payload);
        }
        break;
      case TypeKind::Array:
      case TypeKind::DynamicArray:
        if (types_.info(current).element.valid()) {
          work.push_back(types_.info(current).element);
        }
        break;
      default: break;
    }
  }
  return false;
}

std::optional<LocalId> HirBuilder::guard_root_of_local(LocalId local) const {
  for (auto it = active_local_borrows_.rbegin(); it != active_local_borrows_.rend();
       ++it) {
    if (!it->is_guard || it->disabled) continue;
    if (it->ref_local == local && it->root_local.valid()) return it->root_local;
  }
  return std::nullopt;
}

void HirBuilder::bind_guard_root(LocalId guard_local, LocalId root, Span span) {
  if (current_ == nullptr || !guard_local.valid() || !root.valid() ||
      guard_local.value() >= current_->locals.size() ||
      root.value() >= current_->locals.size()) {
    return;
  }
  std::optional<std::size_t> placeholder_index;
  for (std::size_t i = active_local_borrows_.size(); i > 0; --i) {
    LocalBorrow& borrow = active_local_borrows_[i - 1];
    if (!borrow.is_guard || borrow.disabled) continue;
    if (borrow.ref_local != guard_local) continue;
    if (borrow.root_local.valid()) {
      if (borrow.root_local == root) return;
      error(span, DiagId::SyncGuardEscape,
            "cannot rebind sync guard '" +
                std::string(interner_.view(current_->locals[guard_local.value()].name)) +
                "' to a different root");
      return;
    }
    if (!placeholder_index.has_value()) placeholder_index = i - 1;
  }
  const auto root_depth = local_block_depth_.find(root.value());
  const auto guard_depth = local_block_depth_.find(guard_local.value());
  if (root_depth != local_block_depth_.end() &&
      guard_depth != local_block_depth_.end() &&
      root_depth->second > guard_depth->second) {
    error(span, DiagId::SyncGuardEscape,
          "sync guard '" +
              std::string(interner_.view(current_->locals[guard_local.value()].name)) +
              "' would outlive its root '" +
              std::string(interner_.view(current_->locals[root.value()].name)) + "'");
    return;
  }
  if (placeholder_index.has_value()) {
    active_local_borrows_[*placeholder_index].root_local = root;
  } else {
    active_local_borrows_.push_back(
        LocalBorrow{guard_local, root, false, /*is_guard=*/true, /*disabled=*/false});
  }
}

void HirBuilder::release_guard_root(LocalId guard_local) {
  for (LocalBorrow& borrow : active_local_borrows_) {
    if (borrow.is_guard && !borrow.disabled && borrow.ref_local == guard_local) {
      borrow.root_local = LocalId{};
    }
  }
}

namespace {

const ast::Expr* unwrap_paren(const ast::Expr* expr) {
  while (expr != nullptr && expr->kind == ast::NodeKind::Paren) {
    expr = static_cast<const ast::ParenExpr*>(expr)->inner;
  }
  return expr;
}

}  // namespace

HirBuilder::GuardRootInfo HirBuilder::guard_root_of_expr(const ast::Expr& expr,
                                                        Span span) {
  (void)span;
  const auto root_of = [&](const ast::Expr& node, auto&& self) -> GuardRootInfo {
    switch (node.kind) {
      case ast::NodeKind::Paren: {
        const auto& paren = static_cast<const ast::ParenExpr&>(node);
        return paren.inner != nullptr ? self(*paren.inner, self) : GuardRootInfo{};
      }
      case ast::NodeKind::Identifier: {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(node);
        if (const auto local = find_local(identifier.name); local.has_value()) {
          if (const auto bound = guard_root_of_local(*local); bound.has_value()) {
            return GuardRootInfo{*bound, LocalId{}};
          }
          const hir::HirLocal& info = current_->locals[local->value()];
          if (type_contains_sync_guard(info.type)) {
            // An opaque guard value (parameter, match binding, payload) owns no tracked
            // root in this frame; only bindings introduced from a root expression are
            // tracked.
            return GuardRootInfo{};
          }
          const TypeId base = types_.unqualified(info.type);
          const bool candidate =
              info.is_ref || info.mode == hir::ParamMode::Ref ||
              info.mode == hir::ParamMode::ConstRef || types_.is_struct(base) ||
              types_.is_class(base) || types_.is_dynamic_array(base) ||
              types_.kind(base) == TypeKind::Array;
          if (candidate) {
            return GuardRootInfo{effective_ref_root(*local), LocalId{}};
          }
          return GuardRootInfo{};
        }
        if (current_this_.valid() && types_.valid(current_method_owner_)) {
          const TypeId owner = types_.unqualified(current_method_owner_);
          if (types_.is_struct(owner) || types_.is_class(owner)) {
            for (const StructField& field : types_.info(owner).fields) {
              if (field.name == interner_.view(identifier.name)) {
                return GuardRootInfo{effective_ref_root(current_this_), LocalId{}};
              }
            }
          }
        }
        return GuardRootInfo{};
      }
      case ast::NodeKind::This:
        if (!current_this_.valid()) return GuardRootInfo{};
        return GuardRootInfo{effective_ref_root(current_this_), LocalId{}};
      case ast::NodeKind::Unary: {
        const auto& unary = static_cast<const ast::UnaryExpr&>(node);
        if (unary.operand == nullptr) return GuardRootInfo{};
        if (unary.op == UnaryOp::Deref) return self(*unary.operand, self);
        if (unary.op != UnaryOp::Move) return GuardRootInfo{};
        GuardRootInfo info = self(*unary.operand, self);
        if (const ast::Expr* inner = unwrap_paren(unary.operand);
            inner != nullptr && inner->kind == ast::NodeKind::Identifier) {
          const auto& identifier = static_cast<const ast::IdentifierExpr&>(*inner);
          if (const auto local = find_local(identifier.name);
              local.has_value() && guard_root_of_local(*local).has_value()) {
            info.consumed = *local;
          }
        }
        return info;
      }
      case ast::NodeKind::Field: {
        const auto& field = static_cast<const ast::FieldExpr&>(node);
        return field.base != nullptr ? self(*field.base, self) : GuardRootInfo{};
      }
      case ast::NodeKind::Index: {
        const auto& index = static_cast<const ast::IndexExpr&>(node);
        return index.base != nullptr ? self(*index.base, self) : GuardRootInfo{};
      }
      case ast::NodeKind::Call: {
        const auto& call = static_cast<const ast::CallExpr&>(node);
        GuardRootInfo result;
        // Arguments come first: Condvar::wait returns a guard rooted in its guard
        // argument, not in the condvar receiver. Helpers returning a guard inherit the
        // root of their root-bearing argument.
        for (const ast::Expr* arg : call.args) {
          if (arg == nullptr) continue;
          GuardRootInfo arg_root = self(*arg, self);
          if (arg_root.root.valid()) {
            result = arg_root;
            break;
          }
        }
        const ast::FieldExpr* member = nullptr;
        std::string_view callee_name;
        if (call.callee != nullptr && call.callee->kind == ast::NodeKind::Field) {
          member = static_cast<const ast::FieldExpr*>(call.callee);
          callee_name = interner_.view(member->field);
          if (!result.root.valid() && member->base != nullptr) {
            result = self(*member->base, self);
          }
        } else if (call.callee != nullptr &&
                   call.callee->kind == ast::NodeKind::Identifier) {
          const auto& identifier =
              static_cast<const ast::IdentifierExpr&>(*call.callee);
          callee_name = interner_.view(identifier.name);
          if (!result.root.valid() && current_this_.valid() &&
              types_.valid(current_method_owner_) &&
              find_method(types_.unqualified(current_method_owner_), identifier.name)
                  .has_value()) {
            result.root = effective_ref_root(current_this_);
          }
        }
        if (callee_name == "wait") {
          for (const ast::Expr* arg : call.args) {
            const ast::Expr* inner = unwrap_paren(arg);
            if (inner == nullptr || inner->kind != ast::NodeKind::Identifier) continue;
            const auto& identifier = static_cast<const ast::IdentifierExpr&>(*inner);
            if (const auto local = find_local(identifier.name);
                local.has_value() && guard_root_of_local(*local).has_value()) {
              if (!result.root.valid()) result.root = *guard_root_of_local(*local);
              result.consumed = *local;
              break;
            }
          }
        } else if (callee_name == "unwrap" || callee_name == "expect") {
          const ast::Expr* recv = member != nullptr ? member->base : nullptr;
          recv = unwrap_paren(recv);
          if (recv != nullptr && recv->kind == ast::NodeKind::Identifier) {
            const auto& identifier = static_cast<const ast::IdentifierExpr&>(*recv);
            if (const auto local = find_local(identifier.name);
                local.has_value() && guard_root_of_local(*local).has_value()) {
              if (!result.root.valid()) result.root = *guard_root_of_local(*local);
              result.consumed = *local;
            }
          }
        }
        return result;
      }
      default:
        return GuardRootInfo{};
    }
  };
  return root_of(expr, root_of);
}

void HirBuilder::check_guard_root_stable(const hir::HirPlace& place, Span span,
                                         const char* action) {
  if (current_ == nullptr || !place.local.valid() ||
      place.local.value() >= current_->locals.size()) {
    return;
  }
  const LocalId root = effective_ref_root(place.local);
  for (const LocalBorrow& borrow : active_local_borrows_) {
    if (!borrow.is_guard || borrow.disabled) continue;
    if (borrow.root_local != root) continue;
    const std::string root_name(interner_.view(current_->locals[root.value()].name));
    const std::string guard_name(
        interner_.view(current_->locals[borrow.ref_local.value()].name));
    error(span, DiagId::SyncGuardEscape,
          "cannot " + std::string(action) + " '" + root_name +
              "' while sync guard '" + guard_name + "' is alive");
    return;
  }
}

void HirBuilder::bind_declared_guard(LocalId guard_local, TypeId type,
                                     const ast::Expr* root_expr, Span span) {
  if (!type_contains_sync_guard(type)) return;
  const TypeId base = types_.unqualified(type);
  if (types_.kind(base) == TypeKind::Array || types_.is_dynamic_array(base)) {
    error(span, DiagId::SyncGuardEscape,
          "a sync guard cannot be stored in an array");
    return;
  }
  const bool direct = is_sync_guard_type(type);
  const auto ensure_placeholder = [&]() {
    for (const LocalBorrow& borrow : active_local_borrows_) {
      if (borrow.is_guard && !borrow.disabled && borrow.ref_local == guard_local) return;
    }
    active_local_borrows_.push_back(
        LocalBorrow{guard_local, LocalId{}, false, /*is_guard=*/true, /*disabled=*/false});
  };
  if (root_expr == nullptr) {
    if (direct && unsafe_depth_ == 0) {
      error(span, DiagId::SyncGuardEscape,
            "cannot determine the root of sync guard '" +
                std::string(interner_.view(current_->locals[guard_local.value()].name)) +
                "'");
    } else {
      ensure_placeholder();
    }
    return;
  }
  const GuardRootInfo info = guard_root_of_expr(*root_expr, span);
  if (!info.root.valid()) {
    if (direct && unsafe_depth_ == 0) {
      error(span, DiagId::SyncGuardEscape,
            "cannot determine the root of sync guard '" +
                std::string(interner_.view(current_->locals[guard_local.value()].name)) +
                "'");
    } else {
      ensure_placeholder();
    }
    return;
  }
  bind_guard_root(guard_local, info.root, span);
  if (info.consumed.valid() && info.consumed != guard_local) {
    release_guard_root(info.consumed);
  }
}

void HirBuilder::bind_assigned_guard(LocalId guard_local, TypeId type,
                                     const ast::Expr& value, Span span) {
  if (!type_contains_sync_guard(type)) return;
  const ast::Expr* inner = unwrap_paren(&value);
  bool is_none = false;
  if (inner != nullptr && inner->kind == ast::NodeKind::Identifier) {
    is_none = interner_.view(
                  static_cast<const ast::IdentifierExpr&>(*inner).name) == "None";
  } else if (inner != nullptr && inner->kind == ast::NodeKind::Call) {
    const auto& call = static_cast<const ast::CallExpr&>(*inner);
    if (call.callee != nullptr && call.callee->kind == ast::NodeKind::Identifier) {
      is_none = interner_.view(
                    static_cast<const ast::IdentifierExpr&>(*call.callee).name) == "None";
    }
  }
  if (is_none) {
    release_guard_root(guard_local);
    return;
  }
  const auto existing = guard_root_of_local(guard_local);
  const GuardRootInfo info = guard_root_of_expr(value, span);
  if (!info.root.valid()) {
    if (is_sync_guard_type(type) && unsafe_depth_ == 0) {
      error(span, DiagId::SyncGuardEscape,
            "cannot determine the root of sync guard '" +
                std::string(interner_.view(current_->locals[guard_local.value()].name)) +
                "'");
    }
    return;
  }
  if (existing.has_value() && *existing != info.root) {
    error(span, DiagId::SyncGuardEscape,
          "cannot rebind sync guard '" +
              std::string(interner_.view(current_->locals[guard_local.value()].name)) +
              "' to a different root");
    return;
  }
  if (!existing.has_value()) bind_guard_root(guard_local, info.root, span);
  if (info.consumed.valid() && info.consumed != guard_local) {
    release_guard_root(info.consumed);
  }
}

void HirBuilder::check_guard_return_root(TypeId returned_type, const ast::Expr* value,
                                         Span span) {
  if (value == nullptr || !type_contains_sync_guard(returned_type)) return;
  const GuardRootInfo info = guard_root_of_expr(*value, span);
  if (!info.root.valid()) {
    if (unsafe_depth_ > 0 || !is_sync_guard_type(returned_type)) return;
    const auto opaque_guard = [&](const ast::Expr* node, auto&& self) -> bool {
      node = unwrap_paren(node);
      if (node == nullptr) return false;
      if (node->kind == ast::NodeKind::Identifier) {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(*node);
        if (const auto local = find_local(identifier.name); local.has_value()) {
          return type_contains_sync_guard(current_->locals[local->value()].type);
        }
        return false;
      }
      if (node->kind == ast::NodeKind::Unary) {
        const auto& unary = static_cast<const ast::UnaryExpr&>(*node);
        return unary.op == UnaryOp::Move && self(unary.operand, self);
      }
      if (node->kind == ast::NodeKind::Call) {
        const auto& call = static_cast<const ast::CallExpr&>(*node);
        if (call.callee != nullptr && call.callee->kind == ast::NodeKind::Field) {
          const auto& member = static_cast<const ast::FieldExpr&>(*call.callee);
          const std::string_view name = interner_.view(member.field);
          if (name == "unwrap" || name == "expect") {
            return self(member.base, self);
          }
        }
      }
      return false;
    };
    if (opaque_guard(value, opaque_guard)) return;
    error(span, DiagId::SyncGuardEscape,
          "cannot determine the root of a returned sync guard");
    return;
  }
  const LocalId root = info.root;
  if (root == current_this_) return;
  if (root.valid() && root.value() < current_->locals.size()) {
    const hir::HirLocal& local = current_->locals[root.value()];
    if (local.mode == hir::ParamMode::Ref ||
        local.mode == hir::ParamMode::ConstRef) {
      return;
    }
    if (local.is_param && type_contains_sync_guard(local.type)) return;
  }
  const std::string root_name = root.valid() && root.value() < current_->locals.size()
                                    ? std::string(interner_.view(
                                          current_->locals[root.value()].name))
                                    : std::string("<temporary>");
  error(span, DiagId::SyncGuardEscape,
        "a sync guard cannot escape the scope of root '" + root_name + "'");
}

void HirBuilder::check_guard_storage_type(TypeId type, Span span, const char* context) {
  if (!type_contains_sync_guard(type)) return;
  error(span, DiagId::SyncGuardEscape,
        std::string("a sync guard cannot be stored in ") + context);
}

}  // namespace muc
