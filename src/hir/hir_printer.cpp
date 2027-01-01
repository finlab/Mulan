// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      HIR printer
// not:       see hir/hir_printer.hpp
// pass:      hir
// concept:   HIR dump

#include "hir/hir_printer.hpp"

#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

#include "base/string_interner.hpp"

namespace muc {
namespace {

std::string_view unary_op_name(UnaryOp op) {
  switch (op) {
    case UnaryOp::Negate: return "-";
    case UnaryOp::Positive: return "+";
    case UnaryOp::BitNot: return "~";
    case UnaryOp::LogicalNot: return "not";
    case UnaryOp::AddressOf: return "&";
    case UnaryOp::Deref: return "*";
    case UnaryOp::Move: return "move";
  }
  return "?";
}

std::string_view binary_op_name(BinaryOp op) {
  switch (op) {
    case BinaryOp::LogicalOr: return "or";
    case BinaryOp::LogicalAnd: return "and";
    case BinaryOp::BitOr: return "|";
    case BinaryOp::BitXor: return "^";
    case BinaryOp::BitAnd: return "&";
    case BinaryOp::ShiftLeft: return "<<";
    case BinaryOp::ShiftRight: return ">>";
    case BinaryOp::Add: return "+";
    case BinaryOp::Subtract: return "-";
    case BinaryOp::Multiply: return "*";
    case BinaryOp::Divide: return "/";
    case BinaryOp::Remainder: return "%";
    case BinaryOp::Less: return "<";
    case BinaryOp::LessEqual: return "<=";
    case BinaryOp::Greater: return ">";
    case BinaryOp::GreaterEqual: return ">=";
    case BinaryOp::Equal: return "==";
    case BinaryOp::NotEqual: return "!=";
  }
  return "?";
}

class Printer {
 public:
  Printer(const hir::HirUnit& unit, const TypeTable& types, const StringInterner& interner)
      : unit_(unit), types_(types), interner_(interner) {}

  std::string run() {
    out_ << "hir\n";
    for (std::size_t i = 0; i < unit_.function_count(); ++i) {
      print_function(unit_.function(FuncId{static_cast<std::uint32_t>(i)}));
    }
    return out_.str();
  }

 private:
  void line(int indent, std::string_view text) {
    out_ << std::string(static_cast<std::size_t>(indent) * 2, ' ') << text << '\n';
  }

  std::string name(InternedString id) const { return std::string(interner_.view(id)); }
  std::string type(TypeId id) const {
    return types_.valid(id) ? std::string(types_.name(id)) : std::string("<invalid>");
  }

  std::string place(const hir::HirFunction& function, const hir::HirPlace& place) const {
    std::string text = name(function.locals[place.local.value()].name);
    TypeId type = function.locals[place.local.value()].type;
    for (const hir::HirProjection& projection : place.projections) {
      if (projection.kind == hir::HirProjection::Kind::Index ||
          projection.kind == hir::HirProjection::Kind::PtrIndex) {
        text += "[" + expr(projection.index) + "]";
        type = types_.info(type).element;
      } else if (projection.kind == hir::HirProjection::Kind::Deref) {
        text += ".*";
        if (!types_.is_class(type)) type = types_.info(type).element;
      } else if (projection.kind == hir::HirProjection::Kind::VariantTag) {
        text += "#tag";
        type = types_.int_type();
      } else if (projection.kind == hir::HirProjection::Kind::VariantPayload) {
        const TypeInfo& info = types_.info(type);
        text += "#payload[" + std::to_string(projection.field) + "," +
                std::to_string(projection.payload_index) + "]";
        type = info.alternatives.at(projection.field)
                   .payload.at(projection.payload_index);
      } else {
        const TypeInfo& info = types_.info(type);
        if (projection.field < info.fields.size()) {
          text += "." + info.fields[projection.field].name;
          type = info.fields[projection.field].type;
        } else {
          text += ".<bad>";
        }
      }
    }
    return text;
  }

  void print_function(const hir::HirFunction& function) {
    current_function_ = &function;
    std::string header = "fn " + name(function.name) + "(";
    for (std::size_t i = 0; i < function.params.size(); ++i) {
      const hir::HirLocal& local = function.locals[function.params[i].value()];
      if (i != 0) header += ", ";
      header += name(local.name);
      header += ": " + type(local.type);
    }
    header += ") -> " + type(function.return_type);
    if (!function.body.valid()) {
      line(1, header + ";");
      return;
    }
    line(1, header);
    print_stmt(function, function.body, 2);
  }

  void print_stmt(const hir::HirFunction& function, HirStmtId id, int indent) {
    const hir::HirStmt& statement = unit_.stmt(id);
    if (const auto* block = std::get_if<hir::HirBlock>(&statement.data)) {
      line(indent, "block");
      for (HirStmtId child : block->stmts) print_stmt(function, child, indent + 1);
      return;
    }
    if (const auto* group = std::get_if<hir::HirStmtGroup>(&statement.data)) {
      for (HirStmtId child : group->stmts) print_stmt(function, child, indent);
      return;
    }
    if (const auto* release = std::get_if<hir::HirRelease>(&statement.data)) {
      line(indent, "release " + place(function, release->place));
      return;
    }
    if (const auto* zero = std::get_if<hir::HirZeroPlace>(&statement.data)) {
      line(indent, "zero-place " + place(function, zero->place));
      return;
    }
    if (const auto* init = std::get_if<hir::HirInitPlace>(&statement.data)) {
      line(indent, "init-place " + place(function, init->place) + " <- " +
                       expr(init->init));
      return;
    }
    if (const auto* check = std::get_if<hir::HirTagCheck>(&statement.data)) {
      line(indent, "tag-check " + place(function, check->variant) + " == " +
                       std::to_string(check->alternative));
      return;
    }
    if (const auto* acquire = std::get_if<hir::HirBorrowAcquire>(&statement.data)) {
      const hir::HirLocal& local = function.locals[acquire->destination.value()];
      line(indent, "borrow " + name(local.name) + " <- " +
                       place(function, acquire->source));
      return;
    }
    if (const auto* ret = std::get_if<hir::HirReturn>(&statement.data)) {
      if (ret->value.valid()) {
        line(indent, "return " + expr(ret->value));
      } else {
        line(indent, "return");
      }
      return;
    }
    if (const auto* expr_stmt = std::get_if<hir::HirExprStmt>(&statement.data)) {
      line(indent, "expr " + expr(expr_stmt->expr));
      return;
    }
    if (const auto* decl = std::get_if<hir::HirLocalDecl>(&statement.data)) {
      const hir::HirLocal& local = function.locals[decl->local.value()];
      std::string text = "let " + name(local.name) + " : " + type(local.type);
      if (decl->init.valid()) text += " = " + expr(decl->init);
      line(indent, text);
      return;
    }
    if (const auto* assign = std::get_if<hir::HirAssign>(&statement.data)) {
      line(indent, place(function, assign->place) + " = " + expr(assign->value));
      return;
    }
    if (const auto* weak_bind = std::get_if<hir::HirWeakBind>(&statement.data)) {
      line(indent, "weak-bind " + local_name(weak_bind->local) + " = " +
                       expr(weak_bind->value));
      return;
    }
    if (const auto* if_statement = std::get_if<hir::HirIf>(&statement.data)) {
      line(indent, "if " + expr(if_statement->condition));
      print_stmt(function, if_statement->then_branch, indent + 1);
      if (if_statement->else_branch.valid()) {
        line(indent, "else");
        print_stmt(function, if_statement->else_branch, indent + 1);
      }
      return;
    }
    if (const auto* while_statement = std::get_if<hir::HirWhile>(&statement.data)) {
      line(indent, "while " + expr(while_statement->condition));
      print_stmt(function, while_statement->body, indent + 1);
      return;
    }
    if (const auto* for_statement = std::get_if<hir::HirFor>(&statement.data)) {
      line(indent, "for");
      if (for_statement->init.valid()) print_stmt(function, for_statement->init, indent + 1);
      line(indent + 1, for_statement->condition.valid()
                           ? "cond " + expr(for_statement->condition)
                           : "cond true");
      print_stmt(function, for_statement->body, indent + 1);
      if (for_statement->step.valid()) {
        line(indent + 1, "step");
        print_stmt(function, for_statement->step, indent + 2);
      }
      return;
    }
    if (const auto* unsafe_block = std::get_if<hir::HirUnsafeBlock>(&statement.data)) {
      line(indent, "unsafe");
      print_stmt(function, unsafe_block->body, indent + 1);
      return;
    }
    if (const auto* lock = std::get_if<hir::HirLock>(&statement.data)) {
      line(indent, "lock");
      print_stmt(function, lock->body, indent + 1);
      return;
    }
    if (std::holds_alternative<hir::HirUnreachable>(statement.data)) {
      line(indent, "unreachable");
      return;
    }
    if (const auto* thrown = std::get_if<hir::HirThrow>(&statement.data)) {
      line(indent, thrown->rethrow ? "rethrow" : "throw " + expr(thrown->value));
      return;
    }
    if (const auto* para = std::get_if<hir::HirPara>(&statement.data)) {
      line(indent, "para");
      for (HirStmtId section : para->sections) print_stmt(function, section, indent + 1);
      return;
    }
    if (const auto* spawn = std::get_if<hir::HirTaskSpawn>(&statement.data)) {
      line(indent, "task-spawn " + local_name(spawn->delegate) + " -> " +
                       local_name(spawn->handle));
      return;
    }
    if (const auto* spawn = std::get_if<hir::HirThreadSpawn>(&statement.data)) {
      line(indent, "thread-spawn " + local_name(spawn->delegate) + " -> " +
                       local_name(spawn->handle));
      return;
    }
    if (const auto* join = std::get_if<hir::HirTaskJoin>(&statement.data)) {
      line(indent, "task-join " + local_name(join->handle));
      return;
    }
    if (const auto* capture = std::get_if<hir::HirTaskBoundaryCapture>(&statement.data)) {
      line(indent, "task-boundary-capture " + local_name(capture->binding));
      return;
    }
    if (const auto* create = std::get_if<hir::HirTaskListCreate>(&statement.data)) {
      line(indent, "task-list-create " + local_name(create->list));
      return;
    }
    if (const auto* spawn = std::get_if<hir::HirTaskListSpawn>(&statement.data)) {
      std::string text = "task-list-spawn " + local_name(spawn->list) + " <- " +
                         local_name(spawn->delegate);
      if (spawn->result.valid()) text += " -> " + local_name(spawn->result);
      line(indent, text);
      return;
    }
    if (const auto* join = std::get_if<hir::HirTaskListJoin>(&statement.data)) {
      line(indent, "task-list-join " + local_name(join->list));
      return;
    }
    if (const auto* group = std::get_if<hir::HirStmtGroup>(&statement.data)) {
      line(indent, "group");
      for (HirStmtId child : group->stmts) print_stmt(function, child, indent + 1);
      return;
    }
    if (const auto* try_stmt = std::get_if<hir::HirTry>(&statement.data)) {
      line(indent, "try");
      print_stmt(function, try_stmt->body, indent + 1);
      for (const hir::HirCatch& clause : try_stmt->catches) {
        line(indent, "catch (" + type(clause.type) + " " +
                         std::string(interner_.view(
                             function.locals[clause.binding.value()].name)) +
                         ")");
        print_stmt(function, clause.body, indent + 1);
      }
      return;
    }
    if (std::holds_alternative<hir::HirBreak>(statement.data)) {
      line(indent, "break");
      return;
    }
    if (std::holds_alternative<hir::HirContinue>(statement.data)) {
      line(indent, "continue");
      return;
    }
  }

  std::string expr(HirExprId id) const {
    const hir::HirExpr& node = unit_.expr(id);
    const std::string suffix = " : " + type(node.type) + ")";
    return std::visit(
        [&](const auto& data) -> std::string {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, hir::HirError>) {
            return "(error : " + type(node.type) + ")";
          } else if constexpr (std::is_same_v<T, hir::HirIntLiteral>) {
            return "(int " + std::to_string(data.value) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirFloatLiteral>) {
            std::ostringstream value;
            value << data.value;
            return "(float " + value.str() + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirCharLiteral>) {
            return "(char " + std::to_string(static_cast<unsigned>(data.value)) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirBoolLiteral>) {
            return std::string("(bool ") + (data.value ? "true" : "false") + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirNullLiteral>) {
            return "(null" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirPlaceRead>) {
            return "(read " + place(*current_function_, data.place) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirWeakUpgrade>) {
            return "(weak-upgrade " + expr(data.value) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirWeakUpgradeOption>) {
            return "(weak-upgrade-option " + expr(data.value) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirMove>) {
            return "(move " + place(*current_function_, data.place) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirAddressOfRead>) {
            return "(ref-arg " + expr(data.value) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirArrayLiteral>) {
            std::string text = "(array [";
            for (std::size_t i = 0; i < data.elements.size(); ++i) {
              if (i != 0) text += ", ";
              text += expr(data.elements[i]);
            }
            return text + "]" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirStructLiteral>) {
            std::string text = "(struct [";
            for (std::size_t i = 0; i < data.fields.size(); ++i) {
              if (i != 0) text += ", ";
              text += expr(data.fields[i]);
            }
            return text + "]" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirDelegateEquals>) {
            return "(delegate-eq " + expr(data.left) + " " + expr(data.right) + ")" +
                   suffix;
          } else if constexpr (std::is_same_v<T, hir::HirDelegateIsNull>) {
            return "(delegate-null " + expr(data.value) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirDynamicLength>) {
            return "(dyn-length " + expr(data.value) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirArrayData>) {
            return "(array-data " + expr(data.value) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirMakeCapturingDelegate>) {
            std::string text = "(capture-delegate";
            for (HirExprId value : data.captures) text += " " + expr(value);
            return text + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirNewArray>) {
            return "(new-array " + expr(data.length) + " of " +
                   std::string(types_.name(data.element)) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirMakeDelegate>) {
            return "(delegate " + expr(data.value) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirFunctionValue>) {
            return "(fn " + std::string(interner_.view(unit_.function(data.function).name)) +
                   ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirIndirectCall>) {
            std::string text = "(call " + expr(data.callee);
            for (HirExprId arg : data.args) text += " " + expr(arg);
            return text + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirExternRead>) {
            return "(extern " + std::string(interner_.view(data.name)) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirGlobalAddress>) {
            return "(global-addr " + std::string(interner_.view(data.name)) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirStringLiteral>) {
            return "(string \"" + std::string(interner_.view(data.value)) + "\")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirCStringLiteral>) {
            return "(cstring \"" + std::string(interner_.view(data.value)) + "\")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirQuestion>) {
            return "(try " + expr(data.value) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirDynamicUpcast>) {
            return "(upcast " + expr(data.value) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirDynamicIs>) {
            return "(is " + expr(data.value) + " " + type(data.concrete) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirDynamicCast>) {
            return "(as " + expr(data.value) + " " + type(data.concrete) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirMakeDynamic>) {
            return "(make-dynamic " + expr(data.value) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirTypeInfoQuery>) {
            const char* const kind = data.query == hir::TypeInfoQuery::Size   ? "size"
                                     : data.query == hir::TypeInfoQuery::Align  ? "align"
                                     : data.query == hir::TypeInfoQuery::Id     ? "id"
                                     : data.query == hir::TypeInfoQuery::NamePtr ? "name_ptr"
                                                                         : "name_len";
            return std::string("(typeinfo ") + kind + " " + expr(data.value) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirDynamicTypeInfo>) {
            return "(dynamic-typeinfo " + expr(data.value) + ")" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirDynamicCall>) {
            std::string text = "(dcall " + expr(data.receiver) + " #" +
                               std::to_string(data.slot);
            for (HirExprId arg : data.args) text += " " + expr(arg);
            return text + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirVariantConstruct>) {
            std::string text = "(variant #" + std::to_string(data.alternative);
            for (HirExprId arg : data.args) text += " " + expr(arg);
            return text + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirUnionLiteral>) {
            return "(union #" + std::to_string(data.member) + " [" + expr(data.value) + "]" +
                   suffix;
          } else if constexpr (std::is_same_v<T, hir::HirConstruct>) {
            std::string text = "(construct " + name(unit_.function(data.ctor).name);
            for (HirExprId arg : data.args) text += " " + expr(arg);
            return text + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirZero>) {
            return "(zero" + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirAddressOf>) {
            return "(addr " + place(*current_function_, data.place) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirDeref>) {
            return "(deref " + expr(data.pointer) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirAtomic>) {
            return "(atomic " + std::to_string(static_cast<int>(data.op)) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirUnary>) {
            return "(" + std::string(unary_op_name(data.op)) + " " + expr(data.operand) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirBinary>) {
            return "(" + std::string(binary_op_name(data.op)) + " " + expr(data.lhs) + " " +
                   expr(data.rhs) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirConditional>) {
            return "(?: " + expr(data.condition) + " " + expr(data.then_expr) + " " +
                   expr(data.else_expr) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirCall>) {
            std::string text = "(call " + name(unit_.function(data.callee).name);
            for (HirExprId arg : data.args) text += " " + expr(arg);
            return text + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirConvert>) {
            return "(convert " + expr(data.value) + suffix;
          } else if constexpr (std::is_same_v<T, hir::HirCast>) {
            return "(cast " + expr(data.value) + suffix;
          } else {
            return "(?)";
          }
        },
        node.data);
  }

  // Local names live in the function that owns the expression; HIR printing walks one function
  // at a time, so the current function is captured when entering it.
  std::string local_name(LocalId id) const { return name(current_function_->locals[id.value()].name); }

  const hir::HirUnit& unit_;
  const TypeTable& types_;
  const StringInterner& interner_;
  std::ostringstream out_;
  const hir::HirFunction* current_function_ = nullptr;
};

}  // namespace

std::string print_hir(const hir::HirUnit& unit, const TypeTable& types,
                      const StringInterner& interner) {
  return Printer(unit, types, interner).run();
}

}  // namespace muc
