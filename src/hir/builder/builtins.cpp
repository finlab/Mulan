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
    const auto qualified = split_qualified_name(*call.callee, call.span, false);
    if (!qualified.has_value() || qualified->trailing.size() != 1) return std::nullopt;
    name = std::string(interner_.view(qualified->trailing[0]));
    qualified_unit = qualified->unit;
  }
  if (const auto atomic_kind = atomic_builtin_kind_for(name); atomic_kind.has_value()) {
    const auto found = atomic_builtins_.find(name);
    if (found == atomic_builtins_.end()) return std::nullopt;
    if (!can_see(found->second.unit, found->second.visibility)) return std::nullopt;
    if (qualified_unit.has_value() && *qualified_unit != found->second.unit) {
      return std::nullopt;
    }
    return *atomic_kind;
  }
  const std::optional<BuiltinSymbol>* symbol = nullptr;
  BuiltinKind kind = BuiltinKind::Assert;
  if (name == "assert") {
    symbol = &assert_builtin_;
  } else if (name == "debug_assert") {
    symbol = &debug_assert_builtin_;
    kind = BuiltinKind::DebugAssert;
  } else if (name == "construct_at") {
    symbol = &construct_at_builtin_;
    kind = BuiltinKind::ConstructAt;
  } else if (name == "destroy_at") {
    symbol = &destroy_at_builtin_;
    kind = BuiltinKind::DestroyAt;
  } else if (name == "array_from_block") {
    symbol = &array_from_block_builtin_;
    kind = BuiltinKind::ArrayFromBlock;
  } else if (name == "__task_group_spawn") {
    symbol = &task_group_spawn_builtin_;
    kind = BuiltinKind::TaskGroupSpawn;
  } else if (name == "__thread_spawn_raw") {
    symbol = &thread_spawn_raw_builtin_;
    kind = BuiltinKind::ThreadSpawnRaw;
  } else if (name == "__fiber_spawn_raw") {
    symbol = &fiber_spawn_raw_builtin_;
    kind = BuiltinKind::FiberSpawnRaw;
  } else if (name == "__fiber_blocking_spawn_raw") {
    symbol = &fiber_blocking_spawn_raw_builtin_;
    kind = BuiltinKind::FiberBlockingSpawnRaw;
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
  const std::optional<TypeId> error_type = find_unit_type(symbol.unit, "AssertionException");
  const auto ctor = error_type.has_value() ? ctor_ids_.find(error_type->value())
                                           : ctor_ids_.end();
  if (!message_helper.has_value() || !source_type.has_value() || !error_type.has_value() ||
      ctor == ctor_ids_.end()) {
    error(span, DiagId::AssertBuiltinSignature,
          "std.debug is missing '__assert_message', 'SourceLocation', or 'AssertionException'");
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

namespace {

hir::HirPlace deref_place(LocalId pointer) {
  hir::HirPlace place{pointer, {}};
  place.projections.push_back(
      hir::HirProjection{hir::HirProjection::Kind::Deref, HirExprId{}, 0});
  return place;
}

hir::HirPlace indexed_place(hir::HirPlace base, HirExprId index) {
  base.projections.push_back(
      hir::HirProjection{hir::HirProjection::Kind::Index, index, 0});
  return base;
}

}  // namespace

HirExprId HirBuilder::build_builtin_construct_at(const ast::CallExpr& call, Span span) {
  if (unsafe_depth_ == 0) {
    error(span, DiagId::SemaUnsafeRequired, "'construct_at' requires an 'unsafe' block");
  }
  bool has_value_args = false;
  for (const ast::Expr* value : call.value_args) {
    if (value != nullptr) has_value_args = true;
  }
  if (call.args.empty() || call.args.size() > 2 || has_value_args) {
    error(span, DiagId::SemaArgumentCount,
          "'construct_at' expects (T*[, move T])");
    return make_error(span);
  }
  TypeId declared{};
  if (!call.type_args.empty()) {
    if (call.type_args.size() != 1) {
      error(span, DiagId::SemaArgumentCount, "'construct_at' takes exactly one type argument");
      return make_error(span);
    }
    declared = lower_type(*call.type_args[0]);
  }
  const HirExprId pointer =
      build_expr(*call.args[0], declared.valid() ? types_.pointer_to(declared) : TypeId{});
  const TypeId pointer_type = unit_.expr(pointer).type;
  if (!types_.is_pointer(pointer_type)) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch,
          "'construct_at' requires a pointer argument");
    return make_error(span);
  }
  const TypeId type = declared.valid() ? declared : types_.info(pointer_type).element;
  if (types_.info(pointer_type).element != type) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch,
          "'construct_at' pointer does not point to the requested type");
    return make_error(span);
  }
  if (types_.is_void(type) || types_.is_elements(type)) {
    error(span, DiagId::SemaUnsupported,
          "'construct_at' requires a storable type (not 'void' or 'Elements<T>')");
    return make_error(span);
  }

  // Materialize the pointer so the destination place has a stable local root.
  const LocalId pointer_local =
      add_local(interner_.intern("$construct_ptr"), pointer_type, false, false, span);
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{pointer_local, pointer}));
  const HirExprId pointer_value = unit_.add_expr(
      pointer_type, span, hir::HirPlaceRead{hir::HirPlace{pointer_local, {}}});
  const hir::HirPlace destination = deref_place(pointer_local);
  const auto zero_place = [&](const hir::HirPlace& place, TypeId current) {
    pending_stmts_.push_back(
        unit_.add_stmt(span, hir::HirZeroPlace{place, current}));
  };

  // S13.3.R04.4: an array constructed in raw storage must return to the unconstructed state
  // when an element constructor throws, so the caller can release the storage safely.
  LocalId constructed_count;
  const auto bump_constructed = [&]() {
    if (!constructed_count.valid()) return;
    const HirExprId current = unit_.add_expr(
        types_.isize_type(), span,
        hir::HirPlaceRead{hir::HirPlace{constructed_count, {}}});
    const HirExprId next = unit_.add_expr(
        types_.isize_type(), span,
        hir::HirBinary{BinaryOp::Add, current,
                       unit_.add_expr(types_.isize_type(), span,
                                      hir::HirIntLiteral{1})});
    pending_stmts_.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{constructed_count, {}}, next}));
  };

  // A place builder recreates its projection expressions on every call: HIR is a tree, so
  // nested array elements must not share the outer index literal node between leaves.
  using PlaceBuilder = std::function<hir::HirPlace()>;
  const std::function<void(const PlaceBuilder&, TypeId)> construct_default =
      [&](const PlaceBuilder& make_place, TypeId current) {
        current = types_.unqualified(current);
        if (!types_.valid(current) || types_.is_error(current)) return;
        if (types_.is_void(current) || types_.is_elements(current)) {
          error(span, DiagId::SemaUnsupported,
                "'construct_at' cannot default-construct this type");
          return;
        }
        if (types_.is_class(current) || types_.is_interface_value(current) ||
            types_.is_dynamic_array(current) || types_.is_delegate(current) ||
            types_.is_weak(current)) {
          // Handle/reference slots default to null.
          zero_place(make_place(), current);
          return;
        }
        if (types_.is_struct(current) || types_.is_variant(current) ||
            types_.kind(current) == TypeKind::Array) {
          std::unordered_set<std::uint32_t> default_seen;
          if (!type_has_default(current, default_seen)) {
            error(span, DiagId::SemaUnsupported,
                  "'construct_at' requires a default-constructible type");
            return;
          }
        }
        if (types_.kind(current) == TypeKind::Array) {
          zero_place(make_place(), current);
          const TypeId element = types_.info(current).element;
          const std::size_t length = static_cast<std::size_t>(types_.info(current).length);
          if (types_.is_struct(element) || types_.kind(element) == TypeKind::Array) {
            for (std::size_t i = 0; i < length; ++i) {
              const std::uint64_t index = i;
              const PlaceBuilder element_place = [&, index]() {
                return indexed_place(
                    make_place(),
                    unit_.add_expr(types_.isize_type(), span,
                                   hir::HirIntLiteral{index}));
              };
              construct_default(element_place, element);
            }
          }
          return;
        }
        if (types_.is_struct(current)) {
          if (const auto ctor = default_constructor_for(current, span); ctor.has_value()) {
            // Placement default construction starts from uninitialized storage. Zero it
            // first so a constructor that assigns managed fields cannot release garbage
            // through the field's old value (S13.3.R04).
            zero_place(make_place(), current);
            const HirExprId address = unit_.add_expr(
                types_.pointer_to(current), span, hir::HirAddressOf{make_place()});
            const HirExprId call = unit_.add_expr(
                types_.void_type(), span, hir::HirCall{*ctor, {address}});
            pending_stmts_.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
            bump_constructed();
            return;
          }
          std::unordered_set<std::uint32_t> default_seen;
          if (!type_has_default(current, default_seen)) {
            error(span, DiagId::SemaUnsupported,
                  "'construct_at' requires a default constructor; use "
                  "'construct_at<T>(p, move value)'");
            return;
          }
        }
        zero_place(make_place(), current);
        if (types_.is_struct(current)) bump_constructed();
      };
  const PlaceBuilder destination_place = [&]() { return destination; };

  if (call.args.size() == 1) {
    // Only a leaf struct constructor can throw; arrays of scalars or plain zeroed leaves
    // need no unwind cleanup.
    std::vector<std::uint64_t> dimensions;
    TypeId leaf = types_.unqualified(type);
    while (types_.valid(leaf) && types_.kind(leaf) == TypeKind::Array) {
      dimensions.push_back(types_.info(leaf).length);
      leaf = types_.unqualified(types_.info(leaf).element);
    }
    const bool exceptions_enabled =
        comptime_build_ == nullptr ||
        comptime_build_->exception_mode != ExceptionMode::None;
    bool unwind_cleanup = false;
    if (!dimensions.empty() && types_.is_struct(leaf) && exceptions_enabled) {
      unwind_cleanup = default_constructor_for(leaf, span).has_value();
    }
    if (!unwind_cleanup) {
      construct_default(destination_place, type);
      return pointer_value;
    }
    constructed_count = add_local(
        interner_.intern("$construct_count" + std::to_string(match_counter_++)),
        types_.isize_type(), false, false, span);
    pending_stmts_.push_back(unit_.add_stmt(
        span, hir::HirLocalDecl{
                  constructed_count,
                  unit_.add_expr(types_.isize_type(), span, hir::HirIntLiteral{0})}));
    const std::size_t body_mark = pending_stmts_.size();
    construct_default(destination_place, type);
    hir::HirBlock try_body;
    try_body.stmts.assign(pending_stmts_.begin() + static_cast<std::ptrdiff_t>(body_mark),
                          pending_stmts_.end());
    pending_stmts_.resize(body_mark);

    // Destroy the constructed prefix (flat leaf ordinal over the array dimensions), then
    // rethrow the original exception.
    std::vector<std::uint64_t> suffix(dimensions.size(), 1);
    for (std::size_t d = dimensions.size(); d-- > 1;) {
      suffix[d - 1] = suffix[d] * dimensions[d];
    }
    const auto flat_place = [&](LocalId flat_local) {
      hir::HirPlace place = destination;
      for (std::size_t d = 0; d < dimensions.size(); ++d) {
        // A digit is `(flat / suffix[d]) % length[d]`; build it from fresh reads so no HIR
        // expression node has two parents.
        HirExprId index = unit_.add_expr(
            types_.isize_type(), span, hir::HirPlaceRead{hir::HirPlace{flat_local, {}}});
        if (suffix[d] != 1) {
          index = unit_.add_expr(
              types_.isize_type(), span,
              hir::HirBinary{BinaryOp::Divide, index,
                             unit_.add_expr(types_.isize_type(), span,
                                            hir::HirIntLiteral{suffix[d]})});
        }
        if (dimensions[d] != 1) {
          index = unit_.add_expr(
              types_.isize_type(), span,
              hir::HirBinary{BinaryOp::Remainder, index,
                             unit_.add_expr(types_.isize_type(), span,
                                            hir::HirIntLiteral{dimensions[d]})});
        }
        place = indexed_place(place, index);
      }
      return place;
    };

    const auto make_catch = [&](TypeId catch_type) {
      const bool dynamic_binding = types_.is_interface(catch_type);
      const TypeId binding_type =
          dynamic_binding ? types_.dynamic_interface_type(catch_type) : catch_type;
      const LocalId binding = add_local(
          interner_.intern("$construct_exc" + std::to_string(match_counter_++)),
          binding_type, false, false, span);
      const LocalId exception_value = add_local(
          interner_.intern("$construct_exc_value" + std::to_string(match_counter_++)),
          types_.pointer_to(types_.byte_type()), false, false, span);
      const LocalId exception_tag = add_local(
          interner_.intern("$construct_exc_tag" + std::to_string(match_counter_++)),
          types_.ulong_type(), false, false, span);
      const LocalId cleanup_index = add_local(
          interner_.intern("$construct_cleanup" + std::to_string(match_counter_++)),
          types_.isize_type(), false, false, span);
      const auto read = [&](LocalId local) {
        return unit_.add_expr(types_.isize_type(), span,
                              hir::HirPlaceRead{hir::HirPlace{local, {}}});
      };
      hir::HirBlock cleanup;
      cleanup.stmts.push_back(unit_.add_stmt(
          span, hir::HirLocalDecl{
                    cleanup_index,
                    unit_.add_expr(types_.isize_type(), span, hir::HirIntLiteral{0})}));
      const HirExprId condition = unit_.add_expr(
          types_.bool_type(), span,
          hir::HirBinary{BinaryOp::Less, read(cleanup_index),
                         read(constructed_count)});
      hir::HirBlock loop_body;
      loop_body.stmts.push_back(unit_.add_stmt(
          span, hir::HirRelease{flat_place(cleanup_index)}));
      const HirExprId next_index = unit_.add_expr(
          types_.isize_type(), span,
          hir::HirBinary{BinaryOp::Add, read(cleanup_index),
                         unit_.add_expr(types_.isize_type(), span,
                                        hir::HirIntLiteral{1})});
      loop_body.stmts.push_back(unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{cleanup_index, {}}, next_index}));
      cleanup.stmts.push_back(unit_.add_stmt(
          span, hir::HirWhile{condition, unit_.add_stmt(span, std::move(loop_body))}));
      cleanup.stmts.push_back(unit_.add_stmt(
          span, hir::HirThrow{HirExprId{}, true, exception_value, exception_tag}));
      return hir::HirCatch{catch_type, binding, unit_.add_stmt(span, std::move(cleanup)),
                           dynamic_binding, exception_value, exception_tag};
    };

    hir::HirTry lowered;
    lowered.body = unit_.add_stmt(span, std::move(try_body));
    lowered.catches.push_back(make_catch(types_.exception_interface_type()));
    pending_stmts_.push_back(unit_.add_stmt(span, std::move(lowered)));
    return pointer_value;
  }

  HirExprId value = build_expr(*call.args[1], type);
  if (types_.is_error(unit_.expr(value).type)) return make_error(span);
  if (types_.unqualified(unit_.expr(value).type) != types_.unqualified(type)) {
    error(call.args[1]->span, DiagId::SemaTypeMismatch,
          "'construct_at' value does not match the destination type");
    return make_error(span);
  }
  // A prvalue is materialized first, then moved/copied into the destination. Its
  // lifetime ends with this call, not with the enclosing scope.
  std::optional<LocalId> value_temp;
  if (!is_place_value(value) &&
      !std::holds_alternative<hir::HirMove>(unit_.expr(value).data)) {
    const LocalId temp =
        add_local(interner_.intern("$construct_value"), type, false, false, span);
    pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{temp, value}));
    value = unit_.add_expr(type, span,
                           hir::HirPlaceRead{hir::HirPlace{temp, {}}});
    value_temp = temp;
  }
  bool moving = move_exprs_.contains(value.value());
  if (value_temp.has_value()) {
    std::unordered_set<std::uint32_t> seen;
    moving = type_movable(type, seen);
  }
  if (moving) {
    std::unordered_set<std::uint32_t> seen;
    if (!type_movable(type, seen)) {
      error(call.args[1]->span, DiagId::SemaUnsupported,
            "'construct_at' cannot move a non-movable value");
      return make_error(span);
    }
  } else {
    std::unordered_set<std::uint32_t> seen;
    if (!type_copyable(type, seen)) {
      error(call.args[1]->span, DiagId::SemaUnsupported,
            "'construct_at' cannot copy a non-copyable value; write 'move value'");
      return make_error(span);
    }
  }
  const auto release_temp = [&]() {
    if (!value_temp.has_value()) return;
    std::unordered_set<std::uint32_t> dtor_seen;
    if (!types_.needs_lifecycle(type) &&
        !type_has_user_destructor(type, dtor_seen)) {
      return;
    }
    pending_stmts_.push_back(unit_.add_stmt(
        span, hir::HirRelease{hir::HirPlace{*value_temp, {}}}));
  };
  if (const auto hook = hook_for(type, moving, false); hook.has_value()) {
    zero_place(destination, type);
    const HirExprId address = unit_.add_expr(
        types_.pointer_to(type), span, hir::HirAddressOf{destination});
    const HirExprId argument = ref_argument(value, *hook, span);
    const HirExprId call = unit_.add_expr(
        types_.void_type(), span, hir::HirCall{*hook, {address, argument}});
    note_call_arguments(*hook, 0, {address, argument}, span);
    pending_stmts_.push_back(unit_.add_stmt(span, hir::HirExprStmt{call}));
    // A hook leaves a destructible (moved-from or copied) source; destroy it now.
    release_temp();
    return pointer_value;
  }
  HirExprId stored = value;
  if (moving) {
    if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(stored).data)) {
      const hir::HirPlace moved_place = read->place;
      unit_.expr(stored).data = hir::HirMove{moved_place};
    }
  }
  zero_place(destination, type);
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirAssign{destination, stored}));
  if (!moving) release_temp();
  return pointer_value;
}

HirStmtId HirBuilder::build_builtin_destroy_at(const ast::CallExpr& call, Span span) {
  if (unsafe_depth_ == 0) {
    error(span, DiagId::SemaUnsafeRequired, "'destroy_at' requires an 'unsafe' block");
  }
  bool has_value_args = false;
  for (const ast::Expr* value : call.value_args) {
    if (value != nullptr) has_value_args = true;
  }
  if (call.args.size() != 1 || has_value_args) {
    error(span, DiagId::SemaArgumentCount, "'destroy_at' expects (T*)");
    return unit_.add_stmt(span, hir::HirBlock{});
  }
  TypeId declared{};
  if (!call.type_args.empty()) {
    if (call.type_args.size() != 1) {
      error(span, DiagId::SemaArgumentCount, "'destroy_at' takes exactly one type argument");
      return unit_.add_stmt(span, hir::HirBlock{});
    }
    declared = lower_type(*call.type_args[0]);
  }
  const HirExprId pointer =
      build_expr(*call.args[0], declared.valid() ? types_.pointer_to(declared) : TypeId{});
  const TypeId pointer_type = unit_.expr(pointer).type;
  if (!types_.is_pointer(pointer_type)) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch,
          "'destroy_at' requires a pointer argument");
    return unit_.add_stmt(span, hir::HirBlock{});
  }
  const TypeId type = declared.valid() ? declared : types_.info(pointer_type).element;
  if (types_.info(pointer_type).element != type) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch,
          "'destroy_at' pointer does not point to the requested type");
    return unit_.add_stmt(span, hir::HirBlock{});
  }
  if (types_.is_void(type) || types_.is_elements(type)) {
    error(span, DiagId::SemaUnsupported,
          "'destroy_at' requires a storable type (not 'void' or 'Elements<T>')");
    return unit_.add_stmt(span, hir::HirBlock{});
  }
  const LocalId pointer_local =
      add_local(interner_.intern("$destroy_ptr"), pointer_type, false, false, span);
  hir::HirBlock block;
  block.stmts.push_back(unit_.add_stmt(span, hir::HirLocalDecl{pointer_local, pointer}));
  std::unordered_set<std::uint32_t> dtor_seen;
  if (types_.needs_lifecycle(type) || type_has_user_destructor(type, dtor_seen)) {
    block.stmts.push_back(
        unit_.add_stmt(span, hir::HirRelease{deref_place(pointer_local)}));
  }
  return unit_.add_stmt(span, std::move(block));
}

HirExprId HirBuilder::build_builtin_array_from_block(const ast::CallExpr& call, Span span) {
  if (unsafe_depth_ == 0) {
    error(span, DiagId::SemaUnsafeRequired, "'array_from_block' requires an 'unsafe' block");
    return make_error(span);
  }
  bool has_value_args = false;
  for (const ast::Expr* value : call.value_args) {
    if (value != nullptr) has_value_args = true;
  }
  if (call.args.size() != 1 || has_value_args) {
    error(span, DiagId::SemaArgumentCount, "'array_from_block' expects (void* block)");
    return make_error(span);
  }
  if (call.type_args.size() != 1) {
    error(span, DiagId::SemaArgumentCount,
          "'array_from_block' takes exactly one type argument");
    return make_error(span);
  }
  const TypeId element = lower_type(*call.type_args[0]);
  if (types_.is_error(element)) return make_error(span);
  if (types_.is_void(element) || types_.is_elements(element)) {
    error(span, DiagId::SemaUnsupported,
          "'array_from_block' requires a storable element type (not 'void' or 'Elements<T>')");
    return make_error(span);
  }
  const TypeId pointer_type = types_.pointer_to(types_.void_type());
  const HirExprId block = build_expr(*call.args[0], pointer_type);
  if (types_.is_error(unit_.expr(block).type)) return make_error(span);
  if (!types_.is_pointer(unit_.expr(block).type)) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch,
          "'array_from_block' requires a pointer argument");
    return make_error(span);
  }
  const TypeId array_type = types_.dynamic_array_of(element);
  return unit_.add_expr(array_type, span, hir::HirCast{block, true});
}
}  // namespace muc
