// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      expression type guessing and constructor selection
// not:       expression lowering
// pass:      sema → hir
// concept:   expression type inference

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"
#include "hir/builder/infer_shared.hpp"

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

std::optional<TypeId> HirBuilder::guess_expr_type(const ast::Expr& expr) {
  // Compatibility entry: the pure recursive query is the single implementation.
  return infer_expr_type(expr);
}

std::optional<FuncId> HirBuilder::select_constructor(
    TypeId type, const std::vector<ast::Expr*>& args,
    const std::vector<InternedString>& names, bool any_named, Span span) {
  const std::size_t argc = args.size();
  const auto found = ctor_lists_.find(type.value());
  if (found == ctor_lists_.end()) {
    error(span, DiagId::SemaArgumentCount,
          "no constructor of '" + std::string(types_.name(type)) + "' matches " +
              std::to_string(argc) + " argument(s)");
    return std::nullopt;
  }
  std::vector<FuncId> matches;
  std::string constraint_message;
  const auto accept = [&](FuncId id) {
    std::string unmet;
    if (!method_constraints_hold(id, &unmet)) {
      if (constraint_message.empty()) {
        constraint_message = unmet.empty() ? "requires an unsatisfied constraint" : unmet;
      }
      return;
    }
    matches.push_back(id);
  };
  for (FuncId id : found->second) {
    const hir::HirFunction& function = unit_.function(id);
    const std::size_t param_count =
        function.params.size() > 0 ? function.params.size() - 1 : 0;
    if (!any_named) {
      if (param_count == argc) accept(id);
      continue;
    }
    if (argc != param_count || names.size() != argc) continue;
    std::vector<bool> seen(param_count, false);
    bool ok = true;
    for (InternedString name : names) {
      if (!name.valid()) {
        ok = false;
        break;
      }
      const std::string_view text = interner_.view(name);
      std::optional<std::size_t> slot;
      for (std::size_t p = 0; p < param_count; ++p) {
        if (interner_.view(function.locals[function.params[p + 1].value()].name) ==
            text) {
          slot = p;
          break;
        }
      }
      if (!slot.has_value() || seen[*slot]) {
        ok = false;
        break;
      }
      seen[*slot] = true;
    }
    if (ok) accept(id);
  }
  if (matches.size() > 1 && !any_named) {
    const std::vector<CallArgumentInfo> arguments = classify_call_arguments(args);
    std::vector<std::pair<FuncId, std::vector<std::pair<int, int>>>> viable;
    InferQueryState infer_state;
    for (FuncId id : matches) {
      if (auto quality = match_concrete_candidate(id, 1, args, arguments, &infer_state);
          quality.has_value()) {
        viable.emplace_back(id, std::move(*quality));
      }
    }
    if (viable.size() == 1) return viable.front().first;
    if (!viable.empty()) {
      for (const auto& [id, quality] : viable) {
        bool best = true;
        for (const auto& [other_id, other_quality] : viable) {
          if (other_id.value() == id.value()) continue;
          if (!quality_dominates(quality, other_quality)) {
            best = false;
            break;
          }
        }
        if (best) return id;
      }
      error(span, DiagId::SemaAmbiguous,
            "constructor call for '" + std::string(types_.name(type)) +
                "' is ambiguous");
      return std::nullopt;
    }
    matches.clear();
  }
  if (matches.size() == 1) return matches.front();
  if (matches.empty()) {
    if (!constraint_message.empty()) {
      // Distinguish an unsatisfied `where` constraint from an arity mismatch.
      error(span, DiagId::SemaUnsupported,
            "constructor of '" + std::string(types_.name(type)) + "' " + constraint_message);
    } else {
      error(span, DiagId::SemaArgumentCount,
            "no constructor of '" + std::string(types_.name(type)) + "' matches " +
                std::to_string(argc) + " argument(s)");
    }
  } else {
    error(span, DiagId::SemaAmbiguous,
          "constructor call for '" + std::string(types_.name(type)) +
              "' is ambiguous");
  }
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::statement_return_type(HirStmtId statement) {
  if (!statement.valid()) return std::nullopt;
  const hir::HirStmt& stmt = unit_.stmt(statement);
  return std::visit(
      [&](const auto& data) -> std::optional<TypeId> {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, hir::HirReturn>) {
          if (!data.value.valid()) return types_.void_type();
          return unit_.expr(data.value).type;
        } else if constexpr (std::is_same_v<T, hir::HirBlock> ||
                             std::is_same_v<T, hir::HirStmtGroup>) {
          for (HirStmtId inner : data.stmts) {
            if (auto found = statement_return_type(inner); found.has_value()) return found;
          }
          return std::nullopt;
        } else if constexpr (std::is_same_v<T, hir::HirIf>) {
          if (auto found = statement_return_type(data.then_branch); found.has_value()) {
            return found;
          }
          return statement_return_type(data.else_branch);
        } else if constexpr (std::is_same_v<T, hir::HirWhile> ||
                             std::is_same_v<T, hir::HirFor>) {
          return statement_return_type(data.body);
        } else if constexpr (std::is_same_v<T, hir::HirTry>) {
          if (auto found = statement_return_type(data.body); found.has_value()) return found;
          for (const hir::HirCatch& clause : data.catches) {
            if (auto found = statement_return_type(clause.body); found.has_value()) {
              return found;
            }
          }
          return std::nullopt;
        } else if constexpr (std::is_same_v<T, hir::HirPara>) {
          for (HirStmtId section : data.sections) {
            if (auto found = statement_return_type(section); found.has_value()) return found;
          }
          return std::nullopt;
        } else {
          return std::nullopt;
        }
      },
      stmt.data);
}
}  // namespace muc
