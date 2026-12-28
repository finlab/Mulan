// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      pending-mode exception state block accesses (task-local accessor or TLS global)
// not:       the state block's runtime definition (runtime/task/muc_task.c)
// pass:      codegen
// concept:   LLVM code generation

#include "codegen/codegen_internal.hpp"

#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/IRBuilder.h>

namespace muc {
namespace codegen_detail {

namespace {
// Field indices of `muc.exc_state` = `{ptr, i64, ptr, i64, i8}`; shared with MucExcState
// in runtime/task/muc_task.c.
constexpr unsigned kExcValue = 0;
constexpr unsigned kExcTag = 1;
constexpr unsigned kExcMessage = 2;
constexpr unsigned kExcMessageLen = 3;
constexpr unsigned kExcPending = 4;
}  // namespace

llvm::Value* Generator::exc_state_ptr(llvm::IRBuilder<>& builder) {
  if (task_exc_state_fn_ != nullptr) return builder.CreateCall(task_exc_state_fn_);
  return exc_state_global_;
}

llvm::Value* Generator::exc_field_address(llvm::IRBuilder<>& builder, unsigned index) {
  return builder.CreateStructGEP(exc_state_type_, exc_state_ptr(builder), index);
}

llvm::Value* Generator::load_exc_value(llvm::IRBuilder<>& builder) {
  return builder.CreateLoad(llvm::PointerType::getUnqual(context_),
                            exc_field_address(builder, kExcValue));
}

void Generator::store_exc_value(llvm::IRBuilder<>& builder, llvm::Value* value) {
  builder.CreateStore(value, exc_field_address(builder, kExcValue));
}

llvm::Value* Generator::load_exc_tag(llvm::IRBuilder<>& builder) {
  return builder.CreateLoad(llvm::Type::getInt64Ty(context_),
                            exc_field_address(builder, kExcTag));
}

void Generator::store_exc_tag(llvm::IRBuilder<>& builder, llvm::Value* value) {
  builder.CreateStore(value, exc_field_address(builder, kExcTag));
}

llvm::Value* Generator::load_exc_message(llvm::IRBuilder<>& builder) {
  return builder.CreateLoad(llvm::PointerType::getUnqual(context_),
                            exc_field_address(builder, kExcMessage));
}

void Generator::store_exc_message(llvm::IRBuilder<>& builder, llvm::Value* value) {
  builder.CreateStore(value, exc_field_address(builder, kExcMessage));
}

llvm::Value* Generator::load_exc_message_len(llvm::IRBuilder<>& builder) {
  return builder.CreateLoad(llvm::Type::getInt64Ty(context_),
                            exc_field_address(builder, kExcMessageLen));
}

void Generator::store_exc_message_len(llvm::IRBuilder<>& builder, llvm::Value* value) {
  builder.CreateStore(value, exc_field_address(builder, kExcMessageLen));
}

llvm::Value* Generator::load_exc_pending(llvm::IRBuilder<>& builder) {
  return builder.CreateLoad(llvm::Type::getInt8Ty(context_),
                            exc_field_address(builder, kExcPending));
}

void Generator::store_exc_pending(llvm::IRBuilder<>& builder, llvm::Value* value) {
  builder.CreateStore(value, exc_field_address(builder, kExcPending));
}

}  // namespace codegen_detail
}  // namespace muc
