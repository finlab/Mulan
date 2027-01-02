// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      statement and terminator lowering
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
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/InlineAsm.h>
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

  void Generator::lower_stmt(llvm::IRBuilder<>& builder, const mir::Stmt& statement) {
    set_debug_location(builder, statement.span);
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::AssignStmt>) {
            TypeId assigned_type = types_.error_type();
            if (const auto* zero = std::get_if<mir::ZeroRvalue>(&data.rvalue)) {
              assigned_type = zero->type;
            } else if (const auto* source = std::get_if<mir::Operand>(&data.rvalue)) {
              assigned_type = source->type;
            }
            if (const std::uint64_t bytes = large_aggregate_bytes(assigned_type);
                bytes != 0) {
              const llvm::Align align(std::max<std::uint64_t>(
                  1, types_.info(types_.unqualified(assigned_type)).align));
              llvm::Value* address = place_address(builder, data.place);
              if (std::holds_alternative<mir::ZeroRvalue>(data.rvalue)) {
                builder.CreateMemSet(address, builder.getInt8(0), bytes, align);
                return;
              }
              if (const auto* source = std::get_if<mir::Operand>(&data.rvalue)) {
                if (const auto* source_place = std::get_if<mir::Place>(&source->value)) {
                  llvm::Value* source_address = place_address(builder, *source_place);
                  builder.CreateMemMove(address, align, source_address, align, bytes);
                  return;
                }
              }
            }
            llvm::Value* value = rvalue(builder, data.rvalue);
            if (value != nullptr) {
              TypeId niche_type;
              mir::Place niche_payload;
              if (niche_variant_tag_place(data.place, niche_type, niche_payload)) {
                // Tagless Option: storing None (0) clears the payload; Some (1) leaves the
                // payload for the following payload store.
                llvm::Value* address = place_address(builder, niche_payload);
                llvm::Type* storage = type(niche_type);
                llvm::Value* current = builder.CreateLoad(storage, address);
                llvm::Value* zero = llvm::Constant::getNullValue(storage);
                llvm::Value* is_none = builder.CreateICmpEQ(
                    value, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0));
                builder.CreateStore(builder.CreateSelect(is_none, zero, current), address);
              } else {
                llvm::Value* address = place_address(builder, data.place);
                builder.CreateStore(value, address);
              }
            }
          } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
            llvm::Value* address = place_address(builder, data.place);
            if (const std::uint64_t bytes = large_aggregate_bytes(data.type); bytes != 0) {
              const llvm::Align align(std::max<std::uint64_t>(
                  1, types_.info(types_.unqualified(data.type)).align));
              builder.CreateMemSet(address, builder.getInt8(0), bytes, align);
            } else {
              builder.CreateStore(llvm::Constant::getNullValue(type(data.type)), address);
            }
          } else if constexpr (std::is_same_v<T, mir::CheckBoundsStmt>) {
            llvm::Value* index = operand(builder, data.index);
            llvm::Type* index_type = type(types_.isize_type());
            llvm::Value* negative =
                builder.CreateICmpSLT(index, llvm::ConstantInt::get(index_type, 0));
            llvm::Value* length = data.has_dynamic_length
                                      ? operand(builder, data.length_operand)
                                      : llvm::ConstantInt::get(index_type, data.length);
            llvm::Value* too_large = builder.CreateICmpSGE(index, length);
            llvm::Value* failed = builder.CreateOr(negative, too_large);
            branch_on_failure(builder, failed, data.fail);
          } else if constexpr (std::is_same_v<T, mir::CheckNullStmt>) {
            llvm::Value* pointer = operand(builder, data.pointer);
            if (types_.is_delegate(data.pointer.type) ||
                types_.is_interface_value(data.pointer.type)) {
              pointer = builder.CreateExtractValue(pointer, {0});
            }
            llvm::Value* failed = builder.CreateICmpEQ(
                pointer, llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(context_)));
            branch_on_failure(builder, failed, data.fail);
          } else if constexpr (std::is_same_v<T, mir::StackCheckStmt>) {
            if (target_.supports_task_runtime()) {
              llvm::FunctionCallee check = module_->getOrInsertFunction(
                  "muc_task_stack_check",
                  llvm::FunctionType::get(llvm::Type::getInt32Ty(context_), false));
              llvm::Value* status = builder.CreateCall(check);
              llvm::Value* overflow = builder.CreateICmpNE(
                  status, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 0));
              branch_on_failure(builder, overflow, data.fail);
            }
          } else if constexpr (std::is_same_v<T, mir::CheckArithmeticStmt>) {
            llvm::Value* lhs = operand(builder, data.lhs);
            llvm::Value* rhs = operand(builder, data.rhs);
            llvm::IntegerType* ty =
                llvm::cast<llvm::IntegerType>(type(data.lhs.type));
            const std::uint64_t bits = types_.info(data.lhs.type).bits;
            const bool is_signed = types_.is_signed_integer(data.lhs.type);
            llvm::Value* failed = nullptr;
            const auto add_failure = [&](llvm::Value* condition) {
              failed = failed ? builder.CreateOr(failed, condition) : condition;
            };
            if (data.op == BinaryOp::Divide || data.op == BinaryOp::Remainder) {
              add_failure(builder.CreateICmpEQ(rhs, llvm::ConstantInt::get(ty, 0)));
              if (is_signed) {
                const std::int64_t minimum =
                    bits == 64 ? std::numeric_limits<std::int64_t>::min()
                               : -(std::int64_t{1} << (bits - 1));
                llvm::Value* overflow = builder.CreateAnd(
                    builder.CreateICmpEQ(lhs, llvm::ConstantInt::getSigned(ty, minimum)),
                    builder.CreateICmpEQ(rhs, llvm::ConstantInt::getSigned(ty, -1)));
                add_failure(overflow);
              }
            } else if (data.op == BinaryOp::ShiftLeft ||
                       data.op == BinaryOp::ShiftRight) {
              // Counts below zero or at/above the width are invalid; compare in i64 so a
              // negative signed count reads as a huge unsigned value.
              llvm::IntegerType* count_ty =
                  llvm::cast<llvm::IntegerType>(type(data.rhs.type));
              llvm::Value* count = rhs;
              llvm::Type* i64_type = builder.getInt64Ty();
              if (count_ty->getBitWidth() < 64) {
                count = types_.is_signed_integer(data.rhs.type)
                            ? builder.CreateSExt(count, i64_type)
                            : builder.CreateZExt(count, i64_type);
              }
              llvm::Value* invalid = builder.CreateICmpUGE(
                  count, llvm::ConstantInt::get(i64_type, bits));
              llvm::Value* shift_overflow = nullptr;
              if (is_signed && data.op == BinaryOp::ShiftLeft) {
                llvm::Value* count_as_ty =
                    count_ty->getBitWidth() < bits
                        ? builder.CreateZExt(rhs, ty)
                        : (count_ty->getBitWidth() > bits
                               ? builder.CreateTrunc(rhs, ty)
                               : rhs);
                llvm::Value* safe_count = builder.CreateSelect(
                    invalid, llvm::ConstantInt::get(ty, 0), count_as_ty);
                llvm::Value* shifted = builder.CreateShl(lhs, safe_count);
                llvm::Value* restored = builder.CreateAShr(shifted, safe_count);
                shift_overflow = builder.CreateICmpNE(restored, lhs);
              }
              if (shift_overflow != nullptr && data.overflow_fail.valid()) {
                // A count out of range and a signed result overflow raise distinct messages.
                branch_on_failure(builder, invalid, data.fail);
                branch_on_failure(builder, shift_overflow, data.overflow_fail);
              } else {
                add_failure(invalid);
                if (shift_overflow != nullptr) add_failure(shift_overflow);
              }
            } else if (is_signed && (data.op == BinaryOp::Add ||
                                     data.op == BinaryOp::Subtract ||
                                     data.op == BinaryOp::Multiply)) {
              const llvm::Intrinsic::ID intrinsic_id =
                  data.op == BinaryOp::Add
                      ? llvm::Intrinsic::sadd_with_overflow
                      : (data.op == BinaryOp::Subtract
                             ? llvm::Intrinsic::ssub_with_overflow
                             : llvm::Intrinsic::smul_with_overflow);
              llvm::Value* pair = builder.CreateIntrinsic(intrinsic_id, {ty}, {lhs, rhs});
              add_failure(builder.CreateExtractValue(pair, 1));
            }
            if (failed != nullptr) branch_on_failure(builder, failed, data.fail);
          } else if constexpr (std::is_same_v<T, mir::CheckFloatToIntStmt>) {
            llvm::Value* value = operand(builder, data.value);
            llvm::Type* float_ty = type(data.value.type);
            const std::uint64_t bits = types_.info(data.to).bits;
            const bool is_signed = types_.is_signed_integer(data.to);
            const double upper =
                std::ldexp(1.0, static_cast<int>(is_signed ? bits - 1 : bits));
            const double lower = is_signed ? -upper : 0.0;
            llvm::Value* invalid =
                builder.CreateFCmpUNO(value, value);
            // The cast truncates toward zero, so validate the truncated value against
            // the exact bounds. `lower - 1.0` rounds back to `lower` for large powers of
            // two and would reject the exact minimum representable ones.
            llvm::Function* trunc_fn = llvm::Intrinsic::getOrInsertDeclaration(
                module_.get(), llvm::Intrinsic::trunc, {float_ty});
            llvm::Value* truncated = builder.CreateCall(trunc_fn, {value});
            llvm::Value* too_low = builder.CreateFCmpOLT(
                truncated, llvm::ConstantFP::get(float_ty, lower));
            llvm::Value* too_high = builder.CreateFCmpOGE(
                truncated, llvm::ConstantFP::get(float_ty, upper));
            llvm::Value* failed = builder.CreateOr(
                invalid, builder.CreateOr(too_low, too_high));
            branch_on_failure(builder, failed, data.fail);
          } else if constexpr (std::is_same_v<T, mir::CheckEnumValueStmt>) {
            // Compare the mathematical value against every variant in a common 64-bit
            // domain so a truncated narrower source cannot produce a false match.
            llvm::Value* value = operand(builder, data.value);
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::Value* wide = types_.is_signed_integer(data.value.type)
                                    ? builder.CreateSExtOrTrunc(value, i64)
                                    : builder.CreateZExtOrTrunc(value, i64);
            llvm::Value* matched = nullptr;
            for (const EnumVariant& variant : types_.info(data.enum_type).variants) {
              llvm::Value* equal = builder.CreateICmpEQ(
                  wide, llvm::ConstantInt::get(
                            i64, static_cast<std::uint64_t>(variant.value), true));
              matched = matched == nullptr ? equal : builder.CreateOr(matched, equal);
            }
            llvm::Value* failed = matched == nullptr
                                      ? llvm::ConstantInt::getTrue(context_)
                                      : builder.CreateNot(matched);
            branch_on_failure(builder, failed, data.fail);
          } else if constexpr (std::is_same_v<T, mir::LockEnterStmt>) {
            llvm::PointerType* ptr_ty = llvm::PointerType::getUnqual(context_);
            llvm::Value* address = operand_address(builder, data.value);
            llvm::Value* object = builder.CreateLoad(type(data.value.type), address);
            const TypeId base = types_.unqualified(data.value.type);
            const std::uint64_t gate_offset = types_.info(base).gate_offset;
            uses_gate_runtime_ = true;
            llvm::Value* gate_slot = builder.CreateGEP(
                llvm::Type::getInt8Ty(context_), object,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), gate_offset));
            builder.CreateStore(llvm::ConstantPointerNull::get(ptr_ty),
                                slot(data.destination));
            llvm::FunctionCallee acquire = module_->getOrInsertFunction(
                "muc_rt_gate_acquire",
                llvm::FunctionType::get(ptr_ty, {ptr_ty}, false));
            llvm::Value* gate = builder.CreateCall(acquire, {gate_slot});
            builder.CreateStore(gate, slot(data.destination));
            branch_on_failure(
                builder,
                builder.CreateICmpEQ(gate, llvm::ConstantPointerNull::get(ptr_ty)),
                data.oom_fail);
          } else if constexpr (std::is_same_v<T, mir::LockExitStmt>) {
            llvm::PointerType* ptr_ty = llvm::PointerType::getUnqual(context_);
            llvm::Value* address = operand_address(builder, data.value);
            llvm::Value* gate = builder.CreateLoad(ptr_ty, address);
            llvm::Function* parent = builder.GetInsertBlock()->getParent();
            llvm::BasicBlock* release =
                llvm::BasicBlock::Create(context_, "lock.release", parent);
            llvm::BasicBlock* done =
                llvm::BasicBlock::Create(context_, "lock.done", parent);
            builder.CreateCondBr(
                builder.CreateICmpEQ(gate, llvm::ConstantPointerNull::get(ptr_ty)), done,
                release);
            builder.SetInsertPoint(release);
            llvm::FunctionCallee release_fn = module_->getOrInsertFunction(
                "muc_rt_gate_release",
                llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {ptr_ty}, false));
            builder.CreateCall(release_fn, {gate});
            builder.CreateBr(done);
            builder.SetInsertPoint(done);
          } else if constexpr (std::is_same_v<T, mir::BorrowAcquireStmt>) {
            llvm::PointerType* ptr_ty = llvm::PointerType::getUnqual(context_);
            llvm::Value* address = operand_address(builder, data.value);
            llvm::Value* handle = builder.CreateLoad(type(data.value.type), address);
            llvm::BasicBlock* acquired =
                llvm::BasicBlock::Create(context_, "borrow.acq", current_llvm_function_);
            llvm::BasicBlock* done =
                llvm::BasicBlock::Create(context_, "borrow.done", current_llvm_function_);
            builder.CreateCondBr(
                builder.CreateICmpEQ(handle, llvm::ConstantPointerNull::get(ptr_ty)),
                done, acquired);
            builder.SetInsertPoint(acquired);
            emit_retain_at(builder, data.value.type, address);
            llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
            const TypeId borrow_base = types_.unqualified(data.value.type);
            const bool atomic_borrow =
                types_.is_class(borrow_base) && types_.is_shared_class(borrow_base) &&
                atomic_counts_;
            // Fixed-storage arrays have no borrow word: keepalive retain only.
            if (!types_.is_dynamic_array(borrow_base)) {
              llvm::Value* borrow_word =
                  borrow_word_address(builder, data.value.type, handle);
              if (atomic_borrow) {
                builder.CreateAtomicRMW(llvm::AtomicRMWInst::Add, borrow_word,
                                        llvm::ConstantInt::get(i32, 1),
                                        llvm::MaybeAlign(4),
                                        llvm::AtomicOrdering::AcquireRelease);
              } else {
                llvm::Value* word = builder.CreateLoad(i32, borrow_word);
                builder.CreateStore(
                    builder.CreateAdd(word, llvm::ConstantInt::get(i32, 1)),
                    borrow_word);
              }
            }
            builder.CreateBr(done);
            builder.SetInsertPoint(done);
            builder.CreateStore(handle, slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::BorrowReleaseStmt>) {
            llvm::PointerType* ptr_ty = llvm::PointerType::getUnqual(context_);
            llvm::Value* address = operand_address(builder, data.value);
            llvm::Value* handle = builder.CreateLoad(type(data.value.type), address);
            llvm::BasicBlock* release =
                llvm::BasicBlock::Create(context_, "borrow.rel", current_llvm_function_);
            llvm::BasicBlock* done =
                llvm::BasicBlock::Create(context_, "borrow.done", current_llvm_function_);
            builder.CreateCondBr(
                builder.CreateICmpEQ(handle, llvm::ConstantPointerNull::get(ptr_ty)),
                done, release);
            builder.SetInsertPoint(release);
            llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
            const TypeId borrow_base = types_.unqualified(data.value.type);
            const bool atomic_borrow =
                types_.is_class(borrow_base) && types_.is_shared_class(borrow_base) &&
                atomic_counts_;
            // Fixed-storage arrays have no borrow word: release the keepalive handle only.
            if (!types_.is_dynamic_array(borrow_base)) {
              llvm::Value* borrow_word =
                  borrow_word_address(builder, data.value.type, handle);
              if (atomic_borrow) {
                builder.CreateAtomicRMW(llvm::AtomicRMWInst::Sub, borrow_word,
                                        llvm::ConstantInt::get(i32, 1),
                                        llvm::MaybeAlign(4),
                                        llvm::AtomicOrdering::AcquireRelease);
              } else {
                llvm::Value* word = builder.CreateLoad(i32, borrow_word);
                builder.CreateStore(
                    builder.CreateSub(word, llvm::ConstantInt::get(i32, 1)),
                    borrow_word);
              }
            }
            emit_release_at(builder, data.value.type, address);
            builder.CreateBr(done);
            builder.SetInsertPoint(done);
          } else if constexpr (std::is_same_v<T, mir::TagCheckStmt>) {
            llvm::Value* address = operand_address(builder, data.value);
            llvm::Value* tag = builder.CreateLoad(llvm::Type::getInt32Ty(context_), address);
            branch_on_failure(
                builder,
                builder.CreateICmpNE(tag, llvm::ConstantInt::get(
                                             llvm::Type::getInt32Ty(context_),
                                             data.alternative)),
                data.fail);
          } else if constexpr (std::is_same_v<T, mir::BorrowCheckStmt>) {
            // Fixed-storage arrays carry no borrow word; only class headers are checked.
            if (!types_.is_dynamic_array(types_.unqualified(data.value.type))) {
              llvm::PointerType* ptr_ty = llvm::PointerType::getUnqual(context_);
              llvm::Value* address = operand_address(builder, data.value);
              llvm::Value* handle = builder.CreateLoad(type(data.value.type), address);
              llvm::BasicBlock* test =
                  llvm::BasicBlock::Create(context_, "borrow.test", current_llvm_function_);
              llvm::BasicBlock* done =
                  llvm::BasicBlock::Create(context_, "borrow.done", current_llvm_function_);
              builder.CreateCondBr(
                  builder.CreateICmpEQ(handle, llvm::ConstantPointerNull::get(ptr_ty)),
                  done, test);
              builder.SetInsertPoint(test);
              llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
              const TypeId borrow_base = types_.unqualified(data.value.type);
              const bool atomic_borrow =
                  types_.is_class(borrow_base) && types_.is_shared_class(borrow_base) &&
                  atomic_counts_;
              llvm::Value* borrow_word =
                  borrow_word_address(builder, data.value.type, handle);
              llvm::Value* word = nullptr;
              if (atomic_borrow) {
                llvm::LoadInst* load = builder.CreateLoad(i32, borrow_word);
                load->setAtomic(llvm::AtomicOrdering::Acquire);
                load->setAlignment(llvm::Align(4));
                word = load;
              } else {
                word = builder.CreateLoad(i32, borrow_word);
              }
              branch_on_failure(
                  builder, builder.CreateICmpNE(word, llvm::ConstantInt::get(i32, 0)),
                  data.fail);
              builder.CreateBr(done);
              builder.SetInsertPoint(done);
            }
          } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
            llvm::Value* weak = operand(builder, data.weak);
            llvm::Value* upgraded = builder.CreateCall(weak_upgrade_hook_, {weak});
            if (data.throwing) {
              llvm::Value* failed = builder.CreateICmpEQ(
                  upgraded, llvm::ConstantPointerNull::get(
                                llvm::PointerType::getUnqual(context_)));
              branch_on_failure(builder, failed, data.fail);
            }
            builder.CreateStore(upgraded, slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::RaiseExceptionStmt>) {
            if (unit_.unwind_exceptions) {
              const bool oom_raise =
                  types_.unqualified(data.tag) == types_.out_of_memory_exception_type();
              llvm::Value* payload = oom_raise
                                         ? oom_payload_object()
                                         : emit_exception_object(builder, data.tag);
              llvm::Value* message = nullptr;
              llvm::Value* message_len = nullptr;
              if (!oom_raise) {
                auto built = build_message(builder, data.message, data.message_args);
                message = built.first;
                message_len = built.second;
              }
              if (data.unwind.present) {
                if (invoke_unwind_ == nullptr) {
                  fail("raise has an unwind edge but no invoke destination");
                  builder.CreateUnreachable();
                  return;
                }
                if (oom_raise) {
                  builder.CreateInvoke(eh_throw_oom_, invoke_normal_, invoke_unwind_,
                                       {type_descriptor(data.tag), payload});
                } else {
                  builder.CreateInvoke(
                      eh_throw_msg_, invoke_normal_, invoke_unwind_,
                      {type_descriptor(data.tag), payload, message, message_len});
                }
              } else if (oom_raise) {
                // The frame has no cleanup at this point: a plain call lets the unwinder
                // skip the frame through CFI (no landing pad to install and resume).
                builder.CreateCall(eh_throw_oom_,
                                   {type_descriptor(data.tag), payload});
              } else {
                builder.CreateCall(
                    eh_throw_msg_,
                    {type_descriptor(data.tag), payload, message, message_len});
              }
              return;
            }
            const bool oom_raise =
                types_.unqualified(data.tag) == types_.out_of_memory_exception_type();
            llvm::Value* payload =
                oom_raise ? oom_payload_object() : emit_exception_object(builder, data.tag);
            store_exc_value(builder, payload);
            store_exc_tag(builder,
                          llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_),
                                                 static_cast<std::uint64_t>(data.tag.value())));
            {
              auto [message, message_len] =
                  build_message(builder, data.message, data.message_args);
              store_exc_message(builder, message);
              store_exc_message_len(builder, message_len);
            }
            store_exc_pending(
                builder, llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 1));
          } else if constexpr (std::is_same_v<T, mir::MakeDynamicStmt>) {
            const TypeId dynamic_type =
                current_function_->locals[data.destination.value()].type;
            llvm::Value* address = slot(data.destination);
            llvm::Value* data_value = operand(builder, data.value);
            llvm::PointerType* ptr_ty = llvm::PointerType::getUnqual(context_);
            std::vector<llvm::Constant*> methods;
            methods.reserve(data.methods.size() + 2);
            methods.push_back(
                types_.is_shared_class(data.concrete)
                    ? llvm::ConstantExpr::getIntToPtr(
                          llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1),
                          ptr_ty)
                    : llvm::ConstantPointerNull::get(ptr_ty));  // slot 0: shared flag
            methods.push_back(class_drop(data.concrete));       // slot 1: drop
            for (FuncId method : data.methods) {
              methods.push_back(llvm_functions_.at(method.value()));
            }
            auto* array_type =
                llvm::ArrayType::get(ptr_ty, methods.size());
            auto* table = new llvm::GlobalVariable(
                *module_, array_type, true, llvm::GlobalValue::InternalLinkage,
                llvm::ConstantArray::get(array_type, methods), ".vtable");
            // The dynamic value owns a reference to the object.
            emit_retain_handle(builder, data.concrete, data_value);
            builder.CreateStore(data_value,
                                builder.CreateStructGEP(type(dynamic_type), address, 0));
            builder.CreateStore(table,
                                builder.CreateStructGEP(type(dynamic_type), address, 1));
            builder.CreateStore(
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_),
                                       static_cast<std::uint64_t>(data.concrete.value())),
                builder.CreateStructGEP(type(dynamic_type), address, 2));
          } else if constexpr (std::is_same_v<T, mir::DynamicUpcastStmt>) {
            const TypeId source_type =
                current_function_->locals[data.receiver.value()].type;
            const TypeId target_type =
                current_function_->locals[data.destination.value()].type;
            llvm::Value* source_address = slot(data.receiver);
            llvm::Value* data_value = builder.CreateLoad(
                llvm::PointerType::getUnqual(context_),
                builder.CreateStructGEP(type(source_type), source_address, 0));
            llvm::Value* source_itable = builder.CreateLoad(
                llvm::PointerType::getUnqual(context_),
                builder.CreateStructGEP(type(source_type), source_address, 1));
            llvm::Value* tag = builder.CreateLoad(
                llvm::Type::getInt64Ty(context_),
                builder.CreateStructGEP(type(source_type), source_address, 2));
            llvm::Value* table =
                builder.CreateCall(iface_table(data.target_interface), {tag});
            {
              // A null dynamic value stays null; otherwise the source itable flag selects
              // the atomic retain for shared concrete classes.
              llvm::Value* null_data = builder.CreateICmpEQ(
                  data_value,
                  llvm::ConstantPointerNull::get(
                      llvm::PointerType::getUnqual(context_)));
              llvm::BasicBlock* nonnull = llvm::BasicBlock::Create(
                  context_, "upcast.retain", current_llvm_function_);
              llvm::BasicBlock* done = llvm::BasicBlock::Create(
                  context_, "upcast.done", current_llvm_function_);
              builder.CreateCondBr(null_data, done, nonnull);
              builder.SetInsertPoint(nonnull);
              emit_retain_dynamic(builder, data_value, source_itable);
              builder.CreateBr(done);
              builder.SetInsertPoint(done);
            }
            llvm::Value* target_address = slot(data.destination);
            builder.CreateStore(
                data_value,
                builder.CreateStructGEP(type(target_type), target_address, 0));
            builder.CreateStore(
                table,
                builder.CreateStructGEP(type(target_type), target_address, 1));
            builder.CreateStore(
                tag,
                builder.CreateStructGEP(type(target_type), target_address, 2));
          } else if constexpr (std::is_same_v<T, mir::DynamicIsStmt>) {
            const TypeId dynamic_type =
                current_function_->locals[data.receiver.value()].type;
            llvm::Value* address = slot(data.receiver);
            llvm::Value* tag = builder.CreateLoad(
                llvm::Type::getInt64Ty(context_),
                builder.CreateStructGEP(type(dynamic_type), address, 2));
            llvm::Value* match = nullptr;
            if (types_.is_interface(data.concrete)) {
              for (const mir::MirUnit::Conformance& conformance : unit_.conformances) {
                if (conformance.interface_type != data.concrete) continue;
                llvm::Value* equal = builder.CreateICmpEQ(
                    tag, llvm::ConstantInt::get(
                             llvm::Type::getInt64Ty(context_),
                             static_cast<std::uint64_t>(conformance.concrete.value())));
                match = match == nullptr ? equal : builder.CreateOr(match, equal);
              }
              if (match == nullptr) match = llvm::ConstantInt::getFalse(context_);
            } else {
              match = builder.CreateICmpEQ(
                  tag, llvm::ConstantInt::get(
                           llvm::Type::getInt64Ty(context_),
                           static_cast<std::uint64_t>(data.concrete.value())));
            }
            builder.CreateStore(builder.CreateZExt(match,
                                                   llvm::Type::getInt8Ty(context_)),
                                slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::DynamicCastStmt>) {
            const TypeId dynamic_type =
                current_function_->locals[data.receiver.value()].type;
            llvm::Value* address = slot(data.receiver);
            llvm::Value* data_value = builder.CreateLoad(
                llvm::PointerType::getUnqual(context_),
                builder.CreateStructGEP(type(dynamic_type), address, 0));
            llvm::Value* source_itable = builder.CreateLoad(
                llvm::PointerType::getUnqual(context_),
                builder.CreateStructGEP(type(dynamic_type), address, 1));
            llvm::Value* tag = builder.CreateLoad(
                llvm::Type::getInt64Ty(context_),
                builder.CreateStructGEP(type(dynamic_type), address, 2));
            llvm::Value* match = nullptr;
            if (types_.is_interface(data.concrete)) {
              for (const mir::MirUnit::Conformance& conformance : unit_.conformances) {
                if (conformance.interface_type != data.concrete) continue;
                llvm::Value* equal = builder.CreateICmpEQ(
                    tag, llvm::ConstantInt::get(
                             llvm::Type::getInt64Ty(context_),
                             static_cast<std::uint64_t>(conformance.concrete.value())));
                match = match == nullptr ? equal : builder.CreateOr(match, equal);
              }
              if (match == nullptr) match = llvm::ConstantInt::getFalse(context_);
            } else {
              match = builder.CreateICmpEQ(
                  tag, llvm::ConstantInt::get(
                           llvm::Type::getInt64Ty(context_),
                           static_cast<std::uint64_t>(data.concrete.value())));
            }
            llvm::BasicBlock* ok =
                llvm::BasicBlock::Create(context_, "cast.ok", current_llvm_function_);
            llvm::Value* null_data = builder.CreateICmpEQ(
                data_value,
                llvm::ConstantPointerNull::get(
                    llvm::PointerType::getUnqual(context_)));
            llvm::Value* accept = builder.CreateOr(match, null_data);
            builder.CreateCondBr(accept, ok, current_blocks_->at(data.fail.value()));
            builder.SetInsertPoint(ok);
            {
              // S09.5.R06.3/R07.3: a null dynamic value casts to null for both class and
              // interface targets; no tag match or retain is needed.
              const TypeId destination_type =
                  current_function_->locals[data.destination.value()].type;
              llvm::BasicBlock* nonnull = llvm::BasicBlock::Create(
                  context_, "cast.retain", current_llvm_function_);
              llvm::BasicBlock* null_store = llvm::BasicBlock::Create(
                  context_, "cast.null", current_llvm_function_);
              llvm::BasicBlock* done = llvm::BasicBlock::Create(
                  context_, "cast.done", current_llvm_function_);
              builder.CreateCondBr(null_data, null_store, nonnull);
              builder.SetInsertPoint(nonnull);
              // The source itable flag selects the atomic retain for shared concrete classes.
              emit_retain_dynamic(builder, data_value, source_itable);
              if (types_.is_dynamic_interface(destination_type)) {
                llvm::Value* table =
                    builder.CreateCall(iface_table(data.concrete), {tag});
                llvm::Value* destination_address = slot(data.destination);
                builder.CreateStore(
                    data_value,
                    builder.CreateStructGEP(type(destination_type), destination_address, 0));
                builder.CreateStore(
                    table,
                    builder.CreateStructGEP(type(destination_type), destination_address, 1));
                builder.CreateStore(
                    tag,
                    builder.CreateStructGEP(type(destination_type), destination_address, 2));
              } else {
                builder.CreateStore(data_value, slot(data.destination));
              }
              builder.CreateBr(done);
              builder.SetInsertPoint(null_store);
              builder.CreateStore(
                  llvm::Constant::getNullValue(type(destination_type)),
                  slot(data.destination));
              builder.CreateBr(done);
              builder.SetInsertPoint(done);
            }
          } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt>) {
            const TypeId dynamic_type =
                current_function_->locals[data.receiver.value()].type;
            llvm::Value* address = slot(data.receiver);
            llvm::Value* data_value = builder.CreateLoad(
                llvm::PointerType::getUnqual(context_),
                builder.CreateStructGEP(type(dynamic_type), address, 0));
            llvm::Value* itable = builder.CreateLoad(
                llvm::PointerType::getUnqual(context_),
                builder.CreateStructGEP(type(dynamic_type), address, 1));
            llvm::Value* entry =
                builder.CreateLoad(llvm::PointerType::getUnqual(context_),
                                   builder.CreateGEP(
                                       llvm::PointerType::getUnqual(context_), itable,
                                       llvm::ConstantInt::get(
                                           llvm::Type::getInt64Ty(context_),
                                           data.slot + 2)));
            std::vector<llvm::Type*> params{llvm::PointerType::getUnqual(context_)};
            std::vector<llvm::Value*> args{data_value};
            for (const mir::Operand& arg : data.args) {
              params.push_back(type(arg.type));
              args.push_back(operand(builder, arg));
            }
            llvm::Type* return_type =
                data.has_destination
                    ? type(current_function_->locals[data.destination.value()].type)
                    : llvm::Type::getVoidTy(context_);
            llvm::FunctionType* signature_type =
                llvm::FunctionType::get(return_type, params, false);
            llvm::CallBase* result;
            if (invoke_unwind_ != nullptr) {
              result = builder.CreateInvoke(signature_type, entry, invoke_normal_,
                                            invoke_unwind_, args);
              // The invoke ended the current block; its result is used on the normal path.
              builder.SetInsertPoint(invoke_normal_);
            } else {
              result = builder.CreateCall(signature_type, entry, args);
            }
            if (data.has_destination) builder.CreateStore(result, slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::TypeInfoQueryStmt>) {
            const TypeId destination_type =
                current_function_->locals[data.destination.value()].type;
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            if (data.query == mir::TypeInfoQueryKind::Dynamic) {
              const TypeId receiver_type =
                  current_function_->locals[data.receiver.value()].type;
              llvm::Value* address = slot(data.receiver);
              llvm::Value* tag = builder.CreateLoad(
                  i64, builder.CreateStructGEP(type(receiver_type), address, 2));
              builder.CreateStore(tag, slot(data.destination));
            } else {
              llvm::Value* id = builder.CreateLoad(i64, slot(data.receiver));
              if (data.query == mir::TypeInfoQueryKind::Id) {
                builder.CreateStore(id, slot(data.destination));
              } else {
                llvm::Value* descriptor =
                    builder.CreateCall(typeinfo_lookup(), {id});
                unsigned field = 0;
                if (data.query == mir::TypeInfoQueryKind::Size) {
                  field = 2;
                } else if (data.query == mir::TypeInfoQueryKind::Align) {
                  field = 3;
                } else if (data.query == mir::TypeInfoQueryKind::NameLen) {
                  field = 1;
                }
                llvm::Value* address =
                    builder.CreateStructGEP(typeinfo_struct_type(), descriptor, field);
                llvm::Type* storage = type(destination_type);
                llvm::Value* loaded = builder.CreateLoad(
                    field == 0 ? llvm::PointerType::getUnqual(context_) : i64, address);
                if (loaded->getType() != storage) {
                  loaded = builder.CreateIntCast(loaded, storage, false);
                }
                builder.CreateStore(loaded, slot(data.destination));
              }
            }
          } else if constexpr (std::is_same_v<T, mir::ExceptionPendingStmt>) {
            llvm::Value* pending = load_exc_pending(builder);
            builder.CreateStore(
                builder.CreateICmpNE(pending, llvm::ConstantInt::get(
                                                  llvm::Type::getInt8Ty(context_), 0)),
                slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::SetExceptionPendingStmt>) {
            store_exc_pending(builder,
                              llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_),
                                                     data.pending ? 1 : 0));
          } else if constexpr (std::is_same_v<T, mir::RestoreExceptionPendingStmt>) {
            llvm::Value* saved =
                builder.CreateLoad(llvm::Type::getInt8Ty(context_), slot(data.source));
            store_exc_pending(builder, saved);
          } else if constexpr (std::is_same_v<T, mir::ExceptionStateStmt>) {
            builder.CreateStore(load_exc_value(builder), slot(data.value));
            builder.CreateStore(load_exc_tag(builder), slot(data.tag));
            builder.CreateStore(load_exc_message(builder), slot(data.message));
            builder.CreateStore(load_exc_message_len(builder), slot(data.message_len));
          } else if constexpr (std::is_same_v<T, mir::RestoreExceptionStateStmt>) {
            store_exc_value(
                builder,
                builder.CreateLoad(llvm::PointerType::getUnqual(context_),
                                   slot(data.value)));
            store_exc_tag(builder, builder.CreateLoad(llvm::Type::getInt64Ty(context_),
                                                      slot(data.tag)));
            store_exc_message(
                builder,
                builder.CreateLoad(llvm::PointerType::getUnqual(context_),
                                   slot(data.message)));
            store_exc_message_len(builder,
                                  builder.CreateLoad(llvm::Type::getInt64Ty(context_),
                                                     slot(data.message_len)));
          } else if constexpr (std::is_same_v<T, mir::UncaughtCheckStmt>) {
            llvm::Value* pending = load_exc_pending(builder);
            llvm::Value* raised = builder.CreateICmpNE(
                pending, llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 0));
            llvm::BasicBlock* report =
                llvm::BasicBlock::Create(context_, "uncaught", current_llvm_function_);
            llvm::BasicBlock* done =
                llvm::BasicBlock::Create(context_, "uncaught.done",
                                         current_llvm_function_);
            builder.CreateCondBr(raised, report, done);
            builder.SetInsertPoint(report);
            auto* ptr = llvm::PointerType::getUnqual(context_);
            llvm::Value* tag = load_exc_tag(builder);
            llvm::Value* type_name =
                builder.CreateCall(tag_name_function(), {tag});
            builder.CreateCall(printf_, {string_literal("uncaught %s"), type_name});
            llvm::Value* message = load_exc_message(builder);
            llvm::Value* message_len = load_exc_message_len(builder);
            llvm::Value* has_message = builder.CreateAnd(
                builder.CreateICmpNE(message,
                                     llvm::ConstantPointerNull::get(
                                         llvm::cast<llvm::PointerType>(ptr))),
                builder.CreateICmpSGT(
                    message_len, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0)));
            llvm::BasicBlock* with_message =
                llvm::BasicBlock::Create(context_, "uncaught.msg", current_llvm_function_);
            llvm::BasicBlock* after_message =
                llvm::BasicBlock::Create(context_, "uncaught.after", current_llvm_function_);
            builder.CreateCondBr(has_message, with_message, after_message);
            builder.SetInsertPoint(with_message);
            llvm::Value* length32 = builder.CreateTrunc(
                message_len, llvm::Type::getInt32Ty(context_));
            builder.CreateCall(printf_, {string_literal(": %.*s"), length32, message});
            builder.CreateBr(after_message);
            builder.SetInsertPoint(after_message);
            builder.CreateCall(printf_, {string_literal("\n")});
            // abort() need not flush stdio. Preserve the diagnostic when stdout is a pipe.
            auto flush = module_->getOrInsertFunction(
                "fflush", llvm::FunctionType::get(llvm::Type::getInt32Ty(context_), {ptr}, false));
            builder.CreateCall(flush, {llvm::ConstantPointerNull::get(ptr)});
            builder.CreateCall(abort_);
            builder.CreateUnreachable();
            builder.SetInsertPoint(done);
          } else if constexpr (std::is_same_v<T, mir::ThrowStmt>) {
            if (unit_.unwind_exceptions) {
              llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
              if (data.unwind.present && invoke_unwind_ == nullptr) {
                fail("throw has an unwind edge but no invoke destination");
                builder.CreateUnreachable();
                return;
              }
              // With no unwind edge the frame has no cleanup or handler at this point:
              // a plain call lets the unwinder skip the frame through CFI alone.
              const auto throw_call = [&](llvm::Function* callee,
                                          llvm::ArrayRef<llvm::Value*> arguments) {
                if (data.unwind.present) {
                  builder.CreateInvoke(callee, invoke_normal_, invoke_unwind_, arguments);
                } else {
                  builder.CreateCall(callee, arguments);
                }
              };
              if (!data.rethrow) {
                const TypeId thrown_type = types_.unqualified(data.value.type);
                if (types_.is_dynamic_interface(thrown_type)) {
                  // S14.1.R04.1: the dynamic type is unknown at compile time; resolve its
                  // descriptor from the tag and raise TypeCastException when it is not throwable.
                  llvm::Value* aggregate = operand(builder, data.value);
                  llvm::Value* payload = builder.CreateExtractValue(aggregate, {0});
                  llvm::Value* payload_itable = builder.CreateExtractValue(aggregate, {1});
                  llvm::Value* tag = builder.CreateExtractValue(aggregate, {2});
                  llvm::Value* descriptor =
                      builder.CreateCall(tag_descriptor_function(), {tag});
                  llvm::Value* missing = builder.CreateICmpEQ(
                      descriptor, llvm::ConstantPointerNull::get(
                                      llvm::cast<llvm::PointerType>(ptr)));
                  llvm::BasicBlock* real = llvm::BasicBlock::Create(
                      context_, "throw.value", current_llvm_function_);
                  llvm::BasicBlock* type_cast = llvm::BasicBlock::Create(
                      context_, "throw.typecast", current_llvm_function_);
                  builder.CreateCondBr(missing, type_cast, real);
                  builder.SetInsertPoint(real);
                  emit_retain_dynamic(builder, payload, payload_itable);
                  llvm::Value* dynamic_message =
                      builder.CreateCall(tag_message_function(), {tag, payload});
                  throw_call(eh_throw_msg_,
                             {descriptor, payload,
                              builder.CreateExtractValue(dynamic_message, {0}),
                              builder.CreateExtractValue(dynamic_message, {1})});
                  if (!data.unwind.present) builder.CreateUnreachable();
                  builder.SetInsertPoint(type_cast);
                  llvm::Value* object = emit_exception_object(
                      builder, types_.type_cast_exception_type());
                  const char* const not_throwable = "dynamic value is not throwable";
                  throw_call(eh_throw_msg_,
                             {type_descriptor(types_.type_cast_exception_type()), object,
                              string_literal(not_throwable),
                              llvm::ConstantInt::get(
                                  llvm::Type::getInt64Ty(context_),
                                  static_cast<std::uint64_t>(std::strlen(not_throwable)))});
                  if (data.unwind.present) builder.SetInsertPoint(invoke_normal_);
                } else if (types_.is_class(thrown_type)) {
                  llvm::Value* payload = operand(builder, data.value);
                  auto [message, message_len] =
                      exception_message_from_object(builder, thrown_type, payload);
                  // The runtime takes one reference for the exception object; a thrown
                  // temporary already hands its reference over (value_transferred).
                  if (!data.value_transferred) {
                    emit_retain_handle(builder, thrown_type, payload);
                  }
                  throw_call(eh_throw_msg_,
                             {type_descriptor(thrown_type), payload, message, message_len});
                } else {
                  fail("throw: value is not a class handle or dynamic interface");
                  builder.CreateUnreachable();
                  return;
                }
              } else {
                if (!data.raw_value.valid()) {
                  fail("rethrow without a captured exception object");
                  builder.CreateUnreachable();
                  return;
                }
                llvm::Value* exception = builder.CreateLoad(ptr, slot(data.raw_value));
                throw_call(eh_rethrow_, {exception});
              }
              return;
            }
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            if (!data.rethrow) {
              const TypeId thrown_type = types_.unqualified(data.value.type);
              if (types_.is_dynamic_interface(thrown_type)) {
                // Check the runtime tag before storing anything, so a non-throwable object
                // never enters the exception state (S14.1.R04.1).
                llvm::Value* aggregate = operand(builder, data.value);
                llvm::Value* payload = builder.CreateExtractValue(aggregate, {0});
                llvm::Value* payload_itable = builder.CreateExtractValue(aggregate, {1});
                llvm::Value* tag = builder.CreateExtractValue(aggregate, {2});
                llvm::Value* throwable =
                    builder.CreateCall(throwable_tag_predicate(), {tag});
                llvm::BasicBlock* real = llvm::BasicBlock::Create(
                    context_, "throw.value", current_llvm_function_);
                llvm::BasicBlock* type_cast = llvm::BasicBlock::Create(
                    context_, "throw.typecast", current_llvm_function_);
                llvm::BasicBlock* done = llvm::BasicBlock::Create(
                    context_, "throw.done", current_llvm_function_);
                builder.CreateCondBr(throwable, real, type_cast);
                builder.SetInsertPoint(real);
                emit_retain_dynamic(builder, payload, payload_itable);
                store_exc_value(builder, payload);
                store_exc_tag(builder, tag);
                {
                  llvm::Value* dynamic_message =
                      builder.CreateCall(tag_message_function(), {tag, payload});
                  store_exc_message(builder,
                                    builder.CreateExtractValue(dynamic_message, {0}));
                  store_exc_message_len(builder,
                                        builder.CreateExtractValue(dynamic_message, {1}));
                }
                builder.CreateBr(done);
                builder.SetInsertPoint(type_cast);
                store_exc_value(builder,
                                llvm::ConstantPointerNull::get(
                                    llvm::PointerType::getUnqual(context_)));
                store_exc_tag(
                    builder,
                    llvm::ConstantInt::get(
                        i64, static_cast<std::uint64_t>(types_.type_cast_exception_type().value())));
                {
                  const char* const not_throwable = "dynamic value is not throwable";
                  store_exc_message(builder, string_literal(not_throwable));
                  store_exc_message_len(
                      builder,
                      llvm::ConstantInt::get(
                          i64, static_cast<std::uint64_t>(std::strlen(not_throwable))));
                }
                builder.CreateBr(done);
                builder.SetInsertPoint(done);
              } else {
                llvm::Value* value = operand(builder, data.value);
                const TypeId concrete_type = types_.unqualified(data.value.type);
                auto [message, message_len] =
                    exception_message_from_object(builder, concrete_type, value);
                emit_retain_handle(builder, concrete_type, value);
                store_exc_value(builder, value);
                store_exc_tag(
                    builder,
                    llvm::ConstantInt::get(i64, static_cast<std::uint64_t>(data.tag.value())));
                store_exc_message(builder, message);
                store_exc_message_len(builder, message_len);
              }
            } else {
              // The runtime takes a fresh reference for the propagated exception; the catch
              // binding releases its own reference when the handler unwinds.
              if (data.raw_value.valid()) {
                llvm::Value* value = builder.CreateLoad(
                    llvm::PointerType::getUnqual(context_), slot(data.raw_value));
                builder.CreateCall(retain_hook_, {value});
                store_exc_value(builder, value);
                llvm::Value* tag = builder.CreateLoad(
                    llvm::Type::getInt64Ty(context_), slot(data.tag_local));
                store_exc_tag(builder, tag);
              } else {
                llvm::Value* value = load_exc_value(builder);
                builder.CreateCall(retain_hook_, {value});
              }
            }
            store_exc_pending(
                builder, llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 1));
          } else if constexpr (std::is_same_v<T, mir::CatchMatchStmt>) {
            if (data.from_unwind) {
              llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
              llvm::Value* exception = builder.CreateLoad(ptr, slot(data.exception));
              llvm::Value* match = builder.CreateCall(
                  eh_matches_, {exception, type_descriptor(data.type)});
              builder.CreateStore(
                  builder.CreateICmpNE(
                      match, llvm::ConstantInt::get(
                                 llvm::Type::getInt32Ty(context_), 0)),
                  slot(data.destination));
              return;
            }
            llvm::Value* tag = load_exc_tag(builder);
            llvm::Value* match = nullptr;
            if (types_.is_interface(data.type)) {
              for (const mir::MirUnit::Conformance& conformance : unit_.conformances) {
                if (conformance.interface_type != data.type) continue;
                llvm::Value* equal = builder.CreateICmpEQ(
                    tag, llvm::ConstantInt::get(
                             llvm::Type::getInt64Ty(context_),
                             static_cast<std::uint64_t>(conformance.concrete.value())));
                match = match == nullptr ? equal : builder.CreateOr(match, equal);
              }
              if (match == nullptr) {
                match = llvm::ConstantInt::getFalse(context_);
              }
            } else {
              match = builder.CreateICmpEQ(
                  tag, llvm::ConstantInt::get(
                           llvm::Type::getInt64Ty(context_),
                           static_cast<std::uint64_t>(data.type.value())));
            }
            builder.CreateStore(builder.CreateZExt(match,
                                                   llvm::Type::getInt8Ty(context_)),
                                slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::CatchBindStmt>) {
            if (data.from_unwind) {
              llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
              llvm::Value* exception = builder.CreateLoad(ptr, slot(data.exception));
              llvm::Value* payload = builder.CreateCall(eh_begin_catch_, {exception});
              if (data.dynamic_binding) {
                // The value is {data, itable, tag}: recover the concrete tag from the
                // runtime descriptor, then look up the interface table for it.
                llvm::Value* descriptor =
                    builder.CreateCall(eh_exception_type_, {exception});
                llvm::Value* tag = builder.CreateLoad(
                    llvm::Type::getInt64Ty(context_),
                    builder.CreateStructGEP(eh_descriptor_type_, descriptor, 5));
                // Publish the caught exception's tag/message for boundary reporting.
                store_exc_tag(builder, tag);
                llvm::Value* caught_message =
                    builder.CreateCall(tag_message_function(), {tag, payload});
                store_exc_message(builder,
                                  builder.CreateExtractValue(caught_message, {0}));
                store_exc_message_len(builder,
                                      builder.CreateExtractValue(caught_message, {1}));
                llvm::Value* table =
                    builder.CreateCall(iface_table(data.type), {tag});
                const TypeId dynamic_type =
                    current_function_->locals[data.destination.value()].type;
                llvm::Value* address = slot(data.destination);
                builder.CreateStore(
                    payload,
                    builder.CreateStructGEP(type(dynamic_type), address, 0));
                builder.CreateStore(
                    table,
                    builder.CreateStructGEP(type(dynamic_type), address, 1));
                builder.CreateStore(
                    tag,
                    builder.CreateStructGEP(type(dynamic_type), address, 2));
              } else {
                builder.CreateStore(payload, slot(data.destination));
              }
              if (data.value_destination.valid()) {
                // `throw;` rethrows this exact runtime exception object.
                builder.CreateStore(exception, slot(data.value_destination));
              }
              return;
            }
            llvm::Value* value = load_exc_value(builder);
            if (data.dynamic_binding) {
              llvm::Value* tag = load_exc_tag(builder);
              llvm::Value* table =
                  builder.CreateCall(iface_table(data.type), {tag});
              const TypeId dynamic_type =
                  current_function_->locals[data.destination.value()].type;
              llvm::Value* address = slot(data.destination);
              builder.CreateStore(value,
                                  builder.CreateStructGEP(type(dynamic_type), address, 0));
              builder.CreateStore(table,
                                  builder.CreateStructGEP(type(dynamic_type), address, 1));
              builder.CreateStore(
                  tag, builder.CreateStructGEP(type(dynamic_type), address, 2));
            } else {
              builder.CreateStore(value, slot(data.destination));
            }
            if (data.value_destination.valid()) {
              builder.CreateStore(value, slot(data.value_destination));
            }
            if (data.tag_destination.valid()) {
              llvm::Value* tag = load_exc_tag(builder);
              builder.CreateStore(tag, slot(data.tag_destination));
            }
          } else if constexpr (std::is_same_v<T, mir::DelegateEqualsStmt>) {
            llvm::Value* left = operand(builder, data.left);
            llvm::Value* right = operand(builder, data.right);
            llvm::Value* code_equal = builder.CreateICmpEQ(
                builder.CreateExtractValue(left, {0}),
                builder.CreateExtractValue(right, {0}));
            llvm::Value* env_equal = builder.CreateICmpEQ(
                builder.CreateExtractValue(left, {1}),
                builder.CreateExtractValue(right, {1}));
            builder.CreateStore(builder.CreateAnd(code_equal, env_equal),
                                slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::DelegateIsNullStmt>) {
            llvm::Value* value = operand(builder, data.value);
            llvm::Value* code = builder.CreateExtractValue(value, {0});
            builder.CreateStore(
                builder.CreateICmpEQ(
                    code, llvm::ConstantPointerNull::get(
                              llvm::PointerType::getUnqual(context_))),
                slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::AtomicStmt>) {
            const auto atomic_order = [](mir::AtomicOrder order) {
              switch (order) {
                case mir::AtomicOrder::Relaxed: return llvm::AtomicOrdering::Monotonic;
                case mir::AtomicOrder::Acquire: return llvm::AtomicOrdering::Acquire;
                case mir::AtomicOrder::Release: return llvm::AtomicOrdering::Release;
                case mir::AtomicOrder::AcqRel:
                  return llvm::AtomicOrdering::AcquireRelease;
                case mir::AtomicOrder::SeqCst:
                  return llvm::AtomicOrdering::SequentiallyConsistent;
              }
              return llvm::AtomicOrdering::Monotonic;
            };
            if (data.op == mir::AtomicOp::SpinHint) {
              const llvm::Triple triple(module_->getTargetTriple());
              const char* instruction = nullptr;
              if (triple.getArch() == llvm::Triple::x86_64) {
                instruction = "pause";
              } else if (triple.getArch() == llvm::Triple::aarch64) {
                instruction = "yield";
              }
              if (instruction != nullptr) {
                llvm::FunctionType* asm_type =
                    llvm::FunctionType::get(llvm::Type::getVoidTy(context_), false);
                llvm::InlineAsm* asm_text =
                    llvm::InlineAsm::get(asm_type, instruction, "~{memory}", true);
                builder.CreateCall(asm_text, {});
              }
            } else if (data.op == mir::AtomicOp::Fence) {
              builder.CreateFence(atomic_order(data.order));
            } else {
              llvm::Type* value_type = type(data.value_type);
              const std::uint32_t value_align = types_.info(data.value_type).align;
              const llvm::MaybeAlign maybe_align(value_align);
              llvm::Value* address = operand(builder, data.address);
              const auto ordering = atomic_order(data.order);
              if (data.op == mir::AtomicOp::Load) {
                llvm::LoadInst* load = builder.CreateLoad(value_type, address);
                load->setAtomic(ordering);
                load->setAlignment(llvm::Align(value_align));
                builder.CreateStore(load, slot(data.destination));
              } else if (data.op == mir::AtomicOp::Store) {
                llvm::Value* value = operand(builder, data.value);
                llvm::StoreInst* store = builder.CreateStore(value, address);
                store->setAtomic(ordering);
                store->setAlignment(llvm::Align(value_align));
              } else if (data.op == mir::AtomicOp::CompareExchange ||
                         data.op == mir::AtomicOp::CompareExchangeWeak) {
                llvm::Value* desired = operand(builder, data.value);
                llvm::Value* expected_pointer = place_address(builder, data.expected);
                llvm::Value* expected_value =
                    builder.CreateLoad(value_type, expected_pointer);
                llvm::AtomicCmpXchgInst* exchange = builder.CreateAtomicCmpXchg(
                    address, expected_value, desired, maybe_align, ordering,
                    atomic_order(data.failure_order));
                if (data.op == mir::AtomicOp::CompareExchangeWeak) exchange->setWeak(true);
                llvm::Value* previous = builder.CreateExtractValue(exchange, {0});
                llvm::Value* success = builder.CreateExtractValue(exchange, {1});
                builder.CreateStore(previous, expected_pointer);
                builder.CreateStore(
                    builder.CreateZExt(success, llvm::Type::getInt8Ty(context_)),
                    slot(data.destination));
              } else {
                llvm::AtomicRMWInst::BinOp binop = llvm::AtomicRMWInst::Xchg;
                switch (data.op) {
                  case mir::AtomicOp::FetchAdd: binop = llvm::AtomicRMWInst::Add; break;
                  case mir::AtomicOp::FetchSub: binop = llvm::AtomicRMWInst::Sub; break;
                  case mir::AtomicOp::FetchAnd: binop = llvm::AtomicRMWInst::And; break;
                  case mir::AtomicOp::FetchOr: binop = llvm::AtomicRMWInst::Or; break;
                  case mir::AtomicOp::FetchXor: binop = llvm::AtomicRMWInst::Xor; break;
                  default: break;
                }
                llvm::Value* value = operand(builder, data.value);
                llvm::Value* previous = builder.CreateAtomicRMW(
                    binop, address, value, maybe_align, ordering);
                builder.CreateStore(previous, slot(data.destination));
              }
            }
          } else if constexpr (std::is_same_v<T, mir::DynamicLengthStmt>) {
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::Value* handle = operand(builder, data.value);
            llvm::Value* length = builder.CreateLoad(
                i64, builder.CreateGEP(llvm::Type::getInt8Ty(context_), handle,
                                       llvm::ConstantInt::get(i64, 8)));
            builder.CreateStore(length, slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::SetArrayLengthStmt>) {
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::Value* handle = operand(builder, data.array);
            llvm::Value* length = operand(builder, data.length);
            builder.CreateStore(
                length,
                builder.CreateGEP(llvm::Type::getInt8Ty(context_), handle,
                                  llvm::ConstantInt::get(i64, 8)));
          } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::Type* i8 = llvm::Type::getInt8Ty(context_);
            // Header: { rc@0, outer length@8 }, then the element data.
            const std::uint64_t data_offset = array_data_offset(data.element);
            llvm::Value* length = operand(builder, data.length);
            const std::uint64_t element_bytes =
                (types_.info(data.element).bits + 7) / 8;
            if (data.arithmetic_fail.valid()) {
              // S13.3.R01.3: a negative length or a byte-count overflow is a size error.
              llvm::Value* negative =
                  builder.CreateICmpSLT(length, llvm::ConstantInt::get(i64, 0));
              branch_on_failure(builder, negative, data.arithmetic_fail);
              if (element_bytes != 0) {
                const std::uint64_t max_length =
                    (std::numeric_limits<std::uint64_t>::max() - data_offset) /
                    element_bytes;
                llvm::Value* overflow = builder.CreateICmpUGT(
                    length, llvm::ConstantInt::get(i64, max_length));
                branch_on_failure(builder, overflow, data.arithmetic_fail);
              }
            }
            llvm::Value* bytes = builder.CreateAdd(
                llvm::ConstantInt::get(i64, data_offset),
                builder.CreateMul(length,
                                  llvm::ConstantInt::get(i64, element_bytes)));
            // The element data starts at the aligned data offset; over-align the block so the
            // elements meet their natural alignment regardless of the payload's own alignment.
            llvm::Value* block = emit_alloc(
                builder, bytes,
                std::max<std::uint64_t>(16, types_.info(data.element).align));
            if (data.oom_fail.valid()) {
              llvm::Value* failed = builder.CreateICmpEQ(
                  block, llvm::ConstantPointerNull::get(
                             llvm::PointerType::getUnqual(context_)));
              branch_on_failure(builder, failed, data.oom_fail);
            }
            builder.CreateStore(llvm::ConstantInt::get(i64, 1), block);
            builder.CreateStore(
                length, builder.CreateGEP(i8, block, llvm::ConstantInt::get(i64, 8)));
            builder.CreateStore(block, slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::ArrayElementAddressStmt>) {
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::Type* i8 = llvm::Type::getInt8Ty(context_);
            llvm::Value* handle = operand(builder, data.array);
            llvm::Value* data_address = builder.CreateGEP(
                i8, handle,
                llvm::ConstantInt::get(i64, array_data_offset(data.element)));
            llvm::Value* index = operand(builder, data.index);
            const std::uint64_t element_bytes =
                (types_.info(data.element).bits + 7) / 8;
            llvm::Value* address = builder.CreateGEP(
                i8, data_address,
                builder.CreateMul(index,
                                  llvm::ConstantInt::get(i64, element_bytes)));
            builder.CreateStore(address, slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::MakeCapturingDelegateStmt>) {
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            const TypeId delegate =
                current_function_->locals[data.destination.value()].type;
            llvm::Value* env = emit_alloc(
                builder,
                llvm::ConstantInt::get(
                    i64, (types_.info(data.env_type).bits + 7) / 8),
                std::max<std::uint64_t>(8, types_.info(data.env_type).align));
            builder.CreateStore(llvm::ConstantInt::get(i64, 1), env);
            builder.CreateStore(
                env_drop(data.env_type),
                builder.CreateStructGEP(type(data.env_type), env, 1));
            const TypeInfo& env_info = types_.info(data.env_type);
            const bool hook_aware = data.capture_hooks.size() == data.captures.size();
            for (std::size_t i = 0; i < data.captures.size(); ++i) {
              const TypeId capture_type = env_info.fields[i + 2].type;
              llvm::Value* destination = builder.CreateStructGEP(
                  type(data.env_type), env, static_cast<unsigned>(i + 2));
              if (hook_aware) {
                const bool moving =
                    i < data.capture_moves.size() && data.capture_moves[i];
                const FuncId hook = data.capture_hooks[i];
                if (hook.valid()) {
                  llvm::Value* source_address =
                      operand_address(builder, data.captures[i]);
                  builder.CreateCall(llvm_functions_.at(hook.value()),
                                     {destination, source_address});
                } else {
                  llvm::Value* capture = operand(builder, data.captures[i]);
                  builder.CreateStore(capture, destination);
                  if (moving) {
                    if (const auto* place =
                            std::get_if<mir::Place>(&data.captures[i].value)) {
                      llvm::Value* source_address = place_address(builder, *place);
                      builder.CreateStore(
                          llvm::Constant::getNullValue(type(capture_type)),
                          source_address);
                    }
                  } else if (env_info.fields[i + 2].is_weak) {
                    builder.CreateCall(weak_retain_hook_, {capture});
                  } else {
                    emit_retain_at(builder, capture_type, destination);
                  }
                }
                continue;
              }
              llvm::Value* capture = operand(builder, data.captures[i]);
              const bool weak_capture =
                  env_info.fields[i + 2].is_weak || types_.is_weak(capture_type);
              if (weak_capture) {
                builder.CreateCall(weak_retain_hook_, {capture});
              } else if (types_.is_class(capture_type)) {
                emit_retain_handle(builder, capture_type, capture);
              } else if (types_.is_delegate(capture_type)) {
                builder.CreateCall(
                    env_retain_hook_,
                    {builder.CreateExtractValue(capture, {1})});
              }
              builder.CreateStore(capture, destination);
            }
            llvm::Value* destination = slot(data.destination);
            builder.CreateStore(
                llvm_functions_.at(data.function.value()),
                builder.CreateStructGEP(type(delegate), destination, 0));
            builder.CreateStore(
                env, builder.CreateStructGEP(type(delegate), destination, 1));
          } else if constexpr (std::is_same_v<T, mir::MakeDelegateStmt>) {
            llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
            const TypeId delegate = current_function_->locals[data.destination.value()].type;
            llvm::Value* slot_value = slot(data.destination);
            llvm::Value* code = data.source.valid() ? delegate_thunk(data.source)
                                                    : operand(builder, data.value);
            builder.CreateStore(code,
                                builder.CreateStructGEP(type(delegate), slot_value, 0));
            builder.CreateStore(llvm::ConstantPointerNull::get(
                                    llvm::cast<llvm::PointerType>(ptr)),
                                builder.CreateStructGEP(type(delegate), slot_value, 1));
          } else if constexpr (std::is_same_v<T, mir::IndirectCallStmt>) {
            llvm::Value* callee = operand(builder, data.callee);
            const TypeInfo& signature = types_.info(data.callee.type);
            const bool is_delegate = types_.is_delegate(data.callee.type);
            // Unsafe (non-delegate) function pointers are C ABI (S17.3.R01); their
            // aggregate arguments/returns use the same Win64 coercion as direct calls.
            const bool c_abi = !is_delegate && signature.is_unsafe;
            const CAggregate return_coercion =
                c_abi ? c_aggregate(signature.element) : CAggregate::None;
            std::vector<llvm::Type*> params;
            std::vector<llvm::Value*> args;
            if (is_delegate) {
              llvm::Value* env = builder.CreateExtractValue(callee, {1});
              callee = builder.CreateExtractValue(callee, {0});
              params.push_back(llvm::PointerType::getUnqual(context_));
              args.push_back(env);
            }
            llvm::Value* sret_slot = nullptr;
            if (return_coercion == CAggregate::ByRef) {
              sret_slot = entry_alloca(builder, type(signature.element),
                                       types_.info(signature.element).align);
              args.push_back(sret_slot);
              params.push_back(llvm::PointerType::getUnqual(context_));
            }
            std::vector<TypeId> arg_types;
            arg_types.reserve(data.args.size());
            for (std::size_t i = 0; i < data.args.size(); ++i) {
              const CallableParamMode mode =
                  i < signature.param_modes.size() ? signature.param_modes[i]
                                                   : CallableParamMode::Value;
              const TypeId arg_type =
                  i < signature.fields.size()
                      ? (mode == CallableParamMode::Value
                             ? signature.fields[i].type
                             : types_.pointer_to(signature.fields[i].type))
                      : data.args[i].type;
              arg_types.push_back(arg_type);
              llvm::Value* value = operand(builder, data.args[i]);
              const CAggregate coercion =
                  c_abi ? c_aggregate(arg_type) : CAggregate::None;
              llvm::Type* param_type = type(arg_type);
              if (is_value_coercion(coercion)) {
                llvm::Value* temp = entry_alloca(builder, value->getType(),
                                                 types_.info(arg_type).align);
                builder.CreateStore(value, temp);
                param_type = coerce_type(arg_type);
                value = builder.CreateLoad(
                    param_type,
                    builder.CreateBitCast(
                        temp, llvm::PointerType::get(context_, 0)));
              } else if (coercion == CAggregate::ByRef) {
                llvm::Value* temp = entry_alloca(builder, value->getType(),
                                                 types_.info(arg_type).align);
                builder.CreateStore(value, temp);
                param_type = llvm::PointerType::getUnqual(context_);
                value = temp;
              }
              params.push_back(param_type);
              args.push_back(value);
            }
            llvm::Type* return_type =
                (is_value_coercion(return_coercion))
                    ? coerce_type(signature.element)
                    : (return_coercion == CAggregate::ByRef
                           ? llvm::Type::getVoidTy(context_)
                           : type(signature.element));
            llvm::FunctionType* callee_type =
                llvm::FunctionType::get(return_type, params, false);
            llvm::CallBase* result;
            if (invoke_unwind_ != nullptr) {
              result = builder.CreateInvoke(callee_type, callee, invoke_normal_,
                                            invoke_unwind_, args);
              builder.SetInsertPoint(invoke_normal_);
            } else {
              result = builder.CreateCall(callee_type, callee, args);
            }
            if (c_abi) {
              add_c_abi_call_attrs(result, signature.element, arg_types,
                                   is_delegate ? 1u : 0u);
            }
            if (data.has_destination) {
              if (is_value_coercion(return_coercion)) {
                builder.CreateStore(
                    result, builder.CreateBitCast(
                                slot(data.destination),
                                llvm::PointerType::get(context_, 0)));
              } else if (return_coercion == CAggregate::ByRef) {
                builder.CreateStore(
                    builder.CreateLoad(type(signature.element), sret_slot),
                    slot(data.destination));
              } else {
                builder.CreateStore(result, slot(data.destination));
              }
            }
          } else if constexpr (std::is_same_v<T, mir::ExternStoreStmt>) {
            builder.CreateStore(
                operand(builder, data.value),
                extern_global(data.name, data.type));
          } else if constexpr (std::is_same_v<T, mir::RetainStmt>) {
            emit_retain_at(builder, data.value.type, operand_address(builder, data.value));
          } else if constexpr (std::is_same_v<T, mir::ReleaseStmt>) {
            emit_release_at(builder, data.value.type, operand_address(builder, data.value));
          } else if constexpr (std::is_same_v<T, mir::LandingPadStmt>) {
            llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
            llvm::StructType* pad_type =
                llvm::StructType::get(context_, {ptr, llvm::Type::getInt32Ty(context_)});
            llvm::LandingPadInst* pad = builder.CreateLandingPad(pad_type, 0);
            if (data.dispatch) {
              // The custom personality only needs a non-zero LSDA action.
              pad->addClause(catch_all_typeinfo_);
            } else {
              pad->setCleanup(true);
            }
            builder.CreateStore(builder.CreateExtractValue(pad, 0),
                                slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::ResumeStmt>) {
            llvm::Value* exception = builder.CreateLoad(
                llvm::PointerType::getUnqual(context_), slot(data.exception));
            builder.CreateCall(eh_resume_, {exception});
          } else if constexpr (std::is_same_v<T, mir::EndCatchStmt>) {
            llvm::Value* exception = builder.CreateLoad(
                llvm::PointerType::getUnqual(context_), slot(data.exception));
            builder.CreateCall(eh_end_catch_, {exception});
          } else if constexpr (std::is_same_v<T, mir::TerminateStmt>) {
            builder.CreateCall(eh_uncaught_);
          } else if constexpr (std::is_same_v<T, mir::AllocateStmt>) {
            const TypeId object_type =
                current_function_->locals[data.destination.value()].type;
            llvm::Value* raw = emit_alloc(
                builder,
                llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_),
                                       data.bytes),
                std::max<std::uint64_t>(8, types_.info(object_type).object_align));
            if (data.oom_fail.valid()) {
              llvm::Value* failed = builder.CreateICmpEQ(
                  raw, llvm::ConstantPointerNull::get(
                           llvm::PointerType::getUnqual(context_)));
              branch_on_failure(builder, failed, data.oom_fail);
            }
            // Header word 0 holds [strong:u32|weak:u32] (normal) or [strong:u32|borrow:u32]
            // (shared); word 1 holds [borrow:u32|flags:u32] or the gate slot. Both words must
            // be initialized before the object can be published.
            llvm::Type* i64_ty = llvm::Type::getInt64Ty(context_);
            builder.CreateStore(llvm::ConstantInt::get(i64_ty, 1), raw);
            builder.CreateStore(
                llvm::ConstantInt::get(i64_ty, 0),
                builder.CreateGEP(i64_ty, raw, llvm::ConstantInt::get(i64_ty, 1)));
            builder.CreateStore(raw, slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::FreeObjectStmt>) {
            // A constructor that threw leaves no constructed object: only the storage goes.
            llvm::Value* object = operand(builder, data.value);
            const TypeId base = types_.unqualified(data.value.type);
            if (types_.is_shared_class(base)) {
              uses_gate_runtime_ = true;
              llvm::PointerType* ptr_ty = llvm::PointerType::getUnqual(context_);
              llvm::Value* gate_slot = builder.CreateGEP(
                  llvm::Type::getInt8Ty(context_), object,
                  llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_),
                                         types_.info(base).gate_offset));
              llvm::Value* gate = builder.CreateLoad(ptr_ty, gate_slot);
              llvm::Function* parent = builder.GetInsertBlock()->getParent();
              llvm::BasicBlock* destroy =
                  llvm::BasicBlock::Create(context_, "gate.destroy", parent);
              llvm::BasicBlock* done =
                  llvm::BasicBlock::Create(context_, "gate.done", parent);
              builder.CreateCondBr(
                  builder.CreateICmpEQ(gate, llvm::ConstantPointerNull::get(ptr_ty)),
                  done, destroy);
              builder.SetInsertPoint(destroy);
              llvm::FunctionCallee destroy_fn = module_->getOrInsertFunction(
                  "muc_rt_gate_destroy",
                  llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {ptr_ty}, false));
              builder.CreateCall(destroy_fn, {gate});
              builder.CreateBr(done);
              builder.SetInsertPoint(done);
            }
            emit_free(builder, object);
          } else if constexpr (std::is_same_v<T, mir::TaskSpawnStmt>) {
            uses_task_runtime_ = true;
            check_unit_init_task_guard(builder);
            llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
            llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::FunctionCallee spawn = module_->getOrInsertFunction(
                "muc_task_spawn_release",
                llvm::FunctionType::get(i32, {ptr, ptr, ptr, i64, ptr}, false));
            llvm::Value* delegate = operand(builder, data.delegate);
            llvm::Value* code = builder.CreateExtractValue(delegate, {0});
            llvm::Value* env = builder.CreateExtractValue(delegate, {1});
            // The task owns one environment reference until its trampoline returns; the
            // count is shared with carrier workers, so retain it atomically.
            builder.CreateCall(env_retain_hook_, {env});
            llvm::Value* stack_bytes = operand(builder, data.stack_bytes);
            llvm::Value* status = builder.CreateCall(
                spawn, {code, env, env_release_hook_,
                        stack_bytes, slot(data.destination)});
            // The runtime adopts the environment only on success and writes null to the
            // destination on failure; release the extra reference and leave the handle
            // null for the caller to report (same contract as ThreadSpawnStmt).
            llvm::BasicBlock* failed = llvm::BasicBlock::Create(
                context_, "task.fail", current_llvm_function_);
            llvm::BasicBlock* done = llvm::BasicBlock::Create(
                context_, "task.done", current_llvm_function_);
            builder.CreateCondBr(
                builder.CreateICmpNE(status, llvm::ConstantInt::get(i32, 0)), failed, done);
            builder.SetInsertPoint(failed);
            builder.CreateCall(env_release_hook_, {env});
            builder.CreateBr(done);
            builder.SetInsertPoint(done);
          } else if constexpr (std::is_same_v<T, mir::ThreadSpawnStmt>) {
            uses_task_runtime_ = true;
            check_unit_init_task_guard(builder);
            llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
            llvm::FunctionCallee spawn = module_->getOrInsertFunction(
                data.blocking ? "muc_task_blocking_spawn_handle" : "muc_rt_thread_spawn",
                llvm::FunctionType::get(ptr, {ptr, ptr, ptr}, false));
            llvm::Value* delegate = operand(builder, data.delegate);
            llvm::Value* code = builder.CreateExtractValue(delegate, {0});
            llvm::Value* env = builder.CreateExtractValue(delegate, {1});
            builder.CreateCall(env_retain_hook_, {env});
            llvm::Value* handle = builder.CreateCall(
                spawn, {code, env, env_release_hook_});
            llvm::BasicBlock* failed = llvm::BasicBlock::Create(
                context_, "thread.fail", current_llvm_function_);
            llvm::BasicBlock* done = llvm::BasicBlock::Create(
                context_, "thread.done", current_llvm_function_);
            builder.CreateCondBr(
                builder.CreateICmpEQ(
                    handle, llvm::ConstantPointerNull::get(
                                llvm::cast<llvm::PointerType>(ptr))),
                failed, done);
            builder.SetInsertPoint(failed);
            // The runtime only adopts the environment on success.
            builder.CreateCall(env_release_hook_, {env});
            builder.CreateBr(done);
            builder.SetInsertPoint(done);
            builder.CreateStore(handle, slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::TaskListCreateStmt>) {
            uses_task_runtime_ = true;
            llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
            llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
            llvm::FunctionCallee create = module_->getOrInsertFunction(
                "muc_task_list_create",
                llvm::FunctionType::get(i32, {ptr}, false));
            llvm::Value* status = builder.CreateCall(create, {slot(data.destination)});
            branch_on_failure(
                builder,
                builder.CreateICmpNE(status, llvm::ConstantInt::get(i32, 0)),
                data.oom_fail);
          } else if constexpr (std::is_same_v<T, mir::TaskListSpawnStmt>) {
            uses_task_runtime_ = true;
            check_unit_init_task_guard(builder);
            llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
            llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::FunctionCallee spawn = module_->getOrInsertFunction(
                "muc_task_list_spawn",
                llvm::FunctionType::get(i32, {ptr, ptr, ptr, ptr, i64}, false));
            llvm::Value* list = operand(builder, data.list);
            llvm::Value* delegate = operand(builder, data.delegate);
            llvm::Value* code = builder.CreateExtractValue(delegate, {0});
            llvm::Value* env = builder.CreateExtractValue(delegate, {1});
            builder.CreateCall(env_retain_hook_, {env});
            llvm::Value* status = builder.CreateCall(
                spawn, {list, code, env, env_release_hook_,
                        llvm::ConstantInt::get(i64, 0)});
            llvm::Value* succeeded = builder.CreateICmpEQ(
                status, llvm::ConstantInt::get(i32, 0));
            if (data.destination.valid()) {
              builder.CreateStore(succeeded, slot(data.destination));
            }
            // The runtime adopts the environment only on success. With an observable
            // result the caller maps false to its own failure exception; otherwise the
            // failure path raises OutOfMemoryException.
            llvm::BasicBlock* failed = llvm::BasicBlock::Create(
                context_, "task.fail", current_llvm_function_);
            llvm::BasicBlock* done = llvm::BasicBlock::Create(
                context_, "task.done", current_llvm_function_);
            builder.CreateCondBr(
                builder.CreateICmpNE(status, llvm::ConstantInt::get(i32, 0)), failed, done);
            builder.SetInsertPoint(failed);
            builder.CreateCall(env_release_hook_, {env});
            if (data.destination.valid()) {
              builder.CreateBr(done);
            } else {
              builder.CreateBr(current_blocks_->at(data.oom_fail.value()));
            }
            builder.SetInsertPoint(done);
          } else if constexpr (std::is_same_v<T, mir::TaskListJoinStmt>) {
            uses_task_runtime_ = true;
            llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
            llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
            llvm::FunctionCallee join = module_->getOrInsertFunction(
                "muc_task_list_join",
                llvm::FunctionType::get(i32, {ptr, ptr}, false));
            // MucTaskException holds three pointers (type, payload, drop).
            llvm::ArrayType* exception_type = llvm::ArrayType::get(ptr, 3);
            llvm::Value* exception = entry_alloca(builder, exception_type, 8);
            builder.CreateStore(llvm::Constant::getNullValue(exception_type), exception);
            llvm::Value* status =
                builder.CreateCall(join, {operand(builder, data.list), exception});
            emit_task_join_status_check(builder, status);
            builder.CreateStore(
                builder.CreateLoad(ptr, builder.CreateConstGEP1_32(ptr, exception, 0)),
                slot(data.exception_type));
            builder.CreateStore(
                builder.CreateLoad(ptr, builder.CreateConstGEP1_32(ptr, exception, 1)),
                slot(data.exception_payload));
          } else if constexpr (std::is_same_v<T, mir::TaskJoinStmt>) {
            uses_task_runtime_ = true;
            llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
            llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
            llvm::FunctionCallee join = module_->getOrInsertFunction(
                "muc_task_join", llvm::FunctionType::get(i32, {ptr, ptr}, false));
            // MucTaskException holds three pointers (type, payload, drop); zero the
            // record so an early runtime error cannot be read as an exception.
            llvm::ArrayType* exception_type = llvm::ArrayType::get(ptr, 3);
            llvm::Value* exception = entry_alloca(builder, exception_type, 8);
            builder.CreateStore(llvm::Constant::getNullValue(exception_type), exception);
            llvm::Value* status =
                builder.CreateCall(join, {operand(builder, data.handle), exception});
            emit_task_join_status_check(builder, status);
            builder.CreateStore(
                builder.CreateLoad(ptr, builder.CreateConstGEP1_32(ptr, exception, 0)),
                slot(data.exception_type));
            builder.CreateStore(
                builder.CreateLoad(ptr, builder.CreateConstGEP1_32(ptr, exception, 1)),
                slot(data.exception_payload));
          } else if constexpr (std::is_same_v<T, mir::TaskExceptionPresentStmt>) {
            llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
            llvm::Value* payload = operand(builder, data.payload);
            builder.CreateStore(
                builder.CreateICmpNE(payload, llvm::ConstantPointerNull::get(
                                                 llvm::cast<llvm::PointerType>(ptr))),
                slot(data.destination));
          } else if constexpr (std::is_same_v<T, mir::TaskBoundaryCaptureStmt>) {
            uses_task_runtime_ = true;
            llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
            llvm::Value* binding = operand(builder, data.binding);
            llvm::Value* payload = builder.CreateExtractValue(binding, {0});
            llvm::Value* itable = builder.CreateExtractValue(binding, {1});
            llvm::Value* tag = builder.CreateExtractValue(binding, {2});
            // Pending mode also records the compiler type tag (not a descriptor pointer)
            // in the catch binding; resolve it to the static descriptor so aggregate
            // Error values can inspect dynamic exception type names in every EH mode.
            llvm::Value* descriptor = builder.CreateCall(tag_descriptor_function(), {tag});
            emit_retain_dynamic(builder, payload, itable);
            llvm::Value* drop = builder.CreateLoad(
                ptr, builder.CreateGEP(
                         ptr, itable,
                         llvm::ConstantInt::get(
                             llvm::Type::getInt64Ty(context_), 1)));
            llvm::FunctionCallee capture = module_->getOrInsertFunction(
                "muc_task_set_exception_drop",
                llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                        {ptr, ptr, ptr}, false));
            builder.CreateCall(capture, {descriptor, payload, drop});
          } else if constexpr (std::is_same_v<T, mir::TaskPendingRethrowStmt>) {
            llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
            llvm::Type* i8 = llvm::Type::getInt8Ty(context_);
            store_exc_value(builder, operand(builder, data.payload));
            // Task records store the static descriptor; pending catch matching needs the
            // numeric compiler tag carried in the descriptor's final field.
            llvm::Value* descriptor = operand(builder, data.type_descriptor);
            llvm::Value* tag = builder.CreateLoad(
                i64, builder.CreateStructGEP(eh_descriptor_type_, descriptor, 5));
            store_exc_tag(builder, tag);
            store_exc_pending(builder, llvm::ConstantInt::get(i8, 1));
          } else if constexpr (std::is_same_v<T, mir::ThrowTransferredStmt>) {
            if (data.unwind.present) {
              if (invoke_unwind_ == nullptr) {
                fail("transferred throw has no unwind destination");
                return;
              }
              builder.CreateInvoke(eh_throw_, invoke_normal_, invoke_unwind_,
                                   {operand(builder, data.type_descriptor),
                                    operand(builder, data.payload)});
              builder.SetInsertPoint(invoke_normal_);
            } else {
              builder.CreateCall(eh_throw_,
                                 {operand(builder, data.type_descriptor),
                                  operand(builder, data.payload)});
            }
          } else {
            const mir::MirFunction& callee = unit_.functions.at(data.callee.value());
            const bool c_abi = callee.is_extern || callee.is_export || callee.is_c_abi;
            const CAggregate return_coercion =
                c_abi ? c_aggregate(callee.return_type) : CAggregate::None;
            llvm::Value* sret_slot = nullptr;
            std::vector<llvm::Value*> args;
            args.reserve(data.args.size() + 1);
            if (return_coercion == CAggregate::ByRef) {
              sret_slot = entry_alloca(builder, type(callee.return_type),
                                       types_.info(callee.return_type).align);
              args.push_back(sret_slot);
            }
            std::vector<TypeId> arg_types;
            arg_types.reserve(data.args.size());
            for (std::size_t i = 0; i < data.args.size(); ++i) {
              const mir::Operand& arg = data.args[i];
              arg_types.push_back(arg.type);
              llvm::Value* value = operand(builder, arg);
              // C ABI coercion applies to fixed and variadic aggregate arguments alike
              // (S17.2.R01); scalar varargs still get default promotions.
              const CAggregate coercion = c_abi ? c_aggregate(arg.type)
                                                : CAggregate::None;
              if (coercion == CAggregate::None && callee.is_variadic &&
                  i >= callee.params.size()) {
                value = promote_vararg(builder, value, arg.type);
              }
              if (is_value_coercion(coercion)) {
                llvm::Value* temp = entry_alloca(builder, value->getType(),
                                                 types_.info(arg.type).align);
                builder.CreateStore(value, temp);
                value = builder.CreateLoad(
                    coerce_type(arg.type),
                    builder.CreateBitCast(
                        temp, llvm::PointerType::get(context_, 0)));
              } else if (coercion == CAggregate::ByRef) {
                llvm::Value* temp = entry_alloca(builder, value->getType(),
                                                 types_.info(arg.type).align);
                builder.CreateStore(value, temp);
                value = temp;
              }
              args.push_back(value);
            }
            llvm::CallBase* call;
            if (invoke_unwind_ != nullptr) {
              call = builder.CreateInvoke(llvm_functions_.at(data.callee.value()),
                                          invoke_normal_, invoke_unwind_, args);
              builder.SetInsertPoint(invoke_normal_);
            } else {
              call = builder.CreateCall(llvm_functions_.at(data.callee.value()), args);
            }
            if (c_abi) {
              add_c_abi_call_attrs(call, callee.return_type, arg_types, 0);
            }
            if (data.has_destination) {
              if (is_value_coercion(return_coercion)) {
                builder.CreateStore(
                    call, builder.CreateBitCast(
                              slot(data.destination.local),
                              llvm::PointerType::get(context_, 0)));
              } else if (return_coercion == CAggregate::ByRef) {
                builder.CreateStore(
                    builder.CreateLoad(type(callee.return_type), sret_slot),
                    slot(data.destination.local));
              } else {
                builder.CreateStore(call, slot(data.destination.local));
              }
            }
          }
        },
        statement.data);
  }


  void Generator::lower_terminator(llvm::IRBuilder<>& builder, const mir::Terminator& terminator) {
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
            builder.CreateBr(block_at(data.target));
          } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
            llvm::Value* condition = operand(builder, data.condition);
            llvm::Value* test = builder.CreateICmpNE(
                condition, llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 0));
            builder.CreateCondBr(test, block_at(data.then_block), block_at(data.else_block));
          } else if constexpr (std::is_same_v<T, mir::ReturnTerminator>) {
            if (data.has_value) {
              llvm::Value* value = operand(builder, data.value);
              const mir::MirFunction& fn = *current_function_;
              const CAggregate coercion =
                  (fn.is_extern || fn.is_export || fn.is_c_abi) ? c_aggregate(fn.return_type)
                                                 : CAggregate::None;
              if (is_value_coercion(coercion)) {
                llvm::Value* temp = entry_alloca(builder, value->getType(),
                                                 types_.info(fn.return_type).align);
                builder.CreateStore(value, temp);
                llvm::Value* bits = builder.CreateLoad(
                    coerce_type(fn.return_type),
                    builder.CreateBitCast(
                        temp, llvm::PointerType::get(context_, 0)));
                builder.CreateRet(bits);
              } else if (coercion == CAggregate::ByRef) {
                builder.CreateStore(value, current_sret_);
                builder.CreateRetVoid();
              } else {
                builder.CreateRet(value);
              }
            } else {
              builder.CreateRetVoid();
            }
          } else {
            builder.CreateUnreachable();
          }
        },
        terminator);
  }

}  // namespace codegen_detail
}  // namespace muc
