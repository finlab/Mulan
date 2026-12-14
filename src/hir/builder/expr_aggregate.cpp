// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      new-object and array-literal lowering
// not:       field/index expression lowering
// pass:      sema → hir
// concept:   aggregate expressions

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

HirExprId HirBuilder::build_new_expression(const ast::Expr& expr, TypeId expected) {
  const auto finish = [&](HirExprId id) { return coerce(id, expected, expr.span); };
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::New) {
        const auto& new_expr = static_cast<const ast::NewExpr&>(expr);
        const TypeId class_type =
            new_expr.type != nullptr ? lower_type(*new_expr.type) : types_.error_type();
        if (types_.is_error(class_type)) return make_error(expr.span);
        if (!new_expr.array_lengths.empty()) {
          // `new T[n0][n1]...`: only n0 may be runtime; n1... are compile-time constants
          // and become the static element type `T[][n1]...` (decision 2026-12-05).
          TypeId element = class_type;
          std::uint64_t static_count = 1;
          for (std::size_t i = new_expr.array_lengths.size(); i-- > 1;) {
            const ast::Expr* length_expr = new_expr.array_lengths[i];
            const auto constant = eval_manifest(*length_expr);
            if (!constant.has_value() ||
                constant->kind != ManifestConstant::Kind::Integer ||
                constant->integer <= 0 ||
                constant->integer > 0xFFFFFFFFll) {
              error(length_expr->span, DiagId::SemaNotConstant,
                    "only the first 'new' dimension may be runtime; the rest must be "
                    "positive compile-time constants (use a library matrix type for fully "
                    "dynamic grids)");
              return make_error(expr.span);
            }
            const auto length = static_cast<std::uint64_t>(constant->integer);
            if (static_count > 0xFFFFFFFFull / length) {
              error(length_expr->span, DiagId::SemaLiteralRange,
                    "static array element is too large");
              return make_error(expr.span);
            }
            static_count *= length;
            element = types_.array_of(element, length);
          }
          const HirExprId outer_length =
              build_expr(*new_expr.array_lengths.front(), types_.isize_type());
          FuncId leaf_ctor{};
          if (types_.is_struct(class_type)) {
            if (const auto ctor = default_constructor_for(class_type, expr.span);
                ctor.has_value()) {
              leaf_ctor = *ctor;
            }
          }
          check_ref_params_before_throw(expr.span, true);
          const TypeId array_type = types_.dynamic_array_of(element);
          return finish(add(array_type,
                            hir::HirNewArray{element, outer_length, class_type,
                                             static_count, leaf_ctor}));
        }
        if (!types_.is_class(class_type)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "'new' requires a class type");
          return make_error(expr.span);
        }
        bool any_named = false;
        bool any_positional = false;
        for (std::size_t i = 0; i < new_expr.args.size(); ++i) {
          const bool named_arg =
              i < new_expr.arg_names.size() && new_expr.arg_names[i].valid();
          any_named = any_named || named_arg;
          any_positional = any_positional || !named_arg;
        }
        if (any_named && any_positional) {
          error(expr.span, DiagId::SemaArgumentCount,
                "named arguments cannot be mixed with positional arguments");
        }
        if (!ctor_lists_.contains(class_type.value())) {
          // S07.3.R02.8: a class without a user constructor gets a synthesized zero-arg
          // constructor that applies the const default member initializers.
          (void)ensure_default_constructor(class_type, expr.span);
        }
        const std::optional<FuncId> ctor_id =
            select_constructor(class_type, new_expr.args, new_expr.arg_names,
                               any_named, expr.span);
        if (!ctor_id.has_value()) return make_error(expr.span);
        if (ctor_private_by_id_[ctor_id->value()] &&
            current_method_owner_ != class_type) {
          error(expr.span, DiagId::SemaPrivateAccess,
                "constructor of '" + std::string(types_.name(class_type)) + "' is private");
        }
        const hir::HirFunction& function = unit_.function(*ctor_id);
        std::vector<HirExprId> args;
        if (any_named) {
          args.assign(function.params.size() > 0 ? function.params.size() - 1 : 0,
                      HirExprId{});
          std::vector<bool> seen(args.size(), false);
          for (std::size_t i = 0; i < new_expr.args.size(); ++i) {
            if (i >= new_expr.arg_names.size() || !new_expr.arg_names[i].valid()) continue;
            const std::string_view name = interner_.view(new_expr.arg_names[i]);
            std::optional<std::size_t> slot;
            for (std::size_t p = 0; p + 1 < function.params.size(); ++p) {
              if (interner_.view(function.locals[function.params[p + 1].value()].name) ==
                  name) {
                slot = p;
                break;
              }
            }
            if (!slot.has_value() || seen[*slot]) {
              error(expr.span, DiagId::SemaArgumentCount,
                    "constructor for '" + std::string(types_.name(class_type)) +
                        "' has no unique parameter named '" + std::string(name) + "'");
              continue;
            }
            seen[*slot] = true;
            const hir::HirLocal& parameter =
                function.locals[function.params[*slot + 1].value()];
            args[*slot] = build_argument(*new_expr.args[i], parameter, expr.span);
          }
          if (args.size() != new_expr.args.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "constructor named arguments must cover every parameter");
          }
        } else {
          if (new_expr.args.size() + 1 != function.params.size()) {
            error(expr.span, DiagId::SemaArgumentCount,
                  "constructor for '" + std::string(types_.name(class_type)) +
                      "' expects " + std::to_string(function.params.size() - 1) +
                      " argument(s), got " + std::to_string(new_expr.args.size()));
          }
          for (std::size_t i = 0; i < new_expr.args.size(); ++i) {
            if (i + 1 < function.params.size()) {
              const hir::HirLocal& parameter =
                  function.locals[function.params[i + 1].value()];
              args.push_back(build_argument(*new_expr.args[i], parameter, expr.span));
            } else {
              args.push_back(build_expr(*new_expr.args[i], types_.error_type()));
            }
          }
        }
        note_call_arguments(*ctor_id, 1, args, expr.span);
        return finish(add(class_type, hir::HirConstruct{*ctor_id, std::move(args)}));
  }
  return make_error(expr.span);
}

HirExprId HirBuilder::build_array_literal_expression(const ast::Expr& expr, TypeId expected) {
  const auto add = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, expr.span, std::move(data));
  };
  if (expr.kind == ast::NodeKind::ArrayLiteral) {
        const auto& literal = static_cast<const ast::ArrayLiteralExpr&>(expr);
        bool has_named_init = false;
        for (const ast::Expr* element : literal.elements) {
          has_named_init = has_named_init || element->kind == ast::NodeKind::NamedInit;
        }
        if (has_named_init &&
            !(types_.valid(expected) && types_.kind(expected) == TypeKind::Union)) {
          error(expr.span, DiagId::SemaTypeMismatch,
                "named initializers are only allowed for union members");
          return make_error(expr.span);
        }
        if (types_.valid(expected) && types_.is_dynamic_array(expected)) {
          for (const ast::Expr* element_expr : literal.elements) {
            if (element_expr->kind == ast::NodeKind::RangePatternExpr) {
              // Range fill is a fixed-size array feature; an RC array has no fixed length
              // at compile time (S02.2.R06).
              error(element_expr->span, DiagId::SemaUnsupported,
                    "range fill ('a..b') is only allowed in fixed-size array initializers");
              return make_error(expr.span);
            }
          }
          const TypeId element = types_.info(expected).element;
          const TypeId isize = types_.isize_type();
          // The literal holds whole elements; the allocation constructs leaf objects.
          TypeId leaf = element;
          std::uint64_t static_count = 1;
          while (types_.kind(leaf) == TypeKind::Array) {
            static_count *= types_.info(leaf).length;
            leaf = types_.info(leaf).element;
          }
          const LocalId temp = add_local(
              interner_.intern("$dynlit" + std::to_string(match_counter_++)), expected,
              false, false, expr.span, false);
          const HirExprId length = unit_.add_expr(
              isize, expr.span,
              hir::HirIntLiteral{static_cast<std::uint64_t>(literal.elements.size())});
          check_ref_params_before_throw(expr.span, true);
          const HirExprId allocation = unit_.add_expr(
              expected, expr.span,
              hir::HirNewArray{element, length, leaf, static_count, FuncId{}});
          pending_stmts_.push_back(unit_.add_stmt(
              expr.span, hir::HirLocalDecl{temp, allocation}));
          for (std::size_t i = 0; i < literal.elements.size(); ++i) {
            const HirExprId index = unit_.add_expr(
                isize, expr.span,
                hir::HirIntLiteral{static_cast<std::uint64_t>(i)});
            const hir::HirPlace place{
                temp, {hir::HirProjection{hir::HirProjection::Kind::Index, index, 0}}};
            pending_stmts_.push_back(unit_.add_stmt(
                expr.span, hir::HirAssign{place,
                                          build_expr(*literal.elements[i], element)}));
          }
          return add(expected, hir::HirPlaceRead{hir::HirPlace{temp, {}}});
        }
        if (types_.valid(expected) && types_.kind(expected) == TypeKind::Union) {
          const TypeInfo& info = types_.info(expected);
          if (info.fields.empty()) {
            error(expr.span, DiagId::SemaTypeMismatch, "union has no members to initialize");
            return make_error(expr.span);
          }
          if (literal.elements.size() > 1) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "a union initializer may set at most one member");
            return make_error(expr.span);
          }
          const ast::NamedInitExpr* named = nullptr;
          if (literal.elements.size() == 1 &&
              literal.elements[0]->kind == ast::NodeKind::NamedInit) {
            named = static_cast<const ast::NamedInitExpr*>(literal.elements[0]);
          }
          if (named != nullptr) {
            std::uint32_t member = 0;
            bool found = false;
            for (std::size_t i = 0; i < info.fields.size(); ++i) {
              if (info.fields[i].name == interner_.view(named->name)) {
                member = static_cast<std::uint32_t>(i);
                found = true;
                break;
              }
            }
            if (!found) {
              error(named->span, DiagId::SemaUnknownName,
                    "union '" + info.name + "' has no member '" +
                        std::string(interner_.view(named->name)) + "'");
              return make_error(expr.span);
            }
            return add(expected,
                       hir::HirUnionLiteral{member,
                                            build_expr(*named->value,
                                                       info.fields[member].type)});
          }
          const HirExprId value =
              literal.elements.empty()
                  ? zero_expr(info.fields[0].type, expr.span)
                  : build_expr(*literal.elements[0], info.fields[0].type);
          return add(expected, hir::HirUnionLiteral{0, value});
        }
        if (types_.valid(expected) && types_.kind(expected) == TypeKind::Variant) {
          // S03.5.R04.6: `V{}` is the same default construction as `V()`.
          if (!literal.elements.empty()) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "a variant initializer must be 'V()' or 'V.Alt(...)'");
            return make_error(expr.span);
          }
          std::unordered_set<std::uint32_t> default_seen;
          if (!type_has_default(expected, default_seen)) {
            error(expr.span, DiagId::SemaMissingInitializer,
                  "variant '" + type_name(expected) +
                      "' has no default value; construct an alternative");
            return make_error(expr.span);
          }
          std::vector<HirExprId> args;
          for (TypeId payload : types_.info(expected).alternatives.front().payload) {
            args.push_back(default_field_value(payload, expr.span));
          }
          return add(expected, hir::HirVariantConstruct{0, std::move(args)});
        }
        if (types_.valid(expected) && types_.kind(expected) == TypeKind::Struct) {
          const TypeInfo& info = types_.info(expected);
          if (literal.elements.size() > info.fields.size()) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "struct initializer has " + std::to_string(literal.elements.size()) +
                      " value(s), but '" + std::string(info.name) + "' has " +
                      std::to_string(info.fields.size()) + " field(s)");
          }
          std::vector<HirExprId> values;
          values.reserve(info.fields.size());
          const ast::StructDecl* declaration = nullptr;
          for (const auto& [type, decl] : declared_structs_) {
            if (type == expected) {
              declaration = decl;
              break;
            }
          }
          if (declaration == nullptr) {
            if (const auto found = generic_instance_decls_.find(expected.value());
                found != generic_instance_decls_.end()) {
              declaration = found->second;
            }
          }
          const bool zero_literal = literal.elements.empty();
          for (std::size_t i = 0; i < info.fields.size(); ++i) {
            // `{}` zero-initializes the value and names no field, so private fields are fine.
            if (!zero_literal && info.fields[i].is_private &&
                current_method_owner_ != expected) {
              if (info.fields[i].name.rfind("$anon$", 0) == 0) {
                error(expr.span, DiagId::SemaPrivateAccess,
                      "an anonymous union member of '" + info.name + "' is private");
              } else {
                error(expr.span, DiagId::SemaPrivateAccess,
                      "field '" + info.fields[i].name + "' of '" + info.name +
                          "' is private");
              }
            }
            const TypeId field_type = info.fields[i].type;
            if (i < literal.elements.size()) {
              values.push_back(build_expr(*literal.elements[i], field_type));
            } else {
              const bool has_default =
                  declaration != nullptr && i < declaration->fields.size() &&
                  declaration->fields[i].default_init != nullptr;
              if (info.fields[i].is_const && !has_default) {
                error(expr.span, DiagId::SemaMissingInitializer,
                      "const field '" + info.fields[i].name + "' must be initialized");
              }
              values.push_back(default_field_value(field_type, expr.span));
            }
          }
          return add(expected, hir::HirStructLiteral{std::move(values)});
        }
        if (types_.valid(expected) && types_.kind(expected) == TypeKind::Array) {
          const TypeInfo& array = types_.info(expected);
          std::vector<HirExprId> elements;
          elements.reserve(static_cast<std::size_t>(array.length));
          for (const ast::Expr* element : literal.elements) {
            if (element->kind == ast::NodeKind::RangePatternExpr) {
              const auto& range = static_cast<const ast::RangePatternExpr&>(*element);
              const auto begin = eval_manifest(*range.begin);
              const auto end = eval_manifest(*range.end);
              if (!begin.has_value() || begin->kind != ManifestConstant::Kind::Integer ||
                  !end.has_value() || end->kind != ManifestConstant::Kind::Integer) {
                error(element->span, DiagId::SemaTypeMismatch,
                      "a range fill requires integer constants");
                continue;
              }
              if (begin->integer <= end->integer) {
                const std::uint64_t distance =
                    static_cast<std::uint64_t>(end->integer) -
                    static_cast<std::uint64_t>(begin->integer);
                const std::uint64_t remaining =
                    elements.size() >= array.length ? 0 : array.length - elements.size();
                const bool exceeds_array =
                    range.inclusive ? distance >= remaining : distance > remaining;
                if (exceeds_array) {
                  error(element->span, DiagId::SemaTypeMismatch,
                        "range fill exceeds the remaining array elements");
                  continue;
                }
                if (range.inclusive) {
                  std::int64_t value = begin->integer;
                  while (true) {
                    elements.push_back(unit_.add_expr(
                        array.element, element->span,
                        hir::HirIntLiteral{static_cast<std::uint64_t>(value)}));
                    if (value == end->integer) break;
                    ++value;  // safe: the end bound is strictly greater than value
                  }
                } else {
                  for (std::int64_t value = begin->integer; value < end->integer; ++value) {
                    elements.push_back(unit_.add_expr(
                        array.element, element->span,
                        hir::HirIntLiteral{static_cast<std::uint64_t>(value)}));
                  }
                }
              }
              continue;
            }
            elements.push_back(build_expr(*element, array.element));
          }
          if (elements.size() > array.length) {
            error(expr.span, DiagId::SemaTypeMismatch,
                  "array initializer has " + std::to_string(elements.size()) +
                      " element(s), but '" + std::string(array.name) + "' has " +
                      std::to_string(array.length));
          }
          while (elements.size() < array.length) {
            // Omitted elements are default-constructed when the element type has a
            // zero-argument constructor, exactly like a struct field.
            elements.push_back(default_field_value(array.element, expr.span));
          }
          if (elements.size() > array.length) elements.resize(array.length);
          return add(expected, hir::HirArrayLiteral{std::move(elements)});
        }
        error(expr.span, DiagId::SemaUnsupported,
              "initializer lists require an array or struct type");
        return make_error(expr.span);
  }
  return make_error(expr.span);
}
}  // namespace muc
