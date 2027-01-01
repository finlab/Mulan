// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the verifier driver and per-function/per-block verification
// not:       type, check-order, and initialization rules
// pass:      mir
// concept:   MIR verification

#include "mir/mir_verify_internal.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace muc {
namespace mir_verify_detail {

  Verifier::Verifier(const mir::MirUnit& unit, const TypeTable& types,
           const std::unordered_set<std::uint32_t>* dtor_types, MirVerifyOptions options)
      : unit_(unit), types_(types), dtor_types_(dtor_types), options_(options) {}


  std::optional<std::string> Verifier::run() {
    for (std::size_t i = 0; i < unit_.functions.size(); ++i) {
      verify_function(unit_.functions[i], i);
      if (!error_.empty()) return error_;
    }
    return std::nullopt;
  }


  bool Verifier::fail(std::string message) {
    if (error_.empty()) error_ = std::move(message);
    return false;
  }


  bool Verifier::fail_user(Span span, std::string message) {
    if (error_.empty()) {
      error_ = std::move(message);
      failure_span_ = span;
      failure_user_reported_ = true;
    }
    return false;
  }


  [[nodiscard]] std::optional<TypeId> Verifier::local_type(const mir::MirFunction& function,
                                                 MirLocalId id) const {
    if (!id.valid() || id.value() >= function.locals.size()) return std::nullopt;
    return function.locals[id.value()].type;
  }


  bool Verifier::check_unwind_edge(const mir::MirFunction& function,
                                   const mir::UnwindEdge& edge, const char* where) {
    if (!edge.present) return true;
    if (!unit_.unwind_exceptions) {
      return fail(std::string(where) + ": unwind edge in pending mode");
    }
    if (!edge.target.valid() || edge.target.value() >= function.blocks.size()) {
      return fail(std::string(where) + ": unwind target out of range");
    }
    const mir::BasicBlock& pad = function.blocks[edge.target.value()];
    if (pad.stmts.empty() ||
        !std::holds_alternative<mir::LandingPadStmt>(pad.stmts.front().data)) {
      return fail(std::string(where) + ": unwind target is not a landing pad");
    }
    return true;
  }


  void Verifier::verify_function(const mir::MirFunction& function, std::size_t index) {
    if (function.id != FuncId{static_cast<std::uint32_t>(index)}) {
      fail("function " + std::to_string(index) + ": id does not match its index");
      return;
    }
    if (!types_.valid(function.return_type)) {
      fail("function " + std::to_string(index) + ": invalid return type");
      return;
    }
    for (std::size_t i = 0; i < function.locals.size(); ++i) {
      const mir::MirLocal& local = function.locals[i];
      if (!types_.valid(local.type)) {
        fail("function " + std::to_string(index) + ": local " + std::to_string(i) +
             " has an invalid type");
        return;
      }
      if (types_.is_void(local.type)) {
        fail("function " + std::to_string(index) + ": local " + std::to_string(i) +
             " has type void");
        return;
      }
    }
    std::vector<bool> is_param(function.locals.size(), false);
    for (MirLocalId param : function.params) {
      if (!param.valid() || param.value() >= function.locals.size()) {
        fail("function " + std::to_string(index) + ": parameter id out of range");
        return;
      }
      if (is_param[param.value()]) {
        fail("function " + std::to_string(index) + ": duplicate parameter");
        return;
      }
      is_param[param.value()] = true;
      if (!function.locals[param.value()].is_param) {
        fail("function " + std::to_string(index) + ": parameter local is not marked");
        return;
      }
    }
    // Locals flagged as parameters (including hidden capture bindings) start initialized.
    for (std::size_t i = 0; i < function.locals.size(); ++i) {
      if (function.locals[i].is_param) is_param[i] = true;
    }

    if (!function.entry.valid()) {
      if (!function.blocks.empty()) {
        fail("function " + std::to_string(index) + ": declaration has blocks");
      }
      return;
    }
    if (function.blocks.empty() || function.entry.value() >= function.blocks.size()) {
      fail("function " + std::to_string(index) + ": invalid entry block");
      return;
    }

    for (std::size_t b = 0; b < function.blocks.size(); ++b) {
      const mir::BasicBlock& block = function.blocks[b];
      if (block.id != BlockId{static_cast<std::uint32_t>(b)}) {
        fail("function " + std::to_string(index) + ": block id does not match its index");
        return;
      }
      if (!block.span.valid()) {
        fail("function " + std::to_string(index) + ": block " + std::to_string(b) +
             " has no source span");
        return;
      }
      if (!block.terminator) {
        fail("function " + std::to_string(index) + ": block " + std::to_string(b) +
             " has no terminator");
        return;
      }
      verify_block(function, index, block);
      if (!error_.empty()) return;
    }
    if (unit_.unwind_exceptions) {
      std::vector<bool> landing(function.blocks.size(), false);
      for (std::size_t b = 0; b < function.blocks.size(); ++b) {
        const mir::BasicBlock& block = function.blocks[b];
        landing[b] = !block.stmts.empty() &&
                     std::holds_alternative<mir::LandingPadStmt>(
                         block.stmts.front().data);
      }
      for (const mir::BasicBlock& block : function.blocks) {
        if (!block.terminator) continue;
        std::visit(
            [&](const auto& terminator) {
              using T = std::decay_t<decltype(terminator)>;
              if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
                if (landing[terminator.target.value()]) {
                  fail("landing pad is a normal control-flow target");
                }
              } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
                if (landing[terminator.then_block.value()] ||
                    landing[terminator.else_block.value()]) {
                  fail("landing pad is a normal control-flow target");
                }
              }
            },
            *block.terminator);
        if (!error_.empty()) return;
      }
    }
    if (!unit_.unwind_exceptions) {
      // Pending mode: a call must be followed by a pending-flag check in the same block.
      // Direct calls to noexcept callees (the implicitly noexcept destructor drops) are
      // exempt: such a callee terminates inside itself when it would leave pending set.
      for (std::size_t b = 0; b < function.blocks.size(); ++b) {
        const mir::BasicBlock& block = function.blocks[b];
        for (std::size_t s = 0; s < block.stmts.size(); ++s) {
          const mir::Stmt& statement = block.stmts[s];
          const bool is_call = std::holds_alternative<mir::CallStmt>(statement.data) ||
                               std::holds_alternative<mir::DynamicCallStmt>(statement.data) ||
                               std::holds_alternative<mir::IndirectCallStmt>(statement.data);
          if (!is_call) continue;
          if (s + 1 < block.stmts.size() &&
              std::holds_alternative<mir::ExceptionPendingStmt>(
                  block.stmts[s + 1].data)) {
            continue;
          }
          if (const auto* call = std::get_if<mir::CallStmt>(&statement.data);
              call != nullptr && call->callee.valid() &&
              call->callee.value() < unit_.functions.size() &&
              unit_.functions[call->callee.value()].is_noexcept) {
            continue;
          }
          fail("function " + std::to_string(index) + ": block " + std::to_string(b) +
               ": call without a pending-flag check");
          return;
        }
      }
    }
    verify_initialization(function, index, is_param);
    if (!error_.empty()) return;

    verify_check_order(function, index);
    if (!error_.empty()) return;
    verify_borrow_guards(function, index);
  }


  void Verifier::verify_block(const mir::MirFunction& function, std::size_t function_index,
                    const mir::BasicBlock& block) {
    for (std::size_t s = 0; s < block.stmts.size(); ++s) {
      const mir::Stmt& statement = block.stmts[s];
      if (!statement.span.valid()) {
        fail("function " + std::to_string(function_index) + ": statement has no source span");
        return;
      }
      if (std::holds_alternative<mir::LandingPadStmt>(statement.data) && s != 0) {
        fail("function " + std::to_string(function_index) +
             ": landing pad is not the first statement of its block");
        return;
      }
      if (unit_.unwind_exceptions &&
          (std::holds_alternative<mir::ExceptionPendingStmt>(statement.data) ||
           std::holds_alternative<mir::SetExceptionPendingStmt>(statement.data) ||
           std::holds_alternative<mir::RestoreExceptionPendingStmt>(statement.data) ||
           std::holds_alternative<mir::ExceptionStateStmt>(statement.data) ||
           std::holds_alternative<mir::RestoreExceptionStateStmt>(statement.data) ||
           std::holds_alternative<mir::UncaughtCheckStmt>(statement.data))) {
        fail("function " + std::to_string(function_index) +
             ": pending-flag statement in unwind mode");
        return;
      }
      std::visit(
          [&](const auto& data) {
            using T = std::decay_t<decltype(data)>;
            if constexpr (std::is_same_v<T, mir::AssignStmt>) {
              const auto destination = place_type(function, data.place, "assign");
              if (!destination) return;
              TypeId value = types_.error_type();
              if (!rvalue_type(function, data.rvalue, &value, "assign")) return;
              if (!types_.implicitly_convertible(value, *destination)) {
                fail("assign: rvalue type '" + std::string(types_.name(value)) +
                     "' does not match destination '" + std::string(types_.name(*destination)) +
                     "'");
                return;
              }
              for (std::size_t i = 0; i < data.place.projections.size(); ++i) {
                if (data.place.projections[i].kind != mir::Projection::Kind::VariantTag) {
                  continue;
                }
                const mir::Place prefix{
                    data.place.local,
                    std::vector<mir::Projection>(data.place.projections.begin(),
                                                 data.place.projections.begin() + i)};
                const auto variant = place_type(function, prefix, "assign tag");
                if (!variant) return;
                if (!types_.is_variant(*variant)) break;
                const auto* operand = std::get_if<mir::Operand>(&data.rvalue);
                if (operand == nullptr) break;
                const auto* constant = std::get_if<mir::IntConstant>(&operand->value);
                if (constant != nullptr &&
                    constant->value >= types_.info(*variant).alternatives.size()) {
                  fail("assign: variant tag out of range");
                }
                break;
              }
            } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
              const auto type = place_type(function, data.place, "clear");
              if (!type) return;
              if (data.type != *type) {
                fail("clear: type '" + std::string(types_.name(data.type)) +
                     "' does not match place type '" + std::string(types_.name(*type)) + "'");
              }
              if (!release_needed(*type)) {
                fail("clear: place is not a managed handle");
              }
            } else if constexpr (std::is_same_v<T, mir::CallStmt>) {
              if (!data.callee.valid() || data.callee.value() >= unit_.functions.size()) {
                fail("call: callee index out of range");
                return;
              }
              const mir::MirFunction& callee = unit_.functions[data.callee.value()];
              if ((!callee.is_variadic && data.args.size() != callee.params.size()) ||
                  (callee.is_variadic && data.args.size() < callee.params.size())) {
                fail("call: argument count mismatch");
                return;
              }
              for (std::size_t i = 0; i < data.args.size(); ++i) {
                if (!check_operand(function, data.args[i], "call argument")) return;
                if (i >= callee.params.size()) continue;  // varargs are unchecked
                const MirLocalId param_id = callee.params[i];
                if (!param_id.valid() || param_id.value() >= callee.locals.size()) {
                  fail("call: callee parameter id out of range");
                  return;
                }
                const TypeId param = callee.locals[param_id.value()].type;
                if (!types_.valid(param)) {
                  fail("call: callee parameter has invalid type");
                  return;
                }
                if (!types_.implicitly_convertible(data.args[i].type, param)) {
                  fail("call: argument type mismatch");
                  return;
                }
              }
              const bool returns_void = types_.is_void(callee.return_type);
              if (returns_void == data.has_destination) {
                fail("call: destination presence does not match the return type");
                return;
              }
              if (data.has_destination) {
                const auto destination = place_type(function, data.destination, "call destination");
                if (!destination) return;
                if (*destination != callee.return_type) {
                  fail("call: destination type is not the return type");
                }
              }
              if (!check_unwind_edge(function, data.unwind, "call")) return;
            } else if constexpr (std::is_same_v<T, mir::CheckBoundsStmt>) {
              if (!check_operand(function, data.index, "bounds check")) return;
              if (data.has_dynamic_length) {
                if (!check_operand(function, data.length_operand, "bounds length")) return;
                if (data.length_operand.type != types_.isize_type()) {
                  fail("bounds check: dynamic length is not isize");
                }
              }
              if (data.index.type != types_.isize_type()) {
                fail("bounds check: index is not isize");
                return;
              }
              if (data.length == 0 && !data.has_dynamic_length) {
                fail("bounds check: zero length");
              }
              check_fail_block(function, data.fail, types_.index_exception_type(),
                               "bounds check");
              check_policy(data.policy, statement.unsafe, "bounds check");
            } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("weak upgrade: destination out of range");
                return;
              }
              if (!check_operand(function, data.weak, "weak upgrade")) return;
              const TypeId destination_type =
                  function.locals[data.destination.value()].type;
              const bool weak_source =
                  types_.is_weak(data.weak.type) &&
                  destination_type == types_.info(data.weak.type).element;
              const bool strong_source =
                  types_.is_class(data.weak.type) && destination_type == data.weak.type;
              if (!weak_source && !strong_source) {
                fail("weak upgrade: expected a weak value of the result type");
              }
              if (data.throwing) {
                check_fail_block(function, data.fail, types_.weak_exception_type(),
                                 "weak upgrade");
                check_policy(data.policy, statement.unsafe, "weak upgrade");
              }
            } else if constexpr (std::is_same_v<T, mir::TagCheckStmt>) {
              if (!check_operand(function, data.value, "tag check")) return;
              const TypeId variant_type = types_.unqualified(data.value.type);
              if (!types_.is_variant(variant_type)) {
                fail("tag check: operand is not a variant");
              } else if (data.alternative >=
                         types_.info(variant_type).alternatives.size()) {
                fail("tag check: alternative out of range");
              }
              check_fail_block(function, data.fail, types_.borrow_conflict_exception_type(),
                               "tag check");
              check_policy(data.policy, statement.unsafe, "tag check");
            } else if constexpr (std::is_same_v<T, mir::BorrowAcquireStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("borrow acquire: destination out of range");
                return;
              }
              if (!check_operand(function, data.value, "borrow acquire")) return;
              if (!function.locals[data.destination.value()].is_borrow_guard) {
                fail("borrow acquire: destination is not a borrow guard");
              }
              if (function.locals[data.destination.value()].type != data.value.type) {
                fail("borrow acquire: destination type mismatch");
              }
              if (!types_.is_class(data.value.type) &&
                  !types_.is_dynamic_array(data.value.type)) {
                fail("borrow acquire: operand is not reference storage");
              }
            } else if constexpr (std::is_same_v<T, mir::LockEnterStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("lock enter: destination out of range");
                return;
              }
              if (!function.locals[data.destination.value()].is_lock_guard) {
                fail("lock enter: destination is not a lock guard");
              }
              if (!types_.is_pointer(function.locals[data.destination.value()].type)) {
                fail("lock enter: destination is not a pointer");
              }
              if (!check_operand(function, data.value, "lock enter")) return;
              if (!types_.is_shared_class(data.value.type)) {
                fail("lock enter: operand is not a shared class");
              }
              check_fail_block(function, data.oom_fail,
                               types_.out_of_memory_exception_type(), "lock enter");
            } else if constexpr (std::is_same_v<T, mir::LockExitStmt>) {
              if (!check_operand(function, data.value, "lock exit")) return;
              const auto* guard = std::get_if<mir::Place>(&data.value.value);
              if (guard == nullptr || !guard->projections.empty() ||
                  !guard->local.valid() ||
                  guard->local.value() >= function.locals.size() ||
                  !function.locals[guard->local.value()].is_lock_guard) {
                fail("lock exit: operand is not a whole lock guard");
              }
              if (!types_.is_pointer(data.value.type)) {
                fail("lock exit: operand is not a pointer");
              }
            } else if constexpr (std::is_same_v<T, mir::BorrowReleaseStmt>) {
              if (!check_operand(function, data.value, "borrow release")) return;
              const auto* guard = std::get_if<mir::Place>(&data.value.value);
              if (guard == nullptr || !guard->projections.empty() ||
                  !guard->local.valid() ||
                  guard->local.value() >= function.locals.size() ||
                  !function.locals[guard->local.value()].is_borrow_guard) {
                fail("borrow release: operand is not a whole borrow guard");
              }
              if (!types_.is_class(data.value.type) &&
                  !types_.is_dynamic_array(data.value.type)) {
                fail("borrow release: operand is not reference storage");
              }
            } else if constexpr (std::is_same_v<T, mir::BorrowCheckStmt>) {
              if (!check_operand(function, data.value, "borrow check")) return;
              if (!types_.is_class(data.value.type) &&
                  !types_.is_dynamic_array(data.value.type)) {
                fail("borrow check: operand is not reference storage");
              }
              check_fail_block(function, data.fail, types_.borrow_conflict_exception_type(),
                               "borrow check");
              check_policy(data.policy, statement.unsafe, "borrow check");
            } else if constexpr (std::is_same_v<T, mir::CheckNullStmt>) {
              if (!check_operand(function, data.pointer, "null check")) return;
              if (!types_.is_pointer(data.pointer.type) &&
                  !types_.is_class(data.pointer.type) &&
                  !types_.is_function_pointer(data.pointer.type) &&
                  !types_.is_delegate(data.pointer.type) &&
                  !types_.is_dynamic_array(data.pointer.type) &&
                  !types_.is_interface_value(data.pointer.type)) {
                fail("null check: operand is not a pointer or class handle");
              }
              check_fail_block(function, data.fail, types_.null_reference_exception_type(),
                               "null check");
              check_policy(data.policy, statement.unsafe, "null check");

            } else if constexpr (std::is_same_v<T, mir::StackCheckStmt>) {
              check_fail_block(function, data.fail, types_.stack_overflow_exception_type(),
                               "stack check");

            } else if constexpr (std::is_same_v<T, mir::CheckArithmeticStmt>) {
              if (!check_operand(function, data.lhs, "arithmetic check") ||
                  !check_operand(function, data.rhs, "arithmetic check")) {
                return;
              }
              if (!types_.is_integer(data.lhs.type) ||
                  !types_.is_integer(data.rhs.type)) {
                fail("arithmetic check: operands are not integers");
                return;
              }
              check_fail_block(function, data.fail, types_.arithmetic_exception_type(),
                               "arithmetic check");
              if (data.overflow_fail.valid()) {
                check_fail_block(function, data.overflow_fail,
                                 types_.arithmetic_exception_type(), "shift overflow check");
              }
              check_policy(data.policy, statement.unsafe, "arithmetic check");

            } else if constexpr (std::is_same_v<T, mir::CheckFloatToIntStmt>) {
              if (!check_operand(function, data.value, "float-to-int check")) return;
              if (!types_.is_float(data.value.type)) {
                fail("float-to-int check: operand is not a float");
                return;
              }
              if (!types_.is_integer(data.to)) {
                fail("float-to-int check: destination is not an integer");
                return;
              }
              check_fail_block(function, data.fail, types_.arithmetic_exception_type(),
                               "float-to-int check");
              check_policy(data.policy, statement.unsafe, "float-to-int check");

            } else if constexpr (std::is_same_v<T, mir::CheckEnumValueStmt>) {
              if (!check_operand(function, data.value, "enum-value check")) return;
              if (!types_.is_integer(data.value.type)) {
                fail("enum-value check: operand is not an integer");
                return;
              }
              if (!types_.is_enum(data.enum_type)) {
                fail("enum-value check: destination is not an enum");
                return;
              }
              check_fail_block(function, data.fail, types_.type_cast_exception_type(),
                               "enum-value check");
              check_policy(data.policy, statement.unsafe, "enum-value check");

            } else if constexpr (std::is_same_v<T, mir::DynamicUpcastStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size() ||
                  !types_.is_interface_value(types_.unqualified(
                      function.locals[data.receiver.value()].type))) {
                fail("dynamic upcast: invalid receiver");
                return;
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  !types_.is_interface_value(types_.unqualified(
                      function.locals[data.destination.value()].type))) {
                fail("dynamic upcast: invalid destination");
              }
              if (!types_.valid(data.target_interface) ||
                  !types_.is_interface(types_.unqualified(data.target_interface))) {
                fail("dynamic upcast: target is not a valid interface");
              }
            } else if constexpr (std::is_same_v<T, mir::DynamicIsStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size()) {
                fail("dynamic is: receiver out of range");
                return;
              }
              if (!types_.is_interface_value(
                      function.locals[data.receiver.value()].type)) {
                fail("dynamic is: receiver is not a dynamic interface");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("dynamic is: destination is not bool");
              }
              if (!types_.is_class(data.concrete)) {
                if (!types_.is_class(data.concrete) &&
                    !types_.is_interface(data.concrete)) {
                  fail("dynamic is: target is not a class or interface");
                }
              }
            } else if constexpr (std::is_same_v<T, mir::DynamicCastStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size()) {
                fail("dynamic cast: receiver out of range");
                return;
              }
              if (!types_.is_interface_value(
                      function.locals[data.receiver.value()].type)) {
                fail("dynamic cast: receiver is not a dynamic interface");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("dynamic cast: destination out of range");
                return;
              }
              {
                const TypeId destination_type =
                    function.locals[data.destination.value()].type;
                const bool class_cast = destination_type == data.concrete;
                const bool interface_cast =
                    types_.is_dynamic_interface(destination_type) &&
                    types_.info(destination_type).element == data.concrete;
                if (!class_cast && !interface_cast) {
                  fail("dynamic cast: destination type mismatch");
                }
              }
              check_fail_block(function, data.fail, types_.type_cast_exception_type(),
                               "dynamic cast");
              check_policy(data.policy, statement.unsafe, "dynamic cast");
            } else if constexpr (std::is_same_v<T, mir::RaiseExceptionStmt>) {
              if (!types_.is_class(data.tag)) {
                fail("raise: tag is not a class");
              }
              for (const mir::Operand& argument : data.message_args) {
                if (!check_operand(function, argument, "raise message argument")) return;
              }
              if (!check_unwind_edge(function, data.unwind, "raise")) return;
            } else if constexpr (std::is_same_v<T, mir::FreeObjectStmt>) {
              if (!check_operand(function, data.value, "free object")) return;
              if (!types_.is_class(data.value.type)) {
                fail("free object: operand is not a class handle");
              }
            } else if constexpr (std::is_same_v<T, mir::AllocateStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("allocate: destination out of range");
                return;
              }
              const TypeId type = function.locals[data.destination.value()].type;
              if (!types_.is_class(type)) {
                fail("allocate: destination is not a class handle");
                return;
              }
              if (data.bytes < (types_.info(type).object_bits + 7) / 8) {
                fail("allocate: size is smaller than the object layout");
              }
              check_fail_block(function, data.oom_fail,
                               types_.out_of_memory_exception_type(), "allocate");
            } else if constexpr (std::is_same_v<T, mir::MakeDynamicStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("make-dynamic: destination out of range");
                return;
              }
              const TypeId type =
                  types_.unqualified(function.locals[data.destination.value()].type);
              const TypeId interface_type = types_.unqualified(data.interface_type);
              const bool matching_interface =
                  type == interface_type ||
                  (types_.is_dynamic_interface(type) &&
                   types_.info(type).element == interface_type);
              if (!types_.is_interface_value(type) ||
                  !types_.is_interface(interface_type) || !matching_interface) {
                fail("make-dynamic: destination is not the matching interface");
                return;
              }
              if (!check_operand(function, data.value, "make-dynamic value")) return;
              if (!types_.is_class(data.value.type) && !types_.is_struct(data.value.type)) {
                fail("make-dynamic: value is not a class or struct");
                return;
              }
              if (!types_.is_class(data.concrete)) {
                fail("make-dynamic: concrete type is not a class");
                return;
              }
            } else if constexpr (std::is_same_v<T, mir::DynamicIsStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size()) {
                fail("dynamic is: receiver out of range");
                return;
              }
              if (!types_.is_interface_value(
                      function.locals[data.receiver.value()].type)) {
                fail("dynamic is: receiver is not a dynamic interface");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("dynamic is: destination is not bool");
              }
              if (!types_.is_class(data.concrete) &&
                  !types_.is_interface(data.concrete)) {
                fail("dynamic is: target is not a class or interface");
              }
            } else if constexpr (std::is_same_v<T, mir::DynamicCastStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size()) {
                fail("dynamic cast: receiver out of range");
                return;
              }
              if (!types_.is_interface_value(
                      function.locals[data.receiver.value()].type)) {
                fail("dynamic cast: receiver is not a dynamic interface");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("dynamic cast: destination out of range");
                return;
              }
              {
                const TypeId destination_type =
                    function.locals[data.destination.value()].type;
                const bool class_cast = destination_type == data.concrete;
                const bool interface_cast =
                    types_.is_dynamic_interface(destination_type) &&
                    types_.info(destination_type).element == data.concrete;
                if (!class_cast && !interface_cast) {
                  fail("dynamic cast: destination type mismatch");
                }
              }
              check_fail_block(function, data.fail, types_.type_cast_exception_type(),
                               "dynamic cast");
              check_policy(data.policy, statement.unsafe, "dynamic cast");
            } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size()) {
                fail("dynamic call: receiver out of range");
                return;
              }
              const TypeId receiver_type =
                  types_.unqualified(function.locals[data.receiver.value()].type);
              const TypeId interface_type = types_.unqualified(data.interface_type);
              const bool matching_interface =
                  receiver_type == interface_type ||
                  (types_.is_dynamic_interface(receiver_type) &&
                   types_.info(receiver_type).element == interface_type);
              if (!types_.is_interface_value(receiver_type) ||
                  !types_.is_interface(interface_type) || !matching_interface) {
                fail("dynamic call: receiver is not the matching interface");
                return;
              }
              if (data.has_destination) {
                const auto destination =
                    place_type(function, mir::Place{data.destination, {}}, "dynamic call");
                if (!destination) return;
              }
              for (const mir::Operand& arg : data.args) {
                if (!check_operand(function, arg, "dynamic call argument")) return;
              }
              if (!check_unwind_edge(function, data.unwind, "dynamic call")) return;
            } else if constexpr (std::is_same_v<T, mir::TypeInfoQueryStmt>) {
              if (!data.receiver.valid() || data.receiver.value() >= function.locals.size() ||
                  !data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("typeinfo query: local out of range");
                return;
              }
              const TypeId receiver_type =
                  types_.unqualified(function.locals[data.receiver.value()].type);
              const TypeId destination_type =
                  function.locals[data.destination.value()].type;
              if (data.query == mir::TypeInfoQueryKind::Dynamic) {
                if (!types_.is_interface_value(receiver_type)) {
                  fail("typeinfo query: dynamic receiver is not an interface value");
                }
                if (!types_.is_type_info(destination_type)) {
                  fail("typeinfo query: dynamic destination is not type_info");
                }
              } else {
                if (!types_.is_type_info(receiver_type)) {
                  fail("typeinfo query: receiver is not type_info");
                }
                TypeId expected = types_.isize_type();
                if (data.query == mir::TypeInfoQueryKind::Id) {
                  expected = types_.ulong_type();
                } else if (data.query == mir::TypeInfoQueryKind::NamePtr) {
                  expected = types_.pointer_to(types_.char_type());
                }
                if (destination_type != expected) {
                  fail("typeinfo query: destination type mismatch");
                }
              }
            } else if constexpr (std::is_same_v<T, mir::ExceptionPendingStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("exception pending: destination out of range");
                return;
              }
              if (function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("exception pending: destination is not bool");
              }
            } else if constexpr (std::is_same_v<T, mir::SetExceptionPendingStmt>) {
              // no operands
            } else if constexpr (std::is_same_v<T, mir::RestoreExceptionPendingStmt>) {
              if (!data.source.valid() || data.source.value() >= function.locals.size()) {
                fail("restore exception pending: source out of range");
                return;
              }
              if (function.locals[data.source.value()].type != types_.bool_type()) {
                fail("restore exception pending: source is not bool");
              }
            } else if constexpr (std::is_same_v<T, mir::ExceptionStateStmt> ||
                                 std::is_same_v<T, mir::RestoreExceptionStateStmt>) {
              if (!data.value.valid() || data.value.value() >= function.locals.size() ||
                  !data.tag.valid() || data.tag.value() >= function.locals.size()) {
                fail("exception state: slot out of range");
                return;
              }
              if (!data.message.valid() || data.message.value() >= function.locals.size() ||
                  !data.message_len.valid() ||
                  data.message_len.value() >= function.locals.size()) {
                fail("exception state: message slot out of range");
                return;
              }
            } else if constexpr (std::is_same_v<T, mir::UncaughtCheckStmt>) {
              // terminal check inserted in the unwind block
            } else if constexpr (std::is_same_v<T, mir::ThrowStmt>) {
              if (!data.rethrow) {
                if (!check_operand(function, data.value, "throw value")) return;
                if (!types_.is_class(data.value.type) &&
                    !types_.is_dynamic_interface(data.value.type)) {
                  fail("throw: value is not a class handle");
                }
              } else if (unit_.unwind_exceptions) {
                // The raw slot holds the runtime exception object captured by the catch.
                if (!data.raw_value.valid() ||
                    data.raw_value.value() >= function.locals.size() ||
                    !types_.is_pointer(
                        function.locals[data.raw_value.value()].type)) {
                  fail("rethrow: raw slot is not an exception pointer");
                }
              } else if (data.raw_value.valid()) {
                if (data.raw_value.value() >= function.locals.size() ||
                    !types_.is_pointer(
                        function.locals[data.raw_value.value()].type)) {
                  fail("rethrow: raw value slot is not a pointer");
                }
                if (!data.tag_from_local || !data.tag_local.valid() ||
                    data.tag_local.value() >= function.locals.size() ||
                    function.locals[data.tag_local.value()].type != types_.ulong_type()) {
                  fail("rethrow: tag slot is not ulong");
                }
              }
              if (!check_unwind_edge(function, data.unwind, "throw")) return;
            } else if constexpr (std::is_same_v<T, mir::CatchMatchStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("catch: destination out of range");
                return;
              }
              if (function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("catch: destination is not bool");
              }
              if (!types_.is_class(data.type) && !types_.is_interface(data.type)) {
                fail("catch: type is not a class or interface");
              }
              if (data.from_unwind) {
                if (!unit_.unwind_exceptions) {
                  fail("catch: unwind match in pending mode");
                  return;
                }
                if (!data.exception.valid() ||
                    data.exception.value() >= function.locals.size() ||
                    !types_.is_pointer(
                        function.locals[data.exception.value()].type)) {
                  fail("catch: exception slot is not a pointer");
                }
              } else if (unit_.unwind_exceptions) {
                fail("catch: pending match in unwind mode");
              }
            } else if constexpr (std::is_same_v<T, mir::CatchBindStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("catch bind: destination out of range");
                return;
              }
              const TypeId destination_type = function.locals[data.destination.value()].type;
              if (data.dynamic_binding) {
                if (!types_.is_dynamic_interface(destination_type) ||
                    types_.info(destination_type).element != data.type) {
                  fail("catch bind: destination is not the matching dynamic interface");
                }
              } else if (destination_type != data.type) {
                fail("catch bind: destination type mismatch");
              }
              if (data.value_destination.valid()) {
                if (data.value_destination.value() >= function.locals.size() ||
                    !types_.is_pointer(
                        function.locals[data.value_destination.value()].type)) {
                  fail("catch bind: value slot is not a pointer");
                }
              }
              if (data.tag_destination.valid()) {
                if (data.tag_destination.value() >= function.locals.size() ||
                    function.locals[data.tag_destination.value()].type !=
                        types_.ulong_type()) {
                  fail("catch bind: tag slot is not ulong");
                }
              }
              if (data.from_unwind) {
                if (!unit_.unwind_exceptions) {
                  fail("catch bind: unwind binding in pending mode");
                  return;
                }
                if (!data.exception.valid() ||
                    data.exception.value() >= function.locals.size() ||
                    !types_.is_pointer(
                        function.locals[data.exception.value()].type)) {
                  fail("catch bind: exception slot is not a pointer");
                }
              } else if (unit_.unwind_exceptions) {
                fail("catch bind: pending binding in unwind mode");
              }
            } else if constexpr (std::is_same_v<T, mir::DelegateEqualsStmt>) {
              if (!check_operand(function, data.left, "delegate equals")) return;
              if (!check_operand(function, data.right, "delegate equals")) return;
              if (!types_.is_delegate(data.left.type) ||
                  !types_.is_delegate(data.right.type)) {
                fail("delegate equals: operands are not delegates");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("delegate equals: destination is not bool");
              }
            } else if constexpr (std::is_same_v<T, mir::DelegateIsNullStmt>) {
              if (!check_operand(function, data.value, "delegate is-null")) return;
              if (!types_.is_delegate(data.value.type)) {
                fail("delegate is-null: value is not delegate");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("delegate is-null: destination is not bool");
              }
            } else if constexpr (std::is_same_v<T, mir::DynamicLengthStmt>) {
              if (!check_operand(function, data.value, "dynamic length")) return;
              if (!types_.is_dynamic_array(data.value.type)) {
                fail("dynamic length: value is not a dynamic array");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type != types_.isize_type()) {
                fail("dynamic length: destination is not isize");
              }
            } else if constexpr (std::is_same_v<T, mir::SetArrayLengthStmt>) {
              if (!check_operand(function, data.array, "set array length")) return;
              if (!types_.is_dynamic_array(data.array.type)) {
                fail("set array length: value is not a dynamic array");
              }
              if (!check_operand(function, data.length, "set array length value")) return;
              if (data.length.type != types_.isize_type()) {
                fail("set array length: length is not isize");
              }
            } else if constexpr (std::is_same_v<T, mir::MakeCapturingDelegateStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  !types_.is_delegate(
                      function.locals[data.destination.value()].type)) {
                fail("capturing delegate: destination is not delegate");
                return;
              }
              if (!types_.valid(data.env_type) || !types_.is_struct(data.env_type)) {
                fail("capturing delegate: env is not a valid struct");
                return;
              }
              const TypeInfo& env = types_.info(data.env_type);
              if (env.fields.size() != data.captures.size() + 2) {
                fail("capturing delegate: capture count mismatch");
                return;
              }
              for (std::size_t i = 0; i < data.captures.size(); ++i) {
                if (!check_operand(function, data.captures[i],
                                   "capturing delegate capture")) {
                  return;
                }
                const TypeId field_type = env.fields[i + 2].type;
                const bool weak_capture = types_.is_weak(field_type) &&
                                          types_.is_class(data.captures[i].type) &&
                                          types_.info(field_type).element ==
                                              data.captures[i].type;
                if (data.captures[i].type != field_type && !weak_capture) {
                  fail("capturing delegate: capture type mismatch");
                }
              }
            } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  !types_.is_dynamic_array(
                      function.locals[data.destination.value()].type)) {
                fail("new array: destination is not a dynamic array");
                return;
              }
              if (!types_.valid(data.element) || !types_.valid(data.leaf)) {
                fail("new array: invalid element or leaf type");
                return;
              }
              if (!check_operand(function, data.length, "new array length")) return;
              if (data.length.type != types_.isize_type()) {
                fail("new array: length is not isize");
              }
              const TypeId array_type =
                  function.locals[data.destination.value()].type;
              if (types_.info(array_type).element != data.element) {
                fail("new array: element does not match the array type");
              }
              std::uint64_t static_count = 1;
              TypeId walk = data.element;
              while (types_.kind(walk) == TypeKind::Array) {
                const std::uint64_t length = types_.info(walk).length;
                if (length != 0 &&
                    static_count > std::numeric_limits<std::uint64_t>::max() / length) {
                  fail("new array: static element count overflows uint64");
                  return;
                }
                static_count *= length;
                walk = types_.info(walk).element;
              }
              if (walk != data.leaf || static_count != data.static_count) {
                fail("new array: element shape does not match the leaf");
              }
              check_fail_block(function, data.arithmetic_fail,
                               types_.arithmetic_exception_type(), "new array");
              check_fail_block(function, data.oom_fail,
                               types_.out_of_memory_exception_type(), "new array");
            } else if constexpr (std::is_same_v<T, mir::ArrayElementAddressStmt>) {
              if (!check_operand(function, data.array, "array element address")) return;
              if (!check_operand(function, data.index, "array element index")) return;
              if (!types_.is_dynamic_array(data.array.type)) {
                fail("array element address: base is not a dynamic array");
              }
              if (data.index.type != types_.isize_type()) {
                fail("array element address: index is not isize");
              }
              if (!types_.valid(data.element)) {
                fail("array element address: invalid element type");
                return;
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type !=
                      types_.pointer_to(data.element)) {
                fail("array element address: destination is not a pointer to the element");
              }
            } else if constexpr (std::is_same_v<T, mir::MakeDelegateStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  !types_.is_delegate(function.locals[data.destination.value()].type)) {
                fail("make-delegate: destination is not delegate");
              }
              if (!check_operand(function, data.value, "make-delegate value")) return;
              if (!types_.is_function_pointer(data.value.type)) {
                fail("make-delegate: value is not a function pointer");
              }
            } else if constexpr (std::is_same_v<T, mir::IndirectCallStmt>) {
              if (!check_operand(function, data.callee, "indirect call")) return;
              if (!types_.is_function_pointer(data.callee.type) &&
                  !types_.is_delegate(data.callee.type)) {
                fail("indirect call: callee is not callable");
                return;
              }
              const TypeInfo& signature = types_.info(data.callee.type);
              if (data.args.size() != signature.fields.size()) {
                fail("indirect call: argument count mismatch");
                return;
              }
              for (std::size_t i = 0; i < data.args.size(); ++i) {
                if (!check_operand(function, data.args[i], "indirect call argument")) return;
                const CallableParamMode mode =
                    i < signature.param_modes.size() ? signature.param_modes[i]
                                                     : CallableParamMode::Value;
                const TypeId expected =
                    mode == CallableParamMode::Value
                        ? signature.fields[i].type
                        : types_.pointer_to(signature.fields[i].type);
                if (!types_.implicitly_convertible(data.args[i].type, expected)) {
                  fail("indirect call: argument type mismatch");
                  return;
                }
              }
              const bool returns_void = types_.is_void(signature.element);
              if (returns_void == data.has_destination) {
                fail("indirect call: destination presence does not match the return type");
                return;
              }
              if (data.has_destination) {
                const auto destination = place_type(
                    function, mir::Place{data.destination, {}}, "indirect call");
                if (!destination) return;
                if (*destination != signature.element) {
                  fail("indirect call: destination type mismatch");
                }
              }
              if (!check_unwind_edge(function, data.unwind, "indirect call")) return;
            } else if constexpr (std::is_same_v<T, mir::ExternStoreStmt>) {
              if (!check_operand(function, data.value, "extern store")) return;
              if (!types_.implicitly_convertible(data.value.type, data.type)) {
                fail("extern store: value type mismatch");
              }
            } else if constexpr (std::is_same_v<T, mir::RetainStmt> ||
                                 std::is_same_v<T, mir::ReleaseStmt>) {
              if (!check_operand(function, data.value, "reference count")) return;
              if (!release_needed(data.value.type)) {
                fail("reference count: operand is not a managed value");
              }
            } else if constexpr (std::is_same_v<T, mir::LandingPadStmt>) {
              if (!unit_.unwind_exceptions) {
                fail("landing pad in pending mode");
                return;
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("landing pad: destination out of range");
                return;
              }
              if (!types_.is_pointer(
                      function.locals[data.destination.value()].type)) {
                fail("landing pad: destination is not a pointer");
              }
            } else if constexpr (std::is_same_v<T, mir::TerminateStmt>) {
              if (!unit_.unwind_exceptions) {
                fail("terminate in pending mode");
              }
            } else if constexpr (std::is_same_v<T, mir::ResumeStmt> ||
                                 std::is_same_v<T, mir::EndCatchStmt>) {
              if (!unit_.unwind_exceptions) {
                fail("exception control statement in pending mode");
                return;
              }
              if (!data.exception.valid() ||
                  data.exception.value() >= function.locals.size() ||
                  !types_.is_pointer(
                      function.locals[data.exception.value()].type)) {
                fail("exception control statement: exception slot is not a pointer");
              }
            }
          },
          statement.data);
      if (!error_.empty()) return;
    }

    std::visit(
        [&](const auto& terminator) {
          using T = std::decay_t<decltype(terminator)>;
          if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
            if (!terminator.target.valid() || terminator.target.value() >= function.blocks.size()) {
              fail("goto: target out of range");
            }
          } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
            if (!check_operand(function, terminator.condition, "branch condition")) return;
            if (!types_.is_bool(terminator.condition.type)) {
              fail("branch: condition is not bool");
              return;
            }
            if (!terminator.then_block.valid() ||
                terminator.then_block.value() >= function.blocks.size() ||
                !terminator.else_block.valid() ||
                terminator.else_block.value() >= function.blocks.size()) {
              fail("branch: target out of range");
            }
          } else if constexpr (std::is_same_v<T, mir::ReturnTerminator>) {
            const bool returns_void = types_.is_void(function.return_type);
            if (returns_void) {
              if (terminator.has_value) fail("return: void function returns a value");
              return;
            }
            if (!terminator.has_value) {
              fail("return: non-void function has no value");
              return;
            }
            if (!check_operand(function, terminator.value, "return value")) return;
            if (!types_.implicitly_convertible(terminator.value.type, function.return_type)) {
              fail("return: value type does not match the return type");
            }
          }
        },
        *block.terminator);
  }

}  // namespace mir_verify_detail
}  // namespace muc
