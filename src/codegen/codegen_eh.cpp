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
#include <llvm/Support/Alignment.h>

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

void Generator::create_unit_init_reporter() {
  bool needed = false;
  for (const mir::MirFunction& function : unit_.functions) {
    if (function.is_extern &&
        interner_.view(function.name) == "__muc_report_unit_init_exception") {
      needed = true;
      break;
    }
  }
  if (!needed) return;
  llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
  llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
  llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
  llvm::Function* reporter = llvm::Function::Create(
      llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {}, false),
      llvm::GlobalValue::ExternalLinkage, "__muc_report_unit_init_exception",
      module_.get());
  llvm::BasicBlock* entry =
      llvm::BasicBlock::Create(context_, "entry", reporter);
  llvm::IRBuilder<> builder(entry);
  llvm::Value* tag = builder.CreateLoad(i64, exc_tag_);
  llvm::Value* type_name = builder.CreateCall(tag_name_function(), {tag});
  builder.CreateCall(printf_, {string_literal("uncaught %s"), type_name});
  llvm::Value* message = builder.CreateLoad(ptr, exc_message_);
  llvm::Value* message_len = builder.CreateLoad(i64, exc_message_len_);
  llvm::Value* has_message = builder.CreateAnd(
      builder.CreateICmpNE(message, llvm::ConstantPointerNull::get(
                                        llvm::cast<llvm::PointerType>(ptr))),
      builder.CreateICmpSGT(message_len, llvm::ConstantInt::get(i64, 0)));
  llvm::BasicBlock* with_message =
      llvm::BasicBlock::Create(context_, "uncaught.msg", reporter);
  llvm::BasicBlock* after_message =
      llvm::BasicBlock::Create(context_, "uncaught.after", reporter);
  builder.CreateCondBr(has_message, with_message, after_message);
  builder.SetInsertPoint(with_message);
  builder.CreateCall(printf_,
                     {string_literal(": %.*s"), builder.CreateTrunc(message_len, i32),
                      message});
  builder.CreateBr(after_message);
  builder.SetInsertPoint(after_message);
  builder.CreateCall(printf_, {string_literal("\n")});
  llvm::FunctionCallee flush = module_->getOrInsertFunction(
      "fflush", llvm::FunctionType::get(i32, {ptr}, false));
  builder.CreateCall(flush, {llvm::ConstantPointerNull::get(
                                llvm::cast<llvm::PointerType>(ptr))});
  if (unit_.unwind_exceptions) {
    llvm::FunctionCallee cleanup = module_->getOrInsertFunction(
        "muc_rt_unit_boundary_cleanup",
        llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {}, false));
    builder.CreateCall(cleanup, {});
  }
  builder.CreateRetVoid();
}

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
  eh_throw_msg_ = declare("muc_rt_throw_msg", llvm::Type::getVoidTy(context_),
                          {ptr, ptr, ptr, i64}, true);
  eh_throw_oom_ =
      declare("muc_rt_throw_oom", llvm::Type::getVoidTy(context_), {ptr, ptr}, true);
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

std::vector<TypeId> Generator::throwable_classes() const {
  std::vector<TypeId> classes;
  for (const mir::MirUnit::Conformance& conformance : unit_.conformances) {
    const TypeId concrete = conformance.concrete;
    if (!types_.is_class(concrete)) continue;
    // Exception objects keep the immutable class model (14 S14.1.R02); the exception runtime
    // releases payloads through the non-atomic class hook, so a shared class must never
    // become a runtime throwable.
    if (types_.is_shared_class(concrete)) continue;
    if (!types_.is_const_decl(concrete)) continue;
    if (!conforms_to(concrete, types_.error_interface_type()) &&
        !conforms_to(concrete, types_.exception_interface_type())) {
      continue;
    }
    if (std::find(classes.begin(), classes.end(), concrete) == classes.end()) {
      classes.push_back(concrete);
    }
  }
  return classes;
}

llvm::Function* Generator::tag_descriptor_function() {
  if (tag_descriptor_fn_ != nullptr) return tag_descriptor_fn_;
  llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
  llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
  tag_descriptor_fn_ = llvm::Function::Create(
      llvm::FunctionType::get(ptr, {i64}, false), llvm::GlobalValue::InternalLinkage,
      "__muc_descriptor_for_tag", module_.get());
  llvm::IRBuilder<> builder(
      llvm::BasicBlock::Create(context_, "entry", tag_descriptor_fn_));
  llvm::Value* tag = tag_descriptor_fn_->getArg(0);
  llvm::BasicBlock* miss = llvm::BasicBlock::Create(
      context_, "descriptor.miss", tag_descriptor_fn_);
  llvm::BasicBlock* current = builder.GetInsertBlock();
  for (TypeId concrete : throwable_classes()) {
    llvm::BasicBlock* hit = llvm::BasicBlock::Create(
        context_, "descriptor.hit", tag_descriptor_fn_);
    llvm::BasicBlock* next = llvm::BasicBlock::Create(
        context_, "descriptor.next", tag_descriptor_fn_);
    builder.SetInsertPoint(current);
    llvm::Value* equal = builder.CreateICmpEQ(
        tag, llvm::ConstantInt::get(i64, static_cast<std::uint64_t>(concrete.value())));
    builder.CreateCondBr(equal, hit, next);
    builder.SetInsertPoint(hit);
    builder.CreateRet(type_descriptor(concrete));
    current = next;
  }
  builder.SetInsertPoint(current);
  builder.CreateBr(miss);
  builder.SetInsertPoint(miss);
  builder.CreateRet(llvm::ConstantPointerNull::get(
      llvm::cast<llvm::PointerType>(ptr)));
  return tag_descriptor_fn_;
}

llvm::Function* Generator::throwable_tag_predicate() {
  if (throwable_tag_fn_ != nullptr) return throwable_tag_fn_;
  llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
  llvm::Type* i1 = llvm::Type::getInt1Ty(context_);
  throwable_tag_fn_ = llvm::Function::Create(
      llvm::FunctionType::get(i1, {i64}, false), llvm::GlobalValue::InternalLinkage,
      "__muc_is_throwable_tag", module_.get());
  llvm::IRBuilder<> builder(
      llvm::BasicBlock::Create(context_, "entry", throwable_tag_fn_));
  llvm::Value* tag = throwable_tag_fn_->getArg(0);
  llvm::Value* result = llvm::ConstantInt::getFalse(context_);
  for (TypeId concrete : throwable_classes()) {
    llvm::Value* equal = builder.CreateICmpEQ(
        tag, llvm::ConstantInt::get(i64, static_cast<std::uint64_t>(concrete.value())));
    result = builder.CreateOr(result, equal);
  }
  builder.CreateRet(result);
  return throwable_tag_fn_;
}

llvm::Function* Generator::tag_name_function() {
  if (tag_name_fn_ != nullptr) return tag_name_fn_;
  llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
  llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
  tag_name_fn_ = llvm::Function::Create(
      llvm::FunctionType::get(ptr, {i64}, false), llvm::GlobalValue::InternalLinkage,
      "__muc_name_for_tag", module_.get());
  llvm::IRBuilder<> builder(
      llvm::BasicBlock::Create(context_, "entry", tag_name_fn_));
  llvm::Value* tag = tag_name_fn_->getArg(0);
  llvm::BasicBlock* current = builder.GetInsertBlock();
  const auto make_next = [&]() {
    return llvm::BasicBlock::Create(context_, "name.next", tag_name_fn_);
  };
  for (TypeId concrete : throwable_classes()) {
    llvm::BasicBlock* hit = llvm::BasicBlock::Create(context_, "name.hit",
                                                    tag_name_fn_);
    llvm::BasicBlock* next = make_next();
    builder.SetInsertPoint(current);
    builder.CreateCondBr(
        builder.CreateICmpEQ(tag, llvm::ConstantInt::get(
                                      i64, static_cast<std::uint64_t>(concrete.value()))),
        hit, next);
    builder.SetInsertPoint(hit);
    builder.CreateRet(string_literal(types_.name(concrete)));
    current = next;
  }
  builder.SetInsertPoint(current);
  builder.CreateRet(string_literal("exception"));
  return tag_name_fn_;
}

std::pair<llvm::Value*, llvm::Value*> Generator::build_message(
    llvm::IRBuilder<>& builder, const std::string& format,
    const std::vector<mir::Operand>& args) {
  llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
  llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
  if (format.empty() && args.empty()) {
    return {llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptr)),
            llvm::ConstantInt::get(i64, 0)};
  }
  if (args.empty()) {
    return {string_literal(format),
            llvm::ConstantInt::get(i64, static_cast<std::uint64_t>(format.size()))};
  }
  constexpr std::uint64_t kBufferSize = 512;
  llvm::Value* buffer = nullptr;
  if (unit_.unwind_exceptions) {
    buffer = builder.CreateAlloca(llvm::ArrayType::get(llvm::Type::getInt8Ty(context_),
                                                       kBufferSize),
                                  nullptr, "muc.msg");
  } else {
    auto* global = new llvm::GlobalVariable(
        *module_, llvm::ArrayType::get(llvm::Type::getInt8Ty(context_), kBufferSize),
        false, llvm::GlobalValue::InternalLinkage,
        llvm::ConstantAggregateZero::get(
            llvm::ArrayType::get(llvm::Type::getInt8Ty(context_), kBufferSize)),
        "__muc_msg_" + std::to_string(message_buffer_counter_++));
    buffer = global;
  }
  llvm::FunctionCallee snprintf_fn = module_->getOrInsertFunction(
      "snprintf",
      llvm::FunctionType::get(llvm::Type::getInt32Ty(context_),
                              {ptr, i64, ptr}, true));
  std::vector<llvm::Value*> call_args{
      buffer, llvm::ConstantInt::get(i64, static_cast<std::uint64_t>(kBufferSize)),
      string_literal(format)};
  for (const mir::Operand& argument : args) {
    llvm::Value* value = operand(builder, argument);
    const bool signed_value =
        types_.is_integer(argument.type) && types_.is_signed_integer(argument.type);
    value = signed_value ? builder.CreateSExtOrTrunc(value, i64)
                         : builder.CreateZExtOrTrunc(value, i64);
    call_args.push_back(value);
  }
  llvm::Value* written = builder.CreateCall(snprintf_fn, call_args);
  llvm::Value* length = builder.CreateSExtOrTrunc(written, i64);
  length = builder.CreateSelect(
      builder.CreateICmpSLT(length, llvm::ConstantInt::get(i64, 0)),
      llvm::ConstantInt::get(i64, 0), length);
  length = builder.CreateSelect(
      builder.CreateICmpSGT(length, llvm::ConstantInt::get(i64, kBufferSize - 1)),
      llvm::ConstantInt::get(i64, kBufferSize - 1), length);
  return {buffer, length};
}

std::pair<llvm::Value*, llvm::Value*> Generator::exception_message_from_object(
    llvm::IRBuilder<>& builder, TypeId class_type, llvm::Value* payload) {
  llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
  llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
  llvm::Value* no_ptr = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptr));
  llvm::Value* zero = llvm::ConstantInt::get(i64, 0);
  const TypeId base = types_.unqualified(class_type);
  if (!types_.is_class(base)) return {no_ptr, zero};
  const TypeInfo& info = types_.info(base);
  for (std::size_t i = 0; i < info.fields.size(); ++i) {
    if (info.fields[i].name != "message") continue;
    const TypeId field_type = types_.unqualified(info.fields[i].type);
    llvm::Value* field_addr =
        object_address(builder, base, payload, static_cast<std::uint32_t>(i));
    if (types_.is_pointer(field_type) &&
        types_.unqualified(types_.info(field_type).element) == types_.char_type()) {
      llvm::Value* data = builder.CreateLoad(ptr, field_addr);
      return {data, llvm::ConstantInt::get(i64, static_cast<std::uint64_t>(-1))};
    }
    std::string_view name = types_.name(field_type);
    const std::size_t dot = name.rfind('.');
    if (dot != std::string_view::npos) name = name.substr(dot + 1);
    if (!types_.is_struct(field_type) || name != "String") continue;
    // The compiler must not depend on String's layout. Ask the library contract for the
    // non-allocating bytes/length view (std.core.string implements both methods).
    const mir::MirFunction* data_fn = nullptr;
    const mir::MirFunction* len_fn = nullptr;
    for (const mir::MirFunction& function : unit_.functions) {
      const std::string_view function_name = interner_.view(function.name);
      if (function_name == "String.__message_data") data_fn = &function;
      if (function_name == "String.__message_len") len_fn = &function;
    }
    if (data_fn == nullptr || len_fn == nullptr ||
        data_fn->id.value() >= llvm_functions_.size() ||
        len_fn->id.value() >= llvm_functions_.size()) {
      return {no_ptr, zero};
    }
    llvm::Function* data_function = llvm_functions_.at(data_fn->id.value());
    llvm::Function* len_function = llvm_functions_.at(len_fn->id.value());
    if (data_function == nullptr || len_function == nullptr) return {no_ptr, zero};
    llvm::Value* data = builder.CreateCall(data_function, {field_addr});
    llvm::Value* len_value = builder.CreateCall(len_function, {field_addr});
    llvm::Value* len = builder.CreateSExtOrTrunc(len_value, i64);
    return {data, len};
  }
  return {no_ptr, zero};
}

llvm::Function* Generator::tag_message_function() {
  if (tag_message_fn_ != nullptr) return tag_message_fn_;
  llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
  llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
  llvm::StructType* pair_type =
      llvm::StructType::get(context_, {ptr, i64});
  tag_message_fn_ = llvm::Function::Create(
      llvm::FunctionType::get(pair_type, {i64, ptr}, false),
      llvm::GlobalValue::InternalLinkage, "__muc_message_for_tag", module_.get());
  llvm::IRBuilder<> builder(
      llvm::BasicBlock::Create(context_, "entry", tag_message_fn_));
  llvm::Value* tag = tag_message_fn_->getArg(0);
  llvm::Value* payload = tag_message_fn_->getArg(1);
  llvm::BasicBlock* current = builder.GetInsertBlock();
  for (TypeId concrete : throwable_classes()) {
    llvm::BasicBlock* hit = llvm::BasicBlock::Create(context_, "msg.hit",
                                                    tag_message_fn_);
    llvm::BasicBlock* next = llvm::BasicBlock::Create(context_, "msg.next",
                                                     tag_message_fn_);
    builder.SetInsertPoint(current);
    builder.CreateCondBr(
        builder.CreateICmpEQ(tag, llvm::ConstantInt::get(
                                      i64, static_cast<std::uint64_t>(concrete.value()))),
        hit, next);
    builder.SetInsertPoint(hit);
    auto [message, length] = exception_message_from_object(builder, concrete, payload);
    llvm::Value* pair = llvm::UndefValue::get(pair_type);
    pair = builder.CreateInsertValue(pair, message, {0});
    pair = builder.CreateInsertValue(pair, length, {1});
    builder.CreateRet(pair);
    current = next;
  }
  builder.SetInsertPoint(current);
  llvm::Value* empty = llvm::UndefValue::get(pair_type);
  empty = builder.CreateInsertValue(
      empty, llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptr)), {0});
  empty = builder.CreateInsertValue(empty, llvm::ConstantInt::get(i64, 0), {1});
  builder.CreateRet(empty);
  return tag_message_fn_;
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
  // The allocation starts with the class header: [strong:u32|weak:u32|borrow:u32|flags:u32].
  // The throw transfers the object's single reference to the runtime; the borrow/flags word
  // must start zeroed so borrow checks see no active borrows.
  llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
  builder.CreateStore(llvm::ConstantInt::get(i64, 1), raw);
  builder.CreateStore(llvm::ConstantInt::get(i64, 0),
                      builder.CreateGEP(i64, raw, llvm::ConstantInt::get(i64, 1)));
  return raw;
}

llvm::Value* Generator::is_static_object(llvm::IRBuilder<>& builder,
                                         llvm::Value* pointer) {
  llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
  llvm::Value* flags_address =
      builder.CreateGEP(llvm::Type::getInt8Ty(context_), pointer,
                        llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 12));
  llvm::Value* flags = builder.CreateLoad(i32, flags_address);
  return builder.CreateICmpNE(
      builder.CreateAnd(flags, llvm::ConstantInt::get(i32, kStaticObjectFlag)),
      llvm::ConstantInt::get(i32, 0));
}

llvm::Value* Generator::oom_payload_object() {
  if (oom_payload_ != nullptr) return oom_payload_;
  const TypeId oom = types_.out_of_memory_error_type();
  const TypeInfo& info = types_.info(oom);
  const std::uint64_t bytes =
      std::max<std::uint64_t>(16, (info.object_bits + 7) / 8);
  llvm::Type* i8 = llvm::Type::getInt8Ty(context_);
  llvm::ArrayType* type = llvm::ArrayType::get(i8, bytes);
  std::vector<llvm::Constant*> initial;
  initial.reserve(bytes);
  for (std::uint64_t i = 0; i < bytes; ++i) {
    std::uint8_t byte = 0;
    if (i == 0) byte = 1;  // strong = 1 (immortal; RC hooks skip static objects)
    if (i == 12) byte = static_cast<std::uint8_t>(kStaticObjectFlag);
    initial.push_back(llvm::ConstantInt::get(i8, byte));
  }
  oom_payload_ = new llvm::GlobalVariable(
      *module_, type, true, llvm::GlobalValue::InternalLinkage,
      llvm::ConstantArray::get(type, initial), "__muc_oom_object");
  oom_payload_->setAlignment(llvm::Align(8));
  return oom_payload_;
}

}  // namespace codegen_detail
}  // namespace muc
