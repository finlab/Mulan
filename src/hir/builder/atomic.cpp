// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      std.atomic builtin calls and Atomic<T> method interception
// not:       predicates (atomic_traits.cpp), MIR lowering, codegen
// pass:      sema → hir
// concept:   atomic operations

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace muc {

using namespace hir_detail;

namespace {

int atomic_order_strength(hir::AtomicOrder order) {
  return static_cast<int>(order);
}

bool load_order_allowed(hir::AtomicOrder order) {
  return order == hir::AtomicOrder::Relaxed || order == hir::AtomicOrder::Acquire ||
         order == hir::AtomicOrder::SeqCst;
}

bool store_order_allowed(hir::AtomicOrder order) {
  return order == hir::AtomicOrder::Relaxed || order == hir::AtomicOrder::Release ||
         order == hir::AtomicOrder::SeqCst;
}

bool fence_order_allowed(hir::AtomicOrder order) {
  return order == hir::AtomicOrder::Acquire || order == hir::AtomicOrder::Release ||
         order == hir::AtomicOrder::AcqRel || order == hir::AtomicOrder::SeqCst;
}

// S16.1.R05 / atomic-api §3: failure may be Relaxed/Acquire/SeqCst and must not be
// stronger than success (Relaxed < Acquire < Release < AcqRel < SeqCst).
bool failure_order_allowed(hir::AtomicOrder success, hir::AtomicOrder failure) {
  if (failure != hir::AtomicOrder::Relaxed && failure != hir::AtomicOrder::Acquire &&
      failure != hir::AtomicOrder::SeqCst) {
    return false;
  }
  return atomic_order_strength(failure) <= atomic_order_strength(success);
}

bool is_fetch_kind(std::string_view name) {
  return name == "fetch_add" || name == "fetch_sub" || name == "fetch_and" ||
         name == "fetch_or" || name == "fetch_xor";
}

// `value_args` is parallel to `type_args`: type arguments occupy null entries.
bool has_value_arguments(const ast::CallExpr& call) {
  for (const ast::Expr* value : call.value_args) {
    if (value != nullptr) return true;
  }
  return false;
}

}  // namespace

std::optional<HirBuilder::BuiltinKind> HirBuilder::atomic_builtin_kind_for(
    std::string_view name) const {
  if (name == "atomic_load") return BuiltinKind::AtomicLoad;
  if (name == "atomic_store") return BuiltinKind::AtomicStore;
  if (name == "atomic_swap") return BuiltinKind::AtomicSwap;
  if (name == "atomic_fetch_add") return BuiltinKind::AtomicFetchAdd;
  if (name == "atomic_fetch_sub") return BuiltinKind::AtomicFetchSub;
  if (name == "atomic_fetch_and") return BuiltinKind::AtomicFetchAnd;
  if (name == "atomic_fetch_or") return BuiltinKind::AtomicFetchOr;
  if (name == "atomic_fetch_xor") return BuiltinKind::AtomicFetchXor;
  if (name == "atomic_compare_exchange") return BuiltinKind::AtomicCompareExchange;
  if (name == "atomic_compare_exchange_weak") return BuiltinKind::AtomicCompareExchangeWeak;
  if (name == "atomic_fence") return BuiltinKind::AtomicFence;
  if (name == "spin_hint") return BuiltinKind::SpinHint;
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::atomic_element_type(TypeId type) const {
  if (!types_.valid(type)) return std::nullopt;
  const TypeId base = types_.unqualified(type);
  const auto origin = generic_type_origins_.find(base.value());
  if (origin == generic_type_origins_.end() || origin->second.name != "Atomic") {
    return std::nullopt;
  }
  if (origin->second.unit >= programs_.size() || programs_[origin->second.unit] == nullptr ||
      programs_[origin->second.unit]->unit_name != "std.atomic") {
    return std::nullopt;
  }
  const auto args = generic_instance_args_.find(base.value());
  if (args == generic_instance_args_.end() || args->second.type_arguments.size() != 1) {
    return std::nullopt;
  }
  return args->second.type_arguments[0];
}

bool HirBuilder::is_memory_order_type(TypeId type) const {
  if (!types_.valid(type)) return false;
  const TypeId base = types_.unqualified(type);
  if (!types_.is_enum(base) || types_.name(base) != "MemoryOrder") return false;
  const auto unit = type_decl_units_.find(base.value());
  if (unit == type_decl_units_.end()) return false;
  if (unit->second >= programs_.size() || programs_[unit->second] == nullptr) return false;
  return programs_[unit->second]->unit_name == "std.atomic";
}

std::optional<hir::AtomicOrder> HirBuilder::atomic_order_argument(
    const ast::Expr* expression, Span span) {
  if (expression == nullptr) {
    error(span, DiagId::SemaArgumentCount, "missing atomic memory order argument");
    return std::nullopt;
  }
  const auto constant = eval_manifest(*expression);
  if (!constant.has_value() || constant->kind != ManifestConstant::Kind::Integer) {
    error(expression->span, DiagId::SemaNotConstant,
          "atomic memory order must be a compile-time constant 'MemoryOrder'");
    return std::nullopt;
  }
  if (!is_memory_order_type(constant->type)) {
    error(expression->span, DiagId::SemaTypeMismatch,
          "atomic memory order argument must have type 'MemoryOrder'");
    return std::nullopt;
  }
  if (constant->integer < 0 || constant->integer > 4) {
    error(expression->span, DiagId::AtomicUnsupported, "invalid MemoryOrder value");
    return std::nullopt;
  }
  return static_cast<hir::AtomicOrder>(constant->integer);
}

HirExprId HirBuilder::build_builtin_atomic(const ast::CallExpr& call, BuiltinKind kind,
                                           Span span) {
  if (kind == BuiltinKind::SpinHint) {
    if (!call.args.empty() || !call.type_args.empty() || has_value_arguments(call)) {
      error(span, DiagId::SemaArgumentCount, "'spin_hint' takes no arguments");
      return make_error(span);
    }
    hir::HirAtomic op;
    op.op = hir::AtomicOp::SpinHint;
    return unit_.add_expr(types_.void_type(), span, op);
  }
  if (unsafe_depth_ == 0) {
    error(span, DiagId::SemaUnsafeRequired,
          "atomic primitives require an 'unsafe' block");
    return make_error(span);
  }
  for (InternedString name : call.arg_names) {
    if (name.valid()) {
      error(span, DiagId::SemaUnsupported, "atomic operations do not take named arguments");
      return make_error(span);
    }
  }
  if (kind == BuiltinKind::AtomicFence) {
    if (!call.type_args.empty() || has_value_arguments(call) || call.args.size() != 1) {
      error(span, DiagId::SemaArgumentCount, "'atomic_fence' expects (MemoryOrder order)");
      return make_error(span);
    }
    const auto order = atomic_order_argument(call.args[0], span);
    if (!order.has_value()) return make_error(span);
    if (!fence_order_allowed(*order)) {
      error(span, DiagId::AtomicUnsupported,
            "atomic_fence requires Acquire, Release, AcqRel, or SeqCst");
      return make_error(span);
    }
    hir::HirAtomic op;
    op.op = hir::AtomicOp::Fence;
    op.order = *order;
    return unit_.add_expr(types_.void_type(), span, op);
  }

  const bool is_load = kind == BuiltinKind::AtomicLoad;
  const bool is_store = kind == BuiltinKind::AtomicStore;
  const bool is_swap = kind == BuiltinKind::AtomicSwap;
  const bool is_fetch = kind == BuiltinKind::AtomicFetchAdd ||
                        kind == BuiltinKind::AtomicFetchSub ||
                        kind == BuiltinKind::AtomicFetchAnd ||
                        kind == BuiltinKind::AtomicFetchOr ||
                        kind == BuiltinKind::AtomicFetchXor;
  const bool is_cas = kind == BuiltinKind::AtomicCompareExchange ||
                      kind == BuiltinKind::AtomicCompareExchangeWeak;
  const bool weak = kind == BuiltinKind::AtomicCompareExchangeWeak;
  const std::size_t expected_args =
      is_load ? 2 : is_store ? 3 : (is_swap || is_fetch) ? 3 : is_cas ? 5 : 0;
  if (expected_args == 0 || call.args.size() != expected_args) {
    error(span, DiagId::SemaArgumentCount, "wrong argument count for atomic primitive");
    return make_error(span);
  }
  if (call.type_args.size() > 1 || has_value_arguments(call)) {
    error(span, DiagId::SemaArgumentCount,
          "atomic primitives take at most one type argument");
    return make_error(span);
  }

  TypeId operand_type = types_.error_type();
  const bool explicit_type = call.type_args.size() == 1;
  if (explicit_type) {
    operand_type = lower_type(*call.type_args[0]);
    if (types_.is_error(operand_type)) return make_error(span);
  }

  const HirExprId address = build_expr(*call.args[0], TypeId{});
  const TypeId address_type = unit_.expr(address).type;
  if (types_.is_error(address_type)) return make_error(span);
  if (!types_.is_pointer(address_type)) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch,
          "atomic operation requires a pointer address");
    return make_error(span);
  }
  const TypeId element = types_.info(address_type).element;
  if (explicit_type) {
    if (types_.is_error(element) ||
        types_.unqualified(element) != types_.unqualified(operand_type)) {
      error(call.args[0]->span, DiagId::SemaTypeMismatch,
            "atomic address does not point to the requested type");
      return make_error(span);
    }
  } else {
    operand_type = types_.unqualified(element);
  }
  if (!type_atomic_scalar(operand_type)) {
    error(span, DiagId::AtomicUnsupported,
          "atomic operation requires an atomic_scalar operand type");
    return make_error(span);
  }
  if (is_fetch && !type_atomic_integer(operand_type)) {
    error(span, DiagId::AtomicUnsupported,
          "atomic fetch operations require an atomic_integer operand type");
    return make_error(span);
  }
  if (!is_load && types_.is_const(element)) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch,
          "atomic mutation requires a mutable 'T*' address");
    return make_error(span);
  }

  hir::HirAtomic op;
  op.value_type = operand_type;
  op.address = address;
  if (is_load) {
    op.op = hir::AtomicOp::Load;
  } else if (is_store) {
    op.op = hir::AtomicOp::Store;
  } else if (is_swap) {
    op.op = hir::AtomicOp::Swap;
  } else if (is_fetch) {
    op.op = kind == BuiltinKind::AtomicFetchAdd   ? hir::AtomicOp::FetchAdd
            : kind == BuiltinKind::AtomicFetchSub ? hir::AtomicOp::FetchSub
            : kind == BuiltinKind::AtomicFetchAnd ? hir::AtomicOp::FetchAnd
            : kind == BuiltinKind::AtomicFetchOr  ? hir::AtomicOp::FetchOr
                                                  : hir::AtomicOp::FetchXor;
  } else {
    op.op = weak ? hir::AtomicOp::CompareExchangeWeak : hir::AtomicOp::CompareExchange;
    op.weak = weak;
  }

  if (is_cas) {
    const HirExprId desired = build_expr(*call.args[2], operand_type);
    if (types_.is_error(unit_.expr(desired).type)) return make_error(span);
    if (types_.unqualified(unit_.expr(desired).type) !=
        types_.unqualified(operand_type)) {
      error(call.args[2]->span, DiagId::SemaTypeMismatch, "atomic CAS value type mismatch");
      return make_error(span);
    }
    const std::optional<hir::HirPlace> expected_place = resolve_place(*call.args[1]);
    if (!expected_place.has_value()) {
      error(call.args[1]->span, DiagId::SemaTypeMismatch,
            "atomic compare_exchange expects a mutable lvalue for 'expected'");
      return make_error(span);
    }
    const TypeId expected_type = place_type(*expected_place);
    if (types_.is_error(expected_type)) return make_error(span);
    if (types_.unqualified(expected_type) != types_.unqualified(operand_type)) {
      error(call.args[1]->span, DiagId::SemaTypeMismatch, "atomic CAS expected type mismatch");
      return make_error(span);
    }
    if (place_is_const(*expected_place) || types_.is_const(expected_type)) {
      error(call.args[1]->span, DiagId::SemaConstAssignment,
            "atomic compare_exchange 'expected' must be mutable");
      return make_error(span);
    }
    check_moved_place(*expected_place, span);
    op.expected = *expected_place;
    op.has_expected = true;
    op.value = desired;
    const auto success = atomic_order_argument(call.args[3], span);
    const auto failure = atomic_order_argument(call.args[4], span);
    if (!success.has_value() || !failure.has_value()) return make_error(span);
    if (!failure_order_allowed(*success, *failure)) {
      error(span, DiagId::AtomicUnsupported,
            "atomic compare_exchange failure order is invalid for the success order");
      return make_error(span);
    }
    op.order = *success;
    op.failure_order = *failure;
    return unit_.add_expr(types_.bool_type(), span, op);
  }

  if (!is_load) {
    const std::size_t value_index = is_store ? 1 : 1;
    const HirExprId value = build_expr(*call.args[value_index], operand_type);
    if (types_.is_error(unit_.expr(value).type)) return make_error(span);
    if (types_.unqualified(unit_.expr(value).type) != types_.unqualified(operand_type)) {
      error(call.args[value_index]->span, DiagId::SemaTypeMismatch,
            "atomic value type mismatch");
      return make_error(span);
    }
    op.value = value;
  }
  const std::size_t order_index = is_load ? 1 : 2;
  const auto order = atomic_order_argument(call.args[order_index], span);
  if (!order.has_value()) return make_error(span);
  if (is_load && !load_order_allowed(*order)) {
    error(span, DiagId::AtomicUnsupported,
          "atomic load requires Relaxed, Acquire, or SeqCst");
    return make_error(span);
  }
  if (is_store && !store_order_allowed(*order)) {
    error(span, DiagId::AtomicUnsupported,
          "atomic store requires Relaxed, Release, or SeqCst");
    return make_error(span);
  }
  op.order = *order;
  if (is_store) return unit_.add_expr(types_.void_type(), span, op);
  return unit_.add_expr(operand_type, span, op);
}

std::optional<HirExprId> HirBuilder::build_atomic_method_call(
    const ast::CallExpr& call, const ast::FieldExpr& member, const hir::HirPlace& receiver,
    TypeId receiver_type, Span span) {
  const std::optional<TypeId> element = atomic_element_type(receiver_type);
  if (!element.has_value()) return std::nullopt;
  const TypeId operand_type = *element;
  const std::string_view name = interner_.view(member.field);
  const bool is_load = name == "load";
  const bool is_store = name == "store";
  const bool is_swap = name == "swap";
  const bool is_cas = name == "compare_exchange";
  const bool is_fetch = is_fetch_kind(name);
  if (!is_load && !is_store && !is_swap && !is_cas && !is_fetch) return std::nullopt;
  for (InternedString arg_name : call.arg_names) {
    if (arg_name.valid()) {
      error(span, DiagId::SemaUnsupported, "atomic methods do not take named arguments");
      return make_error(span);
    }
  }
  if (!call.type_args.empty() || has_value_arguments(call)) {
    error(span, DiagId::SemaTypeMismatch, "atomic methods are not generic");
    return make_error(span);
  }
  if (!type_atomic_scalar(operand_type)) {
    error(span, DiagId::AtomicUnsupported,
          "atomic operation requires an atomic_scalar operand type");
    return make_error(span);
  }
  if (is_fetch && !type_atomic_integer(operand_type)) {
    error(span, DiagId::AtomicUnsupported,
          "atomic fetch operations require an atomic_integer operand type");
    return make_error(span);
  }
  const std::size_t expected_args =
      is_load ? 1 : (is_store || is_swap || is_fetch) ? 2 : 4;
  if (call.args.size() != expected_args) {
    error(span, DiagId::SemaArgumentCount,
          "method '" + std::string(name) + "' expects " +
              std::to_string(expected_args) + " argument(s), got " +
              std::to_string(call.args.size()));
    return make_error(span);
  }
  const TypeInfo& info = types_.info(types_.unqualified(receiver_type));
  if (info.fields.empty()) return std::nullopt;
  hir::HirPlace storage = receiver;
  storage.projections.push_back(hir::HirProjection{hir::HirProjection::Kind::Field,
                                                   HirExprId{}, 0});
  const HirExprId address = unit_.add_expr(
      types_.pointer_to(operand_type), member.base != nullptr ? member.base->span : span,
      hir::HirAddressOf{storage});

  hir::HirAtomic op;
  op.value_type = operand_type;
  op.address = address;
  if (is_load) {
    op.op = hir::AtomicOp::Load;
    const auto order = atomic_order_argument(call.args[0], span);
    if (!order.has_value()) return make_error(span);
    if (!load_order_allowed(*order)) {
      error(span, DiagId::AtomicUnsupported,
            "atomic load requires Relaxed, Acquire, or SeqCst");
      return make_error(span);
    }
    op.order = *order;
    return unit_.add_expr(operand_type, span, op);
  }
  if (is_cas) {
    const std::optional<hir::HirPlace> expected_place = resolve_place(*call.args[0]);
    if (!expected_place.has_value()) {
      error(call.args[0]->span, DiagId::SemaTypeMismatch,
            "compare_exchange expects a mutable lvalue for 'expected'");
      return make_error(span);
    }
    const TypeId expected_type = place_type(*expected_place);
    if (types_.is_error(expected_type)) return make_error(span);
    if (types_.unqualified(expected_type) != types_.unqualified(operand_type)) {
      error(call.args[0]->span, DiagId::SemaTypeMismatch, "CAS expected type mismatch");
      return make_error(span);
    }
    if (place_is_const(*expected_place) || types_.is_const(expected_type)) {
      error(call.args[0]->span, DiagId::SemaConstAssignment,
            "compare_exchange 'expected' must be mutable");
      return make_error(span);
    }
    check_moved_place(*expected_place, span);
    const HirExprId desired = build_expr(*call.args[1], operand_type);
    if (types_.is_error(unit_.expr(desired).type)) return make_error(span);
    if (types_.unqualified(unit_.expr(desired).type) !=
        types_.unqualified(operand_type)) {
      error(call.args[1]->span, DiagId::SemaTypeMismatch, "CAS desired type mismatch");
      return make_error(span);
    }
    const auto success = atomic_order_argument(call.args[2], span);
    const auto failure = atomic_order_argument(call.args[3], span);
    if (!success.has_value() || !failure.has_value()) return make_error(span);
    if (!failure_order_allowed(*success, *failure)) {
      error(span, DiagId::AtomicUnsupported,
            "compare_exchange failure order is invalid for the success order");
      return make_error(span);
    }
    op.op = hir::AtomicOp::CompareExchange;
    op.weak = false;
    op.order = *success;
    op.failure_order = *failure;
    op.expected = *expected_place;
    op.has_expected = true;
    op.value = desired;
    return unit_.add_expr(types_.bool_type(), span, op);
  }
  const HirExprId value = build_expr(*call.args[0], operand_type);
  if (types_.is_error(unit_.expr(value).type)) return make_error(span);
  if (types_.unqualified(unit_.expr(value).type) != types_.unqualified(operand_type)) {
    error(call.args[0]->span, DiagId::SemaTypeMismatch, "atomic value type mismatch");
    return make_error(span);
  }
  const auto order = atomic_order_argument(call.args[1], span);
  if (!order.has_value()) return make_error(span);
  op.order = *order;
  op.value = value;
  if (is_store) {
    if (!store_order_allowed(*order)) {
      error(span, DiagId::AtomicUnsupported,
            "atomic store requires Relaxed, Release, or SeqCst");
      return make_error(span);
    }
    op.op = hir::AtomicOp::Store;
    return unit_.add_expr(types_.void_type(), span, op);
  }
  if (is_swap) {
    op.op = hir::AtomicOp::Swap;
    return unit_.add_expr(operand_type, span, op);
  }
  op.op = name == "fetch_add"   ? hir::AtomicOp::FetchAdd
          : name == "fetch_sub" ? hir::AtomicOp::FetchSub
          : name == "fetch_and" ? hir::AtomicOp::FetchAnd
          : name == "fetch_or"  ? hir::AtomicOp::FetchOr
                                : hir::AtomicOp::FetchXor;
  return unit_.add_expr(operand_type, span, op);
}

}  // namespace muc
