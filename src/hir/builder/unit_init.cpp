// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      runtime-initialized unit objects, generated unit init/cleanup bodies, and
//            unit initialization ordering/dependency checks
// not:       simple manifest constant folding (globals.cpp) or MIR/codegen
// pass:      sema → hir
// concept:   unit initialization

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"

namespace muc {

namespace {

class InitScanner {
 public:
  InitScanner(const hir::HirUnit& unit,
              const std::unordered_set<std::uint32_t>& parallel_exprs,
              const std::unordered_set<std::uint32_t>& parallel_stmts)
      : unit_(unit), parallel_exprs_(parallel_exprs), parallel_stmts_(parallel_stmts) {}

  void scan_expr(HirExprId id) {
    if (!id.valid() || !visited_exprs_.insert(id.value()).second) return;
    if (parallel_exprs_.contains(id.value())) parallel = true;
    const hir::HirExpr& expr = unit_.expr(id);
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, hir::HirError> ||
                        std::is_same_v<T, hir::HirIntLiteral> ||
                        std::is_same_v<T, hir::HirFloatLiteral> ||
                        std::is_same_v<T, hir::HirCharLiteral> ||
                        std::is_same_v<T, hir::HirBoolLiteral> ||
                        std::is_same_v<T, hir::HirNullLiteral> ||
                        std::is_same_v<T, hir::HirZero>) {
            // No children.
          } else if constexpr (std::is_same_v<T, hir::HirExternRead>) {
            globals.push_back(data.name);
          } else if constexpr (std::is_same_v<T, hir::HirGlobalAddress>) {
            globals.push_back(data.name);
          } else if constexpr (std::is_same_v<T, hir::HirPlaceRead>) {
            scan_place(data.place);
          } else if constexpr (std::is_same_v<T, hir::HirWeakUpgrade> ||
                               std::is_same_v<T, hir::HirWeakUpgradeOption> ||
                               std::is_same_v<T, hir::HirDynamicLength> ||
                               std::is_same_v<T, hir::HirArrayData> ||
                               std::is_same_v<T, hir::HirDelegateIsNull> ||
                               std::is_same_v<T, hir::HirQuestion> ||
                               std::is_same_v<T, hir::HirDynamicUpcast> ||
                               std::is_same_v<T, hir::HirDynamicIs> ||
                               std::is_same_v<T, hir::HirDynamicCast> ||
                               std::is_same_v<T, hir::HirTypeInfoQuery> ||
                               std::is_same_v<T, hir::HirDynamicTypeInfo> ||
                               std::is_same_v<T, hir::HirUnionLiteral> ||
                               std::is_same_v<T, hir::HirConvert> ||
                               std::is_same_v<T, hir::HirCast>) {
            scan_expr(data.value);
          } else if constexpr (std::is_same_v<T, hir::HirDeref>) {
            scan_expr(data.pointer);
          } else if constexpr (std::is_same_v<T, hir::HirUnary>) {
            scan_expr(data.operand);
          } else if constexpr (std::is_same_v<T, hir::HirMove>) {
            scan_place(data.place);
          } else if constexpr (std::is_same_v<T, hir::HirAddressOf>) {
            scan_place(data.place);
          } else if constexpr (std::is_same_v<T, hir::HirAddressOfRead>) {
            scan_expr(data.value);
            scan_place(data.place);
          } else if constexpr (std::is_same_v<T, hir::HirArrayLiteral>) {
            for (HirExprId element : data.elements) scan_expr(element);
          } else if constexpr (std::is_same_v<T, hir::HirStructLiteral>) {
            for (HirExprId field : data.fields) scan_expr(field);
          } else if constexpr (std::is_same_v<T, hir::HirVariantConstruct>) {
            for (HirExprId argument : data.args) scan_expr(argument);
          } else if constexpr (std::is_same_v<T, hir::HirConstruct>) {
            if (data.ctor.valid()) calls.push_back(data.ctor);
            for (HirExprId argument : data.args) scan_expr(argument);
          } else if constexpr (std::is_same_v<T, hir::HirStringLiteral>) {
            if (data.factory.valid()) calls.push_back(data.factory);
          } else if constexpr (std::is_same_v<T, hir::HirCStringLiteral>) {
            // Constant bytes; no calls.
          } else if constexpr (std::is_same_v<T, hir::HirFunctionValue>) {
            // Creating a function value does not call it.
          } else if constexpr (std::is_same_v<T, hir::HirMakeDynamic>) {
            scan_expr(data.value);
          } else if constexpr (std::is_same_v<T, hir::HirMakeCapturingDelegate>) {
            for (HirExprId capture : data.captures) scan_expr(capture);
          } else if constexpr (std::is_same_v<T, hir::HirNewArray>) {
            if (data.leaf_ctor.valid()) calls.push_back(data.leaf_ctor);
            scan_expr(data.length);
          } else if constexpr (std::is_same_v<T, hir::HirMakeDelegate>) {
            scan_expr(data.value);
          } else if constexpr (std::is_same_v<T, hir::HirDelegateEquals>) {
            scan_expr(data.left);
            scan_expr(data.right);
          } else if constexpr (std::is_same_v<T, hir::HirIndirectCall>) {
            const hir::HirExpr& callee = unit_.expr(data.callee);
            if (const auto* fn = std::get_if<hir::HirFunctionValue>(&callee.data)) {
              if (fn->function.valid()) calls.push_back(fn->function);
            } else if (const auto* delegate =
                           std::get_if<hir::HirMakeCapturingDelegate>(&callee.data)) {
              if (delegate->function.valid()) calls.push_back(delegate->function);
              for (HirExprId capture : delegate->captures) scan_expr(capture);
            } else if (const auto* delegate =
                           std::get_if<hir::HirMakeDelegate>(&callee.data)) {
              if (delegate->source.valid()) calls.push_back(delegate->source);
              scan_expr(delegate->value);
            } else {
              scan_expr(data.callee);
            }
            for (HirExprId argument : data.args) scan_expr(argument);
          } else if constexpr (std::is_same_v<T, hir::HirExternStore>) {
            globals.push_back(data.name);
            scan_expr(data.value);
          } else if constexpr (std::is_same_v<T, hir::HirDynamicCall>) {
            scan_expr(data.receiver);
            for (HirExprId argument : data.args) scan_expr(argument);
          } else if constexpr (std::is_same_v<T, hir::HirBinary>) {
            scan_expr(data.lhs);
            scan_expr(data.rhs);
          } else if constexpr (std::is_same_v<T, hir::HirConditional>) {
            scan_expr(data.condition);
            scan_expr(data.then_expr);
            scan_expr(data.else_expr);
          } else if constexpr (std::is_same_v<T, hir::HirCall>) {
            if (data.callee.valid()) calls.push_back(data.callee);
            for (HirExprId argument : data.args) scan_expr(argument);
          } else if constexpr (std::is_same_v<T, hir::HirAtomic>) {
            if (data.address.valid()) scan_expr(data.address);
            if (data.value.valid()) scan_expr(data.value);
            if (data.has_expected) scan_place(data.expected);
          } else {
            static_assert(sizeof(T) == 0, "unhandled HIR expression in init scan");
          }
        },
        expr.data);
  }

  void scan_place(const hir::HirPlace& place) {
    for (const hir::HirProjection& projection : place.projections) {
      scan_expr(projection.index);
    }
  }

  void scan_stmt(HirStmtId id) {
    if (!id.valid()) return;
    if (parallel_stmts_.contains(id.value())) parallel = true;
    const hir::HirStmt& statement = unit_.stmt(id);
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, hir::HirBlock> ||
                        std::is_same_v<T, hir::HirStmtGroup>) {
            for (HirStmtId child : data.stmts) scan_stmt(child);
          } else if constexpr (std::is_same_v<T, hir::HirReturn>) {
            scan_expr(data.value);
          } else if constexpr (std::is_same_v<T, hir::HirExprStmt>) {
            scan_expr(data.expr);
          } else if constexpr (std::is_same_v<T, hir::HirLocalDecl>) {
            scan_expr(data.init);
          } else if constexpr (std::is_same_v<T, hir::HirAssign>) {
            scan_place(data.place);
            scan_expr(data.value);
          } else if constexpr (std::is_same_v<T, hir::HirWeakBind>) {
            scan_expr(data.value);
          } else if constexpr (std::is_same_v<T, hir::HirIf>) {
            scan_expr(data.condition);
            scan_stmt(data.then_branch);
            scan_stmt(data.else_branch);
          } else if constexpr (std::is_same_v<T, hir::HirWhile>) {
            scan_expr(data.condition);
            scan_stmt(data.body);
          } else if constexpr (std::is_same_v<T, hir::HirFor>) {
            scan_stmt(data.init);
            scan_expr(data.condition);
            scan_stmt(data.step);
            scan_stmt(data.body);
          } else if constexpr (std::is_same_v<T, hir::HirBreak> ||
                               std::is_same_v<T, hir::HirContinue> ||
                               std::is_same_v<T, hir::HirUnreachable>) {
            // No children.
          } else if constexpr (std::is_same_v<T, hir::HirUnsafeBlock> ||
                               std::is_same_v<T, hir::HirLock>) {
            scan_stmt(data.body);
          } else if constexpr (std::is_same_v<T, hir::HirThrow>) {
            scan_expr(data.value);
          } else if constexpr (std::is_same_v<T, hir::HirTry>) {
            scan_stmt(data.body);
            for (const hir::HirCatch& handler : data.catches) scan_stmt(handler.body);
          } else if constexpr (std::is_same_v<T, hir::HirExternStore>) {
            globals.push_back(data.name);
            scan_expr(data.value);
          } else if constexpr (std::is_same_v<T, hir::HirPara>) {
            parallel = true;
            for (HirStmtId section : data.sections) scan_stmt(section);
          } else if constexpr (std::is_same_v<T, hir::HirTaskSpawn> ||
                               std::is_same_v<T, hir::HirThreadSpawn>) {
            parallel = true;
          } else if constexpr (std::is_same_v<T, hir::HirTaskJoin> ||
                               std::is_same_v<T, hir::HirTaskBoundaryCapture>) {
            // Locals only; the delegate initializer is scanned where it is built.
          } else if constexpr (std::is_same_v<T, hir::HirTaskListCreate>) {
            // Creating a task list is part of `para for`; it has no standalone use.
          } else if constexpr (std::is_same_v<T, hir::HirTaskListSpawn>) {
            parallel = true;
          } else if constexpr (std::is_same_v<T, hir::HirTaskListJoin>) {
            // Locals only.
          } else if constexpr (std::is_same_v<T, hir::HirBorrowAcquire>) {
            scan_place(data.source);
          } else if constexpr (std::is_same_v<T, hir::HirTagCheck>) {
            scan_place(data.variant);
          } else if constexpr (std::is_same_v<T, hir::HirRelease>) {
            scan_place(data.place);
          } else if constexpr (std::is_same_v<T, hir::HirZeroPlace>) {
            scan_place(data.place);
          } else if constexpr (std::is_same_v<T, hir::HirInitPlace>) {
            scan_place(data.place);
            scan_expr(data.init);
          } else {
            static_assert(sizeof(T) == 0, "unhandled HIR statement in init scan");
          }
        },
        statement.data);
  }

  std::vector<InternedString> globals;
  std::vector<FuncId> calls;
  bool parallel = false;

 private:
  const hir::HirUnit& unit_;
  const std::unordered_set<std::uint32_t>& parallel_exprs_;
  const std::unordered_set<std::uint32_t>& parallel_stmts_;
  std::unordered_set<std::uint32_t> visited_exprs_;
};

}  // namespace

HirBuilder::UnitObject* HirBuilder::find_unit_object(InternedString symbol) {
  const auto found = unit_object_index_.find(symbol);
  if (found == unit_object_index_.end()) return nullptr;
  return &unit_objects_[found->second];
}

bool HirBuilder::register_runtime_unit_object(InternedString name, TypeId type,
                                              bool is_const, std::uint32_t order,
                                              const ast::Expr* init, Span span,
                                              ast::Visibility visibility) {
  if (types_.is_error(type)) return false;
  bool duplicate = false;
  if (const auto found = extern_vars_.find(name); found != extern_vars_.end()) {
    for (const ExternVarSymbol& symbol : found->second) {
      if (symbol.unit == current_unit_) duplicate = true;
    }
  }
  if (!duplicate) {
    if (const auto found = manifest_symbols_.find(name);
        found != manifest_symbols_.end()) {
      for (const ManifestSymbol& symbol : found->second) {
        if (symbol.unit == current_unit_) duplicate = true;
      }
    }
  }
  if (duplicate) {
    error(span, DiagId::SemaDuplicateName,
          "duplicate unit-level constant or variable '" +
              std::string(interner_.view(name)) + "'");
    return false;
  }
  if (order == 0 && span.valid()) order = span.begin;
  const InternedString symbol = unit_global_symbol(current_unit_, name);
  extern_vars_[name].push_back({type, current_unit_, effective_visibility(visibility),
                                symbol, /*is_runtime_object=*/true,
                                /*is_const_object=*/is_const});
  hir::DefinedGlobal global;
  global.name = symbol;
  global.type = type;
  unit_.defined_globals.push_back(global);
  if (const auto& program = *programs_[current_unit_];
      program.last_use_end != 0 && span.valid() && span.begin < program.last_use_end) {
    error(span, DiagId::UnitInitPosition,
          "runtime-initialized unit objects must be declared after every selected 'use'");
  }
  UnitObject object;
  object.name = name;
  object.symbol = symbol;
  object.type = type;
  object.unit = current_unit_;
  object.is_const = is_const;
  object.order = order;
  object.init = init;
  object.span = span;
  const std::size_t index = unit_objects_.size();
  unit_objects_.push_back(object);
  unit_object_index_.emplace(symbol, index);
  return true;
}

hir::HirPlace HirBuilder::build_unit_object_place(const ExternVarRef& ref, Span span,
                                             std::string_view access) {
  if (!ref.is_const_object && unsafe_depth_ == 0) {
    error(span, DiagId::UnsafeUnitVarAccess,
          "accessing a global variable requires an 'unsafe' block (" +
              std::string(access) + ")");
  }
  const TypeId pointee = ref.is_const_object ? types_.const_type(ref.type) : ref.type;
  const TypeId pointer_type = types_.pointer_to(pointee);
  const HirExprId address = unit_.add_expr(
      pointer_type, span, hir::HirGlobalAddress{ref.symbol, pointee});
  if (current_func_id_.valid()) {
    current_ = &unit_.function(current_func_id_);
  }
  const LocalId temp = add_local(
      interner_.intern("$unitobj" + std::to_string(match_counter_++)), pointer_type, false,
      false, span, false);
  pending_stmts_.push_back(unit_.add_stmt(span, hir::HirLocalDecl{temp, address}));
  hir::HirProjection deref;
  deref.kind = hir::HirProjection::Kind::Deref;
  return hir::HirPlace{temp, {deref}};
}

HirExprId HirBuilder::build_unit_object_read(const ExternVarRef& ref, Span span) {
  const hir::HirPlace place = build_unit_object_place(ref, span, "read");
  const TypeId type = place_type(place);
  return unit_.add_expr(type, span, hir::HirPlaceRead{place});
}

FuncId HirBuilder::ensure_extern_helper(std::string_view name, TypeId return_type,
                                        const std::vector<TypeId>& param_types, Span span) {
  for (std::size_t i = 0; i < unit_.functions.size(); ++i) {
    const hir::HirFunction& function = unit_.function(FuncId{static_cast<std::uint32_t>(i)});
    if (!function.is_extern || interner_.view(function.name) != name ||
        function.return_type != return_type || function.params.size() != param_types.size()) {
      continue;
    }
    bool matches = true;
    for (std::size_t p = 0; p < param_types.size(); ++p) {
      if (function.locals[function.params[p].value()].type != param_types[p]) {
        matches = false;
        break;
      }
    }
    if (matches) return FuncId{static_cast<std::uint32_t>(i)};
  }
  hir::HirFunction function;
  function.name = interner_.intern(std::string(name));
  function.return_type = return_type;
  function.is_extern = true;
  function.is_noexcept = true;
  for (std::size_t i = 0; i < param_types.size(); ++i) {
    const LocalId id{static_cast<std::uint32_t>(function.locals.size())};
    function.locals.push_back({interner_.intern("p" + std::to_string(i)), param_types[i],
                               true, false, span, false});
    function.params.push_back(id);
  }
  return unit_.add_function(std::move(function));
}

void HirBuilder::declare_unit_init_functions() {
  if (unit_objects_.empty()) return;
  std::vector<std::uint32_t> postorder;
  std::vector<std::uint8_t> state(programs_.size(), 0);
  std::function<void(std::uint32_t)> visit = [&](std::uint32_t unit) {
    if (unit >= programs_.size() || state[unit] != 0) return;
    state[unit] = 1;
    const std::vector<std::size_t>& dependencies = uses_[unit];
    for (std::size_t index : dependencies) {
      if (index < programs_.size()) visit(static_cast<std::uint32_t>(index));
    }
    state[unit] = 2;
    postorder.push_back(unit);
  };
  visit(entry_unit_);

  const auto before = [](const UnitObject& left, const UnitObject& right) {
    if (left.order != right.order) return left.order < right.order;
    return left.span < right.span;
  };
  for (std::uint32_t unit : postorder) {
    std::vector<std::size_t> indices;
    for (std::size_t i = 0; i < unit_objects_.size(); ++i) {
      if (unit_objects_[i].unit == unit) indices.push_back(i);
    }
    if (indices.empty()) continue;
    std::sort(indices.begin(), indices.end(), [&](std::size_t left, std::size_t right) {
      return before(unit_objects_[left], unit_objects_[right]);
    });
    bool needs_cleanup = false;
    for (std::size_t index : indices) {
      const UnitObject& object = unit_objects_[index];
      const TypeId base = types_.unqualified(object.type);
      std::unordered_set<std::uint32_t> seen;
      if (types_.needs_lifecycle(base) || type_has_user_destructor(base, seen)) {
        needs_cleanup = true;
        break;
      }
    }
    hir::HirUnit::UnitInit entry;
    entry.unit = unit;
    {
      hir::HirFunction function;
      function.name = interner_.intern("__muc_unit_init_" + std::to_string(unit));
      function.return_type = types_.void_type();
      function.is_unsafe = true;
      const FuncId id = unit_.add_function(std::move(function));
      entry.init = id;
      BodyEntry body;
      body.id = id;
      body.unit = unit;
      body.kind = BodyEntry::Kind::UnitInit;
      bodies_.push_back(std::move(body));
    }
    if (needs_cleanup) {
      hir::HirFunction function;
      function.name = interner_.intern("__muc_unit_cleanup_" + std::to_string(unit));
      function.return_type = types_.void_type();
      function.is_unsafe = true;
      function.is_noexcept = true;
      const FuncId id = unit_.add_function(std::move(function));
      entry.cleanup = id;
      BodyEntry body;
      body.id = id;
      body.unit = unit;
      body.kind = BodyEntry::Kind::UnitCleanup;
      bodies_.push_back(std::move(body));
    }
    unit_.unit_init_order.push_back(entry);
  }
}

void HirBuilder::build_unit_init_body(const BodyEntry& entry) {
  const auto before = [](const UnitObject& left, const UnitObject& right) {
    if (left.order != right.order) return left.order < right.order;
    return left.span < right.span;
  };
  const FuncId entry_id = entry.id;
  const std::uint32_t unit = entry.unit;
  std::vector<std::size_t> indices;
  for (std::size_t i = 0; i < unit_objects_.size(); ++i) {
    if (unit_objects_[i].unit == unit) indices.push_back(i);
  }
  std::sort(indices.begin(), indices.end(), [&](std::size_t left, std::size_t right) {
    return before(unit_objects_[left], unit_objects_[right]);
  });
  const Span span = indices.empty() ? Span{} : unit_objects_[indices.front()].span;

  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  current_func_id_ = entry_id;
  current_ = &unit_.function(entry_id);
  current_unit_ = unit;
  current_receiver_by_value_ = false;
  current_instance_notes_.clear();
  current_method_owner_ = TypeId{};
  current_this_ = LocalId{};
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  current_is_lambda_ = false;
  lock_depth_ = 0;
  origins_.clear();
  moved_places_.clear();
  active_local_borrows_.clear();
  local_ref_roots_.clear();
  resolve_place_depth_ = 0;
  initialized_locals_.clear();
  flow_terminated_ = false;
  local_control_depth_.clear();
  control_depth_ = 0;
  move_barrier_depth_ = 0;
  scope_.clear();
  scope_declared_.clear();
  scope_marks_.clear();
  pending_stmts_.clear();
  type_bindings_.clear();
  value_bindings_.clear();
  unsafe_depth_ = 0;
  catch_depth_ = 0;
  exhaustive_try_depth_ = 0;

  std::vector<HirStmtId> body_stmts;
  for (std::size_t index : indices) {
    UnitObject& object = unit_objects_[index];
    const TypeId type = object.type;
    const Span object_span = object.span;
    current_ = &unit_.function(entry_id);
    const TypeId pointer_type = types_.pointer_to(type);
    const LocalId destination = add_local(
        interner_.intern("$unitdest" + std::to_string(match_counter_++)), pointer_type, false,
        false, object_span, false);
    const HirExprId address = unit_.add_expr(
        pointer_type, object_span, hir::HirGlobalAddress{object.symbol, type});
    std::vector<HirStmtId> step;
    step.push_back(unit_.add_stmt(
        object_span, hir::HirLocalDecl{destination, address}));
    hir::HirProjection deref;
    deref.kind = hir::HirProjection::Kind::Deref;
    const hir::HirPlace place{destination, {deref}};

    auto saved_pending = std::move(pending_stmts_);
    pending_stmts_.clear();
    const int saved_unsafe = unsafe_depth_;
    unsafe_depth_ = 0;
    const HirExprId init = build_expr(*object.init, type);
    unsafe_depth_ = saved_unsafe;
    auto pending = std::move(pending_stmts_);
    pending_stmts_ = std::move(saved_pending);
    step.insert(step.end(), pending.begin(), pending.end());
    object.init_expr = init;
    const bool init_ok = init.valid() && !types_.is_error(unit_.expr(init).type) &&
                         !types_.is_void(type);
    if (init_ok) {
      current_ = &unit_.function(entry_id);
      const bool moving = move_exprs_.contains(init.value());
      const bool from_lvalue = is_place_value(init);
      if (types_.is_union(type) && from_lvalue && union_has_lifecycle_members(type)) {
        error(object_span, DiagId::SemaUnsupported,
              "a union with hook-bearing members cannot be initialized from another value");
      } else {
        if ((types_.is_struct(type) || types_.is_variant(type) ||
             types_.kind(type) == TypeKind::Array ||
             (types_.is_union(type) && !union_has_lifecycle_members(type))) &&
            from_lvalue && !moving) {
          std::unordered_set<std::uint32_t> copy_seen;
          if (!type_copyable(type, copy_seen)) {
            error(object_span, DiagId::SemaUnsupported,
                  "cannot copy a value of a move-only type");
          } else {
            check_large_array_copy(type, object_span);
          }
        }
        bool handled = false;
        if ((types_.is_struct(type) || types_.is_variant(type) ||
             types_.kind(type) == TypeKind::Array) &&
            from_lvalue && unit_.expr(init).type == type) {
          if (const auto hook = hook_for(type, moving, false)) {
            current_ = &unit_.function(entry_id);
            step.push_back(unit_.add_stmt(object_span, hir::HirZeroPlace{place, type}));
            const HirExprId slot = unit_.add_expr(
                types_.pointer_to(type), object_span, hir::HirAddressOf{place});
            const HirExprId argument = ref_argument(init, *hook, object_span);
            const HirExprId call = unit_.add_expr(
                types_.void_type(), object_span, hir::HirCall{*hook, {slot, argument}});
            note_call_arguments(*hook, 0, {slot, argument}, object_span);
            step.push_back(
                unit_.add_stmt(object_span, hir::HirExprStmt{call}));
            handled = true;
          }
        }
        if (!handled) {
          current_ = &unit_.function(entry_id);
          if (moving &&
              (types_.is_struct(type) || types_.is_variant(type) ||
               types_.is_union(type) || types_.kind(type) == TypeKind::Array)) {
            if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(init).data)) {
              const hir::HirPlace moved_place = read->place;
              unit_.expr(init).data = hir::HirMove{moved_place};
            }
          }
          step.push_back(unit_.add_stmt(
              object_span, hir::HirInitPlace{place, type, init}));
        }
      }
    }
    object.init_body = unit_.add_stmt(
        object_span, hir::HirStmtGroup{std::move(step)});
    body_stmts.push_back(object.init_body);
  }

  const bool exceptions_enabled =
      comptime_build_ == nullptr ||
      comptime_build_->exception_mode != ExceptionMode::None;
  HirStmtId inner = unit_.add_stmt(span, hir::HirBlock{std::move(body_stmts)});
  if (exceptions_enabled && span.valid()) {
    const FuncId report_fn = ensure_extern_helper(
        "__muc_report_unit_init_exception", types_.void_type(), {}, span);
    const FuncId exit_fn = ensure_extern_helper(
        "exit", types_.void_type(), {types_.int_type()}, span);
    current_ = &unit_.function(entry_id);
    std::vector<hir::HirCatch> catches;
    const auto make_catch = [&](TypeId catch_type) {
      current_ = &unit_.function(entry_id);
      const LocalId binding = add_local(
          interner_.intern("$unit_exc" + std::to_string(match_counter_++)),
          types_.dynamic_interface_type(catch_type), false, false, span, false);
      const LocalId exception_value = add_local(
          interner_.intern("$unit_exc_value" + std::to_string(match_counter_++)),
          types_.pointer_to(types_.byte_type()), false, false, span, false);
      const LocalId exception_tag = add_local(
          interner_.intern("$unit_exc_tag" + std::to_string(match_counter_++)),
          types_.ulong_type(), false, false, span, false);
      const HirExprId report = unit_.add_expr(
          types_.void_type(), span, hir::HirCall{report_fn, {}});
      const HirExprId code = unit_.add_expr(types_.int_type(), span, hir::HirIntLiteral{1});
      const HirExprId terminate = unit_.add_expr(
          types_.void_type(), span, hir::HirCall{exit_fn, {code}});
      hir::HirBlock body;
      // Report while the caught binding still keeps the payload alive, then release the
      // caught exception reference before exiting: the boundary handler does not return,
      // so the normal catch-scope release would never run.
      body.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{report}));
      body.stmts.push_back(unit_.add_stmt(
          span, hir::HirRelease{hir::HirPlace{binding, {}}}));
      body.stmts.push_back(unit_.add_stmt(span, hir::HirExprStmt{terminate}));
      return hir::HirCatch{catch_type, binding,
                           unit_.add_stmt(span, std::move(body)), true,
                           exception_value, exception_tag};
    };
    catches.push_back(make_catch(types_.exception_interface_type()));
    hir::HirTry try_stmt;
    try_stmt.body = inner;
    try_stmt.catches = std::move(catches);
    const HirStmtId try_id = unit_.add_stmt(span, std::move(try_stmt));
    hir::HirBlock outer;
    outer.stmts.push_back(try_id);
    inner = unit_.add_stmt(span, std::move(outer));
  }
  current_ = &unit_.function(entry_id);
  current_->body = inner;
  current_ = nullptr;
  current_func_id_ = FuncId{};
  current_method_owner_ = TypeId{};
  current_this_ = LocalId{};
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  current_receiver_by_value_ = false;
  current_instance_notes_.clear();
  unsafe_depth_ = 0;
  catch_depth_ = 0;
  exhaustive_try_depth_ = 0;
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
}

void HirBuilder::build_unit_cleanup_body(const BodyEntry& entry) {
  const auto before = [](const UnitObject& left, const UnitObject& right) {
    if (left.order != right.order) return left.order < right.order;
    return left.span < right.span;
  };
  const FuncId entry_id = entry.id;
  const std::uint32_t unit = entry.unit;
  std::vector<std::size_t> indices;
  for (std::size_t i = 0; i < unit_objects_.size(); ++i) {
    if (unit_objects_[i].unit == unit) indices.push_back(i);
  }
  std::sort(indices.begin(), indices.end(), [&](std::size_t left, std::size_t right) {
    return before(unit_objects_[left], unit_objects_[right]);
  });
  const Span span = indices.empty() ? Span{} : unit_objects_[indices.front()].span;

  const auto saved_bindings = type_bindings_;
  const auto saved_values = value_bindings_;
  current_func_id_ = entry_id;
  current_ = &unit_.function(entry_id);
  current_unit_ = unit;
  current_receiver_by_value_ = false;
  current_instance_notes_.clear();
  current_method_owner_ = TypeId{};
  current_this_ = LocalId{};
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  current_is_lambda_ = false;
  lock_depth_ = 0;
  origins_.clear();
  moved_places_.clear();
  active_local_borrows_.clear();
  local_ref_roots_.clear();
  resolve_place_depth_ = 0;
  initialized_locals_.clear();
  flow_terminated_ = false;
  local_control_depth_.clear();
  control_depth_ = 0;
  move_barrier_depth_ = 0;
  scope_.clear();
  scope_declared_.clear();
  scope_marks_.clear();
  pending_stmts_.clear();
  type_bindings_.clear();
  value_bindings_.clear();
  unsafe_depth_ = 0;
  catch_depth_ = 0;
  exhaustive_try_depth_ = 0;

  std::vector<HirStmtId> body_stmts;
  for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
    const UnitObject& object = unit_objects_[*it];
    const TypeId base = types_.unqualified(object.type);
    std::unordered_set<std::uint32_t> seen;
    if (!types_.needs_lifecycle(base) && !type_has_user_destructor(base, seen)) continue;
    current_ = &unit_.function(entry_id);
    const TypeId pointer_type = types_.pointer_to(object.type);
    const LocalId destination = add_local(
        interner_.intern("$unitcleanup" + std::to_string(match_counter_++)), pointer_type,
        false, false, object.span, false);
    const HirExprId address = unit_.add_expr(
        pointer_type, object.span, hir::HirGlobalAddress{object.symbol, object.type});
    body_stmts.push_back(unit_.add_stmt(
        object.span, hir::HirLocalDecl{destination, address}));
    hir::HirProjection deref;
    deref.kind = hir::HirProjection::Kind::Deref;
    body_stmts.push_back(unit_.add_stmt(
        object.span, hir::HirRelease{hir::HirPlace{destination, {deref}}}));
  }
  hir::HirBlock body;
  body.stmts = std::move(body_stmts);
  const HirStmtId body_id = unit_.add_stmt(span, std::move(body));
  current_ = &unit_.function(entry_id);
  current_->body = body_id;
  current_ = nullptr;
  current_func_id_ = FuncId{};
  current_method_owner_ = TypeId{};
  current_this_ = LocalId{};
  current_method_is_const_ = false;
  current_method_is_static_ = false;
  current_receiver_by_value_ = false;
  current_instance_notes_.clear();
  unsafe_depth_ = 0;
  catch_depth_ = 0;
  exhaustive_try_depth_ = 0;
  type_bindings_ = saved_bindings;
  value_bindings_ = saved_values;
}

void HirBuilder::validate_unit_init() {
  const auto before = [](const UnitObject& left, const UnitObject& right) {
    if (left.order != right.order) return left.order < right.order;
    return left.span < right.span;
  };
  for (const UnitObject& object : unit_objects_) {
    if (!object.init_expr.valid() || !object.init_body.valid()) continue;
    InitScanner scanner(unit_, parallel_exprs_, parallel_stmts_);
    scanner.scan_stmt(object.init_body);
    std::unordered_set<std::uint32_t> visited_functions;
    std::size_t globals_seen = 0;
    std::size_t calls_seen = 0;
    while (true) {
      const bool before_globals = globals_seen < scanner.globals.size();
      const bool before_calls = calls_seen < scanner.calls.size();
      // A function-valued unit object forwards an indirect call into the function stored
      // in its initializer: follow that initializer's function reference.
      for (; globals_seen < scanner.globals.size(); ++globals_seen) {
        const auto found = unit_object_index_.find(scanner.globals[globals_seen]);
        if (found == unit_object_index_.end()) continue;
        const UnitObject& target = unit_objects_[found->second];
        if (&target == &object || !target.init_expr.valid()) continue;
        const hir::HirExpr& init = unit_.expr(target.init_expr);
        if (const auto* fn = std::get_if<hir::HirFunctionValue>(&init.data)) {
          if (fn->function.valid()) scanner.calls.push_back(fn->function);
        } else if (const auto* delegate =
                       std::get_if<hir::HirMakeCapturingDelegate>(&init.data)) {
          if (delegate->function.valid()) scanner.calls.push_back(delegate->function);
          for (HirExprId capture : delegate->captures) scanner.scan_expr(capture);
        } else if (const auto* delegate =
                       std::get_if<hir::HirMakeDelegate>(&init.data)) {
          if (delegate->source.valid()) scanner.calls.push_back(delegate->source);
          scanner.scan_expr(delegate->value);
        }
      }
      for (; calls_seen < scanner.calls.size(); ++calls_seen) {
        const FuncId callee = scanner.calls[calls_seen];
        if (!callee.valid() || callee.value() >= unit_.function_count()) continue;
        if (!visited_functions.insert(callee.value()).second) continue;
        const hir::HirFunction& function = unit_.function(callee);
        if (function.body.valid()) scanner.scan_stmt(function.body);
      }
      if (!before_globals && !before_calls &&
          globals_seen >= scanner.globals.size() &&
          calls_seen >= scanner.calls.size()) {
        break;
      }
    }
    bool reported_dependency = false;
    for (InternedString symbol : scanner.globals) {
      const auto found = unit_object_index_.find(symbol);
      if (found == unit_object_index_.end()) continue;
      const UnitObject& target = unit_objects_[found->second];
      if (target.unit != object.unit) continue;
      if (before(object, target)) {
        error(object.span, DiagId::UnitInitForwardDependency,
              "initializer of '" + std::string(interner_.view(object.name)) +
                  "' depends on '" + std::string(interner_.view(target.name)) +
                  "', which is declared later in the same unit");
        reported_dependency = true;
        break;
      }
    }
    (void)reported_dependency;
    if (scanner.parallel) {
      error(object.span, DiagId::UnitInitParallel,
            "unit initializer for '" + std::string(interner_.view(object.name)) +
                "' reaches task or 'para' creation");
    }
  }
}

}  // namespace muc
