// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      table-driven exception codegen: runtime entry points and type descriptors
// not:       invoke/landing-pad statement lowering (codegen_stmt.cpp) or the personality itself
// pass:      codegen
// concept:   LLVM code generation

#include "codegen/codegen_internal.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>

namespace muc {
namespace codegen_detail {

namespace {

// ABI constants shared with runtime/eh/muc_eh.h.
constexpr std::uint64_t kTypeDescriptorMagic = 0x4d554c414e544431ull;
constexpr std::uint32_t kTypeThrowable = 1u << 0;
constexpr std::uint32_t kTypeError = 1u << 1;
constexpr std::uint32_t kTypeException = 1u << 2;
constexpr std::uint32_t kTypeInterface = 1u << 3;

}  // namespace

void Generator::create_eh_runtime() {
  if (!unit_.unwind_exceptions) return;
  llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
  llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
  llvm::Type* ptr = llvm::PointerType::getUnqual(context_);

  eh_descriptor_type_ =
      llvm::StructType::create(context_, {i64, ptr, i32, i32, ptr, i64},
                               "muc.type_descriptor");
  const auto declare = [&](const char* name, llvm::Type* result,
                           std::initializer_list<llvm::Type*> params,
                           bool noreturn) {
    llvm::FunctionType* type =
        llvm::FunctionType::get(result, llvm::ArrayRef<llvm::Type*>(params), false);
    llvm::Function* function = llvm::Function::Create(
        type, llvm::GlobalValue::ExternalLinkage, name, module_.get());
    if (noreturn) function->addFnAttr(llvm::Attribute::NoReturn);
    return function;
  };
  eh_throw_ = declare("muc_rt_throw", llvm::Type::getVoidTy(context_), {ptr, ptr}, true);
  eh_rethrow_ = declare("muc_rt_rethrow", llvm::Type::getVoidTy(context_), {ptr}, true);
  eh_resume_ = declare("muc_rt_resume", llvm::Type::getVoidTy(context_), {ptr}, true);
  eh_terminate_ = declare("muc_rt_terminate", llvm::Type::getVoidTy(context_), {}, true);
  eh_uncaught_ = declare("muc_rt_uncaught", llvm::Type::getVoidTy(context_), {}, true);
  eh_begin_catch_ = declare("muc_rt_begin_catch", ptr, {ptr}, false);
  eh_end_catch_ = declare("muc_rt_end_catch", llvm::Type::getVoidTy(context_), {ptr}, false);
  eh_matches_ = declare("muc_rt_exception_matches", i32, {ptr, ptr}, false);
  eh_exception_type_ = declare("muc_rt_exception_type", ptr, {ptr}, false);

  // The personality symbol is only referenced; LLVM records it in the unwind tables. MinGW
  // routes it through the SEH shim, Unix through the Itanium entry point (runtime/eh).
  const bool seh = target_.os == Os::Windows && mingw_windows_;
  llvm::FunctionType* personality_type =
      llvm::FunctionType::get(i32, {i32, i32, i64, ptr, ptr}, false);
  personality_ = llvm::Function::Create(
      personality_type, llvm::GlobalValue::ExternalLinkage,
      seh ? "muc_personality_seh0" : "muc_personality", module_.get());

  // A landingpad clause needs a typeinfo constant; the custom personality ignores the type
  // table and only looks at the action being non-zero, so one shared marker suffices.
  catch_all_typeinfo_ = new llvm::GlobalVariable(
      *module_, llvm::Type::getInt8Ty(context_), true,
      llvm::GlobalValue::InternalLinkage,
      llvm::ConstantInt::get(llvm::Type::getInt8Ty(context_), 0),
      "__muc_catch_all");
}

bool Generator::conforms_to(TypeId concrete, TypeId interface_type) const {
  std::vector<TypeId> queue{concrete};
  for (std::size_t i = 0; i < queue.size(); ++i) {
    for (const mir::MirUnit::Conformance& conformance : unit_.conformances) {
      if (conformance.concrete != queue[i]) continue;
      if (conformance.interface_type == interface_type) return true;
      if (std::find(queue.begin(), queue.end(), conformance.interface_type) ==
          queue.end()) {
        queue.push_back(conformance.interface_type);
      }
    }
  }
  return false;
}

llvm::Constant* Generator::type_descriptor(TypeId id) {
  const TypeId base = types_.unqualified(id);
  if (const auto found = type_descriptors_.find(base.value());
      found != type_descriptors_.end()) {
    return found->second;
  }
  llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
  llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
  llvm::Type* ptr = llvm::PointerType::getUnqual(context_);

  const bool interface = types_.is_interface(base);
  std::uint32_t flags = 0;
  const bool is_error =
      base == types_.error_interface_type() ||
      (!interface && conforms_to(base, types_.error_interface_type()));
  const bool is_exception =
      base == types_.exception_interface_type() ||
      (!interface && conforms_to(base, types_.exception_interface_type()));
  if (interface) flags |= kTypeInterface;
  if (is_error) flags |= kTypeThrowable | kTypeError;
  if (is_exception) flags |= kTypeThrowable | kTypeException;
  // A class descriptor is emitted only because the type is thrown or caught, which the
  // language already restricts to throwable classes.
  if (!interface) flags |= kTypeThrowable;

  std::vector<TypeId> interfaces;
  if (!interface) {
    std::vector<TypeId> queue{base};
    for (std::size_t i = 0; i < queue.size(); ++i) {
      for (const mir::MirUnit::Conformance& conformance : unit_.conformances) {
        if (conformance.concrete != queue[i]) continue;
        if (std::find(interfaces.begin(), interfaces.end(),
                      conformance.interface_type) != interfaces.end()) {
          continue;
        }
        interfaces.push_back(conformance.interface_type);
        queue.push_back(conformance.interface_type);
      }
    }
  }

  llvm::Constant* interface_array =
      llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptr));
  std::uint32_t interface_count = 0;
  if (!interfaces.empty()) {
    std::vector<llvm::Constant*> elements;
    elements.reserve(interfaces.size());
    for (TypeId implemented : interfaces) elements.push_back(type_descriptor(implemented));
    llvm::ArrayType* array_type = llvm::ArrayType::get(ptr, elements.size());
    llvm::Constant* initializer = llvm::ConstantArray::get(array_type, elements);
    auto* global = new llvm::GlobalVariable(
        *module_, array_type, true, llvm::GlobalValue::InternalLinkage, initializer,
        "__muc_type_" + std::to_string(base.value()) + "_interfaces");
    interface_array = global;
    interface_count = static_cast<std::uint32_t>(elements.size());
  }

  llvm::Constant* name = llvm::cast<llvm::Constant>(
      string_literal(types_.name(base)));
  llvm::Constant* initializer = llvm::ConstantStruct::get(
      eh_descriptor_type_,
      {llvm::ConstantInt::get(i64, kTypeDescriptorMagic), name,
       llvm::ConstantInt::get(i32, flags),
       llvm::ConstantInt::get(i32, interface_count), interface_array,
       llvm::ConstantInt::get(i64, static_cast<std::uint64_t>(base.value()))});
  auto* global = new llvm::GlobalVariable(
      *module_, eh_descriptor_type_, true, llvm::GlobalValue::InternalLinkage,
      initializer, "__muc_type_" + std::to_string(base.value()));
  type_descriptors_[base.value()] = global;
  return global;
}

llvm::Value* Generator::emit_exception_object(llvm::IRBuilder<>& builder,
                                              TypeId class_type) {
  const TypeInfo& info = types_.info(class_type);
  const std::uint64_t bytes = (info.object_bits + 7) / 8;
  llvm::Value* raw = emit_alloc(
      builder,
      llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), bytes),
      std::max<std::uint64_t>(8, info.object_align));
  // The allocation starts with the packed strong/weak counts; the throw transfers the
  // object's single reference to the runtime.
  builder.CreateStore(llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1), raw);
  return raw;
}

}  // namespace codegen_detail
}  // namespace muc
