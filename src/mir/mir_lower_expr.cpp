// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      expression lowering and the large out-of-line categories
// not:       statement and place lowering
// pass:      lower
// concept:   MIR lowering

#include "mir/mir_lower.hpp"
#include "mir/mir_lower_detail.hpp"

#include <algorithm>
#include <cassert>
#include <functional>
#include <stdexcept>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>

namespace muc {

using namespace mir_lower_detail;

mir::Operand MirLowering::lower_expr(HirExprId id) {
  const hir::HirExpr& expr = hir_.expr(id);

  return std::visit(
      [&](const auto& data) -> mir::Operand {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, hir::HirError>) {
          internal("error expression reached MIR lowering");
        } else if constexpr (std::is_same_v<T, hir::HirIntLiteral>) {
          if (types_.is_type_info(expr.type)) {
            type_info_ids_.insert(static_cast<std::uint32_t>(data.value));
          }
          return mir::Operand{expr.type, mir::IntConstant{data.value}};
        } else if constexpr (std::is_same_v<T, hir::HirFloatLiteral>) {
          return mir::Operand{expr.type, mir::FloatConstant{data.value}};
        } else if constexpr (std::is_same_v<T, hir::HirCharLiteral>) {
          return mir::Operand{expr.type, mir::CharConstant{data.value}};
        } else if constexpr (std::is_same_v<T, hir::HirBoolLiteral>) {
          return mir::Operand{expr.type, mir::BoolConstant{data.value}};
        } else if constexpr (std::is_same_v<T, hir::HirNullLiteral>) {
          return mir::Operand{expr.type, mir::NullConstant{}};
        } else if constexpr (std::is_same_v<T, hir::HirCStringLiteral>) {
          return mir::Operand{expr.type, mir::CStringConstant{data.value}};
        } else if constexpr (std::is_same_v<T, hir::HirPlaceRead>) {
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, expr.span);
          return mir::Operand{expr.type, std::move(place)};
        } else if constexpr (std::is_same_v<T, hir::HirStructLiteral>) {
          const MirLocalId destination = new_temp(expr.type);
          const bool bind_self = data.self.valid();
          if (bind_self) {
            // Default member initializers may read through `this`; bind the self pointer
            // only after the destination is initialized (address-of an uninitialized local
            // is rejected by the verifier). Mirrors lower_init_place.
            mir::AssignStmt zero;
            zero.place = mir::Place{destination, {}};
            zero.rvalue = mir::ZeroRvalue{expr.type};
            zero.fresh = true;
            emit(mir::Stmt{expr.span, std::move(zero)});
            mir::AssignStmt bind_self_stmt;
            bind_self_stmt.place = mir::Place{MirLocalId{data.self.value()}, {}};
            bind_self_stmt.rvalue = mir::AddressRvalue{mir::Place{destination, {}}};
            emit(mir::Stmt{expr.span, std::move(bind_self_stmt)});
          }
          // An empty literal (all fields are ZST) has no field writes; zero it so the
          // temporary is initialized and the verifier accepts the read.
          if (!bind_self && types_.info(expr.type).bits == 0) {
            mir::AssignStmt zero;
            zero.place = mir::Place{destination, {}};
            zero.rvalue = mir::ZeroRvalue{expr.type};
            emit(mir::Stmt{expr.span, std::move(zero)});
          }
          for (std::size_t i = 0; i < data.fields.size(); ++i) {
            mir::Place place{destination,
                             {mir::Projection{mir::Projection::Kind::Field, MirLocalId{},
                                              static_cast<std::uint32_t>(i)}}};
            emit_member_init(place, data.fields[i], expr.span, /*fresh=*/bind_self);
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirVariantConstruct>) {
          const MirLocalId destination = new_temp(expr.type);
          // A constructed variant used as a temporary is released at statement end; storing
          // it elsewhere leaves a retained reference (same rule as call results).
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::AssignStmt zero;
          zero.place = mir::Place{destination, {}};
          zero.rvalue = mir::ZeroRvalue{expr.type};
          emit(mir::Stmt{expr.span, std::move(zero)});

          mir::AssignStmt tag;
          tag.place = mir::Place{
              destination,
              {mir::Projection{mir::Projection::Kind::VariantTag, MirLocalId{}, 0, 0}}};
          tag.rvalue = mir::Operand{types_.int_type(), mir::IntConstant{data.alternative}};
          emit(mir::Stmt{expr.span, std::move(tag)});

          const TypeInfo& variant_info = types_.info(expr.type);
          const bool niche_some =
              types_.is_niche_variant(expr.type) &&
              data.alternative < variant_info.alternatives.size() &&
              variant_info.alternatives[data.alternative].name == "Some";
          for (std::size_t i = 0; i < data.args.size(); ++i) {
            const mir::Place payload{
                destination,
                {mir::Projection{mir::Projection::Kind::VariantPayload, MirLocalId{},
                                 data.alternative, static_cast<std::uint32_t>(i)}}};
            const hir::HirExpr& argument = hir_.expr(data.args[i]);
            mir::Operand value = lower_expr(data.args[i]);
            if (niche_some && i == 0) {
              mir::CheckNullStmt check;
              check.pointer = value;
              check.fail = emit_raise(types_.null_reference_exception_type(), expr.span,
                                      "null reference");
              emit(mir::Stmt{expr.span, std::move(check)});
            }
            // The payload store retained a freshly constructed managed temporary; release the
            // source shell now instead of leaving it to function teardown (which never runs for
            // a returned variant).
            const bool temporary =
                std::holds_alternative<hir::HirConstruct>(argument.data) ||
                std::holds_alternative<hir::HirCall>(argument.data) ||
                std::holds_alternative<hir::HirVariantConstruct>(argument.data) ||
                std::holds_alternative<hir::HirArrayLiteral>(argument.data);
            const bool release_source =
                temporary && managed_value(value.type) &&
                (types_.is_class(value.type) || types_.is_interface_value(value.type) ||
                 types_.is_delegate(value.type) || types_.is_dynamic_array(value.type)) &&
                std::holds_alternative<mir::Place>(value.value);
            const mir::Place source =
                release_source ? std::get<mir::Place>(value.value) : mir::Place{};
            const TypeId source_type = value.type;
            emit_member_store(payload, argument, std::move(value), expr.span);
            if (release_source) {
              emit(mir::Stmt{expr.span,
                             mir::ReleaseStmt{mir::Operand{source_type, source}}});
              emit(mir::Stmt{expr.span, mir::ClearStmt{source, source_type}});
            }
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirUnionLiteral>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt zero;
          zero.place = mir::Place{destination, {}};
          zero.rvalue = mir::ZeroRvalue{expr.type};
          emit(mir::Stmt{expr.span, std::move(zero)});

          mir::Place place{destination,
                           {mir::Projection{mir::Projection::Kind::Field, MirLocalId{},
                                            data.member}}};
          emit_member_init(place, data.value, expr.span);
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirArrayLiteral>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt zero;
          zero.place = mir::Place{destination, {}};
          zero.rvalue = mir::ZeroRvalue{expr.type};
          emit(mir::Stmt{expr.span, std::move(zero)});
          const MirLocalId index =
              data.elements.empty() ? MirLocalId{} : new_temp(types_.isize_type());
          for (std::size_t i = 0; i < data.elements.size(); ++i) {
            mir::AssignStmt store_index;
            store_index.place = mir::Place{index, {}};
            store_index.rvalue = mir::Operand{types_.isize_type(), mir::IntConstant{i}};
            emit(mir::Stmt{expr.span, std::move(store_index)});
            mir::Place element{destination,
                               {mir::Projection{mir::Projection::Kind::Index, index}}};
            emit_member_init(element, data.elements[i], expr.span);
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirMakeDynamic>) {
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::MakeDynamicStmt make;
          make.destination = destination;
          make.value = lower_expr(data.value);
          make.interface_type = types_.is_dynamic_interface(expr.type)
                                    ? types_.info(expr.type).element
                                    : expr.type;
          make.concrete = make.value.type;
          make.methods = data.methods;
          emit(mir::Stmt{expr.span, std::move(make)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirDynamicUpcast>) {
          mir::Operand receiver_value = lower_expr(data.value);
          const MirLocalId receiver = new_temp(receiver_value.type);
          function_->locals[receiver.value()].block_scoped = true;
          statement_temps_.push_back(receiver);
          mir::AssignStmt store;
          store.place = mir::Place{receiver, {}};
          store.rvalue = std::move(receiver_value);
          emit(mir::Stmt{expr.span, std::move(store)});
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::DynamicUpcastStmt upcast;
          upcast.receiver = receiver;
          upcast.destination = destination;
          upcast.target_interface = data.target_interface;
          emit(mir::Stmt{expr.span, std::move(upcast)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirDynamicIs>) {
          mir::Operand receiver_value = lower_expr(data.value);
          const MirLocalId receiver = new_temp(receiver_value.type);
          function_->locals[receiver.value()].block_scoped = true;
          statement_temps_.push_back(receiver);
          mir::AssignStmt store;
          store.place = mir::Place{receiver, {}};
          store.rvalue = std::move(receiver_value);
          emit(mir::Stmt{expr.span, std::move(store)});
          const MirLocalId destination = new_temp(types_.bool_type());
          mir::DynamicIsStmt test;
          test.receiver = receiver;
          test.concrete = data.concrete;
          test.destination = destination;
          emit(mir::Stmt{expr.span, std::move(test)});
          return copy_of(destination, types_.bool_type());
        } else if constexpr (std::is_same_v<T, hir::HirDynamicCast>) {
          mir::Operand receiver_value = lower_expr(data.value);
          const MirLocalId receiver = new_temp(receiver_value.type);
          function_->locals[receiver.value()].block_scoped = true;
          statement_temps_.push_back(receiver);
          mir::AssignStmt store;
          store.place = mir::Place{receiver, {}};
          store.rvalue = std::move(receiver_value);
          emit(mir::Stmt{expr.span, std::move(store)});
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::DynamicCastStmt cast;
          cast.receiver = receiver;
          cast.concrete = data.concrete;
          cast.destination = destination;
          cast.fail = emit_raise(types_.type_cast_exception_type(), expr.span,
                                 "type cast failed");
          emit(mir::Stmt{expr.span, std::move(cast)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirTypeInfoQuery>) {
          mir::Operand receiver_value = lower_expr(data.value);
          const MirLocalId receiver = new_temp(receiver_value.type);
          function_->locals[receiver.value()].block_scoped = true;
          statement_temps_.push_back(receiver);
          mir::AssignStmt store;
          store.place = mir::Place{receiver, {}};
          store.rvalue = std::move(receiver_value);
          emit(mir::Stmt{expr.span, std::move(store)});
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::TypeInfoQueryStmt query;
          query.receiver = receiver;
          query.destination = destination;
          query.query = static_cast<mir::TypeInfoQueryKind>(data.query);
          emit(mir::Stmt{expr.span, std::move(query)});
          uses_type_info_query_ = true;
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirDynamicTypeInfo>) {
          mir::Operand receiver_value = lower_expr(data.value);
          const MirLocalId receiver = new_temp(receiver_value.type);
          function_->locals[receiver.value()].block_scoped = true;
          statement_temps_.push_back(receiver);
          mir::AssignStmt store;
          store.place = mir::Place{receiver, {}};
          store.rvalue = std::move(receiver_value);
          emit(mir::Stmt{expr.span, std::move(store)});
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::TypeInfoQueryStmt query;
          query.receiver = receiver;
          query.destination = destination;
          query.query = mir::TypeInfoQueryKind::Dynamic;
          emit(mir::Stmt{expr.span, std::move(query)});
          uses_dynamic_type_info_ = true;
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirDynamicCall>) {
          // The receiver has its own dynamic type, not the call return type.
          mir::Operand receiver_value = lower_expr(data.receiver);
          const MirLocalId receiver = new_temp(receiver_value.type);
          function_->locals[receiver.value()].block_scoped = true;
          statement_temps_.push_back(receiver);
          mir::AssignStmt store;
          store.place = mir::Place{receiver, {}};
          store.rvalue = std::move(receiver_value);
          emit(mir::Stmt{expr.span, std::move(store)});
          if (null_checks_) {
            mir::CheckNullStmt null_check;
            null_check.pointer = copy_of(receiver, receiver_value.type);
            null_check.fail = emit_raise(types_.null_reference_exception_type(), expr.span, "null reference");
            emit(mir::Stmt{expr.span, std::move(null_check)});
          }

          std::vector<mir::Operand> args;
          ArgumentTransfers transfers;
          std::vector<mir::Operand> retain_before_call;
          // The declared modes decide ownership: a `ref`/`const ref` aggregate argument is
          // borrowed, only a by-value one is handed to the callee. Any conformance's
          // implementation mirrors the interface signature.
          const auto interface_parameter = [&](std::size_t index)
              -> const hir::HirLocal* {
            for (const hir::HirUnit::Conformance& conformance : hir_.conformances) {
              if (conformance.interface_type != data.interface_type ||
                  data.slot >= conformance.methods.size()) {
                continue;
              }
              const hir::HirFunction& method =
                  hir_.function(conformance.methods[data.slot]);
              const std::size_t param = index + 1;  // params[0] is the receiver
              if (param < method.params.size()) {
                return &method.locals[method.params[param].value()];
              }
            }
            return nullptr;
          };
          for (std::size_t index = 0; index < data.args.size(); ++index) {
            HirExprId arg = data.args[index];
            if (const auto* move = std::get_if<hir::HirMove>(&hir_.expr(arg).data)) {
              TypeId source_type = types_.error_type();
              mir::Place source = lower_place(move->place, &source_type, expr.span);
              args.push_back(mir::Operand{hir_.expr(arg).type, source});
              transfers.sources.emplace_back(std::move(source), source_type);
              continue;
            }
            mir::Operand operand = lower_expr(arg);
            const hir::HirLocal* parameter = interface_parameter(index);
            if (prepare_owned_aggregate_argument(parameter, operand, transfers)) {
              retain_before_call.push_back(
                  mir::Operand{operand.type, *std::get_if<mir::Place>(&operand.value)});
            }
            args.push_back(std::move(operand));
          }
          for (const mir::Operand& value : retain_before_call) {
            emit(mir::Stmt{expr.span, mir::RetainStmt{value}});
          }
          commit_argument_transfers(transfers);

          mir::DynamicCallStmt call;
          call.receiver = receiver;
          call.interface_type = data.interface_type;
          call.slot = data.slot;
          call.args = std::move(args);
          const auto clear_move_sources = [&]() {
            clear_moved_sources(transfers, expr.span);
          };
          if (types_.is_void(expr.type)) {
            emit(mir::Stmt{expr.span, std::move(call)});
            clear_move_sources();
            return void_operand(expr.type);
          }
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          call.has_destination = true;
          call.destination = destination;
          emit(mir::Stmt{expr.span, std::move(call)});
          clear_move_sources();
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirConstruct>) {
            return lower_expr_construct(expr, data);
        } else if constexpr (std::is_same_v<T, hir::HirZero>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::ZeroRvalue{expr.type};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirArrayData>) {
          mir::Operand array = lower_expr(data.value);
          if (null_checks_) {
            mir::CheckNullStmt check;
            check.pointer = array;
            check.fail = emit_raise(types_.null_reference_exception_type(), expr.span, "null reference");
            emit(mir::Stmt{expr.span, std::move(check)});
          }
          const MirLocalId destination = new_temp(expr.type);
          mir::ArrayElementAddressStmt address;
          address.array = std::move(array);
          address.index = mir::Operand{types_.isize_type(), mir::IntConstant{0}};
          address.element = types_.is_pointer(expr.type) ? types_.info(expr.type).element
                                                         : types_.error_type();
          address.destination = destination;
          emit(mir::Stmt{expr.span, std::move(address)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirAddressOf>) {
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, expr.span);
          const TypeId address_type = types_.pointer_to(place_type);
          const MirLocalId destination = new_temp(address_type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::AddressRvalue{std::move(place)};
          emit(mir::Stmt{expr.span, std::move(assign)});
          if (address_type != expr.type) {
            if (types_.const_compatible(address_type, expr.type)) {
              return mir::Operand{expr.type, mir::Place{destination, {}}};
            }
            const MirLocalId converted = new_temp(expr.type);
            mir::AssignStmt convert;
            convert.place = mir::Place{converted, {}};
            convert.rvalue = mir::CastRvalue{
                mir::Operand{address_type, mir::Place{destination, {}}}, expr.type,
                true};
            emit(mir::Stmt{expr.span, std::move(convert)});
            return copy_of(converted, expr.type);
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirDeref>) {
          mir::Operand pointer = lower_expr(data.pointer);
          const TypeId pointer_type = pointer.type;
          const MirLocalId pointer_local = new_temp(pointer.type);
          mir::AssignStmt store;
          store.place = mir::Place{pointer_local, {}};
          store.rvalue = std::move(pointer);
          emit(mir::Stmt{expr.span, std::move(store)});

          if (null_checks_) {
            mir::CheckNullStmt check;
            check.pointer = copy_of(pointer_local, pointer_type);
            check.fail = emit_raise(types_.null_reference_exception_type(), expr.span, "null reference");
            emit(mir::Stmt{expr.span, std::move(check)});
          }

          mir::Place place;
          place.local = pointer_local;
          place.projections.push_back(
              mir::Projection{mir::Projection::Kind::Deref, MirLocalId{}, 0});
          return mir::Operand{expr.type, std::move(place)};
        } else if constexpr (std::is_same_v<T, hir::HirAtomic>) {
          mir::AtomicStmt statement;
          switch (data.op) {
            case hir::AtomicOp::Load: statement.op = mir::AtomicOp::Load; break;
            case hir::AtomicOp::Store: statement.op = mir::AtomicOp::Store; break;
            case hir::AtomicOp::Swap: statement.op = mir::AtomicOp::Swap; break;
            case hir::AtomicOp::FetchAdd: statement.op = mir::AtomicOp::FetchAdd; break;
            case hir::AtomicOp::FetchSub: statement.op = mir::AtomicOp::FetchSub; break;
            case hir::AtomicOp::FetchAnd: statement.op = mir::AtomicOp::FetchAnd; break;
            case hir::AtomicOp::FetchOr: statement.op = mir::AtomicOp::FetchOr; break;
            case hir::AtomicOp::FetchXor: statement.op = mir::AtomicOp::FetchXor; break;
            case hir::AtomicOp::CompareExchange:
              statement.op = mir::AtomicOp::CompareExchange;
              break;
            case hir::AtomicOp::CompareExchangeWeak:
              statement.op = mir::AtomicOp::CompareExchangeWeak;
              break;
            case hir::AtomicOp::Fence: statement.op = mir::AtomicOp::Fence; break;
            case hir::AtomicOp::SpinHint: statement.op = mir::AtomicOp::SpinHint; break;
          }
          statement.value_type = data.value_type;
          statement.order =
              static_cast<mir::AtomicOrder>(static_cast<unsigned>(data.order));
          statement.failure_order =
              static_cast<mir::AtomicOrder>(static_cast<unsigned>(data.failure_order));
          if (data.address.valid()) statement.address = lower_expr(data.address);
          if (data.value.valid()) statement.value = lower_expr(data.value);
          if (data.has_expected) {
            TypeId expected_type = types_.error_type();
            statement.expected = lower_place(data.expected, &expected_type, expr.span);
            statement.has_expected = true;
          }
          const bool produces =
              data.op == hir::AtomicOp::Load || data.op == hir::AtomicOp::Swap ||
              data.op == hir::AtomicOp::FetchAdd || data.op == hir::AtomicOp::FetchSub ||
              data.op == hir::AtomicOp::FetchAnd || data.op == hir::AtomicOp::FetchOr ||
              data.op == hir::AtomicOp::FetchXor ||
              data.op == hir::AtomicOp::CompareExchange ||
              data.op == hir::AtomicOp::CompareExchangeWeak;
          if (!produces) {
            emit(mir::Stmt{expr.span, std::move(statement)});
            return void_operand(expr.type);
          }
          const MirLocalId destination = new_temp(expr.type);
          statement.destination = destination;
          statement.has_destination = true;
          emit(mir::Stmt{expr.span, std::move(statement)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirUnary>) {
          mir::Operand operand = lower_expr(data.operand);
          if (overflow_checks_ && data.op == UnaryOp::Negate &&
              types_.is_integer(expr.type) &&
              types_.is_signed_integer(expr.type)) {
            // Negation overflow is `0 - x` overflow (S04.5.R01).
            mir::CheckArithmeticStmt check;
            check.op = BinaryOp::Subtract;
            check.lhs = mir::Operand{expr.type, mir::IntConstant{0}};
            check.rhs = operand;
            check.fail = emit_raise(types_.arithmetic_exception_type(), expr.span,
                                    "signed integer overflow in negation");
            emit(mir::Stmt{expr.span, std::move(check)});
          }
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::UnaryRvalue{data.op, std::move(operand)};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirBinary>) {
            return lower_expr_binary(expr, data);
        } else if constexpr (std::is_same_v<T, hir::HirConditional>) {
            return lower_expr_conditional(expr, data);
        } else if constexpr (std::is_same_v<T, hir::HirCall>) {
            return lower_expr_call(expr, data);
        } else if constexpr (std::is_same_v<T, hir::HirDelegateEquals>) {
          const MirLocalId destination = new_temp(types_.bool_type());
          mir::DelegateEqualsStmt equals;
          equals.left = lower_expr(data.left);
          equals.right = lower_expr(data.right);
          equals.destination = destination;
          emit(mir::Stmt{expr.span, std::move(equals)});
          return copy_of(destination, types_.bool_type());
        } else if constexpr (std::is_same_v<T, hir::HirDelegateIsNull>) {
          const MirLocalId destination = new_temp(types_.bool_type());
          mir::DelegateIsNullStmt check;
          check.value = lower_expr(data.value);
          check.destination = destination;
          emit(mir::Stmt{expr.span, std::move(check)});
          return copy_of(destination, types_.bool_type());
        } else if constexpr (std::is_same_v<T, hir::HirDynamicLength>) {
          mir::Operand array = lower_expr(data.value);
          if (null_checks_) {
            mir::CheckNullStmt check;
            check.pointer = array;
            check.fail = emit_raise(types_.null_reference_exception_type(), expr.span, "null reference");
            emit(mir::Stmt{expr.span, std::move(check)});
          }
          const MirLocalId destination = new_temp(types_.isize_type());
          mir::DynamicLengthStmt length;
          length.value = std::move(array);
          length.destination = destination;
          emit(mir::Stmt{expr.span, std::move(length)});
          return copy_of(destination, types_.isize_type());
        } else if constexpr (std::is_same_v<T, hir::HirMakeCapturingDelegate>) {
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::MakeCapturingDelegateStmt make;
          make.function = data.function;
          make.env_type = data.env_type;
          for (HirExprId capture : data.captures) {
            make.captures.push_back(lower_expr(capture));
          }
          make.capture_moves = data.capture_moves;
          make.capture_hooks = data.capture_hooks;
          make.destination = destination;
          emit(mir::Stmt{expr.span, std::move(make)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirNewArray>) {
            return lower_expr_new_array(expr, data);
        } else if constexpr (std::is_same_v<T, hir::HirMakeDelegate>) {
          const MirLocalId destination = new_temp(expr.type);
          function_->locals[destination.value()].block_scoped = true;
          statement_temps_.push_back(destination);
          mir::MakeDelegateStmt make;
          make.value = lower_expr(data.value);
          make.destination = destination;
          make.source = data.source;
          emit(mir::Stmt{expr.span, std::move(make)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirFunctionValue>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::FunctionAddressRvalue{data.function, expr.type};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirIndirectCall>) {
          mir::Operand callee_value = lower_expr(data.callee);
          const TypeId callee_type = callee_value.type;
          const MirLocalId callee = new_temp(callee_type);
          const bool managed_callee = types_.is_delegate(callee_type);
          if (managed_callee) {
            // The callee copy owns an environment reference for the duration of the call.
            function_->locals[callee.value()].block_scoped = true;
            // Register the call-only temp so an unwind edge from the call also releases it.
            statement_temps_.push_back(callee);
          }
          mir::AssignStmt store_callee;
          store_callee.place = mir::Place{callee, {}};
          std::optional<mir::Place> callee_source;
          if (managed_callee) {
            if (auto* place = std::get_if<mir::Place>(&callee_value.value);
                place != nullptr && place->projections.empty() &&
                function_->locals[place->local.value()].is_temp) {
              // Move an rvalue callee (for example an immediately invoked lambda) into the
              // call-only temp; the call releases that reference afterwards.
              callee_source = *place;
              store_callee.moves = true;
            }
          }
          store_callee.rvalue = std::move(callee_value);
          emit(mir::Stmt{expr.span, std::move(store_callee)});
          if (callee_source.has_value()) {
            emit(mir::Stmt{expr.span,
                           mir::ClearStmt{*callee_source, callee_type}});
          }

          if (null_checks_ &&
              (types_.is_function_pointer(callee_type) ||
               types_.is_delegate(callee_type))) {
            mir::CheckNullStmt check;
            check.pointer = mir::Operand{callee_type, mir::Place{callee, {}}};
            check.fail = emit_raise(types_.null_reference_exception_type(), expr.span, "null reference");
            emit(mir::Stmt{expr.span, std::move(check)});
          }

          std::vector<mir::Operand> args;
          ArgumentTransfers transfers;
          std::vector<mir::Operand> retain_before_call;
          for (HirExprId arg : data.args) {
            if (const auto* move = std::get_if<hir::HirMove>(&hir_.expr(arg).data)) {
              TypeId source_type = types_.error_type();
              mir::Place source = lower_place(move->place, &source_type, expr.span);
              args.push_back(mir::Operand{hir_.expr(arg).type, source});
              transfers.sources.emplace_back(std::move(source), source_type);
              continue;
            }
            mir::Operand operand = lower_expr(arg);
            // Ref-mode callable parameters arrive as pointer operands from the call builder;
            // by-value aggregate arguments keep the owned-value transfer path.
            hir::HirLocal parameter{};
            parameter.type = hir_.expr(arg).type;
            parameter.mode = hir::ParamMode::Value;
            if (prepare_owned_aggregate_argument(&parameter, operand, transfers)) {
              retain_before_call.push_back(
                  mir::Operand{operand.type, *std::get_if<mir::Place>(&operand.value)});
            }
            const TypeId arg_base = types_.unqualified(operand.type);
            if (const auto* place = std::get_if<mir::Place>(&operand.value);
                place != nullptr && place->projections.empty() &&
                place->local.valid() &&
                place->local.value() < function_->locals.size() &&
                types_.is_struct(arg_base) &&
                contains_user_destructor(operand.type)) {
              // A manual-lifecycle temporary (call result or `$hook` copy/move temporary)
              // is handed to the callee by value; transfer it so the caller's temp
              // cleanup does not destroy the value the callee owns.
              const std::uint32_t id = place->local.value();
              const InternedString local_name = function_->locals[id].name;
              const std::string_view temp_name =
                  local_name.valid() ? interner_.view(local_name) : std::string_view{};
              const bool hook_temp =
                  temp_name.rfind("$hook", 0) == 0 || temp_name.rfind("$mhook", 0) == 0;
              if (function_->locals[id].is_temp || hook_temp) {
                transfer_argument_temporary(transfers, *place,
                                            function_->locals[id].type);
              }
            }
            args.push_back(std::move(operand));
          }
          for (const mir::Operand& value : retain_before_call) {
            emit(mir::Stmt{expr.span, mir::RetainStmt{value}});
          }
          commit_argument_transfers(transfers);
          const auto clear_move_sources = [&]() {
            clear_moved_sources(transfers, expr.span);
          };

          mir::IndirectCallStmt call;
          call.callee = mir::Operand{callee_type, mir::Place{callee, {}}};
          call.args = std::move(args);
          if (types_.is_void(expr.type)) {
            emit(mir::Stmt{expr.span, std::move(call)});
            clear_move_sources();
            if (managed_callee) {
              emit(mir::Stmt{expr.span, mir::ReleaseStmt{mir::Operand{
                                             callee_type, mir::Place{callee, {}}}}});
              emit(mir::Stmt{expr.span, mir::ClearStmt{mir::Place{callee, {}}, callee_type}});
            }
            return void_operand(expr.type);
          }
          const MirLocalId destination = new_temp(expr.type);
          call.has_destination = true;
          call.destination = destination;
          emit(mir::Stmt{expr.span, std::move(call)});
          clear_move_sources();
          if (managed_callee) {
            emit(mir::Stmt{expr.span, mir::ReleaseStmt{mir::Operand{
                                           callee_type, mir::Place{callee, {}}}}});
            emit(mir::Stmt{expr.span, mir::ClearStmt{mir::Place{callee, {}}, callee_type}});
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirGlobalAddress>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::GlobalAddressRvalue{data.name, data.base_type, expr.type};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirExternRead>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::ExternGlobalRvalue{data.name, expr.type};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirStringLiteral>) {
          // Literal construction goes through the prelude factory, so the compiler never
          // depends on the library layout (S13.4.R02.8).
          const std::string_view text = interner_.view(data.value);
          const MirLocalId destination = new_temp(expr.type);
          mir::CallStmt call;
          call.callee = data.factory;
          call.args.push_back(mir::Operand{
              types_.pointer_to(types_.const_type(types_.char_type())),
              mir::CStringConstant{data.value}});
          call.args.push_back(mir::Operand{types_.isize_type(),
                                           mir::IntConstant{text.size()}});
          call.has_destination = true;
          call.destination = mir::Place{destination, {}};
          emit(mir::Stmt{expr.span, std::move(call)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirQuestion>) {
            return lower_expr_question(expr, data);
        } else if constexpr (std::is_same_v<T, hir::HirWeakUpgrade>) {
          const MirLocalId destination = new_temp(expr.type);
          mir::WeakUpgradeStmt upgrade;
          upgrade.destination = destination;
          upgrade.weak = lower_expr(data.value);
          upgrade.fail = BlockId{};
          upgrade.throwing = false;
          emit(mir::Stmt{expr.span, std::move(upgrade)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirWeakUpgradeOption>) {
            return lower_expr_weak_upgrade_option(expr, data);
        } else if constexpr (std::is_same_v<T, hir::HirMove>) {
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, expr.span);
          return mir::Operand{expr.type, std::move(place)};
        } else if constexpr (std::is_same_v<T, hir::HirAddressOfRead>) {
          TypeId place_type = types_.error_type();
          mir::Place place = lower_place(data.place, &place_type, expr.span);
          const TypeId address_type = types_.pointer_to(place_type);
          const MirLocalId destination = new_temp(address_type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::AddressRvalue{std::move(place)};
          emit(mir::Stmt{expr.span, std::move(assign)});
          if (address_type != expr.type) {
            if (types_.const_compatible(address_type, expr.type)) {
              return mir::Operand{expr.type, mir::Place{destination, {}}};
            }
            const MirLocalId converted = new_temp(expr.type);
            mir::AssignStmt convert;
            convert.place = mir::Place{converted, {}};
            convert.rvalue = mir::CastRvalue{
                mir::Operand{address_type, mir::Place{destination, {}}}, expr.type,
                true};
            emit(mir::Stmt{expr.span, std::move(convert)});
            return copy_of(converted, expr.type);
          }
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirConvert>) {
          mir::Operand operand = lower_expr(data.value);
          if (types_.const_compatible(operand.type, expr.type)) {
            // Const-only conversions have the same representation; no runtime cast.
            return mir::Operand{expr.type, std::move(operand.value)};
          }
          if (types_.is_weak(expr.type) && types_.is_class(operand.type)) {
            // Strong-to-weak is a representation-preserving view; ownership is handled by
            // the destination (weak_retain/weak_release), not by a temporary.
            return mir::Operand{expr.type, std::move(operand.value)};
          }
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::CastRvalue{std::move(operand), expr.type, false};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else if constexpr (std::is_same_v<T, hir::HirCast>) {
          mir::Operand operand = lower_expr(data.value);
          if (types_.is_float(hir_.expr(data.value).type) &&
              types_.is_integer(expr.type)) {
            mir::CheckFloatToIntStmt check;
            check.value = operand;
            check.to = expr.type;
            check.fail = emit_raise(types_.arithmetic_exception_type(), expr.span,
                                    "float-to-integer conversion out of range");
            emit(mir::Stmt{expr.span, std::move(check)});
          }
          if (types_.is_enum(expr.type) && types_.is_integer(hir_.expr(data.value).type)) {
            // S03.3.R02.3: an integer cast to an enum must name one of its variant values.
            mir::CheckEnumValueStmt check;
            check.value = operand;
            check.enum_type = expr.type;
            check.fail = emit_raise(types_.type_cast_exception_type(), expr.span,
                                    "integer value does not name an enum variant");
            emit(mir::Stmt{expr.span, std::move(check)});
          }
          const MirLocalId destination = new_temp(expr.type);
          mir::AssignStmt assign;
          assign.place = mir::Place{destination, {}};
          assign.rvalue = mir::CastRvalue{std::move(operand), expr.type, true,
                                          data.array_adopt};
          emit(mir::Stmt{expr.span, std::move(assign)});
          return copy_of(destination, expr.type);
        } else {
          internal("unhandled HIR expression in MIR lowering");
        }
      },
      expr.data);
}

}  // namespace muc
