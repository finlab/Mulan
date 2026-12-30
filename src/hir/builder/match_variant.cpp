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
  const TypeId base_type = types_.unqualified(type);
  const bool scrutinee_const = types_.is_const(type);
  const bool moving_match =
      scrutinee_expr != nullptr && scrutinee_expr->kind == ast::NodeKind::Unary &&
      static_cast<const ast::UnaryExpr&>(*scrutinee_expr).op == ast::UnaryOp::Move;
  struct GuardedPayloadPattern {
    enum class Kind { Binding, RefBinding, Wildcard, Nested } kind = Kind::Binding;
    InternedString name{};
    bool const_ref = false;
    std::size_t nested = 0;
    Span span{};
  };
  struct GuardedPatternNode {
    std::uint32_t alternative = 0;
    std::vector<GuardedPayloadPattern> payload;
  };
  std::vector<GuardedPatternNode> pattern_nodes;

  std::function<bool(const ast::Expr&)> pattern_has_ref = [&](const ast::Expr& pattern) {
    if (pattern.kind != ast::NodeKind::Call) return false;
    const auto& call = static_cast<const ast::CallExpr&>(pattern);
    for (const ast::Expr* argument : call.args) {
      if (argument == nullptr) continue;
      if (argument->kind == ast::NodeKind::BindingRefExpr) return true;
      if (argument->kind == ast::NodeKind::Call && pattern_has_ref(*argument)) return true;
    }
    return false;
  };
  bool has_ref_payload = false;
  for (const ast::MatchArmAst& arm : arms) {
    if (arm.pattern != nullptr && pattern_has_ref(*arm.pattern)) {
      has_ref_payload = true;
      break;
    }
  }
  std::optional<hir::HirPlace> ref_scrutinee;
  if (has_ref_payload) {
    if (scrutinee_expr != nullptr && place_capable_expr(*scrutinee_expr)) {
      ref_scrutinee = resolve_place(*scrutinee_expr);
    }
    if (!ref_scrutinee.has_value()) {
      const bool moved_scrutinee =
          scrutinee_expr != nullptr && scrutinee_expr->kind == ast::NodeKind::Unary &&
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
  std::vector<HirStmtId> match_init;
  if (member_hooks_needed(type, false, false) ||
      member_hooks_needed(type, true, false)) {
    // The owned scrutinee copy runs the variant's copy/move hook instead of a bit-wise
    // declaration copy that would share hook-bearing payloads with the source.
    const bool moving = moving_match || move_exprs_.contains(scrutinee.value()) ||
                        std::holds_alternative<hir::HirMove>(unit_.expr(scrutinee).data);
    match_init.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{temp, zero_expr(type, span)}));
    emit_fresh_init(match_init, hir::HirPlace{temp, {}}, scrutinee, type, moving, span);
  } else {
    match_init.push_back(
        unit_.add_stmt(span, hir::HirLocalDecl{temp, scrutinee}));
  }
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
  const auto payload_place = [](hir::HirPlace parent, std::uint32_t alternative,
                                std::uint32_t position) {
    parent.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::VariantPayload, HirExprId{}, alternative, position});
    return parent;
  };
  std::vector<HirStmtId> stmts = std::move(match_init);
  bool wildcard_unguarded = false;
  {
    const HirExprId false_value = unit_.add_expr(
        types_.bool_type(), span, hir::HirBoolLiteral{false});
    stmts.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{done_local, {}}, false_value}));
  }

  const std::function<std::optional<std::size_t>(const ast::Expr&, TypeId)>
      parse_pattern = [&](const ast::Expr& pattern, TypeId expected_type)
      -> std::optional<std::size_t> {
    const TypeId expected_base = types_.unqualified(expected_type);
    if (!types_.is_variant(expected_base)) {
      error(pattern.span, DiagId::SemaTypeMismatch,
            "nested variant pattern requires a variant payload");
      return std::nullopt;
    }
    const ast::Expr* base = nullptr;
    const ast::CallExpr* call_pattern = nullptr;
    InternedString alternative_name{};
    bool have_name = false;
    if (pattern.kind == ast::NodeKind::Field) {
      const auto& field = static_cast<const ast::FieldExpr&>(pattern);
      base = field.base;
      alternative_name = field.field;
      have_name = true;
    } else if (pattern.kind == ast::NodeKind::Identifier) {
      alternative_name = static_cast<const ast::IdentifierExpr&>(pattern).name;
      have_name = true;
    } else if (pattern.kind == ast::NodeKind::Call) {
      call_pattern = static_cast<const ast::CallExpr*>(&pattern);
      if (call_pattern->callee->kind == ast::NodeKind::Field) {
        const auto& field = static_cast<const ast::FieldExpr&>(*call_pattern->callee);
        base = field.base;
        alternative_name = field.field;
        have_name = true;
      } else if (call_pattern->callee->kind == ast::NodeKind::Identifier) {
        alternative_name =
            static_cast<const ast::IdentifierExpr&>(*call_pattern->callee).name;
        have_name = true;
      }
    }
    if (!have_name) {
      error(pattern.span, DiagId::SemaUnsupported,
            "variant patterns must name an alternative");
      return std::nullopt;
    }
    if (base != nullptr &&
        (base->kind == ast::NodeKind::Identifier ||
         base->kind == ast::NodeKind::TypeName)) {
      const auto pattern_type = variant_type_of_base(*base);
      if (!pattern_type.has_value() ||
          types_.unqualified(*pattern_type) != expected_base) {
        error(pattern.span, DiagId::SemaTypeMismatch,
              "variant pattern names a different variant type");
        return std::nullopt;
      }
    }
    const TypeInfo& expected_info = types_.info(expected_base);
    std::optional<std::uint32_t> alternative;
    for (std::size_t a = 0; a < expected_info.alternatives.size(); ++a) {
      if (expected_info.alternatives[a].name == interner_.view(alternative_name)) {
        alternative = static_cast<std::uint32_t>(a);
        break;
      }
    }
    if (!alternative.has_value()) {
      error(pattern.span, DiagId::SemaUnknownName,
            "variant '" + expected_info.name + "' has no alternative '" +
                std::string(interner_.view(alternative_name)) + "'");
      return std::nullopt;
    }
    const VariantAlt alt = expected_info.alternatives[*alternative];
    const std::size_t binding_count =
        call_pattern != nullptr ? call_pattern->args.size() : 0;
    if (binding_count != alt.payload.size()) {
      error(pattern.span, DiagId::SemaArgumentCount,
            "alternative '" + alt.name + "' expects " +
                std::to_string(alt.payload.size()) + " binding(s), got " +
                std::to_string(binding_count));
      return std::nullopt;
    }
    GuardedPatternNode node;
    node.alternative = *alternative;
    node.payload.reserve(binding_count);
    for (std::size_t b = 0; b < binding_count; ++b) {
      const ast::Expr* argument = call_pattern->args[b];
      GuardedPayloadPattern payload_pattern;
      payload_pattern.span = argument->span;
      if (argument->kind == ast::NodeKind::BindingRefExpr) {
        const auto& ref = static_cast<const ast::BindingRefExpr&>(*argument);
        payload_pattern.kind = GuardedPayloadPattern::Kind::RefBinding;
        payload_pattern.name = ref.name;
        payload_pattern.const_ref = ref.is_const_ref;
      } else if (argument->kind == ast::NodeKind::Identifier) {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(*argument);
        if (interner_.view(identifier.name) == "_") {
          payload_pattern.kind = GuardedPayloadPattern::Kind::Wildcard;
        } else {
          payload_pattern.kind = GuardedPayloadPattern::Kind::Binding;
          payload_pattern.name = identifier.name;
        }
      } else {
        const TypeId payload_type = types_.unqualified(alt.payload[b]);
        if (!types_.is_variant(payload_type)) {
          error(argument->span, DiagId::SemaUnsupported,
                "variant payload bindings must be identifiers or ref bindings");
          return std::nullopt;
        }
        const auto nested = parse_pattern(*argument, alt.payload[b]);
        if (!nested.has_value()) return std::nullopt;
        payload_pattern.kind = GuardedPayloadPattern::Kind::Nested;
        payload_pattern.nested = *nested;
      }
      node.payload.push_back(payload_pattern);
    }
    const std::size_t index = pattern_nodes.size();
    pattern_nodes.push_back(std::move(node));
    return index;
  };

  const std::function<HirExprId(const GuardedPayloadPattern&, TypeId,
                                const hir::HirPlace&, Span)>
      build_nested_condition =
          [&](const GuardedPayloadPattern& pattern, TypeId payload_type,
              const hir::HirPlace& value_place, Span arm_span) -> HirExprId {
    const GuardedPatternNode& nested = pattern_nodes[pattern.nested];
    hir::HirPlace tag_place = value_place;
    tag_place.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::VariantTag, HirExprId{}, 0, 0});
    const HirExprId tag = unit_.add_expr(
        types_.int_type(), arm_span, hir::HirPlaceRead{tag_place});
    const HirExprId expected = unit_.add_expr(
        types_.int_type(), arm_span, hir::HirIntLiteral{nested.alternative});
    HirExprId condition = unit_.add_expr(
        types_.bool_type(), arm_span,
        hir::HirBinary{BinaryOp::Equal, tag, expected});
    const TypeId payload_base = types_.unqualified(payload_type);
    const std::vector<TypeId> child_types =
        types_.info(payload_base).alternatives[nested.alternative].payload;
    for (std::size_t b = 0; b < nested.payload.size(); ++b) {
      if (nested.payload[b].kind != GuardedPayloadPattern::Kind::Nested) continue;
      const HirExprId child = build_nested_condition(
          nested.payload[b], child_types[b],
          payload_place(value_place, nested.alternative,
                        static_cast<std::uint32_t>(b)),
          arm_span);
      condition = unit_.add_expr(types_.bool_type(), arm_span,
                                 hir::HirBinary{BinaryOp::LogicalAnd, condition, child});
    }
    return condition;
  };

  const std::function<void(const GuardedPayloadPattern&, TypeId,
                           const hir::HirPlace&, Span, bool&,
                           std::vector<HirStmtId>&)>
      bind_payload = [&](const GuardedPayloadPattern& pattern, TypeId payload_type,
                         const hir::HirPlace& value_place, Span arm_span, bool& skip_arm,
                         std::vector<HirStmtId>& initializers) {
    if (pattern.kind == GuardedPayloadPattern::Kind::Wildcard) return;
    if (pattern.kind == GuardedPayloadPattern::Kind::Nested) {
      const GuardedPatternNode& nested = pattern_nodes[pattern.nested];
      const TypeId payload_base = types_.unqualified(payload_type);
      const std::vector<TypeId> child_types =
          types_.info(payload_base).alternatives[nested.alternative].payload;
      for (std::size_t b = 0; b < nested.payload.size(); ++b) {
        bind_payload(nested.payload[b], child_types[b],
                     payload_place(value_place, nested.alternative,
                                   static_cast<std::uint32_t>(b)),
                     arm_span, skip_arm, initializers);
        if (skip_arm) return;
      }
      return;
    }
    if (interner_.view(pattern.name) == "_") return;
    const bool by_ref = pattern.kind == GuardedPayloadPattern::Kind::RefBinding;
    if (by_ref && !ref_scrutinee.has_value()) {
      skip_arm = true;
      return;
    }
    if (!by_ref) {
      std::unordered_set<std::uint32_t> capability_seen;
      if (moving_match) {
        if (!type_movable(payload_type, capability_seen)) {
          error(pattern.span, DiagId::SemaUnsupported,
                "cannot move a non-movable variant payload out of the match");
          skip_arm = true;
          return;
        }
      } else if (!type_copyable(payload_type, capability_seen)) {
        error(pattern.span, DiagId::SemaUnsupported,
              "cannot bind a non-copyable variant payload by value; use 'ref', "
              "'const ref', or 'match move'");
        skip_arm = true;
        return;
      }
    }
    const bool payload_const =
        scrutinee_const || types_.is_const(payload_type);
    if (by_ref && !pattern.const_ref && payload_const) {
      error(pattern.span, DiagId::SemaConstAssignment,
            "a mutable ref binding cannot bind a const payload; use 'const ref'");
    }
    const bool effective_const_ref = pattern.const_ref;
    const TypeId binding_type =
        by_ref ? types_.pointer_to(types_.unqualified(payload_type))
               : (payload_const ? types_.const_type(payload_type) : payload_type);
    const LocalId local = add_local(pattern.name, binding_type, false,
                                    by_ref ? effective_const_ref : false, pattern.span,
                                    by_ref);
    hir::HirPlace source_place = value_place;
    if (by_ref && ref_scrutinee.has_value()) {
      source_place = *ref_scrutinee;
      source_place.projections.insert(source_place.projections.end(),
                                      value_place.projections.begin(),
                                      value_place.projections.end());
      const std::uint32_t root_alternative =
          value_place.projections.empty()
              ? 0
              : value_place.projections.front().field;
      checked_ref_bindings_[local.value()] = {*ref_scrutinee, root_alternative};
    }
    scope_[pattern.name] = local;
    if (by_ref) {
      const HirExprId value = unit_.add_expr(binding_type, pattern.span,
                                             hir::HirAddressOf{source_place});
      initializers.push_back(unit_.add_stmt(
          pattern.span, hir::HirLocalDecl{local, value}));
      return;
    }
    const HirExprId read = unit_.add_expr(payload_type, pattern.span,
                                          hir::HirPlaceRead{source_place});
    const TypeId payload_base = types_.unqualified(payload_type);
    const bool aggregate_payload =
        types_.is_struct(payload_base) || types_.is_variant(payload_base) ||
        types_.kind(payload_base) == TypeKind::Union ||
        types_.kind(payload_base) == TypeKind::Array;
    if (moving_match) {
      merge_origins(local, expr_origins(read));
    }
    if ((types_.is_struct(payload_base) || types_.is_variant(payload_base)) &&
        hook_for(payload_base, moving_match, false).has_value()) {
      initializers.push_back(unit_.add_stmt(
          pattern.span, hir::HirLocalDecl{local, zero_expr(binding_type, pattern.span)}));
      emit_fresh_init(initializers, hir::HirPlace{local, {}}, read, binding_type,
                      moving_match, pattern.span);
      return;
    }
    if (moving_match && aggregate_payload) {
      unit_.expr(read).data = hir::HirMove{source_place};
    }
    initializers.push_back(unit_.add_stmt(
        pattern.span, hir::HirLocalDecl{local, read}));
  };

  const std::function<bool(TypeId, const std::vector<const GuardedPayloadPattern*>&,
                           const std::vector<GuardedPatternNode>&)>
      patterns_cover =
          [&](TypeId payload_type,
              const std::vector<const GuardedPayloadPattern*>& patterns,
              const std::vector<GuardedPatternNode>& nodes) -> bool {
    if (patterns.empty()) return false;
    for (const GuardedPayloadPattern* pattern : patterns) {
      if (pattern->kind != GuardedPayloadPattern::Kind::Nested) return true;
    }
    const TypeId payload_base = types_.unqualified(payload_type);
    if (!types_.is_variant(payload_base)) return false;
    const TypeInfo& payload_info = types_.info(payload_base);
    for (std::size_t a = 0; a < payload_info.alternatives.size(); ++a) {
      std::vector<const GuardedPatternNode*> group;
      for (const GuardedPayloadPattern* pattern : patterns) {
        if (pattern->kind != GuardedPayloadPattern::Kind::Nested) continue;
        if (nodes[pattern->nested].alternative == a) {
          group.push_back(&nodes[pattern->nested]);
        }
      }
      if (group.empty()) return false;
      const std::vector<TypeId> child_types =
          payload_info.alternatives[a].payload;
      for (std::size_t b = 0; b < child_types.size(); ++b) {
        std::vector<const GuardedPayloadPattern*> sub;
        for (const GuardedPatternNode* nested : group) {
          if (b < nested->payload.size()) sub.push_back(&nested->payload[b]);
        }
        if (!patterns_cover(child_types[b], sub, nodes)) return false;
      }
    }
    return true;
  };

  const auto guarded_moved_initial = moved_places_;
  std::vector<std::unordered_set<std::string>> guarded_arm_moved;
  const auto build_isolated_guarded_arm = [&](const ast::MatchArmAst& arm) {
    moved_places_ = guarded_moved_initial;
    const HirStmtId built = build_match_arm_body(arm, result_local, result_type);
    guarded_arm_moved.push_back(moved_places_);
    moved_places_ = guarded_moved_initial;
    return built;
  };
  std::vector<bool> alternative_unguarded(types_.info(base_type).alternatives.size(),
                                          false);
  std::vector<std::size_t> unguarded_roots;
  for (const ast::MatchArmAst& arm : arms) {
    if (wildcard_unguarded) {
      error(arm.span, DiagId::SemaDuplicateName,
            "match pattern is unreachable after a wildcard arm");
    }
    if (arm.pattern == nullptr) {
      if (arm.guard == nullptr) wildcard_unguarded = true;
      HirExprId condition = not_done();
      if (arm.guard != nullptr) {
        condition = with_and(condition, build_expr(*arm.guard, types_.bool_type()));
      }
      const HirStmtId body =
          build_isolated_guarded_arm(arm);
      hir::HirBlock wrapped;
      if (body.valid()) wrapped.stmts.push_back(body);
      wrapped.stmts.push_back(mark_done());
      stmts.push_back(unit_.add_stmt(
          arm.span, hir::HirIf{condition,
                               unit_.add_stmt(arm.span, std::move(wrapped)),
                               HirStmtId{}}));
      continue;
    }
    const auto root_index = parse_pattern(*arm.pattern, type);
    if (!root_index.has_value()) continue;
    const GuardedPatternNode& root = pattern_nodes[*root_index];
    const std::uint32_t alternative = root.alternative;
    if (alternative < alternative_unguarded.size() &&
        alternative_unguarded[alternative]) {
      error(arm.span, DiagId::SemaDuplicateName,
            "match pattern is unreachable after an arm covering the alternative");
    }
    bool has_nested_payload = false;
    for (const GuardedPayloadPattern& payload : root.payload) {
      if (payload.kind == GuardedPayloadPattern::Kind::Nested) {
        has_nested_payload = true;
        break;
      }
    }
    if (arm.guard == nullptr && !has_nested_payload &&
        alternative < alternative_unguarded.size()) {
      alternative_unguarded[alternative] = true;
    }
    const TypeInfo& top_info = types_.info(base_type);
    const std::vector<TypeId> top_payload = top_info.alternatives[alternative].payload;
    const HirExprId tag = unit_.add_expr(
        types_.int_type(), arm.span,
        hir::HirPlaceRead{hir::HirPlace{
            temp, {hir::HirProjection{hir::HirProjection::Kind::VariantTag,
                                      HirExprId{}, 0, 0}}}});
    const HirExprId tag_value = unit_.add_expr(
        types_.int_type(), arm.span, hir::HirIntLiteral{alternative});
    const HirExprId tag_equal = unit_.add_expr(
        types_.bool_type(), arm.span,
        hir::HirBinary{BinaryOp::Equal, tag, tag_value});
    HirExprId condition = with_and(not_done(), tag_equal);
    for (std::size_t b = 0; b < root.payload.size(); ++b) {
      if (root.payload[b].kind != GuardedPayloadPattern::Kind::Nested) continue;
      const HirExprId child = build_nested_condition(
          root.payload[b], top_payload[b],
          payload_place(hir::HirPlace{temp, {}}, alternative,
                        static_cast<std::uint32_t>(b)),
          arm.span);
      condition = unit_.add_expr(types_.bool_type(), arm.span,
                                 hir::HirBinary{BinaryOp::LogicalAnd, condition, child});
    }
    const auto saved_scope = scope_;
    const auto saved_checked = checked_ref_bindings_;
    std::vector<HirStmtId> initializers;
    bool skip_arm = false;
    for (std::size_t b = 0; b < root.payload.size(); ++b) {
      bind_payload(root.payload[b], top_payload[b],
                   payload_place(hir::HirPlace{temp, {}}, alternative,
                                 static_cast<std::uint32_t>(b)),
                   arm.span, skip_arm, initializers);
      if (skip_arm) break;
    }
    if (skip_arm) {
      scope_ = saved_scope;
      checked_ref_bindings_ = saved_checked;
      continue;
    }
    const HirStmtId body =
        build_isolated_guarded_arm(arm);
    hir::HirBlock wrapped;
    wrapped.stmts = std::move(initializers);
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
      unguarded_roots.push_back(*root_index);
    }
    scope_ = saved_scope;
    checked_ref_bindings_ = saved_checked;
    stmts.push_back(unit_.add_stmt(
        arm.span, hir::HirIf{condition,
                             unit_.add_stmt(arm.span, std::move(wrapped)),
                             HirStmtId{}}));
  }
  if (!wildcard_unguarded) {
    const TypeInfo& top_info = types_.info(base_type);
    std::string missing;
    for (std::size_t a = 0; a < top_info.alternatives.size(); ++a) {
      std::vector<const GuardedPatternNode*> matched;
      for (std::size_t index : unguarded_roots) {
        if (pattern_nodes[index].alternative == a) matched.push_back(&pattern_nodes[index]);
      }
      bool covered = !matched.empty();
      if (covered) {
        const std::vector<TypeId> top_payload = top_info.alternatives[a].payload;
        for (std::size_t b = 0; b < top_payload.size(); ++b) {
          std::vector<const GuardedPayloadPattern*> sub;
          for (const GuardedPatternNode* node : matched) {
            if (b < node->payload.size()) sub.push_back(&node->payload[b]);
          }
          if (!patterns_cover(top_payload[b], sub, pattern_nodes)) {
            covered = false;
            break;
          }
        }
      }
      if (!covered) {
        if (!missing.empty()) missing += ", ";
        missing += top_info.alternatives[a].name;
      }
    }
    if (!missing.empty()) {
      error(span, DiagId::SemaNonExhaustive,
            "match on '" + top_info.name + "' is missing: " + missing);
    }
  }
  for (const auto& arm_moved_set : guarded_arm_moved) {
    moved_places_.insert(arm_moved_set.begin(), arm_moved_set.end());
  }
  hir::HirBlock block;
  block.stmts = std::move(stmts);
  return unit_.add_stmt(span, std::move(block));
}

bool HirBuilder::build_is_pattern_condition(const ast::IsExpr& is_expr, Span span,
                                            IsPatternCondition& out) {
  const HirExprId value = build_expr(*is_expr.value, TypeId{});
  const TypeId from = unit_.expr(value).type;
  const auto value_origins = expr_origins(value);

  // Variant alternative form: `v is Some(x)`, optionally type-qualified `V.Some(x)`.
  std::optional<std::uint32_t> alternative;
  if (types_.is_variant(from) && is_expr.type != nullptr &&
      is_expr.type->kind == ast::NodeKind::NamedType) {
    const auto& named = static_cast<const ast::NamedType&>(*is_expr.type);
    std::string_view name = interner_.view(named.name);
    if (const auto dot = name.rfind('.'); dot != std::string_view::npos) {
      const std::string_view prefix = name.substr(0, dot);
      const std::string_view type_name = types_.name(types_.unqualified(from));
      bool prefix_matches = prefix == type_name;
      if (!prefix_matches && type_name.size() > prefix.size()) {
        prefix_matches =
            type_name.compare(type_name.size() - prefix.size(), prefix.size(), prefix) == 0 &&
            type_name[type_name.size() - prefix.size() - 1] == '.';
      }
      if (prefix_matches) name = name.substr(dot + 1);
    }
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
      error(span, DiagId::SemaArgumentCount,
            "'is " + alt.name + "' binds " + std::to_string(alt.payload.size()) +
                " payload value(s), got " + std::to_string(is_expr.bindings.size()));
    }
    const bool moving_is =
        is_expr.value != nullptr && is_expr.value->kind == ast::NodeKind::Unary &&
        static_cast<const ast::UnaryExpr&>(*is_expr.value).op == ast::UnaryOp::Move;
    const bool moved_is =
        moving_is || move_exprs_.contains(value.value()) ||
        std::holds_alternative<hir::HirMove>(unit_.expr(value).data);
    // A borrowed lvalue scrutinee is read directly: the whole variant is not copied into a
    // temp when only the payload binding needs a single copy.
    std::optional<hir::HirPlace> alias_place;
    if (!moved_is) {
      if (const auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(value).data)) {
        const bool has_index = std::any_of(
            read->place.projections.begin(), read->place.projections.end(),
            [](const hir::HirProjection& projection) {
              return (projection.kind == hir::HirProjection::Kind::Index ||
                      projection.kind == hir::HirProjection::Kind::PtrIndex) &&
                     projection.index.valid();
            });
        if (!has_index) alias_place = read->place;
      }
    }
    LocalId temp{};
    if (!alias_place.has_value()) {
      temp = add_local(
          interner_.intern("$tmp_is" + std::to_string(match_counter_++)), from, false,
          false, span, false);
      bool hook_init = false;
      bool needs_hooks = member_hooks_needed(from, false, false) ||
                         member_hooks_needed(from, true, false);
      if (needs_hooks) {
        // The temp is an owned value: a moved scrutinee moves through the derived move
        // operation, a borrowed place copies through the copy operation, and a temporary
        // transfers into the declaration below.
        if (is_place_value(value) ||
            std::holds_alternative<hir::HirMove>(unit_.expr(value).data)) {
          if (const auto* move_expr = std::get_if<hir::HirMove>(&unit_.expr(value).data)) {
            const hir::HirPlace move_place = move_expr->place;
            unit_.expr(value).data = hir::HirPlaceRead{move_place};
          }
          const bool moving = moved_is;
          if (const auto hook = hook_for(from, moving, false)) {
            pending_stmts_.push_back(unit_.add_stmt(
                span, hir::HirLocalDecl{temp, zero_expr(from, span)}));
            const HirExprId slot = unit_.add_expr(
                types_.pointer_to(from), span,
                hir::HirAddressOf{hir::HirPlace{temp, {}}});
            const HirExprId argument = ref_argument(value, *hook, span);
            const HirExprId call = unit_.add_expr(
                types_.void_type(), span,
                hir::HirCall{*hook, {slot, argument}});
            pending_stmts_.push_back(
                unit_.add_stmt(span, hir::HirExprStmt{call}));
            hook_init = true;
          } else {
            error(span, DiagId::SemaUnsupported,
                  moving ? "this variant has no derived move operation"
                         : "this variant has no derived copy operation");
          }
        }
      }
      if (!hook_init) {
        pending_stmts_.push_back(unit_.add_stmt(span,
                                                hir::HirLocalDecl{temp, value}));
      }
      merge_origins(temp, value_origins);
    }
    const auto scrutinee_place = [&]() {
      return alias_place.has_value() ? *alias_place : hir::HirPlace{temp, {}};
    };
    hir::HirPlace tag_place = scrutinee_place();
    tag_place.projections.push_back(
        hir::HirProjection{hir::HirProjection::Kind::VariantTag, HirExprId{}, 0});
    HirExprId tag;
    if (alias_place.has_value()) {
      // Reuse the scrutinee expression node (otherwise unused on the alias path) for the
      // tag read so no expression node becomes orphaned.
      tag = value;
      unit_.expr(tag).type = types_.int_type();
      unit_.expr(tag).data = hir::HirPlaceRead{tag_place};
    } else {
      tag = unit_.add_expr(types_.int_type(), span, hir::HirPlaceRead{tag_place});
    }
    const HirExprId alt_value = unit_.add_expr(
        types_.int_type(), span,
        hir::HirIntLiteral{*alternative});
    out.condition = unit_.add_expr(
        types_.bool_type(), span,
        hir::HirBinary{BinaryOp::Equal, tag, alt_value});
    for (std::size_t b = 0;
         b < is_expr.bindings.size() && b < alt.payload.size(); ++b) {
      if (!is_expr.bindings[b].valid()) continue;
      if (interner_.view(is_expr.bindings[b]) == "_") continue;
      const TypeId payload_type = alt.payload[b];
      const bool payload_const =
          types_.is_const(from) || types_.is_const(payload_type);
      const TypeId binding_type =
          payload_const ? types_.const_type(payload_type) : payload_type;
      std::unordered_set<std::uint32_t> capability_seen;
      if (moving_is ? !type_movable(payload_type, capability_seen)
                    : !type_copyable(payload_type, capability_seen)) {
        error(span, DiagId::SemaUnsupported,
              moving_is
                  ? "cannot move a non-movable variant payload out of 'is'"
                  : "cannot bind a non-copyable variant payload by value; use match "
                    "with 'ref' or 'const ref'");
        continue;
      }
      const LocalId local = add_local(is_expr.bindings[b], binding_type, false, false,
                                      span, false);
      scope_[is_expr.bindings[b]] = local;
      out.binding_locals.push_back(local);
      out.then_release.push_back(unit_.add_stmt(
          span, hir::HirRelease{hir::HirPlace{local, {}}}));
      hir::HirPlace payload_place = scrutinee_place();
      payload_place.projections.push_back(
          hir::HirProjection{hir::HirProjection::Kind::VariantPayload, HirExprId{},
                             *alternative, static_cast<std::uint32_t>(b)});
      const HirExprId read = unit_.add_expr(payload_type, span,
                                            hir::HirPlaceRead{payload_place});
      merge_origins(local, expr_origins(read));
      const TypeId payload_base = types_.unqualified(payload_type);
      const bool aggregate_payload =
          types_.is_struct(payload_base) || types_.is_variant(payload_base) ||
          types_.kind(payload_base) == TypeKind::Union ||
          types_.kind(payload_base) == TypeKind::Array;
      if ((types_.is_struct(payload_base) || types_.is_variant(payload_base)) &&
          hook_for(payload_base, moving_is, false).has_value()) {
        out.then_prefix.push_back(unit_.add_stmt(
            span,
            hir::HirLocalDecl{local, zero_expr(binding_type, span)}));
        emit_fresh_init(out.then_prefix, hir::HirPlace{local, {}}, read, binding_type,
                        moving_is, span);
      } else {
        if (moving_is && aggregate_payload) {
          unit_.expr(read).data = hir::HirMove{payload_place};
        }
        out.then_prefix.push_back(unit_.add_stmt(
            span, hir::HirLocalDecl{local, read}));
      }
    }
    return true;
  }

  // Class/interface test-and-bind: `o is C c`.
  const TypeId target =
      is_expr.type != nullptr ? lower_type(*is_expr.type) : types_.error_type();
  const TypeId target_base = types_.unqualified(target);
  const TypeId target_interface =
      types_.is_dynamic_interface(target_base) ? types_.info(target_base).element
                                               : target_base;
  const bool class_to_class =
      types_.is_class(types_.unqualified(from)) && types_.is_class(target_base);
  if ((types_.is_interface_value(from) || class_to_class) &&
      (types_.is_class(target_base) || types_.is_interface(target_interface))) {
    // The value feeds both the test and the binding: materialize it once.
    const LocalId temp = add_local(
        interner_.intern("$tmp_is" + std::to_string(match_counter_++)), from, false, false,
        span, false);
    pending_stmts_.push_back(unit_.add_stmt(span,
                                            hir::HirLocalDecl{temp, value}));
    merge_origins(temp, value_origins);
    const auto read_value = [&]() {
      return unit_.add_expr(from, span,
                            hir::HirPlaceRead{hir::HirPlace{temp, {}}});
    };
    if (class_to_class) {
      if (types_.unqualified(from) == target_base) {
        const HirExprId null_value = unit_.add_expr(
            from, span, hir::HirNullLiteral{});
        out.condition = unit_.add_expr(
            types_.bool_type(), span,
            hir::HirBinary{BinaryOp::NotEqual, read_value(), null_value});
      } else {
        const HirExprId null_value = unit_.add_expr(
            from, span, hir::HirNullLiteral{});
        const HirExprId non_null = unit_.add_expr(
            types_.bool_type(), span,
            hir::HirBinary{BinaryOp::NotEqual, read_value(), null_value});
        const HirExprId false_value = unit_.add_expr(
            types_.bool_type(), span, hir::HirBoolLiteral{false});
        out.condition = unit_.add_expr(
            types_.bool_type(), span,
            hir::HirBinary{BinaryOp::LogicalAnd, non_null, false_value});
      }
    } else {
      out.condition = unit_.add_expr(types_.bool_type(), span,
                                     hir::HirDynamicIs{read_value(), target_interface});
    }
    LocalId bound_local{};
    const TypeId bound_type =
        (types_.is_const(from) || types_.is_const(target))
            ? types_.const_type(target_base)
            : target_base;
    if (!is_expr.bindings.empty() && is_expr.bindings.front().valid()) {
      const LocalId local = add_local(is_expr.bindings.front(), bound_type, false, false,
                                      span, false);
      bound_local = local;
      scope_[is_expr.bindings.front()] = local;
      out.binding_locals.push_back(local);
      HirExprId bound{};
      if (types_.is_class(target_base)) {
        if (class_to_class && types_.unqualified(from) == target_base) {
          bound = read_value();
          if (types_.is_const(bound_type) && !types_.is_const(from)) {
            bound = unit_.add_expr(bound_type, span,
                                   hir::HirConvert{bound});
          }
        } else if (class_to_class) {
          bound = zero_expr(target_base, span);
        } else {
          bound = unit_.add_expr(target_base, span,
                                 hir::HirDynamicCast{read_value(), target_base});
          if (types_.is_const(bound_type)) {
            bound = unit_.add_expr(bound_type, span,
                                   hir::HirConvert{bound});
          }
        }
      } else {
        bound = read_value();  // an interface view is the same value
      }
      merge_origins(local, expr_origins(bound));
      out.then_prefix.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{local, bound}));
    }
    if (bound_local.valid()) {
      // The narrowed view owns a reference for the duration of the branch.
      out.then_release.push_back(unit_.add_stmt(
          span,
          hir::HirRelease{hir::HirPlace{bound_local, {}}}));
    }
    return true;
  }

  error(span, DiagId::SemaUnsupported,
        "'is' bindings require a variant alternative or a class/interface target");
  return false;
}

HirStmtId HirBuilder::build_is_pattern_if(const ast::IfStmt& statement) {
  const auto& is_expr = static_cast<const ast::IsExpr&>(*statement.condition);
  const auto saved_scope = scope_;
  IsPatternCondition lowering;
  if (!build_is_pattern_condition(is_expr, statement.condition->span, lowering)) {
    scope_ = saved_scope;
    return {};
  }
  hir::HirBlock then_block;
  then_block.stmts = std::move(lowering.then_prefix);
  ++block_depth_;
  for (LocalId local : lowering.binding_locals) {
    local_block_depth_[local.value()] = block_depth_;
  }
  ++control_depth_;
  if (statement.then_branch != nullptr) {
    for (const ast::Stmt* child : statement.then_branch->stmts) {
      const HirStmtId id = build_stmt(*child);
      if (id.valid()) then_block.stmts.push_back(id);
    }
  }
  --control_depth_;
  --block_depth_;
  // The bound payload owns a reference for the duration of the branch.
  for (HirStmtId release : lowering.then_release) {
    then_block.stmts.push_back(release);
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
  return unit_.add_stmt(statement.span, hir::HirIf{lowering.condition, then_id, else_id});
}

HirStmtId HirBuilder::build_match_arm_body(const ast::MatchArmAst& arm,
                                           LocalId result_local, TypeId result_type) {
  if (!result_local.valid()) {
    if (arm.body != nullptr) return build_block(*arm.body);
    if (arm.single == nullptr) return HirStmtId{};
    auto saved_scope = scope_;
    const std::size_t saved_borrows = active_local_borrows_.size();
    scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
    scope_declared_.push_back({});
    const HirStmtId body = build_stmt(*arm.single);
    active_local_borrows_.resize(saved_borrows);
    scope_marks_.pop_back();
    scope_declared_.pop_back();
    scope_ = std::move(saved_scope);
    hir::HirBlock block;
    if (body.valid()) block.stmts.push_back(body);
    return unit_.add_stmt(arm.span, std::move(block));
  }
  if (arm.body != nullptr) {
    const bool diverges = ast_block_diverges(*arm.body, false);
    const ast::Expr* tail_expr = block_value_expr(*arm.body);
    if (tail_expr == nullptr) {
      if (!diverges) {
        error(arm.body->span, DiagId::MatchArmNoValue,
              "match expression arm must end with a non-void expression statement");
        return HirStmtId{};
      }
      return build_block(*arm.body);
    }
    std::vector<HirStmtId> saved_pending = std::move(pending_stmts_);
    pending_stmts_.clear();
    auto saved_scope = scope_;
    const std::size_t saved_borrows = active_local_borrows_.size();
    scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
    scope_declared_.push_back({});
    hir::HirBlock block;
    for (std::size_t i = 0; i + 1 < arm.body->stmts.size(); ++i) {
      const HirStmtId id = build_stmt(*arm.body->stmts[i]);
      if (id.valid()) block.stmts.push_back(id);
    }
    pending_stmts_.clear();
    HirExprId value;
    {
      struct VoidTailGuard {
        bool& flag;
        explicit VoidTailGuard(bool& f) : flag(f) { flag = true; }
        ~VoidTailGuard() { flag = false; }
      } void_tail_guard{allow_void_value_tail_};
      value = build_expr(*tail_expr, result_type);
    }
    std::vector<HirStmtId> local_pending = std::move(pending_stmts_);
    pending_stmts_.clear();
    active_local_borrows_.resize(saved_borrows);
    scope_marks_.pop_back();
    scope_declared_.pop_back();
    scope_ = std::move(saved_scope);
    pending_stmts_ = std::move(saved_pending);
    for (HirStmtId pending : local_pending) block.stmts.push_back(pending);
    if (diverges) {
      if (value.valid() && !types_.is_error(unit_.expr(value).type)) {
        block.stmts.push_back(
            unit_.add_stmt(tail_expr->span, hir::HirExprStmt{value}));
      }
      flow_terminated_ = true;
      return unit_.add_stmt(arm.body->span, std::move(block));
    }
    if (!value.valid()) return HirStmtId{};
    TypeId value_type = unit_.expr(value).type;
    if (types_.is_void(value_type) || types_.is_error(value_type)) {
      if (!types_.is_error(value_type)) {
        error(arm.body->stmts.back()->span, DiagId::MatchArmNoValue,
              "match expression arm must end with a non-void expression statement");
      }
      return HirStmtId{};
    }
    if (result_type.valid() && value_type != result_type) {
      value = coerce(value, result_type, arm.body->stmts.back()->span);
      if (!value.valid() || types_.is_error(unit_.expr(value).type)) return HirStmtId{};
    }
    if (!emit_value_into_local(result_local, result_type, value,
                               arm.body->stmts.back()->span, block.stmts)) {
      return HirStmtId{};
    }
    return unit_.add_stmt(arm.body->span, std::move(block));
  }
  if (arm.single == nullptr) return HirStmtId{};
  const bool single_diverges = ast_stmt_diverges(*arm.single, false);
  if (arm.single->kind != ast::NodeKind::ExprStmt) {
    if (!single_diverges) {
      error(arm.single->span, DiagId::MatchArmNoValue,
            "match expression arm must be a non-void expression statement or a block");
      return HirStmtId{};
    }
    auto saved_scope = scope_;
    const std::size_t saved_borrows = active_local_borrows_.size();
    scope_marks_.push_back(static_cast<std::uint32_t>(current_->locals.size()));
    scope_declared_.push_back({});
    const HirStmtId body = build_stmt(*arm.single);
    active_local_borrows_.resize(saved_borrows);
    scope_marks_.pop_back();
    scope_declared_.pop_back();
    scope_ = std::move(saved_scope);
    hir::HirBlock block;
    if (body.valid()) block.stmts.push_back(body);
    return unit_.add_stmt(arm.span, std::move(block));
  }
  const auto* single_expr = static_cast<const ast::ExprStmt*>(arm.single);
  if (single_expr->expr == nullptr) {
    error(arm.single->span, DiagId::MatchArmNoValue,
          "match expression arm must be a non-void expression statement or a block");
    return HirStmtId{};
  }
  const bool expr_diverges = ast_expr_diverges(*single_expr->expr);
  std::vector<HirStmtId> saved_pending = std::move(pending_stmts_);
  pending_stmts_.clear();
  HirExprId value;
  {
    struct VoidTailGuard {
      bool& flag;
      explicit VoidTailGuard(bool& f) : flag(f) { flag = true; }
      ~VoidTailGuard() { flag = false; }
    } void_tail_guard{allow_void_value_tail_};
    value = build_expr(*single_expr->expr, result_type);
  }
  std::vector<HirStmtId> local_pending = std::move(pending_stmts_);
  pending_stmts_ = std::move(saved_pending);
  hir::HirBlock block;
  block.stmts = std::move(local_pending);
  if (single_diverges || expr_diverges) {
    if (value.valid() && !types_.is_error(unit_.expr(value).type)) {
      block.stmts.push_back(
          unit_.add_stmt(single_expr->expr->span, hir::HirExprStmt{value}));
    }
    flow_terminated_ = true;
    return unit_.add_stmt(arm.span, std::move(block));
  }
  if (!value.valid()) return HirStmtId{};
  TypeId value_type = unit_.expr(value).type;
  if (types_.is_void(value_type) || types_.is_error(value_type)) {
    if (!types_.is_error(value_type)) {
      error(arm.single->span, DiagId::MatchArmNoValue,
            "match expression arm must end with a non-void expression statement");
    }
    return HirStmtId{};
  }
  if (result_type.valid() && value_type != result_type) {
    value = coerce(value, result_type, arm.single->span);
    if (!value.valid() || types_.is_error(unit_.expr(value).type)) return HirStmtId{};
  }
  if (!emit_value_into_local(result_local, result_type, value, arm.span, block.stmts)) {
    return HirStmtId{};
  }
  return unit_.add_stmt(arm.span, std::move(block));
}

HirExprId HirBuilder::build_match_expression(const ast::MatchExpr& expr,
                                             TypeId expected) {
  TypeId result_type = expected;
  if (result_type.valid() && !types_.is_error(result_type) && !types_.is_void(result_type)) {
    result_type = resolve_target_expected(result_type);
  }
  if (!result_type.valid() || types_.is_error(result_type) || types_.is_void(result_type)) {
    result_type = TypeId{};
    for (const ast::MatchArmAst& arm : expr.arms) {
      const ast::Stmt* body = match_arm_body_stmt(arm);
      if (body != nullptr && ast_stmt_diverges(*body, false)) continue;
      const ast::Expr* arm_value = match_arm_value_expr(arm);
      if (arm_value == nullptr || ast_expr_diverges(*arm_value)) continue;
      if (const auto type = infer_expr_type(*arm_value); type.has_value()) {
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
  if (!types_.is_error(result_type)) result_type = types_.unqualified(result_type);
  const bool prior_flow = flow_terminated_;
  bool all_arms_diverge = !expr.arms.empty();
  for (const ast::MatchArmAst& arm : expr.arms) {
    const ast::Stmt* body = match_arm_body_stmt(arm);
    if (body == nullptr || !ast_stmt_diverges(*body, false)) {
      all_arms_diverge = false;
      break;
    }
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
  flow_terminated_ = prior_flow || all_arms_diverge;
  const HirExprId result_read = unit_.add_expr(
      result_type, expr.span, hir::HirPlaceRead{hir::HirPlace{result, {}}});
  move_exprs_.insert(result_read.value());
  return result_read;
}
}  // namespace muc
