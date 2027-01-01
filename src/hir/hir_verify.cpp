// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the HIR verifier
// not:       see hir/hir_verify.hpp
// pass:      hir
// concept:   HIR verification

#include "hir/hir_verify.hpp"

#include <cstdint>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace muc {
namespace {

class Verifier {
 public:
  Verifier(const hir::HirUnit& unit, const TypeTable& types)
      : unit_(unit),
        types_(types),
        expr_seen_(unit.expr_count(), false),
        stmt_seen_(unit.stmt_count(), false) {}

  std::optional<std::string> run() {
    for (std::size_t i = 0; i < unit_.function_count(); ++i) {
      const hir::HirFunction& function = unit_.function(FuncId{static_cast<std::uint32_t>(i)});
      if (types_.contains_infer(function.return_type)) {
        return "inference variable leaked into function return type";
      }
      for (const hir::HirLocal& local : function.locals) {
        if (types_.contains_infer(local.type)) {
          return "inference variable leaked into local type";
        }
      }
    }
    for (std::size_t i = 0; i < unit_.expr_count(); ++i) {
      if (types_.contains_infer(unit_.expr(HirExprId{static_cast<std::uint32_t>(i)}).type)) {
        return "inference variable leaked into expression type";
      }
    }
    for (std::size_t i = 0; i < unit_.function_count(); ++i) {
      verify_function(unit_.function(FuncId{static_cast<std::uint32_t>(i)}));
      if (!error_.empty()) {
        return error_ + " (function " + std::to_string(i) + ")";
      }
    }
    for (std::size_t i = 0; i < expr_seen_.size(); ++i) {
      if (!expr_seen_[i]) {
        const hir::HirExpr& orphan =
            unit_.expr(HirExprId{static_cast<std::uint32_t>(i)});
        return "orphan expression " + std::to_string(i) + " offset " +
               std::to_string(orphan.span.begin) + " variant " +
               std::to_string(orphan.data.index());
      }
    }
    for (std::size_t i = 0; i < stmt_seen_.size(); ++i) {
      if (!stmt_seen_[i]) return "orphan statement " + std::to_string(i);
    }
    return std::nullopt;
  }

 private:
  bool fail(std::string message) {
    if (error_.empty()) error_ = std::move(message);
    return false;
  }

  bool check_type(TypeId id, const char* where) {
    if (!types_.valid(id)) return fail(std::string(where) + ": invalid TypeId");
    return true;
  }

  bool check_span(Span span, const char* where) {
    if (!span.valid()) return fail(std::string(where) + ": missing source span");
    return true;
  }

  bool register_id(HirId id, const char* where) {
    if (!id.valid()) return fail(std::string(where) + ": invalid HirId");
    if (!ids_.insert(id.value()).second) return fail(std::string(where) + ": duplicate HirId");
    return true;
  }

  void verify_function(const hir::HirFunction& function) {
    if (!register_id(function.id, "function")) return;
    if (!check_type(function.return_type, "function return type")) return;

    for (std::size_t i = 0; i < function.locals.size(); ++i) {
      const hir::HirLocal& local = function.locals[i];
      if (!types_.valid(local.type)) {
        fail("local " + std::to_string(i) + ": invalid TypeId");
        return;
      }
      if (types_.is_void(local.type)) {
        fail("local " + std::to_string(i) + ": void type");
        return;
      }
      if (!check_span(local.span, "local")) return;
    }

    std::unordered_set<std::uint32_t> seen_params;
    for (LocalId param : function.params) {
      if (!param.valid() || param.value() >= function.locals.size()) {
        fail("function parameter: LocalId out of range");
        return;
      }
      if (!function.locals[param.value()].is_param) {
        fail("function parameter: local is not marked as a parameter");
        return;
      }
      if (!seen_params.insert(param.value()).second) {
        fail("function parameter: duplicate parameter");
        return;
      }
    }

    if (function.body.valid()) verify_stmt(function, function.body);
  }

  void verify_stmt(const hir::HirFunction& function, HirStmtId id) {
    if (!id.valid() || id.value() >= unit_.stmt_count()) {
      fail("statement id out of range");
      return;
    }
    if (stmt_seen_[id.value()]) {
      fail("statement " + std::to_string(id.value()) + ": referenced twice");
      return;
    }
    stmt_seen_[id.value()] = true;
    const hir::HirStmt& statement = unit_.stmt(id);
    if (!register_id(statement.id, "statement")) return;
    if (!check_span(statement.span, "statement")) return;

    if (const auto* block = std::get_if<hir::HirBlock>(&statement.data)) {
      for (HirStmtId child : block->stmts) {
        verify_stmt(function, child);
        if (!error_.empty()) return;
      }
      return;
    }
    if (const auto* group = std::get_if<hir::HirStmtGroup>(&statement.data)) {
      for (HirStmtId child : group->stmts) {
        verify_stmt(function, child);
        if (!error_.empty()) return;
      }
      return;
    }
    if (const auto* check = std::get_if<hir::HirTagCheck>(&statement.data)) {
      const std::optional<TypeId> type =
          verify_place(function, check->variant, "tag check");
      if (!type.has_value()) return;
      if (!types_.is_variant(*type)) {
        fail("tag check: scrutinee is not a variant");
        return;
      }
      if (check->alternative >= types_.info(*type).alternatives.size()) {
        fail("tag check: alternative index out of range");
        return;
      }
      return;
    }
    if (const auto* acquire = std::get_if<hir::HirBorrowAcquire>(&statement.data)) {
      if (!acquire->destination.valid() ||
          acquire->destination.value() >= function.locals.size()) {
        fail("borrow acquire: destination local out of range");
        return;
      }
      const auto source_type = verify_place(function, acquire->source, "borrow acquire");
      if (!source_type.has_value()) return;
      const TypeId destination_type = function.locals[acquire->destination.value()].type;
      if (destination_type != *source_type ||
          (!types_.is_class(*source_type) && !types_.is_dynamic_array(*source_type))) {
        fail("borrow acquire: destination must preserve a class or dynamic-array handle type");
        return;
      }
      return;
    }
    if (const auto* ret = std::get_if<hir::HirReturn>(&statement.data)) {
      const bool returns_void = types_.is_void(function.return_type);
      if (returns_void) {
        if (ret->value.valid()) {
          fail("return: void function returns a value");
        }
        return;
      }
      if (!ret->value.valid()) {
        fail("return: non-void function has no value");
        return;
      }
      verify_expr(function, ret->value);
      if (!error_.empty()) return;
      const TypeId value = unit_.expr(ret->value).type;
      if (!types_.implicitly_convertible(value, function.return_type)) {
        fail("return: value type does not match the return type");
      }
      return;
    }
    if (const auto* expr_stmt = std::get_if<hir::HirExprStmt>(&statement.data)) {
      verify_expr(function, expr_stmt->expr);
      return;
    }
    if (const auto* decl = std::get_if<hir::HirLocalDecl>(&statement.data)) {
      if (!decl->local.valid() || decl->local.value() >= function.locals.size()) {
        fail("local declaration: LocalId out of range");
        return;
      }
      if (function.locals[decl->local.value()].is_param) {
        fail("local declaration: refers to a parameter");
        return;
      }
      if (!decl->init.valid()) {
        fail("local declaration: missing initializer");
        return;
      }
      verify_expr(function, decl->init);
      if (!error_.empty()) return;
      const TypeId init = unit_.expr(decl->init).type;
      if (!types_.implicitly_convertible(init, function.locals[decl->local.value()].type)) {
        fail("local declaration: initializer type does not match");
      }
      return;
    }
    if (const auto* assign = std::get_if<hir::HirAssign>(&statement.data)) {
      const std::optional<TypeId> target = verify_place(function, assign->place, "assignment");
      if (!target) return;
      const hir::HirLocal& target_local = function.locals[assign->place.local.value()];
      // Ref bindings hold a pointer; const-ref enforcement happens in the builder so the
      // compiler's own per-iteration pointer initialization stays legal.
      if (target_local.is_const && !target_local.is_ref) {
        fail("assignment: local is const");
        return;
      }
      if (!assign->value.valid()) {
        fail("assignment: missing value");
        return;
      }
      verify_expr(function, assign->value);
      if (!error_.empty()) return;
      if (!types_.implicitly_convertible(unit_.expr(assign->value).type, *target)) {
        fail("assignment: value type does not match the place");
      }
      return;
    }
    if (const auto* weak_bind = std::get_if<hir::HirWeakBind>(&statement.data)) {
      if (!weak_bind->local.valid() || weak_bind->local.value() >= function.locals.size()) {
        fail("weak-bind: invalid destination local");
        return;
      }
      if (!weak_bind->value.valid()) {
        fail("weak-bind: missing value");
        return;
      }
      verify_expr(function, weak_bind->value);
      if (!error_.empty()) return;
      const TypeId target = function.locals[weak_bind->local.value()].type;
      const TypeId source = unit_.expr(weak_bind->value).type;
      if (!types_.is_class(target) || !types_.is_class(source) || target != source) {
        fail("weak-bind: expected matching class handle types");
      }
      return;
    }
    if (const auto* if_statement = std::get_if<hir::HirIf>(&statement.data)) {
      verify_expr(function, if_statement->condition);
      if (!error_.empty()) return;
      if (!types_.is_bool(unit_.expr(if_statement->condition).type)) {
        fail("if: condition is not bool");
        return;
      }
      verify_stmt(function, if_statement->then_branch);
      if (!error_.empty()) return;
      if (if_statement->else_branch.valid()) {
        verify_stmt(function, if_statement->else_branch);
      }
      return;
    }
    if (const auto* while_statement = std::get_if<hir::HirWhile>(&statement.data)) {
      verify_expr(function, while_statement->condition);
      if (!error_.empty()) return;
      if (!types_.is_bool(unit_.expr(while_statement->condition).type)) {
        fail("while: condition is not bool");
        return;
      }
      verify_stmt(function, while_statement->body);
      return;
    }
    if (const auto* for_statement = std::get_if<hir::HirFor>(&statement.data)) {
      if (for_statement->init.valid()) {
        verify_stmt(function, for_statement->init);
        if (!error_.empty()) return;
      }
      if (for_statement->condition.valid()) {
        verify_expr(function, for_statement->condition);
        if (!error_.empty()) return;
        if (!types_.is_bool(unit_.expr(for_statement->condition).type)) {
          fail("for: condition is not bool");
          return;
        }
      }
      if (for_statement->step.valid()) {
        verify_stmt(function, for_statement->step);
        if (!error_.empty()) return;
      }
      verify_stmt(function, for_statement->body);
      return;
    }
    if (std::holds_alternative<hir::HirBreak>(statement.data) ||
        std::holds_alternative<hir::HirContinue>(statement.data)) {
      return;
    }
    if (const auto* unsafe_block = std::get_if<hir::HirUnsafeBlock>(&statement.data)) {
      verify_stmt(function, unsafe_block->body);
      return;
    }
    if (const auto* lock = std::get_if<hir::HirLock>(&statement.data)) {
      if (!lock->guard.valid() || lock->guard.value() >= function.locals.size()) {
        fail("lock: guard local out of range");
        return;
      }
      if (!types_.is_pointer(function.locals[lock->guard.value()].type)) {
        fail("lock: guard local is not a pointer");
        return;
      }
      if (!lock->object.valid() || lock->object.value() >= function.locals.size() ||
          !types_.is_shared_class(function.locals[lock->object.value()].type)) {
        fail("lock: receiver is not a shared class");
        return;
      }
      verify_stmt(function, lock->body);
      return;
    }
    if (std::holds_alternative<hir::HirUnreachable>(statement.data)) return;
    if (const auto* store = std::get_if<hir::HirExternStore>(&statement.data)) {
      if (!check_type(store->type, "extern store type")) return;
      verify_expr(function, store->value);
      if (!error_.empty()) return;
      if (!types_.implicitly_convertible(unit_.expr(store->value).type, store->type)) {
        fail("extern store: value type mismatch");
      }
      return;
    }
    if (const auto* thrown = std::get_if<hir::HirThrow>(&statement.data)) {
      if (thrown->rethrow) {
        if (thrown->value_binding.valid() != thrown->tag_binding.valid()) {
          fail("rethrow: value and tag bindings must be supplied together");
          return;
        }
        if (thrown->value_binding.valid()) {
          if (thrown->value_binding.value() >= function.locals.size() ||
              thrown->tag_binding.value() >= function.locals.size()) {
            fail("rethrow: binding local out of range");
            return;
          }
          const TypeId value_type = function.locals[thrown->value_binding.value()].type;
          const TypeId tag_type = function.locals[thrown->tag_binding.value()].type;
          if (!types_.is_pointer(value_type) || tag_type != types_.ulong_type()) {
            fail("rethrow: expected raw pointer and ulong tag bindings");
            return;
          }
        }
        return;
      }
      verify_expr(function, thrown->value);
      if (!error_.empty()) return;
      if (!types_.is_class(unit_.expr(thrown->value).type) &&
          !types_.is_dynamic_interface(unit_.expr(thrown->value).type)) {
        fail("throw: value is not a class handle");
      }
      return;
    }
    if (const auto* para = std::get_if<hir::HirPara>(&statement.data)) {
      for (HirStmtId section : para->sections) {
        verify_stmt(function, section);
        if (!error_.empty()) return;
      }
      return;
    }
    if (const auto* spawn = std::get_if<hir::HirTaskSpawn>(&statement.data)) {
      if (!spawn->delegate.valid() || spawn->delegate.value() >= function.locals.size() ||
          !spawn->handle.valid() || spawn->handle.value() >= function.locals.size() ||
          !spawn->stack_bytes.valid() || spawn->stack_bytes.value() >= function.locals.size()) {
        fail("task spawn: local out of range");
      }
      return;
    }
    if (const auto* spawn = std::get_if<hir::HirThreadSpawn>(&statement.data)) {
      if (!spawn->delegate.valid() || spawn->delegate.value() >= function.locals.size() ||
          !spawn->handle.valid() || spawn->handle.value() >= function.locals.size()) {
        fail("thread spawn: local out of range");
      }
      return;
    }
    if (const auto* join = std::get_if<hir::HirTaskJoin>(&statement.data)) {
      if (!join->handle.valid() || join->handle.value() >= function.locals.size()) {
        fail("task join: handle local out of range");
      }
      return;
    }
    if (const auto* capture = std::get_if<hir::HirTaskBoundaryCapture>(&statement.data)) {
      if (!capture->binding.valid() || capture->binding.value() >= function.locals.size()) {
        fail("task boundary capture: binding local out of range");
      }
      return;
    }
    if (const auto* create = std::get_if<hir::HirTaskListCreate>(&statement.data)) {
      if (!create->list.valid() || create->list.value() >= function.locals.size()) {
        fail("task list create: local out of range");
      }
      return;
    }
    if (const auto* spawn = std::get_if<hir::HirTaskListSpawn>(&statement.data)) {
      if (!spawn->list.valid() || spawn->list.value() >= function.locals.size() ||
          !spawn->delegate.valid() || spawn->delegate.value() >= function.locals.size() ||
          (spawn->result.valid() && spawn->result.value() >= function.locals.size())) {
        fail("task list spawn: local out of range");
      }
      return;
    }
    if (const auto* join = std::get_if<hir::HirTaskListJoin>(&statement.data)) {
      if (!join->list.valid() || join->list.value() >= function.locals.size()) {
        fail("task list join: local out of range");
      }
      return;
    }
    if (const auto* try_stmt = std::get_if<hir::HirTry>(&statement.data)) {
      verify_stmt(function, try_stmt->body);
      if (!error_.empty()) return;
      for (const hir::HirCatch& clause : try_stmt->catches) {
        if (!types_.valid(clause.type) ||
            (!types_.is_class(clause.type) && !types_.is_interface(clause.type))) {
          fail("try: catch type is not a valid class or interface");
          return;
        }
        if (!clause.binding.valid() ||
            clause.binding.value() >= function.locals.size()) {
          fail("try: catch binding out of range");
          return;
        }
        const TypeId expected_binding =
            clause.dynamic_binding ? types_.dynamic_interface_type(clause.type)
                                   : clause.type;
        if (function.locals[clause.binding.value()].type != expected_binding) {
          fail("try: catch binding type mismatch");
        }
        verify_stmt(function, clause.body);
        if (!error_.empty()) return;
      }
      return;
    }
    if (const auto* release = std::get_if<hir::HirRelease>(&statement.data)) {
      if (!verify_place(function, release->place, "release")) return;
      return;
    }
    if (const auto* zero = std::get_if<hir::HirZeroPlace>(&statement.data)) {
      if (!verify_place(function, zero->place, "zero-place")) return;
      return;
    }
    if (const auto* init = std::get_if<hir::HirInitPlace>(&statement.data)) {
      const std::optional<TypeId> target = verify_place(function, init->place, "init-place");
      if (!target.has_value()) return;
      if (!init->init.valid()) {
        fail("init-place: missing initializer");
        return;
      }
      verify_expr(function, init->init);
      if (!error_.empty()) return;
      if (!types_.implicitly_convertible(unit_.expr(init->init).type, init->type)) {
        fail("init-place: initializer type does not match the destination type");
        return;
      }
      if (types_.unqualified(*target) != types_.unqualified(init->type)) {
        fail("init-place: destination place type does not match");
      }
      return;
    }
    fail("statement: unknown node kind");
  }

  [[nodiscard]] std::optional<TypeId> verify_place(const hir::HirFunction& function,
                                                   const hir::HirPlace& place,
                                                   const char* where) {
    if (!place.local.valid() || place.local.value() >= function.locals.size()) {
      fail(std::string(where) + ": local out of range");
      return std::nullopt;
    }
    TypeId type = function.locals[place.local.value()].type;
    for (const hir::HirProjection& projection : place.projections) {
      if (projection.kind == hir::HirProjection::Kind::Index) {
        if (!types_.valid(type) ||
            (types_.kind(type) != TypeKind::Array &&
             !types_.is_dynamic_array(type) && !types_.is_elements(type))) {
          fail(std::string(where) + ": index projection on a non-array");
          return std::nullopt;
        }
        verify_expr(function, projection.index);
        if (!error_.empty()) return std::nullopt;
        if (unit_.expr(projection.index).type != types_.isize_type()) {
          fail(std::string(where) + ": index is not isize");
          return std::nullopt;
        }
        type = types_.info(type).element;
      } else if (projection.kind == hir::HirProjection::Kind::Deref ||
                 projection.kind == hir::HirProjection::Kind::PtrIndex) {
        if (types_.valid(type) && types_.is_class(type) &&
            projection.kind == hir::HirProjection::Kind::Deref) {
          continue;
        }
        if (!types_.valid(type) || !types_.is_pointer(type)) {
          fail(std::string(where) + ": deref projection on a non-pointer");
          return std::nullopt;
        }
        if (projection.kind == hir::HirProjection::Kind::PtrIndex) {
          verify_expr(function, projection.index);
          if (!error_.empty()) return std::nullopt;
          if (unit_.expr(projection.index).type != types_.isize_type()) {
            fail(std::string(where) + ": index is not isize");
            return std::nullopt;
          }
        }
        type = types_.info(type).element;
      } else if (projection.kind == hir::HirProjection::Kind::VariantTag) {
        if (!types_.valid(type) || types_.kind(type) != TypeKind::Variant) {
          fail(std::string(where) + ": variant tag projection on a non-variant");
          return std::nullopt;
        }
        type = types_.int_type();
      } else if (projection.kind == hir::HirProjection::Kind::VariantPayload) {
        if (!types_.valid(type) || types_.kind(type) != TypeKind::Variant) {
          fail(std::string(where) + ": variant payload projection on a non-variant");
          return std::nullopt;
        }
        const TypeInfo& info = types_.info(type);
        if (projection.field >= info.alternatives.size() ||
            projection.payload_index >= info.alternatives[projection.field].payload.size()) {
          fail(std::string(where) + ": variant payload index out of range");
          return std::nullopt;
        }
        type = info.alternatives[projection.field].payload[projection.payload_index];
      } else {
        const bool is_aggregate =
            types_.valid(type) &&
            (types_.kind(type) == TypeKind::Struct ||
             types_.kind(type) == TypeKind::Union ||
             types_.kind(type) == TypeKind::Class);
        if (!is_aggregate) {
          fail(std::string(where) + ": field projection on a non-aggregate");
          return std::nullopt;
        }
        const TypeInfo& info = types_.info(type);
        if (projection.field >= info.fields.size()) {
          fail(std::string(where) + ": field index out of range");
          return std::nullopt;
        }
        type = info.fields[projection.field].type;
      }
    }
    return type;
  }

  void verify_expr(const hir::HirFunction& function, HirExprId id) {
    if (!id.valid() || id.value() >= unit_.expr_count()) {
      fail("expression id out of range");
      return;
    }
    if (expr_seen_[id.value()]) {
      fail("expression " + std::to_string(id.value()) + ": referenced twice (span " +
           std::to_string(unit_.expr(id).span.begin) + ")");
      return;
    }
    expr_seen_[id.value()] = true;
    const hir::HirExpr& expr = unit_.expr(id);
    if (!register_id(expr.id, "expression")) return;
    if (!check_span(expr.span, "expression")) return;
    if (!check_type(expr.type, "expression type")) return;

    const auto operand_type = [&](HirExprId operand) {
      verify_expr(function, operand);
      return unit_.expr(operand).type;
    };

    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, hir::HirError>) {
            if (!types_.is_error(expr.type)) fail("error expression: type is not <error>");
          } else if constexpr (std::is_same_v<T, hir::HirIntLiteral>) {
            if (!types_.is_integer(expr.type) && !types_.is_enum(expr.type) &&
                types_.kind(expr.type) != TypeKind::TypeInfo) {
              fail("int literal: type is not an integer or enum");
            }
          } else if constexpr (std::is_same_v<T, hir::HirFloatLiteral>) {
            if (!types_.is_float(expr.type)) fail("float literal: type is not a float");
          } else if constexpr (std::is_same_v<T, hir::HirCharLiteral>) {
            if (expr.type != types_.char_type()) fail("char literal: type is not char");
          } else if constexpr (std::is_same_v<T, hir::HirBoolLiteral>) {
            if (!types_.is_bool(expr.type)) fail("bool literal: type is not bool");
          } else if constexpr (std::is_same_v<T, hir::HirNullLiteral>) {
            if (!types_.is_null(expr.type) && !types_.is_pointer(expr.type) &&
                !types_.is_function_pointer(expr.type) &&
                !types_.is_delegate(expr.type) && !types_.is_class(expr.type) &&
                !types_.is_dynamic_array(expr.type) &&
                !types_.is_interface_value(expr.type) && !types_.is_weak(expr.type)) {
              fail("null literal: type is not null or a pointer");
            }
          } else if constexpr (std::is_same_v<T, hir::HirPlaceRead>) {
            const std::optional<TypeId> type = verify_place(function, data.place, "place read");
            if (!type) return;
            if (expr.type != *type) {
              fail("place read: type does not match the place (" +
                   std::string(types_.name(expr.type)) + " vs " +
                   std::string(types_.name(*type)) + ")");
            }
          } else if constexpr (std::is_same_v<T, hir::HirWeakUpgrade>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            const TypeId source = unit_.expr(data.value).type;
            if (!types_.is_weak(source) || expr.type != types_.info(source).element) {
              fail("weak upgrade: expected a weak value of the result type");
            }
          } else if constexpr (std::is_same_v<T, hir::HirWeakUpgradeOption>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            const TypeId source = unit_.expr(data.value).type;
            if (!types_.is_weak(source)) {
              fail("weak upgrade option: expected a weak value");
            }
            if (!types_.is_variant(expr.type) ||
                types_.info(expr.type).alternatives.size() != 2 ||
                types_.info(expr.type).alternatives[1].payload.size() != 1 ||
                types_.info(expr.type).alternatives[1].payload[0] !=
                    types_.info(source).element) {
              fail("weak upgrade option: result is not Option<element>");
            }
          } else if constexpr (std::is_same_v<T, hir::HirMove>) {
            const std::optional<TypeId> type = verify_place(function, data.place, "move");
            if (!type) return;
            if (expr.type != *type) fail("move: type does not match the place");
          } else if constexpr (std::is_same_v<T, hir::HirAddressOfRead>) {
            const std::optional<TypeId> place = verify_place(function, data.place, "ref arg");
            if (!place) return;
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            const TypeId value_type = unit_.expr(data.value).type;
            bool value_matches =
                value_type == *place || types_.const_compatible(value_type, *place);
            if (!value_matches && types_.valid(value_type)) {
              const TypeId base = types_.unqualified(value_type);
              if (types_.kind(base) == TypeKind::Array &&
                  types_.unqualified(types_.info(base).element) ==
                      types_.unqualified(*place)) {
                value_matches = true;
              }
            }
            if (!value_matches ||
                (expr.type != types_.pointer_to(*place) &&
                 !(types_.is_pointer(expr.type) &&
                   types_.unqualified(types_.info(expr.type).element) ==
                       types_.unqualified(*place)))) {
              fail("ref arg: expected a place read of the address type");
            }
          } else if constexpr (std::is_same_v<T, hir::HirStructLiteral>) {
            if (types_.kind(expr.type) != TypeKind::Struct) {
              fail("struct literal: type is not a struct");
              return;
            }
            const TypeInfo& info = types_.info(expr.type);
            if (data.fields.size() != info.fields.size()) {
              fail("struct literal: field count mismatch");
              return;
            }
            for (std::size_t i = 0; i < data.fields.size(); ++i) {
              verify_expr(function, data.fields[i]);
              if (!error_.empty()) return;
              if (!types_.implicitly_convertible(unit_.expr(data.fields[i]).type,
                                                 info.fields[i].type)) {
                fail("struct literal: field type mismatch");
                return;
              }
            }
          } else if constexpr (std::is_same_v<T, hir::HirConstruct>) {
            if (!data.ctor.valid() || data.ctor.value() >= unit_.function_count()) {
              fail("construct: constructor index out of range");
              return;
            }
            const hir::HirFunction& ctor = unit_.function(data.ctor);
            if (data.args.size() + 1 != ctor.params.size()) {
              fail("construct: argument count mismatch");
              return;
            }
            if (!types_.is_struct(expr.type) && !types_.is_class(expr.type)) {
              fail("construct: result is not a struct or class");
            }
            for (std::size_t i = 0; i < data.args.size(); ++i) {
              verify_expr(function, data.args[i]);
              if (!error_.empty()) return;
              const TypeId param = ctor.locals[ctor.params[i + 1].value()].type;
              if (!types_.implicitly_convertible(unit_.expr(data.args[i]).type, param)) {
                fail("construct: argument type mismatch");
                return;
              }
            }
          } else if constexpr (std::is_same_v<T, hir::HirDelegateEquals>) {
            verify_expr(function, data.left);
            if (!error_.empty()) return;
            verify_expr(function, data.right);
            if (!error_.empty()) return;
            if (!types_.is_delegate(unit_.expr(data.left).type) ||
                !types_.is_delegate(unit_.expr(data.right).type)) {
              fail("delegate equals: operands are not delegates");
            }
            if (!types_.is_bool(expr.type)) fail("delegate equals: result is not bool");
          } else if constexpr (std::is_same_v<T, hir::HirDelegateIsNull>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            if (!types_.is_delegate(unit_.expr(data.value).type)) {
              fail("delegate is-null: value is not delegate");
            }
            if (!types_.is_bool(expr.type)) fail("delegate is-null: result is not bool");
          } else if constexpr (std::is_same_v<T, hir::HirDynamicLength>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            if (!types_.is_dynamic_array(unit_.expr(data.value).type)) {
              fail("dynamic length: value is not a dynamic array");
            }
            if (expr.type != types_.isize_type()) {
              fail("dynamic length: result is not isize");
            }
            if (expr.type != types_.isize_type()) {
              fail("dynamic length: result is not isize");
            }
          } else if constexpr (std::is_same_v<T, hir::HirMakeCapturingDelegate>) {
            if (!data.function.valid() ||
                data.function.value() >= unit_.function_count()) {
              fail("capturing delegate: function out of range");
            }
            if (!types_.is_struct(data.env_type)) {
              fail("capturing delegate: env is not a struct");
            }
            const TypeInfo& env = types_.info(data.env_type);
            if (env.fields.size() != data.captures.size() + 2) {
              fail("capturing delegate: capture count mismatch");
            }
            for (std::size_t i = 0; i < data.captures.size(); ++i) {
              verify_expr(function, data.captures[i]);
              if (!error_.empty()) return;
              const TypeId capture_type = unit_.expr(data.captures[i]).type;
              const TypeId field_type = env.fields[i + 2].type;
              const bool weak_capture = types_.is_weak(field_type) &&
                                        types_.is_class(capture_type) &&
                                        types_.info(field_type).element == capture_type;
              if (capture_type != field_type && !weak_capture) {
                fail("capturing delegate: capture type mismatch");
              }
            }
            if (!types_.is_delegate(expr.type)) {
              fail("capturing delegate: result is not delegate");
            }
          } else if constexpr (std::is_same_v<T, hir::HirNewArray>) {
            verify_expr(function, data.length);
            if (!error_.empty()) return;
            if (unit_.expr(data.length).type != types_.isize_type()) {
              fail("new array: length is not isize");
            }
            if (!types_.valid(data.element) || !types_.valid(data.leaf) ||
                data.static_count == 0) {
              fail("new array: invalid element shape");
            }
            TypeId walk = data.element;
            while (types_.kind(walk) == TypeKind::Array) {
              walk = types_.info(walk).element;
            }
            if (walk != data.leaf) fail("new array: leaf type mismatch");
            if (!types_.is_dynamic_array(expr.type) ||
                types_.info(expr.type).element != data.element) {
              fail("new array: result type does not match the element");
            }
          } else if constexpr (std::is_same_v<T, hir::HirMakeDelegate>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            if (!types_.is_function_pointer(unit_.expr(data.value).type)) {
              fail("make-delegate: value is not a function pointer");
            }
            if (!types_.is_delegate(expr.type)) fail("make-delegate: result is not delegate");
          } else if constexpr (std::is_same_v<T, hir::HirFunctionValue>) {
            if (!data.function.valid() || data.function.value() >= unit_.function_count()) {
              fail("function value: function out of range");
            }
            if (!types_.is_function_pointer(expr.type)) {
              fail("function value: type is not a function pointer");
            }
          } else if constexpr (std::is_same_v<T, hir::HirIndirectCall>) {
            verify_expr(function, data.callee);
            if (!error_.empty()) return;
            if (!types_.is_function_pointer(unit_.expr(data.callee).type) &&
                !types_.is_delegate(unit_.expr(data.callee).type)) {
              fail("indirect call: callee is not callable");
            }
            for (HirExprId arg : data.args) {
              verify_expr(function, arg);
              if (!error_.empty()) return;
            }
          } else if constexpr (std::is_same_v<T, hir::HirGlobalAddress>) {
            if (!types_.is_pointer(expr.type) ||
                types_.info(expr.type).element != data.base_type) {
              fail("global address: type mismatch");
            }
          } else if constexpr (std::is_same_v<T, hir::HirExternRead>) {
            if (!types_.valid(expr.type)) fail("extern read: invalid type");
          } else if constexpr (std::is_same_v<T, hir::HirStringLiteral>) {
            if (!types_.is_struct(expr.type)) {
              fail("string literal: type is not a struct");
            }
          } else if constexpr (std::is_same_v<T, hir::HirCStringLiteral>) {
            if (!types_.is_pointer(expr.type) ||
                types_.unqualified(types_.info(expr.type).element) !=
                    types_.char_type() ||
                !types_.is_const(types_.info(expr.type).element)) {
              fail("C string literal: type is not const char*");
            }
          } else if constexpr (std::is_same_v<T, hir::HirQuestion>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            const TypeId source = unit_.expr(data.value).type;
            const TypeInfo& info = types_.info(source);
            if (info.kind != TypeKind::Variant || info.alternatives.size() != 2) {
              fail("question: value is not an Option or Result");
              return;
            }
            const std::size_t success_alt = data.is_option ? 1u : 0u;
            if (success_alt >= info.alternatives.size() ||
                info.alternatives[success_alt].payload.empty()) {
              fail("question: success alternative has no payload");
              return;
            }
            if (expr.type != info.alternatives[success_alt].payload[0]) {
              fail("question: result type is not the success payload");
            }
          } else if constexpr (std::is_same_v<T, hir::HirTypeInfoQuery>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            if (!types_.is_type_info(unit_.expr(data.value).type)) {
              fail("typeinfo query: receiver is not type_info");
              return;
            }
            TypeId expected_type = types_.isize_type();
            if (data.query == hir::TypeInfoQuery::Id) {
              expected_type = types_.ulong_type();
            } else if (data.query == hir::TypeInfoQuery::NamePtr) {
              expected_type = types_.pointer_to(types_.char_type());
            }
            if (expr.type != expected_type) fail("typeinfo query: result type mismatch");
          } else if constexpr (std::is_same_v<T, hir::HirDynamicTypeInfo>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            if (!types_.is_interface_value(unit_.expr(data.value).type)) {
              fail("dynamic typeinfo: receiver is not an interface value");
              return;
            }
            if (!types_.is_type_info(expr.type)) {
              fail("dynamic typeinfo: result is not type_info");
            }
          } else if constexpr (std::is_same_v<T, hir::HirDynamicUpcast>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            if (types_.kind(expr.type) != TypeKind::DynamicInterface &&
                types_.kind(expr.type) != TypeKind::Interface) {
              fail("dynamic upcast: result is not an interface value");
            }
          } else if constexpr (std::is_same_v<T, hir::HirDynamicIs>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            if (expr.type != types_.bool_type()) fail("dynamic is: result is not bool");
            if (!types_.is_class(data.concrete) &&
                !types_.is_interface(data.concrete)) {
              fail("dynamic is: target is not a class or interface");
            }
          } else if constexpr (std::is_same_v<T, hir::HirDynamicCast>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            const bool class_cast = expr.type == data.concrete;
            const bool interface_cast = types_.is_dynamic_interface(expr.type) &&
                                        types_.info(expr.type).element == data.concrete;
            if (!class_cast && !interface_cast) {
              fail("dynamic cast: result type mismatch");
            }
          } else if constexpr (std::is_same_v<T, hir::HirMakeDynamic>) {
            if (!types_.is_interface_value(expr.type)) {
              fail("make-dynamic: type is not an interface");
              return;
            }
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            for (FuncId method : data.methods) {
              if (!method.valid() || method.value() >= unit_.function_count()) {
                fail("make-dynamic: method out of range");
                return;
              }
            }
          } else if constexpr (std::is_same_v<T, hir::HirDynamicCall>) {
            if (types_.kind(expr.type) != TypeKind::DynamicInterface &&
                !types_.is_void(expr.type) && !types_.is_error(expr.type) &&
                !types_.is_integer(expr.type)) {
              // Return types are checked by HIR construction; accept any scalar/void here.
            }
            verify_expr(function, data.receiver);
            if (!error_.empty()) return;
            for (HirExprId arg : data.args) {
              verify_expr(function, arg);
              if (!error_.empty()) return;
            }
          } else if constexpr (std::is_same_v<T, hir::HirVariantConstruct>) {
            if (types_.kind(expr.type) != TypeKind::Variant) {
              fail("variant construct: type is not a variant");
              return;
            }
            const TypeInfo& info = types_.info(expr.type);
            if (data.alternative >= info.alternatives.size()) {
              fail("variant construct: alternative index out of range");
              return;
            }
            const VariantAlt& alt = info.alternatives[data.alternative];
            if (data.args.size() != alt.payload.size()) {
              fail("variant construct: payload count mismatch");
              return;
            }
            for (std::size_t i = 0; i < data.args.size(); ++i) {
              verify_expr(function, data.args[i]);
              if (!error_.empty()) return;
              if (!types_.implicitly_convertible(unit_.expr(data.args[i]).type, alt.payload[i])) {
                fail("variant construct: payload type mismatch");
                return;
              }
            }
          } else if constexpr (std::is_same_v<T, hir::HirUnionLiteral>) {
            if (types_.kind(expr.type) != TypeKind::Union) {
              fail("union literal: type is not a union");
              return;
            }
            const TypeInfo& info = types_.info(expr.type);
            if (info.fields.empty()) {
              fail("union literal: union has no members");
              return;
            }
            if (data.member >= info.fields.size()) {
              fail("union literal: member index out of range");
              return;
            }
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            if (!types_.implicitly_convertible(unit_.expr(data.value).type,
                                               info.fields[data.member].type)) {
              fail("union literal: member type mismatch");
            }
          } else if constexpr (std::is_same_v<T, hir::HirArrayData>) {
            verify_expr(function, data.value);
            if (!error_.empty()) return;
            if (!types_.is_dynamic_array(unit_.expr(data.value).type)) {
              fail("array data: operand is not a dynamic array");
            } else if (!types_.is_pointer(expr.type) ||
                       types_.unqualified(types_.info(expr.type).element) !=
                           types_.unqualified(
                               types_.info(unit_.expr(data.value).type).element)) {
              fail("array data: result is not a pointer to the element type");
            }
          } else if constexpr (std::is_same_v<T, hir::HirZero>) {
            if (!types_.valid(expr.type) || types_.is_void(expr.type)) {
              fail("zero: invalid type");
            }
          } else if constexpr (std::is_same_v<T, hir::HirArrayLiteral>) {
            if (types_.kind(expr.type) != TypeKind::Array) {
              fail("array literal: type is not an array");
              return;
            }
            const TypeInfo& array = types_.info(expr.type);
            if (data.elements.size() != array.length) {
              fail("array literal: element count mismatch");
              return;
            }
            for (HirExprId element : data.elements) {
              verify_expr(function, element);
              if (!error_.empty()) return;
              if (!types_.implicitly_convertible(unit_.expr(element).type, array.element)) {
                fail("array literal: element type mismatch");
                return;
              }
            }
          } else if constexpr (std::is_same_v<T, hir::HirAddressOf>) {
            const std::optional<TypeId> type = verify_place(function, data.place, "address-of");
            if (!type) return;
            if (expr.type != types_.pointer_to(*type) &&
                !(types_.is_pointer(expr.type) &&
                  types_.unqualified(types_.info(expr.type).element) ==
                      types_.unqualified(*type))) {
              fail("address-of: type mismatch");
            }
          } else if constexpr (std::is_same_v<T, hir::HirDeref>) {
            const TypeId pointer = operand_type(data.pointer);
            if (!error_.empty()) return;
            if (types_.is_error(pointer) || types_.is_error(expr.type)) return;
            if (!types_.is_pointer(pointer)) {
              fail("deref: operand is not a pointer");
              return;
            }
            if (expr.type != types_.info(pointer).element) fail("deref: type mismatch");
          } else if constexpr (std::is_same_v<T, hir::HirAtomic>) {
            if (data.op == hir::AtomicOp::SpinHint || data.op == hir::AtomicOp::Fence) return;
            if (!types_.valid(data.value_type) || types_.is_error(data.value_type)) return;
            {
              const TypeKind kind = types_.kind(types_.unqualified(data.value_type));
              const bool scalar =
                  kind == TypeKind::Byte || kind == TypeKind::Char ||
                  kind == TypeKind::Short || kind == TypeKind::UShort ||
                  kind == TypeKind::Int || kind == TypeKind::UInt ||
                  kind == TypeKind::Long || kind == TypeKind::ULong ||
                  kind == TypeKind::Bool || kind == TypeKind::Pointer;
              if (!scalar) {
                fail("atomic: non-scalar operand type");
                return;
              }
            }
            const TypeId pointer = operand_type(data.address);
            if (!error_.empty() || types_.is_error(pointer)) return;
            if (!types_.is_pointer(pointer) ||
                types_.unqualified(types_.info(pointer).element) !=
                    types_.unqualified(data.value_type)) {
              fail("atomic: address/operand type mismatch");
              return;
            }
            if (data.value.valid()) {
              const TypeId value = operand_type(data.value);
              if (!error_.empty() || types_.is_error(value)) return;
              if (types_.unqualified(value) != types_.unqualified(data.value_type)) {
                fail("atomic: value type mismatch");
                return;
              }
            }
            if (data.has_expected) {
              const std::optional<TypeId> expected =
                  verify_place(function, data.expected, "atomic");
              if (!expected) return;
              if (types_.unqualified(*expected) != types_.unqualified(data.value_type)) {
                fail("atomic: expected place type mismatch");
              }
            }
          } else if constexpr (std::is_same_v<T, hir::HirUnary>) {
            const TypeId operand = operand_type(data.operand);
            if (!error_.empty() || types_.is_error(operand) || types_.is_error(expr.type)) return;
            switch (data.op) {
              case UnaryOp::LogicalNot:
                if (!types_.is_bool(operand) || !types_.is_bool(expr.type)) {
                  fail("unary 'not': operand or result is not bool");
                }
                break;
              case UnaryOp::Negate:
              case UnaryOp::Positive:
                if (!types_.is_numeric(operand) || expr.type != operand) {
                  fail("unary arithmetic: operand/result type mismatch");
                }
                break;
              case UnaryOp::BitNot:
                if (!types_.is_integer(operand) || expr.type != operand) {
                  fail("unary '~': operand/result type mismatch");
                }
                break;
              default: fail("unary: operator is not represented in HIR");
            }
          } else if constexpr (std::is_same_v<T, hir::HirBinary>) {
            const TypeId lhs = operand_type(data.lhs);
            if (!error_.empty()) return;
            const TypeId rhs = operand_type(data.rhs);
            if (!error_.empty()) return;
            if (types_.is_error(lhs) || types_.is_error(rhs) || types_.is_error(expr.type)) return;
            switch (data.op) {
              case BinaryOp::LogicalOr:
              case BinaryOp::LogicalAnd:
                if (!types_.is_bool(lhs) || !types_.is_bool(rhs) || !types_.is_bool(expr.type)) {
                  fail("logical operator: operands or result are not bool");
                }
                break;
              case BinaryOp::Less:
              case BinaryOp::LessEqual:
              case BinaryOp::Greater:
              case BinaryOp::GreaterEqual:
              case BinaryOp::Equal:
              case BinaryOp::NotEqual:
                if (lhs != rhs || !types_.is_bool(expr.type)) {
                  fail("comparison: operand types differ or result is not bool");
                }
                break;
              case BinaryOp::Add:
              case BinaryOp::Subtract:
                if (types_.is_pointer(lhs) && types_.is_integer(rhs)) {
                  if (expr.type != lhs) fail("pointer arithmetic: result is not the pointer");
                  break;
                }
                if (data.op == BinaryOp::Add && types_.is_integer(lhs) && types_.is_pointer(rhs)) {
                  if (expr.type != rhs) fail("pointer arithmetic: result is not the pointer");
                  break;
                }
                if (data.op == BinaryOp::Subtract && types_.is_pointer(lhs) &&
                    types_.is_pointer(rhs)) {
                  if (lhs != rhs) fail("pointer subtraction: operand types differ");
                  if (expr.type != types_.isize_type()) {
                    fail("pointer subtraction: result is not isize");
                  }
                  break;
                }
                if (lhs != rhs || expr.type != lhs || !types_.is_numeric(lhs)) {
                  fail("arithmetic: operand/result type mismatch");
                }
                break;
              case BinaryOp::Multiply:
              case BinaryOp::Divide:
              case BinaryOp::Remainder:
                if (lhs != rhs || expr.type != lhs || !types_.is_numeric(lhs)) {
                  fail("arithmetic: operand/result type mismatch");
                }
                break;
              default:
                if (lhs != rhs || expr.type != lhs || !types_.is_integer(lhs)) {
                  fail("bitwise/shift: operand/result type mismatch");
                }
                break;
            }
          } else if constexpr (std::is_same_v<T, hir::HirConditional>) {
            const TypeId condition = operand_type(data.condition);
            if (!error_.empty()) return;
            const TypeId then_type = operand_type(data.then_expr);
            if (!error_.empty()) return;
            const TypeId else_type = operand_type(data.else_expr);
            if (!error_.empty()) return;
            if (types_.is_error(condition) || types_.is_error(then_type) ||
                types_.is_error(else_type) || types_.is_error(expr.type)) {
              return;
            }
            if (!types_.is_bool(condition)) fail("conditional: condition is not bool");
            if (then_type != else_type || expr.type != then_type) {
              fail("conditional: branch/result type mismatch");
            }
          } else if constexpr (std::is_same_v<T, hir::HirCall>) {
            if (!data.callee.valid() || data.callee.value() >= unit_.function_count()) {
              fail("call: callee index out of range");
              return;
            }
            const hir::HirFunction& callee = unit_.function(data.callee);
            if ((!callee.is_variadic && data.args.size() != callee.params.size()) ||
                (callee.is_variadic && data.args.size() < callee.params.size())) {
              fail("call: argument count mismatch");
              return;
            }
            for (std::size_t i = 0; i < data.args.size(); ++i) {
              const TypeId arg = operand_type(data.args[i]);
              if (!error_.empty()) return;
              if (i >= callee.params.size()) continue;
              const TypeId param = callee.locals[callee.params[i].value()].type;
              if (!types_.implicitly_convertible(arg, param)) {
                fail("call: argument type mismatch (arg " + std::to_string(i) +
                     ", callee " + std::to_string(data.callee.value()) + ", arg `" +
                     std::string(types_.name(arg)) + "`, param `" +
                     std::string(types_.name(param)) + "`)");
                return;
              }
            }
            if (expr.type != callee.return_type) fail("call: result type is not the return type");
          } else if constexpr (std::is_same_v<T, hir::HirConvert>) {
            const TypeId value = operand_type(data.value);
            if (!error_.empty()) return;
            if (types_.is_error(value) || types_.is_error(expr.type)) return;
            if (!types_.implicitly_convertible(value, expr.type) || value == expr.type) {
              fail("convert: not an implicit widening");
            }
          } else if constexpr (std::is_same_v<T, hir::HirCast>) {
            const TypeId value = operand_type(data.value);
            if (!error_.empty()) return;
            if (types_.is_error(value) || types_.is_error(expr.type)) return;
            if (data.array_adopt) {
              if (!types_.is_pointer(value) || !types_.is_dynamic_array(expr.type)) {
                fail("cast: array_from_block requires a pointer operand and array target");
              }
            } else if (!types_.explicitly_convertible(value, expr.type)) {
              fail("cast: conversion is not allowed");
            }
          }
        },
        expr.data);
  }

  const hir::HirUnit& unit_;
  const TypeTable& types_;
  std::vector<bool> expr_seen_;
  std::vector<bool> stmt_seen_;
  std::unordered_set<std::uint32_t> ids_;  // HirId values must be unique across kinds
  std::string error_;
};

}  // namespace

std::optional<std::string> verify_hir(const hir::HirUnit& unit, const TypeTable& types) {
  return Verifier(unit, types).run();
}

}  // namespace muc
