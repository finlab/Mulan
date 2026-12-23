// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      generic struct value construction lowering and type-argument inference
// not:       identifier call dispatch or named type construction (see expr_call_name.cpp)
// pass:      sema → hir
// concept:   generic construction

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
#include <vector>

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "base/string_interner.hpp"
#include "hir/builder/infer_shared.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

std::optional<std::vector<TypeId>> HirBuilder::infer_generic_construction_types(
    const ast::StructDecl& declaration, const std::vector<ast::Expr*>& args, Span span,
    bool diagnose) {
  std::vector<InternedString> type_params;
  for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
    if (i < declaration.value_params.size() && declaration.value_params[i]) continue;
    type_params.push_back(declaration.type_params[i]);
  }
  if (type_params.empty()) return std::nullopt;
  const std::string name(interner_.view(declaration.name));
  std::vector<const ast::TypeExpr*> patterns;
  bool has_ctor = false;
  for (const ast::FuncDecl* method : declaration.methods) {
    if (method == nullptr || !method->is_constructor) continue;
    has_ctor = true;
    if (method->params.size() != args.size()) continue;
    for (const ast::Param& param : method->params) patterns.push_back(param.type);
    break;
  }
  if (!has_ctor && !declaration.is_class) {
    for (const ast::FieldDecl& field : declaration.fields) {
      if (field.is_anonymous_union) continue;
      patterns.push_back(field.type);
    }
  }
  if (patterns.empty()) {
    if (diagnose) {
      error(span, DiagId::SemaTypeMismatch,
            "cannot infer the type argument(s) for generic type '" + name +
                "'; write them explicitly (`" + name + "<...>(...)`)");
    }
    return std::nullopt;
  }
  std::unordered_map<InternedString, TypeId> bound;
  bool conflict = false;
  TypePatternScope scope;
  scope.structure = &declaration;
  for (std::size_t i = 0; i < patterns.size() && i < args.size(); ++i) {
    if (args[i] == nullptr) continue;
    const auto actual = infer_expr_type(*args[i]);
    if (!actual.has_value()) continue;
    const TypePatternResult outcome = match_type_pattern(
        patterns[i], *actual, current_unit_, scope, bound, TypePatternMode::Loose);
    if (outcome.conflict) {
      conflict = true;
      break;
    }
  }
  if (conflict) {
    if (diagnose) {
      error(span, DiagId::SemaTypeMismatch,
            "conflicting argument types for generic type '" + name +
                "'; write the type argument(s) explicitly (`" + name + "<...>(...)`)");
    }
    return std::nullopt;
  }
  std::vector<TypeId> explicit_types;
  explicit_types.reserve(type_params.size());
  for (InternedString parameter : type_params) {
    const auto found = bound.find(parameter);
    if (found == bound.end()) {
      if (diagnose) {
        error(span, DiagId::SemaTypeMismatch,
              "cannot infer the type argument `" + std::string(interner_.view(parameter)) +
                  "` for generic type '" + name + "'; write it explicitly (`" + name +
                  "<...>(...)`)");
      }
      return std::nullopt;
    }
    explicit_types.push_back(found->second);
  }
  return explicit_types;
}

HirExprId HirBuilder::build_generic_struct_value(TypeId struct_type, const ast::CallExpr& call,
                                                Span span) {
  const TypeInfo& info = types_.info(struct_type);
  bool any_named = false;
  bool any_positional = false;
  for (std::size_t i = 0; i < call.args.size(); ++i) {
    const bool named_arg = i < call.arg_names.size() && call.arg_names[i].valid();
    any_named = any_named || named_arg;
    any_positional = any_positional || !named_arg;
  }
  if (any_named && any_positional) {
    error(span, DiagId::NamedArgMismatch,
          "named arguments cannot be mixed with positional arguments");
  }
  if (!has_user_constructor(struct_type)) {
    if (call.args.empty()) return default_value(struct_type, span);
    return build_struct_aggregate_construction(struct_type, call, span, any_named);
  }
  const std::optional<FuncId> ctor_id =
      select_constructor(struct_type, call.args, call.arg_names, any_named, span);
  if (!ctor_id.has_value()) return make_error(span);
  if (ctor_private_by_id_[ctor_id->value()] && current_method_owner_ != struct_type) {
    error(span, DiagId::SemaPrivateAccess,
          "constructor of '" + std::string(info.name) + "' is private");
  }
  const hir::HirFunction& function = unit_.function(*ctor_id);
  if (any_named) {
    std::vector<HirExprId> args(function.params.size() > 0 ? function.params.size() - 1 : 0,
                               HirExprId{});
    std::vector<bool> seen(args.size(), false);
    bool named_ok = true;
    for (std::size_t i = 0; i < call.args.size(); ++i) {
      if (i >= call.arg_names.size() || !call.arg_names[i].valid()) continue;
      const std::string_view name = interner_.view(call.arg_names[i]);
      std::optional<std::size_t> slot;
      for (std::size_t p = 0; p + 1 < function.params.size(); ++p) {
        if (interner_.view(function.locals[function.params[p + 1].value()].name) == name) {
          slot = p;
          break;
        }
      }
      if (!slot.has_value() || seen[*slot]) {
        error(span, DiagId::SemaArgumentCount,
              "constructor for '" + std::string(info.name) +
                  "' has no unique parameter named '" + std::string(name) + "'");
        named_ok = false;
        continue;
      }
      seen[*slot] = true;
      const hir::HirLocal& parameter = function.locals[function.params[*slot + 1].value()];
      args[*slot] = materialize_copy(build_argument(*call.args[i], parameter, span), span);
    }
    if (std::find(seen.begin(), seen.end(), false) != seen.end() ||
        call.args.size() != args.size()) {
      error(span, DiagId::NamedArgMismatch,
            "constructor named arguments must cover every parameter");
      named_ok = false;
    }
    if (!named_ok) return make_error(span);
    note_call_arguments(*ctor_id, 1, args, span);
    return unit_.add_expr(struct_type, span, hir::HirConstruct{*ctor_id, std::move(args)});
  }
  if (call.args.size() + 1 != function.params.size()) {
    error(span, DiagId::SemaArgumentCount,
          "constructor for '" + std::string(info.name) + "' expects " +
              std::to_string(function.params.size() - 1) + " argument(s), got " +
              std::to_string(call.args.size()));
  }
  std::vector<HirExprId> args;
  args.reserve(call.args.size());
  for (std::size_t i = 0; i < call.args.size(); ++i) {
    if (i + 1 < function.params.size()) {
      const hir::HirLocal& parameter = function.locals[function.params[i + 1].value()];
      args.push_back(materialize_copy(build_argument(*call.args[i], parameter, span), span));
    } else {
      args.push_back(build_expr(*call.args[i], types_.error_type()));
    }
  }
  note_call_arguments(*ctor_id, 1, args, span);
  return unit_.add_expr(struct_type, span, hir::HirConstruct{*ctor_id, std::move(args)});
}

}  // namespace muc
