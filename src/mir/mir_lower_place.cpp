// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      place lowering
// not:       expression lowering
// pass:      lower
// concept:   MIR lowering

#include "mir/mir_lower.hpp"

#include <cassert>
#include <functional>
#include <stdexcept>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>

namespace muc {

namespace {



}  // namespace

mir::Place MirLowering::lower_place(const hir::HirPlace& place, TypeId* out_type, Span span) {
  mir::Place lowered;
  lowered.local = MirLocalId{place.local.value()};
  TypeId type = function_->locals.at(place.local.value()).type;
  const auto lower_dynamic_index = [&](HirExprId index_expr) -> MirLocalId {
    const MirLocalId index = new_temp(types_.isize_type());
    mir::AssignStmt store_index;
    store_index.place = mir::Place{index, {}};
    store_index.rvalue = lower_expr(index_expr);
    emit(mir::Stmt{span, std::move(store_index)});
    return index;
  };
  const auto check_dimension = [&](const MirLocalId index) {
    const MirLocalId dimension = new_temp(types_.isize_type());
    mir::DynamicLengthStmt dim;
    dim.value = mir::Operand{type, lowered};
    dim.destination = dimension;
    emit(mir::Stmt{span, std::move(dim)});
    mir::CheckBoundsStmt check;
    check.index = copy_of(index, types_.isize_type());
    check.has_dynamic_length = true;
    check.length_operand =
        mir::Operand{types_.isize_type(), mir::Place{dimension, {}}};
    check.array = lowered;
    check.fail = emit_raise(
        types_.index_exception_type(), span,
        "index %lld out of bounds for length %lld",
        {check.index, check.length_operand});
    emit(mir::Stmt{span, std::move(check)});
  };
  for (std::size_t p = 0; p < place.projections.size(); ++p) {
    const hir::HirProjection& projection = place.projections[p];
    if (projection.kind == hir::HirProjection::Kind::Index &&
        types_.is_elements(type)) {
      const MirLocalId index = lower_dynamic_index(projection.index);
      if (bounds_checks_) {
        mir::Place len_place = lowered;
        len_place.projections.push_back(
            mir::Projection{mir::Projection::Kind::Field, MirLocalId{}, 1});
        const MirLocalId length = new_temp(types_.isize_type());
        mir::AssignStmt copy_length;
        copy_length.place = mir::Place{length, {}};
        copy_length.rvalue = mir::Operand{types_.isize_type(), len_place};
        emit(mir::Stmt{span, std::move(copy_length)});
        mir::CheckBoundsStmt check;
        check.index = copy_of(index, types_.isize_type());
        check.has_dynamic_length = true;
        check.length_operand =
            mir::Operand{types_.isize_type(), mir::Place{length, {}}};
        check.array = lowered;
        check.fail = emit_raise(
            types_.index_exception_type(), span,
            "index %lld out of bounds for length %lld",
            {check.index, check.length_operand});
        emit(mir::Stmt{span, std::move(check)});
      }
      lowered.projections.push_back(
          mir::Projection{mir::Projection::Kind::Field, MirLocalId{}, 0});
      type = types_.info(type).fields[0].type;
      lowered.projections.push_back(
          mir::Projection{mir::Projection::Kind::PtrIndex, index, 0});
      lowered.projections.back().trusted = true;
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::Index &&
        types_.kind(type) == TypeKind::DynamicArray) {
      // RC arrays are one-dimensional; a row is a static array element reached by the next
      // `[i]` (decision 2026-12-05).
      if (null_checks_) {
        mir::CheckNullStmt check;
        check.pointer = mir::Operand{type, lowered};
        check.fail = emit_raise(types_.null_reference_exception_type(), span,
                                "null reference");
        emit(mir::Stmt{span, std::move(check)});
      }
      const MirLocalId index = lower_dynamic_index(projection.index);
      if (bounds_checks_) check_dimension(index);
      lowered.projections.push_back(
          mir::Projection{mir::Projection::Kind::DynamicIndex, index, 0});
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::Index) {
      if (types_.kind(type) != TypeKind::Array) internal("index projection on a non-array");
      const std::uint64_t length = types_.info(type).length;

      const MirLocalId index = new_temp(types_.isize_type());
      mir::AssignStmt store_index;
      store_index.place = mir::Place{index, {}};
      store_index.rvalue = lower_expr(projection.index);
      emit(mir::Stmt{span, std::move(store_index)});

      if (bounds_checks_) {
        mir::CheckBoundsStmt check;
        check.index = copy_of(index, types_.isize_type());
        check.length = length;
        check.array = lowered;
        check.fail = emit_raise(
            types_.index_exception_type(), span,
            "index %lld out of bounds for length %lld",
            {check.index,
             mir::Operand{types_.isize_type(), mir::IntConstant{length}}});
        emit(mir::Stmt{span, std::move(check)});
      }

      lowered.projections.push_back(
          mir::Projection{mir::Projection::Kind::Index, index, 0});
      type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::Deref ||
               projection.kind == hir::HirProjection::Kind::PtrIndex) {
      const bool is_class_deref = types_.is_class(type);
      if (!types_.is_pointer(type) && !is_class_deref) {
        internal("deref projection on a non-pointer");
      }
      // A method receiver (`this`) is non-null by contract: call sites check the receiver
      // before the call, and constructors/destructors run on live objects. Skipping the
      // check keeps null-failure cleanup paths from dereferencing a null receiver.
      const bool receiver_only =
          lowered.projections.empty() && lowered.local.valid() &&
          lowered.local.value() < function_->locals.size() &&
          function_->locals[lowered.local.value()].is_receiver;
      if (null_checks_ && !receiver_only) {
        mir::CheckNullStmt null_check;
        null_check.pointer = mir::Operand{type, lowered};
        null_check.fail = emit_raise(types_.null_reference_exception_type(), span,
                                     "null reference");
        emit(mir::Stmt{span, std::move(null_check)});
      }

      if (projection.kind == hir::HirProjection::Kind::PtrIndex) {
        const MirLocalId index = new_temp(types_.isize_type());
        mir::AssignStmt store_index;
        store_index.place = mir::Place{index, {}};
        store_index.rvalue = lower_expr(projection.index);
        emit(mir::Stmt{span, std::move(store_index)});
        lowered.projections.push_back(
            mir::Projection{mir::Projection::Kind::PtrIndex, index, 0});
        lowered.projections.back().trusted = projection.trusted;
      } else {
        lowered.projections.push_back(
            mir::Projection{mir::Projection::Kind::Deref, MirLocalId{}, 0});
        lowered.projections.back().trusted = projection.trusted;
      }
      if (!is_class_deref) type = types_.info(type).element;
    } else if (projection.kind == hir::HirProjection::Kind::VariantTag) {
      if (types_.kind(type) != TypeKind::Variant) internal("tag projection on a non-variant");
      lowered.projections.push_back(
          mir::Projection{mir::Projection::Kind::VariantTag, MirLocalId{}, 0, 0});
      type = types_.int_type();
    } else if (projection.kind == hir::HirProjection::Kind::VariantPayload) {
      if (types_.kind(type) != TypeKind::Variant) {
        internal("payload projection on a non-variant");
      }
      const TypeInfo& info = types_.info(type);
      if (projection.field >= info.alternatives.size() ||
          projection.payload_index >= info.alternatives[projection.field].payload.size()) {
        internal("variant payload index out of range");
      }
      lowered.projections.push_back(mir::Projection{mir::Projection::Kind::VariantPayload,
                                                    MirLocalId{}, projection.field,
                                                    projection.payload_index});
      type = info.alternatives[projection.field].payload[projection.payload_index];
    } else {
      if (types_.kind(type) != TypeKind::Struct && types_.kind(type) != TypeKind::Union &&
          types_.kind(type) != TypeKind::Class) {
        internal("field projection on a non-aggregate");
      }
      const TypeInfo& info = types_.info(type);
      if (projection.field >= info.fields.size()) internal("field index out of range");
      lowered.projections.push_back(mir::Projection{mir::Projection::Kind::Field, MirLocalId{},
                                                    projection.field});
      type = info.fields[projection.field].type;
    }
  }
  *out_type = type;
  return lowered;
}
}  // namespace muc
