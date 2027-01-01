// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      collect_function_references implementation
// not:       see hir/hir_references.hpp
// pass:      sema → hir
// concept:   function references

#include "hir/hir_references.hpp"

#include <type_traits>
#include <variant>

namespace muc {
namespace {

class Collector {
 public:
  Collector(const hir::HirUnit& unit, std::unordered_set<std::uint32_t>& out)
      : unit_(unit), out_(out) {}

  void scan(const hir::HirFunction& function) {
    if (function.body.valid()) scan_stmt(function.body);
  }

 private:
  void note(FuncId id) {
    if (id.valid()) out_.insert(id.value());
  }

  void scan_place(const hir::HirPlace& place) {
    for (const hir::HirProjection& projection : place.projections) {
      scan_expr(projection.index);
    }
  }

  // Visited ids keep shared nodes (`HirAddressOfRead` repeats its place subtree) from being
  // walked twice; HIR is acyclic, so this is only a work bound.
  void scan_expr(HirExprId id) {
    if (!id.valid() || !visited_.insert(id.value()).second) return;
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
                        std::is_same_v<T, hir::HirCStringLiteral> ||
                        std::is_same_v<T, hir::HirExternRead> ||
                        std::is_same_v<T, hir::HirGlobalAddress> ||
                        std::is_same_v<T, hir::HirZero>) {
            // No child expressions and no function references.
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
          } else if constexpr (std::is_same_v<T, hir::HirAtomic>) {
            if (data.address.valid()) scan_expr(data.address);
            if (data.value.valid()) scan_expr(data.value);
            if (data.has_expected) scan_place(data.expected);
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
            note(data.ctor);
            for (HirExprId argument : data.args) scan_expr(argument);
          } else if constexpr (std::is_same_v<T, hir::HirStringLiteral>) {
            note(data.factory);
          } else if constexpr (std::is_same_v<T, hir::HirFunctionValue>) {
            note(data.function);
          } else if constexpr (std::is_same_v<T, hir::HirMakeDynamic>) {
            scan_expr(data.value);
            for (FuncId method : data.methods) note(method);
          } else if constexpr (std::is_same_v<T, hir::HirMakeCapturingDelegate>) {
            note(data.function);
            for (HirExprId capture : data.captures) scan_expr(capture);
          } else if constexpr (std::is_same_v<T, hir::HirNewArray>) {
            note(data.leaf_ctor);
            scan_expr(data.length);
          } else if constexpr (std::is_same_v<T, hir::HirMakeDelegate>) {
            scan_expr(data.value);
            note(data.source);
          } else if constexpr (std::is_same_v<T, hir::HirDelegateEquals>) {
            scan_expr(data.left);
            scan_expr(data.right);
          } else if constexpr (std::is_same_v<T, hir::HirIndirectCall>) {
            scan_expr(data.callee);
            for (HirExprId argument : data.args) scan_expr(argument);
          } else if constexpr (std::is_same_v<T, hir::HirExternStore>) {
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
            note(data.callee);
            for (HirExprId argument : data.args) scan_expr(argument);
          } else {
            static_assert(sizeof(T) == 0, "unhandled HIR expression in reference collection");
          }
        },
        expr.data);
  }

  void scan_stmt(HirStmtId id) {
    if (!id.valid()) return;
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
          } else if constexpr (std::is_same_v<T, hir::HirUnsafeBlock>) {
            scan_stmt(data.body);
          } else if constexpr (std::is_same_v<T, hir::HirLock>) {
            scan_stmt(data.body);
          } else if constexpr (std::is_same_v<T, hir::HirThrow>) {
            scan_expr(data.value);
          } else if constexpr (std::is_same_v<T, hir::HirTry>) {
            scan_stmt(data.body);
            for (const hir::HirCatch& handler : data.catches) scan_stmt(handler.body);
          } else if constexpr (std::is_same_v<T, hir::HirExternStore>) {
            scan_expr(data.value);
          } else if constexpr (std::is_same_v<T, hir::HirPara>) {
            for (HirStmtId section : data.sections) scan_stmt(section);
          } else if constexpr (std::is_same_v<T, hir::HirTaskSpawn> ||
                               std::is_same_v<T, hir::HirThreadSpawn> ||
                               std::is_same_v<T, hir::HirTaskJoin> ||
                               std::is_same_v<T, hir::HirTaskBoundaryCapture> ||
                               std::is_same_v<T, hir::HirTaskListCreate> ||
                               std::is_same_v<T, hir::HirTaskListSpawn> ||
                               std::is_same_v<T, hir::HirTaskListJoin>) {
            // Locals only; the delegate initializer is scanned where it is built.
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
            static_assert(sizeof(T) == 0, "unhandled HIR statement in reference collection");
          }
        },
        statement.data);
  }

  const hir::HirUnit& unit_;
  std::unordered_set<std::uint32_t>& out_;
  std::unordered_set<std::uint32_t> visited_;
};

}  // namespace

void collect_function_references(const hir::HirUnit& unit, const hir::HirFunction& function,
                                 std::unordered_set<std::uint32_t>& out) {
  Collector(unit, out).scan(function);
}

}  // namespace muc
