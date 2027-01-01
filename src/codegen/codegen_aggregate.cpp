// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      aggregate, class, interface, and lifecycle helpers
// not:       scalar expression lowering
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
#include <tuple>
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

  llvm::Value* Generator::iface_vtable(const mir::MirUnit::Conformance& conformance) {
    const std::uint64_t key =
        (static_cast<std::uint64_t>(conformance.concrete.value()) << 32) |
        conformance.interface_type.value();
    const auto cached = iface_tables_.find(key);
    if (cached != iface_tables_.end()) return cached->second;
    llvm::PointerType* ptr_ty = llvm::PointerType::getUnqual(context_);
    std::vector<llvm::Constant*> slots;
    // Slot 0: shared flag (non-null for a shared class); slot 1: drop; methods follow.
    slots.push_back(
        types_.is_shared_class(conformance.concrete)
            ? llvm::ConstantExpr::getIntToPtr(
                  llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1), ptr_ty)
            : llvm::ConstantPointerNull::get(ptr_ty));
    slots.push_back(class_drop(conformance.concrete));
    for (FuncId method : conformance.methods) {
      slots.push_back(llvm_functions_.at(method.value()));
    }
    auto* array_type =
        llvm::ArrayType::get(llvm::PointerType::getUnqual(context_), slots.size());
    auto* table = new llvm::GlobalVariable(
        *module_, array_type, true, llvm::GlobalValue::InternalLinkage,
        llvm::ConstantArray::get(array_type, slots), ".iface.vtable");
    iface_tables_[key] = table;
    return table;
  }


  llvm::Function* Generator::iface_table(TypeId interface_type) {
    const auto cached = iface_lookup_.find(interface_type.value());
    if (cached != iface_lookup_.end()) return cached->second;
    llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
    llvm::Function* function = llvm::Function::Create(
        llvm::FunctionType::get(ptr, {llvm::Type::getInt64Ty(context_)}, false),
        llvm::GlobalValue::InternalLinkage,
        "muc_iface_" + std::to_string(interface_type.value()), *module_);
    iface_lookup_[interface_type.value()] = function;

    llvm::IRBuilder<> builder(llvm::BasicBlock::Create(context_, "entry", function));
    llvm::Value* tag = function->getArg(0);
    llvm::BasicBlock* current = builder.GetInsertBlock();
    for (const mir::MirUnit::Conformance& conformance : unit_.conformances) {
      if (conformance.interface_type != interface_type) continue;
      llvm::BasicBlock* hit =
          llvm::BasicBlock::Create(context_, "iface.hit", function);
      llvm::BasicBlock* next =
          llvm::BasicBlock::Create(context_, "iface.next", function);
      builder.SetInsertPoint(current);
      llvm::Value* equal = builder.CreateICmpEQ(
          tag, llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_),
                                      static_cast<std::uint64_t>(
                                          conformance.concrete.value())));
      builder.CreateCondBr(equal, hit, next);
      builder.SetInsertPoint(hit);
      builder.CreateRet(iface_vtable(conformance));
      current = next;
    }
    builder.SetInsertPoint(current);
    builder.CreateRet(llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptr)));
    return function;
  }


  llvm::StructType* Generator::typeinfo_struct_type() {
    if (typeinfo_struct_ == nullptr) {
      typeinfo_struct_ = llvm::StructType::get(
          context_, {llvm::PointerType::getUnqual(context_),
                     llvm::Type::getInt64Ty(context_), llvm::Type::getInt64Ty(context_),
                     llvm::Type::getInt64Ty(context_), llvm::Type::getInt64Ty(context_)});
    }
    return typeinfo_struct_;
  }

  llvm::GlobalVariable* Generator::typeinfo_descriptor(TypeId type) {
    const std::uint32_t key = type.value();
    if (const auto found = typeinfo_descriptors_.find(key);
        found != typeinfo_descriptors_.end()) {
      return found->second;
    }
    std::string name = "null";
    std::uint64_t size = 0;
    std::uint64_t align = 1;
    if (key != 0 && types_.valid(type)) {
      name = std::string(types_.name(type));
      const TypeInfo& info = types_.info(type);
      size = (info.bits + 7) / 8;
      align = info.align == 0 ? 1 : info.align;
    } else if (key == 0) {
      name = "null";
    }
    llvm::Constant* name_data =
        llvm::ConstantDataArray::getString(context_, llvm::StringRef(name), true);
    auto* name_type = llvm::ArrayType::get(llvm::Type::getInt8Ty(context_), name.size() + 1);
    auto* name_global = new llvm::GlobalVariable(
        *module_, name_type, true, llvm::GlobalValue::InternalLinkage, name_data,
        "muc.typeinfo.name." + std::to_string(key));
    name_global->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
    auto* descriptor = new llvm::GlobalVariable(
        *module_, typeinfo_struct_type(), true, llvm::GlobalValue::InternalLinkage,
        llvm::ConstantStruct::get(typeinfo_struct_type(),
                                  {name_global, llvm::ConstantInt::get(i64, name.size()),
                                   llvm::ConstantInt::get(i64, size),
                                   llvm::ConstantInt::get(i64, align),
                                   llvm::ConstantInt::get(i64, key)}),
        "muc.typeinfo." + std::to_string(key));
    descriptor->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    typeinfo_descriptors_[key] = descriptor;
    return descriptor;
  }

  llvm::Function* Generator::typeinfo_lookup() {
    if (typeinfo_lookup_ != nullptr) return typeinfo_lookup_;
    llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
    llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
    llvm::Function* function = llvm::Function::Create(
        llvm::FunctionType::get(ptr, {i64}, false), llvm::GlobalValue::InternalLinkage,
        "muc_typeinfo_lookup", *module_);
    typeinfo_lookup_ = function;
    std::vector<std::uint32_t> ids;
    ids.push_back(0);
    for (std::uint32_t id : unit_.type_info_ids) ids.push_back(id);
    if (unit_.uses_dynamic_type_info) {
      for (const mir::MirUnit::Conformance& conformance : unit_.conformances) {
        ids.push_back(conformance.concrete.value());
      }
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());

    llvm::IRBuilder<> builder(llvm::BasicBlock::Create(context_, "entry", function));
    llvm::Value* id = function->getArg(0);
    for (std::uint32_t entry : ids) {
      llvm::BasicBlock* hit = llvm::BasicBlock::Create(context_, "typeinfo.hit", function);
      llvm::BasicBlock* next = llvm::BasicBlock::Create(context_, "typeinfo.next", function);
      llvm::Value* equal =
          builder.CreateICmpEQ(id, llvm::ConstantInt::get(i64, entry));
      builder.CreateCondBr(equal, hit, next);
      builder.SetInsertPoint(hit);
      builder.CreateRet(typeinfo_descriptor(TypeId{entry}));
      builder.SetInsertPoint(next);
    }
    builder.CreateRet(typeinfo_descriptor(TypeId{0}));
    return function;
  }

  llvm::Function* Generator::class_drop(TypeId id) {
    const TypeId base = types_.unqualified(id);
    const auto found = drop_functions_.find(base.value());
    if (found != drop_functions_.end()) return found->second;

    llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
    llvm::Type* void_type = llvm::Type::getVoidTy(context_);
    llvm::Function* function = llvm::Function::Create(
        llvm::FunctionType::get(void_type, {ptr}, false), llvm::Function::ExternalLinkage,
        "muc_rt_drop_" + std::to_string(base.value()), *module_);
    drop_functions_[base.value()] = function;

    llvm::BasicBlock* entry = llvm::BasicBlock::Create(context_, "entry", function);
    llvm::BasicBlock* body = llvm::BasicBlock::Create(context_, "body", function);
    llvm::BasicBlock* destroy = llvm::BasicBlock::Create(context_, "destroy", function);
    llvm::BasicBlock* free_block = llvm::BasicBlock::Create(context_, "free", function);
    llvm::BasicBlock* done = llvm::BasicBlock::Create(context_, "done", function);
    llvm::Value* object = function->getArg(0);
    llvm::IRBuilder<> builder(entry);
    builder.CreateCondBr(
        builder.CreateICmpEQ(object, llvm::ConstantPointerNull::get(
                                         llvm::cast<llvm::PointerType>(ptr))),
        done, body);

    builder.SetInsertPoint(body);
    const bool shared = types_.is_shared_class(base);
    llvm::Value* weak = nullptr;
    llvm::Value* next = nullptr;
    if (shared) {
      llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
      llvm::Value* previous = nullptr;
      if (atomic_counts_) {
        previous = builder.CreateAtomicRMW(
            llvm::AtomicRMWInst::Sub, object, llvm::ConstantInt::get(i32, 1),
            llvm::MaybeAlign(4), llvm::AtomicOrdering::AcquireRelease);
      } else {
        previous = builder.CreateLoad(i32, object);
        builder.CreateStore(builder.CreateSub(previous, llvm::ConstantInt::get(i32, 1)),
                            object);
      }
      next = builder.CreateSub(previous, llvm::ConstantInt::get(i32, 1));
      llvm::BasicBlock* after_sub =
          llvm::BasicBlock::Create(context_, "rc.after_sub", function);
      llvm::BasicBlock* underflow =
          llvm::BasicBlock::Create(context_, "rc.underflow", function);
      builder.CreateCondBr(
          builder.CreateICmpEQ(previous, llvm::ConstantInt::get(i32, 0)), underflow,
          after_sub);
      builder.SetInsertPoint(underflow);
      builder.CreateCall(abort_);
      builder.CreateUnreachable();
      builder.SetInsertPoint(after_sub);
    } else {
      llvm::BasicBlock* decrement =
          llvm::BasicBlock::Create(context_, "rc.decrement", function);
      builder.CreateCondBr(is_static_object(builder, object), done, decrement);
      builder.SetInsertPoint(decrement);
      llvm::Value* strong = nullptr;
      std::tie(strong, weak) = load_rc_counts(builder, object);
      next = builder.CreateSub(
          strong, llvm::ConstantInt::get(llvm::Type::getInt32Ty(context_), 1));
      builder.CreateStore(pack_rc_counts(builder, next, weak), object);
    }
    builder.CreateCondBr(
        builder.CreateICmpEQ(next, llvm::ConstantInt::get(
                                       llvm::Type::getInt32Ty(context_), 0)),
        destroy, done);

    builder.SetInsertPoint(destroy);
    const std::string dtor_name = std::string(types_.name(base)) + ".__dtor";
    for (std::size_t i = 0; i < unit_.functions.size(); ++i) {
      if (std::string(interner_.view(unit_.functions[i].name)) == dtor_name) {
        builder.CreateCall(llvm_functions_[i], {object});
        break;
      }
    }
    for (std::size_t i = 0; i < types_.info(base).fields.size(); ++i) {
      const TypeId field_type = types_.info(base).fields[i].type;
      llvm::Value* field_address =
          object_address(builder, base, object, static_cast<std::uint32_t>(i));
      emit_release_at(builder, field_type, field_address);
    }
    if (shared) {
      llvm::PointerType* ptr_ty = llvm::PointerType::getUnqual(context_);
      llvm::Value* gate_slot = builder.CreateGEP(
          llvm::Type::getInt8Ty(context_), object,
          llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_),
                                 types_.info(base).gate_offset));
      uses_gate_runtime_ = true;
      llvm::Value* gate = builder.CreateLoad(ptr_ty, gate_slot);
      llvm::BasicBlock* gate_destroy =
          llvm::BasicBlock::Create(context_, "gate.destroy", function);
      llvm::BasicBlock* gate_done =
          llvm::BasicBlock::Create(context_, "gate.done", function);
      builder.CreateCondBr(
          builder.CreateICmpEQ(gate, llvm::ConstantPointerNull::get(ptr_ty)),
          gate_done, gate_destroy);
      builder.SetInsertPoint(gate_destroy);
      llvm::FunctionCallee destroy_fn = module_->getOrInsertFunction(
          "muc_rt_gate_destroy",
          llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {ptr_ty}, false));
      builder.CreateCall(destroy_fn, {gate});
      builder.CreateBr(gate_done);
      builder.SetInsertPoint(gate_done);
      builder.CreateBr(free_block);
    } else {
      builder.CreateCondBr(
          builder.CreateICmpEQ(weak, llvm::ConstantInt::get(
                                         llvm::Type::getInt32Ty(context_), 0)),
          free_block, done);
    }
    builder.SetInsertPoint(free_block);
    emit_free(builder, object);
    builder.CreateBr(done);

    builder.SetInsertPoint(done);
    builder.CreateRetVoid();
    return function;
  }


  [[nodiscard]] bool Generator::value_has_dtor(TypeId id) const {
    if (!types_.valid(id)) return false;
    if (types_.is_const(id)) return value_has_dtor(types_.unqualified(id));
    switch (types_.kind(id)) {
      case TypeKind::Struct: {
        if (unit_.destructors.contains(id.value())) return true;
        for (const StructField& field : types_.info(id).fields) {
          if (value_has_dtor(field.type)) return true;
        }
        return false;
      }
      case TypeKind::Array: return value_has_dtor(types_.info(id).element);
      case TypeKind::Variant: {
        for (const VariantAlt& alternative : types_.info(id).alternatives) {
          for (TypeId payload : alternative.payload) {
            if (value_has_dtor(payload)) return true;
          }
        }
        return false;
      }
      default: return false;
    }
  }


  [[nodiscard]] bool Generator::aggregate_lifecycle(TypeId id) const {
    const TypeId base = types_.unqualified(id);
    if (!types_.needs_lifecycle(base) && !value_has_dtor(base)) return false;
    const TypeKind k = types_.kind(base);
    return k == TypeKind::Variant || k == TypeKind::Struct || k == TypeKind::Array;
  }


  llvm::Value* Generator::operand_address(llvm::IRBuilder<>& builder, const mir::Operand& value) {
    if (const auto* place = std::get_if<mir::Place>(&value.value)) {
      return place_address(builder, *place);
    }
    // The spill slot must live in the entry block: an alloca in an inner block turns the
    // whole frame into a dynamic one (a __chkstk prologue that MinGW cannot link).
    llvm::Function* parent = builder.GetInsertBlock()->getParent();
    llvm::AllocaInst* slot = builder.CreateAlloca(type(value.type));
    llvm::BasicBlock& entry_block = parent->getEntryBlock();
    slot->removeFromParent();
    slot->insertInto(&entry_block, entry_block.getFirstInsertionPt());
    builder.CreateStore(operand(builder, value), slot);
    return slot;
  }


  llvm::Value* Generator::data_pointer_of(llvm::IRBuilder<>& builder, llvm::Value* value) {
    return builder.CreateExtractValue(value, {0});
  }


  std::uint64_t Generator::array_data_offset(TypeId element) const {
    const TypeId base = types_.unqualified(element);
    const std::uint64_t align =
        std::max<std::uint64_t>(1, types_.valid(base) ? types_.info(base).align : 1);
    return ((16 + align - 1) / align) * align;
  }


  llvm::Value* Generator::borrow_word_address(llvm::IRBuilder<>& builder, TypeId type_id,
                                   llvm::Value* handle) {
    const TypeId base = types_.unqualified(type_id);
    const std::uint64_t offset = types_.info(base).borrow_offset;
    return builder.CreateGEP(llvm::Type::getInt8Ty(context_), handle,
                             llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), offset));
  }


  void Generator::emit_release_at(llvm::IRBuilder<>& builder, TypeId type_id, llvm::Value* addr) {
    const TypeId base = types_.unqualified(type_id);
    if (aggregate_lifecycle(base)) {
      builder.CreateCall(aggregate_release_fn(base), {addr});
      return;
    }
    if (!types_.needs_lifecycle(base)) return;
    llvm::Value* value = builder.CreateLoad(type(type_id), addr);
    if (types_.is_weak(base)) {
      builder.CreateCall(weak_release_hook_, {value});
      return;
    }
    if (types_.is_delegate(base)) {
      builder.CreateCall(env_release_hook_,
                         {builder.CreateExtractValue(value, {1})});
      return;
    }
    if (types_.is_dynamic_array(base)) {
      const TypeId element = types_.unqualified(types_.info(base).element);
      llvm::Value* element_size = llvm::ConstantInt::get(
          llvm::Type::getInt64Ty(context_), (types_.info(element).bits + 7) / 8);
      const bool element_aggregate = aggregate_lifecycle(element);
      const bool interface_element = types_.is_interface_value(element);
      const bool class_element = types_.is_class(element);
      const bool other_handle_element =
          !element_aggregate && !interface_element && !class_element &&
          types_.needs_lifecycle(element);
      llvm::Function* hook = array_release_hook_;
      llvm::Value* element_drop =
          llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(context_));
      if (element_aggregate || other_handle_element) {
        hook = array_release_struct_hook_;
        element_drop = aggregate_release_fn(element);
      } else if (interface_element) {
        hook = array_release_interface_hook_;
      } else if (class_element) {
        element_drop = class_drop(element);
      }
      builder.CreateCall(
          hook, {value, element_size, element_drop,
                 llvm::ConstantInt::get(
                     llvm::Type::getInt64Ty(context_), array_data_offset(element))});
      return;
    }
    if (types_.is_interface_value(base)) {
      llvm::Function* parent = builder.GetInsertBlock()->getParent();
      llvm::BasicBlock* release_block =
          llvm::BasicBlock::Create(context_, "dyn.release", parent);
      llvm::BasicBlock* done_block = llvm::BasicBlock::Create(context_, "dyn.done", parent);
      builder.CreateCondBr(
          builder.CreateICmpEQ(data_pointer_of(builder, value),
                               llvm::ConstantPointerNull::get(
                                   llvm::PointerType::getUnqual(context_))),
          done_block, release_block);
      builder.SetInsertPoint(release_block);
      llvm::Value* drop_fn = builder.CreateLoad(
          llvm::PointerType::getUnqual(context_),
          builder.CreateGEP(llvm::PointerType::getUnqual(context_),
                            builder.CreateExtractValue(value, {1}),
                            llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 1)));
      builder.CreateCall(
          llvm::FunctionType::get(llvm::Type::getVoidTy(context_),
                                  {llvm::PointerType::getUnqual(context_)}, false),
          drop_fn, {data_pointer_of(builder, value)});
      builder.CreateBr(done_block);
      builder.SetInsertPoint(done_block);
      return;
    }
    if (types_.is_class(base)) {
      builder.CreateCall(class_drop(base), {value});
    }
  }


  void Generator::emit_retain_at(llvm::IRBuilder<>& builder, TypeId type_id, llvm::Value* addr) {
    const TypeId base = types_.unqualified(type_id);
    if (aggregate_lifecycle(base)) {
      builder.CreateCall(aggregate_retain_fn(base), {addr});
      return;
    }
    if (!types_.needs_lifecycle(base)) return;
    llvm::Value* value = builder.CreateLoad(type(type_id), addr);
    if (types_.is_weak(base)) {
      builder.CreateCall(weak_retain_hook_, {value});
      return;
    }
    if (types_.is_delegate(base)) {
      builder.CreateCall(env_retain_hook_,
                         {builder.CreateExtractValue(value, {1})});
      return;
    }
    // A dynamic array's reference count lives at header offset 0 (see NewArrayStmt);
    // it is bumped through the array hook, matching the array release hooks.
    if (types_.is_dynamic_array(base)) {
      builder.CreateCall(array_retain_hook_, {value});
      return;
    }
    if (types_.is_interface_value(base)) {
      llvm::Value* object = builder.CreateExtractValue(value, {0});
      llvm::Value* itable = builder.CreateExtractValue(value, {1});
      llvm::Function* parent = builder.GetInsertBlock()->getParent();
      llvm::BasicBlock* nonnull =
          llvm::BasicBlock::Create(context_, "dyn.retain.nonnull", parent);
      llvm::BasicBlock* done =
          llvm::BasicBlock::Create(context_, "dyn.retain.done", parent);
      // A null interface value owns nothing, and its itable is null as well.
      builder.CreateCondBr(
          builder.CreateICmpEQ(
              object, llvm::ConstantPointerNull::get(
                          llvm::PointerType::getUnqual(context_))),
          done, nonnull);
      builder.SetInsertPoint(nonnull);
      emit_retain_dynamic(builder, object, itable);
      builder.CreateBr(done);
      builder.SetInsertPoint(done);
      return;
    }
    if (types_.is_class(base) && types_.is_shared_class(base)) {
      builder.CreateCall(retain_shared_hook_, {value});
      return;
    }
    builder.CreateCall(retain_hook_, {value});
  }


  void Generator::emit_retain_handle(llvm::IRBuilder<>& builder, TypeId concrete,
                                     llvm::Value* object) {
    const TypeId base = types_.unqualified(concrete);
    if (types_.is_class(base) && types_.is_shared_class(base)) {
      builder.CreateCall(retain_shared_hook_, {object});
      return;
    }
    builder.CreateCall(retain_hook_, {object});
  }


  void Generator::emit_retain_dynamic(llvm::IRBuilder<>& builder, llvm::Value* object,
                                      llvm::Value* itable) {
    llvm::PointerType* ptr_ty = llvm::PointerType::getUnqual(context_);
    llvm::Function* parent = builder.GetInsertBlock()->getParent();
    llvm::BasicBlock* shared =
        llvm::BasicBlock::Create(context_, "dyn.retain.shared", parent);
    llvm::BasicBlock* normal =
        llvm::BasicBlock::Create(context_, "dyn.retain.normal", parent);
    llvm::BasicBlock* done =
        llvm::BasicBlock::Create(context_, "dyn.retain.done", parent);
    llvm::Value* flag = builder.CreateLoad(
        ptr_ty, builder.CreateGEP(ptr_ty, itable,
                                  llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_), 0)));
    builder.CreateCondBr(
        builder.CreateICmpEQ(flag, llvm::ConstantPointerNull::get(ptr_ty)), normal, shared);
    builder.SetInsertPoint(shared);
    builder.CreateCall(retain_shared_hook_, {object});
    builder.CreateBr(done);
    builder.SetInsertPoint(normal);
    builder.CreateCall(retain_hook_, {object});
    builder.CreateBr(done);
    builder.SetInsertPoint(done);
  }


  llvm::Function* Generator::aggregate_release_fn(TypeId id) {
    const TypeId base = types_.unqualified(id);
    if (const auto found = aggregate_release_fn_.find(base.value());
        found != aggregate_release_fn_.end()) {
      return found->second;
    }
    const TypeKind kind = types_.kind(base);
    if (kind != TypeKind::Struct && kind != TypeKind::Array &&
        kind != TypeKind::Variant) {
      // Handle-like element (dynamic array, delegate, weak, ...): a release-at-address
      // thunk so dynamic arrays can release every handle element when their RC drops.
      llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
      llvm::Function* function = llvm::Function::Create(
          llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {ptr}, false),
          llvm::GlobalValue::InternalLinkage,
          "muc_rt_release_value_" + std::to_string(id.value()), *module_);
      aggregate_release_fn_[base.value()] = function;
      llvm::IRBuilder<> builder(llvm::BasicBlock::Create(context_, "entry", function));
      emit_release_at(builder, base, function->getArg(0));
      builder.CreateRetVoid();
      return function;
    }
    return build_aggregate_fn(base, false, aggregate_release_fn_);
  }


  llvm::Function* Generator::aggregate_retain_fn(TypeId id) {
    const TypeId base = types_.unqualified(id);
    if (const auto found = aggregate_retain_fn_.find(base.value());
        found != aggregate_retain_fn_.end()) {
      return found->second;
    }
    return build_aggregate_fn(base, true, aggregate_retain_fn_);
  }


  llvm::Function* Generator::build_aggregate_fn(TypeId id, bool retain,
                                     std::unordered_map<std::uint32_t, llvm::Function*>& cache) {
    llvm::Type* ptr = llvm::PointerType::getUnqual(context_);
    const char* prefix = retain ? "muc_rt_retain_value_" : "muc_rt_release_value_";
    llvm::Function* function = llvm::Function::Create(
        llvm::FunctionType::get(llvm::Type::getVoidTy(context_), {ptr}, false),
        llvm::GlobalValue::InternalLinkage,
        std::string(prefix) + std::to_string(id.value()), *module_);
    cache[id.value()] = function;  // register before the body: nested/shared types recur
    llvm::IRBuilder<> builder(llvm::BasicBlock::Create(context_, "entry", function));
    llvm::Value* base = function->getArg(0);
    const TypeInfo& info = types_.info(id);
    llvm::Type* i64 = llvm::Type::getInt64Ty(context_);
    llvm::Type* i32 = llvm::Type::getInt32Ty(context_);
    const auto step = [&](llvm::IRBuilder<>& b2, TypeId t, llvm::Value* a) {
      if (retain) {
        emit_retain_at(b2, t, a);
      } else {
        emit_release_at(b2, t, a);
      }
    };

    if (types_.kind(id) == TypeKind::Struct) {
      if (const auto dtor = unit_.destructors.find(id.value());
          dtor != unit_.destructors.end()) {
        if (!retain) {
          builder.CreateCall(llvm_functions_.at(dtor->second.value()), {base});
        }
      }
      for (std::size_t i = 0; i < info.fields.size(); ++i) {
        step(builder, info.fields[i].type,
             struct_field_address(builder, id, base, static_cast<std::uint32_t>(i), false));
      }
      builder.CreateRetVoid();
      return function;
    }

    if (types_.kind(id) == TypeKind::Array) {
      const TypeId element = info.element;
      const std::uint64_t count = info.length;
      llvm::Type* element_llvm = type(element);
      auto* loop_entry = llvm::BasicBlock::Create(context_, "loop.entry", function);
      auto* loop_cond = llvm::BasicBlock::Create(context_, "loop.cond", function);
      auto* loop_body = llvm::BasicBlock::Create(context_, "loop.body", function);
      auto* exit_block = llvm::BasicBlock::Create(context_, "loop.done", function);
      builder.CreateBr(count == 0 ? exit_block : loop_entry);
      builder.SetInsertPoint(loop_entry);
      builder.CreateBr(loop_cond);
      builder.SetInsertPoint(loop_cond);
      llvm::PHINode* index = builder.CreatePHI(i64, 2);
      index->addIncoming(llvm::ConstantInt::get(i64, 0), loop_entry);
      builder.CreateCondBr(builder.CreateICmpUGE(index, llvm::ConstantInt::get(i64, count)),
                           exit_block, loop_body);
      builder.SetInsertPoint(loop_body);
      llvm::Value* element_address =
          builder.CreateGEP(element_llvm, builder.CreateBitCast(base, ptr), index);
      step(builder, element, element_address);
      // step() may end in a nested block (interface null-check diamonds); the latch must
      // attach to the real current block, not the nominal loop_body.
      llvm::BasicBlock* latch = builder.GetInsertBlock();
      index->addIncoming(builder.CreateAdd(index, llvm::ConstantInt::get(i64, 1)), latch);
      builder.CreateBr(loop_cond);
      builder.SetInsertPoint(exit_block);
      builder.CreateRetVoid();
      return function;
    }

    // Variant: load the i32 tag at offset 0 and branch per alternative; only the active
    // payload's managed slots (or user destructors) are touched (S07.4.R07.4). A payload
    // step is meaningful for aggregate leaves and for every handle-like managed type.
    const auto payload_lifecycle = [&](TypeId payload) {
      return aggregate_lifecycle(payload) || types_.needs_lifecycle(payload);
    };
    llvm::Value* tag = info.is_niche_variant
                           ? emit_niche_tag(builder, id, base)
                           : builder.CreateLoad(i32, base);
    auto* exit_block = llvm::BasicBlock::Create(context_, "done", function);
    for (std::size_t alt = 0; alt < info.alternatives.size(); ++alt) {
      bool any = false;
      for (TypeId payload : info.alternatives[alt].payload) {
        if (payload_lifecycle(payload)) any = true;
      }
      if (!any) continue;
      auto* body = llvm::BasicBlock::Create(
          context_, "alt" + std::to_string(alt), function);
      auto* next_test = llvm::BasicBlock::Create(
          context_, "alttest" + std::to_string(alt + 1), function);
      builder.CreateCondBr(
          builder.CreateICmpEQ(tag, llvm::ConstantInt::get(i32, static_cast<std::uint32_t>(alt))),
          body, next_test);
      builder.SetInsertPoint(body);
      for (std::size_t slot = 0; slot < info.alternatives[alt].payload.size(); ++slot) {
        const TypeId payload = info.alternatives[alt].payload[slot];
        if (!payload_lifecycle(payload)) continue;
        const std::uint64_t offset =
            info.payload_offset + info.alternatives[alt].payload_offsets[slot];
        step(builder, payload,
             builder.CreateGEP(llvm::Type::getInt8Ty(context_), base,
                               llvm::ConstantInt::get(i64, offset)));
      }
      builder.CreateBr(exit_block);
      builder.SetInsertPoint(next_test);
    }
    builder.CreateBr(exit_block);
    builder.SetInsertPoint(exit_block);
    builder.CreateRetVoid();
    return function;
  }


  llvm::Value* Generator::struct_field_address(llvm::IRBuilder<>& builder, TypeId id,
                                    llvm::Value* base, std::uint32_t index,
                                    [[maybe_unused]] bool object) {
    const std::uint64_t offset =
        types_.info(id).fields.at(index).offset;
    return builder.CreateGEP(llvm::Type::getInt8Ty(context_), base,
                             llvm::ConstantInt::get(llvm::Type::getInt64Ty(context_),
                                                    offset));
  }


  llvm::Value* Generator::object_address(llvm::IRBuilder<>& builder, TypeId id, llvm::Value* base,
                              std::uint32_t index) {
    return struct_field_address(builder, id, base, index, true);
  }


  llvm::Type* Generator::object_type(TypeId id) {
    const TypeInfo& info = types_.info(types_.unqualified(id));
    std::vector<llvm::Type*> fields;
    fields.reserve(info.fields.size() + 4);
    if (info.is_shared) {
      fields.push_back(llvm::Type::getInt32Ty(context_));  // strong
      fields.push_back(llvm::Type::getInt32Ty(context_));  // borrow
      fields.push_back(llvm::Type::getInt64Ty(context_));  // gate*
    } else {
      fields.push_back(llvm::Type::getInt32Ty(context_));  // strong
      fields.push_back(llvm::Type::getInt32Ty(context_));  // weak
      fields.push_back(llvm::Type::getInt32Ty(context_));  // borrow
      fields.push_back(llvm::Type::getInt32Ty(context_));  // flags/reserved
    }
    for (const StructField& field : info.fields) fields.push_back(type(field.type));
    llvm::StructType* struct_type = llvm::StructType::get(context_, fields);
    const std::uint64_t want = (info.object_bits + 7) / 8;
    const std::uint64_t have = module_->getDataLayout().getTypeAllocSize(struct_type);
    if (want > have) {
      fields.push_back(llvm::ArrayType::get(llvm::Type::getInt8Ty(context_), want - have));
      struct_type = llvm::StructType::get(context_, fields);
    }
    return struct_type;
  }

}  // namespace codegen_detail
}  // namespace muc
