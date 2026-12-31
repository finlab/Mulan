// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      operand, rvalue, unary, binary, and cast lowering
// not:       statement and aggregate lowering
// pass:      codegen
// concept:   LLVM code generation

#include "codegen/codegen_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <llvm/Analysis/CGSCCPassManager.h>
#include <llvm/Analysis/LoopAnalysisManager.h>
#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/Config/llvm-config.h>
#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Verifier.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/OptimizationLevel.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/Alignment.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Triple.h>

namespace muc {
namespace codegen_detail {

  llvm::ConstantInt* Generator::int_constant(llvm::Type* storage, std::uint64_t value) {
    const unsigned bits = storage->getIntegerBitWidth();
    if (bits < 64) value &= (std::uint64_t{1} << bits) - 1;
    return llvm::cast<llvm::ConstantInt>(llvm::ConstantInt::get(storage, value));
  }


  llvm::Value* Generator::operand(llvm::IRBuilder<>& builder, const mir::Operand& value) {
    return std::visit(
        [&](const auto& data) -> llvm::Value* {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::Place>) {
            TypeId niche_type;
            mir::Place niche_payload;
            if (niche_variant_tag_place(data, niche_type, niche_payload)) {
              return emit_niche_tag(builder, niche_type,
                                    place_address(builder, niche_payload));
            }
            return builder.CreateLoad(type(value.type), place_address(builder, data));
          } else if constexpr (std::is_same_v<T, mir::IntConstant>) {
            return int_constant(type(value.type), data.value);
          } else if constexpr (std::is_same_v<T, mir::FloatConstant>) {
            return llvm::ConstantFP::get(type(value.type), data.value);
          } else if constexpr (std::is_same_v<T, mir::BoolConstant>) {
            return llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), data.value ? 1 : 0);
          } else if constexpr (std::is_same_v<T, mir::CharConstant>) {
            return llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), data.value);
          } else if constexpr (std::is_same_v<T, mir::NullConstant>) {
            return llvm::Constant::getNullValue(type(value.type));
          } else if constexpr (std::is_same_v<T, mir::CStringConstant>) {
            return builder.CreateGlobalString(
                std::string(interner_.view(data.value)), ".muc.cstr", 0,
                module_.get());
          } else {
            fail("internal: void operand reached codegen");
            return nullptr;
          }
        },
        value.value);
  }


  std::uint64_t Generator::large_aggregate_bytes(TypeId type) const {
    const TypeId base = types_.unqualified(type);
    switch (types_.kind(base)) {
      case TypeKind::Array:
      case TypeKind::Struct:
      case TypeKind::Union:
      case TypeKind::Variant: {
        const std::uint64_t bytes = (types_.info(base).bits + 7) / 8;
        // LLVM's SelectionDAG crashes on large aggregate loads/stores (observed from
        // 65535-byte fields upward); route large aggregates through memcpy/memset.
        return bytes >= 4096 ? bytes : 0;
      }
      default: return 0;
    }
  }


  llvm::Value* Generator::rvalue(llvm::IRBuilder<>& builder, const mir::Rvalue& value) {    return std::visit(
        [&](const auto& data) -> llvm::Value* {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::Operand>) {
            return operand(builder, data);
          } else if constexpr (std::is_same_v<T, mir::UnaryRvalue>) {
            llvm::Value* inner = operand(builder, data.operand);
            if (inner == nullptr) return nullptr;
            return lower_unary(builder, data.op, inner, data.operand.type);
          } else if constexpr (std::is_same_v<T, mir::BinaryRvalue>) {
            llvm::Value* lhs = operand(builder, data.lhs);
            llvm::Value* rhs = operand(builder, data.rhs);
            if (lhs == nullptr || rhs == nullptr) return nullptr;
            return lower_binary(builder, data.op, lhs, rhs, data.lhs.type, data.rhs.type);
          } else if constexpr (std::is_same_v<T, mir::AddressRvalue>) {
            return place_address(builder, data.place);
          } else if constexpr (std::is_same_v<T, mir::FunctionAddressRvalue>) {
            return llvm_functions_.at(data.function.value());
          } else if constexpr (std::is_same_v<T, mir::GlobalAddressRvalue>) {
            return extern_global(data.name, data.base_type);
          } else if constexpr (std::is_same_v<T, mir::ExternGlobalRvalue>) {
            return builder.CreateLoad(type(data.type),
                                      extern_global(data.name, data.type));
          } else if constexpr (std::is_same_v<T, mir::ZeroRvalue>) {
            return llvm::Constant::getNullValue(type(data.type));
          } else {
            // Static arrays decay to a pointer of their storage (S17.1.R03.1): the cast
            // yields the array address instead of a loaded aggregate value.
            if (types_.kind(data.operand.type) == TypeKind::Array &&
                types_.is_pointer(data.to)) {
              if (const auto* place = std::get_if<mir::Place>(&data.operand.value)) {
                return place_address(builder, *place);
              }
            }
            llvm::Value* inner = operand(builder, data.operand);
            if (inner == nullptr) return nullptr;
            return lower_cast(builder, inner, data.operand.type, data.to);
          }
        },
        value);
  }


  llvm::Value* Generator::lower_unary(llvm::IRBuilder<>& builder, UnaryOp op, llvm::Value* value,
                           TypeId type_id) {
    llvm::Type* llvm_type = type(type_id);
    switch (op) {
      case UnaryOp::Positive: return value;
      case UnaryOp::Negate:
        if (is_float(type_id)) return builder.CreateFNeg(value);
        return builder.CreateSub(llvm::ConstantInt::get(llvm_type, 0), value);
      case UnaryOp::BitNot:
        return builder.CreateXor(value, llvm::ConstantInt::getSigned(llvm_type, -1));
      case UnaryOp::LogicalNot:
        return builder.CreateXor(value, llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 1));
      case UnaryOp::AddressOf:
      case UnaryOp::Deref:
      case UnaryOp::Move:
        fail("internal: unsupported unary operator reached codegen");
        return nullptr;
    }
    return nullptr;
  }


  llvm::Value* Generator::compare(llvm::IRBuilder<>& builder, BinaryOp op, llvm::Value* lhs,
                       llvm::Value* rhs, TypeId operand_type) {
    llvm::Value* comparison = nullptr;
    if (is_float(operand_type)) {
      llvm::CmpInst::Predicate predicate = llvm::CmpInst::FCMP_OEQ;
      switch (op) {
        case BinaryOp::Less: predicate = llvm::CmpInst::FCMP_OLT; break;
        case BinaryOp::LessEqual: predicate = llvm::CmpInst::FCMP_OLE; break;
        case BinaryOp::Greater: predicate = llvm::CmpInst::FCMP_OGT; break;
        case BinaryOp::GreaterEqual: predicate = llvm::CmpInst::FCMP_OGE; break;
        case BinaryOp::Equal: predicate = llvm::CmpInst::FCMP_OEQ; break;
        case BinaryOp::NotEqual: predicate = llvm::CmpInst::FCMP_UNE; break;
        default: break;
      }
      comparison = builder.CreateFCmp(predicate, lhs, rhs);
    } else {
      const bool signed_operands = is_signed(operand_type);
      llvm::CmpInst::Predicate predicate = llvm::CmpInst::ICMP_EQ;
      switch (op) {
        case BinaryOp::Less:
          predicate = signed_operands ? llvm::CmpInst::ICMP_SLT : llvm::CmpInst::ICMP_ULT;
          break;
        case BinaryOp::LessEqual:
          predicate = signed_operands ? llvm::CmpInst::ICMP_SLE : llvm::CmpInst::ICMP_ULE;
          break;
        case BinaryOp::Greater:
          predicate = signed_operands ? llvm::CmpInst::ICMP_SGT : llvm::CmpInst::ICMP_UGT;
          break;
        case BinaryOp::GreaterEqual:
          predicate = signed_operands ? llvm::CmpInst::ICMP_SGE : llvm::CmpInst::ICMP_UGE;
          break;
        case BinaryOp::Equal: predicate = llvm::CmpInst::ICMP_EQ; break;
        case BinaryOp::NotEqual: predicate = llvm::CmpInst::ICMP_NE; break;
        default: break;
      }
      comparison = builder.CreateICmp(predicate, lhs, rhs);
    }
    // bool is stored as one byte with values 0/1.
    return builder.CreateZExt(comparison, llvm::Type::getInt8Ty(context_));
  }


  llvm::Value* Generator::lower_binary(llvm::IRBuilder<>& builder, BinaryOp op, llvm::Value* lhs,
                            llvm::Value* rhs, TypeId lhs_type, TypeId rhs_type) {
    if (op == BinaryOp::Subtract && types_.is_pointer(lhs_type) &&
        types_.is_pointer(rhs_type)) {
      llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
      llvm::Value* left = builder.CreatePtrToInt(lhs, i64);
      llvm::Value* right = builder.CreatePtrToInt(rhs, i64);
      const std::uint64_t element_bits = types_.info(types_.info(lhs_type).element).bits;
      if (element_bits == 0) {
        // The front end rejects element difference for zero-sized pointees; keep the
        // backend defensive instead of dividing by the old implicit 1-byte fallback.
        return llvm::ConstantInt::get(type(types_.isize_type()), 0);
      }
      const std::uint64_t element_size = (element_bits + 7) / 8;
      llvm::Value* bytes = builder.CreateSub(left, right);
      llvm::Value* count = builder.CreateSDiv(
          bytes, llvm::ConstantInt::get(i64, element_size));
      return builder.CreateIntCast(count, type(types_.isize_type()), true);
    }
    if ((op == BinaryOp::Add || op == BinaryOp::Subtract) && types_.is_pointer(lhs_type) &&
        types_.is_integer(rhs_type)) {
      const TypeId element = types_.info(lhs_type).element;
      llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
      llvm::Value* index = builder.CreateIntCast(rhs, i64, is_signed(rhs_type));
      if (op == BinaryOp::Subtract) {
        llvm::Value* zero = llvm::ConstantInt::get(i64, 0);
        index = builder.CreateSub(zero, index);
      }
      return builder.CreateInBoundsGEP(type(element), lhs, index);
    }
    if (op == BinaryOp::Add && types_.is_integer(lhs_type) && types_.is_pointer(rhs_type)) {
      const TypeId element = types_.info(rhs_type).element;
      llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
      llvm::Value* index = builder.CreateIntCast(lhs, i64, is_signed(lhs_type));
      return builder.CreateInBoundsGEP(type(element), rhs, index);
    }
    if (types_.is_interface_value(lhs_type) &&
        (op == BinaryOp::Equal || op == BinaryOp::NotEqual)) {
      llvm::Value* left_data = builder.CreateExtractValue(lhs, {0});
      llvm::Value* right_data = builder.CreateExtractValue(rhs, {0});
      llvm::Value* equal = builder.CreateICmp(
          op == BinaryOp::Equal ? llvm::CmpInst::ICMP_EQ : llvm::CmpInst::ICMP_NE,
          left_data, right_data);
      return builder.CreateZExt(equal, llvm::Type::getInt8Ty(context_));
    }
    const TypeId operand_type = lhs_type;
    const bool floating = is_float(operand_type);
    // Defined shift semantics: the count is masked to the operand width. Debug builds
    // still reject invalid counts before this point; release builds rely on the mask.
    const std::uint64_t operand_bits = types_.info(operand_type).bits;
    const auto shift_count = [&]() -> llvm::Value* {
      llvm::Value* count = rhs;
      if (count->getType() != lhs->getType()) {
        count = builder.CreateIntCast(count, lhs->getType(), false);
      }
      return builder.CreateAnd(
          count, llvm::ConstantInt::get(lhs->getType(), operand_bits - 1));
    };
    switch (op) {
      case BinaryOp::Add: return floating ? builder.CreateFAdd(lhs, rhs) : builder.CreateAdd(lhs, rhs);
      case BinaryOp::Subtract:
        return floating ? builder.CreateFSub(lhs, rhs) : builder.CreateSub(lhs, rhs);
      case BinaryOp::Multiply:
        return floating ? builder.CreateFMul(lhs, rhs) : builder.CreateMul(lhs, rhs);
      case BinaryOp::Divide:
        if (floating) return builder.CreateFDiv(lhs, rhs);
        return is_signed(operand_type) ? builder.CreateSDiv(lhs, rhs) : builder.CreateUDiv(lhs, rhs);
      case BinaryOp::Remainder:
        if (floating) return builder.CreateFRem(lhs, rhs);
        return is_signed(operand_type) ? builder.CreateSRem(lhs, rhs) : builder.CreateURem(lhs, rhs);
      case BinaryOp::BitOr: return builder.CreateOr(lhs, rhs);
      case BinaryOp::BitXor: return builder.CreateXor(lhs, rhs);
      case BinaryOp::BitAnd: return builder.CreateAnd(lhs, rhs);
      case BinaryOp::ShiftLeft: return builder.CreateShl(lhs, shift_count());
      case BinaryOp::ShiftRight:
        return is_signed(operand_type) ? builder.CreateAShr(lhs, shift_count())
                                      : builder.CreateLShr(lhs, shift_count());
      case BinaryOp::LogicalOr: return builder.CreateOr(lhs, rhs);
      case BinaryOp::LogicalAnd: return builder.CreateAnd(lhs, rhs);
      case BinaryOp::Less:
      case BinaryOp::LessEqual:
      case BinaryOp::Greater:
      case BinaryOp::GreaterEqual:
      case BinaryOp::Equal:
      case BinaryOp::NotEqual: return compare(builder, op, lhs, rhs, operand_type);
    }
    return nullptr;
  }


  llvm::Value* Generator::lower_cast(llvm::IRBuilder<>& builder, llvm::Value* value, TypeId from,
                          TypeId to) {
    if (from == to) return value;
    // Function pointers share the opaque pointer representation; a cast only changes the
    // signature the programmer promises to call through.
    if (types_.is_function_pointer(from) && types_.is_function_pointer(to)) return value;
    if (types_.is_null(from)) return value;  // the null constant is already a pointer
    // Same LLVM representation: this covers const removal on aggregates and other casts
    // that only change qualifiers.
    if (type(from) == type(to)) return value;
    if (types_.is_weak(to) && types_.is_class(from)) return value;  // same pointer
    if (types_.is_weak(from) && types_.is_class(to)) return value;
    // Internal std.mem.array_from_block adoption: both are opaque pointers.
    if (types_.is_pointer(from) && types_.is_dynamic_array(to)) return value;
    const TypeInfo& source = types_.info(from);
    const TypeInfo& destination = types_.info(to);
    llvm::Type* target_type = type(to);

    if (types_.is_pointer(to)) {
      if (types_.is_pointer(from)) return value;  // opaque pointers: no bitcast needed
      if (types_.is_integer(from)) return builder.CreateIntToPtr(value, target_type);
      fail("internal: unsupported pointer conversion reached codegen");
      return nullptr;
    }
    if (types_.is_pointer(from)) {
      if (types_.is_integer(to)) return builder.CreatePtrToInt(value, target_type);
      fail("internal: unsupported pointer conversion reached codegen");
      return nullptr;
    }
    if (types_.is_float(from) && types_.is_float(to)) {
      if (destination.bits > source.bits) return builder.CreateFPExt(value, target_type);
      if (destination.bits < source.bits) return builder.CreateFPTrunc(value, target_type);
      return value;
    }
    if (types_.is_float(from) && types_.is_integer(to)) {
      return types_.is_signed_integer(to) ? builder.CreateFPToSI(value, target_type)
                                          : builder.CreateFPToUI(value, target_type);
    }
    const bool from_integer = types_.is_integer(from) || types_.is_enum(from);
    const bool to_integer = types_.is_integer(to) || types_.is_enum(to);
    const bool from_signed = is_signed(from);
    if (from_integer && types_.is_float(to)) {
      return from_signed ? builder.CreateSIToFP(value, target_type)
                         : builder.CreateUIToFP(value, target_type);
    }
    if (from_integer && to_integer) {
      if (destination.bits > source.bits) {
        return from_signed ? builder.CreateSExt(value, target_type)
                           : builder.CreateZExt(value, target_type);
      }
      if (destination.bits == source.bits) return value;
      return builder.CreateTrunc(value, target_type);
    }
    fail("internal: unsupported conversion reached codegen");
    return nullptr;
  }

}  // namespace codegen_detail
}  // namespace muc
