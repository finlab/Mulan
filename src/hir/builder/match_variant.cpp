// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      variant-guarded match and `is`-pattern lowering
// not:       the general match dispatcher (match.cpp)
// pass:      sema → hir
// concept:   variant pattern lowering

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

HirStmtId HirBuilder::build_variant_guarded_match(
    const ast::Expr* scrutinee_expr, const std::vector<ast::MatchArmAst>& arms, Span span,
    HirExprId scrutinee, TypeId type, LocalId result_local, TypeId result_type) {
  const TypeInfo& info = types_.info(type);
  const bool moving_match =
      scrutinee_expr != nullptr && scrutinee_expr->kind == ast::NodeKind::Unary &&
      static_cast<const ast::UnaryExpr&>(*scrutinee_expr).op == ast::UnaryOp::Move;
  bool has_ref_payload = false;
  for (const ast::MatchArmAst& arm : arms) {
    if (arm.pattern == nullptr || arm.pattern->kind != ast::NodeKind::Call) continue;
    const auto& call = static_cast<const ast::CallExpr&>(*arm.pattern);
    for (const ast::Expr* argument : call.args) {
      if (argument->kind == ast::NodeKind::BindingRefExpr) has_ref_payload = true;
    }
  }
  std::optional<hir::HirPlace> ref_scrutinee;
  if (has_ref_payload) {
    if (place_capable_expr(*scrutinee_expr)) {
      ref_scrutinee = resolve_place(*scrutinee_expr);
    }
    if (!ref_scrutinee.has_value()) {
      const bool moved_scrutinee =
          scrutinee_expr->kind == ast::NodeKind::Unary &&
          static_cast<const ast::UnaryExpr&>(*scrutinee_expr).op == ast::UnaryOp::Move;
      error(span, DiagId::SemaUnsupported,
            moved_scrutinee
                ? "`match move` cannot use ref bindings"
                : "a guarded variant ref binding requires an addressable scrutinee");
    }
  }
  const LocalId temp = add_local(
      interner_.intern("$match_guard" + std::to_string(match_counter_++)), type,
      false, false, span);
  const HirStmtId init =
      unit_.add_stmt(span, hir::HirLocalDecl{temp, scrutinee});
  const LocalId done_local = add_local(
      interner_.intern("$match_done" + std::to_string(match_counter_++)),
      types_.bool_type(), false, false, span);
  const auto done_value = [&]() {
    return unit_.add_expr(types_.bool_type(), span,
                          hir::HirPlaceRead{hir::HirPlace{done_local, {}}});
  };
  const auto not_done = [&]() {
    return unit_.add_expr(types_.bool_type(), span,
                          hir::HirUnary{UnaryOp::LogicalNot, done_value()});
  };
  const auto mark_done = [&]() {
    const HirExprId truth = unit_.add_expr(types_.bool_type(), span,
                                           hir::HirBoolLiteral{true});
    return unit_.add_stmt(
        span,
        hir::HirAssign{hir::HirPlace{done_local, {}}, truth});
  };
  const auto with_and = [&](HirExprId left, HirExprId right) {
    return unit_.add_expr(types_.bool_type(), span,
                          hir::HirBinary{BinaryOp::LogicalAnd, left, right});
  };
  const auto payload_place = [&](std::uint32_t alternative, std::uint32_t position) {
    return hir::HirPlace{
        temp, {hir::HirProjection{hir::HirProjection::Kind::VariantPayload,
                                  HirExprId{}, alternative, position}}};
  };
  std::vector<HirStmtId> stmts{init};
  std::unordered_set<std::uint32_t> covered_alternatives;
  bool wildcard_unguarded = false;
  {
    const HirExprId false_value = unit_.add_expr(
        types_.bool_type(), span, hir::HirBoolLiteral{false});
    stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{done_local, {}}, false_value}));
  }
  for (const ast::MatchArmAst& arm : arms) {
    if (arm.pattern == nullptr) {
      if (arm.guard == nullptr) wildcard_unguarded = true;
      HirExprId condition = not_done();
      if (arm.guard != nullptr) condition = with_and(condition, build_expr(*arm.guard, types_.bool_type()));
      const HirStmtId body =
          build_match_arm_body(arm, result_local, result_type);
      hir::HirBlock wrapped;
      if (body.valid()) wrapped.stmts.push_back(body);
      wrapped.stmts.push_back(mark_done());
      stmts.push_back(unit_.add_stmt(
          arm.span, hir::HirIf{condition,
                               unit_.add_stmt(arm.span, std::move(wrapped)),
                               HirStmtId{}}));
      continue;
    }
    const ast::Expr* base = nullptr;
    const ast::FieldExpr* field_pattern = nullptr;
    const ast::CallExpr* call_pattern = nullptr;
    InternedString alternative_name{};
    bool have_name = false;
    if (arm.pattern->kind == ast::NodeKind::Field) {
      field_pattern = static_cast<const ast::FieldExpr*>(arm.pattern);
      base = field_pattern->base;
      alternative_name = field_pattern->field;
      have_name = true;
    } else if (arm.pattern->kind == ast::NodeKind::Identifier) {
      alternative_name = static_cast<const ast::IdentifierExpr&>(*arm.pattern).name;
      have_name = true;
    } else if (arm.pattern->kind == ast::NodeKind::Call) {
      call_pattern = static_cast<const ast::CallExpr*>(arm.pattern);
      if (call_pattern->callee->kind == ast::NodeKind::Field) {
        field_pattern = static_cast<const ast::FieldExpr*>(call_pattern->callee);
        base = field_pattern->base;
        alternative_name = field_pattern->field;
        have_name = true;
      } else if (call_pattern->callee->kind == ast::NodeKind::Identifier) {
        alternative_name =
            static_cast<const ast::IdentifierExpr&>(*call_pattern->callee).name;
        have_name = true;
      }
    }
    if (!have_name) {
      error(arm.span, DiagId::SemaUnsupported,
            "variant patterns must name an alternative");
      continue;
    }
    std::optional<std::uint32_t> alternative;
    for (std::size_t a = 0; a < info.alternatives.size(); ++a) {
      if (info.alternatives[a].name == interner_.view(alternative_name)) {
        alternative = static_cast<std::uint32_t>(a);
        break;
      }
    }
    if (!alternative.has_value()) {
      error(arm.span, DiagId::SemaUnknownName,
            "variant '" + info.name + "' has no alternative '" +
                std::string(interner_.view(alternative_name)) + "'");
      continue;
    }
    if (arm.guard == nullptr) covered_alternatives.insert(*alternative);
    if (base != nullptr &&
        (base->kind == ast::NodeKind::Identifier ||
         base->kind == ast::NodeKind::TypeName)) {
      // The scrutinee of an extension method is `const this`, so the pattern type and the
      // scrutinee type only have to agree up to top-level const.
      const auto pattern_type = variant_type_of_base(*base);
      if (!pattern_type.has_value() ||
          types_.unqualified(*pattern_type) != types_.unqualified(type)) {
        error(arm.span, DiagId::SemaTypeMismatch,
              "variant pattern names a different variant type");
      }
    }
    const VariantAlt& alt = info.alternatives[*alternative];
    const std::size_t binding_count =
        call_pattern != nullptr ? call_pattern->args.size() : 0;
    if (binding_count != alt.payload.size()) {
      error(arm.span, DiagId::SemaArgumentCount,
            "alternative '" + alt.name + "' expects " +
                std::to_string(alt.payload.size()) + " binding(s), got " +
                std::to_string(binding_count));
    }
    const HirExprId tag = unit_.add_expr(
        types_.int_type(), arm.span,
        hir::HirPlaceRead{hir::HirPlace{
            temp, {hir::HirProjection{hir::HirProjection::Kind::VariantTag,
                                      HirExprId{}, 0, 0}}}});
    const HirExprId tag_value = unit_.add_expr(
        types_.int_type(), arm.span, hir::HirIntLiteral{*alternative});
    const HirExprId tag_equal = unit_.add_expr(
        types_.bool_type(), arm.span,
        hir::HirBinary{BinaryOp::Equal, tag, tag_value});
    HirExprId condition = with_and(not_done(), tag_equal);
    const auto saved_scope = scope_;
    const auto saved_checked = checked_ref_bindings_;
    hir::HirBlock wrapped;
    bool skip_arm = false;
    for (std::size_t bindex = 0; bindex < binding_count && bindex < alt.payload.size();
         ++bindex) {
      const ast::Expr* argument = call_pattern->args[bindex];
      InternedString binding_name{};
      bool by_ref = false;
      bool const_ref = false;
      if (argument->kind == ast::NodeKind::BindingRefExpr) {
        const auto& ref = static_cast<const ast::BindingRefExpr&>(*argument);
        binding_name = ref.name;
        by_ref = true;
        const_ref = ref.is_const_ref;
        if (!ref_scrutinee.has_value()) {
          skip_arm = true;
          break;
        }
      } else if (argument->kind == ast::NodeKind::Identifier) {
        binding_name = static_cast<const ast::IdentifierExpr&>(*argument).name;
      } else {
        error(argument->span, DiagId::SemaUnsupported,
              "variant payload bindings must be identifiers or ref bindings");
        skip_arm = true;
        break;
      }
      if (interner_.view(binding_name) == "_") {
        // `_` discards the payload without binding or copying it.
        continue;
      }
      if (!by_ref) {
        // Binding by value copies the payload (03 S03.5.R06.3); a move-only payload
        // needs `match move`, and even then it must be movable.
        std::unordered_set<std::uint32_t> capability_seen;
        const TypeId payload_type = alt.payload[bindex];
        if (moving_match) {
          if (!type_movable(payload_type, capability_seen)) {
            error(argument->span, DiagId::SemaUnsupported,
                  "cannot move a non-movable variant payload out of the match");
            skip_arm = true;
            break;
          }
        } else if (!type_copyable(payload_type, capability_seen)) {
          error(argument->span, DiagId::SemaUnsupported,
                "cannot bind a non-copyable variant payload by value; use 'ref', "
                "'const ref', or 'match move'");
          skip_arm = true;
          break;
        }
      }
      hir::HirPlace source_place = payload_place(
          *alternative, static_cast<std::uint32_t>(bindex));
      if (by_ref && ref_scrutinee.has_value()) {
        source_place = *ref_scrutinee;
        source_place.projections.push_back(hir::HirProjection{
            hir::HirProjection::Kind::VariantPayload, HirExprId{}, *alternative,
            static_cast<std::uint32_t>(bindex)});
      }
      const TypeId binding_type = by_ref ? types_.pointer_to(alt.payload[bindex])
                                         : alt.payload[bindex];
      const LocalId local = add_local(binding_name, binding_type, false, const_ref,
                                      argument->span, by_ref);
      if (by_ref && ref_scrutinee.has_value()) {
        checked_ref_bindings_[local.value()] = {*ref_scrutinee, *alternative};
      }
      scope_[binding_name] = local;
      const HirExprId value =
          by_ref
              ? unit_.add_expr(binding_type, argument->span,
                               hir::HirAddressOf{source_place})
              : unit_.add_expr(binding_type, argument->span,
                               hir::HirPlaceRead{source_place});
      wrapped.stmts.push_back(
          unit_.add_stmt(argument->span, hir::HirLocalDecl{local, value}));
    }
    if (skip_arm) {
      scope_ = saved_scope;
      checked_ref_bindings_ = saved_checked;
      continue;
    }
    const HirStmtId body =
        build_match_arm_body(arm, result_local, result_type);
    if (arm.guard != nullptr) {
      const HirExprId guard = build_expr(*arm.guard, types_.bool_type());
      hir::HirBlock guarded;
      if (body.valid()) guarded.stmts.push_back(body);
      guarded.stmts.push_back(mark_done());
      wrapped.stmts.push_back(unit_.add_stmt(
          arm.span, hir::HirIf{guard,
                               unit_.add_stmt(arm.span, std::move(guarded)),
                               HirStmtId{}}));
    } else {
      if (body.valid()) wrapped.stmts.push_back(body);
      wrapped.stmts.push_back(mark_done());
    }
    scope_ = saved_scope;
    checked_ref_bindings_ = saved_checked;
    stmts.push_back(unit_.add_stmt(
        arm.span, hir::HirIf{condition,
                             unit_.add_stmt(arm.span, std::move(wrapped)),
                             HirStmtId{}}));
  }
  if (!wildcard_unguarded) {
    std::string missing;
    for (std::size_t a = 0; a < info.alternatives.size(); ++a) {
      if (covered_alternatives.contains(static_cast<std::uint32_t>(a))) continue;
      if (!missing.empty()) missing += ", ";
      missing += info.alternatives[a].name;
    }
    if (!missing.empty()) {
      error(span, DiagId::SemaNonExhaustive,
            "match on '" + info.name + "' is missing: " + missing);
    }
  }
  hir::HirBlock block;
  block.stmts = std::move(stmts);
  return unit_.add_stmt(span, std::move(block));
}

HirStmtId HirBuilder::build_is_pattern_if(const ast::IfStmt& statement) {
  const auto& is_expr = static_cast<const ast::IsExpr&>(*statement.condition);
  const HirExprId value = build_expr(*is_expr.value, TypeId{});
  const TypeId from = unit_.expr(value).type;

  // Variant alternative form: `v is Some(x)`.
  std::optional<std::uint32_t> alternative;
  if (types_.is_variant(from) && is_expr.type != nullptr &&
      is_expr.type->kind == ast::NodeKind::NamedType) {
    const auto& named = static_cast<const ast::NamedType&>(*is_expr.type);
    const std::string_view name = interner_.view(named.name);
    const TypeInfo& info = types_.info(from);
    for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
      if (info.alternatives[i].name == name) {
        alternative = static_cast<std::uint32_t>(i);
        break;
      }
    }
  }

  if (alternative.has_value()) {
    const VariantAlt& alt = types_.info(from).alternatives[*alternative];
    if (is_expr.bindings.size() != alt.payload.size()) {
      error(statement.condition->span, DiagId::SemaArgumentCount,
            "'is " + alt.name + "' binds " + std::to_string(alt.payload.size()) +
                " payload value(s), got " + std::to_string(is_expr.bindings.size()));
    }
    const LocalId temp = add_local(
        interner_.intern("$tmp_is" + std::to_string(match_counter_++)), from, false, false,
        statement.condition->span, false);
    bool hook_init = false;
    bool needs_hooks = member_hooks_needed(from, false, false);
    if (needs_hooks) {
      // The temp is an owned value: a borrowed place is copied through the derived copy
      // operation; a temporary transfers into the declaration below.
      if (std::holds_alternative<hir::HirPlaceRead>(unit_.expr(value).data)) {
        if (const auto hook = hook_for(from, false, false)) {
          pending_stmts_.push_back(unit_.add_stmt(
              statement.condition->span,
              hir::HirLocalDecl{temp, zero_expr(from, statement.condition->span)}));
          const HirExprId slot = unit_.add_expr(
              types_.pointer_to(from), statement.condition->span,
              hir::HirAddressOf{hir::HirPlace{temp, {}}});
          const HirExprId argument = ref_argument(value, *hook, statement.condition->span);
          const HirExprId call = unit_.add_expr(
              types_.void_type(), statement.condition->span,
              hir::HirCall{*hook, {slot, argument}});
          pending_stmts_.push_back(
              unit_.add_stmt(statement.condition->span, hir::HirExprStmt{call}));
          hook_init = true;
        } else {
          error(statement.condition->span, DiagId::SemaUnsupported,
                "this variant has no derived copy operation");
        }
      } else if (const auto* move = std::get_if<hir::HirMove>(&unit_.expr(value).data)) {
        // `move v is Alt(...)`: move-construct the owned temporary from v.
        const hir::HirPlace move_place = move->place;
        if (const auto hook = hook_for(from, true, false)) {
          unit_.expr(value).data = hir::HirPlaceRead{move_place};
          pending_stmts_.push_back(unit_.add_stmt(
              statement.condition->span,
              hir::HirLocalDecl{temp, zero_expr(from, statement.condition->span)}));
          const HirExprId slot = unit_.add_expr(
              types_.pointer_to(from), statement.condition->span,
              hir::HirAddressOf{hir::HirPlace{temp, {}}});
          const HirExprId argument = ref_argument(value, *hook, statement.condition->span);
          const HirExprId call = unit_.add_expr(
              types_.void_type(), statement.condition->span,
              hir::HirCall{*hook, {slot, argument}});
          pending_stmts_.push_back(
              unit_.add_stmt(statement.condition->span, hir::HirExprStmt{call}));
          hook_init = true;
        } else {
          error(statement.condition->span, DiagId::SemaUnsupported,
                "this variant has no derived move operation");
        }
      }
    }
    if (!hook_init) {
      pending_stmts_.push_back(unit_.add_stmt(statement.condition->span,
                                              hir::HirLocalDecl{temp, value}));
    }
    const auto tag_place = hir::HirPlace{
        temp, {hir::HirProjection{hir::HirProjection::Kind::VariantTag, HirExprId{}, 0}}};
    const HirExprId tag = unit_.add_expr(types_.int_type(), statement.condition->span,
                                         hir::HirPlaceRead{tag_place});
    const HirExprId alt_value = unit_.add_expr(
        types_.int_type(), statement.condition->span,
        hir::HirIntLiteral{*alternative});
    const HirExprId condition = unit_.add_expr(
        types_.bool_type(), statement.condition->span,
        hir::HirBinary{BinaryOp::Equal, tag, alt_value});
    hir::HirBlock then_block;
    const auto saved_scope = scope_;
    std::vector<std::pair<LocalId, TypeId>> owned_bindings;
    const bool moving_is =
        is_expr.value != nullptr && is_expr.value->kind == ast::NodeKind::Unary &&
        static_cast<const ast::UnaryExpr&>(*is_expr.value).op == ast::UnaryOp::Move;
    for (std::size_t b = 0;
         b < is_expr.bindings.size() && b < alt.payload.size(); ++b) {
      if (!is_expr.bindings[b].valid()) continue;
      if (interner_.view(is_expr.bindings[b]) == "_") continue;
      const TypeId payload_type = alt.payload[b];
      std::unordered_set<std::uint32_t> capability_seen;
      if (moving_is ? !type_movable(payload_type, capability_seen)
                    : !type_copyable(payload_type, capability_seen)) {
        error(statement.condition->span, DiagId::SemaUnsupported,
              moving_is
                  ? "cannot move a non-movable variant payload out of 'is'"
                  : "cannot bind a non-copyable variant payload by value; use match "
                    "with 'ref' or 'const ref'");
        continue;
      }
      const LocalId local = add_local(is_expr.bindings[b], payload_type, false, false,
                                      statement.condition->span, false);
      scope_[is_expr.bindings[b]] = local;
      owned_bindings.emplace_back(local, payload_type);
      const auto payload_place = hir::HirPlace{
          temp, {hir::HirProjection{hir::HirProjection::Kind::VariantPayload,
                                    HirExprId{}, *alternative,
                                    static_cast<std::uint32_t>(b)}}};
      const HirExprId read = unit_.add_expr(payload_type, statement.condition->span,
                                            hir::HirPlaceRead{payload_place});
      then_block.stmts.push_back(unit_.add_stmt(
          statement.condition->span, hir::HirLocalDecl{local, read}));
    }
    ++control_depth_;
    if (statement.then_branch != nullptr) {
      for (const ast::Stmt* child : statement.then_branch->stmts) {
        const HirStmtId id = build_stmt(*child);
        if (id.valid()) then_block.stmts.push_back(id);
      }
    }
    --control_depth_;
    // The bound payload owns a reference for the duration of the branch.
    for (const auto& [local, type] : owned_bindings) {
      then_block.stmts.push_back(unit_.add_stmt(
          statement.condition->span,
          hir::HirAssign{hir::HirPlace{local, {}}, zero_expr(type, statement.condition->span)}));
    }
    scope_ = saved_scope;
    const HirStmtId then_id =
        unit_.add_stmt(statement.condition->span, std::move(then_block));
    HirStmtId else_id;
    if (statement.else_branch != nullptr) {
      ++control_depth_;
      else_id = build_stmt(*statement.else_branch);
      --control_depth_;
    }
    return unit_.add_stmt(statement.span, hir::HirIf{condition, then_id, else_id});
  }

  // Class/interface test-and-bind: `o is C c`.
  const TypeId target =
      is_expr.type != nullptr ? lower_type(*is_expr.type) : types_.error_type();
  if (types_.is_interface_value(from) &&
      (types_.is_class(target) || types_.is_interface(target))) {
    // The value feeds both the test and the binding: materialize it once.
    const LocalId temp = add_local(
        interner_.intern("$tmp_is" + std::to_string(match_counter_++)), from, false, false,
        statement.condition->span, false);
    pending_stmts_.push_back(unit_.add_stmt(statement.condition->span,
                                            hir::HirLocalDecl{temp, value}));
    const auto read_value = [&]() {
      return unit_.add_expr(from, statement.condition->span,
                            hir::HirPlaceRead{hir::HirPlace{temp, {}}});
    };
    const HirExprId condition =
        unit_.add_expr(types_.bool_type(), statement.condition->span,
                       hir::HirDynamicIs{read_value(), target});
    hir::HirBlock then_block;
    const auto saved_scope = scope_;
    LocalId bound_local{};
    if (!is_expr.bindings.empty() && is_expr.bindings.front().valid()) {
      const LocalId local = add_local(is_expr.bindings.front(), target, false, false,
                                      statement.condition->span, false);
      bound_local = local;
      scope_[is_expr.bindings.front()] = local;
      const HirExprId bound =
          types_.is_class(target)
              ? unit_.add_expr(target, statement.condition->span,
                               hir::HirDynamicCast{read_value(), target})
              : read_value();  // an interface view is the same value
      then_block.stmts.push_back(unit_.add_stmt(
          statement.condition->span, hir::HirLocalDecl{local, bound}));
    }
    ++control_depth_;
    if (statement.then_branch != nullptr) {
      for (const ast::Stmt* child : statement.then_branch->stmts) {
        const HirStmtId id = build_stmt(*child);
        if (id.valid()) then_block.stmts.push_back(id);
      }
    }
    --control_depth_;
    if (bound_local.valid()) {
      // The narrowed view owns a reference for the duration of the branch.
      then_block.stmts.push_back(unit_.add_stmt(
          statement.condition->span,
          hir::HirAssign{hir::HirPlace{bound_local, {}},
                         zero_expr(target, statement.condition->span)}));
    }
    scope_ = saved_scope;
    const HirStmtId then_id =
        unit_.add_stmt(statement.condition->span, std::move(then_block));
    HirStmtId else_id;
    if (statement.else_branch != nullptr) {
      ++control_depth_;
      else_id = build_stmt(*statement.else_branch);
      --control_depth_;
    }
    return unit_.add_stmt(statement.span, hir::HirIf{condition, then_id, else_id});
  }

  error(statement.condition->span, DiagId::SemaUnsupported,
        "'is' bindings require a variant alternative or a class/interface target");
  return {};
}

HirStmtId HirBuilder::build_match_arm_body(const ast::MatchArmAst& arm,
                                           LocalId result_local, TypeId result_type) {
  if (!result_local.valid()) {
    return arm.body != nullptr ? build_block(*arm.body) : HirStmtId{};
  }
  if (arm.value == nullptr) return HirStmtId{};
  std::vector<HirStmtId> saved_pending = std::move(pending_stmts_);
  pending_stmts_.clear();
  HirExprId value = build_expr(*arm.value, result_type);
  std::vector<HirStmtId> local_pending = std::move(pending_stmts_);
  pending_stmts_ = std::move(saved_pending);
  if (!value.valid()) return HirStmtId{};
  hir::HirBlock block;
  block.stmts = std::move(local_pending);
  block.stmts.push_back(unit_.add_stmt(
      arm.span, hir::HirAssign{hir::HirPlace{result_local, {}}, value}));
  return unit_.add_stmt(arm.span, std::move(block));
}

HirExprId HirBuilder::build_match_expression(const ast::MatchExpr& expr,
                                             TypeId expected) {
  TypeId result_type = expected;
  if (!result_type.valid() || types_.is_error(result_type) || types_.is_void(result_type)) {
    result_type = TypeId{};
    for (const ast::MatchArmAst& arm : expr.arms) {
      if (arm.value == nullptr) continue;
      if (const auto type = guess_expr_type(*arm.value); type.has_value()) {
        result_type = *type;
        break;
      }
    }
  }
  if (!result_type.valid() || types_.is_error(result_type) || types_.is_void(result_type)) {
    error(expr.span, DiagId::SemaTypeMismatch,
          "cannot infer the type of a match expression");
    return make_error(expr.span);
  }
  const LocalId result = add_local(
      interner_.intern("$match" + std::to_string(match_counter_++)), result_type,
      false, false, expr.span, false);
  pending_stmts_.push_back(unit_.add_stmt(
      expr.span, hir::HirLocalDecl{result, zero_expr(result_type, expr.span)}));
  const HirStmtId match_statement =
      build_match(expr.scrutinee, expr.arms, expr.span, result, result_type);
  if (!match_statement.valid()) return make_error(expr.span);
  pending_stmts_.push_back(match_statement);
  return unit_.add_expr(result_type, expr.span,
                        hir::HirPlaceRead{hir::HirPlace{result, {}}});
}
}  // namespace muc
