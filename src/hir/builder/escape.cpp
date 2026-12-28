// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      borrow-escape analysis for lambdas, delegates, and parameter effects
// not:       lambda body lowering
// pass:      sema → hir
// concept:   borrow escape analysis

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

HirBuilder::EscapeOrigins HirBuilder::expr_origins(HirExprId value) const {
  EscapeOrigins origins;
  if (!value.valid()) return origins;
  const auto merge = [&origins](const EscapeOrigins& other) {
    origins.frame = origins.frame || other.frame;
    origins.frame_depth = std::max(origins.frame_depth, other.frame_depth);
    origins.params.insert(other.params.begin(), other.params.end());
  };
  const auto merge_all = [&](const std::vector<HirExprId>& values) {
    for (HirExprId child : values) merge(expr_origins(child));
  };
  const hir::HirExpr& expression = unit_.expr(value);
  if (const auto* make =
          std::get_if<hir::HirMakeCapturingDelegate>(&expression.data)) {
    origins.frame = make->has_frame_ref;
    origins.frame_depth = make->frame_depth;
    merge_all(make->captures);
  } else if (const auto* read = std::get_if<hir::HirPlaceRead>(&expression.data)) {
    // Only values that can hold a delegate carry the borrow onward; reading a plain
    // value through a captured address produces a copy that no longer refers to the frame.
    if (type_carries_delegate(expression.type)) {
      if (const auto found = origins_.find(read->place.local.value());
          found != origins_.end()) {
        origins = found->second;
      }
    }
  } else if (const auto* literal = std::get_if<hir::HirStructLiteral>(&expression.data)) {
    merge_all(literal->fields);
  } else if (const auto* literal = std::get_if<hir::HirArrayLiteral>(&expression.data)) {
    merge_all(literal->elements);
  } else if (const auto* literal = std::get_if<hir::HirUnionLiteral>(&expression.data)) {
    merge(expr_origins(literal->value));
  } else if (const auto* alternative =
                 std::get_if<hir::HirVariantConstruct>(&expression.data)) {
    merge_all(alternative->args);
  } else if (const auto* construct = std::get_if<hir::HirConstruct>(&expression.data)) {
    if (type_carries_delegate(expression.type)) merge_all(construct->args);
  } else if (const auto* call = std::get_if<hir::HirCall>(&expression.data)) {
    // The callee may return a value derived from any argument; assume the worst.
    if (type_carries_delegate(expression.type)) merge_all(call->args);
  } else if (const auto* call = std::get_if<hir::HirIndirectCall>(&expression.data)) {
    if (type_carries_delegate(expression.type)) merge_all(call->args);
  } else if (const auto* call = std::get_if<hir::HirDynamicCall>(&expression.data)) {
    if (type_carries_delegate(expression.type)) merge_all(call->args);
  } else if (const auto* converted = std::get_if<hir::HirConvert>(&expression.data)) {
    merge(expr_origins(converted->value));
  } else if (const auto* conditional = std::get_if<hir::HirConditional>(&expression.data)) {
    merge(expr_origins(conditional->then_expr));
    merge(expr_origins(conditional->else_expr));
  } else if (const auto* cast = std::get_if<hir::HirCast>(&expression.data)) {
    merge(expr_origins(cast->value));
  } else if (const auto* question = std::get_if<hir::HirQuestion>(&expression.data)) {
    merge(expr_origins(question->value));
  } else if (const auto* upcast = std::get_if<hir::HirDynamicUpcast>(&expression.data)) {
    merge(expr_origins(upcast->value));
  } else if (const auto* downcast = std::get_if<hir::HirDynamicCast>(&expression.data)) {
    merge(expr_origins(downcast->value));
  } else if (const auto* dynamic = std::get_if<hir::HirMakeDynamic>(&expression.data)) {
    merge(expr_origins(dynamic->value));
  }
  return origins;
}

void HirBuilder::merge_origins(LocalId local, const EscapeOrigins& origins) {
  if (origins.empty()) return;
  EscapeOrigins& slot = origins_[local.value()];
  slot.frame = slot.frame || origins.frame;
  slot.frame_depth = std::max(slot.frame_depth, origins.frame_depth);
  slot.params.insert(origins.params.begin(), origins.params.end());
}

void HirBuilder::seed_parameter_origins() {
  if (current_ == nullptr) return;
  for (std::size_t i = 0; i < current_->params.size(); ++i) {
    const LocalId param = current_->params[i];
    if (!type_carries_delegate(current_->locals[param.value()].type)) continue;
    origins_[param.value()].params.emplace(current_func_id_.value(),
                                           static_cast<std::uint32_t>(i));
  }
}

void HirBuilder::note_escape(const EscapeOrigins& origins) {
  for (const auto& [func, param] : origins.params) {
    escape_seeds_.emplace_back(func, param);
  }
}

bool HirBuilder::aliases_caller_storage(const hir::HirPlace& place) const {
  if (current_ == nullptr) return false;
  const hir::HirLocal& local = current_->locals[place.local.value()];
  if (!local.is_param && !local.is_ref) return false;
  switch (types_.kind(local.type)) {
    case TypeKind::Pointer:
    case TypeKind::Class:
    case TypeKind::Interface:
    case TypeKind::DynamicInterface:
    case TypeKind::DynamicArray: return true;
    default: return local.is_ref;
  }
}

void HirBuilder::note_call_arguments(FuncId callee, std::size_t first_param,
                                     const std::vector<HirExprId>& args, Span span) {
  if (!callee.valid()) return;
  check_ref_params_before_throw(span, function_may_throw(callee));
  for (std::size_t i = 0; i < args.size(); ++i) {
    const EscapeOrigins origins = expr_origins(args[i]);
    if (origins.empty()) continue;
    if (origins.frame) {
      pending_call_escapes_.push_back(
          {span, callee.value(), static_cast<std::uint32_t>(first_param + i)});
    }
    for (const auto& [func, param] : origins.params) {
      param_edges_.push_back({func, param, callee.value(),
                              static_cast<std::uint32_t>(first_param + i)});
    }
  }
}

void HirBuilder::note_unknown_call_arguments(const std::vector<HirExprId>& args, Span span) {
  check_ref_params_before_throw(span, true);
  for (HirExprId arg : args) {
    const EscapeOrigins origins = expr_origins(arg);
    if (origins.frame) {
      error(span, DiagId::BorrowEscape,
            "a ref capture of a function-local cannot escape through a call");
    }
    note_escape(origins);
  }
}

void HirBuilder::resolve_param_escapes() {
  std::vector<std::vector<bool>> escaping(unit_.functions.size());
  for (std::size_t f = 0; f < unit_.functions.size(); ++f) {
    escaping[f].assign(unit_.function(FuncId{static_cast<std::uint32_t>(f)}).params.size(),
                       false);
  }
  for (const auto& [func, param] : escape_seeds_) {
    if (func < escaping.size() && param < escaping[func].size()) {
      escaping[func][param] = true;
    }
  }
  bool changed = true;
  while (changed) {
    changed = false;
    for (const ParamEdge& edge : param_edges_) {
      if (edge.to_func >= escaping.size() || edge.from_func >= escaping.size()) continue;
      if (edge.to_param >= escaping[edge.to_func].size() ||
          edge.from_param >= escaping[edge.from_func].size()) {
        continue;
      }
      if (escaping[edge.to_func][edge.to_param] &&
          !escaping[edge.from_func][edge.from_param]) {
        escaping[edge.from_func][edge.from_param] = true;
        changed = true;
      }
    }
  }
  for (const PendingCallEscape& pending : pending_call_escapes_) {
    if (pending.callee >= escaping.size() ||
        pending.param >= escaping[pending.callee].size()) {
      continue;
    }
    if (escaping[pending.callee][pending.param]) {
      error(pending.span, DiagId::BorrowEscape,
            "a ref capture of a function-local cannot escape through this call");
    }
  }
}

bool HirBuilder::type_carries_delegate(TypeId type) const {
  std::unordered_set<std::uint32_t> seen;
  return type_carries_delegate(type, seen);
}

bool HirBuilder::type_carries_delegate(
    TypeId type, std::unordered_set<std::uint32_t>& seen) const {
  if (!types_.valid(type) || !seen.insert(type.value()).second) return false;
  switch (types_.kind(type)) {
    case TypeKind::Delegate: return true;
    case TypeKind::Array:
    case TypeKind::DynamicArray: {
      const TypeInfo& info = types_.info(type);
      return info.element.valid() && type_carries_delegate(info.element, seen);
    }
    case TypeKind::Struct:
    case TypeKind::Union:
    case TypeKind::Class: {
      for (const StructField& field : types_.info(type).fields) {
        if (type_carries_delegate(field.type, seen)) return true;
      }
      return false;
    }
    case TypeKind::Variant: {
      for (const VariantAlt& alternative : types_.info(type).alternatives) {
        for (TypeId payload : alternative.payload) {
          if (type_carries_delegate(payload, seen)) return true;
        }
      }
      return false;
    }
    default: return false;
  }
}
}  // namespace muc
