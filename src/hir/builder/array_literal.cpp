// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      array literals [...] and struct/union brace initializers {...}
// not:       constructor call argument resolution or default-value construction
// pass:      sema → hir
// concept:   aggregate initialization

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

bool HirBuilder::has_user_constructor(TypeId type) const {
  type = types_.unqualified(type);
  if (copy_ctor_ids_.contains(type.value()) || move_ctor_ids_.contains(type.value())) {
    return true;
  }
  const auto found = ctor_lists_.find(type.value());
  if (found == ctor_lists_.end()) return false;
  for (FuncId id : found->second) {
    if (!unit_.function(id).is_synthesized_default) return true;
  }
  return false;
}

HirExprId HirBuilder::build_bracketed_array_literal(const ast::ArrayLiteralExpr& literal,
                                                    TypeId expected, Span span) {
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, span, std::move(data));
  };
  const TypeId expected_base =
      types_.valid(expected) && !types_.is_error(expected)
          ? types_.unqualified(expected)
          : TypeId{};
  const bool expect_static =
      expected_base.valid() && types_.kind(expected_base) == TypeKind::Array;
  const bool expect_dynamic =
      expected_base.valid() && types_.is_dynamic_array(expected_base);
  const bool expect_elements =
      expected_base.valid() && types_.is_elements(expected_base);

  const auto manifest_int = [&](const ast::Expr& expression) -> std::optional<std::int64_t> {
    const auto constant = eval_manifest(expression);
    if (!constant.has_value() || constant->kind != ManifestConstant::Kind::Integer) {
      return std::nullopt;
    }
    return constant->integer;
  };
  const auto range_bounds = [&](const ast::RangePatternExpr& range, std::int64_t& begin,
                                std::int64_t& end) -> bool {
    const auto first = manifest_int(*range.begin);
    const auto last = manifest_int(*range.end);
    if (!first.has_value() || !last.has_value()) {
      error(range.span, DiagId::SemaTypeMismatch,
            "range fill requires integer compile-time constants");
      return false;
    }
    begin = *first;
    end = *last;
    return true;
  };
  const auto range_count = [&](std::int64_t begin, std::int64_t end, bool inclusive,
                               bool& overflow) -> std::uint64_t {
    overflow = false;
    if (begin > end) return 0;
    const std::uint64_t distance =
        static_cast<std::uint64_t>(end) - static_cast<std::uint64_t>(begin);
    if (inclusive && distance == std::numeric_limits<std::uint64_t>::max()) {
      overflow = true;
      return 0;
    }
    const std::uint64_t count = inclusive ? distance + 1 : distance;
    if (count > kMaxExpandedArrayElements) overflow = true;
    return count;
  };
  const auto range_default_type = [&](std::int64_t begin, std::int64_t end) -> TypeId {
    const std::int64_t low = std::min(begin, end);
    const std::int64_t high = std::max(begin, end);
    if (low >= std::numeric_limits<std::int32_t>::min() &&
        high <= std::numeric_limits<std::int32_t>::max()) {
      return types_.int_type();
    }
    return types_.long_type();
  };

  struct InferredArray {
    TypeId element{};
    std::uint64_t count = 0;
    bool ok = true;
  };
  std::function<InferredArray(const ast::ArrayLiteralExpr&)> infer_array;
  std::function<TypeId(const ast::Expr&, bool&)> infer_element;
  const auto combine_types = [&](TypeId left, TypeId right, Span where) -> TypeId {
    if (!types_.valid(left) || types_.is_error(left)) return right;
    if (!types_.valid(right) || types_.is_error(right)) return left;
    if (left == right) return left;
    if (types_.const_compatible(left, right)) return types_.unqualified(left);
    if (types_.is_numeric(left) && types_.is_numeric(right)) {
      const TypeId join = types_.common_numeric_type(left, right);
      if (join.valid()) return join;
    }
    error(where, DiagId::NoCommonType,
          "array literal elements have incompatible types '" + type_name(left) +
              "' and '" + type_name(right) + "'");
    return types_.error_type();
  };
  infer_element = [&](const ast::Expr& element, bool& ok) -> TypeId {
    ok = true;
    if (element.kind == ast::NodeKind::NamedInit) {
      error(element.span, DiagId::SemaTypeMismatch,
            "named initializers are only allowed in struct/union '{...}' initializers");
      ok = false;
      return types_.error_type();
    }
    if (element.kind == ast::NodeKind::RangePatternExpr) {
      const auto& range = static_cast<const ast::RangePatternExpr&>(element);
      std::int64_t begin = 0;
      std::int64_t end = 0;
      if (!range_bounds(range, begin, end)) {
        ok = false;
        return types_.error_type();
      }
      bool overflow = false;
      (void)range_count(begin, end, range.inclusive, overflow);
      if (overflow) {
        error(element.span, DiagId::SemaTypeMismatch,
              "range fill produces too many elements");
        ok = false;
        return types_.error_type();
      }
      return range_default_type(begin, end);
    }
    if (element.kind == ast::NodeKind::ArrayLiteral) {
      const auto& nested = static_cast<const ast::ArrayLiteralExpr&>(element);
      if (!nested.bracketed) {
        error(element.span, DiagId::SemaTypeMismatch,
              "cannot infer a brace initializer without an expected type");
        ok = false;
        return types_.error_type();
      }
      const InferredArray inner = infer_array(nested);
      ok = inner.ok;
      if (!inner.ok || inner.count == 0) {
        error(element.span, DiagId::SemaTypeMismatch,
              "cannot infer type of empty nested array literal");
        ok = false;
        return types_.error_type();
      }
      return types_.array_of(inner.element, inner.count);
    }
    const auto guessed = infer_expr_type(element);
    if (!guessed.has_value()) {
      error(element.span, DiagId::SemaTypeMismatch,
            "cannot infer the element type of this array literal");
      ok = false;
      return types_.error_type();
    }
    return *guessed;
  };
  infer_array = [&](const ast::ArrayLiteralExpr& array) -> InferredArray {
    InferredArray result;
    for (const ast::Expr* element : array.elements) {
      if (element == nullptr) continue;
      if (element->kind == ast::NodeKind::RangePatternExpr) {
        const auto& range = static_cast<const ast::RangePatternExpr&>(*element);
        std::int64_t begin = 0;
        std::int64_t end = 0;
        if (!range_bounds(range, begin, end)) {
          result.ok = false;
          continue;
        }
        bool overflow = false;
        const std::uint64_t count = range_count(begin, end, range.inclusive, overflow);
        if (overflow) {
          error(element->span, DiagId::SemaTypeMismatch,
                "range fill produces too many elements");
          result.ok = false;
          continue;
        }
        const TypeId type = range_default_type(begin, end);
        result.element = combine_types(result.element, type, element->span);
        if (types_.is_error(result.element)) result.ok = false;
        result.count += count;
        continue;
      }
      bool ok = true;
      const TypeId type = infer_element(*element, ok);
      if (!ok) {
        result.ok = false;
        continue;
      }
      result.element = combine_types(result.element, type, element->span);
      if (types_.is_error(result.element)) result.ok = false;
      result.count += 1;
    }
    if (result.count > kMaxExpandedArrayElements) {
      error(array.span, DiagId::SemaTypeMismatch, "array literal is too large");
      result.ok = false;
    }
    return result;
  };

  const auto build_integer_value = [&](TypeId element_type, std::int64_t value,
                                       Span where) -> HirExprId {
    if (types_.is_integer(element_type)) {
      const bool negative = value < 0;
      if (negative && !types_.is_signed_integer(element_type)) {
        error(where, DiagId::SemaTypeMismatch,
              "range fill value does not fit in unsigned element type");
        return make_error(where);
      }
      if (!types_.integer_value_fits(element_type, value)) {
        error(where, DiagId::SemaTypeMismatch,
              "range fill value does not fit in element type");
        return make_error(where);
      }
      return unit_.add_expr(element_type, where,
                            hir::HirIntLiteral{static_cast<std::uint64_t>(value)});
    }
    if (types_.is_float(element_type)) {
      return unit_.add_expr(element_type, where,
                            hir::HirFloatLiteral{static_cast<double>(value)});
    }
    if (types_.is_enum(element_type)) {
      if (!types_.integer_value_fits(types_.enum_underlying(element_type), value)) {
        error(where, DiagId::SemaTypeMismatch,
              "range fill value does not fit in element type");
        return make_error(where);
      }
      bool declared = false;
      for (const EnumVariant& variant : types_.info(element_type).variants) {
        if (variant.value == value) {
          declared = true;
          break;
        }
      }
      if (!declared) {
        error(where, DiagId::SemaTypeMismatch,
              "range fill value is not a declared enum member");
        return make_error(where);
      }
      return unit_.add_expr(element_type, where,
                            hir::HirIntLiteral{static_cast<std::uint64_t>(value)});
    }
    error(where, DiagId::SemaTypeMismatch,
          "range fill requires a numeric or enum element type");
    return make_error(where);
  };

  const auto expand_range = [&](const ast::RangePatternExpr& range, TypeId element_type,
                                std::vector<HirExprId>& out, bool has_limit,
                                std::uint64_t limit) -> bool {
    std::int64_t begin = 0;
    std::int64_t end = 0;
    if (!range_bounds(range, begin, end)) return false;
    bool overflow = false;
    const std::uint64_t count = range_count(begin, end, range.inclusive, overflow);
    if (overflow) {
      error(range.span, DiagId::SemaTypeMismatch, "range fill produces too many elements");
      return false;
    }
    if (has_limit && out.size() + count > limit) {
      error(range.span, DiagId::SemaTypeMismatch,
            "range fill exceeds the array literal length");
      return false;
    }
    if (out.size() + count > kMaxExpandedArrayElements) {
      error(range.span, DiagId::SemaTypeMismatch, "array literal is too large");
      return false;
    }
    std::int64_t value = begin;
    bool ok = true;
    for (std::uint64_t i = 0; i < count; ++i) {
      const HirExprId element = build_integer_value(element_type, value, range.span);
      if (!types_.valid(unit_.expr(element).type) || types_.is_error(unit_.expr(element).type)) {
        ok = false;
      }
      out.push_back(element);
      if (i + 1 < count) ++value;
    }
    return ok;
  };

  const auto build_values = [&](TypeId element_type, std::uint64_t target_length,
                                bool has_limit, bool fill, std::vector<HirExprId>& out) -> bool {
    bool ok = true;
    for (const ast::Expr* element : literal.elements) {
      if (element == nullptr) continue;
      if (element->kind == ast::NodeKind::NamedInit) {
        error(element->span, DiagId::SemaTypeMismatch,
              "named initializers are only allowed in struct/union '{...}' initializers");
        ok = false;
        continue;
      }
      if (element->kind == ast::NodeKind::RangePatternExpr) {
        const auto& range = static_cast<const ast::RangePatternExpr&>(*element);
        if (!expand_range(range, element_type, out, has_limit, target_length)) ok = false;
        continue;
      }
      if (has_limit && out.size() >= target_length) {
        error(element->span, DiagId::SemaTypeMismatch,
              "array literal has too many elements for '" + type_name(expected) + "'");
        ok = false;
        continue;
      }
      if (out.size() >= kMaxExpandedArrayElements) {
        error(element->span, DiagId::SemaTypeMismatch, "array literal is too large");
        ok = false;
        continue;
      }
      out.push_back(as_moved_value(build_expr(*element, element_type)));
    }
    if (!ok) return false;
    if (has_limit && out.size() > target_length) {
      error(literal.span, DiagId::SemaTypeMismatch,
            "array literal has too many elements for '" + type_name(expected) + "'");
      return false;
    }
    if (fill) {
      if (out.size() < target_length) {
        std::unordered_set<std::uint32_t> default_seen;
        if (!type_has_default_value(element_type, default_seen)) {
          error(span, DiagId::SemaMissingInitializer,
                "type '" + type_name(element_type) + "' has no default value");
          return false;
        }
        while (out.size() < target_length) {
          out.push_back(default_value(element_type, span));
        }
      }
    }
    return true;
  };

  const auto make_elements_view = [&](TypeId elements_type, TypeId element_type,
                                      std::vector<HirExprId> values) -> HirExprId {
    const std::uint64_t count = values.size();
    const TypeId pointer_type = types_.pointer_to(element_type);
    HirExprId pointer{};
    if (count == 0) {
      pointer = unit_.add_expr(pointer_type, span, hir::HirNullLiteral{});
    } else {
      const TypeId array_type =
          types_.array_of(element_type, static_cast<std::uint64_t>(count));
      const HirExprId array_value =
          unit_.add_expr(array_type, span, hir::HirArrayLiteral{std::move(values)});
      const LocalId temp = add_local(
          interner_.intern("$elemlit" + std::to_string(match_counter_++)), array_type,
          false, false, span, false);
      pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{temp, array_value}));
      const HirExprId zero_index =
          unit_.add_expr(types_.isize_type(), span, hir::HirIntLiteral{0});
      hir::HirPlace place{
          temp, {hir::HirProjection{hir::HirProjection::Kind::Index, zero_index, 0}}};
      pointer = unit_.add_expr(pointer_type, span, hir::HirAddressOf{place});
    }
    const HirExprId length = unit_.add_expr(
        types_.isize_type(), span, hir::HirIntLiteral{count});
    return unit_.add_expr(
        elements_type, span,
        hir::HirStructLiteral{std::vector<HirExprId>{pointer, length}});
  };

  if (expect_static) {
    const TypeInfo& array = types_.info(expected_base);
    std::uint64_t total_elements = 0;
    if (!static_array_element_count(expected_base, kMaxExpandedArrayElements,
                                    total_elements)) {
      error(span, DiagId::SemaTypeMismatch,
            "array initializer exceeds the element expansion limit");
      return make_error(span);
    }
    std::vector<HirExprId> values;
    if (!build_values(array.element, array.length, true, true, values)) {
      return make_error(span);
    }
    return add(expected, hir::HirArrayLiteral{std::move(values)});
  }

  if (expect_dynamic) {
    const TypeId element = types_.info(expected_base).element;
    std::vector<HirExprId> values;
    if (!build_values(element, 0, false, false, values)) return make_error(span);
    const TypeId isize = types_.isize_type();
    TypeId leaf = element;
    std::uint64_t static_count = 1;
    while (types_.kind(leaf) == TypeKind::Array) {
      static_count *= types_.info(leaf).length;
      leaf = types_.info(leaf).element;
    }
    const LocalId temp = add_local(
        interner_.intern("$dynlit" + std::to_string(match_counter_++)), expected, false,
        false, span, false);
    const HirExprId length = unit_.add_expr(
        isize, span,
        hir::HirIntLiteral{static_cast<std::uint64_t>(values.size())});
    check_ref_params_before_throw(span, true);
    const HirExprId allocation = unit_.add_expr(
        expected, span, hir::HirNewArray{element, length, leaf, static_count, FuncId{}});
    pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{temp, allocation}));
    for (std::size_t i = 0; i < values.size(); ++i) {
      const HirExprId index = unit_.add_expr(
          isize, span, hir::HirIntLiteral{static_cast<std::uint64_t>(i)});
      const hir::HirPlace place{
          temp, {hir::HirProjection{hir::HirProjection::Kind::Index, index, 0}}};
      emit_fresh_init(pending_stmts_, place, values[i], element,
                      move_exprs_.contains(values[i].value()), span);
    }
    return add(expected, hir::HirPlaceRead{hir::HirPlace{temp, {}}});
  }

  if (expect_elements) {
    const TypeId element = types_.info(expected_base).element;
    std::vector<HirExprId> values;
    if (!build_values(element, 0, false, false, values)) return make_error(span);
    return make_elements_view(expected, element, std::move(values));
  }

  // No array-shaped expected type: infer a static array type from the elements.
  const InferredArray inferred = infer_array(literal);
  if (!inferred.ok) return make_error(span);
  if (inferred.count == 0 && literal.elements.empty() &&
      types_.valid(expected_base) &&
      (types_.is_struct(expected_base) || types_.is_class(expected_base)) &&
      !types_.is_elements(expected_base)) {
    TypeId element_type{};
    bool ambiguous = false;
    if (const auto found = ctor_lists_.find(expected_base.value());
        found != ctor_lists_.end()) {
      for (FuncId id : found->second) {
        const hir::HirFunction& function = unit_.function(id);
        if (!function.is_implicit || function.params.size() != 2) continue;
        const hir::HirLocal& param = function.locals[function.params[1].value()];
        if (param.mode != hir::ParamMode::Value && param.mode != hir::ParamMode::ConstRef) {
          continue;
        }
        TypeId param_base = types_.unqualified(param.type);
        if (param.mode == hir::ParamMode::ConstRef && types_.is_pointer(param_base)) {
          param_base = types_.unqualified(types_.info(param_base).element);
        }
        if (!types_.is_elements(param_base)) continue;
        const TypeId candidate = types_.info(param_base).element;
        if (!element_type.valid()) {
          element_type = candidate;
        } else if (types_.unqualified(element_type) != types_.unqualified(candidate)) {
          ambiguous = true;
        }
      }
    }
    if (ambiguous) {
      error(span, DiagId::SemaTypeMismatch,
            "cannot infer the element type of '[]' for '" + type_name(expected) + "'");
      return make_error(span);
    }
    if (element_type.valid()) {
      const TypeId view_type = types_.elements_type(element_type);
      const HirExprId view = make_elements_view(view_type, element_type, {});
      return coerce(view, expected, span);
    }
  }
  if (inferred.count == 0 || !types_.valid(inferred.element)) {
    error(span, DiagId::SemaTypeMismatch,
          "an empty array literal '[]' needs an expected array or Elements type");
    return make_error(span);
  }
  const TypeId array_type =
      types_.array_of(inferred.element, static_cast<std::uint64_t>(inferred.count));
  std::vector<HirExprId> values;
  if (!build_values(inferred.element, inferred.count, true, true, values)) {
    return make_error(span);
  }
  const HirExprId value = unit_.add_expr(array_type, span,
                                         hir::HirArrayLiteral{std::move(values)});
  if (types_.valid(expected) && !types_.is_error(expected)) {
    return coerce(value, expected, span);
  }
  return value;
}

HirExprId HirBuilder::build_struct_brace_literal(TypeId type,
                                                 const ast::ArrayLiteralExpr& literal,
                                                 Span span) {
  const TypeId base = types_.unqualified(type);
  const TypeInfo& info = types_.info(base);
  if (has_user_constructor(base)) {
    error(span, DiagId::SemaTypeMismatch,
          "struct '" + info.name +
              "' has a user-defined constructor and cannot use '{...}' aggregate "
              "initialization");
    return make_error(span);
  }
  const ast::StructDecl* declaration = find_struct_declaration(base);
  LocalId literal_self{};
  const auto ensure_literal_self = [&]() {
    if (!literal_self.valid()) {
      literal_self = add_local(
          interner_.intern("$dmi_self" + std::to_string(match_counter_++)),
          types_.pointer_to(base), false, false, span);
    }
    return literal_self;
  };
  struct PendingInit {
    const ast::Expr* expr = nullptr;
    bool promoted = false;
    std::optional<PromotedField> promoted_field;
    Span wrap_span{};
  };
  std::vector<PendingInit> pending(info.fields.size());
  std::vector<bool> given(info.fields.size(), false);
  bool any_named = false;
  bool any_positional = false;
  std::size_t positional = 0;
  bool ok = true;
  for (const ast::Expr* element : literal.elements) {
    if (element == nullptr) continue;
    if (element->kind == ast::NodeKind::NamedInit) {
      any_named = true;
      if (any_positional) {
        error(element->span, DiagId::SemaArgumentCount,
              "positional and named initializers cannot be mixed");
        ok = false;
      }
      const auto& named = static_cast<const ast::NamedInitExpr&>(*element);
      const std::string_view name = interner_.view(named.name);
      std::optional<std::size_t> direct;
      for (std::size_t i = 0; i < info.fields.size(); ++i) {
        if (info.fields[i].name == name) {
          direct = i;
          break;
        }
      }
      if (direct.has_value()) {
        if (info.fields[*direct].is_private && current_method_owner_ != base) {
          error(named.span, DiagId::SemaPrivateAccess,
                "field '" + std::string(name) + "' of '" + info.name + "' is private");
          ok = false;
          continue;
        }
        if (given[*direct]) {
          error(named.span, DiagId::SemaDuplicateName,
                "duplicate initializer for field '" + std::string(name) + "'");
          ok = false;
          continue;
        }
        given[*direct] = true;
        pending[*direct].expr = named.value;
        pending[*direct].wrap_span = named.span;
        continue;
      }
      const auto promoted = find_promoted_field(base, name);
      if (!promoted.has_value() || promoted->path.empty()) {
        error(named.span, DiagId::SemaUnknownName,
              "struct '" + info.name + "' has no field '" + std::string(name) + "'");
        ok = false;
        continue;
      }
      if (promoted->is_private && current_method_owner_ != base) {
        error(named.span, DiagId::SemaPrivateAccess,
              "field '" + std::string(name) + "' of '" + info.name + "' is private");
        ok = false;
        continue;
      }
      if (promoted->path.size() < 2) {
        error(named.span, DiagId::SemaUnknownName,
              "cannot initialize anonymous union member '" + std::string(name) +
                  "' by name");
        ok = false;
        continue;
      }
      const std::uint32_t outer = promoted->path.front();
      if (outer >= given.size()) {
        ok = false;
        continue;
      }
      if (given[outer]) {
        error(named.span, DiagId::SemaDuplicateName,
              "anonymous union containing '" + std::string(name) +
                  "' is already initialized");
        ok = false;
        continue;
      }
      given[outer] = true;
      pending[outer].expr = named.value;
      pending[outer].promoted = true;
      pending[outer].promoted_field = *promoted;
      pending[outer].wrap_span = named.span;
      continue;
    }
    any_positional = true;
    if (any_named) {
      error(element->span, DiagId::SemaArgumentCount,
            "positional and named initializers cannot be mixed");
      ok = false;
    }
    if (positional >= info.fields.size()) {
      error(element->span, DiagId::SemaTypeMismatch,
            "struct initializer has too many values for '" + info.name + "'");
      ok = false;
      continue;
    }
    if (info.fields[positional].is_private && current_method_owner_ != base) {
      if (info.fields[positional].name.rfind("$anon$", 0) == 0) {
        error(element->span, DiagId::SemaPrivateAccess,
              "an anonymous union member of '" + info.name + "' is private");
      } else {
        error(element->span, DiagId::SemaPrivateAccess,
              "field '" + info.fields[positional].name + "' of '" + info.name +
                  "' is private");
      }
      ok = false;
    }
    if (given[positional]) {
      error(element->span, DiagId::SemaDuplicateName,
            "duplicate initializer for field '" + info.fields[positional].name + "'");
      ok = false;
    }
    given[positional] = true;
    pending[positional].expr = element;
    pending[positional].wrap_span = element->span;
    ++positional;
  }

  std::vector<HirExprId> values(info.fields.size());
  for (std::size_t i = 0; i < info.fields.size(); ++i) {
    if (pending[i].expr != nullptr) {
      if (!pending[i].promoted) {
        // Build explicit initializers in declaration order, not source order.
        values[i] = as_moved_value(build_expr(*pending[i].expr, info.fields[i].type));
        continue;
      }
      const PromotedField& promoted = *pending[i].promoted_field;
      std::vector<TypeId> types_along{base};
      TypeId current = base;
      for (std::size_t k = 0; k < promoted.path.size(); ++k) {
        if (!types_.valid(current)) break;
        const TypeId current_base = types_.unqualified(current);
        if (types_.kind(current_base) != TypeKind::Union &&
            types_.kind(current_base) != TypeKind::Struct) {
          current = types_.error_type();
          break;
        }
        const TypeInfo& current_info = types_.info(current_base);
        if (promoted.path[k] >= current_info.fields.size()) {
          current = types_.error_type();
          break;
        }
        current = current_info.fields[promoted.path[k]].type;
        types_along.push_back(current);
      }
      if (!types_.valid(current) || types_.is_error(current)) {
        error(pending[i].wrap_span, DiagId::SemaUnsupported,
              "cannot resolve anonymous union initializer path for '" +
                  std::string(promoted.name) + "'");
        values[i] = make_error(span);
        ok = false;
        continue;
      }
      HirExprId value = as_moved_value(build_expr(*pending[i].expr, promoted.type));
      for (std::size_t k = promoted.path.size(); k-- > 1;) {
        const TypeId union_type = types_along[k];
        if (types_.kind(types_.unqualified(union_type)) != TypeKind::Union) {
          error(pending[i].wrap_span, DiagId::SemaUnsupported,
                "anonymous union initializer path is not a union");
          ok = false;
          break;
        }
        value = unit_.add_expr(
            union_type, pending[i].wrap_span,
            hir::HirUnionLiteral{promoted.path[k], value});
      }
      values[i] = value;
      continue;
    }
    if (given[i]) {
      // A diagnostic was already reported for this field.
      values[i] = make_error(span);
      continue;
    }
    const ast::FieldDecl* field_decl = nullptr;
    if (declaration != nullptr && i < declaration->fields.size()) {
      field_decl = &declaration->fields[i];
    }
    if (field_decl != nullptr && field_decl->default_init != nullptr) {
      values[i] = build_default_member_initializer(
          declaration, base, *field_decl, info.fields[i].type, ensure_literal_self());
      continue;
    }
    if (info.fields[i].is_const) {
      error(span, DiagId::SemaMissingInitializer,
            "const field '" + info.fields[i].name + "' must be initialized");
      ok = false;
    }
    values[i] = default_value(info.fields[i].type, span);
  }
  if (!ok) return make_error(span);
  hir::HirStructLiteral result_literal{std::move(values)};
  result_literal.self = literal_self;
  return unit_.add_expr(type, span, std::move(result_literal));
}

HirExprId HirBuilder::build_union_brace_literal(TypeId type,
                                                const ast::ArrayLiteralExpr& literal,
                                                Span span) {
  const TypeId base = types_.unqualified(type);
  const TypeInfo& info = types_.info(base);
  if (info.fields.empty()) {
    error(span, DiagId::SemaTypeMismatch, "union has no members to initialize");
    return make_error(span);
  }
  if (literal.elements.empty()) return zero_expr(type, span);
  if (literal.elements.size() > 1) {
    error(span, DiagId::SemaTypeMismatch,
          "a union initializer may set at most one member");
    return make_error(span);
  }
  const ast::Expr* element = literal.elements.front();
  if (element->kind == ast::NodeKind::RangePatternExpr) {
    error(element->span, DiagId::SemaTypeMismatch,
          "range fill is not allowed in union initializers");
    return make_error(span);
  }
  if (element->kind == ast::NodeKind::NamedInit) {
    const auto& named = static_cast<const ast::NamedInitExpr&>(*element);
    const std::string_view name = interner_.view(named.name);
    std::optional<std::uint32_t> member;
    for (std::size_t i = 0; i < info.fields.size(); ++i) {
      if (info.fields[i].name == name) {
        member = static_cast<std::uint32_t>(i);
        break;
      }
    }
    if (member.has_value()) {
      if (info.fields[*member].is_private && current_method_owner_ != base) {
        error(named.span, DiagId::SemaPrivateAccess,
              "member '" + std::string(name) + "' of '" + info.name + "' is private");
        return make_error(span);
      }
      return unit_.add_expr(
          type, span,
          hir::HirUnionLiteral{*member,
                               as_moved_value(build_expr(*named.value,
                                                         info.fields[*member].type))});
    }
    const auto promoted = find_promoted_field(base, name);
    if (!promoted.has_value() || promoted->path.empty()) {
      error(named.span, DiagId::SemaUnknownName,
            "union '" + info.name + "' has no member '" + std::string(name) + "'");
      return make_error(span);
    }
    if (promoted->is_private && current_method_owner_ != base) {
      error(named.span, DiagId::SemaPrivateAccess,
            "member '" + std::string(name) + "' of '" + info.name + "' is private");
      return make_error(span);
    }
    std::vector<TypeId> types_along{base};
    TypeId current = base;
    for (std::size_t k = 0; k < promoted->path.size(); ++k) {
      if (!types_.valid(current)) break;
      const TypeId current_base = types_.unqualified(current);
      if (types_.kind(current_base) != TypeKind::Union &&
          types_.kind(current_base) != TypeKind::Struct) {
        current = types_.error_type();
        break;
      }
      const TypeInfo& current_info = types_.info(current_base);
      if (promoted->path[k] >= current_info.fields.size()) {
        current = types_.error_type();
        break;
      }
      current = current_info.fields[promoted->path[k]].type;
      types_along.push_back(current);
    }
    if (!types_.valid(current) || types_.is_error(current)) {
      error(named.span, DiagId::SemaUnsupported,
            "cannot resolve anonymous union initializer path for '" +
                std::string(name) + "'");
      return make_error(span);
    }
    HirExprId value = as_moved_value(build_expr(*named.value, promoted->type));
    for (std::size_t k = promoted->path.size(); k-- > 0;) {
      const TypeId union_type = types_along[k];
      if (types_.kind(types_.unqualified(union_type)) != TypeKind::Union) {
        error(named.span, DiagId::SemaUnsupported,
              "anonymous union initializer path is not a union");
        return make_error(span);
      }
      value = unit_.add_expr(
          union_type, named.span,
          hir::HirUnionLiteral{promoted->path[k], value});
    }
    return value;
  }
  if (info.fields[0].is_private && current_method_owner_ != base) {
    error(element->span, DiagId::SemaPrivateAccess,
          "member '" + info.fields[0].name + "' of '" + info.name + "' is private");
    return make_error(span);
  }
  return unit_.add_expr(
      type, span,
      hir::HirUnionLiteral{0,
                           as_moved_value(build_expr(*element, info.fields[0].type))});
}

}  // namespace muc
