// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      general match lowering
// not:       variant-guarded match and is-pattern lowering
// pass:      sema → hir
// concept:   match lowering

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

HirStmtId HirBuilder::build_match(const ast::Expr* scrutinee_expr,
                                  const std::vector<ast::MatchArmAst>& input_arms, Span span,
                                  LocalId result_local, TypeId result_type) {
  HirExprId scrutinee;
  if (scrutinee_expr->kind == ast::NodeKind::This && current_this_.valid()) {
    // `this` is a pointer for value-type methods; `match this` reads the pointed-to value
    // through the same implicit dereference as member access.
    const auto place = resolve_place(*scrutinee_expr);
    if (!place.has_value()) return HirStmtId{};
    scrutinee = unit_.add_expr(place_type(*place), scrutinee_expr->span,
                               hir::HirPlaceRead{*place});
  } else {
    scrutinee = build_expr(*scrutinee_expr, TypeId{});
  }
  const TypeId type = unit_.expr(scrutinee).type;
  const bool scrutinee_const = types_.is_const(type);
  if (type == string_type_ && !types_.is_error(type)) {
    // `String` is a value type, not a sum or handle: matching over it is meaningless
    // (05 S05.3).
    error(span, DiagId::SemaTypeMismatch,
          "'match' requires a variant, enum, bool, integer, class, interface, or null "
          "scrutinee; 'String' is a value type");
    return HirStmtId{};
  }
  const bool variant_match = types_.is_variant(type);
  const bool moving_match =
      scrutinee_expr != nullptr && scrutinee_expr->kind == ast::NodeKind::Unary &&
      static_cast<const ast::UnaryExpr&>(*scrutinee_expr).op == ast::UnaryOp::Move;
  struct OrAlternative {
    std::size_t index = 0;
    std::vector<InternedString> bindings;
    std::vector<int> modes;  // 0 value, 1 ref, 2 const ref
  };
  const auto describe_or_alternative = [&](const ast::Expr& pattern)
      -> std::optional<OrAlternative> {
    const ast::Expr* base = nullptr;
    const ast::CallExpr* call = nullptr;
    InternedString alternative_name{};
    if (pattern.kind == ast::NodeKind::Field) {
      const auto& field = static_cast<const ast::FieldExpr&>(pattern);
      base = field.base;
      alternative_name = field.field;
    } else if (pattern.kind == ast::NodeKind::Identifier) {
      alternative_name = static_cast<const ast::IdentifierExpr&>(pattern).name;
    } else if (pattern.kind == ast::NodeKind::Call) {
      call = static_cast<const ast::CallExpr*>(&pattern);
      if (call->callee->kind == ast::NodeKind::Field) {
        const auto& field = static_cast<const ast::FieldExpr&>(*call->callee);
        base = field.base;
        alternative_name = field.field;
      } else if (call->callee->kind == ast::NodeKind::Identifier) {
        alternative_name =
            static_cast<const ast::IdentifierExpr&>(*call->callee).name;
      } else {
        return std::nullopt;
      }
    } else {
      return std::nullopt;
    }
    if (!alternative_name.valid()) return std::nullopt;
    if (base != nullptr) {
      if (base->kind != ast::NodeKind::Identifier &&
          base->kind != ast::NodeKind::TypeName) {
        return std::nullopt;
      }
      const auto pattern_type = variant_type_of_base(*base);
      if (!pattern_type.has_value() ||
          types_.unqualified(*pattern_type) != types_.unqualified(type)) {
        return std::nullopt;
      }
    }
    const TypeInfo& info = types_.info(type);
    for (std::size_t i = 0; i < info.alternatives.size(); ++i) {
      if (info.alternatives[i].name != interner_.view(alternative_name)) continue;
      OrAlternative alternative;
      alternative.index = i;
      if (call != nullptr) {
        for (const ast::Expr* argument : call->args) {
          if (argument->kind == ast::NodeKind::BindingRefExpr) {
            const auto& ref = static_cast<const ast::BindingRefExpr&>(*argument);
            alternative.bindings.push_back(ref.name);
            alternative.modes.push_back(ref.is_const_ref ? 2 : 1);
          } else if (argument->kind == ast::NodeKind::Identifier) {
            alternative.bindings.push_back(
                static_cast<const ast::IdentifierExpr&>(*argument).name);
            alternative.modes.push_back(0);
          } else {
            return std::nullopt;
          }
        }
      }
      return alternative;
    }
    return std::nullopt;
  };
  std::vector<ast::MatchArmAst> expanded_arms;
  bool any_or_pattern = false;
  for (const ast::MatchArmAst& arm : input_arms) {
    if (arm.pattern == nullptr) {
      expanded_arms.push_back(arm);
      continue;
    }
    std::vector<const ast::Expr*> alternatives;
    std::function<void(const ast::Expr*)> flatten = [&](const ast::Expr* pattern) {
      if (pattern->kind == ast::NodeKind::Binary &&
          static_cast<const ast::BinaryExpr&>(*pattern).op == BinaryOp::BitOr) {
        flatten(static_cast<const ast::BinaryExpr&>(*pattern).lhs);
        flatten(static_cast<const ast::BinaryExpr&>(*pattern).rhs);
      } else {
        alternatives.push_back(pattern);
      }
    };
    flatten(arm.pattern);
    if (alternatives.size() > 1) {
      any_or_pattern = true;
      if (variant_match) {
        std::vector<OrAlternative> described;
        bool complete = true;
        for (const ast::Expr* alternative : alternatives) {
          const auto described_one = describe_or_alternative(*alternative);
          if (!described_one.has_value()) {
            complete = false;
            break;
          }
          described.push_back(*described_one);
        }
        if (complete && !described.empty()) {
          const TypeInfo& info = types_.info(type);
          bool reported = false;
          for (std::size_t i = 0; i < described.size() && !reported; ++i) {
            for (std::size_t j = i + 1; j < described.size() && !reported; ++j) {
              if (described[i].index != described[j].index) continue;
              error(arm.span, DiagId::SemaDuplicateName,
                    "alternative `" + info.alternatives[described[i].index].name +
                        "` appears twice in one or-pattern");
              reported = true;
            }
          }
          const OrAlternative& first = described.front();
          const VariantAlt& first_alt = info.alternatives[first.index];
          if (!reported && first.bindings.size() == first_alt.payload.size()) {
            for (std::size_t i = 1; i < described.size() && !reported; ++i) {
              const OrAlternative& current = described[i];
              const VariantAlt& current_alt = info.alternatives[current.index];
              if (current.bindings.size() != current_alt.payload.size()) continue;
              if (current.bindings != first.bindings || current.modes != first.modes) {
                error(arm.span, DiagId::SemaTypeMismatch,
                      "every alternative of an or-pattern must bind the same names "
                      "in the same order with the same binding modes");
                reported = true;
                break;
              }
              for (std::size_t k = 0; k < first_alt.payload.size(); ++k) {
                if (first_alt.payload[k] == current_alt.payload[k]) continue;
                error(arm.span, DiagId::SemaTypeMismatch,
                      "or-pattern alternatives bind `" +
                          std::string(interner_.view(first.bindings[k])) +
                          "` with different types (`" + first_alt.name + "` gives `" +
                          type_name(first_alt.payload[k]) + "`, `" + current_alt.name +
                          "` gives `" + type_name(current_alt.payload[k]) + "`)");
                reported = true;
                break;
              }
            }
          }
        }
      }
    }
    for (const ast::Expr* alternative : alternatives) {
      ast::MatchArmAst copy = arm;
      copy.pattern = const_cast<ast::Expr*>(alternative);
      expanded_arms.push_back(copy);
    }
  }
  const std::vector<ast::MatchArmAst>& arm_list =
      any_or_pattern ? expanded_arms : input_arms;
  // Sealed-family coverage for class/interface scrutinees (S05.3, S09.3.R01.6).
  std::vector<TypeId> covered_classes;
  bool family_covered = false;
  bool saw_unguarded_null = false;
  bool has_range_pattern = false;
  bool has_guard = false;
  for (const ast::MatchArmAst& arm : arm_list) {
    if (arm.pattern != nullptr &&
        arm.pattern->kind == ast::NodeKind::RangePatternExpr) {
      has_range_pattern = true;
    }
    if (arm.guard != nullptr) has_guard = true;
  }
  if (has_guard && variant_match) {
    return build_variant_guarded_match(scrutinee_expr, arm_list, span, scrutinee, type, result_local, result_type);
  }
  const bool nullable_match = !types_.is_error(type) &&
                              (types_.is_class(type) || types_.is_interface_value(type));
  const bool quick_match =
      has_range_pattern || (has_guard && !nullable_match);
  // Range/guard arms lower to an if-chain, which bypasses the generic match coverage
  // check below. Validate overlap and exhaustiveness here so a guarded arm still does not
  // cover its pattern (05 S05.2.R04.6/R04.7).
  if (quick_match && (!has_range_pattern || types_.is_integer(type)) &&
      (types_.is_integer(type) || types_.is_bool(type) || types_.is_enum(type))) {
    bool saw_fallback = false;
    bool covered_true = false;
    bool covered_false = false;
    std::unordered_set<std::string> covered_enum_names;
    const bool unsigned_scrutinee =
        types_.is_integer(type) && !types_.is_signed_integer(types_.unqualified(type));
    // Order-preserving 64-bit key: unsigned values keep their bit pattern, signed values
    // are sign-bit flipped, so every interval/coverage comparison is one unsigned compare.
    const auto coverage_key = [&](std::int64_t value) -> std::uint64_t {
      const std::uint64_t bits = static_cast<std::uint64_t>(value);
      return unsigned_scrutinee ? bits : (bits ^ (std::uint64_t{1} << 63));
    };
    std::unordered_set<std::uint64_t> covered_values;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> covered_ranges;
    const auto enum_pattern_name = [&](const ast::Expr& pattern)
        -> std::optional<std::string> {
      if (pattern.kind != ast::NodeKind::Field) return std::nullopt;
      const auto& field = static_cast<const ast::FieldExpr&>(pattern);
      if (field.base == nullptr || field.base->kind != ast::NodeKind::Identifier) {
        return std::nullopt;
      }
      const auto& base = static_cast<const ast::IdentifierExpr&>(*field.base);
      const auto base_type = peek_type(interner_.view(base.name));
      if (!base_type.has_value() || !types_.is_enum(*base_type)) return std::nullopt;
      return std::string(interner_.view(field.field));
    };
    for (const ast::MatchArmAst& arm : arm_list) {
      if (arm.pattern == nullptr) {
        if (saw_fallback && arm.guard == nullptr) {
          error(arm.span, DiagId::SemaDuplicateName,
                std::string("duplicate '") + (arm.is_else ? "else" : "_") + "' match arm");
        }
        if (arm.guard == nullptr) saw_fallback = true;
        continue;
      }
      if (saw_fallback) {
        error(arm.span, DiagId::MatchArmPosition,
              std::string("the '") + (arm.is_else ? "else" : "_") + "' match arm must be last");
      }
      if (arm.pattern->kind == ast::NodeKind::RangePatternExpr) {
        const auto& range = static_cast<const ast::RangePatternExpr&>(*arm.pattern);
        const auto begin = eval_manifest(*range.begin);
        const auto end = eval_manifest(*range.end);
        if (!begin.has_value() || !end.has_value() ||
            begin->kind != ManifestConstant::Kind::Integer ||
            end->kind != ManifestConstant::Kind::Integer) {
          continue;
        }
        const std::uint64_t raw_high = coverage_key(end->integer);
        const std::uint64_t low = coverage_key(begin->integer);
        std::uint64_t high = raw_high;
        const std::string text =
            std::string(sources_.text(range.begin->span)) +
            (range.inclusive ? "..=" : "..") +
            std::string(sources_.text(range.end->span));
        if (!range.inclusive) {
          if (raw_high == 0) {
            error(arm.span, DiagId::SemaLiteralRange,
                  "match range `" + text + "` is empty");
            continue;
          }
          --high;
        }
        if (low > high) {
          error(arm.span, DiagId::SemaLiteralRange,
                "match range `" + text + "` is empty");
          continue;
        }
        bool overlaps = false;
        for (const auto& previous : covered_ranges) {
          if (low <= previous.second && previous.first <= high) {
            overlaps = true;
            break;
          }
        }
        if (overlaps) {
          error(arm.span, DiagId::SemaDuplicateName,
                "overlapping match patterns");
          continue;
        }
        if (arm.guard == nullptr) covered_ranges.emplace_back(low, high);
        continue;
      }
      if (types_.is_bool(type) && arm.pattern->kind == ast::NodeKind::BoolLiteral) {
        const bool value = static_cast<const ast::BoolLiteral&>(*arm.pattern).value;
        bool* covered = value ? &covered_true : &covered_false;
        if (*covered) {
          error(arm.span, DiagId::SemaDuplicateName,
                "match pattern is unreachable after an unguarded arm");
        } else if (arm.guard == nullptr) {
          *covered = true;
        }
        continue;
      }
      if (types_.is_enum(type)) {
        const auto name = enum_pattern_name(*arm.pattern);
        if (!name.has_value()) continue;
        if (covered_enum_names.contains(*name)) {
          error(arm.span, DiagId::SemaDuplicateName,
                "match pattern is unreachable after an unguarded arm");
        } else if (arm.guard == nullptr) {
          covered_enum_names.insert(*name);
        }
        continue;
      }
      const auto value = eval_manifest(*arm.pattern);
      if (!value.has_value() || value->kind != ManifestConstant::Kind::Integer) {
        continue;
      }
      const std::uint64_t value_key = coverage_key(value->integer);
      bool covered = covered_values.contains(value_key);
      for (const auto& range : covered_ranges) {
        if (value_key >= range.first && value_key <= range.second) {
          covered = true;
          break;
        }
      }
      if (covered) {
        error(arm.span, DiagId::SemaDuplicateName,
              "match pattern is unreachable after an unguarded arm");
      } else if (arm.guard == nullptr) {
        covered_values.insert(value_key);
      }
    }
    if (!saw_fallback && !types_.is_error(type)) {
      if (types_.is_enum(type)) {
        const TypeInfo& info = types_.info(type);
        std::string missing;
        for (const EnumVariant& variant : info.variants) {
          if (covered_enum_names.contains(variant.name)) continue;
          if (!missing.empty()) missing += ", ";
          missing += variant.name;
        }
        if (!missing.empty()) {
          error(span, DiagId::SemaNonExhaustive,
                "match on '" + info.name + "' is missing: " + missing);
        }
      } else if (types_.is_bool(type)) {
        if (!covered_true || !covered_false) {
          error(span, DiagId::SemaNonExhaustive,
                "'match' on bool is missing true or false");
        }
      } else if (types_.is_integer(type) && has_range_pattern) {
        const TypeId base_type = types_.unqualified(type);
        const int bits = static_cast<int>(types_.info(base_type).bits);
        const bool is_unsigned = !types_.is_signed_integer(base_type);
        const std::int64_t raw_low = is_unsigned ? 0 : int_ops::min_value(bits);
        const std::int64_t raw_high =
            is_unsigned ? (bits >= 64 ? std::int64_t{-1}
                                      : static_cast<std::int64_t>(
                                            (std::uint64_t{1} << bits) - 1))
                        : int_ops::max_value(bits);
        const std::uint64_t domain_low = coverage_key(raw_low);
        const std::uint64_t domain_high = coverage_key(raw_high);
        std::vector<std::pair<std::uint64_t, std::uint64_t>> intervals = covered_ranges;
        for (std::uint64_t value : covered_values) intervals.emplace_back(value, value);
        std::sort(intervals.begin(), intervals.end());
        std::uint64_t next_uncovered = domain_low;
        bool covered_all = false;
        for (const auto& interval : intervals) {
          if (interval.second < next_uncovered) continue;
          if (interval.first > next_uncovered) break;
          if (interval.second >= domain_high) {
            covered_all = true;
            break;
          }
          next_uncovered = interval.second + 1;
        }
        if (!covered_all) {
          error(span, DiagId::MatchOpenNoElse,
                "'match' requires a '_' arm unless the scrutinee is an enum or variant");
        }
      } else {
        error(span, DiagId::MatchOpenNoElse,
              "'match' requires a '_' arm unless the scrutinee is an enum or variant");
      }
    }
  }
  if (quick_match) {
    if (has_range_pattern && !types_.is_error(type) && !types_.is_integer(type)) {
      error(span, DiagId::SemaTypeMismatch,
            "range patterns require an integer scrutinee");
    }
    const LocalId range_temp = add_local(
        interner_.intern("$range_match" + std::to_string(match_counter_++)), type,
        false, false, span);
    const HirStmtId range_init = unit_.add_stmt(
        span, hir::HirLocalDecl{range_temp, scrutinee});
    const auto range_value = [&]() {
      return unit_.add_expr(type, span,
                            hir::HirPlaceRead{hir::HirPlace{range_temp, {}}});
    };
    const auto quick_initial_moved = moved_places_;
    std::vector<std::unordered_set<std::string>> quick_arm_moved;
    HirStmtId tail{};
    for (auto arm = arm_list.rbegin(); arm != arm_list.rend(); ++arm) {
      moved_places_ = quick_initial_moved;
      const bool type_pattern_arm =
          arm->pattern != nullptr &&
          arm->pattern->kind == ast::NodeKind::TypePatternExpr;
      const HirStmtId body =
          type_pattern_arm ? HirStmtId{}
                           : (build_match_arm_body(*arm, result_local, result_type));
      quick_arm_moved.push_back(moved_places_);
      moved_places_ = quick_initial_moved;
      if (arm->pattern == nullptr && arm->guard == nullptr) {
        tail = body;
        continue;
      }
      HirExprId condition;
      if (arm->pattern == nullptr) {
        condition = unit_.add_expr(types_.bool_type(), arm->span,
                                   hir::HirBoolLiteral{true});
      } else if (arm->pattern->kind == ast::NodeKind::RangePatternExpr) {
        const auto& range = static_cast<const ast::RangePatternExpr&>(*arm->pattern);
        const HirExprId begin = build_expr(*range.begin, type);
        const HirExprId end = build_expr(*range.end, type);
        const HirExprId lower = unit_.add_expr(
            types_.bool_type(), arm->span,
            hir::HirBinary{BinaryOp::GreaterEqual, range_value(), begin});
        const HirExprId upper = unit_.add_expr(
            types_.bool_type(), arm->span,
            hir::HirBinary{range.inclusive ? BinaryOp::LessEqual : BinaryOp::Less,
                           range_value(), end});
        condition = unit_.add_expr(
            types_.bool_type(), arm->span,
            hir::HirBinary{BinaryOp::LogicalAnd, lower, upper});
      } else {
        const HirExprId pattern = build_expr(*arm->pattern, type);
        condition = unit_.add_expr(
            types_.bool_type(), arm->span,
            hir::HirBinary{BinaryOp::Equal, range_value(), pattern});
      }
      if (arm->guard != nullptr) {
        const HirExprId guard = build_expr(*arm->guard, types_.bool_type());
        if (unit_.expr(guard).type != types_.bool_type()) {
          error(arm->guard->span, DiagId::SemaTypeMismatch,
                "a match guard must be bool");
        }
        condition = unit_.add_expr(
            types_.bool_type(), arm->span,
            hir::HirBinary{BinaryOp::LogicalAnd, condition, guard});
      }
      tail = unit_.add_stmt(arm->span, hir::HirIf{condition, body, tail});
    }
    for (const auto& arm_moved_set : quick_arm_moved) {
      moved_places_.insert(arm_moved_set.begin(), arm_moved_set.end());
    }
    return unit_.add_stmt(span, hir::HirStmtGroup{{range_init, tail}});
  }
  if (nullable_match) {
    const LocalId nullable_temp = add_local(
        interner_.intern("$nullable_match" + std::to_string(match_counter_++)), type,
        false, false, span);
    const HirStmtId nullable_init = unit_.add_stmt(
        span, hir::HirLocalDecl{nullable_temp, scrutinee});
    const LocalId done_local = add_local(
        interner_.intern("$match_done" + std::to_string(match_counter_++)),
        types_.bool_type(), false, false, span);
    const auto nullable_value = [&]() {
      return unit_.add_expr(type, span,
                            hir::HirPlaceRead{hir::HirPlace{nullable_temp, {}}});
    };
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
    const auto with_guard = [&](const ast::Expr* guard_expr,
                                HirExprId condition) -> HirExprId {
      if (guard_expr == nullptr) return condition;
      const HirExprId guard = build_expr(*guard_expr, types_.bool_type());
      if (unit_.expr(guard).type != types_.bool_type()) {
        error(guard_expr->span, DiagId::SemaTypeMismatch,
              "a match guard must be bool");
      }
      return unit_.add_expr(
          types_.bool_type(), span,
          hir::HirBinary{BinaryOp::LogicalAnd, condition, guard});
    };
    const TypeId source_interface =
        types_.is_dynamic_interface(type) ? types_.info(type).element
                                          : types_.unqualified(type);
    std::vector<HirStmtId> nullable_stmts{nullable_init};
    {
      const HirExprId false_value = unit_.add_expr(
          types_.bool_type(), span, hir::HirBoolLiteral{false});
      nullable_stmts.push_back(unit_.add_stmt(
          span,
          hir::HirAssign{hir::HirPlace{done_local, {}}, false_value}));
    }
    const auto nullable_arm_moved_initial = moved_places_;
    std::vector<std::unordered_set<std::string>> nullable_arm_moved;
    const auto build_isolated_nullable_arm = [&](const ast::MatchArmAst& arm) {
      moved_places_ = nullable_arm_moved_initial;
      const HirStmtId built = build_match_arm_body(arm, result_local, result_type);
      nullable_arm_moved.push_back(moved_places_);
      moved_places_ = nullable_arm_moved_initial;
      return built;
    };
    bool saw_else = false;
    bool all_nullable_arms_return = true;
    std::vector<TypeId> seen_class_patterns;
    for (const ast::MatchArmAst& arm : arm_list) {
      if (saw_else && arm.pattern != nullptr) {
        error(arm.span, DiagId::SemaUnsupported,
              "match arm after 'else' is unreachable");
      }
      if (arm.pattern == nullptr) {
        if (saw_else) {
          error(arm.span, DiagId::SemaDuplicateName, "duplicate match fallback arm");
        }
        saw_else = true;
        HirExprId condition = with_guard(arm.guard, not_done());
        const HirStmtId body =
            build_isolated_nullable_arm(arm);
        if (!always_returns(body)) all_nullable_arms_return = false;
        hir::HirBlock wrapped;
        if (body.valid()) wrapped.stmts.push_back(body);
        wrapped.stmts.push_back(mark_done());
        nullable_stmts.push_back(unit_.add_stmt(
            arm.span, hir::HirIf{condition,
                                 unit_.add_stmt(arm.span, std::move(wrapped)),
                                 HirStmtId{}}));
        continue;
      }
      if (arm.pattern->kind == ast::NodeKind::NullLiteral) {
        if (saw_unguarded_null && arm.guard == nullptr) {
          error(arm.span, DiagId::SemaDuplicateName, "duplicate null match arm");
        }
        if (arm.guard == nullptr) saw_unguarded_null = true;
        const HirExprId null_value =
            unit_.add_expr(type, arm.span, hir::HirNullLiteral{});
        HirExprId condition = unit_.add_expr(
            types_.bool_type(), arm.span,
            hir::HirBinary{BinaryOp::Equal, nullable_value(), null_value});
        condition = unit_.add_expr(
            types_.bool_type(), arm.span,
            hir::HirBinary{BinaryOp::LogicalAnd, not_done(), condition});
        condition = with_guard(arm.guard, condition);
        const HirStmtId body =
            build_isolated_nullable_arm(arm);
        if (!always_returns(body)) all_nullable_arms_return = false;
        hir::HirBlock wrapped;
        if (body.valid()) wrapped.stmts.push_back(body);
        wrapped.stmts.push_back(mark_done());
        nullable_stmts.push_back(unit_.add_stmt(
            arm.span, hir::HirIf{condition,
                                 unit_.add_stmt(arm.span, std::move(wrapped)),
                                 HirStmtId{}}));
        continue;
      }
      if (arm.pattern->kind != ast::NodeKind::TypePatternExpr) {
        error(arm.pattern->span, DiagId::SemaUnsupported,
              "class/interface match patterns only support null, type, and else");
        continue;
      }
      const auto& type_pattern =
          static_cast<const ast::TypePatternExpr&>(*arm.pattern);
      if (type_pattern.type == nullptr) continue;
      const TypeId target = lower_type(*type_pattern.type);
      if (types_.is_error(target)) continue;
      const TypeId target_base = types_.unqualified(target);
      const bool target_const = types_.is_const(target);
      const TypeId target_interface =
          types_.is_dynamic_interface(target_base)
              ? types_.info(target_base).element
              : target_base;
      if (!types_.is_class(target_base) && !types_.is_interface(target_interface)) {
        error(type_pattern.type->span, DiagId::SemaTypeMismatch,
              "a type pattern must name a class or interface");
        continue;
      }
      if (arm.guard == nullptr) {
        if (types_.is_class(target_base)) {
          if (std::find(seen_class_patterns.begin(), seen_class_patterns.end(),
                        target_base) != seen_class_patterns.end()) {
            error(arm.span, DiagId::SemaDuplicateName,
                  "match pattern is unreachable after an arm covering the class");
          } else {
            seen_class_patterns.push_back(target_base);
            covered_classes.push_back(target_base);
          }
        } else {
          // An unguarded interface pattern covers the whole implementer family when the
          // scrutinee interface conforms to it.
          std::vector<TypeId> supers;
          collect_supers(source_interface, supers);
          if (target_interface == source_interface ||
              std::find(supers.begin(), supers.end(), target_interface) != supers.end()) {
            family_covered = true;
          }
        }
      }
      const TypeId scrutinee_base = types_.unqualified(type);
      HirExprId type_condition;
      if (types_.is_class(type)) {
        const bool possible = types_.is_class(target_base)
                                  ? target_base == scrutinee_base
                                  : class_conforms(scrutinee_base, target_interface);
        if (!possible) {
          type_condition = unit_.add_expr(types_.bool_type(), arm.span,
                                          hir::HirBoolLiteral{false});
        } else {
          const HirExprId null_value =
              unit_.add_expr(type, arm.span, hir::HirNullLiteral{});
          type_condition = unit_.add_expr(
              types_.bool_type(), arm.span,
              hir::HirBinary{BinaryOp::NotEqual, nullable_value(), null_value});
        }
      } else {
        if (types_.is_class(target_base) &&
            !class_conforms(target_base, source_interface)) {
          type_condition = unit_.add_expr(types_.bool_type(), arm.span,
                                          hir::HirBoolLiteral{false});
        } else {
          type_condition = unit_.add_expr(
              types_.bool_type(), arm.span,
              hir::HirDynamicIs{nullable_value(), target_interface});
        }
      }
      HirExprId condition = unit_.add_expr(
          types_.bool_type(), arm.span,
          hir::HirBinary{BinaryOp::LogicalAnd, not_done(), type_condition});
      const auto saved_scope = scope_;
      hir::HirBlock wrapped;
      if (type_pattern.binding.valid()) {
        const bool keep_const = scrutinee_const || target_const;
        TypeId binding_type = target_base;
        if (keep_const) binding_type = types_.const_type(target_base);
        HirExprId binding_value;
        if (types_.is_class(type)) {
          binding_value = nullable_value();
          if (!convert_to(binding_value, binding_type)) {
            scope_ = saved_scope;
            continue;
          }
        } else if (types_.is_class(target_base)) {
          binding_value = unit_.add_expr(
              target_base, arm.span,
              hir::HirDynamicCast{nullable_value(), target_base});
          if (keep_const) {
            binding_value = unit_.add_expr(
                binding_type, arm.span, hir::HirConvert{binding_value});
          }
        } else {
          const TypeId dynamic_target = types_.dynamic_interface_type(target_interface);
          binding_type = keep_const ? types_.const_type(dynamic_target) : dynamic_target;
          binding_value = unit_.add_expr(
              binding_type, arm.span,
              hir::HirDynamicCast{nullable_value(), target_interface});
        }
        const LocalId binding =
            add_local(type_pattern.binding, binding_type, false, false, arm.span);
        scope_[type_pattern.binding] = binding;
        wrapped.stmts.push_back(
            unit_.add_stmt(arm.span, hir::HirLocalDecl{binding, binding_value}));
      }
      const HirStmtId body =
          build_isolated_nullable_arm(arm);
      if (!always_returns(body)) all_nullable_arms_return = false;
      if (arm.guard != nullptr) {
        const HirExprId guard = build_expr(*arm.guard, types_.bool_type());
        if (unit_.expr(guard).type != types_.bool_type()) {
          error(arm.guard->span, DiagId::SemaTypeMismatch,
                "a match guard must be bool");
        }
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
      nullable_stmts.push_back(unit_.add_stmt(
          arm.span, hir::HirIf{condition,
                               unit_.add_stmt(arm.span, std::move(wrapped)),
                               HirStmtId{}}));
    }
    // Sealed-family exhaustiveness (S05.3, S09.3.R01.6): every visible class implementer
    // plus an explicit `null` arm (or a `_` arm) must be covered. Struct implementers have
    // no dynamic values and stay out of the runtime family.
    if (types_.is_interface_value(type) && !saw_else) {
      const TypeId iface =
          types_.is_dynamic_interface(type) ? types_.info(type).element : type;
      if (!sealed_interfaces_.contains(iface.value())) {
        error(span, DiagId::MatchOpenNoElse,
              "'match' requires a '_' arm unless the scrutinee is an enum, variant, or "
              "sealed interface");
      } else {
        bool family_open = false;
        std::vector<TypeId> family;
        std::vector<TypeId> candidates;
        for (const auto& [class_value, conformed] : class_interfaces_) {
          (void)conformed;
          candidates.push_back(TypeId{class_value});
        }
        for (const ExtensionEvidence& evidence : extension_evidence_) {
          if (!evidence.valid) continue;
          if (std::find(candidates.begin(), candidates.end(), evidence.target) ==
              candidates.end()) {
            candidates.push_back(evidence.target);
          }
        }
        for (TypeId cls : candidates) {
          if (!types_.is_class(cls)) continue;
          if (!class_conforms(cls, iface)) continue;
          bool visible = false;
          for (const auto& [symbol_name, symbols] : type_symbols_) {
            for (const TypeSymbol& symbol : symbols) {
              if (symbol.type == cls && can_see(symbol.unit, symbol.visibility)) {
                visible = true;
              }
            }
          }
          if (!visible) {
            family_open = true;
            continue;
          }
          family.push_back(cls);
        }
        std::string missing;
        if (!family_covered) {
          for (TypeId cls : family) {
            if (std::find(covered_classes.begin(), covered_classes.end(), cls) ==
                covered_classes.end()) {
              if (!missing.empty()) missing += ", ";
              missing += std::string(types_.name(cls));
            }
          }
        }
        if (family_open) {
          error(span, DiagId::MatchSealedInexhaustive,
                "the sealed family of '" + std::string(types_.name(iface)) +
                    "' has non-public implementers; add a '_' arm");
        } else if (!missing.empty()) {
          error(span, DiagId::MatchSealedInexhaustive,
                "match on sealed '" + std::string(types_.name(iface)) +
                    "' is missing: " + missing);
        } else if (!saw_unguarded_null) {
          error(span, DiagId::MatchNullMissing,
                "match on sealed '" + std::string(types_.name(iface)) +
                    "' is missing 'null'");
        }
      }
    }
    if (types_.is_class(type) && !saw_else && !saw_unguarded_null) {
      // A class type pattern only covers non-null values (05 S05.2.R04.6); `null` needs
      // its own arm or a fallback.
      error(span, DiagId::MatchNullMissing,
            "match on '" + std::string(types_.name(types_.unqualified(type))) +
                "' is missing 'null'");
    }
    for (const auto& arm_moved_set : nullable_arm_moved) {
      moved_places_.insert(arm_moved_set.begin(), arm_moved_set.end());
    }
    hir::HirBlock nullable_block;
    nullable_block.stmts = std::move(nullable_stmts);
    if (saw_else && all_nullable_arms_return) {
      nullable_block.stmts.push_back(unit_.add_stmt(span, hir::HirUnreachable{}));
    }
    return unit_.add_stmt(span, std::move(nullable_block));
  }
  if (!types_.is_error(type) && !types_.is_integer(type) && !types_.is_bool(type) &&
      !types_.is_enum(type) && !variant_match) {
    error(span, DiagId::SemaTypeMismatch,
          "'match' supports integer, bool, enum, and variant scrutinees");
  }

  const std::string temp_name = "$match" + std::to_string(match_counter_++);
  const TypeId temp_type = types_.unqualified(type);
  // A non-moving variant match whose patterns only inspect tags, wildcards, or ref
  // bindings never copies a payload. It can read the scrutinee place directly instead of
  // materializing an owned copy (which would require a derived copy operation even for a
  // move-only payload).
  const bool moved_scrutinee =
      moving_match || move_exprs_.contains(scrutinee.value()) ||
      std::holds_alternative<hir::HirMove>(unit_.expr(scrutinee).data);
  std::optional<hir::HirPlace> alias_scrutinee;
  if (variant_match && !moved_scrutinee) {
    if (const auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(scrutinee).data)) {
      // Index projections carry resolved expression nodes; reusing the place for every
      // arm would reference the same expression node more than once, so only alias
      // index-free places (locals, fields, deref/ref-parameter chains).
      const bool has_index_projection = std::any_of(
          read->place.projections.begin(), read->place.projections.end(),
          [](const hir::HirProjection& projection) {
            return projection.kind == hir::HirProjection::Kind::Index;
          });
      if (!has_index_projection) alias_scrutinee = read->place;
    }
  }
  // The owned scrutinee copy is mutable storage even when the source is a const view
  // (copy/move hooks receive a mutable destination and a const/mutable source).
  LocalId temp{};
  if (!alias_scrutinee.has_value()) {
    temp = add_local(interner_.intern(temp_name), temp_type, false, false, span);
    merge_origins(temp, expr_origins(scrutinee));
  }
  const auto scrutinee_base = [&]() -> hir::HirPlace {
    return alias_scrutinee.has_value() ? *alias_scrutinee : hir::HirPlace{temp, {}};
  };
  const std::size_t scrutinee_base_projections = scrutinee_base().projections.size();
  bool payload_binding_failed = false;
  bool has_ref_payload = false;
  if (variant_match) {
    std::function<bool(const ast::Expr&)> contains_ref_binding =
        [&](const ast::Expr& pattern) {
          if (pattern.kind != ast::NodeKind::Call) return false;
          const auto& call = static_cast<const ast::CallExpr&>(pattern);
          for (const ast::Expr* argument : call.args) {
            if (argument == nullptr) continue;
            if (argument->kind == ast::NodeKind::BindingRefExpr) return true;
            if (argument->kind == ast::NodeKind::Call &&
                contains_ref_binding(*argument)) {
              return true;
            }
          }
          return false;
        };
    for (const ast::MatchArmAst& arm : arm_list) {
      if (arm.pattern != nullptr && contains_ref_binding(*arm.pattern)) {
        has_ref_payload = true;
      }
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
                : "a variant ref payload binding requires an addressable scrutinee");
    }
  }

  std::vector<HirStmtId> bodies;
  std::vector<HirExprId> patterns;               // constant patterns
  std::vector<std::optional<std::uint64_t>> variant_keys;  // alternative index
  std::vector<HirExprId> variant_nested_conditions;  // per arm; invalid = no nested pattern
  bodies.reserve(arm_list.size());
  patterns.reserve(arm_list.size());
  variant_keys.reserve(arm_list.size());
  variant_nested_conditions.reserve(arm_list.size());
  std::optional<std::size_t> wildcard;
  std::unordered_set<std::uint64_t> seen;
  // A guarded arm does not cover its pattern for exhaustiveness (05 S05.2.R04.6).
  std::unordered_set<std::uint64_t> unguarded_seen;
  std::unordered_set<std::string> seen_enum_variants;
  const auto initial_moved = moved_places_;
  std::vector<std::unordered_set<std::string>> arm_moved;

  // Nested variant patterns (03 S03.5.R05.2). A pattern is parsed into an arena tree so
  // lowering can project nested payloads and prove inner exhaustiveness.
  struct VariantPayloadPattern;
  struct VariantPatternNode {
    std::uint32_t alternative = 0;
    std::vector<VariantPayloadPattern> payload;
    std::string key;
  };
  struct VariantPayloadPattern {
    enum class Kind { Binding, RefBinding, Wildcard, Nested } kind = Kind::Binding;
    InternedString name{};
    bool const_ref = false;
    std::size_t nested = 0;  // index into variant_patterns when kind == Nested
  };
  std::vector<VariantPatternNode> variant_patterns;
  std::vector<std::optional<std::size_t>> arm_variant_patterns(arm_list.size());
  std::unordered_set<std::string> seen_variant_pattern_keys;
  // Do not cache `types_.info(type)` here: building earlier arms can grow the type table
  // and reallocate its vector, invalidating the reference for later arms.

  const std::function<std::optional<std::size_t>(const ast::Expr&, TypeId)>
      parse_variant_pattern = [&](const ast::Expr& pattern,
                                  TypeId expected_type)
      -> std::optional<std::size_t> {
    const TypeInfo& expected_info = types_.info(expected_type);
    std::uint32_t alternative = 0;
    bool have_name = false;
    const ast::Expr* base = nullptr;
    const ast::CallExpr* call_pattern = nullptr;
    InternedString alternative_name{};
    bool have_alternative_name = false;
    if (pattern.kind == ast::NodeKind::Field) {
      const auto& field = static_cast<const ast::FieldExpr&>(pattern);
      base = field.base;
      alternative_name = field.field;
      have_alternative_name = true;
    } else if (pattern.kind == ast::NodeKind::Identifier) {
      alternative_name = static_cast<const ast::IdentifierExpr&>(pattern).name;
      have_alternative_name = true;
    } else if (pattern.kind == ast::NodeKind::Call) {
      call_pattern = static_cast<const ast::CallExpr*>(&pattern);
      if (call_pattern->callee->kind == ast::NodeKind::Field) {
        const auto& field = static_cast<const ast::FieldExpr&>(*call_pattern->callee);
        base = field.base;
        alternative_name = field.field;
        have_alternative_name = true;
      } else if (call_pattern->callee->kind == ast::NodeKind::Identifier) {
        alternative_name =
            static_cast<const ast::IdentifierExpr&>(*call_pattern->callee).name;
        have_alternative_name = true;
      }
    }
    if (!have_alternative_name) {
      error(pattern.span, DiagId::SemaUnsupported,
            "variant patterns must name an alternative, e.g. 'Some(x)' or 'V.Alt'");
      return std::nullopt;
    }
    if (base != nullptr &&
        (base->kind == ast::NodeKind::Identifier ||
         base->kind == ast::NodeKind::TypeName)) {
      const auto pattern_type = variant_type_of_base(*base);
      if (!pattern_type.has_value() ||
          types_.unqualified(*pattern_type) != types_.unqualified(expected_type)) {
        error(pattern.span, DiagId::SemaTypeMismatch,
              "variant pattern names a different variant type");
        return std::nullopt;
      }
    }
    for (std::size_t a = 0; a < expected_info.alternatives.size(); ++a) {
      if (expected_info.alternatives[a].name == interner_.view(alternative_name)) {
        alternative = static_cast<std::uint32_t>(a);
        have_name = true;
        break;
      }
    }
    if (!have_name) {
      error(pattern.span, DiagId::SemaUnknownName,
            "variant '" + expected_info.name + "' has no alternative '" +
                std::string(interner_.view(alternative_name)) + "'");
      return std::nullopt;
    }
    const VariantAlt& alt = expected_info.alternatives[alternative];
    const std::size_t binding_count =
        call_pattern != nullptr ? call_pattern->args.size() : 0;
    if (binding_count != alt.payload.size()) {
      error(pattern.span, DiagId::SemaArgumentCount,
            "alternative '" + alt.name + "' expects " +
                std::to_string(alt.payload.size()) + " binding(s), got " +
                std::to_string(binding_count));
      return std::nullopt;
    }
    VariantPatternNode node;
    node.alternative = alternative;
    std::string key = alt.name + "(";
    for (std::size_t b = 0; b < binding_count; ++b) {
      if (b != 0) key += ",";
      const ast::Expr* argument = call_pattern->args[b];
      VariantPayloadPattern payload_pattern;
      const TypeId payload_type = types_.unqualified(alt.payload[b]);
      if (argument->kind == ast::NodeKind::BindingRefExpr) {
        const auto& ref = static_cast<const ast::BindingRefExpr&>(*argument);
        payload_pattern.kind = VariantPayloadPattern::Kind::RefBinding;
        payload_pattern.name = ref.name;
        payload_pattern.const_ref = ref.is_const_ref;
        key += "&";
      } else if (argument->kind == ast::NodeKind::Identifier) {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(*argument);
        if (interner_.view(identifier.name) == "_") {
          payload_pattern.kind = VariantPayloadPattern::Kind::Wildcard;
        } else {
          payload_pattern.kind = VariantPayloadPattern::Kind::Binding;
          payload_pattern.name = identifier.name;
        }
        key += "_";
      } else {
        if (!types_.is_variant(payload_type)) {
          error(argument->span, DiagId::SemaUnsupported,
                "variant payload bindings must be identifiers or ref bindings");
          return std::nullopt;
        }
        const auto nested = parse_variant_pattern(*argument, payload_type);
        if (!nested.has_value()) return std::nullopt;
        payload_pattern.kind = VariantPayloadPattern::Kind::Nested;
        payload_pattern.nested = *nested;
        key += "(";
        key += variant_patterns[*nested].key;
        key += ")";
      }
      node.payload.push_back(payload_pattern);
    }
    key += ")";
    node.key = std::move(key);
    const std::size_t index = variant_patterns.size();
    variant_patterns.push_back(std::move(node));
    return index;
  };

  const std::function<bool(TypeId, const std::vector<const VariantPayloadPattern*>&)>
      variant_covers_all = [&](TypeId payload_type,
                               const std::vector<const VariantPayloadPattern*>&
                                   pats) -> bool {
    if (pats.empty()) return false;
    if (!types_.is_variant(payload_type)) return true;
    for (const VariantPayloadPattern* pattern : pats) {
      if (pattern->kind != VariantPayloadPattern::Kind::Nested) return true;
    }
    const TypeInfo& payload_info = types_.info(payload_type);
    for (std::size_t a = 0; a < payload_info.alternatives.size(); ++a) {
      std::vector<const VariantPatternNode*> group;
      for (const VariantPayloadPattern* pattern : pats) {
        if (pattern->kind != VariantPayloadPattern::Kind::Nested) continue;
        if (variant_patterns[pattern->nested].alternative == a) {
          group.push_back(&variant_patterns[pattern->nested]);
        }
      }
      if (group.empty()) return false;
      const std::vector<TypeId>& nested_payload =
          payload_info.alternatives[a].payload;
      for (std::size_t b = 0; b < nested_payload.size(); ++b) {
        std::vector<const VariantPayloadPattern*> sub;
        for (const VariantPatternNode* nested : group) {
          if (b < nested->payload.size()) sub.push_back(&nested->payload[b]);
        }
        if (!variant_covers_all(nested_payload[b], sub)) return false;
      }
    }
    return true;
  };

  const auto variant_payload_place = [](hir::HirPlace place, std::uint32_t alt,
                                        std::uint32_t position) {
    place.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::VariantPayload, HirExprId{}, alt, position});
    return place;
  };

  const std::function<HirExprId(const VariantPayloadPattern&, TypeId,
                                const hir::HirPlace&, Span)>
      build_nested_variant_condition =
          [&](const VariantPayloadPattern& pattern, TypeId payload_type,
              const hir::HirPlace& value_place, Span span) -> HirExprId {
    (void)payload_type;
    if (pattern.kind != VariantPayloadPattern::Kind::Nested) {
      return unit_.add_expr(types_.bool_type(), span, hir::HirBoolLiteral{true});
    }
    const VariantPatternNode& nested = variant_patterns[pattern.nested];
    hir::HirPlace tag_place = value_place;
    tag_place.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::VariantTag, HirExprId{}, 0, 0});
    const HirExprId tag = unit_.add_expr(
        types_.int_type(), span, hir::HirPlaceRead{tag_place});
    const HirExprId expected = unit_.add_expr(
        types_.int_type(), span, hir::HirIntLiteral{nested.alternative});
    HirExprId condition = unit_.add_expr(
        types_.bool_type(), span,
        hir::HirBinary{BinaryOp::Equal, tag, expected});
    for (std::size_t b = 0; b < nested.payload.size(); ++b) {
      if (nested.payload[b].kind != VariantPayloadPattern::Kind::Nested) continue;
      const HirExprId child = build_nested_variant_condition(
          nested.payload[b],
          types_.info(payload_type).alternatives[nested.alternative].payload[b],
          variant_payload_place(value_place, nested.alternative,
                                static_cast<std::uint32_t>(b)),
          span);
      condition = unit_.add_expr(types_.bool_type(), span,
                                 hir::HirBinary{BinaryOp::LogicalAnd, condition,
                                                child});
    }
    return condition;
  };

  const std::function<void(const VariantPayloadPattern&, TypeId,
                           const hir::HirPlace&, std::size_t,
                           std::vector<std::pair<InternedString, LocalId>>&,
                           std::vector<HirStmtId>&, Span)>
      bind_variant_payload = [&](const VariantPayloadPattern& pattern,
                                 TypeId payload_type,
                                 const hir::HirPlace& value_place, std::size_t depth,
                                 std::vector<std::pair<InternedString, LocalId>>&
                                     bindings,
                                 std::vector<HirStmtId>& initializers, Span span) {
    if (pattern.kind == VariantPayloadPattern::Kind::Wildcard) return;
    if (pattern.kind == VariantPayloadPattern::Kind::Nested) {
      const VariantPatternNode& nested = variant_patterns[pattern.nested];
      for (std::size_t b = 0; b < nested.payload.size(); ++b) {
        bind_variant_payload(
            nested.payload[b],
            types_.info(payload_type).alternatives[nested.alternative].payload[b],
            variant_payload_place(value_place, nested.alternative,
                                  static_cast<std::uint32_t>(b)),
            depth + 1, bindings, initializers, span);
      }
      return;
    }
    const bool by_ref = pattern.kind == VariantPayloadPattern::Kind::RefBinding;
    const bool payload_const =
        scrutinee_const || types_.is_const(payload_type);
    std::unordered_set<std::uint32_t> capability_seen;
    const auto bind_error_placeholder = [&]() {
      const LocalId error_local =
          add_local(pattern.name, types_.error_type(), false, false, span, false);
      scope_[pattern.name] = error_local;
    };
    if (moving_match) {
      if (!type_movable(payload_type, capability_seen)) {
        error(span, DiagId::SemaUnsupported,
              "cannot move a non-movable variant payload out of the match");
        payload_binding_failed = true;
        bind_error_placeholder();
        return;
      }
    } else if (!by_ref && !type_copyable(payload_type, capability_seen)) {
      error(span, DiagId::SemaUnsupported,
            "cannot bind a non-copyable variant payload by value; use 'ref', "
            "'const ref', or 'match move'");
      payload_binding_failed = true;
      bind_error_placeholder();
      return;
    }
    if (by_ref && !pattern.const_ref && payload_const) {
      error(span, DiagId::SemaConstAssignment,
            "a mutable ref binding cannot bind a const payload; use 'const ref'");
    }
    const bool effective_const_ref = pattern.const_ref;
    const TypeId binding_type =
        by_ref ? types_.pointer_to(types_.unqualified(payload_type))
               : (payload_const ? types_.const_type(payload_type) : payload_type);
    const LocalId local = add_local(pattern.name, binding_type, false,
                                    by_ref ? effective_const_ref : false, span, by_ref);
    hir::HirPlace ref_place = value_place;
    if (by_ref && ref_scrutinee.has_value()) {
      // A ref binding points into the original scrutinee, not the match temporary.
      ref_place = *ref_scrutinee;
      ref_place.projections.insert(
          ref_place.projections.end(),
          value_place.projections.begin() +
              static_cast<std::ptrdiff_t>(scrutinee_base_projections),
          value_place.projections.end());
      const std::uint32_t root_alternative =
          value_place.projections.empty()
              ? 0
              : value_place.projections.front().field;
      checked_ref_bindings_[local.value()] = {*ref_scrutinee, root_alternative};
    }
    bindings.emplace_back(pattern.name, local);
    if (by_ref) {
      const HirExprId value =
          unit_.add_expr(binding_type, span, hir::HirAddressOf{ref_place});
      merge_origins(local, expr_origins(value));
      initializers.push_back(unit_.add_stmt(span, hir::HirLocalDecl{local, value}));
      return;
    }
    const TypeId payload_base = types_.unqualified(payload_type);
    const bool aggregate_payload =
        types_.is_struct(payload_base) || types_.is_variant(payload_base) ||
        types_.kind(payload_base) == TypeKind::Union ||
        types_.kind(payload_base) == TypeKind::Array;
    if ((types_.is_struct(payload_base) || types_.is_variant(payload_base)) &&
        hook_for(payload_base, moving_match, false).has_value()) {
      const HirExprId read = unit_.add_expr(payload_type, span,
                                            hir::HirPlaceRead{value_place});
      merge_origins(local, expr_origins(read));
      initializers.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{local, zero_expr(binding_type, span)}));
      emit_fresh_init(initializers, hir::HirPlace{local, {}}, read, binding_type,
                      moving_match, span);
      return;
    }
    const HirExprId value =
        moving_match && aggregate_payload
            ? unit_.add_expr(payload_type, span, hir::HirMove{value_place})
            : unit_.add_expr(payload_type, span, hir::HirPlaceRead{value_place});
    merge_origins(local, expr_origins(value));
    initializers.push_back(unit_.add_stmt(span, hir::HirLocalDecl{local, value}));
  };

  for (std::size_t i = 0; i < arm_list.size(); ++i) {
    const ast::MatchArmAst& arm = arm_list[i];
    if (arm.pattern == nullptr) {
      if (wildcard.has_value()) {
        error(arm.span, DiagId::SemaDuplicateName,
              std::string("duplicate '") + (arm.is_else ? "else" : "_") + "' match arm");
      } else {
        wildcard = i;
      }
      moved_places_ = initial_moved;
      ++control_depth_;
      bodies.push_back(build_match_arm_body(arm, result_local, result_type));
      --control_depth_;
      arm_moved.push_back(moved_places_);
      patterns.push_back(HirExprId{});
      variant_keys.push_back(std::nullopt);
      variant_nested_conditions.push_back(HirExprId{});
      continue;
    }

    if (variant_match) {
      std::optional<std::size_t> pattern_index =
          parse_variant_pattern(*arm.pattern, type);
      arm_variant_patterns[i] = pattern_index;
      std::optional<std::uint32_t> alternative;
      HirExprId nested_condition{};
      HirStmtId body{};
      if (pattern_index.has_value()) {
        const VariantPatternNode& pattern = variant_patterns[*pattern_index];
        alternative = pattern.alternative;
        const VariantAlt alt = types_.info(type).alternatives[*alternative];
        std::vector<std::pair<InternedString, LocalId>> bindings;
        std::vector<HirStmtId> initializers;
        const bool scoped_bindings = !pattern.payload.empty();
        // Capture the enclosing scope before `add_local` inserts the bindings into it.
        const auto saved_scope = scope_;
        const auto saved_checked = checked_ref_bindings_;
        if (scoped_bindings) scope_declared_.push_back({});
        for (std::size_t b = 0; b < pattern.payload.size(); ++b) {
          const hir::HirPlace value_place = variant_payload_place(
              scrutinee_base(), *alternative,
              static_cast<std::uint32_t>(b));
          bind_variant_payload(pattern.payload[b], alt.payload[b], value_place, 0,
                               bindings, initializers, arm.span);
          if (pattern.payload[b].kind == VariantPayloadPattern::Kind::Nested) {
            const HirExprId child = build_nested_variant_condition(
                pattern.payload[b], alt.payload[b], value_place, arm.span);
            nested_condition =
                nested_condition.valid()
                    ? unit_.add_expr(types_.bool_type(), arm.span,
                                     hir::HirBinary{BinaryOp::LogicalAnd,
                                                    nested_condition, child})
                    : child;
          }
        }


        const auto saved_scope_inner = scope_;
        const auto saved_checked_inner = checked_ref_bindings_;
        moved_places_ = initial_moved;
        const HirStmtId arm_body =
            build_match_arm_body(arm, result_local, result_type);
        scope_ = saved_scope_inner;
        checked_ref_bindings_ = saved_checked_inner;
        scope_ = saved_scope;
        checked_ref_bindings_ = saved_checked;
        arm_moved.push_back(moved_places_);

        hir::HirBlock wrapped;
        wrapped.stmts = std::move(initializers);
        if (arm_body.valid()) wrapped.stmts.push_back(arm_body);
        // A normally completed arm releases its bindings before the scope exit.
        for (const auto& [binding_name, binding_local] : bindings) {
          (void)binding_name;
          wrapped.stmts.push_back(unit_.add_stmt(
              arm.span, hir::HirRelease{hir::HirPlace{binding_local, {}}}));
        }
        body = unit_.add_stmt(arm.span, std::move(wrapped));

        if (!seen_variant_pattern_keys.insert(pattern.key).second) {
          error(arm.span, DiagId::SemaDuplicateName, "duplicate match alternative");
        }
        if (arm.guard == nullptr) unguarded_seen.insert(*alternative);
        if (scoped_bindings) scope_declared_.pop_back();
      } else {
        moved_places_ = initial_moved;
        body = build_match_arm_body(arm, result_local, result_type);
        arm_moved.push_back(moved_places_);
      }
      bodies.push_back(body);
      patterns.push_back(HirExprId{});
      variant_keys.push_back(alternative.has_value()
                                 ? std::optional<std::uint64_t>(*alternative)
                                 : std::nullopt);
      variant_nested_conditions.push_back(nested_condition);
      continue;
    }

    // Enum variants are distinct patterns by name even when their values alias (S03.3.R02).
    bool enum_variant_pattern = false;
    std::string enum_variant_name;
    if (arm.pattern->kind == ast::NodeKind::Field) {
      const auto& field = static_cast<const ast::FieldExpr&>(*arm.pattern);
      if (field.base != nullptr && field.base->kind == ast::NodeKind::Identifier) {
        const auto& base = static_cast<const ast::IdentifierExpr&>(*field.base);
        const auto enum_type = peek_type(interner_.view(base.name));
        if (enum_type.has_value() && types_.is_enum(*enum_type)) {
          enum_variant_pattern = true;
          enum_variant_name = std::string(interner_.view(base.name)) + "." +
                              std::string(interner_.view(field.field));
        }
      }
    }
    const TypeId pattern_type = types_.is_enum(type) ? types_.unqualified(type) : type;
    const HirExprId pattern = build_expr(*arm.pattern, pattern_type);
    const hir::HirExpr* pattern_expr = &unit_.expr(pattern);
    // A const enum receiver can wrap its literal in a const-compatible conversion; the
    // pattern is still a constant once the transparent wrapper is removed.
    while (true) {
      if (const auto* convert = std::get_if<hir::HirConvert>(&pattern_expr->data)) {
        pattern_expr = &unit_.expr(convert->value);
        continue;
      }
      if (const auto* cast = std::get_if<hir::HirCast>(&pattern_expr->data)) {
        pattern_expr = &unit_.expr(cast->value);
        continue;
      }
      break;
    }
    std::optional<std::uint64_t> key;
    if (const auto* literal = std::get_if<hir::HirIntLiteral>(&pattern_expr->data)) {
      key = literal->value;
    } else if (const auto* literal = std::get_if<hir::HirBoolLiteral>(&pattern_expr->data)) {
      key = literal->value ? 1 : 0;
    } else if (const auto* literal = std::get_if<hir::HirCharLiteral>(&pattern_expr->data)) {
      key = literal->value;
    }
    if (!key.has_value()) {
      error(arm.span, DiagId::SemaNotConstant, "match patterns must be constants");
    } else if (enum_variant_pattern) {
      if (!seen_enum_variants.insert(enum_variant_name).second) {
        error(arm.span, DiagId::SemaDuplicateName, "duplicate match pattern");
      }
      seen.insert(*key);
      if (arm.guard == nullptr) unguarded_seen.insert(*key);
    } else if (!seen.insert(*key).second) {
      error(arm.span, DiagId::SemaDuplicateName, "duplicate match pattern");
    } else if (arm.guard == nullptr) {
      unguarded_seen.insert(*key);
    }
    patterns.push_back(pattern);
    variant_keys.push_back(std::nullopt);
    variant_nested_conditions.push_back(HirExprId{});
    ++control_depth_;
      moved_places_ = initial_moved;
      bodies.push_back(build_match_arm_body(arm, result_local, result_type));
      arm_moved.push_back(moved_places_);
      --control_depth_;
  }

  // Strict: a value moved in any arm is possibly moved after the match.
  moved_places_ = initial_moved;
  for (const auto& arm : arm_moved) {
    moved_places_.insert(arm.begin(), arm.end());
  }

  if (wildcard.has_value() && *wildcard + 1 != arm_list.size()) {
    const ast::MatchArmAst& wildcard_arm = arm_list[*wildcard];
    error(wildcard_arm.span, DiagId::MatchArmPosition,
          std::string("the '") + (wildcard_arm.is_else ? "else" : "_") + "' match arm must be last");
  }

  if (!wildcard.has_value()) {
    if (types_.is_enum(type)) {
      const TypeInfo& info = types_.info(type);
      std::string missing;
      for (const EnumVariant& variant : info.variants) {
        const auto key = static_cast<std::uint64_t>(variant.value);
        if (unguarded_seen.contains(key)) continue;
        if (!missing.empty()) missing += ", ";
        missing += variant.name;
      }
      if (!missing.empty()) {
        error(span, DiagId::SemaNonExhaustive,
              "match on '" + info.name + "' is missing: " + missing);
      }
    } else if (variant_match) {
      const TypeInfo& info = types_.info(type);
      std::string missing;
      for (std::size_t a = 0; a < info.alternatives.size(); ++a) {
        const VariantAlt& alt = info.alternatives[a];
        std::vector<std::vector<const VariantPayloadPattern*>> position_patterns(
            alt.payload.size());
        bool any_pattern = false;
        for (std::size_t i = 0; i < arm_list.size(); ++i) {
          if (arm_list[i].guard != nullptr) continue;
          if (!arm_variant_patterns[i].has_value()) continue;
          const VariantPatternNode& pattern =
              variant_patterns[*arm_variant_patterns[i]];
          if (pattern.alternative != a) continue;
          if (pattern.payload.size() != alt.payload.size()) continue;
          any_pattern = true;
          for (std::size_t b = 0; b < pattern.payload.size(); ++b) {
            position_patterns[b].push_back(&pattern.payload[b]);
          }
        }
        bool covered = any_pattern;
        for (std::size_t b = 0; b < alt.payload.size(); ++b) {
          if (!variant_covers_all(alt.payload[b], position_patterns[b])) {
            covered = false;
            break;
          }
        }
        if (!covered) {
          if (!missing.empty()) missing += ", ";
          missing += alt.name;
        }
      }
      if (!missing.empty()) {
        error(span, DiagId::SemaNonExhaustive,
              "match on '" + info.name + "' is missing: " + missing);
      }
    } else if (types_.is_bool(type)) {
      // Unguarded `true` and `false` arm_list cover the whole bool domain.
      bool has_true = false;
      bool has_false = false;
      for (const ast::MatchArmAst& arm : arm_list) {
        if (arm.guard != nullptr || arm.pattern == nullptr) continue;
        if (arm.pattern->kind != ast::NodeKind::BoolLiteral) continue;
        if (static_cast<const ast::BoolLiteral&>(*arm.pattern).value) {
          has_true = true;
        } else {
          has_false = true;
        }
      }
      if (!has_true || !has_false) {
        error(span, DiagId::SemaNonExhaustive,
              "'match' on bool is missing true or false");
      }
    } else if (!types_.is_error(type)) {
      error(span, DiagId::MatchOpenNoElse,
            "'match' requires a '_' arm unless the scrutinee is an enum or variant");
    }
  }

  HirStmtId chain = wildcard.has_value()
                        ? bodies[*wildcard]
                        : unit_.add_stmt(span, hir::HirUnreachable{});

  if (variant_match) {
    // Arms are grouped by alternative for coverage diagnostics; lowering checks each arm
    // condition (tag and nested payload pattern) in source order so a failed inner match
    // falls through to subsequent arms instead of reaching unreachable.
    std::vector<std::vector<std::size_t>> groups(
        types_.info(type).alternatives.size());
    for (std::size_t i = 0; i < arm_list.size(); ++i) {
      if (variant_keys[i].has_value()) {
        groups[*variant_keys[i]].push_back(i);
      }
    }
    for (std::size_t alternative = 0; alternative < groups.size(); ++alternative) {
      const std::vector<std::size_t>& group = groups[alternative];
      if (group.empty()) continue;
      bool saw_unconditional = false;
      for (std::size_t i : group) {
        if (!variant_nested_conditions[i].valid()) {
          if (saw_unconditional) {
            error(arm_list[i].span, DiagId::SemaDuplicateName,
                  "match pattern is unreachable after an arm covering the alternative");
          }
          saw_unconditional = true;
        } else if (saw_unconditional) {
          error(arm_list[i].span, DiagId::SemaDuplicateName,
                "match pattern is unreachable after an arm covering the alternative");
        }
      }
    }
    for (std::size_t alternative = groups.size(); alternative-- > 0;) {
      for (auto it = groups[alternative].rbegin(); it != groups[alternative].rend();
           ++it) {
        const std::size_t i = *it;
        hir::HirPlace tag_place = scrutinee_base();
        tag_place.projections.push_back(hir::HirProjection{
            hir::HirProjection::Kind::VariantTag, HirExprId{}, 0, 0});
        const HirExprId tag = unit_.add_expr(
            types_.int_type(), arm_list[i].span, hir::HirPlaceRead{tag_place});
        const HirExprId tag_value = unit_.add_expr(
            types_.int_type(), arm_list[i].span,
            hir::HirIntLiteral{static_cast<std::uint64_t>(alternative)});
        HirExprId condition = unit_.add_expr(
            types_.bool_type(), arm_list[i].span,
            hir::HirBinary{BinaryOp::Equal, tag, tag_value});
        if (variant_nested_conditions[i].valid()) {
          condition = unit_.add_expr(
              types_.bool_type(), arm_list[i].span,
              hir::HirBinary{BinaryOp::LogicalAnd, condition,
                             variant_nested_conditions[i]});
        }
        chain = unit_.add_stmt(
            arm_list[i].span, hir::HirIf{condition, bodies[i], chain});
      }
    }
  } else {
    for (std::size_t i = arm_list.size(); i-- > 0;) {
      if (arm_list[i].pattern == nullptr) continue;
      HirExprId lhs;
      HirExprId rhs;
      if (variant_keys[i].has_value()) {
        lhs = unit_.add_expr(
            types_.int_type(), arm_list[i].span,
            hir::HirPlaceRead{hir::HirPlace{
                temp, {hir::HirProjection{hir::HirProjection::Kind::VariantTag,
                                          HirExprId{}, 0, 0}}}});
        rhs = unit_.add_expr(types_.int_type(), arm_list[i].span,
                             hir::HirIntLiteral{*variant_keys[i]});
      } else {
        lhs = unit_.add_expr(
            temp_type, arm_list[i].span, hir::HirPlaceRead{hir::HirPlace{temp, {}}});
        rhs = patterns[i];
      }
      const HirExprId equal =
          unit_.add_expr(types_.bool_type(), arm_list[i].span,
                         hir::HirBinary{BinaryOp::Equal, lhs, rhs});
      chain = unit_.add_stmt(arm_list[i].span,
                             hir::HirIf{equal, bodies[i], chain});
    }
  }

  HirStmtId init;
  bool hook_init = false;
  bool declaration_init = false;
  if (!alias_scrutinee.has_value() && variant_match &&
      (member_hooks_needed(type, false, false) ||
       member_hooks_needed(type, true, false))) {
    // The scrutinee temporary is an owned value. A `move` scrutinee moves through the
    // derived move operation; a borrowed place is copied through the derived copy
    // operation; a temporary value transfers into the temporary declaration.
    if (moved_scrutinee) {
      if (const auto* move = std::get_if<hir::HirMove>(&unit_.expr(scrutinee).data)) {
        const hir::HirPlace move_place = move->place;
        unit_.expr(scrutinee).data = hir::HirPlaceRead{move_place};
      }
      if (const auto hook = hook_for(type, true, false)) {
        const HirExprId slot = unit_.add_expr(types_.pointer_to(temp_type), span,
                                              hir::HirAddressOf{hir::HirPlace{temp, {}}});
        const HirExprId argument = ref_argument(scrutinee, *hook, span);
        const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                              hir::HirCall{*hook, {slot, argument}});
        note_call_arguments(*hook, 0, {slot, argument}, span);
        init = unit_.add_stmt(span, hir::HirExprStmt{call});
        hook_init = true;
      } else {
        if (!payload_binding_failed) {
          error(span, DiagId::SemaUnsupported,
                "this variant has no derived move operation");
        }
        declaration_init = true;
      }
    } else if (is_place_value(scrutinee)) {
      if (const auto hook = hook_for(type, false, false)) {
        const HirExprId slot = unit_.add_expr(types_.pointer_to(temp_type), span,
                                              hir::HirAddressOf{hir::HirPlace{temp, {}}});
        const HirExprId argument = ref_argument(scrutinee, *hook, span);
        const HirExprId call = unit_.add_expr(types_.void_type(), span,
                                              hir::HirCall{*hook, {slot, argument}});
        note_call_arguments(*hook, 0, {slot, argument}, span);
        init = unit_.add_stmt(span, hir::HirExprStmt{call});
        hook_init = true;
      } else {
        if (!payload_binding_failed) {
          error(span, DiagId::SemaUnsupported,
                "this variant has no derived copy operation");
        }
        declaration_init = true;
      }
    } else {
      // A constructed or returned temporary transfers its storage into the match temp.
      declaration_init = true;
    }
  }
  if (!alias_scrutinee.has_value() && !hook_init && !declaration_init) {
    init = unit_.add_stmt(span, hir::HirAssign{hir::HirPlace{temp, {}}, scrutinee});
  }
  hir::HirBlock block;
  // Declaring the scrutinee temporary in the match block lets every exit path
  // (including continue/break/return from an arm) release it through scope drops.
  if (!alias_scrutinee.has_value()) {
    if (declaration_init) {
      block.stmts.push_back(
          unit_.add_stmt(span, hir::HirLocalDecl{temp, scrutinee}));
    } else {
      block.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{temp, zero_expr(temp_type, span)}));
      block.stmts.push_back(init);
    }
  } else {
    // The alias path does not materialize the scrutinee expression; keep it reachable.
    block.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{scrutinee}));
  }
  block.stmts.push_back(chain);
  return unit_.add_stmt(span, std::move(block));
}
}  // namespace muc
