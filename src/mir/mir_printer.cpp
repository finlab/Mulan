// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      MIR printer
// not:       see mir/mir_printer.hpp
// pass:      mir
// concept:   MIR dump

#include "mir/mir_printer.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <sstream>
#include <variant>
#include <vector>

#include "base/string_interner.hpp"

namespace muc {

namespace mir {
const char* unsafe_kind_name(UnsafeKind kind) {
  switch (kind) {
    case UnsafeKind::None: return "none";
    case UnsafeKind::PointerAccess: return "pointer-access";
    case UnsafeKind::PointerStore: return "pointer-store";
    case UnsafeKind::MoveThroughPointer: return "move-through-pointer";
    case UnsafeKind::UnsafeCall: return "unsafe-call";
    case UnsafeKind::RawStorage: return "raw-storage";
  }
  return "none";
}
}  // namespace mir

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

std::string unwind_suffix(const mir::UnwindEdge& edge) {
  if (!edge.present) return {};
  return " unwind bb" + std::to_string(edge.target.value());
}

class Printer {
 public:
  Printer(const mir::MirUnit& unit, const TypeTable& types, const StringInterner& interner)
      : unit_(unit), types_(types), interner_(interner) {}

  std::string run() {
    lines_.push_back("mir");
    for (const mir::MirFunction& function : unit_.functions) {
      print_function(function);
    }
    std::string text;
    for (const std::string& line : lines_) {
      text += line;
      text += '\n';
    }
    return text;
  }

 private:
  void line(int indent, std::string_view text) {
    lines_.push_back(std::string(static_cast<std::size_t>(indent) * 2, ' ') +
                     std::string(text));
  }

  // Audit trail: an operation lowered in an unsafe context says why it is unsafe.
  void append_unsafe_note(bool unsafe, mir::UnsafeKind kind, bool has_safety_note) {
    std::string note;
    if (kind != mir::UnsafeKind::None) {
      note = std::string("  unsafe=") + mir::unsafe_kind_name(kind);
    } else if (unsafe) {
      note = "  unsafe";
    }
    if (has_safety_note) {
      note += note.empty() ? "  safety-note" : ", safety-note";
    }
    if (note.empty()) return;
    lines_.back() += note;
  }

  void annotate(const mir::Stmt& statement) {
    append_unsafe_note(statement.unsafe, statement.unsafe_kind,
                       statement.has_safety_note);
  }

  std::string type(TypeId id) const {
    return types_.valid(id) ? std::string(types_.name(id)) : std::string("<invalid>");
  }

  std::string local_name(const mir::MirFunction& function, MirLocalId id) const {
    const mir::MirLocal& local = function.locals.at(id.value());
    if (local.is_temp) return "%t" + std::to_string(id.value());
    return std::string(interner_.view(local.name));
  }

  std::string place(const mir::MirFunction& function, const mir::Place& place) const {
    std::string text = local_name(function, place.local);
    TypeId type = function.locals[place.local.value()].type;
    for (const mir::Projection& projection : place.projections) {
      if (projection.kind == mir::Projection::Kind::Deref) {
        text += ".*";
        if (!types_.is_class(type)) type = types_.info(type).element;
      } else if (projection.kind == mir::Projection::Kind::VariantTag) {
        text += "#tag";
        type = types_.int_type();
      } else if (projection.kind == mir::Projection::Kind::VariantPayload) {
        const TypeInfo& info = types_.info(type);
        const VariantAlt& alt = info.alternatives.at(projection.field);
        text += "#payload[" + std::to_string(projection.field) + "," +
                std::to_string(projection.payload_index) + "]";
        type = alt.payload.at(projection.payload_index);
      } else if (projection.kind == mir::Projection::Kind::Field) {
        const TypeInfo& info = types_.info(type);
        if (projection.field < info.fields.size()) {
          text += "." + info.fields[projection.field].name;
          type = info.fields[projection.field].type;
        } else {
          text += ".<bad>";
        }
      } else {
        text += "[" + local_name(function, projection.index) + "]";
        type = types_.info(type).element;
      }
      // PtrIndex prints like Index; both use '[i]'.
    }
    return text;
  }

  std::string operand(const mir::MirFunction& function, const mir::Operand& operand) const {
    return std::visit(
        [&](const auto& value) -> std::string {
          using T = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<T, mir::Place>) {
            return place(function, value);
          } else if constexpr (std::is_same_v<T, mir::IntConstant>) {
            return std::to_string(value.value);
          } else if constexpr (std::is_same_v<T, mir::FloatConstant>) {
            std::ostringstream text;
            text << value.value;
            return text.str();
          } else if constexpr (std::is_same_v<T, mir::BoolConstant>) {
            return value.value ? "true" : "false";
          } else if constexpr (std::is_same_v<T, mir::CharConstant>) {
            return std::to_string(static_cast<unsigned>(value.value));
          } else if constexpr (std::is_same_v<T, mir::NullConstant>) {
            return "null";
          } else if constexpr (std::is_same_v<T, mir::CStringConstant>) {
            return "(cstring \"" + std::string(interner_.view(value.value)) + "\")";
          } else {
            return "void";
          }
        },
        operand.value);
  }

  std::string rvalue(const mir::MirFunction& function, const mir::Rvalue& rvalue) const {
    return std::visit(
        [&](const auto& value) -> std::string {
          using T = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<T, mir::Operand>) {
            return operand(function, value);
          } else if constexpr (std::is_same_v<T, mir::UnaryRvalue>) {
            return "(" + std::string(unary_op_name(value.op)) + " " +
                   operand(function, value.operand) + ")";
          } else if constexpr (std::is_same_v<T, mir::BinaryRvalue>) {
            return "(" + operand(function, value.lhs) + " " +
                   std::string(binary_op_name(value.op)) + " " +
                   operand(function, value.rhs) + ")";
          } else if constexpr (std::is_same_v<T, mir::AddressRvalue>) {
            return "&" + place(function, value.place);
          } else if constexpr (std::is_same_v<T, mir::FunctionAddressRvalue>) {
            return "&" + std::string(interner_.view(
                             unit_.functions.at(value.function.value()).name));
          } else if constexpr (std::is_same_v<T, mir::GlobalAddressRvalue>) {
            return "&global " + std::string(interner_.view(value.name));
          } else if constexpr (std::is_same_v<T, mir::ExternGlobalRvalue>) {
            return "extern " + std::string(interner_.view(value.name));
          } else if constexpr (std::is_same_v<T, mir::ZeroRvalue>) {
            return "zero " + type(value.type);
          } else {
            return "(" + operand(function, value.operand) + " as " + type(value.to) + ")";
          }
        },
        rvalue);
  }

  void print_function(const mir::MirFunction& function) {
    std::string header = "fn " + std::string(interner_.view(function.name)) + "() -> " +
                         type(function.return_type);
    if (!function.entry.valid()) {
      line(1, header + ";");
      return;
    }
    line(1, header);
    for (std::size_t i = 0; i < function.locals.size(); ++i) {
      const mir::MirLocal& local = function.locals[i];
      line(2, "local " + local_name(function, MirLocalId{static_cast<std::uint32_t>(i)}) + " : " +
                  type(local.type));
    }
    for (const mir::BasicBlock& block : function.blocks) {
      line(2, "bb" + std::to_string(block.id.value()) + ":");
      for (const mir::Stmt& statement : block.stmts) {
        print_stmt(function, statement);
        annotate(statement);
      }
      print_terminator(function, block);
    }
  }

  void print_stmt(const mir::MirFunction& function, const mir::Stmt& statement) {
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::AssignStmt>) {
            line(3, place(function, data.place) + " = " + rvalue(function, data.rvalue));
          } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
            line(3, "clear " + place(function, data.place));
          } else if constexpr (std::is_same_v<T, mir::CheckBoundsStmt>) {
            line(3, "check_bounds " + operand(function, data.index) + " < " +
                        std::to_string(data.length) + " else bb" +
                        std::to_string(data.fail.value()));
          } else if constexpr (std::is_same_v<T, mir::CheckNullStmt>) {
            line(3, "check_null " + operand(function, data.pointer) + " else bb" +
                        std::to_string(data.fail.value()));
          } else if constexpr (std::is_same_v<T, mir::StackCheckStmt>) {
            line(3, "stack_check else bb" + std::to_string(data.fail.value()));
          } else if constexpr (std::is_same_v<T, mir::CheckArithmeticStmt>) {
            line(3, "check_arith " + std::string(binary_op_name(data.op)) + " " +
                        operand(function, data.lhs) + ", " +
                        operand(function, data.rhs) + " else bb" +
                        std::to_string(data.fail.value()) +
                        (data.overflow_fail.valid()
                             ? " overflow bb" + std::to_string(data.overflow_fail.value())
                             : ""));
          } else if constexpr (std::is_same_v<T, mir::CheckFloatToIntStmt>) {
            line(3, "check_float_to_int " + operand(function, data.value) + " -> " +
                        std::string(types_.name(data.to)) + " else bb" +
                        std::to_string(data.fail.value()));
          } else if constexpr (std::is_same_v<T, mir::CheckEnumValueStmt>) {
            line(3, "check_enum_value " + operand(function, data.value) + " in " +
                        std::string(types_.name(data.enum_type)) + " else bb" +
                        std::to_string(data.fail.value()));
          } else if constexpr (std::is_same_v<T, mir::BorrowAcquireStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = borrow " +
                        operand(function, data.value));
          } else if constexpr (std::is_same_v<T, mir::LockEnterStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = lock " +
                        operand(function, data.value) + " else bb" +
                        std::to_string(data.oom_fail.value()));
          } else if constexpr (std::is_same_v<T, mir::LockExitStmt>) {
            line(3, "lock_exit " + operand(function, data.value));
          } else if constexpr (std::is_same_v<T, mir::BorrowReleaseStmt>) {
            line(3, "borrow_release " + operand(function, data.value));
          } else if constexpr (std::is_same_v<T, mir::TagCheckStmt>) {
            line(3, "check_tag " + operand(function, data.value) + " == " +
                        std::to_string(data.alternative) + " else bb" +
                        std::to_string(data.fail.value()));
          } else if constexpr (std::is_same_v<T, mir::BorrowCheckStmt>) {
            line(3, "check_borrow " + operand(function, data.value) + " else bb" +
                        std::to_string(data.fail.value()));
          } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = weak_upgrade " +
                        operand(function, data.weak) + " else bb" +
                        std::to_string(data.fail.value()));
          } else if constexpr (std::is_same_v<T, mir::RaiseExceptionStmt>) {
            std::string text = "raise " + type(data.tag);
            if (data.unwind.present) {
              text += " unwind bb" + std::to_string(data.unwind.target.value());
            }
            line(3, text);
          } else if constexpr (std::is_same_v<T, mir::AllocateStmt>) {
            std::string text = place(function, mir::Place{data.destination, {}}) +
                               " = alloc " + std::to_string(data.bytes);
            if (data.oom_fail.valid()) {
              text += " else bb" + std::to_string(data.oom_fail.value());
            }
            line(3, text);
          } else if constexpr (std::is_same_v<T, mir::FreeObjectStmt>) {
            line(3, "free_object " + operand(function, data.value));
          } else if constexpr (std::is_same_v<T, mir::MakeDynamicStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = dynamic " +
                        operand(function, data.value));
          } else if constexpr (std::is_same_v<T, mir::DynamicUpcastStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = upcast " +
                        type(data.target_interface));
          } else if constexpr (std::is_same_v<T, mir::DynamicIsStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = is " +
                        type(data.concrete));
          } else if constexpr (std::is_same_v<T, mir::DynamicCastStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = as " +
                        type(data.concrete) + " else bb" +
                        std::to_string(data.fail.value()));
          } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt>) {
            std::string text = data.has_destination
                                   ? place(function, mir::Place{data.destination, {}}) +
                                         " = dcall "
                                   : "dcall ";
            text += place(function, mir::Place{data.receiver, {}}) + " #" +
                    std::to_string(data.slot) + "(";
            for (std::size_t i = 0; i < data.args.size(); ++i) {
              if (i != 0) text += ", ";
              text += operand(function, data.args[i]);
            }
            line(3, text + ")" + unwind_suffix(data.unwind));
          } else if constexpr (std::is_same_v<T, mir::TypeInfoQueryStmt>) {
            const char* const kind =
                data.query == mir::TypeInfoQueryKind::Size    ? "size"
                : data.query == mir::TypeInfoQueryKind::Align ? "align"
                : data.query == mir::TypeInfoQueryKind::Id    ? "id"
                : data.query == mir::TypeInfoQueryKind::NamePtr ? "name_ptr"
                : data.query == mir::TypeInfoQueryKind::NameLen ? "name_len"
                                                                 : "dynamic";
            line(3, place(function, mir::Place{data.destination, {}}) + " = typeinfo." +
                        kind + " " + place(function, mir::Place{data.receiver, {}}));
          } else if constexpr (std::is_same_v<T, mir::ExceptionPendingStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = exc_pending");
          } else if constexpr (std::is_same_v<T, mir::SetExceptionPendingStmt>) {
            line(3, std::string("exc_pending = ") + (data.pending ? "true" : "false"));
          } else if constexpr (std::is_same_v<T, mir::RestoreExceptionPendingStmt>) {
            line(3, "exc_pending = " + place(function, mir::Place{data.source, {}}));
          } else if constexpr (std::is_same_v<T, mir::ExceptionStateStmt>) {
            line(3, place(function, mir::Place{data.value, {}}) + ", " +
                        place(function, mir::Place{data.tag, {}}) + ", " +
                        place(function, mir::Place{data.message, {}}) + ", " +
                        place(function, mir::Place{data.message_len, {}}) + " = exc_state");
          } else if constexpr (std::is_same_v<T, mir::RestoreExceptionStateStmt>) {
            line(3, "exc_state = " + place(function, mir::Place{data.value, {}}) +
                        ", " + place(function, mir::Place{data.tag, {}}) + ", " +
                        place(function, mir::Place{data.message, {}}) + ", " +
                        place(function, mir::Place{data.message_len, {}}));
          } else if constexpr (std::is_same_v<T, mir::UncaughtCheckStmt>) {
            line(3, "check_uncaught");
          } else if constexpr (std::is_same_v<T, mir::ThrowStmt>) {
            line(3, (data.rethrow ? "rethrow" : "throw " + operand(function, data.value)) +
                        unwind_suffix(data.unwind));
          } else if constexpr (std::is_same_v<T, mir::CatchMatchStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = catch " +
                        type(data.type) + (data.from_unwind ? " from " +
                                                                 place(function,
                                                                       mir::Place{data.exception, {}})
                                                           : ""));
          } else if constexpr (std::is_same_v<T, mir::CatchBindStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = exception " +
                        type(data.type) + (data.from_unwind ? " from " +
                                                                 place(function,
                                                                       mir::Place{data.exception, {}})
                                                           : ""));
          } else if constexpr (std::is_same_v<T, mir::LandingPadStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = landingpad" +
                        (data.dispatch ? " dispatch" : " cleanup"));
          } else if constexpr (std::is_same_v<T, mir::ResumeStmt>) {
            line(3, "resume " + place(function, mir::Place{data.exception, {}}));
          } else if constexpr (std::is_same_v<T, mir::EndCatchStmt>) {
            line(3, "end_catch " + place(function, mir::Place{data.exception, {}}));
          } else if constexpr (std::is_same_v<T, mir::TerminateStmt>) {
            line(3, "terminate");
          } else if constexpr (std::is_same_v<T, mir::DelegateEqualsStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = delegateeq " +
                        operand(function, data.left) + " " +
                        operand(function, data.right));
          } else if constexpr (std::is_same_v<T, mir::DelegateIsNullStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = isnull " +
                        operand(function, data.value));
          } else if constexpr (std::is_same_v<T, mir::DynamicLengthStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = dyn-length " +
                        operand(function, data.value));
          } else if constexpr (std::is_same_v<T, mir::SetArrayLengthStmt>) {
            line(3, "set-length " + operand(function, data.array) + " = " +
                        operand(function, data.length));
          } else if constexpr (std::is_same_v<T, mir::MakeCapturingDelegateStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) +
                        " = capture-delegate");
          } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = new-array " +
                        operand(function, data.length) + " of " +
                        std::string(types_.name(data.element)));
          } else if constexpr (std::is_same_v<T, mir::ArrayElementAddressStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) +
                        " = element-addr " + operand(function, data.array) + "[" +
                        operand(function, data.index) + "]");
          } else if constexpr (std::is_same_v<T, mir::MakeDelegateStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = delegate " +
                        operand(function, data.value));
          } else if constexpr (std::is_same_v<T, mir::IndirectCallStmt>) {
            std::string text = data.has_destination
                                   ? place(function, mir::Place{data.destination, {}}) +
                                         " = call "
                                   : "call ";
            text += operand(function, data.callee) + "(";
            for (std::size_t i = 0; i < data.args.size(); ++i) {
              if (i != 0) text += ", ";
              text += operand(function, data.args[i]);
            }
            line(3, text + ")" + unwind_suffix(data.unwind));
          } else if constexpr (std::is_same_v<T, mir::ExternStoreStmt>) {
            line(3, "extern " + std::string(interner_.view(data.name)) + " = " +
                        operand(function, data.value));
          } else if constexpr (std::is_same_v<T, mir::RetainStmt>) {
            line(3, "retain " + operand(function, data.value));
          } else if constexpr (std::is_same_v<T, mir::ReleaseStmt>) {
            line(3, "release " + operand(function, data.value));
          } else if constexpr (std::is_same_v<T, mir::TaskSpawnStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) +
                        " = task-spawn " + operand(function, data.delegate));
          } else if constexpr (std::is_same_v<T, mir::ThreadSpawnStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) +
                        " = thread-spawn " + operand(function, data.delegate));
          } else if constexpr (std::is_same_v<T, mir::AtomicStmt>) {
            line(3, "atomic op " + std::to_string(static_cast<int>(data.op)));
          } else if constexpr (std::is_same_v<T, mir::TaskJoinStmt>) {
            line(3, "task-join " + operand(function, data.handle));
          } else if constexpr (std::is_same_v<T, mir::TaskExceptionPresentStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) +
                        " = task-exception-present " + operand(function, data.payload));
          } else if constexpr (std::is_same_v<T, mir::TaskBoundaryCaptureStmt>) {
            line(3, "task-boundary-capture " + operand(function, data.binding));
          } else if constexpr (std::is_same_v<T, mir::TaskPendingRethrowStmt>) {
            line(3, "task-pending-rethrow " + operand(function, data.type_descriptor) +
                        " " + operand(function, data.payload));
          } else if constexpr (std::is_same_v<T, mir::TaskListCreateStmt>) {
            line(3, place(function, mir::Place{data.destination, {}}) + " = task-list-create");
          } else if constexpr (std::is_same_v<T, mir::TaskListSpawnStmt>) {
            std::string text = "task-list-spawn " + operand(function, data.list) + " <- " +
                               operand(function, data.delegate);
            if (data.destination.valid()) {
              text = place(function, mir::Place{data.destination, {}}) + " = " + text;
            }
            line(3, text);
          } else if constexpr (std::is_same_v<T, mir::TaskListJoinStmt>) {
            line(3, "task-list-join " + operand(function, data.list));
          } else if constexpr (std::is_same_v<T, mir::ThrowTransferredStmt>) {
            line(3, "throw-transferred " + operand(function, data.type_descriptor) +
                        " " + operand(function, data.payload) +
                        unwind_suffix(data.unwind));
          } else {
            std::string text = data.has_destination
                                   ? place(function, data.destination) + " = call "
                                   : "call ";
            text += std::string(interner_.view(unit_.functions.at(data.callee.value()).name)) + "(";
            for (std::size_t i = 0; i < data.args.size(); ++i) {
              if (i != 0) text += ", ";
              text += operand(function, data.args[i]);
            }
            text += ")";
            line(3, text + unwind_suffix(data.unwind));
          }
        },
        statement.data);
  }

  void print_terminator(const mir::MirFunction& function, const mir::BasicBlock& block) {
    if (!block.terminator) {
      line(3, "unterminated");
      return;
    }
    std::visit(
        [&](const auto& term) {
          using T = std::decay_t<decltype(term)>;
          if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
            line(3, "goto bb" + std::to_string(term.target.value()));
          } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
            line(3, "branch " + operand(function, term.condition) + ", bb" +
                        std::to_string(term.then_block.value()) + ", bb" +
                        std::to_string(term.else_block.value()));
          } else if constexpr (std::is_same_v<T, mir::ReturnTerminator>) {
            line(3, term.has_value ? "return " + operand(function, term.value) : "return");
          } else {
            line(3, "unreachable");
          }
        },
        *block.terminator);
    std::visit(
        [&](const auto& term) {
          using T = std::decay_t<decltype(term)>;
          if constexpr (std::is_same_v<T, mir::BranchTerminator> ||
                        std::is_same_v<T, mir::ReturnTerminator>) {
            append_unsafe_note(term.unsafe, term.unsafe_kind, term.has_safety_note);
          }
        },
        *block.terminator);
  }

  const mir::MirUnit& unit_;
  const TypeTable& types_;
  const StringInterner& interner_;
  std::vector<std::string> lines_;
};

}  // namespace

std::string print_mir(const mir::MirUnit& unit, const TypeTable& types,
                      const StringInterner& interner) {
  return Printer(unit, types, interner).run();
}

}  // namespace muc
