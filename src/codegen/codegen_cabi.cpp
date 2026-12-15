// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      C ABI classification and call coercions
// not:       expression lowering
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
#include <llvm/IR/Instructions.h>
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

  [[nodiscard]] bool Generator::c_abi_windows() const {
    return target_.os == Os::Windows && target_.arch == Arch::X86_64;
  }


  [[nodiscard]] std::uint64_t Generator::bytes_of(const TypeInfo& info) {
    return (info.bits + 7) / 8;
  }


  void Generator::merge_sysv(Generator::SysvClass& destination, Generator::SysvClass source) {
    if (source == SysvClass::None) return;
    if (destination == SysvClass::None) {
      destination = source;
      return;
    }
    if (destination == SysvClass::Integer || source == SysvClass::Integer) {
      destination = SysvClass::Integer;
    }
  }


  void Generator::mark_sysv(std::uint64_t offset, std::uint64_t size, Generator::SysvClass cls,
                 std::array<Generator::SysvClass, 2>& chunks, bool& memory) const {
    if (size == 0) return;
    if (offset + size > 16) {
      memory = true;
      return;
    }
    const std::uint64_t first = offset / 8;
    const std::uint64_t last = (offset + size - 1) / 8;
    if (last > 1) {
      memory = true;
      return;
    }
    for (std::uint64_t index = first; index <= last; ++index) {
      merge_sysv(chunks[index], cls);
    }
  }


  void Generator::classify_sysv(TypeId id, std::uint64_t base, std::array<Generator::SysvClass, 2>& chunks,
                     bool& memory) const {
    if (memory) return;
    const TypeInfo& info = types_.info(id);
    if (types_.is_float(id)) {
      mark_sysv(base, bytes_of(info), SysvClass::Sse, chunks, memory);
      return;
    }
    if (types_.is_integer(id) || types_.is_pointer(id) || types_.is_enum(id) ||
        types_.is_bool(id)) {
      mark_sysv(base, bytes_of(info), SysvClass::Integer, chunks, memory);
      return;
    }
    switch (types_.kind(id)) {
      case TypeKind::Array: {
        const std::uint64_t element_bytes = bytes_of(types_.info(info.element));
        if (info.length == 0 || element_bytes == 0) return;
        const std::uint64_t total = element_bytes * info.length;
        if (total > 16 || base + total > 16) {
          memory = true;
          return;
        }
        for (std::uint64_t index = 0; index < info.length; ++index) {
          classify_sysv(info.element, base + index * element_bytes, chunks, memory);
          if (memory) return;
        }
        return;
      }
      case TypeKind::Union: {
        std::array<SysvClass, 2> merged{SysvClass::None, SysvClass::None};
        for (const StructField& field : info.fields) {
          std::array<SysvClass, 2> local{SysvClass::None, SysvClass::None};
          bool local_memory = false;
          classify_sysv(field.type, base, local, local_memory);
          if (local_memory) {
            memory = true;
            return;
          }
          for (std::size_t index = 0; index < merged.size(); ++index) {
            merge_sysv(merged[index], local[index]);
          }
        }
        for (std::size_t index = 0; index < chunks.size(); ++index) {
          merge_sysv(chunks[index], merged[index]);
        }
        return;
      }
      case TypeKind::Struct: {
        if (info.packed) {
          memory = true;
          return;
        }
        for (const StructField& field : info.fields) {
          const std::uint64_t field_offset = base + field.offset;
          const TypeInfo& field_info = types_.info(field.type);
          if (field_info.align > 1 && field_offset % field_info.align != 0) {
            memory = true;
            return;
          }
          classify_sysv(field.type, field_offset, chunks, memory);
          if (memory) return;
        }
        return;
      }
      default:
        memory = true;
        return;
    }
  }


  [[nodiscard]] Generator::CAggregate Generator::sysv_aggregate(TypeId id) const {
    const std::uint64_t bytes = bytes_of(types_.info(id));
    if (bytes == 0) return CAggregate::None;
    if (bytes > 16) return CAggregate::ByRef;
    std::array<SysvClass, 2> chunks{SysvClass::None, SysvClass::None};
    bool memory = false;
    classify_sysv(id, 0, chunks, memory);
    if (memory) return CAggregate::ByRef;
    const SysvClass first = chunks[0];
    const SysvClass second = chunks[1];
    if (first == SysvClass::None && second == SysvClass::None) return CAggregate::None;
    if (first == SysvClass::None || second == SysvClass::None) {
      const SysvClass only = first == SysvClass::None ? second : first;
      return only == SysvClass::Integer ? CAggregate::Int : CAggregate::Sse;
    }
    if (first == SysvClass::Integer && second == SysvClass::Integer) {
      return CAggregate::IntPair;
    }
    if (first == SysvClass::Sse && second == SysvClass::Sse) {
      return CAggregate::SsePair;
    }
    return first == SysvClass::Integer ? CAggregate::IntSse : CAggregate::SseInt;
  }


  [[nodiscard]] llvm::Type* Generator::sysv_coerce_type(TypeId id) {
    const std::uint64_t bytes = bytes_of(types_.info(id));
    std::array<SysvClass, 2> chunks{SysvClass::None, SysvClass::None};
    bool memory = false;
    classify_sysv(id, 0, chunks, memory);
    std::vector<llvm::Type*> types;
    for (std::size_t index = 0; index < chunks.size(); ++index) {
      if (chunks[index] == SysvClass::None) continue;
      const std::uint64_t size = std::min<std::uint64_t>(8, bytes - index * 8);
      if (chunks[index] == SysvClass::Integer) {
        types.push_back(llvm::Type::getIntNTy(context_, static_cast<unsigned>(size * 8)));
      } else {
        types.push_back(size <= 4 ? llvm::Type::getFloatTy(context_)
                                  : llvm::Type::getDoubleTy(context_));
      }
    }
    if (types.size() == 1) return types.front();
    return llvm::StructType::get(context_, types);
  }


  bool Generator::collect_hfa(TypeId id, std::vector<TypeId>& leaves) const {
    if (types_.is_float(id)) {
      leaves.push_back(id);
      return leaves.size() <= 4;
    }
    const TypeInfo& info = types_.info(id);
    if (types_.kind(id) == TypeKind::Array) {
      if (info.length == 0 || info.length > 4) return false;
      for (std::uint64_t index = 0; index < info.length; ++index) {
        if (!collect_hfa(info.element, leaves)) return false;
      }
      return true;
    }
    if (types_.kind(id) == TypeKind::Struct && !info.packed) {
      for (const StructField& field : info.fields) {
        if (!collect_hfa(field.type, leaves)) return false;
      }
      return true;
    }
    return false;
  }


  [[nodiscard]] bool Generator::aapcs_hfa(TypeId id, std::uint32_t& count) const {
    std::vector<TypeId> leaves;
    if (!collect_hfa(id, leaves) || leaves.empty() || leaves.size() > 4) return false;
    const TypeId base = leaves.front();
    if (!types_.is_float(base)) return false;
    for (TypeId leaf : leaves) {
      if (leaf != base) return false;
    }
    if (bytes_of(types_.info(id)) != leaves.size() * bytes_of(types_.info(base))) {
      return false;
    }
    count = static_cast<std::uint32_t>(leaves.size());
    return true;
  }


  [[nodiscard]] llvm::Type* Generator::hfa_type(TypeId id) {
    std::vector<TypeId> leaves;
    collect_hfa(id, leaves);
    if (leaves.empty()) return type(id);
    if (leaves.size() == 1) return type(leaves.front());
    std::vector<llvm::Type*> fields;
    fields.reserve(leaves.size());
    for (TypeId leaf : leaves) fields.push_back(type(leaf));
    return llvm::StructType::get(context_, fields);
  }


  [[nodiscard]] Generator::CAggregate Generator::aapcs_aggregate(TypeId id) const {
    std::uint32_t hfa_count = 0;
    if (aapcs_hfa(id, hfa_count)) return CAggregate::Hfa;
    const std::uint64_t bytes = bytes_of(types_.info(id));
    if (bytes == 0) return CAggregate::None;
    if (bytes > 16) return CAggregate::ByRef;
    return bytes <= 8 ? CAggregate::Int : CAggregate::IntPair;
  }


  [[nodiscard]] Generator::CAggregate Generator::c_aggregate(TypeId type_id) const {
    const TypeKind kind = types_.kind(type_id);
    if (kind != TypeKind::Struct && kind != TypeKind::Union &&
        kind != TypeKind::Array) {
      return CAggregate::None;
    }
    // Zero-sized aggregates are rejected at the C ABI boundary (00 decision 107);
    // keep the codegen path consistent on every target as a defensive measure.
    const std::uint64_t bytes = bytes_of(types_.info(type_id));
    if (bytes == 0) return CAggregate::None;
    if (c_abi_windows()) {
      // MS x64 passes/returns only 1/2/4/8-byte aggregates in registers; any other size
      // (3/5/6/7) uses a pointer (S17.2).
      return (bytes == 1 || bytes == 2 || bytes == 4 || bytes == 8) ? CAggregate::Int
                                                                    : CAggregate::ByRef;
    }
    if (target_.os == Os::Windows) return CAggregate::None;
    if (target_.arch == Arch::X86_64) return sysv_aggregate(type_id);
    if (target_.arch == Arch::AArch64) return aapcs_aggregate(type_id);
    return CAggregate::None;
  }


  [[nodiscard]] llvm::Type* Generator::coerce_int_type(TypeId type_id) {
    return llvm::Type::getIntNTy(
        context_, static_cast<unsigned>(bytes_of(types_.info(type_id)) * 8));
  }


  [[nodiscard]] llvm::Type* Generator::coerce_type(TypeId type_id) {
    switch (c_aggregate(type_id)) {
      case CAggregate::Int: return coerce_int_type(type_id);
      case CAggregate::IntPair: {
        llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
        return llvm::StructType::get(context_, {i64, i64});
      }
      case CAggregate::Sse:
      case CAggregate::SsePair:
      case CAggregate::IntSse:
      case CAggregate::SseInt: return sysv_coerce_type(type_id);
      case CAggregate::Hfa: return hfa_type(type_id);
      default: return type(type_id);
    }
  }


  void Generator::add_c_abi_call_attrs(llvm::CallBase* call, TypeId return_type,
                            const std::vector<TypeId>& arg_types,
                            unsigned first_index) {
    unsigned index = first_index;
    if (c_aggregate(return_type) == CAggregate::ByRef) {
      call->addParamAttr(
          index, llvm::Attribute::getWithStructRetType(context_, type(return_type)));
      ++index;
    }
    for (TypeId arg_type : arg_types) {
      if (c_aggregate(arg_type) == CAggregate::ByRef &&
          target_.arch == Arch::X86_64) {
        call->addParamAttr(
            index, llvm::Attribute::getWithByValType(context_, type(arg_type)));
      }
      ++index;
    }
  }


  llvm::AllocaInst* Generator::entry_alloca(llvm::IRBuilder<>& builder, llvm::Type* ty,
                                            std::uint32_t align) {
    llvm::AllocaInst* slot = builder.CreateAlloca(ty);
    llvm::BasicBlock& entry_block = builder.GetInsertBlock()->getParent()->getEntryBlock();
    slot->removeFromParent();
    slot->insertInto(&entry_block, entry_block.getFirstInsertionPt());
    if (align != 0) slot->setAlignment(llvm::Align(align));
    return slot;
  }


  llvm::Value* Generator::promote_vararg(llvm::IRBuilder<>& builder, llvm::Value* value, TypeId type_id) {
    if (types_.is_float(type_id) && types_.info(type_id).bits == 32) {
      return builder.CreateFPExt(value, llvm::Type::getDoubleTy(context_));
    }
    // C default argument promotions: _Bool widens to int (0/1).
    if (types_.is_bool(type_id)) {
      return builder.CreateZExt(value, llvm::Type::getInt32Ty(context_));
    }
    const bool small_integer =
        (types_.is_integer(type_id) || types_.is_enum(type_id)) &&
        types_.info(type_id).bits < 32;
    if (small_integer) {
      llvm::Type* target = llvm::Type::getInt32Ty(context_);
      const bool signed_value = types_.is_enum(type_id)
                                    ? types_.is_signed_enum(type_id)
                                    : types_.is_signed_integer(type_id);
      return signed_value ? builder.CreateSExt(value, target)
                          : builder.CreateZExt(value, target);
    }
    return value;
  }


  std::pair<llvm::Value*, llvm::Value*> Generator::load_rc_counts(llvm::IRBuilder<>& builder,
                                                       llvm::Value* pointer) {
    llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
    llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
    llvm::Value* word = builder.CreateLoad(i64, pointer);
    llvm::Value* strong = builder.CreateTrunc(word, i32);
    llvm::Value* weak = builder.CreateTrunc(
        builder.CreateLShr(word, llvm::ConstantInt::get(i64, 32)), i32);
    return {strong, weak};
  }


  llvm::Value* Generator::rc_fetch_add(llvm::IRBuilder<>& builder, llvm::Value* address,
                                       llvm::Value* delta) {
    llvm::Type* i64 = builder.getInt64Ty();
    if (atomic_counts_) {
      return builder.CreateAtomicRMW(llvm::AtomicRMWInst::Add, address, delta,
                                     llvm::MaybeAlign(8),
                                     llvm::AtomicOrdering::SequentiallyConsistent);
    }
    llvm::Value* previous = builder.CreateAlignedLoad(i64, address, llvm::MaybeAlign(8));
    builder.CreateAlignedStore(builder.CreateAdd(previous, delta), address,
                               llvm::MaybeAlign(8));
    return previous;
  }


  llvm::Value* Generator::pack_rc_counts(llvm::IRBuilder<>& builder, llvm::Value* strong,
                              llvm::Value* weak) {
    llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
    llvm::Value* strong64 = builder.CreateZExt(strong, i64);
    llvm::Value* weak64 =
        builder.CreateShl(builder.CreateZExt(weak, i64), llvm::ConstantInt::get(i64, 32));
    return builder.CreateOr(strong64, weak64);
  }

}  // namespace codegen_detail
}  // namespace muc
