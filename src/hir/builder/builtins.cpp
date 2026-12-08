// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      compiler-recognized assert builtins
// not:       library-level std.debug functions
// pass:      sema → hir
// concept:   builtin functions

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

bool HirBuilder::validate_builtin_function(const ast::FuncDecl& declaration,
                                           const hir::HirFunction& lowered,
                                           std::uint32_t unit, ast::Visibility visibility,
                                           FuncId id) {
  bool ok = true;
  const auto fail = [&](std::string message) {
    error(declaration.span, DiagId::AssertBuiltinSignature, std::move(message));
    ok = false;
  };
  const std::string name(interner_.view(declaration.name));
  bool in_std_debug = unit < programs_.size() && programs_[unit] != nullptr &&
                      programs_[unit]->unit_name == "std.debug";
  if (!in_std_debug && unit < programs_.size() && programs_[unit] != nullptr &&
      programs_[unit]->file.valid()) {
    // A direct `muc --check libs/std/debug.mu` names the entry unit after its file stem; the
    // file path still identifies the toolchain unit.
    std::string path(sources_.file(programs_[unit]->file).path);
    for (char& character : path) {
      if (character == '\\') character = '/';
    }
    in_std_debug = path.size() >= 14 && path.ends_with("std/debug.mu");
  }
  if (!in_std_debug) fail("builtin declarations are only allowed in std.debug");
  if (name != "assert" && name != "debug_assert") {
    fail("unknown builtin function '" + name + "'");
    return false;
  }
  if (declaration.is_extern || declaration.is_export || declaration.is_unsafe ||
      declaration.is_variadic || declaration.is_noexcept) {
    fail("a builtin declaration has no extern/export/unsafe/variadic/noexcept modifiers");
  }
  if (!types_.is_void(lowered.return_type)) fail("'" + name + "' must return void");
  if (lowered.params.size() != 2) {
    fail("'" + name + "' must take (bool condition, String message)");
  } else {
    const TypeId condition = lowered.locals[lowered.params[0].value()].type;
    const TypeId message = lowered.locals[lowered.params[1].value()].type;
    if (condition != types_.bool_type()) fail("the condition parameter must be 'bool'");
    if (!string_type_.valid() || message != string_type_) {
      fail("the message parameter must be 'String'");
    }
  }
  if (declaration.params.size() == 2) {
    const ast::Expr* default_value = declaration.params[1].default_value;
    bool empty_literal = false;
    if (default_value != nullptr && default_value->kind == ast::NodeKind::StringLiteral) {
      empty_literal = static_cast<const ast::StringLiteral&>(*default_value).text == "\"\"";
    }
    if (!empty_literal) fail("the message parameter must default to \"\"");
  }
  if (visibility != ast::Visibility::Public) fail("builtin declarations must be public");
  if (!ok) return false;
  const BuiltinSymbol symbol{id, unit, visibility};
  if (name == "assert") {
    if (assert_builtin_.has_value()) {
      fail("duplicate builtin 'assert'");
      return false;
    }
    assert_builtin_ = symbol;
  } else {
    if (debug_assert_builtin_.has_value()) {
      fail("duplicate builtin 'debug_assert'");
      return false;
    }
    debug_assert_builtin_ = symbol;
  }
  return true;
}

std::optional<FuncId> HirBuilder::find_unit_function(std::uint32_t unit,
                                                     std::string_view name) {
  const auto found = function_symbols_.find(interner_.intern(name));
  if (found == function_symbols_.end()) return std::nullopt;
  for (const FunctionSymbol& symbol : found->second) {
    if (symbol.unit == unit && symbol.id.valid()) return symbol.id;
  }
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::find_unit_type(std::uint32_t unit, std::string_view name) {
  const auto found = type_symbols_.find(interner_.intern(name));
  if (found == type_symbols_.end()) return std::nullopt;
  for (const TypeSymbol& symbol : found->second) {
    if (symbol.unit == unit) return symbol.type;
  }
  return std::nullopt;
}

std::optional<HirBuilder::BuiltinKind> HirBuilder::builtin_call_kind(
    const ast::CallExpr& call) {
  if (call.callee == nullptr) return std::nullopt;
  std::string name;
  std::optional<std::uint32_t> qualified_unit;
  if (call.callee->kind == ast::NodeKind::Identifier) {
    name = std::string(
        interner_.view(static_cast<const ast::IdentifierExpr&>(*call.callee).name));
  } else {
    const auto qualified = split_qualified_name(*call.callee, call.span);
    if (!qualified.has_value() || qualified->trailing.size() != 1) return std::nullopt;
    name = std::string(interner_.view(qualified->trailing[0]));
    qualified_unit = qualified->unit;
  }
  const std::optional<BuiltinSymbol>* symbol = nullptr;
  BuiltinKind kind = BuiltinKind::Assert;
  if (name == "assert") {
    symbol = &assert_builtin_;
  } else if (name == "debug_assert") {
    symbol = &debug_assert_builtin_;
    kind = BuiltinKind::DebugAssert;
  } else {
    return std::nullopt;
  }
  if (!symbol->has_value()) return std::nullopt;
  if (!can_see((*symbol)->unit, (*symbol)->visibility)) return std::nullopt;
  if (qualified_unit.has_value() && *qualified_unit != (*symbol)->unit) return std::nullopt;
  return kind;
}

HirStmtId HirBuilder::build_builtin_assert(const ast::CallExpr& call, BuiltinKind kind,
                                           Span span) {
  if (kind == BuiltinKind::DebugAssert && !debug_assertions_) {
    // S18.5.R12.3: the call, every argument, and the default message are not evaluated. The
    // arguments are still lowered for name/type checking inside a never-taken branch, so the
    // verifier sees them but they have no runtime effect.
    auto saved_pending = std::move(pending_stmts_);
    pending_stmts_.clear();
    HirExprId condition_arg;
    HirExprId message_arg;
    if (!call.args.empty()) condition_arg = build_expr(*call.args[0], types_.bool_type());
    if (call.args.size() > 1) message_arg = build_expr(*call.args[1], string_type_);
    hir::HirBlock dead;
    dead.stmts = std::move(pending_stmts_);
    pending_stmts_ = std::move(saved_pending);
    if (condition_arg.valid()) {
      dead.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{condition_arg}));
    }
    if (message_arg.valid()) {
      dead.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{message_arg}));
    }
    const HirStmtId dead_id = unit_.add_stmt(span, std::move(dead));
    const HirExprId never =
        unit_.add_expr(types_.bool_type(), span, hir::HirBoolLiteral{false});
    return unit_.add_stmt(span, hir::HirIf{never, dead_id, HirStmtId{}});
  }
  if (call.args.empty() || call.args.size() > 2) {
    error(span, DiagId::SemaArgumentCount, "'assert' expects (bool[, String])");
    return unit_.add_stmt(span, hir::HirBlock{});
  }
  const BuiltinSymbol& symbol =
      kind == BuiltinKind::Assert ? *assert_builtin_ : *debug_assert_builtin_;
  const std::optional<FuncId> message_helper =
      find_unit_function(symbol.unit, "__assert_message");
  const std::optional<TypeId> source_type = find_unit_type(symbol.unit, "SourceLocation");
  const std::optional<TypeId> error_type = find_unit_type(symbol.unit, "AssertionError");
  const auto ctor = error_type.has_value() ? ctor_ids_.find(error_type->value())
                                           : ctor_ids_.end();
  if (!message_helper.has_value() || !source_type.has_value() || !error_type.has_value() ||
      ctor == ctor_ids_.end()) {
    error(span, DiagId::AssertBuiltinSignature,
          "std.debug is missing '__assert_message', 'SourceLocation', or 'AssertionError'");
    return unit_.add_stmt(span, hir::HirBlock{});
  }

  const HirExprId condition = build_expr(*call.args[0], types_.bool_type());
  if (!types_.is_bool(unit_.expr(condition).type) &&
      !types_.is_error(unit_.expr(condition).type)) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch, "'assert' condition must be bool");
  }

  // Condition materialization belongs before the branch. The message is lowered inside the
  // failure branch, so its argument is evaluated only when the assertion fires.
  auto condition_pending = std::move(pending_stmts_);
  pending_stmts_.clear();

  const HirExprId user_message =
      call.args.size() == 2 ? build_expr(*call.args[1], string_type_)
                            : build_string_literal("", span);
  if (call.args.size() == 2 && !types_.is_error(unit_.expr(user_message).type) &&
      unit_.expr(user_message).type != string_type_) {
    error(call.args[1]->span, DiagId::SemaTypeMismatch, "'assert' message must be String");
  }

  const LineColumn location = sources_.line_column(span);
  std::string file;
  if (current_unit_ < programs_.size() && programs_[current_unit_] != nullptr &&
      !programs_[current_unit_]->unit_name.empty()) {
    file = programs_[current_unit_]->unit_name;
    for (char& character : file) {
      if (character == '.') character = '/';
    }
    file += ".mu";
  } else {
    file = std::string(sources_.file(span.file).path);
  }
  std::string prefix(kind == BuiltinKind::Assert ? "assertion failed at "
                                                 : "debug assertion failed at ");
  prefix += file;
  prefix += ":" + std::to_string(location.line) + ":" + std::to_string(location.column);

  const HirExprId prefix_value = build_string_literal(prefix, span);
  const HirExprId full_message =
      unit_.add_expr(string_type_, span,
                     hir::HirCall{*message_helper, {prefix_value, user_message}});

  const TypeInfo& source_info = types_.info(*source_type);
  std::vector<HirExprId> source_fields(source_info.fields.size());
  for (std::size_t index = 0; index < source_info.fields.size(); ++index) {
    const std::string& field = source_info.fields[index].name;
    if (field == "file") {
      source_fields[index] = build_string_literal(file, span);
    } else if (field == "line") {
      source_fields[index] = unit_.add_expr(
          types_.isize_type(), span,
          hir::HirIntLiteral{static_cast<std::uint64_t>(location.line)});
    } else if (field == "column") {
      source_fields[index] = unit_.add_expr(
          types_.isize_type(), span,
          hir::HirIntLiteral{static_cast<std::uint64_t>(location.column)});
    } else {
      error(span, DiagId::AssertBuiltinSignature,
            "std.debug.SourceLocation has an unexpected field '" + field + "'");
      source_fields[index] = make_error(span);
    }
  }
  const HirExprId source_value = unit_.add_expr(
      *source_type, span, hir::HirStructLiteral{std::move(source_fields)});
  const HirExprId error_value = unit_.add_expr(
      *error_type, span, hir::HirConstruct{ctor->second, {full_message, source_value}});

  hir::HirBlock failure;
  failure.stmts = std::move(pending_stmts_);
  pending_stmts_ = std::move(condition_pending);
  failure.stmts.push_back(
      unit_.add_stmt(span, hir::HirThrow{error_value, false, LocalId{}, LocalId{}}));
  const HirStmtId failure_id = unit_.add_stmt(span, std::move(failure));
  const HirExprId negated = unit_.add_expr(
      types_.bool_type(), span, hir::HirUnary{UnaryOp::LogicalNot, condition});
  return unit_.add_stmt(span, hir::HirIf{negated, failure_id, HirStmtId{}});
}
}  // namespace muc
